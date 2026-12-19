// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "mount_block_internal.hpp"

#include <cctype>
#include <utility>

namespace dc::fs {

/// Gives the name of a method.
const char* mount_block_method_name(MountBlockMethod method) noexcept {
    switch (method) {
        case MountBlockMethod::disk_arbitration: return "Disk Arbitration";
        case MountBlockMethod::diskpart: return "SAN policy";
        case MountBlockMethod::udev_rule: return "udev rule";
    }
    return "unknown";
}

namespace detail {

namespace {

/// The registry key of the USB write protection.
constexpr std::string_view storage_policies_key = "HKLM\\SYSTEM\\CurrentControlSet\\Control\\StorageDevicePolicies";

/// Gives the text with no spaces at the start and the end.
std::string_view trimmed(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
        text.remove_suffix(1);
    }
    return text;
}

/// Gives the text with no spaces at all ("Offline All" becomes "OfflineAll").
std::string without_spaces(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (std::isspace(static_cast<unsigned char>(c)) == 0) {
            out += c;
        }
    }
    return out;
}

/// Gives the lowercase copy of an ASCII text.
std::string lowercase(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

/// Runs a program and fails with io, with its output, when its exit code is not 0.
Result<ProcessResult> run_checked(const ProcessRunner& runner, const std::vector<std::string>& argv,
                                  std::string_view input, const std::string& what) {
    auto ran = runner(argv, input);
    if (!ran.ok()) {
        return ran.error();
    }
    if (ran.value().exit_code != 0) {
        return fail(ErrorCode::io, what + " failed (exit code " + std::to_string(ran.value().exit_code) +
                                       "): " + std::string(trimmed(ran.value().output)));
    }
    return ran;
}

/// The base of the blocks that put back the system settings with programs of the system. stop() calls undo() once.
class CommandBlock : public MountBlock {
public:
    /// Takes the runner and the restore data.
    CommandBlock(ProcessRunner runner, std::string restore)
        : runner_(std::move(runner)), restore_(std::move(restore)) {}

    /// Gives the restore data, or empty text after stop().
    [[nodiscard]] std::string restore_data() const override { return stopped_ ? std::string{} : restore_; }

    /// Calls undo() the first time.
    [[nodiscard]] Result<void> stop() override {
        if (stopped_) {
            return {};
        }
        auto undone = undo();
        if (undone.ok()) {
            stopped_ = true;
        }
        return undone;
    }

protected:
    /// Puts back the settings of the system.
    [[nodiscard]] virtual Result<void> undo() = 0;

    /// Gives the runner.
    [[nodiscard]] const ProcessRunner& runner() const noexcept { return runner_; }

private:
    ProcessRunner runner_;
    std::string restore_;
    bool stopped_{false};
};

/// The Windows block: the SAN policy, automatic mounting and the USB write protection.
class WindowsBlock final : public CommandBlock {
public:
    /// Takes the programs, the runner and the settings to put back.
    WindowsBlock(WindowsPrograms programs, ProcessRunner runner, WindowsMountState before)
        : CommandBlock(std::move(runner), windows_restore_data(before)),
          programs_(std::move(programs)),
          before_(std::move(before)) {}

    /// Gives MountBlockMethod::diskpart.
    [[nodiscard]] MountBlockMethod method() const noexcept override { return MountBlockMethod::diskpart; }

protected:
    /// Puts back the settings that were before the block.
    [[nodiscard]] Result<void> undo() override { return apply_windows_state(programs_, runner(), before_); }

private:
    WindowsPrograms programs_;
    WindowsMountState before_;
};

/// The Linux block: a udev rule.
class UdevBlock final : public CommandBlock {
public:
    /// Takes the folder of the rule, the pkexec choice and the runner.
    UdevBlock(std::string rules_dir, bool pkexec, ProcessRunner runner)
        : CommandBlock(std::move(runner), "udev " + rules_dir), rules_dir_(std::move(rules_dir)), pkexec_(pkexec) {}

    /// Gives MountBlockMethod::udev_rule.
    [[nodiscard]] MountBlockMethod method() const noexcept override { return MountBlockMethod::udev_rule; }

protected:
    /// Removes the rule.
    [[nodiscard]] Result<void> undo() override { return remove_udev_rule(rules_dir_, pkexec_, runner()); }

private:
    std::string rules_dir_;
    bool pkexec_;
};

/// Gives the diskpart script that sets a SAN policy and the automount state.
std::string diskpart_script(const std::string& san_policy, bool automount) {
    return "san policy=" + san_policy + "\nautomount " + (automount ? "enable" : "disable") + "\nexit\n";
}

/// Runs a udev shell command (with the folder as $1 and the rule name as $2), through pkexec when it is true.
Result<void> run_udev_command(const std::string& script, const std::string& rules_dir, bool pkexec,
                              const ProcessRunner& runner, std::string_view input) {
    std::vector<std::string> argv;
    if (pkexec) {
        argv.emplace_back("pkexec");
    }
    argv.insert(argv.end(), {"sh", "-c", script, "sh", rules_dir, std::string(udev_rule_name)});
    auto ran = runner(argv, input);
    if (!ran.ok()) {
        return ran.error();
    }
    const int code = ran.value().exit_code;
    if (pkexec && (code == 126 || code == 127)) {
        return fail(ErrorCode::unsupported, "Linux did not give root rights. Type the password when pkexec asks");
    }
    if (code != 0) {
        return fail(ErrorCode::io, "The udev rule command failed (exit code " + std::to_string(code) +
                                       "): " + std::string(trimmed(ran.value().output)));
    }
    return {};
}

}  // namespace

/// Finds "SAN Policy : X" and the "enabled" or "disabled" word of the automount line.
Result<WindowsMountState> parse_diskpart_state(std::string_view output) {
    WindowsMountState state;
    bool have_san = false;
    bool have_automount = false;
    usize start = 0;
    while (start < output.size()) {
        usize end = output.find('\n', start);
        if (end == std::string_view::npos) {
            end = output.size();
        }
        const std::string line = lowercase(output.substr(start, end - start));
        const usize colon = line.find(':');
        if (line.find("san policy") != std::string::npos && colon != std::string::npos) {
            // Keep the case of diskpart ("Online All") but not its spaces.
            state.san_policy = without_spaces(output.substr(start + colon + 1, end - start - colon - 1));
            have_san = !state.san_policy.empty();
        } else if (line.find("automatic mounting") != std::string::npos) {
            if (line.find("disabled") != std::string::npos) {
                state.automount = false;
                have_automount = true;
            } else if (line.find("enabled") != std::string::npos) {
                state.automount = true;
                have_automount = true;
            }
        }
        start = end + 1;
    }
    if (!have_san || !have_automount) {
        return fail(ErrorCode::parse, "Cannot read the SAN policy and the automount state from diskpart: " +
                                          std::string(trimmed(output)));
    }
    return state;
}

/// Finds the line "WriteProtect REG_DWORD 0x1" and reads its number.
std::optional<u32> parse_write_protect(std::string_view output) {
    const usize at = output.find("REG_DWORD");
    if (at == std::string_view::npos) {
        return std::nullopt;
    }
    const usize hex = output.find("0x", at);
    if (hex == std::string_view::npos) {
        return std::nullopt;
    }
    u32 value = 0;
    usize i = hex + 2;
    for (; i < output.size() && std::isxdigit(static_cast<unsigned char>(output[i])) != 0; ++i) {
        const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(output[i])));
        value = value * 16 + static_cast<u32>(c <= '9' ? c - '0' : c - 'a' + 10);
    }
    if (i == hex + 2) {
        return std::nullopt;
    }
    return value;
}

/// Writes the three settings as words.
std::string windows_restore_data(const WindowsMountState& state) {
    return "diskpart san=" + state.san_policy + " automount=" + (state.automount ? "1" : "0") +
           " write_protect=" + (state.write_protect ? std::to_string(*state.write_protect) : std::string("-"));
}

/// Reads the words of windows_restore_data().
std::optional<WindowsMountState> parse_windows_restore_data(std::string_view data) {
    constexpr std::string_view head = "diskpart ";
    if (data.substr(0, head.size()) != head) {
        return std::nullopt;
    }
    WindowsMountState state;
    bool have_san = false;
    bool have_automount = false;
    bool have_protect = false;
    data.remove_prefix(head.size());
    while (!data.empty()) {
        usize end = data.find(' ');
        if (end == std::string_view::npos) {
            end = data.size();
        }
        const std::string_view word = data.substr(0, end);
        const usize equals = word.find('=');
        if (equals != std::string_view::npos) {
            const std::string_view key = word.substr(0, equals);
            const std::string_view value = word.substr(equals + 1);
            if (key == "san" && !value.empty()) {
                state.san_policy = std::string(value);
                have_san = true;
            } else if (key == "automount" && (value == "0" || value == "1")) {
                state.automount = value == "1";
                have_automount = true;
            } else if (key == "write_protect") {
                if (value != "-") {
                    u32 n = 0;
                    for (const char c : value) {
                        if (c < '0' || c > '9') {
                            return std::nullopt;
                        }
                        n = n * 10 + static_cast<u32>(c - '0');
                    }
                    state.write_protect = n;
                }
                have_protect = true;
            }
        }
        data.remove_prefix(end == data.size() ? end : end + 1);
    }
    if (!have_san || !have_automount || !have_protect) {
        return std::nullopt;
    }
    return state;
}

/// Reads the settings with diskpart and reg, then changes them. When the change of WriteProtect fails, it puts back
/// the diskpart settings.
Result<std::unique_ptr<MountBlock>> start_windows_block(const WindowsPrograms& programs, const ProcessRunner& runner) {
    auto queried = run_checked(runner, {programs.diskpart}, "san\nautomount\nexit\n", "diskpart");
    if (!queried.ok()) {
        return queried.error();
    }
    auto state = parse_diskpart_state(queried.value().output);
    if (!state.ok()) {
        return state.error();
    }
    WindowsMountState before = std::move(state.value());
    // reg query fails with exit code 1 when the value does not exist: that is no value.
    auto protect = runner({programs.reg, "query", std::string(storage_policies_key), "/v", "WriteProtect"}, {});
    if (!protect.ok()) {
        return protect.error();
    }
    if (protect.value().exit_code == 0) {
        before.write_protect = parse_write_protect(protect.value().output);
    }
    WindowsMountState blocked{"OfflineAll", false, 1};
    if (auto set = apply_windows_state(programs, runner, blocked); !set.ok()) {
        (void)apply_windows_state(programs, runner, before);
        return set.error();
    }
    return std::unique_ptr<MountBlock>(std::make_unique<WindowsBlock>(programs, runner, std::move(before)));
}

/// Sets the SAN policy and automount with diskpart, then sets or deletes WriteProtect with reg.
Result<void> apply_windows_state(const WindowsPrograms& programs, const ProcessRunner& runner,
                                 const WindowsMountState& state) {
    auto set = run_checked(runner, {programs.diskpart}, diskpart_script(state.san_policy, state.automount), "diskpart");
    if (!set.ok()) {
        return set.error();
    }
    const std::string key(storage_policies_key);
    if (state.write_protect) {
        auto added = run_checked(runner,
                                 {programs.reg, "add", key, "/v", "WriteProtect", "/t", "REG_DWORD", "/d",
                                  std::to_string(*state.write_protect), "/f"},
                                 {}, "reg add");
        if (!added.ok()) {
            return added.error();
        }
        return {};
    }
    // reg delete fails when the value is not there, which is the state that we want.
    auto deleted = runner({programs.reg, "delete", key, "/v", "WriteProtect", "/f"}, {});
    if (!deleted.ok()) {
        return deleted.error();
    }
    return {};
}

/// Gives the two rules: USB block devices and memory cards in the card reader of the computer.
std::string udev_rule_text() {
    return "# DeckCast forensic mode: udisks does not mount USB drives and memory cards.\n"
           "# Dub removes this file when forensic mode stops. A restart of the computer also removes it.\n"
           "SUBSYSTEM==\"block\", ENV{ID_BUS}==\"usb\", ENV{UDISKS_IGNORE}=\"1\", ENV{UDISKS_AUTO}=\"0\"\n"
           "SUBSYSTEM==\"block\", KERNEL==\"mmcblk*\", ENV{UDISKS_IGNORE}=\"1\", ENV{UDISKS_AUTO}=\"0\"\n";
}

/// Writes the rule with sh (one pkexec prompt for all the commands) and reloads udev. When a command fails, sh
/// removes the rule again.
Result<std::unique_ptr<MountBlock>> start_udev_block(const std::string& rules_dir, bool pkexec,
                                                     const ProcessRunner& runner) {
    auto wrote = run_udev_command(
        "mkdir -p \"$1\" && cat > \"$1/$2\" && udevadm control --reload || { s=$?; rm -f \"$1/$2\"; exit $s; }",
        rules_dir, pkexec, runner, udev_rule_text());
    if (!wrote.ok()) {
        return wrote.error();
    }
    return std::unique_ptr<MountBlock>(std::make_unique<UdevBlock>(rules_dir, pkexec, runner));
}

/// Removes the rule with sh and reloads udev.
Result<void> remove_udev_rule(const std::string& rules_dir, bool pkexec, const ProcessRunner& runner) {
    return run_udev_command("rm -f \"$1/$2\" && udevadm control --reload", rules_dir, pkexec, runner, {});
}

/// Chooses the method from the first word of the data.
Result<void> restore_from_data(std::string_view data, const WindowsPrograms& programs, bool pkexec,
                               const ProcessRunner& runner) {
    data = trimmed(data);
    if (data.empty()) {
        return {};
    }
    if (const auto state = parse_windows_restore_data(data)) {
        return apply_windows_state(programs, runner, *state);
    }
    constexpr std::string_view udev = "udev ";
    if (data.substr(0, udev.size()) == udev && data.size() > udev.size()) {
        return remove_udev_rule(std::string(data.substr(udev.size())), pkexec, runner);
    }
    return fail(ErrorCode::invalid_argument, "Unknown mount block restore data: " + std::string(data));
}

/// Gives the runner of the options, or run_process().
ProcessRunner runner_of(const MountBlockOptions& options) {
    if (options.runner) {
        return options.runner;
    }
    return [](const std::vector<std::string>& argv, std::string_view input) { return run_process(argv, input); };
}

}  // namespace detail

}  // namespace dc::fs
