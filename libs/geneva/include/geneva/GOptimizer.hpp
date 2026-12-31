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
#include <cstddef>
#include <cstdint>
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
#include "common/GHmsDuration.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GProviderT.hpp"
#include "geneva/GGenevaInitializer.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/interface/GOptimizerIT.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "hap/GRandomFactory.hpp"
#include "hap/GRandomT.hpp"

namespace Gem::Geneva {

/******************************************************************************/
// Default values for the variables used by the optimizer

/******************************************************************************/
/**
 * @brief An algorithm of a chain that ended early, or that evaluated nothing at all
 * (GOptimizer::earlyEnds())
 */
struct GEarlyEnd {
    std::string algorithm;   ///< The mnemonic of the algorithm
    std::size_t position{0}; ///< Its position in the chain (from 0)
    std::uint32_t iteration{
        0
    }; ///< The iteration in which it ended (one past its last complete one)
    /**
     * Why, in the words of the outcome of its submission; if it evaluated nothing at all, also
     * that and what the chain went on with
     */
    std::string reason;
};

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
 * algorithms, a default algorithm, a content creator and seeds, monitors)
 * and then calls optimize(). The add and register calls therefore have no remove or unregister
 * counterpart on purpose; a run that needs another set-up builds another GOptimizer.
 *
 * Threads: GOptimizer is not thread-safe. While optimize() runs, only the thread that called it uses the
 * GOptimizer and its algorithms, although the individuals are evaluated in other threads. Results are read
 * after optimize() has returned, or during the run by a monitor, which is called in that thread.
 *
 * GOptimizer is no container of individuals. It holds individuals only for the run: the seeds
 * before it (push_back()), what one algorithm of the chain hands on to the next (the content of its
 * archive of best individuals), and the last algorithm's bests after it. The results of a run are
 * read with getBestGlobalIndividual(s)() and the other getBest...() calls; size(), empty() and
 * clear() say what it holds and drop it.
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
     * @brief The driver of a program on the launcher: the algorithms of -a or the key optimization_algorithms
     * (given, they replace every algorithm set in code, see optimize()), the checkpoint of
     * --checkpoint, the files of --start_individual and --best_individual, the individual a module
     * contributed (it claims the one content-creator slot) and, with the key record_best_fitness,
     * a GFitnessMonitor
     * @param description Geneva's description, after the launcher's parse
     */
    explicit GOptimizer(const GOptimizationDescription &description);
    /** @brief Deleted copy constructor */
    GOptimizer(GOptimizer const &) = delete;
    /** @brief The (defaulted) destructor; virtual, as GOptimizer has virtual functions */
    virtual ~GOptimizer() = default;

    /**
     * @brief Adds a seed: an individual that stands first and unchanged in the start population
     * of the run (registerContentCreator() says how the rest is filled). GOptimizer owns it from then
     * on; a null pointer is refused. The run works on copies, so a seed holds no result: results come
     * from getBestGlobalIndividual(s)(). One individual for several runs: push_back(p->clone()).
     * All start individuals, those of a content creator included, are of one class and layout
     * (parameters, groups and bounds); a run with others is refused before its first evaluation.
     * An algorithm with a population evaluates as many seeds as it holds, one that searches from points
     * as many as it has points (its startIndividualsUsed()); a warning says how many of more are used.
     * A seed that is due is evaluated in the first
     * iteration; one evaluated with process() (or process(results), with its known raw results)
     * keeps its result and is not evaluated again. One marked processed with results that have not
     * been through the evaluation policy (markAsProcessedWith()) is refused when the run starts.
     * @param seed The individual
     */
    void push_back(std::unique_ptr<Genome::GGenome> seed);
    /**
     * @brief @return The number of individuals GOptimizer holds: the seeds before a run, the last
     * algorithm's bests after it (none when a stop request ended the run before anything was
     * evaluated; what the last algorithm was given if it evaluated nothing). Not the number of
     * results: those come from getBestGlobalIndividuals().
     */
    [[nodiscard]] std::size_t size() const noexcept;
    /** @brief @return Whether GOptimizer holds no individual (see size()) */
    [[nodiscard]] bool empty() const noexcept;
    /** @brief Drops the individuals GOptimizer holds (see size()), the seeds of a run among them */
    void clear() noexcept;

    /**
     * @brief The algorithms of the last run's chain that ended early, in the order of the chain:
     * each handed its bests on (to the next algorithm, or as the result) instead of running to its
     * halt criteria. An algorithm that a halt criterion ended within an iteration (max_duration,
     * the time limit of the whole run, the termination file; not a stop request) before it
     * evaluated anything is among them. After one that evaluated nothing the chain went on with the
     * individuals it was given. The run's final report names them as well.
     * @return The early ends; empty if every algorithm ran to its end
     */
    [[nodiscard]] const std::vector<GEarlyEnd> &earlyEnds() const noexcept {
        return early_ends_;
    }

    /**
     * @brief Why the last run ended: the halt of the last algorithm that ran
     * (GOptimizationAlgorithmBase::lastHalt()); after one with the action END_RUN the algorithms
     * behind it did not run. Each algorithm of getRegisteredAlgorithms() has its own, also one that
     * the limit on the evaluations of the whole run passed over
     * @return The halt; not set if that algorithm ended early (earlyEnds())
     */
    [[nodiscard]] const std::optional<OA::Halt> &lastHalt() const;

    /**
     * @brief Allows to add an optimization algorithm to the chain. An algorithm object that carries
     * individuals is refused: the problem is given to GOptimizer (push_back(), a content creator).
     *
     * The object is shared: a program keeps it to read from it what only this algorithm knows (e.g.
     * the errors of an error estimate), after optimize() has returned. While optimize() runs, only its
     * thread uses the algorithm. One algorithm object is not used in two runs at the same time. After
     * the run, also one that ended with an exception, it holds no individuals, and the monitors
     * registered with it are those the program registered.
     */
    void addAlgorithm(const std::shared_ptr<OA::GOptimizationAlgorithmBase> &alg);
    /**
     * @brief Allows to add an optimization algorithm through its mnemonic.
     */
    void addAlgorithm(std::string const &mn);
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
    [[nodiscard]] std::size_t nAlgorithms() const;

    /**
     * @brief Allows to register a content creator (a factory producing the individuals to be
     * optimized). Individuals given with push_back() are seeds: they stand first and unchanged in
     * the start population, and the content creator fills the rest of it. Without a content
     * creator the first algorithm fills its population from the seeds.
     */
    void
    registerContentCreator(const std::shared_ptr<Gem::Common::GFactoryT<Genome::GGenome>> &cc_ptr);

    /**
     * @brief @return The registered content-creator factory (compiled-in or loaded from a module), or
     *  nullptr if none; GOptimizer keeps it, so the pointer is valid as long as GOptimizer is. A generic
     *  optimizer program uses it to learn whether a problem was loaded at all.
     */
    [[nodiscard]] Gem::Common::GFactoryT<Genome::GGenome> *contentCreator() const noexcept {
        return content_creator_ptr_.get();
    }

    /***************************************************************************/
    /**
     * @brief Allows to register a default algorithm via a shared pointer (one that carries
     * individuals is refused, as by addAlgorithm()). The object is shared, as there: if the
     * default runs, this object runs, and a program reads its results and its monitors.
     */
    void registerDefaultAlgorithm(
        const std::shared_ptr<OA::GOptimizationAlgorithmBase> &default_algorithm
    );
    /**
     * @brief Allows to register a default algorithm via its mnemonic.
     */
    void registerDefaultAlgorithm(std::string const &mn);

    /**
     * @brief Allows to register a pluggable optimization monitor. The object is shared: every
     * algorithm of the chain calls this one, in the thread of optimize(), and a program reads what it
     * recorded after optimize() has returned. One monitor object is not used in two runs at the same
     * time.
     */
    void registerMonitor(const std::shared_ptr<OA::GMonitorBase> &pluggable_om);
    /** @brief Allows to reset the local pluggable optimization monitors */
    void resetMonitors();

    /**
     * @brief Allows to check whether pluggable optimization monitors were registered.
     */
    [[nodiscard]] bool hasMonitors() const;

    /**
     * @brief Limits the evaluations of the whole run, through all algorithms of the chain. As with
     * the setting max_evaluations of an algorithm an iteration that could exceed the limit is not
     * begun, and the narrower of the two limits counts. The algorithm then ends
     * ("max_run_evaluations"). One behind it whose first iteration does not fit is passed over,
     * which the log says, and a later one that needs fewer may still run. Once the evaluations are
     * used up, the run ends, in order and with its result. A limit without room for the first
     * iteration of a new run is refused.
     *
     * A run resumed from a checkpoint counts what it used before. An iteration that a halt broke
     * off counts with all the evaluations it requested; a checkpoint does not count them, as a
     * resumed run evaluates them again. An algorithm that cannot say what its next iteration needs
     * (errors in the mode MINOS) may exceed the limit.
     *
     * The limit is taken from the option --max_run_evaluations or the key max_run_evaluations; one
     * set here replaces it. It waits for min_iterations and min_duration of the running algorithm.
     * @param max_run_evaluations The number of evaluations (0: no limit)
     */
    void setMaxRunEvaluations(std::uint64_t max_run_evaluations);
    /** @brief The limit on the evaluations of the whole run @return Their number; 0: no limit */
    [[nodiscard]] std::uint64_t maxRunEvaluations() const noexcept;
    /**
     * @brief Limits the time of the whole run, through all algorithms of the chain. As the setting
     * max_duration of an algorithm it also ends the wait for the evaluations of an iteration. The
     * run then ends in order, with its result (lastHalt(): "max_run_duration"). A job that resumes
     * a run from a checkpoint has the whole time again. The meta-optimization runs whole
     * optimizations in this process, for which it waits; it does not begin an iteration that would
     * end too late by its estimate. Otherwise as setMaxRunEvaluations(), with the option
     * --max_run_duration and the key max_run_duration.
     * @param max_run_duration The time (0: no limit); a negative one is refused
     */
    void setMaxRunDuration(Gem::Common::GHmsDuration max_run_duration);
    /** @brief The time limit of the whole run @return It; 0: no limit */
    [[nodiscard]] Gem::Common::GHmsDuration maxRunDuration() const noexcept;

    /**
     * @brief Registers a halt criterion for the whole run: every algorithm of the chain asks it,
     * behind its own criteria and by their rules
     * (GOptimizationAlgorithmBase::registerHaltCriterion()). It is the same object in all of them
     * and is told once of the start of the run, so a counter in it goes on through the chain. A
     * halt with the action END_ALGORITHM hands over to the next algorithm, one with END_RUN ends
     * the run in order, with its result.
     *
     * One made for a type of algorithm (OA::GHaltCriterionT), or a combination with such a part, is
     * asked only in the algorithms of the chain it fits; if there is none, the run begins with a
     * warning. Here, unlike at an algorithm object, it stays when -a or the key
     * optimization_algorithms replaces the algorithms of the program.
     * @param criterion The criterion; an empty pointer is refused
     */
    void registerHaltCriterion(const std::shared_ptr<OA::GHaltCriterion> &criterion);
    /** @brief Removes the halt criteria registered here; those of the algorithms stay */
    void resetHaltCriteria();
    /** @brief Whether halt criteria were registered here @return true if there is at least one */
    [[nodiscard]] bool hasHaltCriteria() const;

    /**
     * @brief Retrieves the algorithms that were registered with this class: the objects themselves,
     * for reading their results after optimize() has returned (see addAlgorithm()).
     */
    [[nodiscard]] std::vector<std::shared_ptr<OA::GOptimizationAlgorithmBase>>
    getRegisteredAlgorithms();

private:
    /***************************************************************************/

    /**
     * @brief Where the single optimization problem (individual) came from, so the one-individual-per-
     * process rule can name the incumbent when a second registration is refused.
     */
    enum class IndividualSource {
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
        IndividualSource source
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
     * @brief Retrieves the best individual of the last iteration of the last algorithm that ran.
     */
    [[nodiscard]] std::unique_ptr<Genome::GGenome> getBestIterationIndividual_() const final;
    /**
     * @brief Retrieves the best individuals of the last iteration of the last algorithm that ran.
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
    GOptimizer &optimize_() final;

    /**
     * @brief --update_configs pass: with GParserBuilder in update-in-place mode, produce one object from
     * each registered algorithm factory and one individual from the content creator, so every algorithm
     * config and the individual config is parsed and rewritten in canonical form (GOptimizer.json
     * and the consumers' files were already refreshed by the launcher). Runs no optimization;
     * optimize_() ends the process after it.
     */
    void refreshAllConfigs_();

    // --- optimize_ sub-steps (decomposition) ---
    /**
     * @brief Refuses a file of --best_individual that cannot be written, and removes one an earlier
     * run left, unless the run starts from it
     */
    void prepareBestIndividualFile_() const;
    /** @brief Adds the Geneva default algorithm if none have been registered */
    void ensureAlgorithmPresent();
    /**
     * @brief Loads a checkpoint, or the start individual (--start_individual), or fills the
     * population from the content creator.
     */
    std::uint32_t prepareInitialPopulation();
    /** @brief An individual of the program's problem, from a seed or the content creator, if it has either */
    [[nodiscard]] std::unique_ptr<Genome::GGenome> referenceIndividual_() const;
    /** @brief Throws if the loaded checkpoint holds individuals of another class or layout */
    void refuseCheckpointOfAnotherProblem_();
    /** @brief Throws if a configured checkpoint file does not fit the first algorithm in the chain. */
    void validateCheckpointFitsFirstAlgorithm() const;
    /**
     * @brief Fills the population after the seeds (push_back()) from the content creator; throws
     * if neither seeds nor a content creator are available.
     */
    void fillPopulationFromContentCreator();
    /** @brief Warns of start individuals the first algorithm does not use */
    void warnOfUnusedSeeds_() const;
    /** @brief Throws if the class of the first individual is not registered for checkpoints and the network. */
    void checkIndividualRegistered() const;
    /** @brief Throws if the first individual has no parameters: there is nothing to optimize */
    void checkIndividualHasParameters() const;
    /**
     * @brief Runs the registered algorithms in sequence, threading the individuals between them.
     */
    void runAlgorithmChain(std::uint32_t first_algorithm_offset);
    /** @brief Gives an algorithm the individuals, monitors and criteria of the chain and its place */
    void joinChain_(
        OA::GOptimizationAlgorithmBase &alg,
        OA::GOptimizationAlgorithmBase::ChainPlace &place
    );
    /**
     * @brief Refuses a halt criterion with two places in the chain, and starts those of the whole
     * run
     */
    void startHaltCriteria_() const;
    /** @brief Warns of a halt criterion that no algorithm of the chain fits */
    void warnIfNeverAsked_(OA::GHaltCriterion const &criterion) const;
    /**
     * @brief Clears what the algorithms of the chain and this object say about the end of an
     * earlier run
     */
    void forgetLastEnds_();
    /**
     * @brief Whether the limits of the whole run left an algorithm no iteration, so that it did not
     * run
     */
    [[nodiscard]] static bool
    leftOut_(OA::GOptimizationAlgorithmBase const &alg, std::size_t position);
    /** @brief Whether an algorithm that has ended ends the whole run, which the log then says */
    [[nodiscard]] bool
    endsRun_(OA::GOptimizationAlgorithmBase const &alg, std::size_t position) const;
    /**
     * @brief Makes what an ended algorithm of the chain hands on the individuals of the run, and
     * records an early end
     */
    void takeOver_(
        OA::GOptimizationAlgorithmBase const &alg,
        std::size_t position,
        bool stopped_unevaluated
    );
    /**
     * @brief The bests of the whole run, best first, from the archive of the last algorithm that
     * ran
     */
    [[nodiscard]] std::vector<std::unique_ptr<Genome::GGenome>> bestsOfRun_() const;
    /** @brief The last algorithm of the chain that ran; throws if none has */
    [[nodiscard]] OA::GOptimizationAlgorithmBase const &lastAlgorithm_() const;

    /** @brief Refuses an algorithm object that carries individuals (they belong to GOptimizer) */
    static void refuseIndividualsIn_(OA::GOptimizationAlgorithmBase const &alg);
    /** @brief Refuses a post-processor named for an algorithm of the chain that cannot work with it */
    void refuseNamedPostProcessors_() const;
    /** @brief The provider of a mnemonic from oaFactoryStore(); an unknown mnemonic throws */
    static std::shared_ptr<Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase>>
    provider_(std::string const &mnemonic);
    /**
     * @brief Makes the chain of -a (or the key optimization_algorithms) the chain of the run: the algorithms
     * set in code (added, the default algorithm) are dropped with a log line that names them, and
     * each entry is added as addAlgorithm(mnemonic, files) adds it
     */
    void takeCommandLineChain_();
    /***************************************************************************/
    // Initialization code for the Geneva library
    GGenevaInitializer gi_;

    /**
     * @brief The individuals of the run: the seeds before it, the hand-over between the
     * algorithms of the chain, the last algorithm's bests after it (see size())
     */
    std::vector<std::unique_ptr<Genome::GGenome>> seeds_;
    /// How many of them the last run left here: its bests, which nobody gave for the next run
    std::size_t n_left_by_run_ = 0;

    /// transient: the algorithms of the last run's chain that ended early (earlyEnds())
    std::vector<GEarlyEnd> early_ends_;

    //---------------------------------------------------------------------------
    // Internal parameters
    std::uint32_t total_iterations_ =
        0; ///< The iterations of the chain so far: the chain offset of the next algorithm, and getIteration_()
    //---------------------------------------------------------------------------
    // Name and path of a checkpoint file, if supplied by the user
    std::optional<std::filesystem::path> cp_file_;
    /// The file of an individual the run starts from (--start_individual), if one is named
    std::optional<std::filesystem::path> start_individual_file_;
    /// The file the best individual is written to at the end of the run (--best_individual)
    std::optional<std::filesystem::path> best_individual_file_;
    std::uint64_t max_run_evaluations_ = 0; ///< The most evaluations of the whole run (0: no limit)
    Gem::Common::GHmsDuration max_run_duration_{}; ///< The time limit of the whole run (0: none)

    //---------------------------------------------------------------------------
    // The list of "chained" optimization algorithms
    std::vector<std::shared_ptr<OA::GOptimizationAlgorithmBase>> algorithms_cnt_;
    // The default algorithm (if any)
    std::shared_ptr<OA::GOptimizationAlgorithmBase> default_algorithm_;
    // Holds an object capable of producing objects of the desired type
    std::shared_ptr<Gem::Common::GFactoryT<Genome::GGenome>> content_creator_ptr_;
    // Where content_creator_ptr_ came from (enforces one-individual-per-process, see claimContentCreator_)
    IndividualSource content_creator_source_ = IndividualSource::NONE;
    // A user-defined means for information retrieval. Shared ownership is deliberate: on
    // hand-over, every algorithm of a chain registers the SAME monitor object rather than a
    // clone of it, so a monitor accumulates across the whole chain (which is what a progress
    // plotter wants). GOptimizer and each algorithm are therefore co-owners for the run's duration.
    std::vector<std::shared_ptr<OA::GMonitorBase>> pluggable_monitors_cnt_;
    /// The halt criteria of the whole run (registerHaltCriterion())
    std::vector<std::shared_ptr<OA::GHaltCriterion>> halt_criteria_;
    /**
     * How many algorithms of the chain the last run started: all, or those up to a halt with
     * END_RUN
     */
    std::size_t n_algorithms_run_ = 0;

    //---------------------------------------------------------------------------
    /** @brief Whether the chain of -a or the key optimization_algorithms was taken (at the first optimize()) */
    bool chain_resolved_ = false;
    /**
     * @brief The chain of the description (-a, else the key optimization_algorithms); given, it replaces every
     * algorithm set in code
     */
    std::vector<GAlgorithmEntry> cl_algorithms_;
    /** @brief Where cl_algorithms_ was given ("-a" or "the key optimization_algorithms"), for the log line */
    std::string cl_algorithms_source_;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva */
