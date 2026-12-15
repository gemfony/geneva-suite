/**
 * @file GMyProblem.hpp
 */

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
 * The problem of section 6 of docs/writing-optimization-problems.md: a config-driven problem, built by
 * GIndividualFactoryT from ./config/MyProblem.json, compiled into MyOptimizer and loaded as
 * libMyProblem.so. Its evaluate() is the one of section 1.
 */

#pragma once

#include <cstddef>
#include <string_view>
#include <tuple>
#include <vector>

#include "common/GSettings.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"

/**
 * A sum of squares over a configured number of doubles
 */
class GMyProblem : public Gem::Geneva::Genome::GGenomeT<GMyProblem> {
public:
    /** @brief No data members beyond the genome */
    static constexpr bool genome_only = true;
    /** @brief The class name, also its archive tag */
    static constexpr std::string_view class_name = "MyProblem";

    /** @brief The configurable values, read from the configuration file */
    struct Config {
        std::size_t n_parameters = 5; ///< The number of parameters

        /**
         * @brief The keys of the configuration file
         * @return The description
         */
        static auto keys() {
            return std::make_tuple(
                Gem::Common::setting(
                    "n_parameters",
                    &Config::n_parameters,
                    "The number of parameters"
                )
            );
        }
    };

    /** @brief Builds the structure of the genome */
    static Gem::Geneva::Genome::GGenomeData buildGenome(const Config &config);

protected:
    /** @brief The sum of the squares of the parameters */
    [[nodiscard]] std::vector<double> evaluate() const override;
};
