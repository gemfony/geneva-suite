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
#include "common/GExceptions.hpp"
#include "common/GFactoryT.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GProviderT.hpp"
#include "common/GStopRequest.hpp"
#include "common/GTypeToStringT.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeFactory.hpp"
#include "geneva/genome/GGenomeFixedSizePriorityQueue.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GOAFactoryT.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GPluggableOptimizationMonitors.hpp"
#include "weft/GPolymorphicRegistry.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <ranges>
#include <string>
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
  : copy_best_individuals_only_(description.copyBestIndividualsOnly())
  , cp_file_(description.checkpointFile())
  , cl_algorithms_(description.algorithms()) {
    if(const auto individual = description.loadedIndividual()) {
        this->claimContentCreator_(individual, individualSource::LOADED);
    }
    if(description.recordBestFitness()) {
        this->registerPluggableOM(std::make_shared<GFitnessMonitor>());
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
 * When others have been specified, this algorithm will not be used. An algorithm object that
 * carries individuals is refused (refuseIndividualsIn_()).
 *
 * @param default_algorithm A smart pointer to the optimization algorithm to use as the default
 */
void GOptimizer::registerDefaultAlgorithm(const std::shared_ptr<GOABase> &default_algorithm) {
    // Check that the pointer isn't empty
    if(not default_algorithm) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer() << "Got empty algorithm." << '\n'
        );
    }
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
void GOptimizer::refuseIndividualsIn_(GOABase const &alg) {
    Gem::Common::checkThat(
        alg.empty(),
        "The algorithm object \"",
        alg.getAlgorithmMnemonic(),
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
void GOptimizer::registerPluggableOM(const std::shared_ptr<OA::GBasePluggableOM> &pluggable_om) {
    if(pluggable_om) {
        pluggable_monitors_cnt_.push_back(pluggable_om);
    }
    else {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "Tried to register empty pluggable optimization monitor\n"
        );
    }
}

/******************************************************************************/
/**
 * @brief Allows resetting the local pluggable optimization monitors.
 */
void GOptimizer::resetPluggableOM() {
    pluggable_monitors_cnt_.clear();
}

/******************************************************************************/
/**
 * @brief Allows to check whether pluggable optimization monitors were registered.
 *
 * @return true if at least one pluggable optimization monitor has been registered, false otherwise
 */
bool GOptimizer::hasOptimizationMonitors() const {
    return not pluggable_monitors_cnt_.empty();
}

/******************************************************************************/
/**
 * @brief Specifies whether only the best individuals of an algorithm go on to the next algorithm of
 * the chain, or its whole last population. The results do not depend on it:
 * getBestGlobalIndividual(s)() return the bests of the whole run either way.
 *
 * @param copy_best_individuals_only If true, only the best individuals are carried over between algorithms
 */
void GOptimizer::setCopyBestIndividualsOnly(bool copy_best_individuals_only) {
    copy_best_individuals_only_ = copy_best_individuals_only;
}

/******************************************************************************/
/**
 * @brief Checks whether only the best individuals are copied.
 *
 * @return true if only the best individuals are carried over between algorithms, false otherwise
 */
bool GOptimizer::onlyBestIndividualsAreCopied() const {
    return copy_best_individuals_only_;
}

/******************************************************************************/
/**
 * @brief Retrieves the currently registered number of algorithms.
 *
 * @return The number of optimization algorithms currently registered with this object
 */
std::size_t GOptimizer::getNAlgorithms() const {
    return algorithms_cnt_.size();
}

/******************************************************************************/
/**
 * Allows to add an optimization algorithm to the chain. An algorithm object that carries
 * individuals is refused (refuseIndividualsIn_()).
 *
 * @param alg A base pointer to another optimization algorithm
 */
void GOptimizer::addAlgorithm(const std::shared_ptr<GOABase> &alg) {
    // Check that the pointer is not empty
    if(not alg) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer() << "Tried to register an empty pointer" << '\n'
        );
    }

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
std::vector<std::shared_ptr<GOABase>> GOptimizer::getRegisteredAlgorithms() {
    return algorithms_cnt_;
}

/******************************************************************************/
/**
 * @brief Sets the algorithm chain by mnemonic (programmatic equivalent of --optimizationAlgorithms).
 *
 * The mnemonics are resolved when optimize() runs. A --optimizationAlgorithms list on the command line
 * (the description's) overrides this.
 *
 * @param mnemonics The ordered algorithm mnemonics forming the chain
 */
void GOptimizer::setAlgorithmChain(std::vector<std::string> const &mnemonics) {
    programmatic_algorithm_mnemonics_ = mnemonics;
}

/******************************************************************************/
/**
 * @brief Retrieves the programmatic algorithm-chain mnemonics set via setAlgorithmChain().
 *
 * @return The algorithm mnemonics (empty if none were set programmatically)
 */
std::vector<std::string> GOptimizer::getAlgorithmChain() const {
    return programmatic_algorithm_mnemonics_;
}

/******************************************************************************/
/**
 * Makes it easier to add algorithms. The idea is to call this function like this:
 *
 * GOptimizer go;
 * go & alg1 & alg2 & alg3;
 * go.optimize();
 *
 * @param alg A base pointer to another optimization algorithm
 * @return A reference to this object, allowing call chaining
 */
GOptimizer &GOptimizer::operator&(const std::shared_ptr<GOABase> &alg) {
    this->addAlgorithm(alg); // NOLINT
    return *this;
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
 * @brief Adds an algorithm through its mnemonic, with an adaption configuration of its own.
 *
 * The configuration is given to the algorithm itself, so it wins over every configuration
 * registered with registerAdaptionConfig(); a configuration that does not fit the population's
 * genome, or leaves an active group without an adaptor, is refused when the algorithm starts.
 *
 * @param mnemonic The mnemonic of the algorithm in the global factory store (e.g. "ea")
 * @param adaption The algorithm's adaption configuration; a null pointer adds the algorithm without one
 */
void GOptimizer::addAlgorithm(
    std::string const &mnemonic,
    std::shared_ptr<OA::GAdaptionConfigBase> adaption
) {
    auto const alg = provider_(mnemonic)->provide();
    if(adaption) {
        alg->setAdaptionConfig(std::move(adaption));
    }
    this->addAlgorithm(alg);
}

/***************************************************************************/
/**
 * @brief Adds an algorithm through its mnemonic, with its settings from a file of the caller's
 * choice and optionally an adaption configuration of its own.
 *
 * The file is treated as every settings file: an absent one is written with the algorithm's
 * defaults, a present one is read. Settings made in code are given as an algorithm object,
 * addAlgorithm(alg).
 *
 * @param mnemonic The mnemonic of the algorithm in the global factory store (e.g. "ea")
 * @param settings_file The algorithm's settings file
 * @param adaption The algorithm's adaption configuration; a null pointer adds it without one
 */
void GOptimizer::addAlgorithm(
    std::string const &mnemonic,
    std::filesystem::path const &settings_file,
    std::shared_ptr<OA::GAdaptionConfigBase> adaption
) {
    auto const factory = std::dynamic_pointer_cast<OA::GOAFactoryT<GOABase>>(provider_(mnemonic));
    Gem::Common::checkThat(
        factory != nullptr,
        "the provider of algorithm \"",
        mnemonic,
        "\" cannot read another settings file than its own"
    );
    std::shared_ptr<GOABase> const alg = factory->provideFrom(settings_file);
    if(adaption) {
        alg->setAdaptionConfig(std::move(adaption));
    }
    this->addAlgorithm(alg);
}

/***************************************************************************/
/**
 * @brief Makes it easier to add algorithms through their mnemonics.
 *
 * @param mn A small mnemonic identifying the optimization algorithm in the global factory store (e.g. "ea")
 * @return A reference to this object, allowing call chaining
 */
GOptimizer &GOptimizer::operator&(std::string const &mn) {
    this->addAlgorithm(mn);
    return *this;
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
    // A user-compiled-in individual: claim the single slot, so a later plugin load (or a second
    // registration) is refused by the one-individual-per-process guard.
    this->claimContentCreator_(cc_ptr, individualSource::COMPILED_IN);
}

/******************************************************************************/
/**
 * Claims the single content-creator slot, enforcing that exactly one optimization problem (individual)
 * exists per process: whichever source registers first wins, and any second claim -- a compiled-in
 * registration when a plugin was already loaded, or a second plugin -- throws, naming both sources.
 *
 * @param cc_ptr The content-creator factory to install (must not be empty)
 * @param source Where this content creator came from (for the diagnostic on a double claim)
 */
void GOptimizer::claimContentCreator_(
    const std::shared_ptr<Gem::Common::GFactoryT<Genome::GGenome>> &cc_ptr,
    individualSource source
) {
    const auto source_str = [](individualSource s) -> const char * {
        switch(s) {
        case individualSource::COMPILED_IN:
            return "compiled in (registerContentCreator)";
        case individualSource::LOADED:
            return "loaded from a plugin (--individual)";
        default:
            return "none";
        }
    };

    if(not cc_ptr) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "Tried to register an empty content creator (source: " << source_str(source) << ")"
            << '\n'
        );
    }

    if(content_creator_source_ != individualSource::NONE) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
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
 * a default algorithm will be used. Check the @c \#define @c DEFAULTOPTALG for information
 * on the type of algorithm being used. The default algorithm may also be altered
 * by the user. A chain given with -a replaces every algorithm set in code, the default
 * algorithm included (takeCommandLineChain_()).
 *
 * @param offset An iteration offset at which the first algorithm should start
 *               (e.g. for checkpoint resume); subsequent algorithms in the chain
 *               always start at 0. Defaults to 0 through optimize().
 * @return This object (after the optimization has run), as GOptimizerIT requires
 */
GOptimizer &GOptimizer::optimize_(std::uint32_t offset) {
    // The algorithm chain of -a (it replaces the one set in code) or of setAlgorithmChain(), once
    if(not chain_resolved_) {
        chain_resolved_ = true;
        if(cl_algorithms_.empty()) {
            this->resolveAlgorithmChain_(programmatic_algorithm_mnemonics_);
        }
        else {
            this->takeCommandLineChain_();
        }
    }
    this->checkAdaptionConfigMnemonics_();

    // --update-configs: refresh every config this binary owns and end the process without optimizing.
    // GOptimizer is the one place that ends the process on --update-configs: no population exists
    // afterwards, so the caller's code after optimize() (getBestGlobalIndividual() and its use)
    // could not work, and a GOptimizer program needs no special case for this mode. std::exit runs
    // the registered atexit / static teardown (flushing stdio and the logger, releasing the
    // library's RNG factory guard); nothing produced by this pass needs a GOptimizer destructor.
    if(Gem::Common::GParserBuilder::updateInPlace()) {
        this->refreshAllConfigs_();
        Gem::Common::finishConfigEmission();
        // NOLINTNEXTLINE(concurrency-mt-unsafe) -- deliberate: a GOptimizer run under --update-configs ends here
        std::exit(0);
    }
    this->ensureAlgorithmPresent();
    std::uint32_t const first_algorithm_offset = this->prepareInitialPopulation(offset);
    this->runAlgorithmChain(first_algorithm_offset);
    this->sortIndividualsByFitness();
    return *this;
}

/******************************************************************************/
/**
 * @brief --update-configs pass: refresh every configuration file this binary owns.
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
            GEM_LOGGER << "could not refresh the \"" << provider->getMnemonic()
                       << "\" algorithm config: " << e.what() << '\n'
                       << GEM_WARNING;
        }
    }

    // The individual (content-creator) config, if an individual is available.
    if(content_creator_ptr_) {
        try {
            (void)(*content_creator_ptr_)();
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
            this->registerDefaultAlgorithm(default_algorithm_str_);

            GEM_LOGGER << "In GOptimizer::optimize(): INFORMATION:" << '\n'
                       << "No user-defined optimization algorithm available." << '\n'
                       << "Using default algorithm \"" << default_algorithm_str_ << "\" instead."
                       << '\n'
                       << GEM_LOGGING;
        }

        algorithms_cnt_.push_back(default_algorithm_->clone<GOABase>());
    }
}

/******************************************************************************/
/**
 * @brief Loads a checkpoint into the first algorithm, or fills the population from the content creator.
 *
 * A checkpoint brings the whole population: the individuals registered with this object are then
 * dropped, as they belong to the start of a new run.
 *
 * Returns the iteration offset for the FIRST algorithm only (a checkpoint resume overrides the
 * passed-in offset); every subsequent algorithm in the chain starts at iteration 0 so it gets its
 * full iteration budget -- otherwise a chained algorithm would inherit the previous one's end
 * iteration and, with an absolute max-iteration halt criterion, stop immediately.
 *
 * @param offset The iteration offset requested for the first algorithm
 * @return The iteration offset the first algorithm should actually start at (offset, or one past the
 *         checkpoint's last iteration when resuming from a checkpoint)
 */
std::uint32_t GOptimizer::prepareInitialPopulation(std::uint32_t offset) {
    this->validateCheckpointFitsFirstAlgorithm();

    // Load the checkpoint file or create individuals from the content creator
    if(cp_file_ != "empty") {
        this->loadFirstAlgorithmCheckpoint();
        // The checkpoint holds the whole population of the run: the individuals registered with this
        // object (push_back) start a new run only, as the content creator does. Kept, they would be
        // added to the restored population (runAlgorithmChain()), beyond its size.
        this->clear();
        // The first algorithm starts right after the iteration where the checkpoint file ended
        return algorithms_cnt_[0]->getIteration() + 1;
    }

    this->fillPopulationFromContentCreator();
    this->checkIndividualRegistered();
    this->checkIndividualHasParameters();
    return offset;
}

/******************************************************************************/
/**
 * @brief Throws if the first individual has no parameters: a run would evaluate the same genome
 * over and over (all individuals share the structure of the first).
 */
void GOptimizer::checkIndividualHasParameters() const {
    const Genome::GGenome &first = *this->front();
    const auto all = activityMode::ALLPARAMETERS;
    if(first.countParameters<double>(all) + first.countParameters<float>(all) +
           first.countParameters<std::int32_t>(all) + first.countParameters<bool>(all) ==
       0) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "The individual of class " << Gem::Common::typeName(typeid(first))
            << " has no parameters: there is nothing to optimize." << '\n'
            << "Add its parameters with a Genome::GGenomeBuilder and install the result with "
               "setGenome() (or return it from the hook buildGenome())."
            << '\n'
        );
    }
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
    std::type_index const type{typeid(*this->front())};
    if(not Gem::Weft::GPolymorphicRegistry<Genome::GGenome>::registered(type)) {
        std::string const name = Gem::Common::typeName(typeid(*this->front()));
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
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
    if(cp_file_ != "empty" &&
       not algorithms_cnt_[0]->cp_mnemonic_fits(std::filesystem::path(cp_file_))) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer() << "Checkpoint file " << cp_file_ << " does not" << '\n'
                                            << "fit requirements of first algorithm "
                                            << algorithms_cnt_[0]->getAlgorithmMnemonic() << '\n'
        );
    }
}

/******************************************************************************/
/**
 * @brief Loads the configured checkpoint into the first algorithm in the chain.
 */
void GOptimizer::loadFirstAlgorithmCheckpoint() {
    algorithms_cnt_[0]->loadCheckpoint(std::filesystem::path(cp_file_));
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
        if(not this->empty()) {
            return; // seeds only: the algorithm fills up from them
        }
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "No optimization problem (individual) is available: no content creator and no"
            << '\n'
            << "individuals have been registered. Provide one or both of:" << '\n'
            << "  (1) a content creator: compile an individual in and call" << '\n'
            << "      registerContentCreator(), or load one at runtime with" << '\n'
            << "      --individual <path>.so (or the individual_plugin_path config-file" << '\n'
            << "      setting);" << '\n'
            << "  (2) start individuals (seeds) via push_back(); a content creator fills" << '\n'
            << "      the rest of the start population." << '\n'
        );
    }
    createIndividualsFromContentCreator();
}

/******************************************************************************/
/**
 * @brief fillPopulationFromContentCreator() loop: fill up to the first algorithm's default population size
 * by calling the registered content creator, after the seeds, stopping early if it runs empty (but
 * throwing if there is not a single individual).
 */
void GOptimizer::createIndividualsFromContentCreator() {
    for(std::size_t ind = this->size(); ind < algorithms_cnt_.at(0)->getDefaultPopulationSize();
        ind++) {
        std::shared_ptr<Genome::GGenome> const p_ind = (*content_creator_ptr_)();
        if(p_ind) {
            this->push_back(p_ind);
        }
        else {                  // No valid item received, the factory has run empty
            if(this->empty()) { // Still empty?
                throw Gem::Common::gem_exception(
                    Gem::Common::g_error_streamer()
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
 * @brief Runs the registered algorithms in sequence, threading the individuals from one algorithm to the next.
 *
 * Only the first algorithm honours the offset (checkpoint resume / user offset); subsequent algorithms
 * start at 0 (full iteration budget). Each algorithm is told how many iterations of the chain ran
 * before it (GOptimizationAlgorithmBase::setChainOffset()), so that it can count its iterations
 * through the chain.
 *
 * An algorithm that a stop request ended before it evaluated anything ends the chain without a
 * result: no individual is copied back, and the run ends regularly with an empty GOptimizer.
 *
 * @param first_algorithm_offset The iteration offset at which the first algorithm in the chain should start
 */
void GOptimizer::runAlgorithmChain(std::uint32_t first_algorithm_offset) {
    total_iterations_ = 0;
    // The problem's own adaption configuration, once: every algorithm of the chain sees one genome layout
    auto const problem_config = this->problemAdaptionConfig_();
    for(auto const &[alg_index, alg_ptr] : algorithms_cnt_ | std::views::enumerate) {
        // Every algorithm submits through the one process consumer (registered in GConsumerRegistry
        // by the launcher). A standalone algorithm with none set builds the default consumer on
        // first use.

        // Add the pluggable optimization monitors to the algorithm
        for(auto const &pm_ptr : pluggable_monitors_cnt_) {
            alg_ptr->registerPluggableOM(pm_ptr);
        }

        // Add the individuals to the algorithm
        for(const auto &ind_ptr : *this) {
            alg_ptr->push_back(ind_ptr->clone());
        }

        // Remove our local copies
        this->clear();

        // Hand over the adaption configuration GOptimizer holds for this algorithm (before it runs),
        // unless the algorithm holds one of its own. The algorithm adopts it -- validating it against
        // the population's genome -- or, with none, derives the default from the genome.
        if(not alg_ptr->hasAdaptionConfig()) {
            if(auto cfg = this->adaptionConfigFor_(*alg_ptr, problem_config)) {
                alg_ptr->setAdaptionConfig(std::move(cfg));
            }
        }

        // The iterations of the chain before this algorithm. The first algorithm of a run resumed
        // from a checkpoint keeps the offset its checkpoint holds: that says where in the earlier
        // chain it stood. GOptimizer knows that case by resumedFromCheckpoint(), which
        // loadCheckpoint() set and which only the algorithm's optimize() clears.
        if(alg_index == 0 and alg_ptr->resumedFromCheckpoint()) {
            total_iterations_ = alg_ptr->getChainOffset();
        }
        else {
            alg_ptr->setChainOffset(total_iterations_);
        }

        // Do the actual optimization (see first_algorithm_offset above)
        if(alg_index == 0) {
            alg_ptr->optimize(first_algorithm_offset);
        }
        else {
            alg_ptr->optimize();
        }

        // Count on through the chain: the next algorithm's chain offset, and getIteration_(). An
        // algorithm ends one past its last iteration, so this is the number of chain iterations
        // so far. It is not the next algorithm's start iteration, which is 0.
        total_iterations_ += alg_ptr->getIteration();

        // A stop request that ended the algorithm before it evaluated anything leaves no result: the
        // chain ends here, a regular end without one (GOptimizer then holds no individual)
        if(Gem::Common::stopRequested() and std::ranges::none_of(*alg_ptr, [](auto const &ind_ptr) {
               return ind_ptr->is_processed();
           })) {
            GEM_LOGGER << "The run was stopped before anything was evaluated, so it has no result"
                       << '\n'
                       << GEM_LOGGING;
            alg_ptr->clear();
            alg_ptr->resetPluggableOM();
            break;
        }

        // Unload the individuals from the last algorithm and store them again in this object
        if(copy_best_individuals_only_) {
            for(auto &best_ind_ptr : alg_ptr->getBestGlobalIndividuals<Genome::GGenome>()) {
                this->push_back(std::move(best_ind_ptr));
            }
        }
        else { // copy all individuals
            for(const auto &ind_ptr : *alg_ptr) {
                this->push_back(ind_ptr->clone());
            }
        }

        alg_ptr->clear();            // Get rid of local individuals in the algorithm
        alg_ptr->resetPluggableOM(); // Get rid of the algorithm's pluggable optimization monitors
    }
}

/******************************************************************************/
/**
 * @brief Registers an OA-owned adaption configuration for an algorithm.
 *
 * Stored keyed by the algorithm's mnemonic and handed to the matching algorithm in
 * runAlgorithmChain() before it runs. A null config removes any existing entry.
 *
 * @param oa_mnemonic The mnemonic of the algorithm the configuration applies to (registry key, e.g. "ea")
 * @param config A smart pointer to the adaption configuration to register; a null pointer removes any existing entry
 */
void GOptimizer::registerAdaptionConfig(
    const std::string &oa_mnemonic,
    std::shared_ptr<OA::GAdaptionConfigBase> config
) {
    if(config) {
        adaption_config_registry_[oa_mnemonic] = std::move(config);
    }
    else {
        adaption_config_registry_.erase(oa_mnemonic);
    }
}

/******************************************************************************/
/**
 * @brief Registers an OA-owned adaption configuration for every adapting algorithm of the chain.
 *
 * It is handed to an algorithm that holds no configuration of its own and has none registered
 * for its mnemonic; it wins over the problem's own configuration and the derived default.
 *
 * @param config The adaption configuration for every adapting algorithm; a null pointer clears it
 */
void GOptimizer::registerAdaptionConfig(std::shared_ptr<OA::GAdaptionConfigBase> config) {
    adaption_config_for_all_ = std::move(config);
}

/******************************************************************************/
/**
 * @brief The adaption configuration GOptimizer hands to an algorithm without one of its own: the
 * one registered for its mnemonic, else the one for every algorithm, else the problem's own.
 *
 * @param alg The algorithm about to run
 * @param problem_config The problem's own adaption configuration, or null
 * @return The configuration to hand over, or null (the algorithm then derives the default)
 */
std::shared_ptr<OA::GAdaptionConfigBase> GOptimizer::adaptionConfigFor_(
    GOABase const &alg,
    std::shared_ptr<OA::GAdaptionConfigBase> const &problem_config
) const {
    if(const auto it = adaption_config_registry_.find(alg.getAlgorithmMnemonic());
       it != adaption_config_registry_.end()) {
        return it->second;
    }
    if(adaption_config_for_all_) {
        return adaption_config_for_all_;
    }
    return problem_config;
}

/******************************************************************************/
/**
 * @brief The problem's own adaption configuration: what the content creator's
 * getAdaptionConfig() builds for the population's genome. A program that loads its problem as a
 * module (or registers a GIndividualFactory) thus runs with the problem's configuration without
 * a line of its own.
 *
 * @return The problem's configuration, or null (no content creator, no such hook, no individuals)
 */
std::shared_ptr<OA::GAdaptionConfigBase> GOptimizer::problemAdaptionConfig_() const {
    auto const factory = std::dynamic_pointer_cast<Genome::GGenomeFactory>(content_creator_ptr_);
    if(not factory or this->empty()) {
        return {};
    }
    return factory->getAdaptionConfig(*this->front());
}

/******************************************************************************/
/**
 * @brief The provider of a mnemonic from the global algorithm store.
 *
 * @param mnemonic The mnemonic of the algorithm (e.g. "ea")
 * @return The provider; an unknown mnemonic throws
 */
std::shared_ptr<Gem::Common::GProviderT<GOABase>>
GOptimizer::provider_(std::string const &mnemonic) {
    std::shared_ptr<Gem::Common::GProviderT<GOABase>> p;
    if(not oaFactoryStore()->get(mnemonic, p)) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "Got invalid algorithm mnemonic \"" << mnemonic << "\"." << '\n'
            << availableAlgorithms()
        );
    }
    return p;
}

/******************************************************************************/
/**
 * @brief Refuses an adaption configuration registered for a mnemonic that no available algorithm
 * has (a misspelling would never be used). One for an algorithm outside the chain is allowed.
 */
void GOptimizer::checkAdaptionConfigMnemonics_() const {
    for(auto const &mnemonic : adaption_config_registry_ | std::views::keys) {
        if(std::shared_ptr<Gem::Common::GProviderT<GOABase>> p;
           not oaFactoryStore()->get(mnemonic, p)) {
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer()
                << "An adaption configuration was registered with registerAdaptionConfig() for "
                   "the algorithm \""
                << mnemonic << "\", which no algorithm has." << '\n'
                << availableAlgorithms()
            );
        }
    }
}

/******************************************************************************/
/**
 * @brief Sorts the collected individuals by their (min-only transformed) fitness, best first, for a
 * caller that iterates over them after the run.
 */
void GOptimizer::sortIndividualsByFitness() {
    std::ranges::sort(this->begin(), this->end(), std::ranges::less{}, [](const auto &ind_ptr) {
        return minOnly_transformed_fitness(*ind_ptr);
    });
}

/******************************************************************************/
/**
 * @brief The bests of the whole run, best first, as the algorithms of the chain recorded them in
 * their global archives.
 *
 * With copy_best_individuals_only the bests of each algorithm went on into the next one and, before
 * its first iteration, into its archive (GOptimizationAlgorithmBase::addCleanStoredBests()): the last
 * algorithm's archive holds the bests of the whole chain. Otherwise each archive holds what its own
 * algorithm found, and they are merged. Either way as many are returned as the last archive holds.
 *
 * @return Copies of the best individuals of the run, best first
 */
std::vector<std::unique_ptr<Genome::GGenome>> GOptimizer::bestsOfRun_() const {
    auto last_bests = this->lastAlgorithm_().getBestGlobalIndividuals<Genome::GGenome>();
    if(not copy_best_individuals_only_) {
        Genome::GGenomeFixedSizePriorityQueue bests(last_bests.size());
        bests.add(std::move(last_bests), false);
        for(auto const &alg_ptr : algorithms_cnt_ | std::views::take(algorithms_cnt_.size() - 1)) {
            bests.add(alg_ptr->getBestGlobalIndividuals<Genome::GGenome>(), false);
        }
        last_bests = bests.cloneToVector();
    }

    for(auto const &[pos, ind_ptr] : last_bests | std::views::enumerate) {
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
 * @brief The last algorithm of the chain, once the chain has run.
 *
 * @return The algorithm that ran last
 */
GOABase const &GOptimizer::lastAlgorithm_() const {
    Gem::Common::checkThat(
        total_iterations_ > 0,
        "No optimization has run yet: optimize() comes first"
    );
    return *algorithms_cnt_.back();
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
 * @brief Retrieves the best individual of the last iteration of the chain's last algorithm.
 *
 * @return A copy of the best individual of the last iteration
 */
std::unique_ptr<Genome::GGenome> GOptimizer::getBestIterationIndividual_() const {
    return this->lastAlgorithm_().getBestIterationIndividual<Genome::GGenome>();
}

/******************************************************************************/
/**
 * @brief Retrieves the best individuals of the last iteration of the chain's last algorithm.
 *
 * @return Copies of the best individuals of the last iteration, best first
 */
std::vector<std::unique_ptr<Genome::GGenome>> GOptimizer::getBestIterationIndividuals_() const {
    return this->lastAlgorithm_().getBestIterationIndividuals<Genome::GGenome>();
}

/******************************************************************************/
/**
 * @brief Satisfies a requirement of GOptimizerIT (no-op for the algorithm combiner).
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
    return {"Algorithm Combiner"};
}

/******************************************************************************/
/**
 * @brief Resolves a list of algorithm mnemonics against oaFactoryStore() and appends the produced algorithms.
 *
 * @param mnemonics The ordered algorithm mnemonics to instantiate and append to the chain
 */
void GOptimizer::resolveAlgorithmChain_(std::vector<std::string> const &mnemonics) {
    for(const auto &alg_str : mnemonics) {
        algorithms_cnt_.push_back(provider_(alg_str)->provide());
    }
}

/******************************************************************************/
/**
 * @brief Makes the chain of -a the chain of the run.
 *
 * -a names the whole chain: an algorithm added in code (by mnemonic or as an object), the
 * mnemonics of setAlgorithmChain() and the default algorithm are dropped, and a log line names
 * them. Individuals an added algorithm object carried were moved to this object when it was added
 * and stay.
 */
void GOptimizer::takeCommandLineChain_() {
    const auto as_text = [](GAlgorithmEntry const &e) {
        return e.settings_file.empty() ? e.mnemonic
                                       : e.mnemonic + "(" + e.settings_file.string() + ")";
    };
    std::vector<std::string> replaced;
    for(auto const &alg : algorithms_cnt_) {
        replaced.push_back(alg->getAlgorithmMnemonic());
    }
    replaced.insert(
        replaced.end(),
        programmatic_algorithm_mnemonics_.begin(),
        programmatic_algorithm_mnemonics_.end()
    );
    if(default_algorithm_) {
        replaced.push_back("the default algorithm " + default_algorithm_->getAlgorithmMnemonic());
    }
    if(not replaced.empty()) {
        GEM_LOGGER << "-a names the chain of this run ("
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
        if(entry.settings_file.empty()) {
            this->addAlgorithm(entry.mnemonic);
        }
        else {
            this->addAlgorithm(entry.mnemonic, entry.settings_file);
        }
    }
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva */
