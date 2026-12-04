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
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

// Geneva headers go here
#include "common/GCommonEnums.hpp"
#include "common/GExceptions.hpp"
#include "common/GFactoryT.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GProviderT.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GenevaInitializer.hpp"
#include "geneva/Interface/GOptimizerIT.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "hap/GRandomFactory.hpp"
#include "hap/GRandomT.hpp"

namespace Gem::Geneva {

/******************************************************************************/
// Default values for the variables used by the optimizer
constexpr bool GOPTIMIZER_DEF_COPYBESTINDIVIDUALSONLY = true;

/******************************************************************************/
/** Syntactic sugar -- make the code easier to read */
using GOABase = OA::GOptimizationAlgorithmBase;

/******************************************************************************/
/**
 * The optimization driver: it chains a number of optimization algorithms so that a given set of
 * individuals can be optimized using more than one algorithm in sequence. It knows nothing of the
 * command line, of consumers or of the role of a process: courtier's launcher owns those, and
 * every algorithm submits to the one process consumer the launcher established (Invariant 5). A
 * program builds GOptimizer on the submitter from Geneva's description (runOptimization(), or
 * GOptimizer(const GOptimizationDescription &) inside the launcher's producing function);
 * GOptimizer() serves code that only chains algorithms.
 *
 * A GOptimizer is built once per run: a program adds and registers what the run needs (the
 * algorithms, a default algorithm, a content creator and seeds, adaption configurations, monitors)
 * and then calls optimize(). The add and register calls therefore have no remove or unregister
 * counterpart on purpose; a run that needs another set-up builds another GOptimizer.
 *
 * GOptimizer is no container of individuals. It holds individuals only for the run: the seeds
 * before it (push_back()), the hand-over from one algorithm of the chain to the next, and the last
 * algorithm's individuals after it. The results of a run are read with getBestGlobalIndividual(s)()
 * and the other getBest...() calls; size(), empty() and clear() say what it holds and drop it.
 */
class GOptimizer // NOLINT(cppcoreguidelines-special-member-functions)
  : public Interface::GOptimizerIT<GOptimizer> {
public:
    /**
     * @brief A driver that only chains algorithms: the defaults of the configuration file, no
     * algorithms from the command line, no checkpoint, no loaded individual
     */
    GOptimizer();
    /**
     * @brief The driver of a program on the launcher: the algorithms of -a or the key algorithms
     * (given, they replace every algorithm set in code, see optimize()), the checkpoint of
     * --cp_file, the key copy_best_individuals_only, the individual a module contributed (it
     * claims the one content-creator slot) and, with the key record_best_fitness, a
     * GFitnessMonitor
     * @param description Geneva's description, after the launcher's parse
     */
    explicit GOptimizer(const GOptimizationDescription &description);
    /** @brief Deleted copy constructor */
    GOptimizer(GOptimizer const &) = delete;
    /** @brief The (defaulted) destructor; virtual, as GOptimizer has virtual functions */
    virtual ~GOptimizer() = default;

    /**
     * @brief Adds a seed: an individual that stands first and unchanged in the start population
     * of the run (registerContentCreator() says how the rest is filled). The individual is shared,
     * not copied; a null pointer is refused. A seed that is due is evaluated in the first
     * iteration; one evaluated with process() (or process(results), with its known raw results)
     * keeps its result and is not evaluated again. One marked processed with results that have not
     * been through the evaluation policy (markAsProcessedWith()) is refused when the run starts.
     * @param seed The individual
     */
    void push_back(std::shared_ptr<Genome::GGenome> seed);
    /**
     * @brief @return The number of individuals GOptimizer holds: the seeds before a run, the last
     * algorithm's individuals after it (none when a stop request ended the run before anything
     * was evaluated). Not the number of results: those come from getBestGlobalIndividuals().
     */
    [[nodiscard]] std::size_t size() const noexcept;
    /** @brief @return Whether GOptimizer holds no individual (see size()) */
    [[nodiscard]] bool empty() const noexcept;
    /** @brief Drops the individuals GOptimizer holds (see size()), the seeds of a run among them */
    void clear() noexcept;

    /**
     * @brief Specifies whether only the best individuals of an algorithm go on to the next algorithm
     * of the chain (the default), or its whole last population. The results of
     * getBestGlobalIndividual(s)() are the bests of the whole run either way.
     */
    //! [coding-naming-example#2]
    void setCopyBestIndividualsOnly(bool copy_best_individuals_only);
    //! [coding-naming-example#2]
    /**
     * @brief Checks whether only the best individuals are copied.
     */
    //! [coding-naming-example#1]
    [[nodiscard]] bool onlyBestIndividualsAreCopied() const;
    //! [coding-naming-example#1]

    /**
     * @brief Allows to add an optimization algorithm to the chain. An algorithm object that carries
     * individuals is refused: the problem is given to GOptimizer (push_back(), a content creator).
     */
    void addAlgorithm(const std::shared_ptr<GOABase> &alg);
    /**
     * @brief Allows to add an optimization algorithm through its mnemonic.
     */
    void addAlgorithm(std::string const &mn);
    /**
     * @brief Adds an algorithm through its mnemonic, with an adaption configuration of its own (it
     * wins over every configuration registered with registerAdaptionConfig())
     */
    void addAlgorithm(std::string const &mnemonic, std::shared_ptr<OA::GAdaptionConfig> adaption);
    /**
     * @brief Adds an algorithm through its mnemonic, with its settings from @p settings_file
     * (written with the defaults if absent, read if present) and optionally an adaption
     * configuration of its own
     */
    void addAlgorithm(
        std::string const &mnemonic,
        std::filesystem::path const &settings_file,
        std::shared_ptr<OA::GAdaptionConfig> adaption = {}
    );
    /**
     * @brief Adds an algorithm through its mnemonic, with files given by name as an entry of -a
     * gives them, e.g. {{"adaption", "./mut.json"}, {"settings", "./ea1.json"}}: only the
     * algorithm's factory knows the names it takes (GOAFactoryT::fileNames()) and refuses others.
     * An absent settings file is written with the defaults; an adaption file must exist.
     */
    void addAlgorithm(std::string const &mnemonic, OA::GAlgorithmFiles const &files);

    /**
     * @brief Retrieves the currently registered number of algorithms.
     */
    [[nodiscard]] std::size_t getNAlgorithms() const;

    /**
     * @brief Allows to register a content creator (a factory producing the individuals to be
     * optimized). Individuals given with push_back() are seeds: they stand first and unchanged in
     * the start population, and the content creator fills the rest of it. Without a content
     * creator the first algorithm fills its population from the seeds.
     */
    void
    registerContentCreator(const std::shared_ptr<Gem::Common::GFactoryT<Genome::GGenome>> &cc_ptr);

    /**
     * @brief @return The registered content-creator factory (compiled-in or loaded from a module), or an
     *  empty pointer if none. A generic optimizer program uses it to learn whether a problem was loaded at
     *  all; the adapting algorithms take the problem's adaption configuration from it by themselves.
     */
    [[nodiscard]] std::shared_ptr<Gem::Common::GFactoryT<Genome::GGenome>>
    getContentCreator() const {
        return content_creator_ptr_;
    }

    /***************************************************************************/
    /**
     * @brief Allows to register a default algorithm via a shared pointer (one that carries
     * individuals is refused, as by addAlgorithm())
     */
    void registerDefaultAlgorithm(const std::shared_ptr<GOABase> &default_algorithm);
    /**
     * @brief Allows to register a default algorithm via its mnemonic.
     */
    void registerDefaultAlgorithm(std::string const &mn);

    /**
     * @brief Allows to register a pluggable optimization monitor.
     */
    void registerMonitor(const std::shared_ptr<OA::GBasePluggableOM> &pluggable_om);
    /** @brief Allows to reset the local pluggable optimization monitors */
    void resetMonitors();

    /**
     * @brief Allows to check whether pluggable optimization monitors were registered.
     */
    [[nodiscard]] bool hasMonitors() const;

    /**
     * @brief Retrieves the algorithms that were registered with this class.
     */
    std::vector<std::shared_ptr<GOABase>> getRegisteredAlgorithms();

    /**
     * @brief Registers an OA-owned adaption configuration for every algorithm with the given
     * mnemonic (e.g. "ea") that runs in the chain without one of its own. Passing a null config
     * clears the entry. See registerAdaptionConfig(config) for the order in which configurations win.
     * optimize() refuses a mnemonic that no available algorithm has.
     */
    void registerAdaptionConfig(
        const std::string &oa_mnemonic,
        std::shared_ptr<OA::GAdaptionConfig> config
    );
    /**
     * @brief Registers an OA-owned adaption configuration for every adapting algorithm of the chain.
     * The most specific configuration wins: one given to the algorithm itself (addAlgorithm(mnemonic,
     * ..., adaption), setAdaptionConfig()), then one registered for its mnemonic, then this one, then
     * the problem's own (the content creator's getAdaptionConfig()); without any, the algorithm
     * derives the default from the genome and logs that it does. Passing a null config clears it.
     */
    void registerAdaptionConfig(std::shared_ptr<OA::GAdaptionConfig> config);

private:
    /***************************************************************************/

    /**
     * @brief Where the single optimization problem (individual) came from, so the one-individual-per-
     * process rule can name the incumbent when a second registration is refused.
     */
    // NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
    enum class individualSource {
        NONE,        ///< no individual provided yet
        COMPILED_IN, ///< registered by user code via registerContentCreator()
        LOADED       ///< loaded at runtime from an individual module (--individual)
    };

    /**
     * @brief Claims the single content-creator slot for the optimization problem, enforcing "exactly one
     * individual per process": a second claim (a compiled-in registration when a module was loaded, or a
     * second module) throws, naming both the incumbent and the newcomer. Shared by
     * registerContentCreator() (COMPILED_IN) and the module load (LOADED).
     */
    void claimContentCreator_(
        const std::shared_ptr<Gem::Common::GFactoryT<Genome::GGenome>> &cc_ptr,
        individualSource source
    );

    // GOptimizerIT NVI hooks: keep these overrides private (do not
    // widen access -- matches OA::GOptimizationAlgorithmBase and the base's NVI contract).
    /**
     * @brief Retrieves the best individual found globally across the whole run.
     */
    [[nodiscard]] std::unique_ptr<Genome::GGenome> getBestGlobalIndividual_() const final;
    /**
     * @brief Retrieves a list of the globally best individuals found.
     */
    [[nodiscard]] std::vector<std::unique_ptr<Genome::GGenome>>
    getBestGlobalIndividuals_() const final;
    /**
     * @brief Retrieves the best individual of the last iteration of the chain's last algorithm.
     */
    [[nodiscard]] std::unique_ptr<Genome::GGenome> getBestIterationIndividual_() const final;
    /**
     * @brief Retrieves the best individuals of the last iteration of the chain's last algorithm.
     */
    [[nodiscard]] std::vector<std::unique_ptr<Genome::GGenome>>
    getBestIterationIndividuals_() const final;

    /**
     * @brief Returns the name of this optimization algorithm.
     */
    [[nodiscard]] std::string getAlgorithmName_() const final;

    /** @brief Satisfies a requirement of GOptimizerIT */
    void evaluatePopulation_() final;

    /**
     * @brief Retrieval of the current iteration.
     */
    [[nodiscard]] uint32_t getIteration_() const final;

    /**
     * @brief Performs the actual optimization cycle.
     */
    GOptimizer &optimize_(std::uint32_t offset) final;

    /**
     * @brief --update_configs pass: with GParserBuilder in update-in-place mode, produce one object from
     * each registered algorithm factory and one individual from the content creator, so every algorithm
     * config and the individual config is parsed and rewritten in canonical form (GOptimizer.json
     * and the consumers' files were already refreshed by the launcher). Runs no optimization;
     * optimize_() ends the process after it.
     */
    void refreshAllConfigs_();

    // --- optimize_ sub-steps (decomposition) ---
    /** @brief Adds the Geneva default algorithm if none have been registered */
    void ensureAlgorithmPresent();
    /**
     * @brief Loads a checkpoint or fills the population from the content creator.
     */
    std::uint32_t prepareInitialPopulation(std::uint32_t offset);
    /** @brief Throws if a configured checkpoint file does not fit the first algorithm in the chain. */
    void validateCheckpointFitsFirstAlgorithm() const;
    /** @brief Loads the configured checkpoint into the first algorithm. */
    void loadFirstAlgorithmCheckpoint();
    /**
     * @brief Fills the population after the seeds (push_back()) from the content creator; throws
     * if neither seeds nor a content creator are available.
     */
    void fillPopulationFromContentCreator();
    /** @brief fillPopulationFromContentCreator() loop: fills up to the population size from the creator. */
    void createIndividualsFromContentCreator();
    /** @brief Throws if the class of the first individual is not registered for checkpoints and the network. */
    void checkIndividualRegistered() const;
    /** @brief Throws if the first individual has no parameters: there is nothing to optimize */
    void checkIndividualHasParameters() const;
    /**
     * @brief Runs the registered algorithms in sequence, threading the individuals between them.
     */
    void runAlgorithmChain(std::uint32_t first_algorithm_offset);
    /** @brief The bests of the whole run, best first, from the archives of the chain's algorithms */
    [[nodiscard]] std::vector<std::unique_ptr<Genome::GGenome>> bestsOfRun_() const;
    /** @brief The last algorithm of the chain; throws if the chain has not run */
    [[nodiscard]] GOABase const &lastAlgorithm_() const;

    /** @brief Refuses an algorithm object that carries individuals (they belong to GOptimizer) */
    static void refuseIndividualsIn_(GOABase const &alg);
    /** @brief The provider of a mnemonic from oaFactoryStore(); an unknown mnemonic throws */
    static std::shared_ptr<Gem::Common::GProviderT<GOABase>> provider_(std::string const &mnemonic);
    /** @brief Refuses an adaption configuration registered for a mnemonic no algorithm has */
    void checkAdaptionConfigMnemonics_() const;
    /**
     * @brief The adaption configuration GOptimizer hands to an algorithm without one of its own,
     * or null (the algorithm then derives the default)
     */
    [[nodiscard]] std::shared_ptr<OA::GAdaptionConfig> adaptionConfigFor_(
        GOABase const &alg,
        std::shared_ptr<OA::GAdaptionConfig> const &problem_config
    ) const;
    /**
     * @brief The problem's own adaption configuration (the content creator's
     * getAdaptionConfig() for the population's genome), or null
     */
    [[nodiscard]] std::shared_ptr<OA::GAdaptionConfig> problemAdaptionConfig_() const;

    /**
     * @brief Makes the chain of -a (or the key algorithms) the chain of the run: the algorithms
     * set in code (added, the default algorithm) are dropped with a log line that names them, and
     * each entry is added as addAlgorithm(mnemonic, files) adds it
     */
    void takeCommandLineChain_();
    /***************************************************************************/
    // Initialization code for the Geneva library
    GenevaInitializer gi_;

    /**
     * @brief The individuals of the run: the seeds before it, the hand-over between the
     * algorithms of the chain, the last algorithm's individuals after it (see size())
     */
    std::vector<std::shared_ptr<Genome::GGenome>> seeds_;

    //---------------------------------------------------------------------------
    // Internal parameters
    std::uint32_t total_iterations_ =
        0; ///< The iterations of the chain so far: the chain offset of the next algorithm, and getIteration_()
    /// Whether only the best individuals of an algorithm are copied to the next one
    //! [coding-naming-example#3]
    bool copy_best_individuals_only_ = GOPTIMIZER_DEF_COPYBESTINDIVIDUALSONLY;
    //! [coding-naming-example#3]
    //---------------------------------------------------------------------------
    // Name and path of a checkpoint file, if supplied by the user
    std::optional<std::string> cp_file_;

    //---------------------------------------------------------------------------
    // The list of "chained" optimization algorithms
    std::vector<std::shared_ptr<GOABase>> algorithms_cnt_;
    // OA-owned adaption configs keyed by algorithm mnemonic ("ea", …). Installed on the matching
    // algorithm before it runs in the chain, unless it holds one of its own; an adapting algorithm
    // that runs without any derives the default from the genome and logs that it does.
    std::map<std::string, std::shared_ptr<OA::GAdaptionConfig>> adaption_config_registry_;
    // The OA-owned adaption config for every adapting algorithm (registerAdaptionConfig(config))
    std::shared_ptr<OA::GAdaptionConfig> adaption_config_for_all_;
    // The default algorithm (if any)
    std::shared_ptr<GOABase> default_algorithm_;
    // A string representation of the default algorithm
    const std::string default_algorithm_str_ = DEFAULTOPTALG; ///< This is the last fall-back
    // Holds an object capable of producing objects of the desired type
    std::shared_ptr<Gem::Common::GFactoryT<Genome::GGenome>> content_creator_ptr_;
    // Where content_creator_ptr_ came from (enforces one-individual-per-process, see claimContentCreator_)
    individualSource content_creator_source_ = individualSource::NONE;
    // A user-defined means for information retrieval. Shared ownership is deliberate: on
    // hand-over, every algorithm of a chain registers the SAME monitor object rather than a
    // clone of it, so a monitor accumulates across the whole chain (which is what a progress
    // plotter wants). GOptimizer and each algorithm are therefore co-owners for the run's duration.
    std::vector<std::shared_ptr<OA::GBasePluggableOM>> pluggable_monitors_cnt_;

    //---------------------------------------------------------------------------
    /** @brief Whether the chain of -a or the key algorithms was taken (at the first optimize()) */
    bool chain_resolved_ = false;
    /**
     * @brief The chain of the description (-a, else the key algorithms); given, it replaces every
     * algorithm set in code
     */
    std::vector<GAlgorithmEntry> cl_algorithms_;
    /** @brief Where cl_algorithms_ was given ("-a" or "the key algorithms"), for the log line */
    std::string cl_algorithms_source_;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva */
