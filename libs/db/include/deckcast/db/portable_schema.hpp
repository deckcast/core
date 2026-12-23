// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A schema with one SQL text for all the back ends. A module writes each step one time, with marks for the few words
/// that are different, and PortableSchema makes the steps of each back end.

#include <deckcast/db/connection.hpp>
#include <deckcast/db/migrate.hpp>

#include <array>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::db {

/// One step of a schema, with these marks in the SQL:
///
///   {TABLE}  the start of CREATE TABLE. On MySQL the step must be safe to run again.
///   {ID}     the type of the key that the database counts.
///   {TEXT}   the type of a text of at most n characters, for example {TEXT}(200).
///   {END}    the end of CREATE TABLE.
///
/// Do not use the reserved words of a back end as names.
struct PortableStep {
    int version{0};                        ///< The schema version after this step: 1, 2, 3 and so on.
    std::string_view description;          ///< What the step changes, for the log.
    std::string_view sql;                  ///< The SQL statements with the marks.
    std::string_view foreign_key_indexes;  ///< The indexes of the foreign keys. MySQL and Firebird make them.
};

/// The steps of a schema for each back end. Make one static object for each module.
class PortableSchema {
public:
    /// Makes the steps of all the back ends. The descriptions must be constants.
    explicit PortableSchema(std::initializer_list<PortableStep> steps);

    PortableSchema(const PortableSchema&) = delete;
    PortableSchema& operator=(const PortableSchema&) = delete;

    /// Gives the steps of a back end, for migrate() or ChangeTracked::open_tracked().
    [[nodiscard]] std::span<const Migration> steps(Backend backend) const noexcept;

private:
    /// The steps of one back end. The migrations refer to the texts.
    struct Steps {
        std::vector<std::string> texts;
        std::vector<Migration> migrations;
    };

    std::array<Steps, 5> steps_;  ///< In the order of Backend.
};

}  // namespace dc::db
