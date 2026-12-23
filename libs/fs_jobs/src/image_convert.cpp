// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/fs/alcohol.hpp>
#include <deckcast/fs/bin_cue.hpp>
#include <deckcast/fs/clonecd.hpp>
#include <deckcast/fs/discjuggler.hpp>
#include <deckcast/fs/dmg.hpp>
#include <deckcast/fs/isobuster.hpp>
#include <deckcast/fs/nero.hpp>
#include <deckcast/fs/packed_image.hpp>
#include <deckcast/fs/virtual_disk.hpp>
#include <deckcast/fs_jobs/image_convert.hpp>

#include <algorithm>
#include <atomic>
#include <functional>
#include <system_error>

namespace dc::fs_jobs {

namespace {

struct OutputInfo;

/// Writes the main file (and its companion files) of one container.
using OutputWriter = Result<void> (*)(const OutputInfo& info, const std::filesystem::path& main, fs::DiscImage& image,
                                      const ImageConvertSettings& settings, const std::function<void(f64)>& progress,
                                      const std::atomic<bool>* cancel);

/// The sentences for the parts of a disc that a container has no place for. Null: the container keeps the part.
struct LossTexts {
    const char* subchannel{nullptr};  ///< The sub-channel.
    const char* catalog{nullptr};     ///< The catalogue number.
    const char* isrc{nullptr};        ///< The ISRC codes.
    const char* indexes{nullptr};     ///< Index 2 and higher.
    const char* cd_text{nullptr};     ///< The CD-TEXT.
};

/// The facts of one container: its key, its name, its extension, its writer, and what it can hold.
struct OutputInfo {
    ImageOutput output{ImageOutput::bin_cue};     ///< The container.
    const char* key{nullptr};                     ///< The key for the command line, for example "bin-cue".
    const char* name{nullptr};                    ///< The name for people.
    const char* extension{nullptr};               ///< The extension of the main file, with the dot.
    OutputWriter write{nullptr};                  ///< The writer of the container.
    bool user_data_only{false};                   ///< It holds only the user data of one data track.
    std::array<const char*, 2> companions{};      ///< The extensions of the other files that it writes, or null.
    LossTexts losses{};                           ///< What a container of raw sectors does not keep.
    std::optional<fs::DmgCompression> dmg{};      ///< The chunk compression of a DMG container.
    std::optional<fs::PackedFormat> packed{};     ///< The format of a compressed ISO container.
    std::optional<fs::VirtualDiskFormat> disk{};  ///< The format of a virtual disk container.
};

/// A writer of core that takes only the image, the progress and the cancel flag.
using PlainWriter = Result<void> (*)(const std::filesystem::path&, fs::DiscImage&, const std::function<void(f64)>&,
                                     const std::atomic<bool>*);

/// Calls a plain writer with the main file, the image, the progress and the cancel flag.
template <PlainWriter Write>
Result<void> write_plain(const OutputInfo& /*info*/, const std::filesystem::path& main, fs::DiscImage& image,
                         const ImageConvertSettings& /*settings*/, const std::function<void(f64)>& progress,
                         const std::atomic<bool>* cancel) {
    return Write(main, image, progress, cancel);
}

/// Writes an IsoBuster image (IBP and IBQ) with the default options.
Result<void> write_isobuster(const OutputInfo& /*info*/, const std::filesystem::path& main, fs::DiscImage& image,
                             const ImageConvertSettings& /*settings*/, const std::function<void(f64)>& progress,
                             const std::atomic<bool>* cancel) {
    return fs::write_ibp(main, image, {}, progress, cancel);
}

/// Writes a DMG file with the compression of the container and the password of the settings.
Result<void> write_dmg_image(const OutputInfo& info, const std::filesystem::path& main, fs::DiscImage& image,
                             const ImageConvertSettings& settings, const std::function<void(f64)>& progress,
                             const std::atomic<bool>* cancel) {
    fs::DmgOptions options;
    options.compression = *info.dmg;
    options.password = settings.output_password;
    options.key_bits = settings.output_key_bits;
    return fs::write_dmg(main, image, options, progress, cancel);
}

/// Writes a compressed ISO in the format of the container.
Result<void> write_packed(const OutputInfo& info, const std::filesystem::path& main, fs::DiscImage& image,
                          const ImageConvertSettings& /*settings*/, const std::function<void(f64)>& progress,
                          const std::atomic<bool>* cancel) {
    fs::PackOptions options;
    options.format = *info.packed;
    return fs::write_packed_image(main, image, options, progress, cancel);
}

/// Writes a virtual disk in the format of the container.
Result<void> write_disk(const OutputInfo& info, const std::filesystem::path& main, fs::DiscImage& image,
                        const ImageConvertSettings& /*settings*/, const std::function<void(f64)>& progress,
                        const std::atomic<bool>* cancel) {
    fs::VirtualDiskOptions options;
    options.format = *info.disk;
    return fs::write_virtual_disk(main, image, options, progress, cancel);
}

/// The facts of all containers, in the order of the enumeration. Add a container here, not in a switch statement.
constexpr std::array<OutputInfo, 25> kOutputs{{
    OutputInfo{.output = ImageOutput::bin_cue,
               .key = "bin-cue",
               .name = "BIN/CUE (BIN and CUE)",
               .extension = ".cue",
               .write = write_plain<fs::write_bin_cue>,
               .companions = {".bin", nullptr},
               .losses = {.subchannel = "The sub-channel is not kept: a BIN file has no place for it.",
                          .cd_text = "The CD-TEXT is not kept: the CUE sheet has no place for its packs."}},
    OutputInfo{.output = ImageOutput::clonecd,
               .key = "ccd",
               .name = "CloneCD (CCD, IMG, SUB)",
               .extension = ".ccd",
               .write = write_plain<fs::write_clonecd>,
               .companions = {".img", ".sub"}},
    OutputInfo{.output = ImageOutput::alcohol,
               .key = "mds",
               .name = "Alcohol 120% (MDS, MDF)",
               .extension = ".mds",
               .write = write_plain<fs::write_alcohol>,
               .companions = {".mdf", nullptr},
               .losses = {.catalog = "The catalogue number is not kept: an MDS file has no place for it.",
                          .isrc = "The ISRC codes are not kept: an MDS file has no place for them.",
                          .indexes = "Index 2 and higher are not kept: an MDS file has no place for them.",
                          .cd_text = "The CD-TEXT is not kept: an MDS file has no place for it."}},
    OutputInfo{.output = ImageOutput::nero,
               .key = "nrg",
               .name = "Nero (NRG)",
               .extension = ".nrg",
               .write = write_plain<fs::write_nero>},
    OutputInfo{.output = ImageOutput::iso,
               .key = "iso",
               .name = "ISO (first data track)",
               .extension = ".iso",
               .write = write_plain<fs::write_user_data_image>,
               .user_data_only = true},
    OutputInfo{.output = ImageOutput::toast,
               .key = "toast",
               .name = "Roxio Toast (first data track)",
               .extension = ".toast",
               .write = write_plain<fs::write_user_data_image>,
               .user_data_only = true},
    OutputInfo{.output = ImageOutput::cdr,
               .key = "cdr",
               .name = "Apple CD/DVD master (CDR)",
               .extension = ".cdr",
               .write = write_plain<fs::write_user_data_image>,
               .user_data_only = true},
    OutputInfo{.output = ImageOutput::dmg,
               .key = "dmg",
               .name = "Apple disk image, compressed (DMG)",
               .extension = ".dmg",
               .write = write_dmg_image,
               .user_data_only = true,
               .dmg = fs::DmgCompression::zlib},
    OutputInfo{.output = ImageOutput::dmg_raw,
               .key = "dmg-raw",
               .name = "Apple disk image, not compressed (DMG)",
               .extension = ".dmg",
               .write = write_dmg_image,
               .user_data_only = true,
               .dmg = fs::DmgCompression::raw},
    OutputInfo{.output = ImageOutput::discjuggler,
               .key = "cdi",
               .name = "DiscJuggler (CDI)",
               .extension = ".cdi",
               .write = write_plain<fs::write_discjuggler>,
               .losses = {.subchannel = "The sub-channel is not kept: the CDI writer stores 2352-byte sectors.",
                          .catalog = "The catalogue number is not kept: a CDI file has no place for it.",
                          .isrc = "The ISRC codes are not kept: a CDI file has no place for them.",
                          .indexes = "Index 2 and higher are not kept: a CDI file has no place for them.",
                          .cd_text = "The CD-TEXT is not kept: the CDI writer does not write it."}},
    OutputInfo{.output = ImageOutput::dmg_bzip2,
               .key = "dmg-bzip2",
               .name = "Apple disk image, bzip2 (DMG)",
               .extension = ".dmg",
               .write = write_dmg_image,
               .user_data_only = true,
               .dmg = fs::DmgCompression::bzip2},
    OutputInfo{.output = ImageOutput::dmg_lzfse,
               .key = "dmg-lzfse",
               .name = "Apple disk image, LZFSE (DMG, macOS 10.11+)",
               .extension = ".dmg",
               .write = write_dmg_image,
               .user_data_only = true,
               .dmg = fs::DmgCompression::lzfse},
    OutputInfo{.output = ImageOutput::dmg_lzma,
               .key = "dmg-lzma",
               .name = "Apple disk image, LZMA (DMG, macOS 10.15+)",
               .extension = ".dmg",
               .write = write_dmg_image,
               .user_data_only = true,
               .dmg = fs::DmgCompression::lzma},
    OutputInfo{.output = ImageOutput::cso,
               .key = "cso",
               .name = "Compressed ISO (CSO)",
               .extension = ".cso",
               .write = write_packed,
               .user_data_only = true,
               .packed = fs::PackedFormat::cso},
    OutputInfo{.output = ImageOutput::zso,
               .key = "zso",
               .name = "Compressed ISO, LZ4 (ZSO)",
               .extension = ".zso",
               .write = write_packed,
               .user_data_only = true,
               .packed = fs::PackedFormat::zso},
    OutputInfo{.output = ImageOutput::dax,
               .key = "dax",
               .name = "Compressed ISO (DAX)",
               .extension = ".dax",
               .write = write_packed,
               .user_data_only = true,
               .packed = fs::PackedFormat::dax},
    OutputInfo{.output = ImageOutput::gzip,
               .key = "gz",
               .name = "ISO in gzip (GZ)",
               .extension = ".gz",
               .write = write_packed,
               .user_data_only = true,
               .packed = fs::PackedFormat::gzip},
    OutputInfo{.output = ImageOutput::bzip2,
               .key = "bz2",
               .name = "ISO in bzip2 (BZ2)",
               .extension = ".bz2",
               .write = write_packed,
               .user_data_only = true,
               .packed = fs::PackedFormat::bzip2},
    OutputInfo{.output = ImageOutput::zip,
               .key = "zip",
               .name = "ISO in a ZIP archive (ZIP)",
               .extension = ".zip",
               .write = write_packed,
               .user_data_only = true,
               .packed = fs::PackedFormat::zip},
    OutputInfo{.output = ImageOutput::vhd,
               .key = "vhd",
               .name = "Virtual PC disk (VHD)",
               .extension = ".vhd",
               .write = write_disk,
               .user_data_only = true,
               .disk = fs::VirtualDiskFormat::vhd},
    OutputInfo{.output = ImageOutput::vhdx,
               .key = "vhdx",
               .name = "Hyper-V disk (VHDX)",
               .extension = ".vhdx",
               .write = write_disk,
               .user_data_only = true,
               .disk = fs::VirtualDiskFormat::vhdx},
    OutputInfo{.output = ImageOutput::vmdk,
               .key = "vmdk",
               .name = "VMware disk (VMDK)",
               .extension = ".vmdk",
               .write = write_disk,
               .user_data_only = true,
               .disk = fs::VirtualDiskFormat::vmdk},
    OutputInfo{.output = ImageOutput::vdi,
               .key = "vdi",
               .name = "VirtualBox disk (VDI)",
               .extension = ".vdi",
               .write = write_disk,
               .user_data_only = true,
               .disk = fs::VirtualDiskFormat::vdi},
    OutputInfo{.output = ImageOutput::qcow2,
               .key = "qcow2",
               .name = "QEMU disk (QCOW2)",
               .extension = ".qcow2",
               .write = write_disk,
               .user_data_only = true,
               .disk = fs::VirtualDiskFormat::qcow2},
    OutputInfo{.output = ImageOutput::isobuster,
               .key = "ibp",
               .name = "IsoBuster (IBP, IBQ)",
               .extension = ".ibp",
               .write = write_isobuster,
               .companions = {".ibq", nullptr},
               .losses = {.subchannel = "The sub-channel is not kept: the IBQ file has 2048 or 2352-byte sectors.",
                          .catalog = "The catalogue number is not kept: an IBP file has no place for it.",
                          .isrc = "The ISRC codes are not kept: an IBP file has no place for them.",
                          .indexes = "Index 2 and higher are not kept: an IBP file has no place for them."}},
}};

/// Gives the facts of a container.
const OutputInfo& info_of(ImageOutput output) noexcept {
    return kOutputs[static_cast<usize>(output)];
}

/// Gives the files that a conversion writes: the main file first, then the companion files of the container.
std::vector<std::filesystem::path> output_files(const std::filesystem::path& main, ImageOutput output) {
    std::vector<std::filesystem::path> files{main};
    if (info_of(output).dmg) {
        files.front().replace_extension(info_of(output).extension);  // macOS opens a DMG file only by this extension.
    }
    for (const char* extension : info_of(output).companions) {
        if (extension != nullptr) {
            auto p = main;
            p.replace_extension(extension);
            files.push_back(std::move(p));
        }
    }
    return files;
}

/// Gives the path in a normal form, to compare it with another path.
std::filesystem::path normal(const std::filesystem::path& p) {
    std::error_code ignored;
    auto n = std::filesystem::weakly_canonical(p, ignored);
    return n.empty() ? p : n;
}

/// Fails when the settings ask for an encryption that the container or the build cannot make.
Result<void> check_encryption(const ImageConvertSettings& settings) {
    if (settings.output_password.empty()) {
        return {};
    }
    if (!image_output_is_dmg(settings.format)) {
        return fail(ErrorCode::invalid_argument, "Only a DMG output can be encrypted");
    }
    if (settings.output_key_bits != 128 && settings.output_key_bits != 256) {
        return fail(ErrorCode::invalid_argument, "The AES key of an encrypted DMG has 128 or 256 bits");
    }
    if (!fs::dmg_encryption_available()) {
        return fail(ErrorCode::unsupported, "This build cannot encrypt a DMG image");
    }
    return {};
}

/// Fails when an output file is a file of the input image, or exists and must stay.
Result<void> check_outputs(const std::vector<std::filesystem::path>& outputs,
                           const std::vector<std::filesystem::path>& inputs, bool overwrite) {
    for (const auto& out : outputs) {
        const auto same = [target = normal(out)](const std::filesystem::path& in) { return normal(in) == target; };
        if (std::any_of(inputs.begin(), inputs.end(), same)) {
            return fail(ErrorCode::invalid_argument,
                        "The output file " + path_to_utf8(out) + " is a file of the input image");
        }
        std::error_code ignored;
        if (!overwrite && std::filesystem::exists(out, ignored)) {
            return fail(ErrorCode::conflict, path_to_utf8(out) + " exists. Select another name, or replace it");
        }
    }
    return {};
}

/// Makes the plan of an image that is open.
/// @param input   The file of the image, for its container.
/// @param image   The open image.
/// @param format  The output container.
Result<ImageConvertPlan> plan_open_image(const std::filesystem::path& input, const fs::DiscImage& image,
                                         ImageOutput format) {
    ImageConvertPlan plan;
    plan.input_format = fs::detect_image_format(input);
    plan.layout = image.layout();
    plan.subchannel = image.has_subchannel();
    const auto& tracks = plan.layout.tracks;
    const auto data = std::find_if(tracks.begin(), tracks.end(),
                                   [](const fs::ImageTrack& t) { return t.mode != fs::TrackMode::audio; });
    if (data != tracks.end()) {
        plan.data_track = static_cast<usize>(data - tracks.begin());
    }
    if (!image_output_available(format)) {
        return fail(ErrorCode::unsupported,
                    std::string(image_output_name(format)) + " is not in this build: its library is missing");
    }
    if (image_output_user_data_only(format) && !plan.data_track) {
        return fail(ErrorCode::unsupported, std::string("The image has no data track, so it cannot be written as ") +
                                                image_output_name(format));
    }
    plan.losses = image_output_losses(plan.layout, plan.subchannel, format);
    return plan;
}

/// Calculates the digests of all files. The progress follows the bytes, not the number of files.
Result<std::vector<FileDigests>> digest_files(const std::vector<std::filesystem::path>& files,
                                              const ChecksumKinds& kinds, const JobControl& control) {
    std::vector<u64> sizes;
    u64 total = 0;
    for (const auto& file : files) {
        std::error_code error;
        const auto size = std::filesystem::file_size(file, error);
        sizes.push_back(error ? 0 : static_cast<u64>(size));
        total += sizes.back();
    }
    const auto fraction = [total](u64 bytes) {
        return total == 0 ? 1.0 : static_cast<f64>(bytes) / static_cast<f64>(total);
    };
    std::vector<FileDigests> digests;
    u64 before = 0;
    for (usize i = 0; i < files.size(); ++i) {
        const u64 after = before + sizes[i];
        auto one = digest_file(files[i], kinds, control.part(fraction(before), fraction(after)));
        if (!one.ok()) {
            return one.error();
        }
        digests.push_back(std::move(one).value());
        before = after;
    }
    return digests;
}

}  // namespace

/// Gives the key of the table.
const char* image_output_key(ImageOutput output) noexcept {
    return info_of(output).key;
}

/// Gives the name of the table.
const char* image_output_name(ImageOutput output) noexcept {
    return info_of(output).name;
}

/// Gives the extension of the table.
const char* image_output_extension(ImageOutput output) noexcept {
    return info_of(output).extension;
}

/// Gives the user-data flag of the table.
bool image_output_user_data_only(ImageOutput output) noexcept {
    return info_of(output).user_data_only;
}

/// Tells if the table gives a DMG chunk compression.
bool image_output_is_dmg(ImageOutput output) noexcept {
    return info_of(output).dmg.has_value();
}

/// Asks core for the DMG compressions. The compressed ISOs use the same zlib and bzip2 libraries of dc_fs as DMG;
/// ZSO (LZ4 in dc_fs) and the other containers are always there.
bool image_output_available(ImageOutput output) noexcept {
    if (const auto packed = info_of(output).packed) {
        if (*packed == fs::PackedFormat::zso) {
            return true;
        }
        return fs::dmg_compression_available(*packed == fs::PackedFormat::bzip2 ? fs::DmgCompression::bzip2
                                                                                : fs::DmgCompression::zlib);
    }
    const auto compression = info_of(output).dmg;
    return !compression || fs::dmg_compression_available(*compression);
}

/// Compares the key with each key of the table.
Result<ImageOutput> parse_image_output(std::string_view key) {
    for (const auto& o : kOutputs) {
        if (key == o.key) {
            return o.output;
        }
    }
    std::string keys;
    for (const auto& o : kOutputs) {
        keys += (keys.empty() ? "" : ", ") + std::string(o.key);
    }
    return fail(ErrorCode::invalid_argument, "Unknown image format \"" + std::string(key) + "\". Use one of: " + keys);
}

/// Compares the extension, without regard to case, with the extensions of the table. .dmg gives the compressed DMG.
std::optional<ImageOutput> image_output_from_path(const std::filesystem::path& file) {
    const std::string ext = text::ascii_lower(path_to_utf8(file.extension()));
    for (const auto& o : kOutputs) {
        if (ext == o.extension) {
            return o.output;
        }
    }
    return std::nullopt;
}

/// Lists the parts of the layout that the container has no place for.
std::vector<std::string> image_output_losses(const fs::DiscLayout& layout, bool subchannel, ImageOutput format) {
    std::vector<std::string> out;
    const auto& tracks = layout.tracks;
    if (image_output_user_data_only(format)) {
        const auto data = std::find_if(tracks.begin(), tracks.end(),
                                       [](const fs::ImageTrack& t) { return t.mode != fs::TrackMode::audio; });
        if (tracks.size() > 1 && data != tracks.end()) {
            out.push_back("Only the 2048-byte user data of track " + std::to_string(data->number) +
                          " is kept. The other " + std::to_string(tracks.size() - 1) +
                          " track(s) are not in the output.");
        }
        return out;
    }
    /// Adds a sentence when the disc has the part and the container does not keep it.
    const auto add = [&out](bool present, const char* text) {
        if (present && text != nullptr) {
            out.emplace_back(text);
        }
    };
    const LossTexts& losses = info_of(format).losses;
    add(subchannel, losses.subchannel);
    add(!layout.catalog.empty(), losses.catalog);
    add(std::any_of(tracks.begin(), tracks.end(), [](const fs::ImageTrack& t) { return !t.isrc.empty(); }),
        losses.isrc);
    add(std::any_of(tracks.begin(), tracks.end(), [](const fs::ImageTrack& t) { return !t.indexes.empty(); }),
        losses.indexes);
    add(!layout.cd_text.empty(), losses.cd_text);
    return out;
}

/// Opens the image, then makes the plan.
Result<ImageConvertPlan> plan_image_convert(const std::filesystem::path& input, ImageOutput format,
                                            std::string_view password) {
    auto image = fs::open_disc_image(input, {std::string(password)});
    if (!image.ok()) {
        return image.error();
    }
    return plan_open_image(input, *image.value(), format);
}

/// Checks the paths, writes the container, then calculates the digests and writes the checksum files.
Result<ImageConvertReport> ImageConvertJob::execute(const JobControl& control) {
    if (auto r = check_encryption(settings_); !r.ok()) {
        return r.error();
    }
    auto opened = fs::open_disc_image(settings_.input, {settings_.password});
    if (!opened.ok()) {
        return opened.error();
    }
    auto& image = *opened.value();
    auto plan = plan_open_image(settings_.input, image, settings_.format);
    if (!plan.ok()) {
        return plan.error();
    }
    ImageConvertReport report;
    report.plan = std::move(plan).value();
    report.files = output_files(settings_.output, settings_.format);
    if (auto r = check_outputs(report.files, image.files(), settings_.overwrite); !r.ok()) {
        return r.error();
    }

    // The checksums get the last fifth of the progress.
    const bool sums = settings_.checksums.any();
    const f64 write_share = sums ? 0.8 : 1.0;
    const auto& main = report.files.front();
    const auto writing = control.part(0.0, write_share, "Writing");
    const OutputInfo& info = info_of(settings_.format);
    if (auto r = info.write(info, main, image, settings_, writing.progress_function(), control.cancel_flag());
        !r.ok()) {
        return r.error();
    }
    if (!sums) {
        return report;
    }
    auto digests = digest_files(report.files, settings_.checksums, control.part(write_share, 1.0, "Checksums"));
    if (!digests.ok()) {
        return digests.error();
    }
    report.digests = std::move(digests).value();
    auto sum_files = write_checksum_files(main, settings_.checksums, report.digests, settings_.generator);
    if (!sum_files.ok()) {
        return sum_files.error();
    }
    report.checksum_files = std::move(sum_files).value();
    return report;
}

}  // namespace dc::fs_jobs
