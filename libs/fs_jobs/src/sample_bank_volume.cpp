// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs_jobs/sample_bank_volume.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/fs_jobs/image_browse.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace dc::fs_jobs {
namespace {

/// The bytes of the RIFF, fmt and data headers of a 16-bit PCM WAV file.
constexpr u64 kWavHeader = 44;
/// The bytes that add_wav_loop adds: the "smpl" chunk with one loop.
constexpr u64 kLoopChunk = 8 + 36 + 24;

}  // namespace

/// Puts the number before the safe name.
std::string sample_file_name(u32 number, const std::string& name) {
    char prefix[16];
    std::snprintf(prefix, sizeof prefix, "%03u ", number);
    return prefix + safe_file_name(name.empty() ? "Sample" : name) + ".wav";
}

/// Encodes 16-bit PCM and adds the loop.
Result<std::vector<u8>> sample_wav_bytes(const formats::PcmAudio& audio, const formats::SampleInfo& info) {
    auto wav = formats::encode_wav(audio, formats::SampleFormat::int16);
    if (!wav.ok()) {
        return wav.error();
    }
    const auto* p = reinterpret_cast<const u8*>(wav.value().data());
    std::vector<u8> out(p, p + wav.value().size());
    if (info.loop) {
        add_wav_loop(out, info.sample_rate, static_cast<u32>(info.loop_start), static_cast<u32>(info.loop_end));
    }
    return out;
}

/// Makes one entry for each sample, with the size that the WAV file will have.
BankWavFiles::BankWavFiles(std::unique_ptr<formats::SampleBank> bank, u64 first_id) : bank_(std::move(bank)) {
    const auto samples = bank_->samples();
    for (usize i = 0; i < samples.size(); ++i) {
        const auto& s = samples[i];
        fs::Entry e;
        e.name = sample_file_name(s.number, s.name);
        e.size = kWavHeader + s.info.frames * s.info.channels * 2 + (s.info.loop ? kLoopChunk : 0);
        e.id = first_id + i;
        files_.push_back(std::move(e));
    }
}

/// Encodes the sample when another file was in the cache, then copies the bytes.
Result<usize> BankWavFiles::read(usize index, u64 offset, std::span<u8> out) {
    if (index >= files_.size()) {
        return fail(ErrorCode::invalid_argument, "The entry is not a sample of this bank");
    }
    if (cached_ != index + 1) {
        auto audio = bank_->decode(index);
        if (!audio.ok()) {
            return audio.error();
        }
        auto wav = sample_wav_bytes(audio.value(), bank_->samples()[index].info);
        if (!wav.ok()) {
            return wav.error();
        }
        cache_ = std::move(wav.value());
        cached_ = index + 1;
    }
    if (offset >= cache_.size()) {
        return usize{0};
    }
    const usize n = std::min<usize>(out.size(), cache_.size() - static_cast<usize>(offset));
    std::copy_n(cache_.begin() + static_cast<std::ptrdiff_t>(offset), n, out.begin());
    return n;
}

/// Makes the root folder; the WAV files have the IDs 1 and up.
SampleBankVolume::SampleBankVolume(std::unique_ptr<formats::SampleBank> bank) : wavs_(std::move(bank), 1) {
    root_.name = "/";
    root_.folder = true;
    root_.id = 0;
}

/// Gives the files of the root.
Result<std::vector<fs::Entry>> SampleBankVolume::list(const fs::Entry& folder) {
    if (!folder.folder || folder.id != 0) {
        return fail(ErrorCode::invalid_argument, "A sample bank has only its root folder");
    }
    return wavs_.files();
}

/// Reads the WAV file of the sample with the index id - 1.
Result<usize> SampleBankVolume::read(const fs::Entry& file, u64 offset, std::span<u8> out) {
    if (file.folder || file.id == 0) {
        return fail(ErrorCode::invalid_argument, "The entry is not a sample of this bank");
    }
    return wavs_.read(static_cast<usize>(file.id - 1), offset, out);
}

namespace {

/// The ID bit of a WAV folder and of a WAV file of SampleFoldersVolume. The bank index is in bits 24 to 59, and the
/// sample index + 1 of a file in bits 0 to 23.
constexpr u64 kWavFolderBit = 1ULL << 62U;
constexpr u64 kWavFileBit = 1ULL << 61U;
constexpr u64 kInnerIdLimit = 1ULL << 60U;
constexpr unsigned kBankShift = 24;
constexpr u64 kSampleMask = (1ULL << kBankShift) - 1;

}  // namespace

/// Keeps the volume and uses its root.
SampleFoldersVolume::SampleFoldersVolume(std::unique_ptr<fs::Volume> inner, BankOpener opener, SingleSample single)
    : inner_(std::move(inner)), opener_(std::move(opener)), single_(single) {
    root_ = inner_->root();
}

/// Opens the bank of the file once and keeps the result.
std::optional<usize> SampleFoldersVolume::bank_of(const fs::Entry& file) {
    if (auto it = tried_.find(file.id); it != tried_.end()) {
        return it->second;
    }
    std::optional<usize> index;
    if (auto bank = opener_(*inner_, file); bank && !bank->samples().empty() && banks_.size() < kSampleMask) {
        index = banks_.size();
        banks_.emplace_back(std::move(bank), kWavFileBit | (u64{banks_.size()} << kBankShift) | 1U);
    }
    tried_[file.id] = index;
    return index;
}

/// Gives the WAV files of a WAV folder; else lists the wrapped folder and adds a WAV folder (or, for a bank of one
/// sample with SingleSample::file, a WAV file) after each bank file.
Result<std::vector<fs::Entry>> SampleFoldersVolume::list(const fs::Entry& folder) {
    if (!folder.folder) {
        return fail(ErrorCode::invalid_argument, "The entry is not a folder");
    }
    if ((folder.id & kWavFolderBit) != 0) {
        const auto bank = static_cast<usize>((folder.id & ~kWavFolderBit) >> kBankShift);
        if (bank >= banks_.size()) {
            return fail(ErrorCode::invalid_argument, "The folder is not a WAV folder of this volume");
        }
        return banks_[bank].files();
    }
    auto entries = inner_->list(folder);
    if (!entries.ok()) {
        return entries.error();
    }
    std::vector<fs::Entry> out;
    out.reserve(entries.value().size());
    for (auto& e : entries.value()) {
        std::optional<usize> bank;
        if (!e.folder && e.id < kInnerIdLimit) {
            bank = bank_of(e);
        }
        const std::string name = e.name;
        out.push_back(std::move(e));
        if (bank && single_ == SingleSample::file && banks_[*bank].files().size() == 1) {
            fs::Entry wav = banks_[*bank].files().front();
            wav.name = safe_file_name(name) + ".wav";
            out.push_back(std::move(wav));
        } else if (bank) {
            fs::Entry wav_folder;
            wav_folder.name = name + " (WAV)";
            wav_folder.folder = true;
            wav_folder.id = kWavFolderBit | (u64{*bank} << kBankShift);
            out.push_back(std::move(wav_folder));
        }
    }
    return out;
}

/// Reads a WAV file from its bank, or a file of the wrapped volume.
Result<usize> SampleFoldersVolume::read(const fs::Entry& file, u64 offset, std::span<u8> out) {
    if ((file.id & kWavFileBit) == 0) {
        return inner_->read(file, offset, out);
    }
    const auto bank = static_cast<usize>((file.id & ~kWavFileBit) >> kBankShift);
    const auto sample = file.id & kSampleMask;
    if (file.folder || bank >= banks_.size() || sample == 0) {
        return fail(ErrorCode::invalid_argument, "The entry is not a WAV file of this volume");
    }
    return banks_[bank].read(static_cast<usize>(sample - 1), offset, out);
}

/// Appends the 36 bytes of the smpl header and one loop of 24 bytes (Microsoft RIFF "smpl" chunk).
void add_wav_loop(std::vector<u8>& wav, u32 sample_rate, u32 loop_start, u32 loop_end) {
    if (wav.size() < 12 || sample_rate == 0) {
        return;
    }
    // Make the chunk in a fixed array, then append it in one step.
    std::array<u8, 8 + 36 + 24> chunk{'s', 'm', 'p', 'l'};
    const std::array<u32, 16> fields{
        36 + 24,                                        // chunk size
        0,                                              // manufacturer
        0,                                              // product
        static_cast<u32>(1000000000ULL / sample_rate),  // sample period in nanoseconds
        60,                                             // MIDI unity note
        0,                                              // pitch fraction
        0,                                              // SMPTE format
        0,                                              // SMPTE offset
        1,                                              // loops
        0,                                              // sampler data
        0,                                              // cue point ID
        0,                                              // type: forward
        loop_start,
        loop_end,
        0,  // fraction
        0,  // play count: forever
    };
    for (usize f = 0; f < fields.size(); ++f) {
        for (usize i = 0; i < 4; ++i) {
            chunk[4 + 4 * f + i] = static_cast<u8>(fields[f] >> (8 * i));
        }
    }
    const usize at = wav.size();
    wav.resize(at + chunk.size());
    std::memcpy(wav.data() + at, chunk.data(), chunk.size());
    const auto riff = static_cast<u32>(wav.size() - 8);
    for (int i = 0; i < 4; ++i) {
        wav[4 + static_cast<usize>(i)] = static_cast<u8>(riff >> (8 * i));
    }
}

}  // namespace dc::fs_jobs
