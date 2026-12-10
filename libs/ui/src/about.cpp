// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/ui/about.hpp>

#include <deckcast/ui/button.hpp>
#include <deckcast/ui/context.hpp>
#include <deckcast/ui/image.hpp>
#include <deckcast/ui/label.hpp>
#include <deckcast/ui/painter.hpp>
#include <deckcast/ui/root.hpp>
#include <deckcast/ui/table.hpp>
#include <deckcast/ui/text_area.hpp>
#include <deckcast/ui/theme.hpp>

#include <algorithm>
#include <utility>
#include <vector>

namespace dc::ui {

namespace {

constexpr float kAboutWidth = 440;
constexpr float kLibrariesWidth = 920;
constexpr float kListWidth = 280;
constexpr float kLibrariesHeight = 460;
constexpr int kTextRows = 22;
constexpr float kLogoSide = 72;

/// Gives the text of the right pane for a component: the name, the licence, the web page and the licence text.
std::string component_text(const AboutComponent& c) {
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
        text += "No licence text is available.";
    } else {
        text.append(c.notice);
    }
    return text;
}

/// Gives the text of the right pane for the program itself: the name, the licence, the source code URL and the
/// full licence text.
std::string program_text(const AboutInfo& info) {
    const AboutComponent self{info.product, info.version, info.license, info.repository, "library", info.license_text};
    return component_text(self);
}

/// Adds an empty widget of a height to a column, as extra space between two groups of lines.
void add_space(Stack& column, float height) {
    column.emplace<Spacer>(0.0f).set_fixed_size({1, height});
}

}  // namespace

// --- AboutLogo ---------------------------------------------------------------------------

/// Makes a logo with a side length and an optional image.
AboutLogo::AboutLogo(float side, std::shared_ptr<const Image> image) : side_(side), image_(std::move(image)) {
    set_accessible_name("DeckCast logo");
}

/// Gives the side length in both dimensions.
Size AboutLogo::measure_content(Context&, Size) {
    return {side_, side_};
}

/// Paints the image, or the DeckCast mark: a rounded square in the product color with a record.
void AboutLogo::paint(Painter& p, Context& ctx) const {
    const Rect& b = bounds();
    const float side = std::min(b.width, b.height);
    const Rect box{b.x + (b.width - side) / 2, b.y + (b.height - side) / 2, side, side};
    if (image_ != nullptr) {
        p.draw_image(image_, box);
        return;
    }
    const Theme& t = ctx.theme();
    p.fill_rect(box, t.colors.accent, side * 0.24f);
    const Point c{box.x + side / 2, box.y + side / 2};
    const Color ink = t.colors.on_accent;
    p.stroke_circle(c, side * 0.30f, Stroke{ink, side * 0.06f});
    p.stroke_arc(c, side * 0.19f, 200, 100, Stroke{ink, side * 0.035f, LineCap::round});
    p.fill_circle(c, side * 0.07f, ink);
}

// --- AboutView ---------------------------------------------------------------------------

/// Builds the centered column: the logo, the name, the version lines and the credit line.
AboutView::AboutView(const AboutInfo& info, int year, std::shared_ptr<const Image> logo) : Stack(Axis::vertical, 6.0f) {
    set_align(Align::center);
    emplace<AboutLogo>(kLogoSide, std::move(logo));
    add_space(*this, 6.0f);
    emplace<Label>(info.product, TextRole::heading, TextAlign::center);
    if (!info.description.empty()) {
        emplace<Label>(info.description, TextRole::caption, TextAlign::center);
    }
    add_space(*this, 6.0f);
    emplace<Label>(about_version_line(info), TextRole::body, TextAlign::center);
    emplace<Label>(about_core_line(info), TextRole::body, TextAlign::center);
    add_space(*this, 6.0f);
    emplace<Label>(about_credit_line(info, year), TextRole::caption, TextAlign::center);
    if (!info.repository.empty()) {
        emplace<Label>(info.repository, TextRole::caption, TextAlign::center).set_accent(true);
    }
}

// --- LibrariesView -----------------------------------------------------------------------

/// Builds the list of the libraries and the licence text field, and selects the program.
LibrariesView::LibrariesView(AboutInfo info) : Stack(Axis::horizontal, 16.0f), info_(std::move(info)) {
    set_align(Align::stretch);
    std::vector<std::vector<std::string>> rows;
    rows.reserve(info_.components.size() + 2);
    rows.push_back({info_.product, info_.version});
    rows.push_back({"DeckCast core", info_.core_version});
    for (const AboutComponent& c : info_.components) {
        rows.push_back({c.name, c.version});
    }
    // The rows keep the order of the data, so the columns do not sort.
    std::vector<Column> columns{{"Library", 150, 1, TextAlign::left, false, false},
                                {"Version", 90, 0, TextAlign::left, false, false}};
    list_ =
        &emplace<Table>(std::move(columns), std::make_shared<StringTableModel>(std::move(rows)), SelectionMode::single);
    list_->set_fixed_size({kListWidth, kLibrariesHeight});
    list_->set_accessible_name("Open source libraries");
    list_->on_selection_change([this] {
        const auto selected = list_->selected_rows();
        if (!selected.empty()) {
            show_row(selected.front());
        }
    });
    text_ = &emplace<TextArea>();
    text_->set_read_only(true);
    text_->set_rows(kTextRows);
    text_->set_flex(1);
    text_->set_accessible_name("Licence text");
    show_row(0);
}

/// Shows the licence text of a row. Row 0 is the program, row 1 is core, and row i + 2 is component i.
void LibrariesView::show_row(std::size_t row) {
    if (row >= info_.components.size() + kFirstComponentRow) {
        return;
    }
    shown_ = row;
    list_->preselect(row);
    if (row == 0) {
        text_->set_text(program_text(info_));
    } else if (row == 1) {
        text_->set_text(component_text(about_core_component(info_)));
    } else {
        text_->set_text(component_text(info_.components[row - kFirstComponentRow]));
    }
    text_->select(0, 0);
}

// --- Dialogs -----------------------------------------------------------------------------

/// Shows the About box of a program as a modal dialog.
Dialog& show_about(Context& ctx, AboutInfo info, std::shared_ptr<const Image> logo) {
    auto dialog = std::make_unique<Dialog>("About " + info.product, kAboutWidth);
    dialog->set_body(std::make_unique<AboutView>(info, current_year(), std::move(logo)));
    Context* context = &ctx;
    auto shared = std::make_shared<const AboutInfo>(std::move(info));
    dialog->add_left_button("Open source libraries", [context, shared] { show_libraries(*context, *shared); });
    Button& close = dialog->add_button("Close", {}, DialogButton::accept);
    Dialog& shown = Dialog::show(ctx, std::move(dialog));
    // The focus starts on Close, so that Enter closes the box.
    ctx.root().set_focus(&close, false);
    return shown;
}

/// Shows the "Open source libraries" dialog.
Dialog& show_libraries(Context& ctx, AboutInfo info) {
    auto dialog = std::make_unique<Dialog>("Open source libraries", kLibrariesWidth);
    LibrariesView& view = dialog->set_body(std::make_unique<LibrariesView>(std::move(info)));
    Context* context = &ctx;
    dialog->add_left_button("Copy all", [context, &view] { context->set_clipboard_text(format_notices(view.info())); });
    Button& close = dialog->add_button("Close", {}, DialogButton::accept);
    Dialog& shown = Dialog::show(ctx, std::move(dialog));
    ctx.root().set_focus(&close, false);
    return shown;
}

}  // namespace dc::ui
