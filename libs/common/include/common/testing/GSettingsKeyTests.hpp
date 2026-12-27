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
 * @file GSettingsKeyTests.hpp
 * @brief The test of a settings struct's keys(): that each key of the configuration file is bound
 * to the member it names (checkSettingKeys()).
 *
 * keys() is written by hand, so two members of one type can stand under each other's key: such a
 * list compiles, its file round-trips, and a user's value lands in the wrong setting. Like
 * GStandardTests.hpp this header uses Catch2, which a program that includes it links itself.
 */

#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard header files go here
#include <array>
#include <chrono>
#include <concepts>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// Boost header files go here
#include <boost/json.hpp>

// Catch2 headers go here
#include <catch2/catch_test_macros.hpp>

// Geneva header files go here
#include "common/GCommonEnums.hpp"
#include "common/GHmsDuration.hpp"
#include "common/GJsonIO.hpp"
#include "common/GNumberOrAuto.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GSettings.hpp"
#include "common/GTypeToStringT.hpp"
#include "common/testing/GTestSupport.hpp"

namespace Gem::Common::Testing {

/******************************************************************************/
/**
 * @brief Gives a value another one of its type, which a configuration file can hold as well.
 * @param value The value
 */
template <typename T>
void changeValue(T &value) {
    if constexpr(std::same_as<T, bool>) {
        value = not value;
    }
    else if constexpr(NamedEnum<T>) {
        // The next value of the name table; the last one is followed by the first
        auto const &values = Gem::Common::Detail::enum_values_v<T>;
        std::size_t at = 0;
        while(at < values.size() && values.at(at) != value) {
            ++at;
        }
        value = values.at((at + 1) % values.size());
    }
    else if constexpr(std::is_arithmetic_v<T>) {
        value = static_cast<T>(value + T(1));
    }
    else if constexpr(std::same_as<T, std::string> || std::same_as<T, std::filesystem::path>) {
        value += "x";
    }
    else if constexpr(std::same_as<T, GHmsDuration>) {
        value.value += std::chrono::seconds(1);
    }
    else if constexpr(requires { typename T::period; }) { // a std::chrono::duration
        value += T(1);
    }
    else if constexpr(std::same_as<T, GNumberOrAuto>) {
        value = value.valueOr(0.) + 1.;
    }
    else if constexpr(DescribedSettings<T>) {
        Gem::Common::Detail::forEachKeyedMember(value, [](auto const &, auto &member) {
            changeValue(member);
        });
    }
    else if constexpr(requires { value.has_value(); }) { // a std::optional
        typename T::value_type inner = value.value_or(typename T::value_type{});
        changeValue(inner);
        value = inner;
    }
    else if constexpr(requires { value.first; }) { // a std::pair
        changeValue(value.first);
        changeValue(value.second);
    }
    else if constexpr(requires { value.push_back(typename T::value_type{}); }) {
        typename T::value_type inner{};
        changeValue(inner);
        value.push_back(inner);
    }
    else { // a std::array
        changeValue(value.at(0));
    }
}

/******************************************************************************/
/**
 * @brief The keys of a written configuration file with their values, "group/entry" for an entry of
 * a group or a block
 * @param settings The settings to write @param file The file, replaced
 * @return The value of each key
 */
template <DescribedSettings settings_type>
std::map<std::string, boost::json::value>
writtenSettings(settings_type const &settings, std::filesystem::path const &file) {
    std::filesystem::remove(file);
    writeSettings(file, settings);
    std::map<std::string, boost::json::value> values;
    boost::json::value const document = parseJsonFile(file);
    for(auto const &[key, entry] : document.as_object()) {
        if(key == "header") {
            continue;
        }
        auto const &object = entry.as_object();
        if(object.contains("value")) {
            values.emplace(std::string(key), object.at("value"));
            continue;
        }
        for(auto const &[inner, inner_entry] : object) {
            values.emplace(
                std::string(key) + "/" + std::string(inner),
                inner_entry.as_object().at("value")
            );
        }
    }
    return values;
}

/******************************************************************************/
/**
 * @brief Checks that each key of a settings struct is bound to the member it is listed with, by
 * value: one member after the other gets another value, and in the file that is written exactly its
 * key changes; read back, the file gives the member this value again. Every key must be listed. A
 * member that is a settings struct itself (settingBlock()) is listed with the key of its block, whose
 * keys then all change. The keys a struct takes over from its base are checked with the base and
 * need not be listed again.
 *
 * @code
 * checkSettingKeys<MySettings>(
 *     std::pair("size", &MySettings::population_size),
 *     std::pair("checkpoint/interval", &MySettings::checkpoint_interval)
 * );
 * @endcode
 *
 * @tparam settings_type The settings struct
 * @tparam base_type The settings struct whose keys() settings_type joins to its own; void for none
 * @param listed Each key, "group/entry" in a group, with the member it stands for
 */
template <DescribedSettings settings_type, typename base_type = void, typename... member_type>
void checkSettingKeys(std::pair<char const *, member_type> const &...listed) {
    INFO("Tested settings: " << Gem::Common::typeName<settings_type>());
    auto const file = scratchPath("setting_keys.json");
    auto const defaults = writtenSettings(settings_type{}, file);

    std::set<std::string> covered;
    if constexpr(not std::is_void_v<base_type>) {
        static_assert(std::derived_from<settings_type, base_type>);
        for(auto const &[name, value] : writtenSettings(base_type{}, file)) {
            covered.insert(name);
        }
    }
    auto const check = [&](std::string const &key, auto member) {
        INFO("Key: " << key);
        settings_type changed{};
        changeValue(changed.*member);
        auto const values = writtenSettings(changed, file);

        std::set<std::string> differing;
        for(auto const &[name, value] : values) {
            if(value != defaults.at(name)) {
                differing.insert(name);
            }
        }
        std::set<std::string> expected;
        for(auto const &[name, value] : defaults) {
            if(name == key || name.starts_with(key + "/")) {
                expected.insert(name);
            }
        }
        CHECK_FALSE(expected.empty());
        CHECK(differing == expected);
        covered.insert(expected.begin(), expected.end());

        // The struct's check() is left out: the values are changed one by one, not to fit each other
        settings_type read{};
        GParserBuilder gpb;
        registerFileSettings(gpb, read);
        gpb.parseConfigFile(file);
        CHECK(writtenSettings(read, file) == values);
    };
    (check(listed.first, listed.second), ...);

    std::set<std::string> all;
    for(auto const &[name, value] : defaults) {
        all.insert(name);
    }
    CHECK(covered == all);
}

/******************************************************************************/

} /* namespace Gem::Common::Testing */
