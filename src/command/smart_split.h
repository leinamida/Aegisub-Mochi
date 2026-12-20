// Shared by Studio's native edit commands and the standalone split test.
#pragma once

#include <libaegisub/ass/dialogue_parser.h>
#include <libaegisub/character_count.h>
#include <libaegisub/vfr.h>
#include "../timing_qc.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace studio::split {

struct Plan {
	std::string first, second;
	int caret = 0;
	int boundary = 0;
};

// Replaying static runs in source order preserves resets and relative changes
// such as \fs+2. A single "last value per name" would not suffice.
inline bool Inheritable(std::string_view name, bool at_head) {
	static constexpr std::string_view tags[] = {
		"fn", "fe", "fs", "fscx", "fscy", "fsp", "b", "i", "s", "u",
		"c", "1c", "2c", "3c", "4c", "alpha", "1a", "2a", "3a", "4a",
		"blur", "be", "bord", "xbord", "ybord", "shad", "xshad", "yshad",
		"fr", "frx", "fry", "frz", "fax", "fay", "r"
	};
	if (name == "a" || name == "an" || name == "q") return at_head;
	return std::find(std::begin(tags), std::end(tags), name) != std::end(tags);
}

// Produce both halves before touching the project. Scintilla uses UTF-8 byte
// offsets, while timing is weighted by visible grapheme clusters.
inline const char *Prepare(std::string_view text, size_t pos, int start, int end,
                           agi::vfr::Framerate const& fps, int video_frames,
                           std::optional<int> frame, Plan& out, bool milliseconds = false) {
	if (!pos || pos >= text.size()) return "请把光标放在两段正文之间";
	if ((static_cast<unsigned char>(text[pos]) & 0xc0) == 0x80 ||
	    agi::IndexOfCharacter(text, agi::CharacterCount(text.substr(0, pos), agi::IGNORE_NONE)) != pos)
		return "请把光标移到完整字符之间";
	int const step = milliseconds ? 1 : 10;
	if (end - start < step * 2) return milliseconds ? "时长不足，两句各需至少 1 毫秒" : "时长不足，两句各需至少 10 毫秒";

	namespace dt = agi::ass::DialogueTokenType;
	std::string inherited;
	size_t offset = 0, block = std::string_view::npos;
	size_t left_end = pos, right_start = pos;
	bool at_head = true, has_tag = false, expect_name = false, has_comment = false;
	for (auto token : agi::ass::TokenizeDialogueBody(text)) {
		auto piece = text.substr(offset, token.length);
		size_t next = offset + token.length;
		if (expect_name && token.type != dt::TAG_NAME)
			return "标签不完整或含卡拉 OK，未拆句";
		switch (token.type) {
			case dt::OVR_BEGIN:
				block = offset;
				has_tag = has_comment = false;
				break;
			case dt::TAG_START:
				if (token.length != 1) return "标签格式异常，未拆句";
				expect_name = true;
				break;
			case dt::TAG_NAME:
				if (!expect_name || !Inheritable(piece, at_head))
					return "含定位、动画、绘图、卡拉 OK 或不支持的标签，请手动拆句";
				expect_name = false;
				has_tag = true;
				break;
			case dt::COMMENT:
				has_comment = true;
				break;
			case dt::OVR_END:
				if (block == std::string_view::npos || (has_comment && has_tag))
					return "标签块格式异常或混有注释，未拆句";
				if (block < pos && pos < next) return "请把光标移到标签之外";
				if (has_tag && next <= pos) inherited.append(text.substr(block, next - block));
				block = std::string_view::npos;
				break;
			case dt::TEXT:
				if (piece.find_first_of("{}\r\n\t") != std::string_view::npos)
					return "请先检查花括号或换行符";
				at_head = false;
				break;
			case dt::LINE_BREAK:
				// The lexer groups runs of \N, \n and \h. Consume only the
				// single line break at the cut, never an explicit hard space.
				if (offset < pos && pos < next && (pos - offset) % 2)
					return "请把光标移到换行符或硬空格之外";
				if (offset < pos && pos <= next && text[pos - 1] != 'h') left_end -= 2;
				if (offset <= pos && pos < next && text[pos + 1] != 'h') right_start += 2;
				if (offset <= pos && pos <= next && left_end != right_start && token.length > 2)
					return "切点有连续的换行符或硬空格，请先整理";
				at_head = false;
				break;
			case dt::ERROR:
			case dt::OPEN_PAREN:
			case dt::CLOSE_PAREN:
				return "含复杂排版或异常标签，请手动拆句";
		}
		offset = next;
	}
	if (block != std::string_view::npos || expect_name || offset != text.size())
		return "请检查标签是否完整";

	auto left = text.substr(0, left_end);
	auto right = text.substr(right_start);
	constexpr int ignore = agi::IGNORE_BLOCKS | agi::IGNORE_WHITESPACE;
	uint64_t a = agi::CharacterCount(left, ignore), b = agi::CharacterCount(right, ignore);
	if (!a || !b) return "切点两侧都需要正文";

	// Preserve the format's precision. The frame at the cut belongs to the
	// second cue, so the boundary must strictly follow the first visible frame.
	int lo = start + step, hi = end - step;
	int target = start + step * int(((end - start) / step * a + (a + b) / 2) / (a + b));
	if (frame && (!fps.IsLoaded() || video_frames <= 0))
		return "请先打开视频，暂停在前句最后一帧";
	if (fps.IsLoaded()) {
		auto [first, last] = studio::qc::display(start, end, fps, video_frames);
		if (first >= last) return "时长不足，两句各需至少显示一帧";
		if (frame) {
			if (*frame < first || *frame >= last)
				return "请停在本句范围内，并给后句至少留一帧";
			first = *frame;
			last = *frame + 1;
			target = (fps.TimeAtFrame(first, agi::vfr::END) + step / 2) / step * step;
		}
		lo = std::max(lo, fps.TimeAtFrame(first) / step * step + step);
		hi = std::min(hi, fps.TimeAtFrame(last) / step * step);
		if (lo > hi) return "在当前时间精度下无法拆出两个有效片段";
	}

	out.boundary = std::clamp(target, lo, hi);
	if (fps.IsLoaded() && (!studio::qc::display(start, out.boundary, fps, video_frames).count() ||
	                       !studio::qc::display(out.boundary, end, fps, video_frames).count()))
		return "切点两侧都需要可见帧";
	out.first = left;
	out.second = std::move(inherited);
	out.second.append(right);
	// Place the caret at the first text character, after all leading overrides.
	size_t p = 0;
	while (p < out.second.size() && out.second[p] == '{') {
		auto close = out.second.find('}', p);
		if (close == std::string::npos) return "请检查标签是否完整";
		p = close + 1;
	}
	out.caret = int(p);
	return nullptr;
}

} // namespace studio::split
