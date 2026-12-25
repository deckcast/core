// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/csv.hpp>
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/latin_text.hpp>
#include <deckcast/base/report.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace {

using dc::Report;
using dc::usize;

/// Makes a report with a number of rows.
Report sample(int rows) {
    Report r;
    r.title = "Log (test)";
    r.facts = {{"Channel", "FM"}};
    r.columns = {{"Start", 1, false}, {"Title", 3, false}, {"Plays", 1, true}};
    for (int i = 0; i < rows; ++i) {
        r.rows.push_back({std::to_string(i), "Song, \"live\" é", std::to_string(i * 10)});
    }
    r.totals = {{"Items", std::to_string(rows)}};
    return r;
}

/// Counts a text in the bytes.
int count(const std::string& bytes, std::string_view text) {
    int n = 0;
    for (usize at = bytes.find(text); at != std::string::npos; at = bytes.find(text, at + 1)) {
        ++n;
    }
    return n;
}

/// Checks the fields that need quotes.
TEST(Csv, QuotesTheFields) {
    EXPECT_EQ(dc::csv_field("a b"), "a b");
    EXPECT_EQ(dc::csv_field("a,b"), "\"a,b\"");
    EXPECT_EQ(dc::csv_field("a,b", ';'), "a,b");
    EXPECT_EQ(dc::csv_field("a;b", ';'), "\"a;b\"");
    EXPECT_EQ(dc::csv_field("say \"a\""), "\"say \"\"a\"\"\"");
    EXPECT_EQ(dc::csv_field("a\nb"), "\"a\nb\"");
    EXPECT_EQ(dc::csv_field(" a"), "\" a\"");
    EXPECT_EQ(dc::csv_field(""), "");
}

/// Checks the letters with accents, the marks, and the letters that a small set cannot hold.
TEST(LatinText, ChangesTheLetters) {
    const auto plain = dc::text::to_ascii("Björk – Łódź “ß”");
    EXPECT_EQ(plain.text, "Bjork - Lodz \"ss\"");
    EXPECT_EQ(plain.lost, 0U);
    const auto lost = dc::text::to_ascii("Кино!");
    EXPECT_EQ(lost.text, std::string(4, '?') + "!");
    EXPECT_EQ(lost.lost, 4U);
    EXPECT_EQ(dc::text::to_cp1252("é€ł…").text, "\xE9\x80l\x85");
}

/// Checks the lines of a CSV file.
TEST(Report, WritesCsv) {
    EXPECT_EQ(dc::CsvReportWriter().write(sample(1)),
              "\xEF\xBB\xBFStart,Title,Plays\r\n0,\"Song, \"\"live\"\" é\",0\r\n");
    EXPECT_EQ(dc::CsvReportWriter(';').write(sample(0)), "\xEF\xBB\xBFStart;Title;Plays\r\n");
}

/// Checks the parts of a PDF file: each position of the table points to its object, and each page has the titles.
TEST(Report, WritesPdf) {
    const std::string pdf = dc::PdfReportWriter().write(sample(100));
    EXPECT_TRUE(pdf.starts_with("%PDF-1.4"));
    EXPECT_NE(pdf.find("(Log \\(test\\)) Tj"), std::string::npos);
    const int pages = count(pdf, "/Type /Page ");
    EXPECT_EQ(pages, 3);
    EXPECT_EQ(count(pdf, "(Plays) Tj"), pages);
    EXPECT_NE(pdf.find("(3 / 3) Tj"), std::string::npos);
    EXPECT_EQ(count(pdf, "characters are not"), 0);

    const usize table = std::stoul(pdf.substr(pdf.rfind("startxref") + 10));
    ASSERT_EQ(pdf.substr(table, 4), "xref");
    usize line = pdf.find("65535 f \n", table) + 9;
    for (int object = 1; object <= 4 + 2 * pages; ++object, line += 20) {
        const usize offset = std::stoul(pdf.substr(line, 10));
        const std::string start = std::to_string(object) + " 0 obj";
        EXPECT_EQ(pdf.substr(offset, start.size()), start);
    }
}

/// Checks a long text and the note about lost characters.
TEST(Report, FitsTheTextOfPdf) {
    Report r = sample(1);
    r.rows[0][0] = std::string(200, 'W');
    r.rows[0][1] = "Кино";
    const std::string pdf = dc::PdfReportWriter(dc::PaperSize::letter).write(r);
    EXPECT_NE(pdf.find("W\x85) Tj"), std::string::npos);
    EXPECT_NE(pdf.find("(4 characters are not"), std::string::npos);
}

/// Checks the file.
TEST(Report, SavesTheFile) {
    const dc::CsvReportWriter writer;
    const auto file = std::filesystem::temp_directory_path() / ("dc_report_test" + std::string(writer.extension()));
    ASSERT_TRUE(writer.save(sample(2), file).ok());
    EXPECT_EQ(dc::read_text_file(file).value(), writer.write(sample(2)));
    std::filesystem::remove(file);
    EXPECT_FALSE(writer.save(sample(2), file / "no" / "folder.csv").ok());
}

}  // namespace
