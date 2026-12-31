// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Generators for the tests and benchmarks of dc_analog: file sets with a colour picture, and digital tracks. They
/// follow the standards and use no code of the decoders, except the table of EFM patterns.

#include <deckcast/analog/capture.hpp>
#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/fs/disc_image.hpp>

#include "efm_table.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <numbers>
#include <random>
#include <span>
#include <string>
#include <system_error>
#include <vector>

namespace dc::analog::test {

/// A folder that the destructor removes.
class ScratchFolder {
public:
    /// Makes an empty folder with a name that no other test uses.
    ScratchFolder() {
        std::random_device random;
        path_ = std::filesystem::temp_directory_path() / ("dc_analog_" + std::to_string(random()));
        std::filesystem::create_directories(path_);
    }
    /// Removes the folder.
    ~ScratchFolder() {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }
    ScratchFolder(const ScratchFolder&) = delete;
    ScratchFolder& operator=(const ScratchFolder&) = delete;

    /// Gives the path of a file in the folder.
    std::filesystem::path operator/(const std::string& name) const { return path_ / name; }

private:
    std::filesystem::path path_;
};

/// Writes bytes to a file.
inline void write_bytes(const std::filesystem::path& file, std::span<const u8> bytes) {
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Writes 16-bit samples to a file, low byte first.
inline void write_samples(const std::filesystem::path& file, const std::vector<u16>& samples) {
    std::vector<u8> bytes(samples.size() * 2);
    for (usize i = 0; i < samples.size(); ++i) {
        endian::put_le16(bytes.data() + 2 * i, samples[i]);
    }
    write_bytes(file, bytes);
}

/// A colour in the composite signal: Y from 0 to 1, and U and V with the strength of the composite signal.
struct Yuv {
    f64 y{0.0};
    f64 u{0.0};
    f64 v{0.0};
};

/// Changes RGB values from 0 to 1 to a colour of the composite signal.
inline Yuv from_rgb(f64 r, f64 g, f64 b) {
    const f64 y = 0.299 * r + 0.587 * g + 0.114 * b;
    return {y, 0.492111 * (b - y), 0.877283 * (r - y)};
}

/// Gives the colour of a place of the picture. row is the row of the frame, and x is the sample in the line.
using Picture = std::function<Yuv(u32 row, f64 x)>;

/// The shape of a system for the generator.
struct Shape {
    VideoSystem system{VideoSystem::ntsc};
    u32 width{910};
    u32 field_lines{263};
    u32 burst_start{74};
    u32 burst_end{110};
    u32 active_start{134};
    u32 active_end{894};
    f64 black{18048};  ///< The 16-bit value of black.
    f64 white{51200};  ///< The 16-bit value of white.
};

/// The shapes of the systems.
inline constexpr Shape kNtsc{};
inline constexpr Shape kPal{VideoSystem::pal, 1135, 313, 98, 138, 185, 1107, 16384, 54016};
inline constexpr Shape kPalM{VideoSystem::pal_m, 909, 263, 83, 115, 134, 894, 18048, 51200};

/// Gives the parts of the signal at a place: the luma, and the chroma on the subcarrier with its burst.
/// @param shape    The system.
/// @param field    The field, from the start of the file.
/// @param line     The line in the field, from 0.
/// @param x        The place in samples from the start of the line.
/// @param picture  The picture.
/// @return The luma and the chroma, with black at 0 and white at 1.
inline std::pair<f64, f64> signal_at(const Shape& shape, u32 field, u32 line, f64 x, const Picture& picture) {
    const SystemTraits& traits = traits_of(shape.system);
    // Each field starts with another phase, as on a real disc. The decoder must measure it.
    const f64 cycles = field * 0.31 + line * traits.cycles_per_line + x * traits.cycles_per_line / shape.width;
    const f64 angle = 2.0 * std::numbers::pi * cycles;
    const f64 v_sign = traits.phase_alternates && (line + field) % 2 == 1 ? -1.0 : 1.0;
    Yuv colour;
    if (line >= 10 && x >= shape.burst_start && x < shape.burst_end) {
        colour.u = -traits.burst_level * (traits.phase_alternates ? std::numbers::sqrt2 / 2 : 1.0);
        colour.v = traits.phase_alternates ? -colour.u : 0.0;
    } else if (line >= 20 && x >= shape.active_start && x < shape.active_end) {
        colour = picture(2 * line + field % 2, x);
    }
    return {colour.y, colour.u * std::sin(angle) + v_sign * colour.v * std::cos(angle)};
}

/// Changes a level to a 16-bit sample.
inline u16 to_sample(f64 value) {
    return static_cast<u16>(std::clamp(value, 0.0, 65535.0) + 0.5);
}

/// What a generated .tbc set has.
struct TbcSetOptions {
    Shape shape;
    u32 fields{4};
    bool tape{false};           ///< Write the luma and the chroma to two files.
    bool starts_second{false};  ///< The first field of the file is a second field.
    std::string field_extra;    ///< JSON text to add to each field object, starting with a comma.
    std::vector<u32> t_values;  ///< The T-values of the digital track for each field. Can be empty.
    std::string video_extra;    ///< JSON text to add to the video parameters, starting with a comma.
};

/// Writes a .tbc set with .tbc.json metadata.
/// @return The path of the .tbc file.
inline std::filesystem::path write_tbc_set(const ScratchFolder& folder, const std::string& name,
                                           const TbcSetOptions& options, const Picture& picture) {
    const Shape& shape = options.shape;
    std::vector<u16> luma;
    std::vector<u16> chroma;
    std::string fields;
    for (u32 i = 0; i < options.fields; ++i) {
        const u32 field = i + (options.starts_second ? 1 : 0);
        for (u32 line = 0; line < shape.field_lines; ++line) {
            for (u32 x = 0; x < shape.width; ++x) {
                const auto [y, c] = signal_at(shape, field, line, x, picture);
                const f64 range = shape.white - shape.black;
                luma.push_back(to_sample(shape.black + range * (options.tape ? y : y + c)));
                if (options.tape) {
                    chroma.push_back(to_sample(32768.0 + range * c));
                }
            }
        }
        fields += std::string(i == 0 ? "" : ",") + R"({"seqNo":)" + std::to_string(i + 1) + R"(,"isFirstField":)" +
                  (field % 2 == 0 ? "true" : "false") + options.field_extra +
                  (options.t_values.empty() ? "" : ",\"efmTValues\":" + std::to_string(options.t_values[i])) + "}";
    }
    const auto file = folder / (name + ".tbc");
    write_samples(file, luma);
    if (options.tape) {
        write_samples(folder / (name + "_chroma.tbc"), chroma);
    }
    const auto entry = [](const char* key, f64 value) {
        return std::string(",\"") + key + "\":" + std::to_string(value);
    };
    std::ofstream(folder / (name + ".tbc.json"))
        << R"({"pcmAudioParameters":{"bits":16,"isSigned":true,"isLittleEndian":true,"sampleRate":44100},)"
        << R"("videoParameters":{"system":")" << to_string(shape.system) << '"' << R"(,"numberOfSequentialFields":)"
        << options.fields << R"(,"fieldWidth":)" << shape.width << R"(,"fieldHeight":)" << shape.field_lines
        << R"(,"colourBurstStart":)" << shape.burst_start << R"(,"colourBurstEnd":)" << shape.burst_end
        << R"(,"activeVideoStart":)" << shape.active_start << R"(,"activeVideoEnd":)" << shape.active_end
        << entry("black16bIre", shape.black) << entry("white16bIre", shape.white)
        << entry("sampleRate", shape.system == VideoSystem::pal ? 17734475.0 : 14318181.8) << options.video_extra
        << R"(},"fields":[)" << fields << "]}";
    return file;
}

/// Makes the samples of a biphase code at a place of a line. Each bit is 2 µs.
/// @param code     The 24 bits.
/// @param seconds  The time from the start of the line.
/// @return The level from 0 to 1.
inline f64 biphase_level(u32 code, f64 seconds) {
    const f64 place = (seconds - 11.0e-6) / 2.0e-6;  // In bits.
    if (place < 0 || place >= 24) {
        return 0.0;
    }
    const auto bit = static_cast<u32>(place);
    const bool second_half = place - bit >= 0.5;
    const bool one = (code >> (23 - bit) & 1U) != 0;
    return one == second_half ? 1.0 : 0.0;
}

/// Writes a set in the CVBS file format, with 16-bit samples (CVBS_U16_4FSC).
/// @param pal     A PAL set, whose lines have no whole number of samples. false gives an NTSC set.
/// @param codes   The codes of the lines 16 to 18 of both fields. They are the same in each frame.
/// @return The path of the .cvbs file.
inline std::filesystem::path write_cvbs_set(const ScratchFolder& folder, const std::string& name, bool pal, u32 frames,
                                            const std::array<FieldCodes, 2>& codes, const Picture& picture,
                                            const std::string& encoding = "CVBS_U16_4FSC") {
    const Shape& shape = pal ? kPal : kNtsc;
    const u32 lines = 2 * shape.field_lines - 1;
    const u32 frame_samples = pal ? 709379 : 477750;
    const f64 line_samples = static_cast<f64>(frame_samples) / lines;
    const f64 rate = pal ? 17734475.0 : 14318181.8;
    std::vector<u16> samples;
    for (u32 i = 0; i < frames * frame_samples; ++i) {
        const u32 place = i % frame_samples;
        const auto line = static_cast<u32>(place / line_samples);
        const f64 x = place - line * line_samples;
        const u32 field = line < shape.field_lines ? 0 : 1;
        const u32 field_line = field == 0 ? line : line - shape.field_lines;
        // The lines have the same grid for the subcarrier in all the file, so the generator uses the time in samples.
        const f64 stretched = x * shape.width / line_samples;
        auto [y, c] = signal_at(shape, i / frame_samples * 2 + field, field_line, stretched, picture);
        if (field_line >= 15 && field_line < 18) {
            y += biphase_level(codes[field][field_line - 15], x / rate);
        }
        samples.push_back(to_sample(shape.black + (shape.white - shape.black) * (y + c)));
    }
    const auto file = folder / (name + ".cvbs");
    write_samples(file, samples);
    db::Config config;
    config.file = folder / (name + ".meta");
    config.wal = false;
    auto db = db::Connection::open(config);
    static_cast<void>(db.value()->execute(
        "CREATE TABLE cvbs_file(cvbs_file_id INTEGER PRIMARY KEY, preset TEXT, sample_encoding_preset TEXT, "
        "signal_state_preset TEXT, signal_type TEXT, decoder TEXT, black_level INTEGER, capture_notes TEXT)"));
    static_cast<void>(
        db.value()->run("INSERT INTO cvbs_file VALUES(1,?,?,'STANDARD_STABLE_LOCKED','composite','test',NULL,NULL)",
                        {std::string(pal ? "PAL" : "NTSC"), encoding}));
    return file;
}

/// Makes the T-values of a digital track: the CIRC code, the sub-channel and EFM (IEC 60908).
class EfmWriter {
public:
    /// Adds a section of 1/75 s.
    /// @param data  The 2352 bytes, in the order of a CD image.
    /// @param q     The 12 bytes of the Q sub-channel.
    void add_section(std::span<const u8, 2352> data, std::span<const u8, 12> q) {
        for (usize frame = 0; frame < 98; ++frame) {
            const std::array<u8, 32> symbols = encode_circ(data.subspan(24 * frame).first<24>());
            put_bits(0b100000000001000000000010, 24);
            if (frame < 2) {
                put_symbol(frame == 0 ? 0b00100000000001 : 0b00000000010010);
            } else {
                const usize bit = frame - 2;
                put_symbol(detail::kEfmTable[(q[bit / 8] >> (7 - bit % 8) & 1U) != 0 ? 0x40 : 0x00]);
            }
            for (const u8 symbol : symbols) {
                put_symbol(detail::kEfmTable[symbol]);
            }
            merge();
        }
    }

    /// Adds the same section again and again, so that the delay memory of a decoder gets the last real section.
    void flush() {
        const std::array<u8, 2352> silence{};
        const std::array<u8, 12> no_q{};
        for (int i = 0; i < 3; ++i) {
            add_section(silence, no_q);
        }
    }

    /// Gives the T-values.
    [[nodiscard]] std::vector<u8>& t_values() noexcept { return t_values_; }

    /// Multiplies two numbers of GF(256), one bit at a time.
    static u8 multiply(u32 a, u32 b) {
        u32 out = 0;
        for (u32 i = 0; i < 8; ++i) {
            if ((b >> i & 1U) != 0) {
                out ^= a << i;
            }
        }
        for (u32 i = 15; i >= 8; --i) {
            if ((out >> i & 1U) != 0) {
                out ^= 0x11DU << (i - 8);
            }
        }
        return static_cast<u8>(out);
    }

private:
    /// Calculates the four parity symbols of a word, so that the sums over symbol * 2^(row * location) are 0.
    static void put_parity(std::span<u8> word, usize first) {
        // The elimination of a system of four equations.
        std::array<std::array<u8, 5>, 4> m{};
        for (u32 row = 0; row < 4; ++row) {
            for (usize i = 0; i < word.size(); ++i) {
                u8 power = 1;
                for (usize k = 0; k < row * (word.size() - 1 - i); ++k) {
                    power = multiply(power, 2);
                }
                if (i >= first && i < first + 4) {
                    m[row][i - first] = power;
                } else {
                    m[row][4] ^= multiply(power, word[i]);
                }
            }
        }
        for (usize pivot = 0; pivot < 4; ++pivot) {
            u32 inverse = 1;
            while (multiply(m[pivot][pivot], inverse) != 1) {
                ++inverse;
            }
            for (u8& value : m[pivot]) {
                value = multiply(value, inverse);
            }
            for (usize row = 0; row < 4; ++row) {
                const u8 factor = m[row][pivot];
                for (usize k = 0; row != pivot && k < 5; ++k) {
                    m[row][k] ^= multiply(factor, m[pivot][k]);
                }
            }
        }
        for (usize i = 0; i < 4; ++i) {
            word[first + i] = m[i][4];
        }
    }

    /// Encodes 24 bytes. The three delays of the code are in the members.
    std::array<u8, 32> encode_circ(std::span<const u8, 24> data) {
        // The words 0, 4, 8, 1, 5 and 9 get a delay of two frames and come first.
        constexpr std::array<u8, 12> kOrder = {0, 4, 8, 1, 5, 9, 2, 6, 10, 3, 7, 11};
        inputs_[frame_ % 3] = {};
        std::copy(data.begin(), data.end(), inputs_[frame_ % 3].begin());
        std::array<u8, 28> second{};
        for (usize i = 0; i < 12; ++i) {
            const auto& from = inputs_[(frame_ + (i < 6 ? 1 : 0)) % 3];
            const usize to = i < 6 ? 2 * i : 16 + 2 * (i - 6);
            second[to] = from[2U * kOrder[i] + 1];  // The high byte is the first symbol.
            second[to + 1] = from[2U * kOrder[i]];
        }
        put_parity(second, 12);
        rows_[frame_ % rows_.size()] = second;
        std::array<u8, 32> first{};
        for (usize i = 0; i < 28; ++i) {
            first[i] = 4 * i <= frame_ ? rows_[(frame_ - 4 * i) % rows_.size()][i] : u8{0};
        }
        put_parity(first, 28);
        std::array<u8, 32> out{};
        for (usize i = 0; i < 32; ++i) {
            const u8 value = i % 2 == 0 ? last_[i] : first[i];
            out[i] = static_cast<u8>(value ^ ((i >= 12 && i < 16) || i >= 28 ? 0xFFU : 0U));
        }
        last_ = first;
        ++frame_;
        return out;
    }

    /// Adds a symbol of 14 bits after its merging bits.
    void put_symbol(u32 pattern) {
        merge_before(pattern, 14);
        put_bits(pattern, 14);
    }

    /// Adds the merging bits before a sync pattern.
    void merge() { merge_before(0b100000000001000000000010, 24); }

    /// Selects three merging bits so that two ones have two to ten zeros between them.
    void merge_before(u32 pattern, u32 bits) {
        u32 lead = 0;
        while ((pattern >> (bits - 1 - lead) & 1U) == 0) {
            ++lead;
        }
        for (const u32 choice : {0b000U, 0b001U, 0b010U, 0b100U}) {
            u32 zeros = run_ - 1;  // The zeros since the last one.
            bool good = true;
            for (u32 i = 3; i-- > 0;) {
                if ((choice >> i & 1U) != 0) {
                    good = good && zeros >= 2 && zeros <= 10;
                    zeros = 0;
                } else {
                    ++zeros;
                }
            }
            zeros += lead;
            if (good && zeros >= 2 && zeros <= 10) {
                put_bits(choice, 3);
                return;
            }
        }
        put_bits(0, 3);
    }

    /// Adds channel bits. A one ends a T-value.
    void put_bits(u32 bits, u32 count) {
        for (u32 i = count; i-- > 0;) {
            if ((bits >> i & 1U) != 0) {
                t_values_.push_back(static_cast<u8>(run_));
                run_ = 0;
            }
            ++run_;
        }
    }

    std::vector<u8> t_values_;
    u32 run_{3};  // The channel bits since the last edge, with the bit of the edge.
    usize frame_{0};
    std::array<std::array<u8, 24>, 3> inputs_{};
    std::array<std::array<u8, 28>, 128> rows_{};
    std::array<u8, 32> last_{};
};

/// Makes a Q sub-channel with a position.
/// @param adr       1 for a CD, and 4 for an NTSC LaserDisc.
/// @param absolute  The disc time in 1/75 s.
inline std::array<u8, 12> make_q(u8 control, u8 adr, u8 track, u8 index, u32 relative, u32 absolute) {
    const auto bcd = [](u32 value) { return static_cast<u8>(value / 10 * 16 + value % 10); };
    std::array<u8, 12> q{};
    q[0] = static_cast<u8>(control << 4U | adr);
    q[1] = bcd(track);
    q[2] = bcd(index);
    q[3] = bcd(relative / 4500);
    q[4] = bcd(relative / 75 % 60);
    q[5] = bcd(relative % 75);
    q[7] = bcd(absolute / 4500);
    q[8] = bcd(absolute / 75 % 60);
    q[9] = bcd(absolute % 75);
    const u16 crc = fs::cd_crc16(std::span<const u8>(q).first(10));
    q[10] = static_cast<u8>(crc >> 8U);
    q[11] = static_cast<u8>(crc);
    return q;
}

}  // namespace dc::analog::test
