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
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>

// Geneva headers go here
#include "common/GNumberOrAuto.hpp"
#include "common/GSettings.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

class GAdaptionConfig;

/******************************************************************************/
/**
 * @brief One entry of an adaption file (GAdaptionRules): the adaptor of a group and its numbers,
 * under the names of the fields of GaussSettings and FlipSettings. A key the entry leaves out is
 * not set: the entry below it decides (a label's entry overrides the defaults of the group's value
 * type), and at the bottom the library default (the initializer of the field).
 */
struct GAdaptionRule {
    std::optional<std::string> adaptor; ///< "gauss" (double groups) or "flip" (bool groups)
    std::optional<double> sigma;        ///< see GaussSettings
    std::optional<Gem::Common::GNumberOrAuto> sigma_sigma; ///< see GaussSettings
    std::optional<double> min_sigma;                       ///< see GaussSettings
    std::optional<double> max_sigma;                       ///< see GaussSettings
    std::optional<double> adaption_probability;            ///< see GaussSettings, FlipSettings
    std::optional<double> adapt_adaption_probability;      ///< see GaussSettings, FlipSettings
    std::optional<double> min_adaption_probability;        ///< see GaussSettings, FlipSettings
    std::optional<double> max_adaption_probability;        ///< see GaussSettings, FlipSettings
    std::optional<std::uint32_t> adaption_threshold;       ///< see GaussSettings
    std::optional<adaptionMode> mode;                      ///< see GaussSettings, FlipSettings

    /**
     * @brief The keys of an entry, each bound to its member (common/GSettings.hpp)
     * @return The description
     */
    static auto settings() {
        using Gem::Common::setting;
        using R = GAdaptionRule;
        return std::make_tuple(
            setting(
                "adaptor",
                &R::adaptor,
                "The adaptor: gauss (double groups), flip (bool groups)"
            ),
            setting("sigma", &R::sigma, "The start sigma, a fraction of the parameter's range"),
            setting("sigma_sigma", &R::sigma_sigma, "The self-adaption rate of sigma, or \"auto\""),
            setting("min_sigma", &R::min_sigma, "The lower bound of sigma"),
            setting("max_sigma", &R::max_sigma, "The upper bound of sigma"),
            setting(
                "adaption_probability",
                &R::adaption_probability,
                "The probability that a value is changed"
            ),
            setting(
                "adapt_adaption_probability",
                &R::adapt_adaption_probability,
                "The self-adaption rate of adaption_probability"
            ),
            setting(
                "min_adaption_probability",
                &R::min_adaption_probability,
                "The lower bound of adaption_probability"
            ),
            setting(
                "max_adaption_probability",
                &R::max_adaption_probability,
                "The upper bound of adaption_probability"
            ),
            setting(
                "adaption_threshold",
                &R::adaption_threshold,
                "Sigma self-adapts every that many adaptions"
            ),
            setting("mode", &R::mode, "ALWAYS, WITHPROBABILITY or NEVER")
        );
    }
};

/******************************************************************************/
/**
 * @brief The adaption file of an adapting algorithm (-a "ea(adaption=<file>)"): how the groups of a
 * genome are changed, written without knowing the genome. The genome knows nothing of the file, and
 * the file names no group by its position: it gives rules, which resolve() applies to the groups of
 * the genome the algorithm meets at the start of its run, the same way to every group of one value
 * type and label.
 *
 * The file is JSON, read through the collection's settings parser (each value as
 * <tt>{ "value": ... }</tt>, a key no entry has refused with the nearest one):
 * @code
 *   {
 *     "defaults": {
 *       "double": { "sigma": { "value": 0.025 }, "sigma_sigma": { "value": "auto" } },
 *       "bool":   { "adaption_probability": { "value": 0.05 } }
 *     },
 *     "labels": {
 *       "position": { "sigma": { "value": 0.11 }, "adaption_probability": { "value": 0.0041 } }
 *     },
 *     "max_unsuccessful_adaptions": { "value": 1000 },
 *     "max_retries_until_valid": { "value": 10 }
 *   }
 * @endcode
 * "defaults" holds an entry (GAdaptionRule) per value type, "labels" one per label of the genome;
 * a group takes the defaults of its type, overridden by the entry of its label. Every key is
 * optional; what nothing gives is the library default, so the empty file "{}" gives the
 * configuration an algorithm derives from the genome when it was given none. A double group gets a
 * Gauss adaptor, a bool group a flip adaptor. A float or int32 group is refused: an adaption file
 * configures double and bool groups only, as yet.
 */
class GAdaptionRules {
public:
    /**
     * @brief Reads an adaption file
     * @param file The file
     * @throws gem_exception naming the file: one that does not exist or is no JSON object, an
     *         unknown key (with the nearest known one), a value of the wrong type, a key that does
     *         not fit the adaptor of the value type of the defaults it stands under
     */
    explicit GAdaptionRules(std::filesystem::path file);

    /**
     * @brief The adaption configuration of a genome: each group's adaptor from the rules
     * @param genome The genome (of the population the algorithm runs on)
     * @return The configuration, built from the genome's groups
     * @throws gem_exception naming the file: a label the genome does not have, a key of a label's
     *         entry that does not fit the adaptor of a group carrying the label, a float or int32
     *         group
     */
    [[nodiscard]] std::shared_ptr<GAdaptionConfig> resolve(const Genome::GGenome &genome) const;

    /** @brief The file the rules were read from @return Its path */
    [[nodiscard]] const std::filesystem::path &file() const {
        return file_;
    }

private:
    std::filesystem::path file_; ///< The file
    /// The entries of "defaults", by value type
    std::map<std::string, GAdaptionRule, std::less<>> defaults_;
    /// The entries of "labels", by label
    std::map<std::string, GAdaptionRule, std::less<>> labels_;
    std::optional<std::size_t> max_unsuccessful_adaptions_; ///< see GAdaptionConfig
    std::optional<std::size_t> max_retries_until_valid_;    ///< see GAdaptionConfig
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
