// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The index of the recordings that a station keeps of its own output (the logger). A recorder writes the files, and
/// this index tells which file has a time, and which files are old enough to remove.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/clockwheel.hpp>
#include <deckcast/db/change_tracked.hpp>
#include <deckcast/db/connection.hpp>

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::broadcast {

using RecordingId = s64;  ///< The key of a recording.

/// One file of the logger.
struct Recording {
    RecordingId id{0};        ///< The key. 0 for a new recording.
    ChannelId channel{0};     ///< The channel.
    std::string source;       ///< What the recorder records, for example "Main output".
    std::string path;         ///< The file, relative to the folder of the logger, with "/". At most 500 bytes.
    s64 starts_ms{0};         ///< The start, UTC.
    s64 ends_ms{0};           ///< The end, UTC. The end of the part on the disk while the recorder writes the file.
    s64 bytes{0};             ///< The size of the file.
    std::string keep_reason;  ///< Why the file must stay, for example "Complaint 12". Empty for the usual keep time.

    /// Tells if the file must stay after the keep time.
    [[nodiscard]] bool kept() const noexcept { return !keep_reason.empty(); }

    friend bool operator==(const Recording&, const Recording&) = default;
};

/// A part of a recording.
struct RecordingPart {
    RecordingId recording{0};  ///< The recording, or 0 for a time without a recording.
    s64 from_ms{0};            ///< The start, UTC.
    s64 to_ms{0};              ///< The end, UTC.
    s64 offset_ms{0};          ///< The start in the file.

    friend bool operator==(const RecordingPart&, const RecordingPart&) = default;
};

/// Finds the parts of the files that make a clip of [from_ms, to_ms). The parts are in the order of their time and have
/// no open time between them: a time without a recording is a part with the recording 0. When two files have the same
/// time, the part uses the first file to its end.
/// @param recordings  The recordings of one source, in the order of their start.
/// @param from_ms     The start of the clip, UTC.
/// @param to_ms       The end of the clip, UTC.
[[nodiscard]] std::vector<RecordingPart> clip_parts(std::span<const Recording> recordings, s64 from_ms, s64 to_ms);

/// The recordings of the channels in one database. For one thread at a time, and not for the audio thread.
///
/// Each write records the entity "recording" with the key of the recording. The index stays when a person removes the
/// channel, because a station must keep its records. The index does not read or remove files.
class RecordingIndex final : public db::ChangeTracked {
public:
    /// Opens or makes the tables in a database. The origin names the program in the change log, for example "air".
    [[nodiscard]] static Result<std::unique_ptr<RecordingIndex>> open(const db::Config& config,
                                                                      std::string_view origin = {});

    /// Uses a connection that is already open.
    [[nodiscard]] static Result<std::unique_ptr<RecordingIndex>> open(std::unique_ptr<db::Connection> connection,
                                                                      std::string_view origin = {});

    /// Adds a recording and gives its key. Add it when the file starts, so that a failure of the computer does not lose
    /// the file.
    [[nodiscard]] Result<RecordingId> add(const Recording& recording);

    /// Changes the end and the size, for example one time in each minute and at the end of the file.
    [[nodiscard]] Result<void> extend(RecordingId recording, s64 ends_ms, s64 bytes);

    /// Gives the recordings of a source that have a part in [from_ms, to_ms), in the order of their start.
    [[nodiscard]] Result<std::vector<Recording>> recordings(ChannelId channel, std::string_view source, s64 from_ms,
                                                            s64 to_ms);

    /// Keeps the recordings of all the sources with a part in [from_ms, to_ms) after the keep time.
    /// @param channel  The channel.
    /// @param from_ms  The start, UTC.
    /// @param to_ms    The end, UTC.
    /// @param reason   Why they must stay. Empty permits their removal again.
    /// @return The number of the recordings.
    [[nodiscard]] Result<s64> keep(ChannelId channel, s64 from_ms, s64 to_ms, std::string_view reason);

    /// Gives the recordings that ended before a time and that no person keeps, the oldest first. Remove the file of
    /// each one, and then call remove().
    /// @param channel    The channel.
    /// @param before_ms  The present time minus the keep time, UTC.
    [[nodiscard]] Result<std::vector<Recording>> expired(ChannelId channel, s64 before_ms);

    /// Removes a recording from the index. A recording that a person keeps gives ErrorCode::conflict.
    [[nodiscard]] Result<void> remove(RecordingId recording);

private:
    /// Takes the open connection and its change log. Use open().
    explicit RecordingIndex(Opened opened);
};

}  // namespace dc::broadcast
