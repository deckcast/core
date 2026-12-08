// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/drive.hpp>

namespace dc::cd {

/// Gives unsupported: this system has no SCSI back end yet (macOS needs IOKit).
Result<std::unique_ptr<ScsiTransport>> open_scsi_transport(const std::string& device) {
    return fail(ErrorCode::unsupported, "CD drive access is not available on this system (" + device + ")");
}

/// Gives no drives: this system has no SCSI back end yet.
std::vector<std::string> list_cd_drives() {
    return {};
}

}  // namespace dc::cd
