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

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

#include "weft/GBinaryArchive.hpp"
#include "weft/GByteOrder.hpp"
#include "weft/GWeftError.hpp"

using Gem::Weft::appendLittleEndian;
using Gem::Weft::readLittleEndian;

namespace {

/** Appends @p value, checks the bytes against @p expected and reads the value back from them. */
template <typename value_type>
void checkBytes(value_type value, std::string_view expected) {
    std::string buffer{"x"}; // appended to: what is there stays
    appendLittleEndian(buffer, value);
    REQUIRE(buffer.size() == 1 + sizeof(value_type));
    CHECK(buffer.front() == 'x');
    CHECK(std::string_view{buffer}.substr(1) == expected);
    CHECK(readLittleEndian<value_type>(std::string_view{buffer}.substr(1)) == value);
}

} // namespace

/******************************************************************************/
// A table of values against their bytes: little-endian on every host, at the natural width.
TEST_CASE("GByteOrder: a table of values against their bytes", "[weft][byteorder]") {
    using namespace std::string_view_literals;
    checkBytes<std::uint8_t>(0xAB, "\xAB"sv);
    checkBytes<std::uint16_t>(0x0102, "\x02\x01"sv);
    checkBytes<std::uint32_t>(0x01020304, "\x04\x03\x02\x01"sv);
    checkBytes<std::uint64_t>(0x0102030405060708, "\x08\x07\x06\x05\x04\x03\x02\x01"sv);
    checkBytes<std::int16_t>(-1, "\xFF\xFF"sv);
    checkBytes<std::int32_t>(-2, "\xFE\xFF\xFF\xFF"sv);
    checkBytes<std::int64_t>(
        std::numeric_limits<std::int64_t>::min(),
        "\x00\x00\x00\x00\x00\x00\x00\x80"sv
    );
    checkBytes(1.0F, "\x00\x00\x80\x3F"sv);                 // binary32 0x3F800000
    checkBytes(1.0, "\x00\x00\x00\x00\x00\x00\xF0\x3F"sv);  // binary64 0x3FF0000000000000
    checkBytes(-2.5, "\x00\x00\x00\x00\x00\x00\x04\xC0"sv); // binary64 0xC004000000000000
}

/******************************************************************************/
// readLittleEndian() reads the first bytes and refuses too few.
TEST_CASE("GByteOrder: a read takes the first bytes and refuses too few", "[weft][byteorder]") {
    using namespace std::string_view_literals;
    CHECK(readLittleEndian<std::uint16_t>("\x34\x12\x99"sv) == 0x1234);
    CHECK_THROWS_AS(readLittleEndian<std::uint32_t>("\x01\x02\x03"sv), Gem::Weft::weft_exception);
    CHECK_THROWS_AS(readLittleEndian<double>(std::string_view{}), Gem::Weft::weft_exception);
}

/******************************************************************************/
// The binary archive writes its numbers with these functions: the same bytes.
TEST_CASE("GByteOrder: the binary archive writes the same bytes", "[weft][byteorder]") {
    Gem::Weft::GBinaryOArchive oa;
    oa.put_scalar(std::uint32_t{0x01020304});
    oa.put_fp(-2.5);
    std::string expected;
    appendLittleEndian(expected, std::uint32_t{0x01020304});
    appendLittleEndian(expected, -2.5);
    CHECK(oa.str() == expected);
}
