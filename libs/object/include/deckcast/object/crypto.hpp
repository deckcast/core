// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The hash functions of the S3 API. They are in dc_base (deckcast/base/crypto.hpp); this header
/// gives them the names of dc_object also.

#include <deckcast/base/crypto.hpp>

namespace dc::object {

using dc::hmac_sha256;
using dc::Sha256;
using dc::sha256;
using dc::Sha256Digest;
using dc::to_base64;
using dc::to_hex;

}  // namespace dc::object
