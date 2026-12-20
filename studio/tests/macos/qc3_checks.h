// Included in keytests, only from the isolated regression harness.
void qc3_checks(agi::Context *c) {
    auto& p=*c->project;
    auto& r=*c->studioReview;
    auto& events=c->ass->Events;
    check(events.size()==1 && !p.VideoProvider() && !p.AudioProvider() &&
          !c->subsController->HasFilename() && !c->subsController->IsModified(),
          "whole-script checks use a disposable blank project");
    log<<"START full-script QC and filtered review"<<std::endl;
    auto oldLimit=OPT_GET("Subtitle/Character Limit")->GetInt();
    auto oldWarn=OPT_GET("Subtitle/Character Counter/CPS Warning Threshold")->GetInt();
    OPT_SET("Subtitle/Character Limit")->SetInt(5);
    OPT_SET("Subtitle/Character Counter/CPS Warning Threshold")->SetInt(6);
    p.LoadVideo("?dummy:25:300:640:360:0:0:0:c");
    auto keys=c->path->Decode("?user/qc-cuts.txt");
    std::ofstream(keys)<<"# keyframe format v1\nfps 25\n0\n24\n";
    p.LoadKeyframes(keys);
    check(p.VideoProvider() && p.Timecodes().IsLoaded() && p.Keyframes().size()==2,
          "QC sample with 300 frames and a nearby keyframe");
    auto add=[&](int a,int b,const char *text) {
        auto *d=new AssDialogue;
        d->Start=a; d->End=b; d->Text=std::string(text);
        events.push_back(*d);
        return d;
    };
    auto *first=&events.front();
    first->Style="Default";
    first->Start=0; first->End=1000; first->Text="TODO  （这行还在整理，，";
    auto *second=add(1040,2000,"TODO  （这行还在整理，，");
    add(1880,2040,"三");
    add(2050,2070,"四");
    add(2100,2100,"五");
    add(3000,3400," ");
    add(4000,5000,"{\\i1缺少右括号");
    auto *bad=add(5500,6000,"样式");
    bad->Style="missing-qc-style";
    bad->Margin[0]=9999;
    add(7000,8000,"{\\pos(200,60)}TODO");
    add(8000,8100,"TODO")->Comment=true;
    add(11400,12400,"越界");
    add(1060,1800,"异层")->Layer=10;
    add(300,1200,"异样式")->Style="different-qc-style";
    c->ass->Commit("QC sample",AssFile::COMMIT_DIAG_ADDREM | AssFile::COMMIT_DIAG_FULL);
    c->selectionController->SetSelectionAndActive({first},first);
    r.Reset();
    struct Hook final : wxModalDialogHook {
        std::function<int(wxDialog*)> handle;
        int Enter(wxDialog *d) override { return handle(d); }
    } hook;
    hook.Register();
    int pass=0;
    auto u=[](const char *s){ return wxString::FromUTF8(s); };
    hook.handle=[&](wxDialog *d) {
        ++pass;
        check(d->GetTitle()==u("全片智能质检"),"QC native window reached");
        wxChoice *filter=nullptr;
        wxListCtrl *list=nullptr;
        wxCheckListBox *styles=nullptr;
        for (auto *child:d->GetChildren()) {
            if (auto *x=dynamic_cast<wxChoice*>(child)) filter=x;
            if (auto *x=dynamic_cast<wxListCtrl*>(child)) list=x;
            if (auto *x=dynamic_cast<wxCheckListBox*>(child)) styles=x;
        }
        check(filter && list && styles && styles->GetCount()==3,"QC filters include undefined styles");
        auto trigger=[](wxWindow *w,wxEventType type) {
            wxCommandEvent e(type,w->GetId());
            e.SetEventObject(w);
            return w->GetEventHandler()->ProcessEvent(e);
        };
        auto choose=[&](const char *label) {
            check(filter->SetStringSelection(u(label)) && trigger(filter,wxEVT_CHOICE),
                  std::string("select QC filter ")+label);
        };
        auto click=[&](const char *name) {
            auto *btn=dynamic_cast<wxButton*>(wxWindow::FindWindowByLabel(u(name),d));
            check(btn && btn->IsEnabled() && trigger(btn,wxEVT_BUTTON),std::string("QC button ")+name);
        };
        auto toggle=[&](const char *name) {
            auto *box=dynamic_cast<wxCheckBox*>(wxWindow::FindWindowByLabel(u(name),d));
            check(box!=nullptr,std::string("QC checkbox ")+name);
            box->SetValue(!box->GetValue());
            check(trigger(box,wxEVT_CHECKBOX),"QC checkbox refreshed");
        };
        if (pass==1) {
            for (unsigned i=1;i<filter->GetCount();++i) {
                bool matched=false;
                for (long j=0;j<list->GetItemCount();++j)
                    if (list->GetItemText(j,2)==filter->GetString(i)) matched=true;
                check(matched,"QC detects "+filter->GetString(i).ToStdString(wxConvUTF8));
            }
            choose("字幕重叠");
            check(list->GetItemCount()==1 && list->GetItemText(0)=="3",
                  "QC finds a multi-frame overlap without mixing styles or layers");
            toggle("合并同层样式");
            check(list->GetItemCount()>1,"QC can combine speaking styles on the same layer");
            toggle("合并同层样式");
            choose("译注占位");
            check(list->GetItemCount()==2,"QC skips comments and positioned effects");
            toggle("跳过特效");
            check(list->GetItemCount()==3,"QC optionally includes effects while skipping comments");
            toggle("跳过特效");
            choose("样式异常");
            click("仅当前");
            check(!list->GetItemCount(),"QC restricts scan to active dialogue style");
            click("全选");
            check(list->GetItemCount()==2,"QC restores other styles");
            choose("闪帧或短缝");
            check(list->GetItemCount()==1 && list->GetItemText(0)=="2","QC isolates the one-frame gap");
            click("试听");
            check(c->videoController->IsPlaying(),"QC preview starts playback without leaving the list");
            click("忽略此项");
            click("重新扫描");
            check(!list->GetItemCount(),"ignored QC item stays hidden after rescan");
            toggle("只看已忽略");
            check(list->GetItemCount()==1,"QC can inspect ignored items");
            click("恢复此项");
            toggle("只看已忽略");
            check(list->GetItemCount()==1,"QC restoration is non-destructive");
            return int(wxID_OK);
        }
        choose("译注占位");
        if (pass==2) {
            check(list->GetItemCount()==2,"filtered QC queue ready");
            return int(wxID_FORWARD);
        }
        check(!list->GetItemCount(),"resolved and acknowledged QC findings remain out of pending");
        toggle("只看已忽略");
        check(list->GetItemCount()==1 && list->GetItemText(0)=="1","QC acknowledgment stored separately");
        return int(wxID_CANCEL);
    };
    cmd::call("studio/qc/list",c);
    check(c->selectionController->GetActiveLine()==second && c->videoController->GetFrameN()==25 &&
          r.Collect().empty(),"QC locates actual blank frame without editing subtitles");
    cmd::call("studio/qc/list",c);
    check(r.InFlow() && c->selectionController->GetActiveLine()==first,
          "filtered QC queue starts at selected finding");
    r.Confirm();
    check(r.InFlow() && c->selectionController->GetActiveLine()==second && r.Collect().empty(),
          "acknowledging one QC finding advances without consuming ordinary reviews");
    second->Text="已解决";
    c->ass->Commit("QC live edit",AssFile::COMMIT_DIAG_TEXT);
    r.Skip();
    check(!r.InFlow() && r.Collect().size()==1 && r.Collect()[0].id==second->Id,
          "resolved QC item disappears dynamically and ordinary edit still needs review");
    cmd::call("studio/qc/list",c);
    auto *fresh = add(9000,9800,"TODO");
    fresh->Style="NewlyUsed";
    auto *tag = add(10100,11100,"{\\fnTODOFont}Ready");
    add(11120,11900,"{\\blurX}Ready");
    c->ass->Commit("new style and tags",AssFile::COMMIT_DIAG_ADDREM|AssFile::COMMIT_DIAG_FULL);
    hook.handle=[&](wxDialog *d) {
        auto *table=bytype<wxListCtrl>(d);
        auto *box=bytype<wxCheckListBox>(d);
        auto *filter=bytype<wxChoice>(d);
        int n=box->FindString("NewlyUsed");
        check(n>=0 && box->IsChecked(n) && table->GetItemCount()==1 &&
              table->GetItemText(0)==wxString::Format("%d",fresh->Row+1),
              "all styles includes newly used styles; font names do not trigger TODO");
        auto emit=[](wxWindow *w,wxEventType type) {
            wxCommandEvent event(type,w->GetId());
            event.SetEventObject(w);
            w->GetEventHandler()->ProcessEvent(event);
        };
        filter->SetStringSelection(u("标签异常"));
        emit(filter,wxEVT_CHOICE);
        bool invalid=false, valid=false;
        for(long i=0;i<table->GetItemCount();++i) {
            invalid |= table->GetItemText(i)==wxString::Format("%d",tag->Row+2);
            valid |= table->GetItemText(i)==wxString::Format("%d",tag->Row+1);
        }
        check(invalid && !valid,"malformed numeric blur caught; valid font name accepted");
        filter->SetStringSelection(u("译注占位"));
        emit(filter,wxEVT_CHOICE);
        return int(wxID_FORWARD);
    };
    cmd::call("studio/qc/list",c);
    fresh->Style="NewDuringFlow";
    c->ass->Commit("restyle during QC",AssFile::COMMIT_DIAG_META);
    check(r.InFlow() && r.CanConfirm(StudioReview::ByFilter),"live QC retains new style in all-styles scope");
    r.ToggleFlow();
    hook.handle=[&](wxDialog *d) {
        auto *b=wxWindow::FindWindowByLabel(u("仅当前"),d);
        wxCommandEvent event(wxEVT_BUTTON,b->GetId());
        event.SetEventObject(b);
        b->GetEventHandler()->ProcessEvent(event);
        return int(wxID_CANCEL);
    };
    cmd::call("studio/qc/list",c);
    add(7500,8200,"TODO")->Style="Another";
    c->ass->Commit("another style",AssFile::COMMIT_DIAG_ADDREM);
    hook.handle=[&](wxDialog *d) {
        auto *box=bytype<wxCheckListBox>(d);
        int n=box->FindString("Another");
        check(n>=0 && !box->IsChecked(n),"explicit style restriction survives new styles");
        return int(wxID_CANCEL);
    };
    cmd::call("studio/qc/list",c);
    hook.Unregister();
    check(pass==3,"all QC dialog actions completed");
    p.CloseVideo();
    p.CloseKeyframes();
    p.CloseSubtitles();
    OPT_SET("Subtitle/Character Limit")->SetInt(oldLimit);
    OPT_SET("Subtitle/Character Counter/CPS Warning Threshold")->SetInt(oldWarn);
    check(!c->subsController->IsModified() && events.size()==1 && !r.InFlow(),"QC fixture restored blank state");
}
