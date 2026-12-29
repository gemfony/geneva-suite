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

// Standard headers go here
#include <memory>
#include <string>
#include <type_traits>
#include <utility>

// Boost headers go here

// Catch2 headers go here
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

// Geneva headers go here
#include "common/GMoveOnlyFunctionFallbackT.hpp"
#include "common/GMoveOnlyFunctionT.hpp"

/******************************************************************************/
/*
 * The same cases run on GMoveOnlyFunctionT, which is std::move_only_function where the standard
 * library has it, and on GMoveOnlyFunctionFallbackT, which GMoveOnlyFunctionT names where it has
 * none. The fallback is so tested on every host, against the behaviour of the standard type.
 */

namespace {

/** Names GMoveOnlyFunctionT<signature> */
struct AliasKind {
    template <typename signature_type>
    using type = Gem::Common::GMoveOnlyFunctionT<signature_type>;
};

/** Names GMoveOnlyFunctionFallbackT<signature> */
struct FallbackKind {
    template <typename signature_type>
    using type = Gem::Common::GMoveOnlyFunctionFallbackT<signature_type>;
};

/** A callable that can only be called as a non-const lvalue */
struct NonConstCall {
    int operator()(int x) {
        return x + 1;
    }
};

/** A callable that can be called as a const lvalue */
struct ConstCall {
    int operator()(int x) const {
        return x + 2;
    }
};

/** A callable that counts its calls in its own state */
struct Counter {
    int operator()() {
        return ++calls;
    }
    int calls = 0;
};

/** No callable, but made from a function of type @p function_type, which it holds */
template <typename function_type>
struct FunctionOwner {
    // NOLINTNEXTLINE(google-explicit-constructor): the implicit conversion is the case tested
    FunctionOwner(function_type f)
      : held(std::move(f)) {
    }
    function_type held;
};

int twice(int x) {
    return 2 * x;
}

struct Holder {
    int value = 3;
    [[nodiscard]] int get() const {
        return value;
    }
};

} // namespace

/******************************************************************************/

TEMPLATE_TEST_CASE(
    "GMoveOnlyFunctionT: holds and calls a move-only callable",
    "[common][move-only-function]",
    AliasKind,
    FallbackKind
) {
    using function_type = TestType::template type<int(int)>;
    static_assert(not std::is_copy_constructible_v<function_type>);
    static_assert(not std::is_copy_assignable_v<function_type>);
    static_assert(std::is_nothrow_move_constructible_v<function_type>);

    auto owned = std::make_unique<int>(5);
    function_type f = [owned = std::move(owned)](int x) { return *owned + x; };
    REQUIRE(f);
    CHECK(f(2) == 7);
}

TEMPLATE_TEST_CASE(
    "GMoveOnlyFunctionT: passes move-only and reference arguments through",
    "[common][move-only-function]",
    AliasKind,
    FallbackKind
) {
    typename TestType::template type<int(std::unique_ptr<int>)> by_value =
        [](std::unique_ptr<int> p) { return *p; };
    CHECK(by_value(std::make_unique<int>(4)) == 4);

    typename TestType::template type<void(std::string &)> by_reference = [](std::string &s) {
        s += '!';
    };
    std::string text = "hi";
    by_reference(text);
    CHECK(text == "hi!");
}

TEMPLATE_TEST_CASE(
    "GMoveOnlyFunctionT: the state of a non-const callable persists across calls",
    "[common][move-only-function]",
    AliasKind,
    FallbackKind
) {
    typename TestType::template type<int()> f = Counter{};
    CHECK(f() == 1);
    CHECK(f() == 2);
}

TEMPLATE_TEST_CASE(
    "GMoveOnlyFunctionT: a const signature is called on a const object",
    "[common][move-only-function]",
    AliasKind,
    FallbackKind
) {
    using const_type = TestType::template type<int(int) const>;
    using mutable_type = TestType::template type<int(int)>;

    static_assert(std::is_invocable_r_v<int, const const_type &, int>);
    static_assert(not std::is_invocable_v<const mutable_type &, int>);
    static_assert(std::is_constructible_v<const_type, ConstCall>);
    static_assert(not std::is_constructible_v<const_type, NonConstCall>);
    static_assert(std::is_constructible_v<mutable_type, NonConstCall>);
    static_assert(not std::is_constructible_v<mutable_type, int>);

    const const_type f = ConstCall{};
    CHECK(f(1) == 3);
}

TEMPLATE_TEST_CASE(
    "GMoveOnlyFunctionT: a class that holds a function and is no callable is not accepted",
    "[common][move-only-function]",
    AliasKind,
    FallbackKind
) {
    // Whether the class is constructible from itself depends on whether the function accepts it, so
    // the function must refuse it before it asks
    using mutable_type = TestType::template type<int(int)>;
    using const_type = TestType::template type<int(int) const>;
    STATIC_REQUIRE_FALSE(std::is_constructible_v<mutable_type, FunctionOwner<mutable_type>>);
    STATIC_REQUIRE_FALSE(std::is_assignable_v<mutable_type &, FunctionOwner<mutable_type>>);
    STATIC_REQUIRE_FALSE(std::is_constructible_v<const_type, FunctionOwner<const_type>>);

    FunctionOwner<mutable_type> owner{ConstCall{}};
    FunctionOwner<mutable_type> moved = std::move(owner);
    CHECK(moved.held(1) == 3);
}

TEMPLATE_TEST_CASE(
    "GMoveOnlyFunctionT: converts the result and calls functions and members",
    "[common][move-only-function]",
    AliasKind,
    FallbackKind
) {
    typename TestType::template type<long(int)> widened = [](int x) { return x; };
    CHECK(widened(9) == 9L);

    bool called = false;
    typename TestType::template type<void()> discarded = [&called] {
        called = true;
        return 1;
    };
    discarded();
    CHECK(called);

    typename TestType::template type<int(int)> function = &twice;
    CHECK(function(4) == 8);

    typename TestType::template type<int(const Holder &)> member = &Holder::get;
    // GCC 15 (with -fno-assume-sane-operators-new-delete, which the test directories set) warns
    // -Warray-bounds in std::invoke_r here: a call through a member function pointer is compiled
    // with a branch for a virtual member, which reads a vtable pointer from the object. Holder has
    // none, but get() is not virtual, so that branch never runs; the warning is benign.
#if defined(__GNUC__) && not defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds"
#endif
    CHECK(member(Holder{}) == 3);
#if defined(__GNUC__) && not defined(__clang__)
#pragma GCC diagnostic pop
#endif
}

TEMPLATE_TEST_CASE(
    "GMoveOnlyFunctionT: the empty states",
    "[common][move-only-function]",
    AliasKind,
    FallbackKind
) {
    using function_type = TestType::template type<int(int)>;

    const function_type by_default;
    CHECK_FALSE(by_default);
    CHECK(by_default == nullptr);

    const function_type from_nullptr = nullptr;
    CHECK_FALSE(from_nullptr);

    const function_type from_braces = {};
    CHECK_FALSE(from_braces);

    int (*const null_function)(int) = nullptr;
    const function_type from_null_function = null_function;
    CHECK_FALSE(from_null_function);

    int (Holder::*const null_member)() const = nullptr;
    const typename TestType::template type<int(const Holder &)> from_null_member = null_member;
    CHECK_FALSE(from_null_member);

    function_type assigned = ConstCall{};
    CHECK(assigned != nullptr);
    assigned = nullptr;
    CHECK_FALSE(assigned);
}

TEMPLATE_TEST_CASE(
    "GMoveOnlyFunctionT: move and swap hand the callable on",
    "[common][move-only-function]",
    AliasKind,
    FallbackKind
) {
    using function_type = TestType::template type<int(int)>;

    function_type source = ConstCall{};
    function_type moved = std::move(source);
    REQUIRE(moved);
    CHECK(moved(1) == 3);

    function_type target;
    target = std::move(moved);
    REQUIRE(target);
    CHECK(target(1) == 3);

    function_type other = NonConstCall{};
    target.swap(other);
    CHECK(target(1) == 2);
    CHECK(other(1) == 3);

    swap(target, other);
    CHECK(target(1) == 3);
    CHECK(other(1) == 2);

    function_type empty;
    swap(target, empty);
    CHECK_FALSE(target);
    CHECK(empty(1) == 3);
}

TEMPLATE_TEST_CASE(
    "GMoveOnlyFunctionT: assignment and destruction release the callable held",
    "[common][move-only-function]",
    AliasKind,
    FallbackKind
) {
    using function_type = TestType::template type<int()>;

    const auto first = std::make_shared<int>(1);
    const auto second = std::make_shared<int>(2);
    {
        function_type f = [first] { return *first; };
        CHECK(first.use_count() == 2);
        CHECK(f() == 1);

        f = [second] { return *second; };
        CHECK(first.use_count() == 1);
        CHECK(second.use_count() == 2);
        CHECK(f() == 2);
    }
    CHECK(second.use_count() == 1);
}
