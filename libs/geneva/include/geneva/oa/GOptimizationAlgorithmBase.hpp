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
#include "courtier/GCourtierEnums.hpp"     // SUBMISSION_UUID_TYPE (late-return lineage de-dup)
#include "courtier/GSubmissionStatusT.hpp" // submission_status_t (workOn's return type)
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
#include "geneva/oa/GMonitorBase.hpp" // the pluggable-monitor CRTP root (extracted from this header)

namespace Gem::Geneva {
class GOptimizer; // a friend of the algorithm base (checkpointFits(), the population)
} /* namespace Gem::Geneva */

namespace Gem::Geneva::OptimizationAlgorithms {

// Re-export the shared numeric enum stream operators (see GCommonEnums.hpp) into
// this namespace, so that argument-dependent lookup finds them for the algorithm-specific enums (e.g. the CGD gradientMethod).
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
    std::uint32_t max_iterations = DEFAULTMAXIT; ///< The maximum number of iterations (0: none)
    /**
     * The minimum number of iterations (0: none). It comes first: until it is reached, only a stop
     * request and the termination file end the run; the maxima of iterations, evaluations and
     * duration, the stall limit and the quality threshold wait for it
     */
    std::uint32_t min_iterations = DEFAULTMINIT;
    /// The maximum number of iterations without improvement, after which the run stops (0: none)
    std::uint32_t max_stall_iterations = DEFAULTMAXSTALLIT;
    /**
     * The maximum number of evaluations of the run (0: no limit). It ends before an iteration that
     * would exceed it, never within one. min_iterations and min_duration come first: until both are
     * reached the run goes on, beyond this limit if need be
     */
    std::uint64_t max_evaluations = DEFAULTMAXEVALUATIONS;
    /// A file which, when modified after the start of the run, ends it (not set: none)
    std::optional<std::filesystem::path> termination_file;
    /**
     * The number of iterations without improvement after which an algorithm with parents and
     * children resets the adaption state of its parents, all but the best (0: never)
     */
    std::uint32_t stall_counter_threshold = DEFAULTSTALLCOUNTERTHRESHOLD;
    /// The time-to-live (in dispatch rounds) of an entry of a networked consumer's late-return buffer
    std::uint64_t late_return_ttl = DEFAULTLATERETURNTTL;
    /**
     * The capacity of a networked consumer's late-return buffer, as a multiple of the population
     * size (0: no late-return buffering)
     */
    double late_return_cap_factor = DEFAULTLATERETURNCAPFACTOR;
    /// The number of iterations after which a report is issued (0: none)
    std::uint32_t report_interval = DEFAULTREPORTITER;
    /**
     * The number of best individuals recorded: the capacity of the global and of the iteration archive
     * (0: no limit; the global archive then keeps every distinct individual offered to it)
     */
    std::size_t n_record_best_individuals = DEFNRECORDBESTINDIVIDUALS;
    /// The number of iterations after which a checkpoint is written (-1: at every improvement, 0: never)
    std::int32_t checkpoint_interval = DEFAULTCHECKPOINTIT;
    /// The directory of the checkpoint files, created when the first one is written
    std::filesystem::path checkpoint_directory = DEFAULTCPDIR;
    std::string checkpoint_base_name =
        DEFAULTCPBASENAME;            ///< The significant part of a checkpoint's file name
    bool checkpoint_overwrite = true; ///< Whether a new checkpoint file replaces the last one
    /// The format of the checkpoint files
    Gem::Common::serializationMode checkpoint_format = DEFAULTCPSERMODE;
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
     * duration, the stall limit and the quality threshold wait for it
     */
    Gem::Common::GHmsDuration min_duration{};
    /// Whether the reason for the end of a run is emitted
    bool emit_termination_reason = DEFAULTEMITTERMINATIONREASON;

    /**
     * @brief The description of the settings (the keys of the configuration file)
     * @return A tuple of the entries
     */
    // NOLINTNEXTLINE(readability-function-size): a table, one entry per key
    static auto keys() {
        using S = GOptimizationAlgorithmSettings;
        using Gem::Common::setting;
        using Gem::Common::settingGroup;
        return std::make_tuple(
            setting(
                "n_adaption_threads",
                &S::n_adaption_threads,
                "The number of threads used to simultaneously adapt and recombine individuals\n"
                "0 means one per hardware thread assigned to the process. A small problem\n"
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
                "quality threshold wait for it"
            ),
            setting(
                "max_stall_iterations",
                &S::max_stall_iterations,
                "The maximum allowed number of iterations without improvement\n"
                "0 means: no constraint."
            ),
            setting(
                "max_evaluations",
                &S::max_evaluations,
                "0: no limit. The maximum number of evaluations of the run. It ends\n"
                "after the last iteration that keeps within it; an iteration is never cut.\n"
                "min_iterations and min_duration come first: until both are reached the\n"
                "run goes on, beyond this limit if need be"
            ),
            setting(
                "termination_file",
                &S::termination_file,
                "null: no such file. The name of a file which, when modified after the\n"
                "start of an optimization run, ends the run after the current iteration\n"
                "(\"touch\" the file to end the run)"
            ),
            setting(
                "stall_counter_threshold",
                &S::stall_counter_threshold,
                "The number of iterations without improvement after which\n"
                "an algorithm with parents and children resets the adaption state of\n"
                "its parents, all but the best. A value of 0 disables this check"
            ),
            setting(
                "late_return_ttl",
                &S::late_return_ttl,
                "Time-to-live (in dispatch rounds) of a networked consumer's late-return\n"
                "buffer entry. A late return not reaped within this many rounds is evicted."
            ),
            setting(
                "late_return_cap_factor",
                &S::late_return_cap_factor,
                "Capacity of a networked consumer's late-return buffer, as a multiple of\n"
                "the population size. 0 disables late-return buffering entirely."
            ),
            setting(
                "report_interval",
                &S::report_interval,
                "0: none. The number of iterations after which a report should be issued"
            ),
            setting(
                "n_record_best_individuals",
                &S::n_record_best_individuals,
                "Indicates how many \"best\" individuals should be recorded in each iteration.\n"
                "0 means: no limit. The global archive then keeps every distinct individual\n"
                "offered to it, in the Pareto modes of the evolutionary algorithm the\n"
                "non-dominated individuals of the whole run."
            ),
            settingGroup(
                "checkpoint",
                setting(
                    "interval",
                    &S::checkpoint_interval,
                    "The number of iterations after which a checkpoint is written\n"
                    "(-1: at every improvement, 0: never)"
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
                    "The significant part of a checkpoint's file name"
                ),
                setting(
                    "overwrite",
                    &S::checkpoint_overwrite,
                    "Whether a new checkpoint file replaces the last one"
                ),
                setting(
                    "format",
                    &S::checkpoint_format,
                    "The format of the checkpoint files: GEM_BINARY or GEM_JSON"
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
                "for it"
            ),
            setting(
                "emit_termination_reason",
                &S::emit_termination_reason,
                "Whether the reason for the termination is emitted (true / false)"
            )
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
 */
class GOptimizationAlgorithmBase // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GReflectiveInterfaceBaseT<
        GOptimizationAlgorithmBase,
        Gem::Common::GCommonInterfaceT<GOptimizationAlgorithmBase>>
  , public Interface::GOptimizerIT<GOptimizationAlgorithmBase> {
private:
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::access;
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    // The test-access point: the unit tests pin the boundaries of the halt criteria and of the stall
    // action on a hand-set run state, and the calls of the run loop; no public function reaches them.
    friend struct GOptimizationAlgorithmBaseTestAccess;
    // GOptimizer asks whether the checkpoint it is to load fits the first algorithm of its chain
    friend class Gem::Geneva::GOptimizer;

    /***************************************************************************/
    /**
     * Single declaration of this class'es local data members. This drives the
     * GReflectiveInterfaceBaseT-generated serialize(), load_(), compare_() and name_() from one
     * place. Plain members use make_member(); the cloneable pointer container
     * pluggable_monitors_cnt_ uses make_cloneable_container_member() (deep-cloned on load);
     * the atomic halted_ uses make_atomic_member() (loaded via .store(.load()), compared via
     * its loaded value, serialised through the std::atomic<bool> free serialization).
     *
     * The two members that are NOT plain-and-serialized are expressed through their own
     * descriptor kinds, so the whole class still derives from this one list:
     *  - the population population_ uses make_cloneable_container_member() (deep-cloned on load,
     *    element-wise compared);
     *  - best_iteration_individuals_pq_ is transient (per iteration) and must never be
     *    persisted, yet two live algorithms are only equal if they agree on it, so it uses
     *    make_transient_member() (skipped by serialize, copied on load, still compared).
     *
     * The settings are not in this list: the most derived class holds them (settings()) and
     * lists them as one member of its own.
     */
    // The member list is written ONCE, in the static template helper below; the two localMembers()
    // overloads are trivial forwarders. self_type is deduced as the (const) class type.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_cloneable_container_member("population_", self.population_),
            Gem::Common::make_member("iteration_", self.iteration_),
            Gem::Common::make_member("offset_", self.offset_),
            Gem::Common::make_member("chain_offset_", self.chain_offset_),
            Gem::Common::make_member("n_evaluations_", self.n_evaluations_),
            Gem::Common::make_member(
                "best_global_individuals_pq_",
                self.best_global_individuals_pq_
            ),
            Gem::Common::make_member("default_population_size_", self.default_population_size_),
            Gem::Common::make_member(
                "best_known_primary_fitness_",
                self.best_known_primary_fitness_
            ),
            Gem::Common::make_member(
                "best_current_primary_fitness_",
                self.best_current_primary_fitness_
            ),
            Gem::Common::make_member("stall_counter_", self.stall_counter_),
            Gem::Common::make_member("cp_last_", self.cp_last_),
            Gem::Common::make_atomic_member("halted_", self.halted_),
            Gem::Common::make_cloneable_container_member(
                "pluggable_monitors_cnt_",
                self.pluggable_monitors_cnt_
            ),
            // Transient per-iteration best set: not persisted, but part of comparable identity (see above).
            Gem::Common::make_transient_member(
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
     * settings, threads, report interval and termination messages. Kept from the checkpoint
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
        Gem::Common::serialize_members(ar, this->localMembers_());
        if constexpr(not archive_type::is_saving) {
            // The transient iteration archive is not in the archive: it takes the loaded capacity
            best_iteration_individuals_pq_.setMaxSize(best_global_individuals_pq_.getMaxSize());
        }
    }

    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceBaseT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GOptimizationAlgorithmBase";

    // The private split-serialization member load(archive_type&, unsigned) below
    // name-hides the public load(const&) / load(shared_ptr<>) inherited from
    // Gem::Common::GCommonInterfaceT<GOptimizationAlgorithmBase>. Re-expose them so callers (and
    // the standard unit tests) can load one GOptimizationAlgorithmBase from another.
    using Gem::Common::GCommonInterfaceT<GOptimizationAlgorithmBase>::load;

    /** @brief optimize() of the interface: a run that starts counting at iteration 0 */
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
    [[nodiscard]] std::string getAlgorithmMnemonic() const {
        return this->getAlgorithmMnemonic_();
    }

    /**
     * @brief Loads the state of a run from a checkpoint file; the settings of this job
     * (jobSettings_(): halt criteria, checkpoint settings, pluggable monitors, ...) stay as they are.
     * A checkpoint of another algorithm is refused (its type is the file's first field). One
     * written by another version or commit of Geneva is read all the same; if it cannot be read,
     * the message begins with both ("written by Geneva <version> (<commit>), this is ...").
     * The run resumed from it asks its halt criteria before its first iteration: under the limits
     * a run ended by, its final checkpoint leads to no further iteration.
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
     * (EA / SA) build it at init() and return it here so telemetry (e.g. the adaptor-property monitor) can
     * read each group's adaptor settings without snapshotting the structure-only genome layout. The base
     * (non-adapting algorithms) returns null.
     *
     * @return The OA-owned adaption configuration in effect for this run, or null if there is none
     */
    [[nodiscard]] virtual std::shared_ptr<const GAdaptionConfig> getAdaptionConfig() const {
        return {};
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

    /** @brief Resets the class to the state before the optimize call. */
    void resetToOptimizationStart();

    /******************************************************************************/

    /**
     * @brief Checks whether a better solution was found.
     */
    [[nodiscard]] bool progress() const;

    /**
     * @brief Allows to register a pluggable optimization monitor.
     */
    void registerMonitor(const std::shared_ptr<GMonitorBase> &pluggable_om);
    /** @brief Allows to reset the local pluggable optimization monitors */
    void resetMonitors();
    /**
     * @brief Allows to check whether pluggable optimization monitors were registered.
     */
    [[nodiscard]] bool hasMonitors() const;

    /**
     * @brief The configured size of the population: the size the settings of the algorithm ask
     * for (or, for an algorithm whose size follows from the genome, the one its last run had); the
     * current size is size().
     */
    [[nodiscard]] std::size_t configuredPopulationSize() const;

    /**
     * @brief Retrieves the number of evaluations this run has requested so far.
     */
    [[nodiscard]] std::uint64_t getNEvaluations() const;

    /**
     * @brief Returns the current offset used to calculate the current iteration.
     */
    [[nodiscard]] std::uint32_t getStartIteration() const;

    /** @brief Sets the number of iterations of a GOptimizer chain that ran before this algorithm */
    void setChainOffset(std::uint32_t chain_offset);
    /** @brief The number of iterations of a GOptimizer chain that ran before this algorithm */
    [[nodiscard]] std::uint32_t getChainOffset() const;

    /**
     * @brief Retrieves the current number of failed optimization attempts.
     */
    [[nodiscard]] std::uint32_t getStallCounter() const;

    /**
     * @brief Retrieve the best value found in the entire optimization run so far.
     */
    [[nodiscard]] Fitness bestGlobalFitness() const;
    /**
     * @brief Retrieves the best value found in the current iteration.
     */
    [[nodiscard]] Fitness bestIterationFitness() const;

    /******************************************************************************/
    /**
     * @brief The individual at a position of the population, as its concrete type. The reference
     * is valid until the population changes (the next iteration's sort or resize); a reader that
     * keeps the individual copies it.
     *
     * @tparam T The concrete individual type (GGenome itself, or a class derived from it)
     * @param pos The position in the population
     * @return The individual at @p pos
     * @throws gem_exception if @p pos is not a position of the population, or (in a build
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
        return *Gem::Common::g_ptr_conversion<Genome::GGenome, T>(individual);
    }

    /***************************************************************************/

    /**
     * @brief Whether this is the first iteration of the run as a whole (never in a run resumed from
     * a checkpoint).
     */
    [[nodiscard]] bool inFirstIteration() const;
    /**
     * @brief Whether the run as a whole is past its first iteration (always in a run resumed from a
     * checkpoint).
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
     * @brief The shared population precondition of the floating-point-only algorithms (CGD, Nelder-
     * Mead): requires a non-empty population whose first individual carries at least one active
     * floating-point parameter (throws otherwise), and logs a note when integer/boolean parameters
     * ride along (they are left unchanged by such an algorithm).
     */
    std::size_t requireFloatingPointGenome_(const std::string &algorithm_name) const;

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
     * calls adjustPopulation_(), then this function on a fresh start, then init(). The default does
     * nothing.
     */
    virtual void initRunState_() {
        // nothing: an algorithm without a run state of its own builds none
    }

    /** @brief Initialization code to be run before the optimization cycle */
    virtual void init();
    /** @brief Finalization code to be run after the optimization cycle */
    virtual void finalize();

    /***************************************************************************/
    /**
     * transient: a thread pool shared by all optimization algorithms for parallel per-individual
     * "organizational" work (e.g. EA adaption and recombination, SA adaption). It is
     * created in init() (sized by the setting n_adaption_threads) and released in finalize(), so it only
     * lives for the duration of a run and is neither serialized nor cloned.
     */
    std::unique_ptr<Gem::Common::Concurrency::GThreadPool> tp_ptr_;

    /***************************************************************************/

    /**
     * @brief Submits the contiguous sub-range [start, end) of @p work_items for evaluation through
     *  courtier. The consumer evaluates the individuals of the range that are due for processing --
     *  every change of an individual marks it due -- and reconciles the span in place; an unchanged
     *  individual keeps its result and is not counted as an evaluation.
     */
    Gem::Courtier::submission_status_t workOn(
        std::vector<std::unique_ptr<Genome::GGenome>> &work_items,
        std::size_t start,
        std::size_t end
    );

    /**
     * @brief Submits the population's [start, end) range for evaluation. The population element IS the
     * work item (carrying its own OA scratch), so the population vector is the submission vector:
     * workOn() submits a span over the live sub-range and reconciles it in place -- no move-out /
     * move-back, the scratch rides along on each individual untouched.
     */
    Gem::Courtier::submission_status_t workOnPopulation(std::size_t start, std::size_t end);

    /**
     * @brief Erases the individuals an evaluation outside courtier left unusable (still due for
     * processing, or error-flagged), so the population continues with evaluated individuals only. A
     * submission through workOn() needs none of this: the consumer reconciles the batch by the
     * algorithm's submission policy (getSubmissionPolicy_()) and returns only evaluated items, a
     * substitute marked as such. An algorithm that evaluates on its own (the meta-EA runs its
     * individuals on a pool of its own) reports what it got in @p status.
     */
    void discardUnusableItems_(const Gem::Courtier::submission_status_t &status);

    /**
     * @brief Drains the consumer's late-return buffer and returns only the late returns that are SAFE
     * TO INTEGRATE -- this is the single, algorithm-agnostic gate every optimization algorithm reaps
     * late returns through. Two universal correctness filters are applied here (NOT per algorithm), so
     * no algorithm can integrate a meaningless or duplicated late return:
     *  - VALIDITY: only clean successes survive (is_processed() and not has_errors()); an errored,
     *    exception-flagged or still-unprocessed return is dropped (its results are meaningless and
     *    selection would otherwise treat them as a real solution).
     *  - LINEAGE de-duplication: a return whose stable per-individual submission UUID is already
     *    represented in the live population (a re-dispatched individual whose fresh copy already
     *    returned) or duplicated within this drained batch (a reclaimed lease re-dispatched one
     *    individual to two clients, both returning late) is dropped, so a lineage is never counted twice.
     * On top of those two universal filters, an OPTIONAL per-algorithm age window is applied here via
     * the virtual lateReturnMaxAge() (default: no window). The remaining reaping policy (personality
     * re-stamping, neighborhood handling) stays in the calling algorithm.
     */
    [[nodiscard]] std::vector<std::unique_ptr<Genome::GGenome>> getOldWorkItems() const;

    /**
     * @brief Whether this algorithm reuses late returns -- results that arrived after their submission
     *  batch had already been reconciled in place. Default: FALSE, in which case the networked consumer's
     *  late-return buffer is left DISABLED (nothing is retained on this algorithm's behalf, see
     *  consumerForSubmission_). Population-based algorithms whose selection can absorb an extra candidate
     *  (EA/SA via GParChild, and the swarm algorithm) override this to true. Algorithms whose population
     *  is bound to the current iteration -- gradient descent's finite-difference stencil -- or walked as
     *  an ordered grid (parameter scan) leave it false, so they neither buffer nor reap.
     * @return true if the algorithm reaps and integrates late returns; false to disable late-return buffering
     */
    [[nodiscard]] virtual bool reapsLateReturns() const {
        return false;
    }

    /**
     * @brief The maximum age (in optimization iterations since submission) of a late return this
     *  algorithm will integrate, applied by getOldWorkItems() ON TOP of the consumer-side TTL. Default:
     *  std::numeric_limits<std::uint32_t>::max(), i.e. NO age window -- integrate any clean, de-duplicated
     *  late return the consumer still holds. GParChild (EA/SA) overrides this to 1: a child evaluated in
     *  iteration N typically returns during N+1, so a one-generation window admits exactly those late
     *  returns and drops staler ones. Only consulted for reaping algorithms (reapsLateReturns() == true).
     * @return The maximum admissible late-return age in iterations (max() disables the age window)
     */
    [[nodiscard]] virtual std::uint32_t lateReturnMaxAge() const {
        return std::numeric_limits<std::uint32_t>::max();
    }

    /**
     * @brief Returns a fresh personality-traits object for this algorithm. Protected, non-virtual
     *  wrapper around the private getPersonalityTraits_() factory so intermediate base classes (e.g.
     *  GParChild) can mint the correct concrete personality for slots they build themselves.
     * @return A shared pointer to a freshly created personality-traits object for this algorithm
     */
    [[nodiscard]] std::shared_ptr<GPersonalityTraits> makePersonalityTraits() const {
        return getPersonalityTraits_();
    }

    /**
     * @brief Adds evaluations to the count of the run. workOn() calls it for every submission; an
     * algorithm that evaluates outside courtier (inline, or on a pool of its own) calls it itself.
     */
    void countEvaluations_(std::uint64_t n_evaluations);

    /** @brief Allows to set the personality type of the individuals */
    void setIndividualPersonalities();
    /** @brief Resets the individual's personality types */
    void resetIndividualPersonalities();

    /**
     * @brief Sets the configured size of the population (of an algorithm whose size follows from the genome).
     */
    void setConfiguredPopulationSize(std::size_t def_pop_size);

    // NB: protected, as a derived function may fall back to this function, cmp EA in non-pareto mode
    /**
     * @brief Adds the individuals of this iteration to the global-best priority queue.
     */
    virtual void updateGlobalBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals);
    /**
     * @brief Adds the individuals of this iteration to the iteration-best priority queue.
     */
    virtual void updateIterationBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals);

    /** @brief Allows derived classes to reset the stall counter. */
    void resetStallCounter();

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

    /**
     * @brief The pure validity + lineage-dedup filter behind getOldWorkItems(), static so that it
     * can be tested without a consumer. Mutates @p items in place, keeping only
     * clean successes whose submission UUID is not already in @p seen; each surviving item's UUID is
     * inserted into @p seen (so within-batch duplicates are also dropped). Pre-load @p seen with the
     * live population's UUIDs to also reject lineages that are still present.
     */
    static void retainIntegrableLateReturns(
        std::vector<std::unique_ptr<Genome::GGenome>> &items,
        std::set<Gem::Courtier::SUBMISSION_UUID_TYPE> &seen
    );

    /**
     * @brief Retrieve the number of processable items in the current iteration.
     */
    [[nodiscard]] std::size_t getNProcessableItems() const;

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
     * transient: whether this job goes on with a run resumed from a checkpoint; set at the setup of
     * the job from resumed_from_checkpoint_ and kept for the whole job (inFirstIteration())
     */
    bool continues_run_ = false;

    /***************************************************************************/
    // Overloaded or virtual base functions

    /**
     * @brief The run of optimize(): optimize(0)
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
     * @brief Retrieve the number of processable items in the current iteration.
     */
    virtual std::size_t getNProcessableItems_() const;

    /**
     * @brief The submission policy this algorithm uses when routed through courtier.
     *  Default: clone-on-partial-return (population-based, tolerant -- EA/SA/Swarm). The "need-all"
     *  algorithms (GD/CGD/Nelder-Mead/ParameterScan), which cannot proceed with a missing or failed
     *  evaluation, override this to full-success-or-fatal.
     * @return The submission policy used for courtier submissions (clone-on-partial-return by default)
     */
    virtual Gem::Courtier::GSubmissionPolicy getSubmissionPolicy_() const {
        return Gem::Courtier::GSubmissionPolicy::clone_on_partial_return();
    }

    /**
     * @brief Retrieve a personality trait object belonging to this algorithm.
     * @return A shared pointer to a freshly created personality-traits object for this algorithm
     */
    virtual std::shared_ptr<GPersonalityTraits> getPersonalityTraits_() const = 0;

    /** @brief The algorithm's mnemonic; generated by GOptimizationAlgorithmT from oa_mnemonic. */
    [[nodiscard]] virtual std::string getAlgorithmMnemonic_() const = 0;

    /**
     * @brief Resizes the population to the desired level, determines the sizes initRunState_() and
     * init() rely on and does some error checks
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
        return default_population_size_;
    }

    /** @brief The check() of the most derived settings struct (checkSettings()) */
    virtual void checkSettings_() const = 0;

    /**
     * @brief Gives derived classes an opportunity to update their internal structures
     * when the optimization has stalled for the configured number of iterations.
     *
     * The default does nothing -- most algorithms have no per-individual state to
     * refresh on a stall. An algorithm that does reacts by overriding this hook
     * (e.g. GParChild resets the adaption state of all but the best parent).
     */
    virtual void actOnStalls_() { /* nothing */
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
     * set that this algorithm cannot keep, or that leaves no room for the first iteration of the
     * job.
     */
    std::uint64_t announcedEvaluations_(bool first_of_job) const;

    /***************************************************************************/

    /**
     * @brief Update the stall counter.
     */
    void updateStallCounter(const Fitness &best_eval);

    /**
     * @brief This function returns true once a given time has passed.
     */
    [[nodiscard]] bool timedHalt() const;
    /**
     * @brief This function checks whether a minimum amount of time has passed.
     */
    [[nodiscard]] bool minTimePassed() const;

    /**
     * @brief This function returns true once the quality has passed a given threshold.
     */
    [[nodiscard]] bool qualityHalt() const;

    /**
     * @brief This function returns true once a given number of stalls has been exceeded in a row.
     */
    [[nodiscard]] bool stallHalt() const;

    /**
     * @brief This function returns true once a maximum number of iterations has been exceeded.
     */
    [[nodiscard]] bool iterationHalt() const;
    /**
     * @brief This function returns true when the next iteration could exceed the maximum number of
     * evaluations.
     */
    [[nodiscard]] bool evaluationHalt() const;
    /**
     * @brief This function returns true when the minimum number of iterations has been passed.
     */
    [[nodiscard]] bool minIterationPassed() const;

    /**
     * @brief This function returns true if a stop was requested (Gem::Common::stopRequested()).
     */
    [[nodiscard]] bool stopRequestHalt() const;

    /**
     * @brief Triggers termination of the optimization run when a user-defined file is modified.
     */
    [[nodiscard]] bool touchHalt() const;

    /**
     * @brief A wrapper for customHalt_ that allows to emit the termination reason.
     */
    [[nodiscard]] bool customHalt() const;
    /**
     * @brief Custom setting of halt criteria.
     */
    virtual bool customHalt_() const;

    /**
     * @brief This function checks whether a halt criterion has been reached.
     */
    [[nodiscard]] bool halt() const;

    /**
     * @brief Check whether the max-iteration halt is set.
     */
    [[nodiscard]] bool maxIterationHaltset() const;
    /**
     * @brief Check whether a halt criterion based on the number of stalls has been set.
     */
    [[nodiscard]] bool stallHaltSet() const;
    /**
     * @brief Check whether a limit on the number of evaluations has been set.
     */
    [[nodiscard]] bool maxEvaluationsHaltSet() const;

    /**
     * @brief Check whether the max_duration-halt criterion has been set.
     */
    [[nodiscard]] bool maxDurationHaltSet() const;

    /**
     * @brief Check whether the quality-threshold halt-criterion has been set.
     */
    [[nodiscard]] bool qualityThresholdHaltSet() const;

    /**
     * @brief Indicates whether the stall counter has reached stall_counter_threshold.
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
    std::uint32_t offset_ =
        DEFAULTOFFSET; ///< An iteration offset which can be used, if the optimization starts from a checkpoint file
    std::uint32_t chain_offset_ = 0;  ///< The iterations of a chain before it (getChainOffset())
    std::uint64_t n_evaluations_ = 0; ///< The evaluations this run has requested so far

    /**
     * A priority queue with the best individuals found so far; a run sizes it to the setting
     * n_record_best_individuals at its start
     */
    Genome::GGenomeFixedSizePriorityQueue best_global_individuals_pq_{DEFNRECORDBESTINDIVIDUALS};
    /**
     * A priority queue with the best individuals of a given iteration, of the same capacity as the
     * global one
     */
    Genome::GGenomeFixedSizePriorityQueue best_iteration_individuals_pq_{DEFNRECORDBESTINDIVIDUALS};

    /**
     * The nominal size of the population of an algorithm whose size follows from the genome, set
     * by its run (see configuredPopulationSize_())
     */
    std::size_t default_population_size_ = DEFAULTPOPULATIONSIZE;
    Fitness best_known_primary_fitness_;   ///< The best primary fitness found so far
    Fitness best_current_primary_fitness_; ///< The best primary fitness of the current iteration

    std::uint32_t stall_counter_ = 0; ///< Counts the number of iterations without improvement

    mutable std::string cp_last_; ///< The name of the last saved checkpoint (empty: none yet)
    /**
     * transient: the time limit of this run (max_duration from the start of optimize()), on the
     * steady clock, which a step of the system time does not move; not checkpointed, so a resumed
     * run measures from its own start
     */
    Gem::Common::GTimeLimit run_time_limit_;
    /**
     * transient: the start time of this run for the touchHalt feature, on the clock of the
     * file system, against which the termination file's modification time is compared
     */
    mutable std::filesystem::file_time_type file_start_time_;
    std::atomic<bool> halted_{true}; ///< Set to true when halt() has returned "true"
    /**
     * A collection of monitors. Shared, not owned: a monitor registered through GOptimizer is
     * co-owned by GOptimizer and by every algorithm of a chain, so that it observes the whole run
     * (see GOptimizer::pluggable_monitors_cnt_). Deep-cloned only when one algorithm is loaded
     * from another, which is a different object and must not share the original's monitors. Not
     * taken from a checkpoint: the monitors belong to the job (jobSettings_()).
     */
    std::vector<std::shared_ptr<GMonitorBase>> pluggable_monitors_cnt_;

    /**
     * @brief Submits the contiguous sub-range [start, end) of @p work_items through the one process-wide
     * consumer (GConsumerRegistry); the default one is built from Geneva's module if the process was
     * never given one.
     */
    Gem::Courtier::submission_status_t workOnViaConsumer_(
        std::vector<std::unique_ptr<Genome::GGenome>> &work_items,
        std::size_t start,
        std::size_t end
    );

    /**
     * @brief Returns the one process-wide consumer (the default one, from Geneva's module, if the
     * process was never given one) with this algorithm's late-return budget applied.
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
     * @brief Hands the population over at the end of a run (see optimize()): clears every
     * individual's algorithm scratch and its submission role, and brings the population into
     * hand-over order (orderForHandOver()).
     */
    void handOver_();
};

/*******************************************************************************/
/////////////////////////////////////////////////////////////////////////////////
/*******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */

/******************************************************************************/
