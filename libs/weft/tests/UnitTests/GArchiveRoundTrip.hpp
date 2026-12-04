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

/**
 * @file GArchiveRoundTrip.hpp
 *
 * @brief The round trip of a value through a pair of Weft archives that the archive tests share.
 */

#pragma once

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace Gem::Weft::Tests {

/******************************************************************************/
/**
 * @brief Saves @p value with @p oarchive_type, loads the result into a fresh T with
 * @p iarchive_type and returns it, for an equality check by the caller
 *
 * The saved text or bytes are kept in a string of their own while the input archive reads them. An
 * input archive that can tell whether it read all of its input (exhausted()) must have: a
 * well-formed full read consumes every byte.
 *
 * @param value The value to send through the archives
 * @return The value as loaded
 */
template <typename oarchive_type, typename iarchive_type, typename value_type>
value_type roundTrip(const value_type &value) {
    oarchive_type oa;
    oa & value;
    const std::string saved = oa.str();

    iarchive_type ia(saved);
    value_type loaded{};
    ia & loaded;
    if constexpr(requires { ia.exhausted(); }) {
        CHECK(ia.exhausted());
    }
    return loaded;
}

/******************************************************************************/

} /* namespace Gem::Weft::Tests */
