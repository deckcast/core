# dc_testing

`dc_testing` has helpers for the core tests. Link it only into test executables. Do not link it into a library or a product.

## AllocGuard

`dc::testing::AllocGuard` counts the heap allocations that the current thread makes while the guard exists. Use it to prove that real-time code does not allocate.

```cpp
#include <deckcast/testing/alloc_guard.hpp>

TEST(MyEffect, NoAllocationInProcess) {
    MyEffect effect(48000.0);          // Allocation is permitted here.
    std::vector<float> audio(1024);
    const dc::testing::AllocGuard guard;
    effect.process(audio, 2);           // Allocation is not permitted here.
    EXPECT_EQ(guard.count(), 0U);
}
```

Without a sanitizer, `dc_testing` replaces all forms of the global `operator new` and `operator delete`. The replacements use `malloc` and `free`, and count only on threads that have an active guard. In a sanitizer build (ASan or TSan), the sanitizer runtime owns `operator new`. Then `dc_testing` does not replace it. It counts through the allocator hooks of the sanitizer runtime.

To use the helper in the tests of a library, add `TEST_DEPS deckcast::testing` to its `dc_add_library` call.
