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

#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard headers go here
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <locale>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <source_location>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// Boost headers go here
#include <boost/json/serialize.hpp>
#include <boost/json/value.hpp>

// The command-line part of the parser builder is in common/GCommandLineParser.hpp, which includes
// Boost.ProgramOptions; here only two of its classes are named.
// NOLINTBEGIN(readability-identifier-naming): Boost's names, not ours
namespace boost::program_options {
class options_description;
class variables_map;
} // namespace boost::program_options
// NOLINTEND(readability-identifier-naming)

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GDefaultValueT.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GHmsDuration.hpp"
#include "common/GLogger.hpp"
#include "common/GNumberOrAuto.hpp"

namespace Gem::Common {

// Forward declarations
class GParserBuilder;
class GCLParsableI; // common/GCommandLineParser.hpp
template <typename parameter_type>
class GCLReferenceParsableParameterT; // common/GCommandLineParser.hpp
namespace Detail {
template <typename parameter_type>
struct GCLCallBackOptionT; // below
} /* namespace Detail */

/******************************************************************************/
/**
 * Internal helpers shared by the file-parameter proxies for reading and writing the JSON
 * configuration format. A parameter node is a JSON object `{ "comment": [ ... ], "default": ...,
 * "value": ... }`; scalars are stored natively (arithmetic types as JSON numbers, an enumeration
 * as the JSON string of its name (gem_enum_names()), booleans as JSON bools, strings as JSON strings,
 * a duration with an integral count (IntegralDuration) as the JSON number of its count, in its
 * unit, a GNumberOrAuto as a JSON number or the string "auto", and other custom types as strings
 * via Gem::Common::to_string), and vectors / arrays
 * store their elements as JSON arrays under the "default"/"value" keys. A number or a boolean in
 * quotes is refused (cfgScalarFromJson()); an enumeration is read by its name or by its number
 * without quotes. Comments, and the "names" array of an enumeration's values, are write-only
 * decoration (regenerated from each proxy's registered comment and the name table on every write)
 * and are never read back.
 */
namespace Detail {

/**
 * @brief Whether T is a std::optional (a value that may be "not set": JSON null in a file, the
 * option left out on the command line)
 */
template <typename T>
inline constexpr bool is_optional_v = false;
/** @brief Whether T is a std::optional: it is */
template <typename T>
inline constexpr bool is_optional_v<std::optional<T>> = true;

/******************************************************************************/
/**
 * @brief Converts a scalar configuration value to its on-disk string form.
 * @tparam T The scalar parameter type
 * @param v The value to convert
 * @return The string stored under a parameter's "value"/"default" key
 */
template <typename T>
std::string cfgScalarToString(T const &v) {
    if constexpr(std::is_same_v<T, std::string>) {
        return v; // stored verbatim so embedded spaces survive
    }
    else if constexpr(std::is_same_v<T, bool>) {
        return v ? "true" : "false";
    }
    else if constexpr(std::is_same_v<T, std::int8_t> || std::is_same_v<T, std::uint8_t>) {
        // Render (u)int8_t numerically (via a wider integer), not as the character it aliases.
        using wider = std::conditional_t<std::is_signed_v<T>, int, unsigned int>;
        return Gem::Common::to_string(static_cast<wider>(v));
    }
    else if constexpr(IntegralDuration<T>) {
        return std::to_string(v.count()); // the count, in the duration's unit
    }
    else {
        return Gem::Common::to_string(v);
    }
}

/******************************************************************************/
/**
 * @brief Names, for an error text, what a configuration value of type T must be.
 * @tparam T The type of the value
 * @return "a boolean (true, false, 1 or 0)", "an integer from 0 to 255" (an 8-bit integer), "an
 * integer", "an integer >= 0", "a number", "one of the names A, B or C" (an enum, see
 * gem_enum_names()), the rule of a time limit (a duration, see checkedDuration()) or "a value of its
 * type"
 */
template <typename T>
std::string cfgExpectedValue() {
    if constexpr(std::is_same_v<T, bool>) {
        return "a boolean (true, false, 1 or 0)";
    }
    else if constexpr(std::is_same_v<T, std::int8_t> || std::is_same_v<T, std::uint8_t>) {
        return "an integer from " + std::to_string(+std::numeric_limits<T>::min()) + " to " +
               std::to_string(+std::numeric_limits<T>::max());
    }
    else if constexpr(std::is_integral_v<T> && std::is_unsigned_v<T>) {
        return "an integer >= 0";
    }
    else if constexpr(std::is_integral_v<T>) {
        return "an integer";
    }
    else if constexpr(std::is_floating_point_v<T>) {
        return "a number";
    }
    else if constexpr(named_enum<T>) {
        return "one of the names " + enumNameList<T>();
    }
    else if constexpr(IntegralDuration<T>) {
        return Detail::durationRule<T>();
    }
    else if constexpr(std::is_same_v<T, GHmsDuration>) {
        return R"(a time limit "hh:mm:ss" (or "mm:ss" or "ss", whole numbers))";
    }
    else if constexpr(std::is_same_v<T, GNumberOrAuto>) {
        return "a number or \"auto\"";
    }
    else if constexpr(std::is_same_v<T, std::filesystem::path>) {
        return "a path";
    }
    else {
        return "a value of its type";
    }
}

/******************************************************************************/
/**
 * @brief Parses an on-disk scalar string back into its parameter type (inverse of
 * cfgScalarToString), with the collection's strict reader Gem::Common::parseWhole(): a value that
 * does not read as a whole as its type is refused, never read as far as it goes or wrapped around.
 * Besides parseWhole()'s cases, refused is a value the type's own reader fails on (a number that is
 * none of an enum's values, see gem_enum_names()).
 * @tparam T The scalar parameter type
 * @param s The string to parse
 * @param key The configuration key the value belongs to (named in the error text)
 * @return The parsed value
 * @throws gem_exception if @p s is not a value of type T
 */
template <typename T>
T cfgScalarFromString(std::string const &s, std::string const &key) {
    std::optional<T> value = Gem::Common::parseWhole<T>(s);
    checkThat(
        value.has_value(),
        "The configuration entry \"",
        key,
        "\" has the value \"",
        s,
        "\", which is not ",
        cfgExpectedValue<T>()
    );
    return std::move(value).value();
}

/******************************************************************************/
/**
 * @brief Converts a scalar configuration value to its on-disk JSON form.
 *
 * Plain arithmetic types and booleans are stored as native JSON numbers / bools, an enumeration
 * as the JSON string of its name (every enumeration of a configuration file has a name table,
 * gem_enum_names(); this is checked at compile time); strings are stored as JSON strings, a
 * duration as the JSON number of its count; everything else is stored as a JSON string produced
 * by cfgScalarToString, preserving that type's to_string/from_string round-trip. A std::optional
 * that is not set is JSON null. The read path is cfgScalarFromJson().
 * @tparam T The scalar parameter type
 * @param v The value to convert
 * @return The JSON value stored under a parameter's "value"/"default" key
 */
template <typename T>
boost::json::value cfgScalarToJson(T const &v) {
    static_assert(
        not std::is_enum_v<T> || named_enum<T>,
        "An enumeration in a configuration file is written by name: give it a name table "
        "(gem_enum_names(), see common/GCommonEnums.hpp)"
    );
    if constexpr(is_optional_v<T>) {
        // A value that is not set is JSON null
        return v ? cfgScalarToJson(*v) : boost::json::value(nullptr);
    }
    else if constexpr(std::is_same_v<T, std::int8_t> || std::is_same_v<T, std::uint8_t>) {
        // Widen (u)int8_t so it is emitted as a numeric value rather than a single character; the
        // symmetric read path (cfgScalarFromString) parses it back through the same wider integer.
        using wider = std::conditional_t<std::is_signed_v<T>, int, unsigned int>;
        return boost::json::value(static_cast<wider>(v));
    }
    else if constexpr(std::is_same_v<T, std::string> || std::is_arithmetic_v<T>) {
        // A string, a bool or another arithmetic type has a native JSON form
        return boost::json::value(v);
    }
    else if constexpr(named_enum<T>) {
        return boost::json::value(enumName(v));
    }
    else if constexpr(IntegralDuration<T>) {
        return boost::json::value(v.count()); // the count, in the duration's unit
    }
    else if constexpr(std::is_same_v<T, GNumberOrAuto>) {
        return v.isAutomatic() ? boost::json::value(GNumberOrAuto::AUTO_TEXT)
                               : boost::json::value(v.number().value());
    }
    else {
        return boost::json::value(cfgScalarToString(v));
    }
}

/******************************************************************************/
/**
 * @brief Refuses the entry of a known configuration key that does not have the form the key needs.
 * The rule for every parameter kind: an ABSENT key keeps its registered default, a PRESENT key of
 * the wrong form is an error -- never skipped in silence, which would leave the default in force
 * while the file says otherwise (e.g. a flat "enabled": false).
 * @param key The key as it stands in the file (a combined parameter's sub-key as "group/key")
 * @param expected The form the key needs, with an example
 * @param found The entry found under the key
 * @throws gem_exception always
 */
[[noreturn]] inline void cfgRefuseEntry(
    std::string const &key,
    std::string const &expected,
    boost::json::value const &found
) {
    throw gem_exception(
        g_error_streamer() << "The configuration entry \"" << key
                           << "\" has the wrong form: " << boost::json::serialize(found) << '\n'
                           << "Expected " << expected << '\n'
    );
}

/******************************************************************************/
/**
 * @brief Returns the group object of a combined parameter stored under @p key of @p parent, or
 * nullptr if the key is absent (the registered defaults apply).
 * @param parent The enclosing JSON object
 * @param key The group label to look up
 * @return A pointer to the group object, or nullptr if @p key is absent
 * @throws gem_exception if the entry under @p key is not an object (see cfgRefuseEntry())
 */
inline boost::json::object const *
cfgGroupEntry(boost::json::object const &parent, std::string const &key) {
    auto const *v = parent.if_contains(key);
    if(v == nullptr) {
        return nullptr;
    }
    if(not v->is_object()) {
        cfgRefuseEntry(
            key,
            "an object holding the group's parameters, e.g. \"" + key +
                R"(": { "<name>": { "value": ... }, ... })",
            *v
        );
    }
    return &v->get_object();
}

/******************************************************************************/
/**
 * @brief Returns the "value" of a parameter entry stored under @p key of @p parent, or nullptr if
 * the key is absent (the registered default applies). A present entry must be an object whose
 * "value" is a scalar (@p is_list false) or an array (@p is_list true).
 * @param parent The enclosing JSON object
 * @param key The member key to look up
 * @param is_list Whether the parameter holds a list of values (a vector or array parameter)
 * @param group The label of the enclosing group of a combined parameter, empty otherwise (names
 *        the key in the error text)
 * @param nullable Whether a scalar "value" may be null (a std::optional parameter: not set)
 * @return A pointer to the entry's "value", or nullptr if @p key is absent
 * @throws gem_exception if the entry is not of that form (see cfgRefuseEntry())
 */
inline boost::json::value const *cfgEntryValue(
    boost::json::object const &parent,
    std::string const &key,
    bool is_list,
    std::string const &group = std::string(),
    bool nullable = false
) {
    auto const *entry = parent.if_contains(key);
    if(entry == nullptr) {
        return nullptr;
    }

    auto const *v = entry->is_object() ? entry->get_object().if_contains("value") : nullptr;
    bool const well_formed = v != nullptr && (is_list ? v->is_array()
                                                      : not v->is_object() && not v->is_array() &&
                                                            (not v->is_null() || nullable));
    if(not well_formed) {
        cfgRefuseEntry(
            group.empty() ? key : std::format("{}/{}", group, key),
            is_list
                ? R"(an object with a "value" array, e.g. ")" + key + R"(": { "value": [ ... ] })"
                : R"(an object with a single "value", e.g. ")" + key + R"(": { "value": ... })",
            *entry
        );
    }
    return v;
}

/******************************************************************************/
/**
 * @brief Renders a JSON value expected to hold a scalar as a std::string; a non-string value is
 * rendered via its serialized token, so a native number or boolean yields a parseable string.
 * @param v The JSON value
 * @return The string form
 */
inline std::string cfgValueToString(boost::json::value const &v) {
    if(v.is_string()) {
        auto const &s = v.get_string();
        return {s.data(), s.size()};
    }
    return boost::json::serialize(v);
}

/******************************************************************************/
/**
 * @brief Reads the JSON value of a configuration entry as an enumeration with a name table: a
 * string is the name of a value (see gem_enum_names()), a number without quotes the number of a value
 * (the numeric form). A number in quotes is no name and
 * is refused, as for every other number (the error says so).
 * @tparam T The enumeration
 * @param v The JSON value of the entry
 * @param key The configuration key the value belongs to (named in the error text)
 * @return The value read
 * @throws gem_exception if @p v is neither a name nor the number of a value of T; the text lists
 *         the names and proposes the nearest one, if one is close
 */
template <named_enum T>
T cfgEnumFromJson(boost::json::value const &v, std::string const &key) {
    if(v.is_string()) {
        const std::string_view name(v.get_string().data(), v.get_string().size());
        if(const std::optional<T> value = enumFromName<T>(name)) {
            return *value;
        }
        std::vector<std::string> names;
        names.reserve(enum_names_v<T>.size());
        for(auto const &entry : enum_names_v<T>) {
            names.emplace_back(entry.second);
        }
        const std::optional<std::string> nearest = nearestName(name, names);
        throw gem_exception(
            g_error_streamer()
            << "The configuration entry \"" << key << "\" has the name "
            << boost::json::serialize(v) << ", which is not one of the names " << enumNameList<T>()
            << (nearest ? "; did you mean \"" + *nearest + "\"?" : std::string())
            << (parseWhole<std::int64_t>(name) ? "; a number is written without quotes" : "")
            << '\n'
        );
    }
    if(v.is_int64() || v.is_uint64()) {
        for(auto const &entry : enum_names_v<T>) {
            if(v.is_int64() ? std::cmp_equal(v.get_int64(), std::to_underlying(entry.first))
                            : std::cmp_equal(v.get_uint64(), std::to_underlying(entry.first))) {
                return entry.first;
            }
        }
    }
    throw gem_exception(
        g_error_streamer() << "The configuration entry \"" << key << "\" has the value "
                           << boost::json::serialize(v) << ", which is not "
                           << cfgExpectedValue<T>() << " (or the number of one, without quotes)"
                           << '\n'
    );
}

/******************************************************************************/
/**
 * @brief Reads the JSON value of a configuration entry as its parameter type. A number and a
 * boolean are written without quotes; a string in their place is refused, so that "5" is never
 * read as the number 5. An enumeration is read by cfgEnumFromJson() (and must have a name table,
 * checked at compile time). A duration is the number of its count, refused by checkedDuration() if
 * it is no time limit. Every other type (a string, a custom type) is stored as a string and read
 * through cfgScalarFromString(). A std::optional reads JSON null as "not set" and refuses an
 * empty string.
 * @tparam T The scalar parameter type
 * @param v The JSON value of the entry
 * @param key The configuration key the value belongs to (named in the error text)
 * @return The value read
 * @throws gem_exception if @p v is a string for a number or a boolean, or is not a value of type
 *         T
 */
template <typename T>
T cfgScalarFromJson(boost::json::value const &v, std::string const &key) {
    static_assert(
        not std::is_enum_v<T> || named_enum<T>,
        "An enumeration in a configuration file is read by name: give it a name table "
        "(gem_enum_names(), see common/GCommonEnums.hpp)"
    );
    if constexpr(is_optional_v<T>) {
        // JSON null is "not set"; an empty string is no value either and is refused, so that a
        // file cannot say "not set" in two ways
        if(v.is_null()) {
            return std::nullopt;
        }
        using value_type = T::value_type;
        auto value = cfgScalarFromJson<value_type>(v, key);
        if constexpr(
            std::is_same_v<value_type, std::string> ||
            std::is_same_v<value_type, std::filesystem::path>
        ) {
            checkThat(
                not value.empty(),
                "The configuration entry \"",
                key,
                "\" is the empty string. A value that is not set is written null, e.g. \"",
                key,
                R"(": { "value": null })"
            );
        }
        return T(std::move(value));
    }
    else if constexpr(named_enum<T>) {
        return cfgEnumFromJson<T>(v, key);
    }
    else if constexpr(IntegralDuration<T>) {
        const std::string text = cfgValueToString(v);
        const auto count = parseWhole<typename T::rep>(text);
        checkThat(
            not v.is_string() && count.has_value(),
            "The configuration entry \"",
            key,
            "\" has the value ",
            boost::json::serialize(v),
            ", which is not ",
            cfgExpectedValue<T>(),
            v.is_string() ? ": a number is written without quotes" : ""
        );
        return checkedDuration<T>(key, count.value()); // checked above
    }
    else if constexpr(std::is_same_v<T, GNumberOrAuto>) {
        // A JSON number, or the string "auto"; a number in quotes is refused as for every number
        if(v.is_string() && v.get_string() == GNumberOrAuto::AUTO_TEXT) {
            return automatic;
        }
        checkThat(
            v.is_number(),
            "The configuration entry \"",
            key,
            "\" has the value ",
            boost::json::serialize(v),
            ", which is not ",
            cfgExpectedValue<T>(),
            v.is_string() && parseWhole<double>(cfgValueToString(v))
                ? ": a number is written without quotes"
                : ""
        );
        return GNumberOrAuto(v.to_number<double>());
    }
    else {
        if constexpr(std::is_arithmetic_v<T>) {
            checkThat(
                not v.is_string(),
                "The configuration entry \"",
                key,
                "\" has the string ",
                boost::json::serialize(v),
                ", which is not ",
                cfgExpectedValue<T>(),
                ": ",
                std::is_same_v<T, bool> ? "a boolean" : "a number",
                " is written without quotes"
            );
        }
        return cfgScalarFromString<T>(cfgValueToString(v), key);
    }
}

/******************************************************************************/
/**
 * @brief Writes @p lines as a "comment" array into @p target when the list is non-empty. Each line
 * is a separate array element so the pretty-printer emits one comment per line.
 * @param target The JSON object receiving the comment array
 * @param lines The individual comment lines
 */
inline void cfgWriteComments(boost::json::object &target, std::vector<std::string> const &lines) {
    if(not lines.empty()) {
        boost::json::array arr;
        arr.reserve(lines.size());
        for(auto const &line : lines) {
            arr.emplace_back(line);
        }
        target["comment"] = std::move(arr);
    }
}

/******************************************************************************/
/**
 * @brief Writes the names of an enumeration's values as a "names" array into @p target, so that a
 * reader of the file sees every value the entry takes (nothing for a type that is no enumeration).
 * The read path ignores the array; the code's name table (gem_enum_names()) stays the one source.
 * @tparam T The parameter type (an enumeration, a std::optional of one, or another type)
 * @param target The JSON object of the entry
 */
template <typename T>
void cfgWriteEnumNames(boost::json::object &target) {
    if constexpr(is_optional_v<T>) {
        cfgWriteEnumNames<typename T::value_type>(target);
    }
    else if constexpr(named_enum<T>) {
        boost::json::array names;
        for(auto const &[value, name] : enum_names_v<T>) {
            names.emplace_back(name);
        }
        target["names"] = std::move(names);
    }
}

} /* namespace Detail */

/******************************************************************************/
// Indicates whether help was requested using the -h or --help switch on the command line
constexpr bool GCL_HELP_REQUESTED = true;
constexpr bool GCL_NO_HELP_REQUESTED = false;

// Indicates whether implicit values are allowed (such as in --server vs. --server=true)
constexpr bool GCL_IMPLICIT_ALLOWED = true;
constexpr bool GCL_IMPLICIT_NOT_ALLOWED = false;

/******************************************************************************/
/**
 * The exception GParserBuilder throws for a command line it cannot read: an unknown option, a value
 * that does not read as its type, a missing value, a flag given a value. A malformed command line is
 * the user's error, so the parser does not end the process: the caller decides. A program that does
 * not catch it ends through the fatal report (common/GFatalReport.hpp) with its message and the exit
 * code 1; a caller that catches it can print usage(), the text --help prints, and return.
 */
class GCommandLineError : public gem_exception {
public:
    /** @brief Stores the message (what()) and the text --help prints */
    GCommandLineError(std::string const &message, std::string usage)
      : gem_exception(message)
      , usage_(std::move(usage)) { /* nothing */
    }

    /** @brief The text --help prints: the usage line and the options --help lists */
    [[nodiscard]] std::string const &usage() const noexcept {
        return usage_;
    }

private:
    std::string usage_; ///< The text --help prints
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A manipulator object that allows to identify the id of the comment to be
 * added
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
class commentLevel { // NOLINT(cppcoreguidelines-special-member-functions)
public:
    /** @brief Enforce setting of the comment level */
    explicit commentLevel(std::size_t cl);

    /*************************************************************************/
    // Defaulted or deleted functions functions

    commentLevel() = delete;

    commentLevel(commentLevel const &) = default;
    commentLevel(commentLevel &&) = delete; // enforce explicit settinf of comment level

    commentLevel &operator=(commentLevel const &) = default;
    commentLevel &operator=(commentLevel &&) = delete; // enforce explicit settinf of comment level

    /*************************************************************************/

    /** @brief Retrieves the current commentLevel */
    [[nodiscard]] std::size_t getCommentLevel() const;

private:
    std::size_t comment_level_; ///< The id of the comment inside of GParsableI
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A manipulator object that increments the comment level
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
class nextComment {
public:
    /** @brief The default constructor */
    nextComment() = default;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class specifies the interface of parsable parameters, to
 * which a call-back function has been assigned. It also stores some
 * information common to all parameter types.
 */
class GParsableI {
public:
    /** @brief A constructor for individual items */
    GParsableI(std::string const &option_name_var, std::string const &comment_var);

    /** @brief A constructor for vectors */
    GParsableI(
        std::vector<std::string> const &option_name_vec,
        std::vector<std::string> const &comment_vec
    );

    /** @brief The destructor */
    virtual ~GParsableI() = default;

    // Prevent copying, moving and default construction
    GParsableI() = delete;
    GParsableI(GParsableI const &) = delete;
    GParsableI(GParsableI &&) = delete;
    GParsableI &operator=(GParsableI const &) = delete;
    GParsableI &operator=(GParsableI &&) = delete;

    /** @brief Retrieves the option name at a given position */
    [[nodiscard]] std::string optionName(std::size_t pos = 0) const;
    /** @brief Retrieves the comment that was assigned to this variable at a given position */
    [[nodiscard]] std::string comment(std::size_t pos = 0) const;
    /** @brief Checks whether comments have indeed been registered */
    [[nodiscard]] bool hasComments() const;
    /** @brief Retrieves the number of comments available */
    [[nodiscard]] std::size_t numberOfComments() const;
    /** @brief Retrieves the number of option names registered for this parameter */
    [[nodiscard]] std::size_t numberOfOptionNames() const;

    /***************************************************************************/
    /**
	  * This function will forward all arguments to a newly created ostringstream
	  * and will then be added to the current comment_ entry.
	  *
	  * @tparam T The type of the value to be streamed into the current comment
	  * @param t The value to be appended (via operator<<) to the current comment
	  * @return A reference to this object, to allow chaining
	  */
    template <typename T>
    GParsableI &operator<<(T const &t) {
        std::ostringstream oss;
        oss << t;
        comment_.at(cl_) += oss.str();
        return *this;
    }

    /***************************************************************************/
    /** @brief Needed for std::ostringstream */
    GParsableI &operator<<(std::ostream &(*val)(std::ostream &));
    /** @brief Needed for std::ostringstream */
    GParsableI &operator<<(std::ios &(*val)(std::ios &));
    /** @brief Needed for std::ostringstream */
    GParsableI &operator<<(std::ios_base &(*val)(std::ios_base &));
    /** @brief Allows to indicate the current comment level */
    GParsableI &operator<<(commentLevel const &cl);
    /** @brief Allows to switch to the next comment level */
    GParsableI &operator<<(nextComment const &nc);

protected:
    /***************************************************************************/
    /**
     * @brief Splits a comment into the lines of a configuration file: a newline breaks a line, a ';'
     * is punctuation
     */
    static std::vector<std::string> splitComment(std::string const &comment);

private:
    /***************************************************************************/
    std::vector<std::string> option_name_; ///< The name of this parameter
    std::vector<std::string> comment_;     ///< A comment assigned to this parameter

    std::size_t cl_; ///< The id of the current comment inside of the comment_ vector
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class specifies the interface of parsable file parameters, to
 * which a call-back function has been assigned. Note that this class cannot
 * be copied; copy and move are explicitly deleted.
 */
class GFileParsableI : public GParsableI {
    // We want GParserBuilder to be able to call our private load- and save functions
    friend class GParserBuilder;

public:
    /** @brief A constructor for individual items */
    GFileParsableI(
        std::string const &option_name_var,
        std::string const &comment_var,
        bool is_essential_var
    );
    /** @brief A constructor for vectors */
    GFileParsableI(
        std::vector<std::string> const &option_name_vec,
        std::vector<std::string> const &comment_vec,
        bool is_essential_var
    );

    /** @brief The destructor */
    ~GFileParsableI() override = default;

    // Prevent copying, moving and default construction
    GFileParsableI() = delete;
    GFileParsableI(GFileParsableI const &) = delete;
    GFileParsableI(GFileParsableI &&) = delete;
    GFileParsableI &operator=(GFileParsableI const &) = delete;
    GFileParsableI &operator=(GFileParsableI &&) = delete;

    /** @brief Checks whether this is an essential variable at a given position */
    [[nodiscard]] bool isEssential() const;

    /** @brief Executes a stored call-back function */
    void executeCallBackFunction();

    /**
     * @brief Returns the top-level configuration-file (JSON) key this parameter
     * occupies. By default this is the first option name -- single, vector and
     * array parameters write their data directly under it. Combined parameters
     * override this to return their JSON group label, under which their
     * sub-options nest. Used by the unknown-key diagnostic to recognise valid
     * top-level keys.
     * @return The top-level configuration-file key occupied by this parameter
     */
    [[nodiscard]] virtual std::string topLevelConfigKey() const {
        return GParsableI::optionName(0);
    }

    /***************************************************************************/
    /**
     * @brief The keys this parameter reads inside the object under topLevelConfigKey(), if it
     * nests its options in a group (a combined parameter); empty otherwise. Used by the
     * unknown-key check, so that a misspelled key inside a group is found as well.
     * @return The keys of the group, or nothing for a parameter that is not a group
     */
    [[nodiscard]] virtual std::vector<std::string> groupConfigKeys() const {
        return {};
    }

private:
    /***************************************************************************/
    /**
     * @brief Loads this parameter's value from the parsed configuration document
     * @param root The root JSON object of the parsed configuration
     */
    virtual void load_from(boost::json::object const &root) = 0;

    /**
     * @brief Saves this parameter (comment, default and value) into the configuration document
     * @param root The root JSON object being assembled
     */
    virtual void save_to(boost::json::object &root) const = 0;

    /** @brief Executes a stored call-back function */
    virtual void executeCallBackFunction_() = 0;

    /***************************************************************************/

    bool is_essential_; ///< Indicates whether this is an essential variable
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class wraps individual parsable file parameters, to which a callback
 * function has been assigned.
 *
 * @tparam parameter_type The type of the wrapped single parameter
 */
template <typename parameter_type>
class GFileSingleParsableParameterT : public GFileParsableI {
    // We want GParserBuilder to be able to call our load- and save functions and resetDefault()
    friend class GParserBuilder;

public:
    /***************************************************************************/
    /**
	  * Initializes the parameter and sets values in the parent class
	  *
	  * @param option_name_var The option name of this parameter
	  * @param comment_var The comment associated with this parameter
	  * @param is_essential_var Whether this is an essential (true) or secondary (false) parameter
	  * @param def_val The default value used when the option is absent from the configuration file
	  */
    GFileSingleParsableParameterT(
        const std::string &option_name_var,
        const std::string &comment_var,
        bool is_essential_var,
        const parameter_type &def_val
    )
      : GFileParsableI(option_name_var, comment_var, is_essential_var)
      , def_val_(def_val)
      , par_(def_val) { /* nothing */
    }

    /***************************************************************************/
    /**
	  * The destructor
	  */
    ~GFileSingleParsableParameterT() override = default;

    /***************************************************************************/
    // Prevent copying, moving and default construction
    GFileSingleParsableParameterT() = delete;
    GFileSingleParsableParameterT(GFileSingleParsableParameterT<parameter_type> const &) = delete;
    GFileSingleParsableParameterT(GFileSingleParsableParameterT<parameter_type> &&) = delete;
    GFileSingleParsableParameterT<parameter_type> &
    operator=(GFileSingleParsableParameterT<parameter_type> const &) = delete;
    GFileSingleParsableParameterT<parameter_type> &
    operator=(GFileSingleParsableParameterT<parameter_type> &&) = delete;

    /***************************************************************************/
    /**
	  * Allows to register a call-back function with this object
	  *
	  * @param call_back The function to be executed
	  */
    void registerCallBackFunction(std::move_only_function<void(parameter_type)> call_back) {
        checkThat(call_back != nullptr, "Tried to register an empty call-back function");

        call_back_func_ = std::move(call_back);
    }

private:
    /***************************************************************************/
    /**
	  * Resets the default value (GParserBuilder::resetFileParameterDefaults()). The
	  * current value is overwritten as well, as a configuration file would otherwise
	  * contain the "old" value.
	  *
	  * @param def_val The new default value, which also overwrites the current parameter value
	  */
    void resetDefault(parameter_type const &def_val) {
        def_val_ = def_val;
        par_ = def_val;
    }

    /***************************************************************************/
    /**
	  * Loads this parameter's value from the parsed configuration document
	  *
	  * @param root The root JSON object of the parsed configuration
	  */
    void load_from(boost::json::object const &root) override {
        // An absent key keeps the value seeded from the default in the constructor; a present one
        // of the wrong form is refused.
        if(auto const *v = Detail::cfgEntryValue(
               root,
               GParsableI::optionName(0),
               false,
               std::string(),
               Detail::is_optional_v<parameter_type>
           )) {
            par_ = Detail::cfgScalarFromJson<parameter_type>(*v, GParsableI::optionName(0));
        }
    }

    /***************************************************************************/
    /**
	  * Saves data to the configuration document, including comments.
	  *
	  * @param root The root JSON object to which this parameter is added
	  */
    void save_to(boost::json::object &root) const override {
        boost::json::object entry;

        // Check that we have the right number of comments
        if(this->hasComments()) {
            checkThat(
                this->numberOfComments() == 1,
                "Expected 0 or 1 comment but got ",
                this->numberOfComments()
            );
            Detail::cfgWriteComments(entry, GParsableI::splitComment(this->comment(0)));
        }

        Detail::cfgWriteEnumNames<parameter_type>(entry);
        entry["default"] = Detail::cfgScalarToJson(def_val_);
        entry["value"] = Detail::cfgScalarToJson(par_);
        root[GParsableI::optionName(0)] = std::move(entry);
    }

    /***************************************************************************/
    /**
	  * Executes a stored call-back function
	  */
    void executeCallBackFunction_() override {
        checkThat(
            call_back_func_ != nullptr,
            "Tried to execute call-back function without a stored function"
        );

        // Execute the function
        call_back_func_(par_);
    }

    /***************************************************************************/

    parameter_type def_val_; ///< Holds the parameter's default value
    parameter_type par_;     ///< Holds the individual parameter

    std::move_only_function<void(parameter_type)> call_back_func_; ///< Holds the call-back function
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class wraps combined parsable file parameters, to which a callback
 * function has been assigned.
 *
 * @tparam par0_type The type of the first combined parameter
 * @tparam par1_type The type of the second combined parameter
 */
template <typename par0_type, typename par1_type>
class GFileCombinedParsableParameterT : public GFileParsableI {
    // We want GParserBuilder to be able to call our load- and save functions and resetDefault()
    friend class GParserBuilder;

public:
    /***************************************************************************/
    /**
	  * Initializes the parameters
	  *
	  * @param option_name_var0 The option name of the first parameter
	  * @param comment_var0 The comment associated with the first parameter
	  * @param def_val0 The default value of the first parameter
	  * @param option_name_var1 The option name of the second parameter
	  * @param comment_var1 The comment associated with the second parameter
	  * @param def_val1 The default value of the second parameter
	  * @param is_essential_var Whether this is an essential (true) or secondary (false) parameter
	  * @param combined_label The JSON group label under which both sub-options are nested
	  */
    GFileCombinedParsableParameterT(
        std::string const &option_name_var0,
        std::string const &comment_var0,
        par0_type const &def_val0,
        std::string const &option_name_var1,
        std::string const &comment_var1,
        par1_type const &def_val1,
        bool is_essential_var,
        std::string combined_label
    )
      : GFileParsableI(
            std::vector<std::string>{option_name_var0, option_name_var1},
            std::vector<std::string>{comment_var0, comment_var1},
            is_essential_var
        )
      , par0_(def_val0)
      , def_val0_(def_val0)
      , par1_(def_val1)
      , def_val1_(def_val1)
      , combined_label_(std::move(combined_label)) { /* nothing */
    }

    /***************************************************************************/
    /**
	  * The destructor
	  */
    ~GFileCombinedParsableParameterT() override = default;

    /***************************************************************************/
    // Prevent copying, moving and default construction
    GFileCombinedParsableParameterT() = delete;
    GFileCombinedParsableParameterT(GFileCombinedParsableParameterT<par0_type, par1_type> const &) =
        delete;
    GFileCombinedParsableParameterT(GFileCombinedParsableParameterT<par0_type, par1_type> &&) =
        delete;
    GFileCombinedParsableParameterT<par0_type, par1_type> &
    operator=(GFileCombinedParsableParameterT<par0_type, par1_type> const &) = delete;
    GFileCombinedParsableParameterT<par0_type, par1_type> &
    operator=(GFileCombinedParsableParameterT<par0_type, par1_type> &&) = delete;

    /***************************************************************************/
    /**
     * @brief The combined parameter nests its sub-options under a single JSON
     * group label, so that label -- not the individual sub-option names -- is the
     * top-level configuration-file key.
     * @return The combined JSON group label
     */
    [[nodiscard]] std::string topLevelConfigKey() const override {
        return combined_label_;
    }

    /***************************************************************************/
    /**
     * @brief The two sub-options are the keys of the group
     * @return The names of the two sub-options
     */
    [[nodiscard]] std::vector<std::string> groupConfigKeys() const override {
        return {GParsableI::optionName(0), GParsableI::optionName(1)};
    }

    /***************************************************************************/
    /**
	  * Allows to register a call-back function with this object
	  *
	  * @param call_back The function to be executed
	  */
    void registerCallBackFunction(std::move_only_function<void(par0_type, par1_type)> call_back) {
        checkThat(call_back != nullptr, "Tried to register an empty call-back function");

        call_back_func_ = std::move(call_back);
    }

private:
    /***************************************************************************/
    /**
	  * Resets the default values (GParserBuilder::resetFileParameterDefaults()). The
	  * current values are overwritten as well, as a configuration file would otherwise
	  * contain the "old" values.
	  *
	  * @param def_val0 The new default value for the first parameter
	  * @param def_val1 The new default value for the second parameter
	  */
    void resetDefault(par0_type const &def_val0, par1_type const &def_val1) {
        def_val0_ = def_val0;
        def_val1_ = def_val1;
        par0_ = def_val0;
        par1_ = def_val1;
    }

    /***************************************************************************/
    /**
	  * Loads this parameter's value from the parsed configuration document
	  *
	  * @param root The root JSON object of the parsed configuration
	  */
    void load_from(boost::json::object const &root) override {
        // An absent group or sub-key keeps the defaults seeded in the constructor; a present one of
        // the wrong form is refused.
        auto const *group = Detail::cfgGroupEntry(root, combined_label_);
        if(group == nullptr) {
            return;
        }
        if(auto const *v = Detail::cfgEntryValue(
               *group,
               GParsableI::optionName(0),
               false,
               combined_label_,
               Detail::is_optional_v<par0_type>
           )) {
            par0_ = Detail::cfgScalarFromJson<par0_type>(
                *v,
                combined_label_ + "/" + GParsableI::optionName(0)
            );
        }
        if(auto const *v = Detail::cfgEntryValue(
               *group,
               GParsableI::optionName(1),
               false,
               combined_label_,
               Detail::is_optional_v<par1_type>
           )) {
            par1_ = Detail::cfgScalarFromJson<par1_type>(
                *v,
                combined_label_ + "/" + GParsableI::optionName(1)
            );
        }
    }

    /***************************************************************************/
    /**
	  * Saves data to the configuration document, including comments. Both sub-options are nested
	  * under the combined group label.
	  *
	  * @param root The root JSON object to which this parameter is added
	  */
    void save_to(boost::json::object &root) const override {
        // Check that we have the right number of comments
        checkThat(
            not this->hasComments() || this->numberOfComments() == 2,
            "Expected 0 or 2 comments but got ",
            this->numberOfComments()
        );

        boost::json::object entry0;
        if(this->hasComments()) {
            Detail::cfgWriteComments(entry0, GParsableI::splitComment(this->comment(0)));
        }
        Detail::cfgWriteEnumNames<par0_type>(entry0);
        entry0["default"] = Detail::cfgScalarToJson(def_val0_);
        entry0["value"] = Detail::cfgScalarToJson(par0_);

        boost::json::object entry1;
        if(this->hasComments()) {
            Detail::cfgWriteComments(entry1, GParsableI::splitComment(this->comment(1)));
        }
        Detail::cfgWriteEnumNames<par1_type>(entry1);
        entry1["default"] = Detail::cfgScalarToJson(def_val1_);
        entry1["value"] = Detail::cfgScalarToJson(par1_);

        boost::json::object group;
        group[GParsableI::optionName(0)] = std::move(entry0);
        group[GParsableI::optionName(1)] = std::move(entry1);
        root[combined_label_] = std::move(group);
    }

    /***************************************************************************/
    /**
	  * Executes a stored call-back function
	  */
    void executeCallBackFunction_() override {
        checkThat(
            call_back_func_ != nullptr,
            "Tried to execute call-back function without a stored function"
        );

        // Execute the function
        call_back_func_(par0_, par1_);
    }

    /***************************************************************************/

    par0_type par0_, def_val0_; ///< Holds the individual parameters and default values 0
    par1_type par1_, def_val1_; ///< Holds the individual parameters and default values 1

    std::string combined_label_; ///< Holds a path label for the combined JSON path

    std::move_only_function<void(par0_type, par1_type)>
        call_back_func_; ///< Holds the call-back function
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class wraps a std::vector of values (obviously of identical type).
 * The default vector may be empty -- that denotes a list-valued parameter which
 * is empty unless the user fills it in; it round-trips through a config file as "[]".
 *
 * @tparam parameter_type The element type of the wrapped parameter vector
 */
template <typename parameter_type>
class GFileVectorParsableParameterT : public GFileParsableI {
    // We want GParserBuilder to be able to call our load- and save functions and resetDefault()
    friend class GParserBuilder;

public:
    /***************************************************************************/
    /**
	  * Initializes the parameters
	  *
	  * @param option_name_var The option name of this parameter
	  * @param comment_var The comment associated with this parameter
	  * @param def_val The default values; par_cnt_ is seeded with these so a write before parsing emits one value per default
	  * @param is_essential_var Whether this is an essential (true) or secondary (false) parameter
	  */
    GFileVectorParsableParameterT(
        std::string const &option_name_var,
        std::string const &comment_var,
        std::vector<parameter_type> const &def_val,
        bool is_essential_var
    )
      : GFileParsableI(option_name_var, comment_var, is_essential_var)
      , def_val_cnt_(def_val)
      // Seeded with the defaults, so that writeConfigFile() emits a "value" for every "default"
      // entry before any parsing has filled par_cnt_.
      , par_cnt_(def_val) { /* nothing */
    }

    /***************************************************************************/
    /**
	  * The destructor
	  */
    ~GFileVectorParsableParameterT() override = default;

    // Prevent copying, moving and default construction
    GFileVectorParsableParameterT() = delete;
    GFileVectorParsableParameterT(GFileVectorParsableParameterT<parameter_type> const &) = delete;
    GFileVectorParsableParameterT(GFileVectorParsableParameterT<parameter_type> &&) = delete;
    GFileVectorParsableParameterT<parameter_type> &
    operator=(GFileVectorParsableParameterT<parameter_type> const &) = delete;
    GFileVectorParsableParameterT<parameter_type> &
    operator=(GFileVectorParsableParameterT<parameter_type> &&) = delete;

    /***************************************************************************/
    /**
	  * Allows to register a call-back function with this object
	  *
	  * @param call_back The function to be executed
	  */
    void
    registerCallBackFunction(std::move_only_function<void(std::vector<parameter_type>)> call_back) {
        checkThat(call_back != nullptr, "Tried to register an empty call-back function");

        call_back_func_ = std::move(call_back);
    }

private:
    /***************************************************************************/
    /**
	  * Resets the default values (GParserBuilder::resetFileParameterDefaults()). Keeps
	  * par_cnt_ in lock-step with the new defaults so a subsequent writeConfigFile()
	  * before parsing still emits one "value" per "default" entry.
	  *
	  * @param def_val The new default values, which also reseed the current parameter values
	  */
    void resetDefault(std::vector<parameter_type> const &def_val) {
        def_val_cnt_ = def_val;
        par_cnt_ = def_val;
    }

    /***************************************************************************/
    /**
	  * Loads this parameter's value from the parsed configuration document
	  *
	  * @param root The root JSON object of the parsed configuration
	  */
    void load_from(boost::json::object const &root) override {
        auto const *values = Detail::cfgEntryValue(root, GParsableI::optionName(0), true);
        if(values == nullptr) {
            // The key is absent from the file -- e.g. a newly-registered vector parameter, or an
            // update-in-place pass over a config written before this parameter existed. Keep the
            // defaults par_cnt_ was seeded with in the constructor. (A present key of the wrong
            // form was refused.)
            return;
        }

        // The values are present: replace the seeded defaults with the on-disk values.
        par_cnt_.clear();
        for(auto const &v : values->get_array()) {
            par_cnt_.push_back(
                Detail::cfgScalarFromJson<parameter_type>(v, GParsableI::optionName(0))
            );
        }
    }

    /***************************************************************************/
    /**
	  * Saves data to a JSON object, including comments. Default
	  * values are taken from the def_val_ vector, which may be empty (it is
	  * then written out as an empty "default"/"value" array).
	  *
	  * @param root The JSON object to which data should be saved
	  */
    void save_to(boost::json::object &root) const override {
        // Check that we have the right number of comments
        checkThat(
            not this->hasComments() || this->numberOfComments() == 1,
            "Expected 0 or 1 comment but got ",
            this->numberOfComments()
        );

        // An empty default is valid: it denotes a list-valued parameter that is empty unless the user fills
        // it in (e.g. a set of optional paths). save_to() and load_from() both round-trip it as "[]"; the
        // two loops below iterate def_val_cnt_ / par_cnt_ independently, so an empty vector is harmless.
        boost::json::object entry;
        if(this->hasComments()) {
            Detail::cfgWriteComments(entry, GParsableI::splitComment(this->comment(0)));
        }

        boost::json::array default_arr;
        default_arr.reserve(def_val_cnt_.size());
        for(auto const &def_val : def_val_cnt_) {
            default_arr.emplace_back(Detail::cfgScalarToJson(def_val));
        }

        boost::json::array value_arr;
        value_arr.reserve(par_cnt_.size());
        for(auto const &value : par_cnt_) {
            value_arr.emplace_back(Detail::cfgScalarToJson(value));
        }

        Detail::cfgWriteEnumNames<parameter_type>(entry);
        entry["default"] = std::move(default_arr);
        entry["value"] = std::move(value_arr);
        root[GParsableI::optionName(0)] = std::move(entry);
    }

    /***************************************************************************/
    /**
	  * Executes a stored call-back function
	  */
    void executeCallBackFunction_() override {
        checkThat(
            call_back_func_ != nullptr,
            "Tried to execute call-back function without a stored function"
        );

        // Execute the function
        call_back_func_(par_cnt_);
    }

    /***************************************************************************/

    std::vector<parameter_type> def_val_cnt_; ///< Holds default values
    std::vector<parameter_type> par_cnt_;     ///< Holds the parsed parameters

    std::move_only_function<void(std::vector<parameter_type>)>
        call_back_func_; ///< Holds the call-back function
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class wraps a std::array of values (obviously of identical type).
 * This class enforces a fixed number of items in the array.
 *
 * @tparam parameter_type The element type of the wrapped parameter array
 * @tparam N The fixed number of elements in the array
 */
template <typename parameter_type, std::size_t N>
class GFileArrayParsableParameterT : public GFileParsableI {
    // We want GParserBuilder to be able to call our load- and save functions and resetDefault()
    friend class GParserBuilder;

public:
    /***************************************************************************/
    /**
	  * Initializes the parameters
	  *
	  * @param option_name_var The option name of this parameter
	  * @param comment_var The comment associated with this parameter
	  * @param def_val The default values used when the option is absent from the configuration file
	  * @param is_essential_var Whether this is an essential (true) or secondary (false) parameter
	  */
    GFileArrayParsableParameterT(
        std::string const &option_name_var,
        std::string const &comment_var,
        std::array<parameter_type, N> const &def_val,
        bool is_essential_var
    )
      : GFileParsableI(option_name_var, comment_var, is_essential_var)
      , def_val_arr_(def_val)
      , par_arr_(def_val) { /* nothing */
    }

    /***************************************************************************/
    /**
	  * The destructor
	  */
    ~GFileArrayParsableParameterT() override = default;

    /***************************************************************************/
    // Prevent copying, moving and default construction
    GFileArrayParsableParameterT() = delete;
    GFileArrayParsableParameterT(GFileArrayParsableParameterT<parameter_type, N> const &) = delete;
    GFileArrayParsableParameterT(GFileArrayParsableParameterT<parameter_type, N> &&) = delete;
    GFileArrayParsableParameterT<parameter_type, N> &
    operator=(GFileArrayParsableParameterT<parameter_type, N> const &) = delete;
    GFileArrayParsableParameterT<parameter_type, N> &
    operator=(GFileArrayParsableParameterT<parameter_type, N> &&) = delete;

    /***************************************************************************/
    /**
	  * Allows to register a call-back function with this object
	  *
	  * @param call_back The function to be executed
	  */
    void registerCallBackFunction(
        std::move_only_function<void(std::array<parameter_type, N>)> call_back
    ) {
        checkThat(call_back != nullptr, "Tried to register an empty call-back function");

        call_back_func_ = std::move(call_back);
    }

private:
    /***************************************************************************/
    /**
	  * Resets the default values (GParserBuilder::resetFileParameterDefaults()). The
	  * current values are overwritten as well, as a configuration file would otherwise
	  * contain the "old" values.
	  *
	  * @param def_val_arr The new default values, which also overwrite the current parameter values
	  */
    void resetDefault(std::array<parameter_type, N> const &def_val_arr) {
        def_val_arr_ = def_val_arr;
        par_arr_ = def_val_arr;
    }

    /***************************************************************************/
    /**
	  * Loads this parameter's value from the parsed configuration document
	  *
	  * @param root The root JSON object of the parsed configuration
	  */
    void load_from(boost::json::object const &root) override {
        auto const *value = Detail::cfgEntryValue(root, GParsableI::optionName(0), true);
        if(value == nullptr) {
            return; // an absent key keeps the constructor-seeded defaults (a wrong form was refused)
        }
        auto const &values = value->get_array();
        if(values.size() != N) {
            Detail::cfgRefuseEntry(
                GParsableI::optionName(0),
                "a \"value\" array of exactly " + std::to_string(N) + " values, not " +
                    std::to_string(values.size()),
                *value
            );
        }
        for(std::size_t i = 0; i < N; ++i) {
            par_arr_.at(i) =
                Detail::cfgScalarFromJson<parameter_type>(values[i], GParsableI::optionName(0));
        }
    }

    /***************************************************************************/
    /**
	  * Saves data to a JSON object, including comments. Default
	  * values are taken from the def_val_ vector.
	  *
	  * @param root The JSON object to which data should be saved
	  */
    void save_to(boost::json::object &root) const override {
        // Check that we have the right number of comments
        checkThat(
            not this->hasComments() || this->numberOfComments() == 1,
            "Expected 0 or 1 comment but got ",
            this->numberOfComments()
        );

        // Do some error checking
        checkThat(not def_val_arr_.empty(), "You need to provide at least one default value");

        boost::json::object entry;
        if(this->hasComments()) {
            Detail::cfgWriteComments(entry, GParsableI::splitComment(this->comment(0)));
        }

        boost::json::array default_arr;
        default_arr.reserve(def_val_arr_.size());
        for(auto const &def_val : def_val_arr_) {
            default_arr.emplace_back(Detail::cfgScalarToJson(def_val));
        }

        boost::json::array value_arr;
        value_arr.reserve(par_arr_.size());
        for(auto const &value : par_arr_) {
            value_arr.emplace_back(Detail::cfgScalarToJson(value));
        }

        Detail::cfgWriteEnumNames<parameter_type>(entry);
        entry["default"] = std::move(default_arr);
        entry["value"] = std::move(value_arr);
        root[GParsableI::optionName(0)] = std::move(entry);
    }

    /***************************************************************************/
    /**
	  * Executes a stored call-back function
	  */
    void executeCallBackFunction_() override {
        checkThat(
            call_back_func_ != nullptr,
            "Tried to execute call-back function without a stored function"
        );

        // Execute the function
        call_back_func_(par_arr_);
    }

    /***************************************************************************/

    std::array<parameter_type, N> def_val_arr_; ///< Holds default values
    std::array<parameter_type, N> par_arr_;     ///< Holds the parsed parameters

    std::move_only_function<void(std::array<parameter_type, N>)>
        call_back_func_; ///< Holds the call-back function
};

/******************************************************************************/
/**
 * The name of the environment variable that names a directory below which GParserBuilder places the
 * configuration files of a process (see the comment of GParserBuilder)
 */
inline constexpr std::string_view CONFIG_BASENAME_ENV = "GEM_CONFIG_BASENAME";

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class implements a "parser builder", that allows to easily specify
 * the options that the parser should search for in a configuration file.
 * Results of the parsing process will be written directly into the supplied
 * variables. If not found, a default value will be used. Note that this
 * class assumes that the parameter_type can be streamed using operator<< or
 * operator>>
 *
 * Command-line options may be hidden (listed by --show_all, not by --help), grouped into sections of
 * the help text, flags or repeatable; a malformed command line throws GCommandLineError; an early
 * parse reads only the options known so far; givenExplicitly() tells a given option from a default.
 * A program that registers command-line options includes common/GCommandLineParser.hpp, which holds
 * the command-line proxies and Boost.ProgramOptions; the configuration files need only this header.
 *
 * The environment variable GEM_CONFIG_BASENAME (CONFIG_BASENAME_ENV), if it is set and not empty when a GParserBuilder is
 * constructed, names a directory below which parseConfigFile(), updateConfigFile() and
 * writeConfigFile() place their files: a relative path is resolved against it, an absolute one is
 * used as given. The directory is created if it does not exist. It lets the processes of a job keep
 * their configuration files outside their working directory without a change of the program.
 */
class GParserBuilder {
    // Registers the options whose value goes to a call-back (registerCLParameter())
    template <typename parameter_type>
    friend struct Detail::GCLCallBackOptionT;

public:
    /** @brief The default constructor; reads GEM_CONFIG_BASENAME (see the class comment) */
    GParserBuilder();

    /** @brief The destructor */
    virtual ~GParserBuilder() = default;

    // Prevent copying and moving
    GParserBuilder(GParserBuilder const &) = delete;
    GParserBuilder(GParserBuilder &&) = delete;
    GParserBuilder &operator=(GParserBuilder const &) = delete;
    GParserBuilder &operator=(GParserBuilder &&) = delete;

    /**
     * @brief Reads and parses a configuration file, applying the values to the registered options. A
     * missing file is created from defaults. Optionally hands the parsed JSON document back via the
     * second argument so callers can cache it. Throws if the file cannot be read or applied.
     */
    void parseConfigFile(
        std::filesystem::path const &config_file,
        boost::json::value *captured = nullptr
    );
    /**
     * @brief Whether a configuration file exists, at the place parseConfigFile() reads it from
     * (below the directory GEM_CONFIG_BASENAME names, if it is set); nothing is created
     */
    [[nodiscard]] bool configFileExists(std::filesystem::path const &config_file) const;
    /**
     * @brief Applies an already-parsed configuration document to the registered options (no file
     * access); runs the optional unknown-key diagnostic. Throws if an entry has the wrong form or
     * a value does not read as its type.
     */
    void loadFromDocument(
        boost::json::value const &root,
        std::filesystem::path const &config_path = {},
        bool run_unknown_key_check = true
    );
    /**
     * @brief Writes out a configuration file; an existing file is refused. The file is written as a
     * whole through a temporary file, so a reader never sees a part of it.
     */
    void writeConfigFile(
        std::filesystem::path const &config_file,
        std::string const &header = "",
        bool write_all = true
    ) const;
    /**
     * @brief Update-in-place: parse @p config_file (if it exists) into the registered options, then rewrite
     * it in canonical form -- stale keys (that no registered parameter consumes) dropped, existing values
     * preserved, newly-registered parameters emitted with their defaults, comments/order refreshed. A
     * missing file is created from defaults (same as parseConfigFile). The rewrite is atomic (a temp sibling
     * is written and then renamed over the target), and never runs during a build into the source tree
     * because it targets exactly the file it was given. Throws if the file cannot be read, applied or
     * rewritten.
     */
    void updateConfigFile(std::filesystem::path const &config_file, std::string const &header = "");
    /**
     * @brief Globally enables/disables update-in-place: when enabled, every successful parseConfigFile() that
     * read an existing file also rewrites it in canonical form (mirrors setCheckUnknownKeys). Call once at startup.
     */
    static void setUpdateInPlace(bool enabled);
    /** @brief Retrieves whether update-in-place is globally enabled */
    static bool updateInPlace();
    /**
     * @brief Globally enables/disables the creation-timestamp line in a generated config's header (default:
     * enabled). Disable it to produce byte-stable, reproducible output -- e.g. for a config set that is
     * checked into version control (the config-reference tree), where a changing timestamp would show as a
     * spurious diff on every regeneration. Call once at startup.
     */
    static void setEmitTimestamp(bool enabled);
    /** @brief Retrieves whether the header creation-timestamp line is emitted */
    static bool emitTimestamp();
    /** @brief Globally enables/disables the unknown-configuration-key check (default: enabled; refuses, or warns about, config keys no registered parameter consumes -- see setUnknownKeyIsError()). */
    static void setCheckUnknownKeys(bool enabled);
    /** @brief Retrieves whether the unknown-configuration-key diagnostic is enabled */
    static bool checkUnknownKeys();
    /** @brief Globally selects whether an unknown configuration-file key is an error (true, the default) or a warning (false; a program's --ignore_unknown_keys). Either names the nearest known key. Only takes effect when the check is enabled. Call once at startup. */
    static void setUnknownKeyIsError(bool is_error);
    /** @brief Retrieves whether unknown configuration-file keys are treated as an error */
    static bool unknownKeyIsError();
    /**
     * @brief Restores the four process-wide switches (update-in-place, the creation timestamp, the
     * unknown-key check and whether an unknown key is an error) to their defaults. Meant for tests,
     * which share one process: a test that sets a switch calls it when it is done.
     */
    static void resetProcessSettings();
    /** @brief Provides information on the number of file configuration options stored in this class */
    [[nodiscard]] std::size_t numberOfFileOptions() const;

    /** @brief Parses the command line for options; throws GCommandLineError if it is malformed */
    bool parseCommandLine(int argc, char **argv, bool verbose = false);
    /**
     * @brief Reads the command-line options registered so far and ignores all others, without
     * error (an early parse, no help); throws GCommandLineError if a known option is malformed
     */
    void parseKnownOptions(int argc, char **argv);
    /** @brief Whether the last parse found the option on the command line, not its default */
    [[nodiscard]] bool givenExplicitly(std::string const &option_name) const;
    /**
     * @brief Starts a section of the help text: the command-line options registered from now on
     * are listed under @p caption, the hidden ones (--show_all) under @p hidden_caption if given
     */
    void beginCLSection(std::string const &caption, std::string const &hidden_caption = "");
    /** @brief Registers a flag, an option without a value: @p flag is true if it is given */
    GCLParsableI &registerCLFlag(
        std::string const &option_name,
        bool &flag,
        std::string const &comment = std::string()
    );
    /** @brief Provides information on the number of command line configuration options stored in this class */
    [[nodiscard]] std::size_t numberOfCLOptions() const;

    /***************************************************************************/
    /**
	  * Allows to retrieve a GFileParsableI-derivative by name and to convert it to
	  * the derived type. This allows us to selectively change properties of these
	  * objects.
	  *
	  * @tparam file_parsable_derivative_type The concrete GFileParsableI-derived type to cast to
	  * @param option_name The first option name identifying the desired file parameter
	  * @return A shared pointer to the matching parameter cast to the requested type, or an empty pointer if none matches
	  */
    template <typename file_parsable_derivative_type>
    std::shared_ptr<file_parsable_derivative_type>
    file_at(std::string const &option_name) { // NOLINT(misc-unused-parameters)
        auto const it = findProxyByName_(file_parameter_proxies_, option_name);
        if(it != file_parameter_proxies_.end()) {
            return std::dynamic_pointer_cast<file_parsable_derivative_type>(*it);
        }

        return {};
    }

    /////////////////////////////////////////////////////////////////////////////
    /***************************************************************************/
    /**
	  * Adds a single parameter of configurable type to the collection. When
	  * this parameter has been read using parseConfigFile, a call-back
	  * function is executed.
	  *
	  * @tparam parameter_type The type of the parameter being registered
	  * @param option_name The name of the option
	  * @param def_val A default value used if the parameter is absent from the configuration file
	  * @param call_back The function to be executed with the parsed value
	  * @param is_essential Whether this is an essential or a secondary parameter
	  * @param comment A comment to be associated with the parameter in configuration files
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type>
    GParsableI &registerFileParameter(
        std::string const &option_name,
        const parameter_type &def_val,
        std::move_only_function<void(parameter_type)> call_back,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::string const &comment = std::string()
    ) {
        checkFileKeyFree_(option_name, option_name);

        auto const single_parm_ptr =
            std::make_shared<GFileSingleParsableParameterT<parameter_type>>(
                option_name,
                comment,
                is_essential,
                def_val
            );

        single_parm_ptr->registerCallBackFunction(std::move(call_back));

        // Add to the proxy store
        file_parameter_proxies_.push_back(single_parm_ptr);
        return *single_parm_ptr;
    }

    /***************************************************************************/
    /**
	  * Adds a parameter with a configurable type to the collection.
	  *
	  * @tparam parameter_type The type of the parameter being registered
	  * @param option_name The name of the option
	  * @param parameter The parameter into which the value will be written
	  * @param def_val A default value to be used if the corresponding parameter was not found in the configuration file
	  * @param is_essential A boolean which indicates whether this is an essential or a secondary parameter
	  * @param comment A comment to be associated with the parameter in configuration files
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type>
    GParsableI &registerFileParameter(
        std::string const &option_name,
        parameter_type &parameter,
        parameter_type const &def_val,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::string const &comment = std::string()
    ) {
        // Assigning to the caller's reference is a special case of the callback proxy. The
        // reference must outlive this parser builder.
        return registerFileParameter<parameter_type>(
            option_name,
            def_val,
            [&parameter](parameter_type v) { parameter = std::move(v); },
            is_essential,
            comment
        );
    }

    /***************************************************************************/
    /**
	  * Allows to reset default values. This is useful, if a derived class needs
	  * a different default value in configuration files. This function is meant
	  * to be called before any parsing takes place, as the par_-value will be
	  * overwritten as well.
	  *
	  * @tparam parameter_type The type of the parameter whose default is reset
	  * @param option_name The name of the option whose default value should be reset
	  * @param def_val The new default value
	  */
    template <typename parameter_type>
    void resetFileParameterDefaults(std::string const &option_name, parameter_type def_val) {
        // Retrieve the parameter object with this name
        std::shared_ptr<GFileSingleParsableParameterT<parameter_type>> const parm_object =
            file_at<GFileSingleParsableParameterT<parameter_type>>(option_name);
        checkThat(
            parm_object != nullptr,
            "resetFileParameterDefaults(): no file parameter \"",
            option_name,
            "\" of a single value of the type of the new default is registered"
        );

        // Reset the default value
        parm_object->resetDefault(def_val);
    }

    /////////////////////////////////////////////////////////////////////////////
    /***************************************************************************/
    /**
	  * Adds two parameters of configurable types to the collection. When
	  * these parameters have been read using parseConfigFile, a call-back
	  * function will be executed.
	  *
	  * @tparam par1_type The type of the first parameter
	  * @tparam par2_type The type of the second parameter
	  * @param option_name1 The name of the first option
	  * @param option_name2 The name of the second option
	  * @param def_val1 The default value of the first parameter
	  * @param def_val2 The default value of the second parameter
	  * @param call_back The function to be executed with both parsed values
	  * @param combined_label The JSON group label under which both sub-options are nested
	  * @param is_essential Whether this is an essential or a secondary parameter
	  * @param comment1 A comment to be associated with the first parameter
	  * @param comment2 A comment to be associated with the second parameter
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename par1_type, typename par2_type>
    // NOLINTNEXTLINE(readability-function-size) -- combined two-parameter file registration needs both parameters' name/default/comment plus the shared call-back and label; the parameter count is the API, not splittable
    GParsableI &registerFileParameter(
        std::string const &option_name1,
        std::string const &option_name2,
        const par1_type &def_val1,
        const par2_type &def_val2,
        std::move_only_function<void(par1_type, par2_type)> call_back,
        std::string const &combined_label,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::string const &comment1 = std::string(),
        std::string const &comment2 = std::string()
    ) {
        checkFileKeyFree_(option_name1, combined_label);
        checkThat(
            option_name1 != option_name2,
            "A combined parameter cannot hold two parameters named \"",
            option_name1,
            "\""
        );

        auto const comb_parm_ptr =
            std::make_shared<GFileCombinedParsableParameterT<par1_type, par2_type>>(
                option_name1,
                comment1,
                def_val1,
                option_name2,
                comment2,
                def_val2,
                is_essential,
                combined_label
            );

        comb_parm_ptr->registerCallBackFunction(std::move(call_back));

        // Add to the proxy store
        file_parameter_proxies_.push_back(comb_parm_ptr);
        return *comb_parm_ptr;
    }

    /***************************************************************************/
    /**
	  * Allows to reset default values. This is useful, if a derived class needs
	  * a different default value in configuration files. Note that we only need
	  * the first option name here, but two default values. This function is meant
	  * to be called before any parsing takes place, as the par_-value will be
	  * overwritten as well.
	  *
	  * @tparam par1_type The type of the first parameter
	  * @tparam par2_type The type of the second parameter
	  * @param option_name1 The name of the first option, which identifies the combined parameter
	  * @param def_val1 The new default value for the first parameter
	  * @param def_val2 The new default value for the second parameter
	  */
    template <typename par1_type, typename par2_type>
    void resetFileParameterDefaults(
        std::string const &option_name1,
        par1_type def_val1,
        par2_type def_val2
    ) {
        // Retrieve the parameter object with this name
        std::shared_ptr<GFileCombinedParsableParameterT<par1_type, par2_type>> const parm_object =
            file_at<GFileCombinedParsableParameterT<par1_type, par2_type>>(option_name1);
        checkThat(
            parm_object != nullptr,
            "resetFileParameterDefaults(): no combined file parameter whose first option is \"",
            option_name1,
            "\" is registered with the types of the two new defaults"
        );

        // Reset the default value (this function counts the two from 1, resetDefault() from 0)
        // NOLINTNEXTLINE(readability-suspicious-call-argument)
        parm_object->resetDefault(def_val1, def_val2);
    }

    /////////////////////////////////////////////////////////////////////////////
    /***************************************************************************/
    /**
	  * Adds a vector of configurable type to the collection, using a
	  * call-back function
	  *
	  * @tparam parameter_type The element type of the parameter vector
	  * @param option_name The name of the option
	  * @param def_val The default values used if the parameter is absent from the configuration file
	  * @param call_back The function to be executed with the parsed vector
	  * @param is_essential Whether this is an essential or a secondary parameter
	  * @param comment A comment to be associated with the parameter in configuration files
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type>
    GParsableI &registerFileParameter(
        std::string const &option_name,
        std::vector<parameter_type> const &def_val,
        std::move_only_function<void(std::vector<parameter_type>)> call_back,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::string const &comment = std::string()
    ) {
        checkFileKeyFree_(option_name, option_name);

        auto const vec_parm_ptr = std::make_shared<GFileVectorParsableParameterT<parameter_type>>(
            option_name,
            comment,
            def_val,
            is_essential
        );

        vec_parm_ptr->registerCallBackFunction(std::move(call_back));

        // Add to the proxy store
        file_parameter_proxies_.push_back(vec_parm_ptr);
        return *vec_parm_ptr;
    }

    /***************************************************************************/
    /**
	  * Adds a reference to a vector of configurable type to the collection
	  *
	  * @tparam parameter_type The element type of the parameter vector
	  * @param option_name The name of the option
	  * @param stored_reference The vector to which the parsed values will be assigned
	  * @param def_val The default values used if the parameter is absent from the configuration file
	  * @param is_essential Whether this is an essential or a secondary parameter
	  * @param comment A comment to be associated with the parameter in configuration files
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type>
    GParsableI &registerFileParameter(
        std::string const &option_name,
        std::vector<parameter_type> &stored_reference,
        std::vector<parameter_type> const &def_val,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::string const &comment = std::string()
    ) {
        // Assigning to the caller's reference is a special case of the callback proxy.
        return registerFileParameter<parameter_type>(
            option_name,
            def_val,
            [&stored_reference](std::vector<parameter_type> v) { stored_reference = std::move(v); },
            is_essential,
            comment
        );
    }

    /***************************************************************************/
    /**
	  * Allows to reset default values. This is useful, if a derived class needs
	  * a different default value in configuration files. This function is meant
	  * to be called before any parsing takes place, as the par_-value will be
	  * overwritten as well.
	  *
	  * @tparam parameter_type The element type of the parameter vector
	  * @param option_name The name of the option whose default values should be reset
	  * @param def_val The new default values
	  */
    template <typename parameter_type>
    void resetFileParameterDefaults(
        std::string const &option_name,
        std::vector<parameter_type> const &def_val
    ) {
        // Retrieve the parameter object with this name
        std::shared_ptr<GFileVectorParsableParameterT<parameter_type>> const parm_object =
            file_at<GFileVectorParsableParameterT<parameter_type>>(option_name);
        checkThat(
            parm_object != nullptr,
            "resetFileParameterDefaults(): no vector file parameter \"",
            option_name,
            "\" is registered with the element type of the new defaults"
        );

        // Reset the default value
        parm_object->resetDefault(def_val);
    }

    /////////////////////////////////////////////////////////////////////////////
    /***************************************************************************/
    /**
	  * Adds an array of configurable type but fixed size to the collection.
	  * This allows to make sure that a given amount of configuration options
	  * must be available.
	  *
	  * @tparam parameter_type The element type of the parameter array
	  * @tparam N The fixed number of elements in the array
	  * @param option_name The name of the option
	  * @param def_val The default values used if the parameter is absent from the configuration file
	  * @param call_back The function to be executed with the parsed array
	  * @param is_essential Whether this is an essential or a secondary parameter
	  * @param comment A comment to be associated with the parameter in configuration files
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type, std::size_t N>
    GParsableI &registerFileParameter(
        std::string const &option_name,
        std::array<parameter_type, N> const &def_val,
        std::move_only_function<void(std::array<parameter_type, N>)> call_back,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::string const &comment = std::string()
    ) {
        checkFileKeyFree_(option_name, option_name);

        auto const array_parm_ptr =
            std::make_shared<GFileArrayParsableParameterT<parameter_type, N>>(
                option_name,
                comment,
                def_val,
                is_essential
            );

        // Register the call back function
        array_parm_ptr->registerCallBackFunction(std::move(call_back));

        // Add to the proxy store
        file_parameter_proxies_.push_back(array_parm_ptr);
        return *array_parm_ptr;
    }

    /***************************************************************************/
    /**
	  * Adds a reference to an array of configurable type but fixed size
	  * to the file parameter collection
	  *
	  * @tparam parameter_type The element type of the parameter array
	  * @tparam N The fixed number of elements in the array
	  * @param option_name The name of the option
	  * @param stored_reference The array to which the parsed values will be assigned
	  * @param def_val The default values used if the parameter is absent from the configuration file
	  * @param is_essential Whether this is an essential or a secondary parameter
	  * @param comment A comment to be associated with the parameter in configuration files
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type, std::size_t N>
    GParsableI &registerFileParameter(
        std::string const &option_name,
        std::array<parameter_type, N> &stored_reference,
        std::array<parameter_type, N> const &def_val,
        bool is_essential = Gem::Common::VAR_IS_ESSENTIAL,
        std::string const &comment = std::string()
    ) {
        // Assigning to the caller's reference is a special case of the callback proxy.
        return registerFileParameter<parameter_type, N>(
            option_name,
            def_val,
            [&stored_reference](std::array<parameter_type, N> v) {
                stored_reference = std::move(v);
            },
            is_essential,
            comment
        );
    }

    /***************************************************************************/
    /**
	  * Allows to reset default values. This is useful, if a derived class needs
	  * a different default value in configuration files. This function is meant
	  * to be called before any parsing takes place, as the par_-value will be
	  * overwritten as well.
	  *
	  * @tparam parameter_type The element type of the parameter array
	  * @tparam N The fixed number of elements in the array
	  * @param option_name The name of the option whose default values should be reset
	  * @param def_val The new default values
	  */

    template <typename parameter_type, std::size_t N>
    void resetFileParameterDefaults(
        std::string const &option_name,
        std::array<parameter_type, N> const &def_val
    ) {
        // Retrieve the parameter object with this name
        std::shared_ptr<GFileArrayParsableParameterT<parameter_type, N>> const parm_object =
            file_at<GFileArrayParsableParameterT<parameter_type, N>>(option_name);
        checkThat(
            parm_object != nullptr,
            "resetFileParameterDefaults(): no array file parameter \"",
            option_name,
            "\" of ",
            N,
            " values is registered with the element type of the new defaults"
        );

        // Reset the default value
        parm_object->resetDefault(def_val);
    }

    /////////////////////////////////////////////////////////////////////////////
    /***************************************************************************/
    /**
	  * Adds a reference to a configurable type to the command line parameters.
	  *
	  * This and the overloads below (an option without a default, with a call-back, given several
	  * times) are the parser's own entry for command-line options, on which registerCLSettings()
	  * (common/GSettings.hpp) is built. A program declares its own options as a settings struct
	  * with keys() and registers them with registerCLSettings(gpb, options).
	  *
	  * @tparam parameter_type The type of the command-line parameter
	  * @param option_name The name of the option
	  * @param parameter The variable to which the parsed value will be assigned
	  * @param def_val The default value used if the option is absent from the command line
	  * @param comment A comment to be shown in the command-line help
	  * @param implicit_allowed Whether the option may be given without a value (e.g. --server vs --server=true)
	  * @param impl_val The implicit value used when only the option name is given
	  * @return A reference to the registered parameter proxy, to allow further configuration
	  */
    template <typename parameter_type>
    GCLParsableI &registerCLParameter(
        std::string const &option_name,
        parameter_type &parameter,
        parameter_type const &def_val,
        std::string const &comment = std::string(),
        bool implicit_allowed = GCL_IMPLICIT_NOT_ALLOWED,
        const parameter_type &impl_val = GDefaultValueT<parameter_type>::value()
    ) {
        checkNotRegistered_(option_name, cl_parameter_proxies_);

        return addCLProxy_(
            std::make_shared<GCLReferenceParsableParameterT<parameter_type>>(
                parameter,
                option_name,
                comment,
                def_val,
                implicit_allowed,
                impl_val
            )
        );
    }

    /***************************************************************************/
    /**
     * @brief Adds an option without a default: @p parameter receives a value only if the option is
     * given, and stays as it was otherwise (so that "not given" needs no reserved value). Defined
     * in common/GCommandLineParser.hpp.
     */
    template <typename parameter_type>
    GCLParsableI &registerCLParameter(
        std::string const &option_name,
        std::optional<parameter_type> &parameter,
        std::string const &comment = std::string(),
        std::optional<std::type_identity_t<parameter_type>> const &implicit_value = std::nullopt
    );

    /***************************************************************************/
    /**
     * @brief Adds an option whose value goes to @p call_back after the parse, @p def_val if the
     * option is not given (the command-line twin of the file parameter with a call-back). The
     * library provides it for the types of Detail::GCLCallBackOptionT; another type (an
     * enumeration of the program) needs common/GCommandLineParser.hpp where it is registered.
     */
    template <typename parameter_type>
    GCLParsableI &registerCLParameter(
        std::string const &option_name,
        parameter_type const &def_val,
        std::move_only_function<void(parameter_type)> call_back,
        std::string const &comment = std::string()
    ) {
        return Detail::GCLCallBackOptionT<parameter_type>::registerOption(
            *this,
            option_name,
            def_val,
            std::move(call_back),
            comment
        );
    }

    /***************************************************************************/
    /**
     * @brief Adds an option that may be given several times (--module a --module b); @p values
     * receives all values in order, @p def_val if the option is not given. Defined in
     * common/GCommandLineParser.hpp.
     */
    template <typename parameter_type>
    GCLParsableI &registerCLRepeatableParameter(
        std::string const &option_name,
        std::vector<parameter_type> &values,
        std::string const &comment = std::string(),
        std::vector<parameter_type> const &def_val = {}
    );

private:
    /***************************************************************************/
    /**
     * @brief Locates the proxy registered under @p option_name, or the end iterator.
     *
     * The one place that states how a proxy is identified: by its FIRST option name. Both users --
     * the duplicate-registration guard below and file_at()'s retrieval -- ask exactly that
     * question, and spelling the predicate twice is how the two would eventually come to disagree
     * about it.
     * @tparam proxy_vector_type The proxy-vector type (file or command-line proxies; const or not)
     * @param proxies The proxy store to search
     * @param option_name The (first) option name to look for
     * @return An iterator to the matching proxy, or proxies.end() if there is none
     */
    template <typename proxy_vector_type>
    static auto findProxyByName_(proxy_vector_type &proxies, std::string const &option_name) {
        return std::ranges::find_if(proxies, [&](auto const &candidate_ptr) {
            return (candidate_ptr->GParsableI::optionName(0) == option_name);
        });
    }

    /***************************************************************************/
    /**
     * @brief The check shared by every registration overload (a file parameter's through
     * checkFileKeyFree_()): throws if an option of the given name was already registered in
     * @p proxies.
     * @tparam proxy_vector_type The proxy-vector type (file or command-line proxies)
     * @param option_name The (first) option name about to be registered
     * @param proxies The proxy store to look in
     * @param place The place of the registration (defaulted to the caller's location)
     */
    template <typename proxy_vector_type>
    static void checkNotRegistered_(
        std::string const &option_name,
        proxy_vector_type const &proxies,
        std::source_location const &place = std::source_location::current()
    ) {
        checkThat(
            GCheckCondition(findProxyByName_(proxies, option_name) == proxies.end(), place),
            "Parameter ",
            option_name,
            " has already been registered"
        );
    }

    /***************************************************************************/
    /**
     * @brief The check of every file-parameter registration: besides the option name (see
     * checkNotRegistered_()), the key the new parameter writes at the top of the configuration file
     * -- its option name, or the group label of a combined parameter -- must be free: neither the
     * key of another file parameter nor "header", the key of the file's header. Two parameters with
     * one key would write the same entry, and the later one would replace the earlier one.
     * @param option_name The (first) option name about to be registered
     * @param top_level_key The configuration-file key the new parameter writes
     * @param place The place of the registration (defaulted to the caller's location)
     */
    void checkFileKeyFree_(
        std::string const &option_name,
        std::string const &top_level_key,
        std::source_location const &place = std::source_location::current()
    ) const {
        checkNotRegistered_(option_name, file_parameter_proxies_, place);
        bool const is_header = (top_level_key == "header");
        checkThat(
            GCheckCondition(
                not is_header && std::ranges::none_of(
                                     file_parameter_proxies_,
                                     [&](auto const &proxy_ptr) {
                                         return proxy_ptr->topLevelConfigKey() == top_level_key;
                                     }
                                 ),
                place
            ),
            "The configuration-file key \"",
            top_level_key,
            "\" is already taken",
            is_header
                ? " by the header of the file"
                : " by another parameter (a parameter name or the label of a combined parameter)"
        );
    }

    /***************************************************************************/

    // Plain ordered vectors on purpose, not a keyed store: REGISTRATION ORDER IS THE CONTRACT --
    // it is the order options are emitted in a written configuration file, which a user reads and
    // diffs. A hash map would destroy it, and lookup is not the hot path (a handful of options,
    // consulted at registration and at retrieval, never in an iteration loop), so the linear
    // findProxyByName_() above is the right shape. Single-threaded by construction: a parser
    // builder belongs to the one object being configured (Inv 2 governs thread-safe primitives).
    std::vector<std::shared_ptr<GFileParsableI>>
        file_parameter_proxies_; ///< Holds file parameter proxies, in registration order
    std::vector<std::shared_ptr<GCLParsableI>>
        cl_parameter_proxies_; ///< Holds command line parameter proxies, in registration order

    /** A section of the help text (beginCLSection()) */
    struct CLSection {
        std::string caption; ///< The heading of the options --help lists
        std::string
            // NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
            hiddenCaption; ///< The heading of the hidden options; empty: listed under caption
    };
    std::vector<CLSection>
        cl_sections_; ///< The sections of the help text, in the order they were begun
    std::set<std::string>
        given_explicitly_; ///< The options the last parse found on the command line (long names)

    std::filesystem::path
        config_base_dir_; ///< The directory GEM_CONFIG_BASENAME names; empty if it was not set

    /** @brief The path of a configuration file below config_base_dir_ (as given if it is empty) */
    [[nodiscard]] std::filesystem::path
    belowBaseDir_(std::filesystem::path const &config_file) const;

    /** @brief Stores a command-line proxy in the current section of the help text */
    GCLParsableI &addCLProxy_(std::shared_ptr<GCLParsableI> proxy);
    /**
     * @brief Adds the command-line options to @p desc, grouped by section; with @p show_all the
     * hidden ones too, with @p with_help --help and --show_all at the head of the first section
     */
    void describeCLOptions_(
        boost::program_options::options_description &desc,
        bool show_all,
        bool with_help
    ) const;
    /** @brief The text --help prints for the program @p usage_string names */
    [[nodiscard]] std::string helpText_(std::string const &usage_string) const;
    /**
     * @brief Parses the command line against @p desc, records the options given, assigns the
     * values; throws GCommandLineError if it is malformed
     */
    boost::program_options::variables_map parseAgainst_(
        int argc,
        char **argv,
        boost::program_options::options_description const &desc,
        std::string const &usage_string,
        bool permissive
    );

    /**
     * @brief Shared implementation of parseConfigFile()/updateConfigFile(): reads @p config_file (creating
     * it from defaults if absent), applies it to the registered options and, when @p do_rewrite is set and
     * the file already existed, rewrites it in canonical form; throws on any failure.
     */
    void doParseConfigFile_(
        std::filesystem::path const &config_file,
        boost::json::value *captured,
        bool do_rewrite,
        std::string const &rewrite_header = ""
    );
    /**
     * @brief The unknown-key diagnostic of loadFromDocument(): warns about (or refuses) each key of
     * @p obj that no registered parameter consumes, naming the nearest known key
     */
    void checkUnknownKeys_(
        boost::json::object const &obj,
        std::filesystem::path const &config_path
    ) const;
    /**
     * @brief Resolves @p config_file against the configured base directory (creating the directory if
     * absent), creates the file from defaults if it does not yet exist, and validates an existing file
     * (regular file, ".json" extension). Sets @p file_existed and returns the resolved path.
     */
    std::filesystem::path
    resolveConfigPathAndEnsureFile(std::filesystem::path const &config_file, bool &file_existed);
    /**
     * @brief Update-in-place rewrite: reports on-disk keys no registered parameter consumes, then rewrites
     * @p config_path in canonical form (using @p root's current values / @p rewrite_header).
     */
    void reportAndRewriteConfigFile(
        boost::json::value const &root,
        std::filesystem::path const &config_path,
        std::string const &rewrite_header
    );
    /**
     * @brief Builds the canonical configuration document (header + one entry per registered file
     * option: value = the current parsed/default value, default = the registered default). Shared by
     * writeConfigFile() and the update-in-place rewrite.
     */
    [[nodiscard]] boost::json::value
    buildConfigDocument_(std::string const &header, bool write_all) const;
    /**
     * @brief Writes the configuration file from the registered options (creating its directory),
     * replacing it as a whole; without the no-overwrite guard of writeConfigFile(), so that processes
     * that create one missing file at the same time all succeed.
     */
    void createConfigFile_(
        std::filesystem::path const &config_file,
        std::string const &header,
        bool write_all
    ) const;
    /**
     * @brief Atomically replaces @p config_file with the pretty-printed serialization of @p document
     * (Gem::Common::replaceFileAtomically()); used by the creation of a missing file and by the
     * update path, which are the callers that may overwrite a file.
     */
    void atomicReplaceConfigFile_(
        std::filesystem::path const &config_file,
        boost::json::value const &document
    ) const;

    static std::mutex
        configfile_parser_mutex_; ///< Synchronization of access to configuration files (may only happen serially)
    // The four process-wide switches (see resetProcessSettings() for their defaults). Process-wide by
    // design: --update_configs, for one, applies to every configuration file of the process. Atomic,
    // because parsers on several threads read them.
    static std::atomic<bool>
        unknown_key_is_error_; ///< If true, an unknown configuration-file key throws instead of warning
    static std::atomic<bool>
        check_unknown_keys_; ///< If true, a genuine config-file parse warns about keys no registered parameter consumes (group-aware, runs once per parse)
    static std::atomic<bool>
        update_in_place_; ///< If true, a successful parseConfigFile() that read an existing file also rewrites it in canonical form
    static std::atomic<bool>
        emit_timestamp_; ///< If true, a generated config's header carries a creation timestamp (disable for byte-stable, version-controlled output)
};

/******************************************************************************/
namespace Detail {
/**
 * @brief The registration of an option whose value goes to a call-back
 * (GParserBuilder::registerCLParameter()). It needs Boost.ProgramOptions, so it is defined in
 * common/GCommandLineParser.hpp, and the library instantiates it for the types listed below: a
 * translation unit that includes only this header (one that builds a GSettingsListT, say) links
 * for them. An option of another type needs common/GCommandLineParser.hpp where it is registered.
 *
 * @tparam parameter_type The type of the value
 */
template <typename parameter_type>
struct GCLCallBackOptionT {
    /**
     * @brief The body of GParserBuilder::registerCLParameter() with a call-back, on @p gpb
     * (documented at its definition in common/GCommandLineParser.hpp)
     */
    static GCLParsableI &registerOption(
        GParserBuilder &gpb,
        std::string const &option_name,
        parameter_type const &def_val,
        std::move_only_function<void(parameter_type)> call_back,
        std::string const &comment
    );
};

// The types the library instantiates it for (GParserBuilder.cpp holds the same list)
extern template struct GCLCallBackOptionT<bool>;
extern template struct GCLCallBackOptionT<std::int8_t>;
extern template struct GCLCallBackOptionT<std::uint8_t>;
extern template struct GCLCallBackOptionT<std::int16_t>;
extern template struct GCLCallBackOptionT<std::uint16_t>;
extern template struct GCLCallBackOptionT<std::int32_t>;
extern template struct GCLCallBackOptionT<std::uint32_t>;
extern template struct GCLCallBackOptionT<std::int64_t>;
extern template struct GCLCallBackOptionT<std::uint64_t>;
extern template struct GCLCallBackOptionT<float>;
extern template struct GCLCallBackOptionT<double>;
extern template struct GCLCallBackOptionT<std::string>;
extern template struct GCLCallBackOptionT<std::chrono::nanoseconds>;
extern template struct GCLCallBackOptionT<std::chrono::microseconds>;
extern template struct GCLCallBackOptionT<std::chrono::milliseconds>;
extern template struct GCLCallBackOptionT<std::chrono::seconds>;
extern template struct GCLCallBackOptionT<std::chrono::minutes>;
extern template struct GCLCallBackOptionT<std::chrono::hours>;
extern template struct GCLCallBackOptionT<GHmsDuration>;
extern template struct GCLCallBackOptionT<GNumberOrAuto>;
} /* namespace Detail */

/******************************************************************************/
} /* namespace Gem::Common */
