// Isolated fixture for testing an application build. Never included in production.
#pragma once
#include "ass_file.h"
#ifdef TEST_REGRESS
#include "base_grid.h"
#include "ass_exporter.h"
#include "timing_qc.h"
#include <chrono>
#include "command/studio_qc.h"
#include "command/studio_reference.h"
#include <wx/checklst.h>
#include <wx/listbox.h>
#include <wx/modalhook.h>
#include <wx/slider.h>
#include <libaegisub/audio/provider.h>
#endif
#include "ass_dialogue.h"
#include "selection_controller.h"
#include "text_selection_controller.h"
#include <libaegisub/hotkey.h>
#include <libaegisub/path.h>
#include <wx/dialog.h>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/checkbox.h>
#include <wx/gauge.h>
#include <wx/listctrl.h>
#include <wx/menu.h>
#include <wx/srchctrl.h>
#include <wx/stattext.h>
#include <wx/stc/stc.h>
#include <wx/timer.h>
#include <algorithm>
#include <iomanip>
#include <sstream>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

bool StudioEditorIsFirstResponder(void *);

namespace keytests {
constexpr auto command = "studio/shortcuts";
constexpr auto slash = "Ctrl-Alt-/";
std::ofstream log;
int passed = 0;
void check(bool success, std::string const& what) {
    log << (success ? "PASS " : "FAILED ") << what << std::endl;
    if (!success) std::_Exit(1);
    ++passed;
}
template<class F> void guarded(F f) {
    try { f(); }
    catch (agi::Exception const& ex) { check(false,ex.GetMessage()); }
    catch (std::exception const& ex) { check(false,ex.what()); }
    catch (...) { check(false,"unexpected exception"); }
}
#ifdef TEST_REGRESS
#include "beta_checks.h"
#include "parts_checks.h"
#include "audio3_checks.h"
template<class T> T* bytype(wxWindow *top);
#include "qc3_checks.h"
#include "tools_checks.h"
#include "video_checks.h"
#endif
void redirected_migrations() {
    guarded([] {
        auto profile = config::path->Decode("?user");
        auto base = OPT_GET("App/Hotkey Migrations")->GetListString();
        for (auto const& name : std::vector<std::string>{"old","default","context","custom","unbound","clean"}) {
            auto migrations=base;
            // Existing Mochi/Studio profiles have already migrated all pre-3.5.1 keys.
            // Avoid invoking the legacy duplicate/split migration on a reduced key map.
            if (name!="clean" && name!="old") for (auto prior: {"7035","7070","edit/line/duplicate/shift_back",
                    "duplicate -> split","app/minimize"}) migrations.emplace_back(prior);
            log << "SCENARIO " << name << std::endl;
            if (name=="unbound") migrations.emplace_back(command);
            OPT_SET("App/Hotkey Migrations")->SetListString(std::move(migrations));
            config::path->SetToken("?user",profile/name);
            hotkey::init();
            auto hk=hotkey::inst;
            auto count=hk->GetHotkeyMap().count(command);
            auto const& m=OPT_GET("App/Hotkey Migrations")->GetListString();
            check(std::count(m.begin(),m.end(),command)==1,name+" migration marked once");
            if (name=="old" || name=="clean")
                check(count==1 && hk->Scan("Default",slash,false)==command,name+" gets one shortcut");
            if (name=="old") {
                check(hk->Scan("Audio","L",false)=="audio/scroll/left" &&
                    hk->Scan("Default","Shift-D",false)=="time/snap/end_video" &&
                    hk->Scan("Default","Shift-A",false)=="time/snap/start_video","old bindings preserved");
            }
            if (name=="default")
                check(!count && hk->Scan("Default",slash,false)=="subtitle/find","occupied default key preserved");
            if (name=="context")
                check(!count && hk->Scan("Audio",slash,false)=="audio/play/line","occupied audio key preserved");
            if (name=="context") check(!hk->GetHotkeyMap().count("studio/audio/breath") &&
                hk->Scan("Audio","Ctrl-Alt-O",false)=="audio/play/line","new bindings respect existing audio shortcuts");
            if (name=="custom")
                check(count==1 && hk->Scan("Default","Ctrl-Alt-Y",false)==command &&
                    hk->Scan("Default",slash,false).empty(),"custom binding preferred");
            if (name=="unbound") check(!count,"user can explicitly unbind after migration");
            hotkey::clear();
            hotkey::inst=nullptr;
            if (name=="old") {
                hotkey::init();
                check(hotkey::inst->GetHotkeyMap().count(command)==1 &&
                      hotkey::inst->Scan("Default",slash,false)==command,"migrated binding persists exactly once");
                hotkey::clear();
                hotkey::inst=nullptr;
            }
        }
        config::path->SetToken("?user",profile);
        OPT_SET("App/Hotkey Migrations")->SetListString(std::move(base));
    });
}

template<class T> T* bytype(wxWindow *top) {
    for (auto *child : top->GetChildren()) {
        if (auto *t=dynamic_cast<T*>(child)) return t;
        if (auto *t=bytype<T>(child)) return t;
    }
    return nullptr;
}
wxDialog *visible() {
    wxDialog *result=nullptr;
    for (auto *top : wxTopLevelWindows) {
        auto *d=dynamic_cast<wxDialog*>(top);
        if (d && d->IsShown() && d->GetTitle().Contains(wxString::FromUTF8("麻薯快捷键"))) {
            if (result) check(false,"duplicate shortcut windows");
            result=d;
        }
    }
    return result;
}
struct Fixture {
    agi::Context *c;
    wxTimer timer;
    wxStyledTextCtrl *editor;
    wxMenuBar *menuBar=nullptr;
    int itemId=wxID_NONE;
    wxDialog *dlg=nullptr;
    wxSearchCtrl *search=nullptr;
    wxListCtrl *results=nullptr;
    wxStaticText *status=nullptr;
    AssDialogue *row=nullptr;
    std::string record;
    int commits=0, step=0, total=0;
    std::unique_ptr<agi::signal::Connection> listener;
    explicit Fixture(agi::Context *context)
        : c(context), timer(c->frame), editor(c->textSelectionController->GetControl()) {}
    void press(wxWindow *target, int code, bool mods=true) {
        wxKeyEvent key(wxEVT_CHAR_HOOK);
        key.m_keyCode=code;
        key.SetId(target->GetId());
        key.SetEventObject(target);
        key.SetControlDown(mods);
        key.SetAltDown(mods);
        check(target->GetEventHandler()->ProcessEvent(key),"in-process key accepted "+hotkey::keypress_to_str(code,key.GetModifiers() & (wxMOD_ALT|wxMOD_CMD)));
    }
    void window() {
        dlg=visible();
        check(dlg && !dlg->IsModal(),"one visible modeless shortcuts dialog");
        search=bytype<wxSearchCtrl>(dlg);
        results=bytype<wxListCtrl>(dlg);
        status=dynamic_cast<wxStaticText*>(wxWindow::FindWindowByName("mochi-shortcuts-count",dlg));
        check(search && results && status,"native search, results and counter");
    }
    void unchanged() {
        check(c->ass->Events.size()==1 && c->selectionController->GetActiveLine()==row &&
            c->selectionController->GetSelectedSet()==Selection{row} && !commits &&
            row->GetEntryData()==record,"project, timing and active line unchanged");
        check(editor->GetSelectionStart()==3 && editor->GetSelectionEnd()==9 &&
            editor->GetText()==wxString::FromUTF8("来一颗麻薯"),"text and original selection unchanged");
    }
    void returned() {
        check(!visible(),"dialog closed");
        check(StudioEditorIsFirstResponder(editor->GetHandle()),"Cocoa first responder returned to editor");
        unchanged();
    }
    int count() {
        auto n=results->GetItemCount();
        log << "COUNT " << n << " " << status->GetLabel().ToStdString(wxConvUTF8) << std::endl;
        return n;
    }
    wxButton *button(char const *label) {
        auto *b=dynamic_cast<wxButton*>(wxWindow::FindWindowByLabel(wxString::FromUTF8(label),dlg));
        check(b && b->IsShown() && b->IsEnabled(),std::string("visible quiz button ")+label);
        return b;
    }
    void click(char const *label) {
        auto *b=button(label);
        wxCommandEvent ev(wxEVT_BUTTON,b->GetId());
        ev.SetEventObject(b);
        check(b->GetEventHandler()->ProcessEvent(ev),std::string("quiz responds to ")+label);
    }
    void categoriesAndQuiz() {
        auto *group=bytype<wxChoice>(dlg);
        check(group && group->GetCount()>1,"category filter populated");
        auto choose=[&](int n) {
            group->SetSelection(n);
            wxCommandEvent change(wxEVT_CHOICE,group->GetId());
            change.SetInt(n);
            change.SetEventObject(group);
            check(group->GetEventHandler()->ProcessEvent(change),"category change handled");
        };
        choose(1);
        auto n=count();
        check(n>0 && n<total,"category filters list");
        choose(0);
        check(count()==total,"reset group restores list");
        click("练 5 题");
        click("看答案");
        click("再练一次");
        for (int i=0;i<5;++i) {
            click("看答案");
            click("记住了");
        }
        button("再练 5 题");
        click("返回速查");
        check(count()==total,"five cards plus one repeat returns to search");
        unchanged();
    }
    void initialize() {
        check(c && c->frame && c->ass && editor && hotkey::inst,"native editor is ready");
#ifdef TEST_REGRESS
        RunStudioChecks(c,log);
        RunStudioTextChecks(c,log);
        beta_checks(c);
        parts_checks(c);
        audio3_checks(c);
        qc3_checks(c);
        tools_checks(c);
        if (agi::fs::Exists(c->path->Decode("?user/旧书店.mp4"))) video_checks(c);
#endif
        check(c->ass->Events.size()==1 && !c->subsController->IsModified(),"isolated blank document");
        auto *cmdptr=cmd::get(command);
        check(cmdptr && cmdptr->Validate(c) && !cmdptr->StrHelp().empty(),"registered and available");
        menuBar=wxMenuBar::MacGetCommonMenuBar();
        wxMenu *menu=nullptr;
        if (menuBar) for (size_t i=0;i<menuBar->GetMenuCount();++i) {
            if (menuBar->GetMenuLabelText(i)==wxString::FromUTF8("校对")) menu=menuBar->GetMenu(i);
        }
        check(menu && menu->GetMenuItemCount(),"校对 menu exists");
        int hits=0;
        for (size_t i=0;i<menu->GetMenuItemCount();++i) {
            auto *item=menu->FindItemByPosition(i);
            if (item && !item->IsSeparator() && item->GetItemLabelText()==cmdptr->StrMenu(c)) {
                itemId=item->GetId();
                ++hits;
            }
        }
        check(hits==1 && itemId==menu->FindItemByPosition(0)->GetId(),"one menu entry in first position");
        check(hotkey::keypress_to_str('/', wxMOD_CMD|wxMOD_ALT)==slash,"Cmd Option slash encoded correctly");
        for (auto ctx:{"Default","Subtitle Grid","Subtitle Edit Box","Audio","Video"})
            check(hotkey::inst->Scan(ctx,slash,false)==command,std::string("shortcut resolves from ")+ctx);
        row=&c->ass->Events.front();
        row->Start=1000;
        row->End=2900;
        row->Text="来一颗麻薯";
        c->ass->Commit("only test fixture",AssFile::COMMIT_DIAG_FULL);
        record=row->GetEntryData();
        c->selectionController->SetSelectionAndActive({row},row);
        c->textSelectionController->SetInsertionPoint(9);
        c->textSelectionController->SetSelection(3,9);
        editor->SetSelection(3,9);
        editor->SetFocus();
        listener=std::make_unique<agi::signal::Connection>(c->ass->AddCommitListener([this](int,const AssDialogue*){++commits;}));
    }
    void tick() {
        log << "STEP " << step << std::endl;
        switch (step++) {
          case 0:
            initialize();
            break;
          case 1:
            check(StudioEditorIsFirstResponder(editor->GetHandle()),"starting first responder is Cocoa editor");
            unchanged();
            check(!visible(),"no shortcuts window on startup");
            press(editor,'/');
            break;
          case 2:
            window();
            total=count();
            check(total>=59,"new native commands fit in shortcut listing");
            search->SetValue(wxString::FromUTF8("句尾"));
            break;
          case 3: {
            auto n=count();
            check(n>=2 && n<total,"Chinese word filters results");
            search->SetValue(wxString::FromUTF8("虚线"));
            break;
          }
          case 4: {
            auto n=count();
            check(n>=1 && n<total,"dashed line help is searchable");
            search->SetValue("zzzzzz");
            break;
          }
          case 5:
            check(count()==0,"unmatched search returns no entries");
            search->SetValue("");
            break;
          case 6:
            check(count()==total,"clearing restores all entries");
            categoriesAndQuiz();
            press(search,'/');
            break;
          case 7: {
            returned();
            wxCommandEvent event(wxEVT_MENU,itemId);
            static_cast<wxEvtHandler*>(menuBar)->ProcessEvent(event);
            break;
          }
          case 8:
            window();
            search->SetValue(wxString::FromUTF8("闪帧"));
            break;
          case 9: {
            auto n=count();
            check(n>=1 && n<total,"menu-opened window filters again");
            press(search,WXK_ESCAPE,false);
            break;
          }
          case 10: {
            returned();
            auto map=hotkey::inst->GetHotkeyMap();
            map.erase(command);
            map.erase("edit/line/word/next");
            map.emplace("edit/line/word/next", agi::hotkey::Combo("Default","edit/line/word/next","Ctrl-Alt-F10"));
            map.emplace(command, agi::hotkey::Combo("Default",command,"Ctrl-Alt-Y"));
            hotkey::inst->SetHotkeyMap(std::move(map));
            check(hotkey::inst->Scan("Default",slash,false).empty() &&
                  hotkey::inst->Scan("Default","Ctrl-Alt-Y",false)==command,"live custom toggle mapping");
            press(editor,'Y');
            break;
          }
          case 11: {
            window();
            search->SetValue("");
            break;
          }
          case 12: {
            bool live=false;
            for (long i=0; i<results->GetItemCount(); ++i)
                live |= results->GetItemText(i,0).Contains("F10");
            check(live,"list reflects custom binding of a native command");
            press(dlg,'Y');
            break;
          }
          case 13:
            returned();
            cmd::call(command,c);
            break;
          case 14:
            window();
            dlg->Close();
            break;
          case 15:
            returned();
            log << "RESULT OK " << passed << " new checks" << std::endl;
            std::_Exit(0);
        }
        timer.StartOnce(280);
    }
};
void start(agi::Context *c) {
    auto suite=std::make_shared<Fixture>(c);
    c->frame->Bind(wxEVT_TIMER,[suite](wxTimerEvent&){guarded([&] {suite->tick();});},suite->timer.GetId());
    c->frame->CallAfter([suite] {
        suite->c->frame->Raise();
        suite->editor->SetFocus();
        suite->timer.StartOnce(600);
    });
}
}
