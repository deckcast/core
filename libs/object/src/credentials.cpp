// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/folders.hpp>
#include <deckcast/object/credentials.hpp>

#include <nlohmann/json.hpp>

#include <fstream>
#include <iterator>
#include <system_error>

namespace dc::object {

/// Gives the start of the names of the environment variables of a profile.
std::string profile_variable_prefix(std::string_view profile) {
    std::string out = "DECKCAST_S3_";
    for (const char c : profile) {
        if (c >= 'a' && c <= 'z') {
            out += static_cast<char>(c - 'a' + 'A');
        } else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            out += c;
        } else {
            out += '_';
        }
    }
    return out + "_";
}

/// Reads the keys of a profile from the environment variables.
Result<Credentials> credentials_from_environment(std::string_view profile) {
    const std::string prefix = profile_variable_prefix(profile);
    auto id = environment_variable((prefix + "ACCESS_KEY_ID").c_str());
    auto secret = environment_variable((prefix + "SECRET_ACCESS_KEY").c_str());
    if (!id || !secret || id->empty() || secret->empty()) {
        return fail(ErrorCode::not_found,
                    "The variables " + prefix + "ACCESS_KEY_ID and " + prefix + "SECRET_ACCESS_KEY are not set");
    }
    Credentials credentials;
    credentials.access_key_id = std::move(*id);
    credentials.secret_access_key = std::move(*secret);
    if (auto token = environment_variable((prefix + "SESSION_TOKEN").c_str())) {
        credentials.session_token = std::move(*token);
    }
    return credentials;
}

/// Reads the keys of a profile from a credential file.
Result<Credentials> credentials_from_file(const std::filesystem::path& file, std::string_view profile) {
    std::error_code ec;
    const auto status = std::filesystem::status(file, ec);
    if (ec || !std::filesystem::is_regular_file(status)) {
        return fail(ErrorCode::not_found, "The credential file " + file.string() + " does not exist");
    }
#ifndef _WIN32
    using std::filesystem::perms;
    const auto others = perms::group_read | perms::group_write | perms::others_read | perms::others_write;
    if ((status.permissions() & others) != perms::none) {
        return fail(ErrorCode::invalid_argument,
                    "Other accounts can read or change the credential file " + file.string() + ". Use chmod 600.");
    }
#endif
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open the credential file " + file.string());
    }
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto json = nlohmann::json::parse(text, nullptr, false);
    if (json.is_discarded() || !json.is_object()) {
        return fail(ErrorCode::parse, "The credential file " + file.string() + " is not a JSON object");
    }
    const auto entry = json.find(std::string(profile));
    if (entry == json.end()) {
        return fail(ErrorCode::not_found,
                    "The credential file " + file.string() + " has no profile " + std::string(profile));
    }
    const auto text_of = [&entry](const char* name) -> std::string {
        if (!entry->is_object()) {
            return {};
        }
        const auto field = entry->find(name);
        return (field != entry->end() && field->is_string()) ? field->get<std::string>() : std::string();
    };
    Credentials credentials;
    credentials.access_key_id = text_of("access_key_id");
    credentials.secret_access_key = text_of("secret_access_key");
    credentials.session_token = text_of("session_token");
    if (credentials.access_key_id.empty() || credentials.secret_access_key.empty()) {
        return fail(ErrorCode::parse, "The profile " + std::string(profile) + " of the credential file " +
                                          file.string() + " has no access_key_id or secret_access_key");
    }
    return credentials;
}

/// Finds the keys of a profile.
Result<Credentials> load_credentials(std::string_view profile) {
    if (profile.empty()) {
        return fail(ErrorCode::invalid_argument, "The credential profile is empty");
    }
    auto from_environment = credentials_from_environment(profile);
    if (from_environment) {
        return from_environment;
    }
    for (const auto& folder : {system_settings_folder(), user_settings_folder()}) {
        if (folder.empty()) {
            continue;
        }
        auto from_file = credentials_from_file(folder / credentials_file_name, profile);
        if (from_file || from_file.error().code != ErrorCode::not_found) {
            return from_file;
        }
    }
    if (profile == "instance") {
        return fail(ErrorCode::unsupported, "The keys of the role of a cloud computer are not available yet");
    }
    return fail(ErrorCode::not_found, "No keys for the credential profile " + std::string(profile));
}

}  // namespace dc::object
