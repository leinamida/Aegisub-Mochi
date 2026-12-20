#include "studio_audio.h"
#include "command.h"
#include "../ass_dialogue.h"
#include "../ass_file.h"
#include "../async_video_provider.h"
#include "../audio_controller.h"
#include "../audio_karaoke.h"
#include "../audio_studio.h"
#include "../compat.h"
#include "../frame_main.h"
#include "../include/aegisub/context.h"
#include "../project.h"
#include "../selection_controller.h"
#include "../subs_controller.h"
#include "../text_selection_controller.h"
#include "../time_range.h"
#include "../timing_qc.h"
#include "../utils.h"
#include "../video_controller.h"

#include <libaegisub/audio/provider.h>
#include <libaegisub/character_count.h>
#include <libaegisub/fs.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <vector>

#include <wx/button.h>
#include <wx/choice.h>
#include <wx/dialog.h>
#include <wx/listbox.h>
#include <wx/sizer.h>
#include <wx/slider.h>
#include <wx/stattext.h>
#include <wx/stc/stc.h>
#include <wx/timer.h>

namespace {
using Context = agi::Context;
using Row = studio::qc::Row;
using Rows = std::vector<Row>;
using studio::qc::Kind;

wxString stamp(int t) { return to_wx(agi::Time(t).GetAssFormatted(true)); }
wxString number(int n) { return wxString::Format("%d", n); }
void hint(Context *c, const char *text) { c->frame->StatusTimeout(to_wx(text), 4400); }

bool allowed(Context *c) {
	auto *editor = c->textSelectionController->GetControl();
	if (editor && osx::ime::is_preedit(editor)) {
		hint(c, "请先确认或取消正在输入的文字");
		return false;
	}
	if ((c->karaoke && c->karaoke->IsEnabled()) ||
	    studio::audio::HasPending(c->audioController->GetTimingController())) {
		hint(c, "请先提交或复原手动打轴修改，并退出卡拉 OK 模式");
		return false;
	}
	if (!c->project->AudioProvider() || c->audioController->GetDuration() <= 0) {
		hint(c, "请先打开音频或带声音的视频");
		return false;
	}
	return true;
}

void stop(Context *c) {
	c->videoController->Stop();
	if (c->audioController->IsPlaying()) c->audioController->Stop();
}

bool uses_ms(Context *c) { return agi::fs::HasExtension(c->subsController->Filename(), "srt"); }

// Keep IDs and source values, never event pointers, across a modal event loop.
struct Session {
	Context *c;
	bool ms;
	std::string style;
	int layer, duration, frames;
	Rows rows;
	bool stale = false;
	std::vector<agi::signal::Connection> listeners;

	Session(Context *c, AssDialogue const& active)
	: c(c), ms(uses_ms(c)), style(active.Style.get()), layer(active.Layer),
	  duration(c->audioController->GetDuration()),
	  frames(c->project->VideoProvider() ? c->project->VideoProvider()->GetFrameCount() : 0) {
		if (frames) duration = std::min(duration, c->videoController->TimeAtFrame(frames));
		duration = std::min(duration, 35999994);
		for (auto const& line : c->ass->Events)
			if (!line.Comment && line.Style.get() == style) rows.push_back(read(line));
	}

	int round(int t) const { return ms ? agi::Time(t).GetMilliseconds() : int(agi::Time(t)); }
	Row read(AssDialogue const& line) const {
		auto value = [&](agi::Time t) { return ms ? t.GetMilliseconds() : int(t); };
		return {line.Id, line.Row, value(line.Start), value(line.End), line.Layer};
	}
	bool visible(int a, int b) const {
		return a >= 0 && b <= duration &&
		       studio::qc::validate(a, b, c->project->Timecodes(), frames) == Kind::Valid;
	}

	void watch(std::function<void()> disabled) {
		auto cancel = [this, disabled](auto const&...) {
			if (stale) return;
			stale = true;
			stop(c);
			disabled();
		};
		listeners = agi::signal::make_vector({
			c->ass->AddCommitListener(cancel),
			c->subsController->AddFileOpenListener(cancel),
			c->subsController->AddFileSaveListener(cancel),
			c->project->AddAudioProviderListener(cancel),
			c->project->AddVideoProviderListener(cancel),
			c->project->AddTimecodesListener(cancel)
		});
	}

	void apply(Rows const& proposed, const char *title) {
		if (stale || proposed.empty() || ms != uses_ms(c) || !allowed(c)) return;
		std::map<int, AssDialogue*> targets;
		size_t i = 0;
		for (auto &line : c->ass->Events) {
			if (line.Comment || line.Style.get() != style) continue;
			if (i >= rows.size() || rows[i++] != read(line)) return;
			targets.emplace(line.Id, &line);
		}
		if (i != rows.size()) return;
		bool changed = false;
		for (auto const& row : proposed) {
			auto it = targets.find(row.id);
			if (it == targets.end() || it->second->Layer != layer || !visible(row.start, row.end)) return;
			changed |= read(*it->second) != row;
		}
		if (!changed) { hint(c, "时间没有变化"); return; }
		for (auto const& row : proposed) {
			auto *line = targets.at(row.id);
			auto old = read(*line);
			if (old.start != row.start) line->Start = row.start;
			if (old.end != row.end) line->End = row.end;
		}
		c->ass->Commit(to_wx(title), AssFile::COMMIT_DIAG_TIME);
		c->frame->StatusTimeout(to_wx(title) + to_wx("    已应用，可一次撤销"), 3000);
	}
};

enum class Edge { Start, End, Seam };

// A bounded 5 ms RMS envelope, independent of display zoom or volume.
// Never infer an edge from an undecoded part of a cache or synthetic padding.
std::vector<int> find_pauses(agi::AudioProvider const& src, int at, Edge edge, wxString &reason) {
	int rate = src.GetSampleRate();
	if (src.GetChannels() != 1 || src.GetBytesPerSample() != 2 || src.AreSamplesFloat() ||
	    rate < 1000 || rate > 384000) {
		reason = to_wx("当前音轨没有可用的单声道采样。");
		return {};
	}
	constexpr int step = 5;
	int from = std::max(0, at - 560);
	int to = std::min<int64_t>(at + 560, src.GetNumSamples() * 1000 / rate);
	auto sample = [rate](int ms) { return int64_t(ms) * rate / 1000; };
	if (to - from < 150) {
		reason = to_wx("附近可用的音频太短，请手动调整。");
		return {};
	}
	if (sample(to) > src.GetDecodedSamples()) {
		reason = to_wx("这段声音还没解码完，请稍后重试。");
		return {};
	}
	std::vector<int16_t> pcm(sample(to) - sample(from));
	src.GetAudio(pcm.data(), sample(from), pcm.size());
	std::vector<double> levels;
	for (int p = from; p + step <= to; p += step) {
		auto a = sample(p) - sample(from), b = sample(p + step) - sample(from);
		double sum = 0;
		for (auto j = a; j < b; ++j) sum += double(pcm[j]) * pcm[j];
		levels.push_back(std::sqrt(sum / (b-a)));
	}
	auto sorted = levels;
	std::sort(sorted.begin(), sorted.end());
	// The 1.12-second window may contain just one short pause. Do not
	// estimate the background from voiced bins outside that pause.
	constexpr size_t min_quiet = 8; // 40 ms of uninterrupted quiet
	double floor = sorted[std::min(sorted.size()/12, min_quiet-1)];
	double loud = sorted[sorted.size()*9/10];
	reason = to_wx("附近没有清楚的强弱变化，保留原轴。可手动移近后重试。");
	if (loud < 110 || loud < 4 * floor) return {};
	double quiet = floor + (loud-floor) * .15;
	double voiced = floor + (loud-floor) * .35;
	auto sustained = [&](int pos, int dir) {
		int count = 0;
		for (int i = 0; i < 12; ++i, pos += dir)
			if (pos >= 0 && pos < int(levels.size()) && levels[pos] >= voiced) ++count;
		return count >= 7;
	};
	std::vector<int> candidates;
	for (int i = 0; i < int(levels.size()); ) {
		if (levels[i] > quiet) { ++i; continue; }
		int a = i++;
		while (i < int(levels.size()) && levels[i] <= quiet) ++i;
		if (size_t(i-a) < min_quiet) continue;
		if (edge != Edge::Start && !sustained(a-1,-1)) continue;
		if (edge != Edge::End && !sustained(i,1)) continue;
		if (edge == Edge::Seam && (i-a)*step > 400) continue;
		int pos = from + (edge == Edge::Start ? i*step : edge == Edge::End ? a*step : (a+i)*step/2);
		if (std::abs(pos-at) <= 350) candidates.push_back(pos);
	}
	std::stable_sort(candidates.begin(), candidates.end(),
	                 [at](int a, int b) { return std::abs(a-at) < std::abs(b-at); });
	return candidates;
}

std::optional<Row> next_line(Session const& s, Row here) {
	std::optional<Row> result;
	for (auto const& r : s.rows) {
		if (here.id == r.id || r.layer != here.layer) continue;
		if (r.start == here.start) return {};
		if (r.start > here.start && (!result || r.start < result->start)) result = r;
	}
	if (!result || result->layer != here.layer || result->end <= result->start ||
	    result->start < here.end || result->start-here.end > 100) return {};
	return result;
}

// Test every changed span against its neighbours, including a third cue
// sitting in the original gap. A shared edge is an explicit, two-row action.
Rows move_edge(Session const& s, Row here, std::optional<Row> next, Edge edge, int cut) {
	if (edge == Edge::Seam && !next) return {};
	Rows plan{here};
	if (edge == Edge::Start) plan.front().start = cut;
	else plan.front().end = cut;
	if (edge == Edge::Seam) {
		plan.push_back(*next);
		plan.back().start = cut;
	}
	if (plan.front() == here && (plan.size() == 1 || plan.back() == *next)) return {};
	for (auto const& p : plan)
		if (!s.visible(p.start,p.end)) return {};
	for (auto const& row : s.rows) {
		if (row.id == here.id || (plan.size() > 1 && row.id == next->id)) continue;
		if (row.layer != here.layer || row.end <= row.start) continue;
		int lo = edge == Edge::Start ? std::min(cut,here.start) : std::min(cut,here.end);
		int hi = edge == Edge::Start ? std::max(cut,here.start) :
		         std::max(cut,edge == Edge::Seam ? next->start : here.end);
		// A single edge may retreat out of a pre-existing overlap. Only
		// allow it when the result fully clears that neighbour. Keep the
		// swept-span check for extensions and all two-line operations.
		if (edge == Edge::Start && cut > here.start && row.end <= cut) continue;
		if (edge == Edge::End && cut < here.end && row.start >= cut) continue;
		if (row.start < hi && row.end > lo) return {};
		if (edge == Edge::Seam && row.start == next->start) return {};
	}
	return plan;
}

void breath(Session &s, Row here, bool joint = false) {
	auto *c = s.c;
	auto next = next_line(s, here);
	wxDialog d(c->parent, wxID_ANY, to_wx("智能气口吸附"));
	auto *layout = new wxBoxSizer(wxVERTICAL);
	auto field = [&](const wxString& value) {
		auto *t = new wxStaticText(&d, wxID_ANY, value, wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE);
		t->SetMinSize(d.FromDIP(wxSize(510,24)));
		layout->Add(t,0,wxEXPAND | wxLEFT | wxRIGHT | wxTOP,12);
		return t;
	};
	field(to_wx("第 ") + number(here.index+1) + to_wx(" 行    ·    在前后 350 毫秒内寻找停顿"));
	auto *mode = new wxChoice(&d, wxID_ANY);
	for (auto title : {"句首 · 起音", "句尾 · 收音", "与下句共用切点 · 停顿中间"}) mode->Append(to_wx(title));
	mode->SetSelection(joint ? 2 : 0);
	if (joint) mode->Disable();
	layout->Add(mode,0,wxEXPAND | wxLEFT | wxRIGHT | wxTOP,12);
	auto *list = new wxListBox(&d, wxID_ANY, wxDefaultPosition, d.FromDIP(wxSize(510,98)));
	layout->Add(list,1,wxEXPAND | wxLEFT | wxRIGHT | wxTOP,12);
	auto *note = field({});
	field(to_wx("依据响度估算，环境声可能干扰判断。试听后再应用。"));
	auto *buttons = new wxBoxSizer(wxHORIZONTAL);
	auto *orig = new wxButton(&d,wxID_ANY,to_wx("听原位置"));
	auto *hear = new wxButton(&d,wxID_ANY,to_wx("听候选"));
	auto *ok = new wxButton(&d,wxID_OK,to_wx("应用候选"));
	buttons->Add(orig,0,wxRIGHT,6);
	buttons->Add(hear);
	buttons->AddStretchSpacer();
	buttons->Add(new wxButton(&d,wxID_CANCEL,to_wx("取消")),0,wxRIGHT,6);
	buttons->Add(ok);
	layout->Add(buttons,0,wxEXPAND | wxALL,12);

	std::vector<Rows> choices;
	int anchor = here.start;
	auto valid = [&] {
		return !s.stale && list->GetSelection() >= 0 && list->GetSelection() < int(choices.size());
	};
	auto update = [&] {
		ok->Enable(valid());
		hear->Enable(valid());
	};
	auto selected = [&] {
		auto &row = choices.at(list->GetSelection()).front();
		return mode->GetSelection() == 0 ? row.start : row.end;
	};
	auto scan = [&] {
		if (s.stale) return;
		choices.clear();
		list->Clear();
		auto edge = static_cast<Edge>(mode->GetSelection());
		anchor = edge == Edge::Start ? here.start : here.end;
		orig->Enable(anchor >= 0 && anchor <= s.duration);
		if (edge == Edge::Seam && !next) {
			note->SetLabel(to_wx("需有同层同样式的下句，且无重叠、间隔不超过 100 毫秒。"));
			update();
			return;
		}
		int center = edge == Edge::Seam ? (here.end+next->start)/2 : anchor;
		wxString why;
		auto candidates = find_pauses(*c->project->AudioProvider(), center, edge, why);
		for (int pos : candidates) {
			int cut = s.round(pos);
			auto plan = move_edge(s,here,next,edge,cut);
			if (plan.empty()) continue;
			auto label = stamp(anchor);
			if (edge == Edge::Seam) label += " / " + stamp(next->start);
			label += to_wx("   →   ") + stamp(cut) + "   (" + (cut > anchor ? "+" : "") + number(cut-anchor) + " ms)";
			list->Append(label);
			choices.push_back(std::move(plan));
		}
		if (choices.empty()) {
			if (!candidates.empty()) why = to_wx("已对齐，或调整会造成重叠、越界或零帧。");
			note->SetLabel(why);
		}
		else {
			list->SetSelection(0);
			note->SetLabel(edge == Edge::Seam ? to_wx("同时更新前句尾与第 ") + number(next->index+1) + to_wx(" 行句首。") :
			               to_wx("只改当前边界。已按距离从近到远排列。"));
		}
		update();
	};
	auto listen = [&](int pos) { studio::audio::PlayBoundary(c,pos); };
	orig->Bind(wxEVT_BUTTON,[&](wxCommandEvent&) { if (!s.stale && orig->IsEnabled()) listen(anchor); });
	hear->Bind(wxEVT_BUTTON,[&](wxCommandEvent&) { if (valid()) listen(selected()); });
	mode->Bind(wxEVT_CHOICE,[&](wxCommandEvent&) { scan(); });
	list->Bind(wxEVT_LISTBOX,[&](wxCommandEvent&) { update(); });
	list->Bind(wxEVT_LISTBOX_DCLICK,[&](wxCommandEvent&) { if (valid()) listen(selected()); });
	d.Bind(wxEVT_CHAR_HOOK,[&](wxKeyEvent &e) {
		if (!e.GetModifiers() && e.GetKeyCode() == WXK_SPACE) {
			if (!e.IsAutoRepeat() && valid()) listen(selected());
		}
		else e.Skip();
	});
	s.watch([&] {
		for (wxWindow *w : std::vector<wxWindow*>{mode,list,orig,hear,ok}) w->Disable();
		note->SetLabel(to_wx("字幕或媒体已变化，请取消并重新打开。"));
	});
	d.SetSizer(layout);
	scan();
	if (joint && choices.empty()) {
		s.listeners.clear();
		hint(c, "没有可安全调整的气口，已保留原来的改动和切点");
		return;
	}
	layout->Fit(&d);
	d.CenterOnParent();
	list->SetFocus();
	int result = d.ShowModal();
	if (!s.stale) stop(c);
	s.listeners.clear();
	if (result == wxID_OK && valid()) s.apply(choices[list->GetSelection()],"智能气口吸附");
}

// One key may finish a line and open its successor. Rewind that entire key
// without touching the application's undo stack or changing the active row.
struct Take {
	struct Beat { size_t done; int open, at; };
	Rows completed;
	int open = -1;
	std::vector<Beat> beats;
};

wxString cue_text(AssDialogue const& line) {
	auto text = line.GetStrippedText();
	auto limit = agi::IndexOfCharacter(text, 72);
	auto out = wxString::FromUTF8(text.data(), limit);
	out.Replace("\\N", " ");
	out.Replace("\\n", " ");
	out.Replace("\t", " ");
	return out + (limit < text.size() ? to_wx("…") : wxString{});
}

void tap(Session &s) {
	auto *c = s.c;
	auto *audio = c->audioController.get();
	auto *video = c->videoController.get();
	auto const& selected = c->selectionController->GetSelectedSet();
	Rows queue, others;
	std::vector<wxString> captions;
	for (auto &line : c->ass->Events) {
		if (line.Comment || line.Style.get() != s.style || line.Layer != s.layer) continue;
		auto r = s.read(line);
		if (selected.count(&line)) {
			queue.push_back(r);
			captions.push_back(to_wx("第 ") + number(r.index+1) + to_wx(" 行   ") + cue_text(line));
		}
		else if (r.end > r.start) others.push_back(r);
	}
	if (queue.empty()) { hint(c, "请选中要打轴的对白行"); return; }
	int cursor = video->IsPlaying() || s.frames ? video->TimeAtFrame(video->GetFrameN()) :
	             audio->IsPlaying() ? audio->GetPlaybackPosition() : std::max(0,queue.front().start-1000);
	cursor = std::clamp(cursor,0,s.duration);
	stop(c);
	wxDialog d(c->parent, wxID_ANY, to_wx("边播边打"), wxDefaultPosition, wxDefaultSize,
	           wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
	auto *layout = new wxBoxSizer(wxVERTICAL);
	auto add = [&](auto *item, int prop = 0) { layout->Add(item, prop, wxEXPAND | wxTOP | wxLEFT | wxRIGHT, 10); };
	auto text = [&](wxString value) {
		auto *t = new wxStaticText(&d,wxID_ANY,value,wxDefaultPosition,wxDefaultSize,
		                           wxST_NO_AUTORESIZE | wxST_ELLIPSIZE_END);
		t->SetMinSize(d.FromDIP(wxSize(550,22)));
		add(t);
		return t;
	};
	auto *progress = text({});
	progress->SetFont(progress->GetFont().Bold());
	text(to_wx("P 播放 / 暂停     空格开句或换句     回车仅收尾     Delete 撤一拍     Esc 取消"));
	auto *clock = text({});
	auto *seek = new wxSlider(&d,wxID_ANY,cursor,0,s.duration);
	seek->SetName("mochi-tap-seek");
	add(seek);
	auto *comp = new wxBoxSizer(wxHORIZONTAL);
	auto *offset = new wxSlider(&d,wxID_ANY,120,0,400);
	offset->SetName("mochi-tap-offset");
	auto *amount = new wxStaticText(&d,wxID_ANY,{});
	amount->SetMinSize(d.FromDIP(wxSize(300,22)));
	comp->Add(amount,0,wxALIGN_CENTER_VERTICAL);
	comp->Add(offset,1,wxALIGN_CENTER_VERTICAL);
	add(comp);
	auto *list = new wxListBox(&d,wxID_ANY,wxDefaultPosition,d.FromDIP(wxSize(550,126)));
	add(list,1);
	for (auto &caption : captions) list->Append(caption);
	auto *message = text({});
	auto *buttons = new wxBoxSizer(wxHORIZONTAL);
	auto button = [&](wxBoxSizer *row, const char *name, int id = wxID_ANY) {
		auto *b = new wxButton(&d,id,to_wx(name));
		row->Add(b,0,wxRIGHT,4);
		return b;
	};
	auto *play = button(buttons,"播放 / 暂停");
	auto *beat = button(buttons,"开句 / 换句");
	auto *end = button(buttons,"仅收尾");
	auto *undo = button(buttons,"撤上一拍");
	add(buttons);
	auto *finish = new wxBoxSizer(wxHORIZONTAL);
	auto *hear = button(finish,"试听所选");
	auto *all = button(finish,"试听全部");
	finish->AddStretchSpacer();
	button(finish,"取消",wxID_CANCEL);
	auto *apply = button(finish,"应用时间",wxID_OK);
	add(finish);
	layout->AddSpacer(10);
	Take take;
	bool playing = false, preview = false;
	auto complete = [&] { return take.completed.size() == queue.size(); };
	auto show_clock = [&] {
		// Audition borrows the display, never the next tapping position.
		int shown = preview && audio->IsPlaying() ?
		            std::clamp(audio->GetPlaybackPosition(),0,s.duration) : cursor;
		seek->SetValue(shown);
		clock->SetLabel((preview ? to_wx("试听中") : playing ? to_wx("播放中") : to_wx("暂停")) +
		                "   " + stamp(shown) + " / " + stamp(s.duration) +
		                to_wx("    ·    左右键移动，播放时跳 2 秒，暂停时移 50 毫秒"));
	};
	auto show_offset = [&] {
		amount->SetLabel(to_wx("反应补偿    提前 ") + number(offset->GetValue()) + to_wx(" 毫秒（仅播放时）"));
	};
	auto controls = [&] {
		int n = list->GetSelection();
		hear->Enable(!s.stale && n >= 0 && n < int(take.completed.size()));
		all->Enable(!s.stale && complete());
		beat->Enable(!s.stale && !complete() && !preview);
		end->Enable(!s.stale && take.open >= 0 && !preview);
		undo->Enable(!s.stale && !take.beats.empty());
		apply->Enable(!s.stale && complete());
	};
	auto update = [&] {
		size_t n = take.completed.size();
		progress->SetLabel(to_wx("已完成 ") + number(n) + " / " + number(queue.size()) +
		                   to_wx("    ·    按表格顺序，仅当前样式和图层    ·    已排除 ") +
		                   number(selected.size()-queue.size()) + to_wx(" 行"));
		// Only the last two rows can change when adding or rewinding a beat.
		for (size_t i = n ? n-1 : 0; i < queue.size() && i <= n+1; ++i) {
			wxString prefix;
			if (i < n) prefix = stamp(take.completed[i].start) + to_wx(" → ") + stamp(take.completed[i].end) + "    ";
			else if (i == n && take.open >= 0) prefix = stamp(take.open) + to_wx(" → …    ");
			list->SetString(i,prefix + captions[i]);
		}
		list->SetSelection(std::min(n,queue.size()-1));
		message->SetLabel(complete() ? to_wx("已收尾。选一行试听或试听全部，确认后才写入字幕。") :
		                  take.open < 0 ? to_wx("按 P 播放，听到开口按空格。也可拖动进度条，暂停定位。") :
		                  to_wx("换句按空格。遇停顿按回车收尾，下一次空格另开一句。"));
		controls();
		show_clock();
	};
	auto now = [&] {
		if (playing && audio->IsPlaying())
			return std::clamp(audio->GetPlaybackPosition(),0,s.duration);
		return cursor;
	};
	auto pause = [&] {
		cursor = now();
		stop(c);
		playing = preview = false;
		show_clock();
		controls();
	};
	auto start = [&] {
		if (cursor >= s.duration) cursor = 0;
		if (s.frames) {
			video->JumpToTime(cursor, agi::vfr::EXACT);
			video->Play();
		}
		else audio->PlayToEnd(cursor);
		playing = audio->IsPlaying();
		if (!playing) message->SetLabel(to_wx("未能播放，请检查音频设备。"));
		show_clock();
	};
	auto toggle = [&] {
		if (s.stale) return;
		if (preview || playing) pause();
		else start();
	};
	auto move = [&](int to) {
		if (s.stale) return;
		bool resume = playing;
		pause();
		cursor = std::clamp(to,0,s.duration);
		if (resume && cursor < s.duration) start();
		else {
			if (s.frames) video->JumpToTime(cursor, agi::vfr::EXACT);
			show_clock();
		}
	};
	auto hit = [&](bool closeOnly) {
		if (s.stale || complete() || preview || (closeOnly && take.open < 0)) return;
		int at = s.round(std::max(0,now() - (playing ? offset->GetValue() : 0)));
		if (!s.ms && at > s.duration) at = s.duration / 10 * 10;
		auto index = take.completed.size();
		bool opening = !closeOnly && (take.open < 0 || index+1 < queue.size());
		if ((opening && at >= s.duration) ||
		    (take.open < 0 && index && at < take.completed.back().end)) {
			message->SetLabel(to_wx("请在上一句结束之后、媒体结束之前开句。"));
			return;
		}
		if (take.open >= 0) {
			if (!s.visible(take.open,at)) {
				message->SetLabel(to_wx("切点太早或没有可见帧，请稍后再按。"));
				return;
			}
			for (auto const& r : others) if (take.open < r.end && at > r.start) {
				message->SetLabel(to_wx("与未选的第 ") + number(r.index+1) + to_wx(" 行冲突。请重新定位或撤回上一拍。"));
				return;
			}
		}
		take.beats.push_back({index,take.open,at});
		if (take.open >= 0) {
			auto r = queue[index];
			r.start = take.open;
			r.end = at;
			take.completed.push_back(r);
		}
		take.open = opening ? at : -1;
		if (complete()) pause();
		update();
	};
	auto back = [&] {
		if (s.stale || take.beats.empty()) return;
		pause();
		auto b = take.beats.back();
		take.beats.pop_back();
		take.completed.resize(b.done);
		take.open = b.open;
		move(std::max(0,b.at-1000));
		update();
		message->SetLabel(to_wx("已撤回一拍并回退一秒，按 P 继续。"));
	};
	auto audition = [&](bool entire) {
		if (s.stale) return;
		if (preview) { pause(); return; }
		int n = list->GetSelection();
		if ((entire && !complete()) || (!entire && (n < 0 || n >= int(take.completed.size())))) return;
		pause();
		std::deque<std::pair<int,int>> parts;
		for (int i=0; i<int(take.completed.size()); ++i) {
			if (!entire && i != n) continue;
			auto const& r = take.completed[i];
			if (!parts.empty() && parts.back().second == r.start) parts.back().second = r.end;
			else parts.emplace_back(r.start,r.end);
		}
		audio->PlayReview(std::move(parts));
		preview = audio->IsPlaying();
		controls();
		show_clock();
	};
	play->Bind(wxEVT_BUTTON,[&](wxCommandEvent&) { toggle(); });
	beat->Bind(wxEVT_BUTTON,[&](wxCommandEvent&) { hit(false); });
	end->Bind(wxEVT_BUTTON,[&](wxCommandEvent&) { hit(true); });
	undo->Bind(wxEVT_BUTTON,[&](wxCommandEvent&) { back(); });
	hear->Bind(wxEVT_BUTTON,[&](wxCommandEvent&) { audition(false); });
	all->Bind(wxEVT_BUTTON,[&](wxCommandEvent&) { audition(true); });
	list->Bind(wxEVT_LISTBOX,[&](wxCommandEvent&) { controls(); });
	list->Bind(wxEVT_LISTBOX_DCLICK,[&](wxCommandEvent&) { audition(false); });
	seek->Bind(wxEVT_SLIDER,[&](wxCommandEvent&) { move(seek->GetValue()); });
	offset->Bind(wxEVT_SLIDER,[&](wxCommandEvent&) { show_offset(); });
	d.Bind(wxEVT_CHAR_HOOK,[&](wxKeyEvent &e) {
		int key = e.GetKeyCode();
		if (e.GetModifiers() != wxMOD_NONE || (key != 'P' && key != WXK_SPACE && key != WXK_RETURN &&
		    key != WXK_NUMPAD_ENTER && key != WXK_DELETE && key != WXK_BACK && key != WXK_LEFT && key != WXK_RIGHT)) {
			e.Skip();
			return;
		}
		if (s.stale || e.IsAutoRepeat()) return;
		if (key == 'P') toggle();
		else if (key == WXK_BACK || key == WXK_DELETE) back();
		else if (key == WXK_LEFT || key == WXK_RIGHT)
			move(now() + (key == WXK_LEFT ? -1 : 1) * (playing ? 2000 : 50));
		else hit(key != WXK_SPACE);
	});
	wxTimer timer(&d);
	d.Bind(wxEVT_TIMER,[&](wxTimerEvent&) {
		if (s.stale) return;
		if (playing) {
			cursor = now();
			if (!audio->IsPlaying() || (s.frames && !video->IsPlaying()) || cursor >= s.duration) pause();
			else show_clock();
		}
		if (preview) {
			if (!audio->IsPlaying()) pause();
			else show_clock();
		}
	},timer.GetId());
	s.watch([&] {
		timer.Stop();
		play->Disable();
		offset->Disable();
		seek->Disable();
		controls();
		message->SetLabel(to_wx("字幕或媒体已变化，本次打点已失效。请取消并重新打开。"));
	});
	update();
	show_offset();
	d.SetSizerAndFit(layout);
	d.CenterOnParent();
	list->SetFocus();
	timer.Start(50);
	int result = d.ShowModal();
	timer.Stop();
	if (!s.stale) stop(c);
	s.listeners.clear();
	if (result == wxID_OK && !s.stale && complete()) s.apply(take.completed,"边播边打");
}

struct StudioAudio final : cmd::Command {
	bool tapping;
	explicit StudioAudio(bool tapping) : tapping(tapping) {}
	CMD_NAME(tapping ? "studio/audio/tap" : "studio/audio/breath")
	wxString StrMenu(const Context *) const override {
		return to_wx(tapping ? "边播边打…" : "智能气口吸附…");
	}
	wxString StrDisplay(const Context *c) const override { return StrMenu(c); }
	wxString StrHelp() const override {
		return to_wx(tapping ? "按选区顺序边听边记录对白首尾，预览后统一提交" :
		                       "在句首、句尾或双句切点附近寻找停顿，试听后确认");
	}
	void operator()(Context *c) override {
		if (!allowed(c)) return;
		auto *active = c->selectionController->GetActiveLine();
		if (!active || active->Comment) { hint(c,"请先选择一行非注释对白"); return; }
		if (!tapping && c->selectionController->GetSelectedSet().size() != 1) {
			hint(c,"请单选一行对白，调整双句切点时选前一句");
			return;
		}
		Session session(c,*active);
		if (session.duration <= 0) { hint(c,"可用的媒体时长不足"); return; }
		if (tapping) tap(session);
		else {
			auto here = session.read(*active);
			if (here.end <= here.start) { hint(c,"请先给当前行设置大致的时间范围"); return; }
			stop(c);
			breath(session,here);
		}
	}
};
}

void RegisterStudioAudio() {
	cmd::reg(std::make_unique<StudioAudio>(false));
	cmd::reg(std::make_unique<StudioAudio>(true));
}

void ShowStudioJoint(agi::Context *c, int leftID, int rightID) {
	if (!allowed(c)) return;
	for (auto &line : c->ass->Events) {
		if (line.Id != leftID || line.Comment) continue;
		Session session(c,line);
		auto here = session.read(line);
		auto next = next_line(session,here);
		if (session.duration > 0 && here.start < here.end && next && next->id == rightID) {
			stop(c);
			breath(session,here,true);
			return;
		}
		break;
	}
	hint(c,"这两行不符合双句联动条件，已保留原来的改动和切点");
}
