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
 * @file
 * @brief The tests of GClassicStream, the string stream that writes numbers for files whatever the
 * program's locale: a decimal point under a decimal-comma global locale, and every digit of a
 * double. A red means numbers in written files follow the locale or lose precision.
 */

#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>

#include "common/GClassicStream.hpp"
#include "weft/testing/GDecimalCommaLocale.hpp"

using Gem::Common::GClassicStream;

/******************************************************************************/
TEST_CASE(
    "GClassicStream: a decimal point under a global decimal-comma locale",
    "[common][classic-stream]"
) {
    const Gem::Weft::Testing::GDecimalCommaLocale comma;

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
