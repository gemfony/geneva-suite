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
#include <array>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <ctime>
#include <functional>
#include <iostream>
#include <limits>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

// Boost header files go here

// Geneva headers go here
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GHmsDuration.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/GSettings.hpp"
#include "common/GStopwatch.hpp" // GTimeLimit, the run's time limit
#include "common/concurrency/GThreadPool.hpp"
#include "courtier/GCourtierEnums.hpp" // SUBMISSION_UUID_TYPE (submitter, late returns)
#include "courtier/GSlotOutcome.hpp"   // GBatchOutcome (workOn's return type)
// --- Submission goes through the one process-wide consumer (GConsumerRegistry): the algorithm is
//     transport-agnostic, it just reads that consumer and calls processBatch(), see workOn ---
#include "courtier/GBaseConsumerT.hpp"
#include "courtier/GConsumerRegistry.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "geneva/GPersonalityTraits.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeFixedSizePriorityQueue.hpp"
#include "geneva/interface/GOptimizerIT.hpp"
#include "geneva/oa/GHalt.hpp"
#include "geneva/oa/GHaltCriterion.hpp"
#include "geneva/oa/GMonitorBase.hpp" // the pluggable-monitor CRTP root (extracted from this header)

namespace Gem::Geneva {
class GOptimizer; // a friend of the algorithm base (checkpointFits(), the population)
} /* namespace Gem::Geneva */

namespace Gem::Geneva::OptimizationAlgorithms {

/// The general default population size
inline constexpr std::size_t DEFAULT_POPULATION_SIZE = 100;

// Re-export the shared numeric enum stream operators (see GCommonEnums.hpp) into
// this namespace, so that argument-dependent lookup finds them for the algorithm-specific enums
// (e.g. the CGD DirectionRule).
using Gem::Common::operator<<;
using Gem::Common::operator>>;

/******************************************************************************/
// GMonitorBase -- the CRTP category root of all pluggable optimization monitors -- lives in
// its own header (geneva/oa/GMonitorBase.hpp, included at the top of this file) so that
// monitor-only consumers do not drag in the large GOptimizationAlgorithmBase definition, and changes
// to the algorithm base do not force the monitor hierarchy to recompile.

// Forward declaration
class GAdaptionConfig;

/******************************************************************************/
/**
 * @brief The settings every optimization algorithm has: its halt criteria, its checkpoints, its
 * reports and the threads of its organizational work. The settings struct of each algorithm derives
 * from it and joins its description (keys()); the algorithm holds the most derived struct and
 * hands it out through GOptimizationAlgorithmBase::settings().
 *
 * The values are the defaults of the configuration file as well (the description registers each
 * member's current value). check() refuses values that do not fit; it never corrects them.
 */
struct GOptimizationAlgorithmSettings {
    /**
     * The number of threads used for parallel organizational work (adaption, recombination, ...);
     * 0 (the default): one per hardware thread assigned to the process. A small problem may run
     * slightly faster with a small fixed number; a lower one suits a host shared with clients or
     * MPI ranks
     */
    std::uint16_t n_adaption_threads = 0;
    std::uint32_t max_iterations = 1000; ///< The maximum number of iterations (0: none)
    /**
     * The minimum number of iterations (0: none). It comes first: until it is reached, only a stop
     * request and the termination file end the run; the maxima of iterations, evaluations and
     * duration, the stall limit and the quality threshold wait for it. An algorithm that has done
     * all its work (HaltKind::WORK_DONE) ends before it
     */
    std::uint32_t min_iterations = 0;
    /// The maximum number of iterations without improvement, after which the run stops (0: none)
    std::uint32_t max_stall_iterations = 20;
    /**
     * The maximum number of evaluations of the run (0: no limit). It ends before an iteration that
     * would exceed it, never within one; a repeated evaluation of an item (max_failed_retries) is
     * not counted. min_iterations and min_duration come first: until both are reached the run goes
     * on, beyond this limit if need be
     */
    std::uint64_t max_evaluations = 0;
    /**
     * A file which, when modified after the start of the algorithm, ends the whole run, later
     * algorithms of a chain included (not set: none)
     */
    std::optional<std::filesystem::path> termination_file;
    /// The number of iterations after which a report is issued (0: none)
    std::uint32_t report_interval = 1;
    /**
     * The number of best individuals recorded: the capacity of the global and of the iteration archive
     * (0: no limit; the global archive then keeps every distinct individual offered to it)
     */
    std::size_t n_record_best_individuals = DEFAULT_N_RECORD_BEST_INDIVIDUALS;
    /**
     * The number of iterations after which a checkpoint is written (-1: at every improvement, 0:
     * never): after every iteration whose number is a multiple of it, iteration 0 included. With
     * checkpoints on, an algorithm whose iteration a halt may drop (one that needs every value, a
     * scan, the two CMA strategies) copies itself before every iteration, so that the final
     * checkpoint holds the state before the dropped one: memory and time of one copy of the
     * algorithm, its population included, per iteration
     */
    std::int32_t checkpoint_interval = 0;
    /// The directory of the checkpoint files, created when the first one is written
    std::filesystem::path checkpoint_directory = "./checkpoints/";
    /// The end of a checkpoint's file name, behind the algorithm, the iteration and the fitness
    std::string checkpoint_base_name = "geneva.cp";
    bool checkpoint_overwrite = true; ///< Whether a new checkpoint file replaces the last one
    /// The format of the checkpoint files
    Gem::Common::SerializationMode checkpoint_format = Gem::Common::SerializationMode::JSON;
    /**
     * A raw fitness at or beyond which the run stops: equal to it or better in the direction of the
     * optimization (not set: none)
     */
    std::optional<double> quality_threshold;
    /**
     * The maximum duration of the run (0: none). min_iterations and min_duration come first: until
     * both are reached the run goes on, beyond this duration if need be
     */
    Gem::Common::GHmsDuration max_duration{};
    /**
     * The minimum duration of the run (0: none). It comes first: until it has passed, only a stop
     * request and the termination file end the run; the maxima of iterations, evaluations and
     * duration, the stall limit and the quality threshold wait for it. It starts anew in every job,
     * so a run resumed at its limits goes on until it has passed. An algorithm that has done all its
     * work (HaltKind::WORK_DONE) ends before it
     */
    Gem::Common::GHmsDuration min_duration{};
    /// Whether the reason for the end of a run is emitted
    bool emit_termination_reason = true;
    /// What happens when the algorithm cannot go on with a submission (HaltAction)
    HaltAction on_unresolved = HaltAction::END_ALGORITHM;
    /**
     * How often the algorithm begins anew from a random start when its search stands still (0:
     * never). All attempts share the limits of the run
     */
    std::uint32_t max_restarts = 0;

protected:
    // The parts of keys(), for a derived struct. They stand before it: their type is deduced

    /**
     * @brief The description of the settings (the keys of the configuration file) without the group
     * restarts, for an algorithm that cannot begin anew
     * @return A tuple of the entries
     */
    // NOLINTNEXTLINE(readability-function-size): a table, one entry per key
    static auto keysWithoutRestarts() {
        using S = GOptimizationAlgorithmSettings;
        using Gem::Common::setting;
        using Gem::Common::settingGroup;
        return std::make_tuple(
            setting(
                "n_adaption_threads",
                &S::n_adaption_threads,
                "0: one per hardware thread assigned to the process. The number of threads\n"
                "used to simultaneously adapt and recombine individuals. A small problem\n"
                "may run slightly faster with a small fixed number; lower it when clients\n"
                "or MPI ranks share the host"
            ),
            setting(
                "max_iterations",
                &S::max_iterations,
                "0: none. The maximum allowed number of iterations"
            ),
            setting(
                "min_iterations",
                &S::min_iterations,
                "0: none. The minimum number of iterations. It comes first: until it is\n"
                "reached, only a stop request and the termination file end the run; the\n"
                "maxima of iterations, evaluations and duration, the stall limit and the\n"
                "quality threshold wait for it. An algorithm that has done all its work (a\n"
                "scan, the error estimation) ends before it"
            ),
            setting(
                "max_stall_iterations",
                &S::max_stall_iterations,
                "0: none. The maximum number of iterations without improvement, after\n"
                "which the run stops. A small limit may end a run before it has found what it\n"
                "could; a large one costs evaluations while nothing improves. Where one\n"
                "evaluation takes minutes or hours, a small limit saves computing time"
            ),
            setting(
                "max_evaluations",
                &S::max_evaluations,
                "0: none. The maximum number of evaluations of the run. It ends\n"
                "after the last iteration that keeps within it; an iteration is never cut.\n"
                "A repeated evaluation of an item (max_failed_retries) is not counted.\n"
                "min_iterations and min_duration come first: until both are reached the\n"
                "run goes on, beyond this limit if need be"
            ),
            setting(
                "termination_file",
                &S::termination_file,
                "null: no such file. The name of a file which, when modified after the\n"
                "start of the algorithm, ends the whole run with the best so far, as a stop\n"
                "request does: later algorithms of a chain do not start (\"touch\" the file\n"
                "to end the run)"
            ),
            setting(
                "report_interval",
                &S::report_interval,
                "0: none. The number of iterations after which a report should be issued"
            ),
            setting(
                "n_record_best_individuals",
                &S::n_record_best_individuals,
                "0: no limit. How many \"best\" individuals are recorded in each iteration.\n"
                "Without a limit the global archive keeps every distinct individual\n"
                "offered to it, in the Pareto modes of the evolutionary algorithm the\n"
                "non-dominated individuals of the whole run. With a limit it keeps the\n"
                "best ones, in the Pareto modes the best of each criterion (with fewer\n"
                "places than criteria those of the first) and an even spread between them."
            ),
            settingGroup(
                "checkpoint",
                setting(
                    "interval",
                    &S::checkpoint_interval,
                    "-1: at every improvement, 0: never. The number of iterations after which\n"
                    "a checkpoint is written: after every iteration whose number is a multiple of\n"
                    "it, iteration 0 included. With checkpoints on, an algorithm that needs every\n"
                    "value (gradient descent, Nelder-Mead), the parameter scan and the two CMA\n"
                    "strategies copy themselves before every iteration, with their population, so\n"
                    "that a halt drops the iteration and the final checkpoint holds the state\n"
                    "before it"
                ),
                setting(
                    "directory",
                    &S::checkpoint_directory,
                    "The directory of the checkpoint files, created when the first one\n"
                    "is written"
                ),
                setting(
                    "base_name",
                    &S::checkpoint_base_name,
                    "The end of a checkpoint's file name, behind the algorithm, the iteration and "
                    "the fitness: checkpoint-<algorithm>-<iteration>-<fitness>-<base_name>"
                ),
                setting(
                    "overwrite",
                    &S::checkpoint_overwrite,
                    "Whether a new checkpoint file replaces the last one"
                ),
                setting(
                    "format",
                    &S::checkpoint_format,
                    "The format of the checkpoint files: BINARY or JSON"
                )
            ),
            setting(
                "quality_threshold",
                &S::quality_threshold,
                "null: no threshold. A raw fitness; the run stops once the best fitness\n"
                "equals it or is better"
            ),
            setting(
                "max_duration",
                &S::max_duration,
                "0: none. The maximum duration of the run, in the format\n"
                "hours:minutes:seconds. min_iterations and min_duration come first: until\n"
                "both are reached the run goes on, beyond this duration if need be"
            ),
            setting(
                "min_duration",
                &S::min_duration,
                "0: none. The minimum duration of the run, in the format\n"
                "hours:minutes:seconds. It comes first: until it has passed, only a stop\n"
                "request and the termination file end the run; the maxima of iterations,\n"
                "evaluations and duration, the stall limit and the quality threshold wait\n"
                "for it. It starts anew in every job, so a run resumed at its limits goes on\n"
                "until it has passed. An algorithm that has done all its work (a scan, the\n"
                "error estimation) ends before it"
            ),
            setting(
                "emit_termination_reason",
                &S::emit_termination_reason,
                "Whether the reason for the termination is emitted (true / false)"
            ),
            setting(
                "on_unresolved",
                &S::on_unresolved,
                "What happens when the algorithm cannot go on with a submission (an evaluation\n"
                "it needs is missing after its retries and copies, or nothing of a submission\n"
                "could be evaluated). Options\n"
                "END_ALGORITHM: the algorithm ends early and hands its best on\n"
                "END_RUN: the run ends with an error that says what was observed"
            )
        );
    }

    /**
     * @brief The entry max_restarts, for the group restarts
     * @return It
     */
    static auto maxRestartsKey() {
        return Gem::Common::setting(
            "max_restarts",
            &GOptimizationAlgorithmSettings::max_restarts,
            "0: none. How often the algorithm begins anew from a random start when its\n"
            "search stands still (max_stall_iterations, or a criterion of its own). There\n"
            "is no restart after a limit, a reached quality or a stop, nor after a\n"
            "criterion that ends the whole run (END_RUN). All attempts share\n"
            "max_iterations, max_evaluations and max_duration: set one of them, and as\n"
            "many restarts (e.g. 9) as may fit; one that does not fit is not begun"
        );
    }

public:
    /**
     * @brief The description of the settings: keysWithoutRestarts() and the group restarts
     * @return A tuple of the entries
     */
    static auto keys() {
        return std::tuple_cat(
            keysWithoutRestarts(),
            std::make_tuple(Gem::Common::settingGroup("restarts", maxRestartsKey()))
        );
    }

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GOptimizationAlgorithmSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }

protected:
    /**
     * @brief Refuses settings that do not fit (it never corrects them). Protected: an algorithm is
     * reached through a base reference, where this check would see only the base's part; the one
     * public check of an algorithm's settings is GOptimizationAlgorithmBase::checkSettings(), which
     * runs the most derived struct's check(). A derived struct's check() calls this one first.
     */
    void check() const;
};

/******************************************************************************/
/**
 * @brief The settings of an algorithm whose population grows with each restart. That is of use where
 * the individuals learn from each other; where they are independent searches (the starting points of a
 * gradient descent), more of them cost as much as further restarts
 */
struct GGrowingPopulationSettings : GOptimizationAlgorithmSettings {
    /// The factor by which the population grows with each restart, at least 1 (1: it stays)
    double population_growth = 2.;

    /**
     * @brief The description of the settings: the base's, with one more entry in the group restarts
     * @return A tuple of the entries
     */
    static auto keys() {
        return std::tuple_cat(
            keysWithoutRestarts(),
            std::make_tuple(
                Gem::Common::settingGroup(
                    "restarts",
                    maxRestartsKey(),
                    Gem::Common::setting(
                        "population_growth",
                        &GGrowingPopulationSettings::population_growth,
                        "The factor by which the population grows with each restart, at least 1.\n"
                        "1: it stays. A larger population finds the better ones of many optima,\n"
                        "but needs more evaluations. It grows to at most 1024 times the first one"
                    )
                )
            )
        );
    }

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GGrowingPopulationSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }

protected:
    /** @brief Refuses settings that do not fit (the base's check() first; protected as it is) */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;
};

/******************************************************************************/
/**
 * @brief How many start individuals a new run of an algorithm uses, and the setting that says so
 * (GOptimizationAlgorithmBase::startIndividualsUsed())
 */
struct GStartIndividualsUsed {
    std::size_t n = 0;   ///< The number; of more, the first ones are used
    std::string setting; ///< The key of the setting that changes it (empty: none does)
};

/******************************************************************************/
/**
 * @brief How GOptimizationAlgorithmBase::resizePopulation_() fills the slots it appends: with clones of
 * the first individual (CLONE), or with such clones randomly initialised (RANDOM)
 */
enum class SlotFill : Gem::Common::ENUMBASETYPE {
    CLONE,
    RANDOM
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class implements basic operations found in iteration-based optimization algorithms.
 * E.g., one might want to stop the optimization after a given number of cycles, or after
 * a given amount of time. The class also defines the interface functions common to these
 * algorithms, such as a general call to "optimize()".
 *
 * The hand-over: a run ends with the population in one form, whatever the algorithm did with it --
 * no individual carries the algorithm's scratch (its personality and its data blocks) or a submission
 * role, and the individuals stand in the order of orderForHandOver(): by fitness, best first. A new run
 * takes the individuals it is given in that form, whether another run or the user supplied them
 * (a run resumed from a checkpoint goes on with the state the checkpoint holds instead); it refuses
 * an empty population and an individual that carries an algorithm's scratch. So an
 * algorithm builds its own structure (parents, simplices, starting points, neighbourhoods) from a
 * set ordered by fitness and assumes no other algorithm's layout; one that needs fewer individuals
 * than it is given keeps the first ones.
 *
 * Threads: an algorithm is not thread-safe. While optimize() runs, only the thread that called it
 * uses the algorithm, although the individuals are evaluated in other threads. Results are read after
 * optimize() has returned, or during the run by a monitor, which is called in that thread. One
 * algorithm object is not used in two runs at the same time. The getters of the bests are no exception,
 * although they return copies (Interface::GOptimizerIT says why).
 */
class GOptimizationAlgorithmBase // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GReflectiveInterfaceBaseT<
        GOptimizationAlgorithmBase,
        Gem::Common::GCommonInterfaceT<GOptimizationAlgorithmBase>>
  , public Interface::GOptimizerIT<GOptimizationAlgorithmBase> {
private:
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    // The test-access point: the unit tests pin the boundaries of the halt criteria and of the stall
    // action on a hand-set run state, and the calls of the run loop; no public function reaches them.
    friend struct GOptimizationAlgorithmBaseTestAccess;
    // GOptimizer asks whether the checkpoint it is to load fits the first algorithm of its chain
    friend class Gem::Geneva::GOptimizer;

    /***************************************************************************/
    /**
     * Single declaration of this class's local data members. This drives the
     * GReflectiveInterfaceBaseT-generated serialize(), load_(), compare_() and name_() from one
     * place. Plain members use makeMember(); the cloneable pointer container
     * pluggable_monitors_cnt_ uses makeCloneableContainerMember() (deep-cloned on load);
     * the atomic halted_ uses makeAtomicMember() (loaded via .store(.load()), compared via
     * its loaded value, serialised through the std::atomic<bool> free serialization).
     *
     * The two members that are NOT plain-and-serialized are expressed through their own
     * descriptor kinds, so the whole class still derives from this one list:
     *  - the population population_ uses makeCloneableContainerMember() (deep-cloned on load,
     *    element-wise compared);
     *  - best_iteration_individuals_pq_ is transient (per iteration) and must never be
     *    persisted, yet two live algorithms are only equal if they agree on it, so it uses
     *    makeTransientMember() (skipped by serialize, copied on load, still compared).
     *
     * The settings are not in this list: the most derived class holds them (settings()) and
     * lists them as one member of its own.
     */
    // The member list is written ONCE, in the static template helper below; the two localMembers_()
    // overloads are trivial forwarders. self_type is deduced as the (const) class type.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeCloneableContainerMember("population_", self.population_),
            Gem::Common::makeMember("iteration_", self.iteration_),
            Gem::Common::makeMember("start_iteration_", self.start_iteration_),
            Gem::Common::makeMember("chain_offset_", self.chain_offset_),
            Gem::Common::makeMember("chain_evaluations_", self.chain_evaluations_),
            Gem::Common::makeMember("n_evaluations_", self.n_evaluations_),
            Gem::Common::makeMember(
                "best_global_individuals_pq_",
                self.best_global_individuals_pq_
            ),
            Gem::Common::makeMember(
                "configured_population_size_",
                self.configured_population_size_
            ),
            Gem::Common::makeMember(
                "best_known_primary_fitness_",
                self.best_known_primary_fitness_
            ),
            Gem::Common::makeMember(
                "best_current_primary_fitness_",
                self.best_current_primary_fitness_
            ),
            Gem::Common::makeMember("stall_counter_", self.stall_counter_),
            Gem::Common::makeMember("attempts_", self.attempts_),
            Gem::Common::makeMember("attempt_number_", self.attempt_number_),
            Gem::Common::makeMember("attempt_start_iteration_", self.attempt_start_iteration_),
            Gem::Common::makeMember("attempt_start_evaluations_", self.attempt_start_evaluations_),
            Gem::Common::makeMember("attempt_best_", self.attempt_best_),
            Gem::Common::makeMember("attempt_growth_", self.attempt_growth_),
            Gem::Common::makeMember("cp_last_", self.cp_last_),
            Gem::Common::makeAtomicMember("halted_", self.halted_),
            Gem::Common::makeCloneableContainerMember(
                "pluggable_monitors_cnt_",
                self.pluggable_monitors_cnt_
            ),
            // Transient per-iteration best set: not persisted, but part of comparable identity (see above).
            Gem::Common::makeTransientMember(
                "best_iteration_individuals_pq_",
                self.best_iteration_individuals_pq_
            )
        );
    }

    /**
     * @brief The settings of the job that runs this algorithm, as references: loadCheckpoint() keeps
     * them across reading a checkpoint.
     *
     * A checkpoint supplies the state of a run -- the population, the iteration counter, the
     * best-so-far records, the stall counter, the worst known valid evaluations, and the search
     * state and search parameters of the derived algorithms. What the job that resumes it is to do
     * with that state comes from that job's own configuration: these halt criteria, checkpoint
     * settings, threads, report interval, termination messages and the submission policy (how
     * slow, missing and failed evaluations are treated depends on where the job runs). Kept from
     * the checkpoint
     * instead, a resumed run could not be given a higher iteration limit, nor write its checkpoints
     * elsewhere. The pluggable optimization monitors belong to the job as well: those registered
     * before the load stay, those of the checkpoint are dropped -- else GOptimizer, which registers
     * the job's monitors after the load, would run each monitor twice.
     *
     * @tparam self_type The (deduced) class type
     * @param self The algorithm
     * @return A tuple of references to the settings
     */
    template <typename self_type>
    auto jobSettings_(this self_type &self) {
        auto &settings = self.settings();
        return std::tie(
            settings.max_iterations,
            settings.min_iterations,
            settings.max_stall_iterations,
            settings.max_evaluations,
            settings.max_duration,
            settings.min_duration,
            settings.quality_threshold,
            settings.termination_file,
            settings.checkpoint_interval,
            settings.checkpoint_base_name,
            settings.checkpoint_directory,
            self.cp_last_,
            settings.checkpoint_overwrite,
            settings.checkpoint_format,
            settings.n_adaption_threads,
            settings.report_interval,
            settings.emit_termination_reason,
            settings.on_unresolved,
            settings.max_restarts,
            self.submissionPolicy_(),
            self.pluggable_monitors_cnt_
        );
    }

    /**
     * @brief Emits the single member list -- which skips the transient best_iteration_individuals_pq_ --
     * and gives that archive the loaded capacity. The stateless GCommonInterfaceT root and the
     * GOptimizerIT interface contribute nothing.
     * @tparam archive_type The archive type used for (de-)serialization
     * @param ar The archive to serialize to / from
     * @param version The (unused) serialization format version
     */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::serializeMembers(ar, this->localMembers_());
        if constexpr(not archive_type::is_saving) {
            // The transient iteration archive is not in the archive: it takes the loaded capacity
            best_iteration_individuals_pq_.setMaxSize(best_global_individuals_pq_.maxSize());
        }
    }

    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceBaseT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GOptimizationAlgorithmBase";

    // The private split-serialization member load(archive_type&, unsigned) below
    // name-hides the public load(const T &) inherited from
    // Gem::Common::GCommonInterfaceT<GOptimizationAlgorithmBase>. Re-expose it so callers (and
    // the standard unit tests) can load one GOptimizationAlgorithmBase from another.
    using Gem::Common::GCommonInterfaceT<GOptimizationAlgorithmBase>::load;

    /**
     * @brief optimize() of the interface: a new run, which starts counting at iteration 0, or, after
     * loadCheckpoint(), the rest of the run the checkpoint holds, which goes on counting after its
     * iteration, as GOptimizer resumes it. A second call on the
     * same object is a new run from the individuals the first one left. Its iterations, evaluations,
     * time, stall counter and bestGlobalFitness() start anew, but the archive of the best individuals
     * carries over: getBestGlobalIndividual() may then be better than bestGlobalFitness(), which is the
     * best value of the new run alone. resetToOptimizationStart() removes the individuals and the
     * archive, so that a run with newly added individuals starts afresh.
     */
    using Interface::GOptimizerIT<GOptimizationAlgorithmBase>::optimize;
    /**
     * @brief Runs the optimization, counting the iterations from an offset: a GOptimizer chain
     * and a run resumed from a checkpoint start past 0.
     */
    GOptimizationAlgorithmBase &optimize(std::uint32_t offset);

    /***************************************************************************/
    // The population. The algorithm holds it; a program gives it its start individuals and reads
    // the results with getBest...(), as from GOptimizer; a monitor reads the individuals of an
    // iteration. The algorithms reach the population through population().

    /**
     * @brief Adds an individual to the population; the algorithm owns it. A null pointer is refused.
     * @param individual The individual
     */
    void push_back(std::unique_ptr<Genome::GGenome> individual);
    /**
     * @brief @return The number of individuals in the population: those given before a run, the
     * algorithm's last population after it. Not the number of results: those come from
     * getBestGlobalIndividuals().
     */
    [[nodiscard]] std::size_t size() const noexcept;
    /** @brief @return Whether the population is empty (see size()) */
    [[nodiscard]] bool empty() const noexcept;
    /** @brief Drops the individuals of the population */
    void clear() noexcept;
    /**
     * @brief The start of the population, read-only: a monitor iterates over the individuals of
     * the iteration (`for(const auto &ind_ptr : *goa)`). The run reorders and replaces them, so a
     * reader keeps no iterator or reference beyond its call.
     * @return An iterator to the first individual
     */
    [[nodiscard]] std::vector<std::unique_ptr<Genome::GGenome>>::const_iterator
    begin() const noexcept {
        return population_.cbegin();
    }
    /** @brief The end of the population, read-only (see begin()) @return The end iterator */
    [[nodiscard]] std::vector<std::unique_ptr<Genome::GGenome>>::const_iterator
    end() const noexcept {
        return population_.cend();
    }

    /**
     * @brief The copy constructor.
     */
    GOptimizationAlgorithmBase(GOptimizationAlgorithmBase const &cp);

    /***************************************************************************/
    // Defaulted functions

    GOptimizationAlgorithmBase() = default;
    ~GOptimizationAlgorithmBase() override = default;

    /***************************************************************************/

    /**
     * @brief The algorithm's command-line mnemonic ("ea", "nm", ...): the key under which its factory
     *  is registered, and what a post-processor's allow-list names.
     * @return The mnemonic of this algorithm
     */
    [[nodiscard]] std::string algorithmMnemonic() const {
        return this->getAlgorithmMnemonic_();
    }

    /**
     * @brief Loads the state of a run from a checkpoint file; the settings of this job
     * (jobSettings_(): halt criteria, checkpoint settings, pluggable monitors, ...) stay as they are.
     * A checkpoint of another algorithm is refused (its type is the file's first field). One
     * written by another version or commit of Geneva is read all the same; if it cannot be read,
     * the message begins with both ("written by Geneva <version> (<commit>), this is ...").
     * The run resumed from it asks its halt criteria before its first iteration: under the limits
     * a run ended by, its final checkpoint leads to no further iteration. optimize() goes on after
     * the checkpoint's iteration.
     */
    void loadCheckpoint(std::filesystem::path const &cp_file);

    /**
     * @brief Writes a checkpoint of this algorithm to a file: its mnemonic first, then the version
     * and the commit of this Geneva, then the algorithm with its population (checkpoint() calls it
     * with the conventional file name).
     */
    void saveCheckpoint(std::filesystem::path const &output_file) const;

    /**
     * @brief The OA-owned adaption configuration in effect for this run, or null. Adapting algorithms
     * (the EA) build it at init() and return it here so telemetry (e.g. the adaptor-property monitor) can
     * read each group's adaptor settings without snapshotting the structure-only genome layout. The base
     * (non-adapting algorithms) returns null.
     *
     * @return The adaption configuration in effect for this run, or nullptr if there is none. The
     *         algorithm owns it and may replace it when the next run starts
     */
    [[nodiscard]] virtual const GAdaptionConfig *adaptionConfig() const {
        return nullptr;
    }

    /***************************************************************************/
    // Read-only visits of the archives of the bests. They serve a reader that only looks at the
    // bests, e.g. a monitor; the copying accessors getBest...Individual(s)() serve a caller that keeps
    // individuals.

    /**
     * @brief Visits the archive of the best individuals of the whole run read-only, best first: the
     * visitor is called with each entry as a `const Genome::GGenome &`, in the order in which
     * getBestGlobalIndividuals() returns its copies. A visitor that returns bool ends the visit by
     * returning false (e.g. one that reads only the best). Nothing is visited when nothing was recorded.
     *
     * The entries are the archive's own individuals, not copies: unlike the copies, they carry this
     * algorithm's scratch (personality traits, adaption state). The visitor reads them only and keeps no
     * reference beyond its call; the next iteration may replace them.
     *
     * @tparam visitor_type A callable taking a `const Genome::GGenome &`, returning void or bool
     * @param visitor The visitor; a lambda captures what it fills by reference
     */
    template <typename visitor_type>
        requires std::invocable<visitor_type &, const Genome::GGenome &>
    void visitBestGlobalIndividuals(visitor_type visitor) const {
        visitArchive_(best_global_individuals_pq_, visitor);
    }

    /**
     * @brief Visits the archive of the best individuals of the current iteration read-only, best first,
     * in the order of getBestIterationIndividuals(); otherwise as visitBestGlobalIndividuals().
     *
     * @tparam visitor_type A callable taking a `const Genome::GGenome &`, returning void or bool
     * @param visitor The visitor; a lambda captures what it fills by reference
     */
    template <typename visitor_type>
        requires std::invocable<visitor_type &, const Genome::GGenome &>
    void visitBestIterationIndividuals(visitor_type visitor) const {
        visitArchive_(best_iteration_individuals_pq_, visitor);
    }

    /**
     * @brief The settings of this algorithm: its most derived settings struct, of which this is
     * the part every algorithm has. A change takes effect at the start of the next run, which
     * checks them (checkSettings()).
     * @return The settings
     */
    [[nodiscard]] virtual GOptimizationAlgorithmSettings &settings() = 0;
    /** @brief The settings of this algorithm (see the non-const overload) @return The settings */
    [[nodiscard]] virtual const GOptimizationAlgorithmSettings &settings() const = 0;
    /**
     * @brief Refuses settings that do not fit: the check() of the most derived settings struct.
     * The factory runs it after reading the configuration file, a run at its start.
     */
    void checkSettings() const;

    /**
     * @brief Checks whether the optimization process has been halted.
     */
    [[nodiscard]] bool halted() const;

    /**
     * @brief The criterion that halted the last run of this algorithm, in the words of the log. It is not part
     * of a checkpoint: a run resumed from one has a reason of its own at its end.
     * @return The reason; not set before the first run, while a run goes on, and if the run ended early
     * (earlyEnd())
     */
    [[nodiscard]] const std::optional<Halt> &lastHalt() const noexcept {
        return last_halt_;
    }

    /**
     * @brief The attempts of the last run of this algorithm that have ended, in their order; lastHalt()
     * is the halt of the last one. A run without restarts (the setting restarts.max_restarts) has one
     * @return They; while a run goes on, those before the running one
     */
    [[nodiscard]] const std::vector<Attempt> &attempts() const noexcept {
        return attempts_;
    }

    /**
     * @brief Why the last run of this algorithm ended early -- a submission, in an iteration or in
     * the work after the last one, that it could not go on with (see the setting on_unresolved) --
     * in the words of the outcome. A halt criterion that ends the wait for evaluations is a halt,
     * not an early end.
     * @return The reason; not set if the run did not end early
     */
    [[nodiscard]] std::optional<std::string> earlyEnd() const {
        return early_end_;
    }

    /**
     * @brief Whether the last run of this algorithm evaluated at least one individual itself; one
     * that arrived evaluated does not count
     * @return true if it did
     */
    [[nodiscard]] bool evaluatedAnything() const noexcept {
        return evaluated_anything_;
    }

    /**
     * @brief Whether a halt criterion (a stop request, the termination file, max_duration, the
     * time limit of the whole run) ended the wait for a submission of the last run while
     * individuals were without a result, and what is known about it: the iteration, and the errors
     * that evaluations had reported before
     * @return The text, or nothing if no submission was broken off that way
     */
    [[nodiscard]] std::optional<std::string> haltedWithinIteration() const {
        return halted_within_;
    }

    /** @brief Resets the class to the state before the optimize call. */
    void resetToOptimizationStart();

    /******************************************************************************/

    /**
     * @brief Checks whether a better solution was found.
     */
    [[nodiscard]] bool progress() const;

    /**
     * @brief Allows to register a pluggable optimization monitor. The object is shared: the algorithm
     * calls this one, in the thread of optimize(), and a program reads what it recorded after
     * optimize() has returned. One monitor object is not used in two runs at the same time.
     */
    void registerMonitor(const std::shared_ptr<GMonitorBase> &pluggable_om);
    /** @brief Allows to reset the local pluggable optimization monitors */
    void resetMonitors();
    /**
     * @brief Allows to check whether pluggable optimization monitors were registered.
     */
    [[nodiscard]] bool hasMonitors() const;

    /**
     * @brief Registers a halt criterion of the program (GHaltCriterion). It is asked in the thread
     * of optimize() after every iteration, and before the first one of a resumed run; what it gives
     * counts once min_iterations and min_duration have passed, or if another criterion ends the
     * algorithm (one of its own that says that all its work is done does not wait for them). The
     * criteria of the settings and of the algorithm come first, then the registered ones in their
     * order, then those of GOptimizer. The halt with the widest action counts, among
     * equal ones the first: END_RUN of a registered criterion is not hidden by a limit reached in
     * the same iteration. An exception of a criterion leaves optimize(), as one of a monitor does.
     *
     * An algorithm refuses a criterion made for another one (GHaltCriterionT).
     *
     * One object has one place: a run refuses to start with one that is registered twice, or
     * registered and a part of a combination.
     *
     * The object is shared, and a program can read from it after optimize() has returned. A run
     * asks the criteria that are registered when it starts; one registered or removed while it goes
     * on counts from the next run on. A checkpoint does not hold the criteria: a program that
     * resumes a run registers them again. A copy of the algorithm gets clones of them; load()
     * leaves them as they are.
     * @param criterion The criterion; an empty pointer is refused
     */
    void registerHaltCriterion(const std::shared_ptr<GHaltCriterion> &criterion);
    /**
     * @brief Removes the registered halt criteria; those of the settings and of the algorithm stay
     */
    void resetHaltCriteria();
    /** @brief Whether halt criteria were registered @return true if there is at least one */
    [[nodiscard]] bool hasHaltCriteria() const;

    /**
     * @brief The configured size of the population: the size the settings of the algorithm ask
     * for (or, for an algorithm whose size follows from the genome, the one its last run had); the
     * current size is size().
     */
    [[nodiscard]] std::size_t configuredPopulationSize() const;

    /**
     * @brief How many of the individuals it is given a new run starts from. An algorithm with a
     * population evaluates as many as it holds, unchanged, in its first iteration (one that arrives
     * evaluated keeps its result); an algorithm that searches from points takes one for each; the parameter
     * scan takes from one what it does not scan. The others are not used. GOptimizer warns about
     * them; who gives individuals to an algorithm itself asks here.
     * @return Their number under the current settings, and the setting that changes it
     */
    [[nodiscard]] GStartIndividualsUsed startIndividualsUsed() const {
        return this->startIndividualsUsed_();
    }

    /**
     * @brief Retrieves the number of evaluations this run has requested so far.
     */
    [[nodiscard]] std::uint64_t nEvaluations() const;

    /**
     * @brief Returns the current offset used to calculate the current iteration.
     */
    [[nodiscard]] std::uint32_t startIteration() const;

    /** @brief Sets the number of iterations of a GOptimizer chain that ran before this algorithm */
    void setChainOffset(std::uint32_t chain_offset);
    /** @brief The number of iterations of a GOptimizer chain that ran before this algorithm */
    [[nodiscard]] std::uint32_t chainOffset() const;

    /**
     * @brief The number of iterations without improvement: since the running attempt found its best
     * value, or in a run without restarts the run
     */
    [[nodiscard]] std::uint32_t stallCounter() const;

    /**
     * @brief Retrieve the best value found in the entire optimization run so far: of the complete
     * iterations, and after a run that ended within an iteration also of what that one evaluated.
     * An algorithm that rates its best anew at the end of its run (GMetaEvolutionaryAlgorithm)
     * returns the new value from then on.
     */
    [[nodiscard]] Fitness bestGlobalFitness() const;
    /**
     * @brief Retrieves the best value found in the current iteration.
     */
    [[nodiscard]] Fitness bestIterationFitness() const;
    /**
     * @brief The progress of the run in one line, without a line break: "<iteration>: <best of the
     * iteration> // best past: <best so far>". Each of the two is the raw fitness, or "(<raw>,
     * <transformed>)" in a run in which the two can differ. The line of an algorithm whose iteration
     * is never worse than the best so far shows that one alone, "<iteration>: <best so far>". The
     * form is chosen at the start of a run and is the same for all its lines.
     */
    [[nodiscard]] std::string progressLine() const;

    /******************************************************************************/
    /**
     * @brief The individual at a position of the population, as its concrete type. The reference
     * is valid until the population changes (the next iteration's sort or resize); a reader that
     * keeps the individual copies it.
     *
     * @tparam T The concrete individual type (GGenome itself, or a class derived from it)
     * @param pos The position in the population
     * @return The individual at @p pos
     * @throws GException if @p pos is not a position of the population, or (in a build
     *         without NDEBUG) if the individual is not a T
     */
    template <typename T>
    [[nodiscard]] const T &individualAs(std::size_t pos) const {
        Gem::Common::checkThat(
            pos < this->size(),
            "position ",
            pos,
            " >= population size ",
            this->size()
        );
        const Genome::GGenome *const individual = population_.at(pos).get();
        return *Gem::Common::ptrConversion<Genome::GGenome, T>(individual);
    }

    /***************************************************************************/

    /**
     * @brief Whether this is the first iteration of the running attempt, in a run without restarts
     * that of the run as a whole. In a job resumed from a checkpoint the attempt that goes on has none,
     * one that begins later has.
     */
    [[nodiscard]] bool inFirstIteration() const;
    /**
     * @brief Whether the running attempt, in a run without restarts the run as a whole, is past its
     * first iteration: the opposite of inFirstIteration().
     */
    [[nodiscard]] bool afterFirstIteration() const;

    /**
     * @brief Changes this algorithm for the standard tests (common/testing/GStandardTests.hpp): its
     *  maximum iteration, and every member of its population through GGenome::modifyForTest(). An
     *  algorithm that adds settings calls this function and changes its own.
     */
    bool modifyForTest();

protected:
    /***************************************************************************/
    /**
     * @brief The population, for the algorithms: the individuals they evolve, in the order the
     * algorithm keeps them
     * @return The population
     */
    [[nodiscard]] std::vector<std::unique_ptr<Genome::GGenome>> &population() noexcept {
        return population_;
    }
    /** @brief The population, read-only (see the non-const overload) @return The population */
    [[nodiscard]] const std::vector<std::unique_ptr<Genome::GGenome>> &population() const noexcept {
        return population_;
    }

    /***************************************************************************/
    // Some data

    /**
     * transient: a random number generator (follows the HAP_RANDOM_SOURCE-selected backend); the
     * numbers come from a proxy of the process-wide factory
     */
    Gem::Hap::GRandom gr_;
    /// transient: access to uniformly distributed double random values, stateless between draws
    std::uniform_real_distribution<double> uniform_real_distribution_;

    /***************************************************************************/
    // Overridden or virtual protected functions

    /**
     * @brief The shared population precondition of the algorithms that move floating-point
     * parameters only: requires a non-empty population whose first individual carries at least one active
     * floating-point parameter (throws otherwise), and logs a note when integer/boolean parameters
     * ride along (they are left unchanged by such an algorithm).
     */
    std::size_t requireFloatingPointGenome_(const std::string &algorithm_name) const;

    /**
     * @brief The individuals a new run was given: they stand first in the population until the first
     * iteration changes it, and are set before adjustPopulation_()
     * @return Their number, 0 for a run resumed from a checkpoint and in an attempt after the first
     */
    [[nodiscard]] std::size_t nGiven_() const noexcept {
        return n_given_;
    }
    /**
     * @brief Leaves out the given individuals that repeat the parameter values of one before them: they go
     * behind the others and count as not given, so that the algorithm fills their slots as it fills free
     * ones. A content creator may make the same individual every time; its evaluations would tell
     * nothing new. For an algorithm that keeps every individual given; to be called in adjustPopulation_()
     * @param n_kept The first ones stay in any case
     */
    void leaveOutRepeatedGiven_(std::size_t n_kept);

    /**
     * @brief Brings the population to @p n_slots individuals: cuts slots from the end, or appends
     * clones of the first individual, due for evaluation, and with SlotFill::RANDOM randomly
     * initialised. The slots that stay are not touched.
     *
     * @param n_slots The number of individuals the population holds afterwards (at least one)
     * @param fill How the appended slots are filled
     */
    void resizePopulation_(std::size_t n_slots, SlotFill fill);

    // load_(), compare_() and name_() are generated by the Gem::Common::GReflectiveInterfaceBaseT base from
    // class_name and the single localMembers_() declaration (which holds the population and the
    // transient best_iteration_individuals_pq_). clone_() stays pure
    // here -- this is the abstract category root; each concrete algorithm supplies it via GReflectiveInterfaceT.

    /** @brief Resets the class to the state before the optimize call. */
    virtual void resetToOptimizationStart_();

    /**
     * @brief Builds the run state of a new run; the setup calls it only when a run starts fresh, never
     * when it was resumed from a checkpoint.
     *
     * The rule for the author of an algorithm: what carries a run from one iteration to the next is
     * a member of the member list, so the checkpoint holds it; what a new run starts it with is built
     * here; init() does what every start needs, a resumed one as well (sizes, pools, checks). The setup
     * calls adjustPopulation_(), then this function on a fresh start, then init(). A new attempt
     * (the setting restarts.max_restarts) calls the three in the same order. It begins with a population
     * of one individual, the new start, which adjustPopulation_() brings to its size: an algorithm that
     * takes the size from the individuals it was given notes it at the start of the run. The default
     * does nothing.
     */
    virtual void initRunState_() {
        // nothing: an algorithm without a run state of its own builds none
    }

    /**
     * @brief Initialization code to be run before the optimization cycle, and again before each
     * restart (isRestart_()), without a call of finalize() between the attempts
     */
    virtual void init();
    /** @brief Finalization code to be run after the optimization cycle */
    virtual void finalize();

    /***************************************************************************/
    /**
     * transient: a thread pool shared by all optimization algorithms for parallel per-individual
     * "organizational" work (e.g. EA adaption and recombination). It is
     * created in init() (sized by the setting n_adaption_threads) and released in finalize(), so it only
     * lives for the duration of a run and is neither serialized nor cloned.
     */
    std::unique_ptr<Gem::Common::Concurrency::GThreadPool> tp_ptr_;

    /***************************************************************************/

    /**
     * @brief Submits the contiguous sub-range [start, end) of @p work_items for evaluation through
     *  courtier. The consumer evaluates the individuals of the range that are due for processing --
     *  every change of an individual marks it due -- by the algorithm's submission policy; an
     *  unchanged individual keeps its result and is not counted as an evaluation. The slots without
     *  a result are repaired during the submission (repairSlots_()), and the submission is settled
     *  as settleOutcome_() says: the algorithm goes on, or it ends early or halts.
     * @return The outcome of every slot of the range
     */
    Gem::Courtier::GBatchOutcome workOn(
        std::vector<std::unique_ptr<Genome::GGenome>> &work_items,
        std::size_t start,
        std::size_t end
    );

    /**
     * @brief Evaluates points as copies of the individual at a position of the population: each copy
     *  takes the active floating-point values of one point (in the normalized internal coordinate,
     *  internalFpValues()), and the copies are submitted together through workOn(), so they are
     *  evaluated wherever the process's consumer evaluates. The population is not changed. A copy
     *  without a result is settled as workOn() settles it (an algorithm that needs every value ends
     *  early).
     * @return One min-only transformed fitness per point, in the order of the points
     */
    std::vector<double>
    evaluateProbes_(std::size_t position, std::vector<std::vector<double>> const &points);
    /**
     * @brief As evaluateProbes_(), but hands out the evaluated copies, for an algorithm that reads
     *  more of them than the min-only transformed fitness
     * @return The evaluated copies, in the order of the points
     */
    std::vector<std::unique_ptr<Genome::GGenome>>
    evaluateCopies_(std::size_t position, std::vector<std::vector<double>> const &points);

    /**
     * @brief Submits the population's [start, end) range for evaluation. The population element IS the
     * work item (carrying its own OA scratch), so the population vector is the submission vector:
     * workOn() submits a span over the live sub-range and evaluates it in place, the scratch of each
     * individual with it.
     * @return The outcome of every slot of the range
     */
    Gem::Courtier::GBatchOutcome workOnPopulation(std::size_t start, std::size_t end);

    /**
     * @brief The outcome of a range [start, end) of the population that is about to be evaluated in
     * this process: a slot for each of its individuals, evaluated if it is due, else "not due" (a
     * local evaluation never stays outstanding; the caller enters the errors)
     */
    [[nodiscard]] Gem::Courtier::GBatchOutcome
    localOutcome_(std::size_t start, std::size_t end) const;

    /**
     * @brief Repairs the slots of a submission that have no result, for an algorithm that knows
     * better than the default what belongs into them. Called during the submission with everything
     * it submitted (Gem::Courtier::GBaseConsumerT::repair_fn_type). For each slot that is unresolved in
     * @p outcome it may leave the slot, fill it with an evaluated individual (fillSlot_()), or
     * change the individual, which marks it due, so that it is evaluated in a further round if
     * @p more_rounds is true. A slot that is still without a result after the last call ends the
     * algorithm early, so leaving one is how an algorithm gives up (leavesGaps_() excepted).
     *
     * The default fills each such slot with a copy of an individual that was evaluated in the same
     * submission, the evaluated ones taken in turn; when a halt criterion ended the submission
     * before anything of it was evaluated, with copies of the evaluated rest of the population. It
     * leaves the slots of an algorithm that needs every value or takes gaps out itself
     * (needsEveryValue_(), leavesGaps_()). An override may repair some slots and call the
     * default for the rest: it passes over an individual that is processed or due.
     * @param items The individuals submitted @param outcome The outcome of the submission so far
     * @param more_rounds Whether an individual marked due will be evaluated
     */
    virtual void repairSlots_(
        std::span<std::unique_ptr<Genome::GGenome>> items,
        const Gem::Courtier::GBatchOutcome &outcome,
        bool more_rounds
    );

    /**
     * @brief The individuals a repair may copy: those evaluated in the submission so far; when a halt
     * criterion ended it before anything was evaluated, the evaluated rest of the population
     * @return Observers of them, valid until the population changes
     */
    [[nodiscard]] std::vector<const Genome::GGenome *> evaluatedSources_(
        std::span<const std::unique_ptr<Genome::GGenome>> items,
        const Gem::Courtier::GBatchOutcome &outcome
    ) const;

    /**
     * @brief Fills a slot with a copy of an evaluated individual, its scratch included
     * (repairSlots_())
     */
    static void fillSlot_(std::unique_ptr<Genome::GGenome> &slot, const Genome::GGenome &source);

    /**
     * @brief As fillSlot_(), but the slot keeps its own scratch and belongs to the running iteration:
     * for an algorithm whose particle stands for itself and goes to an evaluated point it knew before
     * (its velocity and its place in the swarm stay), or whose slots are filled anew from a point that
     * carries more scratch than they need
     */
    void fillSlotKeepingScratch_(
        std::unique_ptr<Genome::GGenome> &slot,
        const Genome::GGenome &source
    ) const;

    /**
     * @brief Draws the individuals of the unresolved slots anew, inside their initialization ranges,
     * which marks them due (repairSlots_(), while more rounds follow): for start points, whose
     * place no other point can take. The log says how many. With @p only, those slots alone for whose
     * number it returns true. An algorithm that redraws by another rule calls randomInit() itself.
     */
    void redrawSlots_(
        std::span<std::unique_ptr<Genome::GGenome>> items,
        const Gem::Courtier::GBatchOutcome &outcome,
        const std::function<bool(std::size_t)> &only = {}
    ) const;

    /**
     * @brief Whether a halt criterion ended the wait for a submission (a stop request, the
     * termination file, max_duration, the time limit of the whole run): the run then halts after
     * the iteration, and a slot without a result is no sign of trouble with its evaluation
     */
    [[nodiscard]] static bool haltEnds_(const Gem::Courtier::GBatchOutcome &outcome);

    /**
     * @brief Repairs and settles a submission that was evaluated outside courtier (the meta-EA runs its
     * individuals on a pool of its own), as workOn() does for its own submissions: repairSlots_() is
     * called, without a further round unless @p evaluate_due evaluates one, then the submission is settled. When a halt criterion
     * ended the submission, the run halts: an algorithm that needs every value or takes gaps out
     * itself drops the iteration and halts with the state before it, any other halts after the
     * iteration; both write their final checkpoint. Otherwise the algorithm ends early (never the
     * process) if nothing that was due in the submission was evaluated, or if a slot is still
     * without a result and the algorithm does not take gaps out itself. Ending early: with a
     * message built from the outcome; its evaluated individuals stay in the population
     * (keepEvaluatedIndividuals_()) and join the archive of the bests, which is what it hands on.
     * @param work_items The work items the outcome belongs to
     * @param start The position of the first slot of the outcome in @p work_items
     * @param outcome The outcome of the submission; the filled slots are noted in it
     * @param evaluate_due Evaluates the individuals of the range that a repair marked due, as the
     * submission was, and writes how it went into @p outcome; called at most max_repair_rounds times
     * and within the limit on evaluations, which it leaves to this function to count. Empty: there is no
     * further round
     */
    void settleOutcome_(
        std::vector<std::unique_ptr<Genome::GGenome>> &work_items,
        std::size_t start,
        Gem::Courtier::GBatchOutcome &outcome,
        const std::function<void()> &evaluate_due = {}
    );

    /**
     * @brief The population an algorithm that ends early is left with: its evaluated individuals
     * and the best found so far; unevaluated individuals, due again, if there is neither
     */
    void keepEvaluatedIndividuals_();

    /** @brief The late returns of @p items that are safe to integrate (getOldWorkItems()) */
    [[nodiscard]] std::vector<std::unique_ptr<Genome::GGenome>>
    integrableLateReturns_(std::vector<std::unique_ptr<Genome::GGenome>> items) const;

    /**
     * @brief The halt of an iteration whose wait a halt criterion ended: back to the state before
     * it, if there is one, else with what was evaluated (never an early end)
     */
    bool haltMidIteration_(
        std::unique_ptr<GOptimizationAlgorithmBase> &before_iteration,
        std::vector<std::unique_ptr<Genome::GGenome>> &broken_off
    );

    /**
     * @brief Drops the iteration, for a halt that broke off a submission the algorithm cannot go on
     * with: the run halts with the state before it (keepsStateBefore_()), or without one with what
     * was evaluated. Never returns
     * @param outcome The outcome of the submission
     */
    [[noreturn]] void dropIteration_(const Gem::Courtier::GBatchOutcome &outcome);

    /** @brief Ends the run instead of the algorithm if on_unresolved says END_RUN */
    void endRunIfAsked_(const std::string &reason) const;

    /**
     * @brief Ends the algorithm early from within its iteration, for a reason found in what its
     * submissions returned, as a submission that cannot be evaluated in full does
     * (settleOutcome_()): the run loop hands the best on, and on_unresolved decides whether the
     * run goes on (a chain with its next algorithm) or ends. Never returns.
     */
    [[noreturn]] static void endEarly_(std::string reason);

    /**
     * @brief Whether this run ended early, since a submission could not be evaluated in full
     * (settleOutcome_()); a derived class's finalize() skips work that needs the full population
     * @return true if it ended early
     */
    [[nodiscard]] bool endedEarly() const noexcept {
        return early_end_.has_value();
    }

    /**
     * @brief Whether this algorithm needs every value of a submission to go on (a gradient descent,
     * the simplex of Nelder-Mead): a slot without an evaluated individual then ends it early
     * (settleOutcome_()), and a halt within an iteration goes back to the state before it.
     * Default: false -- a population-based algorithm repairs such slots (repairSlots_()), a
     * parameter scan goes on with gaps (leavesGaps_()).
     * @return true if the algorithm needs every value
     */
    [[nodiscard]] virtual bool needsEveryValue_() const {
        return false;
    }

    /**
     * @brief Whether this algorithm takes the value of an item for that of the point it submitted (a
     * gradient descent, a simplex, a scan), so that no pre- or post-processor may change the
     * individuals it submits (GSubmissionPolicy::content_may_change of its submissions, whatever the
     * settings say). A post-processor that is allowed for this algorithm by name
     * (GPostProcessorBaseT::allowPostProcessingFor()) is refused before a run starts, that of a whole
     * chain included (refuseNamedPostProcessor_()); one allowed
     * for all algorithms does not run under it. An evaluation whose pre-processor tries to change the
     * individual fails. Default: false.
     * @return true if its items may not change
     */
    [[nodiscard]] virtual bool demandsUnchangedItems_() const {
        return false;
    }

private:
    /**
     * @brief Refuses an individual whose post-processor is allowed by name for this algorithm, if the
     * individuals of this algorithm may not change (demandsUnchangedItems_()). The algorithm asks at
     * the start of its run, and GOptimizer for every algorithm of its chain before the first starts.
     * @param ind An individual the algorithm is to work with
     * @throws GException naming the post-processor and the algorithm
     */
    void refuseNamedPostProcessor_(const Genome::GGenome &ind) const;

protected:
    /**
     * @brief Whether this algorithm leaves a slot without an evaluated individual as a gap instead
     * of having it repaired (repairSlots_()): a parameter scan, whose
     * results must hold each point once and as it was evaluated. Such an algorithm takes the gaps
     * out of its population itself, and goes on after a submission of which nothing was evaluated:
     * whether it then has a result at all is for it to say (endEarly_()). Default: false.
     * @return true if it leaves gaps
     */
    [[nodiscard]] virtual bool leavesGaps_() const {
        return false;
    }

    /**
     * @brief Whether a halt within an iteration may drop it, so that the algorithm keeps a copy of
     * itself before every iteration while it writes checkpoints: the final checkpoint then holds the
     * state before the dropped one. Default: an algorithm that needs every value or leaves gaps.
     * Also one that submits its whole population: if a halt finds everything still out, nothing
     * evaluated is left with which the iteration could end.
     * @return true if it keeps the state
     */
    [[nodiscard]] virtual bool keepsStateBefore_() const {
        return this->needsEveryValue_() || this->leavesGaps_();
    }

    /**
     * @brief Takes the late returns the consumer kept for this run (results that came back after
     * their batch had closed) and returns only those that are SAFE TO INTEGRATE -- the single,
     * algorithm-agnostic gate every optimization algorithm reaps late returns through. Only this
     * run's own late returns are taken: the consumer keeps them per submitter, so a run never gets
     * another run's individuals. Two universal correctness filters are applied here:
     *  - VALIDITY: only clean successes survive (is_processed() and not has_errors()); an errored,
     *    exception-flagged or still-unprocessed return is dropped (its results are meaningless and
     *    selection would otherwise treat them as a real solution).
     *  - IDENTITY: a return whose submission UUID an individual of the live population or an
     *    earlier one of these returns has is dropped: no object is integrated twice. This does not
     *    recognize the late return of an individual that is still there: courtier's networked
     *    consumers hand out and retain clones, each with a UUID of its own, so no late return of
     *    theirs has the UUID of the individual that was submitted. That one individual is not
     *    counted twice rests on courtier, which keeps one late return per item and drops the
     *    others as duplicates, and on the repair, which never has an outstanding individual
     *    evaluated again unchanged.
     * How many late returns are kept is the consumer's (late_return_capacity_factor). The remaining
     * reaping policy (personality re-stamping, neighborhood handling) stays
     * in the calling algorithm.
     */
    [[nodiscard]] std::vector<std::unique_ptr<Genome::GGenome>> getOldWorkItems() const;

    /**
     * @brief As getOldWorkItems(), but waits first, up to one time limit of this run's submission
     * policy (and its wait end), for late returns: for an algorithm that is about to end with
     * results still out (a scan's last batch)
     */
    [[nodiscard]] std::vector<std::unique_ptr<Genome::GGenome>>
    awaitOldWorkItems_(std::size_t n) const;

    /**
     * @brief Returns a fresh personality-traits object for this algorithm. Protected, non-virtual
     *  wrapper around the private getPersonalityTraits_() factory so intermediate base classes (e.g.
     *  GParentChildAlgorithm) can mint the correct concrete personality for slots they build themselves.
     * @return A freshly created personality-traits object for this algorithm
     */
    [[nodiscard]] std::unique_ptr<GPersonalityTraits> makePersonalityTraits() const {
        return getPersonalityTraits_();
    }

    /**
     * @brief Adds evaluations to the count of the run. workOn() calls it for every submission; an
     * algorithm that evaluates outside courtier (inline, or on a pool of its own) calls it itself.
     */
    void countEvaluations_(std::uint64_t n_evaluations);

    /** @brief Allows to set the personality type of the individuals */
    void setIndividualPersonalities();

    /**
     * @brief Sets the configured size of the population (of an algorithm whose size follows from the genome).
     */
    void setConfiguredPopulationSize(std::size_t configured_population_size);

    // NB: protected, as a derived function may fall back to this function, cmp EA in non-pareto mode
    /**
     * @brief Adds the individuals of this iteration to the global-best priority queue.
     */
    virtual void updateGlobalBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals);
    /**
     * @brief Offers the last population to the global-best priority queue at the end of a run,
     * also of one that ended early or was halted within an iteration; its size may then be any.
     * Called only when at least one of its individuals is evaluated. By default
     * updateGlobalBestsPQ_(); an algorithm that offers only a part of its population after an
     * iteration offers all of it here.
     */
    virtual void offerLastPopulation_(Genome::GGenomeFixedSizePriorityQueue &best_individuals);
    /**
     * @brief Adds the individuals of this iteration to the iteration-best priority queue.
     */
    virtual void updateIterationBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals);

    /**
     * @brief What the time limit of the whole run (GOptimizer::setMaxRunDuration()) leaves, for an
     * algorithm that looks ahead because the wait for its iteration cannot be broken off
     * @return The time, 0 once it has passed; not set without such a limit
     */
    [[nodiscard]] std::optional<std::chrono::duration<double>> runTimeLeft_() const;

    /** @brief The evaluations the limit leaves an iteration beside those it announced */
    [[nodiscard]] std::uint64_t spareEvaluations_(std::uint64_t announced) const;

    /**
     * @brief Sets what bestGlobalFitness() returns, for an algorithm that rates its best anew after
     * its last iteration (offerLastPopulation_()): the new value counts, also if it is worse
     * @param fitness The fitness
     */
    void setBestGlobalFitness_(Fitness const &fitness);

    /**
     * @brief The halt of the algorithm that ran before this one in the chain, for an algorithm
     * whose search depends on how the last one ended: after a standstill it begins from another
     * start, say, and after a limit it goes on from the best (a criterion reads it from
     * RunStatus::previous_halt)
     * @return The halt; not set for the first algorithm, for one that runs alone and after an early
     * end
     */
    [[nodiscard]] std::optional<Halt> previousHalt_() const;

    /**
     * @brief Registers a halt criterion of the algorithm's own, in its constructor: an algorithm
     * that finds that its search cannot get any further gives one of the kind STANDSTILL, one that
     * has nothing left to do one of the kind WORK_DONE. It is asked behind those of the settings
     * and before those of a program, by the rules of registerHaltCriterion(); resetHaltCriteria()
     * leaves it, and a copy of the algorithm gets a clone.
     *
     * It keeps no state: what the search needs in a resumed run belongs to the algorithm, whose
     * checkpoint holds it. As a public nested class, defined behind the algorithm, it reads the
     * private state, and a program can combine an object of its own with other criteria (allOf()).
     * @param criterion The criterion; an empty pointer is refused, one made for another algorithm
     * when a run starts
     */
    void registerOwnHaltCriterion_(const std::shared_ptr<GHaltCriterion> &criterion);

    /** @brief Allows derived classes to reset the stall counter. */
    void resetStallCounter();

    /**
     * @brief For the setup: whether it is that of a restart within the running job
     * @return true if so; false for the setup of a run, a resumed one as well
     */
    [[nodiscard]] bool isRestart_() const noexcept {
        return attempt_number_ > 1 && not resumed_from_checkpoint_;
    }
    /**
     * @brief The iterations the running attempt has completed, for an algorithm whose search counts
     * its iterations; iteration() counts those of the run
     * @return Their number
     */
    [[nodiscard]] std::uint32_t attemptIteration_() const noexcept {
        return iteration_ - attempt_start_iteration_;
    }
    /**
     * @brief The size of the population of the running attempt as a multiple of that of the first one
     * @return The factor, at least 1
     */
    [[nodiscard]] double attemptGrowth_() const noexcept {
        return attempt_growth_;
    }
    /**
     * @brief A size of the settings times a growth, rounded down: a population that holds twice its
     * parents does so after it as well
     * @param size The size @param growth The factor, at least 1
     * @return The size, at most 2^53
     */
    [[nodiscard]] static std::size_t grownSize_(std::size_t size, double growth);
    /**
     * @brief Draws the floating-point parameters of a start inside their initialization ranges: a
     * drawStart_() for an algorithm that leaves the others as they are
     * @param start The start
     */
    static void drawFloatingPointStart_(Genome::GGenome &start);

    /** @brief Lets individuals know about the current iteration of the optimization cycle. */
    void markIteration();

public:
    /**
     * @brief Whether this optimization run was just resumed from a checkpoint. Set by loadCheckpoint()
     * (after the population -- with its OA-owned scratch -- has been deserialised) and cleared once the
     * run's setup has consumed it (in optimize_(), right after init()). While true, the setup steps
     * PRESERVE the restored per-individual scratch (personality + adaption / swarm / CG POD blocks)
     * instead of re-seeding it, so a resumed algorithm keeps its evolved state. It is deliberately NOT
     * serialized (it is a transient resume marker, and loadCheckpoint sets it AFTER load_() anyway).
     *
     * A pluggable monitor reads it at INIT, which comes before it is cleared: a resumed run
     * appends to the streams of its monitors (GMonitorStream::declare()). An algorithm does not ask
     * it: it builds the state of a new run in initRunState_(), which the setup of a resumed run does
     * not call.
     *
     * @return true if this run was resumed from a checkpoint and its scratch must be preserved
     */
    [[nodiscard]] bool resumedFromCheckpoint() const {
        return resumed_from_checkpoint_;
    }

private:
    /***************************************************************************/
    // The calls of the run loop: optimize_() alone runs them, at their turn

    /**
     * @brief Performs the necessary administratory work of doing check-pointing.
     */
    void checkpoint(bool is_better) const;

    /**
     * @brief Emits information specific to this class.
     */
    void informationUpdate(const InfoMode &im);
    /** @brief Chooses the form of progressLine() for the run that starts */
    void chooseProgressLine_();
    /** @brief Checks in a debug build that the form of progressLine() leaves out nothing */
    void checkProgressLine_() const;

    /**
     * @brief The pure validity + identity filter behind getOldWorkItems(), static so that it
     * can be tested without a consumer. Mutates @p items in place, keeping only
     * clean successes whose submission UUID is not already in @p seen; each surviving item's UUID is
     * inserted into @p seen (so within-batch duplicates are also dropped). Pre-load @p seen with the
     * live population's UUIDs to also reject a return with one of them (getOldWorkItems() says why
     * no late return of courtier's networked consumers has one).
     */
    static void retainIntegrableLateReturns(
        std::vector<std::unique_ptr<Genome::GGenome>> &items,
        std::set<Gem::Courtier::SUBMISSION_UUID_TYPE> &seen
    );

    /**
     * @brief If individuals have been stored in this population, they are added to the priority queue.
     */
    void addCleanStoredBests(Genome::GGenomeFixedSizePriorityQueue &best_individuals);

    /**
     * @brief Checks whether a checkpoint file was written by an algorithm with our own mnemonic
     * (read from the file, not from its name); GOptimizer asks it before it loads a checkpoint.
     */
    [[nodiscard]] bool checkpointFits(const std::filesystem::path &p) const;

    bool resumed_from_checkpoint_ =
        false; ///< transient: set by the loading of a checkpoint (see resumedFromCheckpoint())
    /**
     * transient: whether the running attempt is the one a job resumed from a checkpoint goes on with;
     * set at the setup of the job from resumed_from_checkpoint_, until an attempt begins in the job
     * (inFirstIteration())
     */
    bool continues_run_ = false;
    /**
     * transient: this run's identity as a submitter to courtier, minted when a run starts; the
     * consumer keeps return times and late returns per submitter
     */
    Gem::Courtier::SUBMISSION_UUID_TYPE submitter_{0, 0};
    std::optional<Halt> last_halt_; ///< transient: why this run halted (lastHalt())
    /// transient: why this run ended early (endedEarly(), earlyEnd()); not set: it did not
    std::optional<std::string> early_end_;
    /**
     * transient: the evaluations the limit on them leaves the running iteration beside those
     * it announced; the repair of failed slots draws on them (without a limit: the largest number)
     */
    std::uint64_t spare_evaluations_ = std::numeric_limits<std::uint64_t>::max();
    std::size_t n_given_ = 0; ///< transient: the individuals a new run was given (nGiven_())
    /// transient: whether this run evaluated an individual itself (evaluatedAnything())
    bool evaluated_anything_ = false;
    /// transient: what a halt broke off in this run (haltedWithinIteration()); not set: nothing
    std::optional<std::string> halted_within_;

    /**
     * @brief Offers the evaluated individuals of the last population, and of an iteration a halt
     * dropped, to the archive of the bests at the end of a run; after a run that ended within an
     * iteration the best known fitness follows the archive
     */
    void offerLastEvaluated_(std::vector<std::unique_ptr<Genome::GGenome>> &broken_off);

    /** @brief Notes whether a submission evaluated anything and whether a halt broke it off */
    void noteOutcome_(const Gem::Courtier::GBatchOutcome &outcome);

    /** @brief Warns if the algorithm uses the first of several criteria alone (usesEveryCriterion_()) */
    void warnOfIgnoredCriteria_() const;

    /** @brief The repair of a submission through the consumer, within the limit on evaluations */
    void repairWithinLimit_(
        std::span<std::unique_ptr<Genome::GGenome>> items,
        const Gem::Courtier::GBatchOutcome &outcome,
        bool more_rounds
    );

    /**
     * @brief Settles a submission whose slots were repaired (settleOutcome_()): ends the algorithm
     * early or the iteration at a halt, or says how many slots were filled
     */
    void concludeSubmission_(const Gem::Courtier::GBatchOutcome &outcome);

    /***************************************************************************/
    // Overloaded or virtual base functions

    /**
     * @brief The run of optimize(): from iteration 0, or after that of a loaded checkpoint
     * @return This algorithm, once the run has completed
     */
    GOptimizationAlgorithmBase &optimize_() final;
    /**
     * @brief Creates a deep clone of this object.
     * @return A newly allocated deep copy of this object
     */
    GOptimizationAlgorithmBase *clone_() const override = 0;

    /** @brief Calculates the fitness of all required individuals; to be re-implemented in derived classes */
    void evaluatePopulation_() override = 0;
    /**
     * @brief The actual business logic to be performed during each iteration.
     * @return A tuple holding the best achieved fitness (raw, transformed) of this iteration
     */
    virtual Fitness cycleLogic_() = 0;

    /**
     * @brief Retrieve the current iteration of the optimization run.
     */
    std::uint32_t getIteration_() const override;

    /**
     * @brief Retrieves the best individual found up to now.
     */
    std::unique_ptr<Genome::GGenome> getBestGlobalIndividual_() const final;
    /**
     * @brief Retrieves a list of the best individuals found.
     */
    std::vector<std::unique_ptr<Genome::GGenome>> getBestGlobalIndividuals_() const final;

    /**
     * @brief Retrieves the best individual found in the iteration.
     */
    std::unique_ptr<Genome::GGenome> getBestIterationIndividual_() const final;
    /**
     * @brief Retrieves a list of the best individuals found in the current iteration.
     */
    std::vector<std::unique_ptr<Genome::GGenome>> getBestIterationIndividuals_() const final;

    /**
     * @brief The submission policy of this algorithm: how slow, missing and failed evaluations of
     *  its submissions are treated. A setting of every algorithm -- the block "submission" of its
     *  settings struct, preset by the algorithm (Gem::Courtier::GSubmissionPolicy::allValues() for
     *  one that waits for every value, population() for one that may go on without some and takes
     *  their late results into a later iteration). It belongs to the job: a run resumed from a
     *  checkpoint keeps the job's (jobSettings_()). GOptimizationAlgorithmT supplies it from
     *  settings().submission.
     * @return The policy, to read and to change
     */
    [[nodiscard]] virtual Gem::Courtier::GSubmissionPolicy &submissionPolicy_() = 0;
    /** @brief The submission policy of this algorithm, to read @return The policy */
    [[nodiscard]] virtual const Gem::Courtier::GSubmissionPolicy &submissionPolicy_() const = 0;

    /**
     * @brief Creates the personality traits of one individual. Each individual owns its traits.
     * @return A freshly created personality-traits object for this algorithm
     */
    virtual std::unique_ptr<GPersonalityTraits> getPersonalityTraits_() const = 0;

    /** @brief The algorithm's mnemonic; generated by GOptimizationAlgorithmT from oa_mnemonic. */
    [[nodiscard]] virtual std::string getAlgorithmMnemonic_() const = 0;

    /**
     * @brief Resizes the population to the desired level, determines the sizes initRunState_() and
     * init() rely on and does some error checks. At a restart the population holds one individual, the
     * new start
     */
    virtual void adjustPopulation_() = 0;

    /**
     * @brief The nominal size of the population (configuredPopulationSize()). An algorithm whose
     * size follows from its settings computes it from them; the default returns the size an
     * algorithm whose size follows from the genome set at the start of its run
     * (setConfiguredPopulationSize()).
     * @return The nominal size of the population
     */
    [[nodiscard]] virtual std::size_t configuredPopulationSize_() const {
        return configured_population_size_;
    }

    /**
     * @brief The start individuals a new run uses (startIndividualsUsed()); by default one, which an
     * algorithm that takes more overrides
     * @return Their number and the setting that changes it
     */
    [[nodiscard]] virtual GStartIndividualsUsed startIndividualsUsed_() const {
        return {.n = 1};
    }

    /**
     * @brief Whether the search of this algorithm uses every fitness criterion of its individuals. If not, a
     * run with individuals of several criteria begins with a warning that only the first one counts
     * @return false by default; an algorithm with a multi-objective selection overrides it
     */
    [[nodiscard]] virtual bool usesEveryCriterion_() const {
        return false;
    }

    /**
     * @brief Whether the best fitness of an iteration (cycleLogic_()) can be worse than the best so
     * far. Asked once at the start of a run, after the population and, in a resumed run, the bests
     * are in place. An algorithm answers false only if every iteration reports a fitness at least as
     * good as that of the iteration before it: the best individual is kept, and it counts for what
     * the iteration reports. A class derived from such an algorithm that changes this answers true.
     * A debug build checks the answer after every iteration.
     * @return true by default
     */
    [[nodiscard]] virtual bool iterationCanBeWorse_() const {
        return true;
    }

    /**
     * @brief Why the algorithm cannot begin a new attempt (the setting restarts.max_restarts), which
     * it then refuses
     * @return The reason, as words that follow "because"; empty, the default: it can
     */
    [[nodiscard]] virtual std::string whyNoRestarts_() const {
        return {};
    }
    /**
     * @brief The factor by which the population grows with each restart. An algorithm with a
     * factor other than 1 sizes its population by attemptGrowth_(). GOptimizationAlgorithmT takes it
     * from the settings, if they have a population_growth (GGrowingPopulationSettings)
     * @return The factor, at least 1; 1 by default
     */
    [[nodiscard]] virtual double populationGrowth_() const {
        return 1.;
    }
    /**
     * @brief The evaluations of the first iteration of a new attempt, for the look-ahead of the limits,
     * asked at the end of an attempt. The default is the larger of nextIterationEvaluations_() and the
     * size of the population, in proportion to the growth. An algorithm whose first iteration may need
     * more overrides it: a restart that then exceeds max_evaluations or the limit of the whole run is
     * taken back and the run ends, but a limit the program registers sees this number alone
     * @param growth The size of the population of the attempt as a multiple of that of the first one
     * @return Their number, or an upper bound; not set if nextIterationEvaluations_() states none
     */
    [[nodiscard]] virtual std::optional<std::uint64_t> attemptEvaluations_(double growth) const;
    /**
     * @brief Draws the start of a new attempt, by default all adapted parameters inside their
     * initialization ranges; an algorithm that leaves some parameters as they are overrides it
     * @param start An individual of the attempt before, which becomes the start
     */
    virtual void drawStart_(Genome::GGenome &start) const;

    /** @brief The check() of the most derived settings struct (checkSettings()) */
    virtual void checkSettings_() const = 0;

    /**
     * @brief Gives derived classes an opportunity to update their internal structures
     * when the optimization has stalled for the configured number of iterations.
     *
     * The default does nothing -- most algorithms have no per-individual state to
     * refresh on a stall. An algorithm that does reacts by overriding this hook
     * (e.g. GParentChildAlgorithm resets the adaption state of all but the best parent).
     */
    virtual void actOnStalls_() { /* nothing */
    }
    /**
     * @brief The number of iterations without improvement after which actOnStalls_() runs (0:
     * never); 0 here, an algorithm that acts on stalls returns its setting
     * @return The threshold
     */
    [[nodiscard]] virtual std::uint32_t stallActionThreshold_() const {
        return 0;
    }

    /**
     * @brief The number of evaluations the next iteration will request, or an upper bound of it;
     * the look-ahead of the limit on evaluations (the setting max_evaluations).
     *
     * Called before every iteration while a limit is set: the run ends instead of starting an
     * iteration that could take it beyond the limit, so an iteration is never cut. An iteration
     * that requests more than was stated here ends the run with an error. The default states
     * nothing (std::nullopt): an algorithm that does not override this hook refuses a limit on
     * evaluations at the start.
     *
     * @return The evaluations of the next iteration (or an upper bound), or std::nullopt if unknown
     */
    [[nodiscard]] virtual std::optional<std::uint64_t> nextIterationEvaluations_() const {
        return std::nullopt;
    }

    /**
     * @brief The evaluations the next iteration announces; throws when a limit on evaluations is
     * set that this algorithm cannot keep, or that leaves no room for the first iteration of a new
     * run.
     */
    [[nodiscard]] std::optional<std::uint64_t> announcedEvaluations_() const;

    /***************************************************************************/

    /**
     * @brief Update the stall counter.
     */
    void updateStallCounter(const Fitness &best_eval);

    /**
     * @brief The narrower of max_evaluations and what the limit of the whole run leaves; not set:
     * none
     */
    [[nodiscard]] std::optional<std::uint64_t> evaluationLimit_() const;

    /**
     * @brief The reason to end the whole run if a stop was requested or the termination file was
     * modified
     */
    [[nodiscard]] std::optional<Halt> userHalt_() const;

    /**
     * @brief What has ended the wait for a submission (waitEnd_())
     * @param now The state of the run
     * @return It
     */
    [[nodiscard]] std::optional<Halt> waitEndHalt_(HaltContext const &now) const;

    /**
     * @brief The halt by a limit of the whole run
     * @param now The state of the run
     * @return It; not set: none
     */
    [[nodiscard]] std::optional<Halt> runLimit_(HaltContext const &now) const;

    /**
     * @brief The halt if the next iteration does not fit into the whole run
     * @param now The state
     * @return It
     */
    [[nodiscard]] std::optional<Halt> runLookAhead_(HaltContext const &now) const;

    /**
     * @brief The first halt criterion of the settings, or limit of the whole run, that has been
     * reached
     * @param now The state of the run @return The reason; not set: none
     */
    [[nodiscard]] std::optional<Halt> settingsHalt_(HaltContext const &now) const;

    /** @brief Whether min_iterations and min_duration have passed @return true if they have */
    [[nodiscard]] bool minimaPassed_() const;

    /** @brief Takes the halt criteria the run that starts asks (asked_criteria_) */
    void takeHaltCriteria_();

    /** @brief What the halt criteria see now @return It */
    [[nodiscard]] HaltContext haltContext_() const;

    /** @brief What the halt criteria say after an iteration */
    struct Asked {
        /// The halt with the widest action, among equal ones the first; not set: the run goes on
        std::optional<Halt> halt;
        /**
         * Of a halt that may lead to a restart: the first criterion behind it that is reached and
         * states no standstill; not set: none is
         */
        std::optional<Halt> against_restart;
    };
    /**
     * @brief Asks the criteria of the algorithm, of the program and of the chain as well
     * (asked_criteria_)
     * @param reached The halt of the settings' criteria, if one was reached @param now The state of
     * the run
     * @return What they say
     */
    [[nodiscard]] Asked withCriteria_(std::optional<Halt> reached, HaltContext const &now) const;

    /**
     * @brief Asks the halt criteria and ends the run if one is reached, or begins a new attempt
     * (restart_())
     */
    void haltIfReached_();
    /**
     * @brief Whether a halt leads to a restart if nothing speaks against it: a standstill that would
     * end the algorithm, while a restart is left
     * @param halt It @return Whether it may
     */
    [[nodiscard]] bool mayRestartAfter_(Halt const &halt) const;
    /** @brief The growth of the population of the next attempt @return It */
    [[nodiscard]] double nextGrowth_() const;
    /**
     * @brief Begins a new attempt in place of the end of the run, if nothing speaks against it
     * @param halt What would end the run (mayRestartAfter_())
     * @param against What a registered criterion says against a restart, if one does
     * @return The halt that ends the run; not set: a new attempt has begun
     */
    [[nodiscard]] std::optional<Halt> restart_(Halt halt, std::optional<Halt> against);
    /**
     * @brief The limit of the settings or of the whole run, the quality or stop that has been reached
     * as well, or that the first iteration of a new attempt would exceed
     * @param growth The growth of the population of the new attempt
     * @return It; not set: the attempt can begin
     */
    [[nodiscard]] std::optional<Halt> againstRestart_(double growth);
    /**
     * @brief Goes back to a state kept in this run, whose count of iterations goes on
     * @param state A clone of this algorithm
     */
    void goBackTo_(GOptimizationAlgorithmBase const &state);
    /// The values of attemptState_()
    using attempt_state_type = std::
        tuple<std::vector<Attempt>, std::uint32_t, std::uint32_t, std::uint64_t, Fitness, double>;
    /** @brief The record of the attempts, to keep and to write back @return Its members */
    [[nodiscard]] auto attemptState_() {
        return std::tie(
            attempts_,
            attempt_number_,
            attempt_start_iteration_,
            attempt_start_evaluations_,
            attempt_best_,
            attempt_growth_
        );
    }
    /**
     * @brief Sets the record of the attempts to the first one of a new run
     * @param iteration The iteration it begins with
     */
    void beginFirstAttempt_(std::uint32_t iteration);
    /**
     * @brief Lays out the population anew and builds the state of a new attempt
     * @param growth The growth of its population
     */
    void beginAttempt_(double growth);
    /**
     * @brief The running attempt so far
     * @param halt Why it ends, if it does
     * @return It
     */
    [[nodiscard]] Attempt attempt_(std::optional<Halt> halt = {}) const;
    /**
     * @brief Ends a resumed run, or a later algorithm of a chain, that is to make no iteration at
     * all
     */
    void haltBeforeStart_();
    /**
     * @brief Ends the run for a reason, which lastHalt() names and the log, if the settings ask for
     * it
     * @param reached The reason; not set: the run goes on
     */
    void haltBecause_(std::optional<Halt> reached);
    /** @brief Warns at the start of a run that only a stop request can end */
    void warnIfNothingEndsRun_() const;
    /** @brief Whether a criterion may state a standstill @param criterion It @return Whether it may */
    [[nodiscard]] bool canStandStill_(GHaltCriterion const &criterion) const;
    /** @brief Warns at the start of a run with restarts that no standstill can lead to */
    void warnIfNothingRestarts_() const;

    /**
     * @brief Whether the stall counter has reached the algorithm's stall-action threshold
     * (stallActionThreshold_(); never if it is 0)
     */
    [[nodiscard]] bool stallCounterThresholdReached() const;

    /**
     * @brief Lets all individuals know about their position in the population, once when the
     * personalities are set and after every iteration, before the monitors run. The personality
     * traits of every algorithm derive from GPositionPersonalityTraits, which holds the position.
     */
    void markIndividualPositions();

    /**
     * @brief Calls visitor with each entry of archive, best first, until a visitor that returns bool
     * returns false.
     * @tparam visitor_type A callable taking a `const Genome::GGenome &`, returning void or bool
     * @param archive The archive to visit
     * @param visitor The visitor
     */
    template <typename visitor_type>
    static void
    visitArchive_(const Genome::GGenomeFixedSizePriorityQueue &archive, visitor_type &visitor) {
        for(const Genome::GGenome &ind : archive) {
            if constexpr(
                std::same_as<std::invoke_result_t<visitor_type &, const Genome::GGenome &>, bool>
            ) {
                if(not std::invoke(visitor, ind)) {
                    return;
                }
            }
            else {
                std::invoke(visitor, ind);
            }
        }
    }

    /***************************************************************************/
    // Data

    std::vector<std::unique_ptr<Genome::GGenome>>
        population_;              ///< The individuals of the run (population())
    std::uint32_t iteration_ = 0; ///< The current iteration
    /// The iteration this run starts with: above 0 where it goes on from a checkpoint (startIteration())
    std::uint32_t start_iteration_ = DEFAULT_OFFSET;
    std::uint32_t chain_offset_ = 0;      ///< The iterations of a chain before it (chainOffset())
    std::uint64_t chain_evaluations_ = 0; ///< The evaluations of a chain before it
    std::uint64_t n_evaluations_ = 0;     ///< The evaluations this run has requested so far

    /**
     * A priority queue with the best individuals found so far; a run sizes it to the setting
     * n_record_best_individuals at its start
     */
    Genome::GGenomeFixedSizePriorityQueue best_global_individuals_pq_{
        DEFAULT_N_RECORD_BEST_INDIVIDUALS
    };
    /**
     * A priority queue with the best individuals of a given iteration, of the same capacity as the
     * global one
     */
    Genome::GGenomeFixedSizePriorityQueue best_iteration_individuals_pq_{
        DEFAULT_N_RECORD_BEST_INDIVIDUALS
    };

    /**
     * The nominal size of the population of an algorithm whose size follows from the genome, set
     * by its run (see configuredPopulationSize_())
     */
    std::size_t configured_population_size_ = DEFAULT_POPULATION_SIZE;
    Fitness best_known_primary_fitness_;   ///< The best primary fitness found so far
    Fitness best_current_primary_fitness_; ///< The best primary fitness of the current iteration

    /// Counts the number of iterations of the running attempt without improvement
    std::uint32_t stall_counter_ = 0;

    std::vector<Attempt> attempts_;    ///< The attempts that have ended (attempts())
    std::uint32_t attempt_number_ = 1; ///< The number of the running attempt, from 1
    std::uint32_t attempt_start_iteration_ = DEFAULT_OFFSET; ///< The iteration it began with
    std::uint64_t attempt_start_evaluations_ = 0; ///< The evaluations of the run before it
    Fitness attempt_best_;       ///< Its best fitness, which the stall counter compares with
    double attempt_growth_ = 1.; ///< See attemptGrowth_()
    /**
     * transient: the state at the end of the attempt before, which takes the place of the first
     * iteration of the running one if a halt breaks it off (keepsStateBefore_()); empty after it
     */
    std::unique_ptr<GOptimizationAlgorithmBase> before_attempt_;
    /// transient: whether the last iteration improved the best fitness of the run (progress())
    bool improved_run_ = true;

    /// transient: whether progressLine() shows the transformed fitness; chosen at the start of a run
    bool shows_transformed_ = true;
    /// transient: whether progressLine() shows the iteration's best; chosen at the start of a run
    bool shows_iteration_best_ = true;

    mutable std::string cp_last_; ///< The name of the last saved checkpoint (empty: none yet)
    /**
     * transient: the time limit of this run (max_duration from the start of optimize()), on the
     * steady clock, which a step of the system time does not move; not checkpointed, so a resumed
     * run measures from its own start
     */
    Gem::Common::GTimeLimit run_time_limit_;
    /**
     * transient: the start time of this run on the clock of the file system, against which the
     * termination file's modification time is compared (waitEnd_())
     */
    mutable std::filesystem::file_time_type file_start_time_;
    std::atomic<bool> halted_{true}; ///< Set to true when a halt criterion was reached
    /**
     * A collection of monitors. Shared, not owned: a monitor registered through GOptimizer is
     * co-owned by GOptimizer and by every algorithm of a chain, so that it observes the whole run
     * (see GOptimizer::pluggable_monitors_cnt_). Deep-cloned only when one algorithm is loaded
     * from another, which is a different object and must not share the original's monitors. Not
     * taken from a checkpoint: the monitors belong to the job (jobSettings_()).
     */
    std::vector<std::shared_ptr<GMonitorBase>> pluggable_monitors_cnt_;
    /// transient: the algorithm's own halt criteria, which its constructor registers
    std::vector<std::shared_ptr<GHaltCriterion>> own_criteria_;
    /**
     * transient: the registered halt criteria. They belong to the job, not to a checkpoint
     * (registerHaltCriterion())
     */
    std::vector<std::shared_ptr<GHaltCriterion>> halt_criteria_;
    /**
     * transient: the criteria the running algorithm asks behind those of the settings, taken at the
     * start of the run: its own, the registered ones, then those of the chain that fit it. A list
     * of its own, so that a registration or removal meanwhile cannot disturb it
     */
    std::vector<std::shared_ptr<GHaltCriterion>> asked_criteria_;
    /** @brief The place of a running algorithm in a chain, and what the chain brings to it */
    struct ChainPlace {
        Gem::Common::GTimeLimit time_limit; ///< That of the whole run, from the start of the chain
        std::uint64_t max_evaluations = 0;  ///< The most evaluations of the whole run (0: no limit)
        std::vector<std::shared_ptr<GHaltCriterion>> criteria; ///< The halt criteria of the chain
        std::size_t position = 0;          ///< The position of the algorithm (from 0)
        bool has_next = false;             ///< Whether another algorithm follows
        std::optional<Halt> previous_halt; ///< That of the last algorithm that ran, if it has one
    };
    /// transient: set by GOptimizer while its chain runs the algorithm; not set: it runs alone
    std::optional<ChainPlace> chain_place_;

    /**
     * @brief Submits the contiguous sub-range [start, end) of @p work_items through the one process-wide
     * consumer (GConsumerRegistry); the default one is built from Geneva's module if the process was
     * never given one.
     */
    /**
     * @brief What ends the wait for a submission besides its policy: the halt criteria that end a
     * run at once (the termination file; a stop request always) and the end of max_duration or of
     * the time limit of the whole run once the run may halt by it
     * @return The wait end, for the policy of a submission
     */
    [[nodiscard]] Gem::Common::WaitEnd waitEnd_() const;

    /**
     * @brief Returns the one process-wide consumer (the default one, from Geneva's module, if the
     * process was never given one).
     */
    std::shared_ptr<Gem::Courtier::GBaseConsumerT<Genome::GGenome>> consumerForSubmission_();

    /**
     * @brief Refuses a population without an individual, or with an empty handle, with one message
     * that names the algorithm
     */
    void requireIndividuals_() const;

    /**
     * @brief Takes over the individuals a new run starts from (the hand-over, see optimize()): refuses
     * an empty population and an individual that carries an algorithm's scratch, and brings them into
     * hand-over order (orderForHandOver()), which a set handed over by another run already has.
     */
    void acceptHandOver_();

    /**
     * @brief Leaves the population in the form of the hand-over at the end of a run (see
     * optimize()): every individual as prepareForHandOver() leaves it, all in hand-over order
     * (orderForHandOver()).
     */
    void handOver_();
};

/*******************************************************************************/
/////////////////////////////////////////////////////////////////////////////////
/*******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */

/******************************************************************************/
