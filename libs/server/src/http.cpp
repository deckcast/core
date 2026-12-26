// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/byte_range.hpp>
#include <deckcast/client/api_error.hpp>
#include <deckcast/server/http.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <system_error>
#include <utility>

namespace dc::server {

namespace {

/// Finds the first value with a name.
std::string_view find(const net::Fields& fields, std::string_view name) noexcept {
    const auto it = std::ranges::find_if(fields, [name](const auto& f) { return f.first == name; });
    return it != fields.end() ? std::string_view(it->second) : std::string_view();
}

/// Decodes one name or value of a query, where "+" is a space.
std::string decode_query(std::string_view text) {
    std::string spaced(text);
    std::ranges::replace(spaced, '+', ' ');
    auto decoded = decode_percent(spaced);
    return decoded ? std::move(*decoded) : spaced;
}

}  // namespace

/// Looks in the headers.
std::string_view HttpRequest::header(std::string_view name) const noexcept {
    return find(headers, name);
}

/// Looks in the parts of the path.
std::string_view HttpRequest::param(std::string_view name) const noexcept {
    return find(params, name);
}

/// Accepts digits only, because from_chars also accepts a minus sign.
Result<s64> HttpRequest::id(std::string_view name) const {
    const std::string_view text = param(name);
    s64 value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value <= 0) {
        return fail(ErrorCode::invalid_argument, "The ID in the path is not correct.");
    }
    return value;
}

/// Splits at "&", then at the first "=".
net::Fields HttpRequest::query_values() const {
    net::Fields values;
    std::string_view rest = query;
    while (!rest.empty()) {
        const usize end = rest.find('&');
        const std::string_view pair = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
        const usize equal = pair.find('=');
        if (!pair.empty()) {
            values.emplace_back(decode_query(pair.substr(0, equal)),
                                equal == std::string_view::npos ? "" : decode_query(pair.substr(equal + 1)));
        }
    }
    return values;
}

/// Sets the body and the status.
HttpReply HttpReply::json(std::string body, int status) {
    HttpReply reply;
    reply.status = status;
    reply.body = std::move(body);
    return reply;
}

/// A range that is not correct gives the whole file, and a range after the end gives the size (RFC 9110, section 14).
HttpReply HttpReply::of_file(const HttpRequest& request, const std::filesystem::path& file, std::string content_type) {
    std::error_code failed;
    const auto size = static_cast<s64>(std::filesystem::file_size(file, failed));
    if (failed) {
        return error(fail(ErrorCode::not_found, "The file does not exist."));
    }
    HttpReply reply;
    reply.content_type = std::move(content_type);
    reply.headers.emplace_back("Accept-Ranges", "bytes");
    const auto range = parse_range_header(request.header("range"), size);
    if (!range && range.error().code == ErrorCode::conflict) {
        reply = error(416, "range", range.error().message);
        reply.headers.emplace_back("Content-Range", "bytes */" + std::to_string(size));
        return reply;
    }
    reply.file = FilePart{file};
    if (range && range.value()) {
        reply.status = 206;
        reply.file->offset = static_cast<u64>(range.value()->offset);
        reply.file->length = static_cast<u64>(range.value()->length);
        reply.headers.emplace_back("Content-Range", content_range_value(*range.value(), size));
    }
    return reply;
}

/// Has no type, because there is no body.
HttpReply HttpReply::empty(int status) {
    HttpReply reply;
    reply.status = status;
    reply.content_type.clear();
    return reply;
}

/// Uses the names and the statuses that the clients read.
HttpReply HttpReply::error(const Error& error) {
    return HttpReply::error(client::http_status(error.code), client::api_code(error.code), error.message);
}

/// Writes the error object.
HttpReply HttpReply::error(int status, std::string_view code, std::string_view message) {
    return json(client::error_body(code, message), status);
}

/// Does not use the locale, because the names in the headers are always English.
std::string http_date(s64 unix_seconds) {
    constexpr const char* day_names[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    constexpr const char* month_names[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const std::chrono::sys_seconds time{std::chrono::seconds(unix_seconds)};
    const auto midnight = std::chrono::floor<std::chrono::days>(time);
    const std::chrono::year_month_day date(midnight);
    const std::chrono::hh_mm_ss clock(time - midnight);
    char text[64];
    (void)std::snprintf(text, sizeof text, "%s, %02u %s %04d %02d:%02d:%02d GMT",
                        day_names[std::chrono::weekday(midnight).c_encoding()], static_cast<unsigned>(date.day()),
                        month_names[static_cast<unsigned>(date.month()) - 1], static_cast<int>(date.year()),
                        static_cast<int>(clock.hours().count()), static_cast<int>(clock.minutes().count()),
                        static_cast<int>(clock.seconds().count()));
    return text;
}

/// Copies the text and replaces each code of three characters.
std::optional<std::string> decode_percent(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (usize i = 0; i < text.size(); ++i) {
        if (text[i] != '%') {
            out += text[i];
            continue;
        }
        u32 value = 0;
        const char* const first = text.data() + i + 1;
        if (text.size() - i < 3 || std::from_chars(first, first + 2, value, 16).ptr != first + 2 || value == 0) {
            return std::nullopt;
        }
        out += static_cast<char>(value);
        i += 2;
    }
    return out;
}

}  // namespace dc::server
