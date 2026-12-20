// Compiled in the isolated window test only. Never open a personal project.
void parts_checks(agi::Context *c) {
    auto& r = *c->studioReview;
    auto& s = *c->subsController;
    auto& events = c->ass->Events;
    auto *p = c->project.get();
    auto dir = c->path->Decode("?user");
    auto file = dir / "分项核对.ass";
    auto reopen = [&](auto const& path) {
        p->CloseSubtitles();
        p->LoadSubtitles(path,"UTF-8",false);
    };
    auto choose = [&](int filter) {
        struct SelectPass final : wxModalDialogHook {
            int filter = 0;
            int Enter(wxDialog *dlg) override {
                for (auto *child : dlg->GetChildren()) {
                    auto *choice = dynamic_cast<wxChoice*>(child);
                    if (!choice || int(choice->GetCount()) <= filter) continue;
                    choice->SetSelection(filter);
                    wxCommandEvent e(wxEVT_CHOICE,choice->GetId());
                    e.SetEventObject(choice);
                    e.SetInt(filter);
                    choice->GetEventHandler()->ProcessEvent(e);
                    return wxID_FORWARD;
                }
                return wxID_CANCEL;
            }
        } select;
        select.filter = filter;
        select.Register();
        r.List();
        select.Unregister();
    };
    auto fields = [&](bool text, bool time, bool meta) {
        auto all = r.Collect();
        return all.size() == 1 && !all.front().serial && all.front().text == text &&
               all.front().timing == time && all.front().meta == meta;
    };
    auto& first = events.front();
    first.Text = "原稿"; first.Start = 500; first.End = 900;
    c->ass->Commit("seed",AssFile::COMMIT_DIAG_FULL);
    r.Reset();
    first.Text = "新稿"; first.Start = 3500; first.End = 4200;
    first.Actor = "店员"; first.Margin[2] = 45;
    c->ass->Commit("parts",AssFile::COMMIT_DIAG_FULL);
    s.Save(file);
    check(fields(true,true,true),"a single revision exposes all three review parts");
    choose(3);
    check(r.InFlow(),"text review starts from the actual filter");
    cmd::call("studio/review/confirm",c);
    check(!r.InFlow() && fields(false,true,true) && r.CanUndo() && !s.IsModified(),
          "default confirmation in the text pass preserves timing and metadata");
    reopen(file);
    check(r.CanUndo() && fields(false,true,true),"partial approval and withdrawal survive reopening");
    r.ToggleFlow();
    check(!cmd::get("studio/review/confirm/text")->Validate(c) &&
          cmd::get("studio/review/confirm/time")->Validate(c),"only pending parts are enabled");
    cmd::call("studio/review/confirm/time",c);
    auto spans = StudioReview::Clips(r.Collect());
    check(r.InFlow() && fields(false,false,true) && spans.size() == 1 &&
          spans.front().first == 3050 && spans.front().second == 4650,
          "metadata replay omits already approved old timing");
    cmd::call("studio/review/undo",c);
    check(!r.CanUndo() && fields(false,true,true) && !s.IsModified(),
          "withdrawal restores only the last part without touching subtitles");
    cmd::call("studio/review/confirm/meta",c);
    check(fields(false,true,false),"explicit metadata approval preserves the changed time");
    cmd::call("studio/review/confirm/all",c);
    check(!r.InFlow() && r.Collect().empty(),"explicit whole-row approval finishes the edit");
    reopen(file);
    cmd::call("studio/review/undo",c);
    check(fields(false,true,false) && !r.CanUndo() && !s.IsModified(),
          "withdrawal after reopening restores the preceding partial approval");
    events.front().Layer = 2;
    c->ass->Commit("layer",AssFile::COMMIT_DIAG_META);
    check(fields(false,true,true),"changing one approved group opens just that group");
    choose(6);
    r.Confirm();
    check(fields(false,true,false),"metadata filter isolates metadata");
    choose(4);
    r.Confirm();
    check(r.Collect().empty(),"time filter completes the remaining task");
    events.front().Text = "新改动";
    c->ass->Commit("new text",AssFile::COMMIT_DIAG_TEXT);
    check(fields(true,false,false),"a new text edit retains the independent timing and metadata decisions");
    s.Save(file);
    r.Reset();
    check(!r.CanUndo(),"new round forgets the previous confirmation");
    for (int i = 0; i < 4; ++i) r.Mark(i);
    for (int i = 0; i < 4; ++i) {
        choose(7 + i);
        check(r.InFlow() && !r.CanConfirm(StudioReview::All),"category filter isolates a manual mark");
        r.Confirm();
        auto pending = r.Collect();
        check(!r.InFlow() && pending.size() == size_t(3 - i) &&
              (pending.empty() || pending.front().serial == i + 2),"category approval leaves the other marks untouched");
    }
    reopen(file);
    r.Mark(0);
    cmd::call("studio/review/undo",c);
    auto pending = r.Collect();
    check(pending.size() == 2 && pending[0].label == "屏字" && pending[0].serial == 4 &&
          pending[1].serial == 5 && !s.IsModified(),"withdrawal restores the mark with its original unique serial");
    reopen(file);
    check(r.Collect().size() == 2 && !r.CanUndo(),"restored marks survive another close");
    r.Reset();
    events.front().Comment = true;
    c->ass->Commit("remove",AssFile::COMMIT_DIAG_FULL);
    choose(3);
    check(!r.InFlow() && r.Collect().size() == 1,"text filter cannot approve a deletion");
    choose(5);
    check(r.InFlow() && !r.CanConfirm(StudioReview::Text) && r.CanConfirm(StudioReview::All),
          "structural changes require an explicit structural or whole-item decision");
    r.Confirm();
    r.Undo();
    check(r.Collect().size() == 1 && !r.Collect().front().after,"withdrawal restores a deletion");
    p->CloseSubtitles();

    auto overlap = dir / "分项重叠.srt";
    { std::ofstream out(overlap); out << "1\n00:00:00,000 --> 00:00:02,000\n甲\n\n2\n"
                                        "00:00:01,960 --> 00:00:04,000\n乙\n\n"; }
    p->LoadSubtitles(overlap,"UTF-8",false);
    events.back().Text = "乙改";
    events.back().End = 4200;
    c->ass->Commit("srt parts",AssFile::COMMIT_DIAG_FULL);
    r.ToggleFlow();
    r.ConfirmPart(StudioReview::Text);
    s.Save(overlap);
    reopen(overlap);
    check(events.size() == 3 && fields(false,true,false) && r.CanUndo(),
          "SRT overlap projection preserves partial confirmation");
    r.Undo();
    check(fields(true,true,false) && !s.IsModified(),"withdrawal follows the projected SRT cue");
    p->CloseSubtitles();
    // v2 stored whole-row approvals and a scope, but no withdrawal record.
    auto v2 = dir / "旧核对格式.ass";
    events.front().Text = "旧版";
    c->ass->Commit("seed v2",AssFile::COMMIT_DIAG_FULL);
    r.Reset();
    events.front().Text = "核过";
    c->ass->Commit("v2 edit",AssFile::COMMIT_DIAG_TEXT);
    r.Done(r.Collect().front());
    r.Mark(1);
    s.Save(v2);
    p->CloseSubtitles();
    auto digest = [](std::string const& input) {
        uint64_t value = 14695981039346656037ULL;
        for (unsigned char ch : input) value = (value ^ ch) * 1099511628211ULL;
        return std::to_string(value);
    };
    auto journal = dir / "review" / (digest(std::filesystem::weakly_canonical(v2).string()) + ".review");
    std::ifstream stream(journal);
    std::string header;
    std::getline(stream,header);
    std::ostringstream body;
    body << stream.rdbuf();
    stream.close();
    auto data = body.str();
    auto tail = data.rfind("\n1\n0 ");
    check(header.starts_with("MochiReview/3 ") && tail != std::string::npos,"new journal stores a withdrawal");
    data.resize(tail + 1);
    { std::ofstream out(journal); out << "MochiReview/2 " << digest(data) << "\n" << data; }
    p->LoadSubtitles(v2,"UTF-8",false);
    check(!r.CanUndo() && r.Collect().size() == 1 && r.Collect().front().label == "时间轴",
          "v2 approval and independent manual mark load without a synthetic undo");
    p->CloseSubtitles();
    // SRT uses millisecond half-open intervals throughout save and journal projection.
    for (int gap : {1, 3, 4, 9}) {
        auto path = dir / ("same-text-gap-" + std::to_string(gap) + ".srt");
        { std::ofstream out(path); out << "1\n00:00:00,000 --> 00:00:01,505\nHello\n\n2\n"
                                      << "00:00:01," << 505+gap << " --> 00:00:03,000\nHello\n\n"; }
        reopen(path);
        check(s.CanSave() && events.size()==2,"ordinary SRT cues remain directly savable");
        auto *tailRow = &events.back();
        c->selectionController->SetSelectionAndActive({tailRow},tailRow);
        r.Mark(1);
        s.Save(path);
        reopen(path);
        auto todo = r.Collect();
        check(events.size()==2 && events.front().End.GetMilliseconds()==1505 &&
              events.back().Start.GetMilliseconds()==1505+gap && todo.size()==1 &&
              todo.front().serial && todo.front().id==events.back().Id && todo.front().time==1505+gap,
              "identical SRT text preserves gap and correct mark at "+std::to_string(gap)+" ms");
    }
    auto tiny = dir / "tiny-overlap.srt";
    { std::ofstream out(tiny); out << "1\n00:00:00,501 --> 00:00:01,504\nA\n\n"
                                   << "2\n00:00:01,501 --> 00:00:02,801\nB\n\n"; }
    reopen(tiny);
    events.back().Text="Edited B";
    c->ass->Commit("tiny SRT edit",AssFile::COMMIT_DIAG_TEXT);
    s.Save(tiny);
    reopen(tiny);
    check(events.size()==3 && events.front().End.GetMilliseconds()==1501 &&
          events.back().Start.GetMilliseconds()==1504 &&
          std::next(events.begin())->Text.get()=="Edited B\\NA" && fields(true,false,false) &&
          r.Collect().front().id==events.back().Id,"three-ms overlap is split with a single real pending edit");
    auto unsorted = dir / "sub-centisecond-order.srt";
    { std::ofstream out(unsorted); out << "1\n00:00:00,504 --> 00:00:01,000\nLater\n\n"
                                       << "2\n00:00:00,501 --> 00:00:01,800\nEarlier\n\n"; }
    reopen(unsorted);
    s.Save(unsorted);
    reopen(unsorted);
    check(events.size()==3 && events.front().Start.GetMilliseconds()==501 &&
          events.front().End.GetMilliseconds()==504 && events.front().Text.get()=="Earlier" &&
          std::next(events.begin())->Text.get()=="Later\\NEarlier" && r.Collect().empty(),
          "SRT sorting and projection use actual millisecond start order");
    auto metadata = dir / "attributes-only.srt";
    std::string source = "1\n00:00:01,000 --> 00:00:02,000\nHello\n\n";
    std::ofstream(metadata) << source;
    reopen(metadata);
    auto& line = events.front();
    line.Actor="Anna";
    check(!s.CanSave(),"SRT refuses unsupported actor");
    line.Actor=""; line.Layer=4;
    check(!s.CanSave(),"SRT refuses unsupported layer");
    line.Layer=0; line.Margin[0]=64;
    check(!s.CanSave(),"SRT refuses unsupported margins");
    line.Margin[0]=0; line.Effect="scene";
    check(!s.CanSave(),"SRT refuses unsupported effect");
    line.Effect=""; line.Text="";
    check(!s.CanSave(),"SRT will not silently drop an unfilled cue");
    line.Text="Hello"; line.Comment=true;
    check(!s.CanSave(),"SRT will not silently drop a comment");
    line.Comment=false; line.Actor="Anna"; line.Layer=4; line.Margin[0]=64; line.Effect="scene";
    c->ass->Commit("metadata only",AssFile::COMMIT_DIAG_META);
    choose(6);
    r.ConfirmPart(StudioReview::Meta);
    check(!s.CanSave() && s.IsModified() && r.Collect().empty(),"approval does not make SRT metadata savable");
    struct CancelFormat final : wxModalDialogHook {
        bool offered=false;
        int Enter(wxDialog *d) override {
            if (auto *msg = dynamic_cast<wxMessageDialog*>(d)) {
                auto body = msg->GetMessage();
                offered = body.Contains("SRT") && body.Contains("ASS");
            }
            return wxID_CANCEL;
        }
    } prompt;
    prompt.Register();
    cmd::call("subtitle/save",c);
    prompt.Unregister();
    check(prompt.offered && s.IsModified() && s.Filename()==metadata,
          "SRT Save offers ASS and cancelling keeps the modified document");
    bool rejected=false;
    try { s.Save(metadata); } catch (agi::InvalidInputException const&) { rejected=true; }
    std::ifstream original(metadata);
    check(rejected && s.IsModified() && std::string(std::istreambuf_iterator<char>(original),{})==source,
          "direct SRT save rejects incompatible metadata before opening the writer");
    auto full = dir / "attributes-preserved.ass";
    s.Save(full);
    reopen(full);
    check(events.front().Actor.get()=="Anna" && events.front().Margin[0]==64 &&
          events.front().Effect.get()=="scene" && events.front().Layer==4 && r.Collect().empty() && r.CanUndo(),
          "ASS save preserves all fields and their approval");
    r.Undo();
    check(fields(false,false,true) && !s.IsModified(),"withdrawal after ASS save restores just metadata review");
    p->CloseSubtitles();
    log << "REVIEW PARTS PASS" << std::endl;
}
