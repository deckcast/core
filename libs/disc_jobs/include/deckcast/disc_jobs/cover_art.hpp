// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The front cover of a release from the Cover Art Archive, and the cover in the files of a rip.

#include <deckcast/base/result.hpp>
#include <deckcast/disc_jobs/album.hpp>
#include <deckcast/net/http.hpp>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

namespace dc::disc_jobs {

/// Gives the MIME type of image data from its first bytes: "image/jpeg", "image/png", or an empty
/// text for other data.
[[nodiscard]] std::string image_mime_type(std::span<const std::byte> data) noexcept;

/// Gives the URL of the front cover of a MusicBrainz release at the Cover Art Archive, size pixels wide (250, 500 or
/// 1200).
[[nodiscard]] std::string cover_art_url(const std::string& release_id, int size = 500);

/// Downloads the front cover of a release. A release with no cover (HTTP 404), or an empty release
/// ID, gives nothing and is not a failure. It fails with io when the server does not answer or gives
/// another error status, and with unsupported when the data is not JPEG or PNG. Size 250 gives a thumbnail.
[[nodiscard]] Result<std::optional<CoverArt>> fetch_cover_art(net::HttpClient& http, const std::string& release_id,
                                                              int size = 500);

/// Puts the cover into the tags of an audio file as its front cover. The other pictures of the file
/// are removed. It fails with unsupported for a file type that has no tags (WAV), and with the error
/// of dc::tags for a file that cannot be read or written.
[[nodiscard]] Result<void> embed_cover(const std::filesystem::path& file, const CoverArt& cover);

/// Writes the cover as "cover.jpg" or "cover.png" into a folder, and gives the file. A file that
/// exists stays when overwrite is false. It fails with io when it cannot write the file.
[[nodiscard]] Result<std::filesystem::path> write_cover_file(const std::filesystem::path& folder, const CoverArt& cover,
                                                             bool overwrite);

}  // namespace dc::disc_jobs
