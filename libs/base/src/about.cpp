// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/about.hpp>

#include <chrono>

namespace dc {

namespace {

/// Adds a line of equal signs that is as long as a title, below the title.
void append_heading(std::string& out, std::string_view title) {
    out.append(title);
    out.push_back('\n');
    out.append(title.size(), '=');
    out.append("\n\n");
}

/// Adds a text and makes sure that it ends with one line break.
void append_block(std::string& out, std::string_view text) {
    out.append(text);
    if (!text.empty() && text.back() != '\n') {
        out.push_back('\n');
    }
}

}  // namespace

/// Gives the version line, for example "Version 0.1.0 (51e67db)".
std::string about_version_line(const AboutInfo& info) {
    std::string line = "Version " + (info.version.empty() ? std::string("unknown") : info.version);
    if (!info.build.empty()) {
        line += " (" + info.build + ")";
    }
    return line;
}

/// Gives the core version line, for example "Core version 0.1.0 (42acd4b)".
std::string about_core_line(const AboutInfo& info) {
    std::string line = "Core version " + (info.core_version.empty() ? std::string("unknown") : info.core_version);
    if (!info.core_build.empty()) {
        line += " (" + info.core_build + ")";
    }
    return line;
}

/// Gives the credit line for a year, for example "Built by the DeckCast authors, 2026-2028".
std::string about_credit_line(const AboutInfo& info, int year) {
    std::string line = "Built by " + info.authors + ", " + std::to_string(info.first_year);
    if (year > info.first_year) {
        line += "\u2013" + std::to_string(year);
    }
    return line;
}

/// Gives the current year of the system clock, in UTC.
int current_year() {
    const auto today = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());
    return static_cast<int>(std::chrono::year_month_day{today}.year());
}

/// Gives DeckCast core as a component, with its version, licence and licence text.
AboutComponent about_core_component(const AboutInfo& info) {
    return {"DeckCast core", info.core_version,     info.core_license, "https://github.com/deckcast/core",
            "library",       info.core_license_text};
}

/// Gives a short text for a command line --version option.
std::string format_about(const AboutInfo& info) {
    std::string out = info.product + " " + about_version_line(info) + "\n";
    out += about_core_line(info) + "\n";
    if (!info.description.empty()) {
        out += info.description + "\n";
    }
    out += about_credit_line(info, current_year()) + "\n";
    if (!info.repository.empty()) {
        out += "Source code: " + info.repository + "\n";
    }
    if (!info.license.empty()) {
        out += "Licence: " + info.license + "\n";
    }
    if (!info.components.empty()) {
        out += "\nThird-party components:\n";
        for (const AboutComponent& c : info.components) {
            out += "  " + c.name;
            if (!c.version.empty()) {
                out += " " + c.version;
            }
            if (!c.license.empty()) {
                out += " (" + c.license + ")";
            }
            out += "\n";
        }
    }
    return out;
}

/// Gives the full notices text: the licence text of the program, then the notice of each component.
std::string format_notices(const AboutInfo& info) {
    std::string out;
    append_heading(out, info.product + " " + about_version_line(info));
    if (!info.repository.empty()) {
        out += "Source code: " + info.repository + "\n";
    }
    if (!info.license.empty()) {
        out += "Licence: " + info.license + "\n";
    }
    out += "\n";
    append_block(out, info.license_text);
    std::vector<AboutComponent> all;
    all.reserve(info.components.size() + 1);
    all.push_back(about_core_component(info));
    all.insert(all.end(), info.components.begin(), info.components.end());
    for (const AboutComponent& c : all) {
        out += "\n";
        std::string title = c.name;
        if (!c.version.empty()) {
            title += " " + c.version;
        }
        append_heading(out, title);
        if (!c.license.empty()) {
            out += "Licence: " + c.license + "\n";
        }
        if (!c.homepage.empty()) {
            out += "Web page: " + c.homepage + "\n";
        }
        out += "\n";
        append_block(out, c.notice.empty() ? std::string_view("No notice text is available.") : c.notice);
    }
    return out;
}

}  // namespace dc
