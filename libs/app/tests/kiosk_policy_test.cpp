// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the lockdown files in resources/kiosk. See docs/kiosk.md.

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>

#include <gtest/gtest.h>

namespace {

const std::filesystem::path kiosk_dir = DC_APP_KIOSK_DIR;

/// Each setting of the GNOME file has a lock, so that a guest cannot change it back.
TEST(KioskPolicy, EachGnomeSettingHasALock) {
    const auto folder = kiosk_dir / "linux/etc/dconf/db/local.d";
    std::set<std::string> settings;
    std::set<std::string> locks;
    std::string group;
    std::string line;
    for (std::ifstream in(folder / "90-deckcast-kiosk"); std::getline(in, line);) {
        if (line.starts_with('[')) {
            group = "/" + line.substr(1, line.find(']') - 1) + "/";
        } else if (!line.starts_with('#') && line.find('=') != std::string::npos) {
            settings.insert(group + line.substr(0, line.find('=')));
        }
    }
    for (std::ifstream in(folder / "locks/90-deckcast-kiosk"); std::getline(in, line);) {
        if (line.starts_with('/')) {
            locks.insert(line);
        }
    }
    EXPECT_FALSE(settings.empty());
    EXPECT_EQ(settings, locks);
}

/// Applies and undoes the Windows policies below a test key of the registry.
TEST(KioskPolicy, WindowsScriptAppliesAndUndoes) {
#if defined(_WIN32)
    const auto script =
        (std::filesystem::path(kiosk_dir) / "windows" / "Test-KioskPolicy.ps1").make_preferred().string();
    const std::string command = "powershell -NoProfile -ExecutionPolicy Bypass -File \"" + script + "\"";
    EXPECT_EQ(std::system(command.c_str()), 0);
#else
    GTEST_SKIP() << "Windows only.";
#endif
}

}  // namespace
