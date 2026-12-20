#pragma once

#include "studio_review.h"
#include <algorithm>
#include <stdexcept>
#include <tuple>

namespace studio::review {

// SRT writes a sorted, non-overlapping timeline. A single edit can therefore
// produce several cues, or several original lines can share just one cue.
// Work on journal copies, leaving the editor's rows and undo IDs untouched.
template<class Undo>
inline void project_srt(std::vector<StudioReview::Line> const& saved,
                        std::vector<StudioReview::Line> const& disk,
                        std::map<int, StudioReview::Line>& initial,
                        std::map<int, std::optional<StudioReview::Line>>& checked,
                        StudioReview::Items& marks,
                        std::optional<std::pair<int, int>>& last, Undo& action) {
    using Line = StudioReview::Line;
    auto require = [](bool ok) {
        if (!ok) throw std::runtime_error("Cannot associate saved SRT cues with the review journal");
    };
    // RecombineOverlaps and MergeIdentical compare agi::Time at centisecond
    // precision. Retain the reader's exact millisecond values in the journal.
    auto tick = [](int ms) { return (ms + 5) / 10; };
    std::vector<Line const*> rows;
    for (auto const& line : saved)
        if (!line.text.empty()) rows.push_back(&line);
    std::stable_sort(rows.begin(), rows.end(), [&](auto a, auto b) {
        return tick(a->start) < tick(b->start);
    });

    struct Cue {
        int covered = 0;
        size_t sources = 0;
        std::vector<Line const*> edits;
    };
    struct Span { size_t begin, end, anchor; };
    std::vector<Cue> cues(disk.size());
    std::map<int, Span> spans;
    bool direct = rows.size() == disk.size() &&
        std::equal(rows.begin(), rows.end(), disk.begin(), [](auto line, auto const& cue) {
            return line->start == cue.start && line->end == cue.end;
        });
    if (direct || (rows.empty() && disk.size() == 1 && disk[0].text.empty())) {
        // Also handles a zero-duration cue which survived unchanged.
        for (size_t i = 0; i < rows.size(); ++i)
            spans.emplace(rows[i]->id, Span{i, i + 1, i});
    }
    else {
        // The writer only splits and joins occupied intervals. Check coverage
        // in both directions before associating any marks with the new rows.
        for (size_t i = 0; i < disk.size(); ++i) {
            cues[i].covered = tick(disk[i].start);
            require(cues[i].covered < tick(disk[i].end));
            require(!i || tick(disk[i - 1].end) <= cues[i].covered);
        }
        size_t first = 0;
        for (auto row : rows) {
            int covered = tick(row->start), end = tick(row->end);
            require(covered < end);
            while (first < disk.size() && tick(disk[first].end) <= covered) ++first;
            size_t next = first;
            while (next < disk.size() && tick(disk[next].start) < end) {
                int start = tick(disk[next].start);
                require(start <= covered && tick(row->start) <= cues[next].covered);
                covered = std::min(end, tick(disk[next].end));
                cues[next].covered = std::max(cues[next].covered, covered);
                ++cues[next].sources;
                ++next;
            }
            require(covered == end && first < next);
            spans.emplace(row->id, Span{first, next, first});
        }
        for (size_t i = 0; i < disk.size(); ++i)
            require(cues[i].covered == tick(disk[i].end));
    }

    for (auto row : rows) {
        auto& span = spans.at(row->id);
        // Keep one review task per edit even if the writer split the text.
        // An isolated fragment may start exactly at the old boundary, hiding
        // a real retime. Prefer one that still exposes the edit, then a solo
        // fragment, then the longest clip.
        auto old = initial.find(row->id);
        auto score = [&](size_t i) {
            bool visible = old == initial.end() ||
                ((old->second.start == row->start || old->second.start != disk[i].start) &&
                 (old->second.end == row->end || old->second.end != disk[i].end));
            return std::tuple(visible, cues[i].sources == 1,
                std::min(disk[i].end, row->end) - std::max(disk[i].start, row->start));
        };
        for (size_t i = span.begin + 1; i < span.end; ++i)
            if (score(i) > score(span.anchor)) span.anchor = i;
        if (old == initial.end() || old->second != *row)
            cues[span.anchor].edits.push_back(row);
    }

    auto mapMark = [&](StudioReview::Item& mark) {
        auto found = spans.find(mark.id);
        if (found == spans.end()) return; // deleted line or a time-only mark
        auto [begin, end, anchor] = found->second;
        for (size_t i = begin; i < end; ++i) {
            if (disk[i].start <= mark.time && mark.time < disk[i].end) {
                anchor = i;
                break;
            }
        }
        mark.id = disk[anchor].id;
        if (mark.before) mark.before->id = mark.id;
        if (last && last->second == mark.serial) last->first = mark.id;
    };
    for (auto& mark : marks) mapMark(mark);
    if (action && action->mark) {
        mapMark(*action->mark);
        action->id = action->mark->id;
    }
    if (last && !last->second) {
        auto found = spans.find(last->first);
        if (found != spans.end()) last->first = disk[found->second.anchor].id;
    }

    auto approved = [&](Line const& row, bool prior = false) -> Line const* {
        if (prior && action && action->id == row.id)
            return action->previous ? &*action->previous : nullptr;
        auto it = checked.find(row.id);
        return it != checked.end() && it->second ? &*it->second : nullptr;
    };
    for (size_t i = 0; i < disk.size(); ++i) {
        auto const& now = disk[i];
        auto const& edits = cues[i].edits;
        if (edits.empty()) {
            initial[now.id] = now;
            continue;
        }
        // Compare only fields that actually changed in the source. A split
        // boundary, the other half of a stack and stripped ASS attributes
        // are consequences of the file format, not user edits.
        auto base = now;
        bool added = false;
        std::optional<std::string> original;
        std::vector<std::tuple<size_t, size_t, std::string const*>> replacements;
        bool stacked = now.text.find("\\N") != std::string::npos;
        for (auto row : edits) {
            auto it = initial.find(row->id);
            if (it == initial.end()) { added = true; continue; }
            auto const& old = it->second;
            if (old.start != row->start) base.start = old.start;
            if (old.end != row->end) base.end = old.end;
            if (base.end <= base.start) {
                base.start = old.start;
                base.end = old.end;
            }
            if (old.text == row->text) continue;
            if (original) *original += "\\N";
            else original.emplace();
            *original += old.text;
            if (stacked) {
                auto pos = now.text.find(row->text);
                auto end = pos + row->text.size();
                if (pos == std::string::npos || now.text.find(row->text, end) != std::string::npos ||
                    (pos && (pos < 2 || now.text.compare(pos - 2, 2, "\\N"))) ||
                    (end != now.text.size() && now.text.compare(end, 2, "\\N")))
                    stacked = false;
                else replacements.emplace_back(pos, row->text.size(), &old.text);
            }
        }
        if (stacked) {
            std::sort(replacements.rbegin(), replacements.rend());
            size_t boundary = now.text.size();
            for (auto [pos, len, text] : replacements) {
                if (pos + len > boundary) { stacked = false; break; }
                base.text.replace(pos, len, *text);
                boundary = pos;
            }
        }
        if (!stacked && original) base.text = std::move(*original);
        if (!added) initial[now.id] = base;
        // All edits contributing to a merged field must have passed review.
        // Project the pre-approval state through the exact same cue mapping.
        auto projectApproval = [&](bool prior) -> std::optional<Line> {
            bool text = true, timing = true;
            for (auto row : edits) {
                auto done = approved(*row,prior);
                if (added) {
                    if (!done || *done != *row) return {};
                    continue;
                }
                auto const& old = initial.at(row->id);
                if (old.text != row->text && (!done || done->text != row->text))
                    text = false;
                if ((old.start != row->start || old.end != row->end) &&
                    (!done || done->start != row->start || done->end != row->end))
                    timing = false;
            }
            if (added) return now;
            auto value = base;
            if (text) value.text = now.text;
            if (timing) { value.start = now.start; value.end = now.end; }
            if (value == base) return {};
            return value;
        };
        auto value = projectApproval(false);
        if (value) checked[now.id] = value;
        if (action && !action->mark && std::any_of(edits.begin(),edits.end(),
            [&](auto row){ return row->id == action->id; })) {
            action->previous = projectApproval(true);
            action->hadPrevious = bool(action->previous);
            action->id = now.id;
            if (action->previous == value) action.reset();
        }
    }
    for (auto const& row : saved) {
        // StripComments also drops empty dialogue. An already-empty original
        // must not turn into a deletion, but a cleared line is still a change.
        if (row.text.empty() && initial.count(row.id) && !initial.at(row.id).text.empty()) {
            if (auto done = approved(row); done && *done == row) checked[row.id] = std::nullopt;
            else checked.erase(row.id);
            if (action && !action->mark && action->id == row.id) {
                action->hadPrevious = action->previous == row;
                action->previous.reset();
            }
            continue;
        }
        if (action && !action->mark && action->id == row.id) action.reset();
        initial.erase(row.id);
        checked.erase(row.id);
    }
}
}
