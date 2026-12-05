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

// Weft's own error facility and the identity of the library.

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>
#include <string>

#include "weft/GWeft.hpp"
#include "weft/GWeftError.hpp"

using Gem::Weft::weft_error_streamer;
using Gem::Weft::weft_exception;

TEST_CASE("GWeftError: an exception carries the message it is built from", "[weft][error]") {
    const weft_exception from_literal("from a literal");
    CHECK(std::string(from_literal.what()) == "from a literal");
    const weft_exception from_string(std::string("from a string"));
    CHECK(std::string(from_string.what()) == "from a string");
    CHECK_THROWS_AS(throw weft_exception("x"), std::runtime_error);
}

TEST_CASE("GWeftError: the streamer joins what is streamed into it", "[weft][error]") {
    weft_error_streamer s;
    s << "a " << 1 << ' ' << 2.5;
    CHECK(s.str() == "a 1 2.5");
    CHECK(static_cast<std::string>(s) == "a 1 2.5");
    CHECK(std::string(weft_exception(s).what()) == "a 1 2.5");
}

TEST_CASE("GWeft: the library names its version", "[weft][version]") {
    // The version is stamped in at build time and starts with the major number
    const std::string_view v = Gem::Weft::version();
    REQUIRE_FALSE(v.empty());
    CHECK(v != "unknown");
    CHECK(v.front() >= '0');
    CHECK(v.front() <= '9');
}
