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
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

// Boost header files go here
#include <boost/json/object.hpp>
#include <boost/json/value.hpp>

// Geneva headers go here
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/** @brief The settings of one group's adaptor, of whichever adaptor the rules give it */
using GAdaptorSettings = std::variant<GaussSettings, BiGaussSettings, FlipSettings>;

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
 *       "int32":  { "adaptor": { "value": "flip" }, "adaption_probability": { "value": 0.1 } },
 *       "bool":   { "adaption_probability": { "value": 0.05 } }
 *     },
 *     "containers": {
 *       "encoder":        { "sigma": { "value": 0.05 } },
 *       "encoder/layer1": { "sigma": { "value": 0.02 } }
 *     },
 *     "labels": {
 *       "position": { "sigma": { "value": 0.11 }, "adaption_probability": { "value": 0.0041 } },
 *       "peaks":    { "adaptor": { "value": "bigauss" }, "delta": { "value": 0.2 } }
 *     },
 *     "max_unsuccessful_adaptions": { "value": 1000 },
 *     "max_retries_until_valid": { "value": 10 }
 *   }
 * @endcode
 * "defaults" holds an entry per value type (double, float, int32, bool), "containers" one per path of
 * a container of the genome (GGenomeBuilder::addContainer(); the entry applies to every group in the
 * container and in the containers it holds), "labels" one per label of the genome. An entry names its adaptor ("adaptor": gauss or bigauss for double and float groups,
 * gauss or flip for int32 groups, flip for bool groups; without it, gauss, or flip for bool groups)
 * and the adaptor's numbers under the names of the fields of GaussSettings, BiGaussSettings,
 * Int32GaussSettings and FlipSettings; a key the adaptor does not take is refused. A group takes
 * the defaults of its value type, overridden by the entries of its containers from the outermost to
 * its own, and those by the entry of its label; an entry that names another adaptor than the entries
 * before it starts from that adaptor's library defaults. What nothing
 * gives is the library default, so the empty file "{}" gives the configuration an algorithm
 * derives from the genome when it was given none.
 */
class GAdaptionRules {
public:
    /**
     * @brief Reads an adaption file
     * @param file The file
     * @throws GException naming the file: one that does not exist or is no JSON object, an
     *         unknown key (with the nearest known one), a value of the wrong type, an adaptor a
     *         value type does not have, a key the adaptor of the defaults it stands under does not
     *         take
     */
    explicit GAdaptionRules(const std::filesystem::path &file);

    /**
     * @brief Reads the content of an adaption file that a program holds in memory (a
     * meta-optimizer that sets keys of it)
     * @param root The content, a JSON object
     * @param origin The name the messages give it
     * @throws GException naming @p origin, for the reasons of the constructor from a file
     */
    GAdaptionRules(const boost::json::value &root, std::filesystem::path origin);

    /**
     * @brief The adaption configuration of a genome: each group's adaptor from the rules
     * @param genome The genome (of the population the algorithm runs on)
     * @return The configuration, built from the genome's groups
     * @throws GException naming the file: a label or a container path the genome does not have,
     *         an adaptor or a key of a label's or a container's entry that does not fit a group it
     *         applies to
     */
    [[nodiscard]] GAdaptionConfig resolve(const Genome::GGenome &genome) const;

    /**
     * @brief The adaptor and its settings for one group, from its value type, label and containers
     * alone: the defaults of the type, overridden by the entries of its containers from the outermost
     * to its own, and those by the label's entry; an entry that names another adaptor than the ones
     * before it starts from that adaptor's library defaults. A group is resolved without knowing the
     * other groups of its genome.
     * @param type The group's value type: "double", "float", "int32" or "bool"
     * @param label The group's label; empty for a group without one
     * @param container The path of the group's container ("encoder/layer1"; empty for a group in
     * the root). The entries of the containers on the way to it apply, the outermost first.
     * @return The settings of the group's adaptor
     * @throws GException naming the file: an adaptor or a key that does not fit the value type
     */
    [[nodiscard]] GAdaptorSettings settingsFor(
        const std::string &type,
        const std::string &label,
        const std::string &container
    ) const;

    /** @brief The file the rules were read from @return Its path */
    [[nodiscard]] const std::filesystem::path &file() const {
        return file_;
    }

private:
    std::filesystem::path file_; ///< The file
    /// The entries of "defaults", by value type
    std::map<std::string, boost::json::object, std::less<>> defaults_;
    /// The entries of "labels", by label
    std::map<std::string, boost::json::object, std::less<>> labels_;
    /// The entries of "containers", by path
    std::map<std::string, boost::json::object, std::less<>> containers_;
    std::optional<std::size_t> max_unsuccessful_adaptions_; ///< see GAdaptionConfig
    std::optional<std::size_t> max_retries_until_valid_;    ///< see GAdaptionConfig
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
