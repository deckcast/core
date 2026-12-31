// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/cpu.hpp>

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#define DC_CPU_IS_X86 1
#endif

#if defined(DC_CPU_IS_X86) && defined(_MSC_VER)
#include <immintrin.h>
#include <intrin.h>

#include <array>
#endif

namespace dc {

namespace {

#if defined(DC_CPU_IS_X86) && defined(_MSC_VER)
/// Reads the processor tables with the functions of the Microsoft compiler, which Clang for Windows also has.
/// @return  The level.
CpuLevel detect() noexcept {
    std::array<int, 4> registers{};
    __cpuid(registers.data(), 0);
    if (registers[0] < 7) {
        return CpuLevel::base;
    }
    const auto has = [](int value, int bit) { return ((static_cast<u32>(value) >> bit) & 1U) != 0; };
    __cpuid(registers.data(), 1);
    const bool saves_registers = has(registers[2], 27);
    const bool fma = has(registers[2], 12);
    if (!saves_registers || !fma) {
        return CpuLevel::base;
    }
    const auto saved = static_cast<u64>(_xgetbv(0));  // The registers that the operating system saves.
    __cpuidex(registers.data(), 7, 0);
    if ((saved & 0x06U) != 0x06U || !has(registers[1], 5)) {
        return CpuLevel::base;
    }
    const bool wide = has(registers[1], 16) && has(registers[1], 17) && has(registers[1], 30) && has(registers[1], 31);
    return wide && (saved & 0xE6U) == 0xE6U ? CpuLevel::avx512 : CpuLevel::avx2;
}
#elif defined(DC_CPU_IS_X86)
/// Asks the support library of the compiler.
/// @return  The level.
CpuLevel detect() noexcept {
    __builtin_cpu_init();
    if (!__builtin_cpu_supports("avx2") || !__builtin_cpu_supports("fma")) {
        return CpuLevel::base;
    }
    const bool wide = __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw") &&
                      __builtin_cpu_supports("avx512dq") && __builtin_cpu_supports("avx512vl");
    return wide ? CpuLevel::avx512 : CpuLevel::avx2;
}
#else
/// Other processors have only one level.
/// @return  The level.
CpuLevel detect() noexcept {
    return CpuLevel::base;
}
#endif

}  // namespace

/// Finds the level one time.
CpuLevel cpu_level() noexcept {
    static const CpuLevel level = detect();
    return level;
}

}  // namespace dc
