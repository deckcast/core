// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The miniaudio settings of dc_audio. Every file that includes miniaudio.h includes this file first,
/// so that all files see the same declarations. dc_audio uses only the device API of miniaudio.
/// dc_media decodes and encodes files.

#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE

#include <miniaudio.h>

static_assert(MA_VERSION_MAJOR == 0 && MA_VERSION_MINOR == 11 && MA_VERSION_REVISION >= 21,
              "dc_audio needs miniaudio 0.11.21 or a later 0.11 version");
