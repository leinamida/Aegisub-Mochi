// Test only. All subtitles are synthetic.
#include "search_replace_engine.cpp"
#include "command/move_words.h"
#include <iostream>
static int count = 0;
static void verify(bool ok, std::string const& detail) {
	if (!ok) {
		std::cerr << "FAIL " << detail << "\n";
		std::exit(1);
	}
	std::cout << "PASS " << ++count << " " << detail << "\n";
}

int main() {
	agi::util::InitLocale();
	auto check = [](std::string input, std::string find, std::string replacement, bool regex,
	                std::string expected, size_t hits, size_t blocked = 0,
	                bool one = false, size_t start = 0, bool sensitive = false) {
		SearchReplaceSettings s{};
		s.field = SearchReplaceSettings::Field::TEXT;
		s.skip_tags = true;
		s.use_regex = regex;
		s.match_case = sensitive;
		s.find = find;
		s.replace_with = replacement;
		size_t skipped = 0;
		auto edits = ProtectedSearch(s).edits(input, start, skipped, one);
		auto result = apply_edits(input, edits);
		verify(edits.size() == hits && skipped == blocked && result == expected,
		       input + " => " + result + " count=" + std::to_string(edits.size()) +
		       " skipped=" + std::to_string(skipped));
	};
	for (bool regex : {false,true}) {
		check(R"({\fs20}20)","20","30",regex,R"({\fs20}30)",1);
		check(R"({\fs20}正文)","20","30",regex,R"({\fs20}正文)",0);
		check(R"(旧{\i1}书店)","旧书店","图书馆",regex,R"(旧{\i1}书店)",0,1);
		check(R"(旧{\i1}书店和旧书店)","旧书店","图书馆",regex,R"(旧{\i1}书店和图书馆)",1,1);
		check(R"({\i1}ABC{\b1}abc{abc})","abc","字",regex,R"({\i1}字{\b1}字{abc})",2);
		check(R"({\i1}ABC{\b1}abc{abc})","abc","字",regex,R"({\i1}ABC{\b1}字{abc})",1,0,false,0,true);
		check(R"({\p1}m 20 20 l 50 10{\p0}20)","20","30",regex,R"({\p1}m 20 20 l 50 10{\p0}30)",1);
		check(R"(先{\i1}20{\i0}20)","20","30",regex,R"(先{\i1}30{\i0}20)",1,0,true);
		check(R"(先{\i1}20{\i0}20)","20","30",regex,R"(先{\i1}20{\i0}30)",1,0,true,10);
		check("{\\fne\u0301}e\u0301","é","好",regex,"{\\fne\u0301}好",1);
		check("e{\\i1}\u0301","é","好",regex,"e{\\i1}\u0301",0,1);
		SearchReplaceSettings s{};
		s.use_regex = regex;
		s.find = "旧书店";
		size_t skipped = 0;
		std::string raw = R"({\b1}旧{\i1}书店)";
		auto hit = ProtectedSearch(s).edits(raw,0,skipped,true,true);
		verify(hit.size()==1 && hit[0].start==5 && hit[0].end==raw.size() && !skipped,
		       "find-only may highlight a word across tags");
	}
	check(R"({\fs20}20张{\fs30}30张)",R"((\d+)张)","$1本",true,R"({\fs20}20本{\fs30}30本)",2);
	check(R"({\fs20}20张{\fs30}30张)",R"((\d+)(?=张))","[$1]",true,R"({\fs20}[20]张{\fs30}[30]张)",2);
	check(R"(甲{\i1}乙)",R"((?<=甲)乙)","丙",true,R"(甲{\i1}丙)",1);
	check(R"({\i1}甲{\i0}乙{\i1})","^|$","#",true,R"({\i1}#甲{\i0}乙#{\i1})",2);
	check(R"({\fs20}甲{\b1}乙)",R"((?=.))","*",true,R"({\fs20}*甲{\b1}*乙)",2);
	check(R"({\fs20})","^","*",true,R"({\fs20})",0);
	check("","^","*",true,"*",1);
	check("aabb","a","",false,"bb",2);
	check("abc","abc","abcabc",false,"abcabc",1);
	check("abc","$", "!", true,"abc!",1);
	check("abc","$", "!", true,"abc",0,0,true,4);
	using studio::words::prepare;
	using studio::words::Plan;
	auto both = [](std::string a, std::string b, std::string moved, std::string expected_a,
	               std::string expected_b) {
		Plan p,q;
		auto err = prepare(a,b,a.size()-moved.size(),a.size(),true,p);
		verify(!err && p.source == expected_a && p.target == expected_b &&
		       p.target.substr(p.first,p.last - p.first) == moved, "down " + a);
		err = prepare(p.target,p.source,p.first,p.last,false,q);
		verify(!err && q.source == b && q.target == a &&
		       q.target.substr(q.first,q.last - q.first) == moved, "up " + b);
	};
	for (std::string tag : {"", R"({\blur3})", R"({\fnPingFang SC\fs50\blur3}{\i1})"}) {
		both(tag+"我觉得她明天",tag+"应该会来","明天",tag+"我觉得她",tag+"明天应该会来");
		both(tag+"0👨‍👩‍👧",tag+"ば","👨‍👩‍👧",tag+"0",tag+"👨‍👩‍👧ば");
		both(tag+"准备好了我们出发",tag+"你想找哪本书","我们出发",tag+"准备好了",tag+"我们出发你想找哪本书");
	}
	auto reject = [](std::string a, std::string b, size_t first, size_t last, bool next = true) {
		Plan plan;
		verify(prepare(a,b,first,last,next,plan) != nullptr, "reject " + a);
	};
	reject("123","456",0,3);
	reject("123","456",1,1);
	reject("123","456",1,2);
	reject("123","456",1,3,false);
	reject("123","456",2,4);
	reject("　12","456",3,5);
	reject("12 ","456",2,3);
	reject("123"," ",1,3);
	reject("甲乙","丙",4,6);
	reject("e\u0301A","B",1,4);
	reject("👨‍👩‍👧X","Y",4,19);
	reject("AB","\u0301中",1,2);
	reject(R"({\blur3}AB)",R"({\blur2}CD)",9,10);
	reject(R"({\blur3}AB)",R"({\blur3}CD)",0,9,false);
	for (std::string t : {R"({\p1})",R"({\k20})",R"({\pos(15,20)})",R"({\move(1,2,3,4)})",
	                      R"({\t(\i1)})",R"({\K20})",R"({note})",R"(a{\i1})",R"(a\N)",R"(a\h)"})
		reject(t+"AB",t+"CD",t.size()+1,t.size()+2);
	std::cout << "Native text checks complete " << count << "\n";
}
