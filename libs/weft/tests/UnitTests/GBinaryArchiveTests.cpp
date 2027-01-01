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

// What only the binary format has: the width of a value on the wire, the portable form of long
// double, and the checks of the lengths and counts read from the stream, which must end in a
// GWeftException and never in a read past the end or a large allocation. The round trips of every
// value shape through both formats are in GArchiveTypeCatalogueTests.

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <numbers>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

#include "weft/GBinaryArchive.hpp"
#include "weft/GWeftError.hpp"
#include "weft/testing/GAllocationHook.hpp"

#include "GArchiveRoundTrip.hpp"

using Gem::Weft::GBinaryIArchive;
using Gem::Weft::GBinaryOArchive;
using Gem::Weft::makeArray;
using Gem::Weft::Testing::allocationControl;
using Gem::Weft::Testing::GAllocationControl;
using Gem::Weft::Testing::setAllocationControl;
using Gem::Weft::Testing::setAllocationCounting;
using Gem::Weft::Tests::roundTrip;

TEST_CASE("GBinaryArchive: natural width is honoured on the wire", "[weft][archive][binary]") {
    GBinaryOArchive oa;
    std::uint8_t byte = 7;
    std::uint64_t word = 7;
    oa & byte;
    oa & word;
    CHECK(oa.str().size() == 1 + 8); // one byte for the u8, eight for the u64
}

TEST_CASE("GBinaryArchive: makeArray writes no length prefix", "[weft][archive][binary]") {
    // The caller supplies the count both ways, so the stream holds the elements only: 3 doubles are
    // exactly 3 * 8 bytes. Guards against a count written in front, which a reader that is handed
    // the count does not expect.
    std::vector<double> src{1.0, 2.0, 3.0};
    GBinaryOArchive oa;
    oa &makeArray(src.data(), src.size());
    CHECK(oa.str().size() == src.size() * sizeof(double));
}

// long double is encoded as a canonical, architecture-portable IEEE-754 binary128 (16 bytes),
// NOT as the platform's raw long double slot (which is 80-bit-in-16-with-padding on x86-64 and
// not cross-arch portable). The encoded width proves the canonical form.
TEST_CASE(
    "GBinaryArchive: long double is a canonical 16-byte binary128",
    "[weft][archive][binary]"
) {
    const long double v = std::numbers::pi_v<long double>;
    GBinaryOArchive oa;
    oa & v;
    CHECK(
        oa.str().size() == 16
    ); // exactly one binary128, regardless of the platform long double format

    long double back{};
    GBinaryIArchive ia(oa.str());
    ia & back;
    CHECK(back == v);

    // The full 64-bit significand of an x86-80-bit value survives the 80->128->80 round trip.
    const long double e =
        std::nextafter(1.0L, 2.0L); // 1 + 1 ULP: exercises the low significand bit
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, long double>(e) == e);
}

TEST_CASE(
    "GBinaryArchive: a tuple or array of another size than the stream holds is refused",
    "[weft][archive][binary]"
) {
    // The element count in the stream is checked against the size of the tuple or std::array.
    // Guards against a stream of three elements loaded into a type of two, which would leave the
    // cursor in the middle of the data and read everything after it from the wrong place.
    {
        GBinaryOArchive oa;
        const std::array<int, 3> three{1, 2, 3};
        oa & three;
        const std::string encoded = oa.str();
        GBinaryIArchive ia(encoded);
        std::array<int, 2> two{};
        CHECK_THROWS_AS(ia & two, Gem::Weft::GWeftException);
    }
    {
        GBinaryOArchive oa;
        const std::tuple<int, int, int> three{1, 2, 3};
        oa & three;
        const std::string encoded = oa.str();
        GBinaryIArchive ia(encoded);
        std::tuple<int, int> two{};
        CHECK_THROWS_AS(ia & two, Gem::Weft::GWeftException);
    }
}

// ---------------------------------------------------------------------------
// Failure mode: reading past the end throws rather than reading garbage.

TEST_CASE("GBinaryArchive: truncated stream throws on underflow", "[weft][archive][binary]") {
    GBinaryOArchive oa;
    std::uint64_t v = 0xDEADBEEFCAFEBABEULL;
    oa & v;
    const std::string truncated = oa.str().substr(0, 3); // fewer than 8 bytes
    GBinaryIArchive ia(truncated);
    std::uint64_t out = 0;
    CHECK_THROWS_AS(ia & out, Gem::Weft::GWeftException);
}

// ---------------------------------------------------------------------------
// Failure mode: a forged length or count from the stream ends in GWeftException -- never in a
// read past the end, a std::length_error or a huge allocation. Guards against a bounds check that
// computes cursor + length (it wraps for a length near 2^64) and against reserving a count read
// from the stream.

namespace {

// A stream that starts with the 64-bit length/count prefix n, followed by four payload bytes.
std::string forgedPrefix(std::uint64_t n) {
    GBinaryOArchive oa;
    oa & n;
    std::uint32_t payload = 0x01010101U;
    oa & payload;
    return oa.str();
}

template <typename T>
void checkForgedPrefixThrows(std::uint64_t n) {
    const std::string bytes = forgedPrefix(n);
    GBinaryIArchive ia(bytes);
    T out{};
    CHECK_THROWS_AS(ia & out, Gem::Weft::GWeftException);
}

/**
 * @brief The allocations of 1 MiB or more made while a forged count @p n is read as a @p T, which
 * must be refused
 * @param n The forged count @return The number of those allocations
 */
template <typename T>
std::size_t largeAllocationsForForgedCount(std::uint64_t n) {
    const std::string bytes = forgedPrefix(n);
    GBinaryIArchive ia(bytes);
    T out{};
    setAllocationControl(GAllocationControl{.counting = true, .min_size = std::size_t{1} << 20});
    CHECK_THROWS_AS(ia & out, Gem::Weft::GWeftException);
    setAllocationCounting(false);
    const std::size_t counted = allocationControl().counted;
    setAllocationControl(GAllocationControl{});
    return counted;
}

} // namespace

TEST_CASE(
    "GBinaryArchive: a forged string length throws and does not wrap the bounds check",
    "[weft][archive][binary]"
) {
    constexpr std::uint64_t MAX = std::numeric_limits<std::uint64_t>::max();
    checkForgedPrefixThrows<std::string>(MAX);
    // After the prefix the cursor stands at 8; this length makes cursor + length exactly 2^64.
    checkForgedPrefixThrows<std::string>(MAX - sizeof(std::uint64_t) + 1);
}

TEST_CASE(
    "GBinaryArchive: a forged sequence count throws and is not allocated",
    "[weft][archive][binary]"
) {
    constexpr std::uint64_t COUNT = std::uint64_t{1} << 62;
    checkForgedPrefixThrows<std::vector<std::int32_t>>(COUNT);
    checkForgedPrefixThrows<std::vector<bool>>(COUNT);
    checkForgedPrefixThrows<std::map<std::int32_t, std::int32_t>>(COUNT);
    checkForgedPrefixThrows<std::string>(COUNT);

    // A count whose memory could be had (2^26 elements: 256 MiB of std::int32_t, 64 MiB of
    // characters, 8 MiB of bits) is not reserved either before the reader has seen that the stream
    // holds that many elements. Guards against a reserve(count) that a count of 2^62 does not show,
    // because there the allocation itself fails.
    constexpr std::uint64_t SATISFIABLE = std::uint64_t{1} << 26;
    CHECK(largeAllocationsForForgedCount<std::vector<std::int32_t>>(SATISFIABLE) == 0);
    CHECK(largeAllocationsForForgedCount<std::vector<bool>>(SATISFIABLE) == 0);
    CHECK(largeAllocationsForForgedCount<std::string>(SATISFIABLE) == 0);
}

/******************************************************************************/
// A std::vector of numbers goes to the codec whole (put_array / get_array). The binary codec writes
// it in one step where the numbers are stored as their own bytes; the stream is the one the element
// by element walk writes, so that both ends read each other's archives.

namespace {
/**
 * @brief The stream of a vector written element by element through the codec's scalar hooks
 * @param values The elements @return The bytes
 */
template <typename T>
std::string elementByElement(const std::vector<T> &values) {
    GBinaryOArchive oa;
    oa.begin_seq(values.size());
    for(const T v : values) {
        if constexpr(std::is_floating_point_v<T>) {
            oa.put_fp(v);
        }
        else {
            oa.put_scalar(v);
        }
    }
    oa.end_seq();
    return oa.str();
}

/**
 * @brief Checks that a vector is written as the element-by-element stream and read back from it
 * @param values The elements
 */
template <typename T>
void checkSameStreamAsElementByElement(const std::vector<T> &values) {
    GBinaryOArchive oa;
    oa & values;
    CHECK(oa.str() == elementByElement(values));
    const std::string bytes = elementByElement(values);
    GBinaryIArchive ia(bytes);
    std::vector<T> back{T{1}};
    ia & back;
    CHECK(back == values);
    CHECK(ia.exhausted());
    CHECK_NOTHROW(ia.requireExhausted());

    const std::string longer = bytes + "x";
    GBinaryIArchive ia_longer(longer);
    ia_longer & back;
    CHECK_THROWS_AS(ia_longer.requireExhausted(), Gem::Weft::GWeftException);
}
} // namespace

TEST_CASE(
    "GBinaryArchive: a vector of numbers is the same stream as its elements one by one",
    "[weft][archive][binary]"
) {
    checkSameStreamAsElementByElement(std::vector<double>{0.5, -1.25, 3e300, -0.0});
    checkSameStreamAsElementByElement(std::vector<float>{0.5F, -1.25F});
    checkSameStreamAsElementByElement(std::vector<std::int32_t>{-7, 0, 1 << 30});
    checkSameStreamAsElementByElement(std::vector<std::uint8_t>{0, 255, 17});
    checkSameStreamAsElementByElement(std::vector<std::int64_t>{-4'611'686'018'427'387'904, 5});
    checkSameStreamAsElementByElement(std::vector<long double>{1.5L, -2.25L});
    checkSameStreamAsElementByElement(std::vector<double>{});
}

TEST_CASE(
    "GBinaryArchive: a forged count of a vector of numbers does not wrap the bounds check",
    "[weft][archive][binary]"
) {
    // Eight bytes per element: this count times eight is 2^64, which wraps to 0
    checkForgedPrefixThrows<std::vector<double>>(std::uint64_t{1} << 61);
    checkForgedPrefixThrows<std::vector<std::uint16_t>>(std::uint64_t{1} << 63);
    CHECK(largeAllocationsForForgedCount<std::vector<double>>(std::uint64_t{1} << 26) == 0);
}
