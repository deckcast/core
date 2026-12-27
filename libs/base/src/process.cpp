// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/process.hpp>

#include <deckcast/base/folders.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/base/types.hpp>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// windows.h must come first.
#include <shellapi.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#include <csignal>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#include <array>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <thread>

namespace dc {
namespace {

#if defined(_WIN32)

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
    /// Closes the handle now.
    void reset() noexcept {
        if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr) {
            CloseHandle(handle_);
        }
        handle_ = INVALID_HANDLE_VALUE;
    }

private:
    HANDLE handle_;
};

/// Converts UTF-8 text to wide text.
std::wstring wide_of(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<usize>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

/// Converts text of a code page to UTF-8.
std::string utf8_of(const std::string& text, UINT code_page) {
    if (text.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(code_page, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<usize>(n), L'\0');
    MultiByteToWideChar(code_page, 0, text.data(), static_cast<int>(text.size()), wide.data(), n);
    const int m =
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<usize>(m), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), m, nullptr, nullptr);
    return out;
}

/// Quotes one argument for the command line of CreateProcessW, with the rules of CommandLineToArgvW.
std::wstring quote(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) {
        return arg;
    }
    std::wstring out = L"\"";
    usize slashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');
    out += L'"';
    return out;
}

#endif

}  // namespace

#if defined(_WIN32)

/// Starts the program with pipes for its input and output; a thread writes the input while this thread reads.
Result<ProcessResult> run_process(const std::vector<std::string>& argv, std::string_view input) {
    if (argv.empty()) {
        return fail(ErrorCode::invalid_argument, "No program to run");
    }
    SECURITY_ATTRIBUTES inherit{};
    inherit.nLength = sizeof inherit;
    inherit.bInheritHandle = TRUE;
    HANDLE out_read_raw = nullptr;
    HANDLE out_write_raw = nullptr;
    HANDLE in_read_raw = nullptr;
    HANDLE in_write_raw = nullptr;
    if (!CreatePipe(&out_read_raw, &out_write_raw, &inherit, 0)) {
        return fail(ErrorCode::io, "Cannot make a pipe for " + argv[0]);
    }
    Handle out_read(out_read_raw);
    Handle out_write(out_write_raw);
    if (!CreatePipe(&in_read_raw, &in_write_raw, &inherit, 0)) {
        return fail(ErrorCode::io, "Cannot make a pipe for " + argv[0]);
    }
    Handle in_read(in_read_raw);
    Handle in_write(in_write_raw);
    SetHandleInformation(out_read.get(), HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(in_write.get(), HANDLE_FLAG_INHERIT, 0);
    std::wstring command_line;
    for (const auto& arg : argv) {
        command_line += (command_line.empty() ? L"" : L" ") + quote(wide_of(arg));
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = in_read.get();
    startup.hStdOutput = out_write.get();
    startup.hStdError = out_write.get();
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command_line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                        &startup, &process)) {
        const DWORD error = GetLastError();
        if (error == ERROR_ELEVATION_REQUIRED) {
            return fail(ErrorCode::unsupported, argv[0] + " needs administrator rights: run Dub as an administrator");
        }
        return fail(ErrorCode::io, "Cannot start " + argv[0] + " (Windows error " + std::to_string(error) + ")");
    }
    Handle process_handle(process.hProcess);
    Handle thread_handle(process.hThread);
    out_write.reset();  // The read ends when the program closes its copy.
    in_read.reset();
    std::thread writer([&in_write, data = std::string(input)] {
        DWORD written = 0;
        if (!data.empty()) {
            WriteFile(in_write.get(), data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
        }
        in_write.reset();
    });
    std::string text;
    std::array<char, 4096> buffer{};
    DWORD got = 0;
    while (ReadFile(out_read.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr) && got > 0) {
        text.append(buffer.data(), got);
    }
    writer.join();
    WaitForSingleObject(process_handle.get(), INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(process_handle.get(), &code);
    return ProcessResult{static_cast<int>(code), utf8_of(text, CP_OEMCP)};
}

#else

/// Forks, connects pipes to the input and the output of the child, and runs the program with execvp; a thread
/// writes the input while this thread reads.
Result<ProcessResult> run_process(const std::vector<std::string>& argv, std::string_view input) {
    if (argv.empty()) {
        return fail(ErrorCode::invalid_argument, "No program to run");
    }
    std::array<int, 2> to_child{-1, -1};
    std::array<int, 2> from_child{-1, -1};
    std::array<int, 2> exec_error{-1, -1};
    if (::pipe(to_child.data()) != 0 || ::pipe(from_child.data()) != 0 || ::pipe(exec_error.data()) != 0) {
        for (const int fd : {to_child[0], to_child[1], from_child[0], from_child[1], exec_error[0], exec_error[1]}) {
            if (fd >= 0) {
                ::close(fd);
            }
        }
        return fail(ErrorCode::io, "Cannot make a pipe for " + argv[0]);
    }
    ::fcntl(exec_error[1], F_SETFD, FD_CLOEXEC);
    std::vector<char*> args;
    args.reserve(argv.size() + 1);
    for (const auto& a : argv) {
        args.push_back(const_cast<char*>(a.c_str()));  // NOLINT(cppcoreguidelines-pro-type-const-cast): execvp.
    }
    args.push_back(nullptr);
    const pid_t pid = ::fork();
    if (pid < 0) {
        for (const int fd : {to_child[0], to_child[1], from_child[0], from_child[1], exec_error[0], exec_error[1]}) {
            ::close(fd);
        }
        return fail(ErrorCode::io, "Cannot start " + argv[0]);
    }
    if (pid == 0) {
        ::dup2(to_child[0], STDIN_FILENO);
        ::dup2(from_child[1], STDOUT_FILENO);
        ::dup2(from_child[1], STDERR_FILENO);
        ::close(to_child[0]);
        ::close(to_child[1]);
        ::close(from_child[0]);
        ::close(from_child[1]);
        ::close(exec_error[0]);
        ::execvp(args[0], args.data());
        const int error = errno;
        [[maybe_unused]] const auto n = ::write(exec_error[1], &error, sizeof error);
        ::_exit(127);
    }
    ::close(to_child[0]);
    ::close(from_child[1]);
    ::close(exec_error[1]);
    int exec_errno = 0;
    const bool exec_failed = ::read(exec_error[0], &exec_errno, sizeof exec_errno) == sizeof exec_errno;
    ::close(exec_error[0]);
    // A program that does not read its input must not stop the write with SIGPIPE.
    struct sigaction ignore {};
    struct sigaction old {};
    ignore.sa_handler = SIG_IGN;
    ::sigaction(SIGPIPE, &ignore, &old);
    std::thread writer([fd = to_child[1], data = std::string(input)] {
        usize done = 0;
        while (done < data.size()) {
            const auto n = ::write(fd, data.data() + done, data.size() - done);
            if (n <= 0) {
                break;
            }
            done += static_cast<usize>(n);
        }
        ::close(fd);
    });
    std::string text;
    std::array<char, 4096> buffer{};
    while (true) {
        const auto n = ::read(from_child[0], buffer.data(), buffer.size());
        if (n <= 0) {
            break;
        }
        text.append(buffer.data(), static_cast<usize>(n));
    }
    writer.join();
    ::sigaction(SIGPIPE, &old, nullptr);
    ::close(from_child[0]);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (exec_failed) {
        return fail(ErrorCode::io, "Cannot start " + argv[0] + ": " + std::to_string(exec_errno));
    }
    const int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    return ProcessResult{code, std::move(text)};
}

#endif

#if defined(_WIN32)

/// Reads TokenElevation of the token of the process.
bool process_is_elevated() noexcept {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) {
        return false;
    }
    Handle token(raw);
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    if (!GetTokenInformation(token.get(), TokenElevation, &elevation, sizeof elevation, &size)) {
        return false;
    }
    return elevation.TokenIsElevated != 0;
}

/// Starts the file of this program with ShellExecuteExW and the verb "runas", which shows the UAC prompt.
/// ERROR_CANCELLED means that the user said no.
Result<ElevatedStart> restart_elevated(const std::vector<std::string>& args) {
    const std::filesystem::path program = current_program();
    if (program.empty()) {
        return fail(ErrorCode::io, "Cannot find the path of the program");
    }
    std::wstring parameters;
    for (const auto& arg : args) {
        parameters += (parameters.empty() ? L"" : L" ") + quote(wide_of(arg));
    }
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof info;
    info.fMask = SEE_MASK_NOASYNC;
    info.lpVerb = L"runas";
    info.lpFile = program.c_str();
    info.lpParameters = parameters.empty() ? nullptr : parameters.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&info)) {
        return ElevatedStart::started;
    }
    const DWORD error = GetLastError();
    if (error == ERROR_CANCELLED) {
        return ElevatedStart::declined;
    }
    return fail(ErrorCode::io,
                "Cannot start the program as administrator (Windows error " + std::to_string(error) + ")");
}

#else

/// Tells if the effective user is root.
bool process_is_elevated() noexcept {
    return ::geteuid() == 0;
}

/// Fails: only Windows starts a program again with a prompt.
Result<ElevatedStart> restart_elevated(const std::vector<std::string>& /*args*/) {
    return fail(ErrorCode::unsupported, "Only Windows starts a program again with administrator rights");
}

#endif

/// Asks the system for the path. The buffer grows, because Windows cuts a path that is too long.
std::filesystem::path current_program() {
#if defined(_WIN32)
    std::wstring program(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, program.data(), static_cast<DWORD>(program.size()));
        if (n == 0) {
            return {};
        }
        if (n < program.size()) {
            program.resize(n);
            return program;
        }
        program.resize(program.size() * 2);
    }
#elif defined(__APPLE__)
    u32 size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
        return {};
    }
    buffer.resize(std::char_traits<char>::length(buffer.c_str()));
    std::error_code ec;
    auto real = std::filesystem::canonical(buffer, ec);
    return ec ? std::filesystem::path(buffer) : real;
#else
    std::error_code ec;
    auto self = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path{} : self;
#endif
}

/// Windows sets the first variable, and some shells export the second one.
std::string computer_name() {
    for (const char* variable : {"COMPUTERNAME", "HOSTNAME"}) {
        if (auto value = environment_variable(variable); value && !value->empty()) {
            return *value;
        }
    }
    std::ifstream file("/etc/hostname");
    std::string line;
    if (file && std::getline(file, line)) {
        if (const auto name = text::trim(line); !name.empty()) {
            return std::string(name);
        }
    }
    return "host";
}

/// Ends the quotes before each quote of the text, and starts them again after it.
std::string shell_quote(std::string_view text) {
    std::string out = "'";
    for (const char c : text) {
        out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
    return out + "'";
}

/// Escapes the text for the quotes, then doubles each backslash as a string value needs. "%%" is one percent sign,
/// because "%" starts a field code.
std::string desktop_exec_quote(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        switch (c) {
            case '"':
            case '`':
            case '$': out += std::string("\\\\") + c; break;
            case '\\': out += "\\\\\\\\"; break;
            case '%': out += "%%"; break;
            default: out += c;
        }
    }
    return out + "\"";
}

}  // namespace dc
