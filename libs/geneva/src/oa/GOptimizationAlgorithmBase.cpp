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

#include "geneva/oa/GOptimizationAlgorithmBase.hpp"

#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GGemCommit.hpp" // gemCommit()
#include "common/GLogger.hpp"
#include "common/GModuleManifest.hpp" // GEM_VERSION_STRING
#include "common/GParserBuilder.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/GStopRequest.hpp" // stopRequested()
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GSubmissionStatusT.hpp"
#include "geneva/GOptimizationDescription.hpp" // consumerModules() -- where the default consumer lies
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/oa/GPopulationTools.hpp" // orderForHandOver()
#include "geneva/oa/GPositionPersonalityTraits.hpp"
#include "geneva/oa/GPostProcessorT.hpp"
#include "weft/GArchive.hpp" // make_nvp()
#include "weft/GPolymorphicRegistry.hpp"
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

/******************************************************************************/

namespace Gem::Geneva::OptimizationAlgorithms {

using Gem::Common::checkThat;

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * Refuses settings that do not fit; it never corrects them. The checks are those the setters of the
 * settings made before they became a struct: the minimum and maximum of the iterations and of the
 * duration are in order, the late-return buffer factor is not negative, and the checkpoint location
 * names a directory.
 */
void GOptimizationAlgorithmSettings::check() const {
    using Gem::Common::checkThat;
    // A maximum of 0 means: no limit
    checkThat(
        max_iterations == 0 || max_iterations > min_iterations,
        "The maximum number of iterations ",
        max_iterations,
        " is <= the minimum number ",
        min_iterations
    );
    checkThat(
        max_duration.value.count() == 0 || max_duration >= min_duration,
        "The maximum duration ",
        max_duration,
        " is smaller than the minimum duration ",
        min_duration
    );
    checkThat(
        late_return_cap_factor >= 0.,
        "The late-return capacity factor ",
        late_return_cap_factor,
        " is negative"
    );
    checkThat(
        not checkpoint_base_name.empty(),
        "Invalid checkpoint/base_name: \"",
        checkpoint_base_name,
        "\""
    );
    checkThat(
        not checkpoint_directory.empty(),
        "Invalid checkpoint/directory: \"",
        checkpoint_directory.string(),
        "\""
    );
    // A missing directory is created when the first checkpoint is written; an existing path must
    // be a directory
    const std::filesystem::path &dir = checkpoint_directory;
    checkThat(
        not std::filesystem::exists(dir) || std::filesystem::is_directory(dir),
        dir.string(),
        " exists but is no directory"
    );
}

/******************************************************************************/
/**
 * Refuses settings that do not fit: the check() of the most derived settings struct of this
 * algorithm.
 */
void GOptimizationAlgorithmBase::checkSettings() const {
    this->checkSettings_();
}

/******************************************************************************/
/**
 * The copy constructor. There is no per-algorithm executor or consumer to copy: every
 * algorithm submits to the process-wide consumer held in GConsumerRegistry.
 *
 * @param cp A constant reference to another GOptimizationAlgorithmBase object
 */
GOptimizationAlgorithmBase::GOptimizationAlgorithmBase(const GOptimizationAlgorithmBase &cp)
  : Gem::Common::GReflectiveInterfaceBaseT<
        GOptimizationAlgorithmBase,
        Gem::Common::GCommonInterfaceT<GOptimizationAlgorithmBase>>(cp) {
    // All local data -- including the population and the
    // transient best_iteration_individuals_pq_ -- is copied from the single localMembers_() declaration,
    // the same machinery load_() uses, so this constructor cannot drift from the member list: plain
    // members are assigned, the cloneable containers are deep-cloned, halted_ is transferred via
    // .store(.load()) and the transient pq is copied.
    Gem::Common::g_load_members(this->localMembers_(), cp.localMembers_());

    // A copied algorithm starts a NEW run: its iteration offset reverts to the default
    // instead of inheriting a chaining offset from the source. It is set after g_load_members, which
    // copies the source's offset, so it cannot move into the initializer list.
    offset_ = DEFAULTOFFSET; // NOLINT(cppcoreguidelines-prefer-member-initializer)
}

/******************************************************************************/
namespace {
/**
 * A checkpoint file: the mnemonic of the algorithm that wrote it as its first field, then the
 * version and the commit of the Geneva that wrote it, then that algorithm with its population. The
 * mnemonic is read from the file, not from its name; the name
 * ("checkpoint-<mnemonic>-<iteration>-<fitness>-<base name>", checkpoint()) is a convention. The
 * version and the commit are not compared: a checkpoint of another commit loads when its format
 * fits, and a message about one that does not load names both Genevas (readCheckpointFile()).
 *
 * @tparam algorithm_ptr_type A non-owning shared_ptr when saving, a unique_ptr when loading
 */
template <typename algorithm_ptr_type>
struct GCheckpointFile {
    std::string mnemonic;          ///< The mnemonic of the algorithm that wrote the file
    std::string geneva_version;    ///< The version of the Geneva that wrote it (GEM_VERSION_STRING)
    std::string geneva_commit;     ///< The commit of the Geneva that wrote it (gemCommit())
    algorithm_ptr_type algorithm;  ///< The algorithm; empty when it is not read (serialize())
    std::string read_algorithm_of; ///< Loading only: the algorithm is read only for this mnemonic

    /**
     * @brief (De-)serializes the head (the mnemonic, the version and the commit) and -- when
     * saving, or when the head names read_algorithm_of -- the algorithm
     * @param ar The archive @param version The archive version (unused)
     */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] unsigned int version) {
        ar &Gem::Weft::make_nvp("mnemonic", mnemonic);
        ar &Gem::Weft::make_nvp("geneva_version", geneva_version);
        ar &Gem::Weft::make_nvp("geneva_commit", geneva_commit);
        if constexpr(not archive_type::is_saving) {
            if(mnemonic != read_algorithm_of) {
                return; // the head alone was asked for, or the caller reports the other algorithm
            }
        }
        ar &Gem::Weft::make_nvp("algorithm", algorithm);
    }
};

/// A checkpoint file as it is read
using GCheckpointRead = GCheckpointFile<std::unique_ptr<GOptimizationAlgorithmBase>>;

/**
 * @brief The Geneva a checkpoint was written by, and the one that reads it, for the message of a
 * checkpoint that does not load: "written by Geneva <version> (<commit>), this is <version>
 * (<commit>)". What the file did not yield is "unknown".
 *
 * @param cp What was read of the checkpoint
 * @return The text
 */
std::string bothGenevas(GCheckpointRead const &cp) {
    auto const known = [](std::string const &s) -> std::string {
        return s.empty() ? std::string{"unknown"} : s;
    };
    return "written by Geneva " + known(cp.geneva_version) + " (" + known(cp.geneva_commit) +
           "), this is " + GEM_VERSION_STRING + " (" + std::string(Gem::Common::gemCommit()) + ")";
}

/**
 * @brief Reads a checkpoint file: its head and, if the head names cp.read_algorithm_of, the algorithm.
 * If it cannot be read, the message names the Geneva that wrote it and this one first.
 *
 * @param cp_file The checkpoint file
 * @param ser_mode The serialization mode the file was written in
 * @param cp Receives what was read
 */
void readCheckpointFile(
    std::filesystem::path const &cp_file,
    Gem::Common::serializationMode ser_mode,
    GCheckpointRead &cp
) {
    std::string const data = Gem::Common::loadTextDataFromFile(cp_file);
    if(data.empty()) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "Cannot load the checkpoint file " << cp_file << '\n'
            << "The file is empty: it holds no checkpoint. Resume from another "
            << "checkpoint file." << '\n'
        );
    }

    // A checkpoint holds the algorithm AND its polymorphic population, so the concrete individual type
    // must be registered (compiled in, or loaded from an --individual module) before this point --
    // exactly like the networked wire; otherwise the codec throws deep inside (an unknown archive tag).
    // Translate that, and a file that is no checkpoint, into actionable guidance.
    try {
        Gem::Common::archiveFromString("checkpoint", cp, data, ser_mode);
    }
    catch(const std::exception &e) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << bothGenevas(cp) << '\n'
            << "Failed to read the checkpoint file " << cp_file << '\n'
            << "Underlying error: " << e.what() << '\n'
            << (cp.mnemonic.empty()
                    ? "The file does not begin with the algorithm that wrote it: it is no "
                      "checkpoint of this Geneva, or it is damaged.\n"
                    : "Either the file is incomplete or damaged, or the individual "
                      "(optimization-problem)\n"
                      "type stored in it is not available. In the second case resume with the "
                      "SAME individual\n"
                      "that wrote the checkpoint -- compiled in, or loaded via --individual "
                      "<path>.so -- built\n"
                      "against the same Geneva version.\n")
        );
    }
}

/**
 * @brief Refuses an individual that is marked processed without the results process() gives it:
 * process() stores a result for every criterion and applies the evaluation policy to each
 * (the transformed fitness), whatever the outcome. An individual marked processed with raw
 * results only (markAsProcessedWith()) would enter the run with a fitness no evaluation gave.
 * @param ind The individual
 * @param pos Its position in the population
 */
void requireCompleteEvaluation(Genome::GGenome const &ind, std::size_t pos) {
    if(not ind.is_processed()) {
        return;
    }
    for(auto const &[criterion, result] : ind.getStoredResults() | std::views::enumerate) {
        if(not result.transformedFitnessSet()) {
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer()
                << "The individual at position " << pos << " is marked as processed, but its"
                << " result " << criterion << " has not been through the evaluation policy." << '\n'
                << "Evaluate a known solution with process(), or with process(results) to "
                << "hand over its raw results; or leave it due, and the algorithm evaluates it."
                << '\n'
            );
        }
    }
}
} // namespace

/******************************************************************************/
/**
 * Performs the necessary administratory work of doing check-pointing. Special
 * work necessary for a given optimization algorithm may be performed in the
 * virtual function saveCheckpoint(), which is called by this function.
 *
 * @param is_better A boolean which indicates whether a better result was found
 */
void GOptimizationAlgorithmBase::checkpoint(bool is_better) const {
    // Determine a suitable name for the checkpoint file
    std::filesystem::path output_file;
    output_file = this->settings().checkpoint_directory /
                  std::filesystem::path(
                      "checkpoint-" + this->getAlgorithmMnemonic() + "-" +
                      (this->halted() ? "final" : Gem::Common::to_string(getIteration())) + "-" +
                      Gem::Common::to_string(bestGlobalFitness().transformed) + "-" +
                      this->settings().checkpoint_base_name
                  );

    // Save checkpoints if required by the user: only when a better solution was found (negative
    // interval), in regular intervals (positive interval), and the final result whenever the user
    // enabled checkpointing at all
    const bool do_save = (this->settings().checkpoint_interval < 0 && is_better) ||
                         (this->settings().checkpoint_interval > 0 &&
                          iteration_ % this->settings().checkpoint_interval == 0) ||
                         (this->settings().checkpoint_interval != 0 && this->halted());

    if(do_save) {
        // The checkpoint directory is created at the first actual write, by the file's
        // replacement (configuring an algorithm must not touch the filesystem -- see
        // GOptimizationAlgorithmSettings::check()).
        saveCheckpoint(output_file);

        // Remove the last checkoint file if requested by the user
        if(this->settings().checkpoint_overwrite && not cp_last_.empty() &&
           std::filesystem::exists(std::filesystem::path(cp_last_))) {
            std::filesystem::remove(std::filesystem::path(cp_last_));
        }

        // Record the name of the last known checkpoint file
        cp_last_ = output_file.string();
    }
}

/******************************************************************************/
/**
 * @brief Loads the state of a run from a checkpoint file. The settings of the job that resumes it
 * (jobSettings_(): halt criteria, checkpoint settings, threads, report interval, pluggable
 * monitors) are kept: they come from this job's configuration, command line and registrations, not
 * from the checkpoint.
 *
 * @param cp_file The path to the checkpoint file to be loaded
 */
void GOptimizationAlgorithmBase::loadCheckpoint(std::filesystem::path const &cp_file) {
    // The algorithm that wrote the file is its first field; the rest is read only if it is ours
    GCheckpointRead cp;
    cp.read_algorithm_of = this->getAlgorithmMnemonic();
    readCheckpointFile(cp_file, this->settings().checkpoint_format, cp);
    if(cp.mnemonic != cp.read_algorithm_of) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "The checkpoint file " << cp_file << '\n'
            << "was written by the algorithm " << cp.mnemonic << ", not by this one ("
            << cp.read_algorithm_of << ")." << '\n'
            << "Resume it with the algorithm that wrote it." << '\n'
        );
    }
    Gem::Common::checkThat(
        nullptr != cp.algorithm,
        "The checkpoint file ",
        cp_file.string(),
        " holds no algorithm"
    );

    // The job's own settings outlive what the checkpoint says about them (see jobSettings_()).
    auto job_settings = this->jobSettings_();
    auto const kept = std::apply(
        [](auto const &...setting) { return std::make_tuple(setting...); },
        job_settings
    );
    this->load_(cp.algorithm.get());
    job_settings = kept;

    // A population shares ONE problem policy in memory (optimization direction, evaluation policy,
    // constraint), but the archive stores a copy with every individual, so after deserialization each
    // individual holds its own. Re-share the first individual's policy, so that a setter called on one
    // individual changes the rules for every candidate again, as it did before the checkpoint.
    if(not this->empty()) {
        auto const shared_policy = population_.at(0)->getPolicy();
        for(auto &ind : population_) {
            ind->setPolicy(shared_policy);
        }
    }

    // The population (with its OA-owned scratch: personality + adaption / swarm / CG POD blocks) has
    // just been restored. Mark the run as resumed so the upcoming setup PRESERVES that scratch instead
    // of re-seeding it (the flag is set AFTER load_(), so it is unaffected by deserialization, and is
    // cleared once setup has consumed it). The genome carries the optimization forward; this keeps the
    // evolved tuning state in place across the resume.
    resumed_from_checkpoint_ = true;
}

/******************************************************************************/
/**
 * Checks whether the optimization process has been halted, because the halt() function
 * has returned "true"
 *
 * @return A boolean indicating whether the optimization process has been halted
 */
bool GOptimizationAlgorithmBase::halted() const {
    return halted_;
}

/******************************************************************************/
/**
 * @brief The shared population precondition of the floating-point-only algorithms (CGD, Nelder-Mead):
 * requires a non-empty population whose first individual carries at least one active floating-point
 * parameter, and logs a note when integer/boolean parameters ride along (such an algorithm leaves
 * them unchanged).
 *
 * @param algorithm_name The calling algorithm's class name, used in the error/log texts
 * @return The number of active floating-point parameters of the first individual
 */
std::size_t
GOptimizationAlgorithmBase::requireFloatingPointGenome_(const std::string &algorithm_name) const {
    requireIndividuals_();

    const std::size_t n_fp_parms = population_.at(0)->countFpParameters(ActivityMode::ADAPTED);

    if(n_fp_parms == 0) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "In " << algorithm_name << "::adjustPopulation():" << '\n'
            << "No floating point parameters in individual." << '\n'
        );
    }

    // A floating-point-only algorithm leaves any integer / boolean parameters unchanged -- this is
    // normal, user-expected behaviour, so it is merely logged (not warned about).
    auto const &ind0 = (*population_.at(0));
    const std::size_t n_int_parms = ind0.countParameters<std::int32_t>(ActivityMode::ADAPTED);
    const std::size_t n_bool_parms = ind0.countParameters<bool>(ActivityMode::ADAPTED);
    if(n_int_parms + n_bool_parms > 0) {
        GEM_LOGGER << "In " << algorithm_name << "::adjustPopulation_(): Note:" << '\n'
                   << "The individual carries " << n_int_parms << " integer and " << n_bool_parms
                   << " boolean parameter(s) alongside " << n_fp_parms
                   << " floating point parameter(s)." << '\n'
                   << "The algorithm only operates on the floating point parameters;" << '\n'
                   << "the non-floating-point parameters are left unchanged." << '\n'
                   << GEM_LOGGING;
    }

    return n_fp_parms;
}

/******************************************************************************/
/**
 * @brief Refuses a population without an individual, or with an empty handle, with one message that
 * names the algorithm: every algorithm builds its population from the individuals it is given.
 */
void GOptimizationAlgorithmBase::requireIndividuals_() const {
    Gem::Common::checkThat(
        not this->empty(),
        "The algorithm \"",
        this->getAlgorithmName(),
        "\" got no individual to start from. Add at least one before the call to optimize()."
    );
    auto const empty_handle =
        std::ranges::find_if(population_, [](auto const &p) { return p == nullptr; });
    Gem::Common::checkThat(
        empty_handle == population_.end(),
        "The algorithm \"",
        this->getAlgorithmName(),
        "\" got an empty handle in place of an individual at position ",
        std::distance(population_.begin(), empty_handle)
    );
}

/******************************************************************************/
/**
 * @brief Brings the population to @p n_slots individuals: cuts slots from the end, or appends clones
 * of the first individual, due for evaluation, and with SlotFill::RANDOM randomly initialised. The
 * slots that stay are not touched.
 *
 * @param n_slots The number of individuals the population holds afterwards (at least one)
 * @param fill How the appended slots are filled
 */
void GOptimizationAlgorithmBase::resizePopulation_(std::size_t n_slots, SlotFill fill) {
    requireIndividuals_();
    Gem::Common::checkThat(
        n_slots > 0,
        "The algorithm \"",
        this->getAlgorithmName(),
        "\" was asked for a population of size 0."
    );

    std::size_t const n_before = this->size();
    population_.resize(std::min(n_slots, n_before));
    while(population_.size() < n_slots) {
        population_.push_back(population_.front()->clone());
    }
    for(auto const &slot : population_ | std::views::drop(n_before)) {
        if(fill == SlotFill::RANDOM) {
            slot->randomInit(ActivityMode::ADAPTED);
        }
        slot->mark_as_due_for_processing();
    }
}

/******************************************************************************/
/**
 * @brief Resets the class to the state before the optimize call.
 */
void GOptimizationAlgorithmBase::resetToOptimizationStart() {
    resetToOptimizationStart_();
}

/******************************************************************************/
/**
 * @brief Resets the class to the state before the optimize call. This will in
 * particular erase all individuals stored in this class and clear the list
 * of best individuals. Please note that a subsequent call to optimize will
 * result in an error, unless you add new individuals. The purpose of this
 * function is allow repeated optimization with the same settings, but different
 * starting points. Actual implementations of optimization algorithms derived
 * from this class may have to perform additional work by overloading (and
 * calling) this function. Since this function will also reset the executor,
 * unless you register a new executor, calling this function will result in
 * the default executor being used.
 */
void GOptimizationAlgorithmBase::resetToOptimizationStart_() {
    this->clear(); // Remove all individuals found in this population

    iteration_ = 0;                      // The current iteration
    best_global_individuals_pq_.clear(); // A priority queue with the best individuals found so far
    best_iteration_individuals_pq_
        .clear(); // A priority queue with the best individuals of a given iteration

    best_known_primary_fitness_ = Fitness{};   // The best primary fitness found so far
    best_current_primary_fitness_ = Fitness{}; // The best primary fitness of the current iteration

    stall_counter_ = 0; // Counts the number of iterations without improvement
    n_evaluations_ = 0; // The evaluations of the run

    halted_ = true; // Also means: No optimization is currently running
    resumed_from_checkpoint_ =
        false; // The state a checkpoint supplied is gone: the next run starts its records anew
    continues_run_ = false;
}

/******************************************************************************/
/**
 * This function encapsulates some common functionality of iteration-based
 * optimization algorithms. E.g., they all need a loop that stops if some
 * predefined criterion is reached. This function is also the main entry
 * point for all optimization algorithms.
 *
 * @param offset Specifies the iteration number to start with (non-zero when resuming from a
 *   checkpoint file; the later algorithms of a GOptimizer chain start at 0, see getChainOffset())
 * @return This object, after the optimization run has completed
 */
// NOLINTNEXTLINE(readability-function-size) -- the single top-level optimization lifecycle driver (setup, the init/cycle/checkpoint/halt loop, teardown) shared by every optimization algorithm; splitting the sequenced setup->loop->teardown would scatter one coherent control-flow entry point
GOptimizationAlgorithmBase &GOptimizationAlgorithmBase::optimize(std::uint32_t offset) {
    // A setting changed through settings() since the last check is checked now
    this->checkSettings();

    // The archives hold as many individuals as the settings say
    best_global_individuals_pq_.setMaxSize(this->settings().n_record_best_individuals);
    best_iteration_individuals_pq_.setMaxSize(this->settings().n_record_best_individuals);

    // Reset the generation counter
    iteration_ = offset;

    // Set the iteration offset
    offset_ = offset;

    // A job resumed from a checkpoint goes on with a run that is past its first iteration
    continues_run_ = resumed_from_checkpoint_;

    // A new run takes over the individuals it is given in the form of the hand-over
    if(not resumed_from_checkpoint_) {
        acceptHandOver_();
    }

    // Store any *clean* individuals that have been added to this algorithm
    // in the priority queue. This happens so that best individuals from a
    // previous "chained" optimization run aren't lost. A run resumed from a checkpoint goes on
    // with the archive the checkpoint holds: its population was offered to it in the iteration
    // that wrote the checkpoint, and offering it again would admit individuals the archive left out.
    if(not resumed_from_checkpoint_) {
        addCleanStoredBests(best_global_individuals_pq_);
    }

    // An individual that arrives evaluated (a seed, a population handed over, a checkpoint) keeps
    // its result and is not evaluated again, so its result must be complete
    for(auto const &[pos, ind] : population_ | std::views::enumerate) {
        requireCompleteEvaluation(*ind, static_cast<std::size_t>(pos));
    }

    // Resize the population to the desired size and do some error checks.
    // This function will also check that individuals have indeed been registered
    adjustPopulation_();

    // The individuals' settings, too, may have been changed through settings() since they were read
    for(auto const &ind : population_) {
        ind->settings().check();
    }

    // A checkpoint holds the individuals, so their classes must be registered for archives. Say so
    // now (tagOf() names the missing line), not after the first iteration at the first checkpoint.
    if(this->settings().checkpoint_interval != 0) {
        for(auto const &ind : population_) {
            static_cast<void>(
                Gem::Weft::GPolymorphicRegistry<Genome::GGenome::gemfony_common_root_t>::tagOf(*ind)
            );
        }
    }

    // A new run builds the run state of its algorithm; a run resumed from a checkpoint goes on with
    // the state the checkpoint holds
    if(not resumed_from_checkpoint_) {
        initRunState_();
    }

    // Set the individual's personalities (some algorithm-specific information needs to be stored
    // in individuals. Optimization algorithms need to re-implement this function to add
    // the required functionality.)
    setIndividualPersonalities();
    markIndividualPositions();

    // Emit the info header, unless we do not want any info (parameter 0).
    // Note that this call needs to come after the initialization, so we have the
    // complete set of individuals available.
    //! [monitors:info-cycle#1]
    if(this->settings().report_interval) {
        informationUpdate(InfoMode::INIT);
    }
    //! [monitors:info-cycle#1]

    // We want to know if no better values were found for a longer period of time. A run resumed
    // from a checkpoint goes on with the best-so-far records and the stall counter it holds: they
    // belong to the state of the run, which started before this job.
    if(not resumed_from_checkpoint_) {
        double const worst_case = population_.at(0)->getWorstCase();
        best_known_primary_fitness_ = Fitness{.raw = worst_case, .transformed = worst_case};
        best_current_primary_fitness_ = Fitness{.raw = worst_case, .transformed = worst_case};

        stall_counter_ = 0;
        n_evaluations_ = 0;
    }

    // Give derived classes the opportunity to perform any other necessary preparatory work.
    init();

    // The resume marker has now been consumed by the setup (which preserved the restored scratch and
    // run state). Clear it so the remainder of the run -- and any subsequent algorithm in a
    // GOptimizer chain -- treats the scratch as ordinary OA-owned state (seeded / reset normally).
    resumed_from_checkpoint_ = false;

    // Let the algorithm know that the optimization process hasn't been halted yet.
    halted_ = false; // general halt criterion

    // The time limit of the run starts now
    run_time_limit_ = Gem::Common::GTimeLimit{this->settings().max_duration.value};

    // Initialize a file-clock start time for the touchHalt feature, which compares it against a
    // termination file's last_write_time() (both are std::filesystem::file_time_type). C++20's
    // std::chrono::file_clock::now() reads the filesystem clock directly -- no need to create, stat and
    // remove a marker file, which, with one fixed name in the working directory, would race when
    // several algorithms start concurrently.
    file_start_time_ = std::chrono::file_clock::now();

    // With a limit on evaluations the first iteration must fit into it (the others are checked by
    // halt() before they start); throws if it does not, or if the algorithm cannot state its count
    bool first_of_job = true;

    // A run resumed from a checkpoint goes on only while its halt criteria allow it: one resumed
    // from the final checkpoint of a run that has ended, under the limits it ended by, does no
    // further iteration
    halted_ = continues_run_ && halt();

    //! [geneva.oa.cycle]
    while(not halted_) {
        // The evaluations this iteration may request, if a limit on evaluations is set
        std::uint64_t const announced =
            maxEvaluationsHaltSet() ? announcedEvaluations_(first_of_job) : 0;
        std::uint64_t const evaluations_before = n_evaluations_;
        first_of_job = false;

        // Let all individuals know the current iteration
        markIteration();

        // Update fitness values and the stall counter
        updateStallCounter((best_current_primary_fitness_ = cycleLogic_()));

        // An iteration that requested more than it announced breaks the limit's guarantee
        if(maxEvaluationsHaltSet() && n_evaluations_ - evaluations_before > announced) {
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer()
                << "The algorithm " << this->getAlgorithmMnemonic() << " announced " << announced
                << " evaluations for iteration " << iteration_ << '\n'
                << "but requested " << (n_evaluations_ - evaluations_before)
                << ", so the limit max_evaluations cannot be kept." << '\n'
            );
        }

        // Let all individuals know their position, before the archives, the checkpoint and the
        // monitors see them
        markIndividualPositions();

        // Add the best individuals to the best_global_individuals_pq_
        // and best_iteration_individuals_pq_ vectors
        updateGlobalBestsPQ_(best_global_individuals_pq_);
        updateIterationBestsPQ_(best_iteration_individuals_pq_);

        // Check for a better value and checkpoint, if necessary and requested.
        checkpoint(progress());

        // Give derived classes an opportunity to act on stalls. NOTE that no action
        // may be taken that affects the "dirty" state of individuals
        if(stallCounterThresholdReached()) {
            actOnStalls_();
        }

        // We want to provide feedback to the user in regular intervals.
        // Set the reportGeneration_ variable to 0 in order not to emit
        // any information at all.
        //! [monitors:info-cycle#2]
        if(this->settings().report_interval &&
           (iteration_ % this->settings().report_interval == 0)) {
            informationUpdate(InfoMode::ITERATION);
        }
        //! [monitors:info-cycle#2]

        // update the iteration_ counter
        iteration_++;

        // Ask the halt criteria whether to go on
        halted_ = halt();
    }

    // Write the final checkpoint. halted_ is set at the end of the loop body, AFTER the
    // in-loop checkpoint() call, so the in-loop calls never see halted() == true --
    // without this post-loop call the "final" checkpoint (see checkpoint()'s halted()
    // branch and the "final" file-name tag) would never be written at all. checkpoint()
    // itself gates on the user having enabled checkpointing (checkpoint_interval != 0). The
    // loop has already counted on to the iteration that would come next: the final
    // checkpoint holds the last iteration that ran, as a numbered one does, so that a
    // resume (GOptimizer: the checkpoint's iteration + 1) starts right after it instead of
    // skipping one.
    --iteration_;
    checkpoint(progress());
    ++iteration_;
    //! [geneva.oa.cycle]

    // Give derived classes the opportunity to perform any remaining clean-up work
    finalize();

    // Finalize the info output
    //! [monitors:info-cycle#3]
    if(this->settings().report_interval) {
        informationUpdate(InfoMode::END);
    }
    //! [monitors:info-cycle#3]

    // The population leaves the run in the form of the hand-over
    handOver_();

    return *this;
}

/******************************************************************************/
/**
 * @brief The run of optimize() without an offset
 * @return This object, after the optimization run has completed
 */
GOptimizationAlgorithmBase &GOptimizationAlgorithmBase::optimize_() {
    return this->optimize(0);
}

/******************************************************************************/
/**
 * @brief Takes over the individuals a new run starts from: refuses an empty population and an
 * individual that carries an algorithm's scratch (a giver must clear it, see handOver_() and the
 * accessors of the bests), and brings them into hand-over order. A set handed over by another run is in that order already; the
 * individuals a user adds may stand in any order.
 */
void GOptimizationAlgorithmBase::acceptHandOver_() {
    requireIndividuals_();
    auto const with_scratch = std::ranges::find_if(population_, [](auto const &ind) {
        return not ind->scratch().empty();
    });
    Gem::Common::checkThat(
        with_scratch == population_.end(),
        "The algorithm \"",
        this->getAlgorithmName(),
        "\" was given an individual at position ",
        std::distance(population_.begin(), with_scratch),
        " that carries the scratch of an optimization algorithm. A run hands its individuals on "
        "without it; an individual taken from a running algorithm is cleared with "
        "resetPersonality()."
    );
    orderForHandOver(population_);
}

/******************************************************************************/
/**
 * @brief Hands the population over at the end of a run: clears every individual's algorithm scratch
 * (its personality and data blocks) and the submission role the algorithm gave it, and brings the
 * population into hand-over order.
 */
void GOptimizationAlgorithmBase::handOver_() {
    resetIndividualPersonalities();
    for(auto const &ind : population_) {
        ind->setSubstitutable(true);
    }
    orderForHandOver(population_);
}

/******************************************************************************/
/**
 * Emits information specific to this class (basic information in each iteration
 * plus some user-defined information via pluggable optimization monitors)
 *
 * @param im The information mode (INIT, ITERATION or END)
 */
void GOptimizationAlgorithmBase::informationUpdate(InfoMode const &im) {
    // Each line is flushed: in a file that holds stdout and stderr (a batch job's output), a line
    // left in stdout's buffer would be torn by a message the logger writes after it
    switch(im) {
    case Gem::Geneva::InfoMode::INIT:
        std::cout << "Starting an optimization run with algorithm \"" << this->getAlgorithmName()
                  << "\"" << '\n'
                  << std::flush;
        break;

    case Gem::Geneva::InfoMode::ITERATION: {
        // We output raw values here, as this is likely what the user is interested in. Each value
        // has six significant digits ({:g}, the default of a stream).
        auto const [current_raw, current_transformed] = this->bestIterationFitness();
        auto const [known_raw, known_transformed] = this->bestGlobalFitness();
        std::cout << std::format(
                         "{}: ({:g}, {:g}) // best past: ({:g}, {:g})\n",
                         this->getIteration(),
                         current_raw,
                         current_transformed,
                         known_raw,
                         known_transformed
                     )
                  << std::flush;
    } break;

    case Gem::Geneva::InfoMode::END:
        std::cout << "End of optimization reached in algorithm \"" << this->getAlgorithmName()
                  << "\"" << '\n'
                  << std::flush;
        break;
    };

    // Perform any action defined by the user through pluggable monitor objects
    for(auto const &pm_ptr : pluggable_monitors_cnt_) {
        pm_ptr->observe(im, *this);
    }
}

/******************************************************************************/
/**
 * Checks whether a better solution was found. If so, the stall_counter_
 * variable will have been set to 0
 *
 * @return true if the current iteration improved on the best known fitness, false otherwise
 */
bool GOptimizationAlgorithmBase::progress() const {
    return (0 == stall_counter_);
}

/******************************************************************************/
/**
 * @brief Allows to register a pluggable optimization monitor. Note that this
 * function shares ownership of the monitor -- it is held by shared_ptr and kept alive while registered.
 *
 * @param pluggable_om A shared pointer to the pluggable optimization monitor to be registered (must not be empty)
 */
void GOptimizationAlgorithmBase::registerMonitor(
    const std::shared_ptr<GMonitorBase> &pluggable_om
) {
    if(pluggable_om) {
        pluggable_monitors_cnt_.push_back(pluggable_om);
    }
    else {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "Tried to register empty pluggable optimization monitor" << '\n'
        );
    }
}

/************************************************************************/
/**
 * @brief Allows to reset the local pluggable optimization monitors
 */
void GOptimizationAlgorithmBase::resetMonitors() {
    pluggable_monitors_cnt_.clear();
}

/******************************************************************************/
/**
 * @brief Allows to check whether pluggable optimization monitors were registered
 *
 * @return A boolean indicating whether at least one pluggable optimization monitor is registered
 */
bool GOptimizationAlgorithmBase::hasMonitors() const {
    return not pluggable_monitors_cnt_.empty();
}

/******************************************************************************/
/**
 * Retrieves the configured size of the population
 *
 * @return The configured size of the population
 */
std::size_t GOptimizationAlgorithmBase::configuredPopulationSize() const {
    return this->configuredPopulationSize_();
}

/******************************************************************************/
/**
 * @brief Adds an individual to the population; a null pointer is refused
 *
 * @param individual The individual
 */
void GOptimizationAlgorithmBase::push_back(std::unique_ptr<Genome::GGenome> individual) {
    Gem::Common::checkThat(individual != nullptr, "An algorithm was given a null individual");
    population_.push_back(std::move(individual));
}

/******************************************************************************/
/** @brief @return The number of individuals in the population */
std::size_t GOptimizationAlgorithmBase::size() const noexcept {
    return population_.size();
}

/******************************************************************************/
/** @brief @return Whether the population is empty */
bool GOptimizationAlgorithmBase::empty() const noexcept {
    return population_.empty();
}

/******************************************************************************/
/** @brief Drops the individuals of the population */
void GOptimizationAlgorithmBase::clear() noexcept {
    population_.clear();
}

/******************************************************************************/
/**
 * Retrieves the number of evaluations this run has requested so far: every individual the
 * algorithm handed over for evaluation, through courtier or evaluated by itself. A run resumed from
 * a checkpoint goes on with the count of the checkpoint. A consumer's resubmission or retry of one
 * requested evaluation is not counted again.
 *
 * @return The number of evaluations of the run so far
 */
std::uint64_t GOptimizationAlgorithmBase::getNEvaluations() const {
    return n_evaluations_;
}

/******************************************************************************/
/**
 * Adds evaluations to the count of the run (see getNEvaluations()).
 *
 * @param n_evaluations The number of evaluations to add
 */
void GOptimizationAlgorithmBase::countEvaluations_(std::uint64_t n_evaluations) {
    n_evaluations_ += n_evaluations;
}

/******************************************************************************/
/**
 * Retrieve the current iteration of the optimization run
 *
 * @return The current iteration of the optimization run
 */
std::uint32_t GOptimizationAlgorithmBase::getIteration_() const {
    return iteration_;
}

/******************************************************************************/
/**
 * Returns the current offset used to calculate the current iteration. This
 * is identical to the iteration the optimization starts with.
 *
 * @return The starting iteration offset (non-zero when resuming from a checkpoint; the later
 *   algorithms of a GOptimizer chain start at 0, see getChainOffset())
 */
std::uint32_t GOptimizationAlgorithmBase::getStartIteration() const {
    return offset_;
}

/******************************************************************************/
/**
 * Sets the number of iterations of a GOptimizer chain that ran before this algorithm. GOptimizer
 * sets it before each algorithm of its chain runs; an algorithm that runs alone keeps 0. It is part
 * of the state of the run, so a checkpoint carries it: a run resumed from a checkpoint of a later
 * algorithm of a chain knows where in the chain it stands (GMonitorStream counts its rows through
 * the chain).
 *
 * @param chain_offset The iterations of the chain before this algorithm
 */
void GOptimizationAlgorithmBase::setChainOffset(std::uint32_t chain_offset) {
    chain_offset_ = chain_offset;
}

/******************************************************************************/
/**
 * The number of iterations of a GOptimizer chain that ran before this algorithm (setChainOffset()):
 * its own iteration plus this number is its iteration counted through the chain.
 *
 * @return The iterations of the chain before this algorithm
 */
std::uint32_t GOptimizationAlgorithmBase::getChainOffset() const {
    return chain_offset_;
}

/******************************************************************************/
/**
 * Retrieves the current number of failed optimization attempts
 *
 * @return The current stall counter (number of consecutive improvement-free iterations)
 */
std::uint32_t GOptimizationAlgorithmBase::getStallCounter() const {
    return stall_counter_;
}

/******************************************************************************/
/**
 * Retrieve the best value found in the entire optimization run so far
 *
 * @return The best raw and transformed fitness found so far
 */
Fitness GOptimizationAlgorithmBase::bestGlobalFitness() const {
    // The single source of the best-known fitness: the same member the stall counter and the
    // quality-threshold halt use (serialized, initialized to the worst case at optimization
    // start). Reading the best-individuals priority queue here instead would create a second
    // source of truth -- and throw on an empty queue (e.g. for a checkpoint file name written
    // before the first iteration completes).
    return best_known_primary_fitness_;
}

/******************************************************************************/
/**
 * Retrieves the best value found in the current iteration
 *
 * @return The best raw and transformed fitness found in the current iteration
 */
Fitness GOptimizationAlgorithmBase::bestIterationFitness() const {
    return best_current_primary_fitness_;
}

/******************************************************************************/
/**
 * @brief Retrieve the number of processable items in the current iteration.
 *
 * @return The number of processable items in the current iteration
 */
std::size_t GOptimizationAlgorithmBase::getNProcessableItems() const {
    return getNProcessableItems_();
}

/******************************************************************************/
/**
 * Retrieve the number of processable items in the current iteration. This function should
 * be overloaded for derived classes. It is used to determine a suitable wait factor for
 * networked execution.
 *
 * @return The number of processable items in the current iteration
 */
std::size_t GOptimizationAlgorithmBase::getNProcessableItems_() const {
    return this->size();
}

/******************************************************************************/
/**
	 * @brief Adds the individuals of this iteration to a (global) priority queue. The
	 * queue will be sorted by the first evaluation criterion of the individuals
	 * and may either have a limited or unlimited size, depending on user-settings
	 *
	 * @param best_individuals The priority queue to which the current population's individuals are added (best ones are cloned in)
	 */
void GOptimizationAlgorithmBase::updateGlobalBestsPQ_(
    Genome::GGenomeFixedSizePriorityQueue &best_individuals
) {
    constexpr bool DO_NOT_REPLACE = false;

    checkThat(not this->empty(), "Tried to retrieve the best individuals of an empty population");

    // We simply offer all individuals to the archive -- it admits only the processed ones, keeps only
    // the best, and holds independent copies, so a later generation cannot mutate what was recorded.
    // Unless the queue has an unlimited size, it will be trimmed to its maximum allowed size.
    best_individuals.addClone(population_, DO_NOT_REPLACE);
}

/******************************************************************************/
/**
	 * @brief Adds the individuals of this iteration to a (per-iteration) priority queue. The
	 * queue will be sorted by the first evaluation criterion of the individuals
	 * and may either have a limited or unlimited size, depending on user-
	 * settings
	 *
	 * @param best_individuals The priority queue to which the current population's individuals are added (cloned in, replacing prior content)
	 */
void GOptimizationAlgorithmBase::updateIterationBestsPQ_(
    Genome::GGenomeFixedSizePriorityQueue &best_individuals
) {
    constexpr bool REPLACE = true;

    checkThat(not this->empty(), "Tried to retrieve the best individuals of an empty population");

    // We simply offer all individuals to the archive. They will automatically be sorted.
    best_individuals.addClone(population_, REPLACE);
}

/******************************************************************************/
/**
	 * @brief If individuals have been stored in this population, they are added to the
	 * priority queue. This happens before the optimization cycle starts, so that
	 * best individuals from a previous "chained" optimization run aren't lost.
	 * Only those individuals are stored in the priority queue that do not have the
	 * "dirty flag" set.
	 *
	 * @param best_individuals The priority queue to which the already-processed (clean) individuals of this population are added
	 */
void GOptimizationAlgorithmBase::addCleanStoredBests(
    Genome::GGenomeFixedSizePriorityQueue &best_individuals
) {
    // We simply offer every individual of this population to the archive: it admits only the
    // processed ones (its own isValid() rule), keeps only the best, and stores independent copies --
    // this population goes on evolving and must not be aliased by the archive. Unless the queue has
    // an unlimited size, it will be trimmed to its maximum allowed size.
    for(auto const &ind_ptr : population_) {
        best_individuals.addClone(ind_ptr);
    }
}

/******************************************************************************/
/**
 * Determines whether this is the first iteration of the run as a whole. A job resumed from a
 * checkpoint goes on with a run that is past its first iteration, so its first iteration is none:
 * the population, the bests and the run state of the algorithm come from the checkpoint.
 *
 * @return A boolean indicating whether this is the first iteration of the run
 */
bool GOptimizationAlgorithmBase::inFirstIteration() const {
    return iteration_ == offset_ && not continues_run_;
}

/******************************************************************************/
/**
 * Determines whether the run as a whole is past its first iteration; in a job resumed from a
 * checkpoint it always is (see inFirstIteration()).
 *
 * @return A boolean indicating whether the run is past its first iteration
 */
bool GOptimizationAlgorithmBase::afterFirstIteration() const {
    return not inFirstIteration();
}

/******************************************************************************/
/**
 * @brief Checks whether a checkpoint file was written by an algorithm with our own mnemonic.
 * The mnemonic is read from the file (its first field), not from the file name.
 *
 * @param p The path to the checkpoint file whose algorithm is to be checked
 * @return A boolean indicating whether the file's algorithm mnemonic matches this algorithm's
 */
bool GOptimizationAlgorithmBase::checkpointFits(const std::filesystem::path &p) const {
    GCheckpointRead cp; // no read_algorithm_of: the head alone is read
    readCheckpointFile(p, this->settings().checkpoint_format, cp);
    return cp.mnemonic == this->getAlgorithmMnemonic();
}

/******************************************************************************/
/**
	 * Submits the sub-range [start, end) of @p work_items to the one process-wide consumer for
	 * evaluation. Note that the returned "is_complete" and "has_errors" may both be true, i.e. all
	 * items may have returned, but there were errors in some or all of them.
	 *
	 * @param work_items The work-item vector whose sub-range is submitted (reconciled in place)
	 * @param start The (inclusive) start index of the range to evaluate
	 * @param end The (exclusive) end index of the range to evaluate
	 * @return A struct which indicates whether all items have returned ("is_complete") and whether there were errors ("has_errors")
	 */
Gem::Courtier::submission_status_t GOptimizationAlgorithmBase::workOn(
    std::vector<std::unique_ptr<Genome::GGenome>> &work_items,
    std::size_t start,
    std::size_t end
) {
    // All submission goes through courtier's span+policy path. init() guarantees the process
    // consumer is established (registered explicitly, or the lazily-built local default).
    return this->workOnViaConsumer_(work_items, start, end);
}

/******************************************************************************/
/**
 * Erases the individuals an evaluation outside courtier left unusable -- still flagged DO_PROCESS, or
 * error-flagged -- from the population (see the header).
 *
 * @param status The status reported by the evaluation
 */
void GOptimizationAlgorithmBase::discardUnusableItems_(
    const Gem::Courtier::submission_status_t &status
) {
    if(not status.is_complete) {
        std::erase_if(population_, [](const std::unique_ptr<Genome::GGenome> &p) -> bool {
            return (p->getProcessingStatus() == Gem::Courtier::processingStatus::DO_PROCESS);
        });
    }

    if(status.has_errors) {
        std::erase_if(population_, [](const auto &p) -> bool { return p->has_errors(); });
    }
}

/******************************************************************************/
/**
 * Submits the population's [start, end) range for evaluation. The population element IS the work item
 * (a Genome::GGenome carrying its own OA scratch), so the population vector is the submission
 * vector: workOn() submits a span over the live sub-range and reconciles it in place. No move-out /
 * move-back is needed -- the scratch rides along on each individual untouched.
 *
 * @param start The index of the first individual in the population to be evaluated
 * @param end One past the index of the last individual to be evaluated (range is [start, end))
 * @return A struct indicating whether all items returned ("is_complete") and whether there were errors ("has_errors")
 */
Gem::Courtier::submission_status_t
GOptimizationAlgorithmBase::workOnPopulation(std::size_t start, std::size_t end) {
    return this->workOn(population_, start, end);
}

/******************************************************************************/
/**
 * Submit through courtier's span+policy executor. The algorithm passes the contiguous sub-range
 * [start, end) it wants evaluated; we submit a std::span over exactly that range. The span aliases the
 * live population sub-range, so results -- and any cloned refills, written in place over the slot --
 * land directly in the population: no subset copy and no write-back. Only the individuals of the range
 * that are due for processing (changed since their last evaluation) are evaluated; the others keep
 * their results. The policy is chosen per algorithm via
 * getSubmissionPolicy_(): clone-on-partial-return for the tolerant population-based OAs, full-success-
 * or-fatal for the need-all OAs.
 *
 * @param work_items The work-item vector whose sub-range is submitted (reconciled in place)
 * @param start The index of the first work item in the contiguous sub-range to submit
 * @param end One past the index of the last work item to submit (range is [start, end), clamped to the vector size)
 * @return A struct indicating whether all items returned ("is_complete") and whether there were errors ("has_errors")
 */
Gem::Courtier::submission_status_t GOptimizationAlgorithmBase::workOnViaConsumer_(
    std::vector<std::unique_ptr<Genome::GGenome>> &work_items,
    std::size_t start,
    std::size_t end
) {
    // Clamp the requested range to the population and bail out if it is empty.
    end = std::min(end, work_items.size());
    if(end <= start) {
        return Gem::Courtier::submission_status_t{.is_complete = true, .has_errors = false};
    }

    // Submit a span over exactly [start, end); it aliases the population sub-range, so results + any
    // cloned refills are written straight into work_items[start..end). The algorithm is
    // transport-agnostic: it submits through the one process-wide consumer and gets back a fully
    // reconciled span. The submission policy is the algorithm's choice (clone-on-partial-return vs
    // full-success-or-fatal).
    std::span<std::unique_ptr<Genome::GGenome>> const sp(work_items.data() + start, end - start);
    // Only the individuals that are due are evaluated; an unchanged one keeps its result
    this->countEvaluations_(
        static_cast<std::uint64_t>(std::ranges::count_if(sp, [](const auto &it) {
            return it && it->is_due_for_processing();
        }))
    );
    const auto consumer = this->consumerForSubmission_();
    consumer->processBatch(sp, this->getSubmissionPolicy_());

    const bool has_errors =
        std::ranges::any_of(sp, [](const auto &it) { return it && it->has_errors(); });
    return Gem::Courtier::submission_status_t{.is_complete = true, .has_errors = has_errors};
}

/******************************************************************************/
/**
 * @brief Returns the one process-wide consumer and enables its late-return buffer (sized to roughly one
 * generation).
 *
 * The algorithm is transport-agnostic: it neither builds nor selects a consumer. It asks for the process
 * consumer, which the launcher established; an algorithm run without one (a standalone algorithm, a
 * test) gets the default consumer from Geneva's module (Gem::Courtier::ensureProcessConsumer()). Then it
 * applies the only consumer setting that is genuinely the algorithm's, its late-return budget.
 *
 * @return The shared consumer this algorithm submits through
 */
std::shared_ptr<Gem::Courtier::GBaseConsumerT<Genome::GGenome>>
GOptimizationAlgorithmBase::consumerForSubmission_() {
    auto consumer =
        Gem::Courtier::ensureProcessConsumer<Genome::GGenome>(Gem::Geneva::consumerModules());
    // Enable the late-return buffer -- but ONLY for algorithms that actually reap late returns
    // (reapsLateReturns()); a non-reaping algorithm (gradient descent, parameter scan, ...) passes cap 0
    // so nothing is retained on its behalf. For a reaper the cap scales with the live population
    // (cap_factor x size) so it is independent of how a generation is chunked into submission batches;
    // cap_factor 0 also disables buffering. TTL and cap_factor are configurable (see
    // the settings late_return_ttl and late_return_cap_factor). Idempotent: re-setting the knobs each
    // submission is harmless.
    const std::size_t cap =
        this->reapsLateReturns()
            ? static_cast<std::size_t>(
                  this->settings().late_return_cap_factor * static_cast<double>(this->size())
              )
            : 0;
    consumer->enableLateReturns(cap, this->settings().late_return_ttl);
    return consumer;
}

/******************************************************************************/
/**
 * @brief Drains the consumer's late-return buffer and returns only the late returns that are SAFE TO
 * INTEGRATE. See the header for the full contract; in short this is the single, algorithm-agnostic gate
 * every OA reaps late returns through, applying a VALIDITY filter (clean successes only) and a LINEAGE
 * de-duplication (drop a return whose submission UUID is already live or duplicated within the batch).
 *
 * @return A vector of integrable (clean, de-duplicated) late-returned individuals the consumer buffered
 */
std::vector<std::unique_ptr<Genome::GGenome>> GOptimizationAlgorithmBase::getOldWorkItems() const {
    // Reap any LATE returns the consumer buffered -- results that came back after their batch had
    // already been reconciled in place (empty for a local consumer; a networked consumer hands back its
    // bounded late-return buffer). The OA folds the integrable individuals into the next selection.
    const auto consumer = Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance().consumer();
    if(not consumer) {
        return {};
    }
    auto items = consumer->getLateReturns();

    // Pre-load the de-dup set with the UUIDs already represented in the LIVE population, so a late
    // return whose lineage is still present (a re-dispatched individual whose fresh copy already
    // returned) is rejected. retainIntegrableLateReturns() then drops invalid and duplicate returns.
    auto seen = population_ |
                std::views::transform([](const auto &p) { return p->getSubmissionUuid(); }) |
                std::ranges::to<std::set<Gem::Courtier::SUBMISSION_UUID_TYPE>>();
    retainIntegrableLateReturns(items, seen);

    // OPTIONAL per-algorithm age window (on top of the consumer-side TTL): drop late returns older than
    // lateReturnMaxAge() iterations. The default (max()) means "no window" -- the common case, skipped
    // entirely. GParChild (EA/SA) returns 1 here: a child evaluated in iteration N typically returns
    // during N+1, so a one-generation window admits exactly those and discards staler returns. iteration
    // >= getAssignedIteration() always holds (no item from the future), so the subtraction cannot underflow.
    const std::uint32_t max_age = this->lateReturnMaxAge();
    if(max_age != std::numeric_limits<std::uint32_t>::max()) {
        const std::uint32_t iteration = this->getIteration();
        std::erase_if(items, [iteration, max_age](const auto &x) -> bool {
            return (iteration - x->getAssignedIteration()) > max_age;
        });
    }
    return items;
}

/******************************************************************************/
/**
 * @brief The pure validity + lineage-dedup filter behind getOldWorkItems(). See the header for the
 * contract. Factored out (and static) so it can be unit-tested with synthetic items, no consumer needed.
 *
 * @param items The drained late returns to filter (mutated in place)
 * @param seen The set of already-represented submission UUIDs (updated with survivors)
 */
void GOptimizationAlgorithmBase::retainIntegrableLateReturns(
    std::vector<std::unique_ptr<Genome::GGenome>> &items,
    std::set<Gem::Courtier::SUBMISSION_UUID_TYPE> &seen
) {
    // VALIDITY: keep only clean successes. is_processed() and has_errors() are mutually exclusive states,
    // but we test both so the filter stays watertight against any status added between them in future.
    std::erase_if(items, [](const auto &x) -> bool {
        return (not x->is_processed()) || x->has_errors();
    });

    // LINEAGE de-dup: drop a return whose UUID is already represented (live population, pre-loaded above)
    // or that recurs within this batch. set::insert reports false on a duplicate, so the first occurrence
    // of each UUID is kept and every later one removed.
    std::erase_if(items, [&seen](const auto &x) -> bool {
        return not seen.insert(x->getSubmissionUuid()).second;
    });
}

/******************************************************************************/
/**
 * @brief Writes a checkpoint: the mnemonic of this algorithm as the first field, the version and
 * the commit of this Geneva, then the algorithm with its population (see GCheckpointFile). An
 * existing file is replaced as a whole (Gem::Common::archiveToFile()).
 *
 * @param output_file The path of the file the checkpoint is written to
 */
void GOptimizationAlgorithmBase::saveCheckpoint(std::filesystem::path const &output_file) const {
    // Non-owning, as in GCommonInterfaceT::toStream(): the archive must not delete *this; saving
    // never mutates, so the const_cast is safe
    GCheckpointFile<std::shared_ptr<GOptimizationAlgorithmBase>> const cp{
        .mnemonic = this->getAlgorithmMnemonic(),
        .geneva_version = GEM_VERSION_STRING,
        .geneva_commit = std::string(Gem::Common::gemCommit()),
        .algorithm = std::shared_ptr<GOptimizationAlgorithmBase>(
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): saving never mutates, see above
            const_cast<GOptimizationAlgorithmBase *>(this),
            [](GOptimizationAlgorithmBase *) { /* nothing: not owned */ }
        ),
        .read_algorithm_of = {}
    };
    Gem::Common::serializationMode const ser_mode = this->settings().checkpoint_format;
    Gem::Common::archiveToFile(output_file, "checkpoint", cp, ser_mode);
}

/******************************************************************************/
/**
 * @brief Retrieves the best individual found up to now (which is usually the best individual
 * in the priority queue).
 *
 * @return A sole-ownership pointer to a clone of the globally best individual found so far, or an empty
 * pointer if none was recorded
 */
std::unique_ptr<Genome::GGenome> GOptimizationAlgorithmBase::getBestGlobalIndividual_() const {
    // Always clone: the archive solely owns its entries and callers get a copy
    if(best_global_individuals_pq_.empty()) {
        return nullptr; // nothing recorded: GOptimizerIT says so
    }
    auto best = best_global_individuals_pq_.best().clone<Genome::GGenome>();
    best->resetPersonality(); // a copy handed out carries no algorithm scratch
    return best;
}

/******************************************************************************/
/**
 * @brief Retrieves a list of the best individuals found (equal to the content of
 * the priority queue)
 *
 * @return A vector of sole-ownership pointers to clones of the globally best individuals found so far
 */
std::vector<std::unique_ptr<Genome::GGenome>>
GOptimizationAlgorithmBase::getBestGlobalIndividuals_() const {
    std::vector<std::unique_ptr<Genome::GGenome>> best_individuals_vec;
    best_individuals_vec.reserve(best_global_individuals_pq_.size());

    for(const auto &ind : best_global_individuals_pq_) {
        best_individuals_vec.push_back(ind.clone<Genome::GGenome>());
        best_individuals_vec.back()->resetPersonality(); // no algorithm scratch leaves with a copy
    }

    return best_individuals_vec;
}

/******************************************************************************/
/**
 * @brief Retrieves the best individual found in the iteration (which is the best individual
 * in the priority queue).
 *
 * @return A sole-ownership pointer to a clone of the best individual of the current iteration, or an empty
 * pointer if none was recorded
 */
std::unique_ptr<Genome::GGenome> GOptimizationAlgorithmBase::getBestIterationIndividual_() const {
    // See getBestGlobalIndividual_()
    if(best_iteration_individuals_pq_.empty()) {
        return nullptr;
    }
    auto best = best_iteration_individuals_pq_.best().clone<Genome::GGenome>();
    best->resetPersonality(); // a copy handed out carries no algorithm scratch
    return best;
}

/******************************************************************************/
/**
 * @brief Retrieves a list of the best individuals found in the iteration (equal to the content of
 * the priority queue)
 *
 * @return A vector of sole-ownership pointers to clones of the current iteration's best individuals
 */
std::vector<std::unique_ptr<Genome::GGenome>>
GOptimizationAlgorithmBase::getBestIterationIndividuals_() const {
    std::vector<std::unique_ptr<Genome::GGenome>> best_individuals_vec;
    best_individuals_vec.reserve(best_iteration_individuals_pq_.size());

    // Clone, exactly like the global-best accessor above: the documented contract hands out copies,
    // and the archive owns its individuals outright.
    for(const auto &ind : best_iteration_individuals_pq_) {
        best_individuals_vec.push_back(ind.clone<Genome::GGenome>());
        best_individuals_vec.back()->resetPersonality(); // no algorithm scratch leaves with a copy
    }

    return best_individuals_vec;
}

/******************************************************************************/
/**
 * @brief Allows to set the personality type of the individuals
 */
void GOptimizationAlgorithmBase::setIndividualPersonalities() {
    const std::string oa_mnemonic = this->getAlgorithmMnemonic();
    for(auto const &ind : population_) {
        // The rich personality OBJECT is OA scratch -- it rides on the individual itself. Each individual
        // gets its own (getPersonalityTraits_() returns a fresh instance per call). On a checkpoint resume,
        // however, the individual already carries its restored personality (e.g. a swarm's personal-best
        // lives there); preserve it rather than overwriting it with a fresh, empty one.
        if(not(resumed_from_checkpoint_ && ind->scratch().personalityRef())) {
            ind->setPersonality(this->getPersonalityTraits_());
        }

        // Decide post-processing eligibility HERE (the algorithm knows its own mnemonic) and veto it on
        // the work items this algorithm is not allowed to post-process -- so the individual carries no
        // knowledge of which algorithm owns it. The veto rides on the work item's processing metadata
        // (where the post-processor already lives) and is consulted by GGenome::postProcess_().
        const auto pp = ind->postProcessor();
        if(pp) {
            const auto post_processor =
                std::dynamic_pointer_cast<GPostProcessorBaseT<Genome::GGenome>>(pp);
            const bool eligible =
                post_processor and post_processor->postProcessingAllowedFor(oa_mnemonic);
            ind->vetoPostProcessing(not eligible);
        }
    }
}

/******************************************************************************/
/**
 * @brief Resets the individual's personality types
 */
void GOptimizationAlgorithmBase::resetIndividualPersonalities() {
    for(auto const &ind : population_) {
        // Drop the individual's OA-owned scratch -- BOTH the personality OBJECT and the per-group adaption
        // POD state ride on the individual, so resetPersonality() (which clears the whole GAuxiliaryStore)
        // performs the algorithm-boundary teardown (an EA's sigma / personality is meaningless to a
        // chained CGD).
        ind->resetPersonality();
    }
}

/******************************************************************************/
/**
 * Sets the configured size of the population
 *
 * @param def_pop_size The desired size of the population
 */
void GOptimizationAlgorithmBase::setConfiguredPopulationSize(std::size_t def_pop_size) {
    default_population_size_ = def_pop_size;
}

/******************************************************************************/
/**
 * @brief Allows derived classes to reset the stall counter.
 */
void GOptimizationAlgorithmBase::resetStallCounter() {
    stall_counter_ = 0;
}

/******************************************************************************/
/**
 * @brief Allows to perform initialization work before the optimization cycle starts. This
 * function will usually be overloaded by derived functions, which should however,
 * as their first action, call this function.
 */
void GOptimizationAlgorithmBase::init() {
    // Submission goes through the one process-wide consumer (GConsumerRegistry). No routing is
    // configured here: the first submission asks for that consumer, and the default one is built from
    // Geneva's module if the process has none (see consumerForSubmission_), so a bare alg->optimize() works
    // standalone.

    // Create the shared thread pool used for parallel organizational work (adaption,
    // recombination, ...). Derived algorithms that call GOptimizationAlgorithmBase::init() first get it for free.
    tp_ptr_ = std::make_unique<Gem::Common::Concurrency::GThreadPool>(
        "oa:tp",
        this->settings().n_adaption_threads,
        Gem::Common::Concurrency::ThreadElasticity::Elastic
    );
}

/******************************************************************************/
/**
 * @brief Allows to perform any remaining work after the optimization cycle has finished.
 * This function will usually be overloaded by derived functions, which should however
 * call this function as their last action.
 */
void GOptimizationAlgorithmBase::finalize() {
    // Release the shared thread pool created in init().
    tp_ptr_.reset();
    // Otherwise nothing to do: courtier needs no executor teardown (the process consumer is released by RAII).
}

/******************************************************************************/
/**
 * @brief Lets individuals know about the current iteration of the optimization
 * cycle.
 */
void GOptimizationAlgorithmBase::markIteration() {
    for(auto const &ind_ptr : population_) {
        ind_ptr->setAssignedIteration(iteration_);
    }
}

/******************************************************************************/
/**
 * @brief Lets all individuals know about their position in the population.
 *
 * Called by optimize() when the personalities are set and after every iteration, before the monitors
 * run, so no algorithm stamps a position itself. The position is stamped into the
 * GPositionPersonalityTraits base that the personality traits of every algorithm derive from.
 */
void GOptimizationAlgorithmBase::markIndividualPositions() {
    for(auto const &[pos, individual] : population_ | std::views::enumerate) {
        individual->getPersonalityTraits<GPositionPersonalityTraits>().setPopulationPosition(
            static_cast<std::size_t>(pos)
        );
    }
}

/******************************************************************************/
/**
 * @brief Update the stall counter. We use the transformed fitness for comparison
 * here, so we can usually deal with finite values (due to the transformation
 * in the case of a constraint violation).
 *
 * @param best_eval The best raw and transformed fitness tuple found in the current iteration; the transformed value is compared against the best known so far
 */
void GOptimizationAlgorithmBase::updateStallCounter(const Fitness &best_eval) {
    // We assume the same maxMode for all individuals
    const auto m = population_.at(0)->settings().max_mode;
    if(isStrictlyBetter(best_eval.transformed, best_known_primary_fitness_.transformed, m)) {
        best_known_primary_fitness_ = best_eval;
        stall_counter_ = 0;
    }
    else {
        stall_counter_++;
    }
}

/******************************************************************************/
/**
 * This function returns true once a given time (set with
 * the setting max_duration) has passed.
 * It is used in the GOptimizationAlgorithmBase::halt() function.
 *
 * @return true if the maximum duration has been exceeded, false otherwise
 */
bool GOptimizationAlgorithmBase::timedHalt() const {
    if(run_time_limit_.expired()) {
        if(this->settings().emit_termination_reason) {
            GEM_LOGGER
                << "Terminating optimization run because maximum time frame has been exceeded."
                << '\n'
                << GEM_LOGGING;
        }

        return true;
    }
    return false;
}

/******************************************************************************/
/**
 * @brief This function checks whether a minimum amount of time has passed
 *
 * @return A boolean indicating whether the minimum required processing time has elapsed
 */
bool GOptimizationAlgorithmBase::minTimePassed() const {
    return run_time_limit_.elapsed() > this->settings().min_duration.value;
}

/******************************************************************************/
/**
 * This function returns true once the best quality found reaches a given threshold: it is equal to
 * the threshold or better (below it when minimizing, above it when maximizing), so a threshold set to
 * a known optimum can be reached. This function uses user-visible (i.e. untransformed) fitness
 * values, as a quality threshold will usually be set using a true "physical" value.
 *
 * @return A boolean indicating whether the best quality found has reached the threshold
 */
bool GOptimizationAlgorithmBase::qualityHalt() const {
    // Without a threshold there is nothing to reach
    const std::optional<double> threshold = this->settings().quality_threshold;
    if(not threshold) {
        return false;
    }
    // We assume the same maxMode for all individuals
    const auto m = population_.at(0)->settings().max_mode;
    if(isBetterOrEqual(
           best_known_primary_fitness_
               .raw // note: we use the raw fitness so users do not have to specify "transformed" thresholds
           ,
           *threshold,
           m
       )) {
        if(this->settings().emit_termination_reason) {
            GEM_LOGGER << "Terminating optimization run because" << '\n'
                       << "quality threshold " << *threshold << " has been reached." << '\n'
                       << "Best untransformed quality found was " << best_known_primary_fitness_.raw
                       << '\n'
                       << "with termination in iteration " << iteration_ << '\n'
                       << GEM_LOGGING;
        }

        return true;
    }
    return false;
}

/******************************************************************************/
/**
 * This function returns true once a given number of stalls has been exceeded in a row
 *
 * @return A boolean indicating whether the optimization has stalled too often in a row
 */
bool GOptimizationAlgorithmBase::stallHalt() const {
    if(stall_counter_ >= this->settings().max_stall_iterations) {
        if(this->settings().emit_termination_reason) {
            GEM_LOGGER << "Terminating optimization run because" << '\n'
                       << "maximum number of stalls " << this->settings().max_stall_iterations
                       << " has been exceeded." << '\n'
                       << "This is considered to be a criterion for convergence." << '\n'
                       << GEM_LOGGING;
        }

        return true;
    }
    return false;
}

/******************************************************************************/
/**
 * This function returns true once a maximum number of iterations has been exceeded
 *
 * @return A boolean indicating whether the maximum number of iterations has been exceeded
 */
bool GOptimizationAlgorithmBase::iterationHalt() const {
    if(iteration_ >= this->settings().max_iterations) {
        if(this->settings().emit_termination_reason) {
            GEM_LOGGER << "Terminating optimization run because" << '\n'
                       << "iteration threshold " << this->settings().max_iterations
                       << " has been exceeded." << '\n'
                       << GEM_LOGGING;
        }

        return true;
    }
    return false;
}

/******************************************************************************/
/**
 * Returns true when the next iteration could take the run beyond its maximum number of
 * evaluations: the look-ahead of that limit, so the run ends after the current iteration instead of
 * in the middle of the next one.
 *
 * @return A boolean indicating whether the next iteration could exceed the maximum number of
 * evaluations
 */
bool GOptimizationAlgorithmBase::evaluationHalt() const {
    std::uint64_t const next = announcedEvaluations_(false);
    if(next > this->settings().max_evaluations - n_evaluations_) {
        if(this->settings().emit_termination_reason) {
            GEM_LOGGER << "Terminating optimization run because the next iteration's " << next
                       << " evaluations" << '\n'
                       << "would exceed the limit of " << this->settings().max_evaluations
                       << " evaluations (" << n_evaluations_ << " used)." << '\n'
                       << GEM_LOGGING;
        }

        return true;
    }
    return false;
}

/******************************************************************************/
/**
 * The evaluations the next iteration announces (nextIterationEvaluations_()), checked against the
 * limit on evaluations. Before the first iteration of a job, which always runs, a limit that leaves
 * no room for it is an error; so is a limit on an algorithm that cannot state its count.
 *
 * @param first_of_job Whether the next iteration is the first of this job
 * @return The evaluations the next iteration will request, or an upper bound of them
 */
std::uint64_t GOptimizationAlgorithmBase::announcedEvaluations_(bool first_of_job) const {
    std::optional<std::uint64_t> const next = this->nextIterationEvaluations_();
    if(not next) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "The algorithm " << this->getAlgorithmMnemonic()
            << " cannot state the evaluations of its iterations," << '\n'
            << "so it does not support the limit max_evaluations ("
            << this->settings().max_evaluations << "). Set it to 0 for this algorithm." << '\n'
        );
    }
    // n_evaluations_ may exceed the limit only if the limit was lowered for a resumed run
    if(first_of_job && (n_evaluations_ > this->settings().max_evaluations ||
                        *next > this->settings().max_evaluations - n_evaluations_)) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "The limit max_evaluations " << this->settings().max_evaluations
            << " of the algorithm " << this->getAlgorithmMnemonic() << " leaves no room" << '\n'
            << "for the " << *next << " evaluations of its first iteration (" << n_evaluations_
            << " used so far)." << '\n'
        );
    }
    return *next;
}

/******************************************************************************/
/**
 * @brief This function returns true when the minimum number of iterations has
 * been passed.
 *
 * @return A boolean indicating whether the minimum number of iterations has been reached
 */
bool GOptimizationAlgorithmBase::minIterationPassed() const {
    // iteration_ is incremented before halt()/this check is evaluated, so after
    // the N-th cycle iteration_ == N. ">=" makes the minimum pass at exactly
    // min_iterations cycles; ">" would run one extra iteration (and is
    // inconsistent with iterationHalt(), which uses ">=" for the maximum).
    return iteration_ >= this->settings().min_iterations;
}

/******************************************************************************/
/**
 * Ends the run when a stop was requested (Gem::Common::stopRequested(); courtier's launcher
 * installs its handlers), e.g. by the warning a batch system sends before it ends a job. The run
 * then ends after the current iteration and writes its final checkpoint.
 *
 * @return true if a stop was requested
 */
bool GOptimizationAlgorithmBase::stopRequestHalt() const {
    if(Gem::Common::stopRequested()) {
        if(this->settings().emit_termination_reason) {
            GEM_LOGGER << "Terminating optimization run because a stop was requested" << '\n'
                       << GEM_LOGGING;
        }

        return true;
    }
    return false;
}

/******************************************************************************/
/**
 * Triggers termination of the optimization run, when a file with a user-defined
 * name is modified (e.g. "touch'ed") after the optimization run was started. Note
 * that the function will silently return false if the file does not exist, as it
 * is assumed that users may "touch" the file for termination only, so that the
 * possibility exists that the file isn't there until that time.
 *
 * @return true if the termination file was modified after the run started, false otherwise
 */
bool GOptimizationAlgorithmBase::touchHalt() const {
    // Without a termination file there is nothing to watch
    if(not this->settings().termination_file) {
        return false;
    }
    std::filesystem::path const &p = *this->settings().termination_file;

    // Return if the file doesn't exist
    if(not std::filesystem::exists(p)) {
        return false;
    }

    // Determine the modification time of the file
    const auto mod_time = std::filesystem::last_write_time(p);

    // Check if the file was modified after the start of the optimization run
    if(mod_time > file_start_time_) {
        if(this->settings().emit_termination_reason) {
            GEM_LOGGER << "Terminating optimization run because" << '\n'
                       << p << " was modified after the start of the optimization" << '\n'
                       << GEM_LOGGING;
        }

        return true;
    }
    return false;
}

/******************************************************************************/
/**
 * A wrapper for the customHalt() function that allows us to emit the termination reason
 *
 * @return A boolean indicating whether a custom halt criterion has been reached
 */
bool GOptimizationAlgorithmBase::customHalt() const {
    if(customHalt_()) {
        if(this->settings().emit_termination_reason) {
            GEM_LOGGER
                << "Terminating optimization run because custom halt criterion has triggered."
                << '\n'
                << GEM_LOGGING;
        }

        return true;
    }
    return false;
}

/******************************************************************************/
/**
 * Custom halt condition
 *
 * @return A boolean indicating whether a custom halt criterion has been reached
 */
bool GOptimizationAlgorithmBase::customHalt_() const {
    return false;
}

/******************************************************************************/
/**
 * This function checks whether a halt criterion has been reached. The most
 * common criterion is the maximum number of iterations. Set the setting max_iterations
 * counter to 0 if you want to disable this criterion.
 *
 * @return A boolean indicating whether a halt criterion has been reached
 */
bool GOptimizationAlgorithmBase::halt() const {
    //------------------------------------------------------------------------
    // The following halt criteria are triggered by the user. They override
    // all other (automatic) criteria

    // Was a stop requested (e.g. by a batch system's signal)?
    if(stopRequestHalt()) {
        return true;
    }

    // Was the termination file (if one is set) modified after the start of the run ?
    if(touchHalt()) {
        return true;
    }

    //------------------------------------------------------------------------
    // With the exception of the above criteria, no other halt criterion will
    // have an effect unless some minimum criteria have been met. E.g., if the
    // minimum number of iterations, as defined by the user, hasn't been passwd,
    // the optimization will continue (no matter whether e.g. the optimization
    // has stalled for a given number of times).

    // Has the minimum number of iterations, as defined by the user, been passed?
    if(not minIterationPassed()) {
        return false;
    }

    // Has the minimum required optimization time been passed?
    if(not minTimePassed()) {
        return false;
    }

    //------------------------------------------------------------------------
    // The following halt criteria are evaluated by Geneva at run-time,
    // without any user-interaction.

    // Have we exceeded the maximum number of iterations and
    // do we indeed intend to stop in this case ?
    if(maxIterationHaltset() && iterationHalt()) {
        return true;
    }

    // Could the next iteration take the run beyond its maximum number of evaluations ?
    if(maxEvaluationsHaltSet() && evaluationHalt()) {
        return true;
    }

    // Has the optimization stalled too often ?
    if(stallHaltSet() && stallHalt()) {
        return true;
    }

    // Do we have a scheduled halt time ?
    if(maxDurationHaltSet() && timedHalt()) {
        return true;
    }

    // Are we supposed to stop when the quality has exceeded a threshold ?
    if(qualityThresholdHaltSet() && qualityHalt()) {
        return true;
    }

    // Has the user specified an additional stop criterion ?
    return customHalt();
}

/******************************************************************************/
/**
 * Check whether the max-iteration halt is set
 *
 * @return A boolean indicating whether the "max-iteration halt" has been set
 */
bool GOptimizationAlgorithmBase::maxIterationHaltset() const {
    return 0 != this->settings().max_iterations;
}

/******************************************************************************/
/**
 * Check whether a halt criterion based on the number of stalls has been set
 *
 * @return A boolean indicating whether a halt criterion based on the number of stalls has been set
 */
bool GOptimizationAlgorithmBase::stallHaltSet() const {
    return 0 != this->settings().max_stall_iterations;
}

/******************************************************************************/
/**
 * Check whether a limit on the number of evaluations has been set
 *
 * @return A boolean indicating whether a maximum number of evaluations has been set
 */
bool GOptimizationAlgorithmBase::maxEvaluationsHaltSet() const {
    return 0 != this->settings().max_evaluations;
}

/******************************************************************************/
/**
 * Check whether the max_duration-halt criterion has been set
 *
 * @return A boolean indication whether the max-duration halt criterion has been set
 */
bool GOptimizationAlgorithmBase::maxDurationHaltSet() const {
    return 0 != this->settings().max_duration.value.count();
}

/******************************************************************************/
/**
 * Check whether the quality-threshold halt-criterion has been set
 *
 * @return A boolean indicating whether the quality-threshold halt-criterion has been set
 */
bool GOptimizationAlgorithmBase::qualityThresholdHaltSet() const {
    return this->settings().quality_threshold.has_value();
}

/******************************************************************************/
/**
 * @brief Indicates whether the stall counter has reached the algorithm's stall-action threshold
 * (stallActionThreshold_(); never if it is 0), the same boundary at which max_stall_iterations ends
 * a run (stallHalt())
 *
 * @return A boolean indicating whether the current stall counter is at least the configured threshold
 */
bool GOptimizationAlgorithmBase::stallCounterThresholdReached() const {
    const std::uint32_t threshold = stallActionThreshold_();
    return threshold != 0 && stall_counter_ >= threshold;
}

/******************************************************************************/
/**
 * Changes this algorithm for the standard tests: its maximum iteration, and every member of its
 * population through GGenome::modifyForTest() (the genome-level change; it does not reach members a
 * derived individual adds).
 *
 * @return Whether the algorithm was changed (always true)
 */
bool GOptimizationAlgorithmBase::modifyForTest() {
    for(auto const &o_ptr : population_) {
        o_ptr->modifyForTest();
    }

    this->settings().max_iterations = this->settings().max_iterations + 1;
    return true;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
