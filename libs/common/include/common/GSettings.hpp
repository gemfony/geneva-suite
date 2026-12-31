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
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// Geneva header files go here
#include "common/GCommonEnums.hpp" // VAR_IS_ESSENTIAL
#include "common/GHmsDuration.hpp"
#include "common/GParserBuilder.hpp"
#include "weft/GArchive.hpp" // Gem::Weft::makeNvp (serializeSettings())
#include "weft/GTemplateInstance.hpp"

/******************************************************************************/
/**
 * @file
 * One description per settings struct. A plain struct of settings states each of its keys once, in
 * a static member function keys() that returns a tuple of setting() entries (the key, the
 * member, the comment). The functions below derive from that tuple what was written by hand per
 * struct before: the registration of the file parameters (registerFileSettings()), of the
 * command-line options (registerCLSettings()), the merge of the options given explicitly into a
 * struct chosen in code (mergeGivenSettings()), and reading and writing the struct's file
 * (readSettings(), writeSettings()), and the struct's serialization (serializeSettings(): each
 * member under its key).
 *
 * <!-- compiled: libs/geneva/docprograms/guide/class_comments.cpp [class-comment-settings] -->
 * @code
 *   struct MySettings {
 *       std::size_t par_dim = 2;                  // the default, stated once
 *       std::chrono::milliseconds lease{0};        // a duration: its count in the file
 *       std::vector<double> start{1., 2.};         // a list: a JSON array, a repeatable option
 *       static auto keys() {
 *           using Gem::Common::setting;
 *           return std::make_tuple(
 *               setting("par_dim", &MySettings::par_dim, "Number of parameters"),
 *               setting("lease_ms", &MySettings::lease, "The lease (ms; 0: none)"),
 *               setting("start", &MySettings::start, "The start values")
 *           );
 *       }
 *       void check() const;                        // optional: refuses values that do not fit
 *   };
 *   MySettings load() { return Gem::Common::readSettings<MySettings>("./config/MySettings.json"); }
 * @endcode
 *
 * The key is a string of the entry, never derived from the member's name: a key is a format
 * contract that a user's files and command lines hold. The struct stays an aggregate; a struct may
 * derive from another and join the base's description, `std::tuple_cat(base::keys(),
 * std::make_tuple(...))` (addToComment() adds what the struct has to say about a setting of the
 * base), and an instance whose values differ from the initializers (a derived
 * class's own defaults) registers its values as the defaults. An optional member function
 * @c void @c check() @c const of the struct refuses values that do not fit (it throws; it never
 * corrects them), and runs after readSettings() has read the file.
 *
 * A member is a value of the parser's kinds (a number, a bool, a string, a std::filesystem::path
 * (its text), an enumeration with names, a std::chrono::duration with an integral count, a GHmsDuration, a GNumberOrAuto: a
 * number or "auto"), a std::vector or a
 * std::array of one, or a std::optional of one: a value that may be "not set", JSON null in the
 * file (an empty string is refused there), the option left out on the command line, where the
 * help shows no default. Members of scalar kinds may share a group key in the file
 * (settingGroup()). A member that is a settings struct itself, of plain setting() entries, stands
 * under a key of its own as such a group (settingBlock()); deeper nesting is not supported: the
 * parser has no such entry, and nothing needs one.
 *
 * Where the keys are known only at run time, a GSettingsListT holds the description as data; the
 * same functions take it in place of keys().
 *
 * Nothing here holds state: the functions are templates over the struct. The command-line option
 * of a setting() entry needs the command-line proxies: a translation unit that calls
 * registerCLSettings() for a struct's keys(), or adds a setting() entry to a GSettingsListT,
 * includes common/GCommandLineParser.hpp as well (this header leaves Boost.ProgramOptions out, as
 * GParserBuilder.hpp does). An entry of a getter and a setter (GSettingsListT::add<T>()) needs it
 * only if the library does not instantiate the option for T: the types it does are listed with
 * Detail::GCLCallBackOptionT in GParserBuilder.hpp; an enumeration of the program is not among them.
 */

namespace Gem::Common {

namespace Detail {

/**
 * @brief The way of the functions of this header to the work of an entry (setting(),
 * settingGroup(), an entry of a GSettingsListT): registering its file parameter and its option,
 * merging an option given explicitly and serializing the member. The entries keep that work
 * private, so a settings struct shows only its description.
 */
struct GSettingAccess {
    /** @brief Registers the entry's file parameter @param entry The entry @param args gpb, settings, defaults */
    template <typename entry_type, typename... args_type>
    static void registerFile(const entry_type &entry, args_type &&...args) {
        entry.registerFile(std::forward<args_type>(args)...);
    }
    /** @brief Registers the entry's former key @param entry The entry @param args gpb, prefix */
    template <typename entry_type, typename... args_type>
    static void registerFormer(const entry_type &entry, args_type &&...args) {
        entry.registerFormer(std::forward<args_type>(args)...);
    }
    /** @brief Registers the entry's option @param entry The entry @param args gpb, settings, prefix */
    template <typename entry_type, typename... args_type>
    static void registerCL(const entry_type &entry, args_type &&...args) {
        entry.registerCL(std::forward<args_type>(args)...);
    }
    /** @brief Merges a given option @param entry The entry @param args gpb, parsed, target, prefix */
    template <typename entry_type, typename... args_type>
    static void merge(const entry_type &entry, args_type &&...args) {
        entry.merge(std::forward<args_type>(args)...);
    }
    /** @brief Serializes the member @param entry The entry @param args ar, settings */
    template <typename entry_type, typename... args_type>
    static void serialize(const entry_type &entry, args_type &&...args) {
        entry.serialize(std::forward<args_type>(args)...);
    }
    /** @brief Calls @p f with every entry of a group @param group The group @param f The function */
    template <typename group_type, typename function_type>
    static void each(const group_type &group, const function_type &f) {
        group.each(f);
    }
};

} /* namespace Detail */

/******************************************************************************/
/**
 * @brief One entry of a settings struct's description: the key, the member it is bound to and the
 * comment; whether the file lists it as secondary; on the command line a default and an implicit
 * value of its own and whether --help lists it. Made by setting().
 *
 * @tparam struct_type The settings struct (a derived struct may use its base's entries)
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
    GSettingT(std::string key, value_type struct_type::*member, std::string comment)
      : key_(std::move(key))
      , member_(member)
      , comment_(std::move(comment)) { /* nothing */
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
    /**
     * @brief The same entry, which may be given on the command line without a value: it then has
     * @p value (a bool option has the implicit value true without this)
     * @param value The implicit value
     * @return The entry
     */
    [[nodiscard]] GSettingT implicitValue(value_type value) const {
        GSettingT entry = *this;
        entry.implicit_ = std::move(value);
        return entry;
    }
    /** @brief The same entry, listed only under --show_all, not under --help @return The entry */
    [[nodiscard]] GSettingT hidden() const {
        GSettingT entry = *this;
        entry.hidden_ = true;
        return entry;
    }
    /**
     * @brief The same entry, whose key an earlier version wrote as @p former: a file that still
     * holds the former key is refused with the new name, and an update of the file moves the value to
     * the new key (GParserBuilder::registerFormerKey())
     * @param former The key as an earlier version wrote it
     * @return The entry
     */
    [[nodiscard]] GSettingT formerly(std::string former) const {
        GSettingT entry = *this;
        entry.former_ = std::move(former);
        return entry;
    }
    /**
     * @brief The same entry with more text behind its comment, on a line of its own (see
     * addToComment())
     * @param text The text
     * @return The entry
     */
    [[nodiscard]] GSettingT withMoreComment(std::string_view text) const {
        GSettingT entry = *this;
        entry.comment_.append("\n").append(text);
        return entry;
    }
    /**
     * @brief The same entry, written to a file only when all of it is written (a secondary
     * parameter, VAR_IS_SECONDARY) @return The entry
     */
    [[nodiscard]] GSettingT secondary() const {
        GSettingT entry = *this;
        entry.essential_ = false;
        return entry;
    }

    /** @brief The key @return It */
    [[nodiscard]] const std::string &key() const {
        return key_;
    }
    /** @brief The member the value is read into @return The pointer to the member */
    [[nodiscard]] value_type struct_type::*member() const {
        return member_;
    }
    /** @brief The comment @return It */
    [[nodiscard]] const std::string &comment() const {
        return comment_;
    }
    /** @brief The default of the option, if it has one of its own @return It, or nothing */
    [[nodiscard]] const std::optional<value_type> &commandLineDefault() const {
        return cl_default_;
    }
    /** @brief Whether --help leaves the option out @return true if it does */
    [[nodiscard]] bool isHidden() const {
        return hidden_;
    }
    /** @brief Whether the file entry is secondary (secondary()) @return true if it is */
    [[nodiscard]] bool isSecondary() const {
        return not essential_;
    }

private:
    friend struct Detail::GSettingAccess;

    /**
     * @brief Registers the entry as a parameter of the configuration file, bound to its member of
     * @p settings; the default is the member of @p defaults (see registerFileSettings())
     * @tparam target_type The struct (struct_type or one derived from it)
     * @param gpb The parser
     * @param settings The struct
     * @param defaults The struct whose member is the default (@p settings itself, or a fresh one)
     */
    template <typename target_type>
    void
    registerFile(GParserBuilder &gpb, target_type &settings, const target_type &defaults) const {
        auto &member = settings.*member_;
        const auto &def_val = defaults.*member_;
        registerFormer(gpb, "");
        if constexpr(Gem::Weft::InstanceOf<value_type, std::vector>) {
            gpb.registerFileParameter<typename value_type::value_type>(
                key_,
                member,
                def_val,
                essential_,
                comment_
            );
        }
        else if constexpr(Gem::Weft::is_std_array_v<value_type>) {
            gpb.registerFileParameter<
                typename value_type::value_type,
                std::tuple_size_v<value_type>>(key_, member, def_val, essential_, comment_);
        }
        else {
            gpb.registerFileParameter<value_type>(key_, member, def_val, essential_, comment_);
        }
    }

    /**
     * @brief Records the key of an earlier version, if the entry has one (formerly())
     * @param gpb The parser
     * @param prefix Put before both keys: empty, or the key of the entry's group and a slash
     */
    void registerFormer(GParserBuilder &gpb, const std::string &prefix) const {
        if(former_) {
            gpb.registerFormerKey(prefix + *former_, prefix + key_);
        }
    }

    /**
     * @brief Registers the entry as a command-line option, bound to its member of @p settings
     * (see registerCLSettings())
     * @tparam target_type The struct (struct_type or one derived from it)
     * @param gpb The parser
     * @param settings The struct
     * @param prefix Put before the key to make the option's name
     */
    template <typename target_type>
    void registerCL(GParserBuilder &gpb, target_type &settings, const std::string &prefix) const {
        auto &member = settings.*member_;
        const std::string name = prefix + key_;
        const auto hide = [this](auto &option) {
            if(hidden_) {
                option.setHidden();
            }
        };
        if constexpr(Gem::Weft::InstanceOf<value_type, std::optional>) {
            hide(gpb.registerCLParameter(name, member, comment_, implicit_.value_or(std::nullopt)));
        }
        else if constexpr(Gem::Weft::InstanceOf<value_type, std::vector>) {
            hide(gpb.registerCLRepeatableParameter(
                name,
                member,
                comment_,
                cl_default_.value_or(member)
            ));
        }
        else if constexpr(Gem::Weft::is_std_array_v<value_type>) {
            // Given as a repeated option (--key 1 --key 2 ...), exactly as many values as the array has
            using element_type = value_type::value_type;
            const value_type def_val = cl_default_.value_or(member);
            hide(gpb.registerCLParameter<std::vector<element_type>>(
                name,
                std::vector<element_type>(def_val.begin(), def_val.end()),
                [&member, name](std::vector<element_type> values) {
                    checkThat(
                        values.size() == member.size(),
                        "The option --",
                        name,
                        " needs ",
                        member.size(),
                        " values, but was given ",
                        values.size()
                    );
                    std::ranges::copy(values, member.begin());
                },
                comment_
            ));
        }
        else {
            const value_type def_val = cl_default_.value_or(member);
            const bool implicit_allowed = implicit_.has_value() || std::is_same_v<value_type, bool>;
            value_type implicit_value = def_val;
            if constexpr(std::is_same_v<value_type, bool>) { // --flag alone means true
                implicit_value = implicit_.value_or(true);
            }
            else if(implicit_) {
                implicit_value = *implicit_;
            }
            hide(gpb.registerCLParameter<value_type>(
                name,
                member,
                def_val,
                comment_,
                implicit_allowed ? GCL_IMPLICIT_ALLOWED : GCL_IMPLICIT_NOT_ALLOWED,
                implicit_value
            ));
        }
    }

    /**
     * @brief Copies the member from @p parsed into @p target if its option was given explicitly
     * (see mergeGivenSettings())
     * @tparam target_type The struct (struct_type or one derived from it)
     * @param gpb The parser after its parse
     * @param parsed The struct the option was bound to
     * @param target The struct the value is copied into
     * @param prefix Put before the key to make the option's name
     */
    template <typename target_type>
    void merge(
        const GParserBuilder &gpb,
        const target_type &parsed,
        target_type &target,
        const std::string &prefix
    ) const {
        if(gpb.givenExplicitly(prefix + key_)) {
            target.*member_ = parsed.*member_;
        }
    }

    /**
     * @brief Writes the member of @p settings to an archive, or reads it from one, under the key
     * (see serializeSettings())
     * @tparam archive_type The archive
     * @tparam target_type The struct (struct_type or one derived from it)
     * @param ar The archive
     * @param settings The struct
     */
    template <typename archive_type, typename target_type>
    void serialize(archive_type &ar, target_type &settings) const {
        ar &Gem::Weft::makeNvp(key_.c_str(), settings.*member_);
    }

    std::string key_;                      ///< The key
    value_type struct_type::*member_;      ///< The member
    std::string comment_;                  ///< The comment
    std::optional<value_type> cl_default_; ///< The command line's own default, if any
    std::optional<value_type> implicit_;   ///< The value of the option given without one, if any
    bool hidden_ = false;                  ///< Whether --help leaves the option out
    bool essential_ = true;                ///< Whether the file entry is essential
    std::optional<std::string> former_;    ///< The key of an earlier version, if it had another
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
setting(std::string key, value_type struct_type::*member, std::string comment) {
    return GSettingT<struct_type, value_type>(std::move(key), member, std::move(comment));
}

/******************************************************************************/
/**
 * @brief A description with more text behind the comment of one of its entries, for a struct that
 * joins the description of its base and has something of its own to say about a setting of the
 * base: `std::tuple_cat(addToComment(base::keys(), "limit", "Here 50 suffices"),
 * std::make_tuple(...))`
 * @param description The description, a tuple of entries
 * @param key The key of the entry, a plain setting() entry
 * @param text The text, put on a line of its own
 * @return The description
 * @throws GException if no entry has the key
 */
template <typename... entries_type>
[[nodiscard]] std::tuple<entries_type...>
addToComment(std::tuple<entries_type...> description, std::string_view key, std::string_view text) {
    bool found = false;
    const auto add = [&](auto &entry) {
        if constexpr(requires { entry.withMoreComment(text); }) {
            if(entry.key() == key) {
                entry = entry.withMoreComment(text);
                found = true;
            }
        }
    };
    std::apply([&add](auto &...entry) { (add(entry), ...); }, description);
    checkThat(found, "addToComment(): the description has no setting \"", key, "\"");
    return description;
}

/******************************************************************************/
/**
 * @brief Entries that the configuration file holds under one group key
 * (`"label": { "first": {...}, "second": {...}, ... }`); on the command line each is an option of
 * its own key. Made by settingGroup().
 *
 * @tparam entry_type The entries (GSettingT, of scalar members)
 */
template <typename... entry_type>
class GSettingGroupT {
    static_assert(sizeof...(entry_type) > 0, "A group holds at least one entry");

public:
    /**
     * @brief Groups entries under a label
     * @param label The group key of the file
     * @param entries The entries
     */
    explicit GSettingGroupT(std::string label, entry_type... entries)
      : label_(std::move(label))
      , entries_(std::move(entries)...) { /* nothing */
    }

    /** @brief The group key @return It */
    [[nodiscard]] const std::string &key() const {
        return label_;
    }

private:
    friend struct Detail::GSettingAccess;

    /** @brief Calls @p f with every entry @param f The function, called as f(entry) */
    template <typename function_type>
    void each(const function_type &f) const {
        std::apply([&f](const auto &...entry) { (f(entry), ...); }, entries_);
    }

    /**
     * @brief Registers the members as one group of the file; it is secondary if its first entry is
     * @param gpb The parser @param settings The struct @param defaults The struct whose members
     * are the defaults
     */
    template <typename target_type>
    void
    registerFile(GParserBuilder &gpb, target_type &settings, const target_type &defaults) const {
        std::vector<std::string> names;
        std::vector<std::string> comments;
        each([&](const auto &entry) {
            names.push_back(entry.key());
            comments.push_back(entry.comment());
            Detail::GSettingAccess::registerFormer(entry, gpb, label_ + "/");
        });
        gpb.registerFileGroup<typename entry_type::member_type...>(
            label_,
            names,
            std::apply(
                [&defaults](const auto &...entry) {
                    return std::make_tuple(defaults.*entry.member()...);
                },
                entries_
            ),
            [&settings,
             members = std::apply(
                 [](const auto &...entry) { return std::make_tuple(entry.member()...); },
                 entries_
             )](entry_type::member_type... values) {
                std::apply(
                    [&](auto... member) { ((settings.*member = std::move(values)), ...); },
                    members
                );
            },
            not std::get<0>(entries_).isSecondary(),
            comments
        );
    }
    /**
     * @brief Registers the members as command-line options of their own keys
     * @param gpb The parser @param settings The struct @param prefix Put before the keys
     */
    template <typename target_type>
    void registerCL(GParserBuilder &gpb, target_type &settings, const std::string &prefix) const {
        each([&](const auto &entry) {
            Detail::GSettingAccess::registerCL(entry, gpb, settings, prefix);
        });
    }
    /**
     * @brief Merges the members (see GSettingT::merge()) @param gpb The parser after its parse
     * @param parsed The parsed struct @param target The target @param prefix Put before the keys
     */
    template <typename target_type>
    void merge(
        const GParserBuilder &gpb,
        const target_type &parsed,
        target_type &target,
        const std::string &prefix
    ) const {
        each([&](const auto &entry) {
            Detail::GSettingAccess::merge(entry, gpb, parsed, target, prefix);
        });
    }
    /**
     * @brief Serializes the members, each under its own key (see GSettingT::serialize())
     * @param ar The archive @param settings The struct
     */
    template <typename archive_type, typename target_type>
    void serialize(archive_type &ar, target_type &settings) const {
        each([&](const auto &entry) { Detail::GSettingAccess::serialize(entry, ar, settings); });
    }

    std::string label_;                 ///< The group key
    std::tuple<entry_type...> entries_; ///< The entries
};

/******************************************************************************/
/**
 * @brief Entries under one group key of the file (see GSettingGroupT)
 * @param label The group key
 * @param entries The entries (setting()), one or more
 * @return The group
 */
template <typename... entry_type>
[[nodiscard]] GSettingGroupT<entry_type...> settingGroup(std::string label, entry_type... entries) {
    return GSettingGroupT<entry_type...>(std::move(label), std::move(entries)...);
}

/******************************************************************************/
/**
 * @brief A member of a settings struct that is a settings struct itself (it has a keys() of plain
 * setting() entries): the configuration file holds its entries under one key
 * (`"label": { "first": {...}, ... }`), as a group (settingGroup()); on the command line each is an
 * option named label_key; a key of setSettingValue() is "label/key". The member is (de)serialized
 * as a whole, under the label, through its own serialize(). Made by settingBlock().
 *
 * @tparam struct_type The settings struct (a derived struct may use its base's entries)
 * @tparam block_type The type of the member, a settings struct with keys()
 */
template <typename struct_type, typename block_type>
class GSettingBlockT {
public:
    /** @brief The settings struct */
    using owner_type = struct_type;
    /** @brief The type of the member */
    using member_type = block_type;

    /**
     * @brief Binds a key to a member that is a settings struct
     * @param label The key of the block in the file
     * @param member The member
     */
    GSettingBlockT(std::string label, block_type struct_type::*member)
      : label_(std::move(label))
      , member_(member) { /* nothing */
    }

    /** @brief The key of the block @return It */
    [[nodiscard]] const std::string &key() const {
        return label_;
    }
    /** @brief The member that is the block @return The pointer to the member */
    [[nodiscard]] block_type struct_type::*block() const {
        return member_;
    }

private:
    friend struct Detail::GSettingAccess;

    /** @brief Calls @p f with every entry of the block @param f The function, called as f(entry) */
    template <typename function_type>
    void each(const function_type &f) const {
        std::apply([&f](const auto &...entry) { (f(entry), ...); }, block_type::keys());
    }

    /**
     * @brief Registers the block's members as one group of the file
     * @param gpb The parser @param settings The struct @param defaults The struct whose members
     * are the defaults
     */
    template <typename target_type>
    void
    registerFile(GParserBuilder &gpb, target_type &settings, const target_type &defaults) const {
        each([&](const auto &entry) {
            Detail::GSettingAccess::registerFormer(entry, gpb, label_ + "/");
        });
        std::apply(
            [&](const auto &...entry) {
                const std::vector<std::string> names{entry.key()...};
                const std::vector<std::string> comments{entry.comment()...};
                block_type &block = settings.*member_;
                const block_type &default_block = defaults.*member_;
                gpb.registerFileGroup<
                    typename std::remove_cvref_t<decltype(entry)>::member_type...>(
                    label_,
                    names,
                    std::make_tuple(default_block.*entry.member()...),
                    [&block, members = std::make_tuple(entry.member()...)](
                        std::remove_cvref_t<decltype(entry)>::member_type... values
                    ) {
                        std::apply(
                            [&](auto... member) { ((block.*member = std::move(values)), ...); },
                            members
                        );
                    },
                    Gem::Common::VAR_IS_ESSENTIAL,
                    comments
                );
            },
            block_type::keys()
        );
    }
    /**
     * @brief Registers the block's members as command-line options named label_key
     * @param gpb The parser @param settings The struct @param prefix Put before the names
     */
    template <typename target_type>
    void registerCL(GParserBuilder &gpb, target_type &settings, const std::string &prefix) const {
        each([&](const auto &entry) {
            Detail::GSettingAccess::registerCL(
                entry,
                gpb,
                settings.*member_,
                prefix + label_ + "_"
            );
        });
    }
    /**
     * @brief Merges the block's members (see GSettingT::merge()) @param gpb The parser after its
     * parse @param parsed The parsed struct @param target The target @param prefix Put before the
     * names
     */
    template <typename target_type>
    void merge(
        const GParserBuilder &gpb,
        const target_type &parsed,
        target_type &target,
        const std::string &prefix
    ) const {
        each([&](const auto &entry) {
            Detail::GSettingAccess::merge(
                entry,
                gpb,
                parsed.*member_,
                target.*member_,
                prefix + label_ + "_"
            );
        });
    }
    /**
     * @brief Serializes the block as a whole, under its label
     * @param ar The archive @param settings The struct
     */
    template <typename archive_type, typename target_type>
    void serialize(archive_type &ar, target_type &settings) const {
        ar &Gem::Weft::makeNvp(label_.c_str(), settings.*member_);
    }

    std::string label_;               ///< The key of the block
    block_type struct_type::*member_; ///< The member
};

/******************************************************************************/
/**
 * @brief An entry for a member that is a settings struct itself (see GSettingBlockT)
 * @param label The key of the block
 * @param member The member
 * @return The entry
 */
template <typename struct_type, typename block_type>
[[nodiscard]] GSettingBlockT<struct_type, block_type>
settingBlock(std::string label, block_type struct_type::*member) {
    return GSettingBlockT<struct_type, block_type>(std::move(label), member);
}

/******************************************************************************/
/**
 * @brief A description built at run time: a list of entries whose keys are known only when the
 * program runs (keys generated from data, say). Each entry is a setting() of a member, or a key
 * bound to a getter and a setter of the struct (add()). The functions of this header take it in
 * place of a struct's keys().
 *
 * @tparam struct_type The struct the entries read from and write into
 */
template <typename struct_type>
class GSettingsListT {
public:
    /**
     * @brief Adds an entry of the static form (setting(), settingGroup()); the translation unit
     * that calls it includes common/GCommandLineParser.hpp (see the file comment)
     * @param entry The entry
     * @return This list
     */
    template <typename entry_type>
    GSettingsListT &add(entry_type entry) {
        entries_.push_back(
            Entry{
                .key = entry.key(),
                .file =
                    [entry](GParserBuilder &gpb, struct_type &s, const struct_type &defaults) {
                        Detail::GSettingAccess::registerFile(entry, gpb, s, defaults);
                    },
                .command_line =
                    [entry](GParserBuilder &gpb, struct_type &s, const std::string &prefix) {
                        Detail::GSettingAccess::registerCL(entry, gpb, s, prefix);
                    },
                .given = [entry = std::move(entry)](
                             const GParserBuilder &gpb,
                             const struct_type &parsed,
                             struct_type &target,
                             const std::string &prefix
                         ) { Detail::GSettingAccess::merge(entry, gpb, parsed, target, prefix); }
            }
        );
        return *this;
    }

    /**
     * @brief Adds a key whose value the struct gives through @p get and takes through @p set. A
     * translation unit that calls it with a @p value_type the library does not instantiate the
     * option for includes common/GCommandLineParser.hpp (see the file comment).
     * @tparam value_type The type of the value in the file and on the command line
     * @param key The key
     * @param comment The comment
     * @param get Reads the value from the struct (its result is the default)
     * @param set Writes a value into the struct
     * @return This list
     */
    template <typename value_type>
    GSettingsListT &
    add(std::string key,
        std::string comment,
        std::function<value_type(const struct_type &)> get,
        std::function<void(struct_type &, value_type)> set) {
        entries_.push_back(
            Entry{
                .key = key,
                .file =
                    [key,
                     comment,
                     get,
                     set](GParserBuilder &gpb, struct_type &s, const struct_type &defaults) {
                        gpb.registerFileParameter<value_type>(
                            key,
                            get(defaults),
                            [&s, set](value_type v) { set(s, std::move(v)); },
                            VAR_IS_ESSENTIAL,
                            comment
                        );
                    },
                .command_line =
                    [key,
                     comment = std::move(comment),
                     get,
                     set](GParserBuilder &gpb, struct_type &s, const std::string &prefix) {
                        gpb.registerCLParameter<value_type>(
                            prefix + key,
                            get(s),
                            [&s, set](value_type v) { set(s, std::move(v)); },
                            comment
                        );
                    },
                .given =
                    [key = std::move(key), get = std::move(get), set = std::move(set)](
                        const GParserBuilder &gpb,
                        const struct_type &parsed,
                        struct_type &target,
                        const std::string &prefix
                    ) {
                        if(gpb.givenExplicitly(prefix + key)) {
                            set(target, get(parsed));
                        }
                    }
            }
        );
        return *this;
    }

    /** @brief Calls @p f with every entry @param f The function, called as f(entry) */
    template <typename function_type>
    // NOLINTNEXTLINE(cppcoreguidelines-missing-std-forward): called per entry, not handed on
    void forEach(function_type &&f) const {
        for(const auto &entry : entries_) {
            f(entry);
        }
    }

    /** @brief The number of entries @return It */
    [[nodiscard]] std::size_t size() const {
        return entries_.size();
    }

private:
    /** @brief One entry, its three operations bound */
    struct Entry {
        std::string key; ///< The key (the group key of a group)
        /// Registers the file parameter
        std::function<void(GParserBuilder &, struct_type &, const struct_type &)> file;
        /// Registers the command-line option
        std::function<void(GParserBuilder &, struct_type &, const std::string &)> command_line;
        /// Copies the value if it was given
        std::function<
            void(const GParserBuilder &, const struct_type &, struct_type &, const std::string &)>
            given;

        /** @brief See GSettingT::registerFile() @param gpb The parser @param s The struct */
        void registerFile(GParserBuilder &gpb, struct_type &s, const struct_type &defaults) const {
            file(gpb, s, defaults);
        }
        /**
         * @brief See GSettingT::registerCL() @param gpb The parser @param s The struct
         * @param prefix Put before the key
         */
        void registerCL(GParserBuilder &gpb, struct_type &s, const std::string &prefix) const {
            command_line(gpb, s, prefix);
        }
        /**
         * @brief See GSettingT::merge() @param gpb The parser @param parsed The parsed struct
         * @param target The target @param prefix Put before the key
         */
        void merge(
            const GParserBuilder &gpb,
            const struct_type &parsed,
            struct_type &target,
            const std::string &prefix
        ) const {
            given(gpb, parsed, target, prefix);
        }
    };

    std::vector<Entry> entries_; ///< The entries, in the order of the file
};

/******************************************************************************/
/**
 * @brief A settings struct that describes its keys: a static keys() that returns a tuple of
 * setting() and settingGroup() entries
 */
template <typename settings_type>
concept DescribedSettings =
    // NOLINTNEXTLINE(modernize-type-traits): a completeness test; tuple_size_v is a hard error
    requires { std::tuple_size<decltype(settings_type::keys())>::value; };

/**
 * @brief A description: a tuple of setting() and settingGroup() entries (what keys() returns), or
 * a GSettingsListT
 */
template <typename description_type>
concept SettingsDescription =
    // NOLINTNEXTLINE(modernize-type-traits): a completeness test; tuple_size_v is a hard error
    requires { std::tuple_size<description_type>::value; } || requires(const description_type &d) {
        d.size();
        d.forEach([](const auto &) {});
    };

namespace Detail {

/**
 * @brief Calls @p f with every entry of @p description (a tuple of entries or a GSettingsListT)
 * @param description The description @param f The function, called as f(entry)
 */
template <SettingsDescription description_type, typename function_type>
void forEachSetting(const description_type &description, const function_type &f) {
    if constexpr(requires { description.forEach(f); }) {
        description.forEach(f);
    }
    else {
        std::apply([&f](const auto &...entry) { (f(entry), ...); }, description);
    }
}

/**
 * @brief Calls @p f with the key and the member of every entry of the struct's keys(); the key of
 * an entry of a group is "group/entry", as in the configuration file
 * @param settings The struct (const or not) @param f The function, called as f(key, member)
 */
template <typename settings_type, typename function_type>
void forEachKeyedMember(settings_type &settings, const function_type &f) {
    forEachSetting(std::remove_const_t<settings_type>::keys(), [&settings, &f](const auto &entry) {
        if constexpr(requires { entry.member(); }) {
            f(entry.key(), settings.*entry.member());
        }
        else if constexpr(requires { entry.block(); }) {
            GSettingAccess::each(entry, [&settings, &f, &entry](const auto &inner) {
                f(entry.key() + "/" + inner.key(), (settings.*entry.block()).*inner.member());
            });
        }
        else {
            GSettingAccess::each(entry, [&settings, &f, &entry](const auto &inner) {
                f(entry.key() + "/" + inner.key(), settings.*inner.member());
            });
        }
    });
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
 * @brief Registers every entry of @p description as a parameter of the configuration file, bound
 * to its member of @p settings, whose default is the member of @p defaults. A key the file leaves
 * out takes that default, so @p settings ends up with no value of an earlier read.
 *
 * @param gpb The parser the parameters are registered on
 * @param settings The struct the values are read into; it must outlive the parse
 * @param description The description (the struct's keys(), or a GSettingsListT)
 * @param defaults The values written as the defaults (a fresh struct, for a struct that is read
 *        more than once); the values are copied at this call
 */
template <typename settings_type, SettingsDescription description_type>
void registerFileSettings(
    GParserBuilder &gpb,
    settings_type &settings,
    const description_type &description,
    const settings_type &defaults
) {
    Detail::forEachSetting(description, [&gpb, &settings, &defaults](const auto &entry) {
        Detail::GSettingAccess::registerFile(entry, gpb, settings, defaults);
    });
}

/**
 * @brief See registerFileSettings(); the defaults are the members' values at this call
 * @param gpb The parser @param settings The struct @param description The description
 */
template <typename settings_type, SettingsDescription description_type>
void registerFileSettings(
    GParserBuilder &gpb,
    settings_type &settings,
    const description_type &description
) {
    const settings_type defaults = settings;
    registerFileSettings(gpb, settings, description, defaults);
}

/**
 * @brief See registerFileSettings(); the description is the struct's keys(), the defaults
 * are the members' values at this call @param gpb The parser @param settings The struct
 */
template <DescribedSettings settings_type>
void registerFileSettings(GParserBuilder &gpb, settings_type &settings) {
    registerFileSettings(gpb, settings, settings_type::keys());
}

/**
 * @brief See registerFileSettings(); the description is the struct's keys()
 * @param gpb The parser @param settings The struct @param defaults The defaults
 */
template <DescribedSettings settings_type>
void registerFileSettings(
    GParserBuilder &gpb,
    settings_type &settings,
    const settings_type &defaults
) {
    registerFileSettings(gpb, settings, settings_type::keys(), defaults);
}

/******************************************************************************/
/**
 * @brief Registers every entry of @p description as a command-line option, bound to its member of
 * @p settings. The default of an option is the entry's commandLineDefault() if it has one, else
 * the member's value at this call; a bool option given without a value is true; a std::optional
 * member is written only when its option is given; a vector or an array is given by repeating the
 * option. For a struct's keys() it needs common/GCommandLineParser.hpp (see the file comment).
 *
 * @param gpb The parser the options are registered on
 * @param settings The struct the values are read into; it must outlive the parse
 * @param description The description (the struct's keys() by default, or a GSettingsListT)
 * @param prefix Put before each key to make the option's name (several instances of one struct
 *        on one command line)
 */
template <typename settings_type, SettingsDescription description_type>
void registerCLSettings(
    GParserBuilder &gpb,
    settings_type &settings,
    const description_type &description,
    const std::string &prefix = ""
) {
    Detail::forEachSetting(description, [&gpb, &settings, &prefix](const auto &entry) {
        Detail::GSettingAccess::registerCL(entry, gpb, settings, prefix);
    });
}

/**
 * @brief See registerCLSettings(); the description is the struct's keys()
 * @param gpb The parser @param settings The struct @param prefix Put before each key
 */
template <DescribedSettings settings_type>
void registerCLSettings(
    GParserBuilder &gpb,
    settings_type &settings,
    const std::string &prefix = ""
) {
    registerCLSettings(gpb, settings, settings_type::keys(), prefix);
}

/******************************************************************************/
/**
 * @brief Copies into @p target every member whose option was given explicitly on the command line
 * (a choice made in code, overridden option by option by what the user typed)
 *
 * @param gpb The parser the options were registered on (registerCLSettings()), after its parse
 * @param parsed The struct the options were bound to
 * @param target The struct the given values are copied into
 * @param description The description (the struct's keys() by default, or a GSettingsListT)
 * @param prefix The prefix the options were registered with
 */
template <typename settings_type, SettingsDescription description_type>
void mergeGivenSettings(
    const GParserBuilder &gpb,
    const settings_type &parsed,
    settings_type &target,
    const description_type &description,
    const std::string &prefix = ""
) {
    Detail::forEachSetting(description, [&](const auto &entry) {
        Detail::GSettingAccess::merge(entry, gpb, parsed, target, prefix);
    });
}

/**
 * @brief See mergeGivenSettings(); the description is the struct's keys()
 * @param gpb The parser @param parsed The parsed struct @param target The target
 * @param prefix The prefix the options were registered with
 */
template <DescribedSettings settings_type>
void mergeGivenSettings(
    const GParserBuilder &gpb,
    const settings_type &parsed,
    settings_type &target,
    const std::string &prefix = ""
) {
    mergeGivenSettings(gpb, parsed, target, settings_type::keys(), prefix);
}

/**
 * @brief The values the command line has by default: the members' defaults, except where an entry
 * names a default of its own (GSettingT::commandLineDefault()). A file that a program and its
 * options describe alike is written with these (readSettings(path, commandLineDefaults<S>())).
 * @return The struct with these values
 */
template <DescribedSettings settings_type>
[[nodiscard]] settings_type commandLineDefaults() {
    settings_type defaults{};
    const auto apply = [](auto &target, const auto &entry) {
        if(const auto &value = entry.commandLineDefault()) {
            target.*entry.member() = *value;
        }
    };
    Detail::forEachSetting(settings_type::keys(), [&defaults, &apply](const auto &entry) {
        if constexpr(requires { entry.member(); }) {
            apply(defaults, entry);
        }
        else if constexpr(requires { entry.block(); }) {
            Detail::GSettingAccess::each(entry, [&](const auto &inner) {
                apply(defaults.*entry.block(), inner);
            });
        }
        else {
            Detail::GSettingAccess::each(entry, [&](const auto &inner) { apply(defaults, inner); });
        }
    });
    return defaults;
}

/******************************************************************************/
/**
 * @brief Reads a settings struct from its configuration file; a missing file is written with the
 * defaults first. The struct's check(), if it has one, runs on the values read.
 *
 * @param config_file The configuration file
 * @param defaults The values a missing key keeps (and a missing file is written with)
 * @param description The description (the struct's keys() by default, or a GSettingsListT)
 * @return The values read
 * @throws GException if the file cannot be read, a value is not of its type, or check() refuses
 *         the values
 */
template <typename settings_type, SettingsDescription description_type>
[[nodiscard]] settings_type readSettings(
    const std::filesystem::path &config_file,
    settings_type defaults,
    const description_type &description
) {
    GParserBuilder gpb;
    registerFileSettings(gpb, defaults, description);
    gpb.parseConfigFile(config_file);
    Detail::checkSettings(defaults);
    return defaults;
}

/**
 * @brief See readSettings(); the description is the struct's keys()
 * @param config_file The file @param defaults The defaults @return The values read
 */
template <DescribedSettings settings_type>
[[nodiscard]] settings_type
readSettings(const std::filesystem::path &config_file, settings_type defaults = settings_type{}) {
    return readSettings(config_file, std::move(defaults), settings_type::keys());
}

/******************************************************************************/
/**
 * @brief Writes the configuration file of a settings struct, without a program that reads it (an
 * existing file is refused, as by GParserBuilder::writeConfigFile())
 *
 * @param config_file The file to write
 * @param values The values written (each also as the entry's default)
 * @param description The description (the struct's keys() by default, or a GSettingsListT)
 * @param header The header of the file
 */
template <typename settings_type, SettingsDescription description_type>
void writeSettings(
    const std::filesystem::path &config_file,
    settings_type values,
    const description_type &description,
    const std::string &header = ""
) {
    GParserBuilder gpb;
    registerFileSettings(gpb, values, description);
    gpb.writeConfigFile(config_file, header);
}

/**
 * @brief See writeSettings(); the description is the struct's keys()
 * @param config_file The file @param values The values @param header The header
 */
template <DescribedSettings settings_type>
void writeSettings(
    const std::filesystem::path &config_file,
    settings_type values = settings_type{},
    const std::string &header = ""
) {
    writeSettings(config_file, std::move(values), settings_type::keys(), header);
}

/******************************************************************************/
/**
 * @brief Serializes a settings struct through its description: each member is written to the
 * archive, or read from it, under its key (the members of a group each under their own). The
 * description is the one list of the struct's members, so serializing, comparing (the struct's
 * operator==) and reading its file cannot drift apart. A struct calls it from a one-line
 * serialize() member:
 *
 * <!-- compiled: libs/geneva/docprograms/guide/class_comments.cpp [class-comment-serialize] -->
 * @code
 *   template <typename archive_type>
 *   void serialize(archive_type &ar, unsigned int) { Gem::Common::serializeSettings(ar, *this); }
 * @endcode
 *
 * @param ar The archive
 * @param settings The struct
 */
template <typename archive_type, DescribedSettings settings_type>
void serializeSettings(archive_type &ar, settings_type &settings) {
    // The description is built once per struct type (keys and comments are strings): a struct that
    // travels with every work item must not allocate them on every send. The initialization of a
    // function-local static is thread-safe, and the description is not changed after it.
    static const auto DESCRIPTION = settings_type::keys();
    Detail::forEachSetting(DESCRIPTION, [&ar, &settings](const auto &entry) {
        Detail::GSettingAccess::serialize(entry, ar, settings);
    });
}

/******************************************************************************/

/**
 * @brief Sets the number that the key @p key of a settings struct holds, as a configuration file
 * would; the struct's check() is not run. With settingValue() it lets a program change a setting it
 * knows only by its key (a meta-optimizer that tunes the settings of an algorithm).
 *
 * @param settings The struct
 * @param key The key, "group/entry" for an entry of a settingGroup()
 * @param value The value; a member of an integer type takes only a whole number of its range
 * @throws GException if the struct has no such key, the member is not a number (a bool, an enum,
 *         a text or an optional is not), or the value does not fit an integer member
 */
template <DescribedSettings settings_type>
void setSettingValue(settings_type &settings, std::string_view key, double value) {
    bool found = false;
    Detail::forEachKeyedMember(settings, [key, value, &found](const std::string &k, auto &member) {
        using member_type = std::remove_cvref_t<decltype(member)>;
        if(k != key) {
            return;
        }
        found = true;
        if constexpr(std::is_arithmetic_v<member_type> and not std::is_same_v<member_type, bool>) {
            if constexpr(std::is_integral_v<member_type>) {
                checkThat(
                    std::trunc(value) == value and
                        value >= static_cast<double>(std::numeric_limits<member_type>::lowest()) and
                        // One above the largest value: that one itself rounds up as a double in 64 bits
                        value < std::ldexp(1., std::numeric_limits<member_type>::digits),
                    "The setting ",
                    k,
                    " takes a whole number of its range, not ",
                    value
                );
            }
            member = static_cast<member_type>(value);
        }
        else {
            checkThat(false, "The setting ", k, " is not a number");
        }
    });
    checkThat(found, "There is no setting \"", std::string(key), "\"");
}

/**
 * @brief The number that the key @p key of a settings struct holds (see setSettingValue())
 * @param settings The struct
 * @param key The key, "group/entry" for an entry of a settingGroup()
 * @return The value
 * @throws GException if the struct has no such key or the member is not a number
 */
template <DescribedSettings settings_type>
[[nodiscard]] double settingValue(const settings_type &settings, std::string_view key) {
    std::optional<double> result;
    bool found = false;
    Detail::forEachKeyedMember(
        settings,
        [key, &result, &found](const std::string &k, const auto &member) {
            using member_type = std::remove_cvref_t<decltype(member)>;
            if(k != key) {
                return;
            }
            found = true;
            if constexpr(
                std::is_arithmetic_v<member_type> and not std::is_same_v<member_type, bool>
            ) {
                result = static_cast<double>(member);
            }
        }
    );
    checkThat(found, "There is no setting \"", std::string(key), "\"");
    checkThat(result.has_value(), "The setting ", std::string(key), " is not a number");
    return result.value();
}

/******************************************************************************/

} /* namespace Gem::Common */
