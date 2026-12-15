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
#include <algorithm>
#include <exception>
#include <format>
#include <map>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
namespace {

/** @brief The keys of the file at its root */
const std::vector<std::string> ROOT_KEYS{
    "defaults",
    "containers",
    "labels",
    "max_unsuccessful_adaptions",
    "max_retries_until_valid"
};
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

/**
 * @brief Reads the entries under a key (the labels, or the container paths) into a map, by name
 * @param file The file @param value The value of the key @param key The key
 * @param entries Receives the entries
 */
void readEntries(
    const std::filesystem::path &file,
    const boost::json::value &value,
    const std::string &key,
    std::map<std::string, boost::json::object, std::less<>> &entries
) {
    for(const auto &named : objectOf(file, value, key)) {
        const std::string name(named.key());
        entries[name] = objectOf(file, named.value(), std::format("{}/{}", key, name));
    }
}

/**
 * @brief Refuses an entry whose name (a label, or a container path) the genome does not have
 * @param file The file @param entries The entries, by name @param known The names the genome has
 * @param what What the names are ("label", "container")
 */
void refuseUnknownNames(
    const std::filesystem::path &file,
    const std::map<std::string, boost::json::object, std::less<>> &entries,
    const std::vector<std::string> &known,
    std::string_view what
) {
    for(const std::string &name : entries | std::views::keys) {
        if(not std::ranges::contains(known, name)) {
            refuse(
                file,
                std::format(
                    "names the {} \"{}\", which the genome does not have (its {}s: {})",
                    what,
                    name,
                    what,
                    known.empty() ? std::string("none")
                                  : known | std::views::join_with(std::string(", ")) |
                                        std::ranges::to<std::string>()
                )
            );
        }
    }
}

/**
 * @brief The content of an adaption file
 * @param file The file @return Its JSON value
 * @throws GException naming the file: one that does not exist or is no valid JSON
 */
boost::json::value readRoot(const std::filesystem::path &file) {
    if(not std::filesystem::is_regular_file(file)) {
        refuse(file, "does not exist or is not a file");
    }
    try {
        return Gem::Common::parseJsonFile(file);
    }
    catch(const std::exception &e) {
        refuse(file, std::string("is not valid JSON: ") + e.what());
    }
}

} // namespace

/******************************************************************************/
/** The file is read once (see the constructor from its content). */
GAdaptionRules::GAdaptionRules(const std::filesystem::path &file)
  : GAdaptionRules(readRoot(file), file) { /* nothing */
}

/******************************************************************************/
/**
 * The entries of "defaults" are checked against their adaptors; those of "labels" meet their value
 * types only in a genome (resolve()).
 */
GAdaptionRules::GAdaptionRules(const boost::json::value &root, std::filesystem::path origin)
  : file_(std::move(origin)) {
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
        else if(key == "containers") {
            readEntries(file_, key_value.value(), key, containers_);
        }
        else if(key == "labels") {
            readEntries(file_, key_value.value(), key, labels_);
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
 * The entries apply in order -- the defaults of the type, the containers' outermost first, the label's
 * -- and each names its adaptor or keeps the one before it; an entry that changes the adaptor drops the
 * entries before it, whose keys belong to another adaptor.
 */
GAdaptorSettings GAdaptionRules::settingsFor(
    const std::string &type,
    const std::string &label,
    const std::string &container
) const {
    std::vector<std::pair<const boost::json::object *, std::string>> entries;
    std::string adaptor = adaptorsOf(type).front();
    const auto apply = [&](const boost::json::object &entry, std::string where) {
        const std::string own = adaptorOf(file_, entry, type, adaptor, where);
        if(own != adaptor) {
            entries.clear();
            adaptor = own;
        }
        entries.emplace_back(&entry, std::move(where));
    };
    if(const auto typed = defaults_.find(type); typed != defaults_.end()) {
        apply(typed->second, "defaults/" + type);
    }
    // The containers on the way from the root to the group's own, each by its path
    std::string path;
    for(const auto name :
        std::views::split(std::string_view(container), Genome::CONTAINER_PATH_SEPARATOR)) {
        if(container.empty()) {
            break;
        }
        if(not path.empty()) {
            path += Genome::CONTAINER_PATH_SEPARATOR;
        }
        path.append(name.begin(), name.end());
        if(const auto contained = containers_.find(path); contained != containers_.end()) {
            apply(contained->second, std::format("containers/{} (for its {} groups)", path, type));
        }
    }
    if(const auto labelled = labels_.find(label); labelled != labels_.end()) {
        apply(labelled->second, "labels/" + label);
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
 * @param settings_of The settings of group i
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
            settings_of(i)
        );
    }
}
} // namespace

/******************************************************************************/
/**
 * Every label and every container path the file names must be one of the genome's. A group takes the
 * defaults of its value type, overridden by the entries of its containers and of its label that the
 * file has. Each group is resolved by settingsFor(), once per value type, container and label.
 */
GAdaptionConfig GAdaptionRules::resolve(const Genome::GGenome &genome) const {
    auto cfg = makeAdaptionConfig(genome);
    const Genome::GGenomeLayout &layout = *genome.layout();
    refuseUnknownNames(file_, labels_, cfg.labels(), "label");
    std::vector<std::string> paths;
    for(std::uint32_t k = 1; k < layout.containers.size(); ++k) {
        paths.push_back(layout.containerPath(k));
    }
    refuseUnknownNames(file_, containers_, paths, "container");

    std::map<std::tuple<std::string, std::uint32_t, std::int32_t>, GAdaptorSettings> known;
    const auto settings_of =
        [&](const std::string &type, const auto &layout_groups, const auto &groups) {
            return [&, type](std::size_t i) {
                const std::int32_t label_id = groups[i].label_id;
                const std::uint32_t container = layout_groups.at(i).container_id;
                const auto id = std::make_tuple(type, container, label_id);
                if(const auto it = known.find(id); it != known.end()) {
                    return it->second;
                }
                const std::string label = label_id < 0
                                            ? std::string()
                                            : cfg.labels().at(static_cast<std::size_t>(label_id));
                return known.emplace(id, settingsFor(type, label, layout.containerPath(container)))
                    .first->second;
            };
        };
    author(
        cfg.doubleGroups(),
        [&](std::size_t i) { return cfg.groupDouble(i); },
        settings_of("double", layout.d.groups, cfg.doubleGroups())
    );
    author(
        cfg.floatGroups(),
        [&](std::size_t i) { return cfg.groupFloat(i); },
        settings_of("float", layout.f.groups, cfg.floatGroups())
    );
    author(
        cfg.int32Groups(),
        [&](std::size_t i) { return cfg.groupInt32(i); },
        settings_of("int32", layout.i.groups, cfg.int32Groups())
    );
    author(
        cfg.boolGroups(),
        [&](std::size_t i) { return cfg.groupBool(i); },
        settings_of("bool", layout.b.groups, cfg.boolGroups())
    );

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
