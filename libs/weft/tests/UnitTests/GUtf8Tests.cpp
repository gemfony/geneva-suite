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

// Which texts are valid UTF-8, and the walk over a text that tells its characters from the bytes that
// belong to none.

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>
#include <vector>

#include "weft/GUtf8.hpp"

TEST_CASE("isUtf8() takes what a JSON parser takes", "[weft][utf8]") {
    for(const std::string text : {"", "a", "\xc3\xbc", "\xe2\x82\xac", "\xf0\x9f\x98\x80"}) {
        CHECK(Gem::Weft::isUtf8(text));
        if(text.size() > 1) {
            CHECK_FALSE(Gem::Weft::isUtf8(text.substr(0, text.size() - 1))); // cut in a character
        }
    }
    CHECK(Gem::Weft::isUtf8(std::string_view("a\0b", 3)));
    // Latin-1, a surrogate, an overlong form, a code beyond the last
    for(const std::string_view text : {"\xfc", "\xed\xa0\x80", "\xc0\xaf", "\xf4\x90\x80\x80"}) {
        CHECK_FALSE(Gem::Weft::isUtf8(text));
    }
}

TEST_CASE("forEachUtf8() goes on after a byte of no character", "[weft][utf8]") {
    std::vector<std::string> characters;
    std::vector<std::string> bytes;
    Gem::Weft::forEachUtf8("a\xe2\x82\xc3\xbc\xff", [&](std::string_view piece, bool valid) {
        (valid ? characters : bytes).emplace_back(piece);
    });
    CHECK(characters == std::vector<std::string>{"a", "\xc3\xbc"});
    CHECK(bytes == std::vector<std::string>{"\xe2", "\x82", "\xff"});
}
