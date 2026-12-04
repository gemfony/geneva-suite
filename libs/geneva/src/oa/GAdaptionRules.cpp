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
#include "geneva/oa/GAdaption.hpp" // makeAdaptionConfig()
#include "geneva/oa/GAdaptionConfig.hpp"
#include <algorithm>
#include <exception>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
namespace {

/** @brief The keys of the file at its root */
const std::vector<std::string>
    ROOT_KEYS{"defaults", "labels", "max_unsuccessful_adaptions", "max_retries_until_valid"};
/** @brief The value types of a genome, as the keys of "defaults" name them */
const std::vector<std::string> VALUE_TYPES{"double", "float", "int32", "bool"};
/** @brief The keys a flip adaptor (of a bool group) takes */
const std::vector<std::string> FLIP_KEYS{
    "adaptor",
    "adaption_probability",
    "adapt_adaption_probability",
    "min_adaption_probability",
    "max_adaption_probability",
    "mode"
};

/**
 * @brief Refuses the file @param file The file @param why What is wrong, as the end of the sentence
 * that starts with the file
 */
[[noreturn]] void refuse(const std::filesystem::path &file, const std::string &why) {
    throw Gem::Common::gem_exception(
        Gem::Common::g_error_streamer()
        << "The adaption file " << file.string() << ' ' << why << '\n'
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
 * @brief Reads one entry through the settings parser (a key no entry has is refused, with the
 * nearest one) @param file The file @param entry The entry @param where Its place in the file
 * @return The entry's rule
 */
GAdaptionRule readRule(
    const std::filesystem::path &file,
    const boost::json::value &entry,
    const std::string &where
) {
    GAdaptionRule rule;
    Gem::Common::GParserBuilder gpb;
    Gem::Common::registerFileSettings(gpb, rule, GAdaptionRule::settings());
    try {
        gpb.loadFromDocument(objectOf(file, entry, where), file);
    }
    catch(const std::exception &e) {
        refuse(file, std::format("is wrong under \"{}\": {}", where, e.what()));
    }
    return rule;
}

/** @brief The keys a rule gives @param rule The rule @return Its keys that are set */
std::vector<std::string> givenKeys(const GAdaptionRule &rule) {
    std::vector<std::string> keys;
    std::apply(
        [&](const auto &...entry) {
            ((rule.*entry.member() ? keys.push_back(entry.key()) : void()), ...);
        },
        GAdaptionRule::settings()
    );
    return keys;
}

/**
 * @brief A rule overridden by another: each key @p over gives replaces the one of @p rule
 * @param rule The rule below @param over The rule above @return The rule of both
 */
GAdaptionRule overridden(GAdaptionRule rule, const GAdaptionRule &over) {
    std::apply(
        [&](const auto &...entry) {
            ((over.*entry.member() ? void(rule.*entry.member() = over.*entry.member()) : void()),
             ...);
        },
        GAdaptionRule::settings()
    );
    return rule;
}

/**
 * @brief Refuses a rule that does not fit the adaptor of a value type: another adaptor, or a key
 * the adaptor does not take @param file The file @param rule The rule
 * @param type The value type ("double" or "bool") @param where The rule's place in the file
 */
void checkFits(
    const std::filesystem::path &file,
    const GAdaptionRule &rule,
    const std::string &type,
    const std::string &where
) {
    const std::string adaptor = type == "bool" ? "flip" : "gauss";
    if(rule.adaptor and *rule.adaptor != adaptor) {
        refuse(
            file,
            std::format(
                "gives the adaptor \"{}\" under \"{}\", but {} groups take \"{}\" (an adaption "
                "file "
                "knows no other adaptor yet)",
                *rule.adaptor,
                where,
                type,
                adaptor
            )
        );
    }
    if(type != "bool") {
        return;
    }
    for(const std::string &key : givenKeys(rule)) {
        if(not std::ranges::contains(FLIP_KEYS, key)) {
            refuse(
                file,
                std::format(
                    R"(gives "{}" under "{}" to bool groups, whose flip adaptor takes only {})",
                    key,
                    where,
                    FLIP_KEYS | std::views::join_with(std::string(", ")) |
                        std::ranges::to<std::string>()
                )
            );
        }
    }
}

/**
 * @brief The numbers of a Gauss adaptor a rule gives; a key it leaves out keeps the library default
 * @param r The rule @return The numbers
 */
GaussSettings gaussSettings(const GAdaptionRule &r) {
    GaussSettings g;
    g.sigma = r.sigma.value_or(g.sigma);
    g.sigma_sigma = r.sigma_sigma.value_or(g.sigma_sigma);
    g.min_sigma = r.min_sigma.value_or(g.min_sigma);
    g.max_sigma = r.max_sigma.value_or(g.max_sigma);
    g.adaption_probability = r.adaption_probability.value_or(g.adaption_probability);
    g.adapt_adaption_probability =
        r.adapt_adaption_probability.value_or(g.adapt_adaption_probability);
    g.adaption_threshold = r.adaption_threshold.value_or(g.adaption_threshold);
    g.mode = r.mode.value_or(g.mode);
    g.min_adaption_probability = r.min_adaption_probability.value_or(g.min_adaption_probability);
    g.max_adaption_probability = r.max_adaption_probability.value_or(g.max_adaption_probability);
    return g;
}

/**
 * @brief The numbers of a flip adaptor a rule gives; a key it leaves out keeps the library default
 * @param r The rule @return The numbers
 */
FlipSettings flipSettings(const GAdaptionRule &r) {
    FlipSettings f;
    f.adaption_probability = r.adaption_probability.value_or(f.adaption_probability);
    f.adapt_adaption_probability =
        r.adapt_adaption_probability.value_or(f.adapt_adaption_probability);
    f.min_adaption_probability = r.min_adaption_probability.value_or(f.min_adaption_probability);
    f.max_adaption_probability = r.max_adaption_probability.value_or(f.max_adaption_probability);
    f.mode = r.mode.value_or(f.mode);
    return f;
}

} // namespace

/******************************************************************************/
/**
 * The file is read once; the rules are resolved for a genome by resolve().
 */
GAdaptionRules::GAdaptionRules(std::filesystem::path file)
  : file_(std::move(file)) {
    if(not std::filesystem::is_regular_file(file_)) {
        refuse(file_, "does not exist or is not a file");
    }
    const boost::json::value root = Gem::Common::parseJsonFile(file_);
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
                if(type == "float" or type == "int32") {
                    refuse(
                        file_,
                        std::format(
                            "gives \"{}\", but an adaption file configures double and bool groups "
                            "only, as yet",
                            where
                        )
                    );
                }
                if(type != "double" and type != "bool") {
                    refuseUnknown(file_, type, VALUE_TYPES, key);
                }
                defaults_[type] = readRule(file_, typed.value(), where);
                checkFits(file_, defaults_[type], type, where);
            }
        }
        else if(key == "labels") {
            for(const auto &labelled : objectOf(file_, key_value.value(), key)) {
                const std::string label(labelled.key());
                labels_[label] = readRule(file_, labelled.value(), "labels/" + label);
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
 * Every label the file names must be one of the genome's; a group without a label, or with one
 * the file does not name, takes the defaults of its value type.
 */
std::shared_ptr<GAdaptionConfig> GAdaptionRules::resolve(const Genome::GGenome &genome) const {
    auto cfg = makeAdaptionConfig(genome);
    if(not cfg->floatGroups().empty() or not cfg->int32Groups().empty()) {
        refuse(
            file_,
            std::format(
                "cannot configure the {} float and {} int32 groups of the genome: an adaption "
                "file configures double and bool groups only, as yet",
                cfg->floatGroups().size(),
                cfg->int32Groups().size()
            )
        );
    }
    for(const std::string &label : labels_ | std::views::keys) {
        if(cfg->labelId(label) < 0) {
            refuse(
                file_,
                std::format(
                    "names the label \"{}\", which the genome does not have (its labels: {})",
                    label,
                    cfg->labels().empty()
                        ? std::string("none")
                        : cfg->labels() | std::views::join_with(std::string(", ")) |
                              std::ranges::to<std::string>()
                )
            );
        }
    }

    // The rule of a group: the defaults of its type, overridden by the entry of its label
    const auto rule_of = [&](const std::string &type, std::int32_t label_id) {
        const auto typed = defaults_.find(type);
        GAdaptionRule rule = typed == defaults_.end() ? GAdaptionRule{} : typed->second;
        if(label_id < 0) {
            return rule;
        }
        const std::string &label = cfg->labels().at(static_cast<std::size_t>(label_id));
        if(const auto labelled = labels_.find(label); labelled != labels_.end()) {
            checkFits(file_, labelled->second, type, "labels/" + label);
            rule = overridden(std::move(rule), labelled->second);
        }
        return rule;
    };

    for(std::size_t i = 0; i < cfg->doubleGroups().size(); ++i) {
        cfg->groupDouble(i).gauss(
            gaussSettings(rule_of("double", cfg->doubleGroups()[i].label_id))
        );
    }
    for(std::size_t i = 0; i < cfg->boolGroups().size(); ++i) {
        cfg->groupBool(i).flip(flipSettings(rule_of("bool", cfg->boolGroups()[i].label_id)));
    }
    if(max_unsuccessful_adaptions_) {
        cfg->setMaxUnsuccessfulAdaptions(*max_unsuccessful_adaptions_);
    }
    if(max_retries_until_valid_) {
        cfg->setMaxRetriesUntilValid(*max_retries_until_valid_);
    }
    return cfg;
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
