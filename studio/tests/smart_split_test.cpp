// Native split logic against Aegisub's lexer, character counter and VFR conversion.
// The vertical bar marks the byte position returned by Scintilla.
#include "command/smart_split.h"

#include <cassert>
#include <iostream>

using studio::split::Plan;
using studio::split::Prepare;
using agi::vfr::Framerate;

static int cases = 0;

Plan check(std::string marked, int expected_ms, int start = 0, int end = 3200,
           Framerate const& fps = Framerate(), int frames = 0,
           std::optional<int> frame = std::nullopt, bool ms = false) {
	auto pos = marked.find('|');
	assert(pos != std::string::npos);
	marked.erase(pos, 1);
	Plan q;
	auto error = Prepare(marked, pos, start, end, fps, frames, frame, q, ms);
	if ((expected_ms < 0) != bool(error) || (!error && q.boundary != expected_ms)) {
		std::cerr << "case " << cases + 1 << " failed: " << marked << " at byte " << pos
		          << " expected " << expected_ms << ", got " << (error ? error : std::to_string(q.boundary)) << "\n";
		std::abort();
	}
	++cases;
	return q;
}

int main() {
	auto basic = check(R"({\blur3}准备好了|我们出发)", 1600);
	assert(basic.first == R"({\blur3}准备好了)" && basic.second == R"({\blur3}我们出发)" && basic.caret == 8);
	check("A|你好日", 800);
	check("A|😀", 1600);
	check("👨‍👩‍👧|中", 1600);
	check("ば|中", 1600);
	check("ま|あ", 1610, 0, 3210);
	check("甲|乙", 1500, 1000, 2000);
	auto runs = check(R"({\an8\blur2\fnNoto Sans JP\fs40}甲{\b1\c&H33FFAA&}乙|丙{\b0}丁)", 1600);
	assert(runs.second == R"({\an8\blur2\fnNoto Sans JP\fs40}{\b1\c&H33FFAA&}丙{\b0}丁)");
	assert(runs.caret == int(runs.second.find("丙")));
	auto reset = check(R"({\i1}天{\rDefault\fs+2}气|很好)", 1600);
	assert(reset.second == R"({\i1}{\rDefault\fs+2}很好)");
	auto note = check(R"({译注}{\1c&HFF00FF&}A|{\i1}B)", 1600);
	assert(note.second == R"({\1c&HFF00FF&}{\i1}B)" && note.caret == int(note.second.size()) - 1);
	auto gap = check(R"({\blur3}A \h|　中)", 1600);
	assert(gap.first == R"({\blur3}A \h)" && gap.second == R"({\blur3}　中)");
	auto br1 = check(R"(A\N|B)", 1600);
	auto br2 = check(R"(A|\nB)", 1600);
	assert(br1.first == "A" && br1.second == "B" && br2.first == "A" && br2.second == "B");
	auto br3 = check(R"(A\N|B\N\hC)", 1000, 0, 3000);
	assert(br3.first == "A" && br3.second == R"(B\N\hC)");
	check(R"(A\hB|中)", 2000, 0, 3000);
	check(R"({\blur3}A|BBBB)", 10, 0, 20);

	for (auto s : {"|A", "A|", " |B", "A|　", R"(A|\h)", R"({\blur3}|B)", R"(A|{note})",
	               "e|́", "👩|‍💻", "A\xE6|\x97\xA5", R"(A\|NB)", R"(A\|hB)",
	               R"(A\N|\NB)", R"(A\h\N|B)", R"(A{\bl|ur3}B)", R"(A{n|ote}B)", R"(A|B{\i1)",
	               R"(A{\blur3{|bad}}B)", R"(A|B})", R"(A{\fnFoo{\i1}}|B)", R"(A{foo\i1}|B)",
	               R"({\move(0,0,5,6)}A|B)", R"(A|B{\t(\i1)})", R"({\fad(200,300)}A|B)",
	               R"({\pos(1,2)}A|B)", R"({\p1}m 0 0| l 1 2)", R"(A|{\k10}B)", R"({\K70}A|B)",
	               R"(A|{\an8}B)", R"({\unknown}A|B)", R"({\\blur3}A|B)"})
		check(s, -1);
	check("A|B", -1, 0, 10);
	check("A|B", -1, 0, 0);
	check("A|B", -1, 100, 20);
	check("A|B", -1, 0, 200, Framerate(), 0, 1);

	Framerate cfr(25.0);
	check("A|B", 980, 0, 2000, cfr, 100, 24);
	check("A|B", -1, 1000, 2000, cfr, 100, 24);
	check("A|B", -1, 0, 2000, cfr, 100, 49);
	check("A|B", -1, 0, 2000, cfr, 25, 24);
	check("A|B", -1, 0, 30, cfr, 100);
	check("A|B", -1, 20, 80, cfr, 100);
	check("A|B", 60, 20, 90, cfr, 100, 1);
	check("A|B", 40, 0, 2000, cfr, 2);
	check("ABCDEFGHI|J", 40, 0, 80, cfr, 100);
	Framerate vfr{0, 33, 101, 132, 211, 350};
	check("A|B", 70, 0, 300, vfr, 6, 1);
	check("A|B", 120, 0, 300, vfr, 6, 2);
	check("A|B", 170, 0, 300, vfr, 6, 3);
	check("A|B", -1, 0, 300, vfr, 6, 4);
	check("A|B", -1, 0, 300, Framerate{0, 11, 14, 73}, 4, 1);
	check("A|B", -1, 0, 300, Framerate{0, 33, 33, 73}, 4, 1);

	// The first frame starts at 1040, not 1000. Do not round SRT input.
	check("A|BCDEFGHIJKL", 1041, 1001, 1450, cfr, 100, {}, true);
	check("A|B", -1, 1001, 1080, cfr, 100, {}, true);
	check("A|B", 1021, 1000, 1041, cfr, 100, {}, true);
	check("A|B", -1, 1001, 1450, cfr, 100, 25, true);
	check("A|B", 1060, 1001, 1450, cfr, 100, 26, true);
	check("A|B", 13, 0, 300, Framerate{0, 11, 14, 73}, 4, 1, true);
	check("A|B", -1, 0, 300, Framerate{0, 33, 33, 73}, 4, 1, true);
	check("A|B", 334, 303, 364, Framerate(), 0, {}, true);
	check("A|B", -1, 1001, 1450, cfr, 27, {}, true);
	check("A|B", -1, 1000, 1001, Framerate(), 0, {}, true);
	std::cout << cases << " split cases passed\n";
}
