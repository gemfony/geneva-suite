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
 * @file
 * @brief A module for the tests of geneva-optimize: a problem whose genome has int32 parameters
 * only, so that the program has no double parameter to print.
 */

#include <boost/config.hpp> // BOOST_SYMBOL_EXPORT

#include <cstdint>
#include <string_view>
#include <tuple>
#include <vector>

#include "common/GModuleManifest.hpp" // GemModuleManifest
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"
#include "geneva/genome/GIndividualModule.hpp" // Gem::Geneva::individualManifest<>

/** @brief Three int32 parameters in [0, 9]; the fitness is their sum (minimized) */
class GInt32OnlyProblem : public Gem::Geneva::Genome::GGenomeT<GInt32OnlyProblem> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GInt32OnlyProblem";

    /** @brief The factory installs the genome */
    GInt32OnlyProblem() = default;

    /** @brief The problem has no keys */
    struct Config {
        /** @brief No keys @return An empty tuple */
        static auto settings() {
            return std::make_tuple();
        }
    };

    /** @brief Three int32 parameters in [0, 9] @return The genome */
    static Gem::Geneva::Genome::GGenomeData buildGenome(const Config &) {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.addInt32s(3, Gem::Geneva::Genome::Bounds{.lower = 0, .upper = 9}).init(5);
        return b.build();
    }

protected:
    /** @brief The sum of the parameters @return It, as the one criterion */
    std::vector<double> evaluate() override {
        double sum = 0.;
        for(std::int32_t const x : this->parameterValues<std::int32_t>()) {
            sum += x;
        }
        return {sum};
    }
};

// The entry point the loader looks for
extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest();
extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest() {
    return Gem::Geneva::individualManifest<
        Gem::Geneva::Genome::GIndividualFactoryT<GInt32OnlyProblem>,
        "./config/GInt32OnlyProblem.json",
        "GInt32OnlyProblem">();
}
