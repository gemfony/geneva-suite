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

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard headers go here
#include <ranges>
#include <utility>
#include <version>

// Boost headers go here

// Geneva headers go here

namespace Gem::Common {

/******************************************************************************/
/**
 * The view enumerate() is where the standard library has no std::views::enumerate (libc++ before
 * LLVM 23): each element of @p range paired with its position, as a tuple of the position (of the
 * range's difference type, from 0) and the element. The unit tests call it directly, so that it is
 * tested on every host.
 *
 * @tparam range_type The type of the range
 * @param range The range
 * @return The view of the positions and elements of @p range
 */
template <std::ranges::viewable_range range_type>
[[nodiscard]] constexpr auto enumerateFallback(range_type &&range) {
    return std::views::zip(
        std::views::iota(std::ranges::range_difference_t<range_type>{0}),
        std::views::all(std::forward<range_type>(range))
    );
}

/**
 * Each element of @p range paired with its position: std::views::enumerate(range) where the standard
 * library has it (feature-test macro `__cpp_lib_ranges_enumerate`), with no wrapper, else
 * enumerateFallback(range). Code of the collection calls this function, never
 * std::views::enumerate, so that it builds with either library.
 *
 * @tparam range_type The type of the range
 * @param range The range
 * @return The view of the positions and elements of @p range
 */
template <std::ranges::viewable_range range_type>
[[nodiscard]] constexpr auto enumerate(range_type &&range) {
#ifdef __cpp_lib_ranges_enumerate
    return std::views::enumerate(std::forward<range_type>(range));
#else
    return enumerateFallback(std::forward<range_type>(range));
#endif
}

/******************************************************************************/

} // namespace Gem::Common
