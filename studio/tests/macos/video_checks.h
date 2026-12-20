// Include next to beta_checks.h in namespace keytests. The harness includes
// <wx/checkbox.h>, <wx/gauge.h>, and <wx/modalhook.h> at global scope.
// Requires a copy of the 960x540 TV.601 practice video in the test profile.
void video_checks(agi::Context *c) {
    log << "START native video matching checks" << std::endl;
    auto &project = *c->project;
    auto &file = *c->ass;
    auto &subs = *c->subsController;
    auto dir = c->path->Decode("?user");
    auto movie = dir / "旧书店.mp4";
    auto saved = dir / "video-match-existing.ass";
    check(agi::fs::Exists(movie) && !agi::fs::Exists(saved) &&
          !project.AudioProvider() && !project.VideoProvider() &&
          !subs.HasFilename() && !subs.IsModified() && file.Events.size() == 1 &&
          file.Events.front().Text.get().empty(), "isolated project and TV.601 practice file ready");
    struct RestoreSettings {
        int64_t mode = OPT_GET("Studio/Match New Video")->GetInt();
        int64_t layout = OPT_GET("Video/No LayoutRes in Script")->GetInt();
        int64_t color = OPT_GET("Video/No YCbCr Matrix in Script")->GetInt();
        int64_t playMismatch = OPT_GET("Video/PlayRes Mismatch")->GetInt();
        int64_t layoutMismatch = OPT_GET("Video/LayoutRes Mismatch")->GetInt();
        int64_t load = OPT_GET("App/Auto/Load Linked Files")->GetInt();
        bool audio = OPT_GET("Video/Open Audio")->GetBool();
        bool automaticRes = OPT_GET("Subtitle/Default Resolution/Auto")->GetBool();
        ~RestoreSettings() {
            OPT_SET("Studio/Match New Video")->SetInt(mode);
            OPT_SET("Video/No LayoutRes in Script")->SetInt(layout);
            OPT_SET("Video/No YCbCr Matrix in Script")->SetInt(color);
            OPT_SET("Video/PlayRes Mismatch")->SetInt(playMismatch);
            OPT_SET("Video/LayoutRes Mismatch")->SetInt(layoutMismatch);
            OPT_SET("App/Auto/Load Linked Files")->SetInt(load);
            OPT_SET("Video/Open Audio")->SetBool(audio);
            OPT_SET("Subtitle/Default Resolution/Auto")->SetBool(automaticRes);
        }
    } restore;
    OPT_SET("Studio/Match New Video")->SetInt(0);
    OPT_SET("Video/PlayRes Mismatch")->SetInt(0);
    OPT_SET("Video/LayoutRes Mismatch")->SetInt(0);
    OPT_SET("App/Auto/Load Linked Files")->SetInt(0);
    OPT_SET("Video/Open Audio")->SetBool(false);
    OPT_SET("Subtitle/Default Resolution/Auto")->SetBool(true);

    struct MatchHook final : wxModalDialogHook {
        int shown = 0;
        bool accept = false, remember = false;
        int Enter(wxDialog *d) override {
            if (d->GetTitle()==to_wx("智能气口吸附")) return wxID_CANCEL;
            wxCheckBox *box = nullptr;
            int sizeFields = 0, ignored = 0, colors = 0;
            for (auto *child : d->GetChildren()) {
                // FFMS indexing must finish its own background task and modal loop.
                if (dynamic_cast<wxGauge*>(child)) return wxID_NONE;
                if (auto *cb = dynamic_cast<wxCheckBox*>(child)) box = cb;
                if (auto *text = dynamic_cast<wxStaticText*>(child)) {
                    auto value = text->GetLabel();
                    sizeFields += value == wxString::FromUTF8("960 × 540");
                    ignored += value == wxString::FromUTF8("按偏好留空");
                    colors += value == "TV.601";
                }
            }
            log << "VIDEO DIALOG " << d->GetTitle().utf8_string()
                << " sizes=" << sizeFields << " ignored=" << ignored << " colors=" << colors << std::endl;
            check(d->GetTitle() == wxString::FromUTF8("新建字幕 · 匹配视频") &&
                  box && !box->GetValue() && d->FindWindow(wxID_OK) && d->FindWindow(wxID_CANCEL),
                  "combined matching dialog offers explicit confirmation, cancellation and remember");
            const bool writeLayout = OPT_GET("Video/No LayoutRes in Script")->GetInt() != 0;
            const bool writeColor = OPT_GET("Video/No YCbCr Matrix in Script")->GetInt() != 0;
            check(sizeFields == 1 + int(writeLayout) && colors == int(writeColor) &&
                  ignored == int(!writeLayout) + int(!writeColor), "native preview reflects both individual preferences");
            ++shown;
            box->SetValue(remember);
            return accept ? wxID_OK : wxID_CANCEL;
        }
    } hook;
    hook.Register();
    auto fresh = [&] {
        if (project.VideoProvider()) project.CloseVideo();
        project.CloseSubtitles();
    };
    auto open = [&](int layout, int matrix, bool accept, bool remember) {
        OPT_SET("Video/No LayoutRes in Script")->SetInt(layout);
        OPT_SET("Video/No YCbCr Matrix in Script")->SetInt(matrix);
        hook.accept = accept;
        hook.remember = remember;
        hook.shown = 0;
        project.LoadVideo(movie);
        check(project.VideoProvider() && project.VideoName() == movie &&
              project.Timecodes().IsLoaded(), "practice video opened through the regular project loader");
    };
    auto headers = [&](const char *x, const char *y, const char *lx, const char *ly, const char *matrix) {
        return file.GetScriptInfo("PlayResX") == x && file.GetScriptInfo("PlayResY") == y &&
               file.GetScriptInfo("LayoutResX") == lx && file.GetScriptInfo("LayoutResY") == ly &&
               file.GetScriptInfo("YCbCr Matrix") == matrix;
    };
    auto blank = [&] {
        return !subs.IsModified() && subs.IsUndoStackEmpty() && headers("", "", "", "", "");
    };
    fresh();
    open(2, 2, false, true);
    check(hook.shown == 1 && blank() && OPT_GET("Studio/Match New Video")->GetInt() == 0,
          "Always + Always still asks once and cancellation discards remember and all changes");
    fresh();
    open(0, 0, true, false);
    check(hook.shown == 1 && headers("960", "540", "", "", ""),
          "Never + Never still asks once and applies PlayRes alone");
    fresh();
    open(2, 0, true, false);
    check(hook.shown == 1 && headers("960", "540", "960", "540", ""),
          "matching respects disabled color independently of layout");
    fresh();
    open(0, 2, true, false);
    check(hook.shown == 1 && headers("960", "540", "", "", "TV.601"),
          "matching respects disabled layout independently of color");
    fresh();
    open(2, 2, true, true);
    check(hook.shown == 1 && headers("960", "540", "960", "540", "TV.601") &&
          subs.IsModified() && OPT_GET("Studio/Match New Video")->GetInt() == 1,
          "confirmed remember writes all five fields and selects automatic matching");
    subs.Undo();
    check(blank() && !subs.IsRedoStackEmpty() && project.VideoProvider(),
          "one undo restores the original empty headers and keeps the video loaded");
    subs.Redo();
    check(headers("960", "540", "960", "540", "TV.601"), "redo restores five headers together");
    fresh();
    open(1, 1, false, false);
    check(!hook.shown && headers("960", "540", "960", "540", "TV.601"),
          "next fresh document uses remembered automatic matching without a dialog");
    fresh();
    file.SetScriptInfo("PlayResX", "640");
    file.SetScriptInfo("PlayResY", "360");
    file.SetScriptInfo("LayoutResX", "640");
    file.SetScriptInfo("LayoutResY", "360");
    file.SetScriptInfo("YCbCr Matrix", "None");
    file.Events.front().Text = "保留旧稿";
    file.Commit("old project", AssFile::COMMIT_SCRIPTINFO | AssFile::COMMIT_DIAG_TEXT);
    subs.Save(saved);
    project.CloseSubtitles();
    project.LoadSubtitles(saved, "UTF-8", false);
    open(2, 2, false, false);
    check(!hook.shown && subs.HasFilename() && !subs.IsModified() &&
          headers("640", "360", "640", "360", "None") && file.Events.front().Text.get() == "保留旧稿",
          "reopened named project retains custom resolution, explicit Matrix=None and dialogue");
    fresh();
    check(blank() && !project.VideoProvider() && !project.AudioProvider(), "video tests leave an empty project");
    auto script=dir/"explicit.srt";
    std::ofstream(script)<<"1\n00:00:01,001 --> 00:00:01,450\nABCDEFGHIJKL\n\n";
    OPT_SET("Video/No LayoutRes in Script")->SetInt(0);
    OPT_SET("Video/No YCbCr Matrix in Script")->SetInt(0);
    OPT_SET("Video/Open Audio")->SetBool(true);
    OPT_SET("App/Auto/Load Linked Files")->SetInt(1);
    project.LoadList({script,movie});
    check(subs.Filename()==script && project.VideoProvider() && project.VideoName()==movie &&
          project.AudioProvider() && project.AudioName()==movie && project.Timecodes().IsLoaded(),
          "explicit video and sound survive SRT empty linked media");
    auto *ed=c->textSelectionController->GetControl();
    ed->SetSelection(1,1);
    cmd::call("studio/joint/split",c);
    auto correct=[&]{
        if (file.Events.size()!=2) return false;
        auto& a=file.Events.front(); auto& b=file.Events.back();
        int split=a.End.GetMilliseconds();
        auto& fps=project.Timecodes();
        return a.Start.GetMilliseconds()==1001 && b.End.GetMilliseconds()==1450 &&
            b.Start.GetMilliseconds()==split && a.Text.get()=="A" && b.Text.get()=="BCDEFGHIJKL" &&
            studio::qc::display(1001,split,fps,300).count()>0 &&
            studio::qc::display(split,1450,fps,300).count()>0;
    };
    check(correct(),"SRT split at first letter keeps both halves visible at 25 fps");
    subs.Save(script);
    project.LoadSubtitles(script,"UTF-8",false);
    check(correct(),"saved SRT split remains visible at millisecond precision");
    project.CloseAudio();
    fresh();
    log << "NATIVE VIDEO MATCH PASS" << std::endl;
}
