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
#include <cstddef>
#include <ranges>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// Catch2 headers go here
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

// Geneva headers go here
#include "common/GEnumerate.hpp"

/******************************************************************************/
/*
 * The same cases run on enumerate(), which is std::views::enumerate where the standard library has
 * it, and on enumerateFallback(), which enumerate() is where it has none. The fallback is so tested
 * on every host, against the behaviour of the standard view.
 */

namespace {

/** Calls enumerate() */
struct AliasKind {
    template <typename range_type>
    static auto call(range_type &&range) {
        return Gem::Common::enumerate(std::forward<range_type>(range));
    }
};

/** Calls enumerateFallback() */
struct FallbackKind {
    template <typename range_type>
    static auto call(range_type &&range) {
        return Gem::Common::enumerateFallback(std::forward<range_type>(range));
    }
};

} // namespace

/******************************************************************************/

TEMPLATE_TEST_CASE(
    "enumerate() pairs each element with its position",
    "[common][enumerate]",
    AliasKind,
    FallbackKind
) {
    std::vector<std::string> words{"a", "b", "c"};
    std::size_t n = 0;
    for(auto const &[i, word] : TestType::call(words)) {
        static_assert(std::is_same_v<std::remove_cvref_t<decltype(i)>, std::ptrdiff_t>);
        CHECK(std::cmp_equal(i, n));
        CHECK(&word == &words[n]); // the element itself, not a copy
        ++n;
    }
    CHECK(n == words.size());

    // The elements can be changed through the view
    for(auto &&[i, word] : TestType::call(words)) {
        word += std::to_string(i);
    }
    CHECK(words == std::vector<std::string>{"a0", "b1", "c2"});

    // A const range, an empty range and a temporary (which the view owns)
    std::vector<int> const values{7, 8};
    CHECK(std::ranges::distance(TestType::call(values)) == 2);
    CHECK(std::ranges::empty(TestType::call(std::vector<int>{})));
    int sum = 0;
    for(auto const &[i, value] : TestType::call(std::vector<int>{10, 20, 30})) {
        sum += static_cast<int>(i) * value;
    }
    CHECK(sum == 80);
}

TEMPLATE_TEST_CASE(
    "enumerate() takes a view and passes on to a further view",
    "[common][enumerate]",
    AliasKind,
    FallbackKind
) {
    std::vector<int> const x{1, 2, 3, 4};
    std::vector<int> const y{5, 6, 7, 8};
    std::vector<std::tuple<std::ptrdiff_t, int, int>> seen;
    for(auto const &[i, xy] : TestType::call(std::views::zip(x, y)) | std::views::take(3)) {
        seen.emplace_back(i, std::get<0>(xy), std::get<1>(xy));
    }
    CHECK(
        seen == std::vector<std::tuple<std::ptrdiff_t, int, int>>{{0, 1, 5}, {1, 2, 6}, {2, 3, 7}}
    );
}
