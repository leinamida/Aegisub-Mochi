// Copyright (c) 2013, Thomas Goyne <plorkyeran@aegisub.org>
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

#include "search_replace_engine.h"

#include "ass_dialogue.h"
#include "ass_file.h"
#include "format.h"
#include "include/aegisub/context.h"
#include "selection_controller.h"
#include "text_selection_controller.h"

#include <libaegisub/ass/dialogue_parser.h>
#include <libaegisub/exception.h>
#include <libaegisub/util.h>

#include <boost/locale/conversion.hpp>
#include <unicode/bytestream.h>
#include <unicode/edits.h>
#include <unicode/normalizer2.h>

#include <optional>
#include <stdexcept>

#include <wx/msgdlg.h>

namespace {
static const size_t bad_pos = -1;
static const MatchState bad_match{nullptr, 0, bad_pos};

auto get_dialogue_field(SearchReplaceSettings::Field field) -> decltype(&AssDialogueBase::Text) {
	switch (field) {
		case SearchReplaceSettings::Field::TEXT: return &AssDialogueBase::Text;
		case SearchReplaceSettings::Field::STYLE: return &AssDialogueBase::Style;
		case SearchReplaceSettings::Field::ACTOR: return &AssDialogueBase::Actor;
		case SearchReplaceSettings::Field::EFFECT: return &AssDialogueBase::Effect;
	}
	throw agi::InternalError("Bad field for search");
}

std::string const& get_normalized(const AssDialogue *diag, decltype(&AssDialogueBase::Text) field) {
	auto& value = const_cast<AssDialogue*>(diag)->*field;
	auto normalized = boost::locale::normalize(value.get());
	if (normalized != value)
		value = normalized;
	return value.get();
}

typedef std::function<MatchState (const AssDialogue*, size_t)> matcher;

// Match the visible string as a whole so anchors and lookarounds still refer
// to a line, not every style run. Write only ranges mapping to one contiguous
// piece of the original. Captures must be expanded on the original match.
struct TextEdit {
	size_t start, end;
	std::string text;
};

class ProtectedSearch {
	SearchReplaceSettings settings;
	std::optional<boost::u32regex> pattern;
public:
	explicit ProtectedSearch(SearchReplaceSettings const& s) : settings(s) {
		if (s.use_regex)
			pattern = boost::make_u32regex(s.find, boost::u32regex::perl |
				(s.match_case ? 0 : boost::u32regex::icase));
		else
			settings.find = boost::locale::normalize(s.find);
	}

	std::vector<TextEdit> edits(std::string const& raw, size_t from, size_t& skipped,
	                            bool first_only = false, bool find_only = false) const {
		namespace dt = agi::ass::DialogueTokenType;
		std::vector<TextEdit> out;
		if (settings.find.empty() || from > raw.size()) return out;
		std::string visible;
		std::vector<size_t> offsets;
		auto tokens = agi::ass::TokenizeDialogueBody(raw);
		agi::ass::MarkDrawings(raw, tokens);
		size_t p = 0;
		for (auto tok : tokens) {
			if (tok.type == dt::TEXT || tok.type == dt::LINE_BREAK) {
				visible.append(raw, p, tok.length);
				for (size_t n = 0; n < tok.length; ++n) offsets.push_back(p + n);
			}
			p += tok.length;
		}
		if (p != raw.size() || (visible.empty() && !raw.empty())) return out;
		// Do not normalize the complete ASS field: even an unmatched line's
		// font name or comment may contain decomposed characters.
		icu::Edits changes;
		std::string plain;
		icu::StringByteSink sink(&plain);
		UErrorCode err = U_ZERO_ERROR;
		auto nfc = icu::Normalizer2::getNFCInstance(err);
		if (U_FAILURE(err)) throw std::runtime_error(u_errorName(err));
		nfc->normalizeUTF8(0, visible, sink, &changes, err);
		if (U_FAILURE(err)) throw std::runtime_error(u_errorName(err));
		auto map = changes.getFineIterator();
		auto add = [&](size_t a, size_t b, std::string replacement) {
			size_t left = map.sourceIndexFromDestinationIndex(a, err);
			size_t right = map.sourceIndexFromDestinationIndex(b, err);
			if (U_FAILURE(err)) throw std::runtime_error(u_errorName(err));
			if (left > right || right > offsets.size()) return;
			// At a zero-width boundary insert just before the next text byte,
			// or after the last one when matching $ before trailing overrides.
			size_t start = left < offsets.size() ? offsets[left] : offsets.empty() ? 0 : offsets.back() + 1;
			if (start < from) return;
			size_t end = right == left ? start : offsets[right - 1] + 1;
			// Find-only may highlight a word spanning an override, but never
			// turn the highlighted range into a destructive replacement.
			if ((!find_only && end - start != right - left) || (a != b && left == right) ||
			    map.destinationIndexFromSourceIndex(left, err) != int64_t(a) ||
			    map.destinationIndexFromSourceIndex(right, err) != int64_t(b)) {
				++skipped;
				return;
			}
			out.push_back({start, end, std::move(replacement)});
		};
		if (pattern) {
			auto it = boost::make_u32regex_iterator(plain, *pattern);
			for (; it != decltype(it)(); ++it) {
				auto const& m = (*it)[0];
				add(m.first - plain.cbegin(), m.second - plain.cbegin(),
				    find_only ? std::string{} : it->format(settings.replace_with));
				if (first_only && !out.empty()) break;
			}
		}
		else {
			for (size_t pos = 0; pos < plain.size();) {
				size_t a, b;
				if (settings.match_case) {
					a = plain.find(settings.find, pos);
					if (a == bad_pos) break;
					b = a + settings.find.size();
				}
				else {
					auto found = agi::util::ifind(plain.substr(pos), settings.find);
					if (found.first == bad_pos) break;
					a = pos + found.first;
					b = pos + found.second;
				}
				if (b <= pos || (settings.exact_match && (a || b != plain.size()))) break;
				add(a, b, settings.replace_with);
				if (first_only && !out.empty()) break;
				pos = b;
			}
		}
		return out;
	}
};

bool protect_text(SearchReplaceSettings const& settings) {
	return settings.skip_tags && settings.field == SearchReplaceSettings::Field::TEXT;
}

std::string apply_edits(std::string const& raw, std::vector<TextEdit> const& edits) {
	std::string result;
	size_t pos = 0;
	for (auto const& edit : edits) {
		result.append(raw, pos, edit.start - pos);
		result += edit.text;
		pos = edit.end;
	}
	result.append(raw, pos);
	return result;
}

class noop_accessor {
	boost::flyweight<std::string> AssDialogueBase::*field;
	size_t start = 0;

public:
	noop_accessor(SearchReplaceSettings::Field f) : field(get_dialogue_field(f)) { }

	std::string get(const AssDialogue *d, size_t s) {
		start = s;
		return get_normalized(d, field).substr(s);
	}

	MatchState make_match_state(size_t s, size_t e, boost::u32regex *r = nullptr) {
		return {r, s + start, e + start};
	}
};

class skip_tags_accessor {
	boost::flyweight<std::string> AssDialogueBase::*field;
	agi::util::tagless_find_helper helper;

public:
	skip_tags_accessor(SearchReplaceSettings::Field f) : field(get_dialogue_field(f)) { }

	std::string get(const AssDialogue *d, size_t s) {
		return helper.strip_tags(get_normalized(d, field), s);
	}

	MatchState make_match_state(size_t s, size_t e, boost::u32regex *r = nullptr) {
		helper.map_range(s, e);
		return {r, s, e};
	}
};

template<typename Accessor>
matcher get_matcher(SearchReplaceSettings const& settings, Accessor&& a) {
	if (settings.use_regex) {
		int flags = boost::u32regex::perl;
		if (!settings.match_case)
			flags |= boost::u32regex::icase;

		auto regex = boost::make_u32regex(settings.find, flags);

		return [=](const AssDialogue *diag, size_t start) mutable -> MatchState {
			boost::smatch result;
			auto const& str = a.get(diag, start);
			if (!u32regex_search(str, result, regex, start > 0 ? boost::match_not_bol : boost::match_default))
				return bad_match;
			return a.make_match_state(result.position(), result.position() + result.length(), &regex);
		};
	}

	bool full_match_only = settings.exact_match;
	bool match_case = settings.match_case;
	std::string look_for = settings.find;

	if (!settings.match_case)
		look_for = boost::locale::fold_case(look_for);

	return [=](const AssDialogue *diag, size_t start) mutable -> MatchState {
		const auto str = a.get(diag, start);
		if (full_match_only && str.size() != look_for.size())
			return bad_match;

		if (match_case) {
			const auto pos = str.find(look_for);
			return pos == std::string::npos ? bad_match : a.make_match_state(pos, pos + look_for.size());
		}

		const auto pos = agi::util::ifind(str, look_for);
		return pos.first == bad_pos ? bad_match : a.make_match_state(pos.first, pos.second);
	};
}

template<typename Iterator, typename Container>
Iterator circular_next(Iterator it, Container& c) {
	++it;
	if (it == c.end())
		it = c.begin();
	return it;
}

}

std::function<MatchState (const AssDialogue*, size_t)> SearchReplaceEngine::GetMatcher(SearchReplaceSettings const& settings) {
	if (settings.skip_tags)
		return get_matcher(settings, skip_tags_accessor(settings.field));
	return get_matcher(settings, noop_accessor(settings.field));
}

SearchReplaceEngine::SearchReplaceEngine(agi::Context *c)
: context(c)
{
}

void SearchReplaceEngine::Replace(AssDialogue *diag, MatchState &ms) {
	auto& diag_field = diag->*get_dialogue_field(settings.field);
	auto text = diag_field.get();

	std::string replacement = settings.replace_with;
	if (ms.re) {
		auto to_replace = text.substr(ms.start, ms.end - ms.start);
		replacement = u32regex_replace(to_replace, *ms.re, replacement, boost::format_first_only);
	}

	diag_field = text.substr(0, ms.start) + replacement + text.substr(ms.end);
	ms.end = ms.start + replacement.size();
}

bool SearchReplaceEngine::FindReplace(bool replace) {
	if (!initialized)
		return false;

	matcher matches;
	std::optional<ProtectedSearch> guarded;
	std::vector<TextEdit> pending;
	if (protect_text(settings)) {
		guarded.emplace(settings);
		matches = [&](AssDialogue const *d, size_t from) -> MatchState {
			size_t skipped = 0;
			pending = guarded->edits(d->Text.get(), from, skipped, true, !replace);
			if (pending.empty()) return bad_match;
			return {nullptr, pending.front().start, pending.front().end};
		};
	}
	else matches = GetMatcher(settings);

	AssDialogue *line = context->selectionController->GetActiveLine();
	auto it = context->ass->iterator_to(*line);
	size_t pos = 0;

	auto replace_ms = bad_match;
	if (replace && !(settings.ignore_comments && line->Comment)) {
		if (settings.field == SearchReplaceSettings::Field::TEXT)
			pos = context->textSelectionController->GetSelectionStart();

		if ((replace_ms = matches(line, pos))) {
			size_t end = bad_pos;
			if (settings.field == SearchReplaceSettings::Field::TEXT)
				end = context->textSelectionController->GetSelectionEnd();

			if (end == bad_pos || (pos == replace_ms.start && end == replace_ms.end)) {
				bool zero_width = replace_ms.start == replace_ms.end;
				if (guarded) {
					line->Text = apply_edits(line->Text.get(), pending);
					replace_ms.end = replace_ms.start + pending.front().text.size();
				}
				else Replace(line, replace_ms);
				pos = replace_ms.end;
				if (guarded && zero_width) ++pos;
				context->ass->Commit(_("replace"), AssFile::COMMIT_DIAG_TEXT);
			}
			else {
				// The current line matches, but it wasn't already selected,
				// so the match hasn't been "found" and displayed to the user
				// yet, so do that rather than replacing
				context->textSelectionController->SetSelection(replace_ms.start, replace_ms.end);
				return true;
			}
		}
	}
	// Search from the end of the selection to avoid endless matching the same thing
	else if (settings.field == SearchReplaceSettings::Field::TEXT)
		pos = context->textSelectionController->GetSelectionEnd();
	// For non-text fields we just look for matching lines rather than each
	// match within the line, so move to the next line
	else if (settings.field != SearchReplaceSettings::Field::TEXT)
		it = circular_next(it, context->ass->Events);

	auto const& sel = context->selectionController->GetSelectedSet();
	bool selection_only = sel.size() > 1 && settings.limit_to == SearchReplaceSettings::Limit::SELECTED;

	do {
		if (selection_only && !sel.count(&*it)) continue;
		if (settings.ignore_comments && it->Comment) continue;

		if (MatchState ms = matches(&*it, pos)) {
			if (selection_only)
				// We're cycling through the selection, so don't muck with it
				context->selectionController->SetActiveLine(&*it);
			else
				context->selectionController->SetSelectionAndActive({ &*it }, &*it);

			if (settings.field == SearchReplaceSettings::Field::TEXT)
				context->textSelectionController->SetSelection(ms.start, ms.end);

			return true;
		}
	} while (pos = 0, &*(it = circular_next(it, context->ass->Events)) != line);

	// Replaced something and didn't find another match, so select the newly
	// inserted text
	if (replace_ms && settings.field == SearchReplaceSettings::Field::TEXT)
		context->textSelectionController->SetSelection(replace_ms.start, replace_ms.end);

	return true;
}

bool SearchReplaceEngine::ReplaceAll() {
	if (!initialized)
		return false;

	size_t count = 0;

	auto const& sel = context->selectionController->GetSelectedSet();
	bool selection_only = settings.limit_to == SearchReplaceSettings::Limit::SELECTED;
	if (protect_text(settings)) {
		ProtectedSearch search(settings);
		size_t skipped = 0;
		std::vector<std::pair<AssDialogue *, decltype(AssDialogueBase::Text)>> plan;
		for (auto& diag : context->ass->Events) {
			if (selection_only && !sel.count(&diag)) continue;
			if (settings.ignore_comments && diag.Comment) continue;
			auto edits = search.edits(diag.Text.get(), 0, skipped);
			if (edits.empty()) continue;
			count += edits.size();
			auto text = apply_edits(diag.Text.get(), edits);
			if (text != diag.Text.get()) plan.emplace_back(&diag, std::move(text));
		}
		// Do not publish partial edits if a later regular expression fails.
		for (auto const& [line, text] : plan) line->Text = text;
		if (!plan.empty()) context->ass->Commit(_("replace"), AssFile::COMMIT_DIAG_TEXT);
		if (skipped)
			wxMessageBox(wxString::Format(wxString::FromUTF8("已替换 %d 处，跳过 %d 处跨标签或不完整字符的匹配。"), int(count), int(skipped)));
		else if (count)
			wxMessageBox(fmt_plural(count, "One match was replaced.", "%d matches were replaced.", (int)count));
		else wxMessageBox(_("No matches found."));
		return true;
	}

	auto matches = GetMatcher(settings);
	for (auto& diag : context->ass->Events) {
		if (selection_only && !sel.count(&diag)) continue;
		if (settings.ignore_comments && diag.Comment) continue;

		if (settings.use_regex) {
			if (MatchState ms = matches(&diag, 0)) {
				auto& diag_field = diag.*get_dialogue_field(settings.field);
				std::string const& text = diag_field.get();
				count += std::distance(
					boost::u32regex_iterator<std::string::const_iterator>(begin(text), end(text), *ms.re),
					boost::u32regex_iterator<std::string::const_iterator>());
				diag_field = u32regex_replace(text, *ms.re, settings.replace_with);
			}
			continue;
		}

		size_t pos = 0;
		while (MatchState ms = matches(&diag, pos)) {
			++count;
			Replace(&diag, ms);
			pos = ms.end;
		}
	}

	if (count > 0) {
		context->ass->Commit(_("replace"), AssFile::COMMIT_DIAG_TEXT);
		wxMessageBox(fmt_plural(count, "One match was replaced.", "%d matches were replaced.", (int)count));
	}
	else {
		wxMessageBox(_("No matches found."));
	}

	return true;
}

void SearchReplaceEngine::Configure(SearchReplaceSettings const& new_settings) {
	settings = new_settings;
	initialized = true;
}
