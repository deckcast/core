// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// OS-9/68000 memory modules. A CD-i player runs CD-RTOS, which is OS-9/68000. The disc label
/// names the program that the player starts, and that program must be an OS-9 program module.
/// This file makes and checks modules: the header, the header parity and the 24-bit CRC.
///
/// The code is written from the clean-room description `dub/clean-room/cdi-format.md` section 15,
/// which uses the public Microware "OS-9/68000 Operating System Technical Manual" as its source.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <span>
#include <string>
#include <vector>

namespace dc::formats {

/// The sync bytes at the start of each module.
inline constexpr u16 os9_sync = 0x4AFC;
/// The CRC accumulator after a check over a whole correct module, CRC included.
inline constexpr u32 os9_crc_residue = 0x800FE3;
/// The start value of the CRC accumulator.
inline constexpr u32 os9_crc_init = 0xFFFFFF;
/// The size of the header fields that all modules have. The parity word is the last one.
inline constexpr u32 os9_common_header_size = 0x30;
/// The size of a program module header.
inline constexpr u32 os9_program_header_size = 0x48;

/// Module type codes (field M$Type).
enum class Os9ModuleType : u8 {
    any = 0,            ///< Any type (used only in searches).
    program = 1,        ///< A program that runs as a process.
    subroutine = 2,     ///< A subroutine module.
    multi = 3,          ///< A multi-module.
    data = 4,           ///< A data module.
    trap_library = 11,  ///< A user trap library.
    system = 12,        ///< An OS-9 system module.
    file_manager = 13,  ///< A file manager.
    driver = 14,        ///< A physical device driver.
    descriptor = 15,    ///< A device descriptor.
};

/// Module language codes (field M$Lang).
enum class Os9Language : u8 {
    any = 0,     ///< Any language, or none (data modules).
    object = 1,  ///< 68000 machine code.
};

/// The values for a new program module. The code must be position independent, because the
/// system can load the module at any address.
struct Os9ProgramSpec {
    std::string name;        ///< The module name: 1 to 28 printable characters, no '/'.
    std::vector<u8> code;    ///< The machine code. Its length must be even.
    u32 entry{0};            ///< The offset of the first instruction in code. Must be even.
    u32 data_size{0};        ///< The size of the data area (M$Mem), in bytes.
    u32 stack_size{1024};    ///< The minimum stack size (M$Stack), in bytes.
    u16 access{0x0555};      ///< The access permissions (M$Accs).
    u32 owner{0};            ///< The group and user number of the owner (M$Owner).
    u8 revision{1};          ///< The revision level (M$Revs).
    u16 edition{1};          ///< The edition number (M$Edit).
    bool reentrant{true};    ///< Sets bit 7 of M$Attr.
    u16 system_revision{1};  ///< The format revision of the module (M$SysRev).
};

/// The fields of a module that read_os9_module found and checked.
struct Os9ModuleInfo {
    u32 size{0};                             ///< The size of the module, CRC included.
    std::string name;                        ///< The module name.
    Os9ModuleType type{Os9ModuleType::any};  ///< The module type.
    Os9Language language{Os9Language::any};  ///< The module language.
    u8 attributes{0};                        ///< The attribute byte.
    u8 revision{0};                          ///< The revision level.
    u16 edition{0};                          ///< The edition number.
    u16 access{0};                           ///< The access permissions.
    u32 owner{0};                            ///< The owner.
    u32 entry{0};                            ///< M$Exec of a program module, else 0.
    u32 data_size{0};                        ///< M$Mem of a program module, else 0.
    u32 stack_size{0};                       ///< M$Stack of a program module, else 0.
};

/// Adds bytes to a 24-bit OS-9 module CRC accumulator and gives the new value. Start with
/// os9_crc_init. The polynomial is x^24 + x^23 + x^6 + x^5 + x + 1 (0x800063), most significant
/// bit first.
[[nodiscard]] u32 os9_crc(std::span<const u8> data, u32 accumulator = os9_crc_init) noexcept;

/// Gives the header parity word: the one's complement of the XOR of the 23 header words before
/// it. header must hold at least os9_common_header_size bytes.
[[nodiscard]] u16 os9_header_parity(std::span<const u8> header) noexcept;

/// Writes the header parity word and the CRC of a module whose other fields are complete.
/// The size field must be correct. Fails when the module is too short or the size is wrong.
[[nodiscard]] Result<void> os9_seal_module(std::span<u8> module);

/// Makes a program module (type program, language object) from machine code. After the code it
/// puts an empty initialized-data block and an empty reference table, and points M$IData and
/// M$IRefs at them: CD-RTOS does not start a program whose M$IData is 0.
[[nodiscard]] Result<std::vector<u8>> make_os9_program(const Os9ProgramSpec& spec);

/// Makes a data module that holds bytes, for a program to link to by name.
[[nodiscard]] Result<std::vector<u8>> make_os9_data_module(const std::string& name, std::span<const u8> data,
                                                           u16 access = 0x0555, u8 revision = 1);

/// Reads the header of a module and checks the sync bytes, the size, the header parity and
/// the CRC.
[[nodiscard]] Result<Os9ModuleInfo> read_os9_module(std::span<const u8> module);

/// Tells whether a module name is valid: 1 to 28 printable ASCII characters, no '/' and no space.
[[nodiscard]] bool valid_os9_name(const std::string& name) noexcept;

}  // namespace dc::formats
