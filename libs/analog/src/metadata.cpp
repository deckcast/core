// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "metadata.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <string_view>
#include <utility>

namespace dc::analog::detail {

namespace {

using Json = nlohmann::json;

/// The most fields that a set can have: more than 20 hours of NTSC video. It stops a damaged field number.
constexpr s64 kMaxFields = 5'000'000;

/// Gives a number of a JSON object, or the fallback when it does not exist or has another type.
f64 number(const Json& object, const char* key, f64 fallback = 0.0) {
    const auto it = object.find(key);
    return it != object.end() && it->is_number() ? it->get<f64>() : fallback;
}

/// Gives a whole number of 0 or more of a JSON object, or 0.
u32 whole(const Json& object, const char* key) {
    return static_cast<u32>(std::clamp(number(object, key), 0.0, 4294967295.0));
}

/// Sets the format of the sound. A number that is not possible gives a rate of 0, which means unknown.
void set_sound(f64 bits, f64 rate, SoundFormat& sound) noexcept {
    sound.bits = bits == 24.0 ? 24 : 16;
    sound.rate = rate >= 8000.0 && rate <= 192000.0 ? static_cast<u32>(rate + 0.5) : 0;
}

/// Gives a text of a JSON object, or an empty text.
std::string text(const Json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

/// Gives a boolean of a JSON object, or the fallback.
bool flag(const Json& object, const char* key, bool fallback) {
    const auto it = object.find(key);
    return it != object.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

/// Reads the "videoParameters" object.
void read_video_parameters(const Json& video, TbcMetadata& out) {
    CaptureInfo& info = out.info;
    info.system_name = text(video, "system");
    // Files from before 2022 have two flags in place of the name.
    if (info.system_name.empty()) {
        info.system_name = flag(video, "isSourcePalM", false)  ? "PAL-M"
                           : flag(video, "isSourcePal", false) ? "PAL"
                                                               : "NTSC";
    }
    info.system = parse_video_system(info.system_name);
    info.tape_format = text(video, "tapeFormat");
    info.widescreen = flag(video, "isWidescreen", false);
    info.sample_rate = number(video, "sampleRate");
    info.width = whole(video, "fieldWidth");
    info.active_start = whole(video, "activeVideoStart");
    info.active_end = whole(video, "activeVideoEnd");
    info.burst_start = whole(video, "colourBurstStart");
    info.burst_end = whole(video, "colourBurstEnd");
    out.field_lines = whole(video, "fieldHeight");
    out.black = number(video, "black16bIre");
    out.white = number(video, "white16bIre");
}

/// Reads one object of the "fields" array.
void read_field(const Json& field, TbcMetadata& out) {
    FieldRecord record;
    record.first = flag(field, "isFirstField", true);
    record.sound_frames = whole(field, "audioSamples");
    record.digital_bytes = whole(field, "efmTValues");
    if (const auto vbi = field.find("vbi"); vbi != field.end() && vbi->is_object()) {
        if (const auto data = vbi->find("vbiData"); data != vbi->end() && data->is_array()) {
            for (usize i = 0; i < std::min(data->size(), record.codes.size()); ++i) {
                const Json& code = (*data)[i];
                record.codes[i] = code.is_number_integer() ? static_cast<u32>(std::max<s64>(code.get<s64>(), 0)) : 0U;
            }
        }
    }
    const auto index = static_cast<u32>(out.fields.size());
    if (const auto drops = field.find("dropOuts"); drops != field.end() && drops->is_object()) {
        const Json lines = drops->value("fieldLine", Json::array());
        const Json starts = drops->value("startx", Json::array());
        const Json ends = drops->value("endx", Json::array());
        for (usize i = 0; i < std::min({lines.size(), starts.size(), ends.size()}); ++i) {
            if (lines[i].is_number() && starts[i].is_number() && ends[i].is_number() && lines[i].get<s64>() > 0) {
                out.dropouts.push_back({index, static_cast<u32>(lines[i].get<s64>() - 1),
                                        static_cast<u32>(std::max<s64>(starts[i].get<s64>(), 0)),
                                        static_cast<u32>(std::max<s64>(ends[i].get<s64>(), 0))});
            }
        }
    }
    out.fields.push_back(record);
}

/// Runs a query and calls a function for each row.
/// @param db     The database.
/// @param sql    The query. It takes no parameters.
/// @param visit  Gets the statement at each row. It gives false for a damaged row.
template <class Visit>
Result<void> each_row(db::Connection& db, std::string_view sql, Visit visit) {
    auto statement = db.prepare(sql);
    if (!statement) {
        return statement.error();
    }
    for (;;) {
        auto more = statement.value()->step();
        if (!more) {
            return more.error();
        }
        if (!more.value()) {
            return {};
        }
        if (!visit(*statement.value())) {
            return fail(ErrorCode::parse, "The metadata has a field number that is not possible");
        }
    }
}

/// Tells if a field number is in the list of the fields.
bool known_field(s64 field, const TbcMetadata& data) noexcept {
    return field >= 0 && field < static_cast<s64>(data.fields.size());
}

}  // namespace

/// Opens the database so that this program cannot change it.
Result<std::unique_ptr<db::Connection>> open_metadata(const std::filesystem::path& file) {
    db::Config config;
    config.file = file;
    config.read_only = true;
    config.create = false;
    config.wal = false;
    return db::Connection::open(config);
}

/// Reads the tables of the .tbc.db file.
Result<TbcMetadata> read_tbc_database(const std::filesystem::path& file) {
    auto opened = open_metadata(file);
    if (!opened) {
        return opened.error();
    }
    db::Connection& db = *opened.value();
    TbcMetadata out;
    bool found = false;
    auto done = each_row(
        db,
        "SELECT system, decoder, capture_notes, is_widescreen, video_sample_rate, field_width, field_height, "
        "active_video_start, active_video_end, colour_burst_start, colour_burst_end, black_16b_ire, white_16b_ire "
        "FROM capture ORDER BY capture_id LIMIT 1",
        [&](const db::Statement& row) {
            const auto size = [&row](int column) { return static_cast<u32>(std::max<s64>(row.column_int(column), 0)); };
            CaptureInfo& info = out.info;
            info.system_name = row.column_text(0);
            info.system = parse_video_system(info.system_name);
            info.decoder = row.column_text(1);
            info.notes = row.column_text(2);
            info.widescreen = row.column_int(3) != 0;
            info.sample_rate = row.column_double(4);
            info.width = size(5);
            out.field_lines = size(6);
            info.active_start = size(7);
            info.active_end = size(8);
            info.burst_start = size(9);
            info.burst_end = size(10);
            out.black = row.column_double(11);
            out.white = row.column_double(12);
            found = true;
            return true;
        });
    if (!done) {
        return done.error();
    }
    if (!found) {
        return fail(ErrorCode::parse, "The metadata has no capture");
    }
    // Only our own decoder writes this column.
    bool has_format = false;
    done = each_row(db, "SELECT name FROM pragma_table_info('capture') WHERE name = 'tape_format'",
                    [&](const db::Statement& /*row*/) {
                        has_format = true;
                        return true;
                    });
    if (done && has_format) {
        done =
            each_row(db, "SELECT tape_format FROM capture ORDER BY capture_id LIMIT 1", [&](const db::Statement& row) {
                out.info.tape_format = row.column_text(0);
                return true;
            });
    }
    if (!done) {
        return done.error();
    }
    out.sound.rate = 0;
    done = each_row(db, "SELECT bits, sample_rate FROM pcm_audio_parameters LIMIT 1", [&](const db::Statement& row) {
        set_sound(row.column_double(0), row.column_double(1), out.sound);
        return true;
    });
    if (!done) {
        return done.error();
    }
    // One set has one capture. A field number that is missing keeps the usual order of the fields.
    done = each_row(db,
                    "SELECT field_id, is_first_field, audio_samples, efm_t_values FROM field_record "
                    "ORDER BY capture_id, field_id",
                    [&](const db::Statement& row) {
                        const s64 field = row.column_int(0);
                        if (field < static_cast<s64>(out.fields.size()) || field >= kMaxFields) {
                            return false;
                        }
                        while (static_cast<s64>(out.fields.size()) < field) {
                            FieldRecord missing;
                            missing.first = out.fields.empty() || !out.fields.back().first;
                            out.fields.push_back(missing);
                        }
                        FieldRecord record;
                        record.first = row.column_int(1) != 0;
                        record.sound_frames = static_cast<u32>(std::max<s64>(row.column_int(2), 0));
                        record.digital_bytes = static_cast<u32>(std::max<s64>(row.column_int(3), 0));
                        out.fields.push_back(record);
                        return true;
                    });
    if (!done) {
        return done.error();
    }
    done = each_row(db, "SELECT field_id, vbi0, vbi1, vbi2 FROM vbi", [&](const db::Statement& row) {
        if (known_field(row.column_int(0), out)) {
            for (int i = 0; i < 3; ++i) {
                out.fields[static_cast<usize>(row.column_int(0))].codes[static_cast<usize>(i)] =
                    static_cast<u32>(std::max<s64>(row.column_int(1 + i), 0));
            }
        }
        return true;
    });
    if (!done) {
        return done.error();
    }
    done = each_row(
        db, "SELECT field_id, field_line, startx, endx FROM drop_outs ORDER BY field_id, field_line, startx",
        [&](const db::Statement& row) {
            if (known_field(row.column_int(0), out) && row.column_int(1) > 0) {
                out.dropouts.push_back({static_cast<u32>(row.column_int(0)), static_cast<u32>(row.column_int(1) - 1),
                                        static_cast<u32>(std::max<s64>(row.column_int(2), 0)),
                                        static_cast<u32>(std::max<s64>(row.column_int(3), 0))});
            }
            return true;
        });
    if (!done) {
        return done.error();
    }
    return out;
}

/// Reads the file as a stream, because the file of a long disc can be larger than 1 GB.
Result<TbcMetadata> read_tbc_json(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open the metadata file");
    }
    TbcMetadata out;
    out.sound.rate = 0;
    std::string section;  // The key of the root object that the parser is in.
    const auto visit = [&](int depth, Json::parse_event_t event, Json& value) {
        if (event == Json::parse_event_t::key && depth == 1) {
            section = value.get<std::string>();
        }
        // An object of the "fields" array ends at depth 2. It is read, and then it is not kept.
        if (event == Json::parse_event_t::object_end && depth == 2 && section == "fields") {
            if (out.fields.size() < static_cast<usize>(kMaxFields)) {
                read_field(value, out);
            }
            return false;
        }
        return true;
    };
    const Json root = Json::parse(in, visit, false);
    if (root.is_discarded() || !root.is_object() || !root.contains("videoParameters")) {
        return fail(ErrorCode::parse, "The metadata file is damaged or not complete");
    }
    read_video_parameters(root["videoParameters"], out);
    if (const auto sound = root.find("pcmAudioParameters"); sound != root.end() && sound->is_object()) {
        set_sound(number(*sound, "bits", 16), number(*sound, "sampleRate"), out.sound);
    }
    out.info.decoder = out.info.tape_format.empty() ? "ld-decode" : "vhs-decode";
    return out;
}

}  // namespace dc::analog::detail
