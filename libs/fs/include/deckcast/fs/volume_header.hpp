// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The header of a volume: the identifiers and the dates that a builder writes into the volume
/// descriptors. A program can set each field. dc_fs does not know the name of the program, so the
/// program gives the defaults: its name and version, and the current date and time.

#include <deckcast/base/types.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <string>
#include <string_view>

namespace dc::fs {

/// The header fields of a volume. The builders write each field in the form of the file system:
/// ISO 9660 writes upper case, Joliet writes UCS-2 and keeps the case.
struct VolumeHeader {
    std::string label;               ///< The volume label, for example "PHOTOS_2026".
    std::string system;              ///< The system identifier, for example "WIN32".
    std::string volume_set;          ///< The volume set identifier.
    std::string publisher;           ///< The publisher.
    std::string preparer;            ///< The data preparer, for example "DeckCast Dub 0.2.0".
    std::string application;         ///< The application that wrote the volume, for example "DeckCast Dub 0.2.0".
    std::string copyright_file;      ///< The name of the copyright file in the root folder.
    std::string abstract_file;       ///< The name of the abstract file in the root folder.
    std::string bibliographic_file;  ///< The name of the bibliographic file in the root folder.
    DateTime created;                ///< The creation date of the volume.
    DateTime modified;               ///< The modification date of the volume.
    DateTime expires;                ///< The date after which the volume is out of date. Not set means never.
    DateTime effective;              ///< The date from which the volume can be used.

    /// Compares all fields.
    friend bool operator==(const VolumeHeader&, const VolumeHeader&) = default;
};

/// Gives the header of a new volume. The preparer and the application are the program, for
/// example "DeckCast Dub 0.2.0". The creation, modification and effective dates are now. The
/// volume does not expire.
[[nodiscard]] VolumeHeader default_header(std::string_view program, std::string_view label, const DateTime& now);

/// Gives the header for a change to an existing volume: all fields stay as they are, and the
/// modification date becomes now.
[[nodiscard]] VolumeHeader updated_header(VolumeHeader existing, const DateTime& now);

/// Gives the header of a volume that the ISO 9660 reader opened.
[[nodiscard]] VolumeHeader header_of(const VolumeInfo& info);

/// Gives the current date and time in the local time zone, with the offset from UTC.
[[nodiscard]] DateTime now_local();

}  // namespace dc::fs
