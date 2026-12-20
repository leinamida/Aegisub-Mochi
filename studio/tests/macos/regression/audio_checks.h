// Included inside RunStudioChecks after the v1 checks and before closing audio.
{
    log << "START Studio 2 linked boundaries and waveform labels" << std::endl;
    struct SavedAudioOptions {
        bool labels = OPT_GET("Studio/Labels")->GetBool();
        bool link = OPT_GET("Studio/Link")->GetBool();
        bool snap = OPT_GET("Studio/Style Snap")->GetBool();
        bool hear = OPT_GET("Studio/Preview After Edit")->GetBool();
        ~SavedAudioOptions() {
            OPT_SET("Studio/Labels")->SetBool(labels);
            OPT_SET("Studio/Link")->SetBool(link);
            OPT_SET("Studio/Style Snap")->SetBool(snap);
            OPT_SET("Studio/Preview After Edit")->SetBool(hear);
        }
    } savedAudio;
    OPT_SET("Studio/Link")->SetBool(false);
    OPT_SET("Studio/Style Snap")->SetBool(false);
    OPT_SET("Studio/Preview After Edit")->SetBool(false);
    OPT_SET("Studio/Labels")->SetBool(false);
    cmd::call("audio/studio/link", c);
    cmd::call("audio/studio/snap", c);
    cmd::call("audio/studio/preview", c);
    cmd::call("audio/studio/labels", c);
    check(cmd::get("audio/studio/link")->IsActive(c) && cmd::get("audio/studio/labels")->IsActive(c) &&
          cmd::get("audio/studio/preview")->IsActive(c) && cmd::get("audio/studio/snap")->IsActive(c),
          "all four audio toggles operate through native command registry");
    project->LoadVideo(dummy_mru.GetEntry("Video", 0));
    auto *tc = audio->GetTimingController();
    check(tc && project->VideoProvider() && project->AudioProvider(), "dummy video and silent audio ready for Studio 2");
    activate(0);
    auto before_audio = snapshot();
    row(0)->Start = 1000;
    row(0)->End = 2000;
    row(3)->Layer = row(0)->Layer;
    row(3)->Start = 2030;
    row(3)->End = 4200;
    c->ass->Commit("audio fixture", AssFile::COMMIT_DIAG_TIME | AssFile::COMMIT_DIAG_META);
    auto pair = snapshot();
    std::vector<AudioLabelProvider::AudioLabel> labels;
    tc->GetLabels({0, 4900}, labels);
    check(labels.size() == 2 && labels[0].text.Contains("#1") && labels[0].text.Contains(wxString::FromUTF8("准备好了"))
          && !labels[0].text.Contains("blur") && labels[1].text.Contains("#4"),
          "frequency labels show rows and unformatted dialogue, skipping signs and comments");
    {
        auto find_audio = [&](auto&& self, wxWindow *window) -> AudioDisplay* {
            if(auto *display=dynamic_cast<AudioDisplay*>(window)) return display;
            for(auto *child : window->GetChildren()) if (auto *out=self(self,child)) return out;
            return nullptr;
        };
        auto *display=find_audio(find_audio,c->frame);
        check(display && labels[0].active && !labels[1].active, "active dialogue has priority for label layout");
        wxYield();
        display->ScrollTimeRangeInView({1000,2000});
        display->Refresh();
        wxYield();
        log<<"Audio fixture width "<<display->GetClientSize().x<<" height "<<display->GetClientSize().y
           <<" shown "<<display->IsShownOnScreen()<<" position "<<display->RelativeXFromTime(1500)<<std::endl;
        bool reported=false;
        display->Update();
        auto hover=[&](int x,int y){
            wxMouseEvent ev(wxEVT_MOTION);
            ev.SetPosition(wxPoint(x,y));
            ev.SetEventObject(display);
            ev.SetId(display->GetId());
            display->GetEventHandler()->ProcessEvent(ev);
            if(!reported && !display->GetToolTipText().empty()){
                log<<"Hover value "<<display->GetToolTipText().utf8_string()<<std::endl;
                reported=true;
            }
            return display->GetToolTipText();
        };
        // Force invalidation and check the very first motion, before any
        // subsequent paint or idle event has a chance to rebuild the cache.
        cmd::call("audio/studio/labels",c);
        cmd::call("audio/studio/labels",c);
        bool hit=false;
        for(int y=16;y<80 && !hit;y+=3) {
            for(int x=6;x<display->GetClientSize().x && !hit;x+=12) {
                hit=hover(x,y)==labels[0].text;
            }
        }
        check(hit, "native spectrum hover supplies full active dialogue text");
        check(hover(10,1).empty(), "tooltip clears when leaving label");
        auto *bar=wxWindow::FindWindowByName("mochi-actions",c->frame);
        auto *words=wxWindow::FindWindowByName("edit/line/word/next",bar);
        auto *link=wxWindow::FindWindowByName("audio/studio/link",bar);
        check(bar && words && link,"contextual bar buttons exist");
        wxTimer probe(bar);
        auto refresh=[&] {
            wxTimerEvent ev(probe);
            bar->GetEventHandler()->ProcessEvent(ev);
        };
        editor->SetFocus();
        editor->SetSelection(0,3);
        refresh();
        check(words->IsShown() && !link->IsShown(),"editor selection exposes word actions");
        display->SetFocus();
        // The fixture may have no key NSWindow. Dispatch the same focus
        // event Cocoa sends when the user clicks the spectrum.
        wxChildFocusEvent focus(display);
        display->GetEventHandler()->ProcessEvent(focus);
        refresh();
        log << "Bar focus audio=" << display->HasFocus() << " words=" << words->IsShown()
            << " timing=" << link->IsShown() << " sel=" << editor->GetSelectionEnd() << std::endl;
        check(!words->IsShown() && link->IsShown() && editor->GetSelectionEnd()==3,
              "audio focus takes priority without clearing the text selection");
        editor->SetSelection(0,0);
        editor->SetFocus();
    }
    cmd::call("audio/studio/labels", c);
    labels.clear();
    tc->GetLabels({0, 4900}, labels);
    check(labels.empty(), "label visibility independent of snap filter");
    cmd::call("audio/studio/labels", c);
    OPT_SET("Audio/Auto/Commit")->SetBool(false);
    {
        sel->SetSelectionAndActive({row(0), row(3)}, row(0));
        auto move = tc->OnLeftClick(1500, false, true, 58, 0);
        tc->OnMarkerDrag(move, 2507, 0);
        studio::audio::FinishDrag(tc);
        labels.clear();
        tc->GetLabels({0, 5400}, labels);
        check(snapshot() == pair && studio::audio::HasPending(tc) &&
              labels.size() == 2 && labels[0].active && labels[0].range.begin() == 2007 &&
              !labels[1].active && labels[1].text.Contains("#4") &&
              labels[1].range.begin() == 3037 && labels[1].range.end() == 5207,
              "manual Option-drag moves both labels before changing ASS times");
        labels.clear();
        tc->GetLabels({4300, 4900}, labels);
        check(labels.size() == 1 && labels.front().text.Contains("#4"),
              "pending neighbour is visible outside its old time span");
        int refreshes = 0;
        agi::signal::Connection refreshed(tc->AddLabelChangedListener([&]{ ++refreshes; }));
        cmd::call("audio/commit/stay", c);
        labels.clear();
        tc->GetLabels({0, 5400}, labels);
        check(refreshes && sel->GetActiveLine() == row(0) && !studio::audio::HasPending(tc) &&
              row(0)->Start == 2010 && row(3)->Start == 3040 && labels.size() == 2 &&
              labels[1].range.begin() == 3040 && labels[1].range.end() == 5210,
              "commit in place refreshes the neighbour label at the rounded ASS time");
        cmd::call("edit/undo", c);
        activate(0);
        labels.clear();
        tc->GetLabels({0, 4900}, labels);
        check(snapshot() == pair && labels.size() == 2 && labels[1].range.begin() == 2030,
              "one undo restores both times and the neighbour label");
    }
    tc->OnRightClick(2008, false, 58, 58);
    check(tc->GetActiveLineRange().end() == 2030 && studio::audio::HasPending(tc),
          "style snap rejects nearer sign and comment without committing manual time");
    cmd::call("audio/studio/cut/later", c);
    check(snapshot() == pair && studio::audio::HasPending(tc), "nudge protects manual edits");
    tc->Revert();
    OPT_SET("Audio/Auto/Commit")->SetBool(true);
    check(!studio::audio::HasPending(tc), "revert clears pending times");
    int played = -1;
    agi::signal::Connection playback(audio->AddPlaybackPositionListener([&](int ms) { played = ms; }));
    cmd::call("audio/studio/hear/start", c);
    check(played == 650 && audio->IsPlaying(), "start preview begins 350 ms before the boundary");
    audio->Stop();
    cmd::call("audio/studio/hear/end", c);
    check(played == 1650 && audio->IsPlaying(), "end preview begins 350 ms before the boundary");
    audio->Stop();
    studio::audio::PlayBoundary(c, 60);
    check(played == 0 && audio->IsPlaying(), "boundary preview clamps to start of media");
    audio->Stop();
    played = -1;
    auto linkMarkers = tc->OnLeftClick(2000, false, false, 58, 0);
    studio::audio::FinishDrag(tc);
    check(played == -1 && snapshot() == pair, "click alone neither links nor plays");
    linkMarkers = tc->OnLeftClick(2000, false, false, 58, 0);
    tc->OnMarkerDrag(linkMarkers, 2150, 0);
    tc->OnMarkerDrag(linkMarkers, 2220, 0);
    check(row(0)->End == 2220 && row(3)->Start == 2220 && row(2)->Start == 2010 &&
          row(1)->Start == 2050 && played == -1, "drag closes 30 ms gap without touching other styles or playing mid-drag");
    studio::audio::FinishDrag(tc);
    check(played == 1870 && audio->IsPlaying(), "release previews final linked cut once");
    audio->Stop();
    auto linked = snapshot();
    cmd::call("edit/undo", c);
    check(snapshot() == pair && only(0), "one undo reverses entire linked gesture");
    cmd::call("edit/redo", c);
    check(snapshot() == linked, "linked gesture redo");
    cmd::call("audio/studio/cut/earlier", c);
    check(row(0)->End == 2180 && row(3)->Start == 2180 && played == 1830, "one frame earlier at 25 fps");
    audio->Stop();
    cmd::call("audio/studio/cut/later", c);
    check(snapshot() == linked, "one frame later round trip");
    audio->Stop();
    cmd::call("audio/studio/preview", c);
    activate(3);
    OPT_SET("Audio/Inactive Lines Display Mode")->SetInt(0);
    linkMarkers = tc->OnLeftClick(2220, false, false, 58, 0);
    tc->OnMarkerDrag(linkMarkers, 2100, 0);
    studio::audio::FinishDrag(tc);
    check(row(0)->End == 2100 && row(3)->Start == 2100 && !audio->IsPlaying(),
          "dragging second line start also works with inactive markers hidden");
    OPT_SET("Audio/Inactive Lines Display Mode")->SetInt(3);
    activate(0);
    auto guarded = snapshot();
    linkMarkers = tc->OnLeftClick(2100, false, false, 58, 0);
    tc->OnMarkerDrag(linkMarkers, 4190, 0);
    studio::audio::FinishDrag(tc);
    check(snapshot() == guarded, "reject a cut leaving zero displayed frames in the second line");
    row(4)->Start = 2050;
    c->ass->Commit("overlap fixture", AssFile::COMMIT_DIAG_TIME);
    check(tc->OnLeftClick(2100, false, false, 58, 0).empty(), "reject third overlapping line");
    cmd::call("edit/undo", c);
    check(snapshot() == guarded, "overlap fixture removed");
    row(4)->Start = 4160;
    c->ass->Commit("distant overlap fixture", AssFile::COMMIT_DIAG_TIME);
    linkMarkers = tc->OnLeftClick(2100, false, false, 58, 0);
    tc->OnMarkerDrag(linkMarkers, 2220, 0);
    check(row(0)->End == 2220 && row(3)->Start == 2220 && row(4)->Start == 4160,
          "a separate overlap at the far boundary does not block this cut");
    tc->OnMarkerDrag(linkMarkers, 4160, 0);
    studio::audio::FinishDrag(tc);
    check(row(0)->End == 2220 && row(3)->Start == 2220, "cannot sweep cut through another line");
    cmd::call("edit/undo", c);
    cmd::call("edit/undo", c);
    for (int index = 0; index < 5; ++index) cmd::call("edit/undo", c);
    check(snapshot() == before_audio, "audio fixture removed without coalescing unrelated edits");
    project->CloseVideo();
}
