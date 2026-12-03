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

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <new>

#include "weft/testing/GAllocationHook.hpp"

using Gem::Weft::Testing::allocationControl;
using Gem::Weft::Testing::GAllocationControl;
using Gem::Weft::Testing::GAllocationObserver;
using Gem::Weft::Testing::setAllocationObserver;

// The checks run after the allocations under test: Catch2 allocates in its assertions, which would
// be counted, failed or observed as well.

namespace {
/// Remembers the last allocation and release of the thread that created it
class LastAllocation final : public GAllocationObserver {
public:
    void allocated(void *p, std::size_t size) noexcept override {
        if(mine()) {
            last_allocated = p;
            last_size = size;
        }
    }
    void released(void *p) noexcept override {
        if(mine()) {
            last_released = p;
        }
    }
    LastAllocation() noexcept {
        mine() = true;
        setAllocationObserver(this);
    }
    ~LastAllocation() {
        setAllocationObserver(nullptr);
        mine() = false;
    }
    LastAllocation(const LastAllocation &) = delete;
    LastAllocation(LastAllocation &&) = delete;
    LastAllocation &operator=(const LastAllocation &) = delete;
    LastAllocation &operator=(LastAllocation &&) = delete;

    void *last_allocated = nullptr; ///< The last allocation seen
    std::size_t last_size = 0;      ///< Its size
    void *last_released = nullptr;  ///< The last release seen

private:
    /// @return Whether this thread's allocations are recorded
    static bool &mine() noexcept {
        thread_local bool on = false;
        return on;
    }
};

constexpr std::size_t SIZE = 24;
constexpr std::align_val_t WIDE{256};
constexpr std::size_t PLAIN_ALIGNMENT = __STDCPP_DEFAULT_NEW_ALIGNMENT__;
constexpr auto WIDE_ALIGNMENT = static_cast<std::size_t>(WIDE);

/**
 * @brief Checks that the memory of @p allocate is counted, observed and aligned to @p alignment,
 * and that @p release returns it through the observed release function
 */
template <typename allocate_type, typename release_type>
void checkPair(std::size_t alignment, allocate_type allocate, release_type release) {
    void *p = nullptr;
    std::size_t counted = 0;
    void *allocated = nullptr;
    std::size_t size = 0;
    void *released = nullptr;
    {
        // NOLINTNEXTLINE(misc-const-correctness): the hook changes it through the observer
        LastAllocation seen;
        allocationControl() = GAllocationControl{.counting = true};
        p = allocate();
        counted = allocationControl().counted;
        allocationControl() = GAllocationControl{};
        allocated = seen.last_allocated;
        size = seen.last_size;
        release(p);
        released = seen.last_released;
    }
    REQUIRE(p != nullptr);
    CHECK(counted == 1);
    CHECK(allocated == p);
    CHECK(size == SIZE);
    CHECK(reinterpret_cast<std::uintptr_t>(p) % alignment == 0);
    CHECK(released == p);
}

/**
 * @brief Calls @p allocate and releases what it returned with @p release
 * @return Whether @p allocate threw std::bad_alloc
 */
template <typename allocate_type, typename release_type>
bool throwsBadAlloc(allocate_type allocate, release_type release) {
    try {
        release(allocate());
    }
    catch(const std::bad_alloc &) {
        return true;
    }
    return false;
}
} // namespace

TEST_CASE(
    "The allocation hook: every form allocates and releases through the same pair and is counted",
    "[weft][testing]"
) {
    const auto &nt = std::nothrow;
    const std::size_t plain = PLAIN_ALIGNMENT;
    const std::size_t wide = WIDE_ALIGNMENT;
    // new, sized delete and the array forms
    checkPair(plain, [] { return ::operator new(SIZE); }, [](void *p) { ::operator delete(p); });
    checkPair(
        plain,
        [] { return ::operator new(SIZE); },
        [](void *p) { ::operator delete(p, SIZE); }
    );
    checkPair(
        plain,
        [] { return ::operator new[](SIZE); },
        [](void *p) { ::operator delete[](p); }
    );
    checkPair(
        plain,
        [] { return ::operator new[](SIZE); },
        [](void *p) { ::operator delete[](p, SIZE); }
    );
    // the aligned forms
    checkPair(
        wide,
        [] { return ::operator new(SIZE, WIDE); },
        [](void *p) { ::operator delete(p, WIDE); }
    );
    checkPair(
        wide,
        [] { return ::operator new(SIZE, WIDE); },
        [](void *p) { ::operator delete(p, SIZE, WIDE); }
    );
    checkPair(
        wide,
        [] { return ::operator new[](SIZE, WIDE); },
        [](void *p) { ::operator delete[](p, WIDE); }
    );
    checkPair(
        wide,
        [] { return ::operator new[](SIZE, WIDE); },
        [](void *p) { ::operator delete[](p, SIZE, WIDE); }
    );
    // the nothrow forms
    checkPair(
        plain,
        [&nt] { return ::operator new(SIZE, nt); },
        [&nt](void *p) { ::operator delete(p, nt); }
    );
    checkPair(
        plain,
        [&nt] { return ::operator new[](SIZE, nt); },
        [&nt](void *p) { ::operator delete[](p, nt); }
    );
    checkPair(
        wide,
        [&nt] { return ::operator new(SIZE, WIDE, nt); },
        [&nt](void *p) { ::operator delete(p, WIDE, nt); }
    );
    checkPair(
        wide,
        [&nt] { return ::operator new[](SIZE, WIDE, nt); },
        [&nt](void *p) { ::operator delete[](p, WIDE, nt); }
    );
}

TEST_CASE(
    "The allocation hook: counts only the sizes asked for and fails the allocation asked for",
    "[weft][testing]"
) {
    SECTION("A size range") {
        allocationControl() = GAllocationControl{.counting = true, .min_size = 32, .max_size = 64};
        for(const std::size_t size : {16UZ, 32UZ, 48UZ, 64UZ, 65UZ}) {
            ::operator delete(::operator new(size));
        }
        const std::size_t counted = allocationControl().counted;
        allocationControl() = GAllocationControl{};
        CHECK(counted == 3);
    }
    SECTION("A throwing form throws std::bad_alloc, a nothrow form returns nullptr, once") {
        allocationControl() = GAllocationControl{.counting = true, .failing = 2};
        const auto plain = [] { return ::operator new(SIZE); };
        const auto release_plain = [](void *p) { ::operator delete(p); };
        const bool first = throwsBadAlloc(plain, release_plain);
        const bool second = throwsBadAlloc(plain, release_plain);
        const bool third = throwsBadAlloc(plain, release_plain);
        allocationControl() = GAllocationControl{.counting = true, .failing = 1};
        const bool wide = throwsBadAlloc(
            [] { return ::operator new[](SIZE, WIDE); },
            [](void *p) { ::operator delete[](p, WIDE); }
        );
        allocationControl() = GAllocationControl{.counting = true, .failing = 1};
        void *failed = ::operator new(SIZE, std::nothrow);
        void *next = ::operator new[](SIZE, WIDE, std::nothrow);
        allocationControl() = GAllocationControl{};
        ::operator delete[](next, WIDE, std::nothrow);
        CHECK_FALSE(first);
        CHECK(second);
        CHECK_FALSE(third);
        CHECK(wide);
        CHECK(failed == nullptr);
        CHECK(next != nullptr);
    }
}
