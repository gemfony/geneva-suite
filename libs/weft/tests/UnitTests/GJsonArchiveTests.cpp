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

// What only the JSON format has: the exact text of floating-point values (shortest decimal, long
// double as a hexadecimal float) independent of the locale, the keyed and human-readable shape of
// the document, the depth of nesting it reads, the path and reason of a malformed document, and the
// allocations per value of reading and writing. The round trips of every value shape through both
// formats are in GArchiveTypeCatalogueTests.

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <map>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "weft/GBinaryArchive.hpp"
#include "weft/GJsonArchive.hpp"
#include "weft/testing/GAllocationHook.hpp"
#include "weft/testing/GDecimalCommaLocale.hpp"

#include "GArchiveRoundTrip.hpp"

using Gem::Weft::GBinaryIArchive;
using Gem::Weft::GBinaryOArchive;
using Gem::Weft::GJsonIArchive;
using Gem::Weft::GJsonOArchive;
using Gem::Weft::Testing::allocationControl;
using Gem::Weft::Testing::GDecimalCommaLocale;
using Gem::Weft::Testing::setAllocationCounting;
using Gem::Weft::Tests::roundTrip;

namespace {

struct Point {
    std::int32_t x = 0;
    double y = 0.0;
    std::string name;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::makeNvp("x", x);
        ar &Gem::Weft::makeNvp("y", y);
        ar &Gem::Weft::makeNvp("name", name);
    }
    bool operator==(const Point &) const = default;
};

/** @brief A tree node: each level nests an object and an array in the JSON text */
struct Node {
    std::vector<Node> children;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::makeNvp("children", children);
    }
    bool operator==(const Node &) const = default;
};

} // namespace

// Floating-point values are stored as their exact shortest decimal (std::to_chars),
// not as a boost::json number. boost::json's number serializer is not round-trip-exact
// for every double -- e.g. it renders the double nearest 9.10938e-31 with too few digits,
// so a re-parse lands one ULP away. The values below include such doubles, plus the
// float/double edges. Every one must return bit-identical.
TEST_CASE(
    "GJsonArchive: arbitrary doubles round-trip bit-exactly (no boost::json ULP loss)",
    "[weft][archive][json]"
) {
    const double hard[] = {
        9.10938e-31,     // electron mass: boost::json renders it one ULP off
        1.602176634e-19, // elementary charge
        6.02214076e23,   // Avogadro
        0.1,
        0.2,
        0.3, // decimals with no exact binary form
        123456.789012345,
        std::numeric_limits<double>::max(),
        std::numeric_limits<double>::denorm_min(),
        -0.0,
    };
    for(const double d : hard) {
        CHECK(roundTrip<GJsonOArchive, GJsonIArchive, double>(d) == d);
    }
    // A wide float value that boost::json's number path would likewise round.
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, float>(9.10938e-31f) == 9.10938e-31f);
    CHECK(
        roundTrip<GJsonOArchive, GJsonIArchive, float>(std::numeric_limits<float>::denorm_min()) ==
        std::numeric_limits<float>::denorm_min()
    );
}

TEST_CASE(
    "longDoubleToHex() and longDoubleFromHex() round-trip every long double bit-exactly",
    "[weft][archive][json]"
) {
    // They are the archive's long double text where the standard library has no exact
    // std::to_chars / std::from_chars for it (libc++); they are tested with every library
    using limits = std::numeric_limits<long double>;
    using Gem::Weft::Detail::longDoubleFromHex;
    using Gem::Weft::Detail::longDoubleToHex;
    const auto same = [](long double a, long double b) {
        return std::signbit(a) == std::signbit(b) && (a == b || (std::isnan(a) && std::isnan(b)));
    };
    for(const long double x :
        {0.0L,
         -0.0L,
         0.1L,
         -1.0L / 3.0L,
         std::numbers::pi_v<long double>,
         1.0L + limits::epsilon(),
         limits::min(),
         limits::denorm_min(),
         -limits::denorm_min() * 12345,
         limits::max(),
         limits::lowest(),
         limits::infinity(),
         -limits::infinity(),
         limits::quiet_NaN(),
         -limits::quiet_NaN()}) {
        const std::string text = longDoubleToHex(x);
        CAPTURE(text);
        long double y = 42;
        CHECK(longDoubleFromHex(text, y));
        CHECK(same(y, x));
#ifdef __cpp_lib_to_chars
        // The text of std::to_chars reads back as well, and is the same where x is normal
        std::array<char, 64> buf{};
        const auto r =
            std::to_chars(buf.data(), buf.data() + buf.size(), x, std::chars_format::hex);
        const std::string_view standard(buf.data(), r.ptr);
        long double z = 42;
        CHECK(longDoubleFromHex(standard, z));
        CHECK(same(z, x));
        if(std::fpclassify(x) != FP_SUBNORMAL) {
            CHECK(text == standard);
        }
#endif
    }
    // Only the whole text of one value is read, in the form the archive writes
    for(const std::string_view wrong :
        {"",
         "-",
         ".p+0",
         "0x1p+0",
         "+1p+0",
         " 1p+0",
         "1p+0 ",
         "1P+0",
         "1q",
         "1p",
         "1p+",
         "1p+-3",
         "1.2.3p+0",
         "infinity",
         "11111111111111111p+0"}) {
        CAPTURE(wrong);
        long double v = 42;
        CHECK_FALSE(longDoubleFromHex(wrong, v));
        CHECK(v == 42);
    }
    long double v = 0;
    CHECK((longDoubleFromHex("1.8", v) && v == 1.5L));
    CHECK((longDoubleFromHex("-c.8p-3", v) && v == -1.5625L));
}

// A program may set a decimal-comma locale for its own output. The codec's text must not follow
// it: an archive written under such a locale is read under the classic one and vice versa. Guards
// against a codec whose locale-dependent conversions write "1,5" and refuse it under "C".
namespace {

using fp_values = std::tuple<float, double, long double, std::vector<double>>;

std::string writeFp(const fp_values &v) {
    GJsonOArchive oa;
    oa & v;
    return oa.str();
}

fp_values readFp(const std::string &text) {
    GJsonIArchive ia(text);
    fp_values out{};
    ia & out;
    return out;
}

/**
 * @brief Writes and reads @p values under the decimal comma and under the classic locale
 * @param values The values @param need_c_locale Whether to skip unless LC_NUMERIC has the comma
 */
void checkLocaleFree(const fp_values &values, bool need_c_locale) {
    const std::string under_c = writeFp(values);
    std::string under_comma;
    {
        const GDecimalCommaLocale comma;
        if(need_c_locale and not comma.cLocaleHasDecimalComma()) {
            SKIP("no locale with a decimal comma is installed for LC_NUMERIC");
        }
        under_comma = writeFp(values);
        CHECK(readFp(under_c) == values);
    }
    CHECK(readFp(under_comma) == values);
    CHECK(under_c == under_comma);
}

const fp_values LOCALE_VALUES{1.5F, -2.25, 1.0L / 3.0L, {0.1, 1e-300, -12345.678}};

} // namespace

TEST_CASE(
    "GJsonArchive: floating-point text does not follow a decimal-comma locale",
    "[weft][archive][json]"
) {
    // The C++ global locale has the decimal comma on every host, LC_NUMERIC where a locale with one
    // is installed (the hidden case below demands it)
    checkLocaleFree(LOCALE_VALUES, false);
}

// Hidden: it needs a locale the host may lack, so it runs as a ctest entry of its own, which shows
// as not run (Catch2 ends with 4 when every case it ran was skipped) where none is installed
TEST_CASE(
    "GJsonArchive: floating-point text does not follow LC_NUMERIC",
    "[.][c-locale][weft][archive][json]"
) {
    checkLocaleFree(LOCALE_VALUES, true);
}

TEST_CASE("GJsonArchive: a deeply nested archive round-trips", "[weft][archive][json]") {
    // The checkpoint of a swarm nests about 43 levels, beyond the parser's default limit of 32
    Node root;
    Node *leaf = &root;
    for(int level = 0; level < 100; ++level) {
        leaf = &leaf->children.emplace_back();
    }
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive>(root) == root);
}

// ---------------------------------------------------------------------------
// The JSON is actually human-readable: member names appear as keys.

TEST_CASE("GJsonArchive: output is keyed by member name (inspectable)", "[weft][archive][json]") {
    GJsonOArchive oa;
    const Point p{42, 3.5, "origin"};
    oa & p;
    const std::string text = oa.str();
    CHECK(text.contains("\"x\":"));
    CHECK(text.contains("\"y\":"));
    CHECK(text.contains("\"name\":"));
    CHECK(text.contains("\"origin\""));

    // The assembled tree is a JSON object with the three named members.
    const boost::json::value &v = oa.value();
    REQUIRE(v.is_object());
    CHECK(v.as_object().contains("x"));
    CHECK(v.as_object().contains("y"));
    CHECK(v.as_object().contains("name"));
}

TEST_CASE(
    "GJsonArchive: a map serializes as an array of key/value objects",
    "[weft][archive][json]"
) {
    GJsonOArchive oa;
    const std::map<std::string, int> m{{"a", 1}};
    oa & m;
    const boost::json::value &v = oa.value();
    REQUIRE(v.is_array());
    REQUIRE(v.as_array().size() == 1);
    const boost::json::value &entry = v.as_array().at(0);
    REQUIRE(entry.is_object());
    CHECK(entry.as_object().contains("key"));
    CHECK(entry.as_object().contains("value"));
}

// ---------------------------------------------------------------------------
// Two values under one key of a JSON object are refused when saving: the second would replace the
// first, and the load would read the second value into both members. The binary format has no
// keys and round-trips the same classes.

namespace {

/** @brief Writes its two members without a name */
struct UnnamedPair {
    std::int32_t first = 0;
    std::int32_t second = 0;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar & first;
        ar & second;
    }
    bool operator==(const UnnamedPair &) const = default;
};

struct NamedBase {
    std::int32_t value = 0;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::makeNvp("value", value);
    }
};

/** @brief Writes its base inline, and a member of its own under the name of the base's member */
struct InlineDerived : NamedBase {
    std::int32_t own = 0;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::baseObject<NamedBase>(*this);
        ar &Gem::Weft::makeNvp("value", own);
    }
    bool operator==(const InlineDerived &other) const {
        return value == other.value and own == other.own;
    }
};

/** @brief The message of the GWeftException that saving @p object as JSON throws; fails otherwise */
template <typename object_type>
std::string repeatedKeyMessage(const object_type &object) {
    try {
        GJsonOArchive oa;
        oa & object;
    }
    catch(const Gem::Weft::GWeftException &e) {
        return e.what();
    }
    FAIL("two values under one key were saved as JSON");
    return {};
}

} // namespace

TEST_CASE("GJsonArchive: two unnamed members of one object are refused", "[weft][archive][json]") {
    const UnnamedPair pair{1, 2};
    CHECK(repeatedKeyMessage(pair).contains("two values under the key"));
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive>(pair) == pair);
}

TEST_CASE("GJsonArchive: a text of any bytes is read back byte for byte", "[weft][archive][json]") {
    // A document that is no UTF-8 is no JSON and no parser reads it: a checkpoint that holds a file
    // name in Latin-1 would be lost
    const auto same = [](const auto &value) {
        CHECK(roundTrip<GJsonOArchive, GJsonIArchive>(value) == value);
    };
    std::string all;
    for(int b = 0; b < 256; ++b) {
        all += static_cast<char>(b);
        same(std::string(1, static_cast<char>(b)));
        for(int c = 0; c < 256; ++c) {
            // As text and in the middle of a text: every start of a character with every next byte
            const std::string pair{static_cast<char>(b), static_cast<char>(c)};
            if(roundTrip<GJsonOArchive, GJsonIArchive>(pair) != pair) {
                FAIL_CHECK("the bytes " << b << " " << c << " did not come back");
            }
        }
    }
    same(all);
    for(const std::string text :
        {"M\xfcller.dat",
         "cut \xe2\x82",              // in the middle of a character
         "\xe2\x82\xac and \xfc",     // a character of three bytes, and a byte of none
         "\xed\xa0\x80",              // a surrogate, which UTF-8 excludes
         "\xc0\xaf \xf4\x90\x80\x80", // an overlong form, and a code beyond the last
         "C:\\x41\\\xfc\\",           // backslashes beside such a byte
         "\xff\\"}) {
        same(text);
    }
    same(std::string("a\0\xfc\0", 4));

    same(std::filesystem::path("/data/M\xfcller"));
    same(std::vector<std::string>{"\xfc", "u", ""});
    same(std::map<std::string, std::string>{{"\xfc", "\xe4"}, {"u", "a"}, {"\\xfc", "a"}});
}

TEST_CASE("GJsonArchive: a text that is no UTF-8 is marked and readable", "[weft][archive][json]") {
    const auto json = [](const std::string &text) {
        GJsonOArchive oa;
        oa & text;
        return oa.str();
    };
    CHECK(
        json("M\xfcller \xc3\xbc C:\\") == R"({"not_utf8":"M\\xfcller )"
                                           "\xc3\xbc"
                                           R"( C:\\\\"})"
    );
    // UTF-8 is a string as ever, also with a NUL
    CHECK(json("M\xc3\xbcller") == "\"M\xc3\xbcller\"");
    CHECK(json(std::string("a\0b", 3)) == R"("a\u0000b")");
    // Texts that look like the marked form are strings
    for(const std::string text : {R"(M\xfcller)", R"({"not_utf8":"M\\xfcller"})", "not_utf8"}) {
        CHECK(json(text).starts_with('"'));
        CHECK(roundTrip<GJsonOArchive, GJsonIArchive>(text) == text);
    }
    // What is no text in this form is refused
    for(const std::string_view malformed :
        {R"({"not_utf8":"\\"})",
         R"({"not_utf8":"\\x"})",
         R"({"not_utf8":"\\xf"})",
         R"({"not_utf8":"\\xfg"})",
         R"({"not_utf8":"\\n"})",
         R"({"not_utf8":1})",
         R"({"not_utf8":"a","b":"c"})",
         R"({"b":"c"})",
         R"({})"}) {
        CAPTURE(malformed);
        GJsonIArchive ia(malformed);
        std::string text;
        CHECK_THROWS_AS(ia & text, Gem::Weft::GWeftException);
    }
}

TEST_CASE("GJsonArchive: a second value outside any object is refused", "[weft][archive][json]") {
    // A JSON document is one value: a second one would replace the first, and both reads would
    // return it
    const double a = 1.5;
    const std::vector<Point> b(1);
    GJsonOArchive oa;
    oa &Gem::Weft::makeNvp("a", a);
    CHECK_THROWS_AS(oa & Gem::Weft::makeNvp("b", a), Gem::Weft::GWeftException);
    CHECK_THROWS_AS(oa & Gem::Weft::makeNvp("b", b), Gem::Weft::GWeftException);
    CHECK(oa.str() == R"("1.5")");

    GJsonIArchive ia(std::string_view{R"("1.5")"});
    double read = 0.;
    ia & read;
    CHECK(read == a);
    CHECK_THROWS_AS(ia & read, Gem::Weft::GWeftException);
}

TEST_CASE(
    "GJsonArchive: an inline base member with the name of a derived member is refused",
    "[weft][archive][json]"
) {
    InlineDerived derived;
    derived.value = 1;
    derived.own = 2;
    CHECK(repeatedKeyMessage(derived).contains("two values under the key \"value\""));
    CHECK(roundTrip<GBinaryOArchive, GBinaryIArchive>(derived) == derived);
}

// ---------------------------------------------------------------------------
// A malformed archive is reported as GWeftException, with the path in the tree and the reason --
// not as an exception of Boost.JSON or of the standard library.

namespace {

struct Holder {
    Point point;
    std::array<std::int32_t, 3> three{};
    std::vector<double> values;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::makeNvp("point", point);
        ar &Gem::Weft::makeNvp("three", three);
        ar &Gem::Weft::makeNvp("values", values);
    }
};

/**
 * @brief The message of the GWeftException that loading @p text throws; fails if it throws
 * anything else or nothing
 */
std::string malformedMessage(const std::string &text) {
    try {
        GJsonIArchive ia(text);
        Holder h;
        ia & h;
    }
    catch(const Gem::Weft::GWeftException &e) {
        return e.what();
    }
    catch(const std::exception &e) {
        FAIL("a foreign exception left the JSON codec: " << e.what());
    }
    FAIL("the malformed archive was loaded");
    return {};
}

bool holds(const std::string &text, const std::string &part) {
    return text.contains(part);
}

} // namespace

TEST_CASE(
    "GJsonArchive: a malformed archive throws GWeftException with path and reason",
    "[weft][archive][json]"
) {
    const std::string good =
        R"({"point":{"x":1,"y":"2.5","name":"p"},"three":[1,2,3],"values":["1","2"]})";
    {
        GJsonIArchive ia(good);
        Holder h;
        REQUIRE_NOTHROW(ia & h);
        CHECK(h.three[2] == 3);
    }

    SECTION("text that is no JSON") {
        CHECK(holds(malformedMessage(R"({"point":)"), "no JSON"));
    }
    SECTION("a value of the wrong type") {
        const std::string m = malformedMessage(
            R"({"point":{"x":"one","y":"2.5","name":"p"},"three":[1,2,3],"values":[]})"
        );
        CHECK(holds(m, "at /point/x:"));
        CHECK(holds(m, "a number was expected"));
    }
    SECTION("an object where an array belongs") {
        const std::string m =
            malformedMessage(R"({"point":{"x":1,"y":"2.5","name":"p"},"three":{},"values":[]})");
        CHECK(holds(m, "at /three:"));
        CHECK(holds(m, "an array was expected"));
    }
    SECTION("a floating-point value that is no number") {
        const std::string m = malformedMessage(
            R"({"point":{"x":1,"y":"two","name":"p"},"three":[1,2,3],"values":[]})"
        );
        CHECK(holds(m, "at /point/y:"));
        CHECK(holds(m, "floating-point"));
    }
    SECTION("a missing key") {
        const std::string m =
            malformedMessage(R"({"point":{"x":1,"y":"2.5"},"three":[1,2,3],"values":[]})");
        CHECK(holds(m, "at /point/name:"));
        CHECK(holds(m, "missing"));
    }
    SECTION("a fixed-size array that is too short") {
        const std::string m =
            malformedMessage(R"({"point":{"x":1,"y":"2.5","name":"p"},"three":[1,2],"values":[]})");
        CHECK(holds(m, "at /three:"));
        CHECK(holds(m, "holds 2 elements"));
    }
    SECTION("a fixed-size array that is too long") {
        const std::string m = malformedMessage(
            R"({"point":{"x":1,"y":"2.5","name":"p"},"three":[1,2,3,4],"values":[]})"
        );
        CHECK(holds(m, "at /three:"));
        CHECK(holds(m, "holds 4 elements"));
    }
    SECTION("an element of an array of the wrong type") {
        const std::string m = malformedMessage(
            R"({"point":{"x":1,"y":"2.5","name":"p"},"three":[1,2,3],"values":["1",2]})"
        );
        CHECK(holds(m, "at /values/1:"));
        CHECK(holds(m, "a floating-point number as a string was expected"));
    }
    SECTION("a number out of the range of its type") {
        const std::string m = malformedMessage(
            R"({"point":{"x":99999999999,"y":"2.5","name":"p"},"three":[1,2,3],"values":[]})"
        );
        CHECK(holds(m, "at /point/x:"));
    }
}

// ---------------------------------------------------------------------------
// Reading a value builds no string: the name of what a value must be and the path of the value in
// the tree are needed only for the message of a malformed archive, and reading runs once per value
// (a checkpoint of a population holds every parameter of every individual). Guards against
// building the expected-type name or the path as a string for every value read. The allocations
// are counted by replacing the global allocation functions in this executable.

namespace {
/**
 * @brief The allocations made while reading @p n floating-point values from a JSON archive
 * @param n The number of values @return The number of allocations
 */
template <typename fp_type>
std::size_t allocationsToRead(std::size_t n) {
    const std::vector<fp_type> written(n, fp_type(0.25));
    GJsonOArchive oa;
    oa & written;
    GJsonIArchive ia(oa.str());
    std::vector<fp_type> values;

    const std::size_t before = allocationControl().counted;
    setAllocationCounting(true);
    ia & values;
    setAllocationCounting(false);
    const std::size_t made = allocationControl().counted - before;

    REQUIRE(values == written);
    return made;
}
} // namespace

TEST_CASE(
    "GJsonArchive: reading a value builds no string so the allocations do not grow with the values",
    "[weft][archive][json]"
) {
    // Twice the values: the vector that receives them grows once more (it doubles), nothing else
    CHECK(allocationsToRead<double>(2000) <= allocationsToRead<double>(1000) + 1);
    CHECK(allocationsToRead<float>(2000) <= allocationsToRead<float>(1000) + 1);
}

// ---------------------------------------------------------------------------
// Writing a value builds no string of its own: a floating-point value is formatted into a buffer
// on the stack and handed to the JSON tree as a view, so that a value costs no temporary
// std::string (the shortest text of a double mostly needs the heap) on top of the JSON string.

namespace {

/** @brief An object nested under a key that needs the heap in a std::string */
struct FpInner {
    double v = 0.0;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::makeNvp("v", v);
    }
};

/** @brief Floating-point values of every kind, and an object and an array under long keys */
struct FpSet {
    std::vector<double> doubles;
    std::vector<float> floats;
    FpInner a_nested_object_with_a_long_key;
    std::vector<FpInner> a_nested_array_with_a_long_key;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::makeNvp("doubles", doubles);
        ar &Gem::Weft::makeNvp("floats", floats);
        ar &Gem::Weft::makeNvp("aNestedObjectWithALongKey", a_nested_object_with_a_long_key);
        ar &Gem::Weft::makeNvp("aNestedArrayWithALongKey", a_nested_array_with_a_long_key);
    }
};

/** @brief An object that holds an integer, which the JSON tree stores without the heap */
struct IntInner {
    std::int64_t v = 0;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::makeNvp("v", v);
    }
};

/**
 * @brief The allocations made while writing @p values (a container of objects) @param values
 * The values @return The number of allocations
 */
template <typename values_type>
std::size_t allocationsToWrite(const values_type &values) {
    GJsonOArchive oa;

    const std::size_t before = allocationControl().counted;
    setAllocationCounting(true);
    oa & values;
    setAllocationCounting(false);
    return allocationControl().counted - before;
}

} // namespace

// The exact text of the archive: each double and float as its shortest decimal, under keys of
// nested objects and arrays, and long double as a hexadecimal float. A red means that the written
// format changed, so that archives written by other builds may no longer read alike.
TEST_CASE(
    "GJsonArchive: floating-point text is the shortest decimal and long double is a hex float",
    "[weft][archive][json]"
) {
    using dl = std::numeric_limits<double>;
    using fl = std::numeric_limits<float>;
    FpSet set;
    set.doubles = {
        0.1,
        -0.0,
        1.0 / 3.0,
        1e300,
        dl::denorm_min(),
        dl::max(),
        -dl::min(),
        123456.789,
        0.1234567890123456,
        dl::lowest(),
        dl::quiet_NaN(),
        dl::infinity(),
        -dl::infinity()
    };
    set.floats =
        {0.1F, -0.0F, 1.0F / 3.0F, fl::denorm_min(), fl::max(), fl::quiet_NaN(), -fl::infinity()};
    set.a_nested_object_with_a_long_key.v = 2.5;
    set.a_nested_array_with_a_long_key = {FpInner{.v = 1e-5}, FpInner{.v = -7.25}};

    GJsonOArchive oa;
    oa & set;
    CHECK(
        oa.str() ==
        R"({"doubles":["0.1","-0","0.3333333333333333","1e+300","5e-324","1.7976931348623157e+308",)"
        R"("-2.2250738585072014e-308","123456.789","0.1234567890123456","-1.7976931348623157e+308",)"
        R"("nan","inf","-inf"],"floats":["0.1","-0","0.33333334","1e-45","3.4028235e+38","nan",)"
        R"("-inf"],"aNestedObjectWithALongKey":{"v":"2.5"},"aNestedArrayWithALongKey":)"
        R"([{"v":"1e-05"},{"v":"-7.25"}]})"
    );

    // long double is written as a hexadecimal float, whose digits depend on the platform's
    // long double: it is compared with the conversion the archive uses (std::to_chars, or
    // longDoubleToHex() where that is not exact) rather than with a fixed text
    for(const long double x :
        {0.1L,
         -0.0L,
         1.0L / 3.0L,
         std::numeric_limits<long double>::max(),
         std::numeric_limits<long double>::denorm_min(),
         std::numeric_limits<long double>::infinity()}) {
#ifdef __cpp_lib_to_chars
        std::array<char, 64> buf{};
        const auto r =
            std::to_chars(buf.data(), buf.data() + buf.size(), x, std::chars_format::hex);
        const std::string expected(buf.data(), r.ptr);
#else
        const std::string expected = Gem::Weft::Detail::longDoubleToHex(x);
#endif
        GJsonOArchive ld;
        ld & x;
        CHECK(ld.str() == "\"" + expected + "\"");
    }
}

TEST_CASE(
    "GJsonArchive: writing a floating-point value builds no string of its own",
    "[weft][archive][json]"
) {
    // What the JSON tree itself allocates per object is the same for both sides of the comparison,
    // so the difference of a thousand more objects is what the writer adds: one allocation per
    // double, its JSON string. Guards against a temporary std::string per floating-point value.
    const auto growth = [](const auto &make) {
        return allocationsToWrite(make(2000)) - allocationsToWrite(make(1000));
    };
    const std::size_t doubles = growth([](std::size_t n) {
        return std::vector<FpInner>(n, FpInner{.v = 0.1234567890123456});
    });
    const std::size_t integers = growth([](std::size_t n) {
        return std::vector<IntInner>(n, IntInner{.v = 1234567890123456});
    });
    CHECK(doubles <= integers + 1000 + 16); // the JSON string only
}

namespace {

/** @brief An object whose member name is short enough for a std::string without the heap */
struct ShortKeyInner {
    std::int64_t v = 0;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::makeNvp("v", v);
    }
};

/** @brief An object whose member name needs the heap in a std::string */
struct LongKeyInner {
    std::int64_t v = 0;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::makeNvp("aMemberNameLongerThanTheSmallStringBuffer", v);
    }
};

} // namespace

TEST_CASE(
    "GJsonArchive: keeping the key of a nested node allocates nothing per node",
    "[weft][archive][json]"
) {
    // Each element of the array is a nested object, opened while the long member name of the
    // element before is the pending key. What the JSON tree allocates per object is the same for
    // both sides, so a long key may not cost more than a short one; guards against the writer
    // copying the pending key into a new string for every nested node
    const auto growth = [](const auto &make) {
        return allocationsToWrite(make(2000)) - allocationsToWrite(make(1000));
    };
    const std::size_t long_keys =
        growth([](std::size_t n) { return std::vector<LongKeyInner>(n, LongKeyInner{.v = 1}); });
    const std::size_t short_keys =
        growth([](std::size_t n) { return std::vector<ShortKeyInner>(n, ShortKeyInner{.v = 1}); });
    CHECK(long_keys <= short_keys + 16);
}

/******************************************************************************/
/**
 * The JSON codec builds a vector of numbers as one array (its own put_array()); the text is the one
 * the element by element default of the dispatch base writes, and it reads back.
 */
TEST_CASE(
    "GJsonArchive: a vector of numbers is the same text as its elements one by one",
    "[weft][archive][json]"
) {
    const std::vector<double> doubles{0.1, -2.5, 9.10938e-31, -0.0};
    const std::vector<std::int32_t> ints{-7, 0, 1 << 30};
    const std::vector<std::uint8_t> bytes{0, 255};

    GJsonOArchive whole;
    whole.put_array(std::span<const double>(doubles));
    GJsonOArchive one_by_one;
    one_by_one.Gem::Weft::GOArchiveT<GJsonOArchive>::put_array(std::span<const double>(doubles));
    CHECK(whole.str() == one_by_one.str());

    GJsonOArchive whole_ints;
    whole_ints.put_array(std::span<const std::int32_t>(ints));
    GJsonOArchive one_by_one_ints;
    one_by_one_ints.Gem::Weft::GOArchiveT<GJsonOArchive>::put_array(
        std::span<const std::int32_t>(ints)
    );
    CHECK(whole_ints.str() == one_by_one_ints.str());

    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, std::vector<double>>(doubles) == doubles);
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, std::vector<std::int32_t>>(ints) == ints);
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, std::vector<std::uint8_t>>(bytes) == bytes);
}
