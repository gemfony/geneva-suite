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
 * @file GArchiveNumbers.hpp
 *
 * @brief Reads single members out of the JSON form of an archive, for the tests that look at the run
 * state an algorithm writes into a checkpoint and has no accessor for.
 */

#pragma once

#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <boost/json.hpp>

#include "common/GCommonHelperFunctionsT.hpp"

namespace Gem::Geneva::Tests {

/******************************************************************************/
/** @brief The first member named key in a JSON document (depth first), or nullptr */
inline boost::json::value const *findMember(boost::json::value const &doc, std::string const &key) {
    if(doc.is_object()) {
        for(auto const &[name, value] : doc.as_object()) {
            if(name == key) {
                return &value;
            }
            if(auto const *found = findMember(value, key)) {
                return found;
            }
        }
    }
    else if(doc.is_array()) {
        for(auto const &value : doc.as_array()) {
            if(auto const *found = findMember(value, key)) {
                return found;
            }
        }
    }
    return nullptr;
}

/**
 * @brief Appends every number of a JSON value (the codec writes a double as a string; a null, as which
 * it may write NaN, is NaN)
 */
inline void collectNumbers(boost::json::value const &v, std::vector<double> &numbers) {
    if(v.is_array()) {
        for(auto const &e : v.as_array()) {
            collectNumbers(e, numbers);
        }
    }
    else if(v.is_object()) {
        for(auto const &member : v.as_object()) {
            collectNumbers(member.value(), numbers);
        }
    }
    else if(v.is_string()) {
        numbers.push_back(Gem::Common::parseWhole<double>(std::string_view(v.as_string())).value());
    }
    else if(v.is_null()) {
        numbers.push_back(std::numeric_limits<double>::quiet_NaN());
    }
    else if(v.is_number()) {
        numbers.push_back(v.to_number<double>());
    }
}

/******************************************************************************/

} /* namespace Gem::Geneva::Tests */
