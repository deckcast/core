// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The common item dialog of Windows. It needs COM in single-threaded apartment mode on the main thread.

#include <deckcast/base/types.hpp>

#include "win32_file_dialog.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// shobjidl.h needs the types of windows.h.
#include <shobjidl.h>

#include <memory>
#include <vector>

namespace dc::ui::detail {

namespace {

/// Converts UTF-8 text to UTF-16.
std::wstring widen(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<usize>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), n);
    return wide;
}

/// Releases a COM object.
struct Release {
    /// Calls Release on the object.
    void operator()(IUnknown* p) const noexcept {
        if (p != nullptr) {
            p->Release();
        }
    }
};

/// A COM pointer that releases its object.
template <class T>
using Com = std::unique_ptr<T, Release>;

/// Gives the file system path of a shell item, or an empty path.
std::filesystem::path item_path(IShellItem* item) {
    PWSTR name = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &name)) || name == nullptr) {
        return {};
    }
    std::filesystem::path p(name);
    CoTaskMemFree(name);
    return p;
}

/// Gives a text for an HRESULT.
std::string error_text(HRESULT hr) {
    char buffer[32];
    wsprintfA(buffer, "0x%08lX", static_cast<unsigned long>(hr));
    return std::string("The file dialog of Windows failed with error ") + buffer + ".";
}

}  // namespace

/// Joins the patterns of a filter.
std::wstring win32_filter_spec(const FileFilter& filter) {
    if (filter.patterns.empty()) {
        return L"*.*";
    }
    std::wstring spec;
    for (const std::string& p : filter.patterns) {
        if (!spec.empty()) {
            spec += L';';
        }
        spec += p == "*" ? std::wstring(L"*.*") : widen(p);
    }
    return spec;
}

/// Shows the dialog and gives the result.
FileDialogResult show_win32_file_dialog(void* owner, const FileDialogOptions& options) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    /// Ends the COM use of this call when the call started it.
    struct ComScope {
        bool started;
        /// Calls CoUninitialize when this call started COM.
        ~ComScope() {
            if (started) {
                CoUninitialize();
            }
        }
    } scope{SUCCEEDED(init)};

    const bool save = options.mode == FileDialogMode::save;
    IFileDialog* raw = nullptr;
    HRESULT hr = save ? CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileSaveDialog,
                                         reinterpret_cast<void**>(&raw))
                      : CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog,
                                         reinterpret_cast<void**>(&raw));
    if (FAILED(hr) || raw == nullptr) {
        return {FileDialogStatus::unavailable, {}, error_text(hr)};
    }
    Com<IFileDialog> dialog(raw);

    FILEOPENDIALOGOPTIONS flags = 0;
    dialog->GetOptions(&flags);
    flags |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST;
    switch (options.mode) {
        case FileDialogMode::open:
            flags |= FOS_FILEMUSTEXIST;
            if (options.multiple) {
                flags |= FOS_ALLOWMULTISELECT;
            }
            break;
        case FileDialogMode::save: flags |= FOS_OVERWRITEPROMPT; break;
        case FileDialogMode::folder: flags |= FOS_PICKFOLDERS; break;
    }
    dialog->SetOptions(flags);
    if (!options.title.empty()) {
        dialog->SetTitle(widen(options.title).c_str());
    }
    if (!options.accept_label.empty()) {
        dialog->SetOkButtonLabel(widen(options.accept_label).c_str());
    }
    if (options.mode != FileDialogMode::folder && !options.filters.empty()) {
        std::vector<std::wstring> names;
        std::vector<std::wstring> specs;
        for (const FileFilter& f : options.filters) {
            names.push_back(widen(f.name));
            specs.push_back(win32_filter_spec(f));
        }
        std::vector<COMDLG_FILTERSPEC> list;
        for (usize i = 0; i < names.size(); ++i) {
            list.push_back({names[i].c_str(), specs[i].c_str()});
        }
        dialog->SetFileTypes(static_cast<UINT>(list.size()), list.data());
        dialog->SetFileTypeIndex(1);
        if (save) {
            const std::string ext = default_extension(options.filters.front());
            if (!ext.empty()) {
                dialog->SetDefaultExtension(widen(ext.substr(1)).c_str());
            }
        }
    }
    if (save && !options.file_name.empty()) {
        dialog->SetFileName(widen(options.file_name).c_str());
    }
    if (!options.folder.empty()) {
        IShellItem* folder = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(options.folder.c_str(), nullptr, IID_IShellItem,
                                                  reinterpret_cast<void**>(&folder)))) {
            Com<IShellItem> f(folder);
            dialog->SetFolder(f.get());
        }
    }

    hr = dialog->Show(static_cast<HWND>(owner));
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        return {FileDialogStatus::cancelled, {}, {}};
    }
    if (FAILED(hr)) {
        return {FileDialogStatus::failed, {}, error_text(hr)};
    }
    FileDialogResult result{FileDialogStatus::chosen, {}, {}};
    if (options.mode == FileDialogMode::open && options.multiple) {
        IFileOpenDialog* open = nullptr;
        if (SUCCEEDED(dialog->QueryInterface(IID_IFileOpenDialog, reinterpret_cast<void**>(&open)))) {
            Com<IFileOpenDialog> o(open);
            IShellItemArray* items = nullptr;
            if (SUCCEEDED(o->GetResults(&items))) {
                Com<IShellItemArray> list(items);
                DWORD count = 0;
                list->GetCount(&count);
                for (DWORD i = 0; i < count; ++i) {
                    IShellItem* item = nullptr;
                    if (SUCCEEDED(list->GetItemAt(i, &item))) {
                        Com<IShellItem> it(item);
                        if (auto p = item_path(it.get()); !p.empty()) {
                            result.paths.push_back(std::move(p));
                        }
                    }
                }
            }
        }
    } else {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            Com<IShellItem> it(item);
            if (auto p = item_path(it.get()); !p.empty()) {
                result.paths.push_back(std::move(p));
            }
        }
    }
    if (result.paths.empty()) {
        result.status = FileDialogStatus::cancelled;
    }
    return result;
}

}  // namespace dc::ui::detail
