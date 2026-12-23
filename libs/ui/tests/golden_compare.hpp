// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Compares a picture with a stored PNG file. The golden-image tests of dc_ui and dc_app use it.

#include <deckcast/base/types.hpp>
#include <deckcast/ui/image.hpp>

#include <cstdlib>
#include <filesystem>
#include <string>

#include <gtest/gtest.h>

namespace dc::ui {

/// Tells if the environment variable DC_UI_UPDATE_GOLDEN has the value 1.
inline bool update_requested() {
#if defined(_MSC_VER)
    char* buffer = nullptr;
    usize size = 0;
    if (_dupenv_s(&buffer, &size, "DC_UI_UPDATE_GOLDEN") != 0 || buffer == nullptr) {
        return false;
    }
    const bool on = std::string(buffer) == "1";
    std::free(buffer);
    return on;
#else
    const char* value =
        std::getenv("DC_UI_UPDATE_GOLDEN");  // NOLINT(concurrency-mt-unsafe): the tests do not set variables.
    return value != nullptr && std::string(value) == "1";
#endif
}

/// A channel difference up to this value is not a difference. Anti-aliased edges differ a little
/// between compilers and CPUs (fused multiply-add on ARM), and between FreeType and HarfBuzz versions.
inline constexpr int kGoldenTolerance = 48;

/// The largest part of the pixels that can differ by more than kGoldenTolerance.
inline constexpr f64 kGoldenMaxFraction = 0.004;

/// Compares a picture with the file of a name in a folder. A difference fails the test, and the picture goes in the
/// folder golden-failures. With DC_UI_UPDATE_GOLDEN=1, it writes the file instead.
inline void expect_golden(const Image& actual, const std::filesystem::path& folder, const std::string& name) {
    const std::filesystem::path golden = folder / name;

    if (update_requested()) {
        ASSERT_TRUE(write_png(actual, golden).ok());
        GTEST_SKIP() << "Wrote " << golden.string();
    }

    auto expected = read_png(golden);
    ASSERT_TRUE(expected.ok()) << expected.error().message
                               << ". Run the tests with DC_UI_UPDATE_GOLDEN=1 to make the golden image.";
    const ImageDiff diff = compare_images(actual, expected.value(), kGoldenTolerance);
    const bool pass = diff.same_size && diff.over_fraction <= kGoldenMaxFraction;
    if (!pass) {
        // Keep the result and a difference picture next to the test, for the CI artifacts.
        const std::filesystem::path out = std::filesystem::current_path() / "golden-failures";
        std::filesystem::create_directories(out);
        (void)write_png(actual, out / name);
        if (diff.same_size) {
            (void)write_png(diff_image(actual, expected.value(), kGoldenTolerance), out / ("diff_" + name));
        }
        ADD_FAILURE() << name << ": " << diff.over << " pixels differ (" << diff.over_fraction * 100
                      << "%), largest channel difference " << diff.max_channel_delta
                      << (diff.same_size ? "" : ", and the size is not the same") << ". Output in " << out.string();
    }
}

}  // namespace dc::ui
