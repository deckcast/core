// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs_jobs/data_build.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs_jobs/host_tree.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <ios>
#include <map>
#include <memory>
#include <utility>

namespace dc::fs_jobs {

namespace {

/// The names of the sets of file systems, in the order of FileSystems.
constexpr std::array<std::pair<FileSystems, std::string_view>, 5> kSystemNames{{
    {FileSystems::iso9660, "iso"},
    {FileSystems::iso9660_joliet, "iso+joliet"},
    {FileSystems::iso9660_joliet_udf, "iso+joliet+udf"},
    {FileSystems::iso9660_udf, "iso+udf"},
    {FileSystems::udf, "udf"},
}};

/// The texts of the UDF revisions.
constexpr std::array<std::pair<fs::UdfRevision, std::string_view>, 6> kRevisions{{
    {fs::UdfRevision::r1_02, "1.02"},
    {fs::UdfRevision::r1_50, "1.50"},
    {fs::UdfRevision::r2_00, "2.00"},
    {fs::UdfRevision::r2_01, "2.01"},
    {fs::UdfRevision::r2_50, "2.50"},
    {fs::UdfRevision::r2_60, "2.60"},
}};

/// One file of the image and its source.
struct SourceFile {
    std::string path;            ///< The path in the image, with a "/" at the start.
    std::filesystem::path disk;  ///< The file on the disk.
    u64 size{0};                 ///< The size in bytes.
};

/// The files and folders that the walk found.
struct Tree {
    std::vector<std::pair<std::string, std::filesystem::path>> folders;  ///< Each folder: image path and disk path.
    std::vector<SourceFile> files;                                       ///< Each file, in order.
    u64 bytes{0};                                                        ///< The sum of the file sizes.
};

/// Adds a file or a folder and, for a folder, all that it holds, sorted by name. Links and other kinds of
/// entries are not added.
Result<void> walk(const std::filesystem::path& disk, const std::string& image_path, Tree& tree) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(disk, ec);
    if (ec) {
        return Error{ErrorCode::not_found, disk.string() + " does not exist."};
    }
    if (std::filesystem::is_regular_file(status)) {
        const u64 size = std::filesystem::file_size(disk, ec);
        if (ec) {
            return Error{ErrorCode::io, "Cannot read the size of " + disk.string() + "."};
        }
        tree.files.push_back({image_path, disk, size});
        tree.bytes += size;
        return {};
    }
    if (!std::filesystem::is_directory(status)) {
        return {};
    }
    if (!image_path.empty()) {
        tree.folders.emplace_back(image_path, disk);
    }
    const auto children = sorted_entries(disk);
    if (!children.ok()) {
        return children.error();
    }
    for (const auto& child : children.value()) {
        if (auto ok = walk(child, image_path + "/" + path_to_utf8(child.filename()), tree); !ok.ok()) {
            return ok;
        }
    }
    return {};
}

/// Puts the play number in front of each file name. The files of each folder get numbers in natural name order;
/// with keep_root_order, the files of the root folder keep the order of the tree (the order of the sources).
void number_files(Tree& tree, bool keep_root_order) {
    std::map<std::string, std::vector<usize>> folders;
    for (usize i = 0; i < tree.files.size(); ++i) {
        const std::string& path = tree.files[i].path;
        folders[path.substr(0, path.rfind('/'))].push_back(i);
    }
    const auto name_of = [&](usize i) {
        const std::string& path = tree.files[i].path;
        return std::string_view(path).substr(path.rfind('/') + 1);
    };
    for (auto& [folder, files] : folders) {
        if (!folder.empty() || !keep_root_order) {
            std::stable_sort(files.begin(), files.end(),
                             [&](usize a, usize b) { return natural_less(name_of(a), name_of(b)); });
        }
        for (usize k = 0; k < files.size(); ++k) {
            tree.files[files[k]].path = folder + "/" + numbered_name(name_of(files[k]), k, files.size());
        }
    }
}

}  // namespace

/// Sets the file systems, the level, the numbers and the check, and removes the boot settings.
void apply_mp3_disc_preset(DataBuildSettings& settings) {
    settings.systems = FileSystems::iso9660_joliet;
    settings.iso_level = 1;
    settings.number_files = true;
    settings.check_mp3 = true;
    settings.boot.clear();
    settings.hybrid = false;
    settings.hybrid_code.clear();
}

/// Looks the name up in the table.
std::string_view file_systems_name(FileSystems systems) noexcept {
    for (const auto& [value, name] : kSystemNames) {
        if (value == systems) {
            return name;
        }
    }
    return "iso+udf";
}

/// Looks the name up in the table.
Result<FileSystems> parse_file_systems(std::string_view name) {
    for (const auto& [value, text] : kSystemNames) {
        if (text == name) {
            return value;
        }
    }
    return Error{ErrorCode::invalid_argument,
                 "The file systems must be iso, iso+joliet, iso+joliet+udf, iso+udf or udf"};
}

/// Looks the text up in the table.
Result<fs::UdfRevision> parse_udf_revision(std::string_view text) {
    for (const auto& [value, name] : kRevisions) {
        if (name == text) {
            return value;
        }
    }
    return Error{ErrorCode::invalid_argument, "The UDF revision must be 1.02, 1.50, 2.00, 2.01, 2.50 or 2.60"};
}

/// Looks the text up.
Result<fs::BootEmulation> parse_boot_emulation(std::string_view text) {
    if (text == "none") {
        return fs::BootEmulation::none;
    }
    if (text == "1.2") {
        return fs::BootEmulation::floppy_1_2;
    }
    if (text == "1.44") {
        return fs::BootEmulation::floppy_1_44;
    }
    if (text == "2.88") {
        return fs::BootEmulation::floppy_2_88;
    }
    if (text == "hd") {
        return fs::BootEmulation::hard_disk;
    }
    return Error{ErrorCode::invalid_argument, "The boot emulation must be none, 1.2, 1.44, 2.88 or hd"};
}

/// Reads the numbers at their places, checks each range, and takes the offset of the local time zone now.
Result<fs::DateTime> parse_header_date(std::string_view text) {
    if (text.empty()) {
        return fs::DateTime{};
    }
    const auto bad = [&] {
        return Error{
            ErrorCode::invalid_argument,
            "The date \"" + std::string(text) + "\" must be YYYY-MM-DD, YYYY-MM-DD HH:MM or YYYY-MM-DD HH:MM:SS."};
    };
    if (text.size() != 10 && text.size() != 16 && text.size() != 19) {
        return bad();
    }
    const auto number = [&](usize at, usize digits, int& out) {
        out = 0;
        for (usize i = at; i < at + digits; ++i) {
            if (text[i] < '0' || text[i] > '9') {
                return false;
            }
            out = out * 10 + (text[i] - '0');
        }
        return true;
    };
    fs::DateTime d;
    bool ok = number(0, 4, d.year) && text[4] == '-' && number(5, 2, d.month) && text[7] == '-' && number(8, 2, d.day);
    if (ok && text.size() >= 16) {
        ok = text[10] == ' ' && number(11, 2, d.hour) && text[13] == ':' && number(14, 2, d.minute);
    }
    if (ok && text.size() == 19) {
        ok = text[16] == ':' && number(17, 2, d.second);
    }
    if (!ok || d.year < 1900 || d.year > 2155 || d.month < 1 || d.month > 12 || d.day < 1 || d.day > 31 ||
        d.hour > 23 || d.minute > 59 || d.second > 59) {
        return bad();
    }
    d.utc_offset_min = fs::now_local().utc_offset_min;
    return d;
}

/// Writes the fields with zeros in front.
std::string header_date_text(const fs::DateTime& date) {
    if (!date.valid()) {
        return {};
    }
    char text[32];
    std::snprintf(text, sizeof text, "%04d-%02d-%02d %02d:%02d:%02d", date.year, date.month, date.day, date.hour,
                  date.minute, date.second);
    return text;
}

namespace {

/// A builder with all files and folders, its options, and the facts of the plan.
struct Prepared {
    std::unique_ptr<fs::IsoBuilder> builder;  ///< The builder.
    fs::IsoBuildOptions options;              ///< The options of the build.
    std::filesystem::path output;             ///< The image file.
    DataBuildReport report;                   ///< The facts of the plan.
};

/// Walks the sources, numbers the files and checks them for MP3 players when the settings say so, adds each folder
/// and file to the builder with its date, and plans the image. The reader of each file counts the bytes for the
/// progress and checks the cancel flag.
Result<Prepared> prepare(const DataBuildSettings& settings, const JobControl& control) {
    if (settings.sources.empty()) {
        return Error{ErrorCode::invalid_argument, "Give at least one file or folder for the image."};
    }
    if (settings.iso_level < 1 || settings.iso_level > 3) {
        return Error{ErrorCode::invalid_argument, "The ISO 9660 level must be 1, 2 or 3."};
    }
    std::error_code ec;

    // The files and folders: one folder alone gives its contents to the root folder.
    Tree tree;
    const bool one_folder = settings.sources.size() == 1 && std::filesystem::is_directory(settings.sources[0], ec);
    for (const auto& given : settings.sources) {
        const std::filesystem::path source = given.has_filename() ? given : given.parent_path();
        const std::string name = one_folder ? std::string() : "/" + path_to_utf8(source.filename());
        if (!std::filesystem::exists(source, ec)) {
            return Error{ErrorCode::not_found, source.string() + " does not exist."};
        }
        if (auto ok = walk(source, name, tree); !ok.ok()) {
            return ok.error();
        }
    }

    if (settings.number_files) {
        number_files(tree, !one_folder);
    }

    Prepared prepared;
    if (settings.check_mp3) {
        std::vector<std::string> folders;
        folders.reserve(tree.folders.size());
        for (const auto& [path, disk] : tree.folders) {
            folders.push_back(path);
        }
        std::vector<std::pair<std::string, std::filesystem::path>> files;
        files.reserve(tree.files.size());
        for (const SourceFile& f : tree.files) {
            files.emplace_back(f.path, f.disk);
        }
        prepared.report.mp3 = check_mp3_disc(folders, files);
    }
    prepared.builder = std::make_unique<fs::IsoBuilder>();
    fs::IsoBuilder& builder = *prepared.builder;
    for (const auto& [path, disk] : tree.folders) {
        if (auto ok = builder.add_folder(path, file_date(disk)); !ok.ok()) {
            return ok.error();
        }
    }
    auto done = std::make_shared<u64>(0);
    const u64 total = std::max<u64>(tree.bytes, 1);
    for (const SourceFile& f : tree.files) {
        fs::FileReader read = fs::file_reader(f.disk);
        fs::FileReader counted = [read, done, total, control](u64 offset, std::span<u8> out) -> Result<void> {
            if (control.cancelled()) {
                return Error{ErrorCode::conflict, "The build was cancelled."};
            }
            if (auto ok = read(offset, out); !ok.ok()) {
                return ok;
            }
            *done += out.size();
            control.report(*done, total);
            return {};
        };
        if (auto ok = builder.add_file(f.path, f.size, file_date(f.disk), std::move(counted)); !ok.ok()) {
            return ok.error();
        }
    }

    // A new session keeps the files of the last session. The files of the sources come first, so they replace the
    // old files with the same path.
    if (settings.previous != nullptr) {
        if (settings.systems == FileSystems::udf || settings.systems == FileSystems::iso9660_udf ||
            settings.systems == FileSystems::iso9660_joliet_udf) {
            return Error{ErrorCode::unsupported, "A new session can have ISO 9660 and Joliet, but not UDF."};
        }
        if (settings.hybrid || !settings.hybrid_code.empty()) {
            return Error{ErrorCode::invalid_argument, "A new session cannot have a hybrid partition table."};
        }
        auto imported = fs::import_session(*settings.previous, builder);
        if (!imported.ok()) {
            return imported.error();
        }
        prepared.report.kept_files = imported.value().files;
        prepared.report.kept_folders = imported.value().folders;
        prepared.report.replaced = imported.value().replaced;
    }

    // The volume header and the file systems.
    std::string label = settings.label;
    if (label.empty() && settings.previous != nullptr) {
        label = settings.previous->info().label;
    }
    if (label.empty()) {
        label = one_folder ? path_to_utf8(settings.sources[0].filename()) : "DATA";
        if (label.empty()) {
            label = path_to_utf8(settings.sources[0].parent_path().filename());
        }
    }
    fs::IsoBuildOptions& options = prepared.options;
    options.header = fs::default_header(settings.program, label, fs::now_local());
    const HeaderFields& fields = settings.header;
    const auto keep = [](std::string& field, const std::string& text) {
        if (!text.empty()) {
            field = text;
        }
    };
    keep(options.header.system, fields.system);
    keep(options.header.volume_set, fields.volume_set);
    keep(options.header.publisher, fields.publisher);
    keep(options.header.preparer, fields.preparer);
    keep(options.header.application, fields.application);
    keep(options.header.copyright_file, fields.copyright_file);
    keep(options.header.abstract_file, fields.abstract_file);
    keep(options.header.bibliographic_file, fields.bibliographic_file);
    for (const auto& [field, date] :
         {std::pair{&options.header.created, &fields.created}, std::pair{&options.header.modified, &fields.modified},
          std::pair{&options.header.expires, &fields.expires},
          std::pair{&options.header.effective, &fields.effective}}) {
        if (date->valid()) {
            *field = *date;
        }
    }
    options.level = settings.iso_level;
    if (settings.previous != nullptr) {
        options.session_start = settings.session_start;
        prepared.report.session_start = settings.session_start;
    }
    options.iso9660 = settings.systems != FileSystems::udf;
    options.joliet =
        settings.systems == FileSystems::iso9660_joliet || settings.systems == FileSystems::iso9660_joliet_udf;
    const bool udf = settings.systems == FileSystems::iso9660_joliet_udf ||
                     settings.systems == FileSystems::iso9660_udf || settings.systems == FileSystems::udf;
    options.udf = udf ? settings.udf : fs::UdfRevision::none;
    for (const BootImage& image : settings.boot) {
        fs::BootEntry e;
        e.platform = image.platform;
        e.emulation = image.emulation;
        e.load_segment = image.load_segment;
        e.sectors = image.sectors;
        e.id = image.id;
        e.info_table = image.info_table;
        e.size = std::filesystem::file_size(image.file, ec);
        if (ec) {
            return Error{ErrorCode::not_found, "The boot image " + image.file.string() + " does not exist."};
        }
        e.read = fs::file_reader(image.file);
        options.boot.push_back(std::move(e));
    }
    options.hybrid = settings.hybrid || !settings.hybrid_code.empty();
    if (!settings.hybrid_code.empty()) {
        const u64 size = std::filesystem::file_size(settings.hybrid_code, ec);
        if (ec) {
            return Error{ErrorCode::not_found,
                         "The hybrid boot code " + settings.hybrid_code.string() + " does not exist."};
        }
        if (size < 432 || size > 512) {
            return Error{ErrorCode::invalid_argument, "The hybrid boot code must have 432 to 512 bytes."};
        }
        options.hybrid_code.resize(static_cast<usize>(size));
        std::ifstream in(settings.hybrid_code, std::ios::binary);
        if (!in.read(reinterpret_cast<char*>(options.hybrid_code.data()),
                     static_cast<std::streamsize>(options.hybrid_code.size()))) {
            return Error{ErrorCode::io, "The hybrid boot code " + settings.hybrid_code.string() + " does not read."};
        }
    }
    auto plan = builder.plan(options);
    if (!plan.ok()) {
        return plan.error();
    }

    // The image file: a folder gets the label as the file name, without the characters that file names cannot have.
    std::filesystem::path output = settings.output;
    if (std::filesystem::is_directory(output, ec)) {
        std::string name = label;
        for (char& c : name) {
            if (std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos || static_cast<u8>(c) < 0x20) {
                c = '_';
            }
        }
        output /= path_from_utf8(name + (settings.systems == FileSystems::udf ? ".udf" : ".iso"));
    }
    prepared.output = output;
    prepared.report.image = output;
    prepared.report.label = label;
    prepared.report.sectors = plan.value().blocks;
    prepared.report.files = plan.value().files;
    prepared.report.folders = plan.value().folders;
    prepared.report.bytes = tree.bytes;
    return prepared;
}

}  // namespace

/// Plans the image without writing it.
Result<DataBuildReport> plan_data_image(const DataBuildSettings& settings) {
    auto prepared = prepare(settings, JobControl{});
    if (!prepared.ok()) {
        return prepared.error();
    }
    return prepared.value().report;
}

/// Prepares the builder, then writes the image through a file sink.
Result<DataBuildReport> DataBuildJob::execute(const JobControl& control) {
    auto ready = prepare(settings_, control);
    if (!ready.ok()) {
        return ready.error();
    }
    Prepared& prepared = ready.value();
    std::error_code ec;
    if (std::filesystem::exists(prepared.output, ec) && !settings_.overwrite) {
        return Error{ErrorCode::conflict, prepared.output.string() + " exists. Use overwrite to replace it."};
    }
    auto part = outputs().add(prepared.output, settings_.overwrite);
    if (!part.ok()) {
        return part.error();
    }
    auto sink = fs::FileSink::create(part.value(), 2048);
    if (!sink.ok()) {
        return sink.error();
    }
    auto result = prepared.builder->build(*sink.value(), prepared.options);
    if (!result.ok()) {
        return result.error();
    }
    DataBuildReport report = prepared.report;
    report.sectors = result.value().blocks;
    return report;
}

}  // namespace dc::fs_jobs
