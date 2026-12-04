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

#include <atomic>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "weft/GBinaryArchive.hpp"
#include "weft/GWeftError.hpp"

#include "GArchiveRoundTrip.hpp"

using Gem::Weft::base_object;
using Gem::Weft::GBinaryIArchive;
using Gem::Weft::GBinaryOArchive;
using Gem::Weft::Tests::roundTrip;

namespace {

// A serializable value class with a *public* serialize.
struct Point {
    std::int32_t x = 0;
    double y = 0.0;
    std::string name;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::make_nvp("x", x);
        ar &Gem::Weft::make_nvp("y", y);
        ar &Gem::Weft::make_nvp("name", name);
    }
    bool operator==(const Point &) const = default;
};

// A serializable value class with a *private* serialize reached via the access
// shim -- the common real-world case (Boost-style friending).
class Secret {
public:
    Secret() = default;
    Secret(int a, std::string b)
      : a_(a)
      , b_(std::move(b)) {
    }
    bool operator==(const Secret &) const = default;

private:
    friend struct Gem::Weft::access;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::make_nvp("a", a_);
        ar &Gem::Weft::make_nvp("b", b_);
    }
    int a_ = 0;
    std::string b_;
};

// Inheritance, to exercise base_object.
struct Base {
    int b = 0;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::make_nvp("b", b);
    }
    bool operator==(const Base &) const = default;
};

struct Derived : Base {
    int d = 0;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &base_object<Base>(*this);
        ar &Gem::Weft::make_nvp("d", d);
    }
    bool operator==(const Derived &) const = default;
};

enum class Color : std::uint8_t {
    RED = 0,
    GREEN = 2,
    BLUE = 250
};

} // namespace

// ---------------------------------------------------------------------------
// Integer widths and signedness.

TEST_CASE("GBinaryArchive: integer widths round-trip exactly", "[common][archive][binary]") {
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, std::int8_t>(-42) == -42);
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, std::uint8_t>(250) == 250);
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, std::int16_t>(-30000) == -30000);
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, std::uint16_t>(60000) == 60000);
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, std::int32_t>(-2000000000) == -2000000000);
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, std::uint32_t>(4000000000u) == 4000000000u);
    CHECK(
        roundTrip<GBinaryOArchive, GBinaryIArchive, std::int64_t>(
            std::numeric_limits<std::int64_t>::min()
        ) == std::numeric_limits<std::int64_t>::min()
    );
    CHECK(
        roundTrip<GBinaryOArchive, GBinaryIArchive, std::uint64_t>(
            std::numeric_limits<std::uint64_t>::max()
        ) == std::numeric_limits<std::uint64_t>::max()
    );
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, char>('Q') == 'Q');
}

TEST_CASE("GBinaryArchive: natural width is honoured on the wire", "[common][archive][binary]") {
    GBinaryOArchive oa;
    std::uint8_t byte = 7;
    std::uint64_t word = 7;
    oa & byte;
    oa & word;
    CHECK(oa.str().size() == 1 + 8); // one byte for the u8, eight for the u64
}

TEST_CASE("GBinaryArchive: bool and enum round-trip", "[common][archive][binary]") {
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, bool>(true) == true);
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, bool>(false) == false);
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, Color>(Color::BLUE) == Color::BLUE);
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, Color>(Color::RED) == Color::RED);
}

// ---------------------------------------------------------------------------
// Floating point, including the long-double sharp edge.

TEST_CASE("GBinaryArchive: float and double round-trip bit-exactly", "[common][archive][binary]") {
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, float>(3.14159f) == 3.14159f);
    CHECK(
        roundTrip<GBinaryOArchive, GBinaryIArchive, double>(2.718281828459045) == 2.718281828459045
    );
    CHECK(
        roundTrip<GBinaryOArchive, GBinaryIArchive, double>(std::numeric_limits<double>::min()) ==
        std::numeric_limits<double>::min()
    );
    CHECK(
        roundTrip<GBinaryOArchive, GBinaryIArchive, double>(
            std::numeric_limits<double>::denorm_min()
        ) == std::numeric_limits<double>::denorm_min()
    );
    // Negative zero must survive as negative zero (bit pattern, not just == value).
    const double back = roundTrip<GBinaryOArchive, GBinaryIArchive, double>(-0.0);
    CHECK(std::bit_cast<std::uint64_t>(back) == std::bit_cast<std::uint64_t>(-0.0));
}

TEST_CASE(
    "GBinaryArchive: long double round-trips bit-exactly (normalized-genome edge)",
    "[common][archive][binary]"
) {
    // The normalized-coordinate model composes external values in long double;
    // the codec must reproduce them exactly within one binary.
    const long double a = std::numbers::pi_v<long double>;
    const long double b = std::numeric_limits<long double>::min();
    const long double c = std::numeric_limits<long double>::max();
    const long double d = -1.0L / 3.0L;
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, long double>(a) == a);
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, long double>(b) == b);
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, long double>(c) == c);
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, long double>(d) == d);
}

// long double is encoded as a canonical, architecture-portable IEEE-754 binary128 (16 bytes),
// NOT as the platform's raw long double slot (which is 80-bit-in-16-with-padding on x86-64 and
// not cross-arch portable). The encoded width proves the canonical form.
TEST_CASE(
    "GBinaryArchive: long double is a canonical 16-byte binary128",
    "[common][archive][binary]"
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

// ---------------------------------------------------------------------------
// Strings and paths.

TEST_CASE(
    "GBinaryArchive: string round-trips (including empty and embedded NUL)",
    "[common][archive][binary]"
) {
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, std::string>("").empty());
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, std::string>("hello world") == "hello world");
    std::string with_nul("a\0b", 3);
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, std::string>(with_nul) == with_nul);
}

TEST_CASE("GBinaryArchive: filesystem::path round-trips", "[common][archive][binary]") {
    std::filesystem::path p{"/opt/geneva/config/GEvolutionaryAlgorithm.json"};
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, std::filesystem::path>(p) == p);
}

// ---------------------------------------------------------------------------
// Containers.

TEST_CASE("GBinaryArchive: sequence containers round-trip", "[common][archive][binary]") {
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive, std::vector<int>>({}).empty());
    CHECK(
        roundTrip<GBinaryOArchive, GBinaryIArchive, std::vector<int>>({1, 2, 3, 4, 5}) ==
        std::vector<int>{1, 2, 3, 4, 5}
    );
    CHECK(
        roundTrip<GBinaryOArchive, GBinaryIArchive, std::vector<double>>({-1.5, 0.0, 2.25}) ==
        std::vector<double>{-1.5, 0.0, 2.25}
    );
    CHECK(
        roundTrip<GBinaryOArchive, GBinaryIArchive, std::vector<std::string>>({"a", "bb", "ccc"}) ==
        std::vector<std::string>{"a", "bb", "ccc"}
    );
}

TEST_CASE("GBinaryArchive: nested containers round-trip", "[common][archive][binary]") {
    std::vector<std::vector<int>> nested{{1, 2}, {}, {3, 4, 5}};
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive>(nested) == nested);
}

TEST_CASE("GBinaryArchive: set and map round-trip", "[common][archive][binary]") {
    std::set<int> s{5, 3, 9, 1};
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive>(s) == s);
    std::map<std::string, int> m{{"one", 1}, {"two", 2}, {"three", 3}};
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive>(m) == m);
}

TEST_CASE("GBinaryArchive: pairs and tuples and arrays round-trip", "[common][archive][binary]") {
    std::pair<int, std::string> p{7, "seven"};
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive>(p) == p);
    std::tuple<int, double, std::string> t{1, 2.5, "x"};
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive>(t) == t);
    std::array<int, 4> a{10, 20, 30, 40};
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive>(a) == a);
}

TEST_CASE(
    "GBinaryArchive: a tuple or array of another size than the stream holds is refused",
    "[common][archive][binary]"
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
        CHECK_THROWS_AS(ia & two, Gem::Weft::weft_exception);
    }
    {
        GBinaryOArchive oa;
        const std::tuple<int, int, int> three{1, 2, 3};
        oa & three;
        const std::string encoded = oa.str();
        GBinaryIArchive ia(encoded);
        std::tuple<int, int> two{};
        CHECK_THROWS_AS(ia & two, Gem::Weft::weft_exception);
    }
}

// ---------------------------------------------------------------------------
// std::atomic.

TEST_CASE("GBinaryArchive: std::atomic round-trips its held value", "[common][archive][binary]") {
    GBinaryOArchive oa;
    const std::atomic<int> in{12345};
    oa & in;
    GBinaryIArchive ia(oa.str());
    std::atomic<int> out{0};
    ia & out;
    CHECK(ia.exhausted());
    CHECK(out.load() == 12345);
}

// ---------------------------------------------------------------------------
// Serializable classes: public serialize, private-via-access, and base_object.

TEST_CASE(
    "GBinaryArchive: a value class with a public serialize round-trips",
    "[common][archive][binary]"
) {
    Point p{42, 3.5, "origin"};
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive>(p) == p);
}

TEST_CASE(
    "GBinaryArchive: a class with a private serialize round-trips via access",
    "[common][archive][binary]"
) {
    Secret s{99, "classified"};
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive>(s) == s);
}

TEST_CASE("GBinaryArchive: base_object serializes the base slice", "[common][archive][binary]") {
    Derived d;
    d.b = 11;
    d.d = 22;
    Derived back = roundTrip<GBinaryOArchive, GBinaryIArchive>(d);
    CHECK(back.b == 11);
    CHECK(back.d == 22);
    CHECK(back == d);
}

TEST_CASE(
    "GBinaryArchive: a class holding containers of classes round-trips",
    "[common][archive][binary]"
) {
    std::vector<Point> pts{{1, 1.0, "a"}, {2, 2.0, "b"}, {3, 3.0, "c"}};
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive>(pts) == pts);
    std::map<int, Point> by_id{{1, {1, 1.0, "a"}}, {2, {2, 2.0, "b"}}};
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive>(by_id) == by_id);
}

// ---------------------------------------------------------------------------
// Failure mode: reading past the end throws rather than reading garbage.

TEST_CASE("GBinaryArchive: truncated stream throws on underflow", "[common][archive][binary]") {
    GBinaryOArchive oa;
    std::uint64_t v = 0xDEADBEEFCAFEBABEULL;
    oa & v;
    const std::string truncated = oa.str().substr(0, 3); // fewer than 8 bytes
    GBinaryIArchive ia(truncated);
    std::uint64_t out = 0;
    CHECK_THROWS_AS(ia & out, Gem::Weft::weft_exception);
}

// ---------------------------------------------------------------------------
// Failure mode: a forged length or count from the stream ends in weft_exception -- never in a
// read past the end, a std::length_error or a huge allocation. The length check once computed
// cursor + length, which wraps for a length near 2^64, and vector<bool> reserved a count taken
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
    CHECK_THROWS_AS(ia & out, Gem::Weft::weft_exception);
}

} // namespace

TEST_CASE(
    "GBinaryArchive: a forged string length throws and does not wrap the bounds check",
    "[common][archive][binary]"
) {
    constexpr std::uint64_t MAX = std::numeric_limits<std::uint64_t>::max();
    checkForgedPrefixThrows<std::string>(MAX);
    // After the prefix the cursor stands at 8; this length makes cursor + length exactly 2^64.
    checkForgedPrefixThrows<std::string>(MAX - sizeof(std::uint64_t) + 1);
}

TEST_CASE(
    "GBinaryArchive: a forged sequence count throws and is not allocated",
    "[common][archive][binary]"
) {
    constexpr std::uint64_t COUNT = std::uint64_t{1} << 62;
    checkForgedPrefixThrows<std::vector<std::int32_t>>(COUNT);
    checkForgedPrefixThrows<std::vector<bool>>(COUNT);
    checkForgedPrefixThrows<std::map<std::int32_t, std::int32_t>>(COUNT);
    checkForgedPrefixThrows<std::string>(COUNT);
}
