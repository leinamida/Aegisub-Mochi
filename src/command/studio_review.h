#pragma once

#include <libaegisub/signal.h>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class AssDialogue;
namespace agi { struct Context; }

// One in-memory session per document. No wx controls or dialogue pointers
// survive a command, since undo/redo rebuild the intrusive event list.
class StudioReview {
public:
    struct Line {
        int id, start, end, layer;
        std::string text, style, actor, effect;
        bool operator==(Line const&) const = default;
    };
    struct Item {
        int id = 0, row = 0, time = 0, serial = 0;
        std::string label;
        std::optional<Line> before, after;
        bool text = false, timing = false;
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
    void Play(Items const& items, bool navigate);
private:
    static Line Read(AssDialogue const&);
    agi::Context *c;
    agi::signal::Connection opened;
    std::map<int, Line> initial;
    std::map<int, std::optional<Line>> checked;
    Items marks;
    int serial = 0;
    std::optional<std::pair<int,int>> last;
};
void RegisterStudioReview();
