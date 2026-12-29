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

#include "geneva/oa/GExternalPostOptimizer.hpp"

// Standard headers go here
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Geneva headers go here
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GFileExchangeRun.hpp"
#include "common/GJsonIO.hpp"
#include "common/GLogger.hpp"
#include "geneva/GenevaHelperFunctions.hpp" // isStrictlyWorse()
#include "geneva/genome/GIndividualFile.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

// Registration of GExternalPostOptimizer for the GArchive codecs: it travels with its individual
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GExternalPostOptimizer) // NOLINT

namespace Gem::Geneva {

namespace {
/** @brief The file in the run directory the program starts from */
constexpr std::string_view START_FILE = "start-individual.json";
/** @brief The file in the run directory the program writes its best individual to */
constexpr std::string_view BEST_FILE = "best-individual.json";
} // namespace

/******************************************************************************/
/**
 * Refuses settings that cannot work.
 *
 * @throws GException if no program is named
 */
void GExternalPostOptimizerSettings::check() const {
    Gem::Common::checkThat(
        not program.empty(),
        "GExternalPostOptimizer: no program is named (the setting program)"
    );
}

/******************************************************************************/
/**
 * Initialization with the settings.
 *
 * @param settings What runs and how
 * @throws GException if the settings cannot work (GExternalPostOptimizerSettings::check())
 */
GExternalPostOptimizer::GExternalPostOptimizer(GExternalPostOptimizerSettings settings)
  : settings_(std::move(settings)) {
    settings_.check();
}

/******************************************************************************/
/**
 * The default constructor, for de-serialization only.
 */
GExternalPostOptimizer::GExternalPostOptimizer() = default;

/******************************************************************************/
/**
 * The settings.
 *
 * @return What runs and how
 */
GExternalPostOptimizerSettings GExternalPostOptimizer::settings() const {
    return settings_;
}

/******************************************************************************/
/**
 * Replaces the settings.
 *
 * @param settings What runs and how
 * @throws GException if the settings cannot work; the old ones are then kept
 */
void GExternalPostOptimizer::setSettings(GExternalPostOptimizerSettings settings) {
    settings.check();
    settings_ = std::move(settings);
}

/******************************************************************************/
/**
 * Runs the program on a copy of the individual in a run directory of its own and gives the individual
 * the parameters and the fitness of the program's best, if that is not worse. The individual is changed
 * only once the best has been read and checked: a failed run leaves it as it was.
 *
 * @param p The evaluated individual; on return it carries the program's best, or is as it was if that
 *        is worse
 * @return true: the individual has been post-processed
 * @throws GProgramFailure if the program fails, is ended or writes no best individual;
 *         GException if the best cannot be read or does not fit the individual
 */
bool GExternalPostOptimizer::raw_processing_(Genome::GGenome &p) {
    Gem::Common::checkThat(
        p.is_processed(),
        "GExternalPostOptimizer: the individual is not evaluated"
    );

    // The program starts from a copy without this post-processor (it would run the program again
    // on every individual it evaluates) and without the scratch of the algorithm that evaluated p.
    // The copy is due: the program evaluates it itself, so that every fitness it compares comes
    // from its own evaluation (on its own consumer, e.g. a GPU).
    auto const start = p.clone<Genome::GGenome>();
    prepareForHandOver(*start);
    start->clearPostProcessor();
    start->set_processing_status(Gem::Courtier::ProcessingStatus::DO_PROCESS);

    Gem::Common::GFileExchangeSpec spec;
    spec.program = settings_.program;
    spec.arguments = Gem::Common::optionWords(settings_.options);
    spec.arguments.emplace_back("--start_individual");
    spec.arguments.push_back(Gem::Common::runFileArgument("", START_FILE));
    spec.arguments.emplace_back("--best_individual");
    spec.arguments.push_back(Gem::Common::runFileArgument("", BEST_FILE));
    spec.inputs.emplace_back(std::string(START_FILE), Genome::individualText(*start));
    for(auto &[name, text] : this->configFiles_()) {
        spec.inputs.emplace_back(std::filesystem::path("config") / name, std::move(text));
    }
    spec.link_from = settings_.template_directory;
    spec.result = std::string(BEST_FILE);
    spec.run_inside = true;
    spec.limits.time_limit = std::chrono::ceil<std::chrono::seconds>(settings_.time_limit.value);
    spec.limits.output_silence_limit =
        std::chrono::ceil<std::chrono::seconds>(settings_.output_silence_limit.value);
    spec.limits.end_on_stop_request = settings_.end_on_stop_request;

    auto const run = Gem::Common::runWithFileExchange(spec, settings_.run_directory);
    if(not run.result) {
        throw Gem::Common::GProgramFailure(
            Gem::Common::fileExchangeFailure(
                "GExternalPostOptimizer: the program " +
                    Gem::Common::howItEnded(run.program, spec.limits.time_limit) +
                    " without a best individual",
                run
            ),
            run.program,
            run.output_tail
        );
    }

    // Read and check the best before p is touched
    auto const best_ptr = Genome::individualFromText(
        run.result.value(), // checked above
        "the best individual of the program " + run.program.command
    );
    Genome::GGenome &best = *best_ptr;
    Genome::checkIndividualFits(
        best,
        p,
        "GExternalPostOptimizer: the best individual of the program " + run.program.command
    );
    Gem::Common::checkThat(
        best.is_processed() and best.numberOfResults() == p.numberOfResults(),
        "GExternalPostOptimizer: the best individual of the program is not evaluated, or has ",
        best.numberOfResults(),
        " results instead of ",
        p.numberOfResults()
    );

    // A program need not evaluate its start (a parameter scan does not), or not get there in its time.
    // Compared as the algorithms compare, by the fitness of the first criterion under the individual's own
    // direction; a best without a value is worse than every individual that has one
    double const before = p.rawFitness(0);
    if(isStrictlyWorse(
           best.transformedFitness(0),
           p.transformedFitness(0),
           p.settings().max_mode
       )) {
        GEM_LOGGER << "GExternalPostOptimizer: the individual stays as it is, raw fitness "
                   << before << "; the program's best is worse, " << best.rawFitness(0) << '\n'
                   << GEM_LOGGING;
        return true;
    }

    // A changed individual is logged: the client's log shows that the program's best was taken
    auto const same = [&best, &p]<typename T> {
        auto const n = p.countParameters<T>(ActivityMode::ALL);
        return best.countParameters<T>(ActivityMode::ALL) == n and
               (n == 0 or best.parameterValues<T>() == p.parameterValues<T>());
    };
    bool const changed =
        not(same.template operator()<double>() and same.template operator()<float>() and
            same.template operator()<std::int32_t>() and same.template operator()<bool>());
    p.cannibalize(best);
    if(changed) {
        GEM_LOGGER
            << "GExternalPostOptimizer: the individual takes the program's best, raw fitness "
            << before << " -> " << p.rawFitness(0) << '\n'
            << GEM_LOGGING;
    }
    return true;
}

/******************************************************************************/
/**
 * The configuration of a run: the files of config_directory as they are now, with the overrides of
 * config_overrides applied.
 *
 * @return File name and text of each file; none without a config_directory
 * @throws GException if a file cannot be read or an override does not fit
 */
std::vector<std::pair<std::filesystem::path, std::string>>
GExternalPostOptimizer::configFiles_() const {
    if(settings_.config_directory.empty()) {
        return {};
    }
    Gem::Common::checkThat(
        std::filesystem::is_directory(settings_.config_directory),
        "GExternalPostOptimizer: the configuration directory ",
        settings_.config_directory.string(),
        " does not exist (the setting config_directory; empty: none)"
    );
    boost::json::object overrides;
    if(not settings_.config_overrides.empty()) {
        boost::json::value const doc = Gem::Common::parseJsonFile(settings_.config_overrides);
        Gem::Common::checkThat(
            doc.is_object(),
            "GExternalPostOptimizer: the overrides ",
            settings_.config_overrides.string(),
            " are not a JSON object of files"
        );
        overrides = doc.as_object();
    }
    return Gem::Common::configFilesWithOverrides(settings_.config_directory, overrides);
}

/******************************************************************************/

} /* namespace Gem::Geneva */
