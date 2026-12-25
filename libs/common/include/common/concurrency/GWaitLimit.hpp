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
#include <chrono>

namespace Gem::Common::Concurrency {

/******************************************************************************/
/**
 * @brief A caller's time limit as a timed wait of the standard library can take it. The library adds
 * it to the time now, which overflows for a very long limit (std::chrono::hours::max(), say): the
 * wait would end at once. A limit beyond half the range of std::chrono::steady_clock (146 years) is
 * cut to that, so it is a wait without end. Every timed wait of the concurrency building blocks
 * passes its limit through this function.
 *
 * @tparam rep_type The representation of the limit
 * @tparam period_type The unit of the limit
 * @param limit The limit as the caller gives it
 * @return The limit in the unit of the clock, from 0 (also for a negative limit) to half its range
 */
template <typename rep_type, typename period_type>
[[nodiscard]] constexpr std::chrono::steady_clock::duration
waitLimit(const std::chrono::duration<rep_type, period_type> &limit) {
    using clock_duration = std::chrono::steady_clock::duration;
    using seconds = std::chrono::duration<double>; // holds every limit, if not exactly
    constexpr clock_duration LONGEST = clock_duration::max() / 2;
    if(seconds(limit) >= seconds(LONGEST)) {
        return LONGEST;
    }
    if(not(seconds(limit) > seconds::zero())) {
        return clock_duration::zero();
    }
    return std::chrono::ceil<clock_duration>(limit);
}

/******************************************************************************/

} /* namespace Gem::Common::Concurrency */
