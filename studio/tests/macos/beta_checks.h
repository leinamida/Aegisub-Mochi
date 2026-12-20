// Only invoked from the isolated regression build, after the old synthetic suites.
void beta_checks(agi::Context *c) {
    auto &r=*c->studioReview;
    auto &s=*c->subsController;
    auto *p=c->project.get();
    auto &events=c->ass->Events;
    auto dir=c->path->Decode("?user");
    auto a=dir/"旧书店.ass", b=dir/"校对副本.ass";
    auto load=[&](auto path){p->LoadSubtitles(path,"UTF-8",false);};
    auto label=[](int key){ return std::string("Ctrl-Alt-")+char('0'+key); };
    for (auto [key,name]:{std::pair{7,"flow"},std::pair{8,"confirm"},std::pair{9,"replay"}})
        for (auto zone : {"Subtitle Edit Box","Audio","Subtitle Grid"})
            check(hotkey::inst->Scan(zone,label(key),false)==std::string("studio/review/")+name,"Beta 3 shortcut "+label(key)+" "+zone);
    auto &first=events.front();
    first.Text="初稿";
    first.Start=500;
    first.End=900;
    auto *second=new AssDialogue;
    second->Text="第二行";
    second->Start=1000;
    second->End=2000;
    events.push_back(*second);
    auto *third=new AssDialogue;
    third->Text="原稿第三行";
    third->Start=2500;
    third->End=3500;
    events.push_back(*third);
    c->ass->Commit("seed",AssFile::COMMIT_DIAG_FULL);
    r.Reset();
    s.Save(a);
    check(s.HasFilename() && !s.IsModified(),"real save and normal edit state");
    c->selectionController->SetSelectionAndActive({&first},&first);
    r.Mark(0);
    first.Text="【引号】\"" "\\" "检查";
    second->End=2010;
    third->Comment=true;
    c->ass->Commit("rev",AssFile::COMMIT_DIAG_FULL);
    auto all=r.Collect();
    check(all.size()==4,"mark, text, time, deleted items tracked");
    r.Done(all[2]);
    s.Save(a);
    int old=first.Id;
    p->CloseSubtitles();
    check(r.Collect().empty(),"untitled state does not inherit previous session");
    load(a);
    check(events.front().Id!=old,"reopening assigns fresh runtime IDs");
    all=r.Collect();
    check(all.size()==3 && all[0].serial && all[0].id==events.front().Id && all[0].before && all[0].after && all[1].before && all[1].after &&
        all[0].before->text=="初稿" && all[1].before->text=="初稿" && all[1].after->text==events.front().Text.get() &&
        !all[2].after, "reopen restores original, checked state, mark, deletion and quote escaping");
    cmd::call("studio/review/flow",c);
    check(r.InFlow() && c->selectionController->GetActiveLine()==&events.front(),"flow starts on restored mark");
    cmd::call("studio/review/replay",c);
    check(r.Collect().size()==3 && r.InFlow(),"replay does not confirm");
    cmd::call("studio/review/confirm",c);
    check(r.InFlow() && r.Collect().size()==2,"approve mark and queue next change");
    events.front().Text="核对时改字";
    c->ass->Commit("flowedit",AssFile::COMMIT_DIAG_TEXT);
    r.Confirm();
    check(r.Collect().size()==1 && !r.Collect()[0].after,"flow confirms edited version, not the original");
    r.Skip();
    check(r.InFlow() && r.Collect().size()==1,"skip preserves last pending item");
    r.Confirm();
    check(!r.InFlow() && r.Collect().empty(),"flow automatically stops at end");
    s.Save(a);
    p->CloseSubtitles();
    load(a);
    check(r.Collect().empty(),"approved revisions survive close");
    events.front().Text="再次改动";
    c->ass->Commit("rev2",AssFile::COMMIT_DIAG_TEXT);
    check(r.Collect().size()==1,"further modification reopens checked item");
    s.Save(b);
    r.Mark(1);
    check(!s.IsModified(),"a standalone mark leaves subtitle save state untouched");
    p->CloseSubtitles();
    load(a);
    check(r.Collect().empty(),"Save As keeps old journal independent");
    p->CloseSubtitles();
    load(b);
    check(r.Collect().size()==2,"Save As and post-save mark persisted independently");
    r.ToggleFlow();
    p->CloseSubtitles();
    check(!r.InFlow(),"closing project hides native flow bar");
    { std::ofstream out(b,std::ios::app); out << "Dialogue: 0,0:00:05.00,0:00:06.00,Default,,0,0,0,,外部改稿" << std::endl; }
    load(b);
    check(events.size()==4 && r.Collect().empty(),"external edit cannot inherit stale runtime IDs");
    r.Mark(3); r.Reset();
    p->CloseSubtitles(); load(b);
    check(r.Collect().empty(),"new round persists its reset state");
    p->CloseSubtitles();
    // Whitespace normalized by the ASS reader must not orphan a whole queue.
    auto spaces=dir/"带空格.ass";
    auto reopen=[&](auto const& file) { p->CloseSubtitles(); load(file); };
    auto &line=events.front();
    line.Text="原文"; line.Start=500; line.End=1800;
    c->ass->Commit("seed",AssFile::COMMIT_DIAG_FULL);
    r.Reset();
    s.Save(spaces);
    r.Mark(1);
    line.Text="新译文 ";
    line.Actor="店员 ";
    c->ass->Commit("trim",AssFile::COMMIT_DIAG_FULL);
    s.Save(spaces);
    reopen(spaces);
    all=r.Collect();
    check(all.size()==2 && all[0].serial && all[1].before->text=="原文" &&
          all[1].after->text=="新译文" && all[1].after->actor=="店员",
          "trailing spaces in ASS text and actor survive as normalized revisions");
    r.Reset();
    events.front().Margin={8,15,100};
    c->ass->Commit("margins",AssFile::COMMIT_DIAG_META);
    all=r.Collect();
    check(all.size()==1 && all[0].label=="边距" && all[0].before->margin[2]==0 &&
          all[0].after->margin[2]==100,"margin-only revision is visible");
    s.Save(spaces);
    reopen(spaces);
    check(r.Collect().size()==1 && r.Collect()[0].after->margin==std::array<int,3>{8,15,100},
          "left right and vertical margins round trip");
    r.Done(r.Collect()[0]);
    events.front().Margin[0]=7;
    c->ass->Commit("left",AssFile::COMMIT_DIAG_META);
    check(r.Collect().size()==1,"new margin reopens an approved change");
    r.Mark(1);
    s.Save(spaces);
    auto summary=dynamic_cast<wxStaticText*>(wxWindow::FindWindowByName("mochi-review-summary",c->frame));
    auto text=[&] { return summary?summary->GetLabel():wxString(); };
    r.ToggleFlow();
    check(summary && text().Contains(wxString::FromUTF8("全部待查 2")),"flow bar starts at two items");
    r.Mark(2);
    check(text().Contains(wxString::FromUTF8("全部待查 3")),"adding a mark refreshes the active queue");
    c->subsController->Undo();
    check(text().Contains(wxString::FromUTF8("全部待查 2")),"undo updates the queue without changing focus");
    c->subsController->Redo();
    check(text().Contains(wxString::FromUTF8("全部待查 3")),"redo restores the pending count");
    struct ChooseMarks final : wxModalDialogHook {
        int Enter(wxDialog* d) override {
            for (auto *child:d->GetChildren()) if (auto *f=dynamic_cast<wxChoice*>(child)) {
                f->SetSelection(1);
                wxCommandEvent e(wxEVT_CHOICE,f->GetId());
                e.SetEventObject(f);
                e.SetInt(1);
                f->GetEventHandler()->ProcessEvent(e);
                return wxID_FORWARD;
            }
            return wxID_CANCEL;
        }
    } selectMarks;
    selectMarks.Register();
    r.List();
    selectMarks.Unregister();
    check(r.InFlow() && text().Contains(wxString::FromUTF8("手动标记 2")),"only marks in filtered queue");
    r.Skip();
    r.ToggleFlow();
    r.ToggleFlow();
    check(text().Contains(wxString::FromUTF8("手动标记 2")) && text().Contains(wxString::FromUTF8("没听清")),
          "exit and resume preserves scope and cursor");
    reopen(spaces);
    auto *reviewEditor=c->textSelectionController->GetControl();
    auto savedText=events.front().Text.get();
    c->subsGrid->SetFocus();
    r.ToggleFlow();
    check(!StudioEditorIsFirstResponder(reviewEditor->GetHandle()) && !s.IsModified() &&
          events.front().Text.get()==savedText,"starting review from the grid does not move focus into the editor or insert text");
    reviewEditor->SetFocus();
    r.Replay();
    check(StudioEditorIsFirstResponder(reviewEditor->GetHandle()) && !s.IsModified() &&
          events.front().Text.get()==savedText,"replay from the editor keeps edit focus without inserting text");
    check(text().Contains(wxString::FromUTF8("手动标记 2")) && text().Contains(wxString::FromUTF8("没听清")),
          "reopen restores filter and second manual mark");
    r.Confirm(); r.Confirm();
    check(!r.InFlow() && r.Collect().size()==1,"ending a filtered round never approves hidden changes");
    r.ToggleFlow();
    check(r.InFlow() && text().Contains(wxString::FromUTF8("全部待查 1")),
          "finishing the scope leaves the next round accessible");
    r.Confirm();
    r.Mark(1);
    auto original=dir/"保留.ass";
    std::filesystem::copy_file(spaces,original);
    p->CloseSubtitles();
    { std::ofstream out(spaces,std::ios::app); out<<"Dialogue: 0,0:00:03.00,0:00:04.00,Default,,0,0,0,,换稿\n"; }
    load(spaces);
    check(events.size()==2 && r.Collect().empty(),"changed disk script starts isolated");
    r.Mark(2);
    reopen(spaces);
    check(r.Collect().size()==1 && r.Collect()[0].label=="没听清","new mark after mismatch has its own journal");
    p->CloseSubtitles();
    std::filesystem::copy_file(original,spaces,std::filesystem::copy_options::overwrite_existing);
    load(spaces);
    check(r.Collect().size()==1 && r.Collect()[0].label=="时间轴","restoring the old script recovers protected progress");
    p->CloseSubtitles();

    auto seedSrt=[&](auto const& path, std::string time, std::string text) {
        { std::ofstream out(path); out<<"1\n00:00:00,000 --> 00:00:02,000\n甲\n\n2\n"
           <<time<<" --> 00:00:04,000\n"<<text<<"\n\n"; }
        load(path);
    };
    auto overlap=dir/"交叠.srt";
    seedSrt(overlap,"00:00:01,960","乙");
    r.Mark(1);
    events.back().Text="乙改";
    c->ass->Commit("edit",AssFile::COMMIT_DIAG_TEXT);
    s.Save(overlap);
    check(events.size()==2 && r.Collect().size()==2,"saving overlapping SRT leaves live editor IDs intact");
    reopen(overlap);
    all=r.Collect();
    check(events.size()==3 && all.size()==2 && all[0].serial && all[0].id==events.front().Id &&
          all[1].before->text=="乙" && all[1].after->text=="乙改" && !all[1].timing,
          "overlap split restores one mark and one real edit without false retiming");
    r.Done(all[1]);
    reopen(overlap);
    check(r.Collect().size()==1 && r.Collect()[0].serial,"approval on split SRT survives reopening");
    p->CloseSubtitles();
    auto merged=dir/"合并.srt";
    seedSrt(merged,"00:00:02,000","甲");
    r.Mark(0);
    auto *lastRow=&events.back();
    c->selectionController->SetSelectionAndActive({lastRow},lastRow);
    r.Mark(2);
    s.Save(merged);
    reopen(merged);
    all=r.Collect();
    check(events.size()==1 && all.size()==2 && all[0].serial && all[1].serial &&
          all[0].id==events.front().Id && all[1].id==events.front().Id,
          "merged equal SRT cues preserve both independent marks");
    p->CloseSubtitles();
    auto ms=dir/"毫秒.srt";
    seedSrt(ms,"00:00:02,001","乙");
    r.Mark(0);
    p->CloseSubtitles();
    seedSrt(ms,"00:00:02,004","乙");
    check(r.Collect().empty(),"external three millisecond edit invalidates stale SRT bindings");
    p->CloseSubtitles();
    // An original Beta 3 journal used a digest of the untrimmed ASS
    // event and did not encode margins, millisecond edges or scope.
    auto legacy=dir/"legacy.ass";
    auto fnv=[](std::string const& in) {
        uint64_t n=14695981039346656037ULL;
        for (unsigned char ch:in) n=(n^ch)*1099511628211ULL;
        return std::to_string(n);
    };
    events.front().Text="legacy ";
    events.front().Margin[2]=42;
    c->ass->Commit("legacy",AssFile::COMMIT_DIAG_FULL);
    s.Save(legacy);
    auto raw=events.front().GetEntryData()+"\n";
    p->CloseSubtitles();
    auto key=std::filesystem::weakly_canonical(legacy).string();
    auto record=dir/"review"/(fnv(key)+".review");
    std::ostringstream body;
    body<<std::quoted(key)<<" "<<fnv(raw)<<" 1\n72\n1\n"
        <<"72 0 5000 0 \"old\" \"Default\" \"\" \"\"\n0\n1\n"
        <<"72 0 1 \"时间轴\" 0\n72 1\n";
    { std::ofstream out(record); out<<"MochiReview/1 "<<fnv(body.str())<<"\n"<<body.str(); }
    load(legacy);
    all=r.Collect();
    check(all.size()==2 && all[0].serial && all[1].before && all[1].before->text=="old" &&
          all[1].before->margin[2]==42 && all[1].after->text=="legacy",
          "compatible Beta 3 v1 record with trailing space and nonzero margin");
    r.Done(all[0]);
    reopen(legacy);
    check(r.Collect().size()==1 && r.Collect()[0].before->text=="old",
          "continued v1 progress survives upgrade and reopen");
    p->CloseSubtitles();
    log<<"BETA 3 REVIEW PASS"<<std::endl;
}
