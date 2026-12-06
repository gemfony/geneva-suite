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

// Standard header files go here
#include <chrono>
#include <compare>
#include <exception>
#include <format>
#include <istream>
#include <ostream>
#include <string>

// Geneva header files go here
#include "common/GCommonHelperFunctions.hpp"  // durationFromString()
#include "common/GCommonHelperFunctionsT.hpp" // Detail::isTimeLimit()
#include "common/GExceptions.hpp"
#include "weft/GArchive.hpp" // Gem::Weft::makeNvp

namespace Gem::Common {

/******************************************************************************/
/**
 * @brief A time limit written as text, "hh:mm:ss": the form of settings such as an algorithm's
 * maximum duration ("00:00:00", the default of many, means none). It reads one, two or three
 * fields of whole numbers ("90" seconds, "1:30" minutes and seconds, "01:00:00"), the seconds with
 * a fraction to the millisecond if need be ("0.3", "10:00.5", "00:00:00.300"), through
 * durationFromString(), and writes three fields, the hours as many digits as they need and the
 * milliseconds only if there are any. A value that is no time limit
 * (Gem::Common::checkedDuration()) is refused when it is read.
 *
 * In a configuration file it is a JSON string, on the command line the same text; the parser reads
 * and writes it through its stream operators.
 */
struct GHmsDuration {
    std::chrono::milliseconds value{
        0
    }; ///< The time limit (0: none, by the convention of its users)

    /** @brief Compares two durations @return Their order */
    auto operator<=>(const GHmsDuration &) const = default;
};

/******************************************************************************/
/**
 * @brief Writes a GHmsDuration as "hh:mm:ss", or "hh:mm:ss.mmm" if it has milliseconds
 * @param stream The stream to write to
 * @param duration The duration
 * @return The stream
 */
inline std::ostream &operator<<(std::ostream &stream, const GHmsDuration &duration) {
    const auto total = std::chrono::floor<std::chrono::seconds>(duration.value).count();
    const auto millis = (duration.value - std::chrono::seconds(total)).count();
    stream << std::format("{:02}:{:02}:{:02}", total / 3600, (total % 3600) / 60, total % 60);
    if(millis != 0) {
        stream << std::format(".{:03}", millis);
    }
    return stream;
}

/******************************************************************************/
/**
 * @brief Reads a GHmsDuration from one, two or three fields ("ss", "mm:ss", "hh:mm:ss", the
 * seconds with up to three digits of a fraction); a text that is none of them, or no time limit,
 * sets the stream's failbit
 * @param stream The stream to read from
 * @param duration Receives the duration
 * @return The stream
 */
inline std::istream &operator>>(std::istream &stream, GHmsDuration &duration) {
    std::string text;
    if(not(stream >> text)) {
        return stream;
    }
    try {
        // Rounded: 0.3 s is no whole number of milliseconds as a double
        const auto millis =
            std::chrono::round<std::chrono::milliseconds>(Gem::Common::durationFromString(text));
        if(Detail::isTimeLimit<std::chrono::milliseconds>(millis.count())) {
            duration.value = millis;
            return stream;
        }
    }
    catch(const std::exception &) {
        stream.setstate(std::ios::failbit); // not a text of whole numbers between colons
        return stream;
    }
    stream.setstate(std::ios::failbit);
    return stream;
}

/******************************************************************************/
/**
 * @brief Writes a GHmsDuration to an archive, or reads it from one (found by argument-dependent
 * lookup): its time limit, which the archive holds by its count of milliseconds
 * @param ar The archive
 * @param duration The duration
 */
template <typename archive_type>
void gem_archive_serialize(archive_type &ar, GHmsDuration &duration) {
    ar &Gem::Weft::makeNvp("value", duration.value);
}

/******************************************************************************/

} /* namespace Gem::Common */
