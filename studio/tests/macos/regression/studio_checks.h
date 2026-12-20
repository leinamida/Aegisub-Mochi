// Integration fixture for the isolated test main.cpp only. Never include in the shipping app.
#pragma once

#include "ass_dialogue.h"
#include "ass_file.h"
#include "ass_style.h"
#include "audio_controller.h"
#include "audio_timing.h"
#include "audio_display.h"
#include "audio_studio.h"
#include "command/studio_review.h"
#include "search_replace_engine.h"
#include <wx/listbox.h>
#include <wx/button.h>
#include "command/command.h"
#include "frame_main.h"
#include "include/aegisub/context.h"
#include "include/aegisub/hotkey.h"
#include "options.h"
#include "project.h"
#include "selection_controller.h"
#include "subs_controller.h"
#include "text_selection_controller.h"
#include "time_range.h"
#include "video_controller.h"

#include <libaegisub/hotkey.h>
#include <libaegisub/mru.h>
#include <wx/dialog.h>
#include <wx/menu.h>
#include <wx/modalhook.h>
#include <wx/private/textinput.h>
#include <wx/stc/stc.h>
#include <wx/timer.h>
#include <iterator>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

bool StudioEditorIsFirstResponder(void *handle);
static void RunStudioChecks(agi::Context *c, std::ostream &log) {
    int passed = 0;
    auto check = [&](bool ok, std::string const& description) {
        log << (ok ? "PASS " : "FAIL ") << description << std::endl;
        if (!ok) throw std::runtime_error(description);
        ++passed;
    };
    check(c && c->frame && c->project && c->ass && c->selectionController &&
          c->textSelectionController && c->textSelectionController->GetControl() &&
          c->audioController && c->videoController && c->subsController && hotkey::inst,
          "native window, editor and project controllers ready");
    auto *editor = c->textSelectionController->GetControl();
    auto *sel = c->selectionController.get();
    auto *audio = c->audioController.get();
    auto *project = c->project.get();
    auto &events = c->ass->Events;
    check(!c->subsController->IsModified() && c->subsController->IsUndoStackEmpty() &&
          !c->subsController->Filename().has_parent_path() && !project->AudioProvider() &&
          !project->VideoProvider() && events.size() == 1 && events.front().Text.get().empty(),
          "isolated blank project only");
    struct ModalGuard final : wxModalDialogHook {
        int count = 0;
        std::function<int(wxDialog*)> handle;
        int Enter(wxDialog *d) override { if (handle) return handle(d); ++count; return wxID_CANCEL; }
    } dialogs;
    dialogs.Register();

    // Project::SetPath calls MRUManager::Add. The two exact URIs are preloaded in
    // a temporary in-memory MRU so the normal fast path returns without Flush.
    agi::MRUManager dummy_mru({}, R"({"Audio":["dummy-audio:silence?sr=44100&bd=16&ch=1&ln=396900000"],"Video":["?dummy:25:750:640:360:0:0:0:c"]})");
    struct Restore {
        agi::MRUManager *mru = config::mru;
        bool autosave = OPT_GET("App/Auto/Save")->GetBool();
        bool save_change = OPT_GET("App/Auto/Save on Every Change")->GetBool();
        bool autocommit = OPT_GET("Audio/Auto/Commit")->GetBool();
        bool follow = OPT_GET("Video/Subtitle Sync")->GetBool();
        bool comments = OPT_GET("Audio/Display/Draw/Inactive Comments")->GetBool();
        int64_t inactive = OPT_GET("Audio/Inactive Lines Display Mode")->GetInt();
        int64_t lead = OPT_GET("Audio/Lead/OUT")->GetInt();
        ~Restore() {
            config::mru = mru;
            OPT_SET("Audio/Lead/OUT")->SetInt(lead);
            OPT_SET("Audio/Inactive Lines Display Mode")->SetInt(inactive);
            OPT_SET("Audio/Display/Draw/Inactive Comments")->SetBool(comments);
            OPT_SET("Video/Subtitle Sync")->SetBool(follow);
            OPT_SET("Audio/Auto/Commit")->SetBool(autocommit);
            OPT_SET("App/Auto/Save on Every Change")->SetBool(save_change);
            OPT_SET("App/Auto/Save")->SetBool(autosave);
        }
    } restore;
    config::mru = &dummy_mru;
    OPT_SET("App/Auto/Save")->SetBool(false);
    OPT_SET("App/Auto/Save on Every Change")->SetBool(false);
    OPT_SET("Video/Subtitle Sync")->SetBool(false);
    OPT_SET("Audio/Auto/Commit")->SetBool(true);
    OPT_SET("Audio/Inactive Lines Display Mode")->SetInt(3);
    OPT_SET("Audio/Display/Draw/Inactive Comments")->SetBool(true);
    OPT_SET("Audio/Lead/OUT")->SetInt(200);

    constexpr auto next = "grid/line/next/style";
    constexpr auto prev = "grid/line/prev/style";
    constexpr auto play = "grid/line/next/play";
    constexpr auto next_play = "grid/line/next/style/play";
    constexpr auto prev_play = "grid/line/prev/style/play";
    constexpr auto split = "edit/line/split/smart";
    constexpr auto split_video = "edit/line/split/smart_video";
    struct Binding { const char *id; int key, modifiers; };
    const Binding bindings[] = {
        {next, WXK_DOWN, wxMOD_CMD | wxMOD_ALT}, {prev, WXK_UP, wxMOD_CMD | wxMOD_ALT},
        {play, WXK_RETURN, wxMOD_CMD | wxMOD_ALT},
        {next_play, WXK_RIGHT, wxMOD_CMD | wxMOD_ALT}, {prev_play, WXK_LEFT, wxMOD_CMD | wxMOD_ALT},
        {split, 'K', wxMOD_CMD | wxMOD_SHIFT}, {split_video, 'K', wxMOD_CMD | wxMOD_ALT}
    };
    auto *bar = wxMenuBar::MacGetCommonMenuBar();
    wxMenu *menu = nullptr;
    if (bar) for (size_t i = 0; i < bar->GetMenuCount(); ++i)
        if (bar->GetMenuLabelText(i) == wxString::FromUTF8("校对")) menu = bar->GetMenu(i);
    check(menu != nullptr, "macOS common menu bar contains 校对");
    int next_id = wxID_NONE;
    for (auto const& binding : bindings) {
        auto *command = cmd::get(binding.id);
        auto text = command->StrMenu(c);
        auto shortcut = hotkey::keypress_to_str(binding.key, binding.modifiers);
        const std::string name = binding.id;
        int hits = 0;
        for (size_t i = 0; i < menu->GetMenuItemCount(); ++i) {
            auto *item = menu->FindItemByPosition(i);
            if (!item || item->IsSeparator() || item->GetItemLabelText() != text) continue;
            ++hits;
            if (name == next) next_id = item->GetId();
        }
        check(hits == 1 && !text.empty() && !command->StrHelp().empty(), name + " registered exactly once on menu");
        check(hotkey::inst->Scan("Subtitle Edit Box", shortcut, false) == name &&
              hotkey::inst->Scan("Subtitle Grid", shortcut, false) == name &&
              hotkey::inst->Scan("Default", shortcut, false) == name, name + " mapped to " + shortcut);
    }

    auto row = [&](int i) -> AssDialogue * {
        if (i < 0 || static_cast<size_t>(i) >= events.size()) throw std::runtime_error("fixture index out of bounds");
        return &*std::next(events.begin(), i);
    };
    auto activate = [&](int i) { sel->SetSelectionAndActive({row(i)}, row(i)); };
    auto only = [&](int i) {
        return sel->GetActiveLine() == row(i) && sel->GetSelectedSet() == Selection{row(i)};
    };
    auto caret = [&](int pos) {
        c->textSelectionController->SetInsertionPoint(pos);
        c->textSelectionController->SetSelection(pos, pos);
        editor->SetSelection(pos, pos);
    };
    auto snapshot = [&] {
        std::vector<std::string> lines;
        for (auto const& event : events) lines.push_back(std::to_string(event.Id) + "/" + event.GetEntryData());
        return lines;
    };
    for (auto name : {"Studio-JP", "Studio-Sign"}) {
        auto *style = new AssStyle;
        style->name = name;
        style->UpdateData();
        c->ass->Styles.push_back(*style);
    }
    c->ass->SetScriptInfo("PlayResX", "640");
    c->ass->SetScriptInfo("PlayResY", "360");
    c->ass->SetScriptInfo("LayoutResX", "640");
    c->ass->SetScriptInfo("LayoutResY", "360");
    c->ass->SetScriptInfo("YCbCr Matrix", "None");
    const std::string blur = R"({\blur3})", prefix = blur + "准备好了", sentence = prefix + "我们出发";
    auto &base = events.front();
    base.Style = "Studio-JP";
    base.Actor = "speaker";
    base.Layer = 3;
    base.Margin = {31, 32, 33};
    base.Start = 1000;
    base.End = 4200;
    base.Text = sentence;
    auto add = [&](int start, int end, std::string text, bool comment = false, bool sign = false) {
        auto *line = new AssDialogue;
        line->Style = sign ? "Studio-Sign" : "Studio-JP";
        line->Start = start;
        line->End = end;
        line->Text = text;
        line->Comment = comment;
        events.push_back(*line);
    };
    add(2050, 4400, "注释", true);
    add(2010, 4500, "屏幕文字", false, true);
    add(8400, 10000, "次です");
    add(5500, 7100, R"({\pos(40,10)}甲乙)");
    add(11000, 11010, "甲乙");
    add(12000, 12500, R"({\k20}甲乙)");
    add(13000, 16000, "标题", false, true);
    const std::string color = R"({\fnArial\c&HFF0000&})";
    add(18000, 19000, color + "左\\N右");
    add(19000, 19000, "零时长");
    add(20000, 22000, "注释", true);
    c->ass->Commit("Studio fixture", AssFile::COMMIT_STYLES | AssFile::COMMIT_SCRIPTINFO |
                   AssFile::COMMIT_DIAG_ADDREM | AssFile::COMMIT_DIAG_FULL);
    activate(0);
    check(editor->GetText() == wxString::FromUTF8(sentence.c_str()), "STC and subtitle model agree");
    auto original = snapshot();
    int commits = 0;
    agi::signal::Connection watch(c->ass->AddCommitListener([&](int, const AssDialogue*) { ++commits; }));
    editor->SetFocus();
    auto hasFocus = [&] { return StudioEditorIsFirstResponder(editor->GetHandle()); };
    check(hasFocus(), "editor is first responder in its own Cocoa window");
    sel->SetSelectionAndActive({row(0), row(2)}, row(0));
    wxCommandEvent menu_event(wxEVT_MENU, next_id);
    static_cast<wxEvtHandler *>(bar)->ProcessEvent(menu_event);
    check(only(3), "real menu dispatch skips comment and sign, crosses layer and collapses multiselection");
    check(hasFocus(), "editor retained focus on navigation");
    auto dispatch = [&](int key, bool alt, bool shift) {
        wxKeyEvent event(wxEVT_CHAR_HOOK);
        event.SetEventObject(editor);
        event.SetId(editor->GetId());
        event.m_keyCode = key;
        event.SetControlDown(true);
        event.SetAltDown(alt);
        event.SetShiftDown(shift);
        check(editor->GetEventHandler()->ProcessEvent(event), "editor accepted in-process shortcut event");
    };
    dispatch(WXK_DOWN, true, false);
    check(only(4), "same style follows grid order, not chronological order");
    check(hasFocus(), "editor retained focus on shortcut");
    dispatch(WXK_UP, true, false);
    check(only(3), "same-style reverse traversal");
    cmd::call(prev_play, c);
    check(only(0) && !audio->IsPlaying(), "previous with preview falls back without audio");
    cmd::call(prev, c);
    check(only(0), "beginning does not wrap");
    cmd::call(play, c);
    check(only(2) && !audio->IsPlaying(), "ordinary preview skips comments but includes signs");
    cmd::call(next_play, c);
    check(only(7) && !audio->IsPlaying(), "style preview accepts a sign style");
    sel->SetSelectionAndActive({row(7), row(8)}, row(7));
    cmd::call(next_play, c);
    check(sel->GetActiveLine() == row(7) && sel->GetSelectedSet() == Selection{row(7), row(8)},
          "no style match leaves multiselection intact");
    activate(9);
    cmd::call(play, c);
    check(only(9) && snapshot() == original && commits == 0, "end does not create a row, navigation has no commits");

    activate(0);
    caret(int(prefix.size()));
#ifdef __WXOSX_COCOA__
    auto *ime = wxFindTextInputClient(editor);
    check(ime && ime->SetMarkedText("ni", 2, 0, wxTextInputClient::NoPosition, 0) &&
          ime->HasActiveComposition(), "wxSTC starts a synthetic marked composition");
    for (auto const& b : bindings) cmd::call(b.id, c);
    for (auto name : {"time/qc/next","edit/line/word/next","studio/review/next","audio/studio/cut/earlier"})
        cmd::call(name,c);
    check(ime->HasActiveComposition() && only(0) && snapshot() == original && commits == 0,
          "pending text blocks navigation and split, never reaches the ASS model");
    ime->CancelComposition();
    check(!ime->HasActiveComposition() && editor->GetText() == wxString::FromUTF8(sentence.c_str()),
          "cancelling marked text restores STC");
#endif
    auto reject = [&](const char *id, std::string description) {
        int before = commits;
        auto active = sel->GetActiveLine();
        auto selection = sel->GetSelectedSet();
        auto content = snapshot();
        cmd::call(id, c);
        check(commits == before && active == sel->GetActiveLine() && selection == sel->GetSelectedSet() &&
              snapshot() == content, description);
    };
    caret(int(prefix.size()));
    reject(split_video, "frame split disabled without video");
    sel->SetSelectionAndActive({row(0), row(2)}, row(0));
    reject(split, "reject multiple rows");
    activate(0);
    editor->SetSelection(int(blur.size()), int(prefix.size()));
    reject(split, "reject non-empty editor selection");
    caret(0);
    reject(split, "reject empty left half");
    caret(int(sentence.size()));
    reject(split, "reject empty right half");
    caret(3);
    reject(split, "reject cut inside override");
    activate(1);
    caret(3);
    reject(split, "reject commented row");
    activate(4);
    caret(int(row(4)->Text.get().size()) - 3);
    reject(split, "reject positioned line");
    activate(5);
    caret(3);
    reject(split, "reject sub-centisecond halves");
    activate(6);
    caret(int(row(6)->Text.get().size()) - 3);
    reject(split, "reject karaoke timing");
    activate(0);
    caret(int(prefix.size()));
    check(commits == 0, "all negative cases left undo history untouched");
    dispatch('K',false,true);
    check(commits == 1 && events.size() == original.size() + 1 && only(1), "smart split is one commit selecting the second half");
    check(row(0)->Text.get() == prefix && row(1)->Text.get() == blur + "我们出发" &&
          row(0)->Start == 1000 && row(0)->End == 2600 && row(1)->Start == 2600 && row(1)->End == 4200,
          "visible 4 + 4 characters split at 2600 ms and inherit blur");
    check(row(1)->Id != row(0)->Id && row(1)->Actor.get() == "speaker" && row(1)->Layer == 3 &&
          row(1)->Margin == row(0)->Margin && row(1)->Style == row(0)->Style,
          "new ID and retained line metadata");
    check(editor->GetCurrentPos() == int(blur.size()) && editor->GetSelectionStart() == editor->GetSelectionEnd(),
          "caret lands after inherited tags");
    auto after = snapshot();
    cmd::call("edit/undo", c);
    check(snapshot() == original && only(0), "one undo restores all rows and the original selection");
    cmd::call("edit/redo", c);
    check(snapshot() == after && only(1), "redo preserves split row IDs and selected destination");
    cmd::call("edit/undo", c);
    activate(8);
    caret(int(color.size()) + 3);
    cmd::call(split, c);
    check(only(9) && row(8)->Text.get() == color + "左" && row(9)->Text.get() == color + "右" &&
          row(8)->End == 18500 && row(9)->Start == 18500, "inherit font/color and remove a single break at the cut");
    cmd::call("edit/undo", c);
    check(snapshot() == original, "undo restores original line break");

    activate(0);
    log << "START dummy video" << std::endl;
    project->LoadVideo(dummy_mru.GetEntry("Video", 0));
    check(project->VideoProvider() && project->Timecodes().IsLoaded() && !dialogs.count, "25 fps dummy video loaded without dialogs");
    auto *video = c->videoController.get();
    caret(int(prefix.size()));
    video->JumpToFrame(0);
    reject(split_video, "reject frame before interval");
    video->JumpToFrame(104);
    reject(split_video, "reject last visible frame as cut");
    video->JumpToFrame(49);
    dispatch('K',true,false);
    check(only(1) && row(0)->End == 1980 && row(1)->Start == 1980 &&
          video->FrameAtTime(row(0)->End, agi::vfr::END) == 49 &&
          video->FrameAtTime(row(1)->Start, agi::vfr::START) == 50 &&
          row(1)->Text.get() == blur + "我们出发", "frame 49 remains in first half, frame 50 starts second half");
    cmd::call("edit/undo", c);
    check(only(0) && snapshot() == original, "frame split undo");
    project->CloseVideo();

    log << "START silent audio" << std::endl;
    cmd::call("audio/open/blank", c);
    if (project->AudioProvider()) {
        int played = -1;
        agi::signal::Connection position(audio->AddPlaybackPositionListener([&](int ms) { played = ms; }));
        auto listen = [&](int from, const char *id, int to) {
            activate(from);
            played = -1;
            dispatch(std::string_view(id)==play ? WXK_RETURN : (std::string_view(id)==prev_play ? WXK_LEFT : WXK_RIGHT), true, false);
            check(hasFocus(), "retains edit focus while listening");
            check(only(to) && played == row(to)->Start && audio->IsPlaying(),
                  std::string(id) + " silent provider start " + std::to_string(played) + " ms");
            audio->Stop();
        };
        listen(0, play, 2);
        listen(0, next_play, 3);
        listen(3, prev_play, 0);
        activate(8);
        played = -1;
        cmd::call(next_play, c);
        check(only(9) && played == -1 && !audio->IsPlaying(), "zero-duration destination produces no playback");
    }
    else log << "SKIP no output device for silent playback" << std::endl;

    activate(0);
    // The controller can also be constructed independently on a Mac without an output device.
    auto *timing = audio->GetTimingController();
    auto fallback = timing ? std::unique_ptr<AudioTimingController>() : CreateDialogueTimingController(c);
    if (!timing) timing = fallback.get();
    check(timing && timing->GetActiveLineRange().begin() == 1000 && timing->GetActiveLineRange().end() == 4200,
          "dialogue timing controller ready");
    OPT_SET("Audio/Auto/Commit")->SetBool(false);
    OPT_SET("Studio/Style Snap")->SetBool(false);
    timing->OnRightClick(2000, false, 58, 58);
    check(timing->GetActiveLineRange().end() == 2010 && row(0)->End == 4200,
          "unsorted 2050/2010 ms candidates snap to 2010 ms");
    if (audio->GetTimingController()) {
        reject(next_play, "manual uncommitted timing prevents navigation");
        caret(int(prefix.size()));
        reject(split, "manual uncommitted timing prevents smart split");
    }
    timing->Revert();
    timing->OnRightClick(2000, false, 58, 0);
    check(timing->GetActiveLineRange().end() == 2000, "snap disabled keeps requested boundary");
    timing->Revert();
    OPT_SET("Audio/Auto/Commit")->SetBool(true);
    timing->OnRightClick(3000, false, 58, 0);
    auto markers = timing->OnLeftClick(2000, false, true, 58, 0);
    timing->OnMarkerDrag(markers, 2100, 0);
    check(row(0)->Start == 1100 && row(0)->End == 3100, "whole line moved by 100 ms");
    if (audio->GetTimingController()) cmd::call("time/lead/out", c);
    else timing->AddLeadOut();
    check(row(0)->Start == 1100 && row(0)->End == 3300, "lead-out after drag adds exactly 200 ms");
    timing->ModifyLength(-1, false);
    timing->ModifyStart(1);
    check(row(0)->Start == 1110 && row(0)->End == 3290, "keyboard adjustments remain absolute after drag");
    fallback.reset();
    #include "audio_checks.h"
    #include "v2_checks.h"
    watch.Disconnect();
    if (project->AudioProvider()) project->CloseAudio();
    project->CloseSubtitles();
    check(!dialogs.count && events.size() == 1 && events.front().Text.get().empty() &&
          c->subsController->IsUndoStackEmpty(), "closed synthetic project without dialogs or saving");
    log << "STUDIO CHECKS COMPLETE " << passed << std::endl;
}
