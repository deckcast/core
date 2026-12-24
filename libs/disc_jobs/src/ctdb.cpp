// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/disc_jobs/ctdb.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <array>
#include <random>
#include <string>

namespace dc::disc_jobs {

namespace {

/// Makes a random multipart boundary of 32 characters.
std::string random_boundary() {
    static constexpr std::string_view kDigits = "0123456789abcdefghijklmnopqrstuvwxyz";
    std::random_device device;
    std::uniform_int_distribution<usize> pick(0, kDigits.size() - 1);
    std::string out = "DeckCast";
    while (out.size() < 32) {
        out += kDigits[pick(device)];
    }
    return out;
}

/// Sends one form and reads the answer.
Result<cd::CtdbSubmitResult> send_form(net::HttpClient& http, const cd::CtdbSubmission& submission,
                                       const std::string& boundary) {
    const auto body = cd::ctdb_submit_body(submission, boundary);
    net::HttpRequest request;
    request.method = "POST";
    request.url = cd::ctdb_submit_url();
    request.headers.emplace_back("Content-Type", "multipart/form-data; boundary=" + boundary);
    request.body.assign(body.begin(), body.end());
    request.timeout = std::chrono::milliseconds(60000);
    auto response = http.send(request);
    if (!response.ok()) {
        return response.error();
    }
    if (response.value().status != 200) {
        return fail(ErrorCode::io, "The CTDB server gave HTTP status " + std::to_string(response.value().status) +
                                       " to the submission");
    }
    return cd::parse_ctdb_submit_response(response.value().body);
}

}  // namespace

/// Sends the lookup and reads the answer. HTTP 404 means that the database does not have the disc.
Result<cd::CtdbData> fetch_ctdb(net::HttpClient& http, const cd::Toc& toc) {
    net::HttpRequest request;
    request.url = cd::ctdb_lookup_url(toc);
    auto response = http.send(request);
    if (!response.ok()) {
        return response.error();
    }
    const auto& r = response.value();
    if (r.status == 404) {
        return cd::CtdbData{};
    }
    if (r.status != 200) {
        return fail(ErrorCode::io, "The CTDB server gave HTTP status " + std::to_string(r.status));
    }
    return cd::parse_ctdb_response(r.body);
}

/// Asks for the bytes of the first rows, and keeps only those bytes of the answer.
Result<std::vector<u8>> fetch_ctdb_parity(net::HttpClient& http, const cd::CtdbEntry& entry, int npar) {
    if (entry.parity_url.empty()) {
        return fail(ErrorCode::invalid_argument, "The CTDB entry has no repair data");
    }
    const auto size = cd::ctdb_parity_bytes(npar);
    net::HttpRequest request;
    request.url = entry.parity_url;
    request.headers.emplace_back("Range", "bytes=0-" + std::to_string(size - 1));
    request.timeout = std::chrono::milliseconds(60000);
    auto response = http.send(request);
    if (!response.ok()) {
        return response.error();
    }
    const auto& r = response.value();
    if (r.status != 200 && r.status != 206) {
        return fail(ErrorCode::io,
                    "The CTDB server gave HTTP status " + std::to_string(r.status) + " for the repair data");
    }
    if (static_cast<s64>(r.body.size()) < size) {
        return fail(ErrorCode::parse, "The CTDB repair data is shorter than " + std::to_string(npar) + " rows");
    }
    return std::vector<u8>(r.body.begin(), r.body.begin() + static_cast<ssize>(size));
}

/// Sends the form without the repair data, then with the rows that CTDB asks for.
Result<CtdbSubmitOutcome> submit_ctdb(net::HttpClient& http, const cd::CtdbSubmission& full,
                                      std::string_view boundary) {
    const std::string mark = boundary.empty() ? random_boundary() : std::string(boundary);
    auto first = cd::ctdb_reduce_submission(full, cd::ctdb_max_parity, false);
    if (!first.ok()) {
        return first.error();
    }
    auto answer = send_form(http, first.value(), mark);
    if (!answer.ok()) {
        return answer.error();
    }
    CtdbSubmitOutcome out;
    out.result = answer.value();
    if (!out.result.parity_needed()) {
        return out;
    }
    const int npar = out.result.npar > 0 ? std::min(out.result.npar, cd::ctdb_max_parity) : cd::ctdb_max_parity;
    auto second = cd::ctdb_reduce_submission(full, npar, true);
    if (!second.ok()) {
        return second.error();
    }
    answer = send_form(http, second.value(), mark);
    if (!answer.ok()) {
        return answer.error();
    }
    out.result = answer.value();
    out.npar = npar;
    return out;
}

/// Adds the message to the status when it says more.
std::string ctdb_submit_summary(const cd::CtdbSubmitResult& result) {
    return result.message.empty() || result.message == result.status ? result.status
                                                                     : result.status + " (" + result.message + ")";
}

}  // namespace dc::disc_jobs
