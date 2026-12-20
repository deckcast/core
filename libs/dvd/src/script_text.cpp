// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/script_text.hpp>

#include <algorithm>
#include <array>
#include <charconv>

namespace dc::dvd {
namespace {

/// The texts of the assign operations, in the order of AssignOp (random is "= random").
constexpr std::array<std::string_view, 10> kAssignOps{"=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "="};
/// The texts of the compare operations, in the order of CompareOp.
constexpr std::array<std::string_view, 7> kCompareOps{"==", "!=", ">=", ">", "<=", "<", "&"};

/// The links without a target and their texts.
struct NamedLink {
    LinkKind kind;          ///< The kind.
    std::string_view name;  ///< The text.
};
/// The links that have no target.
constexpr std::array<NamedLink, 6> kPlainLinks{{{LinkKind::parent_menu, "parent"},
                                                {LinkKind::calling_menu, "calling-menu"},
                                                {LinkKind::previous_page, "previous-page"},
                                                {LinkKind::next_page, "next-page"},
                                                {LinkKind::loop, "loop"},
                                                {LinkKind::stop, "stop"}}};

/// Splits a line into words at spaces and tabs.
std::vector<std::string_view> words(std::string_view line) {
    std::vector<std::string_view> out;
    usize i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) {
            ++i;
        }
        const usize start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') {
            ++i;
        }
        if (i > start) {
            out.push_back(line.substr(start, i - start));
        }
    }
    return out;
}

/// Reads a whole decimal number that fits in u64, or gives nothing.
std::optional<u64> number(std::string_view text) {
    u64 value = 0;
    const auto* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (text.empty() || ec != std::errc{} || ptr != end) {
        return std::nullopt;
    }
    return value;
}

/// Writes an operand: a number, "rN" or "sN".
std::string operand_text(const Operand& o) {
    const char* prefix = o.kind == OperandKind::reg ? "r" : o.kind == OperandKind::system ? "s" : "";
    return prefix + std::to_string(o.value);
}

/// Reads an operand: a number from 0 to 65535, "rN" or "sN".
std::optional<Operand> operand_of(std::string_view text) {
    Operand o;
    if (!text.empty() && (text[0] == 'r' || text[0] == 's')) {
        o.kind = text[0] == 'r' ? OperandKind::reg : OperandKind::system;
        text.remove_prefix(1);
    }
    const auto n = number(text);
    if (!n || *n > 0xFFFF) {
        return std::nullopt;
    }
    o.value = static_cast<u16>(*n);
    return o;
}

/// Reads the link of the words from a place to the end.
Result<Link> link_of(const std::vector<std::string_view>& w, usize from) {
    /// Gives the failure for a link that cannot be read.
    auto bad = [&] {
        std::string text;
        for (usize i = from; i < w.size(); ++i) {
            text += (i > from ? " " : "") + std::string(w[i]);
        }
        return fail(ErrorCode::parse, "\"" + text + "\" is not a link");
    };
    const usize n = w.size() - std::min(from, w.size());
    if (n == 0) {
        return fail(ErrorCode::parse, "A link is missing");
    }
    const auto kind = w[from];
    for (const auto& plain : kPlainLinks) {
        if (kind == plain.name) {
            return n == 1 ? Result<Link>(Link{plain.kind, 0, 0, 0}) : Result<Link>(bad());
        }
    }
    Link link;
    const auto id = n >= 2 ? number(w[from + 1]) : std::nullopt;
    if (!id || *id == 0) {
        return bad();
    }
    link.target = *id;
    if (kind == "menu") {
        link.kind = LinkKind::menu;
        if (n == 4 && w[from + 2] == "page") {
            const auto page = number(w[from + 3]);
            if (!page || *page == 0 || *page > 0xFFFFFFFFULL) {
                return bad();
            }
            link.page = static_cast<u32>(*page - 1);
            return link;
        }
        return n == 2 ? Result<Link>(link) : Result<Link>(bad());
    }
    if (kind == "chapter") {
        const auto chapter = n == 3 ? number(w[from + 2]) : std::nullopt;
        if (!chapter || *chapter == 0) {
            return bad();
        }
        link.kind = LinkKind::chapter;
        link.chapter = *chapter;
        return link;
    }
    if (n != 2) {
        return bad();
    }
    if (kind == "title") {
        link.kind = LinkKind::title;
    } else if (kind == "playlist") {
        link.kind = LinkKind::playlist;
    } else if (kind == "script") {
        link.kind = LinkKind::script;
    } else {
        return bad();
    }
    return link;
}

/// Reads one line that has words: an assignment, "go LINK" or "if A CMP B go LINK".
Result<ScriptCommand> command_of(const std::vector<std::string_view>& w) {
    if (w[0] == "go") {
        auto link = link_of(w, 1);
        if (!link.ok()) {
            return link.error();
        }
        return ScriptCommand{JumpCommand{link.value(), std::nullopt}};
    }
    if (w[0] == "if") {
        if (w.size() < 6 || w[4] != "go") {
            return fail(ErrorCode::parse, "Write a condition as \"if r0 == 1 go ...\"");
        }
        const auto left = operand_of(w[1]);
        const auto right = operand_of(w[3]);
        const auto op = std::find(kCompareOps.begin(), kCompareOps.end(), w[2]);
        if (!left || left->kind == OperandKind::value) {
            return fail(ErrorCode::parse, "\"" + std::string(w[1]) + "\" is not a register");
        }
        if (op == kCompareOps.end()) {
            return fail(ErrorCode::parse, "\"" + std::string(w[2]) + "\" is not a compare operation");
        }
        if (!right) {
            return fail(ErrorCode::parse, "\"" + std::string(w[3]) + "\" is not a number or a register");
        }
        auto link = link_of(w, 5);
        if (!link.ok()) {
            return link.error();
        }
        const Condition when{*left, static_cast<CompareOp>(op - kCompareOps.begin()), *right};
        return ScriptCommand{JumpCommand{link.value(), when}};
    }
    const auto target = operand_of(w[0]);
    if (!target || target->kind != OperandKind::reg) {
        return fail(ErrorCode::parse, "\"" + std::string(w[0]) + "\" is not a command");
    }
    if (target->value > 0xFF) {
        return fail(ErrorCode::parse, "\"" + std::string(w[0]) + "\" is not a register");
    }
    AssignCommand a;
    a.reg = static_cast<u8>(target->value);
    if (w.size() == 4 && w[1] == "=" && w[2] == "random") {
        a.op = AssignOp::random;
    } else if (w.size() == 3) {
        const auto op = std::find(kAssignOps.begin(), kAssignOps.end() - 1, w[1]);
        if (op == kAssignOps.end() - 1) {
            return fail(ErrorCode::parse, "\"" + std::string(w[1]) + "\" is not an assign operation");
        }
        a.op = static_cast<AssignOp>(op - kAssignOps.begin());
    } else {
        return fail(ErrorCode::parse, "Write an assignment as \"r0 = 1\" or \"r0 = random 6\"");
    }
    const auto value = operand_of(w.back());
    if (!value) {
        return fail(ErrorCode::parse, "\"" + std::string(w.back()) + "\" is not a number or a register");
    }
    a.value = *value;
    return ScriptCommand{a};
}

}  // namespace

/// Writes the kind and its ids; a menu page counts from 1.
std::string link_to_text(const Link& link) {
    for (const auto& plain : kPlainLinks) {
        if (link.kind == plain.kind) {
            return std::string(plain.name);
        }
    }
    const auto id = std::to_string(link.target);
    switch (link.kind) {
        case LinkKind::menu: return "menu " + id + (link.page > 0 ? " page " + std::to_string(link.page + 1) : "");
        case LinkKind::title: return "title " + id;
        case LinkKind::chapter: return "chapter " + id + " " + std::to_string(link.chapter);
        case LinkKind::playlist: return "playlist " + id;
        case LinkKind::script: return "script " + id;
        default: return "none";
    }
}

/// Splits the text into words and reads them from the first word.
Result<Link> link_from_text(std::string_view text) {
    return link_of(words(text), 0);
}

/// Writes an assignment or a jump.
std::string command_to_text(const ScriptCommand& command) {
    if (const auto* a = std::get_if<AssignCommand>(&command)) {
        const std::string op =
            a->op == AssignOp::random ? "= random" : std::string(kAssignOps[static_cast<usize>(a->op)]);
        return "r" + std::to_string(a->reg) + " " + op + " " + operand_text(a->value);
    }
    const auto& j = std::get<JumpCommand>(command);
    std::string text;
    if (j.when) {
        text = "if " + operand_text(j.when->left) + " " +
               std::string(kCompareOps[static_cast<usize>(j.when->compare)]) + " " + operand_text(j.when->right) + " ";
    }
    return text + "go " + link_to_text(j.link);
}

/// Ends each line with a line feed.
std::string script_to_text(const Script& script) {
    std::string text;
    for (const auto& c : script.commands) {
        text += command_to_text(c) + "\n";
    }
    return text;
}

/// Reads each line; the first bad line stops the parse.
Result<std::vector<ScriptCommand>> parse_script(std::string_view text) {
    std::vector<ScriptCommand> out;
    usize line_number = 0;
    while (!text.empty()) {
        ++line_number;
        const usize end = std::min(text.find('\n'), text.size());
        std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        line = line.substr(0, std::min(line.find('#'), line.size()));
        const auto w = words(line);
        if (w.empty()) {
            continue;
        }
        auto command = command_of(w);
        if (!command.ok()) {
            return fail(ErrorCode::parse, "Line " + std::to_string(line_number) + ": " + command.error().message);
        }
        out.push_back(std::move(command.value()));
    }
    return out;
}

}  // namespace dc::dvd
