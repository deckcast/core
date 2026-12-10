// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/ui/about.hpp>

#include <deckcast/ui/button.hpp>
#include <deckcast/ui/choice.hpp>
#include <deckcast/ui/context.hpp>
#include <deckcast/ui/label.hpp>
#include <deckcast/ui/root.hpp>
#include <deckcast/ui/table.hpp>
#include <deckcast/ui/text_area.hpp>

#include <utility>
#include <vector>

namespace dc::ui {

namespace {

constexpr float kDialogWidth = 720;
constexpr float kTableHeight = 190;
constexpr int kNoticeRows = 9;
constexpr int kLicenseRows = 20;

/// Gives the name of a component kind for the table, for example "Library" for "library".
std::string kind_name(const std::string& kind) {
    if (kind == "font") {
        return "Font";
    }
    if (kind == "model") {
        return "Model";
    }
    if (kind == "data") {
        return "Data";
    }
    return "Library";
}

/// Gives the text of the notice field for a component: the licence, the web page and the notice.
std::string notice_text(const AboutComponent& c) {
    std::string text = c.name;
    if (!c.version.empty()) {
        text += " " + c.version;
    }
    text += "\n";
    if (!c.license.empty()) {
        text += "Licence: " + c.license + "\n";
    }
    if (!c.homepage.empty()) {
        text += "Web page: " + c.homepage + "\n";
    }
    text += "\n";
    if (c.notice.empty()) {
        text += "No notice text is available.";
    } else {
        text.append(c.notice);
    }
    return text;
}

/// Gives the tab text of the components page, with the number of components.
std::string components_tab(const AboutInfo& info) {
    return "Components (" + std::to_string(info.components.size()) + ")";
}

}  // namespace

/// Builds the header, the source code row, the page switch and the two pages.
AboutView::AboutView(AboutInfo info, std::function<void(const std::string&)> copy)
    : Stack(Axis::vertical, 10), info_(std::move(info)), copy_(std::move(copy)) {
    set_align(Align::stretch);

    emplace<Label>(info_.product, TextRole::heading);
    emplace<Label>(about_version_line(info_), TextRole::caption);
    if (!info_.description.empty()) {
        emplace<Label>(info_.description).set_wrap(true);
    }
    if (!info_.copyright.empty()) {
        emplace<Label>(info_.copyright, TextRole::caption);
    }

    auto& source = emplace<Stack>(Axis::horizontal, 8);
    source.set_align(Align::center);
    source.emplace<Label>("Source code:", TextRole::caption);
    auto& url = source.emplace<Label>(info_.repository.empty() ? std::string("Not given") : info_.repository);
    url.set_accent(!info_.repository.empty());
    url.set_flex(1);
    auto& copy_link = source.emplace<Button>("Copy link", ButtonKind::secondary);
    copy_link.set_enabled(!info_.repository.empty());
    copy_link.on_click([this] {
        if (copy_) {
            copy_(info_.repository);
        }
    });
    if (!info_.license.empty()) {
        emplace<Label>("Licence: " + info_.license, TextRole::caption);
    }

    pages_ = &emplace<SegmentedControl>(std::vector<std::string>{components_tab(info_), "Licence"});
    pages_->set_accessible_name("Page");
    pages_->on_change([this](int index) { show_page(index == 1 ? Page::license : Page::components); });

    // The components page: the table and the notice of the selected row.
    auto& components = emplace<Stack>(Axis::vertical, 8);
    components.set_align(Align::stretch);
    components_page_ = &components;
    std::vector<std::vector<std::string>> rows;
    rows.reserve(info_.components.size());
    for (const AboutComponent& c : info_.components) {
        rows.push_back({c.name, c.version, c.license, kind_name(c.kind)});
    }
    // The rows keep the order of info().components, so the columns do not sort.
    std::vector<Column> columns{{"Name", 160, 1, TextAlign::left, false, false},
                                {"Version", 110, 0, TextAlign::left, false, false},
                                {"Licence", 220, 1, TextAlign::left, false, false},
                                {"Kind", 80, 0, TextAlign::left, false, false}};
    table_ = &components.emplace<Table>(std::move(columns), std::make_shared<StringTableModel>(std::move(rows)),
                                        SelectionMode::single);
    table_->set_fixed_size({0, kTableHeight});
    table_->set_accessible_name("Third-party components");
    table_->on_selection_change([this] {
        const auto rows_selected = table_->selected_rows();
        if (!rows_selected.empty()) {
            show_component(rows_selected.front());
        }
    });
    notice_ = &components.emplace<TextArea>();
    notice_->set_read_only(true);
    notice_->set_rows(kNoticeRows);
    notice_->set_accessible_name("Notice of the component");

    // The licence page.
    license_ = &emplace<TextArea>(std::string(info_.license_text));
    license_->set_read_only(true);
    license_->set_rows(kLicenseRows);
    license_->select(0, 0);
    license_->set_accessible_name("Licence text");
    license_page_ = license_;

    if (!info_.components.empty()) {
        table_->preselect(0);
        show_component(0);
    }
    show_page(Page::components);
}

/// Shows a page and hides the other page.
void AboutView::show_page(Page page) {
    page_ = page;
    pages_->set_selected(page == Page::license ? 1 : 0);
    components_page_->set_visible(page == Page::components);
    license_page_->set_visible(page == Page::license);
}

/// Shows the notice of a component in the notice field.
void AboutView::show_component(std::size_t index) {
    if (index >= info_.components.size()) {
        return;
    }
    shown_ = index;
    table_->preselect(index);
    notice_->set_text(notice_text(info_.components[index]));
    notice_->select(0, 0);
}

/// Shows the About box of a program as a modal dialog.
Dialog& show_about(Context& ctx, AboutInfo info) {
    auto dialog = std::make_unique<Dialog>("About " + info.product, kDialogWidth);
    Context* context = &ctx;
    const auto copy = [context](const std::string& text) { context->set_clipboard_text(text); };
    AboutView& view = dialog->set_body(std::make_unique<AboutView>(std::move(info), copy));
    dialog->add_checked_button("Copy all notices", [&view, copy] {
        copy(format_notices(view.info()));
        return false;  // The dialog stays open.
    });
    Button& close = dialog->add_button("Close", {}, DialogButton::accept);
    Dialog& shown = Dialog::show(ctx, std::move(dialog));
    // The focus starts on Close, so that Enter closes the box. "Copy link" is the first button, and would otherwise
    // take the focus and the Enter key.
    ctx.root().set_focus(&close, false);
    return shown;
}

}  // namespace dc::ui
