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

// A program that includes only common/GSettings.hpp builds a GSettingsListT with add<T>() for every
// scalar type the library instantiates the command-line option for, registers it on the command
// line and parses one. This executable is built from this single translation unit on purpose: it
// does not include common/GCommandLineParser.hpp, so no other unit can supply the instantiation of
// the option's registration; if the library does not provide it, the executable does not link.

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "common/GHmsDuration.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GSettings.hpp"
#include "common/testing/GTestSupport.hpp"

using namespace Gem::Common;

namespace {

using Gem::Common::Testing::GCommandLine;

/** The struct a run-time description reads into: one value of the type under test */
template <typename value_type>
struct One {
    value_type value{};
};

/** The text given on the command line for the type under test, and the value it must give */
template <typename value_type>
struct Sample {
    static std::string_view text() {
        return "7";
    }
    static value_type value() {
        return value_type(7);
    }
};
template <>
struct Sample<bool> {
    static std::string_view text() {
        return "true";
    }
    static bool value() {
        return true;
    }
};
template <>
struct Sample<std::string> {
    static std::string_view text() {
        return "seven";
    }
    static std::string_view value() {
        return "seven";
    }
};
template <>
struct Sample<GHmsDuration> {
    static std::string_view text() {
        return "01:02:03";
    }
    static GHmsDuration value() {
        return GHmsDuration{.value = std::chrono::seconds(3723)};
    }
};

} // namespace

TEMPLATE_TEST_CASE(
    "A GSettingsListT entry of a getter and a setter is read from the command line with "
    "GSettings.hpp alone",
    "[common][settings]",
    bool,
    std::int8_t,
    std::uint8_t,
    std::int16_t,
    std::uint16_t,
    std::int32_t,
    std::uint32_t,
    std::int64_t,
    std::uint64_t,
    float,
    double,
    std::string,
    std::chrono::nanoseconds,
    std::chrono::microseconds,
    std::chrono::milliseconds,
    std::chrono::seconds,
    std::chrono::minutes,
    std::chrono::hours,
    GHmsDuration
) {
    using value_type = TestType;
    GSettingsListT<One<value_type>> list;
    list.template add<value_type>(
        "value",
        "The value",
        [](const One<value_type> &one) { return one.value; },
        [](One<value_type> &one, value_type v) { one.value = std::move(v); }
    );

    One<value_type> one;
    GParserBuilder gpb;
    registerCLSettings(gpb, one, list);
    GCommandLine argv({"--value", std::string(Sample<value_type>::text())});
    (void)gpb.parseCommandLine(argv.argc(), argv.argv());
    CHECK(one.value == Sample<value_type>::value());
}
