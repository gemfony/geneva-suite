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
 * @brief The reader of parameter-scan specifications (parseScanSpecs()), as a parameter scan
 * reads its string: every type of entry gives its index, its boundaries with their signs and its
 * number of steps, an entry without a number of steps gets the default, and a boolean entry without
 * boundaries scans false and true. A parser that swapped the boundaries, dropped a sign or gave the
 * number of steps of one entry to another turns a case red.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "geneva/genome/GParameterPropertyParser.hpp"

namespace {

using Gem::Geneva::Genome::parseScanSpecs;
using Gem::Geneva::Genome::ScanSpecs;

} // namespace

/******************************************************************************/
TEST_CASE("A parameter-scan string gives every entry its index boundaries and steps", "[parser]") {
    ScanSpecs const parser = parseScanSpecs(
        "d(0,-10.3,12.8,100), d(1,-10.3,12.8,100), i(0, 0,5, 20), b(0, false, true, 10), "
        "d(2, -5, 7, 20), f(0, -2, 10), b(1)"
    );
    CHECK_FALSE(parser.simple_scan_items.has_value());

    auto const &d = parser.d;
    REQUIRE(d.size() == 3);
    CHECK(d[0].index == 0);
    CHECK(d[0].lower_boundary == -10.3);
    CHECK(d[0].upper_boundary == 12.8);
    CHECK(d[0].n_steps == 100);
    CHECK(d[1].index == 1);
    CHECK(d[1].lower_boundary == -10.3);
    CHECK(d[1].upper_boundary == 12.8);
    CHECK(d[1].n_steps == 100);
    CHECK(d[2].index == 2);
    CHECK(d[2].lower_boundary == -5.);
    CHECK(d[2].upper_boundary == 7.);
    CHECK(d[2].n_steps == 20);

    auto const &f = parser.f;
    REQUIRE(f.size() == 1);
    CHECK(f[0].index == 0);
    CHECK(f[0].lower_boundary == -2.f);
    CHECK(f[0].upper_boundary == 10.f);
    CHECK(f[0].n_steps == Gem::Geneva::Genome::GPP_DEFAULT_N_STEPS);

    auto const &i = parser.i;
    REQUIRE(i.size() == 1);
    CHECK(i[0].index == 0);
    CHECK(i[0].lower_boundary == 0);
    CHECK(i[0].upper_boundary == 5);
    CHECK(i[0].n_steps == 20);

    auto const &b = parser.b;
    REQUIRE(b.size() == 2);
    CHECK(b[0].index == 0);
    CHECK_FALSE(b[0].lower_boundary);
    CHECK(b[0].upper_boundary);
    CHECK(b[0].n_steps == 10);
    CHECK(b[1].index == 1);
    CHECK_FALSE(b[1].lower_boundary);
    CHECK(b[1].upper_boundary);
    CHECK(b[1].n_steps == Gem::Geneva::Genome::GPP_DEFAULT_N_STEPS);
}
