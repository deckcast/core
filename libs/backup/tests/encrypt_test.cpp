// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/backup/encrypt.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using dc::u8;
using dc::usize;

namespace {

using dc::ErrorCode;
using dc::backup::BackupKey;
using dc::backup::EncryptOptions;

/// A folder in the temporary folder for one test, removed at the end.
class TempFolder {
public:
    /// Makes the folder.
    explicit TempFolder(const std::string& name)
        : path_(std::filesystem::temp_directory_path() / ("dc_backup_test_" + name)) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }

    /// Removes the folder.
    ~TempFolder() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;

    /// Gives a path in the folder.
    [[nodiscard]] std::filesystem::path operator/(const std::string& name) const { return path_ / name; }

private:
    std::filesystem::path path_;
};

/// Writes a whole file.
void write_file(const std::filesystem::path& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

/// Reads a whole file.
std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Gives a key with all bytes set to one value.
BackupKey key_of(u8 value) {
    std::array<u8, dc::backup::key_bytes> bytes{};
    bytes.fill(value);
    return BackupKey(bytes);
}

/// A file of each size around the chunk size decrypts to the same bytes.
TEST(Encrypt, RoundTrip) {
    TempFolder folder("round_trip");
    const auto key = key_of(7);
    EncryptOptions options;
    options.chunk_log2 = 10;
    for (const usize size : {0U, 1U, 1023U, 1024U, 1025U, 3072U, 5000U}) {
        std::string data(size, '\0');
        for (usize i = 0; i < size; ++i) {
            data[i] = static_cast<char>((i * 131U + size) & 0xffU);
        }
        write_file(folder / "plain", data);
        ASSERT_TRUE(dc::backup::encrypt_file(folder / "plain", folder / "enc", key, options).ok()) << size;
        const std::string encrypted = read_file(folder / "enc");
        const usize chunks = size == 0 ? 1 : (size + 1023) / 1024;
        EXPECT_EQ(encrypted.size(), 32 + size + 16 * chunks) << size;
        if (size >= 16) {
            EXPECT_EQ(encrypted.find(data), std::string::npos) << size;
        }
        auto decrypted = dc::backup::decrypt_file(folder / "enc", folder / "out", key);
        ASSERT_TRUE(decrypted.ok()) << size << ": " << decrypted.error().message;
        EXPECT_EQ(read_file(folder / "out"), data) << size;
        EXPECT_EQ(dc::backup::encrypted_key_id(folder / "enc").value(), key.id());
    }
}

/// Two encryptions of one file are different, because each file has its own random nonce.
TEST(Encrypt, RandomNonce) {
    TempFolder folder("nonce");
    write_file(folder / "plain", "the same text");
    const auto key = key_of(1);
    ASSERT_TRUE(dc::backup::encrypt_file(folder / "plain", folder / "a", key).ok());
    ASSERT_TRUE(dc::backup::encrypt_file(folder / "plain", folder / "b", key).ok());
    EXPECT_NE(read_file(folder / "a"), read_file(folder / "b"));
}

/// A wrong key, a changed byte, a lost chunk, a short file and a file that is not encrypted fail,
/// and leave no output.
TEST(Encrypt, Damage) {
    TempFolder folder("damage");
    const auto key = key_of(3);
    EncryptOptions options;
    options.chunk_log2 = 10;
    write_file(folder / "plain", std::string(3000, 'z'));
    ASSERT_TRUE(dc::backup::encrypt_file(folder / "plain", folder / "enc", key, options).ok());
    const std::string good = read_file(folder / "enc");

    EXPECT_EQ(dc::backup::decrypt_file(folder / "enc", folder / "out", key_of(4)).error().code,
              ErrorCode::invalid_argument);
    const auto expect_parse = [&](const std::string& data, const char* what) {
        write_file(folder / "bad", data);
        auto result = dc::backup::decrypt_file(folder / "bad", folder / "out", key);
        ASSERT_FALSE(result.ok()) << what;
        EXPECT_EQ(result.error().code, ErrorCode::parse) << what;
        EXPECT_FALSE(std::filesystem::exists(folder / "out")) << what;
        EXPECT_FALSE(std::filesystem::exists(folder / "out.part")) << what;
    };
    for (const usize at : {usize{20}, usize{40}, good.size() - 1}) {
        std::string changed = good;
        changed[at] = static_cast<char>(changed[at] ^ 1);
        expect_parse(changed, "changed byte");
    }
    // Without its last chunk, the file ends with a chunk that is not marked as the last.
    expect_parse(good.substr(0, 32 + 2 * (1024 + 16)), "lost chunk");
    expect_parse(good.substr(0, good.size() - 5), "short file");
    // Two chunks in a different order.
    std::string swapped = good;
    swapped.replace(32, 1040, good.substr(32 + 1040, 1040));
    swapped.replace(32 + 1040, 1040, good.substr(32, 1040));
    expect_parse(swapped, "swapped chunks");
    expect_parse("DCBAKENC", "short header");
    expect_parse(std::string(100, 'x'), "not encrypted");
}

/// A key file has 32 random bytes, only the owner can read it, and it is never replaced.
TEST(Encrypt, KeyFile) {
    TempFolder folder("key");
    auto made = dc::backup::make_key_file(folder / "backup.key");
    ASSERT_TRUE(made.ok()) << made.error().message;
    EXPECT_EQ(std::filesystem::file_size(folder / "backup.key"), 32U);
    EXPECT_EQ(made.value().id().size(), 16U);
    auto read = dc::backup::read_key_file(folder / "backup.key");
    ASSERT_TRUE(read.ok()) << read.error().message;
    EXPECT_EQ(read.value().bytes(), made.value().bytes());
    EXPECT_EQ(dc::backup::make_key_file(folder / "backup.key").error().code, ErrorCode::conflict);
    EXPECT_EQ(read.value().bytes(), dc::backup::read_key_file(folder / "backup.key").value().bytes());
    auto other = dc::backup::make_key_file(folder / "other.key");
    ASSERT_TRUE(other.ok());
    EXPECT_NE(other.value().bytes(), made.value().bytes());
    write_file(folder / "short.key", "short");
#if !defined(_WIN32)
    std::filesystem::permissions(folder / "short.key",
                                 std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
#endif
    EXPECT_EQ(dc::backup::read_key_file(folder / "short.key").error().code, ErrorCode::parse);
    EXPECT_EQ(dc::backup::read_key_file(folder / "missing.key").error().code, ErrorCode::not_found);
#if !defined(_WIN32)
    std::filesystem::permissions(folder / "backup.key", std::filesystem::perms::group_read,
                                 std::filesystem::perm_options::add);
    EXPECT_EQ(dc::backup::read_key_file(folder / "backup.key").error().code, ErrorCode::invalid_argument);
#endif
}

}  // namespace
