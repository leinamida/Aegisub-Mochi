#include "studio_reference.h"
#include "command.h"
#include "../ass_dialogue.h"
#include "../ass_file.h"
#include "../ass_override.h"
#include "../async_video_provider.h"
#include "../audio_controller.h"
#include "../audio_karaoke.h"
#include "../audio_studio.h"
#include "../compat.h"
#include "../dialog_manager.h"
#include "../frame_main.h"
#include "../include/aegisub/context.h"
#include "../project.h"
#include "../selection_controller.h"
#include "../subs_controller.h"
#include "../subtitle_format.h"
#include "../text_selection_controller.h"
#include "../timing_qc.h"
#include "../video_controller.h"

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <libaegisub/fs.h>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/filedlg.h>
#include <wx/listctrl.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/stc/stc.h>
#include <wx/textctrl.h>
#include <wx/timer.h>

namespace {
using Path = agi::fs::path;
bool same(Path const& a, Path const& b) {
    if (a.empty() || b.empty()) return false;
    std::error_code ec;
    return a == b || std::filesystem::equivalent(a,b,ec);
}
struct Cue {
    int id, row, start, end;
    std::string style, text;
    std::string Caption() const { return "#" + std::to_string(row) + "  " + text; }
};
bool timed_effect(AssDialogue const& line) {
    if (!line.Effect.get().empty()) return true;
    if (line.Text.get().find('{') == std::string::npos) return false;
    for (auto const& block : line.ParseTags()) {
        if (block->GetType() == AssBlockType::DRAWING) return true;
        if (auto *over = dynamic_cast<AssDialogueBlockOverride*>(block.get())) {
            for (auto const& tag : over->Tags) {
                auto const& n = tag.Name;
                if (!tag.IsValid() || n == "\\move" || n == "\\t" || n == "\\fad" || n == "\\fade" ||
                    n == "\\k" || n == "\\K" || n == "\\kf" || n == "\\ko" || n == "\\kt") return true;
            }
        }
    }
    return false;
}
std::vector<Cue> read(AssFile const& file, bool ms) {
    std::vector<Cue> cues;
    int row = 0;
    auto time = [ms](agi::Time t) { return ms ? t.GetMilliseconds() : int(t); };
    for (auto& l : file.Events) {
        ++row;
        if (l.Comment) continue;
        auto text = to_wx(l.Text.get().find('{') == std::string::npos ? l.Text.get() : l.GetStrippedText());
        for (auto s : {"\\N","\\n","\\h","\n","\r"}) text.Replace(s," ");
        cues.push_back({l.Id,row,time(l.Start),time(l.End),l.Style.get(),from_wx(text.Trim().Trim(false))});
    }
    return cues;
}
std::string stamp(int t) {
    if (t < 0) return "-" + stamp(-t);
    return t > 35999994 ? "超出范围" : agi::Time(t).GetAssFormatted(true);
}
std::string period(Cue const& cue) { return stamp(cue.start) + " – " + stamp(cue.end); }

// Compare a sequence of numeric tokens, ignoring ASS overrides and digit width.
// This is a hint for humans, not a language-specific currency/date conversion.
std::vector<std::string> numbers(std::string const& text) {
    std::vector<std::string> values;
    std::string digits;
    auto flush = [&] {
        if (digits.empty()) return;
        auto p = digits.find_first_not_of('0');
        values.push_back(p == std::string::npos ? "0" : digits.substr(p));
        digits.clear();
    };
    for (auto ch : to_wx(text)) {
        int n = wxUniChar(ch).GetValue();
        if (n >= 0xff10 && n <= 0xff19) n -= 0xff10 - '0';
        if (n >= '0' && n <= '9') digits += char(n);
        else flush();
    }
    flush();
    return values;
}
enum Flag { Missing = 1, Extra = 2, Drift = 4, Digits = 8, Multiple = 16, Empty = 32, Invalid = 64 };
struct Pair {
    int ref = -1;
    std::vector<int> main;
    int flags = 0;
    std::string status;
    void Add(Flag kind, const char *title) {
        flags |= kind;
        if (!status.empty()) status += " · ";
        status += title;
    }
};

// Sweep the two timelines in start order. Each cue votes for its strongest
// overlap on the other side. Taking the union of these votes allows splits
// and joins without merging an entire sequence due to a stray frame.
std::vector<Pair> compare(std::vector<Cue> const& main, std::vector<Cue> const& ref) {
    struct Event { int time, index, side; };
    struct Best { int index = -1, overlap = 0, distance = 0; };
    std::array<std::vector<Cue> const *,2> rows{&main,&ref};
    std::array<std::vector<Best>,2> best;
    std::array<std::multimap<int,int>,2> live;
    std::vector<Event> events;
    for (int s : {0,1}) {
        best[s].resize(rows[s]->size());
        for (int i = 0; i < int(rows[s]->size()); ++i)
            events.push_back({rows[s]->at(i).start,i,s});
    }
    std::stable_sort(events.begin(),events.end(),[](auto a, auto b){ return a.time < b.time; });
    int budget = 2000000;
    for (auto [t,i,s] : events) {
        auto& a = rows[s]->at(i);
        if (t >= a.end) continue;
        auto& active = live[1-s];
        active.erase(active.begin(),active.upper_bound(t));
        for (auto [end,j] : active) {
            if (--budget == 0) throw agi::InvalidInputException("重叠过多，请选择更具体的样式。");
            auto& b = rows[1-s]->at(j);
            int overlap = std::min(end,a.end) - t;
            if (3 * overlap < std::min(a.end-t, end-b.start)) continue;
            int d = t - b.start + std::abs(a.end-end);
            auto vote = [&](Best& v, int index) {
                if (overlap > v.overlap || (overlap == v.overlap && d < v.distance))
                    v = {index,overlap,d};
            };
            vote(best[s][i],j);
            vote(best[1-s][j],i);
        }
        live[s].emplace(a.end,i);
    }
    std::vector<Pair> out(ref.size());
    std::vector<int> count(main.size());
    for (int j = 0; j < int(ref.size()); ++j) {
        out[j].ref = j;
        int i = best[1][j].index;
        if (i >= 0) { out[j].main.push_back(i); ++count[i]; }
    }
    for (int i = 0; i < int(main.size()); ++i) {
        int j = best[0][i].index;
        if (j >= 0 && best[1][j].index != i) { out[j].main.push_back(i); ++count[i]; }
        if (!count[i]) {
            Pair p;
            p.main.push_back(i);
            p.Add(Extra,"仅主稿");
            out.push_back(std::move(p));
        }
    }
    for (auto& p : out) {
        if (p.ref < 0) continue;
        auto& b = ref[p.ref];
        if (b.start < 0 || b.end > 35999994 || b.end <= b.start) p.Add(Invalid,"时间越界");
        if (p.main.empty()) p.Add(Missing,"疑漏句");
        else if (p.main.size() > 1 || count[p.main.front()] > 1) {
            p.Add(Multiple,p.main.size() > 1 ? "多句对一" : "一句对多");
            std::sort(p.main.begin(),p.main.end(),[&](int i,int j){return main[i].start < main[j].start;});
        }
        else {
            auto& a = main[p.main.front()];
            if (a.text.empty()) p.Add(Empty,"待填文字");
            if (std::abs(b.start-a.start) >= 250 || std::abs(b.end-a.end) >= 250) p.Add(Drift,"疑错位");
            if (!a.text.empty() && numbers(a.text) != numbers(b.text)) p.Add(Digits,"数字不同");
            if (!p.flags) p.status = "匹配";
        }
    }
    auto start = [&](Pair const& p){ return p.ref < 0 ? main[p.main.front()].start : ref[p.ref].start; };
    std::stable_sort(out.begin(),out.end(),[&](auto& a,auto& b){return start(a) < start(b);});
    return out;
}

struct Grid final : wxListCtrl {
    std::vector<Cue> main, ref;
    std::vector<Pair> pairs;
    std::vector<int> visible;
    Grid(wxWindow *p) : wxListCtrl(p,wxID_ANY,wxDefaultPosition,wxDefaultSize,
            wxLC_REPORT|wxLC_SINGLE_SEL|wxLC_VIRTUAL|wxLC_HRULES) {
        AppendColumn(to_wx("结果"),wxLIST_FORMAT_LEFT,138);
        AppendColumn(to_wx("参考起点"),wxLIST_FORMAT_LEFT,110);
        AppendColumn(to_wx("参考稿 · 只读"),wxLIST_FORMAT_LEFT,275);
        AppendColumn(to_wx("主稿"),wxLIST_FORMAT_LEFT,275);
        SetMinSize(FromDIP(wxSize(680,180)));
        Bind(wxEVT_SIZE,[this](wxSizeEvent& e) {
            int w = std::max(160,(GetClientSize().x-268)/2);
            SetColumnWidth(2,w);
            SetColumnWidth(3,w);
            e.Skip();
        });
    }
    Pair const *At(long n) const {
        return n < 0 || n >= long(visible.size()) ? nullptr : &pairs[visible[n]];
    }
    long Index() const { return GetNextItem(-1,wxLIST_NEXT_ALL,wxLIST_STATE_SELECTED); }
    wxString OnGetItemText(long n, long col) const override {
        auto *p = At(n);
        if (!p) return {};
        if (!col) return to_wx(p->status);
        if (col == 1) return p->ref >= 0 ? to_wx(stamp(ref[p->ref].start)) : wxString();
        if (col == 2) return p->ref >= 0 ? to_wx(ref[p->ref].Caption()) : wxString();
        std::string title;
        for (int i : p->main) {
            if (!title.empty()) title += "  /  ";
            title += main[i].Caption();
        }
        return to_wx(title);
    }
};

Path choose(wxWindow *parent) {
    wxFileDialog dialog(parent,to_wx("载入只读参考稿（UTF-8）"),"","",
        to_wx("字幕文件 (*.ass, *.srt)|*.ass;*.srt;*.ASS;*.SRT"),wxFD_OPEN|wxFD_FILE_MUST_EXIST);
    return dialog.ShowModal() == wxID_OK ? Path(from_wx(dialog.GetPath())) : Path();
}
bool prepared(agi::Context *c) {
    auto *ed = c->textSelectionController->GetControl();
    if (ed && osx::ime::is_preedit(ed)) {
        c->frame->StatusTimeout(to_wx("请先完成输入法选词"),3000);
        return false;
    }
    if ((c->karaoke && c->karaoke->IsEnabled()) ||
         studio::audio::HasPending(c->audioController->GetTimingController())) {
        c->frame->StatusTimeout(to_wx("请先提交或复原手动打轴，并退出卡拉 OK 模式"),3000);
        return false;
    }
    return true;
}

class Reference final : public wxDialog {
    agi::Context *c;
    Path file;
    std::vector<Cue> original;
    int shift = 0;
    bool dirty = false, updating = false;
    Grid *grid;
    wxChoice *primary, *secondary, *filter;
    wxStaticText *summary;
    wxTextCtrl *offset, *detail;
    wxButton *align, *hear, *jump, *take, *insert;
    wxTimer debounce{this};
    agi::signal::Connection changed, active, opened, saved, times, video, audio;
    static std::string style(wxChoice *box) {
        return box->GetSelection() > 0 ? from_wx(box->GetStringSelection()) : std::string();
    }
    static void styles(wxChoice *box, std::vector<Cue> const& rows, std::string current,
                       std::vector<std::string> names = {}) {
        std::set<std::string> all(names.begin(),names.end());
        for (auto& row : rows) all.insert(row.style);
        box->Clear();
        box->Append(to_wx("全部样式"));
        box->SetSelection(0);
        for (auto& name : all) if (!name.empty()) {
            int n = box->Append(to_wx(name));
            if (current == name) box->SetSelection(n);
        }
    }
    bool milliseconds() const { return agi::fs::HasExtension(c->subsController->Filename(),"srt"); }
    Pair const *selected() const { return dirty || updating ? nullptr : grid->At(grid->Index()); }
    void note(std::string const& msg) { summary->SetLabel(to_wx(msg)); }
    void Select(long n) {
        if (!grid->At(n)) return;
        grid->SetItemState(n,wxLIST_STATE_SELECTED|wxLIST_STATE_FOCUSED,wxLIST_STATE_SELECTED|wxLIST_STATE_FOCUSED);
        grid->EnsureVisible(n);
        Detail();
    }
    void Follow(bool fallback) {
        if (dirty || updating) return;
        auto *l = c->selectionController->GetActiveLine();
        if (l) for (long i = 0; i < long(grid->visible.size()); ++i)
            for (auto m : grid->At(i)->main) if (grid->main[m].id == l->Id) return Select(i);
        if (fallback) Select(0);
    }
    void Filter() {
        updating = true;
        grid->SetItemCount(0);
        grid->visible.clear();
        int mask[] = {0,127,Missing|Empty,Extra,Drift,Digits,Multiple,Invalid};
        int f = filter->GetSelection();
        int issues = 0;
        for (size_t i = 0; i < grid->pairs.size(); ++i) {
            auto flags = grid->pairs[i].flags;
            if (flags) ++issues;
            if (!f || (flags & mask[f])) grid->visible.push_back(int(i));
        }
        grid->SetItemCount(grid->visible.size());
        grid->Refresh();
        updating = false;
        note("显示 " + std::to_string(grid->visible.size()) + " / " + std::to_string(grid->pairs.size()) +
             "   ·   待看 " + std::to_string(issues) + "   ·   主稿换行时跟随，双击可定位");
        Follow(true);
        Detail();
    }
    void Rebuild() {
        debounce.Stop();
        updating = true;
        grid->SetItemCount(0);
        grid->visible.clear();
        grid->pairs.clear();
        grid->main = read(*c->ass,milliseconds());
        styles(primary,grid->main,style(primary),c->ass->GetStyles());
        auto a = style(primary), b = style(secondary);
        if (!a.empty()) std::erase_if(grid->main,[&](auto& row){return row.style != a;});
        grid->ref.clear();
        for (auto row : original) if (b.empty() || row.style == b) {
            row.start += shift;
            row.end += shift;
            grid->ref.push_back(std::move(row));
        }
        dirty = updating = false;
        try { grid->pairs = compare(grid->main,grid->ref); }
        catch (agi::Exception const& ex) { Detail(); note(ex.GetMessage()); return; }
        Filter();
    }
    std::string Candidate(Pair const& p, int& start, int& end) const {
        if (p.ref < 0 || p.flags & (Invalid|Multiple)) return "仅可从有效的一对一匹配取时间，或为漏句补空行。";
        auto& r = grid->ref[p.ref];
        auto *m = p.main.empty() ? nullptr : &grid->main[p.main.front()];
        auto name = m ? m->style : style(primary);
        if (!m && (name.empty() || !c->ass->GetStyle(name))) return "请先指定主稿中已有的样式，再补空行。";
        bool ms = milliseconds();
        start = ms ? r.start : int(agi::Time(r.start));
        end = ms ? r.end : int(agi::Time(r.end));
        auto video = c->project->VideoProvider();
        int frames = video ? video->GetFrameCount() : 0;
        if (frames && end > c->videoController->TimeAtFrame(frames)) return "超出视频结尾。";
        if (studio::qc::validate(start,end,c->project->Timecodes(),frames) != studio::qc::Kind::Valid)
            return "时间无效，或取整后不足一帧。";
        if (m && start == m->start && end == m->end) return "两稿时间一致。";
        for (auto& l : c->ass->Events) {
            if (l.Comment || l.Style.get() != name) continue;
            if (m && l.Id == m->id) {
                if (timed_effect(l)) return "该行含时序特效、绘图或无效标签，请手动确认时间。";
                continue;
            }
            if (start < (ms ? l.End.GetMilliseconds() : int(l.End)) &&
                end > (ms ? l.Start.GetMilliseconds() : int(l.Start))) return "会与同样式字幕重叠，请手动处理。";
        }
        return {};
    }
    void Detail() {
        if (updating) return;
        for (auto *b : {align,hear,jump,take,insert}) b->Disable();
        auto *p = selected();
        if (!p) { detail->ChangeValue(to_wx(dirty ? "正在更新对照…" : "没有符合筛选条件的字幕。")); return; }
        auto *r = p->ref < 0 ? nullptr : &grid->ref[p->ref];
        auto *m = p->main.empty() ? nullptr : &grid->main[p->main.front()];
        align->Enable(r && c->selectionController->GetActiveLine());
        hear->Enable((c->project->AudioProvider() || c->project->VideoProvider()) && !(p->flags & Invalid));
        jump->Enable(m || (c->project->VideoProvider() && !(p->flags & Invalid)));
        std::string msg;
        if (r) {
            if (p->ref > 0) msg += "上句    " + grid->ref[p->ref-1].Caption() + "\n";
            msg += "参考    " + period(*r) + "    " + r->Caption() + "\n";
            if (p->ref+1 < int(grid->ref.size())) msg += "下句    " + grid->ref[p->ref+1].Caption() + "\n";
        }
        for (int i : p->main) msg += "主稿    " + period(grid->main[i]) + "    " + grid->main[i].Caption() + "\n";
        int a = 0,b = 0;
        auto reason = Candidate(*p,a,b);
        take->Enable(reason.empty() && m);
        insert->Enable(reason.empty() && !m);
        if (reason.empty()) msg += (m ? "拟取时间    " : "拟补空行    ") + stamp(a) + " – " + stamp(b) +
                                   (m ? "" : "    补行后请填写正文再保存。");
        else msg += reason;
        detail->ChangeValue(to_wx(msg));
        detail->ShowPosition(0);
    }
    void Go(bool play) {
        auto *p = selected();
        if (!p || !prepared(c)) return;
        auto row = p->ref < 0 ? grid->main[p->main.front()] : grid->ref[p->ref];
        if (play) {
            if (!(p->flags & Invalid)) c->videoController->PlayReview({{std::max(0,row.start-200),row.end+200}});
            return;
        }
        c->videoController->Stop();
        if (!p->main.empty()) {
            int id = grid->main[p->main.front()].id;
            for (auto& l : c->ass->Events) if (l.Id == id) {
                c->selectionController->SetSelectionAndActive({&l},&l);
                break;
            }
        }
        if (c->project->VideoProvider() && row.start >= 0) c->videoController->JumpToTime(row.start);
    }
    void Apply(bool add) {
        auto *p = selected();
        if (!p || p->main.empty() != add || !prepared(c)) return;
        int a,b;
        auto reason = Candidate(*p,a,b);
        if (!reason.empty()) { note(reason); return; }
        auto& events = c->ass->Events;
        AssDialogue *target = nullptr;
        if (!add) {
            int id = grid->main[p->main.front()].id;
            for (auto& l : events) if (l.Id == id && !l.Comment) { target = &l; break; }
            if (!target) return;
        }
        c->videoController->Stop();
        if (c->audioController->IsPlaying()) c->audioController->Stop();
        if (add) {
            auto line = std::make_unique<AssDialogue>();
            line->Style = style(primary);
            line->Text = "";
            auto before = std::find_if(events.begin(),events.end(),[&](auto& l){
                return !l.Comment && l.Style == line->Style && l.Start.GetMilliseconds() > a;
            });
            events.insert(before,*line);
            target = line.release();
        }
        target->Start = a;
        target->End = b;
        c->ass->Commit(to_wx(add ? "参照补空行" : "取参考时间"),
                       add ? AssFile::COMMIT_DIAG_ADDREM : AssFile::COMMIT_DIAG_TIME);
        c->selectionController->SetSelectionAndActive({target},target);
        Rebuild();
        note(add ? "已补空行，请填写正文再保存。⌘Z 可撤销。" : "已取参考时间，主稿文字未改。⌘Z 可撤销。");
    }

    void Offset(bool useLine) {
        long value = 0;
        if (useLine) {
            auto *p = selected();
            auto *activeLine = c->selectionController->GetActiveLine();
            if (!activeLine || !p || p->ref < 0) return;
            value = (milliseconds() ? activeLine->Start.GetMilliseconds() : int(activeLine->Start))
                    - grid->ref[p->ref].start + shift;
        }
        else if (!offset->GetValue().ToLong(&value) || std::abs(double(value)) > 35999994)
            return note("偏移请输入 ±35999994 以内的整数毫秒。");
        shift = int(value);
        offset->ChangeValue(wxString::Format("%d",shift));
        Rebuild();
    }
public:
    Path const& File() const { return file; }
    void Load(Path const& name, std::vector<Cue> rows) {
        file = name;
        original = std::move(rows);
        shift = 0;
        offset->ChangeValue("0");
        filter->SetSelection(0);
        SetTitle(to_wx("双稿对照    ·    " + name.filename().string() + "（只读）"));
        auto *l = c->selectionController->GetActiveLine();
        styles(primary,{},l ? l->Style.get() : "",c->ass->GetStyles());
        styles(secondary,original,"");
        Rebuild();
    }
    explicit Reference(agi::Context *ctx)
    : wxDialog(ctx->parent,wxID_ANY,to_wx("双稿对照"),wxDefaultPosition,wxDefaultSize,
               wxDEFAULT_DIALOG_STYLE|wxRESIZE_BORDER), c(ctx) {
        SetName("mochi-reference");
        auto *outer = new wxBoxSizer(wxVERTICAL);
        auto row = [&] {
            auto *s = new wxBoxSizer(wxHORIZONTAL);
            outer->Add(s,0,wxEXPAND|wxTOP|wxLEFT|wxRIGHT,8);
            return s;
        };
        auto button = [&](wxSizer *s,const char *label,auto action) {
            auto *b = new wxButton(this,wxID_ANY,to_wx(label),wxDefaultPosition,wxDefaultSize,wxBU_EXACTFIT);
            b->Bind(wxEVT_BUTTON,[action](wxCommandEvent&){action();});
            s->Add(b,0,wxALIGN_CENTER_VERTICAL|wxRIGHT,5);
            return b;
        };
        auto *head = row();
        button(head,"换参考稿…",[this] {
            auto path = choose(this);
            if (!path.empty()) OpenStudioReference(c,path);
        });
        auto choice = [&](const char *title) {
            head->Add(new wxStaticText(this,wxID_ANY,to_wx(title)),0,wxALIGN_CENTER_VERTICAL|wxRIGHT,4);
            auto *box = new wxChoice(this,wxID_ANY);
            box->SetMinSize(FromDIP(wxSize(122,-1)));
            head->Add(box,1,wxALIGN_CENTER_VERTICAL|wxRIGHT,7);
            return box;
        };
        primary = choice("主稿");
        secondary = choice("参考");
        filter = choice("筛选");
        for (auto f : {"全部","仅疑点","漏句与待填","仅主稿","疑错位","数字不同","拆分与合并","时间越界"})
            filter->Append(to_wx(f));
        filter->Bind(wxEVT_CHOICE,[this](wxCommandEvent&){ if (!dirty) Filter(); });
        for (auto *box : {primary,secondary}) box->Bind(wxEVT_CHOICE,[this](wxCommandEvent&){ Rebuild(); });
        auto *options = row();
        options->Add(new wxStaticText(this,wxID_ANY,to_wx("参考偏移（毫秒）")),0,wxALIGN_CENTER_VERTICAL);
        offset = new wxTextCtrl(this,wxID_ANY,"0",wxDefaultPosition,FromDIP(wxSize(96,-1)),wxTE_PROCESS_ENTER);
        offset->Bind(wxEVT_TEXT_ENTER,[this](wxCommandEvent&){ Offset(false); });
        options->Add(offset,0,wxALIGN_CENTER_VERTICAL|wxRIGHT,5);
        button(options,"应用偏移",[this]{Offset(false);});
        align = button(options,"与主稿当前行对齐",[this]{Offset(true);});
        align->SetToolTip(to_wx("用所选参考句与主稿活动行的起点计算整份参考稿的偏移。不会修改字幕。"));
        button(options,"归零",[this]{offset->ChangeValue("0"); Offset(false);});
        options->AddStretchSpacer();
        button(options,"下一疑点",[this]{
            int n = grid->Index(), count = int(grid->visible.size());
            for (int i = 1; i <= count; ++i) {
                int j = (n+i)%count;
                if (grid->At(j)->flags) { Select(j); return; }
            }
            note("当前筛选下没有疑点。");
        });
        grid = new Grid(this);
        grid->Bind(wxEVT_LIST_ITEM_SELECTED,[this](wxListEvent&){ Detail(); });
        grid->Bind(wxEVT_LIST_ITEM_ACTIVATED,[this](wxListEvent&){ Go(false); });
        outer->Add(grid,1,wxEXPAND|wxALL,9);
        detail = new wxTextCtrl(this,wxID_ANY,"",wxDefaultPosition,FromDIP(wxSize(-1,124)),wxTE_MULTILINE|wxTE_READONLY);
        outer->Add(detail,0,wxEXPAND|wxLEFT|wxRIGHT,9);
        auto *actions = row();
        jump = button(actions,"定位",[this]{Go(false);});
        hear = button(actions,"试听片段",[this]{Go(true);});
        actions->AddStretchSpacer();
        take = button(actions,"取参考时间",[this]{Apply(false);});
        insert = button(actions,"补空行",[this]{Apply(true);});
        button(actions,"关闭对照",[this]{Close();});
        summary = new wxStaticText(this,wxID_ANY,"",wxDefaultPosition,wxDefaultSize,wxST_ELLIPSIZE_END|wxST_NO_AUTORESIZE);
        outer->Add(summary,0,wxEXPAND|wxALL,9);
        SetSizerAndFit(outer);
        SetSize(FromDIP(wxSize(862,545)));
        CentreOnParent();
        auto invalidate = [this](auto const&...){
            if (IsBeingDeleted()) return;
            dirty = true;
            Detail();
            debounce.StartOnce(220);
        };
        changed = c->ass->AddCommitListener(invalidate);
        saved = c->subsController->AddFileSaveListener(invalidate);
        times = c->project->AddTimecodesListener(invalidate);
        video = c->project->AddVideoProviderListener(invalidate);
        audio = c->project->AddAudioProviderListener(invalidate);
        active = c->selectionController->AddActiveLineListener([this]{ if (!IsBeingDeleted()) Follow(false); });
        opened = c->subsController->AddFileOpenListener([this]{ debounce.Stop(); if (!IsBeingDeleted()) Close(); });
        Bind(wxEVT_TIMER,[this](wxTimerEvent&){ if (!IsBeingDeleted()) Rebuild(); });
    }
};

struct Open final : cmd::Command {
    CMD_NAME("studio/reference/open")
    wxString StrMenu(const agi::Context *) const override { return to_wx("双稿对照…"); }
    wxString StrDisplay(const agi::Context *c) const override { return StrMenu(c); }
    wxString StrHelp() const override { return to_wx("只读载入 ASS 或 SRT，查漏句、错位、拆合与数字差异"); }
    void operator()(agi::Context *c) override {
        if (!prepared(c)) return;
        if (auto *d = c->dialog->Get<Reference>()) { d->Raise(); d->SetFocus(); return; }
        auto path = choose(c->parent);
        if (!path.empty()) OpenStudioReference(c,path);
    }
};
}

bool IsStudioReference(agi::Context *c, Path const& file) {
    auto *d = c && c->dialog ? c->dialog->Get<Reference>() : nullptr;
    return d && same(d->File(),file);
}

void OpenStudioReference(agi::Context *c, Path const& file) {
    auto fail = [&](std::string reason) {
        wxMessageBox(to_wx(reason),to_wx("无法载入参考稿"),wxOK|wxICON_WARNING,c->parent);
    };
    if (same(c->subsController->Filename(),file)) return fail("请选择主稿以外的另一份字幕。");
    if (!agi::fs::HasExtension(file,"ass") && !agi::fs::HasExtension(file,"srt"))
        return fail("请选择 UTF-8 编码的 ASS 或 SRT 文件。");
    try {
        // Import into a detached document. Never follow linked media, scripts
        // or project state, and retain only value snapshots of dialogue cues.
        AssFile temp;
        SubtitleFormat::GetReader(file,"UTF-8")->ReadFile(&temp,file,0,"UTF-8");
        auto rows = read(temp,agi::fs::HasExtension(file,"srt"));
        if (rows.empty()) return fail("这份参考稿里没有非注释字幕。");
        std::stable_sort(rows.begin(),rows.end(),[](auto& a,auto& b){return a.start < b.start;});
        c->dialog->Show<Reference>(c);
        if (auto *d = c->dialog->Get<Reference>()) d->Load(file,std::move(rows));
    }
    catch (agi::Exception const& e) { fail(e.GetMessage()); }
    catch (std::exception const& e) { fail(e.what()); }
}
void RegisterStudioReference() { cmd::reg(std::make_unique<Open>()); }
