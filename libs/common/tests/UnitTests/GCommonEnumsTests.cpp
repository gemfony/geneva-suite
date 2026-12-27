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

/**
 * @file
 * @brief The tests of common's enums and of the name tables of all enums (gem_enum_names()). The
 * cases pin the numeric stream form (the form in configuration files), every name of common's enums
 * (files, scripts and the manual quote them), that an unknown name or value is refused, and that an
 * ambiguous table does not compile. A red means a configuration value or a name in a file is read
 * as another value or not at all.
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "common/GCommonEnums.hpp"
#include "common/GWaitEnd.hpp"
#include "common/record/GRecordTypes.hpp"
#include "common/testing/GStandardTests.hpp"

using namespace Gem::Common;
using Gem::Common::Testing::checkEnumNames;

// Every value of an enum's name table goes out through operator<< and back in through operator>>.
// The target starts from another value of the enum, so that an operator>> that fails and leaves it
// untouched cannot pass for the value 0, and the stream must be good afterwards.
template <class E>
void checkStreamRoundTrips() {
    INFO("Tested enum: " << Gem::Common::typeName<E>());
    auto const &values = Gem::Common::Detail::enum_values_v<E>;
    REQUIRE(values.size() >= 2);
    for(E const in : values) {
        std::ostringstream oss;
        oss << in;
        CHECK(oss.str() == std::to_string(std::to_underlying(in)));
        std::istringstream iss(oss.str());
        E out = (in == values.front()) ? values.back() : values.front();
        CHECK(static_cast<bool>(iss >> out));
        CHECK(out == in);
    }
}

TEST_CASE("ENUMBASETYPE: aliases std::uint16_t", "[common][enums]") {
    static_assert(std::is_same_v<ENUMBASETYPE, std::uint16_t>);
}

// ---------------------------------------------------------------------------
// The stream operators write an enum as its number and read it back: the form of the enums in
// configuration files and on the command line.

TEST_CASE("enum stream operators: every value round-trips as its number", "[common][enums]") {
    checkStreamRoundTrips<SortOrder>();
    checkStreamRoundTrips<LogType>();
    checkStreamRoundTrips<SerializationMode>();
    checkStreamRoundTrips<Expectation>();
}

// ---------------------------------------------------------------------------
// The names of the enums (gem_enum_names()): every name is pinned, since files, scripts and the
// manual quote them, and each name leads back to its value.

TEST_CASE("enum names: each has the spelling of its enumerator", "[common][enums][names]") {
    using Gem::Common::Testing::checkEnumNamesAreSpellings;
    checkEnumNamesAreSpellings<SerializationMode>();
    checkEnumNamesAreSpellings<LogType>();
    checkEnumNamesAreSpellings<Expectation>();
    checkEnumNamesAreSpellings<SortOrder>();
    checkEnumNamesAreSpellings<WaitEndCause>();
    checkEnumNamesAreSpellings<Record::ColumnType>();
}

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
    static_assert(NamedEnum<Shape>);
    static_assert(not NamedEnum<std::uint8_t>);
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
