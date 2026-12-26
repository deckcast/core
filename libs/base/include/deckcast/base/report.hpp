// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A report: a table with a title and totals, and the writers that make a file from it. A library makes the report, for
/// example the as-run report of a station, and the program selects the writer.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace dc {

/// A column of a report.
struct ReportColumn {
    std::string title;   ///< The title.
    f32 share{1};        ///< The part of the page width, compared with the shares of the other columns.
    bool number{false};  ///< Puts the texts at the right side of the column.
};

/// A name with its value, for example "Channel" and "FM".
struct ReportFact {
    std::string name;   ///< The name.
    std::string value;  ///< The value.
};

/// A report. Each row has one text for each column. All the texts are UTF-8.
struct Report {
    std::string title;                           ///< The title.
    std::vector<ReportFact> facts;               ///< What the report is about, for example the channel and the days.
    std::vector<ReportColumn> columns;           ///< The columns.
    std::vector<std::vector<std::string>> rows;  ///< The rows.
    std::vector<ReportFact> totals;              ///< The totals.
};

/// The base class of the writers. A writer has no state, so any thread can use it.
class ReportWriter {
public:
    /// Makes a writer.
    ReportWriter() = default;
    ReportWriter(const ReportWriter&) = delete;
    ReportWriter& operator=(const ReportWriter&) = delete;
    /// Frees the writer.
    virtual ~ReportWriter() = default;

    /// Gives the extension of the file, for example ".csv".
    [[nodiscard]] virtual std::string_view extension() const noexcept = 0;

    /// Gives the bytes of the file.
    [[nodiscard]] virtual std::string write(const Report& report) const = 0;

    /// Writes the file. A failure leaves no partial file.
    /// @param report  The report.
    /// @param file    The path. An existing file is replaced.
    [[nodiscard]] Result<void> save(const Report& report, const std::filesystem::path& file) const;
};

/// Writes a CSV file for other programs: the titles of the columns and the rows, in UTF-8 with a byte order mark. The
/// facts and the totals are not in the file, because they are not rows.
class CsvReportWriter final : public ReportWriter {
public:
    /// Uses a separator. Spreadsheet programs of some countries expect ";".
    explicit CsvReportWriter(char separator = ',') noexcept : separator_(separator) {}

    /// Gives ".csv".
    [[nodiscard]] std::string_view extension() const noexcept override { return ".csv"; }
    /// Gives the bytes of the file.
    [[nodiscard]] std::string write(const Report& report) const override;

private:
    char separator_;
};

/// The size of a printed page.
enum class PaperSize : u8 {
    a4,      ///< 210 x 297 mm.
    letter,  ///< 8.5 x 11 inches.
};

/// Writes a PDF file for people, on pages in landscape format with the column titles on each page.
///
/// The file uses the standard fonts of each PDF program, which have only the letters of Western Europe. A different
/// letter loses its accent or becomes "?", and then the last page has a note about it. A text that is too long for its
/// column ends with "…".
class PdfReportWriter final : public ReportWriter {
public:
    /// Uses a paper size.
    explicit PdfReportWriter(PaperSize paper = PaperSize::a4) noexcept : paper_(paper) {}

    /// Gives ".pdf".
    [[nodiscard]] std::string_view extension() const noexcept override { return ".pdf"; }
    /// Gives the bytes of the file.
    [[nodiscard]] std::string write(const Report& report) const override;

private:
    PaperSize paper_;
};

}  // namespace dc
