// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/testing/alloc_guard.hpp>

#include <cstddef>
#include <cstdlib>
#include <new>

// Sanitizer runtimes replace the global operator new and operator delete themselves, and some
// link them statically, so a second replacement does not link. With a sanitizer, the guard counts
// through the allocator hooks of the sanitizer runtime. Without one, it replaces operator new.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define DC_TESTING_SANITIZER_HOOKS 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define DC_TESTING_SANITIZER_HOOKS 1
#endif
#endif
#ifndef DC_TESTING_SANITIZER_HOOKS
#define DC_TESTING_SANITIZER_HOOKS 0
#endif

#if DC_TESTING_SANITIZER_HOOKS
// The ASan and TSan runtimes of GCC and Clang export this function. GCC does not ship the header
// (sanitizer/allocator_interface.h) that declares it, so it is declared here.
extern "C" int __sanitizer_install_malloc_and_free_hooks(void (*malloc_hook)(const volatile void*, std::size_t),
                                                         void (*free_hook)(const volatile void*));
#endif

namespace {

thread_local std::size_t t_allocations = 0;
thread_local bool t_counting = false;

#if DC_TESTING_SANITIZER_HOOKS

/// Counts one allocation when this thread counts. The sanitizer runtime calls it for each allocation.
void on_malloc(const volatile void* /*ptr*/, std::size_t /*size*/) {
    if (t_counting) {
        ++t_allocations;
    }
}

/// Does nothing. The sanitizer runtime calls it for each release.
void on_free(const volatile void* /*ptr*/) {}

/// Installs the allocator hooks one time.
void install_hooks() noexcept {
    static const bool installed = __sanitizer_install_malloc_and_free_hooks(on_malloc, on_free) != 0;
    static_cast<void>(installed);
}

#else
/// Allocates memory and counts the allocation when this thread counts.
void* counted_alloc(std::size_t size) {
    if (t_counting) {
        ++t_allocations;
    }
    if (size == 0) {
        size = 1;
    }
    if (void* p = std::malloc(size)) {
        return p;
    }
    throw std::bad_alloc();
}

/// Allocates aligned memory and counts the allocation when this thread counts.
void* counted_aligned_alloc(std::size_t size, std::align_val_t align) {
    if (t_counting) {
        ++t_allocations;
    }
    const auto alignment = static_cast<std::size_t>(align);
    if (size == 0) {
        size = alignment;
    }
#if defined(_WIN32)
    void* p = _aligned_malloc(size, alignment);
#else
    void* p = nullptr;
    if (posix_memalign(&p, alignment < sizeof(void*) ? sizeof(void*) : alignment, size) != 0) {
        p = nullptr;
    }
#endif
    if (p == nullptr) {
        throw std::bad_alloc();
    }
    return p;
}

/// Releases memory from counted_aligned_alloc.
void aligned_free(void* p) noexcept {
#if defined(_WIN32)
    _aligned_free(p);
#else
    std::free(p);
#endif
}

/// Installs nothing: the replaced operator new counts the allocations.
void install_hooks() noexcept {}

#endif  // DC_TESTING_SANITIZER_HOOKS

}  // namespace

#if !DC_TESTING_SANITIZER_HOOKS

/// Replaces the global operator new so that allocations can be counted.
void* operator new(std::size_t size) {
    return counted_alloc(size);
}

/// Replaces the global array operator new so that allocations can be counted.
void* operator new[](std::size_t size) {
    return counted_alloc(size);
}

/// Replaces the global aligned operator new so that allocations can be counted.
void* operator new(std::size_t size, std::align_val_t align) {
    return counted_aligned_alloc(size, align);
}

/// Replaces the global aligned array operator new so that allocations can be counted.
void* operator new[](std::size_t size, std::align_val_t align) {
    return counted_aligned_alloc(size, align);
}

/// Releases memory from the replaced operator new.
void operator delete(void* p) noexcept {
    std::free(p);
}

/// Releases memory from the replaced array operator new.
void operator delete[](void* p) noexcept {
    std::free(p);
}

/// Releases memory from the replaced operator new (sized form).
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

/// Releases memory from the replaced array operator new (sized form).
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

/// Releases memory from the replaced aligned operator new.
void operator delete(void* p, std::align_val_t) noexcept {
    aligned_free(p);
}

/// Releases memory from the replaced aligned array operator new.
void operator delete[](void* p, std::align_val_t) noexcept {
    aligned_free(p);
}

/// Releases memory from the replaced aligned operator new (sized form).
void operator delete(void* p, std::size_t, std::align_val_t) noexcept {
    aligned_free(p);
}

/// Releases memory from the replaced aligned array operator new (sized form).
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept {
    aligned_free(p);
}

/// Replaces the global nothrow operator new so that allocations can be counted.
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    try {
        return counted_alloc(size);
    } catch (...) {
        return nullptr;
    }
}

/// Replaces the global nothrow array operator new so that allocations can be counted.
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    try {
        return counted_alloc(size);
    } catch (...) {
        return nullptr;
    }
}

/// Replaces the global nothrow aligned operator new so that allocations can be counted.
void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    try {
        return counted_aligned_alloc(size, align);
    } catch (...) {
        return nullptr;
    }
}

/// Replaces the global nothrow aligned array operator new so that allocations can be counted.
void* operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    try {
        return counted_aligned_alloc(size, align);
    } catch (...) {
        return nullptr;
    }
}

/// Releases memory from the replaced nothrow operator new.
void operator delete(void* p, const std::nothrow_t&) noexcept {
    std::free(p);
}

/// Releases memory from the replaced nothrow array operator new.
void operator delete[](void* p, const std::nothrow_t&) noexcept {
    std::free(p);
}

/// Releases memory from the replaced nothrow aligned operator new.
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept {
    aligned_free(p);
}

/// Releases memory from the replaced nothrow aligned array operator new.
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept {
    aligned_free(p);
}

#endif  // !DC_TESTING_SANITIZER_HOOKS

namespace dc::testing {

/// Starts to count allocations on this thread.
AllocGuard::AllocGuard() noexcept : start_(t_allocations), previous_(t_counting) {
    install_hooks();
    t_counting = true;
}

/// Stops the count.
AllocGuard::~AllocGuard() {
    t_counting = previous_;
}

/// Gives the number of allocations since the guard started.
std::size_t AllocGuard::count() const noexcept {
    return t_allocations - start_;
}

}  // namespace dc::testing
