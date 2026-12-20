// Copyright (c) 2005-2010, Niels Martin Hansen
// Copyright (c) 2005-2010, Rodrigo Braz Monteiro
// Copyright (c) 2010, Amar Takhar
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//   * Redistributions of source code must retain the above copyright notice,
//	 this list of conditions and the following disclaimer.
//   * Redistributions in binary form must reproduce the above copyright notice,
//	 this list of conditions and the following disclaimer in the documentation
//	 and/or other materials provided with the distribution.
//   * Neither the name of the Aegisub Group nor the names of its contributors
//	 may be used to endorse or promote products derived from this software
//	 without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
// Aegisub Project http://www.aegisub.org/

#include "command.h"

#include "../ass_dialogue.h"
#include "../ass_file.h"
#include "../async_video_provider.h"
#include "../audio_controller.h"
#include "../audio_karaoke.h"
#include "../audio_studio.h"
#include "../audio_timing.h"
#include "../compat.h"
#include "../dialogs.h"
#include "../frame_main.h"
#include "../include/aegisub/context.h"
#include "../libresrc/libresrc.h"
#include "../options.h"
#include "../project.h"
#include "../selection_controller.h"
#include "../subs_controller.h"
#include "../text_selection_controller.h"
#include "../timing_qc.h"
#include "../utils.h"
#include "../video_controller.h"

#include <libaegisub/fs.h>
#include <algorithm>
#include <map>
#include <set>
#include <tuple>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/dialog.h>
#include <wx/listbox.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/stc/stc.h>

namespace {
using cmd::Command;

namespace qc = studio::qc;

// A decision belongs to the two edges at this seam. Repairing the opposite
// end of either line should not reopen it. For single-line issues ms stores
// duration, so both endpoints still participate in the key.
auto issue_key(qc::Issue const& issue) {
	auto const& a = issue.previous;
	auto const& b = issue.target;
	return std::make_tuple(issue.kind, a.id, a.layer, a.end, b.id, b.layer, b.start, issue.ms, issue.frame);
}

struct QcSession {
	std::set<decltype(issue_key(qc::Issue{}))> ignored;
	agi::signal::Connection opened, timecodes;
	explicit QcSession(agi::Context *c)
	: opened(c->subsController->AddFileOpenListener([this] { ignored.clear(); }))
	, timecodes(c->project->AddTimecodesListener([this] { ignored.clear(); })) { }
};

QcSession& qc_session(agi::Context *c) {
	static std::map<FrameMain*, QcSession> sessions;
	auto [it, added] = sessions.try_emplace(c->frame, c);
	if (added) {
		c->frame->Bind(wxEVT_DESTROY, [frame = c->frame](wxWindowDestroyEvent& e) {
			if (e.GetWindow() == frame) sessions.erase(frame);
			e.Skip();
		});
	}
	return it->second;
}

wxString describe_issue(qc::Issue const& issue, bool timed, bool milliseconds) {
	wxString label = to_wx(agi::Time(issue.time).GetAssFormatted(milliseconds)) + to_wx("    第 ");
	if (issue.previous.index >= 0) label << issue.previous.index + 1 << to_wx(" → ");
	label << issue.target.index + 1 << to_wx(" 行    ");
	switch (issue.kind) {
		case qc::Kind::Gap: label << to_wx(timed ? "空 1 帧" : "短间隔"); break;
		case qc::Kind::Overlap: label << to_wx(timed ? "重叠 1 帧" : "短重叠"); break;
		case qc::Kind::InvalidTime: label << to_wx("时长非正"); break;
		case qc::Kind::Invisible: label << to_wx("显示 0 帧"); break;
		default: break;
	}
	label << to_wx("  ·  ") << issue.ms << " ms";
	if (issue.frame >= 0) label << to_wx("  ·  第 ") << issue.frame << to_wx(" 帧");
	return label;
}

bool qc_ready(agi::Context *c) {
	auto *editor = c->textSelectionController->GetControl();
	if (editor && osx::ime::is_preedit(editor)) {
		c->frame->StatusTimeout(to_wx("请先完成选词或取消正在输入的文字"), 2500);
		return false;
	}
	if (studio::audio::HasPending(c->audioController->GetTimingController()) ||
	    (!OPT_GET("Audio/Auto/Commit")->GetBool() && c->karaoke && c->karaoke->IsEnabled())) {
		c->frame->StatusTimeout(to_wx("请先提交或复原手动打轴修改，并退出手动卡拉 OK 模式"), 4000);
		return false;
	}
	return true;
}

bool srt_timing(agi::Context *c) {
	return agi::fs::HasExtension(c->subsController->Filename(), "srt");
}

qc::Row qc_row(AssDialogue const& l, bool milliseconds) {
	auto value = [milliseconds](agi::Time t) { return milliseconds ? t.GetMilliseconds() : int(t); };
	return {l.Id, l.Row, value(l.Start), value(l.End), l.Layer};
}

std::vector<qc::Row> style_rows(agi::Context *c, std::string const& style) {
	std::vector<qc::Row> rows;
	bool milliseconds = srt_timing(c);
	for (auto const& line : c->ass->Events)
		if (!line.Comment && line.Style.get() == style) rows.push_back(qc_row(line, milliseconds));
	return rows;
}

AssDialogue *resolve(agi::Context *c, qc::Row const& row, std::string const& style) {
	bool milliseconds = srt_timing(c);
	for (auto& line : c->ass->Events)
		if (!line.Comment && line.Style.get() == style && qc_row(line, milliseconds) == row) return &line;
	return nullptr;
}

void locate(agi::Context *c, AssDialogue *line, qc::Issue const& issue) {
	c->videoController->Stop();
	if (c->audioController->IsPlaying()) c->audioController->Stop();
	c->selectionController->SetSelectionAndActive({line}, line);
	if (c->project->VideoProvider()) {
		if (issue.frame >= 0) c->videoController->JumpToFrame(issue.frame);
		else c->videoController->JumpToTime(issue.time);
	}
}

// Selection, audition and navigation are read-only. Only the explicit repair
// button writes timings, and both edges belong to one ordinary undo step.
int choose_issue(agi::Context *c, std::vector<qc::Issue>& issues, int first,
                 QcSession& session, std::string const& style, int frame_count) {
	auto const& fps = c->project->Timecodes();
	bool timed = fps.IsLoaded();
	bool milliseconds = srt_timing(c);
	auto rows = style_rows(c, style);
	std::vector<qc::Issue> history;
	auto const description = to_wx("修复闪帧切点");
	wxDialog d(c->parent, wxID_ANY, to_wx("智能闪帧检查"), wxDefaultPosition, wxDefaultSize,
	           wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
	auto *layout = new wxBoxSizer(wxVERTICAL);
	auto *heading = new wxStaticText(&d, wxID_ANY, to_wx("样式  ") + to_wx(style) +
		to_wx(timed ? "    ·    按当前时间码检查" : "    ·    无时间码，按 100 毫秒以内的间隔和重叠提示"));
	layout->Add(heading, 0, wxEXPAND | wxALL, 12);
	auto *box = new wxListBox(&d, wxID_ANY, wxDefaultPosition, wxSize(640, 250), 0, nullptr,
	                          wxLB_SINGLE | wxLB_HSCROLL);
	layout->Add(box, 1, wxEXPAND | wxLEFT | wxRIGHT, 12);
	auto *summary = new wxStaticText(&d, wxID_ANY, " ", wxDefaultPosition,
	                                 wxDefaultSize, wxST_NO_AUTORESIZE);
	layout->Add(summary, 0, wxEXPAND | wxALL, 12);
	auto *repairs = new wxBoxSizer(wxHORIZONTAL);
	auto *method = new wxChoice(&d, wxID_ANY);
	method->Append(to_wx("前句结束对齐后句开始"));
	method->Append(to_wx("后句开始对齐前句结束"));
	method->Append(to_wx("两句取中点"));
	method->SetSelection(2);
	auto *repair = new wxButton(&d, wxID_ANY, to_wx("修复并跳下一处"));
	auto *undo = new wxButton(&d, wxID_ANY, to_wx("撤销修复"));
	repairs->Add(method, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
	repairs->Add(repair, 0, wxALIGN_CENTER_VERTICAL);
	repairs->AddStretchSpacer();
	repairs->Add(undo, 0, wxALIGN_CENTER_VERTICAL);
	layout->Add(repairs, 0, wxEXPAND | wxLEFT | wxRIGHT, 12);
	auto *preview = new wxStaticText(&d, wxID_ANY, " ", wxDefaultPosition,
	                                 wxDefaultSize, wxST_NO_AUTORESIZE);
	layout->Add(preview, 0, wxEXPAND | wxALL, 12);
	auto *buttons = new wxBoxSizer(wxHORIZONTAL);
	auto *play = new wxButton(&d, wxID_ANY, to_wx("试听此处"));
	auto *ignore = new wxButton(&d, wxID_ANY, to_wx("暂时忽略"));
	auto *cancel = new wxButton(&d, wxID_CANCEL, to_wx("关闭"));
	auto *go = new wxButton(&d, wxID_OK, to_wx("定位"));
	buttons->Add(play, 0, wxRIGHT, 6);
	buttons->Add(ignore);
	buttons->AddStretchSpacer();
	buttons->Add(cancel, 0, wxRIGHT, 6);
	buttons->Add(go);
	layout->Add(buttons, 0, wxEXPAND | wxBOTTOM | wxLEFT | wxRIGHT, 12);
	go->SetDefault();
	// If another command, file load or media change invalidates the modal
	// snapshot, never apply it or undo the unrelated edit.
	bool stale = false;
	auto invalidate = [&] {
		stale = true;
		for (auto *b : {play, ignore, repair, go, undo}) b->Disable();
		preview->SetLabel(to_wx("字幕或时间码有变化，请关闭清单后重新检查。"));
	};
	agi::signal::Connection changed(c->ass->AddCommitListener([&] { invalidate(); }));
	agi::signal::Connection tc(c->project->AddTimecodesListener([&] { invalidate(); }));
	agi::signal::Connection vp(c->project->AddVideoProviderListener([&] { invalidate(); }));
	auto valid = [&](int n) { return !stale && n >= 0 && n < int(issues.size()); };
	auto ignored = [&](int i) { return session.ignored.contains(issue_key(issues[i])); };
	auto label = [&](int i) {
		return (ignored(i) ? to_wx("已忽略   ") : wxString{}) + describe_issue(issues[i], timed, milliseconds);
	};
	auto plan = [&](int n) -> qc::Repair {
		if (ignored(n)) return {0, "已忽略此处，恢复检查后可修复。"};
		if (c->karaoke && c->karaoke->IsEnabled()) return {0, "请先退出卡拉 OK 模式再修复。"};
		return qc::plan(issues[n], static_cast<qc::Align>(method->GetSelection()), rows, fps, frame_count, milliseconds);
	};
	auto can_undo = [&] {
		return !stale && !history.empty() && c->subsController->GetUndoDescription() == description;
	};
	auto update = [&] {
		if (stale) return;
		int n = box->GetSelection();
		play->Enable(valid(n) && c->project->AudioProvider());
		ignore->Enable(valid(n));
		go->Enable(valid(n));
		undo->Enable(can_undo());
		ignore->SetLabel(to_wx(valid(n) && ignored(n) ? "恢复检查" : "暂时忽略"));
		int count = 0;
		for (auto const& item : issues) count += session.ignored.contains(issue_key(item));
		wxString status;
		status << to_wx("待查 ") << int(issues.size()) - count << to_wx(" 处    ·    已忽略 ") << count
		       << to_wx(" 处    ·    本次已修复 ") << int(history.size()) << to_wx(" 处");
		summary->SetLabel(status);
		auto change = valid(n) ? plan(n) : qc::Repair{0, "当前样式检查完成，可以关闭清单。"};
		repair->Enable(bool(change));
		method->Enable(valid(n) && timed && !ignored(n) && issues[n].previous.index >= 0);
		if (!change) preview->SetLabel(to_wx(change.reason));
		else {
			auto stamp = [milliseconds](int t) { return to_wx(agi::Time(t).GetAssFormatted(milliseconds)); };
			preview->SetLabel(to_wx("前句尾 ") + stamp(issues[n].previous.end) +
			                  to_wx("   后句首 ") + stamp(issues[n].target.start) +
			                  to_wx("    →    共同切点 ") + stamp(change.cut));
		}
		d.Layout();
	};
	auto populate = [&](int n) {
		wxArrayString labels;
		for (int i = 0; i < int(issues.size()); ++i) labels.Add(label(i));
		box->Set(labels);
		if (valid(n)) box->SetSelection(n);
		update();
	};
	populate(first);
	auto rescan = [&](qc::Issue const& old, bool reverting) {
		rows = style_rows(c, style);
		issues = qc::scan(rows, fps, frame_count);
		int next = -1;
		for (int i = 0; i < int(issues.size()); ++i) {
			if (ignored(i)) continue;
			if (next < 0) next = i;
			if ((reverting && issue_key(issues[i]) == issue_key(old)) ||
			    (!reverting && issues[i].time >= old.time)) { next = i; break; }
		}
		populate(std::max(0, next));
		auto const& target = next >= 0 ? issues[next] : old;
		auto const& row = target.previous.index >= 0 ? target.previous : target.target;
		if (auto *line = resolve(c, row, style)) locate(c, line, target);
	};
	repair->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
		int n = box->GetSelection();
		if (!valid(n) || !qc_ready(c)) return;
		if (srt_timing(c) != milliseconds || style_rows(c, style) != rows) { invalidate(); return; }
		auto change = plan(n);
		if (!change) { update(); return; }
		auto issue = issues[n];
		auto *a = resolve(c, issue.previous, style);
		auto *b = resolve(c, issue.target, style);
		if (!a || !b) { invalidate(); return; }
		locate(c, a, issue);
		if (stale) return;
		a->End = b->Start = change.cut;
		changed.Block();
		c->ass->Commit(description, AssFile::COMMIT_DIAG_TIME);
		changed.Unblock();
		history.push_back(issue);
		rescan(issue, false);
	});
	auto undo_repair = [&] {
		if (!can_undo() || !qc_ready(c)) return;
		auto issue = history.back();
		changed.Block();
		c->subsController->Undo();
		changed.Unblock();
		history.pop_back();
		rescan(issue, true);
	};
	undo->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) { undo_repair(); });
	d.Bind(wxEVT_CHAR_HOOK, [&](wxKeyEvent& e) {
		if (e.GetModifiers() == wxMOD_CMD && e.GetKeyCode() == 'Z') undo_repair();
		else e.Skip();
	});
	method->Bind(wxEVT_CHOICE, [&](wxCommandEvent&) { update(); });
	box->Bind(wxEVT_LISTBOX, [&](wxCommandEvent&) { update(); });
	box->Bind(wxEVT_LISTBOX_DCLICK, [&](wxCommandEvent&) {
		if (valid(box->GetSelection())) d.EndModal(wxID_OK);
	});
	play->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
		int n = box->GetSelection();
		if (valid(n)) studio::audio::PlayBoundary(c, issues[n].time);
	});
	ignore->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
		int n = box->GetSelection();
		if (!valid(n)) return;
		auto key = issue_key(issues[n]);
		if (!session.ignored.erase(key)) session.ignored.insert(key);
		box->SetString(n, label(n));
		box->SetSelection(n);
		update();
		box->SetFocus();
	});
	d.SetSizerAndFit(layout);
	d.CenterOnParent();
	box->SetFocus();
	int result = d.ShowModal();
	return result == wxID_OK && valid(box->GetSelection()) ? box->GetSelection() : wxNOT_FOUND;
}

struct time_qc final : public Command {
	bool list;
	explicit time_qc(bool list) : list(list) { }
	CMD_NAME(list ? "time/qc/list" : "time/qc/next")
	wxString StrMenu(const agi::Context *) const override {
		return to_wx(list ? "智能闪帧检查…" : "下一处闪帧疑点并试听");
	}
	wxString StrDisplay(const agi::Context *c) const override { return StrMenu(c); }
	wxString StrHelp() const override {
		return to_wx("检查当前样式的空一帧、重叠一帧、零帧和非正时长，跳过注释。没有时间码时只检查毫秒。");
	}
	void operator()(agi::Context *c) override {
		auto *current = c->selectionController->GetActiveLine();
		if (!current || !qc_ready(c)) return;
		auto *editor = c->textSelectionController->GetControl();
		bool keep_focus = editor && editor->HasFocus();
		auto const& fps = c->project->Timecodes();
		bool timed = fps.IsLoaded();
		auto *video = c->project->VideoProvider();
		int frame_count = video ? video->GetFrameCount() : 0;
		bool milliseconds = srt_timing(c);
		auto anchor = qc_row(*current, milliseconds);
		auto style = current->Style.get();
		auto issues = qc::scan(style_rows(c, style), fps, frame_count);
		if (issues.empty()) {
			c->frame->StatusTimeout(to_wx(timed ? "此样式没有单帧空隙、单帧重叠或零帧疑点"
			                                      : "未载入时间码。此样式没有非正时长或 100 毫秒以内的短间隔、短重叠"), 4000);
			return;
		}
		auto& session = qc_session(c);
		int chosen = -1;
		for (int i = 0; i < int(issues.size()); ++i) {
			if (session.ignored.contains(issue_key(issues[i]))) continue;
			if (chosen < 0) chosen = i;
			if (qc::earlier(anchor, issues[i].target)) { chosen = i; break; }
		}
		if (list) {
			chosen = choose_issue(c, issues, std::max(0, chosen), session, style, frame_count);
			if (chosen == wxNOT_FOUND || !qc_ready(c)) return;
		}
		else if (chosen < 0) {
			c->frame->StatusTimeout(to_wx("本样式的疑点均已忽略，可在「智能闪帧检查」里恢复"), 3000);
			return;
		}
		auto const& issue = issues[chosen];
		// The list prepares the preceding line for end nudges. Next/preview
		// uses the following line as its cursor to advance without repeating.
		auto const& row = list && issue.previous.index >= 0 ? issue.previous : issue.target;
		auto *found = resolve(c, row, style);
		if (!found) {
			c->frame->StatusTimeout(to_wx("字幕发生变化，请重新检查"), 3000);
			return;
		}
		locate(c, found, issue);
		if (keep_focus && !editor->HasFocus()) editor->SetFocus();
		if (!list && c->project->AudioProvider()) studio::audio::PlayBoundary(c, issue.time);
		wxString status = timed ? wxString{} : to_wx("无时间码，仅按毫秒提示    ");
		status += describe_issue(issue, timed, milliseconds);
		c->frame->StatusTimeout(status, 5000);
	}
};

struct validate_video_loaded : public Command {
	CMD_TYPE(COMMAND_VALIDATE)
	bool Validate(const agi::Context *c) override {
		return !!c->project->VideoProvider();
	}
};

struct validate_adjoinable : public Command {
	CMD_TYPE(COMMAND_VALIDATE)
	bool Validate(const agi::Context *c) override {
		size_t sel_size = c->selectionController->GetSelectedSet().size();
		if (sel_size == 0) return false;
		if (sel_size == 1 || sel_size == c->ass->Events.size()) return true;

		auto sel = c->selectionController->GetSortedSelection();
		for (size_t i = 1; i < sel_size; ++i) {
			if (sel[i]->Row != sel[i - 1]->Row + 1)
				return false;
		}
		return true;
	}
};

void adjoin_lines(agi::Context *c, bool set_start) {
	auto const& sel = c->selectionController->GetSelectedSet();
	AssDialogue *prev = nullptr;
	size_t seen = 0;
	bool prev_sel = false;
	for (auto& diag : c->ass->Events) {
		bool cur_sel = !!sel.count(&diag);
		if (prev) {
			// One row selections act as if the previous or next line was selected
			if (set_start && cur_sel && (sel.size() == 1 || prev_sel))
				diag.Start = prev->End;
			else if (!set_start && prev_sel && (cur_sel || sel.size() == 1))
				prev->End = diag.Start;
		}

		if (seen == sel.size())
			break;

		if (cur_sel)
			++seen;

		prev = &diag;
		prev_sel = cur_sel;
	}

	c->ass->Commit(_("adjoin"), AssFile::COMMIT_DIAG_TIME);
}

struct time_continuous_end final : public validate_adjoinable {
	CMD_NAME("time/continuous/end")
	STR_MENU("Change &End")
	STR_DISP("Change End")
	STR_HELP("Change end times of lines to the next line's start time")

	void operator()(agi::Context *c) override {
		adjoin_lines(c, false);
	}
};

struct time_continuous_start final : public validate_adjoinable {
	CMD_NAME("time/continuous/start")
	STR_MENU("Change &Start")
	STR_DISP("Change Start")
	STR_HELP("Change start times of lines to the previous line's end time")

	void operator()(agi::Context *c) override {
		adjoin_lines(c, true);
	}
};

struct time_frame_current final : public validate_video_loaded {
	CMD_NAME("time/frame/current")
	CMD_ICON(shift_to_frame)
	STR_MENU("Shift to &Current Frame")
	STR_DISP("Shift to Current Frame")
	STR_HELP("Shift selection so that the active line starts at current frame")

	void operator()(agi::Context *c) override {
		auto const& sel = c->selectionController->GetSelectedSet();
		const auto active_line = c->selectionController->GetActiveLine();

		if (sel.empty() || !active_line) return;

		int target_start = std::max(0, c->videoController->TimeAtFrame(c->videoController->GetFrameN(), agi::vfr::START));
		int shift_by = target_start - active_line->Start;

		for (auto line : sel) {
			line->Start = line->Start + shift_by;
			line->End = line->End + shift_by;
		}

		c->ass->Commit(_("shift to frame"), AssFile::COMMIT_DIAG_TIME);
	}
};

struct time_shift final : public Command {
	CMD_NAME("time/shift")
	CMD_ICON(shift_times_toolbutton)
	STR_MENU("S&hift Times...")
	STR_DISP("Shift Times")
	STR_HELP("Shift subtitles by time or frames")

	void operator()(agi::Context *c) override {
		ShowShiftTimesDialog(c);
	}
};

static void snap_subs_video(agi::Context *c, bool set_start) {
	auto const& sel = c->selectionController->GetSelectedSet();
	if (sel.empty()) return;

	int start = c->videoController->TimeAtFrame(c->videoController->GetFrameN(), agi::vfr::START);
	int end = c->videoController->TimeAtFrame(c->videoController->GetFrameN(), agi::vfr::END);

	for (auto line : sel) {
		if (set_start || line->Start > start)
			line->Start = start;
		if (!set_start || line->End < end)
			line->End = end;
	}

	c->ass->Commit(_("timing"), AssFile::COMMIT_DIAG_TIME);
}

struct time_snap_end_video final : public validate_video_loaded {
	CMD_NAME("time/snap/end_video")
	CMD_ICON(subend_to_video)
	STR_MENU("Snap &End to Video")
	STR_DISP("Snap End to Video")
	STR_HELP("Set end of selected subtitles to current video frame")

	void operator()(agi::Context *c) override {
		snap_subs_video(c, false);
	}
};

struct time_snap_scene final : public validate_video_loaded {
	CMD_NAME("time/snap/scene")
	CMD_ICON(snap_subs_to_scene)
	STR_MENU("Snap to S&cene")
	STR_DISP("Snap to Scene")
	STR_HELP("Set start and end of subtitles to the keyframes around current video frame")

	void operator()(agi::Context *c) override {
		auto const& keyframes = c->project->Keyframes();
		if (keyframes.empty()) return;

		VideoController *con = c->videoController.get();
		int curFrame = con->GetFrameN();
		int prev = 0;
		int next = 0;

		if (curFrame < keyframes.front())
			next = keyframes.front();
		else if (curFrame >= keyframes.back()) {
			prev = keyframes.back();
			next = c->project->VideoProvider()->GetFrameCount();
		}
		else {
			auto kf = std::lower_bound(keyframes.begin(), keyframes.end(), curFrame);
			if (*kf == curFrame) {
				prev = *kf;
				next = *(kf + 1);
			}
			else {
				prev = *(kf - 1);
				next = *kf;
			}
		}

		int start_ms = con->TimeAtFrame(prev,agi::vfr::START);
		int end_ms = con->TimeAtFrame(next-1,agi::vfr::END);

		for (auto line : c->selectionController->GetSelectedSet()) {
			line->Start = start_ms;
			line->End = end_ms;
		}

		c->ass->Commit(_("snap to scene"), AssFile::COMMIT_DIAG_TIME);
	}
};

struct time_add_lead_both final : public Command {
	CMD_NAME("time/lead/both")
	STR_MENU("Add lead in and out")
	STR_DISP("Add lead in and out")
	STR_HELP("Add both lead in and out to the selected lines")
	void operator()(agi::Context *c) override {
		if (AudioTimingController *tc = c->audioController->GetTimingController()) {
			tc->AddLeadIn();
			tc->AddLeadOut();
		}
	}
};

struct time_add_lead_in final : public Command {
	CMD_NAME("time/lead/in")
	CMD_ICON(button_leadin)
	STR_MENU("Add lead in")
	STR_DISP("Add lead in")
	STR_HELP("Add the lead in time to the selected lines")
	void operator()(agi::Context *c) override {
		if (c->audioController->GetTimingController())
			c->audioController->GetTimingController()->AddLeadIn();
	}
};

struct time_add_lead_out final : public Command {
	CMD_NAME("time/lead/out")
	CMD_ICON(button_leadout)
	STR_MENU("Add lead out")
	STR_DISP("Add lead out")
	STR_HELP("Add the lead out time to the selected lines")
	void operator()(agi::Context *c) override {
		if (c->audioController->GetTimingController())
			c->audioController->GetTimingController()->AddLeadOut();
	}
};

struct time_length_increase final : public Command {
	CMD_NAME("time/length/increase")
	STR_MENU("Increase length")
	STR_DISP("Increase length")
	STR_HELP("Increase the length of the current timing unit")
	void operator()(agi::Context *c) override {
		if (c->audioController->GetTimingController())
			c->audioController->GetTimingController()->ModifyLength(1, false);
	}
};

struct time_length_increase_shift final : public Command {
	CMD_NAME("time/length/increase/shift")
	STR_MENU("Increase length and shift")
	STR_DISP("Increase length and shift")
	STR_HELP("Increase the length of the current timing unit and shift the following items")
	void operator()(agi::Context *c) override {
		if (c->audioController->GetTimingController())
			c->audioController->GetTimingController()->ModifyLength(1, true);
	}
};

struct time_length_decrease final : public Command {
	CMD_NAME("time/length/decrease")
	STR_MENU("Decrease length")
	STR_DISP("Decrease length")
	STR_HELP("Decrease the length of the current timing unit")
	void operator()(agi::Context *c) override {
		if (c->audioController->GetTimingController())
			c->audioController->GetTimingController()->ModifyLength(-1, false);
	}
};

struct time_length_decrease_shift final : public Command {
	CMD_NAME("time/length/decrease/shift")
	STR_MENU("Decrease length and shift")
	STR_DISP("Decrease length and shift")
	STR_HELP("Decrease the length of the current timing unit and shift the following items")
	void operator()(agi::Context *c) override {
		if (c->audioController->GetTimingController())
			c->audioController->GetTimingController()->ModifyLength(-1, true);
	}
};

struct time_start_increase final : public Command {
	CMD_NAME("time/start/increase")
	STR_MENU("Shift start time forward")
	STR_DISP("Shift start time forward")
	STR_HELP("Shift the start time of the current timing unit forward")
	void operator()(agi::Context *c) override {
		if (c->audioController->GetTimingController())
			c->audioController->GetTimingController()->ModifyStart(1);
	}
};

struct time_start_decrease final : public Command {
	CMD_NAME("time/start/decrease")
	STR_MENU("Shift start time backward")
	STR_DISP("Shift start time backward")
	STR_HELP("Shift the start time of the current timing unit backward")
	void operator()(agi::Context *c) override {
		if (c->audioController->GetTimingController())
			c->audioController->GetTimingController()->ModifyStart(-1);
	}
};

struct time_snap_start_video final : public validate_video_loaded {
	CMD_NAME("time/snap/start_video")
	CMD_ICON(substart_to_video)
	STR_MENU("Snap &Start to Video")
	STR_DISP("Snap Start to Video")
	STR_HELP("Set start of selected subtitles to current video frame")

	void operator()(agi::Context *c) override {
		snap_subs_video(c, true);
	}
};

struct time_next final : public Command {
	CMD_NAME("time/next")
	CMD_ICON(button_next)
	STR_MENU("Next Line")
	STR_DISP("Next Line")
	STR_HELP("Next line or syllable")
	void operator()(agi::Context *c) override {
		if (c->audioController->GetTimingController())
			c->audioController->GetTimingController()->Next(AudioTimingController::TIMING_UNIT);
	}
};

struct time_prev final : public Command {
	CMD_NAME("time/prev")
	CMD_ICON(button_prev)
	STR_MENU("Previous Line")
	STR_DISP("Previous Line")
	STR_HELP("Previous line or syllable")
	void operator()(agi::Context *c) override {
		if (c->audioController->GetTimingController())
			c->audioController->GetTimingController()->Prev();
	}
};
}

namespace cmd {
	void init_time() {
		reg(std::make_unique<time_qc>(true));
		reg(std::make_unique<time_qc>(false));
		reg(std::make_unique<time_add_lead_both>());
		reg(std::make_unique<time_add_lead_in>());
		reg(std::make_unique<time_add_lead_out>());
		reg(std::make_unique<time_continuous_end>());
		reg(std::make_unique<time_continuous_start>());
		reg(std::make_unique<time_frame_current>());
		reg(std::make_unique<time_length_decrease>());
		reg(std::make_unique<time_length_decrease_shift>());
		reg(std::make_unique<time_length_increase>());
		reg(std::make_unique<time_length_increase_shift>());
		reg(std::make_unique<time_next>());
		reg(std::make_unique<time_prev>());
		reg(std::make_unique<time_shift>());
		reg(std::make_unique<time_snap_end_video>());
		reg(std::make_unique<time_snap_scene>());
		reg(std::make_unique<time_snap_start_video>());
		reg(std::make_unique<time_start_decrease>());
		reg(std::make_unique<time_start_increase>());
	}
}
