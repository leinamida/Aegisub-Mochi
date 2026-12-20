// Included from RunStudioChecks. Never linked in release.
{
    log << "START Studio 2 session, menu, review playback and frame issues" << std::endl;
    project->LoadVideo(dummy_mru.GetEntry("Video", 0));
    auto &review = *c->studioReview;
    auto findMenu = [&](auto& self, wxMenu *m, wxString name) -> int {
        int hits = 0;
        for (size_t j=0;j<m->GetMenuItemCount();++j) {
            auto *i=m->FindItemByPosition(j);
            if (i->GetSubMenu()) hits+=self(self,i->GetSubMenu(),name);
            else if (!i->IsSeparator() && i->GetItemLabelText()==name) ++hits;
        }
        return hits;
    };
    auto option = wxMOD_CMD | wxMOD_ALT;
    Binding added[] = {
        {"audio/studio/link",'L',option}, {"audio/studio/labels",0,0},
        {"audio/studio/snap",0,0}, {"audio/studio/preview",0,0},
        {"audio/studio/hear/start",'B',option}, {"audio/studio/hear/end",'E',option},
        {"audio/studio/cut/earlier",'1',option}, {"audio/studio/cut/later",'2',option},
        {"time/qc/next",'G',option}, {"time/qc/list",'G',wxMOD_CMD|wxMOD_SHIFT},
        {"edit/line/word/prev",'U',option}, {"edit/line/word/next",'J',option},
        {"studio/mark/translation",'3',option}, {"studio/mark/timing",'4',option},
        {"studio/mark/audio",'5',option}, {"studio/mark/sign",'6',option},
        {"studio/review/list",'R',option}, {"studio/review/next",'N',option},
        {"studio/review/play",'P',option}, {"studio/review/reset",0,0}
    };
    for (auto &b:added) {
        auto command = cmd::get(b.id);
        check(findMenu(findMenu,menu,command->StrMenu(c))==1 && !command->StrHelp().empty(),
              std::string("one native menu item ")+b.id);
        if (b.key) {
            auto key = hotkey::keypress_to_str(b.key,b.modifiers);
            check(hotkey::inst->Scan("Subtitle Edit Box",key,false)==b.id &&
                  hotkey::inst->Scan("Audio",key,false)==b.id &&
                  hotkey::inst->Scan("Subtitle Grid",key,false)==b.id, std::string(b.id)+" mapped to "+key);
        }
    }
    activate(0);
    row(0)->Start=0; row(0)->End=1000;
    row(3)->Start=1030; row(3)->End=2000;
    row(4)->Start=1960; row(4)->End=2800;
    row(5)->Start=2810; row(5)->End=2830;
    for (size_t j=6;j<events.size();++j) row(j)->Comment=true;
    c->ass->Commit("QC rows",AssFile::COMMIT_DIAG_FULL);
    review.Reset();
    auto clean=snapshot();
    int played=-1;
    agi::signal::Connection playSpy(audio->AddPlaybackPositionListener([&](int ms){played=ms;}));
    dispatch('G',true,false);
    check(only(3) && video->GetFrameN()==25 && played==650,"frame gap, skip signs and comments, exact frame and audio");
    audio->Stop();
    cmd::call("time/qc/next",c);
    check(only(4) && video->GetFrameN()==49,"overlap 1 frame");
    audio->Stop();
    cmd::call("time/qc/next",c);
    check(only(5),"positive duration with zero frames");
    audio->Stop();
    cmd::call("time/qc/next",c);
    check(only(3) && snapshot()==clean,"next issue wraps without edits");
    audio->Stop();
    int listCount=-1;
    dialogs.handle=[&](wxDialog *d) {
        for (auto *child : d->GetChildren()) if(auto *box=dynamic_cast<wxListBox*>(child)) listCount=box->GetCount();
        return wxID_CANCEL;
    };
    cmd::call("time/qc/list",c);
    check(listCount==3 && only(3),"QC window lists three results, cancel retains selection");
    // Run native controls via the modal hook. All changes are undone before
    // handing the synthetic file back to the original review checks below.
    {
        log << "START Beta 3 flash repair dialog" << std::endl;
        auto countDialog = dialogs.handle;
        activate(0);
        auto button = [](wxDialog* d, char const* label) {
            return dynamic_cast<wxButton*>(wxWindow::FindWindowByLabel(wxString::FromUTF8(label),d));
        };
        auto pressButton = [&](wxButton* b) {
            wxCommandEvent event(wxEVT_BUTTON,b->GetId());
            event.SetEventObject(b);
            return b->GetEventHandler()->ProcessEvent(event);
        };
        dialogs.handle = [&](wxDialog* d) {
            auto* fix = button(d,"修复并跳下一处");
            check(fix && !fix->IsEnabled(),"QC refuses to align a pair on different layers");
            pressButton(fix);
            check(snapshot()==clean,"a disabled repair never writes timings");
            return wxID_OK;
        };
        cmd::call("time/qc/list",c);
        check(only(0) && video->GetFrameN()==25 && snapshot()==clean,
              "list location selects the preceding line at the actual blank frame");
        row(3)->Layer = row(4)->Layer = row(0)->Layer;
        c->ass->Commit("Test same-layer pair",AssFile::COMMIT_DIAG_META);
        auto sameLayer = snapshot();
        dialogs.handle = [&](wxDialog* d) {
            wxListBox* box = nullptr;
            wxControlWithItems* method = nullptr;
            for (auto* child : d->GetChildren()) {
                if (auto* list = dynamic_cast<wxListBox*>(child)) box = list;
                else if (auto* choice = dynamic_cast<wxControlWithItems*>(child)) method = choice;
            }
            auto *fix = button(d,"修复并跳下一处"), *undo = button(d,"撤销修复");
            auto *ignore = button(d,"暂时忽略");
            check(box && method && fix && undo && ignore && box->GetCount()==3 &&
                  box->GetSelection()==0 && method->GetCount()==3 && method->GetSelection()==2 &&
                  fix->IsEnabled() && !undo->IsEnabled(), "three repair choices, midpoint default and empty local history");
            check(pressButton(ignore) && !fix->IsEnabled() && snapshot()==sameLayer,
                  "ignoring a flash disables its repair");
            auto selectIssue = [&](int index) {
                box->SetSelection(index);
                wxCommandEvent event(wxEVT_LISTBOX,box->GetId());
                event.SetEventObject(box);
                event.SetInt(index);
                return box->GetEventHandler()->ProcessEvent(event);
            };
            check(selectIssue(1) && fix->IsEnabled() && pressButton(fix) && row(3)->End==1980 &&
                  box->GetCount()==2 && box->GetString(0).StartsWith(wxString::FromUTF8("已忽略")),
                  "repairing the next seam preserves the ignored gap at the other end");
            check(pressButton(undo) && snapshot()==sameLayer && selectIssue(0) && !fix->IsEnabled(),
                  "undoing a neighbouring repair also preserves the ignore decision");
            check(pressButton(ignore) && fix->IsEnabled() && snapshot()==sameLayer,
                  "restoring a flash re-enables repair without changing timings");
            auto selectMethod = [&](int index) {
                method->SetSelection(index);
                wxCommandEvent change(wxEVT_CHOICE,method->GetId());
                change.SetInt(index);
                change.SetEventObject(method);
                return method->GetEventHandler()->ProcessEvent(change);
            };
            for (int i=0;i<2;++i) {
                int cut = i==0 ? 1030 : 1000;
                check(selectMethod(i) && fix->IsEnabled() && snapshot()==sameLayer,
                      "choosing an endpoint only previews the repair");
                int before = commits;
                check(pressButton(fix) && row(0)->End==cut && row(3)->Start==cut &&
                      commits==before+1 && undo->IsEnabled(), "endpoint repair uses the selected boundary in one commit");
                check(pressButton(undo) && snapshot()==sameLayer && box->GetCount()==3 &&
                      !undo->IsEnabled(), "dialog undo restores both edges and stops at the unrelated edit");
            }
            int before = commits;
            check(selectMethod(2) && pressButton(fix) && row(0)->End==1020 && row(3)->Start==1020 &&
                  commits==before+1 && box->GetCount()==2 && box->GetSelection()==0 &&
                  only(3) && video->GetFrameN()==49, "midpoint closes gap and navigates to next live overlap");
            auto oneFix = snapshot();
            check(pressButton(fix) && row(3)->End==1980 && row(4)->Start==1980 &&
                  commits==before+2 && box->GetCount()==1 && only(5) && !fix->IsEnabled(),
                  "overlap fixed in one commit, next zero-frame line is protected");
            auto twoFixes = snapshot();
            pressButton(fix);
            check(snapshot()==twoFixes && commits==before+2,"zero-frame repair cannot be forced by a queued event");
            check(pressButton(undo) && snapshot()==oneFix && box->GetCount()==2 &&
                  box->GetSelection()==0 && only(3) && video->GetFrameN()==49,
                  "undo after two repairs restores only the last issue and resolves new line pointers");
            wxKeyEvent z(wxEVT_CHAR_HOOK);
            z.SetEventObject(d);
            z.m_keyCode = 'Z';
            z.SetControlDown(true);
            check(d->GetEventHandler()->ProcessEvent(z) && snapshot()==sameLayer &&
                  box->GetCount()==3 && !undo->IsEnabled() && only(0),"Cmd+Z in the dialog restores original gap");
            check(pressButton(fix) && snapshot()==oneFix,"repair after undo uses refreshed rows");
            return wxID_CANCEL;
        };
        cmd::call("time/qc/list",c);
        dialogs.handle = countDialog;
        check(row(0)->End==1020 && row(3)->Start==1020,"closing the list retains explicit repairs");
        c->subsController->Undo();
        check(snapshot()==sameLayer,"ordinary undo outside dialog restores both lines");
        c->subsController->Undo();
        check(snapshot()==clean,"original synthetic layers and full revision restored");
    }
    activate(0);
    check(review.Collect().empty(),"clean revision has no changes");
    video->JumpToFrame(30);
    video->Play();
    dispatch('5',true,false);
    auto items=review.Collect();
    check(items.size()==1 && items[0].row==4 && items[0].time==1200 && items[0].label=="没听清" &&
          video->IsPlaying() && only(0) && snapshot()==clean,"in-play mark follows displayed frame without changing selection or interrupting playback");
    video->Stop();
    for (auto id:{"studio/mark/translation","studio/mark/timing","studio/mark/sign"}) cmd::call(id,c);
    check(review.Collect().size()==4 && snapshot()==clean,"four categories never write ASS");
    cmd::call("studio/review/play",c);
    check(!video->IsPlaying(),"modified-only review excludes manual marks");
    dispatch('N',true,false);
    check(only(3) && video->IsPlaying(),"review next resolves marked row and plays with context");
    video->Stop();
    for (auto &i:review.Collect()) review.Done(i);
    check(review.Collect().empty(),"cleared manual marks");
    video->JumpToFrame(180);
    cmd::call("studio/mark/audio",c);
    check(review.Collect().front().id==0,"standalone mark during uncaptioned gap");
    review.Reset();
    activate(0);
    row(0)->Text=blur+"新版";
    row(3)->Start=1100;
    c->ass->Commit("revision",AssFile::COMMIT_DIAG_FULL);
    items=review.Collect();
    check(items.size()==2 && items[0].text && !items[0].timing && items[1].timing &&
          items[0].before->text==sentence && items[0].after->text==blur+"新版","snapshot separates text and timing and keeps original");
    listCount=-1;
    dispatch('R',true,false);
    check(listCount==2,"native review list contains two changes");
    dialogs.handle={};
    auto spans=StudioReview::Clips(items);
    check(spans.size()==1 && spans[0].first==0 && spans[0].second==2450,"merge overlapping review ranges, clamp start");
    dispatch('P',true,false);
    check(video->IsPlaying() && played==0,"modified-only queue starts playback once");
    video->Stop();
    cmd::call("edit/undo",c);
    check(snapshot()==clean && review.Collect().empty(),"undo to original clears pending revisions");
    cmd::call("edit/redo",c);
    check(review.Collect().size()==2,"redo rebinds by stable ID");
    for (auto &i:review.Collect()) review.Done(i);
    check(review.Collect().empty(),"approved revision no longer pending");
    row(0)->Text="又改了";
    c->ass->Commit("re-edit",AssFile::COMMIT_DIAG_TEXT);
    check(review.Collect().size()==1,"editing approved line reopens it");
    review.Reset();
    row(3)->Comment=true;
    add(6500,8000,"新增");
    c->ass->Commit("new and removed",AssFile::COMMIT_DIAG_ADDREM|AssFile::COMMIT_DIAG_FULL);
    items=review.Collect();
    check(items.size()==2 && !items[0].after && !items[1].before && StudioReview::Clips(items).size()==2,
          "removed and inserted lines retain distinct old and new playback intervals");
    cmd::call("edit/undo",c);
    check(review.Collect().empty(),"undo clears removal and insertion");
    auto finishPlayback = [&]{
        auto start = std::chrono::steady_clock::now();
        while((video->IsPlaying() || audio->IsPlaying()) &&
              std::chrono::steady_clock::now()-start<std::chrono::seconds(3)) {
            wxMilliSleep(8);
            wxYield();
        }
    };
    int latest = -1;
    agi::signal::Connection seen(audio->AddPlaybackPositionListener([&](int ms){latest=std::max(ms,latest);}));
    video->PlayReview({{0,160},{1300,1500}});
    finishPlayback();
    check(!video->IsPlaying() && !audio->IsPlaying() && latest>=1300 && video->GetFrameN()>=32,
          "video clock automatically advances across separated ranges and stops");
    video->PlayReview({{0,160},{1300,1500}});
    video->Stop();
    latest=-1;
    video->PlayReview({{0,160}});
    finishPlayback();
    check(latest<1300 && !video->IsPlaying(), "manual stop discards outstanding ranges");
    {
        bool timesCleared=false, keysCleared=false;
        auto cleared=[&] { return !project->VideoProvider() && !project->Timecodes().IsLoaded()
                                && project->Keyframes().empty(); };
        agi::signal::Connection tc(project->AddTimecodesListener([&] { timesCleared=cleared(); }));
        agi::signal::Connection kf(project->AddKeyframesListener([&] { keysCleared=cleared(); }));
        project->CloseVideo();
        check(cleared() && timesCleared && keysCleared,"closing video clears embedded timing before notifying both listeners");
    }
    latest=-1;
    video->PlayReview({{0,160},{1300,1500}});
    finishPlayback();
    check(latest>=1300 && !audio->IsPlaying(), "audio-only clock automatically advances across ranges and stops");
    cmd::call("studio/mark/timing",c);
    cmd::call("studio/review/next",c);
    check(audio->IsPlaying(),"audio-only mark and playback");
    audio->Stop();
    {
        auto dir=c->path->Decode("?user");
        auto codes=dir/"qc-timecodes.txt", keys=dir/"qc-keyframes.txt", srt=dir/"qc-time.srt";
        std::ofstream(codes) << "# timecode format v2\n0\n50\n100\n";
        std::ofstream(keys) << "# keyframe format v1\nfps 20\n0\n2\n";
        std::ofstream(srt) << "1\n00:00:00,000 --> 00:00:01,004\nA\n\n"
                              "2\n00:00:01,040 --> 00:00:02,000\nB\n\n"
                              "3\n00:00:02,033 --> 00:00:03,000\nC\n";
        agi::MRUManager mediaMru(dir/"qc-mru.json", "{}");
        config::mru=&mediaMru;
        auto dummy=dummy_mru.GetEntry("Video",0);
        project->LoadVideo(dummy);
        project->LoadTimecodes(codes);
        project->LoadKeyframes(keys);
        project->LoadVideo(dummy);
        project->CloseVideo();
        check(project->CanCloseTimecodes() && project->Timecodes().TimeAtFrame(1)==50 &&
              project->CanCloseKeyframes() && project->Keyframes()==std::vector<int>({0,2}),
              "explicit timecodes and keyframes survive provider reload and video close");
        auto linked=OPT_GET("App/Auto/Load Linked Files")->GetInt();
        OPT_SET("App/Auto/Load Linked Files")->SetInt(1);
        project->CloseSubtitles();
        OPT_SET("App/Auto/Load Linked Files")->SetInt(linked);
        check(!project->CanCloseTimecodes() && !project->Timecodes().IsLoaded() &&
              !project->CanCloseKeyframes() && project->Keyframes().empty(),
              "unloading linked files for a new project removes previous sidecars");
        project->LoadSubtitles(srt,"UTF-8",false);
        project->LoadVideo(dummy);
        bool repaired=false;
        dialogs.handle=[&](wxDialog* d) {
            wxListBox *box=nullptr;
            for (auto *child:d->GetChildren()) if (auto *b=dynamic_cast<wxListBox*>(child)) box=b;
            auto *fix=dynamic_cast<wxButton*>(wxWindow::FindWindowByLabel(wxString::FromUTF8("修复并跳下一处"),d));
            check(box && box->GetCount()==1 && fix && fix->IsEnabled(),"SRT ignores a false 1.004 to 1.040 flash");
            wxCommandEvent press(wxEVT_BUTTON,fix->GetId());
            press.SetEventObject(fix);
            repaired=fix->GetEventHandler()->ProcessEvent(press);
            return wxID_CANCEL;
        };
        cmd::call("time/qc/list",c);
        dialogs.handle={};
        check(repaired && row(0)->End.GetMilliseconds()==1004 && row(1)->End.GetMilliseconds()==2016 &&
              row(2)->Start.GetMilliseconds()==2016,"SRT midpoint repair uses milliseconds on both edges");
        c->subsController->Undo();
        check(row(2)->Start.GetMilliseconds()==2033,"SRT undo restores the exact original edge");
        project->CloseVideo();
        config::mru=&dummy_mru;
    }
}
