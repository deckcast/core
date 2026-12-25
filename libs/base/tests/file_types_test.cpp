// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/file_types.hpp>
#include <deckcast/base/process.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace dc::test {
/// Gives the types of file_types_fixture.json. dc_add_file_types makes this function.
FileTypeSet file_types_fixture();
}  // namespace dc::test

namespace dc {
namespace {

/// Gives the text of the value, or "(none)".
std::string data_of(const std::vector<RegistryValue>& values, std::string_view key, std::string_view name) {
    const auto it = std::find_if(values.begin(), values.end(),
                                 [&](const RegistryValue& v) { return v.key == key && v.name == name; });
    return it == values.end() ? "(none)" : it->data;
}

/// Checks that CMake gives all the data of the JSON file to the program.
TEST(FileTypes, ComeFromTheJsonFile) {
    const auto set = test::file_types_fixture();
    EXPECT_EQ(set.program, "deckcast-test");
    EXPECT_EQ(set.title, "DeckCast Test");
    EXPECT_EQ(set.description, "The test program of dc_base");
    EXPECT_FALSE(set.multiple);
    ASSERT_EQ(set.types.size(), 3U);
    EXPECT_EQ(set.types[0].name, "Test & project");
    EXPECT_EQ(set.types[0].role, FileTypeRole::owner);
    EXPECT_NE(set.types[0].mime_xml.find("<comment>Test &amp; project</comment>"), std::string::npos);
    EXPECT_NE(set.types[0].mime_xml.find("<sub-class-of type=\"application/json\"/>"), std::string::npos);
    EXPECT_NE(set.types[0].mime_xml.find("<glob pattern=\"*.dctestproject\"/>"), std::string::npos);
    EXPECT_EQ(set.types[1].extensions, (std::vector<std::string>{".dctestimage", ".dctestimg"}));
    EXPECT_EQ(set.types[1].role, FileTypeRole::preferred);
    EXPECT_EQ(set.types[2].mime_types, (std::vector<std::string>{"application/vnd.efi.iso", "application/x-cd-image"}));
    EXPECT_TRUE(set.types[2].mime_xml.empty());
    EXPECT_EQ(set.types[2].role, FileTypeRole::alternate);
}

/// Checks the search by file name.
TEST(FileTypes, FindsTheTypeOfAFile) {
    const auto set = test::file_types_fixture();
    ASSERT_NE(set.find("/a/b.DCTestImg"), nullptr);
    EXPECT_EQ(set.find("/a/b.DCTestImg")->id, "test-image");
    EXPECT_EQ(set.find("/a/b.txt"), nullptr);
    EXPECT_EQ(set.find("/a/b"), nullptr);
}

/// Checks the registry data: the program owns only its own keys, and claims an image only when it is free.
TEST(FileTypes, WindowsValues) {
    const auto set = test::file_types_fixture();
    const auto w = windows_file_types(set, "C:\\Deck Cast\\deckcast-test.exe");
    const std::string command = "\"C:\\Deck Cast\\deckcast-test.exe\" \"%1\"";
    const std::string classes = "Software\\Classes\\";
    EXPECT_EQ(data_of(w.values, classes + "DeckCast.Test.testproject", ""), "Test & project");
    EXPECT_EQ(data_of(w.values, classes + "DeckCast.Test.testproject\\shell\\open\\command", ""), command);
    EXPECT_EQ(data_of(w.values, classes + ".dctestproject", ""), "DeckCast.Test.testproject");
    EXPECT_EQ(data_of(w.values, classes + "Applications\\deckcast-test.exe\\SupportedTypes", ".dctestiso"), "");
    EXPECT_EQ(data_of(w.values, "Software\\DeckCast\\deckcast-test\\Capabilities\\FileAssociations", ".dctestimg"),
              "DeckCast.Test.testimage");
    EXPECT_EQ(data_of(w.shared_values, "Software\\RegisteredApplications", "DeckCast Test"),
              "Software\\DeckCast\\deckcast-test\\Capabilities");
    EXPECT_EQ(data_of(w.shared_values, classes + ".dctestiso\\OpenWithProgids", "DeckCast.Test.testiso"), "");

    // The image is a default only when it is free, and the ISO image is never a default.
    EXPECT_EQ(data_of(w.defaults, classes + ".dctestimage", ""), "DeckCast.Test.testimage");
    EXPECT_EQ(data_of(w.values, classes + ".dctestimage", ""), "(none)");
    EXPECT_EQ(data_of(w.defaults, classes + ".dctestiso", ""), "(none)");

    // Remove deletes the extension of the project, and keeps the extensions that other programs use.
    const auto has_key = [&](const std::string& key) {
        return std::find(w.keys.begin(), w.keys.end(), key) != w.keys.end();
    };
    EXPECT_TRUE(has_key(classes + ".dctestproject"));
    EXPECT_FALSE(has_key(classes + ".dctestimage"));
    EXPECT_FALSE(has_key(classes + ".dctestiso"));
    // Windows permits 39 characters in the name of a class.
    for (const auto& type : set.types) {
        EXPECT_LE(windows_class(set, type).size(), 39U);
    }
}

/// Checks the menu entry and the MIME types for a program path with a space and a dollar sign.
TEST(FileTypes, LinuxFiles) {
    auto set = test::file_types_fixture();
    const auto files = linux_file_types(set, "/opt/Deck $Cast/deckcast-test", "/home/a/.local/share");
    ASSERT_EQ(files.size(), 2U);
    EXPECT_EQ(files[0].file, std::filesystem::path("/home/a/.local/share/applications/deckcast-test.desktop"));
    EXPECT_NE(files[0].text.find("\nExec=\"/opt/Deck \\\\$Cast/deckcast-test\" %f\n"), std::string::npos)
        << files[0].text;
    EXPECT_NE(files[0].text.find("\nMimeType=application/vnd.deckcast.test-project+json;application/x-dc-test-image;"
                                 "application/vnd.efi.iso;application/x-cd-image;\n"),
              std::string::npos)
        << files[0].text;
    EXPECT_NE(files[0].text.find("\nIcon=deckcast-test\n"), std::string::npos);
    EXPECT_EQ(files[1].file, std::filesystem::path("/home/a/.local/share/mime/packages/deckcast-test.xml"));
    EXPECT_NE(files[1].text.find("application/x-dc-test-image"), std::string::npos);
    EXPECT_EQ(files[1].text.find("application/x-cd-image"), std::string::npos);

    set.multiple = true;
    EXPECT_NE(linux_file_types(set, "/a/b", "/c")[0].text.find("Exec=\"/a/b\" %F\n"), std::string::npos);
}

/// Checks the quotes for a shell and for a desktop entry.
TEST(FileTypes, Quotes) {
    EXPECT_EQ(shell_quote("it's"), "'it'\\''s'");
    EXPECT_EQ(desktop_exec_quote("/a b/$c"), "\"/a b/\\\\$c\"");
    EXPECT_EQ(desktop_exec_quote("50%\\"), "\"50%%\\\\\\\\\"");
}

/// Checks that the program finds its own file.
TEST(FileTypes, CurrentProgram) {
    EXPECT_TRUE(std::filesystem::is_regular_file(current_program())) << current_program();
    EXPECT_EQ(current_program().stem(), "dc_base_tests");
}

/// Checks that an install with no program fails and writes nothing.
TEST(FileTypes, NeedsAProgram) {
    const auto installed = install_file_types(test::file_types_fixture(), {});
    ASSERT_FALSE(installed.ok());
    EXPECT_EQ(installed.error().code, ErrorCode::not_found);
}

#if defined(_WIN32)
/// Registers the test types in the registry of the user, keeps the default of another program, and removes the types.
TEST(FileTypes, InstallsAndRemovesOnWindows) {
    const auto set = test::file_types_fixture();
    const std::string other_key = "Software\\Classes\\.dctestimg";
    const std::vector<RegistryValue> other{{other_key, "", "Other.Program"}};
    ASSERT_TRUE(write_user_registry(other).ok());

    ASSERT_TRUE(install_file_types(set, "C:\\deckcast-test.exe").ok());
    EXPECT_TRUE(file_types_installed(set, "C:\\deckcast-test.exe"));
    EXPECT_FALSE(file_types_installed(set, "D:\\deckcast-test.exe"));
    EXPECT_EQ(registry_class_default(".dctestproject"), "DeckCast.Test.testproject");
    EXPECT_EQ(registry_class_default(".dctestimage"), "DeckCast.Test.testimage");
    EXPECT_EQ(registry_class_default(".dctestimg"), "Other.Program");
    EXPECT_EQ(registry_class_default(".dctestiso"), "");

    const auto removed = remove_file_types(set);
    ASSERT_TRUE(removed.ok()) << removed.error().message;
    EXPECT_FALSE(file_types_installed(set, "C:\\deckcast-test.exe"));
    EXPECT_FALSE(user_registry_key_exists("Software\\Classes\\.dctestproject"));
    EXPECT_EQ(registry_class_default(".dctestimage"), "");
    EXPECT_EQ(registry_class_default(".dctestimg"), "Other.Program");
    const auto again = remove_file_types(set);
    ASSERT_TRUE(again.ok());
    EXPECT_TRUE(again.value().empty());

    for (const char* key : {".dctestimage", ".dctestimg", ".dctestiso"}) {
        (void)remove_user_registry_key(std::string("Software\\Classes\\") + key);
    }
    EXPECT_FALSE(remove_user_registry_key("").ok());
}
#elif defined(__APPLE__)
/// A program outside an app bundle has no file types on macOS.
TEST(FileTypes, NeedsABundleOnMacOs) {
    const auto set = test::file_types_fixture();
    EXPECT_FALSE(install_file_types(set, "/usr/local/bin/deckcast-test").ok());
    EXPECT_FALSE(file_types_installed(set, "/usr/local/bin/deckcast-test"));
    EXPECT_TRUE(file_types_installed(set, "/Applications/Test.app/Contents/MacOS/deckcast-test"));
    EXPECT_EQ(remove_file_types(set).error().code, ErrorCode::unsupported);
}
#else
/// Writes the files in a test folder, uses the icon of the package, and removes the files.
TEST(FileTypes, InstallsAndRemovesOnLinux) {
    const auto set = test::file_types_fixture();
    const auto root = std::filesystem::path(testing::TempDir()) / "dc-file-types-test";
    std::filesystem::remove_all(root);
    const auto icon = root / "app/share/icons/hicolor/256x256/apps/deckcast-test.png";
    std::filesystem::create_directories(icon.parent_path());
    std::ofstream(icon) << "png";
    const auto data = root / "data";
    const auto program = root / "app/bin/deckcast-test";
    EXPECT_FALSE(file_types_installed(set, program, data));

    const auto lines = install_file_types(set, program, data);
    ASSERT_TRUE(lines.ok()) << lines.error().message;
    EXPECT_EQ(lines.value().size(), 2U);
    EXPECT_TRUE(file_types_installed(set, program, data));
    EXPECT_FALSE(file_types_installed(set, "/other/deckcast-test", data));
    std::ifstream in(data / "applications/deckcast-test.desktop");
    const std::string entry{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    EXPECT_NE(entry.find("\nIcon=" + icon.string() + "\n"), std::string::npos) << entry;

    const auto removed = remove_file_types(set, data);
    ASSERT_TRUE(removed.ok()) << removed.error().message;
    EXPECT_EQ(removed.value().size(), 2U);
    EXPECT_FALSE(file_types_installed(set, program, data));
    EXPECT_FALSE(std::filesystem::exists(data / "mime/packages/deckcast-test.xml"));
    EXPECT_TRUE(remove_file_types(set, data).value().empty());
    std::filesystem::remove_all(root);
}
#endif

}  // namespace
}  // namespace dc
