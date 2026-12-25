// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/file_types.hpp>

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/folders.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/process.hpp>
#include <deckcast/base/text.hpp>

#include <algorithm>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// windows.h must come first.
#include <shlobj.h>
#elif defined(__APPLE__)
#include <CoreServices/CoreServices.h>
#endif

namespace dc {

namespace {

/// The key of the classes of the user.
constexpr std::string_view kClasses = "Software\\Classes\\";

/// Gives the part of the class names for a program: "DeckCast.Dub" for "DeckCast Dub".
std::string class_prefix(const FileTypeSet& set) {
    std::string out = set.title;
    std::replace(out.begin(), out.end(), ' ', '.');
    return out;
}

/// Gives the Windows command that opens a file with a program.
std::string open_command(const std::filesystem::path& program) {
    return "\"" + path_to_utf8(program) + "\" \"%1\"";
}

/// Gives a desktop entry value with the escapes for backslashes and line breaks.
std::string desktop_value(std::string_view value) {
    std::string out;
    for (const char c : value) {
        if (c == '\\') {
            out += "\\\\";
        } else if (c == '\n') {
            out += "\\n";
        } else {
            out += c;
        }
    }
    return out;
}

/// Gives the texts with a semicolon after each one, as a desktop entry needs for a list.
std::string desktop_list(const std::vector<std::string>& values) {
    std::string out;
    for (const auto& v : values) {
        out += v + ";";
    }
    return out;
}

/// Gives the icon of the menu entry: the PNG file of the package next to the program when it is there, else the name.
std::string icon_value(const FileTypeSet& set, const std::filesystem::path& program) {
    const auto file = program.parent_path().parent_path() / "share" / "icons" / "hicolor" / "256x256" / "apps" /
                      (set.program + ".png");
    std::error_code ec;
    return std::filesystem::is_regular_file(file, ec) ? desktop_value(path_to_utf8(file)) : set.program;
}

#if defined(__APPLE__)
/// Gives the app bundle that holds a program, or an empty path.
std::filesystem::path bundle_of(const std::filesystem::path& program) {
    const auto contents = program.parent_path().parent_path();
    const auto bundle = contents.parent_path();
    return contents.filename() == "Contents" && bundle.extension() == ".app" ? bundle : std::filesystem::path{};
}
#endif

#if defined(_WIN32)
/// Tells Explorer to read the file types again.
void notify_system() {
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

/// Tells if the default value of an extension of the user is a class of the program.
bool is_own_default(const RegistryValue& value) {
    return registry_class_default(value.key.substr(kClasses.size())) == value.data;
}
#elif !defined(__APPLE__)
/// Updates the databases of the desktop. A system without these programs reads the files itself or at the next login,
/// so a failure is not an error.
void notify_system(const std::filesystem::path& data_home) {
    (void)run_process({"update-mime-database", path_to_utf8(data_home / "mime")});
    (void)run_process({"update-desktop-database", path_to_utf8(data_home / "applications")});
}
#endif

}  // namespace

/// Compares the lower-case extension with each type.
const FileType* FileTypeSet::find(const std::filesystem::path& file) const {
    const std::string ext = lower_extension(file);
    const auto it = std::find_if(types.begin(), types.end(), [&](const FileType& t) {
        return std::find(t.extensions.begin(), t.extensions.end(), ext) != t.extensions.end();
    });
    return it == types.end() ? nullptr : &*it;
}

/// Windows permits only letters, digits and periods in a class name.
std::string windows_class(const FileTypeSet& set, const FileType& type) {
    std::string id = type.id;
    id.erase(std::remove(id.begin(), id.end(), '-'), id.end());
    return class_prefix(set) + "." + id;
}

/// Makes a class for each type, and connects the extensions to the classes. The key Applications gives the name in the
/// "Open with" list, and the capabilities put the program in the default apps of the Windows settings.
WindowsFileTypes windows_file_types(const FileTypeSet& set, const std::filesystem::path& program) {
    const std::string classes(kClasses);
    const std::string path = path_to_utf8(program);
    const std::string command = open_command(program);
    const std::string application = classes + "Applications\\" + set.program + ".exe";
    const std::string settings = "Software\\DeckCast\\" + set.program;
    const std::string capabilities = settings + "\\Capabilities";

    WindowsFileTypes out;
    out.keys = {application, settings};
    out.values = {{application, "FriendlyAppName", set.title},
                  {application + "\\shell\\open\\command", "", command},
                  {capabilities, "ApplicationName", set.title},
                  {capabilities, "ApplicationDescription", set.description}};
    out.shared_values.push_back({"Software\\RegisteredApplications", set.title, capabilities});
    for (const auto& type : set.types) {
        const std::string id = windows_class(set, type);
        out.keys.push_back(classes + id);
        out.values.push_back({classes + id, "", type.name});
        out.values.push_back({classes + id + "\\DefaultIcon", "", "\"" + path + "\",0"});
        out.values.push_back({classes + id + "\\shell\\open\\command", "", command});
        for (const auto& ext : type.extensions) {
            out.values.push_back({application + "\\SupportedTypes", ext, ""});
            out.values.push_back({capabilities + "\\FileAssociations", ext, id});
            const RegistryValue open_with{classes + ext + "\\OpenWithProgids", id, ""};
            const RegistryValue by_default{classes + ext, "", id};
            if (type.role == FileTypeRole::owner) {
                out.keys.push_back(classes + ext);
                out.values.push_back(open_with);
                out.values.push_back(by_default);
            } else {
                out.shared_values.push_back(open_with);
                if (type.role == FileTypeRole::preferred) {
                    out.defaults.push_back(by_default);
                }
            }
        }
    }
    return out;
}

/// The menu entry has the name of the program, as in the package, so that the desktop connects the window to it.
std::vector<FileTypeFile> linux_file_types(const FileTypeSet& set, const std::filesystem::path& program,
                                           const std::filesystem::path& data_home) {
    std::string mime_types;
    std::string declared;
    for (const auto& type : set.types) {
        mime_types += desktop_list(type.mime_types);
        declared += type.mime_xml;
    }
    std::string entry = "[Desktop Entry]\nType=Application\nName=" + desktop_value(set.title) + "\n";
    if (!set.description.empty()) {
        entry += "Comment=" + desktop_value(set.description) + "\n";
    }
    entry += "Exec=" + desktop_exec_quote(path_to_utf8(program)) + (set.multiple ? " %F" : " %f") + "\n";
    entry += "Icon=" + icon_value(set, program) + "\nTerminal=false\n";
    entry += "Categories=" + desktop_list(set.categories) + "\n";
    entry += "StartupWMClass=" + set.program + "\nMimeType=" + mime_types + "\n";
    std::vector<FileTypeFile> files{{data_home / "applications" / (set.program + ".desktop"), std::move(entry)}};
    if (!declared.empty()) {
        files.push_back({data_home / "mime" / "packages" / (set.program + ".xml"),
                         "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                         "<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n" +
                             declared + "</mime-info>\n"});
    }
    return files;
}

/// Uses the XDG variable, then the home folder.
std::filesystem::path linux_data_home() {
    if (auto folder = environment_path("XDG_DATA_HOME"); !folder.empty()) {
        return folder;
    }
    return home_folder() / ".local" / "share";
}

/// Writes the registration of this system.
Result<std::vector<std::string>> install_file_types(const FileTypeSet& set, const std::filesystem::path& program,
                                                    const std::filesystem::path& data_home) {
    if (program.empty()) {
        return Error{ErrorCode::not_found, "Cannot find the program " + set.program};
    }
    std::vector<std::string> lines;
#if defined(_WIN32)
    (void)data_home;
    auto types = windows_file_types(set, program);
    for (auto* values : {&types.values, &types.shared_values}) {
        if (auto ok = write_user_registry(*values); !ok.ok()) {
            return ok.error();
        }
    }
    for (const auto& value : types.defaults) {
        // An extension that has a class belongs to another program.
        if (registry_class_default(value.key.substr(kClasses.size())).empty()) {
            if (auto ok = write_user_registry({&value, 1}); !ok.ok()) {
                return ok.error();
            }
        }
    }
    notify_system();
    for (const auto& type : set.types) {
        lines.push_back(type.name + ": HKEY_CURRENT_USER\\" + std::string(kClasses) + windows_class(set, type));
    }
#elif defined(__APPLE__)
    (void)data_home;
    const auto bundle = bundle_of(program);
    if (bundle.empty()) {
        return Error{ErrorCode::not_found, path_to_utf8(program) + " is not in an app bundle"};
    }
    const std::string path = path_to_utf8(bundle);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        kCFAllocatorDefault, reinterpret_cast<const UInt8*>(path.data()), static_cast<CFIndex>(path.size()), true);
    const OSStatus status = url == nullptr ? paramErr : LSRegisterURL(url, true);
    if (url != nullptr) {
        CFRelease(url);
    }
    if (status != noErr) {
        return Error{ErrorCode::io, "macOS did not accept the file types of " + path};
    }
    lines.push_back(path);
#else
    const auto folder = data_home.empty() ? linux_data_home() : data_home;
    for (const auto& f : linux_file_types(set, program, folder)) {
        if (auto ok = write_file_atomic(f.file, f.text, true); !ok.ok()) {
            return ok.error();
        }
        lines.push_back(path_to_utf8(f.file));
    }
    notify_system(folder);
#endif
    return lines;
}

/// Removes the registration of this system.
Result<std::vector<std::string>> remove_file_types(const FileTypeSet& set, const std::filesystem::path& data_home) {
    std::vector<std::string> lines;
#if defined(_WIN32)
    (void)data_home;
    // The keys and the names do not depend on the program file.
    const auto types = windows_file_types(set, {});
    for (const auto& value : types.defaults) {
        if (is_own_default(value)) {
            if (auto ok = remove_user_registry_value(value.key, value.name); !ok.ok()) {
                return ok.error();
            }
        }
    }
    for (const auto& value : types.shared_values) {
        if (auto ok = remove_user_registry_value(value.key, value.name); !ok.ok()) {
            return ok.error();
        }
    }
    for (const auto& key : types.keys) {
        auto removed = remove_user_registry_key(key);
        if (!removed.ok()) {
            return removed.error();
        }
        if (removed.value()) {
            lines.push_back("HKEY_CURRENT_USER\\" + key);
        }
    }
    notify_system();
#elif defined(__APPLE__)
    (void)data_home;
    return Error{ErrorCode::unsupported,
                 "On macOS, the file types belong to the app. To remove them, move " + set.title + " to the Trash"};
#else
    const auto folder = data_home.empty() ? linux_data_home() : data_home;
    for (const auto& f : linux_file_types(set, {}, folder)) {
        std::error_code ec;
        if (std::filesystem::remove(f.file, ec)) {
            lines.push_back(path_to_utf8(f.file));
        } else if (ec) {
            return Error{ErrorCode::io, "Cannot remove " + path_to_utf8(f.file)};
        }
    }
    if (!lines.empty()) {
        notify_system(folder);
    }
#endif
    return lines;
}

/// Compares the registration with the one that install_file_types() makes.
bool file_types_installed(const FileTypeSet& set, const std::filesystem::path& program,
                          const std::filesystem::path& data_home) {
#if defined(_WIN32)
    (void)data_home;
    const auto command = "Applications\\" + set.program + ".exe\\shell\\open\\command";
    return registry_class_default(command) == open_command(program);
#elif defined(__APPLE__)
    (void)set;
    (void)data_home;
    return !bundle_of(program).empty();
#else
    const auto files = linux_file_types(set, program, data_home.empty() ? linux_data_home() : data_home);
    return std::all_of(files.begin(), files.end(), [](const FileTypeFile& f) {
        const auto text = read_text_file(f.file);
        return text.ok() && text.value() == f.text;
    });
#endif
}

}  // namespace dc
