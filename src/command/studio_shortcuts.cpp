// Native, read-only shortcut reference for Aegisub Mochi.
#include "studio_shortcuts.h"
#include "command.h"
#include "../dialog_manager.h"
#include "../frame_main.h"
#include "../include/aegisub/context.h"
#include "../include/aegisub/hotkey.h"
#include "../text_selection_controller.h"
#include "../utils.h"

#include <libaegisub/hotkey.h>
#include <algorithm>
#include <random>
#include <vector>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/listctrl.h>
#include <wx/panel.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/srchctrl.h>
#include <wx/stattext.h>
#include <wx/stc/stc.h>
#include <wx/weakref.h>
#include <wx/wupdlock.h>

namespace {
constexpr auto command_id = "studio/shortcuts";
wxString U(const char *text) { return wxString::FromUTF8(text); }

enum Group { All, Navigate, Timing, Edit, Mark, Review, Check, Audio, General, Display };
constexpr const char *groups[] = {
	"全部分类", "换句试听", "双句打轴", "拆句挪词", "播放标记",
	"返校回放", "质检与对照", "音频区", "常用操作", "频谱显示"
};

struct Entry {
	Group group;
	const char *command;
	const char *title;
	const char *hint;
	const char *context = "Default";
};

// Keep explanations independent of the user's current bindings. These rows
// are for reference only. Selecting a row never invokes an editor command.
constexpr Entry entries[] = {
	{Timing, "studio/audio/tap", "边播边打", "选择一组同样式对白。P 播放或暂停，空格记起点或接缝，回车收尾，删除键撤回上一个点。预览后再应用。"},
	{Timing, "studio/audio/breath", "智能气口吸附", "在句首、句尾或接缝附近找声音变化，对比试听后再应用。没有可信的停顿可以取消。"},
	{Edit, "studio/joint/split", "拆句后找气口", "先按可见字数拆句，再试听接缝候选。取消调轴会保留拆句，撤销时调轴和拆句各一步。"},
	{Edit, "studio/joint/prev", "上挪并调轴", "选中句首，先挪到上句，再查找两句间的气口。没找到也会保留挪词。"},
	{Edit, "studio/joint/next", "下挪并调轴", "选中句尾，先挪到下句，再查找两句间的气口。没找到也会保留挪词。"},
	{Review, "studio/review/confirm/text", "只核对文字", "只通过改字，时间和属性仍可留给下一轮。"},
	{Review, "studio/review/confirm/time", "只核对时间", "确认起点与终点，保留未核对的文字和属性。"},
	{Review, "studio/review/confirm/meta", "只核对属性", "核对样式、图层、边距、演员和效果。"},
	{Review, "studio/review/confirm/all", "整行核对", "一次确认这行的所有改动。手动标记另外确认。"},
	{Review, "studio/review/undo", "撤回上次核对", "按错核对时用它，把上一项放回待查。只改核对记录，撤销字幕编辑仍用 ⌘Z。"},
	{Check, "studio/qc/list", "全片智能质检", "按样式检查整稿的时间、阅读速度、文字和标签。可筛选、定位、忽略或连续返校。"},
	{Check, "studio/reference/open", "双稿对照", "只读载入另一份 ASS 或 SRT，检查漏句、错位和数字差异。可先校准偏移，再逐项取时间或补空行。"},
	{Display, "studio/actions/toggle", "快捷操作栏", "在字幕表上方显示或隐藏常用操作。选中文字、播放或返校时会切换右侧按钮。"},
	{Navigate, "grid/line/prev/style", "同样式上一句", "按表格顺序往上找，跳过其他样式与注释。到开头停下。"},
	{Navigate, "grid/line/next/style", "同样式下一句", "按表格顺序往下找。对白和屏字样式不同时，可跳过屏字。"},
	{Navigate, "grid/line/prev/style/play", "上一句并试听", "回到上一条同样式对白，立即重听整句。需要载入音频。"},
	{Navigate, "grid/line/next/style/play", "下一句并试听", "跳到下一条同样式对白并播放。适合逐句检查漏字和断句。"},
	{Navigate, "grid/line/next/play", "跨样式听下一句", "按表格顺序跳到下一条非注释字幕并试听。末尾不会新建行。"},
	{Timing, "audio/studio/hear/start", "跨句首试听", "听入点前后各 350 毫秒，检查第一个字是否被切掉。会停下视频。"},
	{Timing, "audio/studio/hear/end", "跨句尾试听", "听出点前后各 350 毫秒，检查尾音与下一句是否撞在一起。"},
	{Timing, "audio/studio/link", "双句联动拖动", "开启音频自动提交，单选后左拖句尾带动下一句。拖句首带动上一句。两句须同样式同层、无重叠、间隔不超过 100 毫秒。"},
	{Timing, "audio/studio/cut/earlier", "切点提前一帧", "单选前一句，启用自动提交并载入视频或时间码。前句早结束，后句早开始。无需先打开联动拖动。"},
	{Timing, "audio/studio/cut/later", "切点推后一帧", "尾音没说完就换字时，单选前一句，让两句的交界晚一帧。联动条件相同，需要视频或时间码。"},
	{Edit, "edit/line/split/smart", "按可见字数拆句", "在正文中间放光标，不选文字。按前后可见字数分配时长，保留可安全拆分的静态样式标签。"},
	{Edit, "edit/line/split/smart_video", "按当前视频帧拆句", "暂停在前一句最后一帧，再把光标放到文字分界处。光标决定怎么分字，画面决定怎么分时间。"},
	{Edit, "edit/line/word/next", "向下挪词 · 句尾到下句", "选中句尾，例如把「我听说今天」的「今天」送到下句开头。时间不变。两句需同样式、同层、同说话人，无重叠且相隔不超过两秒。"},
	{Edit, "edit/line/word/prev", "向上挪词 · 句首到上句", "选中句首，接在上一条同样式对白的末尾。挪词不改变时间。复杂标签、行内换行或整句挪空会被拦截。"},
	{Mark, "studio/mark/translation", "标记翻译待定", "译法、语气或措辞需要再确认。记下当前位置，视频继续播放。"},
	{Mark, "studio/mark/timing", "标记时间轴", "出字或收字时机不对时先留个标记，稍后集中改轴。标记本身不改时间。"},
	{Mark, "studio/mark/audio", "标记没听清", "先记下要重听的位置，不必暂停。即使当前画面没有字幕也可以标记。"},
	{Mark, "studio/mark/sign", "标记屏字", "画面里的招牌、字幕条或注释待补时使用。可在校对记录里筛选手动标记。"},
	{Review, "studio/review/list", "打开校对记录", "对照原稿、时间和边距，筛选标记或改动。进度保存在本机，换稿时旧进度会受保护，恢复原版本后可重新打开。"},
	{Review, "studio/review/flow", "开始或退出连续返校", "自动定位、回放待查项。再按一次退出，重开时延续上次筛选和位置。到「校对记录」切换范围。"},
	{Review, "studio/review/confirm", "确认并播下一处", "按当前筛选核对并播放下一项。只查文字、时间或属性时仅确认对应部分，手动标记独立。改稿后记得保存。"},
	{Review, "studio/review/replay", "重听当前疑点", "连续返校中重新播放当前项目，不改变核对状态。"},
	{Review, "studio/review/next", "下一处待校对", "依次定位并回放手动标记和改动。到达末尾会循环。"},
	{Review, "studio/review/play", "只回放改动", "连播尚未核对的修改，跳过纯手动标记。时间改动会兼顾原时段和新时段，重合片段会合并。"},
	{Check, "time/qc/list", "查看闪帧清单", "检查当前样式。选中单帧空白或重叠，可移动前句尾、后句首或取中点，修复并跳下一处。没有时间码时只检查。"},
	{Check, "time/qc/next", "下一处闪帧疑点", "跳到下一处时间疑点，有音频时可试听。确认是否刻意留白后再决定要不要改。"},
	{Audio, "audio/play/selection/before", "听选区之前", "在音频区试听入点前的 500 毫秒，检查是否漏掉开头。", "Audio"},
	{Audio, "audio/play/selection/begin", "听选区内开头", "从选区开始往后听，最长 500 毫秒。", "Audio"},
	{Audio, "audio/play/selection/end", "听选区内结尾", "只听选区内的最后 500 毫秒。", "Audio"},
	{Audio, "audio/play/selection/after", "听选区之后", "只听出点后的 500 毫秒。要同时听到前后两边，请搜「跨句尾」。", "Audio"},
	{Audio, "audio/play/line", "试听当前行", "焦点在音频区时，播放当前行完整时段。", "Audio"},
	{Audio, "audio/play/selection", "试听选区", "播放音频主选区。只选了一段时，听到的可能比整句短。", "Audio"},
	{Audio, "audio/stop", "停止播放", "停止音频及视频回放。", "Audio"},
	{Audio, "audio/scroll/left", "向左滚动", "往前查看频谱或波形，字幕时间不变。", "Audio"},
	{Audio, "audio/scroll/right", "向右滚动", "往后查看频谱或波形，字幕时间不变。", "Audio"},
	{General, "audio/play/line", "编辑框试听当前行", "光标在字幕文字编辑框中时，直接重听本句。", "Subtitle Edit Box"},
	{General, "grid/line/next/create", "编辑框进入下一行", "在编辑框中前进一行。已经在末行时会新建一行。", "Subtitle Edit Box"},
	{General, "time/snap/start_video", "起点对齐视频帧", "把所选行的开头对齐当前视频帧。多选会影响多行。"},
	{General, "time/snap/end_video", "终点对齐视频帧", "把所选行的结尾对齐当前视频帧。先确认选择范围。"},
	{General, "video/play", "播放或暂停视频", "从当前画面开始播放。可以一边观看一边标记问题。"},
	{General, "subtitle/save", "保存字幕", "音频自动提交后仍需保存文件。返校进度单独留在本机，不写进字幕。"},
	{General, "edit/undo", "撤销", "退回最近一次编辑。一次双句联动可以一起撤销。"},
	{Display, "app/options", "虚线与关键帧设置", "在「首选项 → 音频」中取消「秒刻度线」即可隐藏蓝色点虚线。\n紫红实线是关键帧。关闭「对话模式下显示关键帧」会影响关键帧吸附。"},
	{Display, "audio/studio/labels", "显示行号与对白", "校对 → 双句打轴与试听 → 在音频区显示对白。密集时自动错行或省略，悬停可看完整文字。"},
	{Display, "audio/studio/snap", "只吸附同样式", "校对 → 双句打轴与试听。过滤其他样式及注释的字幕边界，不改变秒刻度线的显示。"},
	{Display, "audio/studio/preview", "编辑后自动试听", "校对 → 双句打轴与试听。拖动、逐帧微调或挪词后，自动试听接缝两侧。"},
};

wxString displayKey(wxString key) {
#ifdef __WXMAC__
	key.Replace("Ctrl-", U("⌘"));
	key.Replace("Alt-", U("⌥"));
	key.Replace("Shift-", U("⇧"));
	key.Replace("KP_", U("小键盘 "));
	key.Replace("Enter", U("↩"));
	key.Replace("Up", U("↑"));
	key.Replace("Down", U("↓"));
	key.Replace("Left", U("←"));
	key.Replace("Right", U("→"));
	key.Replace("Space", U("空格"));
#endif
	return key;
}

struct Row {
	const Entry *entry;
	wxString keys, searchText;
	std::vector<wxString> aliases;
	bool matches(wxString const& query) const {
		if (query.empty()) return true;
		if (std::find(aliases.begin(), aliases.end(), query) != aliases.end()) return true;
		// A single letter should find its own key, not every Ctrl/Alt binding.
		if (query.size() == 1 && query[0] < 128) return false;
		return searchText.Contains(query);
	}
};

Row describe(Entry const& entry) {
	Row row{&entry, {}, {}, {}};
	row.searchText = U(entry.title) + " " + U(groups[entry.group]) + " " + U(entry.hint);
	auto const& bindings = hotkey::inst->GetHotkeyMap();
	auto [first, last] = bindings.equal_range(entry.command);
	for (auto it = first; it != last; ++it) {
		auto const& binding = it->second;
		if (binding.Context() != entry.context || binding.Str().empty()) continue;
		wxString raw = wxString::FromUTF8(binding.Str().data(), binding.Str().size());
		wxString label = displayKey(raw);
		if (!row.keys.empty()) row.keys += U("  ·  ");
		row.keys += label;
		row.aliases.push_back(raw.AfterLast('-').Lower());
		row.aliases.push_back(displayKey(raw.AfterLast('-')).Lower());
		row.searchText += " " + raw + " " + label;
	}
	if (row.keys.empty()) row.keys = U("未绑定");
	row.searchText.MakeLower();
	return row;
}

class ShortcutGuide final : public wxDialog {
	wxWeakRef<wxWindow> previous;
	wxSearchCtrl *search;
	wxChoice *category;
	wxStaticText *counter, *hint, *detail, *closeHint;
	wxListCtrl *list;
	wxButton *practice;
	wxPanel *lookup, *quiz;
	wxStaticText *question, *answer, *progress;
	wxButton *reveal, *again, *learned;
	std::vector<Row> rows;
	std::vector<size_t> matches, deck;
	long current = -1;
	agi::signal::Connection hotkeysChanged;

	void ShowDetails(long idx) {
		if (idx < 0 || size_t(idx) >= matches.size()) return;
		// In the macOS generic list, an inactive selection is drawn with
		// black text even in dark mode. Highlight the current search result
		// independently so it stays readable while typing in the search box.
		if (current != idx) {
			if (current >= 0) list->SetItemBackgroundColour(current, list->GetBackgroundColour());
			current = idx;
			list->SetItemBackgroundColour(idx, wxSystemSettings::GetAppearance().IsDark()
				? wxColour(34, 78, 82) : wxColour(211, 240, 236));
		}
		auto const& row = rows[matches[idx]];
		hint->SetLabelText(U(row.entry->title) + U("    ·    ") + row.keys);
		detail->SetLabelText(U(row.entry->hint));
		detail->Wrap(std::max(300, lookup->GetClientSize().x - 6));
		lookup->Layout();
	}

	void Select(long idx) {
		if (idx < 0 || size_t(idx) >= matches.size()) return;
		list->SetItemState(idx, wxLIST_STATE_FOCUSED, wxLIST_STATE_FOCUSED);
		list->EnsureVisible(idx);
		ShowDetails(idx);
	}

	void Filter() {
		auto text = search->GetValue().Trim().Trim(false).Lower();
		auto group = category->GetSelection();
		wxWindowUpdateLocker lock(list);
		current = -1;
		matches.clear();
		list->DeleteAllItems();
		for (size_t i = 0; i < rows.size(); ++i) {
			auto const& row = rows[i];
			if (group != All && group != row.entry->group) continue;
			if (row.matches(text)) matches.push_back(i);
		}
		if (!text.empty()) {
			std::stable_partition(matches.begin(), matches.end(), [&](size_t i) {
				return U(rows[i].entry->title).Lower().Contains(text);
			});
		}
		for (auto i : matches) {
			auto const& row = rows[i];
			auto idx = list->InsertItem(list->GetItemCount(), row.keys);
			list->SetItem(idx, 1, U(row.entry->title));
			list->SetItem(idx, 2, U(groups[row.entry->group]));
		}
		counter->SetLabelText(wxString::Format(U("共 %d 项"), int(matches.size())));
		if (matches.empty()) {
			hint->SetLabelText(U("没有匹配的快捷键"));
			detail->SetLabelText(U("换个词，或选「全部分类」再查。"));
		}
		else Select(0);
		lookup->Layout();
	}

	void Rebuild() {
		rows.clear();
		for (auto const& entry : entries) rows.emplace_back(describe(entry));
		practice->Enable(std::any_of(rows.begin(), rows.end(), [](Row const& row) {
			return row.entry->group <= Check && !row.aliases.empty();
		}));
		auto toggle = hotkey::get_hotkey_str_first("Default", command_id);
		auto label = toggle.empty() ? U("Esc 收起") :
			displayKey(wxString::FromUTF8(toggle.data(), toggle.size())) + U(" 或 Esc 收起");
		closeHint->SetLabelText(label);
		Filter();
		if (quiz->IsShown()) SetPractice(false);
		Layout();
	}

	void NextQuestion() {
		answer->SetLabelText({});
		if (deck.empty()) {
			progress->SetLabelText(U("练习完成"));
			question->SetLabelText(U("这一轮都记住啦！"));
			reveal->SetLabelText(U("再练 5 题"));
		}
		else {
			progress->SetLabelText(wxString::Format(U("还有 %d 项    ·    想一想该按什么键"), int(deck.size())));
			question->SetLabelText(U(rows[deck.back()].entry->title));
			reveal->SetLabelText(U("看答案"));
		}
		again->Hide();
		learned->Hide();
		reveal->Show();
		quiz->Layout();
		reveal->SetFocus();
	}

	void SetPractice(bool on) {
		practice->SetLabelText(on ? U("返回速查") : U("练 5 题"));
		lookup->Show(!on);
		quiz->Show(on);
		Layout();
		deck.clear();
		if (!on) {
			search->SetFocus();
			search->SelectAll();
			return;
		}
		for (size_t i = 0; i < rows.size(); ++i)
			if (rows[i].entry->group <= Check && !rows[i].aliases.empty()) deck.push_back(i);
		std::shuffle(deck.begin(), deck.end(), std::mt19937(std::random_device{}()));
		if (deck.size() > 5) deck.resize(5);
		NextQuestion();
	}

	void BuildPractice() {
		quiz = new wxPanel(this);
		auto body = new wxBoxSizer(wxVERTICAL);
		progress = new wxStaticText(quiz, wxID_ANY, {});
		question = new wxStaticText(quiz, wxID_ANY, {});
		answer = new wxStaticText(quiz, wxID_ANY, {});
		question->SetFont(GetFont().Larger().Larger().Bold());
		answer->SetFont(GetFont().Larger().Larger().Larger().Bold());
		body->AddStretchSpacer();
		body->Add(progress, 0, wxALIGN_CENTER | wxBOTTOM, 20);
		body->Add(question, 0, wxALIGN_CENTER | wxBOTTOM, 18);
		body->Add(answer, 0, wxALIGN_CENTER | wxBOTTOM, 24);
		auto actions = new wxBoxSizer(wxHORIZONTAL);
		reveal = new wxButton(quiz, wxID_ANY, U("看答案"));
		again = new wxButton(quiz, wxID_ANY, U("再练一次"));
		learned = new wxButton(quiz, wxID_ANY, U("记住了"));
		actions->Add(reveal);
		actions->Add(again, 0, wxRIGHT, 8);
		actions->Add(learned);
		body->Add(actions, 0, wxALIGN_CENTER);
		body->Add(new wxStaticText(quiz, wxID_ANY, U("只看答案即可，不必真的按键。")), 0, wxALIGN_CENTER | wxTOP, 25);
		body->AddStretchSpacer();
		quiz->SetSizer(body);
		quiz->Hide();
		reveal->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
			if (deck.empty()) { SetPractice(true); return; }
			answer->SetLabelText(rows[deck.back()].keys);
			reveal->Hide();
			again->Show();
			learned->Show();
			quiz->Layout();
			learned->SetFocus();
		});
		again->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
			if (deck.empty()) return;
			std::rotate(deck.begin(), deck.end() - 1, deck.end());
			NextQuestion();
		});
		learned->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
			if (!deck.empty()) deck.pop_back();
			NextQuestion();
		});
	}

	void BuildLookup() {
		lookup = new wxPanel(this);
		auto body = new wxBoxSizer(wxVERTICAL);
		auto bar = new wxBoxSizer(wxHORIZONTAL);
		search = new wxSearchCtrl(lookup, wxID_ANY);
		search->SetDescriptiveText(U("搜动作或按键，如 句尾、挪词、虚线、J"));
		search->SetName("mochi-shortcuts-search");
		search->ShowCancelButton(true);
		category = new wxChoice(lookup, wxID_ANY);
		for (auto group : groups) category->Append(U(group));
		category->SetSelection(All);
		counter = new wxStaticText(lookup, wxID_ANY, U("共 00 项"));
		counter->SetName("mochi-shortcuts-count");
		bar->Add(search, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
		bar->Add(category, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
		bar->Add(counter, 0, wxALIGN_CENTER_VERTICAL);
		body->Add(bar, 0, wxEXPAND | wxBOTTOM, 10);
		list = new wxListCtrl(lookup, wxID_ANY, wxDefaultPosition, wxDefaultSize,
			wxLC_REPORT | wxLC_SINGLE_SEL | wxLC_HRULES);
		list->AppendColumn(U("快捷键"), wxLIST_FORMAT_LEFT, FromDIP(148));
		list->AppendColumn(U("用途"), wxLIST_FORMAT_LEFT, FromDIP(217));
		list->AppendColumn(U("分类"), wxLIST_FORMAT_LEFT, FromDIP(96));
		body->Add(list, 1, wxEXPAND);
		hint = new wxStaticText(lookup, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE | wxST_ELLIPSIZE_END);
		hint->SetFont(GetFont().Bold());
		detail = new wxStaticText(lookup, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE);
		body->Add(hint, 0, wxEXPAND | wxTOP | wxBOTTOM, 7);
		body->Add(detail, 0, wxEXPAND);
		lookup->SetSizer(body);
		search->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { Filter(); });
		search->Bind(wxEVT_SEARCHCTRL_CANCEL_BTN, [this](wxCommandEvent&) { search->SetValue({}); });
		category->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { Filter(); });
		list->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& e) {
			ShowDetails(e.GetIndex());
		});
		search->Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
			if (current >= 0) list->SetItemState(current, 0, wxLIST_STATE_SELECTED);
			e.Skip();
		});
		lookup->Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
			e.Skip();
			list->SetColumnWidth(1, std::max(140, e.GetSize().x - FromDIP(268)));
			ShowDetails(current);
		});
	}

	void OnKey(wxKeyEvent& event) {
		auto key = event.GetKeyCode();
		auto mods = event.GetModifiers();
		auto combo = hotkey::keypress_to_str(key, mods);
		// Never dispatch normal editor commands from the guide, even if the
		// search text happens to match an audio shortcut.
		auto const& map = hotkey::inst->GetHotkeyMap();
		auto [begin, end] = map.equal_range(command_id);
		bool typing = !mods && key >= 32 && key < 127 && search->HasFocus();
		if ((key == WXK_ESCAPE && !mods) || (!typing && !combo.empty() &&
			std::any_of(begin, end, [&](auto const& item) { return item.second.Str() == combo; }))) {
			if (!event.IsAutoRepeat()) Dismiss();
			return;
		}
		if (lookup->IsShown() && !mods && (key == WXK_UP || key == WXK_DOWN) && search->HasFocus() && !matches.empty()) {
			Select(std::clamp(current + (key == WXK_UP ? -1L : 1L), 0L, long(matches.size() - 1)));
			return;
		}
		event.Skip();
	}

public:
	explicit ShortcutGuide(agi::Context *c)
	: wxDialog(c->parent, wxID_ANY, U("麻薯快捷键"), wxDefaultPosition, wxDefaultSize,
		wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER | wxFRAME_FLOAT_ON_PARENT)
	, hotkeysChanged(hotkey::inst->AddHotkeyChangeListener(&ShortcutGuide::Rebuild, this))
	{
		auto body = new wxBoxSizer(wxVERTICAL);
		auto header = new wxBoxSizer(wxHORIZONTAL);
		auto title = new wxStaticText(this, wxID_ANY, U("打轴与校对"));
		title->SetFont(GetFont().Larger().Bold());
		closeHint = new wxStaticText(this, wxID_ANY, U("Esc 收起"));
		practice = new wxButton(this, wxID_ANY, U("练 5 题"));
		header->Add(title, 0, wxALIGN_CENTER_VERTICAL);
		header->AddStretchSpacer();
		header->Add(closeHint, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
		header->Add(practice, 0, wxALIGN_CENTER_VERTICAL);
		body->Add(header, 0, wxEXPAND | wxALL, 12);
		BuildLookup();
		BuildPractice();
		body->Add(lookup, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 14);
		body->Add(quiz, 1, wxEXPAND | wxALL, 14);
		SetSizer(body);
		SetMinClientSize(FromDIP(wxSize(475, 330)));
		SetClientSize(FromDIP(wxSize(535, 465)));
		detail->SetMinSize(wxSize(1, 4 * detail->GetCharHeight() + 8));
		hint->SetMinSize(wxSize(1, hint->GetCharHeight() + 4));
		CentreOnParent();
		Bind(wxEVT_CHAR_HOOK, &ShortcutGuide::OnKey, this);
		practice->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { SetPractice(!quiz->IsShown()); });
	}

	void Open(wxWindow *focus) {
		previous = focus;
		search->ChangeValue({});
		category->SetSelection(All);
		Rebuild();
		Show();
		Raise();
		search->SetFocus();
	}

	void Dismiss() {
		auto *target = previous.get();
		auto *focused = wxWindow::FindFocus();
		// If the user has already returned to the grid or the audio panel,
		// dismissing via the main menu should not steal that new focus.
		if (focused && wxGetTopLevelParent(focused) == GetParent()) target = focused;
		Hide();
		if (target && target->IsShownOnScreen() && target->IsEnabled()) target->SetFocus();
		previous = nullptr;
	}

	void InstallCloseHandler() {
		// Bind after DialogManager. Hide on a regular red-button close so
		// the same window and position can be reused until project teardown.
		Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& e) {
			if (!e.CanVeto()) { e.Skip(); return; }
			e.Veto();
			Dismiss();
		});
	}
};

struct ToggleShortcuts final : cmd::Command {
	CMD_NAME(command_id)
	CMD_TYPE(COMMAND_TOGGLE)
	wxString StrMenu(const agi::Context *) const override { return U("麻薯快捷键"); }
	wxString StrDisplay(const agi::Context *c) const override { return StrMenu(c); }
	wxString StrHelp() const override { return U("显示或收起快捷键小抄，搜索打轴、校对和音频操作"); }
	bool IsActive(const agi::Context *c) override {
		auto *guide = c && c->dialog ? c->dialog->Get<ShortcutGuide>() : nullptr;
		return guide && guide->IsShown();
	}
	void operator()(agi::Context *c) override {
		if (!c || !c->dialog) return;
		auto *guide = c->dialog->Get<ShortcutGuide>();
		if (guide && guide->IsShown()) { guide->Dismiss(); return; }
		auto *editor = c->textSelectionController->GetControl();
		if (editor && osx::ime::is_preedit(editor)) {
			c->frame->StatusTimeout(U("请先确认或取消正在输入的文字"), 2200);
			return;
		}
		auto *focus = wxWindow::FindFocus();
		if (!guide) {
			c->dialog->Show<ShortcutGuide>(c);
			guide = c->dialog->Get<ShortcutGuide>();
			if (!guide) return;
			guide->InstallCloseHandler();
		}
		guide->Open(focus);
	}
};
}

void RegisterStudioShortcuts() {
	cmd::reg(std::make_unique<ToggleShortcuts>());
}

// Cocoa can route key equivalents straight to the shared menu before a
// wxEVT_CHAR_HOOK. While looking up keys, never dispatch them to a project.
bool HandleShortcutGuideMenu(std::string_view command) {
	auto *focus = wxWindow::FindFocus();
	auto *guide = focus ? dynamic_cast<ShortcutGuide *>(wxGetTopLevelParent(focus)) : nullptr;
	if (!guide || !guide->IsShown()) return false;
	if (command == command_id || command == "subtitle/close") guide->Dismiss();
	else if (command.starts_with("app/") || command.starts_with("help/")) return false;
	return true;
}
