// Executed in the isolated macOS regression harness only.
void tools_checks(agi::Context *c) {
    auto *bar = wxWindow::FindWindowByName("mochi-actions",c->frame);
    check(bar && bar->IsShown(),"native action bar is visible by default");
    for (auto [key,name] : {std::pair{"I","studio/audio/tap"},std::pair{"O","studio/audio/breath"},
                            std::pair{"Q","studio/qc/list"},std::pair{"C","studio/reference/open"},
                            std::pair{"Z","studio/review/undo"}}) {
        auto *b = wxWindow::FindWindowByName(name,bar);
        check(b && b->GetToolTipText().Contains(to_wx(std::string("⌘⌥")+key)),std::string("bar tooltip ")+name);
        for (auto zone : {"Subtitle Edit Box","Audio","Subtitle Grid"})
            check(hotkey::inst->Scan(zone,std::string("Ctrl-Alt-")+key,false)==name,std::string("new command ")+name+" in "+zone);
    }
    cmd::call("studio/actions/toggle",c);
    check(!bar->IsShown() && !OPT_GET("Studio/Action Bar")->GetBool(),"hide toolbar via persisted option");
    cmd::call("studio/actions/toggle",c);
    check(bar->IsShown(),"restore toolbar");
    auto &s = *c->subsController;
    auto &e = c->ass->Events;
    auto dir = c->path->Decode("?user");
    auto file = dir / "参考原文.srt";
    std::string contents =
        "1\n00:00:00,500 --> 00:00:01,294\n12 books\n\n"
        "2\n00:00:01,603 --> 00:00:01,999\nMissing\n\n"
        "3\n00:00:02,100 --> 00:00:04,000\nJoin\n\n"
        "4\n00:00:04,000 --> 00:00:05,000\nFirst\n\n"
        "5\n00:00:05,000 --> 00:00:06,000\nSecond\n\n";
    std::ofstream(file) << contents;
    auto& first = e.front();
    first.Start=200; first.End=1100; first.Text="{\\blur3}１３ 本书";
    for (auto [a,b] : {std::pair{2100,3000},std::pair{3000,4000},std::pair{4000,6000},std::pair{7000,8000}}) {
        auto *l = new AssDialogue;
        l->Start=a; l->End=b; l->Text="后文";
        e.push_back(*l);
    }
    c->ass->Commit("prepare reference fixture",AssFile::COMMIT_DIAG_FULL|AssFile::COMMIT_DIAG_ADDREM);
    c->selectionController->SetSelectionAndActive({&first},&first);
    s.Save(dir/"双稿.ass");
    OpenStudioReference(c,file);
    auto *dlg = dynamic_cast<wxDialog*>(wxWindow::FindWindowByName("mochi-reference"));
    check(dlg && dlg->IsShown() && IsStudioReference(c,file) && !s.IsModified(),"read-only SRT window loaded without modifying main");
    bool rejected = false;
    try { s.Save(file); } catch (agi::Exception const&) { rejected=true; }
    check(rejected && s.Filename()==dir/"双稿.ass","save-as to active reference rejected before changing file identity");
    auto *list = bytype<wxListCtrl>(dlg);
    check(list && list->GetItemCount()==6,"reference joins, splits and unmatched primary preserved");
    auto label = [&](int n,const char *text){return list->GetItemText(n).Contains(to_wx(text));};
    check(label(0,"数字不同") && label(0,"疑错位") && label(1,"疑漏句") && label(2,"多句对一") &&
          label(3,"一句对多") && label(4,"一句对多") && label(5,"仅主稿"),"reference classification");
    auto pick = [&](int i) {
        list->SetItemState(i,wxLIST_STATE_SELECTED|wxLIST_STATE_FOCUSED,wxLIST_STATE_SELECTED|wxLIST_STATE_FOCUSED);
        wxListEvent ev(wxEVT_LIST_ITEM_SELECTED,list->GetId());
        ev.SetEventObject(list);
        list->GetEventHandler()->ProcessEvent(ev);
    };
    auto button = [&](const char *title, bool invoke=true) {
        auto *b = dynamic_cast<wxButton*>(wxWindow::FindWindowByLabel(to_wx(title),dlg));
        check(b!=nullptr,std::string("reference button ")+title);
        if (invoke) {
            check(b->IsEnabled(),std::string("enabled ")+title);
            wxCommandEvent ev(wxEVT_BUTTON,b->GetId());
            ev.SetEventObject(b);
            b->GetEventHandler()->ProcessEvent(ev);
        }
        return b;
    };
    pick(2);
    check(!button("取参考时间",false)->IsEnabled(),"ambiguous timing transfer blocked");
    pick(0);
    button("与主稿当前行对齐");
    check(!label(0,"疑错位") && !s.IsModified(),"apply a temporary offset without editing");
    button("归零");
    pick(0);
    button("取参考时间");
    check(e.front().Start.GetMilliseconds()==500 && e.front().End.GetMilliseconds()==1290 &&
          e.front().Text.get()=="{\\blur3}１３ 本书" && s.IsModified(),"transfer quantizes to ASS and keeps original text");
    pick(1);
    button("补空行");
    auto *now = c->selectionController->GetActiveLine();
    check(e.size()==6 && now->Text.get().empty() && now->Start.GetMilliseconds()==1600 && now->End.GetMilliseconds()==2000 &&
          now->Style.get()=="Default" && label(1,"待填"),"insert one blank translated cue in order");
    s.Undo();
    check(e.size()==5 && !button("取参考时间",false)->IsEnabled(),"stale reference selection invalidated on undo");
    s.Undo();
    check(e.front().Start.GetMilliseconds()==200 && !s.IsModified(),"both reference operations undo separately");
    e.front().Text="{\\move(0,0,30,30)}１３ 本书";
    c->ass->Commit("test animated line",AssFile::COMMIT_DIAG_TEXT);
    button("归零");
    pick(0);
    check(!button("取参考时间",false)->IsEnabled(),"timed effects protected, unlike static blur");
    s.Undo();
    std::ifstream input(file);
    check(std::string(std::istreambuf_iterator<char>(input),{})==contents,"reference bytes unchanged");
    auto ass = dir / "参考.ass";
    std::ofstream(ass) << "[Script Info]\nScriptType: v4.00+\n\n"
        "[Aegisub Project Garbage]\nVideo File: nonexistent.mp4\n\n"
        "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
        "Comment: 0,0:00:00.10,0:00:01.00,Default,,0,0,0,,ignored\n"
        "Dialogue: 0,0:00:00.20,0:00:01.10,Default,,0,0,0,,{\\blur5}13 books\n";
    OpenStudioReference(c,ass);
    check(!IsStudioReference(c,file) && IsStudioReference(c,ass) && !c->project->VideoProvider() &&
          list->GetItemCount()==5 && label(0,"匹配"),"ASS replaces SRT, ignoring comments, links and tag digits");
    auto guardExport = [&](agi::fs::path const& path) {
        bool blocked = false;
        try { AssExporter(c).Export(path,"UTF-8",nullptr); }
        catch (agi::InvalidInputException const& ex) { blocked=ex.GetMessage().find("只读参考稿")!=std::string::npos; }
        check(blocked,"export refused on active reference: "+path.filename().string());
    };
    guardExport(ass);
    auto sample = dir / "compare-digits.srt";
    auto compareAmounts = [&](const char *text,const char *ref,const char *status) {
        e.front().Text=std::string(text);
        c->ass->Commit("amount",AssFile::COMMIT_DIAG_TEXT);
        std::ofstream(sample)<<"1\n00:00:00,200 --> 00:00:01,100\n"<<ref<<"\n\n";
        OpenStudioReference(c,sample);
        check(label(0,status),std::string("compare ")+text+" with "+ref);
    };
    compareAmounts("1.05","1.5","数字不同");
    compareAmounts("-14","14","数字不同");
    compareAmounts("＋１４","−14","数字不同");
    compareAmounts("1,200","1200","匹配");
    compareAmounts("1.50","1.5","匹配");
    compareAmounts("04","4","匹配");
    compareAmounts("12","13","数字不同");
    compareAmounts("2026年04月05日","2026-4-5","匹配");
    compareAmounts("2026.04.05","2026/04/06","数字不同");
    compareAmounts("＄１，２００．０５","1200.05 美元","匹配");
    compareAmounts("1,200元","$1200.00","币种不同");
    compareAmounts("－０５．０５","-5.05","匹配");
    auto *other=&*std::next(e.begin());
    other->Style="Screen";
    e.front().Text="费用 1.05 元";
    c->ass->Commit("decimal",AssFile::COMMIT_DIAG_FULL);
    c->selectionController->SetSelectionAndActive({&e.front()},&e.front());
    std::string original="1\n00:00:00,500 --> 00:00:01,294\n费用 1.5 元\n\n";
    std::ofstream(sample)<<original;
    OpenStudioReference(c,sample);
    check(label(0,"数字不同") && button("取参考时间",false)->IsEnabled(),"decimal discrepancy and matching active line");
    auto *take=button("取参考时间",false);
    c->selectionController->SetSelectionAndActive({other},other);
    check(list->GetNextItem(-1,wxLIST_NEXT_ALL,wxLIST_STATE_SELECTED)<0 && !take->IsEnabled(),
          "changing to filtered style clears obsolete write target");
    pick(0);
    check(!take->IsEnabled() && button("与主稿当前行对齐",false)->IsEnabled(),
          "manual reference selection for offset never writes an inactive main row");
    wxCommandEvent stale(wxEVT_BUTTON,take->GetId());
    stale.SetEventObject(take);
    take->GetEventHandler()->ProcessEvent(stale);
    check(e.front().Start.GetMilliseconds()==200 && c->selectionController->GetActiveLine()==other,
          "stale transfer button cannot affect the old main row");
    button("与主稿当前行对齐");
    c->selectionController->SetSelectionAndActive({&e.front()},&e.front());
    button("归零");
    check(take->IsEnabled(),"follow resumes when returning to a visible cue");
    auto alias=dir/"reference-alias.srt",hard=dir/"reference-hardlink.srt";
    std::filesystem::create_symlink(sample,alias);
    std::filesystem::create_hard_link(sample,hard);
    for (auto const& path:{sample,alias,hard}) {
        guardExport(path);
        bool protectedSave=false;
        try { s.Save(path); } catch (agi::InvalidInputException const&) { protectedSave=true; }
        check(protectedSave,"saving refuses reference alias");
    }
    std::ifstream afterExport(sample);
    check(std::string(std::istreambuf_iterator<char>(afterExport),{})==original,"reference still byte-identical after denied exports");
    auto safeExport=dir/"safe-export.srt";
    AssExporter(c).Export(safeExport,"UTF-8",nullptr);
    check(std::filesystem::file_size(safeExport)>0,"unrelated export path stays writable");
    e.front().Text=""; e.front().Start=0; e.front().End=2000;
    c->ass->Commit("empty main",AssFile::COMMIT_DIAG_FULL);
    auto twoRefs=dir/"two-ref.srt";
    std::ofstream(twoRefs)<<"1\n00:00:00,000 --> 00:00:01,000\nFirst\n\n2\n00:00:01,000 --> 00:00:02,000\nSecond\n\n";
    OpenStudioReference(c,twoRefs);
    check(label(0,"待填") && label(1,"待填") && label(0,"一句对多"),"blank translation survives split classification");
    auto pendingFilter=[&] {
        for (auto *child : dlg->GetChildren()) {
            auto *choice=dynamic_cast<wxChoice*>(child);
            if (!choice||!choice->SetStringSelection(to_wx("漏句与待填"))) continue;
            wxCommandEvent ev(wxEVT_CHOICE,choice->GetId());
            ev.SetEventObject(choice);
            ev.SetInt(choice->GetSelection());
            choice->GetEventHandler()->ProcessEvent(ev);
            return;
        }
        check(false,"missing/empty filter present");
    };
    pendingFilter();
    check(list->GetItemCount()==2,"both sides of a split remain in the pending filter");
    e.front().End=500; other->Start=500; other->End=1000; other->Style="Default";
    c->ass->Commit("empty merge",AssFile::COMMIT_DIAG_FULL);
    button("归零");
    check(list->GetItemCount()==2 && label(0,"待填") && label(0,"多句对一"),
          "many-to-one cue group preserves a missing translation");
    c->project->CloseSubtitles();
    check(!IsStudioReference(c,twoRefs) && !s.IsModified() && e.size()==1,"reference detaches when replacing the main document");
    log << "TOOLS AND REFERENCE PASS" << std::endl;
}
