// Whole-script quality checks. Findings live only in this editor session.
// Reviewing or ignoring a finding never changes a subtitle or a manual mark.
#include "studio_qc.h"
#include "studio_review.h"
#include "command.h"
#include "../ass_dialogue.h"
#include "../ass_file.h"
#include "../ass_override.h"
#include "../ass_style.h"
#include "../async_video_provider.h"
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
#include "../timing_qc.h"
#include "../utils.h"
#include "../video_controller.h"

#include <libaegisub/character_count.h>
#include <libaegisub/fs.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/checklst.h>
#include <wx/choice.h>
#include <wx/dialog.h>
#include <wx/listctrl.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/stc/stc.h>
#include <wx/textctrl.h>

namespace {
namespace qc = studio::qc;
using std::to_string;
using Item = StudioReview::Item;
using Items = StudioReview::Items;
using Key = std::pair<int,int>;
wxString U(std::string const& text) { return wxString::FromUTF8(text.c_str()); }

// A rule may produce at most one finding per target line. It is therefore a
// stable review serial across sorting, editing, and undo (which recreates rows).
enum Rule {
    All, Invalid, Invisible, Duration, Outside, Gap, Overlap, Cut, Speed, Length,
    Empty, Repeat, Spaces, Punctuation, Brackets, Placeholder, Style, Margin, Tags, RuleCount
};
constexpr const char *labels[] = {
    "全部疑点", "时长非正", "显示零帧", "过短或过长", "视频越界", "闪帧或短缝", "字幕重叠",
    "疑似跨镜", "字速过快", "单行过长", "空白字幕", "相邻重复", "多余空格", "重复标点",
    "括号或引号", "译注占位", "样式异常", "边距异常", "标签异常"
};
static_assert(std::size(labels) == RuleCount);

struct Scope {
    // All is a live scope, not the set of names present at the last scan.
    bool all_styles = true;
    std::set<std::string> styles;
    bool skip_effects = true;
    bool merge_styles = false;
    int rule = All;
};
struct Finding {
    Item item;
    int frame;
    std::string detail, version;
    bool ignored;
    Key key() const { return {item.id, item.serial}; }
};
struct Session {
    std::map<Key,std::string> ignored;
    Scope scope;
    agi::signal::Connection opened, times, keys;
    explicit Session(agi::Context *c)
    : opened(c->subsController->AddFileOpenListener([this] { ignored.clear(); scope = {}; })),
      times(c->project->AddTimecodesListener([this] {
          std::erase_if(ignored, [](auto const& e) { return e.first.second <= Cut; });
      })),
      keys(c->project->AddKeyframesListener([this] {
          std::erase_if(ignored, [](auto const& e) { return e.first.second == Cut; });
      })) {}
};

std::shared_ptr<Session> session_for(agi::Context *c) {
    static std::map<FrameMain*,std::shared_ptr<Session>> sessions;
    auto& p = sessions[c->frame];
    if (!p) {
        p = std::make_shared<Session>(c);
        c->frame->Bind(wxEVT_DESTROY, [frame=c->frame](wxWindowDestroyEvent& e) {
            if (e.GetWindow() == frame) sessions.erase(frame);
            e.Skip();
        });
    }
    return p;
}

bool any_of(std::string const& s, std::initializer_list<const char*> parts) {
    for (auto p : parts) if (s.find(p) != std::string::npos) return true;
    return false;
}

bool unbalanced(wxString const& text) {
    constexpr std::u32string_view opens = U"（([【「『《〈“{";
    constexpr std::u32string_view closes = U"）)]】」』》〉”}";
    std::vector<size_t> pending;
    bool quoted = false;
    for (wxUniChar u : text) {
        char32_t ch = u.GetValue();
        if (ch == '"') quoted = !quoted;
        auto i = opens.find(ch);
        if (i != opens.npos) pending.push_back(i);
        else if ((i = closes.find(ch)) != closes.npos) {
            if (pending.empty() || pending.back() != i) return true;
            pending.pop_back();
        }
    }
    return !pending.empty() || quoted;
}

// Cache the costly Unicode segmentation and ASS parsing across keystrokes
// while a filtered review is running. Never keep a document row pointer.
struct TextFacts {
    std::string raw, visible;
    bool effect = false, malformed = false, brackets = false, spaces = false;
    bool punctuation = false, placeholder = false;
    size_t count = 0, longest = 0;
    int mask = -1;

    void read(AssDialogue const& line, int ignore) {
        if (mask == ignore && raw == line.Text.get()) return;
        *this = {};
        raw = line.Text.get();
        mask = ignore;
        std::string plain, notes;
        try {
            if (raw.find_first_of("{}") == std::string::npos) plain = raw;
            else for (auto& block : line.ParseTags()) {
                if (block->GetType() == AssBlockType::DRAWING) effect = true;
                else if (block->GetType() == AssBlockType::PLAIN) plain += block->GetText();
                else if (block->GetType() == AssBlockType::COMMENT) notes += " " + block->GetText();
                else if (auto *ovr = dynamic_cast<AssDialogueBlockOverride*>(block.get())) {
                    for (auto const& tag : ovr->Tags) {
                        auto const& name = tag.Name;
                        if (!tag.IsValid()) malformed = true;
                        // The ASS parser accepts an arbitrary string as the
                        // parameter of a known numeric override (e.g. blurX).
                        for (auto const& param : tag.Params) {
                            if (param.omitted || param.GetType()!=VariableDataType::FLOAT) continue;
                            auto value=U(param.Get<std::string>());
                            value.Trim().Trim(false);
                            double n;
                            if (!value.empty() && (!value.ToCDouble(&n) || !std::isfinite(n))) malformed=true;
                        }
                        if (name == "\\pos" || name == "\\move" || name == "\\clip" ||
                            name == "\\iclip" || name == "\\org" || name == "\\t" ||
                            name == "\\k" || name == "\\K" || name == "\\kf" ||
                            name == "\\ko" || name == "\\kt") effect = true;
                    }
                }
            }
            count = agi::CharacterCount(plain,ignore);
            longest = agi::MaxLineLength(plain,ignore);
        }
        catch (...) {
            malformed = true;
            plain = raw;
        }
        bool block = false;
        int depth = 0;
        for (char ch : raw) {
            if (ch == '{') { if (block) malformed = true; block = true; }
            if (ch == '}') { if (!block || depth) malformed = true; block = false; depth = 0; }
            if (block && ch == '(') ++depth;
            if (block && ch == ')' && --depth < 0) malformed = true;
        }
        malformed |= block;
        auto text = U(plain);
        text.Replace("\\N","\n");
        text.Replace("\\n","\n");
        text.Replace("\\h"," ");
        brackets = unbalanced(text);
        text.Replace(U("　")," ");
        spaces = text.StartsWith(" ") || text.EndsWith(" ") || text.Contains("  ") ||
                 text.Contains("\t") || text.Contains(" \n") || text.Contains("\n ");
        text.Trim().Trim(false);
        visible = text.ToStdString(wxConvUTF8);
        punctuation = any_of(visible,{"，，","。。","！！","？？","、、","；；","：：",",,","!!","??",";;"});
        auto upper = U(visible + notes).Upper().ToStdString(wxConvUTF8);
        placeholder = any_of(upper,{"TODO","FIXME","TBD","待译","待翻","待校","待确认","听不清",
                                    "未翻译","译注","???","？？？"}) || visible == "XXX";
    }
};

struct Scanner {
    agi::Context *c;
    std::shared_ptr<Session> state;
    Scope scope;
    std::unordered_map<int,TextFacts> cache;
    std::vector<Finding> results;
    size_t checked = 0;

    Scanner(agi::Context *c, std::shared_ptr<Session> state)
    : c(c), state(std::move(state)), scope(this->state->scope) {}

    void scan() {
        checked = 0;
        results.clear();
        auto const& fps = c->project->Timecodes();
        auto const& keys = c->project->Keyframes();
        auto *video = c->project->VideoProvider();
        int frames = video ? video->GetFrameCount() : 0;
        bool timed = fps.IsLoaded();
        int end_ms = frames && timed ? fps.TimeAtFrame(frames) : 0;
        bool srt = agi::fs::HasExtension(c->subsController->Filename(),"srt");
        auto value = [srt](agi::Time t) { return srt ? t.GetMilliseconds() : int(t); };
        int mask = 0;
        if (OPT_GET("Subtitle/Character Counter/Ignore Whitespace")->GetBool()) mask |= agi::IGNORE_WHITESPACE;
        if (OPT_GET("Subtitle/Character Counter/Ignore Punctuation")->GetBool()) mask |= agi::IGNORE_PUNCTUATION;
        int warn = OPT_GET("Subtitle/Character Counter/CPS Warning Threshold")->GetInt();
        int error = OPT_GET("Subtitle/Character Counter/CPS Error Threshold")->GetInt();
        int limit = OPT_GET("Subtitle/Character Limit")->GetInt();
        int w, h;
        c->ass->GetResolution(w,h);
        using Group = std::pair<std::string,int>;
        std::map<Group,std::vector<qc::Row>> groups;
        std::unordered_map<int,AssDialogue const*> by_id;
        std::map<std::string,AssStyle*> styles;
        auto add = [&](qc::Row row, Rule rule, std::string detail, int at=-1, int frame=-1,
                       int peer=0, int peer_end=0) {
            if (scope.rule && scope.rule != rule) return;
            auto const& d = *by_id.at(row.id);
            Item item;
            item.id = d.Id;
            item.serial = rule;
            item.row = d.Row + 1;
            item.time = at < 0 ? row.start : at;
            item.label = std::string(labels[rule]) + " · " + detail;
            item.after = StudioReview::Line{d.Id,row.start,row.end,d.Layer,d.Text.get(),d.Style.get(),
                                            d.Actor.get(),d.Effect.get(),d.Margin};
            std::string version;
            if (rule == Gap || rule == Overlap) {
                // The other end of each caption may change independently.
                version = to_string(peer) + "/" + to_string(peer_end) + "/" + to_string(row.start) +
                          "/" + to_string(row.layer) + "/" + to_string(frame) + "/" + d.Style.get();
            }
            else {
                version = to_string(row.start) + "/" + to_string(row.end) + "/" + to_string(peer)
                          + "/" + d.GetEntryData() + "\n" + detail;
            }
            auto found = state->ignored.find({item.id,rule});
            bool ignored = found != state->ignored.end() && found->second == version;
            results.push_back({std::move(item),frame,std::move(detail),std::move(version),ignored});
        };
        for (auto const& d : c->ass->Events) {
            if (d.Comment || (!scope.all_styles && !scope.styles.contains(d.Style.get()))) continue;
            auto& text = cache[d.Id];
            text.read(d,mask);
            if (scope.skip_effects && (text.effect || !d.Effect.get().empty())) continue;
            ++checked;
            by_id.emplace(d.Id,&d);
            qc::Row row{d.Id,d.Row,value(d.Start),value(d.End),d.Layer};
            int duration = row.end - row.start;
            if (duration <= 0) add(row,Invalid,"结束时间没有晚于开始时间");
            else {
                auto span = timed ? qc::display(row.start,row.end,fps,frames) : qc::Span{};
                if (end_ms > 0 && row.end > end_ms)
                    add(row,Outside,row.start >= end_ms ? "起点超出视频" : "句尾超出视频 " + to_string(row.end-end_ms) + " ms",
                        std::min(row.start,end_ms-1));
                if (timed && !span.count()) add(row,Invisible,"时长为正，但没有可见帧");
                if (duration < 500 || duration > 8000)
                    add(row,Duration,to_string(duration)+" ms，建议复核小于 0.5 秒或超过 8 秒的对白");
                if (!timed || span.count()) {
                    groups[{scope.merge_styles ? "" : d.Style.get(),d.Layer}].push_back(row);
                    if (timed && !keys.empty()) {
                        // Keyframes are only a proxy for a shot boundary.
                        auto k = std::upper_bound(keys.begin(),keys.end(),span.first);
                        if (k != keys.end() && *k <= span.last && *k-span.first > 2)
                            k = std::lower_bound(k,keys.end(),span.last-1);
                        if (k != keys.end() && *k <= span.last && *k > span.first &&
                            std::min(*k-span.first,span.last-*k+1) <= 2)
                            add(row,Cut,"跨过关键帧 "+to_string(*k)+" 仅一两帧，请看画面确认",fps.TimeAtFrame(*k),*k);
                    }
                }
                auto cps = static_cast<int64_t>(text.count)*1000/duration;
                if (cps > warn)
                    add(row,Speed,to_string(cps)+" 字/秒，"+(cps > std::max(warn,error) ?
                        "超过错误阈值 "+to_string(std::max(warn,error)) : "超过提醒阈值 "+to_string(warn)));
            }
            if (limit > 0 && text.longest > size_t(limit))
                add(row,Length,"最长一行 "+to_string(text.longest)+" 字，上限 "+to_string(limit));
            if (text.visible.empty() && !text.effect) add(row,Empty,"去除标签和空白后没有正文");
            if (text.spaces) add(row,Spaces,"检查首尾空格、连续空格或制表符");
            if (text.punctuation) add(row,Punctuation,"相同标点连续出现，请确认是否为语气需要");
            if (text.brackets) add(row,Brackets,"括号或引号未成对，请留意跨句引用");
            if (text.placeholder) add(row,Placeholder,"可能有未处理的译注或占位文字");
            if (text.malformed) add(row,Tags,"检查标签名、数值参数、大括号和标签内的圆括号");
            if (!srt) {
                auto [i,fresh] = styles.try_emplace(d.Style.get(),nullptr);
                if (fresh) i->second = c->ass->GetStyle(d.Style.get());
                auto *style = i->second;
                if (!style) add(row,Style,"找不到样式「"+d.Style.get()+"」");
                else if (style->font.empty() || !(style->fontsize > 0 && style->scalex > 0 && style->scaley > 0)
                         || style->alignment < 1 || style->alignment > 9)
                    add(row,Style,"检查字体、字号、缩放和对齐方式");
                auto m = d.Margin;
                if (style) for (int j=0;j<3;++j) if (!m[j]) m[j]=style->Margin[j];
                if (m[0]<0 || m[1]<0 || m[2]<0 || (w>0 && int64_t(m[0])+m[1]>=w) || (h>0 && m[2]>=h))
                    add(row,Margin,"有效边距超出脚本画面，请检查行和样式边距");
            }
        }

        for (auto& [group,rows] : groups) {
            std::sort(rows.begin(),rows.end(),qc::earlier);
            qc::Row prev, frontier;
            qc::Span covered{};
            for (auto row : rows) {
                auto span = timed ? qc::display(row.start,row.end,fps,frames) : qc::Span{};
                if (frontier.index >= 0) {
                    int gap = row.start - frontier.end;
                    int overlap = std::min(row.end,frontier.end) - row.start;
                    int shared = std::min(covered.last,span.last) - span.first + 1;
                    auto pair = "第 "+to_string(frontier.index+1)+" 行与本行";
                    if (timed ? span.first-covered.last == 2 : gap > 0 && gap <= 100) {
                        int frame = timed ? span.first-1 : -1;
                        add(row,Gap,pair+(timed ? "空 1 帧" : "间隔 "+to_string(gap)+" ms"),
                            timed ? fps.TimeAtFrame(frame) : frontier.end+gap/2,frame,frontier.id,frontier.end);
                    }
                    else if (timed ? shared > 0 : overlap > 0) {
                        add(row,Overlap,pair+"重叠 "+(timed ? to_string(shared)+" 帧" : to_string(overlap)+" ms"),
                            timed ? fps.TimeAtFrame(span.first) : row.start,timed ? span.first : -1,frontier.id,frontier.end);
                    }
                }
                if (prev.index >= 0 && row.start-prev.end <= 1000 && !cache.at(row.id).visible.empty() &&
                    cache.at(row.id).visible == cache.at(prev.id).visible)
                    add(row,Repeat,"与第 "+to_string(prev.index+1)+" 行的可见文字相同",row.start,-1,prev.id);
                prev=row;
                if (frontier.index < 0 || row.end > frontier.end) { frontier=row; covered=span; }
            }
        }
        std::sort(results.begin(),results.end(),[](auto const& a, auto const& b) {
            return std::tie(a.item.time,a.item.row,a.item.serial) < std::tie(b.item.time,b.item.row,b.item.serial);
        });
    }
    Items pending() {
        scan();
        Items items;
        for (auto const& f : results) if (!f.ignored) items.push_back(f.item);
        return items;
    }
    void approve(Item const& item) {
        for (auto const& f : results) if (f.key()==Key{item.id,item.serial}) {
            state->ignored[f.key()]=f.version;
            return;
        }
    }
};

bool ready(agi::Context *c) {
    auto *editor = c->textSelectionController->GetControl();
    if (editor && osx::ime::is_preedit(editor)) {
        c->frame->StatusTimeout(U("请先完成选词或取消正在输入的文字"),3000);
        return false;
    }
    if (studio::audio::HasPending(c->audioController->GetTimingController()) ||
        (!OPT_GET("Audio/Auto/Commit")->GetBool() && c->karaoke && c->karaoke->IsEnabled())) {
        c->frame->StatusTimeout(U("请先提交或复原手动打轴修改，并退出手动卡拉 OK 模式"),4000);
        return false;
    }
    return true;
}

void show_checks(agi::Context *c) {
    if (!ready(c) || !c->studioReview) return;
    auto stop = [c] {
        c->videoController->Stop();
        c->audioController->Stop();
    };
    stop();
    auto state = session_for(c);
    auto scan = std::make_shared<Scanner>(c,state);
    wxDialog d(c->parent,wxID_ANY,U("全片智能质检"),wxDefaultPosition,wxDefaultSize,
               wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto *outer = new wxBoxSizer(wxVERTICAL);
    auto *header = new wxBoxSizer(wxHORIZONTAL);
    auto *filter = new wxChoice(&d,wxID_ANY);
    for (auto s : labels) filter->Append(U(s));
    filter->SetSelection(scan->scope.rule);
    auto *ignored = new wxCheckBox(&d,wxID_ANY,U("只看已忽略"));
    auto *counts = new wxStaticText(&d,wxID_ANY,"",wxDefaultPosition,wxDefaultSize,
                                    wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
    auto *refresh = new wxButton(&d,wxID_ANY,U("重新扫描"));
    header->Add(filter,0,wxALIGN_CENTER_VERTICAL | wxRIGHT,12);
    header->Add(ignored,0,wxALIGN_CENTER_VERTICAL | wxRIGHT,12);
    header->Add(counts,1,wxALIGN_CENTER_VERTICAL | wxRIGHT,6);
    header->Add(refresh);
    outer->Add(header,0,wxEXPAND | wxALL,12);

    auto *body = new wxBoxSizer(wxHORIZONTAL);
    auto *sidebar = new wxBoxSizer(wxVERTICAL);
    sidebar->Add(new wxStaticText(&d,wxID_ANY,U("检查哪些样式")),0,wxBOTTOM,6);
    auto *styles = new wxCheckListBox(&d,wxID_ANY,wxDefaultPosition,d.FromDIP(wxSize(160,166)));
    std::set<std::string> used;
    for (auto const& line : c->ass->Events) if (!line.Comment) used.insert(line.Style.get());
    std::vector<std::string> names(used.begin(),used.end());
    for (auto const& name : names) {
        int i = styles->Append(U(name.empty() ? "（空样式）" : name));
        if (scan->scope.all_styles || scan->scope.styles.contains(name)) styles->Check(i);
    }
    sidebar->Add(styles,1,wxEXPAND);
    auto *scope_row = new wxBoxSizer(wxHORIZONTAL);
    auto *all = new wxButton(&d,wxID_ANY,U("全选"),wxDefaultPosition,wxDefaultSize,wxBU_EXACTFIT);
    auto *one = new wxButton(&d,wxID_ANY,U("仅当前"),wxDefaultPosition,wxDefaultSize,wxBU_EXACTFIT);
    scope_row->Add(all,1,wxRIGHT,4);
    scope_row->Add(one,1);
    sidebar->Add(scope_row,0,wxEXPAND | wxTOP,6);
    auto *merge = new wxCheckBox(&d,wxID_ANY,U("合并同层样式"));
    auto *effects = new wxCheckBox(&d,wxID_ANY,U("跳过特效"));
    merge->SetValue(scan->scope.merge_styles);
    effects->SetValue(scan->scope.skip_effects);
    merge->SetToolTip(U("不同角色使用不同样式时可勾选。双语并排时建议按样式分别检查。"));
    effects->SetToolTip(U("跳过效果栏非空、定位、移动、变换、裁剪、绘图和卡拉 OK。注释始终跳过。"));
    sidebar->Add(merge,0,wxTOP,9);
    sidebar->Add(effects,0,wxTOP,6);
    body->Add(sidebar,0,wxEXPAND | wxRIGHT,12);

    auto *list = new wxListCtrl(&d,wxID_ANY,wxDefaultPosition,d.FromDIP(wxSize(608,286)),
                                wxLC_REPORT | wxLC_SINGLE_SEL);
    list->AppendColumn(U("行"),wxLIST_FORMAT_LEFT,d.FromDIP(50));
    list->AppendColumn(U("时间"),wxLIST_FORMAT_LEFT,d.FromDIP(108));
    list->AppendColumn(U("疑点"),wxLIST_FORMAT_LEFT,d.FromDIP(112));
    list->AppendColumn(U("样式"),wxLIST_FORMAT_LEFT,d.FromDIP(102));
    list->AppendColumn(U("正文"),wxLIST_FORMAT_LEFT,d.FromDIP(210));
    body->Add(list,1,wxEXPAND);
    outer->Add(body,1,wxEXPAND | wxLEFT | wxRIGHT,12);
    auto *info = new wxTextCtrl(&d,wxID_ANY,"",wxDefaultPosition,d.FromDIP(wxSize(650,76)),
                                wxTE_MULTILINE | wxTE_READONLY);
    outer->Add(info,0,wxEXPAND | wxALL,12);
    auto *hint = new wxStaticText(&d,wxID_ANY,"",wxDefaultPosition,wxDefaultSize,
                                  wxST_NO_AUTORESIZE | wxST_ELLIPSIZE_END);
    outer->Add(hint,0,wxEXPAND | wxLEFT | wxRIGHT,14);
    auto *footer = new wxBoxSizer(wxHORIZONTAL);
    auto button = [&](int id, const char *title) {
        auto *b = new wxButton(&d,id,U(title));
        footer->Add(b,0,wxRIGHT,6);
        return b;
    };
    auto *play = button(wxID_ANY,"试听");
    auto *ignore = button(wxID_ANY,"忽略此项");
    auto *flow = button(wxID_FORWARD,"连续返校");
    footer->AddStretchSpacer();
    button(wxID_CANCEL,"关闭");
    auto *jump = button(wxID_OK,"定位");
    jump->SetDefault();
    outer->Add(footer,0,wxEXPAND | wxALL,12);
    d.SetSizerAndFit(outer);
    d.CentreOnParent();

    bool stale = false, rebuilding = false;
    std::vector<size_t> shown;
    auto selected = [&]() {
        return list->GetNextItem(-1,wxLIST_NEXT_ALL,wxLIST_STATE_SELECTED);
    };
    auto valid = [&](long i) { return !stale && i >= 0 && size_t(i) < shown.size(); };
    auto stamp = [](int ms) { return agi::Time(ms).GetAssFormatted(ms%10 != 0); };
    auto update = [&] {
        if (rebuilding) return;
        long n=selected();
        bool ok=valid(n);
        ignore->SetLabel(U(ignored->IsChecked() ? "恢复此项" : "忽略此项"));
        ignore->Enable(ok);
        play->Enable(ok && (c->project->VideoProvider() || c->project->AudioProvider()));
        flow->Enable(ok && !ignored->IsChecked());
        jump->Enable(ok);
        if (!ok) {
            info->ChangeValue(U(stale ? "项目已变化，请重新扫描。" : !scan->checked ?
                "本次没有可检查的对白。请检查左边的样式和特效选项。" : ignored->IsChecked() ?
                "当前筛选下没有已忽略项。" : "当前筛选下没有待查项。可切换到「全部疑点」查看其他问题。"));
            return;
        }
        auto const& f=scan->results[shown[n]];
        auto const& row=*f.item.after;
        info->ChangeValue(U(f.item.label + "\n" + stamp(row.start) + " – " + stamp(row.end) +
                            "    " + row.style + "    层 " + to_string(row.layer) + "    " + row.text));
    };
    auto populate = [&](long prefer) {
        rebuilding = true;
        list->Freeze();
        list->DeleteAllItems();
        shown.clear();
        size_t ignored_count = 0;
        for (size_t i=0;i<scan->results.size();++i) {
            auto const& f=scan->results[i];
            ignored_count += f.ignored;
            if (ignored->IsChecked() != f.ignored) continue;
            auto const& item=f.item;
            long index = list->InsertItem(shown.size(),U(to_string(item.row)));
            list->SetItem(index,1,U(stamp(item.time)));
            list->SetItem(index,2,U(labels[item.serial]));
            list->SetItem(index,3,U(item.after->style));
            auto body_text=U(scan->cache.at(item.id).visible);
            body_text.Replace("\n"," / ");
            list->SetItem(index,4,body_text);
            shown.push_back(i);
        }
        if (!shown.empty()) {
            long i=std::clamp(prefer,0L,long(shown.size()-1));
            list->SetItemState(i,wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                                wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
            list->EnsureVisible(i);
        }
        list->Thaw();
        rebuilding=false;
        counts->SetLabelText(U("检查 "+to_string(scan->checked)+" 行    待查 "+
            to_string(scan->results.size()-ignored_count)+" 项    已忽略 "+to_string(ignored_count)+" 项"));
        hint->SetLabelText(U(std::string(c->project->Timecodes().IsLoaded() ?
            "按时间码检查。关键帧仅供判断切镜。" : "无时间码，提示 100 ms 内的间隔和所有重叠。") +
            "  质检不改字幕。忽略和核对仅在本次打开期间生效。"));
        update();
        d.Layout();
    };
    auto rescan = [&] {
        stop();
        auto& scope=scan->scope;
        scope.styles.clear();
        for (unsigned i=0;i<names.size();++i) if (styles->IsChecked(i)) scope.styles.insert(names[i]);
        scope.rule=filter->GetSelection();
        scope.skip_effects=effects->IsChecked();
        scope.merge_styles=merge->IsChecked();
        state->scope=scope;
        scan->scan();
        stale=false;
        populate(0);
    };
    auto invalidate = [&] { stale=true; update(); };
    agi::signal::Connection changed(c->ass->AddCommitListener([&]{invalidate();}));
    agi::signal::Connection tc(c->project->AddTimecodesListener([&]{invalidate();}));
    agi::signal::Connection kf(c->project->AddKeyframesListener([&]{invalidate();}));
    agi::signal::Connection vp(c->project->AddVideoProviderListener([&]{invalidate();}));
    agi::signal::Connection ap(c->project->AddAudioProviderListener([&]{invalidate();}));
    list->Bind(wxEVT_LIST_ITEM_SELECTED,[&](wxListEvent&){ update(); });
    list->Bind(wxEVT_LIST_ITEM_DESELECTED,[&](wxListEvent&){ update(); });
    list->Bind(wxEVT_LIST_ITEM_ACTIVATED,[&](wxListEvent&){ if (valid(selected())) d.EndModal(wxID_OK); });
    filter->Bind(wxEVT_CHOICE,[&](wxCommandEvent&){ rescan(); });
    styles->Bind(wxEVT_CHECKLISTBOX,[&](wxCommandEvent&){
        scan->scope.all_styles=true;
        for (unsigned i=0;i<names.size();++i) if (!styles->IsChecked(i)) {
            scan->scope.all_styles=false;
            break;
        }
        rescan();
    });
    effects->Bind(wxEVT_CHECKBOX,[&](wxCommandEvent&){ rescan(); });
    merge->Bind(wxEVT_CHECKBOX,[&](wxCommandEvent&){ rescan(); });
    ignored->Bind(wxEVT_CHECKBOX,[&](wxCommandEvent&){ rescan(); });
    all->Bind(wxEVT_BUTTON,[&](wxCommandEvent&){
        scan->scope.all_styles=true;
        for (unsigned i=0;i<names.size();++i) styles->Check(i);
        rescan();
    });
    one->Bind(wxEVT_BUTTON,[&](wxCommandEvent&){
        auto *line=c->selectionController->GetActiveLine();
        if (!line) return;
        scan->scope.all_styles=false;
        for (unsigned i=0;i<names.size();++i) styles->Check(i,names[i]==line->Style.get());
        rescan();
    });
    refresh->Bind(wxEVT_BUTTON,[&](wxCommandEvent&){ rescan(); });
    ignore->Bind(wxEVT_BUTTON,[&](wxCommandEvent&){
        long n=selected();
        if (!valid(n)) return;
        auto& f=scan->results[shown[n]];
        if (f.ignored) state->ignored.erase(f.key());
        else state->ignored[f.key()]=f.version;
        f.ignored=!f.ignored;
        populate(n);
        list->SetFocus();
    });
    play->Bind(wxEVT_BUTTON,[&](wxCommandEvent&){
        long n=selected();
        if (!valid(n) || !ready(c)) return;
        auto const& item=scan->results[shown[n]].item;
        int a=item.after->start, b=item.after->end;
        if (b<=a || b-a>8000 || item.time<a || item.serial==Overlap || item.serial==Cut) {
            a=std::max(0,item.time-750);
            b=item.time+750;
        }
        c->videoController->PlayReview({{std::max(0,a-350),b+350}});
    });
    flow->Bind(wxEVT_BUTTON,[&](wxCommandEvent&){
        if (flow->IsEnabled() && valid(selected())) d.EndModal(wxID_FORWARD);
    });
    rescan();
    list->SetFocus();
    int action=d.ShowModal();
    stop();
    long chosen=selected();
    if (!valid(chosen) || !ready(c)) return;
    if (action == wxID_FORWARD && !ignored->IsChecked()) {
        c->studioReview->StartChecks([scan] { return scan->pending(); },
                                     [scan](Item const& item) { scan->approve(item); },size_t(chosen));
    }
    else if (action == wxID_OK) {
        auto const& f=scan->results[shown[chosen]];
        if (c->studioReview->InFlow()) c->studioReview->ToggleFlow();
        for (auto& line:c->ass->Events) if (line.Id==f.item.id && !line.Comment) {
            c->selectionController->SetSelectionAndActive({&line},&line);
            if (c->project->VideoProvider()) {
                if (f.frame>=0) c->videoController->JumpToFrame(f.frame);
                else c->videoController->JumpToTime(f.item.time);
            }
            break;
        }
    }
}

struct WholeScriptQC final : cmd::Command {
    CMD_NAME("studio/qc/list")
    wxString StrMenu(agi::Context const*) const override { return U("全片智能质检…"); }
    wxString StrDisplay(agi::Context const* c) const override { return StrMenu(c); }
    wxString StrHelp() const override { return U("检查所选对白样式的时间、字速、文字、标签和样式，按筛选结果连续返校"); }
    void operator()(agi::Context *c) override { show_checks(c); }
};
}

void RegisterStudioQC() {
    cmd::reg(std::make_unique<WholeScriptQC>());
}
