#pragma once
#include "smart_split.h"

namespace studio::words {
struct Plan {
	std::string source, target;
	int first = 0, last = 0;
};

// Transfer text only between two runs with the same static formatting.
// Aegisub/Scintilla offsets are UTF-8 bytes, not code points or characters.
inline std::optional<size_t> prefix_size(std::string_view raw) {
	namespace dt = agi::ass::DialogueTokenType;
	size_t pos = 0, prefix = 0;
	bool body = false, block = false, expect_name = false, tag = false;
	for (auto tok : agi::ass::TokenizeDialogueBody(raw)) {
		auto part = raw.substr(pos, tok.length);
		pos += tok.length;
		if (expect_name && tok.type != dt::TAG_NAME) return {};
		switch (tok.type) {
			case dt::OVR_BEGIN:
				if (body || block) return {};
				block = true;
				tag = false;
				break;
			case dt::TAG_START:
				if (!block || tok.length != 1) return {};
				expect_name = true;
				break;
			case dt::TAG_NAME:
				if (!expect_name || !studio::split::Inheritable(part, true)) return {};
				tag = true;
				expect_name = false;
				break;
			case dt::ARG:
			case dt::WHITESPACE:
				if (!block || !tag) return {};
				break;
			case dt::OVR_END:
				if (!block || !tag) return {};
				block = false;
				prefix = pos;
				break;
			case dt::TEXT:
				if (block || part.find_first_of("{}\\\r\n\t") != std::string_view::npos) return {};
				body = true;
				break;
			default:
				return {};
		}
	}
	if (pos != raw.size() || block || !body) return {};
	return prefix;
}

inline bool boundary(std::string_view raw, size_t pos) {
	if (!pos || pos == raw.size()) return true;
	return pos < raw.size() && (static_cast<unsigned char>(raw[pos]) & 0xc0) != 0x80 &&
	       agi::IndexOfCharacter(raw, agi::CharacterCount(raw.substr(0, pos), agi::IGNORE_NONE)) == pos;
}

inline char const *prepare(std::string_view src, std::string_view dst, size_t first,
                           size_t last, bool next, Plan& out) {
	if (first >= last || last > src.size()) return next ? "请选中句尾文字" : "请选中句首文字";
	auto a = prefix_size(src), b = prefix_size(dst);
	if (!a || !b) return "只支持纯文本或带静态行首标签的单行正文";
	if (src.substr(0, *a) != dst.substr(0, *b)) return "两句的行首标签不同";
	if (first < *a) return "请只选正文，不要选中标签";
	if (next && last != src.size()) return "向下挪词时请选到句尾";
	if (!next && first != *a) return "向上挪词时请从正文开头选择";
	auto text = src.substr(*a);
	if (!boundary(text, first - *a) || !boundary(text, last - *a)) return "请选中完整字符";
	auto word = src.substr(first, last - first);
	auto remains = next ? src.substr(*a, first - *a) : src.substr(last);
	if (!agi::CharacterCount(word, agi::IGNORE_WHITESPACE)) return "不能只移动空格";
	if (!agi::CharacterCount(remains, agi::IGNORE_WHITESPACE)) return "挪词后原句需留有正文";
	if (!agi::CharacterCount(dst.substr(*b), agi::IGNORE_WHITESPACE)) return "目标行没有正文";
	out.source = src.substr(0, *a);
	out.source.append(remains);
	out.target = dst;
	size_t insertion = next ? *b : dst.size();
	out.target.insert(insertion, word);
	if (!boundary(std::string_view(out.target).substr(*b), next ? word.size() : insertion - *b))
		return "合并后字符边界会改变";
	out.first = int(insertion);
	out.last = int(insertion + word.size());
	return nullptr;
}
}
