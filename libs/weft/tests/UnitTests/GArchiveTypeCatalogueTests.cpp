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

// Every value shape the archives handle (the catalogue in GArchive.hpp), written and read back by
// every archive format Weft has, and compared for equality: one table, so that a shape one format
// handles and the other does not cannot go unnoticed.

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <bit>
#include <bitset>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <forward_list>
#include <functional>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "weft/GArchive.hpp"
#include "weft/GArchivePolymorphic.hpp"
#include "weft/GBinaryArchive.hpp"
#include "weft/GJsonArchive.hpp"
#include "weft/GTemplateInstance.hpp"

#include "GArchiveRoundTrip.hpp"

using namespace Gem::Weft;
using Gem::Weft::Tests::roundTrip;

namespace {

/// The binary archive pair
struct BinaryFormat {
    using oarchive = GBinaryOArchive;
    using iarchive = GBinaryIArchive;
};

/// The JSON archive pair
struct JsonFormat {
    using oarchive = GJsonOArchive;
    using iarchive = GJsonIArchive;
};

/// Writes @p in with the format @p F, reads it back and checks that it is equal
template <typename F, typename T>
void checkSame(const T &in) {
    CHECK(roundTrip<typename F::oarchive, typename F::iarchive>(in) == in);
}

/// The smallest and the largest value of the integer type @p T, and one between
template <typename F, typename T>
void checkIntegerRange() {
    checkSame<F>(std::numeric_limits<T>::min());
    checkSame<F>(std::numeric_limits<T>::max());
    checkSame<F>(static_cast<T>(std::numeric_limits<T>::max() / 3));
}

/// The bits of a floating-point value, so that -0.0 and NaN compare as what they are
template <typename T>
auto bitsOf(T v) {
    if constexpr(sizeof(T) == 4) {
        return std::bit_cast<std::uint32_t>(v);
    }
    else {
        return std::bit_cast<std::uint64_t>(v);
    }
}

/// Floating-point values that only a bit-exact codec keeps: extremes, -0, infinities and NaN
template <typename F, typename T>
void checkFloatingPoint() {
    for(const T v :
        {T{0},
         -T{0},
         T{1} / T{3},
         std::numeric_limits<T>::min(),
         std::numeric_limits<T>::max(),
         std::numeric_limits<T>::lowest(),
         std::numeric_limits<T>::denorm_min(),
         std::numeric_limits<T>::epsilon(),
         std::numeric_limits<T>::infinity(),
         -std::numeric_limits<T>::infinity()}) {
        const T back = roundTrip<typename F::oarchive, typename F::iarchive>(v);
        if constexpr(sizeof(T) <= 8) {
            CHECK(bitsOf(back) == bitsOf(v));
        }
        else {
            CHECK(back == v);
            CHECK(std::signbit(back) == std::signbit(v));
        }
    }
    CHECK(
        std::isnan(
            roundTrip<typename F::oarchive, typename F::iarchive>(
                std::numeric_limits<T>::quiet_NaN()
            )
        )
    );
}

enum class ScopedSigned : std::int16_t {
    LOW = -300,
    NONE = 0,
    HIGH = 300
};

// NOLINTNEXTLINE(cppcoreguidelines-use-enum-class): an unscoped enumeration is a shape of its own
enum Unscoped : std::uint8_t {
    UNSCOPED_ZERO = 0,
    UNSCOPED_LAST = 255
};

/// A class with a public serialize member
struct PublicMember {
    std::int32_t a = 0;
    std::string b;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &makeNvp("a", a);
        ar &makeNvp("b", b);
    }
    bool operator==(const PublicMember &) const = default;
    auto operator<=>(const PublicMember &) const = default;
};

/// A class whose serialize is private and reached through Weft::GAccess
class GPrivateMember {
public:
    GPrivateMember() = default;
    explicit GPrivateMember(double v)
      : v_(v) {
    }
    bool operator==(const GPrivateMember &) const = default;

private:
    friend struct Gem::Weft::GAccess;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &makeNvp("v", v_);
    }
    double v_ = 0.0;
};

/// A class without a serialize member, written by a free function found by ADL
struct FreeFunction {
    std::vector<std::int64_t> values;
    bool operator==(const FreeFunction &) const = default;
};

template <typename archive_type>
void gem_archive_serialize(archive_type &ar, FreeFunction &f) {
    ar &makeNvp("values", f.values);
}

/**
 * A class whose default constructor is private and reached through Weft::GAccess, which a pointer
 * to it uses to build the object it reads
 */
class GPrivateConstructor {
public:
    explicit GPrivateConstructor(std::int32_t v)
      : v_(v) {
    }
    bool operator==(const GPrivateConstructor &) const = default;

private:
    friend struct Gem::Weft::GAccess;
    GPrivateConstructor() = default;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &makeNvp("v", v_);
    }
    std::int32_t v_ = 0;
};

/**
 * A base class, written inline (baseObject) by one derived class and nested (namedBase) by
 * another
 */
struct Base {
    std::int32_t base_value = 0;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &makeNvp("value", base_value);
    }
    bool operator==(const Base &) const = default;
};

struct InlineBase : Base {
    std::string extra;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &baseObject<Base>(*this);
        ar &makeNvp("extra", extra);
    }
    bool operator==(const InlineBase &) const = default;
};

struct NestedBase : Base {
    std::int32_t value = 0; ///< The same key as the base's: namedBase keeps the two apart
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &namedBase<Base>("Base", *this);
        ar &makeNvp("value", value);
    }
    bool operator==(const NestedBase &) const = default;
};

/// A class holding caller-sized raw ranges (makeArray, makeBinary), the count written by itself
struct RawRanges {
    std::vector<double> numbers;
    std::vector<unsigned char> bytes;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        std::uint64_t n_numbers = numbers.size();
        std::uint64_t n_bytes = bytes.size();
        ar &makeNvp("n_numbers", n_numbers);
        ar &makeNvp("n_bytes", n_bytes);
        numbers.resize(n_numbers);
        bytes.resize(n_bytes);
        ar.member("numbers");
        ar &makeArray(numbers.data(), numbers.size());
        ar.member("bytes");
        ar &makeBinary(bytes.data(), bytes.size());
    }
    bool operator==(const RawRanges &) const = default;
};

/// A polymorphic hierarchy: pointers to its root are written with the tag of their dynamic type
struct Shape {
    using gemfony_common_root_t = Shape;
    virtual ~Shape() = default;
    [[nodiscard]] virtual bool same(const Shape &other) const = 0;
};

struct Circle : Shape {
    double radius = 0.0;
    [[nodiscard]] bool same(const Shape &other) const override {
        const auto *c = dynamic_cast<const Circle *>(&other);
        return c != nullptr && c->radius == radius;
    }
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &makeNvp("radius", radius);
    }
};

struct Polygon : Shape {
    std::vector<std::pair<double, double>> corners;
    [[nodiscard]] bool same(const Shape &other) const override {
        const auto *p = dynamic_cast<const Polygon *>(&other);
        return p != nullptr && p->corners == corners;
    }
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &makeNvp("corners", corners);
    }
};

/**
 * A polymorphic class outside any hierarchy that is final: no derived object can stand behind a
 * pointer to it, so the pointer is written inline by value like one to a non-polymorphic class
 */
struct FinalWithVirtual final {
    std::int32_t value = 0;
    virtual ~FinalWithVirtual() = default;
    FinalWithVirtual() = default;
    explicit FinalWithVirtual(std::int32_t v)
      : value(v) {
    }
    FinalWithVirtual(const FinalWithVirtual &) = default;
    FinalWithVirtual(FinalWithVirtual &&) = default;
    FinalWithVirtual &operator=(const FinalWithVirtual &) = default;
    FinalWithVirtual &operator=(FinalWithVirtual &&) = default;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &makeNvp("value", value);
    }
    bool operator==(const FinalWithVirtual &) const = default;
};

/// Whether two pointers are both empty or point to equal objects
template <typename P>
bool samePointee(const P &a, const P &b) {
    if(!a || !b) {
        return !a && !b;
    }
    if constexpr(requires { a->same(*b); }) {
        return a->same(*b);
    }
    else {
        return *a == *b;
    }
}

/// An enumeration whose underlying type is bool
enum class YesNo : bool {
    NO = false,
    YES = true
};

/// A class without state: it takes no bytes in the binary archive
struct Stateless {
    template <typename archive_type>
    void serialize(archive_type & /*ar*/, unsigned /*version*/) { /* nothing */
    }
    bool operator==(const Stateless &) const = default;
};

/// A chain of nested objects, with an array in each
struct Chain {
    std::vector<double> values{1.5};
    std::unique_ptr<Chain> next;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &makeNvp("values", values);
        ar &makeNvp("next", next);
    }
    [[nodiscard]] std::size_t length() const {
        std::size_t n = 0;
        for(const Chain *c = this; c != nullptr; c = c->next.get()) {
            ++n;
        }
        return n;
    }
};

/// A class derived from a container, which is archived as a class and not as the container
struct DerivedVector : std::vector<int> {};

} // namespace

TEST_CASE(
    "Archives: a type is taken for the shape it is and for no similar one",
    "[weft][archive][catalogue]"
) {
    using namespace Gem::Weft::Detail;
    using Gem::Weft::InstanceOf;
    using Gem::Weft::is_std_array_v;

    STATIC_REQUIRE(InstanceOf<std::pair<int, bool>, std::pair>);
    STATIC_REQUIRE(InstanceOf<std::shared_ptr<int>, std::unique_ptr, std::shared_ptr>);
    STATIC_REQUIRE_FALSE(InstanceOf<std::weak_ptr<int>, std::unique_ptr, std::shared_ptr>);
    STATIC_REQUIRE_FALSE(InstanceOf<const std::optional<int>, std::optional>);
    STATIC_REQUIRE_FALSE(InstanceOf<DerivedVector, std::vector>);

    STATIC_REQUIRE(MapContainer<std::map<int, int, std::greater<>>>);
    STATIC_REQUIRE_FALSE(MapContainer<std::set<int>>);
    STATIC_REQUIRE(SequenceContainer<std::set<int, std::greater<>>>);
    STATIC_REQUIRE_FALSE(SequenceContainer<std::string>);
    STATIC_REQUIRE_FALSE(SequenceContainer<std::forward_list<int>>);
    STATIC_REQUIRE_FALSE(SequenceContainer<std::array<int, 2>>);
    STATIC_REQUIRE_FALSE(SequenceContainer<std::map<int, int>>);

    STATIC_REQUIRE(NumberVector<std::vector<double>>);
    STATIC_REQUIRE_FALSE(NumberVector<std::vector<bool>>);
    STATIC_REQUIRE_FALSE(NumberVector<std::vector<std::string>>);
    STATIC_REQUIRE_FALSE(NumberVector<std::list<double>>);
}

GEM_REGISTER_ARCHIVABLE(Circle)
GEM_REGISTER_ARCHIVABLE(Polygon)

// ---------------------------------------------------------------------------

TEMPLATE_TEST_CASE(
    "Weft type catalogue: every integer type at its limits",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    checkSame<TestType>(true);
    checkSame<TestType>(false);
    checkIntegerRange<TestType, char>();
    checkIntegerRange<TestType, signed char>();
    checkIntegerRange<TestType, unsigned char>();
    checkIntegerRange<TestType, short>();
    checkIntegerRange<TestType, unsigned short>();
    checkIntegerRange<TestType, int>();
    checkIntegerRange<TestType, unsigned int>();
    checkIntegerRange<TestType, long>();
    checkIntegerRange<TestType, unsigned long>();
    checkIntegerRange<TestType, long long>();
    checkIntegerRange<TestType, unsigned long long>();
    checkIntegerRange<TestType, wchar_t>();
    checkIntegerRange<TestType, char8_t>();
    checkIntegerRange<TestType, char16_t>();
    checkIntegerRange<TestType, char32_t>();
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: enumerations keep their underlying value",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    checkSame<TestType>(ScopedSigned::LOW);
    checkSame<TestType>(ScopedSigned::HIGH);
    checkSame<TestType>(UNSCOPED_ZERO);
    checkSame<TestType>(UNSCOPED_LAST);
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: float and double and long double bit-exactly",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    checkFloatingPoint<TestType, float>();
    checkFloatingPoint<TestType, double>();
    checkFloatingPoint<TestType, long double>();
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: strings and paths",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    checkSame<TestType>(std::string{});
    checkSame<TestType>(std::string("a\0b", 3));
    checkSame<TestType>(std::string("\xc3\xa4\xe2\x82\xac \"quoted\" \\ \n\t"));
    checkSame<TestType>(std::string(1000, 'x'));
    checkSame<TestType>(std::filesystem::path{});
    checkSame<TestType>(std::filesystem::path{"relative/dir/file.json"});
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: atomics keep their held value",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    typename TestType::oarchive oa;
    const std::atomic<std::int64_t> i{-1234567890123};
    const std::atomic<double> d{0.1};
    const std::atomic<bool> b{true};
    oa.begin_object();
    oa &makeNvp("i", i);
    oa &makeNvp("d", d);
    oa &makeNvp("b", b);
    oa.end_object();
    const std::string saved = oa.str();

    typename TestType::iarchive ia(saved);
    std::atomic<std::int64_t> i_back{0};
    std::atomic<double> d_back{0.0};
    std::atomic<bool> b_back{false};
    ia.enter_object();
    ia &makeNvp("i", i_back);
    ia &makeNvp("d", d_back);
    ia &makeNvp("b", b_back);
    ia.leave_object();
    CHECK(i_back.load() == i.load());
    CHECK(d_back.load() == d.load());
    CHECK(b_back.load() == b.load());
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: durations and complex numbers and bitsets",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    checkSame<TestType>(std::chrono::nanoseconds(std::numeric_limits<std::int64_t>::min()));
    checkSame<TestType>(std::chrono::duration<float, std::milli>(2.5f));
    checkSame<TestType>(std::chrono::duration<double>(123.5));
    checkSame<TestType>(std::complex<float>(-1.5f, 0.25f));
    checkSame<TestType>(std::complex<double>(1e300, -1e-300));
    checkSame<TestType>(std::complex<long double>(1.0L / 3.0L, -2.0L));
    checkSame<TestType>(std::bitset<1>(1));
    checkSame<TestType>(
        std::bitset<70>("1000000000000000000000000000000000000000000000000000000000000000000001")
    );
    checkSame<TestType>(std::bitset<16>{});
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: pairs and tuples and arrays and optionals and variants",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    checkSame<TestType>(std::pair<std::string, std::int8_t>{"p", -1});
    checkSame<TestType>(std::tuple<>{});
    checkSame<TestType>(std::tuple<bool, std::uint16_t, std::string>{true, 65535, "t"});
    checkSame<TestType>(std::array<std::int32_t, 0>{});
    checkSame<TestType>(std::array<std::string, 3>{"a", "", "c"});
    checkSame<TestType>(std::optional<std::optional<int>>{});
    checkSame<TestType>(std::optional<std::optional<int>>{std::optional<int>{}});
    checkSame<TestType>(std::optional<std::optional<int>>{std::optional<int>{5}});

    using V = std::variant<std::monostate, std::int32_t, std::string, std::vector<double>>;
    checkSame<TestType>(V{});
    checkSame<TestType>(V{std::int32_t{-9}});
    checkSame<TestType>(V{std::string{"alt"}});
    checkSame<TestType>(V{std::vector<double>{1.0, 2.0}});
    checkSame<TestType>(std::variant<std::monostate>{});
    checkSame<TestType>(
        std::variant<std::optional<V>, V>{std::in_place_index<1>, V{std::int32_t{4}}}
    );
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: every sequence container",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    checkSame<TestType>(std::vector<std::int32_t>{});
    checkSame<TestType>(std::vector<std::vector<std::string>>{{"a"}, {}, {"b", "c"}});
    checkSame<TestType>(std::vector<bool>{});
    checkSame<TestType>(std::vector<bool>{true});
    std::vector<bool> many_bits(65, false);
    many_bits[0] = true;
    many_bits[64] = true;
    checkSame<TestType>(many_bits);
    checkSame<TestType>(std::deque<double>{-0.5, 0.5});
    checkSame<TestType>(std::list<std::string>{"x", "y"});
    checkSame<TestType>(std::forward_list<std::int16_t>{3, 2, 1});
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: every set and map container",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    checkSame<TestType>(std::set<std::string>{"b", "a"});
    checkSame<TestType>(std::multiset<std::int32_t>{1, 1, 2});
    checkSame<TestType>(std::unordered_set<std::int32_t>{4, 5, 6});
    checkSame<TestType>(std::unordered_multiset<std::string>{"d", "d", "e"});
    checkSame<TestType>(std::map<std::int32_t, std::vector<std::int32_t>>{{1, {1}}, {2, {}}});
    checkSame<TestType>(std::multimap<std::string, std::int32_t>{{"k", 1}, {"k", 2}});
    checkSame<TestType>(std::unordered_map<std::string, double>{{"x", 1.0}, {"y", -1.0}});
    checkSame<TestType>(std::unordered_multimap<std::int32_t, std::string>{{1, "a"}, {1, "b"}});
    // A class as the key of a map
    checkSame<TestType>(std::map<PublicMember, std::int32_t>{{{1, "one"}, 1}, {{2, "two"}, 2}});
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: classes by member or private member or free function and with bases",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    checkSame<TestType>(PublicMember{-5, "public"});
    checkSame<TestType>(GPrivateMember{2.5});
    checkSame<TestType>(FreeFunction{{1, -2, 3}});
    checkSame<TestType>(std::vector<FreeFunction>{{{1}}, {}, {{-2, 3}}});
    InlineBase inline_base;
    inline_base.base_value = 7;
    inline_base.extra = "inline";
    checkSame<TestType>(inline_base);
    NestedBase nested;
    nested.base_value = 8;
    nested.value = 9;
    checkSame<TestType>(nested);
    checkSame<TestType>(std::vector<GPrivateMember>{GPrivateMember{1.0}, GPrivateMember{2.0}});
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: caller-sized raw ranges empty and filled",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    checkSame<TestType>(RawRanges{});
    checkSame<TestType>(RawRanges{{1.5, -2.5}, {0x00, 0x7f, 0x80, 0xff}});
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: owning pointers concrete or polymorphic and empty or engaged",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    using O = TestType::oarchive;
    using I = TestType::iarchive;

    const auto check_pointer = [](const auto &in) { CHECK(samePointee(roundTrip<O, I>(in), in)); };
    check_pointer(std::unique_ptr<PublicMember>{});
    check_pointer(std::make_unique<PublicMember>(PublicMember{1, "u"}));
    check_pointer(std::shared_ptr<PublicMember>{});
    check_pointer(std::make_shared<PublicMember>(PublicMember{2, "s"}));
    check_pointer(std::unique_ptr<Shape>{});
    check_pointer(std::shared_ptr<Shape>{});
    check_pointer(std::make_unique<GPrivateConstructor>(-5));
    check_pointer(std::make_shared<GPrivateConstructor>(77));
    check_pointer(std::make_unique<FinalWithVirtual>(-3));
    check_pointer(std::make_shared<FinalWithVirtual>(4));

    auto circle = std::make_unique<Circle>();
    circle->radius = 1.25;
    const auto polygon = std::make_shared<Polygon>();
    polygon->corners = {{0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}};
    check_pointer(std::unique_ptr<Shape>(std::move(circle)));
    check_pointer(std::shared_ptr<Shape>(polygon));
    // A pointer to a derived type of the hierarchy, not to its root
    check_pointer(polygon);

    // A container of polymorphic pointers, an empty one among them
    std::vector<std::unique_ptr<Shape>> shapes;
    shapes.push_back(std::make_unique<Circle>());
    shapes.push_back(nullptr);
    shapes.push_back(std::make_unique<Polygon>());
    const auto back = roundTrip<O, I>(shapes);
    REQUIRE(back.size() == shapes.size());
    for(std::size_t i = 0; i < shapes.size(); ++i) {
        CHECK(samePointee(back[i], shapes[i]));
    }
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: the stream operators are the same as operator&",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    const std::map<std::string, std::int32_t> in{{"a", 1}};
    typename TestType::oarchive by_ampersand;
    by_ampersand & in;
    typename TestType::oarchive by_stream;
    by_stream << in;
    CHECK(by_stream.str() == by_ampersand.str());

    const std::string saved = by_stream.str();
    typename TestType::iarchive ia(saved);
    std::map<std::string, std::int32_t> back;
    ia >> back;
    CHECK(back == in);
}

TEST_CASE(
    "Weft type catalogue: a binary archive written behind a prefix and taken out",
    "[weft][archive][catalogue]"
) {
    // A frame head written before the archive ends up in the same buffer; take() moves it out
    GBinaryOArchive oa(std::string("HEAD"));
    oa &std::string("payload");
    const std::string bytes = oa.take();
    CHECK(oa.str().empty());
    REQUIRE(bytes.starts_with("HEAD"));
    GBinaryIArchive ia(std::string_view(bytes).substr(4));
    std::string back;
    ia & back;
    CHECK(back == "payload");
    CHECK(ia.exhausted());
}

TEST_CASE(
    "Weft type catalogue: a JSON archive read from a parsed tree",
    "[weft][archive][catalogue]"
) {
    GJsonOArchive oa;
    const PublicMember in{3, "tree"};
    oa & in;
    GJsonIArchive ia(oa.value());
    PublicMember back;
    ia & back;
    CHECK(back == in);
}

/******************************************************************************/
// A codec that offers no put_array() / get_array() of its own: the defaults of the dispatch bases
// hand a vector of numbers to its scalar hooks one element at a time, so a codec written before the
// hooks existed keeps working.

namespace {
/** A saving codec with only the required hooks; it records the numbers it is given */
class GRecordingOArchive : public Gem::Weft::GOArchiveT<GRecordingOArchive> {
public:
    std::vector<double> numbers; ///< The numbers in the order the hooks received them
    std::size_t sequences = 0;   ///< The number of begin_seq() calls
    std::size_t elements = 0;    ///< The number of begin_elem() calls

    void put_bool(bool b) {
        numbers.push_back(b ? 1. : 0.);
    }
    template <typename int_type>
    void put_scalar(int_type v) {
        numbers.push_back(static_cast<double>(v));
    }
    template <typename float_type>
    void put_fp(float_type v) {
        numbers.push_back(static_cast<double>(v));
    }
    void put_string(std::string_view /* s */) {
    }
    void begin_object() {
    }
    void end_object() {
    }
    void member(const char * /* name */) {
    }
    void begin_seq(std::size_t n) {
        ++sequences;
        numbers.push_back(static_cast<double>(n));
    }
    void end_seq() {
    }
    void begin_elem() {
        ++elements;
    }
    void end_elem() {
    }
};

/** A loading codec with only the required hooks; it hands out the numbers it holds, in order */
class GReplayingIArchive : public Gem::Weft::GIArchiveT<GReplayingIArchive> {
public:
    /** @brief Replays @p numbers @param numbers The numbers to hand out */
    explicit GReplayingIArchive(std::vector<double> numbers)
      : numbers_(std::move(numbers)) {
    }

    void get_bool(bool &b) {
        b = next() != 0.;
    }
    template <typename int_type>
    void get_scalar(int_type &v) {
        v = static_cast<int_type>(next());
    }
    template <typename float_type>
    void get_fp(float_type &v) {
        v = static_cast<float_type>(next());
    }
    void get_string(std::string &s) {
        s.clear();
    }
    void enter_object() {
    }
    void leave_object() {
    }
    void member(const char * /* name */) {
    }
    std::size_t begin_seq() {
        return static_cast<std::size_t>(next());
    }
    void end_seq() {
    }
    void begin_elem() {
    }
    void end_elem() {
    }

private:
    double next() {
        return numbers_.at(pos_++);
    }
    std::vector<double> numbers_;
    std::size_t pos_ = 0;
};
} // namespace

TEST_CASE(
    "Weft codec without array hooks: a vector of numbers goes through its scalar hooks",
    "[weft][archive]"
) {
    GRecordingOArchive oa;
    const std::vector<std::int32_t> ints{4, -5, 6};
    oa & ints;
    CHECK(oa.numbers == std::vector<double>{3., 4., -5., 6.});
    CHECK(oa.sequences == 1);
    CHECK(oa.elements == 3);

    GReplayingIArchive ia(oa.numbers);
    std::vector<std::int32_t> back{9};
    ia & back;
    CHECK(back == ints);
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: an enumeration over bool and a variant that holds a type twice",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    checkSame<TestType>(YesNo::NO);
    checkSame<TestType>(YesNo::YES);
    // The alternative is stored by its index, so two of one type stay apart
    using V = std::variant<int, std::string, int>;
    checkSame<TestType>(V{std::in_place_index<0>, 3});
    checkSame<TestType>(V{std::in_place_index<2>, 3});
}

TEMPLATE_TEST_CASE(
    "Weft type catalogue: a value nested as deep as it can be written can be read",
    "[weft][archive][catalogue]",
    BinaryFormat,
    JsonFormat
) {
    // An archive nobody can read back must not come into being: at every depth around the limit
    // either the writer refuses the value or the reader returns it
    std::size_t refused = 0;
    std::size_t read = 0;
    for(std::size_t length = 500; length <= 530; ++length) {
        Chain chain;
        Chain *last = &chain;
        for(std::size_t i = 1; i < length; ++i) {
            last->next = std::make_unique<Chain>();
            last = last->next.get();
        }
        typename TestType::oarchive oa;
        try {
            oa & chain;
        }
        catch(const GWeftException &) {
            ++refused;
            continue;
        }
        const std::string saved = oa.str();
        typename TestType::iarchive ia(saved);
        Chain back;
        REQUIRE_NOTHROW(ia & back);
        CHECK(back.length() == length);
        ++read;
    }
    CHECK(refused > 0);
    CHECK(read > 0);
}

TEST_CASE(
    "Weft type catalogue: elements that take no bytes are read up to a fixed number",
    "[weft][archive][catalogue]"
) {
    checkSame<BinaryFormat>(std::vector<Stateless>(1000));
    checkSame<JsonFormat>(std::vector<Stateless>(1000));
    checkSame<BinaryFormat>(std::list<std::monostate>(1000));

    // The writer refuses what the reader refuses
    const std::vector<Stateless> too_many(Detail::MAX_EMPTY_ELEMENTS + 1);
    GBinaryOArchive oa;
    CHECK_THROWS_AS(oa & too_many, GWeftException);
}
