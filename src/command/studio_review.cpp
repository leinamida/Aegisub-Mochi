#include "studio_review.h"
#include "command.h"
#include "../ass_dialogue.h"
#include "../ass_file.h"
#include "../audio_controller.h"
#include "../audio_karaoke.h"
#include "../audio_studio.h"
#include "../frame_main.h"
#include "../include/aegisub/context.h"
#include "../options.h"
#include "../project.h"
#include "../selection_controller.h"
#include "../subs_controller.h"
#include "../text_selection_controller.h"
#include "../utils.h"
#include "../video_controller.h"

#include <libaegisub/fs.h>
#include <algorithm>
#include <set>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/dialog.h>
#include <wx/listbox.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/stc/stc.h>
#include <wx/textctrl.h>

namespace {
    wxString U(const std::string& s) { return wxString::FromUTF8(s.c_str()); }
    std::string stamp(int ms) { return agi::Time(ms).GetAssFormatted(ms % 10 != 0); }
    void status(agi::Context *c, std::string text) { c->frame->StatusTimeout(U(text), 3000); }
    const char *const categories[] = {"翻译待定","时间轴","没听清","屏字"};
    const char *const filters[] = {"全部待查","手动标记","所有改动","文字改动","时间改动","新增与删除",
                                   "属性改动","翻译待定","时间轴","没听清","屏字"};
    using Part = StudioReview::Part;
    bool matches(StudioReview::Item const& item, int f) {
        if (!f) return true;
        if (item.serial) return f == 1 || (f >= 7 && item.label == filters[f]);
        return f == 2 || (f == 3 && item.text) || (f == 4 && item.timing) ||
               (f == 5 && (!item.before || !item.after)) || (f == 6 && item.meta);
    }
    int scopePart(int f) {
        return f == 3 ? Part::Text : f == 4 ? Part::Time : f == 6 ? Part::Meta : Part::All;
    }
    bool available(StudioReview::Item const& item, int part) {
        if (part == Part::ByFilter) return true;
        if (item.serial) return false;
        if (part == Part::All) return true;
        return (part == Part::Text && item.text) || (part == Part::Time && item.timing) ||
               (part == Part::Meta && item.meta);
    }
    bool sameTime(StudioReview::Line const& a, StudioReview::Line const& b) {
        return a.start == b.start && a.end == b.end;
    }
    bool sameMeta(StudioReview::Line const& a, StudioReview::Line const& b) {
        return a.layer == b.layer && a.margin == b.margin && a.style == b.style &&
               a.actor == b.actor && a.effect == b.effect;
    }
    bool sameItem(StudioReview::Item const& a, StudioReview::Item const& b) {
        return a.id == b.id && a.serial == b.serial;
    }
    bool mayLeave(agi::Context *c) {
        auto *editor = c->textSelectionController->GetControl();
        if (editor && osx::ime::is_preedit(editor)) {
            status(c, "请先确认或取消正在输入的文字");
            return false;
        }
        if (studio::audio::HasPending(c->audioController->GetTimingController()) ||
            (!OPT_GET("Audio/Auto/Commit")->GetBool() && c->karaoke && c->karaoke->IsEnabled())) {
            status(c, "请先提交或复原手动打轴修改");
            return false;
        }
        return true;
    }
    std::string describe(StudioReview::Line const& l) {
        return stamp(l.start) + " – " + stamp(l.end) + "    " + l.style + "  ·  层 " +
            std::to_string(l.layer) + (l.actor.empty() ? "" : "    " + l.actor) +
            (l.effect.empty() ? "" : "    " + l.effect) +
            "    边距（左 / 右 / 垂直） " + std::to_string(l.margin[0]) + " / " +
            std::to_string(l.margin[1]) + " / " + std::to_string(l.margin[2]) + "\n" + l.text;
    }
}

StudioReview::Line StudioReview::Read(AssDialogue const& d) {
    return {d.Id, d.Start.GetMilliseconds(), d.End.GetMilliseconds(), d.Layer,
            d.Text.get(), d.Style.get(), d.Actor.get(), d.Effect.get(), d.Margin};
}

void AttachStudioReview(agi::Context *c) {
    c->studioReview = std::make_shared<StudioReview>(c);
}

StudioReview::StudioReview(agi::Context *context)
: c(context), opened(c->subsController->AddFileOpenListener([this]{ OnOpen(); })),
  saved(c->subsController->AddFileSaveListener(&StudioReview::OnSave, this)),
  // Undo and redo emit COMMIT_NEW. RefreshBar reads the event list only,
  // so it is safe even before the editing selection has been rebound.
  changed(c->ass->AddCommitListener([this]{ RefreshBar(); })) {
    Clear();
}

void StudioReview::Reset() {
    StopFlow();
    Clear();
    Persist();
}

void StudioReview::Clear() {
    scope = 0;
    serial = 0;
    initial.clear();
    checked.clear();
    undo.reset();
    marks.clear();
    last.reset();
    for (auto const& d : c->ass->Events)
        if (!d.Comment) initial.emplace(d.Id,Read(d));
}

void StudioReview::Mark(int kind) {
    // No navigation or seeking while marking. In particular, do not let
    // "sync video to active selection" pause the video.
    auto *active = c->selectionController->GetActiveLine();
    auto *audio = c->audioController.get();
    auto *video = c->videoController.get();
    bool byTime = c->project->VideoProvider() || audio->IsPlaying();
    bool ms = agi::fs::HasExtension(c->subsController->Filename(),"srt");
    auto time = [ms](agi::Time value) { return ms ? value.GetMilliseconds() : int(value); };
    int t = video->IsPlaying() ? video->TimeAtFrame(video->GetFrameN()) :
            audio->IsPlaying() ? audio->GetPlaybackPosition() :
            c->project->VideoProvider() ? video->TimeAtFrame(video->GetFrameN()) :
            active ? time(active->Start) : 0;
    t = std::max(0, t);
    auto *match = byTime ? nullptr : active;
    int rank = -1;
    if (byTime) for (auto &d : c->ass->Events) {
        if (d.Comment || time(d.Start) > t || time(d.End) <= t) continue;
        int score = (&d == active ? 3 : active && d.Style == active->Style ? 2 : 1);
        if (kind == 3 && d.Text.get().find("\\pos(") != std::string::npos) score += 5;
        if (score > rank) { match = &d; rank = score; }
    }
    Item item;
    item.serial = ++serial;
    item.label = categories[kind];
    item.time = t;
    if (match && !match->Comment) {
        item.id = match->Id;
        item.before = Read(*match);
    }
    marks.push_back(item);
    RefreshBar();
    status(c, "已标记「" + item.label + "」  " + stamp(t) + "    待查标记 " + std::to_string(marks.size()) + " 条");
    Persist();
}

StudioReview::Items StudioReview::Collect() const {
    Items result = marks;
    std::map<int,int> rows;
    std::map<int,Line> current;
    for (auto const& d : c->ass->Events) {
        if (d.Comment) continue;
        rows[d.Id] = d.Row + 1;
        current.emplace(d.Id, Read(d));
    }
    for (auto &item : result) {
        if (auto i = current.find(item.id); i != current.end()) {
            item.row = rows.at(item.id);
            item.after = i->second;
        }
    }
    auto change = [&](int id, std::optional<Line> prev, std::optional<Line> now) {
        if (prev == now) return;
        if (auto i = checked.find(id); i != checked.end() && i->second == now) return;
        Item item;
        item.id = id;
        item.time = now ? now->start : prev->start;
        if (now) item.row = rows.at(id);
        item.before = prev;
        item.after = now;
        // Structural changes are reviewed once as such. A text-only pass
        // must never silently approve a removed line or a newly inserted cue.
        if (!prev) item.label = "新增";
        else if (!now) item.label = "删除或注释";
        else {
            auto i = checked.find(id);
            auto const& done = i != checked.end() && i->second ? *i->second : *prev;
            item.text = prev->text != now->text && done.text != now->text;
            item.timing = !sameTime(*prev,*now) && !sameTime(done,*now);
            item.meta = !sameMeta(*prev,*now) && !sameMeta(done,*now);
            if (!item.text && !item.timing && !item.meta) return;
            if (item.text && item.timing) item.label = "文字与时间";
            else if (item.text) item.label = "改字";
            else if (item.timing) item.label = "改轴";
            if (item.meta) {
                if (!item.label.empty()) item.label += "、";
                if (prev->margin == now->margin) item.label += "属性";
                else {
                    bool more = prev->actor != now->actor || prev->layer != now->layer ||
                                prev->effect != now->effect || prev->style != now->style;
                    item.label += more ? "边距及属性" : "边距";
                }
            }
        }
        result.push_back(std::move(item));
    };
    for (auto const& [id, old] : initial) {
        auto i = current.find(id);
        if (i == current.end()) change(id, old, {});
        else change(id, old, i->second);
    }
    for (auto const& [id, now] : current)
        if (!initial.count(id)) change(id, {}, now);
    std::stable_sort(result.begin(), result.end(), [](auto const& a, auto const& b) {
        return a.time < b.time;
    });
    return result;
}

bool StudioReview::Approve(Item const& item, int part) {
    if (!available(item,part)) return false;
    Approval action;
    action.id = item.id;
    action.filter = scope;
    if (item.serial) {
        auto it = std::find_if(marks.begin(),marks.end(),[&](auto const& m){ return sameItem(m,item); });
        if (it == marks.end()) return false;
        action.mark = *it;
        marks.erase(it);
    }
    else {
        if (auto it = checked.find(item.id); it != checked.end()) {
            action.hadPrevious = true;
            action.previous = it->second;
        }
        if (part == ByFilter) part = scopePart(scope);
        if (part == All) checked[item.id] = item.after;
        else {
            if (!item.before || !item.after || !available(item,part)) return false;
            auto const& revision = *item.after;
            auto value = action.previous.value_or(*item.before);
            if (part == Text) value.text = revision.text;
            if (part == Time) {
                value.start = revision.start;
                value.end = revision.end;
            }
            if (part == Meta) {
                value.layer = revision.layer;
                value.margin = revision.margin;
                value.style = revision.style;
                value.actor = revision.actor;
                value.effect = revision.effect;
            }
            checked[item.id] = std::move(value);
        }
    }
    undo = std::move(action);
    return true;
}

void StudioReview::Done(Item const& item) {
    if (!Approve(item,ByFilter)) return;
    RefreshBar();
    Persist();
}

void StudioReview::Undo() {
    if (mayLeave(c)) UndoApproval(false);
}

void StudioReview::UndoApproval(bool inList) {
    if (!CanUndo()) return;
    auto action = std::move(*undo);
    undo.reset();
    if (action.mark) {
        auto position = std::lower_bound(marks.begin(),marks.end(),action.mark->serial,
            [](Item const& mark, int number){ return mark.serial < number; });
        marks.insert(position,*action.mark);
    }
    else if (action.hadPrevious) checked[action.id] = std::move(action.previous);
    else checked.erase(action.id);
    scope = action.filter;
    last = std::make_pair(action.id,action.mark ? action.mark->serial : 0);
    auto items = Pending();
    auto found = std::find_if(items.begin(),items.end(),[&](auto const& i){
        return *last == std::make_pair(i.id,i.serial);
    });
    if (current && found != items.end()) {
        ShowItem(*found,items.size());
        return;
    }
    if (found == items.end() && !inList) {
        // The edit itself may have been undone after confirmation.
        scope = 0;
        last.reset();
    }
    RefreshBar();
    status(c,found != items.end() ? "已撤回上次核对，待查项已恢复" : "已撤回上次核对，字幕当前没有对应改动");
    Persist();
}

StudioReview::Ranges StudioReview::Clips(Items const& items) {
    Ranges spans, merged;
    auto add = [&](int begin, int end) {
        spans.emplace_back(std::max(0,begin-450), std::max(end,begin+10)+450);
    };
    for (auto const& item : items) {
        if (item.serial) {
            // An uncaptioned pause or an unusually long line still gets a
            // useful preview at the exact marked position.
            add(std::max(0,item.time-1200), item.time+850);
            if (item.before && item.before->end-item.before->start <= 8000)
                add(item.before->start, item.before->end);
        }
        else {
            if (item.before && (item.timing || !item.after)) add(item.before->start, item.before->end);
            if (item.after) add(item.after->start, item.after->end);
        }
    }
    std::sort(spans.begin(),spans.end());
    for (auto const& span : spans) {
        if (merged.empty() || span.first > merged.back().second) merged.push_back(span);
        else merged.back().second = std::max(merged.back().second,span.second);
    }
    return merged;
}

void StudioReview::Play(Items const& items, bool navigate, int filter) {
    if (items.empty()) { status(c, "当前没有待回放的项目"); return; }
    if (!mayLeave(c)) return;
    auto const& head = items.front();
    auto *video = c->videoController.get();
    video->Stop();
    c->audioController->Stop();
    if (navigate) {
        if (!checks) last = std::make_pair(head.id,head.serial);
        for (auto &d : c->ass->Events) if (d.Id == head.id && !d.Comment) {
            c->selectionController->SetSelectionAndActive({&d},&d);
            break;
        }
    }
    if (!c->project->VideoProvider() && !c->project->AudioProvider()) {
        status(c, "没有加载视频或音频    " + head.label + "  " + stamp(head.time));
        return;
    }
    Ranges ranges;
    if ((checks && navigate) || filter == 3 || filter == 6) {
        // Text and attribute passes only need the current cue. A QC serial
        // identifies an issue, not a manual playback marker.
        auto live = items;
        for (auto& item : live) {
            if (checks && navigate && item.after) {
                item.serial = 0;
                auto& line = *item.after;
                // Invalid or out-of-range cues can have no playable interval.
                // Long lines and late cuts should start at the actual finding.
                if (line.end - line.start > 8000 || item.time < line.start ||
                    item.time >= line.end || item.time - line.start > 2000) {
                    line.start = std::max(0,item.time - 750);
                    line.end = item.time + 750;
                }
            }
            item.timing = false;
        }
        ranges = Clips(live);
    }
    else ranges = Clips(items);
    status(c, navigate ? head.label + "  " + stamp(head.time) :
           "回放 " + std::to_string(items.size()) + " 条，共 " + std::to_string(ranges.size()) + " 段");
    video->PlayReview(std::move(ranges));
    if (!video->IsPlaying() && !c->audioController->IsPlaying()) status(c,"没有可播放的区间，请检查媒体时长");
}

void StudioReview::Next() {
    if (InFlow()) { Skip(); return; }
    auto all = Collect();
    if (all.empty()) { status(c,"没有待校对的标记或改动"); return; }
    auto i = all.begin();
    if (last) {
        auto found = std::find_if(i, all.end(), [&](auto const& a){
            return *last == std::make_pair(a.id,a.serial);
        });
        if (found != all.end() && ++found != all.end()) i = found;
    }
    Play({*i}, true);
}

wxWindow *StudioReview::CreateBar(wxWindow *parent) {
    bar = new wxPanel(parent);
    auto *row = new wxBoxSizer(wxHORIZONTAL);
    auto *title = new wxStaticText(bar,wxID_ANY,U("连续返校"));
    title->SetFont(title->GetFont().Bold());
    row->Add(title,0,wxALIGN_CENTER_VERTICAL | wxRIGHT,10);
    summary = new wxStaticText(bar,wxID_ANY,"",wxDefaultPosition,wxDefaultSize,
                               wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
    summary->SetName("mochi-review-summary");
    summary->SetMinSize(bar->FromDIP(wxSize(90,-1)));
    row->Add(summary,1,wxALIGN_CENTER_VERTICAL);
    auto add = [&](const char *label, const char *help, auto fn) {
        auto *btn = new wxButton(bar,wxID_ANY,U(label),wxDefaultPosition,wxDefaultSize,wxBU_EXACTFIT);
        btn->SetToolTip(U(help));
        btn->Bind(wxEVT_BUTTON,[fn](wxCommandEvent&){ fn(); });
        row->Add(btn,0,wxALIGN_CENTER_VERTICAL | wxLEFT,4);
        return btn;
    };
    add("重听","再听当前疑点",[this]{ Replay(); });
    add("跳过","保留待查，播放下一项",[this]{ Skip(); });
    partButtons[0] = add("核字","只核对文字",[this]{ ConfirmPart(Text); });
    partButtons[1] = add("核轴","只核对时间",[this]{ ConfirmPart(Time); });
    partButtons[2] = add("属性","只核对边距、样式、层、演员和特效",[this]{ ConfirmPart(Meta); });
    confirmButton = add("核对并继续","按当前筛选核对并继续",[this]{ Confirm(); });
    undoButton = add("撤回","撤回上次核对，保留字幕编辑",[this]{ Undo(); });
    add("退出","退出连续返校，保留待查项",[this]{ ToggleFlow(); });
    auto *outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(row,0,wxEXPAND | wxLEFT | wxRIGHT | wxTOP | wxBOTTOM,6);
    bar->SetSizer(outer);
    bar->Hide();
    return bar;
}

StudioReview::Items StudioReview::Pending() const {
    if (checks) return checks();
    auto items = Collect();
    std::erase_if(items,[this](auto const& i){ return !matches(i,scope); });
    return items;
}

// Redraw the queue after edits or marks without seeking, stealing focus,
// interrupting playback, or implicitly approving an item removed by undo.
void StudioReview::RefreshBar() {
    if (!current || !summary) return;
    auto items = Pending();
    for (auto const& item : items) {
        if (item.id == current->id && item.serial == current->serial) {
            current = item;
            DescribeItem(item,items.size());
            return;
        }
    }
    currentPending = false;
    UpdateActions();
    auto label = U(std::string(checks ? "全片质检" : filters[scope]) + " " + std::to_string(items.size()) +
                   "  ·  当前项已移出待查，按「跳过」继续");
    summary->SetLabelText(label);
    summary->SetToolTip(label);
}

void StudioReview::DescribeItem(Item const& it,size_t count) {
    currentPending = true;
    UpdateActions();
    std::string label = std::string(checks ? "全片质检" : filters[scope]) + " " + std::to_string(count) + "  ·  " +
        it.label + "  " + stamp(it.time) + (it.row ? "  第 " + std::to_string(it.row) + " 行" : "  时间点");
    if (!checks && it.before) label += (it.serial ? "  标记时  " : "  原稿  ") + it.before->text;
    summary->SetLabelText(U(label));
    summary->SetToolTip(U(label));
}

bool StudioReview::CanConfirm(int part) const {
    return current && currentPending && (!checks || part == ByFilter) && available(*current,part);
}

void StudioReview::UpdateActions() {
    bool separate = !checks && scopePart(scope) == All && current->before && current->after && !current->serial;
    for (int part = Text; part <= Meta; ++part) {
        partButtons[part - 1]->Show(separate);
        partButtons[part - 1]->Enable(CanConfirm(part));
    }
    undoButton->Show(!checks);
    undoButton->Enable(CanUndo());
    confirmButton->Enable(currentPending);
    confirmButton->SetLabelText(U(checks ? "已检查" : current->serial ? "确认标记" :
        scope == 3 ? "只核文字" : scope == 4 ? "只核时间" : scope == 6 ? "只核属性" : "整行核对"));
    bar->Layout();
}

void StudioReview::ShowItem(Item item,size_t count) {
    current = std::move(item);
    auto const& it = *current;
    // Keep shortcuts in their original context. In particular do not
    // redirect a pending grid/audio Space event into the text control.
    auto *editor = c->textSelectionController->GetControl();
    bool keepFocus = editor && editor->HasFocus();
    DescribeItem(it,count);
    bar->Show();
    bar->GetParent()->Layout();
    bar->Layout();
    Play({it},true,checks ? 0 : scope);
    if (keepFocus && !editor->HasFocus()) editor->SetFocus();
    if (!checks) Persist();
}

void StudioReview::StopFlow(bool stop) {
    if (!current) return;
    current.reset();
    currentPending = false;
    checks = {};
    acknowledge = {};
    if (stop) {
        c->videoController->Stop();
        c->audioController->Stop();
    }
    bar->Hide();
    bar->GetParent()->Layout();
}

void StudioReview::StartChecks(std::function<Items()> collect,
                               std::function<void(Item const&)> approve, size_t first) {
    if (!bar || !collect || !approve || !mayLeave(c)) return;
    auto items = collect();
    if (items.empty()) { status(c,"没有待处理的质检项"); return; }
    StopFlow();
    checks = std::move(collect);
    acknowledge = std::move(approve);
    ShowItem(items[std::min(first,items.size() - 1)],items.size());
}

void StudioReview::Start(int filter, Item const *first) {
    if (!bar || !mayLeave(c)) return;
    scope = filter;
    auto items = Pending();
    if (items.empty()) {
        status(c,scope && !Collect().empty() ? "此筛选没有待查项，可在「校对记录」切换范围" : "没有待校对的标记或改动");
        return;
    }
    auto chosen = std::find_if(items.begin(),items.end(),[&](auto const& item) {
        if (first) return item.id == first->id && item.serial == first->serial;
        return last && *last == std::make_pair(item.id,item.serial);
    });
    ShowItem(chosen == items.end() ? items.front() : *chosen,items.size());
}

void StudioReview::ToggleFlow() {
    if (current) {
        StopFlow();
        status(c,"已退出连续返校，未核对的项目仍保留");
    }
    else Start(scope);
}

void StudioReview::Advance(bool confirm, int part) {
    if (!current || !mayLeave(c)) return;
    auto items = Pending();
    auto it = std::find_if(items.begin(),items.end(),[&](auto const& item) {
        return item.id == current->id && item.serial == current->serial;
    });
    if (it != items.end()) {
        if (confirm) {
            auto *active = c->selectionController->GetActiveLine();
            if (it->after && (!active || it->id != active->Id)) {
                status(c,"当前行已切换，请点「重听」返回待校行，或跳过此项");
                return;
            }
            // Confirm the live revision, not the text from before editing.
            auto index = size_t(it - items.begin());
            if (checks) {
                if (part != ByFilter) return;
                acknowledge(*it);
            }
            else if (!Approve(*it,part)) return;
            items = Pending();
            // A partial confirmation may leave other parts of this row.
            it = index < items.size() ? items.begin() + index : items.end();
        }
        else ++it;
    }
    else {
        // Undo or a change of type can remove the current item from the filter.
        it = std::find_if(items.begin(),items.end(),[&](auto const& i){ return i.time >= current->time; });
    }
    if (items.empty()) {
        bool wasChecks = !!checks;
        StopFlow();
        if (wasChecks) { status(c,"当前质检筛选已完成"); return; }
        auto remaining = Collect().size();
        scope = 0;
        last.reset();
        Persist();
        status(c,remaining ? "此筛选已核对完，其他待查 " + std::to_string(remaining) + " 条" : "本轮全部核对完毕");
        return;
    }
    ShowItem(it == items.end() ? items.front() : *it,items.size());
}

void StudioReview::Skip() { Advance(false); }
void StudioReview::Confirm() { Advance(true); }
void StudioReview::ConfirmPart(int part) {
    if (CanConfirm(part)) Advance(true,part);
}
void StudioReview::Replay() {
    if (!current || !mayLeave(c)) return;
    auto items = Pending();
    for (auto const& item : items) {
        if (item.id == current->id && item.serial == current->serial) {
            ShowItem(item,items.size());
            return;
        }
    }
    Advance(false);
}

void StudioReview::List() {
    if (!mayLeave(c)) return;
    StopFlow();
    c->videoController->Stop();
    c->audioController->Stop();
    wxDialog dlg(c->parent, wxID_ANY, U("校对记录"), wxDefaultPosition,
                 wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto *sizer = new wxBoxSizer(wxVERTICAL);
    auto *header = new wxBoxSizer(wxHORIZONTAL);
    auto *filter = new wxChoice(&dlg,wxID_ANY);
    for (auto title : filters)
        filter->Append(U(title));
    filter->SetSelection(scope);
    auto *summary = new wxStaticText(&dlg,wxID_ANY,"");
    header->Add(filter,0,wxALIGN_CENTER_VERTICAL);
    header->AddStretchSpacer();
    header->Add(summary,0,wxALIGN_CENTER_VERTICAL);
    sizer->Add(header,0,wxEXPAND | wxALL,12);
    auto *list = new wxListBox(&dlg,wxID_ANY,wxDefaultPosition,dlg.FromDIP(wxSize(640,200)),
                               0,nullptr,wxLB_SINGLE | wxLB_HSCROLL);
    sizer->Add(list,1,wxEXPAND | wxLEFT | wxRIGHT,12);
    auto *info = new wxTextCtrl(&dlg,wxID_ANY,wxEmptyString,wxDefaultPosition,dlg.FromDIP(wxSize(600,122)),
                                wxTE_READONLY | wxTE_MULTILINE);
    sizer->Add(info,0,wxEXPAND | wxALL,12);
    auto *hint = new wxStaticText(&dlg,wxID_ANY,"");
    sizer->Add(hint,0,wxLEFT | wxRIGHT,14);
    auto *actions = new wxBoxSizer(wxHORIZONTAL);
    auto partButton = [&](char const *label) {
        auto *btn = new wxButton(&dlg,wxID_ANY,U(label),wxDefaultPosition,wxDefaultSize,wxBU_EXACTFIT);
        actions->Add(btn,0,wxRIGHT,6);
        return btn;
    };
    std::array<wxButton*,4> parts{partButton("只核文字"),partButton("只核时间"),partButton("只核属性"),partButton("整行核对")};
    actions->AddStretchSpacer();
    auto *withdraw = partButton("撤回上次核对");
    sizer->Add(actions,0,wxEXPAND | wxLEFT | wxRIGHT | wxTOP,12);
    auto *footer = new wxBoxSizer(wxHORIZONTAL);
    auto button = [&](int id, const char *label) {
        auto *btn = new wxButton(&dlg,id,U(label));
        footer->Add(btn,0,wxRIGHT,6);
        return btn;
    };
    auto *done = button(wxID_ANY,"已核对");
    auto *playAll = button(wxID_ANY,"连播筛选结果");
    auto *flow = button(wxID_FORWARD,"连续返校");
    footer->AddStretchSpacer();
    button(wxID_CANCEL,"关闭");
    auto *jump = button(wxID_OK,"定位并回放");
    jump->SetDefault();
    sizer->Add(footer,0,wxEXPAND | wxALL,12);
    dlg.SetSizerAndFit(sizer);
    dlg.CentreOnParent();
    Items shown;
    auto update = [&] {
        int n = list->GetSelection();
        bool valid = n >= 0 && size_t(n) < shown.size();
        for (auto *b : {done,playAll,jump,flow}) b->Enable(valid);
        withdraw->Enable(CanUndo());
        for (int part = Text; part <= All; ++part) {
            parts[part - 1]->Show(part != scopePart(scope));
            parts[part - 1]->Enable(valid && available(shown[n],part));
        }
        done->SetLabelText(U(scope == 3 ? "只核文字" : scope == 4 ? "只核时间" : scope == 6 ? "只核属性" :
            valid && shown[n].serial ? "确认标记" : "整行核对"));
        if (!valid) {
            info->ChangeValue(U(filter->GetSelection() ? "当前筛选没有待查项目，可切换到「全部待查」。" :
                "暂无待查项目。播放时可用「校对 → 播放中标记」，本轮文字、时间和边距修改会自动列出。"));
            return;
        }
        auto const& entry = shown[n];
        std::string a = entry.serial ? "标记时    " : "原稿    ";
        a += entry.before ? describe(*entry.before) : (entry.serial ? "此处没有字幕" : "无");
        a += "\n\n现在    ";
        a += entry.after ? describe(*entry.after) : "无";
        info->ChangeValue(U(a));
    };
    auto populate = [&](int prefer) {
        shown.clear();
        list->Clear();
        int f = filter->GetSelection();
        auto all = Collect();
        for (auto const& item : all) {
            if (!matches(item,f)) continue;
            auto line = item.after ? item.after : item.before;
            std::string name = item.row ? "第 " + std::to_string(item.row) + " 行" : "时间点";
            list->Append(U(stamp(item.time) + "    " + name + "    " + item.label + "    " +
                           (line ? line->text : "")));
            if (prefer < 0 && last && *last == std::make_pair(item.id,item.serial)) list->SetSelection(int(shown.size()));
            shown.push_back(item);
        }
        if (!shown.empty() && list->GetSelection() < 0)
            list->SetSelection(std::clamp(prefer,0,int(shown.size())-1));
        summary->SetLabel(U("当前 " + std::to_string(shown.size()) + " 条    共 " + std::to_string(all.size()) + " 条待查"));
        hint->SetLabel(U(!notice.empty() ? notice : filename.empty() ?
            "未命名字幕请先保存，才能跨次恢复返校进度。" :
            "返校进度保存在本机。修改字幕后请保存，重开同一文件即可继续。"));
        update();
        dlg.Layout();
    };
    populate(-1);
    dlg.Fit();
    dlg.CentreOnParent();
    filter->Bind(wxEVT_CHOICE,[&](wxCommandEvent&){
        scope = filter->GetSelection();
        populate(0);
    });
    list->Bind(wxEVT_LISTBOX,[&](wxCommandEvent&){ update(); });
    list->Bind(wxEVT_LISTBOX_DCLICK,[&](wxCommandEvent&){ if (jump->IsEnabled()) dlg.EndModal(wxID_OK); });
    withdraw->Bind(wxEVT_BUTTON,[&](wxCommandEvent&){
        UndoApproval(true);
        filter->SetSelection(scope);
        populate(-1);
    });
    for (int part = Text; part <= All; ++part) {
        parts[part - 1]->Bind(wxEVT_BUTTON,[&,part](wxCommandEvent&){
            int i = list->GetSelection();
            if (i >= 0 && size_t(i) < shown.size() && Approve(shown[i],part)) {
                Persist();
                populate(i);
            }
        });
    }
    done->Bind(wxEVT_BUTTON,[&](wxCommandEvent&){
        int i = list->GetSelection();
        if (i>=0 && size_t(i)<shown.size()) { Done(shown[i]); populate(i); }
    });
    playAll->Bind(wxEVT_BUTTON,[&](wxCommandEvent&){ dlg.EndModal(wxID_APPLY); });
    flow->Bind(wxEVT_BUTTON,[&](wxCommandEvent&){ dlg.EndModal(wxID_FORWARD); });
    int priorScope = scope;
    int action = dlg.ShowModal();
    if (priorScope != scope) Persist();
    int i = list->GetSelection();
    if (action == wxID_OK && i>=0 && size_t(i)<shown.size()) Play({shown[i]},true,scope);
    else if (action == wxID_FORWARD && i>=0 && size_t(i)<shown.size()) Start(filter->GetSelection(),&shown[i]);
    else if (action == wxID_APPLY && !shown.empty()) Play(shown,false,scope);
}

namespace {
struct ReviewCommand final : cmd::Command {
    const char *id, *label, *help;
    int action;
    ReviewCommand(const char *id, const char *label, const char *help, int action)
    : id(id), label(label), help(help), action(action) {}
    CMD_NAME(id)
    wxString StrMenu(const agi::Context *) const override { return U(label); }
    wxString StrDisplay(const agi::Context *c) const override { return StrMenu(c); }
    wxString StrHelp() const override { return U(help); }
    int Type() const override {
        if (action == 8) return cmd::COMMAND_TOGGLE;
        return action > 8 ? cmd::COMMAND_VALIDATE : cmd::COMMAND_NORMAL;
    }
    bool IsActive(const agi::Context *c) override { return c && c->studioReview && c->studioReview->InFlow(); }
    bool Validate(const agi::Context *c) override {
        if (!c || !c->studioReview) return false;
        auto& review = *c->studioReview;
        if (action == 15) return review.CanUndo();
        if (action >= 11) return review.CanConfirm(action - 10);
        return action <= 8 || IsActive(c);
    }
    void operator()(agi::Context *c) override {
        auto &review = *c->studioReview;
        if (action < 4) { review.Mark(action); return; }
        if (action == 8) { review.ToggleFlow(); return; }
        if (action == 9) { review.Confirm(); return; }
        if (action == 10) { review.Replay(); return; }
        if (action == 15) { review.Undo(); return; }
        if (action >= 11) { review.ConfirmPart(action - 10); return; }
        if (!mayLeave(c)) return;
        if (action == 4) review.List();
        else if (action == 5) review.Next();
        else if (action == 6) {
            auto items = review.Collect();
            std::erase_if(items,[](auto const& i){return i.serial!=0;});
            review.Play(items,false);
        }
        else if (wxMessageBox(U("将当前字幕作为新原稿，清空本轮标记和校对记录。字幕内容不变。继续吗？"),
                              U("开始新一轮校对"),wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION,c->parent)==wxYES) {
            review.Reset();
            status(c,"已记录本轮原稿");
        }
    }
};
}

void RegisterStudioReview() {
    auto add = [](const char *id, const char *label, const char *help, int n) {
        cmd::reg(std::make_unique<ReviewCommand>(id,label,help,n));
    };
    add("studio/mark/translation","翻译待定","标记播放位置，不打断播放",0);
    add("studio/mark/timing","时间轴","标记需要重新对轴的位置",1);
    add("studio/mark/audio","没听清","标记要重新听的位置",2);
    add("studio/mark/sign","屏字","标记屏幕文字，优先关联定位行",3);
    add("studio/review/list","校对记录…","筛选标记和改动，查看前后差异，核对或回放",4);
    add("studio/review/next","下一处待校对","按时间定位并回放，末尾回到第一处",5);
    add("studio/review/play","只回放改过的地方","连续回放未核对的修改区间，合并重合片段",6);
    add("studio/review/reset","开始新一轮校对…","以当前字幕为原稿，重新记录标记和改动",7);
    add("studio/review/flow","连续返校","从待查项开始逐条回放，再按一次退出",8);
    add("studio/review/confirm","核对并继续","按当前筛选核对并回放下一处",9);
    add("studio/review/replay","重听当前疑点","回放当前项目并返回对应的字幕行",10);
    add("studio/review/confirm/text","只核对文字","连续返校中只确认文字改动",11);
    add("studio/review/confirm/time","只核对时间","连续返校中只确认时间改动",12);
    add("studio/review/confirm/meta","只核对属性","连续返校中只确认边距、样式、层、演员和特效",13);
    add("studio/review/confirm/all","整行核对","确认当前行的所有改动，保留手动标记",14);
    add("studio/review/undo","撤回上次核对","恢复上次确认的改动或手动标记，字幕内容保持不变",15);
}
