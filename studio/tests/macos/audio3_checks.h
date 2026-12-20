// Only called by the isolated macOS fixture. The parent includes
// <wx/slider.h> and <libaegisub/audio/provider.h> before namespace keytests.
void audio3_checks(agi::Context *c) {
    auto &p = *c->project;
    auto &s = *c->subsController;
    auto &file = *c->ass;
    auto path = c->path->Decode("?user") / "mochi-envelope.wav";
    check(!s.HasFilename() && !s.IsModified() && !p.AudioProvider() && !p.VideoProvider() &&
          file.Events.size()==1 && !agi::fs::Exists(path), "fresh profile for the audio timing tools");
    {
        // Deterministic low-level noise bursts with exact, silent gaps.
        std::ofstream out(path,std::ios::binary);
        auto le = [&](unsigned v, int bytes=4) {
            for (int i=0; i<bytes; ++i) out.put(char(v>>(8*i)));
        };
        constexpr int rate = 48000, bytes = rate*4*2;
        out << "RIFF"; le(36+bytes); out << "WAVEfmt "; le(16);
        le(1,2); le(1,2); le(rate); le(rate*2); le(2,2); le(16,2);
        out << "data"; le(bytes);
        unsigned seed = 27;
        for (int i=0; i<rate*4; ++i) {
            int t = i/(rate/1000);
            seed = 1664525u*seed+1013904223u;
            int amplitude = ((t>=500 && t<900) || (t>=1100 && t<1800)) ? 480 : 0;
            le(seed & 0x80000000u ? amplitude : -amplitude,2);
        }
        out.close();
        check(out.good(),"synthetic PCM written in the redirected profile");
    }
    p.LoadAudio(path);
    check(p.AudioProvider() && p.AudioProvider()->GetDecodedSamples() >= 4*48000 &&
          c->audioController->GetDuration()==4000, "loaded four seconds through the native audio provider");
    auto row = [&](int n) { return &*std::next(file.Events.begin(),n); };
    row(0)->Text="第一句";
    row(0)->Start=420;
    row(0)->End=1030;
    auto add = [&](int start,int end,const char *text)->AssDialogue* {
        auto *line=new AssDialogue;
        line->Start=start; line->End=end; line->Text=text;
        file.Events.push_back(*line);
        return line;
    };
    add(100,2100,"注释")->Comment=true;
    add(100,210,"另一层")->Layer=1;
    add(100,2050,"屏字")->Style="Sign";
    add(1050,1890,"第二句");
    add(2780,3200,"第三句");
    file.Commit("audio timing seed", AssFile::COMMIT_DIAG_FULL | AssFile::COMMIT_DIAG_ADDREM);
    auto one = [&](int n) { c->selectionController->SetSelectionAndActive({row(n)},row(n)); };
    one(0);
    struct Hook final : wxModalDialogHook {
        std::function<int(wxDialog*)> run;
        int count = 0;
        int Enter(wxDialog *d) override { ++count; return run(d); }
    } hook;
    hook.Register();
    auto test = [&](const char *id, std::function<int(wxDialog*)> run) {
        hook.run = std::move(run);
        int before = hook.count;
        cmd::call(id,c);
        check(hook.count == before+1,std::string("one native dialog for ")+id);
    };
    auto list = [](wxDialog *d) {
        for (auto *w : d->GetChildren()) if (auto *l = dynamic_cast<wxListBox*>(w)) return l;
        return static_cast<wxListBox*>(nullptr);
    };
    auto key = [](wxDialog *d,int k,bool repeat=false) {
        wxKeyEvent e(wxEVT_CHAR_HOOK);
        e.SetEventObject(d); e.SetId(d->GetId()); e.m_keyCode=k; e.m_isRepeat=repeat;
        return d->GetEventHandler()->ProcessEvent(e);
    };
    auto choose = [](wxDialog *d, int n) {
        for (auto *child : d->GetChildren()) if (auto *mode=dynamic_cast<wxChoice*>(child)) {
            mode->SetSelection(n);
            wxCommandEvent event(wxEVT_CHOICE,mode->GetId());
            event.SetEventObject(mode); event.SetInt(n);
            return mode->GetEventHandler()->ProcessEvent(event);
        }
        return false;
    };
    auto ok = [](wxDialog *d) { return d->FindWindow(wxID_OK) && d->FindWindow(wxID_OK)->IsEnabled(); };
    auto snapshot = [&] {
        std::vector<std::string> data;
        for (auto const& e : file.Events) data.push_back(e.GetEntryData());
        return data;
    };
    auto original = snapshot();
    const char *breath="studio/audio/breath", *tap="studio/audio/tap";
    test(breath,[&](wxDialog *d) {
        check(ok(d) && list(d) && list(d)->GetCount() && list(d)->GetString(0).Contains("00.500"),
              "nearest sustained onset detected from actual PCM");
        check(key(d,WXK_SPACE) && c->audioController->IsPlaying() && snapshot()==original,
              "candidate audition leaves the script untouched");
        check(choose(d,1) && ok(d) && list(d)->GetString(0).Contains("00.900"),
              "falling edge at 900 ms");
        check(choose(d,2) && ok(d) && list(d)->GetString(0).Contains("01.000"),
              "quiet valley centred between two sustained regions");
        return wxID_CANCEL;
    });
    check(snapshot()==original && !c->audioController->IsPlaying(),"cancelled breath preview is read-only");
    for (int i=0;i<3;++i) {
        test(breath,[&](wxDialog *d) {
            check(choose(d,i) && ok(d),"active candidate can be confirmed");
            return wxID_OK;
        });
        check(row(0)->Start==(i==0?500:420) && row(0)->End==(i==1?900:i==2?1000:1030) &&
              row(4)->Start==(i==2?1000:1050),"only the requested edge or pair changed");
        s.Undo();
        check(snapshot()==original,"one undo restores the pre-analysis script");
    }
    one(5);
    test(breath,[&](wxDialog *d) {
        check(!ok(d) && list(d) && list(d)->IsEmpty(),"steady silence offers no false edge");
        return wxID_OK;
    });
    check(snapshot()==original,"disabled candidate cannot be forced by a modal result");
    auto select_all = [&] {
        Selection selected;
        for (auto &line : file.Events) selected.insert(&line);
        c->selectionController->SetSelectionAndActive(std::move(selected),row(0));
    };
    select_all();
    auto seek = [](wxDialog *d,int t) {
        auto *bar=dynamic_cast<wxSlider*>(wxWindow::FindWindowByName("mochi-tap-seek",d));
        if (!bar) return false;
        bar->SetValue(t);
        wxCommandEvent e(wxEVT_SLIDER,bar->GetId());
        e.SetEventObject(bar); e.SetInt(t);
        return bar->GetEventHandler()->ProcessEvent(e);
    };
    test(tap,[&](wxDialog *d) {
        check(list(d) && list(d)->GetCount()==3 && !ok(d),"tap queue excludes comments, other styles and layers");
        check(key(d,'P') && c->audioController->IsPlaying() && key(d,'P') && !c->audioController->IsPlaying(),
              "keyboard starts and pauses the audio clock");
        check(seek(d,300) && key(d,WXK_SPACE) && !ok(d) && snapshot()==original,"opening beat is provisional");
        return wxID_CANCEL;
    });
    check(snapshot()==original && !c->audioController->IsPlaying(),"cancel abandons every pending tap");
    test(tap,[&](wxDialog *d) {
        check(seek(d,300) && key(d,WXK_SPACE) && seek(d,450) && key(d,WXK_SPACE,true) &&
              list(d)->GetSelection()==0,"held Space cannot create a second beat");
        check(seek(d,1000) && key(d,WXK_SPACE) && list(d)->GetSelection()==1,
              "one beat closes the first line and opens the second");
        check(key(d,WXK_BACK) && list(d)->GetSelection()==0 && !ok(d),
              "undo removes both sides of the last beat");
        check(seek(d,1050) && key(d,WXK_SPACE) && seek(d,1850) && key(d,WXK_RETURN) &&
              list(d)->GetSelection()==2 && !ok(d),"Enter ends the line without starting another");
        check(seek(d,2500) && key(d,WXK_SPACE) && seek(d,3150) && key(d,WXK_RETURN) &&
              ok(d) && snapshot()==original,"all tap changes held until confirmation");
        return wxID_OK;
    });
    check(row(0)->Start==300 && row(0)->End==1050 && row(4)->Start==1050 && row(4)->End==1850 &&
          row(5)->Start==2500 && row(5)->End==3150 && row(1)->Start==100 && row(2)->Start==100 &&
          row(3)->Start==100 && row(0)->Text.get()=="第一句","tap times honour pauses and preserve excluded rows and text");
    s.Undo();
    check(snapshot()==original,"one undo restores the whole timing pass");
    select_all();
    test(tap,[&](wxDialog *d) {
        for (int t : {300,1000,2000,3000}) { seek(d,t); key(d,WXK_SPACE); }
        check(ok(d),"last Space automatically closes the final line");
        check(key(d,'P') && c->audioController->IsPlaying(),"playback can resume after a completed take");
        p.CloseSubtitles();
        check(!ok(d) && !c->audioController->IsPlaying(),
              "changing the document stops playback and invalidates the pending timing pass");
        return wxID_OK;
    });
    check(!s.IsModified() && s.IsUndoStackEmpty() && file.Events.size()==1 &&
          file.Events.front().Text.get().empty(),"stale modal result cannot write onto a new document");

    // Go through the combined command, including both real undo records.
    row(0)->Text="甲乙";
    row(0)->Start=500;
    row(0)->End=1820;
    file.Commit("joint seed",AssFile::COMMIT_DIAG_FULL);
    c->textSelectionController->GetControl()->SetSelection(3,3);
    test("studio/joint/split",[&](wxDialog *d) {
        wxChoice *edge=nullptr;
        for (auto *child : d->GetChildren()) if (auto *choice=dynamic_cast<wxChoice*>(child)) edge=choice;
        check(edge && !edge->IsEnabled() && edge->GetSelection()==2 && ok(d) &&
              list(d) && list(d)->GetString(0).Contains("01.000"),
              "joint command targets the actual split pair with the seam locked");
        return wxID_OK;
    });
    check(file.Events.size()==2 && row(0)->End==1000 && row(1)->Start==1000,"joint cut uses the valley");
    s.Undo();
    check(file.Events.size()==2 && row(0)->End==1160 && row(1)->Start==1160,
          "undo of joint retiming leaves the text split in place");
    s.Undo();
    check(file.Events.size()==1 && row(0)->Text.get()=="甲乙","second undo removes the split");

    p.CloseSubtitles();
    auto srt = path.parent_path()/"mochi-tap.srt";
    check(!agi::fs::Exists(srt),"dedicated SRT fixture path is unused");
    { std::ofstream out(srt); out << "1\n00:00:00,301 --> 00:00:01,025\n精度\n\n"; }
    p.LoadSubtitles(srt,"UTF-8",false);
    one(0);
    test(tap,[&](wxDialog *d) {
        check(seek(d,307) && key(d,WXK_SPACE) && seek(d,1009) && key(d,WXK_RETURN) && ok(d),
              "paused cursor can set exact SRT times without reaction compensation");
        return wxID_OK;
    });
    check(row(0)->Start.GetMilliseconds()==307 && row(0)->End.GetMilliseconds()==1009,
          "SRT tap keeps one millisecond precision");
    s.Undo();
    check(row(0)->Start.GetMilliseconds()==301 && row(0)->End.GetMilliseconds()==1025,
          "SRT undo restores both original millisecond times");
    p.CloseSubtitles();
    hook.Unregister();
    p.CloseAudio();
    log << "NATIVE AUDIO TIMING PASS" << std::endl;
}
