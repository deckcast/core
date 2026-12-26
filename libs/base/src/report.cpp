// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/report.hpp>

#include <deckcast/base/csv.hpp>
#include <deckcast/base/file_bytes.hpp>

namespace dc {

/// Makes all the bytes first.
Result<void> ReportWriter::save(const Report& report, const std::filesystem::path& file) const {
    return write_file_atomic(file, std::string_view(write(report)));
}

/// The byte order mark tells a spreadsheet program that the text is UTF-8.
std::string CsvReportWriter::write(const Report& report) const {
    std::string out = "\xEF\xBB\xBF";
    const auto add_line = [this, &out](const auto& cells, const auto& text_of) {
        bool first = true;
        for (const auto& cell : cells) {
            if (!first) {
                out += separator_;
            }
            out += csv_field(text_of(cell), separator_);
            first = false;
        }
        out += "\r\n";
    };
    add_line(report.columns, [](const ReportColumn& c) -> const std::string& { return c.title; });
    for (const auto& row : report.rows) {
        add_line(row, [](const std::string& text) -> const std::string& { return text; });
    }
    return out;
}

}  // namespace dc
