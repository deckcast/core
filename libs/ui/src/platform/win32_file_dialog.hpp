// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The common item dialog of Windows (IFileOpenDialog and IFileSaveDialog) for the file dialogs of dc_ui.

#include <string>

#include <deckcast/ui/file_dialog.hpp>

namespace dc::ui::detail {

/// Gives the pattern text of a filter for COMDLG_FILTERSPEC: the patterns joined with ";", or "*.*" for all files.
[[nodiscard]] std::wstring win32_filter_spec(const FileFilter& filter);

/// Shows the common item dialog over a window (an HWND) and waits until it closes. It runs a modal message loop.
/// Gives FileDialogStatus::unavailable when COM cannot make the dialog.
[[nodiscard]] FileDialogResult show_win32_file_dialog(void* owner, const FileDialogOptions& options);

}  // namespace dc::ui::detail
