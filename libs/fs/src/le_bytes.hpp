// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The byte-order helpers of dc_base (deckcast/base/byte_order.hpp) in the namespace of the library sources. A reader
/// or a writer must not make its own copy of these helpers.

#include <deckcast/base/byte_order.hpp>

namespace dc::fs::detail {

using endian::append_be;
using endian::append_le;
using endian::be16;
using endian::be24;
using endian::be32;
using endian::be64;
using endian::get_be;
using endian::get_le;
using endian::le16;
using endian::le24;
using endian::le32;
using endian::le64;
using endian::les32;
using endian::put_be;
using endian::put_be16;
using endian::put_be32;
using endian::put_be64;
using endian::put_le;
using endian::put_le16;
using endian::put_le32;
using endian::put_le64;

}  // namespace dc::fs::detail
