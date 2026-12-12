// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/object/crypto.hpp>
#include <deckcast/object/sigv4.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

namespace dc::object {

namespace {

/// Gives text in lower case (ASCII only).
std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; });
    return out;
}

/// Removes the spaces at the start and the end, and makes each run of spaces inside one space.
std::string trim_value(std::string_view text) {
    std::string out;
    bool space = false;
    for (const char c : text) {
        if (c == ' ' || c == '\t') {
            space = !out.empty();
            continue;
        }
        if (space) {
            out += ' ';
            space = false;
        }
        out += c;
    }
    return out;
}

/// Gives the signing key of a day, region and service.
Sha256Digest signing_key(const Credentials& credentials, std::string_view day, std::string_view region,
                         std::string_view service) {
    const auto k_date = hmac_sha256("AWS4" + credentials.secret_access_key, day);
    const auto k_region = hmac_sha256(k_date, region);
    const auto k_service = hmac_sha256(k_region, service);
    return hmac_sha256(k_service, "aws4_request");
}

/// Gives the signature of a canonical request.
std::string signature_of(const std::string& canonical_request, const Credentials& credentials, const std::string& date,
                         const std::string& scope, std::string_view region, std::string_view service) {
    const std::string to_sign = "AWS4-HMAC-SHA256\n" + date + "\n" + scope + "\n" + to_hex(sha256(canonical_request));
    const auto key = signing_key(credentials, std::string_view(date).substr(0, 8), region, service);
    return to_hex(hmac_sha256(key, to_sign));
}

/// Checks the keys of a request.
Result<void> check_credentials(const Credentials& credentials) {
    if (credentials.access_key_id.empty() || credentials.secret_access_key.empty()) {
        return fail(ErrorCode::invalid_argument, "The object storage keys are empty");
    }
    return {};
}

}  // namespace

/// Splits an http or https URL into its parts.
Result<UrlParts> split_url(std::string_view url) {
    const auto scheme_end = url.find("://");
    if (scheme_end == std::string_view::npos) {
        return fail(ErrorCode::invalid_argument, "The URL has no scheme: " + std::string(url));
    }
    UrlParts parts;
    parts.scheme = lower(url.substr(0, scheme_end));
    if (parts.scheme != "http" && parts.scheme != "https") {
        return fail(ErrorCode::invalid_argument, "The URL is not http or https: " + std::string(url));
    }
    std::string_view rest = url.substr(scheme_end + 3);
    const auto fragment = rest.find('#');
    if (fragment != std::string_view::npos) {
        rest = rest.substr(0, fragment);
    }
    const auto authority_end = rest.find_first_of("/?");
    std::string_view authority = rest.substr(0, authority_end);
    if (authority.find('@') != std::string_view::npos) {
        return fail(ErrorCode::invalid_argument, "The URL must not have a user name or a password");
    }
    if (authority.empty()) {
        return fail(ErrorCode::invalid_argument, "The URL has no host: " + std::string(url));
    }
    const auto colon = authority.rfind(':');
    if (colon != std::string_view::npos && authority.find(']', colon) == std::string_view::npos) {
        const std::string_view port = authority.substr(colon + 1);
        if ((parts.scheme == "https" && port == "443") || (parts.scheme == "http" && port == "80") || port.empty()) {
            authority = authority.substr(0, colon);
        }
    }
    parts.host = lower(authority);
    rest = authority_end == std::string_view::npos ? std::string_view{} : rest.substr(authority_end);
    const auto question = rest.find('?');
    parts.path = std::string(rest.substr(0, question));
    if (parts.path.empty()) {
        parts.path = "/";
    }
    if (question != std::string_view::npos) {
        parts.query = std::string(rest.substr(question + 1));
    }
    return parts;
}

/// Encodes text for a path of the S3 API.
std::string encode_path(std::string_view text) {
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if ((byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9') ||
            byte == '-' || byte == '.' || byte == '_' || byte == '~' || byte == '/') {
            out += c;
        } else {
            out += '%';
            out += digits[byte >> 4U];
            out += digits[byte & 15U];
        }
    }
    return out;
}

/// Gives a time in the form of the x-amz-date header.
std::string amz_date(std::chrono::system_clock::time_point time) {
    const auto seconds = std::chrono::floor<std::chrono::seconds>(time);
    const auto days = std::chrono::floor<std::chrono::days>(seconds);
    const std::chrono::year_month_day ymd{days};
    const std::chrono::hh_mm_ss hms{seconds - days};
    char text[40];
    std::snprintf(text, sizeof(text), "%04d%02u%02uT%02d%02d%02dZ", static_cast<int>(ymd.year()),
                  static_cast<unsigned>(ymd.month()), static_cast<unsigned>(ymd.day()),
                  static_cast<int>(hms.hours().count()), static_cast<int>(hms.minutes().count()),
                  static_cast<int>(hms.seconds().count()));
    return text;
}

/// Gives the canonical query of a query string.
std::string canonical_query(std::string_view query) {
    std::vector<std::pair<std::string, std::string>> fields;
    usize pos = 0;
    while (pos <= query.size() && !query.empty()) {
        const auto end = std::min(query.find('&', pos), query.size());
        const std::string_view field = query.substr(pos, end - pos);
        if (!field.empty()) {
            const auto equals = field.find('=');
            if (equals == std::string_view::npos) {
                fields.emplace_back(std::string(field), std::string());
            } else {
                fields.emplace_back(std::string(field.substr(0, equals)), std::string(field.substr(equals + 1)));
            }
        }
        pos = end + 1;
    }
    std::sort(fields.begin(), fields.end());
    std::string out;
    for (const auto& [name, value] : fields) {
        if (!out.empty()) {
            out += '&';
        }
        out += name;
        out += '=';
        out += value;
    }
    return out;
}

/// Signs a request.
Result<void> sign_request(net::HttpRequest& request, const Credentials& credentials, std::string_view region,
                          std::string_view payload_sha256, std::chrono::system_clock::time_point time,
                          std::string_view service) {
    auto valid = check_credentials(credentials);
    if (!valid) {
        return valid.error();
    }
    auto parts = split_url(request.url);
    if (!parts) {
        return parts.error();
    }
    const std::string date = amz_date(time);
    // Remove the headers that this function sets, so that a second signature replaces them.
    std::erase_if(request.headers, [](const auto& field) {
        const auto name = lower(field.first);
        return name == "host" || name == "x-amz-date" || name == "x-amz-content-sha256" ||
               name == "x-amz-security-token" || name == "authorization";
    });
    request.headers.emplace_back("Host", parts.value().host);
    request.headers.emplace_back("x-amz-date", date);
    request.headers.emplace_back("x-amz-content-sha256", std::string(payload_sha256));
    if (!credentials.session_token.empty()) {
        request.headers.emplace_back("x-amz-security-token", credentials.session_token);
    }

    std::vector<std::pair<std::string, std::string>> headers;
    for (const auto& [name, value] : request.headers) {
        headers.emplace_back(lower(name), trim_value(value));
    }
    std::stable_sort(headers.begin(), headers.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::string canonical_headers;
    std::string signed_headers;
    for (usize i = 0; i < headers.size(); ++i) {
        if (i > 0 && headers[i].first == headers[i - 1].first) {
            // A repeated name: the values join with commas on one line.
            canonical_headers.pop_back();
            canonical_headers += "," + headers[i].second + "\n";
            continue;
        }
        canonical_headers += headers[i].first + ":" + headers[i].second + "\n";
        if (!signed_headers.empty()) {
            signed_headers += ';';
        }
        signed_headers += headers[i].first;
    }
    const std::string canonical_request = request.method + "\n" + parts.value().path + "\n" +
                                          canonical_query(parts.value().query) + "\n" + canonical_headers + "\n" +
                                          signed_headers + "\n" + std::string(payload_sha256);
    const std::string scope =
        date.substr(0, 8) + "/" + std::string(region) + "/" + std::string(service) + "/aws4_request";
    const std::string signature = signature_of(canonical_request, credentials, date, scope, region, service);
    request.headers.emplace_back("Authorization", "AWS4-HMAC-SHA256 Credential=" + credentials.access_key_id + "/" +
                                                      scope + ", SignedHeaders=" + signed_headers +
                                                      ", Signature=" + signature);
    return {};
}

/// Makes a presigned URL.
Result<std::string> presign_url(std::string_view method, std::string_view url, const Credentials& credentials,
                                std::string_view region, std::chrono::seconds expires,
                                std::chrono::system_clock::time_point time, std::string_view service) {
    auto valid = check_credentials(credentials);
    if (!valid) {
        return valid.error();
    }
    if (expires.count() < 1 || expires.count() > 7 * 24 * 3600) {
        return fail(ErrorCode::invalid_argument, "A presigned URL must expire after 1 s to 7 days");
    }
    auto parts = split_url(url);
    if (!parts) {
        return parts.error();
    }
    const std::string date = amz_date(time);
    const std::string scope =
        date.substr(0, 8) + "/" + std::string(region) + "/" + std::string(service) + "/aws4_request";
    std::string query = parts.value().query;
    const auto add = [&query](std::string_view name, std::string_view value) {
        if (!query.empty()) {
            query += '&';
        }
        query += std::string(name) + "=" + net::url_encode(value);
    };
    add("X-Amz-Algorithm", "AWS4-HMAC-SHA256");
    add("X-Amz-Credential", credentials.access_key_id + "/" + scope);
    add("X-Amz-Date", date);
    add("X-Amz-Expires", std::to_string(expires.count()));
    if (!credentials.session_token.empty()) {
        add("X-Amz-Security-Token", credentials.session_token);
    }
    add("X-Amz-SignedHeaders", "host");
    const std::string canonical_request = std::string(method) + "\n" + parts.value().path + "\n" +
                                          canonical_query(query) + "\nhost:" + parts.value().host + "\n\nhost\n" +
                                          std::string(unsigned_payload);
    const std::string signature = signature_of(canonical_request, credentials, date, scope, region, service);
    const auto question = url.find('?');
    const std::string base(url.substr(0, question));
    return base + "?" + query + "&X-Amz-Signature=" + signature;
}

}  // namespace dc::object
