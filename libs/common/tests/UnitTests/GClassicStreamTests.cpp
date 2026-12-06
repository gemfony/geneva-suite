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

#include <catch2/catch_test_macros.hpp>

#include <locale>
#include <sstream>
#include <string>

#include "common/GClassicStream.hpp"

using Gem::Common::GClassicStream;

namespace {

/**
 * @brief The number punctuation of a locale with a decimal comma (as de_DE), whichever locales
 * the host has installed
 */
struct DecimalComma : std::numpunct<char> {
protected:
    [[nodiscard]] char do_decimal_point() const override {
        return ',';
    }
};

/** @brief Makes the decimal-comma locale the global one for its lifetime */
class GGlobalDecimalComma {
public:
    GGlobalDecimalComma()
      // std::locale takes the facet and deletes it with its last copy
      : previous_(std::locale::global(std::locale(std::locale::classic(), new DecimalComma))) {
    }
    ~GGlobalDecimalComma() {
        std::locale::global(previous_);
    }
    GGlobalDecimalComma(const GGlobalDecimalComma &) = delete;
    GGlobalDecimalComma(GGlobalDecimalComma &&) = delete;
    GGlobalDecimalComma &operator=(const GGlobalDecimalComma &) = delete;
    GGlobalDecimalComma &operator=(GGlobalDecimalComma &&) = delete;

private:
    std::locale previous_; ///< The global locale before
};

} // anonymous namespace

/******************************************************************************/
TEST_CASE(
    "GClassicStream: a decimal point under a global decimal-comma locale",
    "[common][classic-stream]"
) {
    const GGlobalDecimalComma comma;

    std::ostringstream plain; // a plain stream follows the global locale: the reason for the class
    plain << 12.5;
    CHECK(plain.str() == "12,5");

    GClassicStream classic;
    classic << 12.5;
    CHECK(classic.str() == "12.5");
}

/******************************************************************************/
TEST_CASE("GClassicStream: a double is written with all its digits", "[common][classic-stream]") {
    const double value = 0.1 + 0.2; // 0.30000000000000004, not 0.3

    std::ostringstream plain;
    plain << value;
    CHECK(plain.str() == "0.3"); // six digits lose it

    GClassicStream classic;
    classic << value;
    CHECK(std::stod(classic.str()) == value); // read back exactly
    CHECK(classic.str() == "0.30000000000000004");
}
