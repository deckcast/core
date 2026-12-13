// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Acoustic fingerprints with Chromaprint, the fingerprint of AcoustID and MusicBrainz. A fingerprint
/// identifies a recording by its sound, also when the file format, the bit rate or the tags are
/// different. A remix or a different recording gives a different fingerprint. The library keeps the
/// fingerprints of its tracks (dc::library::Library::set_fingerprint) and compares them with
/// dc::library::compare_fingerprints. Not for the audio thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/pcm.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace dc::analysis {

/// The fingerprint of the start of a recording.
struct AudioFingerprint {
    std::vector<u32> items;  ///< One 32-bit item for each step of the audio (about 124 ms each).
    s32 algorithm{0};        ///< The Chromaprint algorithm of the items.
    u32 item_ms{0};          ///< The time of one item, in milliseconds.
    f64 duration_s{0.0};     ///< The length of the audio that was fingerprinted, in seconds.

    /// Compares all the fields.
    friend bool operator==(const AudioFingerprint&, const AudioFingerprint&) = default;
};

/// The settings of a fingerprint.
struct FingerprintOptions {
    f64 max_seconds{120.0};  ///< Only the start of the audio. AcoustID uses 120 s.
};

/// Tells if the build has Chromaprint (DC_WITH_CHROMAPRINT). Without it, the functions below give
/// ErrorCode::unsupported.
[[nodiscard]] bool has_fingerprints() noexcept;

/// Makes the fingerprint of audio in memory, of any sample rate and channel count. Audio that is too
/// short for one item (about 3 s) gives an empty item list.
[[nodiscard]] Result<AudioFingerprint> fingerprint_audio(const formats::PcmAudio& audio,
                                                         const FingerprintOptions& options = {});

/// Decodes the start of a file and makes its fingerprint. It needs dc_media (FFmpeg) and Chromaprint.
[[nodiscard]] Result<AudioFingerprint> fingerprint_file(const std::filesystem::path& file,
                                                        const FingerprintOptions& options = {});

/// Gives the compressed, URL-safe Base64 text of a fingerprint, as the AcoustID web service takes it.
[[nodiscard]] Result<std::string> acoustid_text(const AudioFingerprint& fingerprint);

}  // namespace dc::analysis
