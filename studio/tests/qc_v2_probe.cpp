// The python test runner injects the production Process implementation below.
#include "timing_qc.h"
#include "ass_dialogue.h"
#include "ass_file.h"
#include "compat.h"
#include <boost/range/algorithm/upper_bound.hpp>
#include <wx/msgdlg.h>
#include <iostream>
#include <stdexcept>

using namespace studio::qc;
using agi::vfr::Framerate;

struct Check { bool state=true; bool IsChecked() const {return state;} };
struct Slider { int GetValue() const {return 90;} };
struct ProjectStub {
	Framerate fps;
	const Framerate& Timecodes() const {return fps;}
	std::vector<int> keys{0,50,100};
	std::vector<int> const& Keyframes() const {return keys;}
	int frames=101;
	ProjectStub *VideoProvider() {return frames ? this : nullptr;}
	int GetFrameCount() const {return frames;}
};
struct FileStub {
	int commits=0;
	void Commit(wxString const&,int) {++commits;}
};
struct ContextStub {
	ProjectStub *project;
	FileStub *ass;
};
struct DialogTimingProcessor {
	Check yes, snap;
	Check *hasLeadIn=&yes, *hasLeadOut=&yes, *adjsEnable=&yes, *keysEnable=&snap;
	Slider slider, *adjacentBias=&slider;
	int leadIn=100, leadOut=350, adjGap=300, adjOverlap=50;
	int beforeStart=200, afterStart=150, beforeEnd=200, afterEnd=250;
	ProjectStub project;
	FileStub file;
	ContextStub context{&project,&file}, *c=&context;
	AssDialogue a,b,z;
	int d=0;
	wxString warning;
	void wxMessageBox(wxString const& m,wxString const&,int,int*) {warning=m;}
	std::vector<AssDialogue*> SortDialogues() {return {&a,&b,&z};}
	DialogTimingProcessor() {
		project.fps=Framerate(25.0);
		a.Row=0; b.Row=1; z.Row=2;
		a.Start=800; a.End=b.Start=1850; b.End=z.Start=2100; z.End=3200;
	}
	bool Process();
};

// INSERT_PROCESS

int count=0;
void check(bool result, char const* name) {
	if (!result) throw std::runtime_error(name);
	std::cout << "PASS " << name << '\n';
	++count;
}

int main() {
	DialogTimingProcessor t;
	check(!t.Process(), "snap of 6-frame caption down to 0 frames rejected");
	check(t.warning.Contains(to_wx("第 2 行")) && t.warning.Contains("0:00:01.98"), "warning names row and proposed time");
	check(t.a.Start==800 && t.a.End==1850 && t.b.Start==1850 && t.b.End==2100 &&
	       t.z.Start==2100 && t.z.End==3200 && t.file.commits==0, "atomic rejection leaves both neighbours and undo untouched");
	t.snap.state=false;
	check(t.Process() && t.file.commits==1 && t.a.Start==700 && t.z.End==3550, "retry without snap applies all safe edits once");
	check(t.b.Start==1850 && t.b.End==2100, "safe plan retains six-frame caption");
	DialogTimingProcessor v;
	v.yes.state=false;
	v.b.Start=2020; v.b.End=3200; v.z.Start=3200; v.z.End=3700;
	check(v.Process() && v.b.Start==1980 && v.file.commits==1, "safe snap still applies");
	DialogTimingProcessor short_line;
	short_line.snap.state=false;
	short_line.leadIn=0; short_line.leadOut=0;
	short_line.a.End=1050; short_line.b.Start=1000; short_line.b.End=1030; short_line.z.Start=1030;
	check(!short_line.Process() && !short_line.file.commits, "positive duration but no frame after adjacency rejected");
	DialogTimingProcessor noop;
	noop.yes.state=noop.snap.state=false;
	check(noop.Process() && !noop.file.commits, "no spurious undo");
	Framerate fps(25.0), unloaded;
	check(display(1850,2100,fps,101).count()==6,"reference six frames");
	check(validate(agi::Time(1005),agi::Time(1013),fps,101)==Kind::InvalidTime,"rounded to zero centiseconds");
	check(validate(1010,1030,fps,101)==Kind::Invisible,"positive duration without a frame");
	check(validate(1000,1010,fps,101)==Kind::Valid,"short caption can have a frame");
	check(validate(4000,4070,fps,100)==Kind::Invisible,"clip at video boundary");
	check(validate(1010,1030,unloaded,0)==Kind::Valid,"no invented frame rate");
	check(validate(2200,2190,unloaded,0)==Kind::InvalidTime,"negative without timecodes");

	std::vector<Row> rows{{6,5,2810,2830},{5,4,1960,2800},{4,3,1030,2000},{1,0,0,1000}};
	auto r=scan(rows,fps,300);
	check(r.size()==3,"three issues found in shuffled rows");
	check(r[0].kind==Kind::Gap && r[0].frame==25 && r[0].time==1000 && r[0].target.id==4 && r[0].ms==30,"first blank frame and row");
	check(r[1].kind==Kind::Overlap && r[1].frame==49 && r[1].target.id==5,"overlap at frame 49");
	check(r[2].kind==Kind::Invisible && r[2].target.id==6,"last row invisible");
	check(scan({{1,0,0,1010},{2,1,1040,2000}},fps,0).empty(),"30ms with no blank frame");
	check(scan({{1,0,0,1000},{2,1,1050,2000}},fps,0).empty(),"two blank frames not flagged as flash");
	check(scan({{1,0,0,1000},{2,1,1000,2000}},fps,0).empty(),"exact adjacency");
	check(scan({{1,0,0,2000},{2,1,1000,1300},{3,2,1360,1700}},fps,0).empty(),"nested lines do not create a false gap");
	auto nested=scan({{1,0,0,2000},{2,1,1000,1300},{3,2,1960,2100}},fps,0);
	check(nested.size()==1 && nested[0].previous.id==1 && nested[0].kind==Kind::Overlap,"outer overlap partner");
	auto tie=scan({{2,2,0,1000},{1,1,0,10}},fps,0);
	check(tie.size()==1 && tie[0].target.id==2,"same-start ties ordered by grid row");
	auto fallback=scan({{1,0,0,100},{2,1,120,240},{3,2,220,430},{4,3,600,600}},unloaded,0);
	check(fallback.size()==3 && fallback[0].frame==-1 && fallback[0].ms==20 &&
	      fallback[1].kind==Kind::Overlap && fallback[2].kind==Kind::InvalidTime,"millisecond mode and untimed row");
	Framerate variable{0, 42, 84, 160, 170, 240};
	auto vfr=scan({{1,0,0,160},{2,1,170,280}},variable,6);
	check(vfr.size()==1 && vfr[0].frame==3 && vfr[0].time==160, "variable frame durations");
	check(scan({},unloaded,0).empty(),"empty project");
	std::vector<Row> rehearsal{{1,0,5000,7000},{2,1,7040,9440},{3,2,9400,12000}};
	auto pair = scan(rehearsal,fps,300);
	check(pair.size()==2 && pair[0].frame==175 && pair[1].frame==235,"both practice defects");
	for (auto choice : {Align::PreviousEnd, Align::NextStart, Align::Midpoint}) {
		auto version = rehearsal;
		auto gap = plan(pair[0],choice,version,fps,300);
		int expected = choice == Align::PreviousEnd ? 7040 : choice == Align::NextStart ? 7000 : 7020;
		check(gap && gap.cut==expected,"gap resolves to selected cut");
		version[0].end = version[1].start = gap.cut;
		auto left = scan(version,fps,300);
		check(left.size()==1 && left[0].kind==Kind::Overlap,"rescan preserves independent overlap");
		auto overlap = plan(left[0],choice,version,fps,300);
		expected = choice == Align::PreviousEnd ? 9400 : choice == Align::NextStart ? 9440 : 9420;
		check(overlap && overlap.cut==expected,"overlap resolves to selected cut");
		version[1].end = version[2].start = overlap.cut;
		check(scan(version,fps,300).empty(),"accepted pair no longer flashes");
		check(!plan(pair[0],choice,version,fps,300),"stale issue cannot be replayed");
	}
	check(!plan(pair[0],Align::Midpoint,rehearsal,unloaded,0),"no invented FPS for auto-fix");
	check(!plan(r[2],Align::Midpoint,rows,fps,300),"standalone zero-frame line needs manual timing");
	auto blocked = rehearsal;
	blocked[1].layer = 1;
	check(!plan(scan(blocked,fps,300).front(),Align::Midpoint,blocked,fps,300),"different layers protected");
	blocked = rehearsal;
	blocked.push_back({4,3,6980,7030});
	check(!plan(pair[0],Align::Midpoint,blocked,fps,300),"third line at seam protected");
	blocked = {{1,0,0,1040},{2,1,1000,1070}};
	auto short_pair = scan(blocked,fps,300);
	check(short_pair.size()==1 && short_pair[0].kind==Kind::Overlap,"short pair overlaps one frame");
	blocked[1].end = 1050;
	check(!plan(short_pair[0],Align::Midpoint,blocked,fps,300),"changed end invalidates repair");
	blocked = {{1,0,990,1040},{2,1,1000,2000}};
	auto single = scan(blocked,fps,300).at(0);
	check(!plan(single,Align::PreviousEnd,blocked,fps,300),"shrinking first line to zero frames rejected");
	check(plan(single,Align::NextStart,blocked,fps,300).cut==1040,"safe alternative for short line");
	blocked = {{1,0,0,160},{2,1,170,280}};
	auto variable_cut = plan(vfr[0],Align::Midpoint,blocked,variable,6);
	check(variable_cut && variable_cut.cut==170,"VFR midpoint uses ASS precision before validation");
	Framerate slow{0,2000,4000};
	check(display(0,1000,slow,3).count()==1 && validate(0,1,slow,3)==Kind::Valid,
	      "sub-1 fps timecodes preserve frame zero");
	check(validate(1,1000,slow,3)==Kind::Invisible && !display(0,1000,unloaded,0).count(),
	      "a later start or absent timecodes cannot create frame zero");
	agi::Time srtEnd("00:00:01,004");
	check(int(srtEnd)==1000 && srtEnd.GetMilliseconds()==1004,
	      "SRT can read exact milliseconds without changing ASS rounding");
	std::vector<Row> srt{{1,0,0,srtEnd.GetMilliseconds()},{2,1,1040,2000}};
	check(scan(srt,fps,300).empty(),"no gap when an SRT line still occupies frame 25");
	srt[1].start=1043;
	auto exact=scan(srt,fps,300);
	check(exact.size()==1 && exact[0].frame==26,"SRT blank falls at the actual millisecond frame");
	auto exact_cut=plan(exact[0],Align::Midpoint,srt,fps,300,true);
	check(exact_cut && exact_cut.cut==1023 &&
	      plan(exact[0],Align::PreviousEnd,srt,fps,300,true).cut==1043 &&
	      plan(exact[0],Align::NextStart,srt,fps,300,true).cut==1004,
	      "SRT midpoint and endpoints preserve milliseconds");
	srt[0].end=srt[1].start=exact_cut.cut;
	check(scan(srt,fps,300).empty(),"millisecond repair leaves no frame gap");
	std::cout << "QC CHECKS COMPLETE " << count << '\n';
}
