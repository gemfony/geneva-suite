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

// A name table gives every value a name of its own: enumFromName() refuses a table that does not.

#include <array>
#include <string_view>
#include <utility>

#include "common/GCommonEnums.hpp"

enum class Shape {
    ROUND,
    SQUARE
};

template <>
inline constexpr auto Gem::Common::enum_names_v<Shape> =
    std::to_array<std::pair<Shape, std::string_view>>({
        {Shape::ROUND, "ROUND"},
#ifdef GEM_COMPILE_FAIL_CONTROL
        {Shape::SQUARE, "SQUARE"},
#else
        {Shape::SQUARE, "ROUND"},
#endif
    });

int main() {
    return Gem::Common::enumFromName<Shape>("SQUARE").has_value() ? 0 : 1;
}
