/********************************************************************************
 *
 * This file is part of the Geneva library collection. The following license
 * applies to this file:
 *
 * ------------------------------------------------------------------------------
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *    http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 * ------------------------------------------------------------------------------
 *
 * Note that other files in the Geneva library collection may use a different
 * license. Please see the licensing information in each file.
 *
 ********************************************************************************
 *
 * See the NOTICE file in the top-level directory of the Geneva library
 * collection for a list of contributors and copyright information.
 *
 ********************************************************************************/

#pragma once

// Standard headers go here
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <new>

/******************************************************************************/
/**
 * @file GAllocationHook.hpp
 * @brief A replacement of the global allocation functions for test programs: a test counts the
 * allocations of its thread, makes one of them fail, or watches every allocation and release.
 *
 * The header defines all replaceable forms of the global `operator new`, `operator new[]`,
 * `operator delete` and `operator delete[]` (plain, aligned, nothrow, sized), each on top of one
 * allocation function and one release function, so that memory from any form may be released by any
 * other form the standard pairs with it -- also memory the standard library takes through a form a
 * test does not think of (std::stable_partition's buffer through the nothrow form). A replacement that
 * leaves a form to the runtime mixes two allocators, which a sanitizer reports as a mismatch.
 *
 * The standard forbids an inline replacement, so the definitions are ordinary ones: a test program
 * includes this header in exactly one translation unit. A second translation unit of the same program
 * that includes it, or a definition of a global allocation function of its own, fails to link
 * ("multiple definition"). No library includes this header. A definition of a global allocation
 * function anywhere else in the tree fails the test GlobalAllocationFunctionsInHookOnly.
 */
/******************************************************************************/

namespace Gem::Weft::Testing {

/**
 * @brief What the allocation functions do on one thread: count the allocations whose size lies in
 * [min_size, max_size] while counting is on, and make the counted allocation number `failing` fail.
 * A throwing form then throws std::bad_alloc, a nothrow form returns nullptr.
 */
struct GAllocationControl {
    bool counting = false;    ///< Whether allocations are counted
    std::size_t min_size = 0; ///< The smallest size counted
    std::size_t max_size = std::numeric_limits<std::size_t>::max(); ///< The largest size counted
    std::size_t counted = 0; ///< The allocations counted so far
    std::size_t failing = 0; ///< The number of the counted allocation that fails; 0: none
};

namespace Detail {
/// @return The control of this thread's allocations, as the allocation functions change it
inline GAllocationControl &threadAllocationControl() noexcept {
    thread_local GAllocationControl control;
    return control;
}

/**
 * @brief Keeps the compiler from moving an access of the control past an allocation
 *
 * A new-expression may assume that the replaceable allocation function it calls touches no memory
 * the program sees: in an optimized build clang keeps a counter read after a new-expression from
 * before it, and leaves out a store to the control that it believes nothing reads, so that a
 * program whose allocations are all inlined counts none. The fence is a full compiler barrier
 * between the accesses of the control and the allocations around them.
 */
inline void allocationFence() noexcept {
    std::atomic_signal_fence(std::memory_order_seq_cst);
}
} // namespace Detail

/**
 * @brief The control of this thread's allocations, read after the allocations before the call
 * @return The control; it is changed with setAllocationControl() or setAllocationCounting()
 */
inline const GAllocationControl &allocationControl() noexcept {
    Detail::allocationFence();
    return Detail::threadAllocationControl();
}

/**
 * @brief Replaces the control of this thread's allocations, between the allocations before the
 * call and those after it
 * @param control The new control
 */
inline void setAllocationControl(const GAllocationControl &control) noexcept {
    Detail::allocationFence();
    Detail::threadAllocationControl() = control;
    Detail::allocationFence();
}

/**
 * @brief Switches the counting of this thread's allocations on or off and keeps the rest of its
 * control
 * @param counting Whether allocations are counted from now on
 */
inline void setAllocationCounting(bool counting) noexcept {
    GAllocationControl control = allocationControl();
    control.counting = counting;
    setAllocationControl(control);
}

/**
 * @brief Sees every allocation and release of the program, on every thread, while it is set with
 * setAllocationObserver(). Its functions run inside the allocation functions: they must not allocate.
 */
class GAllocationObserver {
public:
    /** @brief @p p of @p size bytes was allocated */
    virtual void allocated(void *p, std::size_t size) noexcept = 0;
    /** @brief @p p is about to be released */
    virtual void released(void *p) noexcept = 0;

protected:
    constexpr GAllocationObserver() = default;
    ~GAllocationObserver() = default;
    GAllocationObserver(const GAllocationObserver &) = default;
    GAllocationObserver(GAllocationObserver &&) = default;
    GAllocationObserver &operator=(const GAllocationObserver &) = default;
    GAllocationObserver &operator=(GAllocationObserver &&) = default;
};

namespace Detail {
/// @return The observer of all allocations; nullptr: none
inline std::atomic<GAllocationObserver *> &allocationObserver() noexcept {
    static constinit std::atomic<GAllocationObserver *> observer{nullptr};
    return observer;
}
} // namespace Detail

/**
 * @brief Makes @p observer see every allocation and release from now on; nullptr ends it
 * @param observer The observer, which must outlive its use
 */
inline void setAllocationObserver(GAllocationObserver *observer) noexcept {
    Detail::allocationObserver().store(observer);
}

namespace Detail {
/**
 * @brief The one allocation function under every form
 *
 * @param size The bytes asked for
 * @param alignment The alignment asked for (that of a plain new if not given)
 * @return The memory, or nullptr if it is not available or the control of this thread fails it
 */
inline void *
allocate(std::size_t size, std::size_t alignment = __STDCPP_DEFAULT_NEW_ALIGNMENT__) noexcept {
    auto &control = threadAllocationControl();
    if(control.counting && size >= control.min_size && size <= control.max_size &&
       ++control.counted == control.failing) {
        return nullptr;
    }
    size = size == 0 ? 1 : size;
    // aligned_alloc() wants a size that is a multiple of the alignment; free() releases both
    void *p = alignment <= __STDCPP_DEFAULT_NEW_ALIGNMENT__
                ? std::malloc(size) // NOLINT(cppcoreguidelines-no-malloc)
                : std::aligned_alloc(alignment, (size + alignment - 1) / alignment * alignment);
    if(p != nullptr) {
        if(auto *observer = allocationObserver().load()) {
            observer->allocated(p, size);
        }
    }
    return p;
}

/// The one release function under every form @param p The memory, or nullptr
inline void release(void *p) noexcept {
    if(p == nullptr) {
        return;
    }
    if(auto *observer = allocationObserver().load()) {
        observer->released(p);
    }
    std::free(p); // NOLINT(cppcoreguidelines-no-malloc)
}

/// @return The memory of a throwing form; throws std::bad_alloc instead of returning nullptr
inline void *
allocateOrThrow(std::size_t size, std::size_t alignment = __STDCPP_DEFAULT_NEW_ALIGNMENT__) {
    if(void *p = allocate(size, alignment)) {
        return p;
    }
    throw std::bad_alloc();
}
} // namespace Detail

} // namespace Gem::Weft::Testing

/// @cond
// Kept out of line (gnu::noinline): inlined into a caller, they let gcc pair the malloc() with
// `operator delete` or `operator new` with the free(), and warn of a mismatched pair
// (-Wmismatched-new-delete), although each pair matches. They are defined here on purpose: a
// program includes this header in one translation unit only.
// NOLINTBEGIN(misc-definitions-in-headers)
namespace GemAllocationHook = Gem::Weft::Testing::Detail;

[[gnu::noinline]] void *operator new(std::size_t size) {
    return GemAllocationHook::allocateOrThrow(size);
}
[[gnu::noinline]] void *operator new[](std::size_t size) {
    return GemAllocationHook::allocateOrThrow(size);
}
[[gnu::noinline]] void *operator new(std::size_t size, std::align_val_t al) {
    return GemAllocationHook::allocateOrThrow(size, static_cast<std::size_t>(al));
}
[[gnu::noinline]] void *operator new[](std::size_t size, std::align_val_t al) {
    return GemAllocationHook::allocateOrThrow(size, static_cast<std::size_t>(al));
}
[[gnu::noinline]] void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
    return GemAllocationHook::allocate(size);
}
[[gnu::noinline]] void *operator new[](std::size_t size, const std::nothrow_t &) noexcept {
    return GemAllocationHook::allocate(size);
}
[[gnu::noinline]] void *
operator new(std::size_t size, std::align_val_t al, const std::nothrow_t &) noexcept {
    return GemAllocationHook::allocate(size, static_cast<std::size_t>(al));
}
[[gnu::noinline]] void *
operator new[](std::size_t size, std::align_val_t al, const std::nothrow_t &) noexcept {
    return GemAllocationHook::allocate(size, static_cast<std::size_t>(al));
}

[[gnu::noinline]] void operator delete(void *p) noexcept {
    GemAllocationHook::release(p);
}
[[gnu::noinline]] void operator delete[](void *p) noexcept {
    GemAllocationHook::release(p);
}
[[gnu::noinline]] void operator delete(void *p, std::size_t) noexcept {
    GemAllocationHook::release(p);
}
[[gnu::noinline]] void operator delete[](void *p, std::size_t) noexcept {
    GemAllocationHook::release(p);
}
[[gnu::noinline]] void operator delete(void *p, std::align_val_t) noexcept {
    GemAllocationHook::release(p);
}
[[gnu::noinline]] void operator delete[](void *p, std::align_val_t) noexcept {
    GemAllocationHook::release(p);
}
[[gnu::noinline]] void operator delete(void *p, std::size_t, std::align_val_t) noexcept {
    GemAllocationHook::release(p);
}
[[gnu::noinline]] void operator delete[](void *p, std::size_t, std::align_val_t) noexcept {
    GemAllocationHook::release(p);
}
[[gnu::noinline]] void operator delete(void *p, const std::nothrow_t &) noexcept {
    GemAllocationHook::release(p);
}
[[gnu::noinline]] void operator delete[](void *p, const std::nothrow_t &) noexcept {
    GemAllocationHook::release(p);
}
[[gnu::noinline]] void operator delete(void *p, std::align_val_t, const std::nothrow_t &) noexcept {
    GemAllocationHook::release(p);
}
[[gnu::noinline]] void
operator delete[](void *p, std::align_val_t, const std::nothrow_t &) noexcept {
    GemAllocationHook::release(p);
}
// NOLINTEND(misc-definitions-in-headers)
/// @endcond
