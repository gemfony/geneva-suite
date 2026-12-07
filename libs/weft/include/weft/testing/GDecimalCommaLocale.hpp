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

// Standard headers go here
#include <array>
#include <clocale>
#include <locale>
#include <string>
#include <tuple>

/******************************************************************************/
/**
 * @file GDecimalCommaLocale.hpp
 * @brief Makes a decimal comma the number punctuation of a test program for a scope, so that a test
 * can check that text written or read by the code under test does not follow the program's locale.
 */
/******************************************************************************/

namespace Gem::Weft::Testing {

/**
 * @brief Sets both global locales of the program to a decimal comma for its lifetime and restores
 * them afterwards.
 *
 * - The C++ global locale (std::locale::global(), which streams and std::use_facet read) gets the
 *   classic locale with a decimal comma. It is built in the program, so it is in force on every
 *   host.
 * - The C locale (LC_NUMERIC, which printf, strtod and std::localeconv read) can only be one the
 *   host has installed: the first installed locale of a short list whose decimal point is a comma.
 *   cLocaleHasDecimalComma() says whether one was found; a test that needs this half skips without
 *   it and is registered so that the skip shows as a test that did not run.
 *
 * Both global locales are process-wide and the functions that set them are not thread-safe: a test
 * that uses this class starts no thread while it lives.
 */
class GDecimalCommaLocale {
public:
    /** @brief Sets the decimal comma in the C++ global locale, and in LC_NUMERIC where installed */
    GDecimalCommaLocale()
      // std::locale takes the facet and deletes it with its last copy
      : previous_(std::locale::global(std::locale(std::locale::classic(), new DecimalComma)))
      // NOLINTNEXTLINE(concurrency-mt-unsafe): the global locale is the subject; no other thread runs
      , previous_c_(std::setlocale(LC_NUMERIC, nullptr)) {
        // A locale has a name only if it is one of the host's; the one set above has none, so
        // std::locale::global() left the C locale alone
        for(const char *name : C_CANDIDATES) {
            // NOLINTNEXTLINE(concurrency-mt-unsafe): the global locale is the subject; no other thread runs
            if(std::setlocale(LC_NUMERIC, name) != nullptr &&
               // NOLINTNEXTLINE(concurrency-mt-unsafe): the global locale is the subject; no other thread runs
               std::string(std::localeconv()->decimal_point) == ",") {
                c_comma_ = true;
                break;
            }
        }
        if(not c_comma_) {
            // NOLINTNEXTLINE(concurrency-mt-unsafe): the global locale is the subject; no other thread runs
            std::ignore = std::setlocale(LC_NUMERIC, previous_c_.c_str());
        }
    }

    /** @brief Restores both global locales */
    ~GDecimalCommaLocale() {
        // A named previous locale resets every C category; LC_NUMERIC is restored after it
        std::locale::global(previous_);
        // A destructor cannot report a failed restore; restoring the setting read before is all
        // it can do.
        // NOLINTNEXTLINE(concurrency-mt-unsafe): the global locale is the subject; no other thread runs
        std::ignore = std::setlocale(LC_NUMERIC, previous_c_.c_str());
    }

    GDecimalCommaLocale(const GDecimalCommaLocale &) = delete;
    GDecimalCommaLocale &operator=(const GDecimalCommaLocale &) = delete;
    GDecimalCommaLocale(GDecimalCommaLocale &&) = delete;
    GDecimalCommaLocale &operator=(GDecimalCommaLocale &&) = delete;

    /** @return Whether the C locale (LC_NUMERIC) has a decimal comma as well */
    [[nodiscard]] bool cLocaleHasDecimalComma() const noexcept {
        return c_comma_;
    }

private:
    /**
     * @brief The number punctuation of the classic locale with a decimal comma and a point between
     * groups of three digits (as de_DE)
     */
    struct DecimalComma : std::numpunct<char> {
    protected:
        [[nodiscard]] char do_decimal_point() const override {
            return ',';
        }
        [[nodiscard]] char do_thousands_sep() const override {
            return '.';
        }
        [[nodiscard]] std::string do_grouping() const override {
            return "\3";
        }
    };

    /** @brief Installed locales with a decimal comma under the names a C library accepts */
    static constexpr std::array<const char *, 6>
        C_CANDIDATES{"de_DE.UTF-8", "de_DE.utf8", "de_DE", "fr_FR.UTF-8", "fr_FR.utf8", "fr_FR"};

    std::locale previous_;   ///< The C++ global locale before
    std::string previous_c_; ///< The C locale's LC_NUMERIC before
    bool c_comma_ = false;   ///< Whether LC_NUMERIC has a decimal comma
};

} // namespace Gem::Weft::Testing
