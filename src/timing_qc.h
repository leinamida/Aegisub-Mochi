// Studio timing logic shared by the time post-processor and the QC commands.
#pragma once

#include <libaegisub/ass/time.h>
#include <libaegisub/vfr.h>
#include <algorithm>
#include <vector>

namespace studio::qc {
struct Span {
	int first, last;
	int count() const { return std::max(0, last - first + 1); }
};

// Work in the precision written by the source format. At sub-1 fps the
// extrapolation of -1 ms can round to frame zero, shifting START(0) to 1.
inline Span display(int start, int end, agi::vfr::Framerate const& fps, int frame_count) {
	if (!fps.IsLoaded() || end <= start) return {0, -1};
	int first = start <= 0 ? 0 : fps.FrameAtTime(start, agi::vfr::START);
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
	int id = -1, index = -1, start = 0, end = 0, layer = 0;
	bool operator==(Row const&) const = default;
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

enum class Align { PreviousEnd, NextStart, Midpoint };

struct Repair {
	int cut;
	const char *reason;
	explicit operator bool() const { return reason == nullptr; }
};

// Rows are the current, non-comment lines in this style, in any grid order.
// The change is confined to the two inner edges. A sparse VFR timeline may
// have a surprisingly long one-frame gap, so always preview the actual cut.
inline Repair plan(Issue const& issue, Align align, std::vector<Row> const& rows,
                   agi::vfr::Framerate const& fps, int frame_count, bool milliseconds = false) {
	if (!fps.IsLoaded())
		return {0, "请先载入视频或时间码，再按帧修复。"};
	if (issue.kind != Kind::Gap && issue.kind != Kind::Overlap)
		return {0, "这一行需要单独调整时长，请定位后手动修改。"};
	auto const& a = issue.previous;
	auto const& b = issue.target;
	if (a.layer != b.layer)
		return {0, "两句图层不同，请确认是否需要同时显示。"};
	if (a.start >= b.start || a.end >= b.end || a.id == b.id)
		return {0, "两句起点相同或相互包含，请定位后手动修改。"};
	int lo = std::min(a.end, b.start), hi = std::max(a.end, b.start);
	bool left = false, right = false;
	for (auto const& row : rows) {
		if (row == a) left = true;
		else if (row == b) right = true;
		else if (row.id == a.id || row.id == b.id || row.start == a.start ||
		         (row.start > a.start && row.start <= hi) ||
		         (row.start <= hi && row.end > lo))
			return {0, "附近有其他同样式字幕，无法确定唯一切点。"};
	}
	if (!left || !right || validate(a.start, a.end, fps, frame_count) != Kind::Valid ||
	    validate(b.start, b.end, fps, frame_count) != Kind::Valid)
		return {0, "字幕发生变化，请重新检查。"};
	auto prev = display(a.start, a.end, fps, frame_count);
	auto next = display(b.start, b.end, fps, frame_count);
	int offset = issue.kind == Kind::Gap ? 1 : -1;
	if (next.first - prev.last != 1 + offset || next.first - (offset > 0) != issue.frame)
		return {0, "此处不再是单帧疑点，请重新检查。"};

	int cut = align == Align::PreviousEnd ? b.start : align == Align::NextStart ? a.end :
	          lo + (hi - lo) / 2;
	if (!milliseconds) cut = agi::Time(cut);
	if (validate(a.start, cut, fps, frame_count) != Kind::Valid ||
	    validate(cut, b.end, fps, frame_count) != Kind::Valid)
		return {0, "此方案会使一句字幕无法显示，请换一种修复方式。"};
	return {cut, nullptr};
}
} // namespace studio::qc
