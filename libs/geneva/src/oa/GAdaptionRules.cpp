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

#include "geneva/oa/GAdaptionRules.hpp"
#include "common/GCommonHelperFunctions.hpp" // nearestName()
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GJsonIO.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GSettings.hpp"
#include "geneva/oa/GAdaption.hpp" // makeAdaptionConfig()
#include "geneva/oa/GAdaptionConfig.hpp"
#include <exception>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
namespace {

/** @brief The keys of the file at its root */
const std::vector<std::string>
    ROOT_KEYS{"defaults", "labels", "max_unsuccessful_adaptions", "max_retries_until_valid"};
/** @brief The value types of a genome, as the keys of "defaults" name them */
const std::vector<std::string> VALUE_TYPES{"double", "float", "int32", "bool"};

/**
 * @brief Refuses the file @param file The file @param why What is wrong, as the end of the sentence
 * that starts with the file
 */
[[noreturn]] void refuse(const std::filesystem::path &file, const std::string &why) {
    throw Gem::Common::GException(
        Gem::Common::GErrorStreamer() << "The adaption file " << file.string() << ' ' << why << '\n'
    );
}

/**
 * @brief Refuses a key that is none of @p names, with the nearest of them
 * @param file The file @param unknown The key @param names The keys known there
 * @param where Where the key stands ("" at the root)
 */
[[noreturn]] void refuseUnknown(
    const std::filesystem::path &file,
    const std::string &unknown,
    const std::vector<std::string> &names,
    const std::string &where
) {
    const auto nearest = Gem::Common::nearestName(unknown, names);
    refuse(
        file,
        std::format(
            "has the unknown key \"{}\"{}. {}",
            unknown,
            where.empty() ? "" : " under \"" + where + "\"",
            nearest ? std::format("Did you mean \"{}\"?", *nearest) : "No known key is similar."
        )
    );
}

/**
 * @brief The object a key holds @param file The file @param value The value of the key
 * @param where The key, for the message @return The object
 */
const boost::json::object &objectOf(
    const std::filesystem::path &file,
    const boost::json::value &value,
    const std::string &where
) {
    if(not value.is_object()) {
        refuse(file, std::format("holds no JSON object under \"{}\"", where));
    }
    return value.get_object();
}

/**
 * @brief The adaptors a value type has, the first its default
 * @param type The value type @return The adaptors' names
 */
std::vector<std::string> adaptorsOf(std::string_view type) {
    if(type == "bool") {
        return {"flip"};
    }
    if(type == "int32") {
        return {"gauss", "flip"};
    }
    return {"gauss", "bigauss"};
}

/**
 * @brief The adaptor an entry names, read through the settings parser, or nothing
 * @param file The file @param entry The entry @param where Its place in the file
 * @return The adaptor's name, if the entry names one
 */
std::optional<std::string> namedAdaptor(
    const std::filesystem::path &file,
    const boost::json::object &entry,
    const std::string &where
) {
    std::optional<std::string> adaptor;
    Gem::Common::GParserBuilder gpb;
    gpb.registerFileParameter<std::optional<std::string>>("adaptor", adaptor, std::nullopt);
    try {
        gpb.loadFromDocument(entry, file, /* run_unknown_key_check = */ false);
    }
    catch(const std::exception &e) {
        refuse(file, std::format("is wrong under \"{}\": {}", where, e.what()));
    }
    return adaptor;
}

/**
 * @brief The adaptor of an entry: the one it names, else @p otherwise; refused if the value type
 * does not have it
 * @param file The file @param entry The entry @param type The value type of the groups it is for
 * @param otherwise The adaptor of an entry that names none @param where Its place in the file
 * @return The adaptor's name
 */
std::string adaptorOf(
    const std::filesystem::path &file,
    const boost::json::object &entry,
    const std::string &type,
    const std::string &otherwise,
    const std::string &where
) {
    const std::string adaptor = namedAdaptor(file, entry, where).value_or(otherwise);
    const std::vector<std::string> adaptors = adaptorsOf(type);
    if(not std::ranges::contains(adaptors, adaptor)) {
        refuse(
            file,
            std::format(
                R"(gives the adaptor "{}" under "{}" to {} groups, which take {})",
                adaptor,
                where,
                type,
                adaptors | std::views::join_with(std::string(" or ")) |
                    std::ranges::to<std::string>()
            )
        );
    }
    return adaptor;
}

/**
 * @brief Reads an entry into the settings of its adaptor, through the settings parser: a key the
 * entry gives replaces the field, a key the adaptor does not take is refused with the nearest one
 * @param file The file @param entry The entry @param settings The settings, read into
 * @param where The entry's place in the file, for the message
 */
template <typename settings_type>
void readInto(
    const std::filesystem::path &file,
    const boost::json::object &entry,
    settings_type &settings,
    const std::string &where
) {
    Gem::Common::GParserBuilder gpb;
    Gem::Common::registerFileSettings(gpb, settings, settings_type::keys());
    gpb.registerFileParameter<std::optional<std::string>>(
        "adaptor",
        std::nullopt,
        [](const std::optional<std::string> &) { /* read by namedAdaptor() */ }
    );
    try {
        gpb.loadFromDocument(entry, file);
    }
    catch(const std::exception &e) {
        refuse(file, std::format("is wrong under \"{}\": {}", where, e.what()));
    }
}

/**
 * @brief The settings of an adaptor from the entries that apply, in their order (the defaults of
 * the value type, then the label's entry)
 * @param file The file @param adaptor The adaptor @param entries The entries and their places
 * @return The settings
 */
GAdaptorSettings settingsOf(
    const std::filesystem::path &file,
    const std::string &adaptor,
    const std::vector<std::pair<const boost::json::object *, std::string>> &entries
) {
    GAdaptorSettings settings;
    if(adaptor == "bigauss") {
        settings = BiGaussSettings{};
    }
    else if(adaptor == "flip") {
        settings = FlipSettings{};
    }
    std::visit(
        [&](auto &s) {
            for(const auto &[entry, where] : entries) {
                readInto(file, *entry, s, where);
            }
        },
        settings
    );
    return settings;
}

/**
 * @brief Refuses settings whose numbers do not fit together (the settings' check())
 * @param file The file @param settings The settings @param where The entry they come from
 */
void checkFit(
    const std::filesystem::path &file,
    const GAdaptorSettings &settings,
    const std::string &where
) {
    std::visit(
        [&](const auto &s) {
            try {
                s.check();
            }
            catch(const Gem::Common::GException &e) {
                refuse(
                    file,
                    std::format(
                        "gives numbers that do not fit together under \"{}\": {}",
                        where,
                        Gem::Common::trimWhitespace(e.what())
                    )
                );
            }
        },
        settings
    );
}

} // namespace

/******************************************************************************/
/**
 * The file is read once and the entries of "defaults" are checked against their adaptors; those
 * of "labels" meet their value types only in a genome (resolve()).
 */
GAdaptionRules::GAdaptionRules(std::filesystem::path file)
  : file_(std::move(file)) {
    if(not std::filesystem::is_regular_file(file_)) {
        refuse(file_, "does not exist or is not a file");
    }
    boost::json::value root;
    try {
        root = Gem::Common::parseJsonFile(file_);
    }
    catch(const std::exception &e) {
        refuse(file_, std::string("is not valid JSON: ") + e.what());
    }
    if(not root.is_object()) {
        refuse(file_, "holds no JSON object at its root");
    }
    boost::json::object numbers; // the two numbers of the root, read through the parser
    for(const auto &key_value : root.get_object()) {
        const std::string key(key_value.key());
        if(key == "defaults") {
            for(const auto &typed : objectOf(file_, key_value.value(), key)) {
                const std::string type(typed.key());
                const std::string where = "defaults/" + type;
                if(not std::ranges::contains(VALUE_TYPES, type)) {
                    refuseUnknown(file_, type, VALUE_TYPES, key);
                }
                const auto &entry = objectOf(file_, typed.value(), where);
                const std::string adaptor =
                    adaptorOf(file_, entry, type, adaptorsOf(type).front(), where);
                checkFit(file_, settingsOf(file_, adaptor, {{&entry, where}}), where);
                defaults_[type] = entry;
            }
        }
        else if(key == "labels") {
            for(const auto &labelled : objectOf(file_, key_value.value(), key)) {
                const std::string label(labelled.key());
                labels_[label] = objectOf(file_, labelled.value(), "labels/" + label);
            }
        }
        else if(key == "max_unsuccessful_adaptions" or key == "max_retries_until_valid") {
            numbers[key] = key_value.value();
        }
        else if(key != "header") {
            refuseUnknown(file_, key, ROOT_KEYS, "");
        }
    }
    Gem::Common::GParserBuilder gpb;
    gpb.registerFileParameter<std::optional<std::size_t>>(
        "max_unsuccessful_adaptions",
        max_unsuccessful_adaptions_,
        std::nullopt
    );
    gpb.registerFileParameter<std::optional<std::size_t>>(
        "max_retries_until_valid",
        max_retries_until_valid_,
        std::nullopt
    );
    try {
        gpb.loadFromDocument(numbers, file_);
    }
    catch(const std::exception &e) {
        refuse(file_, std::format("is wrong: {}", e.what()));
    }
}

/******************************************************************************/
/**
 * The adaptor is the one the defaults of the type name (else the type's first), replaced by the
 * one the label's entry names; the entries whose adaptor it is are read in that order.
 */
GAdaptorSettings
GAdaptionRules::settingsFor(const std::string &type, const std::string &label) const {
    std::vector<std::pair<const boost::json::object *, std::string>> entries;
    std::string adaptor = adaptorsOf(type).front();
    if(const auto typed = defaults_.find(type); typed != defaults_.end()) {
        std::string where = "defaults/";
        where += type;
        adaptor = adaptorOf(file_, typed->second, type, adaptor, where);
        entries.emplace_back(&typed->second, where);
    }
    if(const auto labelled = labels_.find(label); labelled != labels_.end()) {
        std::string where = "labels/";
        where += label;
        const std::string own = adaptorOf(file_, labelled->second, type, adaptor, where);
        if(own != adaptor) {
            entries.clear();
            adaptor = own;
        }
        entries.emplace_back(&labelled->second, where);
    }
    GAdaptorSettings settings = settingsOf(file_, adaptor, entries);
    checkFit(file_, settings, entries.empty() ? "the library defaults" : entries.back().second);
    return settings;
}

/******************************************************************************/
namespace {
/**
 * @brief Gives the groups of one channel the adaptors of their settings
 * @param groups The channel's groups @param handle_of The authoring handle of group i
 * @param settings_of The settings of a group, from its label id
 */
template <typename T, typename handle_function_type, typename settings_function_type>
void author(
    const std::vector<Genome::GroupSpec<T>> &groups,
    const handle_function_type &handle_of,
    const settings_function_type &settings_of
) {
    for(std::size_t i = 0; i < groups.size(); ++i) {
        std::visit(
            [&](const auto &s) {
                using settings_type = std::remove_cvref_t<decltype(s)>;
                if constexpr(std::is_same_v<settings_type, FlipSettings>) {
                    if constexpr(std::is_integral_v<T>) {
                        handle_of(i).flip(s);
                    }
                }
                else if constexpr(std::is_same_v<settings_type, BiGaussSettings>) {
                    if constexpr(std::is_floating_point_v<T>) {
                        handle_of(i).biGauss(s);
                    }
                }
                else if constexpr(std::is_floating_point_v<T>) {
                    handle_of(i).gauss(s);
                }
                else if constexpr(std::is_same_v<T, std::int32_t>) {
                    handle_of(i).int32Gauss(s);
                }
            },
            settings_of(groups[i].label_id)
        );
    }
}
} // namespace

/******************************************************************************/
/**
 * Every label the file names must be one of the genome's. A group without a label, or with one
 * the file does not name, takes the defaults of its value type. Each group is resolved by
 * settingsFor(), once per value type and label.
 */
GAdaptionConfig GAdaptionRules::resolve(const Genome::GGenome &genome) const {
    auto cfg = makeAdaptionConfig(genome);
    for(const std::string &label : labels_ | std::views::keys) {
        if(cfg.labelId(label) < 0) {
            refuse(
                file_,
                std::format(
                    "names the label \"{}\", which the genome does not have (its labels: {})",
                    label,
                    cfg.labels().empty() ? std::string("none")
                                         : cfg.labels() | std::views::join_with(std::string(", ")) |
                                               std::ranges::to<std::string>()
                )
            );
        }
    }

    std::map<std::pair<std::string, std::int32_t>, GAdaptorSettings> known;
    const auto settings_of = [&](const std::string &type) {
        return [&, type](std::int32_t label_id) {
            const auto id = std::make_pair(type, label_id);
            if(const auto it = known.find(id); it != known.end()) {
                return it->second;
            }
            const std::string label =
                label_id < 0 ? std::string() : cfg.labels().at(static_cast<std::size_t>(label_id));
            return known.emplace(id, settingsFor(type, label)).first->second;
        };
    };
    author(
        cfg.doubleGroups(),
        [&](std::size_t i) { return cfg.groupDouble(i); },
        settings_of("double")
    );
    author(
        cfg.floatGroups(),
        [&](std::size_t i) { return cfg.groupFloat(i); },
        settings_of("float")
    );
    author(
        cfg.int32Groups(),
        [&](std::size_t i) { return cfg.groupInt32(i); },
        settings_of("int32")
    );
    author(cfg.boolGroups(), [&](std::size_t i) { return cfg.groupBool(i); }, settings_of("bool"));

    if(max_unsuccessful_adaptions_) {
        cfg.setMaxUnsuccessfulAdaptions(*max_unsuccessful_adaptions_);
    }
    if(max_retries_until_valid_) {
        cfg.setMaxRetriesUntilValid(*max_retries_until_valid_);
    }
    return cfg;
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
