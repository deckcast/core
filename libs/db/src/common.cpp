// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/text.hpp>
#include <deckcast/base/types.hpp>

#include "common.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <locale>
#include <sstream>

namespace dc::db::detail {

/// Copies the text and numbers each "?" that is not inside a quoted text, a quoted name or a comment.
std::string numbered_parameters(std::string_view sql, int& count, std::string_view marker, bool brackets) {
    std::string out;
    out.reserve(sql.size() + 16);
    count = 0;
    usize i = 0;
    while (i < sql.size()) {
        const char c = sql[i];
        if (brackets && c == '[') {
            // A name in brackets. A doubled "]" inside it is part of it.
            const usize start = i++;
            while (i < sql.size()) {
                if (sql[i] == ']') {
                    if (i + 1 < sql.size() && sql[i + 1] == ']') {
                        i += 2;
                        continue;
                    }
                    ++i;
                    break;
                }
                ++i;
            }
            out.append(sql.substr(start, i - start));
        } else if (c == '\'' || c == '"') {
            // A quoted text or name. A doubled quote inside it is part of it.
            const usize start = i++;
            while (i < sql.size()) {
                if (sql[i] == c) {
                    if (i + 1 < sql.size() && sql[i + 1] == c) {
                        i += 2;
                        continue;
                    }
                    ++i;
                    break;
                }
                ++i;
            }
            out.append(sql.substr(start, i - start));
        } else if (c == '-' && i + 1 < sql.size() && sql[i + 1] == '-') {
            const usize end = sql.find('\n', i);
            const usize stop = end == std::string_view::npos ? sql.size() : end;
            out.append(sql.substr(i, stop - i));
            i = stop;
        } else if (c == '/' && i + 1 < sql.size() && sql[i + 1] == '*') {
            const usize end = sql.find("*/", i + 2);
            const usize stop = end == std::string_view::npos ? sql.size() : end + 2;
            out.append(sql.substr(i, stop - i));
            i = stop;
        } else if (c == '?') {
            out += marker;
            out += std::to_string(++count);
            ++i;
        } else {
            out += c;
            ++i;
        }
    }
    return out;
}

namespace {

/// Tells if a character can be part of an unquoted SQL name.
bool is_word_char(char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '$' ||
           static_cast<unsigned char>(c) >= 0x80;
}

/// Compares a word with an upper-case keyword, and ignores the case of the word.
bool is_keyword(std::string_view word, std::string_view keyword) noexcept {
    if (word.size() != keyword.size()) {
        return false;
    }
    for (usize i = 0; i < word.size(); ++i) {
        char c = word[i];
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
        if (c != keyword[i]) {
            return false;
        }
    }
    return true;
}

using text::trim;

}  // namespace

/// Reads the script one token at a time: quoted texts and names, comments, words and other characters.
std::vector<std::string_view> split_statements(std::string_view sql) {
    std::vector<std::string_view> out;
    usize start = 0;
    usize i = 0;
    int depth = 0;
    const auto add = [&](usize end) {
        const std::string_view part = trim(sql.substr(start, end - start));
        if (!part.empty()) {
            out.push_back(part);
        }
    };
    while (i < sql.size()) {
        const char c = sql[i];
        if (c == '\'' || c == '"') {
            ++i;
            while (i < sql.size()) {
                if (sql[i] == c) {
                    if (i + 1 < sql.size() && sql[i + 1] == c) {
                        i += 2;
                        continue;
                    }
                    break;
                }
                ++i;
            }
            ++i;
        } else if (c == '-' && i + 1 < sql.size() && sql[i + 1] == '-') {
            const usize end = sql.find('\n', i);
            i = end == std::string_view::npos ? sql.size() : end;
        } else if (c == '/' && i + 1 < sql.size() && sql[i + 1] == '*') {
            const usize end = sql.find("*/", i + 2);
            i = end == std::string_view::npos ? sql.size() : end + 2;
        } else if (is_word_char(c)) {
            const usize word_start = i;
            while (i < sql.size() && is_word_char(sql[i])) {
                ++i;
            }
            const std::string_view word = sql.substr(word_start, i - word_start);
            if (is_keyword(word, "BEGIN") || is_keyword(word, "CASE")) {
                ++depth;
            } else if (is_keyword(word, "END") && depth > 0) {
                --depth;
            }
        } else if (c == ';' && depth == 0) {
            add(i);
            start = ++i;
        } else {
            ++i;
        }
    }
    add(std::min(i, sql.size()));
    return out;
}

/// Uses 17 significant digits, which keep every double exactly, and replaces a comma decimal sign.
std::string format_double(f64 value) {
    if (std::isnan(value)) {
        return "NaN";
    }
    if (std::isinf(value)) {
        return value > 0 ? "Infinity" : "-Infinity";
    }
    std::array<char, 64> buffer{};
    const int n = std::snprintf(buffer.data(), buffer.size(), "%.17g", value);
    std::string out(buffer.data(), n > 0 ? static_cast<usize>(n) : 0);
    for (char& ch : out) {
        if (ch == ',') {
            ch = '.';
        }
    }
    return out;
}

/// Uses std::from_chars, which does not depend on the locale.
s64 parse_int(std::string_view text) noexcept {
    while (!text.empty() && (text.front() == ' ' || text.front() == '+')) {
        text.remove_prefix(1);
    }
    s64 value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{}) {
        return static_cast<s64>(parse_double(text));
    }
    return value;
}

/// Uses a stream with the classic locale. Also reads "NaN", "Infinity" and "-Infinity".
f64 parse_double(std::string_view text) noexcept {
    if (text == "NaN") {
        return std::numeric_limits<f64>::quiet_NaN();
    }
    if (text == "Infinity" || text == "-Infinity") {
        return text.front() == '-' ? -std::numeric_limits<f64>::infinity() : std::numeric_limits<f64>::infinity();
    }
    try {
        std::istringstream in{std::string(text)};
        in.imbue(std::locale::classic());
        f64 value = 0.0;
        in >> value;
        return in.fail() ? 0.0 : value;
    } catch (...) {
        return 0.0;
    }
}

/// Doubles each "}" and adds the braces.
std::string odbc_braces(std::string_view value) {
    std::string out = "{";
    for (const char c : value) {
        out += c;
        if (c == '}') {
            out += '}';
        }
    }
    out += '}';
    return out;
}

/// Gives the name from the list.
std::string BufferedStatement::column_name(int column) const {
    if (column < 0 || column >= static_cast<int>(names_.size())) {
        return {};
    }
    return names_[static_cast<usize>(column)];
}

/// Gives the value from the row.
const Value* BufferedStatement::at(int column) const noexcept {
    if (column < 0 || column >= static_cast<int>(row_.size())) {
        return nullptr;
    }
    return &row_[static_cast<usize>(column)];
}

/// Copies the value, or gives NULL.
Value BufferedStatement::column(int column) const {
    const Value* v = at(column);
    return v != nullptr ? *v : Value{nullptr};
}

/// Converts with the rules of SQLite: NULL and BLOB give 0, text is parsed.
s64 BufferedStatement::column_int(int column) const {
    const Value* v = at(column);
    if (v == nullptr) {
        return 0;
    }
    if (const auto* i = std::get_if<s64>(v)) {
        return *i;
    }
    if (const auto* d = std::get_if<f64>(v)) {
        return static_cast<s64>(*d);
    }
    if (const auto* s = std::get_if<std::string>(v)) {
        return parse_int(*s);
    }
    return 0;
}

/// Converts with the rules of SQLite: NULL and BLOB give 0.0, text is parsed.
f64 BufferedStatement::column_double(int column) const {
    const Value* v = at(column);
    if (v == nullptr) {
        return 0.0;
    }
    if (const auto* i = std::get_if<s64>(v)) {
        return static_cast<f64>(*i);
    }
    if (const auto* d = std::get_if<f64>(v)) {
        return *d;
    }
    if (const auto* s = std::get_if<std::string>(v)) {
        return parse_double(*s);
    }
    return 0.0;
}

/// Converts numbers to decimal text, and gives the bytes of a BLOB as text.
std::string BufferedStatement::column_text(int column) const {
    const Value* v = at(column);
    if (v == nullptr) {
        return {};
    }
    if (const auto* i = std::get_if<s64>(v)) {
        return std::to_string(*i);
    }
    if (const auto* d = std::get_if<f64>(v)) {
        return format_double(*d);
    }
    if (const auto* s = std::get_if<std::string>(v)) {
        return *s;
    }
    if (const auto* b = std::get_if<Blob>(v)) {
        return std::string(reinterpret_cast<const char*>(b->data()), b->size());
    }
    return {};
}

/// Tells if the value is NULL or the index is out of range.
bool BufferedStatement::is_null(int column) const {
    const Value* v = at(column);
    return v == nullptr || std::holds_alternative<std::nullptr_t>(*v);
}

}  // namespace dc::db::detail
