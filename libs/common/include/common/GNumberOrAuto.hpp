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
#include <istream>
#include <optional>
#include <ostream>
#include <string>

// Geneva header files go here
#include "common/GCommonHelperFunctionsT.hpp" // parseWhole(), to_string()
#include "weft/GArchive.hpp"                  // Gem::Weft::make_nvp

namespace Gem::Common {

/******************************************************************************/
/**
 * @brief A number, or "automatic": a setting whose value the program chooses when the user leaves it
 * to it (the rate of a step width's self-adaption, for example). It is a number where one is
 * given, and automatic where Gem::Common::automatic stands in its place, or where it is left at its
 * default.
 *
 * In a configuration file it is a JSON number or the string "auto" (`--update_configs` writes
 * "auto" for an automatic value); on the command line the same text. In code a number converts to
 * it, so a function that takes one is called with a number or with Gem::Common::automatic.
 */
class GNumberOrAuto {
public:
    /** @brief An automatic value */
    constexpr GNumberOrAuto() = default;
    /** @brief A given number @param number The number */
    constexpr GNumberOrAuto(double number) // NOLINT(google-explicit-constructor): a number is one
      : number_(number) {                  /* nothing */
    }

    /** @brief Whether the value is automatic @return true if no number is given */
    [[nodiscard]] constexpr bool isAutomatic() const {
        return not number_.has_value();
    }
    /**
     * @brief The given number, or @p automatic_value for an automatic one
     * @param automatic_value What an automatic value stands for @return The number
     */
    [[nodiscard]] constexpr double valueOr(double automatic_value) const {
        return number_.value_or(automatic_value);
    }
    /** @brief The given number, if one is given @return It, or nothing */
    [[nodiscard]] constexpr const std::optional<double> &number() const {
        return number_;
    }

    /** @brief Compares two values @return Whether both are automatic or both the same number */
    constexpr bool operator==(const GNumberOrAuto &) const = default;

    /** @brief The word a file and the command line hold for an automatic value */
    static constexpr const char *AUTO_TEXT = "auto";

    /**
     * @brief Writes the value to an archive, or reads it from one (found by argument-dependent
     * lookup) @param ar The archive @param value The value
     */
    template <typename archive_type>
    friend void gem_archive_serialize(archive_type &ar, GNumberOrAuto &value) {
        ar &Gem::Weft::make_nvp("number", value.number_);
    }

private:
    std::optional<double> number_; ///< The given number; empty for an automatic value
};

/** @brief The automatic value, written in place of a number ("auto" in a file) */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
inline constexpr GNumberOrAuto automatic{};

/******************************************************************************/
/**
 * @brief Writes a GNumberOrAuto: the number (to_string()), or "auto"
 * @param stream The stream to write to
 * @param value The value
 * @return The stream
 */
inline std::ostream &operator<<(std::ostream &stream, const GNumberOrAuto &value) {
    if(const auto &number = value.number()) {
        return stream << Gem::Common::to_string(*number);
    }
    return stream << GNumberOrAuto::AUTO_TEXT;
}

/******************************************************************************/
/**
 * @brief Reads a GNumberOrAuto: a number, or "auto"; any other text sets the stream's failbit
 * @param stream The stream to read from
 * @param value Receives the value
 * @return The stream
 */
inline std::istream &operator>>(std::istream &stream, GNumberOrAuto &value) {
    std::string text;
    if(not(stream >> text)) {
        return stream;
    }
    if(text == GNumberOrAuto::AUTO_TEXT) {
        value = automatic;
    }
    else if(const auto number = Gem::Common::parseWhole<double>(text)) {
        value = *number;
    }
    else {
        stream.setstate(std::ios::failbit);
    }
    return stream;
}

/******************************************************************************/

} /* namespace Gem::Common */
