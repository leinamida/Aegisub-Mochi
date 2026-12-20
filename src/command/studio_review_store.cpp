// Local, versioned review journal. Only the saved document's event order is
// used to rebind runtime IDs. Never attach marks to an externally edited row.
#include "studio_review.h"
#include "../ass_file.h"
#include "../ass_dialogue.h"
#include "../include/aegisub/context.h"
#include "../frame_main.h"
#include "../subs_controller.h"

#include <libaegisub/path.h>
#include <wx/file.h>
#include <wx/log.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <set>

namespace {
using Line = StudioReview::Line;
constexpr size_t limit = 64 * 1024 * 1024;

// Deterministic lookup/checksum, not a security primitive. Also verify the
// actual path, event count and ordered ASS data fingerprint on restore.
struct Digest {
    uint64_t n = 14695981039346656037ULL;
    void append(std::string_view data) {
        for (unsigned char ch : data) n = (n ^ ch) * 1099511628211ULL;
    }
    std::string str() const { return std::to_string(n); }
};
std::string digest(std::string_view value) {
    Digest d;
    d.append(value);
    return d.str();
}
auto local_file(agi::Context *c, std::string const& key) {
    return c->path->Decode("?user/review") / (digest(key) + ".review");
}
void require(bool ok) {
    if (!ok) throw std::runtime_error("Invalid review record");
}
std::string read_file(std::filesystem::path const& file) {
    if (!std::filesystem::exists(file)) return {};
    auto length = std::filesystem::file_size(file);
    require(length > 0 && length <= limit);
    std::ifstream in(file,std::ios::binary);
    std::string s(length,'\0');
    require(bool(in.read(s.data(),length)));
    return s;
}
void put(std::ostream& out, Line const& l) {
    out << l.id << ' ' << l.start << ' ' << l.end << ' ' << l.layer << ' '
        << std::quoted(l.text) << ' ' << std::quoted(l.style) << ' '
        << std::quoted(l.actor) << ' ' << std::quoted(l.effect) << '\n';
}
}

void StudioReview::Snapshot() {
    auto const file = c->subsController->Filename();
    filename = agi::fs::path(std::filesystem::weakly_canonical(file)).string();
    Digest d;
    diskIds.clear();
    for (auto const& row : c->ass->Events) {
        d.append(row.GetEntryData());
        d.append("\n");
        diskIds.push_back(row.Id);
    }
    signature = d.str();
}

void StudioReview::OnOpen() {
    StopFlow(false);
    filename.clear();
    revision.clear();
    diskIds.clear();
    notice.clear();
    Clear();
    if (!c->subsController->HasFilename()) return;
    try {
        Snapshot();
        Restore();
    }
    catch (...) {
        notice = "本地记录读取失败，已保留原文件。本轮暂用内存。";
        filename.clear();
        if (c->frame) c->frame->StatusTimeout(wxString::FromUTF8(notice),5000);
    }
}

void StudioReview::OnSave() {
    // A failed review write must never turn a successful subtitle save into
    // an error, or leave Save As pointing at the previous file's journal.
    try {
        auto previous = filename;
        Snapshot();
        if (filename != previous) {
            revision = digest(read_file(local_file(c,filename)));
            notice.clear();
        }
        Persist();
    }
    catch (...) {
        filename.clear();
        notice = "字幕已保存，但无法更新本机返校进度。";
        if (c->frame) c->frame->StatusTimeout(wxString::FromUTF8(notice),5000);
    }
}

void StudioReview::Persist() {
    if (filename.empty()) return;
    try {
        auto file = local_file(c,filename);
        auto previous = read_file(file);
        if (digest(previous) != revision) {
            notice = "另一窗口已更新返校记录，本窗口未覆盖它。";
            if (c->frame) c->frame->StatusTimeout(wxString::FromUTF8(notice),5000);
            return;
        }

        std::ostringstream out;
        out << std::quoted(filename) << ' ' << signature << ' ' << diskIds.size() << '\n';
        for (auto id : diskIds) out << id << ' ';
        out << '\n' << initial.size() << '\n';
        for (auto const& [id,line] : initial) put(out,line);
        out << checked.size() << '\n';
        for (auto const& [id,line] : checked) {
            out << id << ' ' << int(line.has_value()) << '\n';
            if (line) put(out,*line);
        }
        out << marks.size() << '\n';
        for (auto const& mark : marks) {
            out << mark.id << ' ' << mark.time << ' ' << mark.serial << ' '
                << std::quoted(mark.label) << ' ' << int(mark.before.has_value()) << '\n';
            if (mark.before) put(out,*mark.before);
        }
        out << (last ? last->first : 0) << ' ' << (last ? last->second : 0) << '\n';
        auto body = out.str();
        auto data = "MochiReview/1 " + digest(body) + "\n" + body;
        require(data.size() <= limit && out.good());
        std::filesystem::create_directories(file.parent_path());
        wxLogNull quiet;
        wxTempFile temp(wxString::FromUTF8(file.string()));
        require(temp.IsOpened() && temp.Write(data.data(),data.size()) && temp.Commit());
        revision = digest(data);
        notice.clear();
    }
    catch (...) {
        notice = "返校进度未写入本机，请检查磁盘空间和文件权限。";
        if (c->frame) c->frame->StatusTimeout(wxString::FromUTF8(notice),5000);
    }
}

void StudioReview::Restore() {
    auto data = read_file(local_file(c,filename));
    revision = digest(data);
    if (data.empty()) return;
    auto end = data.find('\n');
    require(end != std::string::npos);
    auto body = data.substr(end + 1);
    require(data.substr(0,end) == "MochiReview/1 " + digest(body));
    std::istringstream in(body);
    std::string path, hash;
    size_t count;
    require(bool(in >> std::quoted(path) >> hash >> count) && path == filename);
    if (hash != signature || count != diskIds.size()) {
        notice = "磁盘字幕与上次记录不一致，已开始新一轮，未套用旧标记。";
        if (c->frame) c->frame->StatusTimeout(wxString::FromUTF8(notice),5000);
        return;
    }
    std::map<int,int> ids;
    for (auto fresh : diskIds) {
        int old;
        require(bool(in >> old) && old > 0 && ids.emplace(old,fresh).second);
    }
    // Missing rows (deletions, or unsaved insertions) must never accidentally
    // match a new AssDialogue, whose runtime ID is strictly positive.
    int synthetic = 0;
    auto remap = [&](int old) {
        if (!old) return 0;
        auto [it,added] = ids.try_emplace(old,0);
        if (added) it->second = --synthetic;
        return it->second;
    };
    auto line = [&] {
        Line l;
        require(bool(in >> l.id >> l.start >> l.end >> l.layer >> std::quoted(l.text)
                        >> std::quoted(l.style) >> std::quoted(l.actor) >> std::quoted(l.effect)));
        require(l.id != 0 && l.start >= 0 && l.end >= 0 && l.start <= 36000000 && l.end <= 36000000);
        l.id = remap(l.id);
        return l;
    };
    auto size = [&] {
        size_t n;
        require(bool(in >> n) && n <= 1000000 && n <= body.size());
        return n;
    };
    decltype(initial) original;
    decltype(checked) done;
    Items pending;
    int latest = 0;
    for (size_t n = size(); n; --n) {
        auto value = line();
        require(original.emplace(value.id,value).second);
    }
    for (size_t n = size(); n; --n) {
        int id;
        bool has;
        require(bool(in >> id >> has) && id != 0);
        id = remap(id);
        std::optional<Line> value;
        if (has) value = line();
        require((!value || value->id == id) && done.emplace(id,std::move(value)).second);
    }
    for (size_t n = size(); n; --n) {
        Item m;
        bool has;
        require(bool(in >> m.id >> m.time >> m.serial >> std::quoted(m.label) >> has));
        require(m.time >= 0 && m.time <= 36000000 && m.serial > latest && m.serial < 1000000000);
        latest = m.serial;
        m.id = remap(m.id);
        if (has) m.before = line();
        require(!m.before || m.before->id == m.id);
        pending.push_back(std::move(m));
    }
    int id, number;
    require(bool(in >> id >> number));
    in >> std::ws;
    require(in.eof());
    // Install only after the entire file has passed validation.
    initial.swap(original);
    checked.swap(done);
    marks.swap(pending);
    serial = latest;
    if (id || number) last = std::make_pair(remap(id),number);
    if (c->frame) c->frame->StatusTimeout(wxString::FromUTF8("已恢复本机返校记录"),3500);
}
