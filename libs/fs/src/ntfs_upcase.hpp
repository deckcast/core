// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The simple upper case mappings of the Basic Multilingual Plane, from the Unicode Character Database 15.1, as
// runs: the first code unit, the count, the step between the code units, and the value to add to each one.
// Each run maps first + i * step to first + i * step + delta.

#pragma once

#include <deckcast/base/types.hpp>

#include <array>

namespace dc::fs::ntfs_detail {

/// One run of the upper case table.
struct UpcaseRun {
    u16 first;  ///< The first code unit.
    u16 count;  ///< The code units in the run.
    u8 step;    ///< 1 or 2: the distance between the code units.
    s32 delta;  ///< The value to add to get the upper case code unit.
};

/// The runs, in the order of the first code unit.
inline constexpr std::array kUpcaseRuns = {
    UpcaseRun{0x0061, 26, 1, -32},   UpcaseRun{0x00B5, 1, 1, 743},    UpcaseRun{0x00E0, 23, 1, -32},
    UpcaseRun{0x00F8, 7, 1, -32},    UpcaseRun{0x00FF, 1, 1, 121},    UpcaseRun{0x0101, 24, 2, -1},
    UpcaseRun{0x0131, 1, 1, -232},   UpcaseRun{0x0133, 3, 2, -1},     UpcaseRun{0x013A, 8, 2, -1},
    UpcaseRun{0x014B, 23, 2, -1},    UpcaseRun{0x017A, 3, 2, -1},     UpcaseRun{0x017F, 1, 1, -300},
    UpcaseRun{0x0180, 1, 1, 195},    UpcaseRun{0x0183, 2, 2, -1},     UpcaseRun{0x0188, 1, 1, -1},
    UpcaseRun{0x018C, 1, 1, -1},     UpcaseRun{0x0192, 1, 1, -1},     UpcaseRun{0x0195, 1, 1, 97},
    UpcaseRun{0x0199, 1, 1, -1},     UpcaseRun{0x019A, 1, 1, 163},    UpcaseRun{0x019E, 1, 1, 130},
    UpcaseRun{0x01A1, 3, 2, -1},     UpcaseRun{0x01A8, 1, 1, -1},     UpcaseRun{0x01AD, 1, 1, -1},
    UpcaseRun{0x01B0, 1, 1, -1},     UpcaseRun{0x01B4, 2, 2, -1},     UpcaseRun{0x01B9, 1, 1, -1},
    UpcaseRun{0x01BD, 1, 1, -1},     UpcaseRun{0x01BF, 1, 1, 56},     UpcaseRun{0x01C5, 1, 1, -1},
    UpcaseRun{0x01C6, 1, 1, -2},     UpcaseRun{0x01C8, 1, 1, -1},     UpcaseRun{0x01C9, 1, 1, -2},
    UpcaseRun{0x01CB, 1, 1, -1},     UpcaseRun{0x01CC, 1, 1, -2},     UpcaseRun{0x01CE, 8, 2, -1},
    UpcaseRun{0x01DD, 1, 1, -79},    UpcaseRun{0x01DF, 9, 2, -1},     UpcaseRun{0x01F2, 1, 1, -1},
    UpcaseRun{0x01F3, 1, 1, -2},     UpcaseRun{0x01F5, 1, 1, -1},     UpcaseRun{0x01F9, 20, 2, -1},
    UpcaseRun{0x0223, 9, 2, -1},     UpcaseRun{0x023C, 1, 1, -1},     UpcaseRun{0x023F, 2, 1, 10815},
    UpcaseRun{0x0242, 1, 1, -1},     UpcaseRun{0x0247, 5, 2, -1},     UpcaseRun{0x0250, 1, 1, 10783},
    UpcaseRun{0x0251, 1, 1, 10780},  UpcaseRun{0x0252, 1, 1, 10782},  UpcaseRun{0x0253, 1, 1, -210},
    UpcaseRun{0x0254, 1, 1, -206},   UpcaseRun{0x0256, 2, 1, -205},   UpcaseRun{0x0259, 1, 1, -202},
    UpcaseRun{0x025B, 1, 1, -203},   UpcaseRun{0x025C, 1, 1, 42319},  UpcaseRun{0x0260, 1, 1, -205},
    UpcaseRun{0x0261, 1, 1, 42315},  UpcaseRun{0x0263, 1, 1, -207},   UpcaseRun{0x0265, 1, 1, 42280},
    UpcaseRun{0x0266, 1, 1, 42308},  UpcaseRun{0x0268, 1, 1, -209},   UpcaseRun{0x0269, 1, 1, -211},
    UpcaseRun{0x026A, 1, 1, 42308},  UpcaseRun{0x026B, 1, 1, 10743},  UpcaseRun{0x026C, 1, 1, 42305},
    UpcaseRun{0x026F, 1, 1, -211},   UpcaseRun{0x0271, 1, 1, 10749},  UpcaseRun{0x0272, 1, 1, -213},
    UpcaseRun{0x0275, 1, 1, -214},   UpcaseRun{0x027D, 1, 1, 10727},  UpcaseRun{0x0280, 1, 1, -218},
    UpcaseRun{0x0282, 1, 1, 42307},  UpcaseRun{0x0283, 1, 1, -218},   UpcaseRun{0x0287, 1, 1, 42282},
    UpcaseRun{0x0288, 1, 1, -218},   UpcaseRun{0x0289, 1, 1, -69},    UpcaseRun{0x028A, 2, 1, -217},
    UpcaseRun{0x028C, 1, 1, -71},    UpcaseRun{0x0292, 1, 1, -219},   UpcaseRun{0x029D, 1, 1, 42261},
    UpcaseRun{0x029E, 1, 1, 42258},  UpcaseRun{0x0345, 1, 1, 84},     UpcaseRun{0x0371, 2, 2, -1},
    UpcaseRun{0x0377, 1, 1, -1},     UpcaseRun{0x037B, 3, 1, 130},    UpcaseRun{0x03AC, 1, 1, -38},
    UpcaseRun{0x03AD, 3, 1, -37},    UpcaseRun{0x03B1, 17, 1, -32},   UpcaseRun{0x03C2, 1, 1, -31},
    UpcaseRun{0x03C3, 9, 1, -32},    UpcaseRun{0x03CC, 1, 1, -64},    UpcaseRun{0x03CD, 2, 1, -63},
    UpcaseRun{0x03D0, 1, 1, -62},    UpcaseRun{0x03D1, 1, 1, -57},    UpcaseRun{0x03D5, 1, 1, -47},
    UpcaseRun{0x03D6, 1, 1, -54},    UpcaseRun{0x03D7, 1, 1, -8},     UpcaseRun{0x03D9, 12, 2, -1},
    UpcaseRun{0x03F0, 1, 1, -86},    UpcaseRun{0x03F1, 1, 1, -80},    UpcaseRun{0x03F2, 1, 1, 7},
    UpcaseRun{0x03F3, 1, 1, -116},   UpcaseRun{0x03F5, 1, 1, -96},    UpcaseRun{0x03F8, 1, 1, -1},
    UpcaseRun{0x03FB, 1, 1, -1},     UpcaseRun{0x0430, 32, 1, -32},   UpcaseRun{0x0450, 16, 1, -80},
    UpcaseRun{0x0461, 17, 2, -1},    UpcaseRun{0x048B, 27, 2, -1},    UpcaseRun{0x04C2, 7, 2, -1},
    UpcaseRun{0x04CF, 1, 1, -15},    UpcaseRun{0x04D1, 48, 2, -1},    UpcaseRun{0x0561, 38, 1, -48},
    UpcaseRun{0x10D0, 43, 1, 3008},  UpcaseRun{0x10FD, 3, 1, 3008},   UpcaseRun{0x13F8, 6, 1, -8},
    UpcaseRun{0x1C80, 1, 1, -6254},  UpcaseRun{0x1C81, 1, 1, -6253},  UpcaseRun{0x1C82, 1, 1, -6244},
    UpcaseRun{0x1C83, 2, 1, -6242},  UpcaseRun{0x1C85, 1, 1, -6243},  UpcaseRun{0x1C86, 1, 1, -6236},
    UpcaseRun{0x1C87, 1, 1, -6181},  UpcaseRun{0x1C88, 1, 1, 35266},  UpcaseRun{0x1D79, 1, 1, 35332},
    UpcaseRun{0x1D7D, 1, 1, 3814},   UpcaseRun{0x1D8E, 1, 1, 35384},  UpcaseRun{0x1E01, 75, 2, -1},
    UpcaseRun{0x1E9B, 1, 1, -59},    UpcaseRun{0x1EA1, 48, 2, -1},    UpcaseRun{0x1F00, 8, 1, 8},
    UpcaseRun{0x1F10, 6, 1, 8},      UpcaseRun{0x1F20, 8, 1, 8},      UpcaseRun{0x1F30, 8, 1, 8},
    UpcaseRun{0x1F40, 6, 1, 8},      UpcaseRun{0x1F51, 4, 2, 8},      UpcaseRun{0x1F60, 8, 1, 8},
    UpcaseRun{0x1F70, 2, 1, 74},     UpcaseRun{0x1F72, 4, 1, 86},     UpcaseRun{0x1F76, 2, 1, 100},
    UpcaseRun{0x1F78, 2, 1, 128},    UpcaseRun{0x1F7A, 2, 1, 112},    UpcaseRun{0x1F7C, 2, 1, 126},
    UpcaseRun{0x1FB0, 2, 1, 8},      UpcaseRun{0x1FBE, 1, 1, -7205},  UpcaseRun{0x1FD0, 2, 1, 8},
    UpcaseRun{0x1FE0, 2, 1, 8},      UpcaseRun{0x1FE5, 1, 1, 7},      UpcaseRun{0x214E, 1, 1, -28},
    UpcaseRun{0x2170, 16, 1, -16},   UpcaseRun{0x2184, 1, 1, -1},     UpcaseRun{0x24D0, 26, 1, -26},
    UpcaseRun{0x2C30, 48, 1, -48},   UpcaseRun{0x2C61, 1, 1, -1},     UpcaseRun{0x2C65, 1, 1, -10795},
    UpcaseRun{0x2C66, 1, 1, -10792}, UpcaseRun{0x2C68, 3, 2, -1},     UpcaseRun{0x2C73, 1, 1, -1},
    UpcaseRun{0x2C76, 1, 1, -1},     UpcaseRun{0x2C81, 50, 2, -1},    UpcaseRun{0x2CEC, 2, 2, -1},
    UpcaseRun{0x2CF3, 1, 1, -1},     UpcaseRun{0x2D00, 38, 1, -7264}, UpcaseRun{0x2D27, 1, 1, -7264},
    UpcaseRun{0x2D2D, 1, 1, -7264},  UpcaseRun{0xA641, 23, 2, -1},    UpcaseRun{0xA681, 14, 2, -1},
    UpcaseRun{0xA723, 7, 2, -1},     UpcaseRun{0xA733, 31, 2, -1},    UpcaseRun{0xA77A, 2, 2, -1},
    UpcaseRun{0xA77F, 5, 2, -1},     UpcaseRun{0xA78C, 1, 1, -1},     UpcaseRun{0xA791, 2, 2, -1},
    UpcaseRun{0xA794, 1, 1, 48},     UpcaseRun{0xA797, 10, 2, -1},    UpcaseRun{0xA7B5, 8, 2, -1},
    UpcaseRun{0xA7C8, 2, 2, -1},     UpcaseRun{0xA7D1, 1, 1, -1},     UpcaseRun{0xA7D7, 2, 2, -1},
    UpcaseRun{0xA7F6, 1, 1, -1},     UpcaseRun{0xAB53, 1, 1, -928},   UpcaseRun{0xAB70, 80, 1, -38864},
    UpcaseRun{0xFF41, 26, 1, -32},
};

}  // namespace dc::fs::ntfs_detail
