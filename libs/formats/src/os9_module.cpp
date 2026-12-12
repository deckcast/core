// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/os9_module.hpp>

#include <array>

namespace dc::formats {
namespace {

/// The bytes of the empty initialized-data block (8) and the empty reference table (4).
constexpr usize kOs9EmptyTables = 12;

/// The CRC polynomial without the x^24 term.
constexpr u32 crc_poly = 0x800063;

/// Makes the table that adds one byte to the CRC accumulator.
constexpr std::array<u32, 256> make_crc_table() {
    std::array<u32, 256> t{};
    for (u32 i = 0; i < 256; ++i) {
        u32 c = i << 16;
        for (int b = 0; b < 8; ++b) {
            c = (c & 0x800000U) != 0 ? ((c << 1) ^ crc_poly) : (c << 1);
        }
        t[i] = c & 0xFFFFFFU;
    }
    return t;
}

/// The CRC table, made when the program is compiled.
constexpr std::array<u32, 256> crc_table = make_crc_table();

/// Writes a big-endian 16-bit value.
void put16(std::span<u8> out, usize at, u16 v) {
    out[at] = static_cast<u8>(v >> 8);
    out[at + 1] = static_cast<u8>(v);
}

/// Writes a big-endian 32-bit value.
void put32(std::span<u8> out, usize at, u32 v) {
    out[at] = static_cast<u8>(v >> 24);
    out[at + 1] = static_cast<u8>(v >> 16);
    out[at + 2] = static_cast<u8>(v >> 8);
    out[at + 3] = static_cast<u8>(v);
}

/// Reads a big-endian 16-bit value.
u16 get16(std::span<const u8> in, usize at) {
    return static_cast<u16>((in[at] << 8) | in[at + 1]);
}

/// Reads a big-endian 32-bit value.
u32 get32(std::span<const u8> in, usize at) {
    return (static_cast<u32>(in[at]) << 24) | (static_cast<u32>(in[at + 1]) << 16) |
           (static_cast<u32>(in[at + 2]) << 8) | in[at + 3];
}

/// The common header values of a new module.
struct Common {
    Os9ModuleType type{Os9ModuleType::any};  ///< M$Type.
    Os9Language language{Os9Language::any};  ///< M$Lang.
    u8 attributes{0};                        ///< M$Attr.
    u8 revision{1};                          ///< M$Revs.
    u16 edition{1};                          ///< M$Edit.
    u16 access{0x0555};                      ///< M$Accs.
    u32 owner{0};                            ///< M$Owner.
    u16 system_revision{1};                  ///< M$SysRev.
};

/// Puts the common header fields, the body, the name, the padding and the CRC field together,
/// then seals the module. header_size is the offset of the body.
Result<std::vector<u8>> assemble(const std::string& name, u32 header_size, std::span<const u8> body, const Common& c) {
    if (!valid_os9_name(name)) {
        return fail(ErrorCode::invalid_argument, "The OS-9 module name is not valid.");
    }
    const usize name_at = header_size + body.size();
    usize size = name_at + name.size() + 1;
    size += size & 1U;  // The CRC field starts on an even address.
    size += 4;
    if (size > 0x7FFFFFFFU) {
        return fail(ErrorCode::invalid_argument, "The OS-9 module is too large.");
    }
    std::vector<u8> out(size, 0);
    put16(out, 0x00, os9_sync);
    put16(out, 0x02, c.system_revision);
    put32(out, 0x04, static_cast<u32>(size));
    put32(out, 0x08, c.owner);
    put32(out, 0x0C, static_cast<u32>(name_at));
    put16(out, 0x10, c.access);
    out[0x12] = static_cast<u8>(c.type);
    out[0x13] = static_cast<u8>(c.language);
    out[0x14] = c.attributes;
    out[0x15] = c.revision;
    put16(out, 0x16, c.edition);
    for (usize i = 0; i < body.size(); ++i) {
        out[header_size + i] = body[i];
    }
    for (usize i = 0; i < name.size(); ++i) {
        out[name_at + i] = static_cast<u8>(name[i]);
    }
    if (auto sealed = os9_seal_module(out); !sealed) {
        return sealed.error();
    }
    return out;
}

}  // namespace

/// Adds bytes to the CRC accumulator, one table step for each byte.
u32 os9_crc(std::span<const u8> data, u32 accumulator) noexcept {
    u32 c = accumulator & 0xFFFFFFU;
    for (const u8 b : data) {
        c = ((c << 8) ^ crc_table[((c >> 16) ^ b) & 0xFFU]) & 0xFFFFFFU;
    }
    return c;
}

/// Gives the complement of the XOR of the header words at 0x00 to 0x2C.
u16 os9_header_parity(std::span<const u8> header) noexcept {
    u16 x = 0;
    for (usize at = 0; at + 2 < os9_common_header_size; at += 2) {
        x = static_cast<u16>(x ^ get16(header, at));
    }
    return static_cast<u16>(~x);
}

/// Writes the header parity and the complemented CRC into the module.
Result<void> os9_seal_module(std::span<u8> module) {
    if (module.size() < os9_common_header_size + 4) {
        return fail(ErrorCode::invalid_argument, "The OS-9 module is too short.");
    }
    if (get32(module, 0x04) != module.size()) {
        return fail(ErrorCode::invalid_argument, "The OS-9 module size field is not the module size.");
    }
    put16(module, 0x2E, os9_header_parity(module));
    const usize crc_at = module.size() - 3;
    const u32 crc = ~os9_crc(module.first(crc_at)) & 0xFFFFFFU;
    module[crc_at] = static_cast<u8>(crc >> 16);
    module[crc_at + 1] = static_cast<u8>(crc >> 8);
    module[crc_at + 2] = static_cast<u8>(crc);
    return {};
}

/// Checks the spec, assembles the module and writes the program header fields.
Result<std::vector<u8>> make_os9_program(const Os9ProgramSpec& spec) {
    if (spec.code.empty() || (spec.code.size() & 1U) != 0) {
        return fail(ErrorCode::invalid_argument, "The program code must be an even number of bytes.");
    }
    if ((spec.entry & 1U) != 0 || spec.entry >= spec.code.size()) {
        return fail(ErrorCode::invalid_argument, "The program entry must be an even offset in the code.");
    }
    Common c;
    c.type = Os9ModuleType::program;
    c.language = Os9Language::object;
    c.attributes = spec.reentrant ? u8{0x80} : u8{0};
    c.revision = spec.revision;
    c.edition = spec.edition;
    c.access = spec.access;
    c.owner = spec.owner;
    c.system_revision = spec.system_revision;
    // The program fields are written after assembly, and then the module is sealed again.
    // The body is the code, then an empty initialized-data block (offset 0, count 0) and an empty
    // reference table (MS word 0, count 0). The kernel reads both tables when it starts the
    // program, also when there is nothing to copy (cdi-format.md 15.2).
    std::vector<u8> body = spec.code;
    body.resize(body.size() + kOs9EmptyTables, 0);
    const auto idata = static_cast<u32>(os9_program_header_size + spec.code.size());
    auto made = assemble(spec.name, os9_program_header_size, body, c);
    if (!made) {
        return made;
    }
    std::vector<u8> m = std::move(made).value();
    put32(m, 0x30, os9_program_header_size + spec.entry);  // M$Exec
    put32(m, 0x34, 0);                                     // M$Excpt: no default trap handler.
    put32(m, 0x38, spec.data_size);                        // M$Mem
    put32(m, 0x3C, spec.stack_size);                       // M$Stack
    put32(m, 0x40, idata);                                 // M$IData: the empty data block.
    put32(m, 0x44, idata + 8);                             // M$IRefs: the empty reference table.
    if (auto sealed = os9_seal_module(m); !sealed) {
        return sealed.error();
    }
    return m;
}

/// Assembles a data module around the bytes.
Result<std::vector<u8>> make_os9_data_module(const std::string& name, std::span<const u8> data, u16 access,
                                             u8 revision) {
    Common c;
    c.type = Os9ModuleType::data;
    c.revision = revision;
    c.access = access;
    return assemble(name, os9_common_header_size, data, c);
}

/// Checks a module and reads its header fields.
Result<Os9ModuleInfo> read_os9_module(std::span<const u8> module) {
    if (module.size() < os9_common_header_size + 4) {
        return fail(ErrorCode::parse, "The OS-9 module is too short.");
    }
    if (get16(module, 0x00) != os9_sync) {
        return fail(ErrorCode::parse, "The OS-9 module has no sync bytes.");
    }
    Os9ModuleInfo info;
    info.size = get32(module, 0x04);
    if (info.size < os9_common_header_size + 4 || info.size > module.size()) {
        return fail(ErrorCode::parse, "The OS-9 module size is not valid.");
    }
    const auto m = module.first(info.size);
    if (os9_header_parity(m) != get16(m, 0x2E)) {
        return fail(ErrorCode::parse, "The OS-9 module header parity is bad.");
    }
    if (os9_crc(m) != os9_crc_residue) {
        return fail(ErrorCode::parse, "The OS-9 module CRC is bad.");
    }
    info.owner = get32(m, 0x08);
    info.access = get16(m, 0x10);
    info.type = static_cast<Os9ModuleType>(m[0x12]);
    info.language = static_cast<Os9Language>(m[0x13]);
    info.attributes = m[0x14];
    info.revision = m[0x15];
    info.edition = get16(m, 0x16);
    const u32 name_at = get32(m, 0x0C);
    if (name_at >= info.size) {
        return fail(ErrorCode::parse, "The OS-9 module name offset is not valid.");
    }
    for (usize i = name_at; i < info.size && m[i] != 0; ++i) {
        info.name.push_back(static_cast<char>(m[i]));
    }
    if (info.type == Os9ModuleType::program && info.size >= os9_program_header_size + 4) {
        info.entry = get32(m, 0x30);
        info.data_size = get32(m, 0x38);
        info.stack_size = get32(m, 0x3C);
    }
    return info;
}

/// Checks the length and the characters of a module name.
bool valid_os9_name(const std::string& name) noexcept {
    if (name.empty() || name.size() > 28) {
        return false;
    }
    for (const char c : name) {
        if (c <= ' ' || c > '~' || c == '/') {
            return false;
        }
    }
    return true;
}

}  // namespace dc::formats
