// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/portable_schema.hpp>

#include "dialect.hpp"

#include <algorithm>
#include <utility>

namespace dc::db {

namespace {

/// Writes the words in the place of the marks.
std::string expand(std::string_view text, const detail::SchemaWords& words) {
    const std::array<std::pair<std::string_view, std::string_view>, 4> marks{
        {{"{TABLE}", words.table}, {"{ID}", words.id}, {"{TEXT}", words.text}, {"{END}", words.end}}};
    std::string out;
    out.reserve(text.size() + 512);
    while (!text.empty()) {
        const usize at = std::min(text.find('{'), text.size());
        out += text.substr(0, at);
        text.remove_prefix(at);
        bool found = false;
        for (const auto& [mark, word] : marks) {
            if (text.starts_with(mark)) {
                out += word;
                text.remove_prefix(mark.size());
                found = true;
                break;
            }
        }
        if (!found && !text.empty()) {
            // A brace that is not a mark is a part of the SQL.
            out += text.front();
            text.remove_prefix(1);
        }
    }
    return out;
}

}  // namespace

/// Makes all the texts before the migrations, because the migrations refer to them.
PortableSchema::PortableSchema(std::initializer_list<PortableStep> steps) {
    for (usize i = 0; i < steps_.size(); ++i) {
        const detail::SchemaWords words = detail::dialect_of(static_cast<Backend>(i)).schema_words();
        Steps& out = steps_[i];
        for (const PortableStep& step : steps) {
            out.texts.push_back(expand(step.sql, words));
            if (!words.foreign_key_indexes) {
                out.texts.back() += step.foreign_key_indexes;
            }
        }
        usize n = 0;
        for (const PortableStep& step : steps) {
            out.migrations.push_back({step.version, step.description, out.texts[n++]});
        }
    }
}

/// Uses the number of the back end as the index.
std::span<const Migration> PortableSchema::steps(Backend backend) const noexcept {
    return steps_[static_cast<usize>(backend)].migrations;
}

}  // namespace dc::db
