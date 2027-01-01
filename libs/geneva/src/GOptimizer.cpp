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

#include "geneva/GOptimizer.hpp"
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GConfigEmission.hpp"
#include "common/GEnumerate.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GFactoryT.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GProviderT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GStopRequest.hpp"
#include "common/GTypeToStringT.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GIndividualFile.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GOAFactoryT.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GPluggableOptimizationMonitors.hpp"
#include "weft/GPolymorphicRegistryT.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <ostream>
#include <ranges>
#include <set>
#include <string>
#include <system_error>
#include <typeindex>
#include <typeinfo>
#include <utility>
#include <vector>

namespace Gem::Geneva {

/******************************************************************************/
/**
 * A driver that only chains algorithms.
 */
GOptimizer::GOptimizer() = default;

/******************************************************************************/
/**
 * The driver of a program on the launcher, built from Geneva's description after the parse.
 */
GOptimizer::GOptimizer(const GOptimizationDescription &description)
  : cp_file_(description.checkpointFile())
  , start_individual_file_(description.startIndividualFile())
  , best_individual_file_(description.bestIndividualFile())
  , max_run_evaluations_(description.maxRunEvaluations())
  , max_run_duration_(description.maxRunDuration())
  , cl_algorithms_(description.algorithms())
  , cl_algorithms_source_(description.algorithmsSource()) {
    if(const auto individual = description.loadedIndividual()) {
        this->claimContentCreator_(individual, IndividualSource::LOADED);
    }
    if(description.recordBestFitness()) {
        auto const monitor = std::make_shared<GFitnessMonitor>();
        monitor->setStreamName(std::string(RUN_BEST_FITNESS_STREAM));
        this->registerMonitor(monitor);
    }
}

/******************************************************************************/
/**
 * Allows to register a default algorithm to be used when no other algorithms
 * have been specified. When others have been specified, this algorithm will
 * not be used. This function takes the algorithm from a
 * global algorithm factory store. The algorithm needs to be specified using a
 * small mnemonic, such as "ea" for "Evolutionary Algorithms". See the available
 * algorithms in the Geneva distribution for further information.
 *
 * @param mn A small mnemonic for the optimization algorithm
 */
void GOptimizer::registerDefaultAlgorithm(std::string const &mn) {
    this->registerDefaultAlgorithm(provider_(mn)->provide());
}

/******************************************************************************/
/**
 * @brief Allows to register a default algorithm to be used when no other algorithms have been specified.
 *
 * When others have been specified, this algorithm will not be used. The object itself runs, as with
 * addAlgorithm(). An algorithm object that carries individuals is refused (refuseIndividualsIn_()).
 *
 * @param default_algorithm A smart pointer to the optimization algorithm to use as the default
 */
void GOptimizer::registerDefaultAlgorithm(
    const std::shared_ptr<OA::GOptimizationAlgorithmBase> &default_algorithm
) {
    Gem::Common::checkThat(default_algorithm != nullptr, "Got empty algorithm.");
    refuseIndividualsIn_(*default_algorithm);

    // Register the algorithm
    default_algorithm_ = default_algorithm;
}

/******************************************************************************/
/**
 * @brief Refuses an algorithm object that carries individuals: the problem is given to GOptimizer
 * (push_back() for seeds, a content creator for the rest), never to an algorithm of its chain.
 *
 * @param alg The algorithm object a program hands to GOptimizer
 */
void GOptimizer::refuseIndividualsIn_(OA::GOptimizationAlgorithmBase const &alg) {
    Gem::Common::checkThat(
        alg.empty(),
        "The algorithm object \"",
        alg.algorithmMnemonic(),
        "\" given to GOptimizer carries ",
        alg.size(),
        " individual(s). The problem is given to GOptimizer, not to an algorithm: add start "
        "individuals (seeds) with go.push_back(...) and register a content creator for the rest."
    );
}

/******************************************************************************/
/**
 * @brief Allows to register a pluggable optimization monitor.
 *
 * @param pluggable_om A smart pointer to the pluggable optimization monitor to register (must not be empty)
 */
void GOptimizer::registerMonitor(const std::shared_ptr<OA::GMonitorBase> &pluggable_om) {
    if(pluggable_om) {
        pluggable_monitors_cnt_.push_back(pluggable_om);
    }
    else {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "Tried to register empty pluggable optimization monitor\n"
        );
    }
}

/******************************************************************************/
/**
 * @brief Allows resetting the local pluggable optimization monitors.
 */
void GOptimizer::resetMonitors() {
    pluggable_monitors_cnt_.clear();
}

/******************************************************************************/
/**
 * @brief Allows to check whether pluggable optimization monitors were registered.
 *
 * @return true if at least one pluggable optimization monitor has been registered, false otherwise
 */
bool GOptimizer::hasMonitors() const {
    return not pluggable_monitors_cnt_.empty();
}

/******************************************************************************/
/**
 * @brief Registers a halt criterion for the whole run (see the header).
 */
void GOptimizer::registerHaltCriterion(const std::shared_ptr<OA::GHaltCriterion> &criterion) {
    Gem::Common::checkThat(criterion != nullptr, "Tried to register an empty halt criterion");
    halt_criteria_.push_back(criterion);
}

/******************************************************************************/
/** @brief Removes the halt criteria registered with this object. */
void GOptimizer::resetHaltCriteria() {
    halt_criteria_.clear();
}

/******************************************************************************/
/**
 * @brief Whether halt criteria were registered with this object.
 * @return true if there is at least one
 */
bool GOptimizer::hasHaltCriteria() const {
    return not halt_criteria_.empty();
}

/******************************************************************************/
/** @brief Sets the most evaluations of the whole run (see the header) */
void GOptimizer::setMaxRunEvaluations(std::uint64_t max_run_evaluations) {
    max_run_evaluations_ = max_run_evaluations;
}

/** @brief The most evaluations of the whole run @return Their number; 0: no limit */
std::uint64_t GOptimizer::maxRunEvaluations() const noexcept {
    return max_run_evaluations_;
}

/** @brief Sets the time limit of the whole run (see the header) */
void GOptimizer::setMaxRunDuration(Gem::Common::GHmsDuration max_run_duration) {
    Gem::Common::checkThat(
        max_run_duration.value.count() >= 0,
        "The time limit of the whole run is ",
        max_run_duration,
        "; it must not be negative (0: no limit)"
    );
    max_run_duration_ = max_run_duration;
}

/** @brief The time limit of the whole run @return It; 0: no limit */
Gem::Common::GHmsDuration GOptimizer::maxRunDuration() const noexcept {
    return max_run_duration_;
}

/******************************************************************************/
/**
 * @brief Refuses a halt criterion that has two places in the chain, before its first algorithm
 * begins (an algorithm object that stands in the chain twice has its criteria once), warns of one
 * that is never asked, and tells those of the whole run that it starts.
 */
void GOptimizer::startHaltCriteria_() const {
    auto criteria = halt_criteria_;
    std::set<OA::GOptimizationAlgorithmBase const *> seen;
    for(auto const &alg : algorithms_cnt_) {
        if(seen.insert(alg.get()).second) {
            auto const &own = alg->halt_criteria_;
            criteria.insert(criteria.end(), own.begin(), own.end());
        }
    }
    OA::GHaltCriterion::refuseRepeated(criteria);
    for(auto const &criterion : halt_criteria_) {
        this->warnIfNeverAsked_(*criterion);
        criterion->startRun();
    }
}

/******************************************************************************/
/**
 * @brief Adds a seed of the run; a null pointer is refused (see the declaration).
 */
void GOptimizer::push_back(std::unique_ptr<Genome::GGenome> seed) {
    Gem::Common::checkThat(
        seed != nullptr,
        "GOptimizer::push_back() was given an empty pointer instead of an individual"
    );
    seeds_.push_back(std::move(seed));
}

/******************************************************************************/
/**
 * @brief The number of individuals GOptimizer holds (see the declaration).
 *
 * @return The number of individuals
 */
std::size_t GOptimizer::size() const noexcept {
    return seeds_.size();
}

/******************************************************************************/
/**
 * @brief Whether GOptimizer holds no individual.
 *
 * @return true if it holds none
 */
bool GOptimizer::empty() const noexcept {
    return seeds_.empty();
}

/******************************************************************************/
/**
 * @brief Drops the individuals GOptimizer holds.
 */
void GOptimizer::clear() noexcept {
    seeds_.clear();
    n_left_by_run_ = 0;
}

/******************************************************************************/
/**
 * @brief Retrieves the currently registered number of algorithms.
 *
 * @return The number of optimization algorithms currently registered with this object
 */
std::size_t GOptimizer::nAlgorithms() const {
    return algorithms_cnt_.size();
}

/******************************************************************************/
/**
 * Allows to add an optimization algorithm to the chain. An algorithm object that carries
 * individuals is refused (refuseIndividualsIn_()).
 *
 * @param alg A base pointer to another optimization algorithm
 */
void GOptimizer::addAlgorithm(const std::shared_ptr<OA::GOptimizationAlgorithmBase> &alg) {
    Gem::Common::checkThat(alg != nullptr, "Tried to register an empty pointer");

    refuseIndividualsIn_(*alg);
    algorithms_cnt_.push_back(alg);
}

/******************************************************************************/
/**
 * Retrieves the algorithms that were registered with this class. Note that
 * this function gives you access to the actual objects used for the
 * optimization, so altering their configuration will alter the course of the
 * optimization.
 *
 * @return The algorithms that were registered with this class
 */
std::vector<std::shared_ptr<OA::GOptimizationAlgorithmBase>> GOptimizer::getRegisteredAlgorithms() {
    return algorithms_cnt_;
}

/***************************************************************************/
/**
 * @brief Allows to add an optimization algorithm through its mnemonic.
 *
 * @param mn A small mnemonic identifying the optimization algorithm in the global factory store (e.g. "ea")
 */
void GOptimizer::addAlgorithm(std::string const &mn) {
    this->addAlgorithm(provider_(mn)->provide()); // The provider's factory might add a monitor
}

/***************************************************************************/
/**
 * @brief Adds an algorithm through its mnemonic, with files given by name; its factory takes them
 * (GOAFactoryT::provideWith()) and refuses a name it does not know.
 *
 * @param mnemonic The mnemonic of the algorithm in the global factory store (e.g. "ea")
 * @param files The files, by name, e.g. {{"adaption", "./mut.json"}}
 */
void GOptimizer::addAlgorithm(std::string const &mnemonic, OA::GAlgorithmFiles const &files) {
    auto const provider = provider_(mnemonic);
    auto const factory =
        std::dynamic_pointer_cast<OA::GOAFactoryT<OA::GOptimizationAlgorithmBase>>(provider);
    Gem::Common::checkThat(
        factory != nullptr or files.empty(),
        "the provider of algorithm \"",
        mnemonic,
        "\" takes no files"
    );
    this->addAlgorithm(factory ? factory->provideWith(files) : provider->provide());
}

/***************************************************************************/
/**
 * @brief Allows to register a content creator.
 *
 * A content creator creates individuals to be added to the population.
 *
 * @param cc_ptr A smart pointer to a factory that produces optimizable entities (must not be empty)
 */
void GOptimizer::registerContentCreator(
    const std::shared_ptr<Gem::Common::GFactoryT<Genome::GGenome>> &cc_ptr
) {
    // A user-compiled-in individual: claim the single slot, so a later module load (or a second
    // registration) is refused by the one-individual-per-process guard.
    this->claimContentCreator_(cc_ptr, IndividualSource::COMPILED_IN);
}

/******************************************************************************/
/**
 * Claims the single content-creator slot, enforcing that exactly one optimization problem (individual)
 * exists per process: whichever source registers first wins, and any second claim -- a compiled-in
 * registration when a module was already loaded, or a second module -- throws, naming both sources.
 *
 * @param cc_ptr The content-creator factory to install (must not be empty)
 * @param source Where this content creator came from (for the diagnostic on a double claim)
 */
void GOptimizer::claimContentCreator_(
    const std::shared_ptr<Gem::Common::GFactoryT<Genome::GGenome>> &cc_ptr,
    IndividualSource source
) {
    const auto source_str = [](IndividualSource s) -> const char * {
        switch(s) {
        case IndividualSource::COMPILED_IN:
            return "compiled in (registerContentCreator)";
        case IndividualSource::LOADED:
            return "loaded from a module (--individual)";
        default:
            return "none";
        }
    };

    Gem::Common::checkThat(
        cc_ptr != nullptr,
        "Tried to register an empty content creator (source: ",
        source_str(source),
        ")"
    );

    if(content_creator_source_ != IndividualSource::NONE) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "An optimization problem (individual) is already provided ("
            << source_str(content_creator_source_) << ");" << '\n'
            << "refusing to add another (" << source_str(source) << ")." << '\n'
            << "Exactly one individual may exist per process -- compile one in OR load one, not "
               "both, and"
            << '\n'
            << "never two. (If you compiled an individual in, do not also pass --individual.)"
            << '\n'
        );
    }

    content_creator_ptr_ = cc_ptr;
    content_creator_source_ = source;
}

/******************************************************************************/
/**
 * Perform the actual optimization cycle. Note that we assume that individuals
 * have either been registered with the GOptimizer object or with the first algorithm
 * which has been added to the object. When no algorithm was added to the GOptimizer
 * object (either on the command line or by passing a mnemonic or smart pointer),
 * a default algorithm will be used: the evolutionary algorithm ("ea"). The default
 * algorithm may also be altered by the user. A chain given with -a or the key optimization_algorithms replaces every algorithm set
 * in code, the default algorithm included (takeCommandLineChain_()).
 *
 * The first algorithm starts at iteration 0, or, when it resumes from a checkpoint, right after
 * the checkpoint's iteration; the later algorithms of the chain start at 0.
 *
 * @return This object (after the optimization has run), as GOptimizerIT requires
 */
GOptimizer &GOptimizer::optimize_() {
    // The chain of -a (else of the key optimization_algorithms) replaces the one set in code, once
    if(not chain_resolved_) {
        chain_resolved_ = true;
        if(not cl_algorithms_.empty()) {
            this->takeCommandLineChain_();
        }
    }

    // --update_configs: refresh every config this binary owns and end the process without optimizing.
    // GOptimizer is the one place that ends the process on --update_configs: no population exists
    // afterwards, so the caller's code after optimize() (getBestGlobalIndividual() and its use)
    // could not work, and a GOptimizer program needs no special case for this mode. std::exit runs
    // the registered atexit / static teardown (flushing stdio and the logger, releasing the
    // library's RNG factory guard); nothing produced by this pass needs a GOptimizer destructor.
    if(Gem::Common::GParserBuilder::updateInPlace()) {
        this->refreshAllConfigs_();
        Gem::Common::finishConfigEmission();
        // NOLINTNEXTLINE(concurrency-mt-unsafe) -- deliberate: a GOptimizer run under --update_configs ends here
        std::exit(0);
    }
    this->ensureAlgorithmPresent();
    this->prepareBestIndividualFile_();
    std::uint32_t const first_algorithm_offset = this->prepareInitialPopulation();
    this->refuseNamedPostProcessors_();
    this->runAlgorithmChain(first_algorithm_offset);

    // The final report names every algorithm of the chain that ended early
    if(not early_ends_.empty()) {
        Gem::Common::GErrorStreamer report;
        report << "The run is complete, but " << early_ends_.size()
               << " algorithm(s) of its chain ended early or without a result:" << '\n';
        for(const auto &end : early_ends_) {
            report << "- " << end.algorithm << " (position " << end.position << " of the chain), "
                   << "in iteration " << end.iteration << ": " << end.reason << '\n';
        }
        GEM_LOGGER << std::string(report) << GEM_WARNING;
    }

    // --best_individual: the best of a run with a result, for the program that started this one.
    // After the report, which says why a run has none. Individuals held without a result do not
    // count: after a run that evaluated nothing they are those it was given
    bool has_best = false;
    this->lastAlgorithm_().visitBestGlobalIndividuals([&has_best](Genome::GGenome const &) {
        has_best = true;
        return false; // the best only
    });
    if(best_individual_file_ and has_best and not seeds_.empty()) {
        Genome::writeIndividualFile(*best_individual_file_, *this->getBestGlobalIndividual_());
    }
    return *this;
}

/******************************************************************************/
/**
 * @brief Prepares the file of --best_individual before the run: a place that cannot be written is
 * refused now, not after the run, and a file an earlier run left is removed, since it would pass for
 * the best of a run without one. A file that is the start individual as well stays, whatever the
 * spelling of its two names: it may be the only copy, and a run with a result replaces it as a whole.
 */
void GOptimizer::prepareBestIndividualFile_() const {
    if(not best_individual_file_) {
        return;
    }
    auto const &file = *best_individual_file_;
    // The trial has a name of its own beside the file, so that neither the file nor another is touched
    std::filesystem::path trial = file;
    trial += std::format(".{:016x}.trial", Gem::Common::randomBits64());
    Gem::Common::replaceFileAtomically(
        trial,
        [](std::ostream &) { /* an empty file */ },
        "--best_individual " + file.string()
    );
    std::filesystem::remove(trial);
    Gem::Common::checkThat(
        file.has_filename() and not std::filesystem::is_directory(file),
        "--best_individual ",
        file.string(),
        " names a directory, not a file"
    );
    std::error_code none; // one of the two does not exist: they are not the same file
    if(not start_individual_file_ or
       not std::filesystem::equivalent(file, *start_individual_file_, none)) {
        std::filesystem::remove(file);
    }
}

/******************************************************************************/
/**
 * @brief Refuses a post-processor that is allowed by name for an algorithm of the chain which cannot
 * work with changed individuals. Each algorithm refuses it itself when it starts; here the whole chain is
 * looked at before the first one runs. The individuals of the run are the seeds, or the population a
 * checkpoint gave the first algorithm.
 */
void GOptimizer::refuseNamedPostProcessors_() const {
    for(auto const &alg : algorithms_cnt_) {
        for(auto const &seed : seeds_) {
            alg->refuseNamedPostProcessor_(*seed);
        }
        for(auto const &ind : *algorithms_cnt_.front()) {
            alg->refuseNamedPostProcessor_(*ind);
        }
    }
}

/******************************************************************************/
/**
 * @brief --update_configs pass: refresh every configuration file this binary owns.
 *
 * With GParserBuilder in update-in-place mode (begun by the launcher), GOptimizer.json and the
 * consumers' files were already rewritten by the launcher. Here we additionally produce one object
 * from each registered algorithm factory -- which parses (and thus rewrites) that algorithm's
 * config file -- and one individual from the content creator, refreshing the individual's config.
 * No optimization is run. Per-config failures are warned about rather than aborting, so one
 * missing/odd config does not stop the rest from being refreshed.
 */
void GOptimizer::refreshAllConfigs_() {
    // Every registered optimization-algorithm factory: producing one algorithm parses its config file.
    for(auto const &provider : oaFactoryStore()->values()) {
        try {
            (void)provider->provide();
        }
        catch(std::exception const &e) {
            GEM_LOGGER << "could not refresh the \"" << provider->mnemonic()
                       << "\" algorithm config: " << e.what() << '\n'
                       << GEM_WARNING;
        }
    }

    // The individual (content-creator) config, if an individual is available.
    if(content_creator_ptr_) {
        try {
            (void)content_creator_ptr_->get();
        }
        catch(std::exception const &e) {
            GEM_LOGGER << "could not refresh the individual config: " << e.what() << '\n'
                       << GEM_WARNING;
        }
    }
}

/******************************************************************************/
/**
 * @brief Adds the Geneva default algorithm if the user has registered none.
 */
void GOptimizer::ensureAlgorithmPresent() {
    if(algorithms_cnt_.empty()) {
        if(not default_algorithm_) {
            // No algorithms given, no default algorithm specified by the user:
            // Simply add the Geneva-side default algorithm
            this->registerDefaultAlgorithm(std::string("ea"));

            GEM_LOGGER << "In GOptimizer::optimize(): INFORMATION:" << '\n'
                       << "No user-defined optimization algorithm available." << '\n'
                       << "Using default algorithm \"ea\" instead." << '\n'
                       << GEM_LOGGING;
        }

        algorithms_cnt_.push_back(default_algorithm_); // the object itself, as addAlgorithm() does
    }
}

/******************************************************************************/
/**
 * @brief Loads a checkpoint into the first algorithm, or the start individual, or fills the
 * population from the content creator.
 *
 * A checkpoint brings the whole population: the individuals registered with this object are then
 * dropped, as they belong to the start of a new run. They, or one individual of the content creator, say
 * which problem the program optimizes: a checkpoint of another one is refused
 * (refuseCheckpointOfAnotherProblem_()). The individual of --start_individual comes
 * first among the start individuals, and the first algorithm fills its population from them: a run
 * that starts from a given individual searches around it, so the content creator is not asked for
 * the population (it makes one individual, to check that the start individual is of its class and
 * layout, as the seeds given in code are, where there are some). The start individual is due: the
 * run evaluates it itself.
 *
 * Returns the iteration offset for the FIRST algorithm only (0, or the one a checkpoint resume
 * gives); every subsequent algorithm in the chain starts at iteration 0 so it gets its
 * full iteration budget -- otherwise a chained algorithm would inherit the previous one's end
 * iteration and, with an absolute max-iteration halt criterion, stop immediately.
 *
 * @return The iteration offset the first algorithm should start at (0, or one past the
 *         checkpoint's last iteration when resuming from a checkpoint)
 */
std::uint32_t GOptimizer::prepareInitialPopulation() {
    Gem::Common::checkThat(
        not(cp_file_ and start_individual_file_),
        "A run starts either from a checkpoint or from an individual (--start_individual), not "
        "from both"
    );
    this->validateCheckpointFitsFirstAlgorithm();

    // Load the checkpoint file or create individuals from the content creator
    if(cp_file_) {
        algorithms_cnt_[0]->loadCheckpoint(cp_file_.value());
        this->refuseCheckpointOfAnotherProblem_();
        // The checkpoint holds the whole population of the run: the individuals registered with this
        // object (push_back) start a new run only, as the content creator does. Kept, they would be
        // added to the restored population (runAlgorithmChain()), beyond its size.
        seeds_.clear();
        // The first algorithm starts right after the iteration where the checkpoint file ended
        return algorithms_cnt_[0]->iteration() + 1;
    }

    if(start_individual_file_) {
        auto start = Genome::readIndividualFile(*start_individual_file_);
        // It joins the seeds given in code, or the individuals the content creator makes
        if(auto const reference = this->referenceIndividual_()) {
            Genome::checkIndividualFits(
                *start,
                *reference,
                "The start individual of " + start_individual_file_->string()
            );
        }
        // Evaluated in this run, so that every fitness the run compares is its own
        start->mark_as_due_for_processing();
        seeds_.insert(seeds_.begin(), std::move(start));
    }
    this->warnOfUnusedSeeds_();
    if(not start_individual_file_) {
        this->fillPopulationFromContentCreator();
    }
    this->checkIndividualRegistered();
    this->checkIndividualHasParameters();
    return 0;
}

/******************************************************************************/
/**
 * @brief An individual of the problem this program optimizes: a copy of the first seed, or without one
 * an individual the content creator makes for it.
 *
 * @return The individual, empty if the program has neither
 */
std::unique_ptr<Genome::GGenome> GOptimizer::referenceIndividual_() const {
    if(not seeds_.empty()) {
        return seeds_.front()->clone();
    }
    return content_creator_ptr_ ? content_creator_ptr_->get() : nullptr;
}

/******************************************************************************/
/**
 * @brief Throws if the checkpoint the first algorithm has loaded holds individuals of another class or
 * layout than the program's own: the run would go on with the problem of the checkpoint, whatever the
 * program and its configuration say now. A program without individuals of its own has nothing to
 * compare with.
 */
void GOptimizer::refuseCheckpointOfAnotherProblem_() {
    auto const reference = this->referenceIndividual_();
    if(not reference) {
        return;
    }
    // A refused checkpoint leaves nothing of its run in the algorithm
    Gem::Common::GScopeExitT drop_run([this] { algorithms_cnt_[0]->resetToOptimizationStart(); });
    for(auto const &ind : *algorithms_cnt_[0]) {
        Genome::checkIndividualFits(
            *ind,
            *reference,
            "The checkpoint " + cp_file_.value().string() +
                " belongs to another problem than this program optimizes, so it cannot be resumed "
                "(a "
                "new run, e.g. with changed bounds, may start from an individual of the changed "
                "problem: --start_individual). An individual of the checkpoint"
        );
    }
    drop_run.release();
}

/******************************************************************************/
/**
 * @brief Throws if the first individual has no parameters: a run would evaluate the same genome
 * over and over (all individuals share the structure of the first).
 */
void GOptimizer::checkIndividualHasParameters() const {
    const Genome::GGenome &first = *seeds_.front();
    const auto all = ActivityMode::ALL;
    Gem::Common::checkThat(
        first.countParameters<double>(all) + first.countParameters<float>(all) +
                first.countParameters<std::int32_t>(all) + first.countParameters<bool>(all) >
            0,
        "The individual of class ",
        Gem::Common::typeName(typeid(first)),
        " has no parameters: there is nothing to optimize.",
        '\n',
        "Add its parameters with a Genome::GGenomeBuilder and install the result with "
        "setGenome() (or return it from the hook buildGenome())."
    );
}

/******************************************************************************/
/**
 * @brief Throws if the class of the first individual is not registered for checkpoints and the
 * network.
 *
 * Without the registration a run on threads works, and the first checkpoint or the first
 * individual sent to another process fails. The check makes that visible at the start of every
 * run, with the line that is missing.
 */
void GOptimizer::checkIndividualRegistered() const {
    std::type_index const type{typeid(*seeds_.front())};
    if(not Gem::Weft::GPolymorphicRegistryT<Genome::GGenome>::registered(type)) {
        std::string const name = Gem::Common::typeName(typeid(*seeds_.front()));
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The individual's class " << name
            << " is not registered for checkpoints and the network." << '\n'
            << "Derive it from Genome::GGenomeT<" << name << "> with a class_name of its own,"
            << '\n'
            << "or write GEM_REGISTER_ARCHIVABLE(" << name
            << ") at namespace scope in one of its source files." << '\n'
        );
    }
}

/******************************************************************************/
/**
 * @brief Throws if a configured checkpoint file does not fit the first algorithm in the chain.
 */
void GOptimizer::validateCheckpointFitsFirstAlgorithm() const {
    if(cp_file_ && not algorithms_cnt_[0]->checkpointFits(*cp_file_)) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The checkpoint file " << cp_file_->string()
            << " was not written by the first algorithm of the chain ("
            << algorithms_cnt_[0]->algorithmMnemonic()
            << "); resume it with the algorithm that wrote it." << '\n'
        );
    }
}

/******************************************************************************/
/**
 * @brief Warns if individuals were given for this run, with push_back() or --start_individual, and the first
 * algorithm uses fewer than there are. That some are left out is normal for those of a content creator,
 * which come later, for those an algorithm of a chain hands on, and for the bests of the run before.
 */
void GOptimizer::warnOfUnusedSeeds_() const {
    auto const used = algorithms_cnt_.at(0)->startIndividualsUsed();
    if(seeds_.size() <= used.n or seeds_.size() <= n_left_by_run_) {
        return;
    }
    GEM_LOGGER
        << "The run has " << seeds_.size() << " start individuals, but the algorithm "
        << algorithms_cnt_.at(0)->algorithmMnemonic() << " uses " << used.n << " of them"
        << (used.setting.empty() ? "" : " (setting " + used.setting + ")")
        << ". It takes the best of those that are evaluated already first, then the others in "
           "their order."
        << '\n'
        << GEM_WARNING;
}

/******************************************************************************/
/**
 * @brief Completes the start population: the individuals given with push_back() are seeds and
 * stay first and unchanged; a content creator fills the rest up to the first algorithm's
 * population size. Without a content creator the algorithm fills up from the seeds; without
 * either there is no problem, which throws.
 */
void GOptimizer::fillPopulationFromContentCreator() {
    if(not content_creator_ptr_) {
        if(not seeds_.empty()) {
            return; // seeds only: the algorithm fills up from them
        }
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "No optimization problem (individual) is available: no content creator and no"
            << '\n'
            << "individuals have been registered. Provide one or both of:" << '\n'
            << "  (1) a content creator: compile an individual in and call" << '\n'
            << "      registerContentCreator(), or load one at runtime with" << '\n'
            << "      --individual <path>.so (or the individual config-file" << '\n'
            << "      setting);" << '\n'
            << "  (2) start individuals (seeds) via push_back(); a content creator fills" << '\n'
            << "      the rest of the start population." << '\n'
        );
    }
    // Fill up to the first algorithm's population size, after the seeds; stop early if the content
    // creator runs empty, but throw if there is not a single individual
    for(std::size_t ind = seeds_.size(); ind < algorithms_cnt_.at(0)->configuredPopulationSize();
        ind++) {
        std::unique_ptr<Genome::GGenome> p_ind = content_creator_ptr_->get();
        if(p_ind) {
            seeds_.push_back(std::move(p_ind));
        }
        else {                   // No valid item received, the factory has run empty
            if(seeds_.empty()) { // Still empty?
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "The content creator did not deliver any individuals" << '\n'
                    << "and none have been registered so far." << '\n'
                    << "No way to continue." << '\n'
                );
            }
            break;
        }
    }
}

/******************************************************************************/
/**
 * @brief Gives an algorithm what the chain brings to it: the individuals, monitors, halt criteria and its
 * place.
 *
 * @param alg The algorithm that runs next
 * @param place Its place; whether another algorithm follows is filled in here
 */
void GOptimizer::joinChain_(
    OA::GOptimizationAlgorithmBase &alg,
    OA::GOptimizationAlgorithmBase::ChainPlace &place
) {
    for(auto const &pm_ptr : pluggable_monitors_cnt_) {
        alg.registerMonitor(pm_ptr);
    }
    n_algorithms_run_ = place.position + 1;
    place.has_next = n_algorithms_run_ < algorithms_cnt_.size();
    alg.chain_place_ = place;
    // Copies of the individuals; ours stay for the case that the algorithm evaluates nothing
    for(const auto &ind_ptr : seeds_) {
        alg.push_back(ind_ptr->clone());
    }
}

/******************************************************************************/
/**
 * @brief Warns of a halt criterion that is made for a type of algorithm the chain does not hold,
 * e.g. because the chain of the command line has replaced that of the program.
 *
 * @param criterion A criterion registered with this object
 */
void GOptimizer::warnIfNeverAsked_(OA::GHaltCriterion const &criterion) const {
    if(std::ranges::any_of(algorithms_cnt_, [&criterion](auto const &alg) {
           return criterion.missingAlgorithm(*alg).empty();
       })) {
        return;
    }
    GEM_LOGGER << "The halt criterion " << criterion.name() << " is made for the algorithm "
               << criterion.missingAlgorithm(*algorithms_cnt_.front())
               << ", which is not in the chain of this run, so it is never asked." << '\n'
               << GEM_WARNING;
}

/******************************************************************************/
/**
 * @brief Whether an algorithm that has ended ends the whole run (its halt has the action END_RUN);
 * a log line says so if others are left behind it.
 *
 * @param alg The algorithm that ended last @param position Its position in the chain
 * @return true if the run ends
 */
bool GOptimizer::endsRun_(OA::GOptimizationAlgorithmBase const &alg, std::size_t position) const {
    auto const &halt = alg.lastHalt();
    if(not halt or halt->action != OA::HaltAction::END_RUN) {
        return false;
    }
    if(std::size_t const n_behind = algorithms_cnt_.size() - position - 1; n_behind != 0) {
        GEM_LOGGER << "The algorithm " << alg.algorithmMnemonic() << " (position " << position
                   << " of the chain) ended the whole run (" << halt->name << "): " << n_behind
                   << " algorithm(s) behind it do not run." << '\n'
                   << GEM_LOGGING;
    }
    return true;
}

/******************************************************************************/
/**
 * @brief How each algorithm ended is that of this run: one that does not run has not ended (see the
 * header)
 */
void GOptimizer::forgetLastEnds_() {
    early_ends_.clear();
    for(auto const &alg_ptr : algorithms_cnt_) {
        alg_ptr->last_halt_.reset();
        alg_ptr->early_end_.reset();
        alg_ptr->halted_within_.reset();
        if(not alg_ptr->resumedFromCheckpoint()) { // else they are a part of this run
            alg_ptr->attempts_.clear();
        }
    }
}

/******************************************************************************/
/**
 * @brief Whether the limits of the whole run left an algorithm no iteration. A log line says so if
 * the chain goes on with the next one, which may need fewer evaluations.
 *
 * @param alg The algorithm, after its optimize() @param position Its position in the chain
 * @return true if it did not run
 */
bool GOptimizer::leftOut_(OA::GOptimizationAlgorithmBase const &alg, std::size_t position) {
    if(position == 0 or alg.iteration() != 0 or alg.nEvaluations() != 0 or alg.earlyEnd()) {
        return false;
    }
    auto const halt = alg.lastHalt().value_or(OA::Halt{});
    if(halt.action != OA::HaltAction::END_RUN) {
        GEM_LOGGER << "The algorithm " << alg.algorithmMnemonic() << " (position " << position
                   << " of the chain) is passed over, because " << halt.why() << '\n'
                   << GEM_LOGGING;
    }
    return true;
}

/******************************************************************************/
/**
 * @brief Runs the registered algorithms in sequence, threading the individuals from one algorithm to the next.
 *
 * Only the first algorithm honours the offset of a resumed checkpoint; subsequent algorithms
 * start at 0 (full iteration budget). Each algorithm is told how many iterations of the chain ran
 * before it (GOptimizationAlgorithmBase::setChainOffset()), so that it can count its iterations
 * through the chain.
 *
 * What goes on from one algorithm to the next is the content of its archive of the best
 * individuals, never its population. An algorithm that broke off, by an early end or a halt within
 * an iteration, before it evaluated anything itself has nothing to hand on: the next one gets the
 * individuals this one was given, and a warning says so (not after a stop request).
 *
 * A halt with the action END_RUN (a stop request, the termination file, a limit of the whole run or
 * a criterion) ends the chain: the algorithms behind it do not run, and the bests of the run are
 * the result. One whose first iteration needs more evaluations than the limit of the run leaves is
 * passed over. An algorithm that a stop request ended before it evaluated anything ends the chain
 * without a result: no individual is copied back, and the run ends regularly with an empty
 * GOptimizer.
 *
 * @param first_algorithm_offset The iteration offset at which the first algorithm in the chain should start
 */
void GOptimizer::runAlgorithmChain(std::uint32_t first_algorithm_offset) {
    total_iterations_ = 0;
    std::uint64_t total_evaluations = 0;
    this->startHaltCriteria_();
    // What the chain brings to each algorithm; it measures the time of the run from here
    OA::GOptimizationAlgorithmBase::ChainPlace place{
        .time_limit = Gem::Common::GTimeLimit{max_run_duration_.value},
        .max_evaluations = max_run_evaluations_,
        .criteria = halt_criteria_
    };
    this->forgetLastEnds_();
    for(auto const &[alg_index, alg_ptr] : Gem::Common::enumerate(algorithms_cnt_)) {
        // Every algorithm submits through the one process consumer (registered in GConsumerRegistry
        // by the launcher). A standalone algorithm with none set builds the default consumer on
        // first use.

        // On every way out, an exception included, the algorithm gives its individuals back and keeps
        // the monitors the program registered with it, not those added here; of the chain it keeps
        // nothing, so that a later run of it alone is a whole run
        auto own_monitors = alg_ptr->pluggable_monitors_cnt_;
        Gem::Common::GScopeExitT const leave_algorithm([&alg_ptr, &own_monitors] {
            alg_ptr->clear();
            alg_ptr->pluggable_monitors_cnt_ = std::move(own_monitors);
            alg_ptr->chain_place_.reset();
            alg_ptr->setChainOffset(0);
            alg_ptr->chain_evaluations_ = 0;
            alg_ptr->attempt_growth_ = 1.; // the next run asks for the size of the settings
        });

        place.position = static_cast<std::size_t>(alg_index);
        std::size_t const n_run_before = n_algorithms_run_;
        this->joinChain_(*alg_ptr, place);

        // The iterations and evaluations of the chain before this algorithm. The first algorithm of
        // a run resumed from a checkpoint keeps those its checkpoint holds: they say where in the
        // earlier chain it stood. GOptimizer knows that case by resumedFromCheckpoint(), which
        // loadCheckpoint() set and which only the algorithm's optimize() clears.
        if(alg_index == 0 and alg_ptr->resumedFromCheckpoint()) {
            total_iterations_ = alg_ptr->chainOffset();
            total_evaluations = alg_ptr->chain_evaluations_;
        }
        else {
            alg_ptr->setChainOffset(total_iterations_);
            alg_ptr->chain_evaluations_ = total_evaluations;
        }

        // Do the actual optimization (see first_algorithm_offset above)
        alg_ptr->optimize(alg_index == 0 ? first_algorithm_offset : 0);

        // What the one before handed on, and its results, stay when this one did not run
        if(leftOut_(*alg_ptr, place.position)) {
            n_algorithms_run_ = n_run_before;
            if(this->endsRun_(*alg_ptr, place.position)) {
                break;
            }
            continue;
        }

        // Count on through the chain: the next algorithm's chain offset, and getIteration_(). An
        // algorithm ends one past its last iteration, so this is the number of chain iterations
        // so far. It is not the next algorithm's start iteration, which is 0.
        total_iterations_ += alg_ptr->iteration();
        total_evaluations += alg_ptr->nEvaluations();

        bool const stopped_unevaluated =
            Gem::Common::stopRequested() and
            std::ranges::none_of(alg_ptr->population(), [](auto const &ind_ptr) {
                return ind_ptr->is_processed();
            });

        this->takeOver_(*alg_ptr, static_cast<std::size_t>(alg_index), stopped_unevaluated);

        // A stop request that ended the algorithm before it evaluated anything leaves no result: the
        // chain ends here, a regular end without one (GOptimizer then holds no individual)
        if(stopped_unevaluated) {
            GEM_LOGGER << "The run was stopped before anything was evaluated, so it has no result"
                       << '\n'
                       << GEM_LOGGING;
            seeds_.clear();
            break;
        }
        if(this->endsRun_(*alg_ptr, place.position)) {
            break;
        }
        place.previous_halt = alg_ptr->lastHalt();
    }
    n_left_by_run_ = seeds_.size();
}

/******************************************************************************/
namespace {
/**
 * @brief Why an algorithm of the chain evaluated nothing, in words that follow the cause
 * @param early_end Why it ended early, if it did
 * @param halted What is known about a halt that broke it off, if one did
 * @return The text, whole lines
 */
std::string nothingEvaluatedText(
    std::optional<std::string> const &early_end,
    std::optional<std::string> const &halted
) {
    std::string const nothing = "NOTHING AT ALL WAS EVALUATED in this run of the algorithm";
    if(not early_end and halted) {
        return *halted + nothing + ": the halt came before any evaluation had succeeded.\n";
    }
    return early_end.value_or("It ended without an evaluated individual.\n") + nothing +
           ", which almost certainly means an error in the evaluation or in the set-up of the "
           "run.\n";
}
} /* namespace */

/******************************************************************************/
/**
 * @brief Takes over from an algorithm of the chain that has ended: seeds_ become what it hands on,
 * the content of its archive. An algorithm that broke off within an iteration and evaluated nothing
 * hands nothing on: seeds_ stay what it was given, with a warning. An early end is kept for
 * earlyEnds() and the final report.
 *
 * @param alg The algorithm, before its individuals are cleared
 * @param position Its position in the chain
 * @param stopped_unevaluated Whether a stop request ended it before it evaluated anything, which is
 * no error and ends the chain
 */
void GOptimizer::takeOver_(
    OA::GOptimizationAlgorithmBase const &alg,
    std::size_t position,
    bool stopped_unevaluated
) {
    bool const given = not seeds_.empty(); // not: it was resumed from a checkpoint
    // What the algorithm hands on: the content of its archive
    std::vector<std::unique_ptr<Genome::GGenome>> bests;
    alg.visitBestGlobalIndividuals([&bests](const Genome::GGenome &best) {
        bests.push_back(best.clone());
        prepareForHandOver(*bests.back());
    });

    // A run that broke off within an iteration, by an early end or a halt, and evaluated nothing
    // hands nothing on, also when its archive holds individuals that arrived evaluated: the chain
    // goes on with what it was given (one resumed from a checkpoint was given nothing here; its
    // archive came with the checkpoint). A run that evaluated nothing because nothing was left to
    // do did not break off.
    std::optional<std::string> ended = alg.earlyEnd();
    bool const halted = not ended and alg.haltedWithinIteration();
    bool const has_result = not bests.empty() and (alg.evaluatedAnything() or not(ended or halted));
    if(has_result or seeds_.empty()) {
        seeds_ = std::move(bests);
    }
    // A stop request is the user's wish: it needs no warning
    if(not has_result and not(stopped_unevaluated or (halted and Gem::Common::stopRequested()))) {
        bool const ends_run = alg.lastHalt().value_or(OA::Halt{}).action == OA::HaltAction::END_RUN;
        ended = nothingEvaluatedText(ended, alg.haltedWithinIteration());
        *ended += std::format(
            "The {} the {} individual(s) {}.\n",
            position + 1 < algorithms_cnt_.size() and not ends_run ? "chain goes on with"
                                                                   : "run ends with",
            seeds_.size(),
            given ? "this algorithm started from" : "recorded as the best in its checkpoint"
        );
        GEM_LOGGER << "The algorithm " << alg.algorithmMnemonic() << " (position " << position
                   << " of the chain) has no result:" << '\n'
                   << *ended << GEM_WARNING;
    }

    // An early end is part of the result: kept, and named in the final report
    if(ended) {
        early_ends_.push_back(
            GEarlyEnd{
                .algorithm = alg.algorithmMnemonic(),
                .position = position,
                .iteration = alg.iteration(),
                .reason = std::move(*ended)
            }
        );
    }
}

/******************************************************************************/
/**
 * @brief The provider of a mnemonic from the global algorithm store.
 *
 * @param mnemonic The mnemonic of the algorithm (e.g. "ea")
 * @return The provider; an unknown mnemonic throws
 */
std::shared_ptr<Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase>>
GOptimizer::provider_(std::string const &mnemonic) {
    std::shared_ptr<Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase>> p;
    if(not oaFactoryStore()->get(mnemonic, p)) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "Got invalid algorithm mnemonic \"" << mnemonic << "\"." << '\n'
            << availableAlgorithms()
        );
    }
    return p;
}

/******************************************************************************/
/**
 * @brief The bests of the whole run, best first: the global archive of the last algorithm that ran.
 *
 * The bests of each algorithm went on into the next one and, before its first iteration, into its
 * archive (GOptimizationAlgorithmBase::addCleanStoredBests()), so the last archive holds the bests
 * of the whole chain. getBestGlobalIndividuals() refuses an empty archive.
 *
 * @return Copies of the best individuals of the run, best first
 */
std::vector<std::unique_ptr<Genome::GGenome>> GOptimizer::bestsOfRun_() const {
    auto last_bests = this->lastAlgorithm_().getBestGlobalIndividuals<Genome::GGenome>();
    for(auto const &[pos, ind_ptr] : Gem::Common::enumerate(last_bests)) {
        Gem::Common::checkThat(
            ind_ptr->is_processed(),
            "Found individual in position ",
            pos,
            " which is unprocessed or which has errors"
        );
    }
    return last_bests;
}

/******************************************************************************/
/**
 * @brief Why the last run ended (see the header); throws if none has run yet
 *
 * @return The halt of the last algorithm that ran; not set if it ended early
 */
const std::optional<OA::Halt> &GOptimizer::lastHalt() const {
    return this->lastAlgorithm_().lastHalt();
}

/******************************************************************************/
/**
 * @brief The last algorithm of the chain that ran.
 *
 * @return The algorithm that ran last
 */
OA::GOptimizationAlgorithmBase const &GOptimizer::lastAlgorithm_() const {
    Gem::Common::checkThat(
        n_algorithms_run_ != 0,
        "No optimization has run yet: optimize() comes first"
    );
    return *algorithms_cnt_.at(n_algorithms_run_ - 1);
}

/******************************************************************************/
/**
 * @brief Retrieves the best individual found in the whole run (see bestsOfRun_()).
 *
 * @return A copy of the best individual found
 */
std::unique_ptr<Genome::GGenome> GOptimizer::getBestGlobalIndividual_() const {
    return std::move(this->bestsOfRun_().front());
}

/******************************************************************************/
/**
 * @brief Retrieves the best individuals found in the whole run (see bestsOfRun_()).
 *
 * @return Copies of the best individuals found, best first
 */
std::vector<std::unique_ptr<Genome::GGenome>> GOptimizer::getBestGlobalIndividuals_() const {
    return this->bestsOfRun_();
}

/******************************************************************************/
/**
 * @brief Retrieves the best individual of the last iteration of the last algorithm that ran.
 *
 * @return A copy of the best individual of the last iteration
 */
std::unique_ptr<Genome::GGenome> GOptimizer::getBestIterationIndividual_() const {
    return this->lastAlgorithm_().getBestIterationIndividual<Genome::GGenome>();
}

/******************************************************************************/
/**
 * @brief Retrieves the best individuals of the last iteration of the last algorithm that ran.
 *
 * @return Copies of the best individuals of the last iteration, best first
 */
std::vector<std::unique_ptr<Genome::GGenome>> GOptimizer::getBestIterationIndividuals_() const {
    return this->lastAlgorithm_().getBestIterationIndividuals<Genome::GGenome>();
}

/******************************************************************************/
/**
 * @brief Satisfies a requirement of GOptimizerIT (no-op for the chain).
 */
void GOptimizer::evaluatePopulation_() { /* nothing */
}

/******************************************************************************/
/**
 * @brief Retrieval of the current iteration.
 *
 * @return The iterations of the chain so far (in a resumed run including those before its checkpoint)
 */
uint32_t GOptimizer::getIteration_() const {
    return total_iterations_;
}

/******************************************************************************/
/**
 * Returns the name of this optimization algorithm
 *
 * @return The name assigned to this optimization algorithm
 */
std::string GOptimizer::getAlgorithmName_() const {
    return {"Chain of optimization algorithms"};
}

/******************************************************************************/
/**
 * @brief Makes the chain of -a (or the key optimization_algorithms) the chain of the run.
 *
 * It names the whole chain: an algorithm added in code (by mnemonic or as an object) and the
 * default algorithm are dropped, and a log line names them.
 */
void GOptimizer::takeCommandLineChain_() {
    const auto as_text = [](GAlgorithmEntry const &e) {
        if(e.files.empty()) {
            return e.mnemonic;
        }
        return e.mnemonic + "(" +
               (e.files | std::views::transform([](auto const &named) {
                    return named.first + "=" + named.second.string();
                }) |
                std::views::join_with(std::string(", ")) | std::ranges::to<std::string>()) +
               ")";
    };
    std::vector<std::string> replaced;
    replaced.reserve(algorithms_cnt_.size() + 1);
    for(auto const &alg : algorithms_cnt_) {
        replaced.push_back(alg->algorithmMnemonic());
    }
    if(default_algorithm_) {
        replaced.push_back("the default algorithm " + default_algorithm_->algorithmMnemonic());
    }
    if(not replaced.empty()) {
        GEM_LOGGER << cl_algorithms_source_ << " names the chain of this run ("
                   << (cl_algorithms_ | std::views::transform(as_text) |
                       std::views::join_with(std::string(", ")) | std::ranges::to<std::string>())
                   << "); it replaces the algorithms set in code: "
                   << (replaced | std::views::join_with(std::string(", ")) |
                       std::ranges::to<std::string>())
                   << '\n'
                   << GEM_LOGGING;
    }

    algorithms_cnt_.clear();
    for(auto const &entry : cl_algorithms_) {
        this->addAlgorithm(entry.mnemonic, entry.files);
    }
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva */
