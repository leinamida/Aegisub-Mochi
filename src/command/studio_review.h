#pragma once

#include <libaegisub/signal.h>
#include <array>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class AssDialogue;
class wxWindow;
class wxButton;
class wxStaticText;
namespace agi { struct Context; }

// Each editor has its own session. Never retain a dialogue pointer across
// commands, since undo/redo rebuild the intrusive event list.
class StudioReview {
public:
    struct Line {
        int id, start, end, layer;
        std::string text, style, actor, effect;
        std::array<int,3> margin{};
        bool operator==(Line const&) const = default;
    };
    struct Item {
        int id = 0, row = 0, time = 0, serial = 0;
        std::string label;
        std::optional<Line> before, after;
        bool text = false, timing = false, meta = false;
    };
    using Items = std::vector<Item>;
    using Ranges = std::deque<std::pair<int,int>>;
    explicit StudioReview(agi::Context *c);
    void Reset();
    void Mark(int kind);
    Items Collect() const;
    void Done(Item const&);
    static Ranges Clips(Items const&);
    void Next();
    void List();
    void Play(Items const& items, bool navigate, int filter = 0);
    wxWindow *CreateBar(wxWindow *parent);
    bool InFlow() const { return current.has_value(); }
    void ToggleFlow();
    void Confirm();
    enum Part { ByFilter, Text, Time, Meta, All };
    bool CanConfirm(int part) const;
    void ConfirmPart(int part);
    bool CanUndo() const { return !checks && undo.has_value(); }
    void Undo();
    void StartChecks(std::function<Items()> collect,
                     std::function<void(Item const&)> approve, size_t first = 0);
    void Replay();
    void Skip();
private:
    static Line Read(AssDialogue const&);
    agi::Context *c;
    agi::signal::Connection opened, saved, changed;
    std::map<int, Line> initial;
    // Each approved field group remembers its own value. Groups not yet
    // reviewed keep their original value. A null line approves a deletion.
    std::map<int, std::optional<Line>> checked;
    struct Approval {
        int id = 0, filter = 0;
        bool hadPrevious = false;
        std::optional<Line> previous;
        std::optional<Item> mark;
    };
    std::optional<Approval> undo;
    Items marks;
    int serial = 0;
    std::optional<std::pair<int,int>> last;
    // Saved event order maps transient IDs to a particular disk revision.
    std::vector<int> diskIds;
    std::string filename, signature, legacySignature, revision, notice;
    // A save may normalize a field, or split and combine entire SRT cues.
    // Only the persisted copy uses these maps. The live undo stack keeps its IDs.
    std::map<int, std::pair<Line, Line>> normalized;
    std::vector<Line> savedSrt, diskSrt;
    bool protectPrevious = false;
    void Snapshot(const char *saveEncoding = nullptr);
    void Restore();
    bool ReadRecord(std::string const& data);
    void Persist();
    void Clear();
    void OnOpen();
    void OnSave(const char *encoding);
    wxWindow *bar = nullptr;
    wxStaticText *summary = nullptr;
    std::array<wxButton*,3> partButtons{};
    wxButton *undoButton = nullptr, *confirmButton = nullptr;
    int scope = 0;
    // The QC queue is temporary and never alters a project's review cursor.
    std::function<Items()> checks;
    std::function<void(Item const&)> acknowledge;
    bool currentPending = false;
    std::optional<Item> current;
    Items Pending() const;
    void Start(int filter, Item const *first = nullptr);
    void ShowItem(Item item, size_t count);
    void RefreshBar();
    void DescribeItem(Item const& item, size_t count);
    bool Approve(Item const& item, int part);
    void UndoApproval(bool inList);
    void UpdateActions();
    void StopFlow(bool stop = true);
    void Advance(bool confirm, int part = ByFilter);
};
void RegisterStudioReview();
