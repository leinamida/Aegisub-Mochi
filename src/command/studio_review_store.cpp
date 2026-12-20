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
#include <algorithm>
#include "../options.h"
#include "../subtitle_format.h"
#include <libaegisub/vfr.h>
#include "studio_review_srt.h"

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
        << std::quoted(l.actor) << ' ' << std::quoted(l.effect)
        << ' ' << l.margin[0] << ' ' << l.margin[1] << ' ' << l.margin[2] << '\n';
}

auto history_dir(std::filesystem::path const& file) {
    return file.parent_path() / "history" / file.stem();
}

void write_atomic(std::filesystem::path const& file, std::string const& data) {
    std::filesystem::create_directories(file.parent_path());
    wxLogNull quiet;
    wxTempFile temp(wxString::FromUTF8(file.string()));
    require(temp.IsOpened() && temp.Write(data.data(),data.size()) && temp.Commit());
}

// ASS v1 snapshots were computed before the reader trimmed trailing whitespace
// and actor fields. Only accept them if the actual serialized events match.
bool legacy_ass_matches(std::string const& file, std::string const& hash, size_t count) {
    if (!agi::fs::HasExtension(file,"ass")) return false;
    std::ifstream input(file,std::ios::binary);
    std::string row;
    Digest d;
    size_t found = 0;
    while (std::getline(input,row)) {
        if (!row.empty() && row.back() == '\r') row.pop_back();
        if (!row.starts_with("Dialogue: ") && !row.starts_with("Comment: ")) continue;
        d.append(row);
        d.append("\n");
        ++found;
    }
    return input.eof() && found == count && d.str() == hash;
}

// When a writer normalizes a field, only carry the normalized value into
// revisions which actually had that field. Do not confirm newer edits.
Line normalized_line(Line l, Line const& before, Line const& after) {
    if (l.start == before.start) l.start = after.start;
    if (l.end == before.end) l.end = after.end;
    if (l.layer == before.layer) l.layer = after.layer;
    if (l.style == before.style) l.style = after.style;
    if (l.actor == before.actor) l.actor = after.actor;
    if (l.effect == before.effect) l.effect = after.effect;
    if (l.text == before.text) l.text = after.text;
    if (l.margin == before.margin) l.margin = after.margin;
    return l;
}
}

void StudioReview::Snapshot(const char *saveEncoding) {
    auto const file = c->subsController->Filename();
    filename = std::filesystem::weakly_canonical(file).string();
    diskIds.clear();
    normalized.clear();
    savedSrt.clear();
    diskSrt.clear();

    // Inspect exactly what a subsequent Open will see, including charset,
    // centisecond formatting, ASS trimming, and SRT's split/merge rules.
    bool srt = agi::fs::HasExtension(file,"srt");
    bool reread = saveEncoding && (srt || agi::fs::HasExtension(file,"ass") || agi::fs::HasExtension(file,"ssa"));
    AssFile written;
    if (reread) {
        auto encoding = *saveEncoding ? saveEncoding : OPT_GET("App/Save Charset")->GetString();
        auto reader = SubtitleFormat::GetReader(file,encoding.c_str());
        reader->ReadFile(&written,file,0,encoding.c_str());
        // The normal load path supplies a blank row when a writer emitted
        // no events (e.g. exporting an all-comment SRT).
        if (written.Events.empty()) written.Events.push_back(*new AssDialogue);
    }
    auto const& disk = reread ? written.Events : c->ass->Events;
    bool project = false;
    if (reread && srt) {
        for (auto const& row : c->ass->Events)
            if (!row.Comment) savedSrt.push_back(Read(row));
        for (auto const& row : disk) diskSrt.push_back(Read(row));
        project = savedSrt.size() != diskSrt.size() || savedSrt.size() != c->ass->Events.size();
        for (size_t i = 0; !project && i < savedSrt.size(); ++i)
            project = savedSrt[i].start != diskSrt[i].start || savedSrt[i].end != diskSrt[i].end;
        if (!project) {
            savedSrt.clear();
            diskSrt.clear();
        }
    }
    if (!project) require(disk.size() == c->ass->Events.size());
    auto live = c->ass->Events.begin();
    Digest legacy, exact;
    for (auto const& row : disk) {
        auto entry = row.GetEntryData();
        legacy.append(entry);
        legacy.append("\n");
        exact.append(std::to_string(row.Start.GetMilliseconds()));
        exact.append(",");
        exact.append(std::to_string(row.End.GetMilliseconds()));
        exact.append(",");
        exact.append(entry);
        exact.append("\n");
        if (project) {
            diskIds.push_back(row.Id);
            continue;
        }
        require(live->Comment == row.Comment);
        diskIds.push_back(live->Id);
        if (reread && !row.Comment) {
            auto original = Read(*live), stored = Read(row);
            stored.id = live->Id;
            if (original != stored)
                normalized.emplace(live->Id,std::make_pair(std::move(original),std::move(stored)));
        }
        ++live;
    }
    signature = exact.str();
    legacySignature = legacy.str();
}

void StudioReview::OnOpen() {
    StopFlow(false);
    filename.clear();
    revision.clear();
    diskIds.clear();
    normalized.clear();
    savedSrt.clear();
    diskSrt.clear();
    protectPrevious = false;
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

void StudioReview::OnSave(const char *encoding) {
    // A failed review write must never turn a successful subtitle save into
    // an error, or leave Save As pointing at the previous file's journal.
    try {
        auto previous = filename;
        Snapshot(encoding ? encoding : "");
        if (filename != previous) {
            auto prior = read_file(local_file(c,filename));
            revision = digest(prior);
            protectPrevious = !prior.empty();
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

        // A conflict starts a separate round. Keep the previous journal
        // byte-for-byte before replacing it, even after Save As or a mark.
        if (protectPrevious && !previous.empty()) {
            auto backup = history_dir(file) / (revision + ".review");
            if (!std::filesystem::exists(backup)) write_atomic(backup,previous);
            require(read_file(backup) == previous);
        }

        std::ostringstream out;
        out << std::quoted(filename) << ' ' << signature << ' ' << diskIds.size() << '\n';
        for (auto id : diskIds) out << id << ' ';
        auto action = undo;
        auto emit = [&](auto const& baseline, auto const& approved, Items const& pending, auto const& cursor) {
            out << '\n' << baseline.size() << '\n';
            for (auto const& [id,line] : baseline) put(out,line);
            out << approved.size() << '\n';
            for (auto const& [id,line] : approved) {
                out << id << ' ' << int(line.has_value()) << '\n';
                if (line) put(out,*line);
            }
            out << pending.size() << '\n';
            auto writeMark = [&](Item const& mark) {
                out << mark.id << ' ' << mark.time << ' ' << mark.serial << ' '
                    << std::quoted(mark.label) << ' ' << int(mark.before.has_value()) << '\n';
                if (mark.before) put(out,*mark.before);
            };
            for (auto const& mark : pending) writeMark(mark);
            out << (cursor ? cursor->first : 0) << ' ' << (cursor ? cursor->second : 0)
                << ' ' << scope << '\n';
            // The most recent confirmation is reversible independently of
            // subtitle undo, even when it completed a filtered pass.
            out << (!action ? 0 : action->mark ? 2 : 1) << '\n';
            if (action) {
                out << action->filter << ' ';
                if (action->mark) writeMark(*action->mark);
                else {
                    out << action->id << ' ' << action->hadPrevious << ' ' << bool(action->previous) << '\n';
                    if (action->previous) put(out,*action->previous);
                }
            }
        };
        if (!savedSrt.empty() || !diskSrt.empty()) {
            auto baseline = initial;
            auto approved = checked;
            auto pending = marks;
            auto cursor = last;
            try {
                studio::review::project_srt(savedSrt,diskSrt,baseline,approved,pending,cursor,action);
            }
            catch (std::runtime_error const&) {
                notice = "SRT 行无法安全对应，旧进度已保留。请另存为 ASS 以保存当前进度。";
                if (c->frame) c->frame->StatusTimeout(wxString::FromUTF8(notice),6000);
                return;
            }
            emit(baseline,approved,pending,cursor);
        }
        else if (!normalized.empty()) {
            auto baseline = initial;
            auto approved = checked;
            for (auto const& [id, pair] : normalized) {
                auto const& [before,after] = pair;
                if (auto i = baseline.find(id); i != baseline.end())
                    i->second = normalized_line(i->second,before,after);
                if (auto i = approved.find(id); i != approved.end() && i->second)
                    i->second = normalized_line(*i->second,before,after);
                if (action && action->id == id && action->previous)
                    action->previous = normalized_line(*action->previous,before,after);
            }
            emit(baseline,approved,marks,last);
        }
        else emit(initial,checked,marks,last);

        auto body = out.str();
        auto data = "MochiReview/3 " + digest(body) + "\n" + body;
        require(data.size() <= limit && out.good());
        write_atomic(file,data);
        revision = digest(data);
        protectPrevious = false;
        notice.clear();
    }
    catch (...) {
        notice = "返校进度未写入本机，请检查磁盘空间和文件权限。";
        if (c->frame) c->frame->StatusTimeout(wxString::FromUTF8(notice),5000);
    }
}

void StudioReview::Restore() {
    auto file = local_file(c,filename);
    auto data = read_file(file);
    revision = digest(data);
    if (data.empty()) return;
    if (ReadRecord(data)) {
        if (c->frame) c->frame->StatusTimeout(wxString::FromUTF8("已恢复本机返校记录"),3500);
        return;
    }
    protectPrevious = true;
    notice = "字幕内容已变化。旧记录受保护，恢复对应版本并重开可续校。";
    // When a previous subtitle version is restored, prefer its newest
    // verified snapshot. A damaged archive must not block other candidates.
    auto dir = history_dir(file);
    if (std::filesystem::exists(dir)) {
        std::vector<std::pair<std::filesystem::file_time_type,std::filesystem::path>> candidates;
        for (auto const& entry : std::filesystem::directory_iterator(dir)) {
            if (entry.path().extension() == ".review" && entry.is_regular_file() && !entry.is_symlink())
                candidates.emplace_back(entry.last_write_time(),entry.path());
        }
        std::sort(candidates.rbegin(),candidates.rend());
        for (auto const& entry : candidates) {
            try {
                if (!ReadRecord(read_file(entry.second))) continue;
                notice = "已找回与这份字幕匹配的历史进度。其他版本仍受保护。";
                break;
            }
            catch (...) { }
        }
    }
    if (c->frame) c->frame->StatusTimeout(wxString::FromUTF8(notice),5000);
}

bool StudioReview::ReadRecord(std::string const& data) {
    auto end = data.find('\n');
    require(end != std::string::npos);
    auto body = data.substr(end + 1);
    auto checksum = digest(body);
    bool legacy = data.substr(0,end) == "MochiReview/1 " + checksum;
    bool parts = data.substr(0,end) == "MochiReview/3 " + checksum;
    require(legacy || parts || data.substr(0,end) == "MochiReview/2 " + checksum);
    std::istringstream in(body);
    std::string path, hash;
    size_t count;
    require(bool(in >> std::quoted(path) >> hash >> count) && path == filename);
    if (count != diskIds.size()) return false;
    if (legacy) {
        if (hash != legacySignature && !legacy_ass_matches(filename,hash,count)) return false;
    }
    else if (hash != signature) return false;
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
        if (!legacy)
            require(bool(in >> l.margin[0] >> l.margin[1] >> l.margin[2]));
        l.id = remap(l.id);
        // v1 stored neither margins nor sub-centisecond timing. Adopt the
        // loaded values where the previous format had no information.
        if (legacy) {
            if (auto it = initial.find(l.id); it != initial.end()) {
                auto const& actual = it->second;
                l.margin = actual.margin;
                if (l.start == int(agi::Time(actual.start))) l.start = actual.start;
                if (l.end == int(agi::Time(actual.end))) l.end = actual.end;
            }
        }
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
    auto readMark = [&] {
        Item m;
        bool has;
        require(bool(in >> m.id >> m.time >> m.serial >> std::quoted(m.label) >> has));
        require(m.time >= 0 && m.time <= 36000000 && m.serial > 0 && m.serial < 1000000000);
        m.id = remap(m.id);
        if (has) m.before = line();
        require(!m.before || m.before->id == m.id);
        return m;
    };
    for (size_t n = size(); n; --n) {
        auto m = readMark();
        require(m.serial > latest);
        latest = m.serial;
        pending.push_back(std::move(m));
    }
    int id, number;
    require(bool(in >> id >> number));
    int restoredScope = 0;
    if (!legacy)
        require(bool(in >> restoredScope) && restoredScope >= 0 && restoredScope <= (parts ? 10 : 5));
    std::optional<Approval> action;
    if (parts) {
        int type;
        require(bool(in >> type) && type >= 0 && type <= 2);
        if (type) {
            auto& a = action.emplace();
            require(bool(in >> a.filter) && a.filter >= 0 && a.filter <= 10);
            if (type == 2) {
                a.mark = readMark();
                a.id = a.mark->id;
                require(std::none_of(pending.begin(),pending.end(),[&](auto const& m){
                    return m.serial == a.mark->serial;
                }));
                latest = std::max(latest,a.mark->serial);
            }
            else {
                bool has;
                require(bool(in >> a.id >> a.hadPrevious >> has) && a.id != 0 && (!has || a.hadPrevious));
                a.id = remap(a.id);
                if (has) {
                    a.previous = line();
                    require(a.previous->id == a.id);
                }
            }
        }
    }
    in >> std::ws;
    require(in.eof());
    // Install only after the entire file has passed validation.
    initial.swap(original);
    checked.swap(done);
    marks.swap(pending);
    undo.swap(action);
    serial = latest;
    scope = restoredScope;
    if (id || number) last = std::make_pair(remap(id),number);
    return true;
}
