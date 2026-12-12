// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/about.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <string>

using dc::usize;

namespace dc::test {
/// Gives the About data that dc_add_about made from tests/about_fixture.
dc::AboutInfo about_fixture();
}  // namespace dc::test

namespace {

/// Finds a component by name, or gives nullptr.
const dc::AboutComponent* find(const dc::AboutInfo& info, std::string_view name) {
    const auto it = std::find_if(info.components.begin(), info.components.end(),
                                 [&](const dc::AboutComponent& c) { return c.name == name; });
    return it == info.components.end() ? nullptr : &*it;
}

/// Checks the fields of the program that dc_add_about writes.
TEST(About, GeneratedProgramFields) {
    const dc::AboutInfo info = dc::test::about_fixture();
    EXPECT_EQ(info.product, "DeckCast Test");
    EXPECT_EQ(info.version, "1.2.3");
    EXPECT_EQ(info.description, "The test program of dc_base");
    EXPECT_EQ(info.repository, "https://github.com/deckcast/core");
    EXPECT_EQ(info.license, "GPL-3.0-or-later");
    EXPECT_NE(info.license_text.find("GNU GENERAL PUBLIC LICENSE"), std::string_view::npos);
    EXPECT_EQ(info.authors, "the DeckCast authors");
    EXPECT_EQ(info.first_year, 2026);
    EXPECT_EQ(info.core_version, "0.1.0");
    EXPECT_EQ(info.core_license, "GPL-3.0-or-later");
    EXPECT_NE(info.core_license_text.find("GNU GENERAL PUBLIC LICENSE"), std::string_view::npos);
}

/// Checks that the vcpkg ports become components with the version, the licence and the notice of their files.
TEST(About, GeneratedVcpkgComponents) {
    const dc::AboutInfo info = dc::test::about_fixture();
    const dc::AboutComponent* zlib = find(info, "zlib");
    ASSERT_NE(zlib, nullptr);
    EXPECT_EQ(zlib->version, "1.3.1");
    EXPECT_EQ(zlib->license, "Zlib");
    EXPECT_EQ(zlib->homepage, "https://www.zlib.net/");
    EXPECT_EQ(zlib->kind, "library");
    EXPECT_NE(zlib->notice.find("zlib test licence text."), std::string_view::npos);

    // The port version "#1" is removed, and a port with no copyright file has no notice.
    const dc::AboutComponent* taglib = find(info, "taglib");
    ASSERT_NE(taglib, nullptr);
    EXPECT_EQ(taglib->version, "2.0.2");
    EXPECT_EQ(taglib->license, "LGPL-2.1-only OR MPL-1.1");
    EXPECT_TRUE(taglib->homepage.empty());
    EXPECT_TRUE(taglib->notice.empty());
}

/// Checks that test libraries and vcpkg helper ports are not in the list.
TEST(About, ExcludesTestAndToolPorts) {
    const dc::AboutInfo info = dc::test::about_fixture();
    EXPECT_EQ(find(info, "gtest"), nullptr);
    EXPECT_EQ(find(info, "vcpkg-cmake"), nullptr);
}

/// Checks that a component from dc_about_add_component is in the list with its kind and licence text.
TEST(About, IncludesAddedComponents) {
    const dc::AboutInfo info = dc::test::about_fixture();
    const dc::AboutComponent* model = find(info, "test-model");
    ASSERT_NE(model, nullptr);
    EXPECT_EQ(model->kind, "model");
    EXPECT_EQ(model->version, "3");
    EXPECT_EQ(model->license, "CC-BY-4.0");
    EXPECT_NE(model->notice.find("Test model weights licence text."), std::string_view::npos);
}

/// Checks that the components are sorted by name without case.
TEST(About, ComponentsAreSorted) {
    const dc::AboutInfo info = dc::test::about_fixture();
    const auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return s;
    };
    for (usize i = 1; i < info.components.size(); ++i) {
        EXPECT_LE(lower(info.components[i - 1].name), lower(info.components[i].name));
    }
}

/// Checks the core version line, and that the current year is a real year.
TEST(About, CoreLineAndYear) {
    dc::AboutInfo info;
    info.core_version = "0.1.0";
    info.core_build = "42acd4b";
    EXPECT_EQ(dc::about_core_line(info), "Core version 0.1.0 (42acd4b)");
    EXPECT_GE(dc::current_year(), 2024);
}

/// Checks the version line with and without a source revision.
TEST(About, VersionLine) {
    dc::AboutInfo info;
    info.version = "0.1.0";
    EXPECT_EQ(dc::about_version_line(info), "Version 0.1.0");
    info.build = "51e67db";
    EXPECT_EQ(dc::about_version_line(info), "Version 0.1.0 (51e67db)");
    info.version.clear();
    EXPECT_EQ(dc::about_version_line(info), "Version unknown (51e67db)");
}

/// Checks the short text for --version.
TEST(About, FormatAbout) {
    dc::AboutInfo info;
    info.product = "DeckCast Label";
    info.version = "0.1.0";
    info.repository = "https://github.com/deckcast/label";
    info.license = "GPL-3.0-or-later";
    info.components.push_back({"taglib", "2.0.2", "LGPL-2.1-only OR MPL-1.1", "", "library", {}});
    const std::string text = dc::format_about(info);
    EXPECT_NE(text.find("DeckCast Label Version 0.1.0\n"), std::string::npos);
    EXPECT_NE(text.find("Core version unknown\n"), std::string::npos);
    EXPECT_NE(text.find("Built by the DeckCast authors, 2026"), std::string::npos);
    EXPECT_NE(text.find("Source code: https://github.com/deckcast/label\n"), std::string::npos);
    EXPECT_NE(text.find("Licence: GPL-3.0-or-later\n"), std::string::npos);
    EXPECT_NE(text.find("  taglib 2.0.2 (LGPL-2.1-only OR MPL-1.1)\n"), std::string::npos);
}

/// Checks that the notices text has the licence of the program and the notice of each component.
TEST(About, FormatNotices) {
    const dc::AboutInfo info = dc::test::about_fixture();
    const std::string text = dc::format_notices(info);
    EXPECT_EQ(text.rfind("DeckCast Test Version 1.2.3", 0), 0u);
    EXPECT_NE(text.find("GNU GENERAL PUBLIC LICENSE"), std::string::npos);
    // The program first, then core, then the components.
    const auto core = text.find("DeckCast core 0.1.0\n===================\n");
    const auto zlib = text.find("zlib 1.3.1\n==========\n");
    EXPECT_NE(core, std::string::npos);
    EXPECT_NE(zlib, std::string::npos);
    EXPECT_LT(core, zlib);
    EXPECT_NE(text.find("zlib test licence text."), std::string::npos);
    EXPECT_NE(text.find("No notice text is available."), std::string::npos);  // taglib
}

}  // namespace
