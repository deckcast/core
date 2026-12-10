// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The About box of the DeckCast programs: the name and the version of the program, the URL of its source code, its
/// full licence text, and the third-party components with their versions, licences and notices.
///
/// The data comes from dc::AboutInfo. The CMake function dc_add_about makes it at build time. See docs/about.md.

#include <cstddef>
#include <functional>
#include <memory>
#include <string>

#include <deckcast/base/about.hpp>
#include <deckcast/ui/layout.hpp>
#include <deckcast/ui/popup.hpp>

namespace dc::ui {

class Label;
class SegmentedControl;
class Table;
class TextArea;

/// The body of the About box. The top shows the program, the version, the description, the copyright and the
/// source code URL. Below it, two pages: "Components" has a table of the third-party components and the notice of
/// the selected component, and "Licence" has the full licence text of the program.
class AboutView : public Stack {
public:
    /// The pages of the view.
    enum class Page {
        components,  ///< The table of the components and the notice of the selected component.
        license,     ///< The licence text of the program.
    };

    /// Makes the view. copy puts a text on the clipboard; the "Copy link" button uses it.
    AboutView(AboutInfo info, std::function<void(const std::string&)> copy);

    /// Gives the data.
    [[nodiscard]] const AboutInfo& info() const noexcept { return info_; }

    /// Shows a page.
    void show_page(Page page);
    /// Gives the page that shows.
    [[nodiscard]] Page page() const noexcept { return page_; }

    /// Shows the notice of a component, as a click on its row does. An index out of range does nothing.
    void show_component(std::size_t index);
    /// Gives the index of the component whose notice shows, or AboutView::none.
    [[nodiscard]] std::size_t shown_component() const noexcept { return shown_; }

    /// Gives the table of the components.
    [[nodiscard]] Table& components_table() const noexcept { return *table_; }
    /// Gives the read-only field with the notice of the selected component.
    [[nodiscard]] const TextArea& notice_area() const noexcept { return *notice_; }
    /// Gives the read-only field with the licence text of the program.
    [[nodiscard]] const TextArea& license_area() const noexcept { return *license_; }

    /// The value of shown_component when no component is shown.
    static constexpr std::size_t none = static_cast<std::size_t>(-1);

private:
    AboutInfo info_;
    std::function<void(const std::string&)> copy_;
    SegmentedControl* pages_{nullptr};
    Widget* components_page_{nullptr};
    Widget* license_page_{nullptr};
    Table* table_{nullptr};
    TextArea* notice_{nullptr};
    TextArea* license_{nullptr};
    Page page_{Page::components};
    std::size_t shown_{none};
};

/// Shows the About box of a program as a modal dialog and gives a reference to it. The title is "About <product>".
/// The buttons are "Copy all notices", which puts format_notices(info) on the clipboard, and "Close". Add it to the
/// Help menu of each program as "About <product>".
Dialog& show_about(Context& ctx, AboutInfo info);

}  // namespace dc::ui
