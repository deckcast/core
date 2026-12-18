// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "mount_block_internal.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// The output of the diskpart commands "san" and "automount" on an English Windows.
constexpr std::string_view diskpart_online =
    "Microsoft DiskPart version 10.0.22621.1\r\n\r\nSAN Policy  : Online All\r\n\r\n"
    "Automatic mounting of new volumes enabled.\r\n\r\nLeaving DiskPart...\r\n";

/// One call to a FakeRunner.
struct Call {
    std::vector<std::string> argv;  ///< The program and its arguments.
    std::string input;              ///< The input.
};

/// A ProcessRunner that records the calls and gives the answer of a function.
class FakeRunner {
public:
    /// Takes the function that answers a call.
    explicit FakeRunner(std::function<ProcessResult(const Call&)> answer) : answer_(std::move(answer)) {}

    /// Gives the ProcessRunner.
    [[nodiscard]] ProcessRunner runner() {
        return [this](const std::vector<std::string>& argv, std::string_view input) -> Result<ProcessResult> {
            calls_.push_back(Call{argv, std::string(input)});
            return answer_(calls_.back());
        };
    }

    /// Gives the calls.
    [[nodiscard]] const std::vector<Call>& calls() const noexcept { return calls_; }

private:
    std::function<ProcessResult(const Call&)> answer_;
    std::vector<Call> calls_;
};

/// Joins the arguments of a call with spaces.
std::string joined(const Call& call) {
    std::string out;
    for (const auto& arg : call.argv) {
        out += (out.empty() ? "" : " ") + arg;
    }
    return out;
}

/// Reads the SAN policy and the automount state from diskpart.
TEST(MountBlock, ReadsTheDiskpartState) {
    auto state = detail::parse_diskpart_state(diskpart_online);
    ASSERT_TRUE(state.ok()) << state.error().message;
    EXPECT_EQ(state.value().san_policy, "OnlineAll");
    EXPECT_TRUE(state.value().automount);
    auto off =
        detail::parse_diskpart_state("SAN Policy  : Offline Shared\nAutomatic mounting of new volumes disabled.\n");
    ASSERT_TRUE(off.ok());
    EXPECT_EQ(off.value().san_policy, "OfflineShared");
    EXPECT_FALSE(off.value().automount);
    EXPECT_EQ(detail::parse_diskpart_state("Access is denied.").error().code, ErrorCode::parse);
}

/// Reads the WriteProtect value of reg query.
TEST(MountBlock, ReadsTheWriteProtectValue) {
    EXPECT_EQ(detail::parse_write_protect("\r\nHKEY_LOCAL_MACHINE\\...\r\n    WriteProtect    REG_DWORD    0x1\r\n"),
              std::optional<u32>(1));
    EXPECT_EQ(detail::parse_write_protect("    WriteProtect    REG_DWORD    0x1A\r\n"), std::optional<u32>(26));
    EXPECT_FALSE(
        detail::parse_write_protect("ERROR: The system was unable to find the specified registry key").has_value());
}

/// The restore data of Windows gives the same state back.
TEST(MountBlock, KeepsTheWindowsStateInRestoreData) {
    const detail::WindowsMountState with{"OfflineShared", false, 0};
    const auto data = detail::windows_restore_data(with);
    EXPECT_EQ(data, "diskpart san=OfflineShared automount=0 write_protect=0");
    const auto back = detail::parse_windows_restore_data(data);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->san_policy, "OfflineShared");
    EXPECT_FALSE(back->automount);
    EXPECT_EQ(back->write_protect, std::optional<u32>(0));
    const auto none = detail::parse_windows_restore_data("diskpart san=OnlineAll automount=1 write_protect=-");
    ASSERT_TRUE(none.has_value());
    EXPECT_FALSE(none->write_protect.has_value());
    EXPECT_FALSE(detail::parse_windows_restore_data("diskpart san=OnlineAll").has_value());
    EXPECT_FALSE(detail::parse_windows_restore_data("udev /run").has_value());
}

/// The Windows block reads the settings, sets the block, and puts back the settings when it stops.
TEST(MountBlock, StartsAndStopsTheWindowsBlock) {
    FakeRunner fake([](const Call& call) {
        if (call.argv[0] == "D" && call.input.rfind("san\n", 0) == 0) {
            return ProcessResult{0, std::string(diskpart_online)};
        }
        if (call.argv[0] == "R" && call.argv[1] == "query") {
            return ProcessResult{1, "ERROR: The system was unable to find the specified registry key or value."};
        }
        return ProcessResult{0, "done"};
    });
    auto block = detail::start_windows_block({"D", "R"}, fake.runner());
    ASSERT_TRUE(block.ok()) << block.error().message;
    EXPECT_EQ(block.value()->method(), MountBlockMethod::diskpart);
    EXPECT_EQ(block.value()->restore_data(), "diskpart san=OnlineAll automount=1 write_protect=-");
    ASSERT_EQ(fake.calls().size(), 4U);
    EXPECT_EQ(fake.calls()[2].input, "san policy=OfflineAll\nautomount disable\nexit\n");
    EXPECT_EQ(joined(fake.calls()[3]),
              "R add HKLM\\SYSTEM\\CurrentControlSet\\Control\\StorageDevicePolicies /v WriteProtect /t REG_DWORD "
              "/d 1 /f");

    ASSERT_TRUE(block.value()->stop().ok());
    ASSERT_EQ(fake.calls().size(), 6U);
    EXPECT_EQ(fake.calls()[4].input, "san policy=OnlineAll\nautomount enable\nexit\n");
    EXPECT_EQ(joined(fake.calls()[5]),
              "R delete HKLM\\SYSTEM\\CurrentControlSet\\Control\\StorageDevicePolicies /v WriteProtect /f");
    EXPECT_EQ(block.value()->restore_data(), "");
    ASSERT_TRUE(block.value()->stop().ok());
    EXPECT_EQ(fake.calls().size(), 6U);
}

/// When the registry change fails, the Windows block puts back the diskpart settings and fails.
TEST(MountBlock, PutsBackDiskpartWhenTheRegistryFails) {
    FakeRunner fake([](const Call& call) {
        if (call.argv[0] == "D" && call.input.rfind("san\n", 0) == 0) {
            return ProcessResult{0, std::string(diskpart_online)};
        }
        if (call.argv[0] == "R" && call.argv[1] == "query") {
            return ProcessResult{0, "    WriteProtect    REG_DWORD    0x0\r\n"};
        }
        if (call.argv[0] == "R" && call.argv[1] == "add" && call.argv[8] == "1") {
            return ProcessResult{1, "ERROR: Access is denied."};
        }
        return ProcessResult{0, ""};
    });
    auto block = detail::start_windows_block({"D", "R"}, fake.runner());
    ASSERT_FALSE(block.ok());
    EXPECT_EQ(block.error().code, ErrorCode::io);
    EXPECT_NE(block.error().message.find("Access is denied"), std::string::npos);
    ASSERT_EQ(fake.calls().size(), 6U);
    EXPECT_EQ(fake.calls()[4].input, "san policy=OnlineAll\nautomount enable\nexit\n");
    EXPECT_EQ(fake.calls()[5].argv[8], "0");
}

/// A diskpart that needs administrator rights stops the start before any change.
TEST(MountBlock, FailsWithoutAdministratorRights) {
    ProcessRunner denied = [](const std::vector<std::string>&, std::string_view) -> Result<ProcessResult> {
        return fail(ErrorCode::unsupported, "needs administrator rights");
    };
    auto block = detail::start_windows_block({"D", "R"}, denied);
    ASSERT_FALSE(block.ok());
    EXPECT_EQ(block.error().code, ErrorCode::unsupported);
}

/// The udev block writes the rule through pkexec and removes it when it stops.
TEST(MountBlock, StartsAndStopsTheUdevBlock) {
    FakeRunner fake([](const Call&) { return ProcessResult{0, ""}; });
    auto block = detail::start_udev_block("/run/udev/rules.d", true, fake.runner());
    ASSERT_TRUE(block.ok()) << block.error().message;
    EXPECT_EQ(block.value()->method(), MountBlockMethod::udev_rule);
    EXPECT_EQ(block.value()->restore_data(), "udev /run/udev/rules.d");
    ASSERT_EQ(fake.calls().size(), 1U);
    EXPECT_EQ(fake.calls()[0].argv[0], "pkexec");
    EXPECT_EQ(fake.calls()[0].argv[5], "/run/udev/rules.d");
    EXPECT_EQ(fake.calls()[0].argv[6], "99-deckcast-forensic.rules");
    EXPECT_EQ(fake.calls()[0].input, detail::udev_rule_text());
    EXPECT_NE(fake.calls()[0].input.find("ENV{UDISKS_IGNORE}=\"1\""), std::string::npos);
    ASSERT_TRUE(block.value()->stop().ok());
    ASSERT_EQ(fake.calls().size(), 2U);
    EXPECT_NE(fake.calls()[1].argv[3].find("rm -f"), std::string::npos);
}

/// pkexec exit codes 126 and 127 (no password) give unsupported.
TEST(MountBlock, FailsWhenPkexecGetsNoPassword) {
    FakeRunner fake([](const Call&) { return ProcessResult{126, "Not authorized"}; });
    auto block = detail::start_udev_block("/run/udev/rules.d", true, fake.runner());
    ASSERT_FALSE(block.ok());
    EXPECT_EQ(block.error().code, ErrorCode::unsupported);
}

/// The restore data chooses the method, and empty data does nothing.
TEST(MountBlock, RestoresFromData) {
    FakeRunner fake([](const Call&) { return ProcessResult{0, ""}; });
    ASSERT_TRUE(detail::restore_from_data("", {"D", "R"}, false, fake.runner()).ok());
    EXPECT_TRUE(fake.calls().empty());
    ASSERT_TRUE(detail::restore_from_data("udev /tmp/rules", {"D", "R"}, false, fake.runner()).ok());
    ASSERT_EQ(fake.calls().size(), 1U);
    EXPECT_EQ(fake.calls()[0].argv[0], "sh");
    EXPECT_EQ(fake.calls()[0].argv[4], "/tmp/rules");
    ASSERT_TRUE(detail::restore_from_data("diskpart san=OfflineInternal automount=1 write_protect=0", {"D", "R"}, false,
                                          fake.runner())
                    .ok());
    ASSERT_EQ(fake.calls().size(), 3U);
    EXPECT_EQ(fake.calls()[1].input, "san policy=OfflineInternal\nautomount enable\nexit\n");
    EXPECT_EQ(detail::restore_from_data("other", {"D", "R"}, false, fake.runner()).error().code,
              ErrorCode::invalid_argument);
}

/// Each method has a name.
TEST(MountBlock, NamesTheMethods) {
    EXPECT_STREQ(mount_block_method_name(MountBlockMethod::udev_rule), "udev rule");
    EXPECT_STREQ(mount_block_method_name(MountBlockMethod::diskpart), "SAN policy");
    EXPECT_STREQ(mount_block_method_name(MountBlockMethod::disk_arbitration), "Disk Arbitration");
}

#if !defined(_WIN32)
/// The udev commands write and remove the rule file with a real shell. udevadm is replaced with true, because the
/// test cannot reload the rules of the system.
TEST(MountBlock, WritesAndRemovesTheRuleFile) {
    const auto dir = std::filesystem::temp_directory_path() / "deckcast-mount-block-test" / "rules.d";
    std::filesystem::remove_all(dir.parent_path());
    ProcessRunner no_udevadm = [](const std::vector<std::string>& argv, std::string_view input) {
        std::vector<std::string> changed = argv;
        const std::string reload = "udevadm control --reload";
        const auto at = changed[2].find(reload);
        changed[2].replace(at, reload.size(), "true");
        return run_process(changed, input);
    };
    auto block = detail::start_udev_block(dir.string(), false, no_udevadm);
    ASSERT_TRUE(block.ok()) << block.error().message;
    const auto file = dir / std::string(detail::udev_rule_name);
    std::ifstream in(file);
    std::stringstream text;
    text << in.rdbuf();
    EXPECT_EQ(text.str(), detail::udev_rule_text());
    ASSERT_TRUE(block.value()->stop().ok());
    EXPECT_FALSE(std::filesystem::exists(file));
    std::filesystem::remove_all(dir.parent_path());
}

/// When udevadm fails, the start fails and the rule file is removed again.
TEST(MountBlock, RemovesTheRuleFileWhenUdevFails) {
    const auto dir = std::filesystem::temp_directory_path() / "deckcast-mount-block-fail" / "rules.d";
    std::filesystem::remove_all(dir.parent_path());
    ProcessRunner failing_udevadm = [](const std::vector<std::string>& argv, std::string_view input) {
        std::vector<std::string> changed = argv;
        const std::string reload = "udevadm control --reload";
        const auto at = changed[2].find(reload);
        changed[2].replace(at, reload.size(), "false");
        return run_process(changed, input);
    };
    auto block = detail::start_udev_block(dir.string(), false, failing_udevadm);
    ASSERT_FALSE(block.ok());
    EXPECT_EQ(block.error().code, ErrorCode::io);
    EXPECT_FALSE(std::filesystem::exists(dir / std::string(detail::udev_rule_name)));
    std::filesystem::remove_all(dir.parent_path());
}
#endif

}  // namespace
}  // namespace dc::fs
