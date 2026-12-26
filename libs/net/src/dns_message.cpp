// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "dns_message.hpp"

#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/text.hpp>

#include <algorithm>
#include <optional>
#include <utility>

namespace dc::net::detail {

namespace {

constexpr usize header_size = 12;
constexpr usize max_label = 63;
constexpr usize max_name = 255;
constexpr u16 class_internet = 1;
constexpr u16 flush_bit = 0x8000;
/// The flags of a reply: QR and AA.
constexpr u16 reply_flags = 0x8400;

/// Writes numbers and names at the end of a list of bytes.
class Writer {
public:
    /// Adds a byte.
    void put8(usize value) { bytes.push_back(static_cast<u8>(value)); }
    /// Adds two bytes, the high one first.
    void put16(usize value) {
        put8(value >> 8U);
        put8(value & 0xFFU);
    }
    /// Adds four bytes, the high one first.
    void put32(u32 value) {
        put16(value >> 16U);
        put16(value & 0xFFFFU);
    }
    /// Adds a text with its length before it.
    void put_text(std::string_view text, usize longest) {
        correct = correct && text.size() <= longest;
        put8(std::min(text.size(), longest));
        bytes.insert(bytes.end(), text.begin(), text.begin() + static_cast<ssize>(std::min(text.size(), longest)));
    }
    /// Adds a name with no compression, because the messages are small.
    void put_name(const DnsName& name) {
        const usize start = bytes.size();
        for (const std::string& label : name) {
            correct = correct && !label.empty();  // An empty part is the end of a name.
            put_text(label, max_label);
        }
        put8(0);
        correct = correct && bytes.size() - start <= max_name;
    }

    std::vector<u8> bytes;  ///< The message.
    bool correct{true};     ///< All the names and texts had a permitted length.
};

/// Writes one record.
void put_record(Writer& w, const DnsRecord& record) {
    w.put_name(record.name);
    w.put16(static_cast<u16>(record.type));
    w.put16(class_internet | (record.flush ? flush_bit : 0U));
    w.put32(record.ttl);
    const usize length_at = w.bytes.size();
    w.put16(0);
    switch (record.type) {
        case DnsType::a: w.put32(record.address); break;
        case DnsType::ptr: w.put_name(record.target); break;
        case DnsType::srv:
            w.put32(0);  // The priority and the weight.
            w.put16(record.port);
            w.put_name(record.target);
            break;
        case DnsType::txt:
            for (const std::string& text : record.texts) {
                w.put_text(text, 255);
            }
            if (record.texts.empty()) {
                w.put8(0);  // A TXT record has at least one text.
            }
            break;
        case DnsType::any: break;
    }
    const usize length = w.bytes.size() - length_at - 2;
    w.correct = w.correct && length <= 0xFFFFU;
    w.bytes[length_at] = static_cast<u8>(length >> 8U);
    w.bytes[length_at + 1] = static_cast<u8>(length & 0xFFU);
}

/// Reads numbers and names from a message. After a mistake, correct is false and all values are 0 or empty.
class Reader {
public:
    /// Starts at the first byte.
    explicit Reader(std::span<const u8> bytes) : bytes_(bytes) {}

    /// Reads two bytes.
    u16 get16() {
        const usize at = skip(2);
        return correct ? endian::be16(bytes_, at) : u16{0};
    }
    /// Reads four bytes.
    u32 get32() {
        const usize at = skip(4);
        return correct ? endian::be32(bytes_, at) : 0;
    }
    /// Moves over bytes and gives the position of the first one.
    usize skip(usize count) {
        correct = correct && count <= bytes_.size() - at_;
        return correct ? std::exchange(at_, at_ + count) : at_;
    }
    /// Reads a text with its length before it.
    std::string get_text() {
        const usize length_at = skip(1);
        const usize length = correct ? bytes_[length_at] : 0;
        const usize start = skip(length);
        return correct ? text_at(start, length) : std::string();
    }
    /// Reads a name. A name can continue at an earlier place of the message. Each jump must go back, so the function
    /// always ends.
    DnsName get_name() {
        DnsName name;
        usize at = at_;
        usize limit = at_;  // A jump must go to a place before this one.
        std::optional<usize> end;
        for (usize total = 0; correct;) {
            const usize length = at < bytes_.size() ? bytes_[at] : 0xFFU;
            if (length == 0) {
                at_ = end.value_or(at + 1);
                return name;
            }
            if (length >= 0xC0 && at + 1 < bytes_.size()) {
                const usize to = ((length & 0x3FU) << 8U) | bytes_[at + 1];
                end = end.value_or(at + 2);
                correct = to < limit;
                at = limit = to;
                continue;
            }
            total += length + 1;
            correct = length <= max_label && at + 1 + length <= bytes_.size() && total <= max_name;
            if (correct) {
                name.push_back(text_at(at + 1, length));
                at += length + 1;
            }
        }
        return {};
    }
    /// Gives the position.
    [[nodiscard]] usize position() const noexcept { return at_; }

    bool correct{true};  ///< No mistake yet.

private:
    /// Copies bytes that are inside the message.
    [[nodiscard]] std::string text_at(usize start, usize length) const {
        const auto part = bytes_.subspan(start, length);
        return {part.begin(), part.end()};
    }

    std::span<const u8> bytes_;
    usize at_{0};
};

/// Reads one record.
DnsRecord get_record(Reader& r) {
    DnsRecord record;
    record.name = r.get_name();
    const u16 type = r.get16();
    record.type = static_cast<DnsType>(type);
    record.flush = (r.get16() & flush_bit) != 0;
    record.ttl = r.get32();
    const usize length = r.get16();
    const usize end = r.position() + length;
    switch (record.type) {
        case DnsType::a: record.address = r.get32(); break;
        case DnsType::ptr: record.target = r.get_name(); break;
        case DnsType::srv:
            (void)r.get32();
            record.port = r.get16();
            record.target = r.get_name();
            break;
        case DnsType::txt:
            while (r.correct && r.position() < end) {
                record.texts.push_back(r.get_text());
            }
            std::erase(record.texts, "");
            break;
        default: (void)r.skip(length); break;
    }
    r.correct = r.correct && r.position() == end;
    return record;
}

}  // namespace

/// Copies the text between two dots.
DnsName dns_name(std::string_view text) {
    DnsName name;
    for (usize start = 0; start <= text.size();) {
        const usize dot = std::min(text.find('.', start), text.size());
        name.emplace_back(text.substr(start, dot - start));
        start = dot + 1;
    }
    return name;
}

/// Compares the parts in their order.
bool same_name(const DnsName& a, const DnsName& b) noexcept {
    return std::ranges::equal(a, b, [](const std::string& x, const std::string& y) {
        return x.size() == y.size() && text::ascii_lower(x) == text::ascii_lower(y);
    });
}

/// Writes the header, the questions and the records.
Result<std::vector<u8>> write_dns(const DnsMessage& message) {
    Writer w;
    w.put16(message.id);
    w.put16(message.reply ? reply_flags : 0U);
    w.put16(message.questions.size());
    w.put16(message.answers.size());
    w.put16(0);
    w.put16(message.additional.size());
    for (const DnsQuestion& question : message.questions) {
        w.put_name(question.name);
        w.put16(static_cast<u16>(question.type));
        w.put16(class_internet);
    }
    for (const auto* records : {&message.answers, &message.additional}) {
        for (const DnsRecord& record : *records) {
            put_record(w, record);
        }
    }
    if (!w.correct) {
        return Error{ErrorCode::invalid_argument, "A name for the local network is empty or too long."};
    }
    return std::move(w.bytes);
}

/// Reads the parts in their order. The counts of the header do not reserve memory, because they can be false.
Result<DnsMessage> read_dns(std::span<const u8> bytes) {
    const Error wrong{ErrorCode::parse, "The message of the local network is not correct."};
    if (bytes.size() < header_size) {
        return wrong;
    }
    Reader r(bytes);
    DnsMessage message;
    message.id = r.get16();
    message.reply = (r.get16() & 0x8000U) != 0;
    const usize questions = r.get16();
    const usize answers = r.get16();
    const usize authorities = r.get16();
    const usize additional = r.get16();
    for (usize i = 0; i < questions && r.correct; ++i) {
        DnsQuestion question{r.get_name(), static_cast<DnsType>(r.get16())};
        (void)r.get16();
        message.questions.push_back(std::move(question));
    }
    for (usize i = 0; i < answers && r.correct; ++i) {
        message.answers.push_back(get_record(r));
    }
    for (usize i = 0; i < authorities && r.correct; ++i) {
        (void)get_record(r);
    }
    for (usize i = 0; i < additional && r.correct; ++i) {
        message.additional.push_back(get_record(r));
    }
    if (!r.correct) {
        return wrong;
    }
    return message;
}

}  // namespace dc::net::detail
