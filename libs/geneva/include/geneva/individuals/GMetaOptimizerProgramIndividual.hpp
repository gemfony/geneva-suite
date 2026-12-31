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
#include "geneva/GNamespaceAliases.hpp"

// Standard header files go here
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// Geneva header files go here
#include "common/GSettings.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"
#include "geneva/individuals/GMetaKnobs.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"

namespace Gem::Geneva::Individuals {

/******************************************************************************/
/**
 * An umbrella-individual of the meta-optimization whose every sub-optimization is a run of a finished
 * program -- typically a Geneva program -- with generated configuration files. Its genome holds the
 * settings ("knobs") the meta-EA searches, one labelled group per knob (label "FILE:KEY"); its
 * fitness is the mean over n_runs_per_candidate runs of the best fitness each run recorded. The
 * runs of one evaluation follow each other; GMetaEvolutionaryAlgorithm runs at most
 * max_concurrent_runs evaluations at once (maxConcurrentEvaluations()).
 *
 * The tuning description (the file named by the key tuning_file) is a JSON object:
 *  - "program": the program; "arguments": its arguments (optional; "@RUN_DIRECTORY@" stands for the
 *    run directory);
 *  - "template_directory" (optional): its entries are linked into every run directory;
 *  - "base_config_directory": the program's complete configuration files (as a build materializes
 *    them); every *.json in it is written into the run directory's config/ with the overrides of
 *  - "fixed": { "FILE": { overrides in the shape of config-overrides.json } }, the knobs and the
 *    budget, through Gem::Common::applyConfigOverrides(), which refuses a key the file does not hold;
 *  - "knobs": [ { "file", "key" (a path into the file, "population/size"), "type" ("double" or
 *    "int"), "lower", "upper", "init", optionally "scale": "log" } ]; a double knob of the scale
 *    "log" (lower > 0) is searched as log10 of its value, each decade alike (0.0005 to 0.05: two);
 *  - "budget": { "file", "key", "start", "factor", "cap" }: the key holds
 *    OA::GMetaBudget::iterations() of the meta-iteration, the same for every candidate of it.
 * GOptimizer.json gets record_best_fitness = true: the run writes records/run_best_fitness.csv, whose
 * last row of rank 0 gives its best fitness (column global_best), whatever the report_interval of its
 * algorithms (but 0, with which they report nothing). The meta-optimization minimizes that
 * value; a maximizing program is not supported yet.
 *
 * Each run takes place in a directory of its own below run_directory (Gem::Common::runWithFileExchange()),
 * which is removed afterwards; it may take sub_run_startup_allowance + sub_run_time_per_iteration *
 * budget seconds (subRunTimeLimit()). A stop request ends a running program, and the evaluation
 * then ends with OA::throwSubRunInterrupted(); a run that fails or writes no best fitness ends it
 * with an error that names the command and the program's last output.
 */
class GMetaOptimizerProgramIndividual // NOLINT(cppcoreguidelines-special-member-functions)
  : public Genome::GGenomeT<GMetaOptimizerProgramIndividual>
  , public OA::GMetaUmbrellaI {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief Single declaration of this class's local data members */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("tuning_", self.tuning_),
            Gem::Common::makeMember("n_runs_per_candidate_", self.n_runs_per_candidate_),
            Gem::Common::makeMember("final_rating_factor_", self.final_rating_factor_),
            Gem::Common::makeMember("max_concurrent_runs_", self.max_concurrent_runs_),
            Gem::Common::makeMember("sub_run_startup_allowance_", self.sub_run_startup_allowance_),
            Gem::Common::makeMember(
                "sub_run_time_per_iteration_",
                self.sub_run_time_per_iteration_
            ),
            Gem::Common::makeMember("run_directory_", self.run_directory_)
        );
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, the tag in checkpoints */
    static constexpr std::string_view class_name = "GMetaOptimizerProgramIndividual";

    /** @brief The default constructor; the factory installs the genome and the settings */
    GMetaOptimizerProgramIndividual() = default;
    /** @brief The copy constructor @param cp The individual to copy */
    GMetaOptimizerProgramIndividual(const GMetaOptimizerProgramIndividual &cp) = default;
    ~GMetaOptimizerProgramIndividual() override = default;

    /** @brief The values of the configuration file (GIndividualFactoryT) */
    struct Config {
        std::filesystem::path tuning_file =
            "./config/GMetaOptimizerTuning.json"; ///< the tuning description
        std::size_t n_runs_per_candidate = 1;     ///< the runs whose mean is the fitness
        /// the factor of the runs in the rating after the search (0: no such rating)
        std::size_t final_rating_factor = 3;
        std::size_t max_concurrent_runs = 1;   ///< evaluations at once (maxConcurrentEvaluations())
        double sub_run_startup_allowance = 0.; ///< seconds a run may take beyond its budget's share
        double sub_run_time_per_iteration = 0.; ///< seconds per iteration of the budget; 0: none
        std::filesystem::path run_directory = "./meta-runs"; ///< where the run directories are made

        /**
         * @brief The keys of the configuration file, each bound to its member (common/GSettings.hpp)
         * @return The description
         */
        static auto keys() {
            using Gem::Common::setting;
            return std::make_tuple(
                setting(
                    "tuning_file",
                    &Config::tuning_file,
                    "The tuning description: the program, its configuration files, the knobs and "
                    "the budget"
                ),
                setting(
                    "n_runs_per_candidate",
                    &Config::n_runs_per_candidate,
                    "The runs of the program per candidate, one after the other; their mean is its "
                    "fitness"
                )
                    .formerly("n_runs_per_optimization"),
                setting(
                    "final_rating_factor",
                    &Config::final_rating_factor,
                    FINAL_RATING_FACTOR_HELP
                ),
                setting(
                    "max_concurrent_runs",
                    &Config::max_concurrent_runs,
                    "The candidates evaluated at once (each run sees every device of the host)"
                ),
                setting(
                    "sub_run_startup_allowance",
                    &Config::sub_run_startup_allowance,
                    "The seconds a run may take beyond sub_run_time_per_iteration times its budget "
                    "(what the "
                    "program needs for its start)"
                )
                    .formerly("sub_run_start_time"),
                setting(
                    "sub_run_time_per_iteration",
                    &Config::sub_run_time_per_iteration,
                    "The seconds a run may take per iteration of its budget; a run that takes "
                    "longer is ended "
                    "and fails (0: no limit)"
                ),
                setting(
                    "run_directory",
                    &Config::run_directory,
                    "The directory in which every run gets a directory of its own"
                )
            );
        }
    };

    /** @brief One labelled group per knob of the tuning description */
    static Genome::GGenomeData buildGenome(const Config &c);
    /** @brief Takes over the tuning description and the settings */
    static void applyConfig(GMetaOptimizerProgramIndividual &ind, const Config &c);

    /** @brief The evaluations that may run at once: max_concurrent_runs */
    [[nodiscard]] std::size_t maxConcurrentEvaluations() const override;
    /** @brief The relative cost of an evaluation in a meta-iteration: runs times budget */
    [[nodiscard]] double iterationCost(std::uint32_t meta_iteration) const override;

    /** @brief The knobs and their values (GMetaOptimizationMonitor) */
    [[nodiscard]] std::vector<std::pair<std::string, double>> knobs() const override;
    /** @brief The factor of the runs in finalRating(): final_rating_factor */
    [[nodiscard]] std::size_t finalRatingFactor() const override;
    /** @brief The mean best fitness of final_rating_factor times n_runs_per_candidate runs */
    [[nodiscard]] std::vector<double> finalRating() const override;
    /** @brief The time a run in the meta-iteration may take, from its budget (0: no limit) */
    [[nodiscard]] std::chrono::seconds subRunTimeLimit(std::uint32_t meta_iteration) const;
    /** @brief The configuration files of a run in the meta-iteration: path in the run directory, content */
    [[nodiscard]] std::vector<std::pair<std::filesystem::path, std::string>>
    configFiles(std::uint32_t meta_iteration) const;
    /** @brief The knobs and their values, one "FILE:KEY = VALUE" per line */
    [[nodiscard]] std::string print() const;

protected:
    /** @brief The mean best fitness of the runs */
    [[nodiscard]] std::vector<double> evaluate() const override;

private:
    /** @brief The mean best fitness of so many runs */
    [[nodiscard]] std::vector<double> meanOfRuns_(std::size_t n_runs) const;

    std::string tuning_;                   ///< The tuning description, as JSON text
    std::size_t n_runs_per_candidate_ = 1; ///< The runs whose mean is the fitness
    /// The factor of the runs in the rating after the search (0: no such rating)
    std::size_t final_rating_factor_ = 3;
    std::size_t max_concurrent_runs_ = 1; ///< The evaluations that may run at once
    double sub_run_startup_allowance_ =
        0.; ///< The seconds a run may take beyond its budget's share
    double sub_run_time_per_iteration_ =
        0.; ///< The seconds per iteration of the budget (0: no limit)
    std::filesystem::path run_directory_ = "./meta-runs"; ///< Where the run directories are made
};

/** @brief The factory of GMetaOptimizerProgramIndividual, read from its configuration file */
using GMetaOptimizerProgramIndividualFactory =
    Genome::GIndividualFactoryT<GMetaOptimizerProgramIndividual>;

/******************************************************************************/

} /* namespace Gem::Geneva::Individuals */
