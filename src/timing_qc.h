// Studio timing logic shared by the time post-processor and the QC commands.
#pragma once

#include <libaegisub/vfr.h>
#include <algorithm>
#include <vector>

namespace studio::qc {
struct Span {
	int first, last;
	int count() const { return std::max(0, last - first + 1); }
};

// Take int so agi::Time has already rounded the values as written to ASS.
// An unloaded timebase has no frame interpretation, even if the user has
// previously had a video open.
inline Span display(int start, int end, agi::vfr::Framerate const& fps, int frame_count) {
	int first = std::max(0, fps.FrameAtTime(start, agi::vfr::START));
	int last = fps.FrameAtTime(end, agi::vfr::END);
	if (frame_count > 0) last = std::min(last, frame_count - 1);
	return {first, last};
}

enum class Kind { Valid, InvalidTime, Invisible, Gap, Overlap };

inline Kind validate(int start, int end, agi::vfr::Framerate const& fps, int frame_count) {
	if (end <= start) return Kind::InvalidTime;
	if (fps.IsLoaded() && !display(start, end, fps, frame_count).count())
		return Kind::Invisible;
	return Kind::Valid;
}

struct Row {
	int id = -1, index = -1, start = 0, end = 0;
};

inline bool earlier(Row a, Row b) {
	return a.start == b.start ? a.index < b.index : a.start < b.start;
}

struct Issue {
	Kind kind;
	Row target, previous;
	int frame; // First blank or overlapping frame. -1 when no frame is known.
	int time;  // Centre of the listening window, in ms.
	int ms;    // Actual gap/overlap, or duration of the affected row.
};

// One issue at most per row. Compare against the furthest covered endpoint,
// not just the last line, since an earlier line can extend under several rows.
inline std::vector<Issue> scan(std::vector<Row> rows, agi::vfr::Framerate const& fps, int frame_count) {
	std::sort(rows.begin(), rows.end(), earlier);
	std::vector<Issue> issues;
	bool timed = fps.IsLoaded();
	Row frontier;
	Span covered{};
	for (auto row : rows) {
		Kind problem = validate(row.start, row.end, fps, frame_count);
		if (problem != Kind::Valid) {
			issues.push_back({problem, row, {}, -1, row.start, row.end - row.start});
			continue;
		}

		Span span = timed ? display(row.start, row.end, fps, frame_count) : Span{};
		if (frontier.index >= 0) {
			int gap = row.start - frontier.end;
			int overlap = std::min(row.end, frontier.end) - row.start;
			bool blank = timed ? span.first - covered.last == 2 : gap > 0 && gap <= 100;
			bool shared = timed ? std::min(covered.last, span.last) == span.first
			                    : overlap > 0 && overlap <= 100;
			if (blank || shared) {
				int frame = timed ? span.first - (blank ? 1 : 0) : -1;
				int ms = blank ? gap : overlap;
				int time = timed ? fps.TimeAtFrame(frame) : (blank ? frontier.end : row.start) + ms / 2;
				issues.push_back({blank ? Kind::Gap : Kind::Overlap, row, frontier, frame, time, ms});
			}
		}
		if (frontier.index < 0 || row.end > frontier.end) {
			frontier = row;
			covered = span;
		}
	}
	return issues;
}
} // namespace studio::qc
