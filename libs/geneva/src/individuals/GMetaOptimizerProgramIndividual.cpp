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

#include "geneva/individuals/GMetaOptimizerProgramIndividual.hpp"

// Standard header files go here
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Boost header files go here
#include <boost/json.hpp>

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GFileExchangeRun.hpp"
#include "common/GJsonIO.hpp"
#include "common/GStopRequest.hpp"
#include "common/record/GCsvSink.hpp"
#include "geneva/GOptimizationDescription.hpp" // RUN_BEST_FITNESS_STREAM
#include "geneva/individuals/GMetaKnobs.hpp"

namespace Gem::Geneva::Individuals {

/******************************************************************************/
namespace {

namespace Json = boost::json;
using Gem::Common::checkThat;

/** @brief The parts of a tuning description; the first four are required */
constexpr std::array<std::string_view, 7> TUNING_PARTS{
    "program",
    "base_config_directory",
    "knobs",
    "budget",
    "arguments",
    "template_directory",
    "fixed"
};

/** @brief The tuning description, an object with known parts @param text Its JSON text */
Json::object tuningOf(std::string const &text) {
    Json::value v = Gem::Common::parseJsonString(text, "the tuning description");
    checkThat(v.is_object(), "The tuning description must be a JSON object");
    Json::object const &t = v.as_object();
    for(auto const &[name, value] : t) {
        checkThat(
            std::ranges::find(TUNING_PARTS, std::string_view(name)) != TUNING_PARTS.end(),
            "The tuning description has the unknown part \"",
            std::string(name),
            "\""
        );
    }
    for(auto const name : std::span(TUNING_PARTS).first(4)) {
        checkThat(t.contains(name), "The tuning description has no \"", std::string(name), "\"");
    }
    return t;
}

/** @brief The budget of the tuning description, checked @param t The tuning description */
OA::GMetaBudget budgetOf(Json::object const &t) {
    Json::object const &b = t.at("budget").as_object();
    double const cap = tuningNumberOf(b, "cap");
    checkThat(
        cap <= std::numeric_limits<std::uint32_t>::max(),
        "The budget needs cap <= ",
        std::numeric_limits<std::uint32_t>::max()
    );
    OA::GMetaBudget const budget{
        .start = tuningNumberOf(b, "start"),
        .factor = tuningNumberOf(b, "factor"),
        .cap = static_cast<std::uint32_t>(std::max(cap, 0.)) // a cap below 1 is refused below
    };
    checkThat(
        budget.start >= 1. and budget.factor >= 1. and budget.cap >= 1,
        "The budget needs start >= 1, factor >= 1 and cap >= 1"
    );
    return budget;
}

/** @brief The file a run records its best fitness in, relative to its directory @return Its path */
std::filesystem::path recordedFitness() {
    return std::filesystem::path("records") / (std::string(RUN_BEST_FITNESS_STREAM) + ".csv");
}

/**
 * @brief The best fitness in the file recordedFitness(): the last row of rank 0, column global_best
 * @param csv The file's content @param dir The run directory, for messages
 */
double bestFitnessOf(std::string const &csv, std::filesystem::path const &dir) {
    std::string const file = (dir / recordedFitness()).string();
    std::istringstream in(csv);
    auto const header = Gem::Common::Record::readCsvRow(in).value_or(std::vector<std::string>{});
    auto const rank = std::ranges::find(header, "rank") - header.begin();
    auto const best = std::ranges::find(header, "global_best") - header.begin();
    checkThat(
        rank < std::ssize(header) and best < std::ssize(header),
        file,
        " has no columns rank and global_best"
    );
    std::optional<double> found;
    while(auto const fields = Gem::Common::Record::readCsvRow(in)) {
        if(fields->size() == header.size() and (*fields)[rank] == "0") {
            found = Gem::Common::parseWhole<double>((*fields)[best]);
            checkThat(
                found.has_value(),
                file,
                " has a global_best that is no number: \"",
                (*fields)[best],
                "\""
            );
        }
    }
    checkThat(found.has_value(), file, " holds no row of rank 0");
    return found.value(); // checked above
}

} // namespace

/******************************************************************************/
/**
 * Builds the genome from the knobs of the tuning description: one labelled group per knob, an int32
 * group for "int", a double group for "double", in the order of the knobs. A knob of the scale "log"
 * is held as log10 of its value, so that the adaption searches each decade of its range alike.
 *
 * @param c The configuration, which names the tuning description
 * @return The genome
 * @throws GException if the tuning description is incomplete or wrong
 */
Genome::GGenomeData GMetaOptimizerProgramIndividual::buildGenome(const Config &c) {
    Json::object const t = tuningOf(Gem::Common::loadTextDataFromFile(c.tuning_file));
    static_cast<void>(budgetOf(t));
    return metaKnobGenome(metaKnobsOf(t));
}

/******************************************************************************/
/**
 * Takes over the tuning description (its text: a resumed run keeps the one its checkpoint holds) and
 * the settings of the configuration file.
 *
 * @param ind The individual the factory produced
 * @param c The configuration
 */
void GMetaOptimizerProgramIndividual::applyConfig(
    GMetaOptimizerProgramIndividual &ind,
    const Config &c
) {
    checkThat(c.n_runs_per_candidate > 0, "n_runs_per_candidate must be at least 1");
    checkThat(c.max_concurrent_runs > 0, "max_concurrent_runs must be at least 1");
    ind.tuning_ = Gem::Common::loadTextDataFromFile(c.tuning_file);
    ind.n_runs_per_candidate_ = c.n_runs_per_candidate;
    ind.final_rating_factor_ = c.final_rating_factor;
    ind.max_concurrent_runs_ = c.max_concurrent_runs;
    checkThat(
        c.sub_run_startup_allowance >= 0. and c.sub_run_time_per_iteration >= 0.,
        "sub_run_startup_allowance and sub_run_time_per_iteration must not be negative"
    );
    ind.sub_run_startup_allowance_ = c.sub_run_startup_allowance;
    ind.sub_run_time_per_iteration_ = c.sub_run_time_per_iteration;
    ind.run_directory_ = c.run_directory;
}

/******************************************************************************/
/**
 * The evaluations that GMetaEvolutionaryAlgorithm runs at once.
 *
 * @return max_concurrent_runs
 */
std::size_t GMetaOptimizerProgramIndividual::maxConcurrentEvaluations() const {
    return max_concurrent_runs_;
}

/******************************************************************************/
/**
 * The relative cost of an evaluation in a meta-iteration, for the look-ahead of the meta-EA.
 *
 * @param meta_iteration The meta-iteration
 * @return The runs times the budget of the meta-iteration
 */
double GMetaOptimizerProgramIndividual::iterationCost(std::uint32_t meta_iteration) const {
    return static_cast<double>(n_runs_per_candidate_) *
           budgetOf(tuningOf(tuning_)).iterations(meta_iteration);
}

/******************************************************************************/
/**
 * The time a run in the meta-iteration may take: sub_run_startup_allowance plus
 * sub_run_time_per_iteration times the budget of the meta-iteration, rounded up to whole seconds.
 *
 * @param meta_iteration The meta-iteration
 * @return The time limit; 0 (none) when sub_run_time_per_iteration is 0
 */
std::chrono::seconds
GMetaOptimizerProgramIndividual::subRunTimeLimit(std::uint32_t meta_iteration) const {
    if(sub_run_time_per_iteration_ <= 0.) {
        return std::chrono::seconds(0);
    }
    double const budget = budgetOf(tuningOf(tuning_)).iterations(meta_iteration);
    return std::chrono::seconds(
        static_cast<std::int64_t>(
            std::ceil(sub_run_startup_allowance_ + (sub_run_time_per_iteration_ * budget))
        )
    );
}

/******************************************************************************/
/**
 * The knobs and their values, for GMetaOptimizationMonitor.
 *
 * @return "FILE:KEY" and the value of each knob, in the order of the tuning description
 */
std::vector<std::pair<std::string, double>> GMetaOptimizerProgramIndividual::knobs() const {
    auto const all = metaKnobsOf(tuningOf(tuning_));
    auto const values = metaKnobValues(*this, all);
    std::vector<std::pair<std::string, double>> result;
    result.reserve(all.size());
    for(std::size_t k = 0; k < all.size(); ++k) {
        result.emplace_back(all[k].label(), values[k]);
    }
    return result;
}

/******************************************************************************/
/**
 * The configuration files of a run: every *.json of base_config_directory with the overrides of
 * "fixed", the values of the knobs, the budget of the meta-iteration and record_best_fitness in
 * GOptimizer.json, applied with Gem::Common::applyConfigOverrides().
 *
 * @param meta_iteration The meta-iteration, for the budget
 * @return Path in the run directory (config/FILE) and content of each file
 * @throws GException if an override names a key the file does not hold, or a file the base
 *         directory does not hold
 */
std::vector<std::pair<std::filesystem::path, std::string>>
GMetaOptimizerProgramIndividual::configFiles(std::uint32_t meta_iteration) const {
    Json::object const t = tuningOf(tuning_);
    std::map<std::string, Json::object> overrides;
    if(auto const *fixed = t.if_contains("fixed")) {
        checkThat(
            fixed->is_object(),
            "The part \"fixed\" of the tuning description must be an object"
        );
        for(auto const &[file, doc] : fixed->as_object()) {
            checkThat(
                doc.is_object(),
                "The override of ",
                std::string(file),
                " in the tuning description must be a JSON object"
            );
            overrides[std::string(file)] = doc.as_object();
        }
    }

    auto const knobs = metaKnobsOf(t);
    auto const values = metaKnobValues(*this, knobs);
    for(std::size_t k = 0; k < knobs.size(); ++k) {
        setJsonAt(
            overrides[knobs[k].file],
            knobs[k].key,
            knobs[k].is_integer ? Json::value(static_cast<std::int64_t>(values[k]))
                                : Json::value(values[k])
        );
    }
    Json::object const &b = t.at("budget").as_object();
    setJsonAt(
        overrides[tuningStringOf(b, "file")],
        tuningStringOf(b, "key"),
        Json::value(static_cast<std::int64_t>(budgetOf(t).iterations(meta_iteration)))
    );
    setJsonAt(overrides["GOptimizer.json"], "record_best_fitness", Json::value(true));

    Json::object overrides_by_file;
    for(auto &[name, doc] : overrides) {
        overrides_by_file[name] = std::move(doc);
    }
    std::vector<std::pair<std::filesystem::path, std::string>> files;
    for(auto &[name, text] : Gem::Common::configFilesWithOverrides(
            tuningStringOf(t, "base_config_directory"),
            overrides_by_file
        )) {
        files.emplace_back(std::filesystem::path("config") / name, std::move(text));
    }
    return files;
}

/******************************************************************************/
/**
 * The knobs and their values.
 *
 * @return One "FILE:KEY = VALUE" per line
 */
std::string GMetaOptimizerProgramIndividual::print() const {
    auto const knobs = metaKnobsOf(tuningOf(tuning_));
    auto const values = metaKnobValues(*this, knobs);
    std::ostringstream out;
    for(std::size_t k = 0; k < knobs.size(); ++k) {
        out << knobs[k].label() << " = " << values[k] << '\n';
    }
    return out.str();
}

/******************************************************************************/
/**
 * The factor of the runs in the rating after the search.
 *
 * @return final_rating_factor
 */
std::size_t GMetaOptimizerProgramIndividual::finalRatingFactor() const {
    return final_rating_factor_;
}

/******************************************************************************/
/**
 * The rating after the search: as evaluate(), with final_rating_factor times the runs.
 *
 * @return The mean best fitness
 */
std::vector<double> GMetaOptimizerProgramIndividual::finalRating() const {
    return this->meanOfRuns_(n_runs_per_candidate_ * final_rating_factor_);
}

/******************************************************************************/
/**
 * The evaluation of a candidate in the search.
 *
 * @return The mean best fitness of n_runs_per_candidate runs
 */
std::vector<double> GMetaOptimizerProgramIndividual::evaluate() const {
    return this->meanOfRuns_(n_runs_per_candidate_);
}

/******************************************************************************/
/**
 * The mean best fitness of runs of the program, one after the other, each with the configuration
 * files of this candidate and the budget of its meta-iteration (assignedIteration()).
 *
 * @param n_runs Their number
 * @return The mean best fitness
 * @throws GException if a run fails, or (throwSubRunInterrupted()) if a stop request ends one
 */
std::vector<double> GMetaOptimizerProgramIndividual::meanOfRuns_(std::size_t n_runs) const {
    Json::object const t = tuningOf(tuning_);
    Gem::Common::GFileExchangeSpec spec;
    spec.program = tuningStringOf(t, "program");
    if(auto const *arguments = t.if_contains("arguments")) {
        for(auto const &argument : arguments->as_array()) {
            spec.arguments.emplace_back(argument.as_string());
        }
    }
    if(auto const *dir = t.if_contains("template_directory")) {
        spec.link_from = std::string(dir->as_string());
    }
    spec.inputs = this->configFiles(this->assignedIteration());
    spec.result = recordedFitness();
    spec.run_inside = true;
    spec.limits.end_on_stop_request = true;
    spec.limits.time_limit = this->subRunTimeLimit(this->assignedIteration());

    std::vector<double> bests;
    for(std::size_t run = 0; run < n_runs; ++run) {
        if(Gem::Common::stopRequested()) {
            OA::throwSubRunInterrupted(class_name);
        }
        auto const result = Gem::Common::runWithFileExchange(spec, run_directory_);
        if(result.program.end == Gem::Common::ProgramEnd::STOP_REQUEST) {
            OA::throwSubRunInterrupted(class_name);
        }
        checkThat(
            result.result.has_value(),
            "The run ",
            result.program.command,
            " ",
            Gem::Common::howItEnded(result.program, spec.limits.time_limit),
            " without a best fitness; its last output:\n",
            result.output_tail
        );
        bests.push_back(bestFitnessOf(result.result.value(), result.directory)); // checked above
    }
    return {std::get<0>(Gem::Common::standardDeviation(bests))};
}

/******************************************************************************/

} /* namespace Gem::Geneva::Individuals */
