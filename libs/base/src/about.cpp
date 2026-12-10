// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/about.hpp>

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

/// Gives a short text for a command line --version option.
std::string format_about(const AboutInfo& info) {
    std::string out = info.product + " " + about_version_line(info) + "\n";
    if (!info.description.empty()) {
        out += info.description + "\n";
    }
    if (!info.copyright.empty()) {
        out += info.copyright + "\n";
    }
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
    for (const AboutComponent& c : info.components) {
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
