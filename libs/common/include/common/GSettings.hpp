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

// Standard header files go here
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>

// Geneva header files go here
#include "common/GCommonEnums.hpp" // VAR_IS_ESSENTIAL
#include "common/GParserBuilder.hpp"

/******************************************************************************/
/**
 * @file
 * One description per settings struct. A plain struct of settings states each of its keys once, in
 * a static member function settings() that returns a tuple of setting() entries (the key, the
 * member, the comment). The functions below derive from that tuple what was written by hand per
 * struct before: the registration of the file parameters (registerFileSettings()), of the
 * command-line options (registerCLSettings()), the merge of the options given explicitly into a
 * struct chosen in code (mergeGivenSettings()), and reading and writing the struct's file
 * (readSettings(), writeSettings()).
 *
 * @code
 *   struct MySettings {
 *       std::size_t par_dim = 2;                  // the default, stated once
 *       std::chrono::milliseconds lease{0};        // a duration: its count in the file
 *       static auto settings() {
 *           using Gem::Common::setting;
 *           return std::make_tuple(
 *               setting("par_dim", &MySettings::par_dim, "Number of parameters"),
 *               setting("lease_ms", &MySettings::lease, "The lease (ms; 0: none)")
 *           );
 *       }
 *   };
 *   const auto s = Gem::Common::readSettings<MySettings>("./config/MySettings.json");
 * @endcode
 *
 * The key is a string of the entry, never derived from the member's name: a key is a format
 * contract that a user's files and command lines hold. The struct stays an aggregate. An optional
 * member function @c void @c check() @c const of the struct, which throws if the values do not fit
 * together, runs after readSettings() has read the file. Nothing here holds state: the functions
 * are templates over the struct.
 *
 * registerCLSettings() needs the command-line proxies: a translation unit that calls it includes
 * common/GCommandLineParser.hpp as well (this header leaves Boost.ProgramOptions out, as
 * GParserBuilder.hpp does).
 */

namespace Gem::Common {

/******************************************************************************/
/**
 * @brief One entry of a settings struct's description: the key, the member it is bound to and the
 * comment, and on the command line an optional default of its own and whether --help lists it.
 * Made by setting().
 *
 * @tparam struct_type The settings struct
 * @tparam value_type The type of the member
 */
template <typename struct_type, typename value_type>
class GSettingT {
public:
    /** @brief The settings struct */
    using owner_type = struct_type;
    /** @brief The type of the member */
    using member_type = value_type;

    /**
     * @brief Binds a key to a member
     * @param key The key in the file and the name of the option on the command line
     * @param member The member of the struct the value is read into
     * @param comment The comment of the file entry and the help text of the option
     */
    GSettingT(std::string_view key, value_type struct_type::*member, std::string_view comment)
      : key_(key)
      , member_(member)
      , comment_(comment) { /* nothing */
    }

    /**
     * @brief The same entry with a default of its own on the command line (the struct's value
     * stays the default in the file and in code)
     * @param value The default of the option
     * @return The entry
     */
    [[nodiscard]] GSettingT commandLineDefault(value_type value) const {
        GSettingT entry = *this;
        entry.cl_default_ = std::move(value);
        return entry;
    }
    /** @brief The same entry, listed only under --showAll, not under --help @return The entry */
    [[nodiscard]] GSettingT hidden() const {
        GSettingT entry = *this;
        entry.hidden_ = true;
        return entry;
    }

    /** @brief The key @return It */
    [[nodiscard]] std::string key() const {
        return std::string(key_);
    }
    /** @brief The member the value is read into @return The pointer to the member */
    [[nodiscard]] value_type struct_type::*member() const {
        return member_;
    }
    /** @brief The comment @return It */
    [[nodiscard]] std::string comment() const {
        return std::string(comment_);
    }
    /** @brief The default of the option, if it has one of its own @return It, or nothing */
    [[nodiscard]] const std::optional<value_type> &commandLineDefault() const {
        return cl_default_;
    }
    /** @brief Whether --help leaves the option out @return true if it does */
    [[nodiscard]] bool isHidden() const {
        return hidden_;
    }

private:
    std::string_view key_;                 ///< The key (a string literal of the description)
    value_type struct_type::*member_;      ///< The member
    std::string_view comment_;             ///< The comment (a string literal of the description)
    std::optional<value_type> cl_default_; ///< The command line's own default, if any
    bool hidden_ = false;                  ///< Whether --help leaves the option out
};

/******************************************************************************/
/**
 * @brief An entry of a settings struct's description (see GSettingT)
 * @tparam struct_type The settings struct (deduced)
 * @tparam value_type The type of the member (deduced)
 * @param key The key in the file and the name of the option on the command line
 * @param member The member the value is read into
 * @param comment The comment of the file entry and the help text of the option
 * @return The entry
 */
template <typename struct_type, typename value_type>
[[nodiscard]] GSettingT<struct_type, value_type>
setting(std::string_view key, value_type struct_type::*member, std::string_view comment) {
    return GSettingT<struct_type, value_type>(key, member, comment);
}

/******************************************************************************/
/**
 * @brief A settings struct that describes its keys: a static settings() that returns a tuple of
 * setting() entries
 */
template <typename settings_type>
concept DescribedSettings =
    requires { std::tuple_size<decltype(settings_type::settings())>::value; };

namespace Detail {

/** @brief Whether T is a std::optional (an option that is only written when it is given) */
template <typename T>
inline constexpr bool is_optional_v = false;
/** @brief Whether T is a std::optional: it is */
template <typename T>
inline constexpr bool is_optional_v<std::optional<T>> = true;

/** @brief Calls @p f with every entry of the description of @p settings_type
 *  @param f The function, called as f(entry) */
template <DescribedSettings settings_type, typename function_type>
void forEachSetting(function_type &&f) {
    std::apply([&f](const auto &...entry) { (f(entry), ...); }, settings_type::settings());
}

/** @brief Calls the struct's check(), if it has one @param settings The values read */
template <typename settings_type>
void checkSettings(const settings_type &settings) {
    if constexpr(requires { settings.check(); }) {
        settings.check();
    }
}

} /* namespace Detail */

/******************************************************************************/
/**
 * @brief Registers every entry of the description as a parameter of the configuration file, bound
 * to its member of @p settings. The member's value at this call is the entry's default.
 *
 * @tparam settings_type The settings struct
 * @param gpb The parser the parameters are registered on
 * @param settings The struct the values are read into; it must outlive the parse
 */
template <DescribedSettings settings_type>
void registerFileSettings(GParserBuilder &gpb, settings_type &settings) {
    Detail::forEachSetting<settings_type>([&gpb, &settings](const auto &entry) {
        using value_type = typename std::remove_cvref_t<decltype(entry)>::member_type;
        static_assert(
            not Detail::is_optional_v<value_type>,
            "A std::optional member is a command-line option only (it is written when it is "
            "given); a file entry always has a value"
        );
        auto &member = settings.*entry.member();
        gpb.registerFileParameter<value_type>(
            entry.key(),
            member,
            member,
            VAR_IS_ESSENTIAL,
            entry.comment()
        );
    });
}

/******************************************************************************/
/**
 * @brief Registers every entry of the description as a command-line option, bound to its member of
 * @p settings. The default of an option is the entry's commandLineDefault() if it has one, else the
 * member's value at this call; a bool option given without a value is true; a std::optional member
 * is written only when its option is given. Needs common/GCommandLineParser.hpp.
 *
 * @tparam settings_type The settings struct
 * @param gpb The parser the options are registered on
 * @param settings The struct the values are read into; it must outlive the parse
 */
template <DescribedSettings settings_type>
void registerCLSettings(GParserBuilder &gpb, settings_type &settings) {
    Detail::forEachSetting<settings_type>([&gpb, &settings](const auto &entry) {
        using value_type = typename std::remove_cvref_t<decltype(entry)>::member_type;
        auto &member = settings.*entry.member();
        auto hide = [&entry](auto &option) {
            if(entry.isHidden()) {
                option.setHidden();
            }
        };
        if constexpr(Detail::is_optional_v<value_type>) {
            hide(gpb.registerCLParameter(entry.key(), member, entry.comment()));
        }
        else {
            const value_type def_val = entry.commandLineDefault().value_or(member);
            if constexpr(std::is_same_v<value_type, bool>) { // --flag alone means true
                hide(gpb.registerCLParameter<bool>(
                    entry.key(),
                    member,
                    def_val,
                    entry.comment(),
                    GCL_IMPLICIT_ALLOWED,
                    true
                ));
            }
            else {
                hide(gpb.registerCLParameter<value_type>(
                    entry.key(),
                    member,
                    def_val,
                    entry.comment()
                ));
            }
        }
    });
}

/******************************************************************************/
/**
 * @brief Copies into @p target every member whose option was given explicitly on the command line
 * (a choice made in code, overridden option by option by what the user typed)
 *
 * @tparam settings_type The settings struct
 * @param gpb The parser the options were registered on (registerCLSettings()), after its parse
 * @param parsed The struct the options were bound to
 * @param target The struct the given values are copied into
 */
template <DescribedSettings settings_type>
void mergeGivenSettings(
    const GParserBuilder &gpb,
    const settings_type &parsed,
    settings_type &target
) {
    Detail::forEachSetting<settings_type>([&](const auto &entry) {
        if(gpb.givenExplicitly(entry.key())) {
            target.*entry.member() = parsed.*entry.member();
        }
    });
}

/******************************************************************************/
/**
 * @brief Reads a settings struct from its configuration file; a missing file is written with the
 * defaults first. The struct's check(), if it has one, runs on the values read.
 *
 * @tparam settings_type The settings struct
 * @param config_file The configuration file
 * @param defaults The values a missing key keeps (and a missing file is written with)
 * @return The values read
 * @throws gem_exception if the file cannot be read, a value is not of its type, or check() refuses
 *         the values
 */
template <DescribedSettings settings_type>
[[nodiscard]] settings_type
readSettings(const std::filesystem::path &config_file, settings_type defaults = settings_type{}) {
    GParserBuilder gpb;
    registerFileSettings(gpb, defaults);
    gpb.parseConfigFile(config_file);
    Detail::checkSettings(defaults);
    return defaults;
}

/******************************************************************************/
/**
 * @brief Writes the configuration file of a settings struct, without a program that reads it (an
 * existing file is refused, as by GParserBuilder::writeConfigFile())
 *
 * @tparam settings_type The settings struct
 * @param config_file The file to write
 * @param values The values written (each also as the entry's default)
 * @param header The header of the file
 */
template <DescribedSettings settings_type>
void writeSettings(
    const std::filesystem::path &config_file,
    settings_type values = settings_type{},
    const std::string &header = ""
) {
    GParserBuilder gpb;
    registerFileSettings(gpb, values);
    gpb.writeConfigFile(config_file, header);
}

/******************************************************************************/

} /* namespace Gem::Common */
