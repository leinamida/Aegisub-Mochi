// The runner supplies Studio's navigation commands. The rest of this file
// models selection, editor state and the audio player without wx windows.

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <boost/flyweight.hpp>
#include <boost/intrusive/list.hpp>
#include <libaegisub/ass/time.h>
#include "ass_entry.h"
#include "time_range.h"
namespace agi {
    struct Context;
    Time::Time(int n) : time(n) {}
}
struct AssDialogue : AssEntryListHook {
    boost::flyweight<std::string> Style{"对白"};
    bool Comment{false};
    agi::Time Start{1000}, End{2000};
};
struct AssFile {
    boost::intrusive::list<AssDialogue, boost::intrusive::constant_time_size<false>> Events;
    auto iterator_to(AssDialogue &line) {
        return line.is_linked() ? Events.iterator_to(line) : Events.end();
    }
};
struct wxString : std::string {
    static wxString FromUTF8(const char *s) { wxString v; v.assign(s); return v; }
};
struct Command {
    virtual const char* name() const = 0;
    virtual wxString StrMenu(const agi::Context *) const = 0;
    virtual wxString StrDisplay(const agi::Context *) const = 0;
    virtual wxString StrHelp() const = 0;
    virtual void operator()(agi::Context *) = 0;
    virtual ~Command() = default;
};
struct Editor {
    bool composing=false, focused=true;
    bool HasFocus() const { return focused; }
    void SetFocus() { focused=true; }
    Editor *GetControl() { return this; }
};
namespace osx::ime { bool is_preedit(Editor *e) { return e->composing; } }
struct Selection {
    Editor *editor;
    AssDialogue *active=nullptr;
    std::set<AssDialogue*> selected;
    AssDialogue *GetActiveLine() const { return active; }
    void SetSelectionAndActive(std::set<AssDialogue*> s, AssDialogue *line) {
        editor->focused=false; // simulate a focus-disrupting observer
        active=line;
        selected=std::move(s);
    }
};
struct Frame {
    std::string message;
    void StatusTimeout(wxString info, int) { message=info; }
};
struct Video { int stops=0; void Stop() { ++stops; } };
struct Karaoke { bool enabled=false; bool IsEnabled() const { return enabled; } };
struct Audio {
    int rate=48000, calls=0, stops=0;
    int64_t samples=48000*5;
    bool loaded=true, playing=false;
    TimeRange pending{1000,2000}, played{0,0};
    int GetSampleRate() const { return rate; }
    int64_t GetNumSamples() const { return samples; }
    Audio *AudioProvider() { return loaded ? this : nullptr; }
    Audio *GetTimingController() { return loaded ? this : nullptr; }
    TimeRange GetActiveLineRange() const { return pending; }
    bool IsPlaying() const { return playing; }
    void Stop() { playing=false; ++stops; }
    void PlayRange(TimeRange r) { played=r; ++calls; playing=true; }
};
struct Config {
    bool auto_commit=true;
    bool GetBool() const { return auto_commit; }
} config;
#define OPT_GET(key) (&config)
namespace agi {
    struct Context {
        AssFile *ass;
        Selection *selectionController;
        Editor *textSelectionController;
        Audio *project, *audioController;
        Video *videoController;
        Frame *frame;
        Karaoke *karaoke;
    };
}
std::map<std::string,std::unique_ptr<Command>> actions;
void reg(std::unique_ptr<Command> cmd) {
    auto name=cmd->name();
    assert(actions.emplace(name, std::move(cmd)).second);
}

// INSERT_COMMANDS
int main() {
    // INSERT_REGISTRATION
    assert(actions.size()==5);
    std::array<AssDialogue,6> rows;
    AssFile file;
    for (auto &row:rows) file.Events.push_back(row);
    rows[1].Comment=true;
    rows[2].Style=std::string("屏字");
    rows[2].Start=2700; rows[2].End=3000;
    rows[3].Start=250; rows[3].End=750; // earlier time, later script position
    rows[4].Start=4600; rows[4].End=5300; // tail clipped to audio duration
    rows[5].Start=rows[5].End=0; // no real time
    Editor editor;
    Audio audio;
    Video video;
    Frame frame;
    Karaoke karaoke;
    Selection sel{&editor, &rows[0], {&rows[0], &rows[1], &rows[2]}};
    agi::Context c{&file,&sel,&editor,&audio,&audio,&video,&frame,&karaoke};
    int checks=0;
    auto run=[&](const std::string &name,int expected,int plays) {
        auto &cmd=*actions.at("grid/line/"+name);
        assert(!cmd.StrDisplay(&c).empty() && !cmd.StrHelp().empty());
        frame.message.clear();
        cmd(&c);
        assert(sel.active==(expected<0 ? nullptr : &rows[expected]));
        assert(audio.calls==plays && file.Events.size()==rows.size());
        ++checks;
    };
    run("prev/style",0,0);
    editor.composing=true;
    run("next/style/play",0,0);
    assert(frame.message.find("输入")!=std::string::npos);
    editor.composing=false;
    config.auto_commit=false;
    audio.pending={1000,1800};
    run("next/play",0,0);
    assert(frame.message.find("提交")!=std::string::npos);
    assert(sel.selected.size()==3 && editor.focused && video.stops==0);
    audio.pending={1000,2000};
    karaoke.enabled=true;
    run("next/style/play",0,0);
    assert(frame.message.find("音节")!=std::string::npos);
    karaoke.enabled=false;
    audio.pending={1004,1996}; // already committed at centisecond precision
    run("next/style",3,0);
    assert(sel.selected.size()==1 && sel.selected.count(&rows[3]) && editor.focused);
    config.auto_commit=true;
    run("prev/style",0,0);
    run("next/play",2,1);
    assert(audio.played.begin()==2700 && audio.played.end()==3000);
    run("next/style/play",2,1); // no other screen caption of this style
    assert(video.stops==1 && audio.playing);
    run("next/play",3,2);
    assert(audio.played.begin()==250 && audio.played.end()==750);
    run("next/style/play",4,3);
    assert(audio.played.begin()==4600 && audio.played.end()==5000);
    run("next/style/play",5,3);
    assert(!audio.playing && audio.stops==1);
    run("next/play",5,3);
    config.auto_commit=false;
    run("prev/style/play",4,4); // previous row untimed. Never commit inherited markers
    assert(rows[5].End==0 && rows[5].Start==0 && editor.focused);
    audio.pending={4600,5300};
    run("next/style",5,4);
    run("prev/style",4,4);
    config.auto_commit=true;
    editor.focused=false;
    audio.loaded=false;
    run("prev/style/play",3,4);
    assert(!editor.focused && frame.message.find("音频")!=std::string::npos);
    audio.loaded=true;
    audio.samples=0;
    run("prev/style/play",0,4);
    assert(!audio.playing);
    sel.active=nullptr;
    run("next/play",-1,4);
    std::cout<<"Navigation OK · "<<actions.size()<<" native commands · "<<checks<<" scenarios\n";
}
