// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/disc_jobs/cover_art.hpp>

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/tags/tags.hpp>

#include <span>

namespace dc::disc_jobs {

/// Compares the first bytes with the JPEG and PNG signatures.
std::string image_mime_type(std::span<const std::byte> data) noexcept {
    auto at = [&data](usize i) { return std::to_integer<unsigned>(data[i]); };
    if (data.size() >= 3 && at(0) == 0xFFU && at(1) == 0xD8U && at(2) == 0xFFU) {
        return "image/jpeg";
    }
    if (data.size() >= 8 && at(0) == 0x89U && at(1) == 'P' && at(2) == 'N' && at(3) == 'G' && at(4) == 0x0DU &&
        at(5) == 0x0AU && at(6) == 0x1AU && at(7) == 0x0AU) {
        return "image/png";
    }
    return {};
}

/// Uses the "front-500" thumbnail, which the archive makes for each front cover.
std::string cover_art_url(const std::string& release_id, int size) {
    return "https://coverartarchive.org/release/" + release_id + "/front-" + std::to_string(size);
}

/// Sends a GET request, follows the redirect to the image, and checks the image type.
Result<std::optional<CoverArt>> fetch_cover_art(net::HttpClient& http, const std::string& release_id, int size) {
    if (release_id.empty()) {
        return std::optional<CoverArt>{};
    }
    net::HttpRequest request;
    request.url = cover_art_url(release_id, size);
    auto response = http.send(request);
    if (!response.ok()) {
        return response.error();
    }
    const auto& r = response.value();
    if (r.status == 404) {
        return std::optional<CoverArt>{};
    }
    if (r.status != 200) {
        return fail(ErrorCode::io, "The Cover Art Archive gave HTTP status " + std::to_string(r.status));
    }
    CoverArt cover;
    const auto* bytes = reinterpret_cast<const std::byte*>(r.body.data());
    cover.data.assign(bytes, bytes + r.body.size());
    cover.mime_type = image_mime_type(cover.data);
    if (cover.mime_type.empty()) {
        return fail(ErrorCode::unsupported, "The cover is not a JPEG or PNG image");
    }
    return std::optional<CoverArt>{std::move(cover)};
}

/// Reads the tags, sets the pictures to the front cover only, and writes the tags.
Result<void> embed_cover(const std::filesystem::path& file, const CoverArt& cover) {
    if (!tags::is_supported_extension(file) || file.extension() == ".wav") {
        return fail(ErrorCode::unsupported, "The file type has no pictures: " + file.string());
    }
    auto current = tags::read_tags(file);
    if (!current.ok()) {
        return current.error();
    }
    auto t = std::move(current).value();
    tags::Picture picture;
    picture.type = tags::PictureType::front_cover;
    picture.mime_type = cover.mime_type;
    picture.data = cover.data;
    t.pictures = {std::move(picture)};
    return tags::write_tags(file, t);
}

/// Writes through a temporary file, so that a failure leaves no part-written cover.
Result<std::filesystem::path> write_cover_file(const std::filesystem::path& folder, const CoverArt& cover,
                                               bool overwrite) {
    const auto file = folder / (std::string("cover") + cover.extension());
    if (!overwrite && std::filesystem::exists(file)) {
        return file;
    }
    const std::span<const u8> bytes(reinterpret_cast<const u8*>(cover.data.data()), cover.data.size());
    if (!write_file_atomic(file, bytes, true)) {
        return fail(ErrorCode::io, "Cannot write the file " + file.string());
    }
    return file;
}

}  // namespace dc::disc_jobs
