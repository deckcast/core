// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "ewf_internal.hpp"
#include "ewf_writer.hpp"

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/fs/ewf.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>

namespace dc::fs {

using namespace ewf;

namespace {

/// The entry flag of a folder.
constexpr u32 kFolderFlag = 0x02000000U;
/// The entry flag of a file whose data is one byte that fills the whole file.
constexpr u32 kSparseFlag = 0x04000000U;
/// The entry flag of a hidden file.
constexpr u32 kHiddenFlag = 0x00000002U;
/// The deepest folder that the reader takes.
constexpr usize kMaxDepth = 256;

/// Splits a line of numbers at tabs or spaces.
std::vector<s64> numbers(std::string_view line) {
    std::vector<s64> out;
    usize at = 0;
    while (at < line.size()) {
        while (at < line.size() && (line[at] == '\t' || line[at] == ' ')) {
            ++at;
        }
        usize end = at;
        while (end < line.size() && line[end] != '\t' && line[end] != ' ') {
            ++end;
        }
        if (end > at) {
            out.push_back(parse_int(line.substr(at, end - at), 0));
        }
        at = end;
    }
    return out;
}

/// Parses a hexadecimal number; gives false for a bad digit.
bool parse_hex(std::string_view s, u64& v) {
    if (s.empty() || s.size() > 16) {
        return false;
    }
    v = 0;
    for (const char c : s) {
        const int d = hex_value(c);
        if (d < 0) {
            return false;
        }
        v = (v << 4U) | static_cast<u64>(d);
    }
    return true;
}

}  // namespace

/// One file or folder of logical evidence.
struct LogicalEvidence::Node {
    usize parent{0};                           ///< The parent node (the root is its own parent).
    std::vector<usize> children;               ///< The child nodes.
    std::string name;                          ///< The name.
    bool folder{false};                        ///< A folder.
    u64 size{0};                               ///< The size of a file.
    u32 flags{0};                              ///< The entry flags.
    s64 times[5]{};                            ///< Created, accessed, written, changed and deleted, POSIX seconds.
    std::string md5;                           ///< The stored MD5 in hexadecimal.
    std::string sha1;                          ///< The stored SHA-1 in hexadecimal.
    std::vector<std::pair<u64, u64>> extents;  ///< The media offset and the size of each part of the data.
    s64 duplicate{-1};                         ///< The media offset of data that an earlier file keeps, or -1.
};

namespace {

/// Gives the nodes of the "entry" category of an ltree text. Node 0 is the root.
Result<std::vector<LogicalEvidence::Node>> parse_entries(const std::string& text) {
    using Node = LogicalEvidence::Node;
    const auto lines = split_lines(text);
    usize i = 0;
    while (i < lines.size() && lines[i] != "entry") {
        ++i;
    }
    if (i + 3 >= lines.size()) {
        return fail(ErrorCode::parse, "The logical evidence has no file entries");
    }
    const auto tags = split_tabs(lines[i + 2]);
    usize at = i + 3;
    std::vector<Node> nodes;
    // Each entry is two lines: "x<TAB>children" and the values. The entries are in depth-first order.
    struct Open {
        usize node;
        s64 left;
    };
    std::vector<Open> stack;
    while (at + 1 < lines.size()) {
        const auto head = numbers(lines[at]);
        if (head.size() < 2 || head[1] < 0) {
            break;
        }
        const auto values = split_tabs(lines[at + 1]);
        at += 2;
        const auto get = [&](std::string_view tag) -> std::string {
            for (usize t = 0; t < tags.size(); ++t) {
                if (tags[t] == tag) {
                    return t < values.size() ? values[t] : std::string{};
                }
            }
            return {};
        };
        Node n;
        n.name = get("n");
        n.flags = static_cast<u32>(parse_int(get("opr"), 0));
        n.folder = get("p") == "1" || (n.flags & kFolderFlag) != 0;
        n.size = static_cast<u64>(std::max<s64>(0, parse_int(get("ls"), 0)));
        n.times[0] = parse_int(get("cr"), 0);
        n.times[1] = parse_int(get("ac"), 0);
        n.times[2] = parse_int(get("wr"), 0);
        n.times[3] = parse_int(get("mo"), 0);
        n.times[4] = parse_int(get("dl"), 0);
        n.md5 = get("ha");
        n.sha1 = get("sha");
        const auto du = get("du");
        n.duplicate = du.empty() ? -1 : parse_int(du, -1);
        const auto be = get("be");
        if (!be.empty()) {
            std::vector<std::string> tokens;
            usize p = 0;
            while (p < be.size()) {
                const usize q = std::min(be.find(' ', p), be.size());
                if (q > p) {
                    tokens.emplace_back(be.substr(p, q - p));
                }
                p = q + 1;
            }
            for (usize t = 1; t + 1 < tokens.size();) {
                u64 off = 0;
                u64 len = 0;
                if (!parse_hex(tokens[t], off)) {
                    ++t;  // An extent type, such as "S".
                    continue;
                }
                if (!parse_hex(tokens[t + 1], len)) {
                    return fail(ErrorCode::parse, "A file entry of the logical evidence has bad extents");
                }
                n.extents.emplace_back(off, len);
                t += 2;
            }
        }
        const usize index = nodes.size();
        if (index == 0) {
            n.folder = true;
            n.parent = 0;
        } else {
            if (stack.empty()) {
                break;  // Entries after the tree of the root: not part of it.
            }
            n.parent = stack.back().node;
            nodes[n.parent].children.push_back(index);
            nodes[n.parent].folder = true;
            --stack.back().left;
        }
        nodes.push_back(std::move(n));
        if (nodes.size() > 10'000'000) {
            return fail(ErrorCode::parse, "The logical evidence has too many entries");
        }
        if (head[1] > 0) {
            if (stack.size() >= kMaxDepth) {
                return fail(ErrorCode::parse, "The folders of the logical evidence are too deep");
            }
            stack.push_back({index, head[1]});
        }
        while (!stack.empty() && stack.back().left <= 0) {
            stack.pop_back();
        }
        if (stack.empty()) {
            break;
        }
    }
    if (nodes.empty()) {
        return fail(ErrorCode::parse, "The logical evidence has no file entries");
    }
    return nodes;
}

}  // namespace

/// Keeps the image and the tree and makes the root entry.
LogicalEvidence::LogicalEvidence(std::unique_ptr<EwfImage> image, std::vector<Node> nodes)
    : image_(std::move(image)), nodes_(std::move(nodes)) {
    root_ = entry_of(0);
    root_.name.clear();
}

/// Closes the image.
LogicalEvidence::~LogicalEvidence() = default;

/// Opens the image and reads its entry list.
Result<std::unique_ptr<LogicalEvidence>> LogicalEvidence::open(const std::filesystem::path& first) {
    auto image = EwfImage::open(first);
    if (!image.ok()) {
        return image.error();
    }
    if (!image.value()->info().logical) {
        return fail(ErrorCode::invalid_argument, "The EWF image holds sectors, not logical evidence");
    }
    auto nodes = parse_entries(image.value()->ltree());
    if (!nodes.ok()) {
        return nodes.error();
    }
    return std::unique_ptr<LogicalEvidence>(new LogicalEvidence(std::move(image.value()), std::move(nodes.value())));
}

/// Makes the Entry of a node; the id is the index of the node.
Entry LogicalEvidence::entry_of(usize index) const {
    const Node& n = nodes_[index];
    Entry e;
    e.name = n.name.empty() ? std::string("NoName") : n.name;
    e.folder = n.folder;
    e.hidden = (n.flags & kHiddenFlag) != 0;
    e.size = n.folder ? 0 : n.size;
    e.modified = date_of(n.times[2]);
    e.id = index;
    return e;
}

/// Gives the children of a folder entry.
Result<std::vector<Entry>> LogicalEvidence::list(const Entry& folder) const {
    if (folder.id >= nodes_.size() || !nodes_[static_cast<usize>(folder.id)].folder) {
        return fail(ErrorCode::invalid_argument, "The entry is not a folder of the logical evidence");
    }
    std::vector<Entry> out;
    for (const usize c : nodes_[static_cast<usize>(folder.id)].children) {
        out.push_back(entry_of(c));
    }
    return out;
}

/// Walks the path from the root, one name at a time.
Result<Entry> LogicalEvidence::find(std::string_view path) const {
    usize at = 0;
    usize pos = 0;
    while (pos < path.size()) {
        const usize end = std::min(path.find('/', pos), path.size());
        const auto part = path.substr(pos, end - pos);
        pos = end + 1;
        if (part.empty()) {
            continue;
        }
        bool found = false;
        for (const usize c : nodes_[at].children) {
            if (entry_of(c).name == part) {
                at = c;
                found = true;
                break;
            }
        }
        if (!found) {
            return fail(ErrorCode::not_found, std::string(path) + " is not in the logical evidence");
        }
    }
    return at == 0 ? root_ : entry_of(at);
}

/// Maps the file offset through the extents of the file into the media data.
Result<usize> LogicalEvidence::read(const Entry& file, u64 offset, std::span<u8> out) {
    if (file.id >= nodes_.size() || nodes_[static_cast<usize>(file.id)].folder) {
        return fail(ErrorCode::invalid_argument, "The entry is not a file of the logical evidence");
    }
    const Node& n = nodes_[static_cast<usize>(file.id)];
    if (offset >= n.size || out.empty()) {
        return usize{0};
    }
    const usize want = static_cast<usize>(std::min<u64>(out.size(), n.size - offset));
    if ((n.flags & kSparseFlag) != 0 && n.duplicate < 0) {
        // One byte fills the whole file.
        u8 fill = 0;
        if (!n.extents.empty()) {
            if (auto r = image_->read_media(n.extents.front().first, std::span<u8>(&fill, 1)); !r.ok()) {
                return r.error();
            }
        }
        std::fill_n(out.begin(), want, fill);
        return want;
    }
    std::vector<std::pair<u64, u64>> parts = n.extents;
    if (n.duplicate >= 0) {
        parts = {{static_cast<u64>(n.duplicate), n.size}};
    }
    if (parts.empty()) {
        return fail(ErrorCode::parse, "The file has no data in the logical evidence");
    }
    usize done = 0;
    u64 skip = offset;
    for (const auto& [media, len] : parts) {
        if (done == want) {
            break;
        }
        if (skip >= len) {
            skip -= len;
            continue;
        }
        const usize n_bytes = static_cast<usize>(std::min<u64>(len - skip, want - done));
        if (auto r = image_->read_media(media + skip, out.subspan(done, n_bytes)); !r.ok()) {
            return r.error();
        }
        done += n_bytes;
        skip = 0;
    }
    if (done < want) {
        return fail(ErrorCode::parse, "The extents of the file are shorter than its size");
    }
    return want;
}

/// Copies the facts of a node, with its path from the root.
Result<LogicalFileInfo> LogicalEvidence::file_info(const Entry& entry) const {
    if (entry.id >= nodes_.size()) {
        return fail(ErrorCode::invalid_argument, "The entry is not in the logical evidence");
    }
    const Node& n = nodes_[static_cast<usize>(entry.id)];
    LogicalFileInfo info;
    info.id = entry.id;
    info.folder = n.folder;
    info.size = n.folder ? 0 : n.size;
    info.flags = n.flags;
    info.created = n.times[0];
    info.accessed = n.times[1];
    info.written = n.times[2];
    info.changed = n.times[3];
    info.deleted = n.times[4];
    if (digest_from_hex<16>(n.md5)) {
        info.md5 = n.md5;
    }
    if (digest_from_hex<20>(n.sha1)) {
        info.sha1 = n.sha1;
    }
    std::vector<std::string> names;
    for (usize at = static_cast<usize>(entry.id); at != 0 && names.size() <= nodes_.size(); at = nodes_[at].parent) {
        names.push_back(entry_of(at).name);
    }
    for (auto it = names.rbegin(); it != names.rend(); ++it) {
        info.path += "/" + *it;
    }
    if (info.path.empty()) {
        info.path = "/";
    }
    return info;
}

/// Counts the nodes without the root.
usize LogicalEvidence::size() const noexcept {
    return nodes_.empty() ? 0 : nodes_.size() - 1;
}

/// Hashes the data of each file and compares it with its stored MD5; then checks the media data.
Result<LogicalVerifyReport> verify_logical(LogicalEvidence& evidence, const std::function<void(f64)>& progress,
                                           const std::atomic<bool>* cancel) {
    LogicalVerifyReport report;
    std::vector<Entry> todo{evidence.root()};
    std::vector<u8> buffer(1U << 20U);
    const usize total = std::max<usize>(1, evidence.size());
    usize seen = 0;
    while (!todo.empty()) {
        const Entry e = todo.back();
        todo.pop_back();
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The check was stopped");
        }
        if (e.folder) {
            auto items = evidence.list(e);
            if (!items.ok()) {
                return items.error();
            }
            todo.insert(todo.end(), items.value().rbegin(), items.value().rend());
            continue;
        }
        ++seen;
        ++report.files;
        auto info = evidence.file_info(e);
        if (!info.ok()) {
            return info.error();
        }
        cd::Md5 md5;
        bool good = true;
        for (u64 off = 0; off < e.size;) {
            auto n = evidence.read(e, off, buffer);
            if (!n.ok()) {
                report.failed.push_back(info.value().path + ": " + n.error().message);
                good = false;
                break;
            }
            if (n.value() == 0) {
                break;
            }
            md5.update(std::span<const u8>(buffer).first(n.value()));
            off += n.value();
        }
        if (good && !info.value().md5.empty()) {
            ++report.checked;
            if (to_hex(md5.finish()) != [&] {
                    std::string s = info.value().md5;
                    std::transform(s.begin(), s.end(), s.begin(),
                                   [](char c) { return static_cast<char>(c >= 'A' && c <= 'F' ? c - 'A' + 'a' : c); });
                    return s;
                }()) {
                report.mismatch.push_back(info.value().path);
            }
        }
        if (progress) {
            progress(0.5 * static_cast<f64>(seen) / static_cast<f64>(total));
        }
    }
    auto media = verify_ewf(
        evidence.image(),
        [&progress](f64 f) {
            if (progress) {
                progress(0.5 + 0.5 * f);
            }
        },
        cancel);
    if (!media.ok()) {
        return media.error();
    }
    report.media = std::move(media.value());
    return report;
}

/// Lists the folder depth first, with the folders and files of each level in name order.
Result<std::vector<LogicalSource>> logical_sources(const std::filesystem::path& folder) {
    std::error_code ec;
    if (!std::filesystem::is_directory(folder, ec)) {
        return fail(ErrorCode::not_found, "The folder " + path_to_utf8(folder) + " was not found");
    }
    std::vector<LogicalSource> out;
    const auto time_of = [](const std::filesystem::path& p) -> s64 {
        std::error_code e;
        const auto t = std::filesystem::last_write_time(p, e);
        if (e) {
            return 0;
        }
        // The clocks of files and of the system have the same rate; their difference now converts one to the other.
        const auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            t - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
        return std::chrono::duration_cast<std::chrono::seconds>(sys.time_since_epoch()).count();
    };
    std::string top = path_to_utf8(folder.filename());
    if (top.empty()) {
        top = path_to_utf8(folder.parent_path().filename());
    }
    if (top.empty()) {
        top = "root";
    }
    struct Item {
        std::filesystem::path disk;
        std::string path;
    };
    std::vector<Item> todo{{folder, top}};
    while (!todo.empty()) {
        Item item = std::move(todo.back());
        todo.pop_back();
        out.push_back({item.path, {}, true, time_of(item.disk)});
        std::vector<std::filesystem::directory_entry> entries;
        for (std::filesystem::directory_iterator it(item.disk, ec), end; !ec && it != end; it.increment(ec)) {
            entries.push_back(*it);
        }
        if (ec) {
            return fail(ErrorCode::io, "Cannot list " + path_to_utf8(item.disk) + ": " + ec.message());
        }
        std::sort(entries.begin(), entries.end(),
                  [](const auto& a, const auto& b) { return a.path().filename() < b.path().filename(); });
        std::vector<Item> folders;
        for (const auto& e : entries) {
            const auto name = path_to_utf8(e.path().filename());
            if (e.is_symlink(ec)) {
                continue;
            }
            if (e.is_directory(ec)) {
                folders.push_back({e.path(), item.path + "/" + name});
            } else if (e.is_regular_file(ec)) {
                out.push_back({item.path + "/" + name, e.path(), false, time_of(e.path())});
            }
        }
        todo.insert(todo.end(), folders.rbegin(), folders.rend());
    }
    return out;
}

namespace {

/// One node of the tree that write_logical() makes.
struct OutNode {
    std::string name;             ///< The name.
    bool folder{true};            ///< A folder.
    std::filesystem::path file;   ///< The file on the disk.
    s64 written{0};               ///< The modification time.
    std::vector<usize> children;  ///< The child nodes.
    u64 offset{0};                ///< The media offset of the data.
    u64 size{0};                  ///< The bytes of the data.
    std::string md5;              ///< The MD5 of the data.
};

/// Gives the text of the "entry" category: the root, then each node depth first.
void entry_lines(const std::vector<OutNode>& nodes, usize index, u64& id, s64 acquired, std::string& out) {
    const OutNode& n = nodes[index];
    out += "0\t" + std::to_string(n.children.size()) + "\n";
    const std::string t = n.written != 0 ? std::to_string(n.written) : std::string{};
    if (index == 0) {
        // p n id opr src sub cid cr ac wr mo dl aq ha ls du lo po be
        out += "1\t\t\t" + std::to_string(kFolderFlag) + "\t\t\t\t\t\t\t\t\t\t\t\t\t-1\t-1\t\n";
    } else {
        ++id;
        std::string be;
        if (!n.folder && n.size > 0) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "1 %llx %llx", static_cast<unsigned long long>(n.offset),
                          static_cast<unsigned long long>(n.size));
            be = buf;
        }
        out += std::string(n.folder ? "1" : "") + "\t" + n.name + "\t" + std::to_string(id) + "\t" +
               std::to_string(n.folder ? kFolderFlag : 0U) + "\t1\t1\t0\t" + t + "\t" + t + "\t" + t + "\t" + t +
               "\t\t" + std::to_string(acquired) + "\t" + (n.folder ? std::string{} : n.md5) + "\t" +
               std::to_string(n.folder ? 0 : n.size) + "\t\t-1\t-1\t" + be + "\n";
    }
    for (const usize c : n.children) {
        entry_lines(nodes, c, id, acquired, out);
    }
}

}  // namespace

/// Builds the tree, writes the data of the files one after the other into the chunks, then the ltree section.
Result<EwfWriteReport> write_logical(const std::filesystem::path& first, const std::vector<LogicalSource>& sources,
                                     const LogicalWriteOptions& options, const std::function<void(f64)>& progress,
                                     const std::atomic<bool>* cancel) {
    if (options.segment_bytes < (1U << 20U)) {
        return fail(ErrorCode::invalid_argument, "A segment file must be at least 1 MiB");
    }
    std::vector<OutNode> nodes(1);
    std::map<std::string, usize> by_path{{"", 0}};
    u64 total = 0;
    for (const auto& s : sources) {
        std::vector<std::string> parts;
        usize p = 0;
        while (p <= s.path.size()) {
            const usize q = std::min(s.path.find('/', p), s.path.size());
            const auto part = s.path.substr(p, q - p);
            if (part == "." || part == ".." || part.find('\t') != std::string::npos ||
                part.find('\n') != std::string::npos) {
                return fail(ErrorCode::invalid_argument, "The path " + s.path + " is not permitted");
            }
            if (!part.empty()) {
                parts.push_back(part);
            }
            p = q + 1;
        }
        if (parts.empty()) {
            return fail(ErrorCode::invalid_argument, "A logical evidence entry has an empty path");
        }
        usize parent = 0;
        std::string key;
        for (usize i = 0; i < parts.size(); ++i) {
            key += "/" + parts[i];
            const bool last = i + 1 == parts.size();
            auto it = by_path.find(key);
            if (it == by_path.end()) {
                OutNode n;
                n.name = parts[i];
                n.folder = !last || s.folder;
                if (last) {
                    n.file = s.file;
                    n.written = s.written;
                }
                nodes.push_back(n);
                nodes[parent].children.push_back(nodes.size() - 1);
                it = by_path.emplace(key, nodes.size() - 1).first;
            } else if (last) {
                nodes[it->second].written = s.written;
            }
            if (!last && !nodes[it->second].folder) {
                return fail(ErrorCode::invalid_argument, "The path " + s.path + " goes through a file");
            }
            parent = it->second;
        }
        if (!s.folder) {
            std::error_code ec;
            const auto size = std::filesystem::file_size(s.file, ec);
            if (ec) {
                return fail(ErrorCode::not_found, "Cannot read " + path_to_utf8(s.file));
            }
            total += size;
        }
    }

    ewf::WriterSetup setup;
    setup.version = 1;
    setup.logical = true;
    setup.compression = options.compression;
    setup.segment_bytes = options.segment_bytes;
    setup.media = EwfMedia::logical;
    setup.physical = false;
    setup.info = options.info;
    setup.bytes_per_sector = 512;
    setup.sectors_per_chunk = 64;
    const usize chunk_bytes = 32768;
    setup.sectors = (total + 511) / 512;
    setup.chunks = (total + chunk_bytes - 1) / chunk_bytes;
    auto stem = first;
    stem.replace_extension();
    ewf::Writer writer(stem, setup);
    if (auto r = writer.start(); !r.ok()) {
        return r.error();
    }
    cd::Md5 all_md5;
    Sha1 all_sha1;
    std::vector<u8> chunk;
    chunk.reserve(chunk_bytes);
    std::vector<u8> buffer(1U << 20U);
    u64 media = 0;
    EwfWriteReport report;
    for (auto& n : nodes) {
        if (n.folder) {
            continue;
        }
        std::ifstream in(n.file, std::ios::binary);
        if (!in) {
            return fail(ErrorCode::not_found, "Cannot read " + path_to_utf8(n.file));
        }
        n.offset = media;
        cd::Md5 md5;
        while (true) {
            if (cancel != nullptr && cancel->load()) {
                return fail(ErrorCode::conflict, "The write was stopped");
            }
            in.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
            const auto got = static_cast<usize>(in.gcount());
            if (got == 0) {
                break;
            }
            const auto part = std::span<const u8>(buffer).first(got);
            md5.update(part);
            all_md5.update(part);
            all_sha1.update(part);
            for (usize at = 0; at < got;) {
                const usize take = std::min(got - at, chunk_bytes - chunk.size());
                chunk.insert(chunk.end(), part.begin() + static_cast<std::ptrdiff_t>(at),
                             part.begin() + static_cast<std::ptrdiff_t>(at + take));
                at += take;
                if (chunk.size() == chunk_bytes) {
                    if (auto r = writer.add_chunk(chunk); !r.ok()) {
                        return r.error();
                    }
                    ++report.chunks;
                    chunk.clear();
                }
            }
            media += got;
            n.size += got;
            if (progress && total > 0) {
                progress(0.98 * static_cast<f64>(media) / static_cast<f64>(total));
            }
        }
        if (in.bad()) {
            return fail(ErrorCode::io, "Cannot read " + path_to_utf8(n.file));
        }
        n.md5 = to_hex(md5.finish());
    }
    if (media != total) {
        return fail(ErrorCode::io, "A file changed while it was read");
    }
    if (!chunk.empty()) {
        if (auto r = writer.add_chunk(chunk); !r.ok()) {
            return r.error();
        }
        ++report.chunks;
    }
    report.media_bytes = media;
    report.md5 = all_md5.finish();
    report.sha1 = all_sha1.finish();

    // The ltree text: five categories, each followed by an empty line.
    const s64 acquired = parse_int(options.info.acquired, now_seconds());
    std::string text = "5\nrec\ntb\tcl\n" + std::to_string(media) + "\t1\n\n";
    // The root of the permissions needs the type 10 (a permissions group): libewf refuses an empty type.
    text += "perm\n0\t1\np\tn\ts\tpr\tnta\tnti\n0\t0\n1\t\t\t10\t\t\n\n";
    text += "srce\n1\t1\np\tn\tid\tev\ttb\tlo\tpo\tah\tgu\taq\n0\t1\n\t\t\t\t\t-1\t-1\t\t\t\n0\t0\n\t\t1\t" +
            options.info.evidence_number + "\t" + std::to_string(media) + "\t-1\t-1\t\t0\t" + std::to_string(acquired) +
            "\n\n";
    text += "sub\n1\t1\np\tn\tid\tnu\tco\tgu\n0\t1\n\t\t\t\t\t\n0\t0\n\t\t1\t\t\t\n\n";
    text += "entry\n" + std::to_string(nodes.size() - 1) +
            "\t1\np\tn\tid\topr\tsrc\tsub\tcid\tcr\tac\twr\tmo\tdl\taq\tha\tls\tdu\tlo\tpo\tbe\n";
    u64 id = 0;
    entry_lines(nodes, 0, id, acquired, text);
    text += "\n";
    const auto utf16 = utf8_to_utf16le(text);
    std::vector<u8> ltree(48 + utf16.size());
    cd::Md5 tree_md5;
    tree_md5.update(utf16);
    const auto digest = tree_md5.finish();
    std::copy(digest.begin(), digest.end(), ltree.begin());
    put64(ltree.data() + 16, utf16.size());
    put32(ltree.data() + 24, adler32(std::span<const u8>(ltree).first(48)));
    std::copy(utf16.begin(), utf16.end(), ltree.begin() + 48);
    auto files = writer.finish(report.md5, report.sha1, ltree);
    if (!files.ok()) {
        return files.error();
    }
    report.files = std::move(files.value());
    if (progress) {
        progress(1.0);
    }
    return report;
}

}  // namespace dc::fs
