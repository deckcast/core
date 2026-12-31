// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Shows sample banks of core (formats::SampleBank: an E-mu bank, an SP-12 disk, an Ensoniq instrument or another
/// sampler format) as folders of WAV files, so that the image browser, Explore, the preview and the extract work on
/// sampler disks as on other file systems. Each sample is the file "<number, 3 digits> <name>.wav": 16-bit PCM with
/// the rate and the channels of the sample, and a "smpl" chunk when the sample has a loop or a root key that is not
/// middle C. The values are as stored.
///
/// BankWavFiles keeps the WAV files of one bank. SampleBankVolume shows one bank as the root folder (an SP-12 disk).
/// SampleFoldersVolume wraps the volume of a disk (an Ensoniq disk) and adds a folder of WAV files next to each file
/// that holds a bank (an instrument).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/sample_bank.hpp>
#include <deckcast/fs/volume.hpp>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::fs_jobs {

/// Gives the file name of a sample: "<number, 3 digits> <name>.wav", with the characters that file systems refuse
/// changed. An empty name gives "Sample".
[[nodiscard]] std::string sample_file_name(u32 number, const std::string& name);

/// Encodes a sample as a 16-bit WAV file in memory, with a "smpl" chunk when needs_sampler_chunk() is true.
[[nodiscard]] Result<std::vector<u8>> sample_wav_bytes(const formats::PcmAudio& audio, const formats::SampleInfo& info);

/// Tells if a WAV file needs a "smpl" chunk to keep the facts of a sample: a loop, or a root key that is not 60.
[[nodiscard]] bool needs_sampler_chunk(const formats::SampleInfo& info) noexcept;

/// Adds a "smpl" chunk with the root key of a sample, and with its loop when the loop is on, to a WAV file in memory.
/// It corrects the size of the RIFF chunk. The loop has the frames from loop_start to loop_end, both in the loop.
void add_wav_sampler_chunk(std::vector<u8>& wav, const formats::SampleInfo& info);

/// Reads the "smpl" chunk of a WAV file in memory into info: the root key, and the first loop when it plays forward and
/// is not empty. It changes no other fact, and gives false when the file has no such chunk. The loop is not checked
/// against the length of the audio.
[[nodiscard]] bool read_wav_sampler_chunk(std::span<const u8> wav, formats::SampleInfo& info) noexcept;

/// Adds a "smpl" chunk with one forward loop (frames from loop_start to loop_end, both in the loop) to a WAV file in
/// memory, and corrects the size of the RIFF chunk. The unity note is 60 (middle C).
void add_wav_loop(std::vector<u8>& wav, u32 sample_rate, u32 loop_start, u32 loop_end);

/// The WAV files of one sample bank: one entry for each sample, and the bytes of the last file that was read.
class BankWavFiles {
public:
    /// Makes one entry for each sample of the bank. The entry of sample i has the id first_id + i.
    BankWavFiles(std::unique_ptr<formats::SampleBank> bank, u64 first_id);

    /// Gives the entries, in the order of the bank.
    [[nodiscard]] const std::vector<fs::Entry>& files() const noexcept { return files_; }
    /// Gives the bank.
    [[nodiscard]] const formats::SampleBank& bank() const noexcept { return *bank_; }
    /// Reads bytes of the WAV file of sample index. It encodes the file when another file is in the cache. An index
    /// out of range gives invalid_argument.
    [[nodiscard]] Result<usize> read(usize index, u64 offset, std::span<u8> out);

private:
    std::unique_ptr<formats::SampleBank> bank_;  ///< The bank.
    std::vector<fs::Entry> files_;               ///< One WAV file for each sample.
    usize cached_{0};                            ///< The sample index of the WAV file in cache_ + 1, or 0.
    std::vector<u8> cache_;                      ///< The bytes of the last WAV file that was read.
};

/// A sample bank as a volume: the root folder holds one WAV file for each sample.
class SampleBankVolume final : public fs::Volume {
public:
    /// Shows the bank. The volume owns the bank.
    explicit SampleBankVolume(std::unique_ptr<formats::SampleBank> bank);

    /// Gives the WAV files of the root folder. Another folder gives invalid_argument.
    [[nodiscard]] Result<std::vector<fs::Entry>> list(const fs::Entry& folder) override;
    /// Reads bytes of a WAV file. The volume encodes the file when it is read first and keeps the last one.
    [[nodiscard]] Result<usize> read(const fs::Entry& file, u64 offset, std::span<u8> out) override;

    /// Gives the bank.
    [[nodiscard]] const formats::SampleBank& bank() const noexcept { return wavs_.bank(); }

private:
    BankWavFiles wavs_;  ///< The WAV files; the id of a file is the sample index + 1.
};

/// Opens the bank of a file of a volume, or gives nullptr when the file holds no bank.
using BankOpener = std::function<std::unique_ptr<formats::SampleBank>(fs::Volume& volume, const fs::Entry& file)>;

/// A volume with a folder of WAV files next to each file that holds a sample bank. The folder has the name of the file
/// and " (WAV)", and holds one WAV file for each sample. The other entries are the entries of the wrapped volume, as
/// they are.
class SampleFoldersVolume final : public fs::Volume {
public:
    /// How a bank of one sample shows.
    enum class SingleSample {
        folder,  ///< In a "<name> (WAV)" folder, as the other banks.
        file,    ///< As a "<name>.wav" file next to the bank file (for a format with one sample in each file).
    };

    /// Wraps the volume. The IDs of its entries must be below 2^60. The opener is called once for each file.
    SampleFoldersVolume(std::unique_ptr<fs::Volume> inner, BankOpener opener,
                        SingleSample single = SingleSample::folder);

    /// Lists a folder of the wrapped volume with the WAV folders, or the WAV files of a WAV folder.
    [[nodiscard]] Result<std::vector<fs::Entry>> list(const fs::Entry& folder) override;
    /// Reads a WAV file, or a file of the wrapped volume.
    [[nodiscard]] Result<usize> read(const fs::Entry& file, u64 offset, std::span<u8> out) override;

    /// Gives the wrapped volume.
    [[nodiscard]] fs::Volume& inner() noexcept { return *inner_; }

private:
    /// Gives the index in banks_ of the bank of a file, opening it the first time, or no index without a bank.
    [[nodiscard]] std::optional<usize> bank_of(const fs::Entry& file);

    std::unique_ptr<fs::Volume> inner_;          ///< The wrapped volume.
    BankOpener opener_;                          ///< Opens the bank of a file.
    SingleSample single_;                        ///< How a bank of one sample shows.
    std::vector<BankWavFiles> banks_;            ///< The banks that were opened.
    std::map<u64, std::optional<usize>> tried_;  ///< The ID of each file that was tried to its index in banks_.
};

}  // namespace dc::fs_jobs
