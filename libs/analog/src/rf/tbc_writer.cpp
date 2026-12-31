// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "tbc_writer.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace dc::analog::detail {

namespace {

/// The tables that open_capture() and other readers of the format use.
constexpr const char* kTables[] = {
    "CREATE TABLE capture (capture_id INTEGER PRIMARY KEY, system TEXT NOT NULL, decoder TEXT NOT NULL, "
    "git_branch TEXT, git_commit TEXT, video_sample_rate REAL, active_video_start INTEGER, active_video_end INTEGER, "
    "field_width INTEGER, field_height INTEGER, number_of_sequential_fields INTEGER, colour_burst_start INTEGER, "
    "colour_burst_end INTEGER, is_mapped INTEGER, is_subcarrier_locked INTEGER, is_widescreen INTEGER, "
    "white_16b_ire INTEGER, black_16b_ire INTEGER, blanking_16b_ire INTEGER, capture_notes TEXT, chroma_gain REAL, "
    "tape_format TEXT)",
    "CREATE TABLE pcm_audio_parameters (capture_id INTEGER PRIMARY KEY, bits INTEGER, is_signed INTEGER, "
    "is_little_endian INTEGER, sample_rate REAL)",
    "CREATE TABLE field_record (capture_id INTEGER NOT NULL, field_id INTEGER NOT NULL, audio_samples INTEGER, "
    "decode_faults INTEGER, disk_loc REAL, efm_t_values INTEGER, field_phase_id INTEGER, file_loc INTEGER, "
    "is_first_field INTEGER, median_burst_ire REAL, pad INTEGER, sync_conf INTEGER, "
    "ntsc_is_fm_code_data_valid INTEGER, ntsc_fm_code_data INTEGER, ntsc_field_flag INTEGER, "
    "ntsc_is_video_id_data_valid INTEGER, ntsc_video_id_data INTEGER, ntsc_white_flag INTEGER, ac3_symbols INTEGER, "
    "PRIMARY KEY (capture_id, field_id))",
    "CREATE TABLE vits_metrics (capture_id INTEGER NOT NULL, field_id INTEGER NOT NULL, b_psnr REAL, w_snr REAL, "
    "PRIMARY KEY (capture_id, field_id))",
    "CREATE TABLE vbi (capture_id INTEGER NOT NULL, field_id INTEGER NOT NULL, vbi0 INTEGER NOT NULL, "
    "vbi1 INTEGER NOT NULL, vbi2 INTEGER NOT NULL, PRIMARY KEY (capture_id, field_id))",
    "CREATE TABLE drop_outs (capture_id INTEGER NOT NULL, field_id INTEGER NOT NULL, field_line INTEGER NOT NULL, "
    "startx INTEGER NOT NULL, endx INTEGER NOT NULL, PRIMARY KEY (capture_id, field_id, field_line, startx, endx))",
    "CREATE TABLE vitc (capture_id INTEGER NOT NULL, field_id INTEGER NOT NULL, vitc0 INTEGER, vitc1 INTEGER, "
    "vitc2 INTEGER, vitc3 INTEGER, vitc4 INTEGER, vitc5 INTEGER, vitc6 INTEGER, vitc7 INTEGER, "
    "PRIMARY KEY (capture_id, field_id))",
    "CREATE TABLE closed_caption (capture_id INTEGER NOT NULL, field_id INTEGER NOT NULL, data0 INTEGER, "
    "data1 INTEGER, PRIMARY KEY (capture_id, field_id))",
};

/// Runs a prepared statement one time.
Result<void> run(db::Statement& statement, std::initializer_list<db::Value> values) {
    if (auto done = statement.reset(); !done) {
        return done;
    }
    if (auto done = statement.bind_all(std::span<const db::Value>(values.begin(), values.size())); !done) {
        return done;
    }
    auto step = statement.step();
    return step.ok() ? Result<void>() : Result<void>(step.error());
}

/// Gives a whole number of the database.
template <class Number>
s64 whole(Number value) noexcept {
    return static_cast<s64>(value);
}

}  // namespace

/// Opens the files that the set has.
Result<std::unique_ptr<TbcWriter>> TbcWriter::create(const std::filesystem::path& base, const TbcWriterOptions& options,
                                                     OutputFiles& outputs) {
    std::unique_ptr<TbcWriter> writer(new TbcWriter(options));
    const auto open = [&](const char* extension, std::ofstream& file) -> Result<void> {
        std::filesystem::path path = base;
        path += extension;
        auto part = outputs.add(path, options.overwrite);
        if (!part) {
            return part.error();
        }
        file.open(part.value(), std::ios::binary | std::ios::trunc);
        return file ? Result<void>() : Result<void>(fail(ErrorCode::io, "Cannot make the file " + path.string()));
    };
    if (auto done = open(".tbc", writer->video_); !done) {
        return done.error();
    }
    if (!options.tape_format.empty()) {
        if (auto done = open("_chroma.tbc", writer->colour_); !done) {
            return done.error();
        }
    }
    if (options.sound) {
        if (auto done = open(".pcm", writer->sound_); !done) {
            return done.error();
        }
    }
    if (options.digital) {
        if (auto done = open(".efm", writer->digital_); !done) {
            return done.error();
        }
    }
    std::filesystem::path metadata = base;
    metadata += ".tbc.db";
    auto part = outputs.add(metadata, options.overwrite);
    if (!part) {
        return part.error();
    }
    if (auto done = writer->start_metadata(part.value()); !done) {
        return done.error();
    }
    return writer;
}

/// The whole set is one transaction, so a decode of a long disc does not wait for the disk after each field.
Result<void> TbcWriter::start_metadata(const std::filesystem::path& file) {
    db::Config config;
    config.file = file;
    config.wal = false;
    auto opened = db::Connection::open(config);
    if (!opened) {
        return opened.error();
    }
    db_ = std::move(opened).value();
    auto transaction = db::Transaction::begin(*db_);
    if (!transaction) {
        return transaction.error();
    }
    transaction_.emplace(std::move(transaction).value());
    for (const char* table : kTables) {
        if (auto done = db_->execute(table); !done) {
            return done;
        }
    }
    const TbcLayout& layout = TbcLayout::of(options_.system);
    const FieldShape shape = FieldShape::of(options_.system);
    auto added = db_->run(
        "INSERT INTO capture (capture_id, system, decoder, video_sample_rate, active_video_start, active_video_end, "
        "field_width, field_height, number_of_sequential_fields, colour_burst_start, colour_burst_end, is_mapped, "
        "is_subcarrier_locked, is_widescreen, white_16b_ire, black_16b_ire, blanking_16b_ire, chroma_gain, "
        "tape_format) "
        "VALUES (1, ?, ?, ?, ?, ?, ?, ?, 0, ?, ?, 0, ?, 0, ?, ?, ?, 1.0, ?)",
        {std::string(to_string(options_.system)), options_.decoder, layout.subcarrier * 4.0, whole(layout.active_start),
         whole(layout.active_end), whole(layout.width), whole(shape.stored_rows), whole(layout.burst_start),
         whole(layout.burst_end), whole(options_.system == VideoSystem::ntsc ? 1 : 0), whole(layout.white),
         whole(layout.black), whole(layout.blanking), options_.tape_format});
    if (!added) {
        return added.error();
    }
    if (options_.sound) {
        if (auto done = db_->execute("INSERT INTO pcm_audio_parameters VALUES (1, 16, 1, 1, 44100.0)"); !done) {
            return done;
        }
    }
    const auto prepare = [&](const char* sql, std::unique_ptr<db::Statement>& statement) -> Result<void> {
        auto prepared = db_->prepare(sql);
        if (!prepared) {
            return prepared.error();
        }
        statement = std::move(prepared).value();
        return {};
    };
    if (auto done = prepare("INSERT INTO field_record (capture_id, field_id, audio_samples, efm_t_values, file_loc, "
                            "is_first_field, median_burst_ire, pad, sync_conf) VALUES (1, ?, ?, ?, ?, ?, ?, 0, ?)",
                            add_field_);
        !done) {
        return done;
    }
    if (auto done = prepare("INSERT INTO vbi VALUES (1, ?, ?, ?, ?)", add_codes_); !done) {
        return done;
    }
    return prepare("INSERT OR IGNORE INTO drop_outs VALUES (1, ?, ?, ?, ?)", add_dropout_);
}

/// Adds the samples to the files and the facts to the tables.
Result<void> TbcWriter::write(const RenderedField& field, std::span<const s16> sound, std::span<const u8> digital) {
    const auto put_words = [this](std::ofstream& file, const auto& words) {
        bytes_.resize(words.size() * 2);
        for (usize i = 0; i < words.size(); ++i) {
            const auto word = static_cast<u16>(words[i]);
            bytes_[2 * i] = static_cast<u8>(word & 0xFFU);
            bytes_[2 * i + 1] = static_cast<u8>(word >> 8U);
        }
        file.write(reinterpret_cast<const char*>(bytes_.data()), static_cast<std::streamsize>(bytes_.size()));
    };
    put_words(video_, field.samples);
    if (colour_.is_open()) {
        put_words(colour_, field.colour);
    }
    if (options_.sound) {
        put_words(sound_, sound);
    }
    if (options_.digital) {
        digital_.write(reinterpret_cast<const char*>(digital.data()), static_cast<std::streamsize>(digital.size()));
    }
    if (!video_ || !colour_ || !sound_ || !digital_) {
        return fail(ErrorCode::io, "Cannot write the decoded files. Is the disk full?");
    }
    const s64 field_id = fields_++;
    const f64 lines = std::max(1.0, static_cast<f64>(field.lines.size()));
    const f64 burst = std::round(field.burst * 100000.0) / 1000.0;
    if (auto done = run(*add_field_,
                        {field_id, whole(options_.sound ? sound.size() / 2 : 0),
                         whole(options_.digital ? digital.size() : 0), whole(field.place), whole(field.first ? 1 : 0),
                         burst, whole(field.found ? 100.0 * field.good_lines / lines + 0.5 : 0.0)});
        !done) {
        return done;
    }
    if (field.codes != FieldCodes{}) {
        if (auto done =
                run(*add_codes_, {field_id, whole(field.codes[0]), whole(field.codes[1]), whole(field.codes[2])});
            !done) {
            return done;
        }
    }
    for (const Dropout& drop : field.dropouts) {
        if (auto done = run(*add_dropout_, {field_id, whole(drop.row) + 1, whole(drop.start), whole(drop.end)});
            !done) {
            return done;
        }
    }
    return {};
}

/// Writes the number of fields and closes the database before the files get their names.
Result<void> TbcWriter::finish() {
    add_field_.reset();
    add_codes_.reset();
    add_dropout_.reset();
    if (auto added = db_->run("UPDATE capture SET number_of_sequential_fields = ?", {fields_}); !added) {
        return added.error();
    }
    if (auto done = transaction_->commit(); !done) {
        return done;
    }
    transaction_.reset();
    db_.reset();
    for (std::ofstream* file : {&video_, &colour_, &sound_, &digital_}) {
        if (file->is_open()) {
            file->close();
            if (!*file) {
                return fail(ErrorCode::io, "Cannot write the decoded files. Is the disk full?");
            }
        }
    }
    return {};
}

}  // namespace dc::analog::detail
