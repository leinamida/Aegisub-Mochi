// Include after studio_checks.h in the signed test-only executable.
#pragma once
#include "search_replace_engine.h"
#include <wx/msgdlg.h>

static void RunStudioTextChecks(agi::Context *c, std::ostream& log) {
    int passed = 0;
    auto check = [&](bool ok, const char *label) {
        log << (ok ? "PASS " : "FAIL ") << label << std::endl;
        if (!ok) throw std::runtime_error(label);
        ++passed;
    };
    auto& events = c->ass->Events;
    auto *sel = c->selectionController.get();
    auto *text = c->textSelectionController.get();
    auto *editor = text->GetControl();
    auto empty = [&] {
        return events.size() == 1 && events.front().Text.get().empty() &&
            !c->subsController->Filename().has_parent_path() && c->subsController->IsRedoStackEmpty() &&
            c->subsController->IsUndoStackEmpty() && !c->project->AudioProvider() && !c->project->VideoProvider();
    };
    check(empty(), "text fixture starts on an isolated blank project only");
    check(empty() && !c->subsController->IsModified(), "blank text fixture has clean commit state");
    struct Guard : wxModalDialogHook {
        int unexpected = 0;
        bool expecting = false;
        std::vector<wxString> messages;
        int Enter(wxDialog *d) override {
            auto *message = dynamic_cast<wxMessageDialog *>(d);
            if (expecting && message) {
                messages.push_back(message->GetMessage());
                expecting = false;
                return wxID_OK;
            }
            ++unexpected;
            return wxID_CANCEL;
        }
    } dialogs;
    dialogs.Register();
    struct Restore {
        bool autosave = OPT_GET("App/Auto/Save")->GetBool();
        bool on_change = OPT_GET("App/Auto/Save on Every Change")->GetBool();
        ~Restore() {
            OPT_SET("App/Auto/Save on Every Change")->SetBool(on_change);
            OPT_SET("App/Auto/Save")->SetBool(autosave);
        }
    } restore;
    OPT_SET("App/Auto/Save")->SetBool(false);
    OPT_SET("App/Auto/Save on Every Change")->SetBool(false);
    auto row = [&](int n) -> AssDialogue * {
        if (n < 0 || size_t(n) >= events.size()) throw std::runtime_error("text fixture row missing");
        return &*std::next(events.begin(), n);
    };
    auto snapshot = [&] {
        std::vector<std::string> lines;
        for (auto& e : events) lines.push_back(std::to_string(e.Id) + "/" + e.GetEntryData());
        return lines;
    };
    auto select = [&](int n, int first, int end) {
        sel->SetSelectionAndActive({row(n)}, row(n));
        text->SetInsertionPoint(end);
        text->SetSelection(first,end);
        editor->SetSelection(first,end);
        editor->SetFocus();
    };
    auto insert = [&](int a, int b, std::string const& s) {
        auto *line = new AssDialogue;
        line->Start = a;
        line->End = b;
        line->Text = s;
        events.push_back(*line);
        return line;
    };
    auto *style = new AssStyle;
    style->name = "Studio-Test-Other";
    style->UpdateData();
    c->ass->Styles.push_back(*style);
    std::string tag = R"({\blur3})";
    const std::string front = tag + "我觉得她", tail = "明天", rest = "应该会过来吧";
    row(0)->Start = 1000;
    row(0)->End = 3000;
    row(0)->Text = front + tail;
    insert(1000,3200,"20")->Style = "Studio-Test-Other";
    insert(2000,2500,"20")->Comment = true;
    insert(3000,5000,tag + rest);
    insert(5000,6000,R"({\fs20}20张)");
    insert(6000,7000,R"(旧{\i1}书店和旧书店)");
    insert(7000,8000,R"({\p1}m 20 20 l 20 20{\p0})");
    c->ass->Commit("text fixture", AssFile::COMMIT_STYLES | AssFile::COMMIT_DIAG_ADDREM | AssFile::COMMIT_DIAG_FULL);
    auto original = snapshot();
    auto press = [&](int key) {
        wxKeyEvent event(wxEVT_CHAR_HOOK);
        event.SetEventObject(editor);
        event.SetId(editor->GetId());
        event.m_keyCode = key;
        event.SetControlDown(true);
        event.SetAltDown(true);
        return editor->GetEventHandler()->ProcessEvent(event);
    };
    select(0, int(front.size()), int(front.size()+tail.size()));
    check(press('J') && row(0)->Text.get() == front && row(3)->Text.get() == tag+tail+rest &&
          row(0)->End == row(3)->Start && row(0)->End == 3000 && sel->GetActiveLine() == row(3) &&
          sel->GetSelectedSet() == Selection{row(3)}, "Cmd+Option+J moves suffix past screen text and comment");
    check(editor->GetSelectedText() == wxString::FromUTF8(tail.c_str()) &&
          StudioEditorIsFirstResponder(editor->GetHandle()), "moved word remains selected with editor focus");
    auto moved = snapshot();
    cmd::call("edit/undo", c);
    check(snapshot()==original && sel->GetActiveLine()==row(0), "one undo restores both original lines, IDs and timing");
    cmd::call("edit/redo", c);
    check(snapshot()==moved && sel->GetActiveLine()==row(3), "redo restores moved text and destination line");
    select(3, int(tag.size()), int(tag.size()+tail.size()));
    check(press('U') && snapshot()==original && sel->GetActiveLine()==row(0),
          "Cmd+Option+U moves prefix to previous dialogue");
    select(0, int(tag.size()), int(front.size()+tail.size()));
    cmd::call("edit/line/word/next",c);
    check(snapshot()==original && sel->GetActiveLine()==row(0), "cannot empty the source with a word move");
    select(0, int(front.size()), int(front.size()+tail.size()));
    sel->SetSelectionAndActive({row(0),row(3)},row(0));
    cmd::call("edit/line/word/next",c);
    check(snapshot()==original && sel->GetSelectedSet().size()==2, "multi-selection blocks word movement");

    SearchReplaceEngine engine(c);
    SearchReplaceSettings s{};
    s.field = SearchReplaceSettings::Field::TEXT;
    s.skip_tags = s.use_regex = s.ignore_comments = true;
    s.find = "(20)";
    s.replace_with = "[$1]";
    s.limit_to = SearchReplaceSettings::Limit::SELECTED;
    sel->SetSelectionAndActive({row(2),row(4),row(6)},row(4));
    engine.Configure(s);
    auto replace_all = [&] {
        size_t n = dialogs.messages.size();
        dialogs.expecting = true;
        bool ok = engine.ReplaceAll();
        check(ok && !dialogs.expecting && dialogs.messages.size()==n+1 && !dialogs.unexpected,
              "intercepted exactly one Replace All result without displaying it");
    };
    replace_all();
    check(row(4)->Text.get()==R"({\fs20}[20]张)" && row(1)->Text.get()=="20" &&
          row(2)->Text.get()=="20" && row(6)->Text.get()==R"({\p1}m 20 20 l 20 20{\p0})",
          "protected regex honors selected rows and leaves font size, drawing and comment untouched");
    cmd::call("edit/undo", c);
    check(snapshot()==original, "one undo restores protected regex replace all");
    s.limit_to = SearchReplaceSettings::Limit::ALL;
    s.use_regex = false;
    s.find = "旧书店";
    s.replace_with = "图书馆";
    engine.Configure(s);
    replace_all();
    check(row(5)->Text.get()==R"(旧{\i1}书店和图书馆)" &&
          dialogs.messages.back().Contains(wxString::FromUTF8("已替换 1 处，跳过 1 处")),
          "literal replace all skips cross-tag hits and reports the correct counts");
    cmd::call("edit/undo", c);
    check(snapshot()==original, "one undo restores protected literal replace all");
    select(5,0,0);
    engine.FindNext();
    check(editor->GetSelectedText()==wxString::FromUTF8(R"(旧{\i1}书店)"), "find-only highlights a cross-tag word");
    engine.ReplaceNext();
    check(snapshot()==original && editor->GetSelectedText()==wxString::FromUTF8("旧书店"),
          "single replace skips unsafe match and selects the next safe one");
    engine.ReplaceNext();
    check(row(5)->Text.get()==R"(旧{\i1}书店和图书馆)", "single replace edits only the safe match");
    cmd::call("edit/undo", c);
    check(snapshot()==original, "single replace undo restores protected text");
    c->project->CloseSubtitles();
    check(empty() && !c->subsController->IsModified() && !dialogs.unexpected,
          "text tests exit to an empty project with no unexpected dialogs");
    log << "STUDIO TEXT WINDOW CHECKS COMPLETE " << passed << std::endl;
}
