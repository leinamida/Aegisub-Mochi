#include "studio_tools.h"
#include "studio_audio.h"
#include "studio_review.h"
#include "command.h"
#include "../ass_dialogue.h"
#include "../audio_controller.h"
#include "../audio_box.h"
#include "../audio_studio.h"
#include "../compat.h"
#include "../frame_main.h"
#include "../include/aegisub/context.h"
#include "../include/aegisub/hotkey.h"
#include "../options.h"
#include "../project.h"
#include "../selection_controller.h"
#include "../text_selection_controller.h"
#include "../video_controller.h"

#include <libaegisub/hotkey.h>
#include <wx/button.h>
#include <wx/menu.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/stc/stc.h>
#include <wx/timer.h>

namespace {
constexpr auto option = "Studio/Action Bar";
struct Toggle final : cmd::Command {
    CMD_NAME("studio/actions/toggle")
    CMD_TYPE(COMMAND_TOGGLE)
    wxString StrMenu(const agi::Context *) const override { return to_wx("显示快捷操作栏"); }
    wxString StrDisplay(const agi::Context *c) const override { return StrMenu(c); }
    wxString StrHelp() const override { return to_wx("在字幕表上方显示适合当前操作的命令和快捷键提示"); }
    bool IsActive(const agi::Context *) override { return OPT_GET(option)->GetBool(); }
    void operator()(agi::Context *c) override { OPT_SET(option)->SetBool(!IsActive(c)); }
};

// Reuse the editor's checks (including composition, tags and pending audio).
// Both commands select their destination only after a successful edit.
struct Joint final : cmd::Command {
    const char *id, *label, *edit;
    bool backwards;
    Joint(const char *id, const char *label, const char *edit, bool backwards = false)
    : id(id), label(label), edit(edit), backwards(backwards) {}
    CMD_NAME(id)
    CMD_TYPE(COMMAND_VALIDATE)
    wxString StrMenu(const agi::Context *) const override { return to_wx(label); }
    wxString StrDisplay(const agi::Context *c) const override { return StrMenu(c); }
    wxString StrHelp() const override { return to_wx("先修改文字，再试听接缝。取消调轴会保留文字修改，两步可分别撤销"); }
    bool Validate(const agi::Context *c) override {
        return c && c->project->AudioProvider() && c->selectionController->GetActiveLine() &&
               c->selectionController->GetSelectedSet().size() == 1;
    }
    void operator()(agi::Context *c) override {
        if (studio::audio::HasPending(c->audioController->GetTimingController())) {
            c->frame->StatusTimeout(to_wx("请先提交或复原手动打轴修改"),3000);
            return;
        }
        int from = c->selectionController->GetActiveLine()->Id;
        cmd::call(edit, c);
        auto *to = c->selectionController->GetActiveLine();
        if (to && to->Id != from)
            ShowStudioJoint(c, backwards ? to->Id : from, backwards ? from : to->Id);
    }
};

enum Mode { Always, Normal, Text, Playing, Review, Timing };
struct Action { Mode mode; const char *id, *label; };
constexpr Action actions[] = {
    {Always,"studio/audio/tap","边播边打"},
    {Always,"studio/audio/breath","找气口"},
    {Always,"studio/qc/list","全片质检"},
    {Always,"studio/reference/open","双稿对照"},
    {Always,"studio/review/list","校对记录"},
    {Always,"studio/shortcuts","小抄"},
    {Normal,"edit/line/split/smart","拆句"},
    {Normal,"studio/joint/split","拆句找气口"},
    {Normal,"studio/review/flow","连续返校"},
    {Normal,"studio/review/undo","撤回核对"},
    {Text,"edit/line/word/prev","上挪"},
    {Text,"edit/line/word/next","下挪"},
    {Text,"studio/joint/prev","上挪调轴"},
    {Text,"studio/joint/next","下挪调轴"},
    {Playing,"studio/mark/translation","翻译待定"},
    {Playing,"studio/mark/timing","时间轴"},
    {Playing,"studio/mark/audio","没听清"},
    {Playing,"studio/mark/sign","屏字"},
    {Review,"studio/review/confirm/all","整行核对"},
    {Review,"audio/studio/hear/start","听句首"},
    {Review,"audio/studio/hear/end","听句尾"},
    {Timing,"audio/studio/hear/start","听句首"},
    {Timing,"audio/studio/hear/end","听句尾"},
    {Timing,"audio/studio/link","双句联动"},
    {Timing,"time/qc/list","闪帧"},
};
class ActionBar final : public wxPanel {
    agi::Context *c;
    wxTimer timer{this};
    wxStaticText *mode = nullptr;
    wxButton *more;
    std::vector<size_t> overflow;
    int lastWidth = 0;
    std::vector<wxButton *> buttons;
    agi::signal::Connection setting, keys;
    Mode current = Always;
    // On macOS FindFocus may return null when another window is key.
    // Remember the last editing surface separately in each project.
    bool audioFocus = false;
    void OnChildFocus(wxChildFocusEvent& event) {
        auto *child = event.GetWindow();
        if (child && !IsDescendant(child))
            audioFocus = c->audioBox && c->audioBox->IsDescendant(child);
        event.Skip();
    }
    Mode ContextMode() const {
        if (c->studioReview->InFlow()) return Review;
        if (c->videoController->IsPlaying() || c->audioController->IsPlaying()) return Playing;
        // Scintilla retains its selection after focus moves to the waveform.
        // Keep that selection for the editor, but expose the timing commands.
        auto *focus = wxWindow::FindFocus();
        bool focused = focus && GetParent()->IsDescendant(focus) && !IsDescendant(focus)
            ? c->audioBox && c->audioBox->IsDescendant(focus) : audioFocus;
        if (studio::audio::HasPending(c->audioController->GetTimingController()) ||
            (focused && c->project->AudioProvider())) return Timing;
        auto *edit = c->textSelectionController->GetControl();
        if (edit && edit->GetSelectionStart() != edit->GetSelectionEnd()) return Text;
        return Normal;
    }
    void Hints() {
        for (size_t i = 0; i < buttons.size(); ++i) {
            auto tip = cmd::get(actions[i].id)->GetTooltip("Default");
#ifdef __WXMAC__
            tip.Replace("Ctrl-",to_wx("⌘"));
            tip.Replace("Alt-",to_wx("⌥"));
            tip.Replace("Shift-",to_wx("⇧"));
#endif
            buttons[i]->SetToolTip(tip);
        }
    }
    void Arrange() {
        // Keep a single row above the grid, even on a narrow display.
        lastWidth = GetClientSize().x;
        int left = lastWidth - 8;
        std::vector<size_t> active;
        for (size_t i = 0; i < buttons.size(); ++i) {
            bool show = actions[i].mode == Always || actions[i].mode == current;
            buttons[i]->Show(show);
            if (show) {
                active.push_back(i);
                left -= buttons[i]->GetBestSize().x + 3;
            }
        }
        int modeWidth = mode->GetBestSize().x + 16;
        left -= modeWidth;
        mode->Show();
        overflow.clear();
        if (left < 0) {
            left += modeWidth;
            mode->Hide();
            if (left < 0) left -= more->GetBestSize().x + 3;
            while (left < 0 && !active.empty()) {
                size_t i = active.back();
                active.pop_back();
                overflow.push_back(i);
                left += buttons[i]->GetBestSize().x + 3;
                buttons[i]->Hide();
            }
        }
        more->Show(!overflow.empty());
        Layout();
    }
    void More() {
        wxMenu menu;
        auto available = overflow;
        for (auto it = available.rbegin(); it != available.rend(); ++it) {
            auto *command = cmd::get(actions[*it].id);
            menu.Append(int(*it)+1,command->StrMenu(c))->Enable(command->Validate(c));
        }
        int n = GetPopupMenuSelectionFromUser(menu);
        if (n > 0 && n <= int(buttons.size())) cmd::call(actions[n-1].id,c);
    }
    void UpdateButtons() {
        auto next = ContextMode();
        bool changed = current != next;
        if (changed) {
            current = next;
            mode->SetLabel(to_wx(next == Playing ? "标记" : next == Text ? "选词" :
                                 next == Review ? "返校" : next == Timing ? "打轴" : "编辑"));
        }
        for (size_t i = 0; i < buttons.size(); ++i) {
            auto& a = actions[i];
            bool visible = a.mode == Always || a.mode == current;
            auto *btn = buttons[i];
            if (!visible) continue;
            auto *command = cmd::get(a.id);
            bool enabled = command->Validate(c);
            if (btn->IsThisEnabled() != enabled) btn->Enable(enabled);
            if (a.mode == Timing && (command->Type() & cmd::COMMAND_TOGGLE)) {
                auto label = to_wx(command->IsActive(c) ? "已联动" : a.label);
                if (btn->GetLabel() != label) { btn->SetLabel(label); changed = true; }
            }
        }
        if (changed || lastWidth != GetClientSize().x) Arrange();
    }
    void Visibility() {
        bool show = OPT_GET(option)->GetBool();
        Show(show);
        if (show) { UpdateButtons(); timer.Start(160); }
        else timer.Stop();
        if (GetParent()->GetSizer()) GetParent()->Layout();
    }
public:
    ActionBar(wxWindow *parent, agi::Context *c)
    : wxPanel(parent), c(c), setting(OPT_SUB(option, &ActionBar::Visibility, this)),
      keys(hotkey::inst->AddHotkeyChangeListener(&ActionBar::Hints, this)) {
        SetName("mochi-actions");
        parent->Bind(wxEVT_CHILD_FOCUS, &ActionBar::OnChildFocus, this);
        auto *row = new wxBoxSizer(wxHORIZONTAL);
        for (auto& a : actions) {
            if (a.mode == Normal && !mode) {
                row->AddStretchSpacer();
                mode = new wxStaticText(this,wxID_ANY,"");
                mode->SetFont(mode->GetFont().Bold());
                row->Add(mode,0,wxALIGN_CENTER_VERTICAL|wxLEFT|wxRIGHT,8);
            }
            auto *b = new wxButton(this,wxID_ANY,to_wx(a.label),wxDefaultPosition,wxDefaultSize,wxBU_EXACTFIT);
            b->SetName(a.id);
            b->Bind(wxEVT_BUTTON,[this,id=a.id](wxCommandEvent&) { cmd::call(id,this->c); });
            row->Add(b,0,wxALIGN_CENTER_VERTICAL|wxRIGHT,3);
            buttons.push_back(b);
        }
        more = new wxButton(this,wxID_ANY,to_wx("更多…"),wxDefaultPosition,wxDefaultSize,wxBU_EXACTFIT);
        more->Bind(wxEVT_BUTTON,[this](wxCommandEvent&){ More(); });
        row->Add(more,0,wxALIGN_CENTER_VERTICAL|wxRIGHT,3);
        auto *outer = new wxBoxSizer(wxVERTICAL);
        outer->Add(row,1,wxEXPAND|wxLEFT|wxRIGHT|wxTOP,4);
        SetSizer(outer);
        SetMinSize(wxSize(1,buttons.front()->GetBestSize().y+4));
        Bind(wxEVT_TIMER,[this](wxTimerEvent&) {
            if (IsShownOnScreen() && IsEnabled() && !wxWindow::GetCapture()) UpdateButtons();
        });
        Hints();
        Visibility();
    }
};
}
void RegisterStudioTools() {
    cmd::reg(std::make_unique<Toggle>());
    cmd::reg(std::make_unique<Joint>("studio/joint/split","拆句后找气口","edit/line/split/smart"));
    cmd::reg(std::make_unique<Joint>("studio/joint/prev","上挪后找气口","edit/line/word/prev",true));
    cmd::reg(std::make_unique<Joint>("studio/joint/next","下挪后找气口","edit/line/word/next"));
}
wxWindow *CreateStudioTools(wxWindow *parent, agi::Context *c) {
    return new ActionBar(parent, c);
}
