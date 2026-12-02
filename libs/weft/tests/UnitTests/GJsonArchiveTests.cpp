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
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "weft/GJsonArchive.hpp"

using Gem::Weft::base_object;
using Gem::Weft::GJsonIArchive;
using Gem::Weft::GJsonOArchive;

// ---------------------------------------------------------------------------
// Round-trip helper: save through serialized JSON *text* (the real checkpoint
// path -- also exercises boost::json's number round-trip guarantee), re-parse,
// load into a fresh T, and return it for an EQUAL check.

namespace {

template <typename T>
T roundtrip(const T &v) {
    GJsonOArchive oa;
    oa & v;
    std::string text = oa.str();

    GJsonIArchive ia(text);
    T out{};
    ia & out;
    return out;
}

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

/** @brief A tree node: each level nests an object and an array in the JSON text */
struct Node {
    std::vector<Node> children;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::make_nvp("children", children);
    }
    bool operator==(const Node &) const = default;
};

enum class Color : std::uint8_t {
    red = 1,
    green = 2,
    blue = 250
};

} // namespace

// ---------------------------------------------------------------------------
// Scalars.

TEST_CASE(
    "GJsonArchive: integers and bool and enum round-trip through text",
    "[common][archive][json]"
) {
    CHECK(roundtrip<std::int32_t>(-2000000000) == -2000000000);
    CHECK(
        roundtrip<std::uint64_t>(std::numeric_limits<std::uint64_t>::max()) ==
        std::numeric_limits<std::uint64_t>::max()
    );
    CHECK(
        roundtrip<std::int64_t>(std::numeric_limits<std::int64_t>::min()) ==
        std::numeric_limits<std::int64_t>::min()
    );
    CHECK(roundtrip<bool>(true) == true);
    CHECK(roundtrip<bool>(false) == false);
    CHECK(roundtrip<Color>(Color::blue) == Color::blue);
}

TEST_CASE("GJsonArchive: float and double round-trip through text", "[common][archive][json]") {
    CHECK(roundtrip<float>(3.14159f) == 3.14159f);
    CHECK(roundtrip<double>(2.718281828459045) == 2.718281828459045);
    CHECK(
        roundtrip<double>(std::numeric_limits<double>::min()) == std::numeric_limits<double>::min()
    );
    CHECK(roundtrip<double>(-1.0 / 3.0) == -1.0 / 3.0);
}

// Regression: floating-point values are stored as their exact shortest decimal
// (std::to_chars), NOT as a boost::json number. boost::json's number serializer is
// not round-trip-exact for every double -- e.g. it renders the double nearest
// 9.10938e-31 with too few digits, so a re-parse lands one ULP away. These are the
// exact values that exposed the defect, plus the float/double edges. Every one must
// return bit-identical.
TEST_CASE(
    "GJsonArchive: arbitrary doubles round-trip bit-exactly (no boost::json ULP loss)",
    "[common][archive][json]"
) {
    const double hard[] = {
        9.10938e-31,     // electron mass: the value that first exposed the defect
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
    for(double d : hard) {
        CHECK(roundtrip<double>(d) == d);
    }
    // A wide float value that boost::json's number path would likewise round.
    CHECK(roundtrip<float>(9.10938e-31f) == 9.10938e-31f);
    CHECK(
        roundtrip<float>(std::numeric_limits<float>::denorm_min()) ==
        std::numeric_limits<float>::denorm_min()
    );
}

// Storing floats as strings also lets the JSON codec carry the non-finite values a
// JSON number cannot represent at all.
TEST_CASE("GJsonArchive: infinities and NaN survive", "[common][archive][json]") {
    CHECK(
        roundtrip<double>(std::numeric_limits<double>::infinity()) ==
        std::numeric_limits<double>::infinity()
    );
    CHECK(
        roundtrip<double>(-std::numeric_limits<double>::infinity()) ==
        -std::numeric_limits<double>::infinity()
    );
    CHECK(std::isnan(roundtrip<double>(std::numeric_limits<double>::quiet_NaN())));
    CHECK(std::isnan(roundtrip<float>(std::numeric_limits<float>::quiet_NaN())));
}

TEST_CASE(
    "GJsonArchive: long double round-trips bit-exactly via hex-float string",
    "[common][archive][json]"
) {
    long double a = 3.14159265358979323846264338327950288L;
    long double b = std::numeric_limits<long double>::min();
    long double c = -1.0L / 3.0L;
    CHECK(roundtrip<long double>(a) == a);
    CHECK(roundtrip<long double>(b) == b);
    CHECK(roundtrip<long double>(c) == c);
}

// A program may set a decimal-comma numeric locale (LC_NUMERIC) for its own output. The codec's
// text must not follow it: an archive written under such a locale is read under "C" and vice versa
// (a defect: the codec used snprintf / strtod, which wrote "1,5" and refused it under "C").
namespace {

/** @brief Sets LC_NUMERIC for its lifetime and restores the previous setting. */
class GNumericLocale {
public:
    explicit GNumericLocale(const char *name)
      : previous_(std::setlocale(LC_NUMERIC, nullptr))
      , active_(std::setlocale(LC_NUMERIC, name) != nullptr) {
    }
    ~GNumericLocale() {
        std::setlocale(LC_NUMERIC, previous_.c_str());
    }
    GNumericLocale(const GNumericLocale &) = delete;
    GNumericLocale &operator=(const GNumericLocale &) = delete;
    GNumericLocale(GNumericLocale &&) = delete;
    GNumericLocale &operator=(GNumericLocale &&) = delete;

    /** @return Whether the requested locale is installed and in force with a decimal comma. */
    [[nodiscard]] bool hasDecimalComma() const {
        return active_ && std::string(std::localeconv()->decimal_point) == ",";
    }

private:
    std::string previous_;
    bool active_;
};

constexpr const char *COMMALOCALE = "de_DE.UTF-8";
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
        const GNumericLocale comma(COMMALOCALE);
        if(not comma.hasDecimalComma()) {
            SKIP("the decimal-comma locale " << COMMALOCALE << " is not installed");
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
    const GNumericLocale comma(COMMALOCALE);
    CHECK(readFp(under_c) == values);
    CHECK(under_c == under_comma);
}

TEST_CASE("GJsonArchive: string and path round-trip", "[common][archive][json]") {
    CHECK(roundtrip<std::string>("") == "");
    CHECK(roundtrip<std::string>("hello \"world\"\n") == "hello \"world\"\n"); // escaping survives
    std::filesystem::path p{"/opt/geneva/config/GEvolutionaryAlgorithm.json"};
    CHECK(roundtrip<std::filesystem::path>(p) == p);
}

// ---------------------------------------------------------------------------
// Containers and composites.

TEST_CASE("GJsonArchive: containers round-trip", "[common][archive][json]") {
    CHECK(roundtrip<std::vector<int>>({1, 2, 3}) == std::vector<int>{1, 2, 3});
    CHECK(roundtrip<std::vector<int>>({}) == std::vector<int>{});
    std::vector<std::vector<double>> nested{{1.5, 2.5}, {}, {3.5}};
    CHECK(roundtrip(nested) == nested);
    std::set<int> s{5, 3, 9, 1};
    CHECK(roundtrip(s) == s);
    std::map<std::string, int> m{{"one", 1}, {"two", 2}};
    CHECK(roundtrip(m) == m);
    std::pair<int, std::string> pr{7, "seven"};
    CHECK(roundtrip(pr) == pr);
    std::tuple<int, double, std::string> t{1, 2.5, "x"};
    CHECK(roundtrip(t) == t);
}

TEST_CASE("GJsonArchive: a deeply nested archive round-trips", "[common][archive][json]") {
    // The checkpoint of a swarm nests about 43 levels, beyond the parser's default limit of 32
    Node root;
    Node *leaf = &root;
    for(int level = 0; level < 100; ++level) {
        leaf = &leaf->children.emplace_back();
    }
    CHECK(roundtrip(root) == root);
}

// ---------------------------------------------------------------------------
// Serializable classes.

TEST_CASE(
    "GJsonArchive: classes (public / private-via-access / base_object) round-trip",
    "[common][archive][json]"
) {
    Point p{42, 3.5, "origin"};
    CHECK(roundtrip(p) == p);

    Secret sec{99, "classified"};
    CHECK(roundtrip(sec) == sec);

    Derived d;
    d.b = 11;
    d.d = 22;
    CHECK(roundtrip(d) == d);

    std::vector<Point> pts{{1, 1.0, "a"}, {2, 2.0, "b"}};
    CHECK(roundtrip(pts) == pts);
}

// ---------------------------------------------------------------------------
// The JSON is actually human-readable: member names appear as keys.

TEST_CASE("GJsonArchive: output is keyed by member name (inspectable)", "[common][archive][json]") {
    GJsonOArchive oa;
    Point p{42, 3.5, "origin"};
    oa & p;
    std::string text = oa.str();
    CHECK(text.find("\"x\":") != std::string::npos);
    CHECK(text.find("\"y\":") != std::string::npos);
    CHECK(text.find("\"name\":") != std::string::npos);
    CHECK(text.find("\"origin\"") != std::string::npos);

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
    std::map<std::string, int> m{{"a", 1}};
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
// A malformed archive is reported as weft_exception, with the path in the tree and the reason --
// not as an exception of Boost.JSON or of the standard library (regression of the review W96).

namespace {

struct Holder {
    Point point;
    std::array<std::int32_t, 3> three{};
    std::vector<double> values;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::make_nvp("point", point);
        ar &Gem::Weft::make_nvp("three", three);
        ar &Gem::Weft::make_nvp("values", values);
    }
};

/** @brief The message of the weft_exception that loading @p text throws; fails if it throws
 *  anything else or nothing */
std::string malformedMessage(const std::string &text) {
    try {
        GJsonIArchive ia(text);
        Holder h;
        ia & h;
    }
    catch(const Gem::Weft::weft_exception &e) {
        return e.what();
    }
    catch(const std::exception &e) {
        FAIL("a foreign exception left the JSON codec: " << e.what());
    }
    FAIL("the malformed archive was loaded");
    return {};
}

bool holds(const std::string &text, const std::string &part) {
    return text.find(part) != std::string::npos;
}

} // namespace

TEST_CASE(
    "GJsonArchive: a malformed archive throws weft_exception with path and reason",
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
/// The allocations of this thread so far (counted while countingAllocations() is true)
std::size_t &allocationsCounted() {
    thread_local std::size_t n = 0;
    return n;
}
/// Whether this thread counts its allocations
bool &countingAllocations() {
    thread_local bool on = false;
    return on;
}
} // namespace

// Kept out of line (gnu::noinline), as in the thread-pool tests: inlined, gcc pairs the malloc of
// operator new with operator delete and warns of a mismatched pair.
[[gnu::noinline]] void *operator new(std::size_t size) {
    if(countingAllocations()) {
        ++allocationsCounted();
    }
    // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
    if(void *p = std::malloc(size == 0 ? 1 : size)) {
        return p;
    }
    throw std::bad_alloc();
}
[[gnu::noinline]] void operator delete(void *p) noexcept {
    std::free(p); // NOLINT(cppcoreguidelines-no-malloc)
}
[[gnu::noinline]] void operator delete(void *p, [[maybe_unused]] std::size_t size) noexcept {
    std::free(p); // NOLINT(cppcoreguidelines-no-malloc)
}

namespace {
/** @brief The allocations made while reading @p n floating-point values from a JSON archive
 *  @param n The number of values @return The number of allocations */
template <typename fp_type>
std::size_t allocationsToRead(std::size_t n) {
    const std::vector<fp_type> written(n, fp_type(0.25));
    GJsonOArchive oa;
    oa & written;
    GJsonIArchive ia(oa.str());
    std::vector<fp_type> values;

    const std::size_t before = allocationsCounted();
    countingAllocations() = true;
    ia & values;
    countingAllocations() = false;
    const std::size_t made = allocationsCounted() - before;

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
        ar &Gem::Weft::make_nvp("v", v);
    }
};

/** @brief Floating-point values of every kind, and an object and an array under long keys */
struct FpSet {
    std::vector<double> doubles;
    std::vector<float> floats;
    FpInner aNestedObjectWithALongKey;
    std::vector<FpInner> aNestedArrayWithALongKey;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::make_nvp("doubles", doubles);
        ar &Gem::Weft::make_nvp("floats", floats);
        ar &Gem::Weft::make_nvp("aNestedObjectWithALongKey", aNestedObjectWithALongKey);
        ar &Gem::Weft::make_nvp("aNestedArrayWithALongKey", aNestedArrayWithALongKey);
    }
};

/** @brief An object that holds an integer, which the JSON tree stores without the heap */
struct IntInner {
    std::int64_t v = 0;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::make_nvp("v", v);
    }
};

/** @brief The allocations made while writing @p values (a container of objects) @param values
 *  The values @return The number of allocations */
template <typename values_type>
std::size_t allocationsToWrite(const values_type &values) {
    GJsonOArchive oa;

    const std::size_t before = allocationsCounted();
    countingAllocations() = true;
    oa & values;
    countingAllocations() = false;
    return allocationsCounted() - before;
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
    set.aNestedObjectWithALongKey.v = 2.5;
    set.aNestedArrayWithALongKey = {FpInner{.v = 1e-5}, FpInner{.v = -7.25}};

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
    // long double: it is compared with std::to_chars rather than with a fixed text
    for(const long double x :
        {0.1L,
         -0.0L,
         1.0L / 3.0L,
         std::numeric_limits<long double>::max(),
         std::numeric_limits<long double>::denorm_min(),
         std::numeric_limits<long double>::infinity()}) {
        std::array<char, 64> buf{};
        const auto r =
            std::to_chars(buf.data(), buf.data() + buf.size(), x, std::chars_format::hex);
        GJsonOArchive ld;
        ld & x;
        CHECK(ld.str() == "\"" + std::string(buf.data(), r.ptr) + "\"");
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
        ar &Gem::Weft::make_nvp("v", v);
    }
};

/** @brief An object whose member name needs the heap in a std::string */
struct LongKeyInner {
    std::int64_t v = 0;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned) {
        ar &Gem::Weft::make_nvp("aMemberNameLongerThanTheSmallStringBuffer", v);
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
