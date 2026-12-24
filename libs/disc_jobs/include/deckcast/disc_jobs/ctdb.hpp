// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The lookup of a disc in the CUETools database (CTDB), the download of the repair data and the
/// submission of a rip. The checksums, the check, the repair and the submission form are in core
/// (deckcast/cd/ctdb.hpp).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/ctdb.hpp>
#include <deckcast/net/http.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dc::disc_jobs {

/// Looks up the disc. A disc that the database does not have gives found == false and is not a
/// failure. It fails with io when the server does not answer or gives an error status, and with
/// parse for an answer that is not CTDB XML.
[[nodiscard]] Result<cd::CtdbData> fetch_ctdb(net::HttpClient& http, const cd::Toc& toc);

/// Gets the first `npar` rows of the repair data of an entry (cd::ctdb_parity_bytes()) with a GET
/// request and a Range header. A server that sends the whole file is also accepted. It fails with
/// invalid_argument for an entry with no repair data address, with io when the server does not answer
/// or gives an error status, and with parse when the answer is shorter than the rows.
[[nodiscard]] Result<std::vector<u8>> fetch_ctdb_parity(net::HttpClient& http, const cd::CtdbEntry& entry, int npar);

/// The result of a submission.
struct CtdbSubmitOutcome {
    cd::CtdbSubmitResult result;  ///< The last answer of CTDB.
    int npar{0};                  ///< The rows of repair data that were sent, or 0 when CTDB did not ask for them.
};

/// Sends a rip to CTDB. `full` is the submission with all 16 rows of repair data (see
/// cd::ctdb_reduce_submission()). The first send has no repair data. When CTDB asks for it, the
/// function sends the rows that CTDB asks for. An empty boundary gives a random one. It fails with io
/// when the server does not answer or gives an error status, with parse for an answer that is not
/// CTDB XML, and with invalid_argument for a submission with no repair data.
[[nodiscard]] Result<CtdbSubmitOutcome> submit_ctdb(net::HttpClient& http, const cd::CtdbSubmission& full,
                                                    std::string_view boundary = {});

/// Gives the answer of CTDB in one line, for example "success" or "error (the disc is too short)".
[[nodiscard]] std::string ctdb_submit_summary(const cd::CtdbSubmitResult& result);

}  // namespace dc::disc_jobs
