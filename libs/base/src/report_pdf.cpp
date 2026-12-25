// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// Writes the subset of PDF 1.4 (ISO 32000-1) that a table needs: pages, text in two standard fonts, and lines.

#include <deckcast/base/latin_text.hpp>
#include <deckcast/base/report.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <utility>

namespace dc {

namespace {

/// The widths of the characters 32 to 126 of Helvetica, in 1/1000 of the font size (Adobe font metrics).
constexpr std::array<u16, 95> helvetica_widths = {
    278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333,  278, 278, 556, 556, 556,
    556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556, 1015, 667, 667, 722, 722, 667,
    611, 778, 722, 278, 500, 667, 556, 833, 722, 778, 667, 778, 722, 667,  611, 722, 667, 944, 667,
    667, 611, 278, 278, 278, 469, 556, 333, 556, 556, 500, 556, 556, 278,  556, 556, 222, 222, 500,
    222, 833, 556, 556, 556, 556, 333, 500, 278, 556, 500, 722, 500, 500,  500, 334, 260, 334, 584};

constexpr char ellipsis = '\x85';  ///< "…" in the code page 1252.

/// The fonts of the page resources.
enum class Font : u8 { regular, bold };

/// Gives the width of a character of the code page 1252. A letter with an accent is as wide as the letter.
u32 char_width(char c) noexcept {
    const u32 code = static_cast<u8>(c);
    if (code >= 32 && code < 127) {
        return helvetica_widths[code - 32];
    }
    if (c == ellipsis) {
        return 1000;
    }
    u32 width = 0;
    for (const char base : text::ascii_of(code)) {
        width += char_width(base);
    }
    return width == 0 ? 600 : width;
}

/// Gives the width of a text. The bold font is a little wider than the regular font.
f32 text_width(std::string_view text, f32 size, Font font) noexcept {
    u32 width = 0;
    for (const char c : text) {
        width += char_width(c);
    }
    return static_cast<f32>(width) * size / 1000 * (font == Font::bold ? 1.08F : 1.0F);
}

/// Writes a number with two decimals. The C locale does not change it.
std::string number(f32 value) {
    const auto hundredths = static_cast<s64>(value * 100 + (value < 0 ? -0.5F : 0.5F));
    const s64 size = hundredths < 0 ? -hundredths : hundredths;
    std::string out = hundredths < 0 ? "-" : "";
    out += std::to_string(size / 100);
    const s64 rest = size % 100;
    return out + (rest < 10 ? ".0" : ".") + std::to_string(rest);
}

/// Writes a PDF string.
std::string literal(std::string_view text) {
    std::string out = "(";
    for (const char c : text) {
        if (static_cast<u8>(c) < 32) {
            out += ' ';
            continue;
        }
        if (c == '(' || c == ')' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + ")";
}

/// Puts the parts of a report on pages.
class PageMaker {
public:
    /// Starts the first page. The size is in points.
    PageMaker(f32 width, f32 height) : width_(width), height_(height) { add_page(); }

    /// Adds the full report.
    void add(const Report& report) {
        add_line(convert(report.title), 16, Font::bold);
        for (const ReportFact& fact : report.facts) {
            add_line(convert(fact.name + ": " + fact.value), 9, Font::regular);
        }
        y_ -= 10;
        find_columns(report.columns);
        add_header();
        for (const auto& row : report.rows) {
            if (y_ - line_height < margin) {
                add_page();
                add_header();
            }
            std::vector<std::string> cells;
            cells.reserve(row.size());
            for (const std::string& cell : row) {
                cells.push_back(convert(cell));
            }
            add_row(cells, Font::regular);
        }
        y_ -= 6;
        for (const ReportFact& total : report.totals) {
            add_line(convert(total.name + ": " + total.value), 9, Font::bold);
        }
        if (lost_ > 0) {
            add_line(
                std::to_string(lost_) + " characters are not in the fonts of this file. The CSV file has all of them.",
                9, Font::regular);
        }
    }

    /// Adds the page numbers, and gives the streams of the pages.
    [[nodiscard]] std::vector<std::string> take() && {
        for (usize i = 0; i < pages_.size(); ++i) {
            const std::string text = std::to_string(i + 1) + " / " + std::to_string(pages_.size());
            put(pages_[i], text, width_ - margin - text_width(text, 8, Font::regular), margin / 2, 8, Font::regular);
        }
        return std::move(pages_);
    }

private:
    static constexpr f32 margin = 36;
    static constexpr f32 line_height = 13;
    static constexpr f32 gap = 10;  ///< The space between two columns.
    static constexpr f32 row_size = 8;

    /// A column on the page.
    struct Place {
        std::string title;
        f32 x;
        f32 width;
        bool number;
    };

    /// Changes a text to the characters of the fonts, and counts the lost ones.
    std::string convert(std::string_view utf8) {
        text::SmallText small = text::to_cp1252(utf8);
        lost_ += small.lost;
        return std::move(small.text);
    }

    /// Starts a page.
    void add_page() {
        pages_.emplace_back();
        y_ = height_ - margin;
    }

    /// Adds a text to a page.
    static void put(std::string& page, std::string_view text, f32 x, f32 y, f32 size, Font font) {
        page += "BT /F" + std::to_string(static_cast<int>(font) + 1) + " " + number(size) + " Tf " + number(x) + " " +
                number(y) + " Td " + literal(text) + " Tj ET\n";
    }

    /// Adds one line of text with the full width.
    void add_line(const std::string& text, f32 size, Font font) {
        const f32 height = size * 1.5F;
        if (y_ - height < margin) {
            add_page();
        }
        y_ -= height;
        put(pages_.back(), shorten(text, width_ - 2 * margin, size, font), margin, y_, size, font);
    }

    /// Divides the width of the page.
    void find_columns(const std::vector<ReportColumn>& columns) {
        f32 shares = 0;
        for (const ReportColumn& c : columns) {
            shares += c.share;
        }
        f32 x = margin;
        for (const ReportColumn& c : columns) {
            const f32 width = (width_ - 2 * margin) * c.share / shares;
            places_.push_back({convert(c.title), x, width - gap, c.number});
            x += width;
        }
    }

    /// Adds the titles of the columns with a line below them.
    void add_header() {
        std::vector<std::string> titles;
        for (const Place& p : places_) {
            titles.push_back(p.title);
        }
        add_row(titles, Font::bold);
        pages_.back() += "0.5 w " + number(margin) + " " + number(y_ - 3) + " m " + number(width_ - margin) + " " +
                         number(y_ - 3) + " l S\n";
        y_ -= 3;
    }

    /// Adds one text to each column. The caller made the space.
    void add_row(const std::vector<std::string>& cells, Font font) {
        y_ -= line_height;
        for (usize i = 0; i < std::min(cells.size(), places_.size()); ++i) {
            const Place& place = places_[i];
            const std::string text = shorten(cells[i], place.width, row_size, font);
            const f32 space = place.number ? place.width - text_width(text, row_size, font) : 0;
            if (!text.empty()) {
                put(pages_.back(), text, place.x + space, y_, row_size, font);
            }
        }
    }

    /// Cuts a text that is too wide.
    static std::string shorten(const std::string& text, f32 width, f32 size, Font font) {
        if (text_width(text, size, font) <= width) {
            return text;
        }
        const std::string end(1, ellipsis);
        f32 used = text_width(end, size, font);
        usize count = 0;
        while (count < text.size()) {
            used += text_width(std::string_view(text).substr(count, 1), size, font);
            if (used > width) {
                break;
            }
            ++count;
        }
        return text.substr(0, count) + end;
    }

    f32 width_;
    f32 height_;
    f32 y_{0};  ///< The base line of the last text.
    std::vector<std::string> pages_;
    std::vector<Place> places_;
    usize lost_{0};
};

/// Writes the objects of a PDF file with their positions.
class PdfFile {
public:
    /// Writes the header. The second line tells programs that the file has binary data.
    PdfFile() : bytes_("%PDF-1.4\n%\xE2\xE3\xCF\xD3\n") {}

    /// Adds the next object. The first one has the number 1.
    void add_object(std::string_view body) {
        offsets_.push_back(bytes_.size());
        bytes_ += std::to_string(offsets_.size()) + " 0 obj\n";
        bytes_ += body;
        bytes_ += "\nendobj\n";
    }

    /// Writes the table of the positions and the end. The catalog is the object 1.
    [[nodiscard]] std::string finish() && {
        const usize table = bytes_.size();
        const std::string count = std::to_string(offsets_.size() + 1);
        bytes_ += "xref\n0 " + count + "\n0000000000 65535 f \n";
        for (const usize offset : offsets_) {
            char line[24];
            std::snprintf(line, sizeof(line), "%010llu 00000 n \n", static_cast<unsigned long long>(offset));
            bytes_ += line;
        }
        bytes_ += "trailer\n<< /Size " + count + " /Root 1 0 R >>\nstartxref\n" + std::to_string(table) + "\n%%EOF\n";
        return std::move(bytes_);
    }

private:
    std::string bytes_;
    std::vector<usize> offsets_;
};

}  // namespace

/// The objects are the catalog, the list of the pages, the two fonts, and then each page with its stream.
std::string PdfReportWriter::write(const Report& report) const {
    const auto [width, height] = paper_ == PaperSize::a4 ? std::pair(841.89F, 595.28F) : std::pair(792.0F, 612.0F);
    PageMaker maker(width, height);
    maker.add(report);
    const std::vector<std::string> pages = std::move(maker).take();

    constexpr usize first_page = 5;
    std::string kids;
    for (usize i = 0; i < pages.size(); ++i) {
        kids += std::to_string(first_page + 2 * i) + " 0 R ";
    }
    PdfFile file;
    file.add_object("<< /Type /Catalog /Pages 2 0 R >>");
    file.add_object("<< /Type /Pages /Count " + std::to_string(pages.size()) + " /Kids [" + kids + "] /MediaBox [0 0 " +
                    number(width) + " " + number(height) + "] /Resources << /Font << /F1 3 0 R /F2 4 0 R >> >> >>");
    for (const char* name : {"Helvetica", "Helvetica-Bold"}) {
        file.add_object(std::string("<< /Type /Font /Subtype /Type1 /BaseFont /") + name +
                        " /Encoding /WinAnsiEncoding >>");
    }
    for (usize i = 0; i < pages.size(); ++i) {
        file.add_object("<< /Type /Page /Parent 2 0 R /Contents " + std::to_string(first_page + 2 * i + 1) + " 0 R >>");
        file.add_object("<< /Length " + std::to_string(pages[i].size()) + " >>\nstream\n" + pages[i] + "endstream");
    }
    return std::move(file).finish();
}

}  // namespace dc
