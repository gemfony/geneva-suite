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

#include <array>
#include <charconv>
#include <clocale>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <map>
#include <new>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "weft/GJsonArchive.hpp"
#include "weft/testing/GAllocationHook.hpp"

#include "GArchiveRoundTrip.hpp"

using Gem::Weft::baseObject;
using Gem::Weft::GJsonIArchive;
using Gem::Weft::GJsonOArchive;
using Gem::Weft::Testing::allocationControl;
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

class GSecret {
public:
    GSecret() = default;
    GSecret(int a, std::string b)
      : a_(a)
      , b_(std::move(b)) {
    }
    bool operator==(const GSecret &) const = default;

private:
    friend struct Gem::Weft::GAccess;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::makeNvp("a", a_);
        ar &Gem::Weft::makeNvp("b", b_);
    }
    int a_ = 0;
    std::string b_;
};

struct Base {
    int b = 0;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::makeNvp("b", b);
    }
    bool operator==(const Base &) const = default;
};

struct Derived : Base {
    int d = 0;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &baseObject<Base>(*this);
        ar &Gem::Weft::makeNvp("d", d);
    }
    bool operator==(const Derived &) const = default;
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

enum class Color : std::uint8_t {
    RED = 0,
    GREEN = 2,
    BLUE = 250
};

} // namespace

// ---------------------------------------------------------------------------
// Scalars.

TEST_CASE(
    "GJsonArchive: integers and bool and enum round-trip through text",
    "[common][archive][json]"
) {
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, std::int32_t>(-2000000000) == -2000000000);
    CHECK(
        roundTrip<GJsonOArchive, GJsonIArchive, std::uint64_t>(
            std::numeric_limits<std::uint64_t>::max()
        ) == std::numeric_limits<std::uint64_t>::max()
    );
    CHECK(
        roundTrip<GJsonOArchive, GJsonIArchive, std::int64_t>(
            std::numeric_limits<std::int64_t>::min()
        ) == std::numeric_limits<std::int64_t>::min()
    );
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, bool>(true) == true);
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, bool>(false) == false);
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, Color>(Color::BLUE) == Color::BLUE);
}

TEST_CASE("GJsonArchive: float and double round-trip through text", "[common][archive][json]") {
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, float>(3.14159f) == 3.14159f);
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, double>(2.718281828459045) == 2.718281828459045);
    CHECK(
        roundTrip<GJsonOArchive, GJsonIArchive, double>(std::numeric_limits<double>::min()) ==
        std::numeric_limits<double>::min()
    );
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, double>(-1.0 / 3.0) == -1.0 / 3.0);
}

// Floating-point values are stored as their exact shortest decimal (std::to_chars),
// not as a boost::json number. boost::json's number serializer is not round-trip-exact
// for every double -- e.g. it renders the double nearest 9.10938e-31 with too few digits,
// so a re-parse lands one ULP away. The values below include such doubles, plus the
// float/double edges. Every one must return bit-identical.
TEST_CASE(
    "GJsonArchive: arbitrary doubles round-trip bit-exactly (no boost::json ULP loss)",
    "[common][archive][json]"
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

// Storing floats as strings also lets the JSON codec carry the non-finite values a
// JSON number cannot represent at all.
TEST_CASE("GJsonArchive: infinities and NaN survive", "[common][archive][json]") {
    CHECK(
        roundTrip<GJsonOArchive, GJsonIArchive, double>(std::numeric_limits<double>::infinity()) ==
        std::numeric_limits<double>::infinity()
    );
    CHECK(
        roundTrip<GJsonOArchive, GJsonIArchive, double>(-std::numeric_limits<double>::infinity()) ==
        -std::numeric_limits<double>::infinity()
    );
    CHECK(
        std::isnan(
            roundTrip<GJsonOArchive, GJsonIArchive, double>(
                std::numeric_limits<double>::quiet_NaN()
            )
        )
    );
    CHECK(
        std::isnan(
            roundTrip<GJsonOArchive, GJsonIArchive, float>(std::numeric_limits<float>::quiet_NaN())
        )
    );
}

TEST_CASE(
    "GJsonArchive: long double round-trips bit-exactly via hex-float string",
    "[common][archive][json]"
) {
    const long double a = std::numbers::pi_v<long double>;
    const long double b = std::numeric_limits<long double>::min();
    const long double c = -1.0L / 3.0L;
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, long double>(a) == a);
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, long double>(b) == b);
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, long double>(c) == c);
}

TEST_CASE(
    "longDoubleToHex() and longDoubleFromHex() round-trip every long double bit-exactly",
    "[common][archive][json]"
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

// A program may set a decimal-comma numeric locale (LC_NUMERIC) for its own output. The codec's
// text must not follow it: an archive written under such a locale is read under "C" and vice versa.
// Guards against a codec whose locale-dependent conversions write "1,5" and refuse it under "C".
namespace {

/**
 * @brief Sets LC_NUMERIC for its lifetime and restores the previous setting.
 *
 * The global C locale is what the codec must ignore, so only std::setlocale can set it up;
 * it and std::localeconv are not thread-safe, and the test that uses this class starts no thread.
 */
class GNumericLocale {
public:
    explicit GNumericLocale(const char *name)
      // NOLINTNEXTLINE(concurrency-mt-unsafe): the global locale is the subject; no other thread runs
      : previous_(std::setlocale(LC_NUMERIC, nullptr))
      // NOLINTNEXTLINE(concurrency-mt-unsafe): the global locale is the subject; no other thread runs
      , active_(std::setlocale(LC_NUMERIC, name) != nullptr) {
    }
    ~GNumericLocale() {
        // A destructor cannot report a failed restore; restoring the setting read before is all it can do.
        // NOLINTNEXTLINE(concurrency-mt-unsafe): the global locale is the subject; no other thread runs
        std::ignore = std::setlocale(LC_NUMERIC, previous_.c_str());
    }
    GNumericLocale(const GNumericLocale &) = delete;
    GNumericLocale &operator=(const GNumericLocale &) = delete;
    GNumericLocale(GNumericLocale &&) = delete;
    GNumericLocale &operator=(GNumericLocale &&) = delete;

    /** @return Whether the requested locale is installed and in force with a decimal comma. */
    [[nodiscard]] bool hasDecimalComma() const {
        // NOLINTNEXTLINE(concurrency-mt-unsafe): the global locale is the subject; no other thread runs
        return active_ && std::string(std::localeconv()->decimal_point) == ",";
    }

private:
    std::string previous_;
    bool active_;
};

constexpr const char *COMMA_LOCALE = "de_DE.UTF-8";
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

} // namespace

TEST_CASE(
    "GJsonArchive: floating-point text does not follow LC_NUMERIC",
    "[common][archive][json]"
) {
    const fp_values values{1.5F, -2.25, 1.0L / 3.0L, {0.1, 1e-300, -12345.678}};

    std::string under_comma;
    {
        const GNumericLocale comma(COMMA_LOCALE);
        if(not comma.hasDecimalComma()) {
            SKIP("the decimal-comma locale " << COMMA_LOCALE << " is not installed");
        }
        under_comma = writeFp(values);
    }
    {
        const GNumericLocale c("C");
        CHECK(readFp(under_comma) == values);
    }

    std::string under_c;
    {
        const GNumericLocale c("C");
        under_c = writeFp(values);
    }
    const GNumericLocale comma(COMMA_LOCALE);
    CHECK(readFp(under_c) == values);
    CHECK(under_c == under_comma);
}

TEST_CASE("GJsonArchive: string and path round-trip", "[common][archive][json]") {
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, std::string>("").empty());
    CHECK(
        roundTrip<GJsonOArchive, GJsonIArchive, std::string>("hello \"world\"\n") ==
        "hello \"world\"\n"
    ); // escaping survives
    std::filesystem::path p{"/opt/geneva/config/GEvolutionaryAlgorithm.json"};
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, std::filesystem::path>(p) == p);
}

// ---------------------------------------------------------------------------
// Containers and composites.

TEST_CASE("GJsonArchive: containers round-trip", "[common][archive][json]") {
    CHECK(
        roundTrip<GJsonOArchive, GJsonIArchive, std::vector<int>>({1, 2, 3}) ==
        std::vector<int>{1, 2, 3}
    );
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive, std::vector<int>>({}).empty());
    std::vector<std::vector<double>> nested{{1.5, 2.5}, {}, {3.5}};
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive>(nested) == nested);
    std::set<int> s{5, 3, 9, 1};
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive>(s) == s);
    std::map<std::string, int> m{{"one", 1}, {"two", 2}};
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive>(m) == m);
    std::pair<int, std::string> pr{7, "seven"};
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive>(pr) == pr);
    std::tuple<int, double, std::string> t{1, 2.5, "x"};
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive>(t) == t);
}

TEST_CASE("GJsonArchive: a deeply nested archive round-trips", "[common][archive][json]") {
    // The checkpoint of a swarm nests about 43 levels, beyond the parser's default limit of 32
    Node root;
    Node *leaf = &root;
    for(int level = 0; level < 100; ++level) {
        leaf = &leaf->children.emplace_back();
    }
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive>(root) == root);
}

// ---------------------------------------------------------------------------
// Serializable classes.

TEST_CASE(
    "GJsonArchive: classes (public / private-via-access / baseObject) round-trip",
    "[common][archive][json]"
) {
    Point p{42, 3.5, "origin"};
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive>(p) == p);

    GSecret sec{99, "classified"};
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive>(sec) == sec);

    Derived d;
    d.b = 11;
    d.d = 22;
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive>(d) == d);

    std::vector<Point> pts{{1, 1.0, "a"}, {2, 2.0, "b"}};
    CHECK(roundTrip<GJsonOArchive, GJsonIArchive>(pts) == pts);
}

// ---------------------------------------------------------------------------
// The JSON is actually human-readable: member names appear as keys.

TEST_CASE("GJsonArchive: output is keyed by member name (inspectable)", "[common][archive][json]") {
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
    "[common][archive][json]"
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
    "[common][archive][json]"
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
        CHECK(holds(m, "/point/x"));
        CHECK(holds(m, "a number was expected"));
    }
    SECTION("an object where an array belongs") {
        const std::string m =
            malformedMessage(R"({"point":{"x":1,"y":"2.5","name":"p"},"three":{},"values":[]})");
        CHECK(holds(m, "/three"));
        CHECK(holds(m, "an array was expected"));
    }
    SECTION("a floating-point value that is no number") {
        const std::string m = malformedMessage(
            R"({"point":{"x":1,"y":"two","name":"p"},"three":[1,2,3],"values":[]})"
        );
        CHECK(holds(m, "/point/y"));
        CHECK(holds(m, "floating-point"));
    }
    SECTION("a missing key") {
        const std::string m =
            malformedMessage(R"({"point":{"x":1,"y":"2.5"},"three":[1,2,3],"values":[]})");
        CHECK(holds(m, "/point/name"));
        CHECK(holds(m, "missing"));
    }
    SECTION("a fixed-size array that is too short") {
        const std::string m =
            malformedMessage(R"({"point":{"x":1,"y":"2.5","name":"p"},"three":[1,2],"values":[]})");
        CHECK(holds(m, "/three"));
        CHECK(holds(m, "holds 2 elements"));
    }
    SECTION("a fixed-size array that is too long") {
        const std::string m = malformedMessage(
            R"({"point":{"x":1,"y":"2.5","name":"p"},"three":[1,2,3,4],"values":[]})"
        );
        CHECK(holds(m, "/three"));
        CHECK(holds(m, "holds 4 elements"));
    }
    SECTION("an element of an array of the wrong type") {
        const std::string m = malformedMessage(
            R"({"point":{"x":1,"y":"2.5","name":"p"},"three":[1,2,3],"values":["1",2]})"
        );
        CHECK(holds(m, "/values/1"));
        CHECK(holds(m, "a floating-point number as a string was expected"));
    }
    SECTION("a number out of the range of its type") {
        const std::string m = malformedMessage(
            R"({"point":{"x":99999999999,"y":"2.5","name":"p"},"three":[1,2,3],"values":[]})"
        );
        CHECK(holds(m, "/point/x"));
    }
}

// ---------------------------------------------------------------------------
// Reading a value builds no string: the name of what a value must be and the path of the value in
// the tree are needed only for the message of a malformed archive, and reading runs once per value
// (a checkpoint of a population holds every parameter of every individual). Before, each
// floating-point value cost a heap allocation for the name "a floating-point number as a string".
// The allocations are counted by replacing the global allocation functions in this executable.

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
    allocationControl().counting = true;
    ia & values;
    allocationControl().counting = false;
    const std::size_t made = allocationControl().counted - before;

    REQUIRE(values == written);
    return made;
}
} // namespace

TEST_CASE(
    "GJsonArchive: reading a value builds no string so the allocations do not grow with the values",
    "[common][archive][json]"
) {
    // Twice the values: the vector that receives them grows once more (it doubles), nothing else
    CHECK(allocationsToRead<double>(2000) <= allocationsToRead<double>(1000) + 1);
    CHECK(allocationsToRead<float>(2000) <= allocationsToRead<float>(1000) + 1);
}

// ---------------------------------------------------------------------------
// Writing a value builds no string of its own: a floating-point value is formatted into a buffer
// on the stack and handed to the JSON tree as a view. Before, each floating-point value cost a
// temporary std::string (the shortest text of a double mostly needs the heap) on top of the JSON
// string. The text written is the same as before.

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
    allocationControl().counting = true;
    oa & values;
    allocationControl().counting = false;
    return allocationControl().counted - before;
}

} // namespace

TEST_CASE(
    "GJsonArchive: floating-point values and nested keys are written as before",
    "[common][archive][json]"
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
    "[common][archive][json]"
) {
    // What the JSON tree itself allocates per object is the same for both sides of the comparison,
    // so the difference of a thousand more objects is what the writer adds. Before, a double whose
    // text needs the heap cost 2 allocations more than an integer (the JSON string and a temporary
    // std::string)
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
    "[common][archive][json]"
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
