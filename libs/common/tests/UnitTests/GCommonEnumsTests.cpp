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
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "common/GCommonEnums.hpp"
#include "common/record/GRecordTypes.hpp"
#include "common/testing/GStandardTests.hpp"

using namespace Gem::Common;
using Gem::Common::Testing::checkEnumNames;

// Generic helper: stream the enum out, parse the integral form back in and
// expect bit-for-bit equality. The integral-only round-trip mirrors the
// stream-based string<->enum conversion all callers go through (Gem::Common::fromString<>).
template <class E>
E roundTripInt(E in) {
    std::ostringstream oss;
    oss << std::to_underlying(in); // numeric form, matches operator<< overloads
    std::istringstream iss(oss.str());
    // out is only the target that operator>> sets; its start value is not used
    E out{}; // NOLINT(bugprone-invalid-enum-default-initialization)
    iss >> out;
    return out;
}

TEST_CASE("ENUMBASETYPE: aliases std::uint16_t", "[common][enums]") {
    static_assert(std::is_same_v<ENUMBASETYPE, std::uint16_t>);
}

// ---------------------------------------------------------------------------
// SortOrder / LogType / serializationMode / expectation:
// numeric round-trip is the contract.

TEST_CASE("SortOrder: numeric round-trip preserves value", "[common][enums]") {
    CHECK(roundTripInt(SortOrder::LOWER_IS_BETTER) == SortOrder::LOWER_IS_BETTER);
    CHECK(roundTripInt(SortOrder::HIGHER_IS_BETTER) == SortOrder::HIGHER_IS_BETTER);
}

TEST_CASE("LogType: numeric round-trip preserves value", "[common][enums]") {
    for(auto l :
        {LogType::ERROR_REPORT,
         LogType::TERMINATION,
         LogType::WARNING,
         LogType::LOGGING,
         LogType::FILE,
         LogType::STDOUT,
         LogType::STDERR}) {
        CHECK(roundTripInt(l) == l);
    }
}

TEST_CASE("serializationMode: numeric round-trip preserves value", "[common][enums]") {
    for(auto m : {SerializationMode::BINARY, SerializationMode::JSON}) {
        CHECK(roundTripInt(m) == m);
    }
}

TEST_CASE("expectation: numeric round-trip preserves value", "[common][enums]") {
    for(auto e : {Expectation::EQUALITY, Expectation::FP_SIMILARITY, Expectation::INEQUALITY}) {
        CHECK(roundTripInt(e) == e);
    }
}

// ---------------------------------------------------------------------------
// The names of the enums (gem_enum_names()): every name is pinned, since files, scripts and the
// manual quote them, and each name leads back to its value.

TEST_CASE("enum names: common's enums", "[common][enums][names]") {
    checkEnumNames<SerializationMode>(
        {{SerializationMode::BINARY, "BINARY"}, {SerializationMode::JSON, "JSON"}}
    );
    checkEnumNames<LogType>(
        {{LogType::ERROR_REPORT, "ERROR_REPORT"},
         {LogType::TERMINATION, "TERMINATION"},
         {LogType::WARNING, "WARNING"},
         {LogType::LOGGING, "LOGGING"},
         {LogType::FILE, "FILE"},
         {LogType::STDOUT, "STDOUT"},
         {LogType::STDERR, "STDERR"},
         {LogType::EXIT, "EXIT"}}
    );
    checkEnumNames<Expectation>(
        {{Expectation::EQUALITY, "EQUALITY"},
         {Expectation::FP_SIMILARITY, "FP_SIMILARITY"},
         {Expectation::INEQUALITY, "INEQUALITY"}}
    );
    using Record::ColumnType;
    checkEnumNames<ColumnType>(
        {{ColumnType::INTEGER, "INTEGER"},
         {ColumnType::UNSIGNED, "UNSIGNED"},
         {ColumnType::FLOATING, "FLOATING"},
         {ColumnType::BOOLEAN, "BOOLEAN"},
         {ColumnType::TEXT, "TEXT"},
         {ColumnType::TIMESTAMP, "TIMESTAMP"}}
    );
    CHECK(enumNameList<SerializationMode>() == "BINARY or JSON");
}

TEST_CASE("enum names: a name is read at compile time", "[common][enums][names]") {
    static_assert(enumName(SerializationMode::JSON) == "JSON");
    static_assert(enumFromName<LogType>("WARNING") == LogType::WARNING);
    SUCCEED();
}

TEST_CASE(
    "enum names: an unknown name is refused; an unknown value is named as such",
    "[common][enums][names]"
) {
    CHECK_FALSE(enumFromName<SerializationMode>("GEM_XML").has_value());
    CHECK_FALSE(enumFromName<SerializationMode>("gem_binary").has_value()); // spelled exactly
    CHECK_FALSE(enumFromName<SerializationMode>("").has_value());
    // A number that is none of the values prints as itself, without an exception
    // Not noexcept: the text for a value without a name is built, which allocates
    static_assert(not noexcept(enumName(SerializationMode::BINARY)));
    CHECK(enumName(static_cast<SerializationMode>(99)) == "<invalid value 99>");
}

namespace {
/** @brief An enum whose name table names a value twice */
enum class ThreeValues : std::uint8_t {
    A,
    B,
    C
};
constexpr auto gem_enum_names(ThreeValues) {
    return std::to_array<std::pair<ThreeValues, std::string_view>>(
        {{ThreeValues::A, "A"}, {ThreeValues::B, "B"}, {ThreeValues::A, "C"}}
    );
}
/** @brief An enum whose name table uses a name twice */
enum class TwoValues : std::uint8_t {
    A,
    B
};
constexpr auto gem_enum_names(TwoValues) {
    return std::to_array<std::pair<TwoValues, std::string_view>>(
        {{TwoValues::A, "X"}, {TwoValues::B, "X"}}
    );
}
} // namespace

TEST_CASE("enum names: an ambiguous table is found at compile time", "[common][enums][names]") {
    // enumName() and enumFromName() assert this; a table like these two does not compile with them
    static_assert(not enumNamesAreComplete<ThreeValues>());
    static_assert(not enumNamesAreComplete<TwoValues>());
    static_assert(enumNamesAreComplete<SerializationMode>());
    SUCCEED();
}

// ---------------------------------------------------------------------------
// Every enum that has operator<< / operator>> defined for stream interop should
// round-trip through a string both directions via those operators (the pattern
// the config parser / serialization use through Gem::Common::fromString<T>).

TEST_CASE("enum stream operators: round-trip through string<->enum", "[common][enums][streaming]") {
    auto const check = [](auto in) {
        std::ostringstream os;
        os << in;
        std::istringstream is(os.str());
        // out is only the target that operator>> sets; its start value is not used
        std::decay_t<decltype(in)> out{}; // NOLINT(bugprone-invalid-enum-default-initialization)
        is >> out;
        CHECK(out == in);
    };

    check(SortOrder::HIGHER_IS_BETTER);
    check(LogType::WARNING);
    check(SerializationMode::JSON);
    check(Expectation::FP_SIMILARITY);
}

// ---------------------------------------------------------------------------
// An enum of a user's namespace that names itself with gem_enum_names() alone, in its own
// namespace: the collection finds the table by argument-dependent lookup, and the table is its
// value range.

namespace UserProblem {
/** @brief An enum of a user's own namespace, with values that do not start at 0 */
enum class Shape : std::uint8_t {
    SQUARE = 2,
    CIRCLE = 5
};
constexpr auto gem_enum_names(Shape) {
    return std::to_array<std::pair<Shape, std::string_view>>(
        {{Shape::SQUARE, "SQUARE"}, {Shape::CIRCLE, "CIRCLE"}}
    );
}
} // namespace UserProblem

TEST_CASE(
    "enum names: an enum of a user's namespace is named by its gem_enum_names() alone",
    "[common][enums][names][streaming]"
) {
    using UserProblem::Shape;
    static_assert(named_enum<Shape>);
    static_assert(not named_enum<std::uint8_t>);
    checkEnumNames<Shape>({{Shape::SQUARE, "SQUARE"}, {Shape::CIRCLE, "CIRCLE"}});
    CHECK(enumNameList<Shape>() == "SQUARE or CIRCLE");
    CHECK(numericEnumValueList<Shape>() == "2 or 5");

    // It streams as its number and is read back from it
    std::ostringstream os;
    os << Shape::CIRCLE;
    CHECK(os.str() == "5");
    std::istringstream is("2");
    Shape read = Shape::CIRCLE;
    CHECK(static_cast<bool>(is >> read));
    CHECK(read == Shape::SQUARE);

    // A number outside its table fails the stream and leaves the value unchanged
    for(std::string_view const outside : {"0", "3", "6", "-1"}) {
        INFO(outside);
        std::istringstream refused{std::string(outside)};
        Shape unchanged = Shape::CIRCLE;
        CHECK_FALSE(static_cast<bool>(refused >> unchanged));
        CHECK(unchanged == Shape::CIRCLE);
    }
}
