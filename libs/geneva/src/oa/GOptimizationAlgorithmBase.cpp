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
#include "common/GEnumerate.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GGemCommit.hpp" // gemCommit()
#include "common/GLogger.hpp"
#include "common/GModuleManifest.hpp" // GEM_VERSION_STRING
#include "common/GParserBuilder.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/GStopRequest.hpp" // stopRequested()
#include "courtier/GConsumerRegistry.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GProcessable.hpp" // Detail::mintSubmissionUuid() (a submitter's identity)
#include "courtier/GSlotOutcome.hpp"
#include "geneva/GOptimizationDescription.hpp" // consumerModules() -- where the default consumer lies
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GIndividualFile.hpp" // checkIndividualFits()
#include "geneva/oa/GHaltCriteria.hpp"
#include "geneva/oa/GPopulationTools.hpp" // orderForHandOver()
#include "geneva/oa/GPositionPersonalityTraits.hpp"
#include "geneva/oa/GPostProcessorT.hpp"
#include "weft/GArchive.hpp" // makeNvp()
#include "weft/GPolymorphicRegistryT.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

/******************************************************************************/

namespace Gem::Geneva::OptimizationAlgorithms {

using Gem::Common::checkThat;

namespace {
/**
 * @brief Ends the iteration of an algorithm that cannot go on with the outcome of a submission
 * (concludeSubmission_()): optimize() takes it and ends the algorithm. Thrown past the
 * algorithm's own code, so that no half-evaluated iteration is used.
 */
// NOLINTNEXTLINE(bugprone-std-exception-baseclass): a signal to optimize(), no error handler may take it
struct GAlgorithmEndsEarly {
    std::string reason;   ///< What could not be evaluated, as the outcome says
    bool stopped = false; ///< The slots were ended by a stop request: a halt, not an early end
};

/**
 * @brief The positions of the evaluated individuals (processed, without errors) in [from, to)
 * @param work_items The individuals @param from The first position @param to One past the last
 * @return The positions, in order
 */
std::vector<std::size_t> evaluatedPositions(
    const std::vector<std::unique_ptr<Genome::GGenome>> &work_items,
    std::size_t from,
    std::size_t to
) {
    std::vector<std::size_t> positions;
    for(std::size_t k = from; k < to; ++k) {
        const auto &ind = work_items[k];
        if(ind && ind->is_processed() && not ind->has_errors()) {
            positions.push_back(k);
        }
    }
    return positions;
}

/**
 * @brief The best individual of an archive, as a copy in the form of the hand-over (the archive
 * solely owns its entries)
 * @param pq The archive
 * @return The copy, or an empty pointer if the archive is empty
 */
std::unique_ptr<Genome::GGenome> bestCopyOf(const Genome::GGenomeFixedSizePriorityQueue &pq) {
    if(pq.empty()) {
        return nullptr; // nothing recorded: GOptimizerIT says so
    }
    auto best = pq.best().clone<Genome::GGenome>();
    prepareForHandOver(*best);
    return best;
}

/**
 * @brief The individuals of an archive, best first, as copies in the form of the hand-over
 * @param pq The archive
 * @return The copies
 */
std::vector<std::unique_ptr<Genome::GGenome>>
copiesOf(const Genome::GGenomeFixedSizePriorityQueue &pq) {
    std::vector<std::unique_ptr<Genome::GGenome>> copies;
    copies.reserve(pq.size());
    for(const auto &ind : pq) {
        copies.push_back(ind.clone<Genome::GGenome>());
        prepareForHandOver(*copies.back());
    }
    return copies;
}
} // namespace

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
        "max_iterations is ",
        max_iterations,
        "; it must be 0 (no limit) or above min_iterations (",
        min_iterations,
        ")"
    );
    checkThat(
        max_duration.value.count() == 0 || max_duration >= min_duration,
        "max_duration is ",
        max_duration,
        "; it must be 0 (no limit) or at least min_duration (",
        min_duration,
        ")"
    );
    checkThat(
        not quality_threshold.has_value() || not std::isnan(*quality_threshold),
        "quality_threshold is not a number (NaN), which no fitness reaches; without a threshold it "
        "is not "
        "set (null in the configuration file)"
    );
    checkThat(
        not checkpoint_base_name.empty(),
        "checkpoint.base_name is \"",
        checkpoint_base_name,
        "\"; it must not be empty"
    );
    checkThat(
        not checkpoint_directory.empty(),
        "checkpoint.directory is \"",
        checkpoint_directory.string(),
        "\"; it must not be empty"
    );
    // A missing directory is created when the first checkpoint is written; an existing path must
    // be a directory
    const std::filesystem::path &dir = checkpoint_directory;
    checkThat(
        not std::filesystem::exists(dir) || std::filesystem::is_directory(dir),
        "checkpoint.directory is \"",
        dir.string(),
        "\"; it must be a directory, but the path exists and is none"
    );
}

/******************************************************************************/
/** @brief Refuses settings that do not fit: the base's and a population that shrinks */
void GGrowingPopulationSettings::check() const {
    GOptimizationAlgorithmSettings::check();
    checkThat(
        std::isfinite(population_growth) && population_growth >= 1.,
        "restarts.population_growth is ",
        population_growth,
        "; it must be at least 1 (1: the population stays as large as it is)"
    );
}

/******************************************************************************/
/**
 * Refuses settings that do not fit: the check() of the most derived settings struct of this
 * algorithm.
 */
void GOptimizationAlgorithmBase::checkSettings() const {
    this->checkSettings_();
    if(this->settings().max_restarts != 0) {
        std::string const why_not = this->whyNoRestarts_();
        Gem::Common::checkThat(
            why_not.empty(),
            "restarts.max_restarts is ",
            this->settings().max_restarts,
            ", but the algorithm ",
            this->algorithmMnemonic(),
            " cannot begin anew, because ",
            why_not,
            ". Set it to 0 for this algorithm"
        );
    }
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
        Gem::Common::GCommonInterfaceT<GOptimizationAlgorithmBase>>(cp)
  , own_criteria_(GHaltCriterion::clonesOf(cp.own_criteria_))
  , halt_criteria_(GHaltCriterion::clonesOf(cp.halt_criteria_)) {
    // All local data -- including the population and the
    // transient best_iteration_individuals_pq_ -- is copied from the single localMembers_() declaration,
    // the same machinery load_() uses, so this constructor cannot drift from the member list: plain
    // members are assigned, the cloneable containers are deep-cloned, halted_ is transferred via
    // .store(.load()) and the transient pq is copied.
    Gem::Common::loadMembers(this->localMembers_(), cp.localMembers_());

    // A copied algorithm starts a NEW run: its iteration offset reverts to the default
    // instead of inheriting a chaining offset from the source. It is set after loadMembers, which
    // copies the source's offset, so it cannot move into the initializer list.
    start_iteration_ = DEFAULT_OFFSET; // NOLINT(cppcoreguidelines-prefer-member-initializer)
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
 * @tparam algorithm_ptr_type The pointer to the algorithm: one that borrows it when saving (its deleter
 * does nothing), a std::unique_ptr that owns it when loading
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
        ar &Gem::Weft::makeNvp("mnemonic", mnemonic);
        ar &Gem::Weft::makeNvp("geneva_version", geneva_version);
        ar &Gem::Weft::makeNvp("geneva_commit", geneva_commit);
        if constexpr(not archive_type::is_saving) {
            if(mnemonic != read_algorithm_of) {
                return; // the head alone was asked for, or the caller reports the other algorithm
            }
        }
        ar &Gem::Weft::makeNvp("algorithm", algorithm);
        // The algorithm is the last value of the file. Checked here, not by the caller, who does not
        // know whether the algorithm was read; the JSON codec refuses a longer file by itself
        if constexpr(requires { ar.requireExhausted(); }) {
            ar.requireExhausted();
        }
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
    Gem::Common::SerializationMode ser_mode,
    GCheckpointRead &cp
) {
    if(not std::filesystem::exists(cp_file)) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "Cannot load the checkpoint file " << cp_file << '\n'
            << "It does not exist: name an existing checkpoint file." << '\n'
        );
    }
    std::string const data = Gem::Common::loadTextDataFromFile(cp_file);
    if(data.empty()) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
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
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << bothGenevas(cp) << '\n'
            << "Failed to read the checkpoint file " << cp_file << '\n'
            << "Underlying error: " << e.what() << '\n'
            << (cp.mnemonic.empty()
                    ? "The file does not begin with the algorithm that wrote it: it is no "
                      "checkpoint of this Geneva, it is damaged, or it was written in another "
                      "format than the setting checkpoint_format names (" +
                          std::string(Gem::Common::enumName(ser_mode)) + ").\n"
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
    for(auto const &[criterion, result] : Gem::Common::enumerate(ind.storedResults())) {
        if(not result.transformedFitnessSet()) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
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
                      "checkpoint-" + this->algorithmMnemonic() + "-" +
                      (this->halted() ? "final" : Gem::Common::to_string(iteration())) + "-" +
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
           cp_last_ != output_file.string() &&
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
 * (jobSettings_(): halt criteria, checkpoint settings, threads, report interval, submission
 * policy, pluggable monitors) are kept: they come from this job's configuration, command line and registrations, not
 * from the checkpoint.
 *
 * @param cp_file The path to the checkpoint file to be loaded
 */
void GOptimizationAlgorithmBase::loadCheckpoint(std::filesystem::path const &cp_file) {
    // The algorithm that wrote the file is its first field; the rest is read only if it is ours
    GCheckpointRead cp;
    cp.read_algorithm_of = this->algorithmMnemonic();
    readCheckpointFile(cp_file, this->settings().checkpoint_format, cp);
    if(cp.mnemonic != cp.read_algorithm_of) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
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
        for(auto &ind : population_) {
            ind->sharePolicyOf(*population_.front());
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
 * Checks whether the optimization process has been halted, because a halt criterion was reached
 *
 * @return A boolean indicating whether the optimization process has been halted
 */
bool GOptimizationAlgorithmBase::halted() const {
    return halted_;
}

/******************************************************************************/
/**
 * @brief The shared population precondition of the algorithms that move floating-point parameters
 * only: requires a non-empty population whose first individual carries at least one active
 * floating-point parameter, and logs a note when integer/boolean parameters ride along (such an
 * algorithm leaves them unchanged).
 *
 * @param algorithm_name The calling algorithm's name, used in the error/log texts
 * @return The number of active floating-point parameters of the first individual
 */
std::size_t
GOptimizationAlgorithmBase::requireFloatingPointGenome_(const std::string &algorithm_name) const {
    requireIndividuals_();

    const std::size_t n_fp_parms = population_.at(0)->countFpParameters(ActivityMode::ADAPTED);

    checkThat(
        n_fp_parms != 0,
        "The individual exposes no floating point parameters; ",
        algorithm_name,
        "\nrequires a continuous (double / float) genome."
    );

    // A floating-point-only algorithm leaves any integer / boolean parameters unchanged -- this is
    // normal, user-expected behaviour, so it is merely logged (not warned about).
    auto const &ind0 = (*population_.at(0));
    const std::size_t n_int_parms = ind0.countParameters<std::int32_t>(ActivityMode::ADAPTED);
    const std::size_t n_bool_parms = ind0.countParameters<bool>(ActivityMode::ADAPTED);
    if(n_int_parms + n_bool_parms > 0) {
        GEM_LOGGER << algorithm_name << ": the individual carries " << n_int_parms
                   << " integer and " << n_bool_parms << " boolean parameter(s) alongside "
                   << n_fp_parms << " floating point parameter(s)." << '\n'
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
        this->algorithmName(),
        "\" got no individual to start from. Add at least one before the call to optimize()."
    );
    auto const empty_handle =
        std::ranges::find_if(population_, [](auto const &p) { return p == nullptr; });
    Gem::Common::checkThat(
        empty_handle == population_.end(),
        "The algorithm \"",
        this->algorithmName(),
        "\" got an empty handle in place of an individual at position ",
        std::distance(population_.begin(), empty_handle)
    );
}

/******************************************************************************/
/**
 * @brief Leaves out the given individuals that repeat one before them (see the header).
 *
 * @param n_kept The first ones stay in any case
 */
void GOptimizationAlgorithmBase::leaveOutRepeatedGiven_(std::size_t n_kept) {
    if(n_given_ <= n_kept) {
        return;
    }
    auto const values_of = [](Genome::GGenome const &ind) {
        auto const of = [&ind]<typename T>(std::type_identity<T>) {
            return ind.countParameters<T>() > 0 ? ind.parameterValues<T>() : std::vector<T>{};
        };
        return std::tuple{
            of(std::type_identity<double>{}),
            of(std::type_identity<float>{}),
            of(std::type_identity<std::int32_t>{}),
            of(std::type_identity<bool>{})
        };
    };
    std::set<decltype(values_of(*population_.front()))> seen;
    std::vector<std::unique_ptr<Genome::GGenome>> kept;
    std::vector<std::unique_ptr<Genome::GGenome>> repeated;
    for(auto &ind : population_) { // a new run holds nothing else yet
        bool const is_new = seen.insert(values_of(*ind)).second;
        (is_new or kept.size() < n_kept ? kept : repeated).push_back(std::move(ind));
    }
    n_given_ = kept.size();
    std::ranges::move(repeated, std::back_inserter(kept));
    population_ = std::move(kept);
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
        this->algorithmName(),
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
    this->beginFirstAttempt_(0);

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
 *   checkpoint file; the later algorithms of a GOptimizer chain start at 0, see chainOffset())
 * @return This object, after the optimization run has completed
 */
// NOLINTNEXTLINE(readability-function-size) -- the single top-level optimization lifecycle driver (setup, the init/cycle/checkpoint/halt loop, teardown) shared by every optimization algorithm; splitting the sequenced setup->loop->teardown would scatter one coherent control-flow entry point
GOptimizationAlgorithmBase &GOptimizationAlgorithmBase::optimize(std::uint32_t offset) {
    // A setting changed through settings() since the last check is checked now
    this->checkSettings();

    // What is known about the end of a run is that of an earlier one until now: a monitor at INIT sees none
    early_end_.reset();
    last_halt_.reset();
    evaluated_anything_ = false;
    halted_within_.reset();
    if(resumed_from_checkpoint_) {
        // The attempt the checkpoint was written in goes on, and its iterations with it, whatever
        // number this job counts from (the difference may be negative: the arithmetic is modular).
        // A checkpoint saved after a run lists the last attempt as ended
        attempts_.resize((std::min)(attempts_.size(), std::size_t{attempt_number_} - 1));
        attempt_start_iteration_ += offset - (iteration_ + 1);
    }
    else {
        this->beginFirstAttempt_(offset);
    }

    // The archives hold as many individuals as the settings say
    best_global_individuals_pq_.setMaxSize(this->settings().n_record_best_individuals);
    best_iteration_individuals_pq_.setMaxSize(this->settings().n_record_best_individuals);

    // Reset the generation counter
    iteration_ = offset;

    // The iteration this run starts with
    start_iteration_ = offset;

    // A job resumed from a checkpoint goes on with a run that is past its first iteration
    continues_run_ = resumed_from_checkpoint_;

    // A new run takes over the individuals it is given in the form of the hand-over, and stores
    // any *clean* individuals that have been added to this algorithm in the priority queue, so that
    // the best individuals of a previous "chained" optimization run aren't lost. A run resumed from
    // a checkpoint goes on with the archive the checkpoint holds: its population was offered to it
    // in the iteration that wrote the checkpoint, and offering it again would admit individuals the
    // archive left out.
    if(not resumed_from_checkpoint_) {
        acceptHandOver_();
        addCleanStoredBests(best_global_individuals_pq_);
    }
    n_given_ = resumed_from_checkpoint_ ? 0 : population_.size();

    // An individual that arrives evaluated (a seed, a population handed over, a checkpoint) keeps
    // its result and is not evaluated again, so its result must be complete
    for(auto const &[pos, ind] : Gem::Common::enumerate(population_)) {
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
                Gem::Weft::GPolymorphicRegistryT<Genome::GGenome::gemfony_common_root_t>::tagOf(
                    *ind
                )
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

    this->warnOfIgnoredCriteria_();
    this->chooseProgressLine_();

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
        double const worst_case = population_.at(0)->worstCase();
        best_known_primary_fitness_ = Fitness{.raw = worst_case, .transformed = worst_case};
        best_current_primary_fitness_ = Fitness{.raw = worst_case, .transformed = worst_case};

        attempt_best_ = best_known_primary_fitness_;

        stall_counter_ = 0;
        n_evaluations_ = 0;
    }

    // A run is a submitter of its own: the consumer keeps return times and late returns per run
    submitter_ = Gem::Courtier::Detail::mintSubmissionUuid();
    // When the run ends -- also by an exception -- the consumer forgets what it kept for it, and
    // the algorithm lets go of the criteria of the chain
    const Gem::Common::GScopeExitT leave_run([this] {
        if(const auto consumer =
               Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance().consumer()) {
            consumer->forgetSubmitter(submitter_);
        }
        asked_criteria_.clear();
        before_attempt_.reset();
    });

    // Give derived classes the opportunity to perform any other necessary preparatory work.
    init();

    // The resume marker has now been consumed by the setup (which preserved the restored scratch and
    // run state). Clear it so the remainder of the run -- and any subsequent algorithm in a
    // GOptimizer chain -- treats the scratch as ordinary OA-owned state (seeded / reset normally).
    resumed_from_checkpoint_ = false;

    // Let the algorithm know that the optimization process hasn't been halted yet.
    halted_ = false; // general halt criterion

    this->takeHaltCriteria_();
    this->warnIfNothingEndsRun_();
    this->warnIfNothingRestarts_();

    // The time limit of the run starts now
    run_time_limit_ = Gem::Common::GTimeLimit{this->settings().max_duration.value};

    // The start of the run on the clock of the file system: a termination file modified after it
    // ends the run (userHalt_(), waitEnd_())
    file_start_time_ = std::chrono::file_clock::now();

    // A halt dropped an incomplete iteration that no state before it could replace
    bool iteration_dropped = false;
    // The population of an iteration a halt broke off, when the state before it took its place
    std::vector<std::unique_ptr<Genome::GGenome>> broken_off;
    // The evaluations of that iteration, which the final checkpoint does not count
    std::uint64_t n_broken_off = 0;
    // The attempts as they stood in that iteration. If it was the first one of a restart, the final
    // checkpoint holds the attempt before, but the iteration counts for the one that had begun
    std::optional<attempt_state_type> dropped_in;

    this->haltBeforeStart_();

    //! [geneva.oa.cycle]
    while(not halted_) {
        // The evaluations this iteration may request, if a limit on evaluations is set
        std::optional<std::uint64_t> const announced = announcedEvaluations_();
        std::uint64_t const evaluations_before = n_evaluations_;
        std::uint64_t const spare_before = spareEvaluations_(announced.value_or(0));
        spare_evaluations_ = spare_before; // for the repair of failed slots

        // Let all individuals know the current iteration
        markIteration();

        // Update fitness values and the stall counter. An iteration whose submission left slots
        // the algorithm cannot go on without ends the algorithm here: it hands on what it has.
        // An algorithm whose iteration a halt may drop (keepsStateBefore_()) and that writes
        // checkpoints keeps its state before the iteration: a halt criterion that ends the wait
        // for its evaluations drops the iteration, and the final checkpoint holds that state, so
        // that a resumed run evaluates its items. Any other algorithm fills such slots and halts
        // at the end of the iteration, so it needs no copy of itself. Before the first iteration of
        // a restart the population is not evaluated: the state is that of the end of the attempt
        // before, from which a resumed run begins the attempt anew.
        std::unique_ptr<GOptimizationAlgorithmBase> before_iteration = std::move(before_attempt_);
        if(this->settings().checkpoint_interval != 0 && this->afterFirstIteration() &&
           this->keepsStateBefore_()) {
            before_iteration = this->clone<GOptimizationAlgorithmBase>();
        }
        std::optional<Fitness> iteration_best;
        try {
            iteration_best = cycleLogic_();
        }
        catch(GAlgorithmEndsEarly const &ends) {
            if(ends.stopped) {
                std::uint64_t const n_requested = n_evaluations_;
                dropped_in.emplace(this->attemptState_());
                iteration_dropped = this->haltMidIteration_(before_iteration, broken_off);
                n_broken_off = n_requested - n_evaluations_;
                n_evaluations_ = n_requested;
                haltBecause_(withCriteria_(std::exchange(last_halt_, {}), haltContext_()).halt);
                halted_ = true;
                break;
            }
            this->endRunIfAsked_(ends.reason);
            GEM_LOGGER << "The algorithm " << this->algorithmMnemonic()
                       << " ends early in iteration " << iteration_
                       << ", since its submission could not be evaluated in full:" << '\n'
                       << ends.reason
                       << (evaluated_anything_ ? "It hands its best on." : "It evaluated nothing.")
                       << '\n'
                       << GEM_WARNING;
            keepEvaluatedIndividuals_();
            early_end_ = "Its submission in iteration " + std::to_string(iteration_) +
                         " could not be evaluated in full.\n" + ends.reason;
            break;
        }
        updateStallCounter((best_current_primary_fitness_ = *iteration_best));
        this->checkProgressLine_();

        // An iteration that requested more than it announced breaks the limit's guarantee; the
        // repair of failed slots keeps within what the limit leaves (repairWithinLimit_())
        std::uint64_t const for_repairs = spare_before - spare_evaluations_;
        if(announced && n_evaluations_ - evaluations_before - for_repairs > *announced) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "The algorithm " << this->algorithmMnemonic() << " announced " << *announced
                << " evaluations for iteration " << iteration_ << '\n'
                << "but requested " << (n_evaluations_ - evaluations_before - for_repairs)
                << ", so the limit on evaluations cannot be kept." << '\n'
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
        haltIfReached_();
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
    // An algorithm that ended early has no iteration to add: the one that broke off is not
    // checkpointed, and iteration_ already stands one past the last iteration that ran. A resumed
    // run that was told to count from 0 and halts at once has no iteration to name.
    if(not early_end_ && not iteration_dropped && iteration_ != 0) {
        --iteration_;
        n_evaluations_ -= n_broken_off;
        checkpoint(progress());
        n_evaluations_ += n_broken_off;
        ++iteration_;
    }
    if(dropped_in) {
        this->attemptState_() = *std::move(dropped_in);
    }
    halted_ = true;
    //! [geneva.oa.cycle]

    // Give derived classes the opportunity to perform any remaining clean-up work. A submission
    // there (an evaluation an algorithm makes after its last iteration) that cannot be evaluated in
    // full ends that work only: the population is the one of the last iteration, and the base's
    // clean-up still runs.
    try {
        finalize();
    }
    catch(GAlgorithmEndsEarly const &ends) {
        if(ends.stopped) {
            // A halt criterion ended the wait for the final work: a halt, not an early end
            GEM_LOGGER << "A halt criterion ended the final work of the algorithm "
                       << this->algorithmMnemonic() << '\n'
                       << GEM_LOGGING;
        }
        else {
            GEM_LOGGER << "The final work of the algorithm " << this->algorithmMnemonic()
                       << " ends early, since its submission could not be evaluated in full:"
                       << '\n'
                       << ends.reason << GEM_WARNING;
            early_end_ = "Its final work could not be evaluated in full.\n" + ends.reason;
        }
        this->GOptimizationAlgorithmBase::finalize();
    }

    // After the final checkpoint, which holds the last iteration as it ended; a run resumed from it
    // comes past here as well
    this->offerLastEvaluated_(broken_off);
    attempts_.push_back(this->attempt_(last_halt_));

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
 * @brief Says at the start of a run that the algorithm uses the first of several criteria alone, so that the
 * run is not mistaken for a multi-objective one.
 */
void GOptimizationAlgorithmBase::warnOfIgnoredCriteria_() const {
    if(population_.at(0)->hasMultipleFitnessCriteria() && not this->usesEveryCriterion_()) {
        GEM_LOGGER << "The individuals have " << population_.at(0)->numberOfResults()
                   << " fitness criteria, but the algorithm " << this->algorithmMnemonic()
                   << " optimizes the first one only and ignores the others." << '\n'
                   << "For a front of trade-offs take the algorithm ea with one of the PARETO "
                      "sorting modes."
                   << '\n'
                   << GEM_WARNING;
    }
}

/******************************************************************************/
/**
 * @brief The run of optimize() without an offset: a new run starts at 0, one resumed with
 * loadCheckpoint() after the checkpoint's iteration
 * @return This object, after the optimization run has completed
 */
GOptimizationAlgorithmBase &GOptimizationAlgorithmBase::optimize_() {
    return this->optimize(resumed_from_checkpoint_ ? iteration_ + 1 : 0);
}

/******************************************************************************/
/**
 * @brief Takes over the individuals a new run starts from: refuses an empty population, an
 * individual that carries an algorithm's scratch (a giver must clear it, see handOver_() and the
 * accessors of the bests) and one of another class or layout than the first (an algorithm combines the
 * values of its individuals, and takes the first one's layout for that of all), and brings them into
 * hand-over order. A set handed over by another run is in that order already; the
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
        this->algorithmName(),
        "\" was given an individual at position ",
        std::distance(population_.begin(), with_scratch),
        " that carries the scratch of an optimization algorithm. A run hands its individuals on "
        "without it; an individual taken from a running algorithm is cleared with "
        "prepareForHandOver(). An algorithm whose run ended with an exception still holds that "
        "run's individuals: resetToOptimizationStart() removes them."
    );
    for(auto const &[pos, ind] : Gem::Common::enumerate(population_)) {
        Genome::checkIndividualFits(
            *ind,
            *population_.front(),
            std::format("Algorithm \"{}\": the start individual {}", this->algorithmName(), pos)
        );
    }
    orderForHandOver(population_);
}

/******************************************************************************/
/**
 * The evaluated individuals of the last population join the archive of the bests, the way out of the
 * run: also those an iteration left behind that broke off. So do those of an iteration that was
 * dropped for the state before it (the individuals of its population; an algorithm that evaluates
 * others beside it adds those to the population when an iteration breaks off).
 *
 * The best known fitness is taken from complete iterations. After a run that ended within one, what
 * that iteration evaluated may be better: the best known fitness then becomes that of the archive's
 * best, by the first criterion as always. The final checkpoint, if there is one, holds the state of
 * the last complete iteration, archive and best known fitness alike.
 *
 * @param broken_off The population of a dropped iteration, or empty; its evaluated individuals stay
 */
void GOptimizationAlgorithmBase::offerLastEvaluated_(
    std::vector<std::unique_ptr<Genome::GGenome>> &broken_off
) {
    if(not evaluatedPositions(population_, 0, population_.size()).empty()) {
        offerLastPopulation_(best_global_individuals_pq_);
    }
    std::erase_if(broken_off, [](auto const &ind) {
        return not ind->is_processed() || ind->has_errors();
    });
    if(not broken_off.empty()) {
        population_.swap(broken_off);
        offerLastPopulation_(best_global_individuals_pq_);
        population_.swap(broken_off);
    }
    if((early_end_ || halted_within_) && not best_global_individuals_pq_.empty()) {
        Genome::GGenome const &best = best_global_individuals_pq_.best();
        if(isStrictlyBetter(
               best.fitness().transformed,
               best_known_primary_fitness_.transformed,
               best.settings().max_mode
           )) {
            best_known_primary_fitness_ = best.fitness();
            attempt_best_ = best_known_primary_fitness_; // what is new comes from the last attempt
        }
    }
}

/******************************************************************************/
/**
 * @brief Leaves the population in the form of the hand-over at the end of a run: every individual
 * without the algorithm's scratch and roles (prepareForHandOver()), all in hand-over order.
 */
void GOptimizationAlgorithmBase::handOver_() {
    for(auto const &ind : population_) {
        prepareForHandOver(*ind);
    }
    orderForHandOver(population_);
}

/******************************************************************************/
/**
 * Chooses the form of progressLine() for the run that starts, once the population is complete.
 *
 * The transformed fitness is shown if it can differ from the raw one: the policy SIGMOID transforms
 * every value, with or without constraints; a post-processor may store any result, so one that may run
 * counts; so does a value that differs already, of an individual that arrived evaluated or of the
 * bests of a resumed run. Otherwise the evaluation gives both the same value: SIMPLE does not
 * transform, and WORST_CASE_FOR_INVALID gives a violation the worst case as raw and as transformed
 * fitness.
 *
 * In a run with restarts a new attempt begins with worse values than the best so far, whatever the
 * algorithm says about its iterations.
 */
void GOptimizationAlgorithmBase::chooseProgressLine_() {
    auto const differs = [](Fitness const &f) { return f.raw != f.transformed; };
    shows_transformed_ =
        (continues_run_ && differs(best_known_primary_fitness_)) ||
        std::ranges::any_of(population_, [&differs](auto const &ind) {
            return ind->settings().eval_policy == EvaluationPolicy::SIGMOID ||
                   (ind->postProcessor() != nullptr && ind->mayBePostProcessed()) ||
                   (ind->is_processed() && differs(ind->fitness()));
        });
    shows_iteration_best_ =
        this->iterationCanBeWorse_() || this->settings().max_restarts != 0 || attempt_number_ > 1;
}

/******************************************************************************/
/**
 * Checks after an iteration that the form of progressLine() leaves out nothing: neither a transformed
 * fitness that differs from the raw one nor an iteration worse than the best so far. The worst case as the
 * best so far means that nothing better is known; an infinite fitness lies beyond it.
 */
void GOptimizationAlgorithmBase::checkProgressLine_() const {
    [[maybe_unused]] Fitness const &current = best_current_primary_fitness_;
    [[maybe_unused]] Fitness const &known = best_known_primary_fitness_;
    GEM_DEBUG_CHECK(
        shows_transformed_ || current.raw == current.transformed,
        "The progress line shows raw values only, but the best of iteration ",
        iteration_,
        " has the raw fitness ",
        current.raw,
        " and the transformed fitness ",
        current.transformed
    );
    GEM_DEBUG_CHECK(
        shows_iteration_best_ || current.transformed == known.transformed ||
            known.transformed == population_.front()->worstCase(),
        "The algorithm ",
        this->algorithmMnemonic(),
        " says that no iteration is worse than the best so far, but iteration ",
        iteration_,
        " reported ",
        current.transformed,
        " after ",
        known.transformed
    );
}

/******************************************************************************/
/**
 * The progress of the run in one line (see the header). Each value has six significant digits ({:g},
 * the default of a stream).
 *
 * @return The line, without a line break
 */
std::string GOptimizationAlgorithmBase::progressLine() const {
    auto const shown = [this](Fitness const &f) {
        return shows_transformed_ ? std::format("({:g}, {:g})", f.raw, f.transformed)
                                  : std::format("{:g}", f.raw);
    };
    std::string const best_so_far = shown(this->bestGlobalFitness());
    return shows_iteration_best_ ? std::format(
                                       "{}: {} // best past: {}",
                                       this->iteration(),
                                       shown(this->bestIterationFitness()),
                                       best_so_far
                                   )
                                 : std::format("{}: {}", this->iteration(), best_so_far);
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
        std::cout << "Starting an optimization run with algorithm \"" << this->algorithmName()
                  << "\"" << '\n'
                  << std::flush;
        break;

    case Gem::Geneva::InfoMode::ITERATION: {
        std::cout << this->progressLine() << '\n' << std::flush;
    } break;

    case Gem::Geneva::InfoMode::END:
        std::cout << "End of optimization reached in algorithm \"" << this->algorithmName() << "\""
                  << '\n'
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
 * Checks whether a better solution was found: the stall counter has then been set to 0. With
 * restarts that alone may mean that an attempt improved on itself, not on the run
 *
 * @return true if the current iteration improved on the best known fitness, false otherwise
 */
bool GOptimizationAlgorithmBase::progress() const {
    return 0 == stall_counter_ && improved_run_;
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
    checkThat(pluggable_om != nullptr, "Tried to register empty pluggable optimization monitor");
    pluggable_monitors_cnt_.push_back(pluggable_om);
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
 * @brief Registers a halt criterion of the program (see the header)
 */
void GOptimizationAlgorithmBase::registerHaltCriterion(
    const std::shared_ptr<GHaltCriterion> &criterion
) {
    checkThat(criterion != nullptr, "Tried to register an empty halt criterion");
    criterion->requireFits(*this);
    halt_criteria_.push_back(criterion);
}

/******************************************************************************/
/** @brief Registers a halt criterion of the algorithm's own (see the header) */
void GOptimizationAlgorithmBase::registerOwnHaltCriterion_(
    const std::shared_ptr<GHaltCriterion> &criterion
) {
    checkThat(criterion != nullptr, "Tried to register an empty halt criterion");
    own_criteria_.push_back(criterion);
}

/******************************************************************************/
/** @brief Removes the registered halt criteria */
void GOptimizationAlgorithmBase::resetHaltCriteria() {
    halt_criteria_.clear();
}

/******************************************************************************/
/** @brief Whether halt criteria were registered @return true if there is at least one */
bool GOptimizationAlgorithmBase::hasHaltCriteria() const {
    return not halt_criteria_.empty();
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
std::uint64_t GOptimizationAlgorithmBase::nEvaluations() const {
    return n_evaluations_;
}

/******************************************************************************/
/**
 * Adds evaluations to the count of the run (see nEvaluations()).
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
 *   algorithms of a GOptimizer chain start at 0, see chainOffset())
 */
std::uint32_t GOptimizationAlgorithmBase::startIteration() const {
    return start_iteration_;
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
std::uint32_t GOptimizationAlgorithmBase::chainOffset() const {
    return chain_offset_;
}

/******************************************************************************/
/**
 * Retrieves the current number of failed optimization attempts
 *
 * @return The current stall counter (number of consecutive improvement-free iterations)
 */
std::uint32_t GOptimizationAlgorithmBase::stallCounter() const {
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
/** @brief Sets the best known fitness after the last iteration (see the header) */
void GOptimizationAlgorithmBase::setBestGlobalFitness_(Fitness const &fitness) {
    best_known_primary_fitness_ = fitness;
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
 * Offers the last population to the global archive (see the header): by default as after every
 * iteration.
 *
 * @param best_individuals The global archive
 */
void GOptimizationAlgorithmBase::offerLastPopulation_(
    Genome::GGenomeFixedSizePriorityQueue &best_individuals
) {
    this->updateGlobalBestsPQ_(best_individuals);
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
 * Determines whether this is the first iteration of the running attempt, in a run without restarts
 * that of the run as a whole. A job resumed from a checkpoint goes on with an attempt that is past
 * its first iteration, so the first iteration of the job is none: the population, the bests and the run
 * state of the algorithm come from the checkpoint. An attempt that begins later in the job has one.
 *
 * @return A boolean indicating whether this is the first iteration
 */
bool GOptimizationAlgorithmBase::inFirstIteration() const {
    return iteration_ == attempt_start_iteration_ && not continues_run_;
}

/******************************************************************************/
/**
 * Determines whether the running attempt is past its first iteration; in a job resumed from a
 * checkpoint it always is (see inFirstIteration()).
 *
 * @return A boolean indicating whether it is past its first iteration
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
    return cp.mnemonic == this->algorithmMnemonic();
}

/******************************************************************************/
/**
 * The outcome of a range about to be evaluated in this process (see the header).
 *
 * @param start The first position of the range
 * @param end One past its last position
 * @return One slot for each position of the range: evaluated if its individual is due, else not due
 */
Gem::Courtier::GBatchOutcome
GOptimizationAlgorithmBase::localOutcome_(std::size_t start, std::size_t end) const {
    Gem::Courtier::GBatchOutcome outcome;
    for(std::size_t k = start; k < end; ++k) {
        outcome.slots.push_back(
            Gem::Courtier::GSlotOutcome{
                .state = population_.at(k)->is_due_for_processing()
                           ? Gem::Courtier::SlotState::EVALUATED
                           : Gem::Courtier::SlotState::NOT_DUE
            }
        );
    }
    return outcome;
}

/******************************************************************************/
/**
 * Notes for the end of the run what a submission came to: whether it evaluated anything, and
 * whether a halt broke it off, with the errors that were reported before the halt, so that a
 * failure is not hidden behind the limit.
 *
 * @param outcome The outcome of the submission
 */
void GOptimizationAlgorithmBase::noteOutcome_(const Gem::Courtier::GBatchOutcome &outcome) {
    evaluated_anything_ =
        evaluated_anything_ || outcome.count(Gem::Courtier::SlotState::EVALUATED) != 0;
    if(haltEnds_(outcome) &&
       std::ranges::any_of(outcome.slots, &Gem::Courtier::GSlotOutcome::withoutResult)) {
        halted_within_ = "A halt criterion ended the wait for a submission of iteration " +
                         std::to_string(iteration_) + ".\n";
        *halted_within_ +=
            outcome.count(Gem::Courtier::SlotState::ERROR_REPORTED) != 0
                ? "Evaluations had reported errors before:\n" + outcome.describe()
                : "No evaluation had reported an error: the limit is too short, or the evaluations "
                  "take too long or hang.\n";
    }
}

/******************************************************************************/
/**
 * Whether a halt criterion ended the wait for a submission (see the header).
 *
 * @param outcome The outcome of the submission so far
 * @return true if the run halts
 */
bool GOptimizationAlgorithmBase::haltEnds_(const Gem::Courtier::GBatchOutcome &outcome) {
    return outcome.wait_ended || Gem::Common::stopRequested();
}

/******************************************************************************/
/**
 * The individuals a repair may copy (see the header).
 *
 * @param items The individuals submitted
 * @param outcome The outcome of the submission so far
 * @return Observers of them, in their order
 */
std::vector<const Genome::GGenome *> GOptimizationAlgorithmBase::evaluatedSources_(
    std::span<const std::unique_ptr<Genome::GGenome>> items,
    const Gem::Courtier::GBatchOutcome &outcome
) const {
    std::vector<const Genome::GGenome *> sources;
    for(auto const &[item, slot] : std::views::zip(items, outcome.slots)) {
        if(slot.state == Gem::Courtier::SlotState::EVALUATED) {
            sources.push_back(item.get());
        }
    }
    if(sources.empty() && haltEnds_(outcome)) {
        // Halting, nothing of the submission came back: the evaluated individuals outside it (an
        // EA's parents) fill it, so that the iteration ends with a complete population
        for(std::size_t const k : evaluatedPositions(population_, 0, population_.size())) {
            sources.push_back(population_[k].get());
        }
    }
    return sources;
}

/******************************************************************************/
/**
 * Loads a source into the individual of a slot in place, which keeps the slot's address; an
 * individual that cannot load it is replaced by a clone.
 *
 * @param slot The slot
 * @param source An evaluated individual
 */
void GOptimizationAlgorithmBase::fillSlot_(
    std::unique_ptr<Genome::GGenome> &slot,
    const Genome::GGenome &source
) {
    if(not slot->loadContentFrom(source)) {
        slot = source.clone();
    }
}

/******************************************************************************/
/**
 * Fills a slot with an evaluated point while its scratch stays (see the header). The scratch is taken
 * out meanwhile, so the source may be an individual the scratch holds.
 *
 * @param slot The slot
 * @param source An evaluated individual
 */
void GOptimizationAlgorithmBase::fillSlotKeepingScratch_(
    std::unique_ptr<Genome::GGenome> &slot,
    const Genome::GGenome &source
) const {
    Genome::GAuxiliaryStore own = std::move(slot->scratch());
    fillSlot_(slot, source);
    slot->scratch() = std::move(own);
    slot->setAssignedIteration(iteration_);
}

/******************************************************************************/
/**
 * Draws the individuals of the unresolved slots anew (see the header).
 */
void GOptimizationAlgorithmBase::redrawSlots_(
    std::span<std::unique_ptr<Genome::GGenome>> items,
    const Gem::Courtier::GBatchOutcome &outcome,
    const std::function<bool(std::size_t)> &only
) const {
    std::size_t n_drawn = 0;
    for(std::size_t k = 0; k < items.size(); ++k) {
        if(outcome.slots[k].unresolved() && (not only || only(k)) &&
           items[k]->randomInit(ActivityMode::ADAPTED)) {
            ++n_drawn;
        }
    }
    if(n_drawn == 0) {
        return;
    }
    GEM_LOGGER << n_drawn << " start points among the " << items.size()
               << " individuals of a submission of " << this->algorithmMnemonic()
               << " have no result; they are drawn anew and evaluated in the same iteration."
               << '\n'
               << "If the evaluation has no value in a part of the search space, let it return the "
               << "worst case (worstCase()) there instead of NaN or an exception." << '\n'
               << GEM_WARNING;
}

/******************************************************************************/
/**
 * The default repair (see the header): copies of the individuals evaluated in this submission, taken
 * in turn, so that the slots without a result do not all hold copies of one individual. An
 * individual that was not due (a current state, a vertex) kept the result of an earlier
 * submission: it says nothing about this one, and a copy of it would make a failed proposal look
 * like a step back to where the search already was.
 */
void GOptimizationAlgorithmBase::repairSlots_(
    std::span<std::unique_ptr<Genome::GGenome>> items,
    const Gem::Courtier::GBatchOutcome &outcome,
    bool /* more_rounds */
) {
    if(this->needsEveryValue_() || this->leavesGaps_()) {
        return;
    }
    const std::vector<const Genome::GGenome *> sources = evaluatedSources_(items, outcome);
    if(sources.empty()) {
        return;
    }
    std::size_t n_filled = 0;
    for(auto const &[item, slot] : std::views::zip(items, outcome.slots)) {
        // One that is processed or due was repaired by an algorithm before it left the rest to this
        if(not slot.unresolved() || item->is_processed() || item->is_due_for_processing()) {
            continue;
        }
        fillSlot_(item, *sources[n_filled % sources.size()]);
        ++n_filled;
    }
}

/******************************************************************************/
/**
 * The evaluations the limit on them leaves an iteration beside those it announced: nothing,
 * once the minima of the run have carried it past the limit.
 *
 * @param announced The evaluations the iteration announced
 * @return What is left; the largest number without a limit
 */
std::uint64_t GOptimizationAlgorithmBase::spareEvaluations_(std::uint64_t announced) const {
    std::optional<std::uint64_t> const limit = this->evaluationLimit_();
    if(not limit) {
        return std::numeric_limits<std::uint64_t>::max();
    }
    const std::uint64_t used = n_evaluations_ + announced;
    return *limit > used ? *limit - used : 0;
}

/******************************************************************************/
/**
 * The repair of a submission through the consumer: repairSlots_() within the limit on evaluations.
 * An individual it marks due is a new point, so it is counted as an evaluation; a further round
 * is offered only while the limit leaves room for one evaluation per open slot beside those the
 * iteration announced.
 *
 * @param items The individuals submitted
 * @param outcome The outcome of the submission so far
 * @param more_rounds Whether the consumer evaluates another round
 */
void GOptimizationAlgorithmBase::repairWithinLimit_(
    std::span<std::unique_ptr<Genome::GGenome>> items,
    const Gem::Courtier::GBatchOutcome &outcome,
    bool more_rounds
) {
    const auto n_open = static_cast<std::uint64_t>(
        std::ranges::count_if(outcome.slots, &Gem::Courtier::GSlotOutcome::unresolved)
    );
    more_rounds = more_rounds && n_open <= spare_evaluations_;
    this->repairSlots_(items, outcome, more_rounds);
    for(auto const &[item, slot] : std::views::zip(items, outcome.slots)) {
        if(not slot.unresolved() || not item || not item->is_due_for_processing()) {
            continue;
        }
        if(more_rounds) {
            --spare_evaluations_;
            this->countEvaluations_(1);
        }
        else {
            item->mark_as_ignorable(); // the limit leaves no room to evaluate it
        }
    }
}

/******************************************************************************/
/**
 * Repairs and settles a submission evaluated outside the consumer (see the header).
 */
void GOptimizationAlgorithmBase::settleOutcome_(
    std::vector<std::unique_ptr<Genome::GGenome>> &work_items,
    std::size_t start,
    Gem::Courtier::GBatchOutcome &outcome,
    const std::function<void()> &evaluate_due
) {
    checkThat(
        start + outcome.slots.size() <= work_items.size(),
        "settleOutcome_(): the outcome reaches past the work items"
    );
    const auto items = std::span(work_items).subspan(start, outcome.slots.size());
    const std::size_t max_rounds = evaluate_due ? this->submissionPolicy_().max_repair_rounds : 0;
    for(std::size_t round = 0; outcome.anyUnresolved(); ++round) {
        Gem::Courtier::GBaseConsumerT<Genome::GGenome>::repairSlots(
            items,
            outcome,
            [this](auto batch, auto const &so_far, bool more_rounds) {
                this->repairWithinLimit_(batch, so_far, more_rounds);
            },
            round < max_rounds && not haltEnds_(outcome)
        );
        if(std::ranges::none_of(items, [](auto const &p) { return p->is_due_for_processing(); })) {
            break; // every slot is filled, or left for good
        }
        evaluate_due();
    }
    this->concludeSubmission_(outcome);
}

/******************************************************************************/
/**
 * Decides whether the algorithm goes on with a submission whose slots were repaired (see the header).
 *
 * @param outcome The outcome of the submission
 */
void GOptimizationAlgorithmBase::concludeSubmission_(const Gem::Courtier::GBatchOutcome &outcome) {
    using enum Gem::Courtier::SlotState;
    this->noteOutcome_(outcome);
    if(std::ranges::none_of(outcome.slots, &Gem::Courtier::GSlotOutcome::withoutResult)) {
        return;
    }
    // The wait was ended by a halt criterion (a stop request -- an external program ends at one --,
    // the termination file, the run's time limit): the run halts, it does not end early. An
    // algorithm that needs every value goes back to the state before the iteration (optimize());
    // any other fills its open slots as always and halts at the end of the iteration.
    const bool halting = haltEnds_(outcome);
    if(halting && (this->needsEveryValue_() || this->leavesGaps_())) {
        this->dropIteration_(outcome);
    }
    if(this->leavesGaps_()) {
        // The algorithm takes the gaps out itself, also where they are the whole submission: its
        // points are given beforehand, so it ends by itself even if every evaluation fails
        return;
    }
    // A submission of which nothing was evaluated ends the algorithm also when its slots could be
    // filled from elsewhere: evaluations that all fail would otherwise keep it running for nothing
    if(not halting && outcome.count(EVALUATED) == 0) {
        endEarly_(
            "No individual of the submission could be evaluated at all.\n" + outcome.describe()
        );
    }
    if(outcome.anyUnresolved()) {
        std::string reason;
        if(not this->needsEveryValue_()) {
            // An error is what keeps an algorithm from filling a slot; a slot that is only late may
            // have been left open with it
            const auto reported_error = [](Gem::Courtier::GSlotOutcome const &slot) {
                return slot.unresolved() && slot.state == ERROR_REPORTED;
            };
            auto open = std::ranges::find_if(outcome.slots, reported_error);
            if(open == outcome.slots.end()) {
                open =
                    std::ranges::find_if(outcome.slots, &Gem::Courtier::GSlotOutcome::unresolved);
            }
            reason = "The individual in slot " +
                     std::to_string(std::distance(outcome.slots.begin(), open)) +
                     " has no result and may not be replaced by a copy.\n" +
                     "If its evaluation has no value there, let it return the worst case "
                     "(worstCase()) instead of NaN or an exception.\n";
        }
        // NOLINTNEXTLINE(bugprone-std-exception-baseclass): a signal to optimize(), see the type
        throw GAlgorithmEndsEarly{.reason = reason + outcome.describe(), .stopped = halting};
    }

    const auto n_filled =
        std::ranges::count_if(outcome.slots, &Gem::Courtier::GSlotOutcome::filled);
    if(halting) {
        GEM_LOGGER << "The wait for a submission of " << this->algorithmMnemonic()
                   << " ended at a halt criterion; " << n_filled << " of " << outcome.slots.size()
                   << " individuals have no result, their slots hold "
                   << "copies of evaluated ones, and the run halts after this iteration" << '\n'
                   << GEM_LOGGING;
        return;
    }
    GEM_LOGGER << n_filled << " of " << outcome.slots.size() << " individuals of a submission of "
               << this->algorithmMnemonic() << " have no result (" << outcome.count(ERROR_REPORTED)
               << " reported an error, " << (outcome.count(OUTSTANDING) + outcome.count(GIVEN_UP))
               << " did not come back in time); their slots hold copies of an evaluated one" << '\n'
               << GEM_WARNING;
}

/******************************************************************************/
/**
 * Leaves the iteration at a halt (see the header): a signal to optimize(), which goes on with
 * haltMidIteration_().
 */
void GOptimizationAlgorithmBase::dropIteration_(const Gem::Courtier::GBatchOutcome &outcome) {
    this->noteOutcome_(outcome);
    // NOLINTNEXTLINE(bugprone-std-exception-baseclass): a signal to optimize(), see the type
    throw GAlgorithmEndsEarly{.reason = outcome.describe(), .stopped = true};
}

/******************************************************************************/
/**
 * The halt of an iteration whose wait a halt criterion ended. With the state before the iteration
 * (an algorithm with keepsStateBefore_() that writes checkpoints) the iteration is
 * dropped and the run ends with that state, which the final checkpoint holds. Without it the run
 * ends with what was evaluated and the best known, and the incomplete iteration is not
 * checkpointed. Either way a halt, never an early end.
 *
 * @param before_iteration The state before the iteration, or empty
 * @param broken_off Takes the population of a dropped iteration when the state before it takes
 * its place: what was evaluated in it still joins the archive of the bests, after the checkpoint
 * @return true if the iteration was dropped without a state to replace it (no final checkpoint)
 */
bool GOptimizationAlgorithmBase::haltMidIteration_(
    std::unique_ptr<GOptimizationAlgorithmBase> &before_iteration,
    std::vector<std::unique_ptr<Genome::GGenome>> &broken_off
) {
    halted_ = true; // the final checkpoint, if any, is written as such
    last_halt_ = this->waitEndHalt_(this->haltContext_());
    if(before_iteration) {
        GEM_LOGGER << "A halt criterion ended the wait while iteration " << iteration_
                   << " of the algorithm " << this->algorithmMnemonic()
                   << " was evaluated; the iteration is dropped, and the run ends with "
                   << "the state before it" << '\n'
                   << GEM_LOGGING;
        broken_off = std::exchange(population_, {});
        this->goBackTo_(*before_iteration);
        halted_ = true;
        return false;
    }
    GEM_LOGGER << "A halt criterion ended the wait while iteration " << iteration_
               << " of the algorithm " << this->algorithmMnemonic()
               << " was evaluated; it ends with what was evaluated" << '\n'
               << GEM_LOGGING;
    keepEvaluatedIndividuals_();
    return true;
}

/******************************************************************************/
/**
 * Goes back to a state kept in this run (see the header). It is a copy: its monitors are clones, and it
 * starts anew. The registered monitors go on, taken out so that the load does not write into them.
 */
void GOptimizationAlgorithmBase::goBackTo_(GOptimizationAlgorithmBase const &state) {
    const std::uint32_t iteration = iteration_; // one past the last iteration that ran
    const std::uint32_t start_iteration = start_iteration_;
    auto monitors = std::exchange(pluggable_monitors_cnt_, {});
    this->load(state);
    pluggable_monitors_cnt_ = std::move(monitors);
    start_iteration_ = start_iteration;
    iteration_ = iteration;
}

/******************************************************************************/
/**
 * Ends the run when the setting on_unresolved asks for it (END_RUN), instead of the algorithm.
 *
 * @param reason What could not be evaluated, as the outcome says
 * @throws Gem::Common::GException with @p reason under END_RUN
 */
void GOptimizationAlgorithmBase::endRunIfAsked_(const std::string &reason) const {
    if(this->settings().on_unresolved == HaltAction::END_RUN) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The run ends (on_unresolved END_RUN): the algorithm " << this->algorithmMnemonic()
            << " cannot go on in iteration " << iteration_
            << ", since its submission could not be evaluated in full:" << '\n'
            << reason
        );
    }
}

/******************************************************************************/
/**
 * Ends the algorithm early (see the header): the signal concludeSubmission_() gives, taken by the run
 * loop of optimize().
 *
 * @param reason What could not be evaluated, in words; the early end records it
 */
void GOptimizationAlgorithmBase::endEarly_(std::string reason) {
    // NOLINTNEXTLINE(bugprone-std-exception-baseclass): a signal to optimize(), see the type
    throw GAlgorithmEndsEarly{.reason = std::move(reason)};
}

/******************************************************************************/
/**
 * @brief The population an algorithm that ends early is left with: its evaluated individuals and
 * the best individual found so far. If there is neither, nothing has been evaluated in this run:
 * the individuals stay unevaluated, due for processing.
 */
void GOptimizationAlgorithmBase::keepEvaluatedIndividuals_() {
    std::unique_ptr<Genome::GGenome> best = bestCopyOf(best_global_individuals_pq_);
    std::vector<std::unique_ptr<Genome::GGenome>> kept;
    for(auto &ind : population_) {
        if(ind->is_processed() && not ind->has_errors()) {
            kept.push_back(std::move(ind));
        }
    }
    if(kept.empty() && not best) {
        for(auto const &ind : population_) {
            ind->mark_as_due_for_processing();
        }
        GEM_LOGGER << "The algorithm " << this->algorithmMnemonic()
                   << " has not evaluated anything in this run; its individuals stay unevaluated"
                   << '\n'
                   << GEM_WARNING;
        return;
    }
    if(best) {
        kept.push_back(std::move(best));
    }
    population_ = std::move(kept);
}

/******************************************************************************/
/**
 * Submits the population's [start, end) range for evaluation. The population element IS the work item
 * (a Genome::GGenome carrying its own OA scratch), so the population vector is the submission
 * vector: workOn() submits a span over the live sub-range and evaluates it in place, the scratch of
 * each individual with it.
 *
 * @param start The index of the first individual in the population to be evaluated
 * @param end One past the index of the last individual to be evaluated (range is [start, end))
 * @return The outcome of every slot of the range
 */
Gem::Courtier::GBatchOutcome
GOptimizationAlgorithmBase::workOnPopulation(std::size_t start, std::size_t end) {
    return this->workOn(population_, start, end);
}

/******************************************************************************/
/**
 * @brief Evaluates points as copies of the individual at a position of the population, each copy
 * with the active floating-point values of one point, submitted at once through workOn()
 *
 * @param position The position of the individual that is copied for each point
 * @param points The points, each the active floating-point values in the normalized internal coordinate
 * @return The evaluated copies, in the order of the points
 */
std::vector<std::unique_ptr<Genome::GGenome>> GOptimizationAlgorithmBase::evaluateCopies_(
    std::size_t position,
    std::vector<std::vector<double>> const &points
) {
    std::vector<std::unique_ptr<Genome::GGenome>> probes;
    probes.reserve(points.size());
    for(auto const &point : points) {
        auto probe = population_.at(position)->clone();
        probe->setInternalFpValues(point, ActivityMode::ADAPTED);
        probes.push_back(std::move(probe));
    }
    this->workOn(probes, 0, probes.size());
    return probes;
}

/******************************************************************************/
/**
 * @brief Evaluates points as copies of the individual at a position of the population (the probes of
 * a line search or of a curvature): each copy takes the active floating-point values of one point,
 * and all of them are submitted at once through workOn(), so that they are evaluated on whatever
 * consumer the process uses -- serial, threads, network or GPU.
 *
 * @param position The position of the individual that is copied for each point
 * @param points The points, each the active floating-point values in the normalized internal coordinate
 * @return One min-only transformed fitness per point, in the order of the points
 */
std::vector<double> GOptimizationAlgorithmBase::evaluateProbes_(
    std::size_t position,
    std::vector<std::vector<double>> const &points
) {
    const std::vector<std::unique_ptr<Genome::GGenome>> probes =
        this->evaluateCopies_(position, points);
    std::vector<double> values;
    values.reserve(probes.size());
    for(auto const &probe : probes) {
        values.push_back(minOnlyTransformedFitness(*probe));
    }
    return values;
}

/******************************************************************************/
/**
 * Submits the sub-range [start, end) of @p work_items to the one process-wide consumer as a
 * std::span over exactly that range, so the results land in the items themselves. Only the
 * individuals of the range that are due for processing (changed since their last evaluation) are
 * evaluated; the others keep their results. The policy is the algorithm's (submissionPolicy_()),
 * with this run as the submitter; the slots without a result are repaired during the submission
 * (repairSlots_()), and concludeSubmission_() decides whether the algorithm goes on.
 *
 * @param work_items The work-item vector whose sub-range is submitted (evaluated in place)
 * @param start The index of the first work item in the contiguous sub-range to submit
 * @param end One past the index of the last work item to submit (range is [start, end), clamped to the vector size)
 * @return The outcome of every slot of the range
 */
Gem::Courtier::GBatchOutcome GOptimizationAlgorithmBase::workOn(
    std::vector<std::unique_ptr<Genome::GGenome>> &work_items,
    std::size_t start,
    std::size_t end
) {
    // Clamp the requested range to the population and bail out if it is empty.
    end = std::min(end, work_items.size());
    if(end <= start) {
        return {};
    }

    std::span<std::unique_ptr<Genome::GGenome>> const sp(work_items.data() + start, end - start);
    // Only the individuals that are due are evaluated; an unchanged one keeps its result
    this->countEvaluations_(static_cast<std::uint64_t>(std::ranges::count_if(sp, [](auto const &p) {
        return p && p->is_due_for_processing();
    })));
    const auto consumer = this->consumerForSubmission_();
    Gem::Courtier::GSubmissionPolicy policy = this->submissionPolicy_();
    policy.submitter = submitter_;
    policy.wait_end = this->waitEnd_();
    policy.content_may_change = not this->demandsUnchangedItems_();
    Gem::Courtier::GBatchOutcome outcome = consumer->processBatch(
        sp,
        policy,
        [this](auto items, auto const &so_far, bool more_rounds) {
            this->repairWithinLimit_(items, so_far, more_rounds);
        }
    );
    this->concludeSubmission_(outcome);
    return outcome;
}

/******************************************************************************/
/**
 * What ends the wait for a submission of this run besides its policy (see the header): the
 * termination file, if set, modified after the run started, and the end of max_duration or of the
 * time limit of the whole run, the earlier one, once the minima of the run (min_iterations after
 * this iteration, min_duration) would let it halt; a stop request always
 * (Gem::Common::WaitEnd::reached()).
 *
 * @return The wait end
 */
Gem::Common::WaitEnd GOptimizationAlgorithmBase::waitEnd_() const {
    const auto &s = this->settings();
    Gem::Common::WaitEnd end;
    end.termination_file = s.termination_file;
    end.since = file_start_time_;
    if(iteration_ + 1 < s.min_iterations) {
        return end;
    }
    if(s.max_duration.value.count() != 0 && s.max_duration.value >= s.min_duration.value) {
        end.deadline = run_time_limit_.deadline();
    }
    if(auto of_run = chain_place_ ? chain_place_->time_limit.deadline() : std::nullopt) {
        // Not before min_duration has passed
        auto const at_least =
            std::chrono::steady_clock::now() + (s.min_duration.value - run_time_limit_.elapsed());
        of_run = (std::max)(*of_run, at_least);
        end.deadline = (std::min)(end.deadline.value_or(*of_run), *of_run);
    }
    return end;
}

/******************************************************************************/
/**
 * @brief Returns the one process-wide consumer.
 *
 * The algorithm is transport-agnostic: it neither builds nor selects a consumer. It asks for the process
 * consumer, which the launcher established; an algorithm run without one (a standalone algorithm, a
 * test) gets the default consumer from Geneva's module (Gem::Courtier::ensureProcessConsumer()).
 *
 * @return The shared consumer this algorithm submits through
 */
std::shared_ptr<Gem::Courtier::GBaseConsumerT<Genome::GGenome>>
GOptimizationAlgorithmBase::consumerForSubmission_() {
    return Gem::Courtier::ensureProcessConsumer<Genome::GGenome>(Gem::Geneva::consumerModules());
}

/******************************************************************************/
/**
 * @brief Drains the consumer's late-return buffer and returns only the late returns that are SAFE TO
 * INTEGRATE. See the header for the full contract; in short this is the single, algorithm-agnostic gate
 * every OA reaps late returns through, applying a VALIDITY filter (clean successes only) and an IDENTITY
 * filter (drop a return whose submission UUID is already live or occurs twice among the returns).
 *
 * @return A vector of integrable late-returned individuals the consumer buffered
 */
std::vector<std::unique_ptr<Genome::GGenome>> GOptimizationAlgorithmBase::getOldWorkItems() const {
    // Take the LATE returns the consumer kept for this run -- results that came back after their
    // batch had closed (none for a local consumer). Only this run's own: the consumer keeps them per
    // submitter. The OA folds the integrable individuals into the next selection.
    const auto consumer = Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance().consumer();
    if(not consumer) {
        return {};
    }
    auto items = consumer->getLateReturns(submitter_);
    return this->integrableLateReturns_(std::move(items));
}

/******************************************************************************/
/**
 * Waits, up to one time limit of this run's policy, for @p n late returns, and takes them as
 * getOldWorkItems() does (see the header).
 *
 * @param n How many late returns to wait for
 * @return The late returns that are safe to integrate
 */
std::vector<std::unique_ptr<Genome::GGenome>>
GOptimizationAlgorithmBase::awaitOldWorkItems_(std::size_t n) const {
    const auto consumer = Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance().consumer();
    if(not consumer) {
        return {};
    }
    Gem::Courtier::GSubmissionPolicy policy = this->submissionPolicy_();
    policy.submitter = submitter_;
    policy.wait_end = this->waitEnd_();
    return this->integrableLateReturns_(consumer->awaitLateReturns(policy, n));
}

/******************************************************************************/
/**
 * The late returns of @p items that are safe to integrate (see getOldWorkItems())
 *
 * @param items Late returns, as the consumer handed them over
 * @return Those that are safe to integrate
 */
std::vector<std::unique_ptr<Genome::GGenome>> GOptimizationAlgorithmBase::integrableLateReturns_(
    std::vector<std::unique_ptr<Genome::GGenome>> items
) const {
    // Nothing to filter (a local consumer has no late returns): no set of the population's ids
    if(items.empty()) {
        return items;
    }
    // Pre-load the set with the UUIDs of the LIVE population: a return with one of them is rejected. A
    // late return of courtier's networked consumers has a UUID of its own, not that of the individual
    // submitted (see the header). retainIntegrableLateReturns() then drops invalid returns and those
    // whose UUID is in the set.
    auto seen = population_ |
                std::views::transform([](const auto &p) { return p->submissionUuid(); }) |
                std::ranges::to<std::set<Gem::Courtier::SUBMISSION_UUID_TYPE>>();
    retainIntegrableLateReturns(items, seen);
    return items;
}

/******************************************************************************/
/**
 * @brief The pure validity + identity filter behind getOldWorkItems(). See the header for the
 * contract. Static: it needs no consumer, and is tested with items made for the test.
 *
 * @param items The drained late returns to filter (mutated in place)
 * @param seen The set of already-represented submission UUIDs (updated with survivors)
 */
void GOptimizationAlgorithmBase::retainIntegrableLateReturns(
    std::vector<std::unique_ptr<Genome::GGenome>> &items,
    std::set<Gem::Courtier::SUBMISSION_UUID_TYPE> &seen
) {
    // Only clean successes stay: processed and without errors (the two exclude each other today)
    std::erase_if(items, [](const auto &x) -> bool {
        return (not x->is_processed()) || x->has_errors();
    });

    // IDENTITY: drop a return whose UUID is in the set (the caller may pre-load the live population's)
    // or that recurs among these returns. set::insert reports false on a duplicate, so the first occurrence
    // of each UUID is kept and every later one removed.
    std::erase_if(items, [&seen](const auto &x) -> bool {
        return not seen.insert(x->submissionUuid()).second;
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
    // Borrowed, as in Gem::Common::objectToString(): the pointer must not delete *this
    auto const nothing = [](GOptimizationAlgorithmBase *) { /* borrowed: nothing to delete */ };
    using borrowed_ptr = std::unique_ptr<GOptimizationAlgorithmBase, decltype(nothing)>;
    GCheckpointFile<borrowed_ptr> const cp{
        .mnemonic = this->algorithmMnemonic(),
        .geneva_version = GEM_VERSION_STRING,
        .geneva_commit = std::string(Gem::Common::gemCommit()),
        .algorithm = borrowed_ptr(
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): saving never mutates
            const_cast<GOptimizationAlgorithmBase *>(this),
            nothing
        ),
        .read_algorithm_of = {}
    };
    Gem::Common::SerializationMode const ser_mode = this->settings().checkpoint_format;
    Gem::Common::archiveToFile(output_file, "checkpoint", cp, ser_mode);
}

/******************************************************************************/
/**
 * @brief Retrieves the best individual found up to now
 * @return A copy of the globally best individual found so far, or an empty pointer if none was recorded
 */
std::unique_ptr<Genome::GGenome> GOptimizationAlgorithmBase::getBestGlobalIndividual_() const {
    return bestCopyOf(best_global_individuals_pq_);
}

/******************************************************************************/
/**
 * @brief Retrieves the best individuals found up to now (the content of the archive)
 * @return Copies of the globally best individuals found so far
 */
std::vector<std::unique_ptr<Genome::GGenome>>
GOptimizationAlgorithmBase::getBestGlobalIndividuals_() const {
    return copiesOf(best_global_individuals_pq_);
}

/******************************************************************************/
/**
 * @brief Retrieves the best individual of the iteration
 * @return A copy of the best individual of the current iteration, or an empty pointer if none was recorded
 */
std::unique_ptr<Genome::GGenome> GOptimizationAlgorithmBase::getBestIterationIndividual_() const {
    return bestCopyOf(best_iteration_individuals_pq_);
}

/******************************************************************************/
/**
 * @brief Retrieves the best individuals of the iteration (the content of the archive)
 * @return Copies of the current iteration's best individuals
 */
std::vector<std::unique_ptr<Genome::GGenome>>
GOptimizationAlgorithmBase::getBestIterationIndividuals_() const {
    return copiesOf(best_iteration_individuals_pq_);
}

/******************************************************************************/
/**
 * @brief Refuses an individual whose post-processor is allowed by name for this algorithm, if this
 * algorithm cannot work with changed individuals (see the header).
 */
void GOptimizationAlgorithmBase::refuseNamedPostProcessor_(const Genome::GGenome &ind) const {
    const auto *const post_processor =
        dynamic_cast<const GPostProcessorBaseT<Genome::GGenome> *>(ind.postProcessor());
    if(not post_processor or not this->demandsUnchangedItems_()) {
        return;
    }
    const std::string oa_mnemonic = this->algorithmMnemonic();
    Gem::Common::checkThat(
        not post_processor->postProcessingNames(oa_mnemonic),
        "The post-processor ",
        post_processor->name(),
        " is allowed for the algorithm ",
        oa_mnemonic,
        " (allowPostProcessingFor()), which cannot work with individuals that a "
        "post-processor changes: it takes each value for that of the point it submitted. "
        "Allow the post-processor for other algorithms only."
    );
}

/******************************************************************************/
/**
 * @brief Allows to set the personality type of the individuals, and decides whether their
 * post-processor may run under this algorithm
 * @throws GException if a post-processor is allowed by name for this algorithm and the algorithm's
 *         individuals may not change (demandsUnchangedItems_())
 */
void GOptimizationAlgorithmBase::setIndividualPersonalities() {
    const std::string oa_mnemonic = this->algorithmMnemonic();
    bool not_run_said = false; // one line per run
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
        const auto *const pp = ind->postProcessor();
        if(pp) {
            const auto *const post_processor =
                dynamic_cast<const GPostProcessorBaseT<Genome::GGenome> *>(pp);
            bool eligible =
                post_processor != nullptr and post_processor->postProcessingAllowedFor(oa_mnemonic);
            if(eligible and this->demandsUnchangedItems_()) {
                this->refuseNamedPostProcessor_(*ind);
                eligible = false;
                if(not not_run_said) {
                    not_run_said = true;
                    GEM_LOGGER << "The post-processor " << post_processor->name()
                               << ", allowed for all algorithms, does not run under the algorithm "
                               << oa_mnemonic
                               << ", which cannot work with individuals that it changes" << '\n'
                               << GEM_LOGGING;
                }
            }
            ind->vetoPostProcessing(not eligible);
        }
    }
}

/******************************************************************************/
/**
 * Sets the configured size of the population
 *
 * @param configured_population_size The desired size of the population
 */
void GOptimizationAlgorithmBase::setConfiguredPopulationSize(
    std::size_t configured_population_size
) {
    configured_population_size_ = configured_population_size;
}

/******************************************************************************/
/** @brief The time the limit of the whole run leaves (see the header) */
std::optional<std::chrono::duration<double>> GOptimizationAlgorithmBase::runTimeLeft_() const {
    if(not chain_place_ || chain_place_->time_limit.limit().count() <= 0.) {
        return std::nullopt;
    }
    return chain_place_->time_limit.remaining();
}

/******************************************************************************/
/** @brief The halt of the algorithm before this one in the chain (see the header) */
std::optional<Halt> GOptimizationAlgorithmBase::previousHalt_() const {
    return chain_place_ ? chain_place_->previous_halt : std::nullopt;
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
        this->settings().n_adaption_threads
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
    for(auto const &[pos, individual] : Gem::Common::enumerate(population_)) {
        individual->personalityTraits<GPositionPersonalityTraits>().setPopulationPosition(
            static_cast<std::size_t>(pos)
        );
    }
}

/******************************************************************************/
/**
 * @brief Update the stall counter, which compares with the best of the running attempt, and the
 * best of the run. We use the transformed fitness for comparison
 * here, so we can usually deal with finite values (due to the transformation
 * in the case of a constraint violation).
 *
 * @param best_eval The best raw and transformed fitness tuple found in the current iteration; the transformed value is compared against the best known so far
 */
void GOptimizationAlgorithmBase::updateStallCounter(const Fitness &best_eval) {
    // We assume the same MaxMode for all individuals
    const auto m = population_.at(0)->settings().max_mode;
    if(isStrictlyBetter(best_eval.transformed, attempt_best_.transformed, m)) {
        attempt_best_ = best_eval;
        stall_counter_ = 0;
    }
    else {
        stall_counter_++;
    }
    improved_run_ =
        isStrictlyBetter(best_eval.transformed, best_known_primary_fitness_.transformed, m);
    if(improved_run_) {
        best_known_primary_fitness_ = best_eval;
    }
}

/******************************************************************************/
/**
 * The limit on the evaluations of this run: the setting max_evaluations, or what the limit of the
 * whole run leaves behind the algorithms before, whichever is narrower.
 *
 * @return The limit; not set if there is neither
 */
std::optional<std::uint64_t> GOptimizationAlgorithmBase::evaluationLimit_() const {
    std::optional<std::uint64_t> limit;
    if(std::uint64_t const own = this->settings().max_evaluations; own != 0) {
        limit = own;
    }
    if(chain_place_ && chain_place_->max_evaluations != 0) {
        std::uint64_t const of_run = chain_place_->max_evaluations;
        std::uint64_t const left = of_run > chain_evaluations_ ? of_run - chain_evaluations_ : 0;
        limit = (std::min)(limit.value_or(left), left);
    }
    return limit;
}

/******************************************************************************/
/**
 * The evaluations the next iteration announces (nextIterationEvaluations_()), checked against the
 * limit on evaluations. Before the first iteration of a new run, which always runs, a limit that
 * leaves no room for it is an error; the others are checked by the halt criteria before they start,
 * and those of a resumed run go on beyond the limit while its minima ask for it. An error is also
 * the setting max_evaluations of an algorithm that cannot state its count.
 *
 * @return The evaluations the next iteration will request, or an upper bound of them; not set
 * without a limit, and under that of the whole run alone if the algorithm cannot state them
 */
std::optional<std::uint64_t> GOptimizationAlgorithmBase::announcedEvaluations_() const {
    std::optional<std::uint64_t> const limit = this->evaluationLimit_();
    if(not limit) {
        return std::nullopt;
    }
    std::uint64_t const own = this->settings().max_evaluations;
    std::optional<std::uint64_t> const next = this->nextIterationEvaluations_();
    if(not next && own != 0) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The algorithm " << this->algorithmMnemonic()
            << " cannot state the evaluations of its iterations," << '\n'
            << "so it does not support the limit max_evaluations (" << own
            << "). Set it to 0 for this algorithm." << '\n'
        );
    }
    if(this->inFirstIteration() && next && *next > *limit) {
        std::string const which =
            own == *limit ? std::format(
                                "max_evaluations {} of the algorithm {}",
                                own,
                                this->algorithmMnemonic()
                            )
                          : std::format(
                                "max_run_evaluations {} of the whole run, which begins with {},",
                                chain_place_ ? chain_place_->max_evaluations : 0,
                                this->algorithmMnemonic()
                            );
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The limit " << which << " leaves no room" << '\n'
            << "for the " << *next << " evaluations of its first iteration." << '\n'
        );
    }
    return next;
}

/******************************************************************************/
namespace {
/**
 * @brief Asks a ready-made criterion with the limit a setting has now
 * @tparam criterion_type The class of the criterion
 * @param now The state of the run @param limit The arguments of its constructor
 * @return The halt, which refers to the criterion; not set if it is not reached
 */
template <std::derived_from<GHaltCriterion> criterion_type, typename... args_type>
std::optional<Halt> askLimit(HaltContext const &now, args_type... limit) {
    auto const criterion = std::make_shared<criterion_type>(limit...);
    std::optional<Halt> halt = criterion->check(now);
    if(halt) {
        halt->criterion = criterion;
    }
    return halt;
}
} // namespace

/******************************************************************************/
/**
 * How the user ends a run and the wait for its submissions at any time: by a stop request, or by
 * the termination file (modified after the start of the run; a file that does not exist was not).
 * Both end the whole run, a chain included.
 *
 * @return The reason; not set if neither has happened
 */
std::optional<Halt> GOptimizationAlgorithmBase::userHalt_() const {
    const auto &s = this->settings();
    Gem::Common::WaitEnd run_end;
    run_end.termination_file = s.termination_file;
    run_end.since = file_start_time_;
    switch(run_end.cause()) {
    case Gem::Common::WaitEndCause::STOP_REQUEST:
        return Halt{
            .action = HaltAction::END_RUN,
            .kind = HaltKind::STOPPED,
            .name = "stop_request",
            .reason = "a stop was requested"
        };
    case Gem::Common::WaitEndCause::TERMINATION_FILE:
        return Halt{
            .action = HaltAction::END_RUN,
            .kind = HaltKind::STOPPED,
            .name = "termination_file",
            .reason = s.termination_file.value_or(std::filesystem::path()).string() +
                      " was modified after the start of the optimization"
        };
    case Gem::Common::WaitEndCause::DEADLINE:
    case Gem::Common::WaitEndCause::NONE:
        break;
    }
    return std::nullopt;
}

/******************************************************************************/
/**
 * What has ended the wait for a submission (waitEnd_()): the user, or one of the two time limits,
 * that of the whole run first.
 *
 * @return The reason; not set if none of them has happened
 */
std::optional<Halt> GOptimizationAlgorithmBase::waitEndHalt_(HaltContext const &now) const {
    if(std::optional<Halt> user = this->userHalt_()) {
        return user;
    }
    if(chain_place_) {
        if(auto of_run = askLimit<GDurationCriterion>(
               now,
               chain_place_->time_limit.limit(),
               HaltScope::RUN,
               HaltAction::END_RUN
           )) {
            return of_run;
        }
    }
    return askLimit<GDurationCriterion>(
        now,
        this->settings().max_duration.value,
        HaltScope::ALGORITHM
    );
}

/******************************************************************************/
/**
 * The limits of the whole run (GOptimizer::setMaxRunEvaluations(), setMaxRunDuration()): its
 * evaluations are used up, or its time has passed.
 *
 * @return The halt that ends the run; not set while something is left
 */
std::optional<Halt> GOptimizationAlgorithmBase::runLimit_(HaltContext const &now) const {
    if(not chain_place_) {
        return std::nullopt;
    }
    HaltContext used_up = now;
    used_up.next_evaluations
        .reset(); // what this algorithm would need says nothing about the others
    auto reached = askLimit<GEvaluationCriterion>(
        used_up,
        chain_place_->max_evaluations,
        HaltScope::RUN,
        HaltAction::END_RUN
    );
    if(not reached) {
        reached = askLimit<GDurationCriterion>(
            now,
            chain_place_->time_limit.limit(),
            HaltScope::RUN,
            HaltAction::END_RUN
        );
    }
    return reached;
}

/******************************************************************************/
/**
 * The look-ahead of the limit on the evaluations of the whole run. It ends this algorithm alone:
 * one behind it may need fewer.
 *
 * @return The halt; not set if the next iteration fits
 */
std::optional<Halt> GOptimizationAlgorithmBase::runLookAhead_(HaltContext const &now) const {
    return chain_place_
             ? askLimit<GEvaluationCriterion>(now, chain_place_->max_evaluations, HaltScope::RUN)
             : std::nullopt;
}

/******************************************************************************/
/**
 * Asks the halt criteria after an iteration (and before the first one of a resumed run): the run ends if one
 * has been reached. The look-ahead of the limit of the whole run comes last, so that an algorithm
 * that has reached its own end says so.
 */
void GOptimizationAlgorithmBase::haltIfReached_() {
    HaltContext const now = this->haltContext_();
    Asked asked = this->withCriteria_(this->settingsHalt_(now), now);
    if(not asked.halt && this->minimaPassed_()) {
        asked.halt = this->runLookAhead_(now);
    }
    if(asked.halt && this->mayRestartAfter_(*asked.halt)) {
        asked.halt = this->restart_(std::move(*asked.halt), std::move(asked.against_restart));
    }
    haltBecause_(std::move(asked.halt));
}

/******************************************************************************/
namespace {
/**
 * The most a population grows by restarts, as a multiple of the first one: 2^10, one doubling more than
 * the 9 restarts usual for IPOP. Without it a run without a limit would double its population
 * until the memory is full; later attempts keep this size
 */
constexpr double MOST_GROWTH = 1024.;
} // namespace

/******************************************************************************/
/** @brief Whether a halt leads to a restart, if nothing speaks against it (see the header) */
bool GOptimizationAlgorithmBase::mayRestartAfter_(Halt const &halt) const {
    return halt.kind == HaltKind::STANDSTILL && halt.action == HaltAction::END_ALGORITHM &&
           attempt_number_ <= this->settings().max_restarts;
}

/** @brief The growth of the population of the next attempt (see the header) */
double GOptimizationAlgorithmBase::nextGrowth_() const {
    return (std::min)(attempt_growth_ * this->populationGrowth_(), MOST_GROWTH);
}

/******************************************************************************/
/**
 * Begins a new attempt after a standstill (see the header). Another end that has been reached in the same
 * iteration, or a limit the attempt cannot keep, lets the run end as it does without restarts.
 *
 * Only the laid-out attempt knows for sure what its first iteration evaluates. If that is more than
 * attemptEvaluations_() said and than a limit leaves, the algorithm goes back to the end of the attempt
 * before, and the run ends by this limit.
 */
std::optional<Halt> GOptimizationAlgorithmBase::restart_(Halt halt, std::optional<Halt> against) {
    bool const is_logged = this->settings().emit_termination_reason;
    double const growth = this->nextGrowth_();
    auto const log_refusal = [&](Halt const &why) {
        if(is_logged) {
            GEM_LOGGER << "The algorithm " << this->algorithmMnemonic()
                       << " begins no new attempt, because " << why.why() << '\n'
                       << GEM_LOGGING;
        }
    };
    if(not against) {
        against = this->againstRestart_(growth);
    }
    if(against) {
        log_refusal(*against);
        return halt;
    }

    bool const keeps_state = this->settings().checkpoint_interval != 0 && this->keepsStateBefore_();
    if(keeps_state || this->evaluationLimit_()) {
        before_attempt_ = this->clone<GOptimizationAlgorithmBase>();
    }
    attempts_.push_back(this->attempt_(halt));
    this->beginAttempt_(growth);
    HaltContext const begun = this->haltContext_();
    if(auto exceeded = askLimit<GEvaluationCriterion>(
                           begun,
                           this->settings().max_evaluations,
                           HaltScope::ALGORITHM
       )
                           .or_else([&] { return this->runLookAhead_(begun); })) {
        this->goBackTo_(*std::exchange(before_attempt_, {}));
        log_refusal(*exceeded);
        return exceeded;
    }
    if(not keeps_state) {
        before_attempt_.reset();
    }

    if(is_logged) {
        Attempt const &ended = attempts_.back();
        GEM_LOGGER << "Attempt " << ended.number << " of the algorithm "
                   << this->algorithmMnemonic() << " ended with the best fitness " << ended.best.raw
                   << " after " << ended.evaluations << " evaluations, because " << halt.why()
                   << "; attempt " << ended.number + 1
                   << " begins from a random start with a population of "
                   << this->configuredPopulationSize() << '\n'
                   << GEM_LOGGING;
    }
    return std::nullopt;
}

/******************************************************************************/
/**
 * What the settings and the whole run say against a new attempt (see the header). They are asked with the
 * evaluations the first iteration of the attempt needs; the stalls belong to the attempt that ends.
 */
std::optional<Halt> GOptimizationAlgorithmBase::againstRestart_(double growth) {
    HaltContext next = this->haltContext_();
    next.next_evaluations = this->attemptEvaluations_(growth);

    std::uint32_t const stalls = std::exchange(stall_counter_, 0);
    Gem::Common::GScopeExitT const restore([this, stalls] { stall_counter_ = stalls; });
    return this->settingsHalt_(next).or_else([&] { return this->runLookAhead_(next); });
}

/******************************************************************************/
/** @brief Sets the record of the attempts to the first one of a new run (see the header) */
void GOptimizationAlgorithmBase::beginFirstAttempt_(std::uint32_t iteration) {
    attempts_.clear();
    attempt_number_ = 1;
    attempt_start_iteration_ = iteration;
    attempt_start_evaluations_ = 0;
    attempt_best_ = Fitness{};
    attempt_growth_ = 1.;
}

/******************************************************************************/
/**
 * Begins an attempt: a random start, a population of the grown size and a new state of the algorithm, as
 * at the start of a run. What belongs to the run goes on: the archive of the bests, the counts of
 * iterations and evaluations, the clocks, the monitors and the limits.
 */
void GOptimizationAlgorithmBase::beginAttempt_(double growth) {
    // As at the end of a run, the archive is offered the whole last population
    offerLastPopulation_(best_global_individuals_pq_);

    // Results of the last attempt that are still out would lead the new one back to where that was
    if(const auto consumer =
           Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance().consumer()) {
        consumer->forgetSubmitter(submitter_);
    }
    submitter_ = Gem::Courtier::Detail::mintSubmissionUuid();

    ++attempt_number_;
    attempt_start_iteration_ = iteration_;
    attempt_start_evaluations_ = n_evaluations_;
    continues_run_ = false; // in a resumed job as well, the attempt has a first iteration
    attempt_growth_ = growth;
    double const worst_case = population_.at(0)->worstCase();
    attempt_best_ = Fitness{.raw = worst_case, .transformed = worst_case};
    stall_counter_ = 0;

    population_.resize(1);
    Genome::GGenome &start = *population_.front();
    prepareForHandOver(start);     // without what the algorithm noted in it
    start.set_processing_status(); // and without its results
    drawStart_(start);
    start.mark_as_due_for_processing();
    n_given_ = 0;

    adjustPopulation_();
    initRunState_();
    setIndividualPersonalities();
    markIndividualPositions();
    init();

    for(auto const &criterion : asked_criteria_) {
        criterion->startAttempt();
    }
}

/******************************************************************************/
/** @brief The evaluations of the first iteration of a new attempt (see the header) */
std::optional<std::uint64_t> GOptimizationAlgorithmBase::attemptEvaluations_(double growth) const {
    std::uint64_t const size = grownSize_(this->size(), growth / attempt_growth_);
    return this->nextIterationEvaluations_().transform([size](std::uint64_t next) {
        return (std::max)(next, size);
    });
}

/******************************************************************************/
/** @brief Draws the start of a new attempt (see the header) */
void GOptimizationAlgorithmBase::drawStart_(Genome::GGenome &start) const {
    start.randomInit(ActivityMode::ADAPTED);
}

/******************************************************************************/
/** @brief Draws the floating-point parameters of a start alone (see the header) */
void GOptimizationAlgorithmBase::drawFloatingPointStart_(Genome::GGenome &start) {
    auto const drawn = start.clone();
    drawn->randomInit(ActivityMode::ADAPTED);
    start.setInternalFpValues(
        drawn->internalFpValues(ActivityMode::ADAPTED),
        ActivityMode::ADAPTED
    );
}

/******************************************************************************/
/** @brief The running attempt so far (see the header) */
Attempt GOptimizationAlgorithmBase::attempt_(std::optional<Halt> halt) const {
    return Attempt{
        .number = attempt_number_,
        .iterations = this->attemptIteration_(),
        .evaluations = n_evaluations_ - attempt_start_evaluations_,
        .population_size = this->configuredPopulationSize(),
        .best = attempt_best_,
        .halt = std::move(halt)
    };
}

/******************************************************************************/
/** @brief A size times a growth, rounded down (see the header) */
std::size_t GOptimizationAlgorithmBase::grownSize_(std::size_t size, double growth) {
    constexpr double LARGEST = 9007199254740992.; // 2^53, beyond which a double skips integers
    return static_cast<std::size_t>((std::min)(std::floor(static_cast<double>(size) * growth),
                                               LARGEST));
}

/******************************************************************************/
/**
 * Asks before the first iteration whether there is to be one. A run resumed from a checkpoint goes
 * on only while its halt criteria allow it, by the rules of the end of an iteration: one resumed
 * from the final checkpoint of a run that has ended, under the limits it ended by, does no further
 * iteration. Nor does a later algorithm of a chain when the limits of the whole run leave it none,
 * whatever its minima say.
 */
void GOptimizationAlgorithmBase::haltBeforeStart_() {
    if(continues_run_) {
        haltIfReached_();
    }
    else if(chain_place_ && chain_place_->position > 0) {
        HaltContext const now = this->haltContext_();
        haltBecause_(this->runLimit_(now).or_else([&] { return this->runLookAhead_(now); }));
    }
}

/******************************************************************************/
/** @brief Ends the run for a reason, if one is given (see the header) */
void GOptimizationAlgorithmBase::haltBecause_(std::optional<Halt> reached) {
    if(reached && this->settings().emit_termination_reason) {
        GEM_LOGGER << "Terminating optimization run because " << reached->why() << '\n'
                   << GEM_LOGGING;
    }
    last_halt_ = std::move(reached);
    halted_ = last_halt_.has_value();
}

/******************************************************************************/
/**
 * Warns at the start of a run that no limit and no criterion can end. A criterion that is switched
 * off is none.
 */
void GOptimizationAlgorithmBase::warnIfNothingEndsRun_() const {
    const auto &s = this->settings();
    bool const has_limit =
        s.max_iterations != 0 || s.max_stall_iterations != 0 || s.max_evaluations != 0 ||
        s.max_duration.value.count() != 0 || s.quality_threshold || s.termination_file ||
        (chain_place_ &&
         (chain_place_->max_evaluations != 0 || chain_place_->time_limit.limit().count() > 0.));
    if(has_limit || std::ranges::any_of(asked_criteria_, [this](auto const &c) {
           return not c->isOff_(*this);
       })) {
        return;
    }
    GEM_LOGGER << "Nothing but a stop request can end this run of the algorithm "
               << this->algorithmMnemonic()
               << ": no limit is set, neither for it nor for the whole run, and there is no halt "
                  "criterion"
               << '\n'
               << GEM_WARNING;
}

/******************************************************************************/
/**
 * @brief Whether a criterion may state a standstill: it is of the kind and not switched off, or it is a
 * combination with such a part
 * @param criterion It
 * @return Whether it may
 */
bool GOptimizationAlgorithmBase::canStandStill_(GHaltCriterion const &criterion) const {
    return (criterion.kind() == HaltKind::STANDSTILL && not criterion.isOff_(*this)) ||
           std::ranges::any_of(criterion.parts_, [this](auto const &part) {
               return this->canStandStill_(*part);
           });
}

/******************************************************************************/
/**
 * Warns at the start of a run whose restarts can never happen: they follow a standstill alone, and no
 * criterion of this kind is on.
 */
void GOptimizationAlgorithmBase::warnIfNothingRestarts_() const {
    const auto &s = this->settings();
    if(s.max_restarts == 0 || s.max_stall_iterations != 0 ||
       std::ranges::any_of(asked_criteria_, [this](auto const &criterion) {
           return this->canStandStill_(*criterion);
       })) {
        return;
    }
    GEM_LOGGER
        << "restarts.max_restarts is " << s.max_restarts << ", but the algorithm "
        << this->algorithmMnemonic()
        << " will never begin anew: a restart follows a standstill, and no halt criterion of "
           "the kind STANDSTILL is on. Set max_stall_iterations, or register such a criterion"
        << '\n'
        << GEM_WARNING;
}

/******************************************************************************/
/**
 * Whether the minima of the run have passed. iteration_ is incremented before the halt criteria are
 * asked, so after the N-th cycle it is N: the minimum passes at exactly min_iterations cycles, as
 * the maximum ends the run at exactly max_iterations.
 *
 * @return true if they have
 */
bool GOptimizationAlgorithmBase::minimaPassed_() const {
    return iteration_ >= this->settings().min_iterations &&
           run_time_limit_.elapsed() > this->settings().min_duration.value;
}

/******************************************************************************/
/**
 * Takes the halt criteria a run asks behind those of the settings: the algorithm's own and the
 * registered ones, which are told that a run starts, then those of the chain, which GOptimizer told
 * when the chain started. Of these only those that fit this algorithm.
 */
void GOptimizationAlgorithmBase::takeHaltCriteria_() {
    asked_criteria_ = own_criteria_;
    asked_criteria_.insert(asked_criteria_.end(), halt_criteria_.begin(), halt_criteria_.end());
    for(auto const &criterion : asked_criteria_) {
        criterion->requireFits(*this); // an own one is registered before the algorithm is complete
        criterion->startRun();
    }
    GHaltCriterion::refuseRepeated(
        asked_criteria_
    ); // for a chain GOptimizer did so before it began
    if(chain_place_) {
        std::ranges::copy_if(
            chain_place_->criteria,
            std::back_inserter(asked_criteria_),
            [this](auto const &c) { return c->missingAlgorithm(*this).empty(); }
        );
    }
    if(this->settings().max_restarts != 0) {
        // Those of a standstill first, so that a limit behind them sees what a restart needs
        std::ranges::stable_partition(asked_criteria_, [this](auto const &c) {
            return this->canStandStill_(*c);
        });
    }
}

/******************************************************************************/
/**
 * What the halt criteria see. The best of the run is that of the archive: it holds the bests a
 * chain handed on, and those a checkpoint brought. It is empty only before anything was evaluated.
 *
 * @return The context, valid as long as this algorithm
 */
HaltContext GOptimizationAlgorithmBase::haltContext_() const {
    std::chrono::duration<double> const elapsed = run_time_limit_.elapsed();
    return HaltContext{
        .algorithm = *this,
        .elapsed = elapsed,
        .next_evaluations = this->nextIterationEvaluations_(),
        .attempt = this->attempt_(),
        .run = {
            .iterations = chain_offset_ + iteration_,
            .evaluations = chain_evaluations_ + n_evaluations_,
            .elapsed = chain_place_ ? chain_place_->time_limit.elapsed() : elapsed,
            .best = best_global_individuals_pq_.empty()
                      ? best_known_primary_fitness_
                      : best_global_individuals_pq_.best().fitness(),
            .position = chain_place_ ? chain_place_->position : 0,
            .has_next = chain_place_ && chain_place_->has_next,
            .previous_halt = this->previousHalt_()
        }
    };
}

/******************************************************************************/
/**
 * Asks the criteria of the algorithm, of the program and of the chain (see the header). They are
 * asked before the minima have passed as well, so that one with a counter misses no iteration; what
 * they give counts then only if the algorithm ends anyway, when there is no minimum left to keep.
 * It does so when a criterion of its own says that all its work is done: there is nothing left that
 * a minimum could ask for.
 *
 * Each criterion is asked once, also where a restart may follow: behind a standstill that may lead to one
 * the criteria see the evaluations of the attempt that would begin, and one that is reached for another
 * reason speaks against it.
 */
GOptimizationAlgorithmBase::Asked GOptimizationAlgorithmBase::withCriteria_(
    std::optional<Halt> reached,
    HaltContext const &now
) const {
    bool const minima_passed = this->minimaPassed_();
    Asked asked{.halt = std::move(reached), .against_restart = {}};
    std::optional<HaltContext> at_restart;
    for(auto const &criterion : asked_criteria_) {
        if(asked.halt && asked.halt->action == HaltAction::END_RUN) {
            break; // nothing is wider, and the run is over for every criterion
        }
        bool const may_restart = asked.halt && this->mayRestartAfter_(*asked.halt);
        if(may_restart && not at_restart) {
            at_restart.emplace(now);
            at_restart->next_evaluations = this->attemptEvaluations_(this->nextGrowth_());
        }
        std::optional<Halt> own = criterion->check(may_restart ? *at_restart : now);
        if(not own) {
            continue;
        }
        own->criterion = criterion;
        if(may_restart && not asked.against_restart && own->kind != HaltKind::STANDSTILL) {
            asked.against_restart = own;
        }
        bool const work_done =
            own->kind == HaltKind::WORK_DONE && std::ranges::contains(own_criteria_, criterion);
        if((minima_passed || asked.halt || work_done) &&
           (not asked.halt || own->action > asked.halt->action)) {
            asked.halt = std::move(own);
        }
    }
    return asked;
}

/******************************************************************************/
/**
 * Asks the criteria of the settings and the limits of the whole run. A stop request and the
 * termination file end a run at once; every other criterion only once the minimum number of
 * iterations and the minimum duration have passed. A limit set to 0 (a quality threshold not set)
 * is off. The settings are read anew every time, since a monitor may change them.
 *
 * @return The first criterion that has been reached, a limit of the whole run before one of the
 * algorithm; not set if none has
 */
std::optional<Halt> GOptimizationAlgorithmBase::settingsHalt_(HaltContext const &now) const {
    const auto &s = this->settings();
    if(std::optional<Halt> user = this->userHalt_()) {
        return user;
    }
    if(not this->minimaPassed_()) {
        return std::nullopt;
    }
    std::optional<Halt> reached = this->runLimit_(now);
    if(not reached) {
        reached = askLimit<GIterationCriterion>(now, s.max_iterations, HaltScope::ALGORITHM);
    }
    if(not reached) {
        reached = askLimit<GEvaluationCriterion>(now, s.max_evaluations, HaltScope::ALGORITHM);
    }
    if(not reached) {
        reached = askLimit<GStallCriterion>(now, s.max_stall_iterations);
    }
    if(not reached) {
        reached = askLimit<GDurationCriterion>(now, s.max_duration.value, HaltScope::ALGORITHM);
    }
    if(not reached && s.quality_threshold) {
        reached = askLimit<GQualityCriterion>(now, *s.quality_threshold, HaltScope::ALGORITHM);
    }
    return reached;
}

/******************************************************************************/
/**
 * @brief Indicates whether the stall counter has reached the algorithm's stall-action threshold
 * (stallActionThreshold_(); never if it is 0), the same boundary at which max_stall_iterations ends
 * a run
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
