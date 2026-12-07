// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dsp/denormal.hpp>

#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
#include <xmmintrin.h>
#define DC_DENORMAL_SSE 1
#elif defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
#define DC_DENORMAL_ARM64 1
#endif

namespace dc::dsp {

namespace {

#if defined(DC_DENORMAL_SSE)
constexpr unsigned int flush_bits = 0x8000U | 0x0040U;  // FTZ (bit 15) and DAZ (bit 6) of MXCSR.
#elif defined(DC_DENORMAL_ARM64)
constexpr std::uint64_t flush_bits = std::uint64_t{1} << 24U;  // FZ (bit 24) of FPCR.

/// Reads the FPCR register.
std::uint64_t read_fpcr() noexcept {
    std::uint64_t value = 0;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(value));
    return value;
}

/// Writes the FPCR register.
void write_fpcr(std::uint64_t value) noexcept {
    __asm__ __volatile__("msr fpcr, %0" : : "r"(value));
}
#endif

}  // namespace

/// Tells if this build can flush denormals on this CPU type.
bool DenormalGuard::supported() noexcept {
#if defined(DC_DENORMAL_SSE) || defined(DC_DENORMAL_ARM64)
    return true;
#else
    return false;
#endif
}

/// Saves the mode of the CPU and sets flush to zero.
DenormalGuard::DenormalGuard() noexcept {
#if defined(DC_DENORMAL_SSE)
    saved_ = _mm_getcsr();
    _mm_setcsr(static_cast<unsigned int>(saved_) | flush_bits);
#elif defined(DC_DENORMAL_ARM64)
    saved_ = read_fpcr();
    write_fpcr(saved_ | flush_bits);
#endif
}

/// Sets the saved mode again.
DenormalGuard::~DenormalGuard() {
#if defined(DC_DENORMAL_SSE)
    _mm_setcsr(static_cast<unsigned int>(saved_));
#elif defined(DC_DENORMAL_ARM64)
    write_fpcr(saved_);
#endif
}

}  // namespace dc::dsp
