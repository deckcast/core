// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/removable_drive.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winioctl.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs {

namespace {

/// Closes a handle at the end of a scope.
class Handle {
public:
    /// Takes a handle. INVALID_HANDLE_VALUE or nullptr means no handle.
    explicit Handle(HANDLE handle = INVALID_HANDLE_VALUE) noexcept : handle_(handle) {}
    /// Closes the handle.
    ~Handle() { reset(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&&) = delete;
    Handle& operator=(Handle&&) = delete;

    /// Gives the handle.
    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    /// Tells if the holder has a handle.
    [[nodiscard]] bool valid() const noexcept { return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr; }
    /// Closes the handle now.
    void reset() noexcept {
        if (valid()) {
            CloseHandle(handle_);
        }
        handle_ = INVALID_HANDLE_VALUE;
    }

private:
    HANDLE handle_;
};

/// Gives UTF-8 text from wide text.
std::string utf8_of(std::wstring_view w) {
    if (w.empty()) {
        return {};
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<usize>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

/// Gives UTF-8 text from text in the OEM code page, which console programs such as chkdsk write to a pipe.
std::string utf8_of_oem(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_OEMCP, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<usize>(n), L'\0');
    MultiByteToWideChar(CP_OEMCP, 0, text.data(), static_cast<int>(text.size()), wide.data(), n);
    return utf8_of(wide);
}

/// Keeps the last state of each line (chkdsk writes its progress over one line with carriage returns) and leaves
/// out the lines with only spaces.
std::string clean_output(const std::string& text) {
    std::string out;
    usize start = 0;
    while (start < text.size()) {
        usize end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = text.substr(start, end - start);
        while (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (const usize cr = line.rfind('\r'); cr != std::string::npos) {
            line = line.substr(cr + 1);
        }
        if (line.find_first_not_of(' ') != std::string::npos) {
            out += line;
            out += '\n';
        }
        start = end + 1;
    }
    return out;
}

/// Reads the number N of a device name "\\.\PhysicalDriveN".
std::optional<DWORD> disk_number(const std::string& device) {
    constexpr std::string_view prefix = "\\\\.\\PhysicalDrive";
    if (device.size() <= prefix.size() || device.compare(0, prefix.size(), prefix) != 0) {
        return std::nullopt;
    }
    DWORD n = 0;
    for (usize i = prefix.size(); i < device.size(); ++i) {
        if (device[i] < '0' || device[i] > '9') {
            return std::nullopt;
        }
        n = n * 10 + static_cast<DWORD>(device[i] - '0');
    }
    return n;
}

/// Tells if the volume (a name "\\?\Volume{...}\") is one extent on the disk that starts at the offset.
bool volume_starts_at(const std::wstring& name, DWORD disk, u64 offset) {
    std::wstring path = name;
    if (!path.empty() && path.back() == L'\\') {
        path.pop_back();  // CreateFile opens the volume itself without the backslash.
    }
    Handle volume(CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!volume.valid()) {
        return false;
    }
    VOLUME_DISK_EXTENTS extents{};
    DWORD returned = 0;
    if (!DeviceIoControl(volume.get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &extents, sizeof extents,
                         &returned, nullptr) ||
        extents.NumberOfDiskExtents != 1) {
        return false;
    }
    return extents.Extents[0].DiskNumber == disk &&
           static_cast<u64>(extents.Extents[0].StartingOffset.QuadPart) == offset;
}

/// Gives the name that chkdsk takes for the volume: its drive letter ("E:") when it has one, else the volume name
/// without the last backslash.
std::wstring chkdsk_name(const std::wstring& name) {
    std::array<wchar_t, 1024> paths{};
    DWORD length = 0;
    if (GetVolumePathNamesForVolumeNameW(name.c_str(), paths.data(), static_cast<DWORD>(paths.size()), &length) &&
        paths[0] != L'\0' && paths[1] == L':') {
        return std::wstring(paths.data(), 2);
    }
    std::wstring out = name;
    if (!out.empty() && out.back() == L'\\') {
        out.pop_back();
    }
    return out;
}

/// Finds the volume of the disk that starts at the offset, with FindFirstVolumeW and FindNextVolumeW.
std::optional<std::wstring> find_volume(DWORD disk, u64 offset) {
    std::array<wchar_t, MAX_PATH> name{};
    HANDLE find = FindFirstVolumeW(name.data(), static_cast<DWORD>(name.size()));
    if (find == INVALID_HANDLE_VALUE) {
        return std::nullopt;
    }
    std::optional<std::wstring> found;
    do {
        const std::wstring volume(name.data());
        if (volume_starts_at(volume, disk, offset)) {
            found = chkdsk_name(volume);
            break;
        }
    } while (FindNextVolumeW(find, name.data(), static_cast<DWORD>(name.size())));
    FindVolumeClose(find);
    return found;
}

/// Runs a program with a command line, with no input, and gives its exit code and all that it wrote.
Result<std::pair<int, std::string>> run_program(const std::wstring& program, std::wstring command_line) {
    SECURITY_ATTRIBUTES inherit{};
    inherit.nLength = sizeof inherit;
    inherit.bInheritHandle = TRUE;
    HANDLE read_raw = nullptr;
    HANDLE write_raw = nullptr;
    if (!CreatePipe(&read_raw, &write_raw, &inherit, 0)) {
        return fail(ErrorCode::io, "Cannot make a pipe for chkdsk");
    }
    Handle read_end(read_raw);
    Handle write_end(write_raw);
    SetHandleInformation(read_end.get(), HANDLE_FLAG_INHERIT, 0);
    Handle input(
        CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr));
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input.get();
    startup.hStdOutput = write_end.get();
    startup.hStdError = write_end.get();
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.c_str(), command_line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                        nullptr, &startup, &process)) {
        return fail(ErrorCode::io, "Cannot start chkdsk (Windows error " + std::to_string(GetLastError()) + ")");
    }
    Handle process_handle(process.hProcess);
    Handle thread_handle(process.hThread);
    write_end.reset();  // The read ends when chkdsk closes its copy.
    input.reset();
    std::string text;
    std::array<char, 4096> buffer{};
    DWORD got = 0;
    while (ReadFile(read_end.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr) && got > 0) {
        text.append(buffer.data(), got);
    }
    WaitForSingleObject(process_handle.get(), INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(process_handle.get(), &code);
    return std::pair<int, std::string>{static_cast<int>(code), clean_output(utf8_of_oem(text))};
}

}  // namespace

/// Gives true: chkdsk is part of Windows.
bool can_check_removable_volumes() noexcept {
    return true;
}

/// Finds the volume by its disk extent, then runs chkdsk from the system folder with /f (repair) and /x (dismount
/// first).
Result<VolumeCheckReport> check_removable_volume(const std::string& device, u64 offset) {
    const auto disk = disk_number(device);
    if (!disk) {
        return fail(ErrorCode::invalid_argument,
                    device + " is not a physical drive name such as \\\\.\\PhysicalDrive2");
    }
    const auto volume = find_volume(*disk, offset);
    if (!volume) {
        return fail(ErrorCode::not_found, "Windows has no volume at this place of " + device +
                                              ". Remove the drive, connect it again, then "
                                              "try again");
    }
    std::array<wchar_t, MAX_PATH> folder{};
    const UINT n = GetSystemDirectoryW(folder.data(), static_cast<UINT>(folder.size()));
    if (n == 0 || n >= folder.size()) {
        return fail(ErrorCode::io, "Cannot find the system folder of Windows");
    }
    const std::wstring program = std::wstring(folder.data(), n) + L"\\chkdsk.exe";
    auto ran = run_program(program, L"\"" + program + L"\" " + *volume + L" /f /x");
    if (!ran.ok()) {
        return ran.error();
    }
    VolumeCheckReport report;
    report.volume = utf8_of(*volume);
    report.exit_code = ran.value().first;
    report.output = std::move(ran.value().second);
    return report;
}

}  // namespace dc::fs
