// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/rf_source.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/media/decoder.hpp>

#include <algorithm>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace dc::analog {

namespace {

/// How a file keeps its samples.
struct SampleForm {
    const char* extension;
    u32 group_bytes;    ///< The bytes of the smallest group of whole samples.
    u32 group_samples;  ///< The samples of the group.
    /// Changes whole groups to samples from -1 to 1.
    void (*unpack)(const u8* bytes, usize groups, f32* out);
};

/// Unpacks 10-bit samples. They are a stream of bits with the highest bit first, so four samples have five bytes.
void unpack_ten_bits(const u8* in, usize groups, f32* out) {
    constexpr f32 kScale = 1.0F / 512.0F;
    for (usize i = 0; i < groups; ++i, in += 5, out += 4) {
        const u32 a = (u32{in[0]} << 2U) | (u32{in[1]} >> 6U);
        const u32 b = ((in[1] & 0x3FU) << 4U) | (u32{in[2]} >> 4U);
        const u32 c = ((in[2] & 0x0FU) << 6U) | (u32{in[3]} >> 2U);
        const u32 d = ((in[3] & 0x03U) << 8U) | u32{in[4]};
        out[0] = static_cast<f32>(static_cast<s32>(a) - 512) * kScale;
        out[1] = static_cast<f32>(static_cast<s32>(b) - 512) * kScale;
        out[2] = static_cast<f32>(static_cast<s32>(c) - 512) * kScale;
        out[3] = static_cast<f32>(static_cast<s32>(d) - 512) * kScale;
    }
}

/// Unpacks little-endian 16-bit samples. flip changes the highest bit, which makes a signed number of an unsigned one.
template <u32 flip>
void unpack_words(const u8* in, usize groups, f32* out) {
    for (usize i = 0; i < groups; ++i) {
        const u32 word = (u32{in[2 * i]} | (u32{in[2 * i + 1]} << 8U)) ^ (flip << 8U);
        out[i] = static_cast<f32>(static_cast<s16>(static_cast<u16>(word))) * (1.0F / 32768.0F);
    }
}

/// Unpacks 8-bit samples. See unpack_words().
template <u32 flip>
void unpack_bytes(const u8* in, usize groups, f32* out) {
    for (usize i = 0; i < groups; ++i) {
        out[i] = static_cast<f32>(static_cast<s8>(static_cast<u8>(in[i] ^ flip))) * (1.0F / 128.0F);
    }
}

/// The forms of the files without a header.
constexpr SampleForm kForms[] = {
    {".lds", 5, 4, unpack_ten_bits},    {".s16", 2, 1, unpack_words<0>},    {".raw", 2, 1, unpack_words<0>},
    {".u16", 2, 1, unpack_words<0x80>}, {".s8", 1, 1, unpack_bytes<0>},     {".r8", 1, 1, unpack_bytes<0x80>},
    {".u8", 1, 1, unpack_bytes<0x80>},  {".r16", 2, 1, unpack_words<0x80>},
};

/// Gives the form of a file without a header, or null.
const SampleForm* form_of(const std::filesystem::path& file) {
    const std::string extension = lower_extension(file);
    const auto* form = std::find_if(std::begin(kForms), std::end(kForms),
                                    [&](const SampleForm& one) { return extension == one.extension; });
    return form != std::end(kForms) ? form : nullptr;
}

/// A file with only samples.
class PlainSource final : public RfSource {
public:
    /// Opens the file. See open_rf_source().
    static Result<std::unique_ptr<RfSource>> open(const std::filesystem::path& path, const SampleForm& form, f64 rate) {
        std::ifstream file(path, std::ios::binary);
        std::error_code error;
        const u64 size = std::filesystem::file_size(path, error);
        if (!file || error) {
            return fail(ErrorCode::not_found, "Cannot open the capture");
        }
        return std::unique_ptr<RfSource>(
            new PlainSource(std::move(file), form, rate, size / form.group_bytes * form.group_samples));
    }

    /// See RfSource::read(). It reads whole groups, and keeps the rest of a group for the next call.
    Result<usize> read(std::span<f32> out) override {
        usize done = take_rest(out);
        while (done < out.size()) {
            const usize groups =
                std::min<usize>((out.size() - done + form_.group_samples - 1) / form_.group_samples, 65536);
            bytes_.resize(groups * form_.group_bytes);
            file_.read(reinterpret_cast<char*>(bytes_.data()), static_cast<std::streamsize>(bytes_.size()));
            const usize got = static_cast<usize>(file_.gcount()) / form_.group_bytes;
            if (file_.bad()) {
                return fail(ErrorCode::io, "Cannot read the capture");
            }
            const usize direct = std::min(got, (out.size() - done) / form_.group_samples);
            form_.unpack(bytes_.data(), direct, out.data() + done);
            done += direct * form_.group_samples;
            if (got > direct) {
                rest_.resize(form_.group_samples);
                form_.unpack(bytes_.data() + direct * form_.group_bytes, 1, rest_.data());
                done += take_rest(out.subspan(done));
            }
            if (got < groups) {
                break;
            }
        }
        return done;
    }

    /// See RfSource::seek().
    Result<void> seek(u64 sample) override {
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(sample / form_.group_samples * form_.group_bytes));
        rest_.clear();
        const auto skip = static_cast<usize>(sample % form_.group_samples);
        if (!file_) {
            return fail(ErrorCode::io, "Cannot move in the capture");
        }
        std::vector<f32> skipped(skip);
        const auto got = read(skipped);
        return got.ok() ? Result<void>() : Result<void>(got.error());
    }

private:
    /// Makes a source.
    PlainSource(std::ifstream file, const SampleForm& form, f64 rate, u64 samples)
        : RfSource(rate, samples), file_(std::move(file)), form_(form) {}

    /// Gives the samples of a group that the last read() did not use.
    usize take_rest(std::span<f32> out) {
        const usize count = std::min(rest_.size(), out.size());
        std::copy_n(rest_.begin(), count, out.begin());
        rest_.erase(rest_.begin(), rest_.begin() + static_cast<std::ptrdiff_t>(count));
        return count;
    }

    std::ifstream file_;
    const SampleForm& form_;
    std::vector<u8> bytes_;
    std::vector<f32> rest_;
};

/// A FLAC file.
class FlacSource final : public RfSource {
public:
    /// Opens the file. See open_rf_source().
    static Result<std::unique_ptr<RfSource>> open(const std::filesystem::path& path, f64 rate) {
        media::DecoderOptions options;
        options.threads = std::max<usize>(1, std::thread::hardware_concurrency());
        auto opened = media::Decoder::open(path, options);
        if (!opened) {
            return opened.error();
        }
        const media::MediaInfo& info = opened.value()->info();
        if (info.channels != 1) {
            return fail(ErrorCode::unsupported, "The capture has more than one channel");
        }
        const f64 stored = info.sample_rate;
        const u64 samples = info.duration_s ? static_cast<u64>(std::max(0.0, *info.duration_s * stored + 0.5)) : 0;
        if (rate == 0.0) {
            rate = stored < 1.0e6 ? stored * 1000.0 : stored;
        }
        return std::unique_ptr<RfSource>(new FlacSource(std::move(opened).value(), rate, samples));
    }

    /// See RfSource::read().
    Result<usize> read(std::span<f32> out) override {
        usize done = 0;
        while (done < out.size()) {
            auto got = decoder_->read(out.subspan(done));
            if (!got) {
                return got.error();
            }
            if (got.value() == 0) {
                break;
            }
            done += got.value();
        }
        return done;
    }

    /// See RfSource::seek().
    Result<void> seek(u64 sample) override { return decoder_->seek(static_cast<s64>(sample)); }

private:
    /// Makes a source.
    FlacSource(std::unique_ptr<media::Decoder> decoder, f64 rate, u64 samples)
        : RfSource(rate, samples), decoder_(std::move(decoder)) {}

    std::unique_ptr<media::Decoder> decoder_;
};

}  // namespace

/// Compares the extension with the table and with .ldf.
bool is_rf_file(const std::filesystem::path& file) {
    const std::string extension = lower_extension(file);
    return extension == ".ldf" || extension == ".lds";
}

/// Selects the reader from the extension.
Result<std::unique_ptr<RfSource>> open_rf_source(const std::filesystem::path& file, f64 sample_rate) {
    if (sample_rate != 0.0 && !(sample_rate >= 20.0e6 && sample_rate <= 200.0e6)) {
        return fail(ErrorCode::invalid_argument, "The sample rate of a capture must be from 20 MHz to 200 MHz");
    }
    if (const SampleForm* form = form_of(file)) {
        return PlainSource::open(file, *form, sample_rate == 0.0 ? kUsualRfRate : sample_rate);
    }
    const std::string extension = lower_extension(file);
    if (extension == ".ldf" || extension == ".flac") {
        return FlacSource::open(file, sample_rate);
    }
    return fail(ErrorCode::unsupported, "The file is not a raw capture of a known form");
}

}  // namespace dc::analog
