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

// Standard headers go here
#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <string_view>
#include <tuple>
#include <type_traits>

// Boost headers go here

// Geneva headers go here
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GParentChildPersonalityTraits.hpp"

namespace Gem::Geneva::Genome {
class GGenome;
} // namespace Gem::Geneva::Genome

namespace Gem::Geneva::OptimizationAlgorithms {

// The OA-owned adaption configuration, built from the population's shared genome layout.
class GAdaptionRules;
struct AdaptionRateCounts;

/******************************************************************************/
/**
 * @brief The settings of the algorithms with parents and children (GParentChildAlgorithm): the base's, the size
 * of the population and the number of its parents, its growth, and how children are made from
 * parents.
 */
struct GParentChildSettings : GGrowingPopulationSettings {
    /**
     * The likelihood for a child to be created by cross-over rather than by duplication (it may
     * be mutated nevertheless), in [0, 1]
     */
    double amalgamation_probability = 0.;
    /// The size of the population (parents and children); a scheduled growth raises it in a run
    std::size_t population_size = 42;
    std::size_t n_parents = 2; ///< The number of parents
    /// How the parent of a child is chosen that is a copy of one parent (no cross-over)
    ParentChoice parent_choice = ParentChoice::RANDOM;
    std::size_t growth_rate = 0; ///< The number of individuals added per iteration (0: none)
    /// The size the population does not grow beyond, by whole steps, if growth_rate is set
    std::size_t max_population_size = 0;
    /**
     * The number of iterations without improvement after which the adaption state of the parents,
     * all but the best, is reset (0: never). Where one global step width steers the floating-point
     * groups (step_control ONE_FIFTH and CSA of the EA), only that of the int32 and bool groups is
     */
    std::uint32_t stall_counter_threshold = 0;

    /**
     * @brief The description of the settings: the base's and this struct's
     * @return A tuple of the entries
     */
    static auto keys() {
        using S = GParentChildSettings;
        using Gem::Common::setting;
        using Gem::Common::settingGroup;
        return std::tuple_cat(
            GGrowingPopulationSettings::keys(),
            std::make_tuple(
                setting(
                    "amalgamation_probability",
                    &S::amalgamation_probability,
                    "The probability for parent individuals to be \"fused\" together\n"
                    "rather than \"just\" being created as a copy of one parent"
                ),
                settingGroup(
                    "population",
                    setting("size", &S::population_size, "The total size of the population "),
                    setting("n_parents", &S::n_parents, "The number of parents in the population")
                ),
                setting(
                    "parent_choice",
                    &S::parent_choice,
                    "How the parent of a child is chosen that is a copy of one parent. It has no\n"
                    "influence on a cross-over child, which is made from the best parent and\n"
                    "another one drawn at random. Options\n"
                    "RANDOM: every parent is equally likely (the default)\n"
                    "BY_RANK: the better the rank of a parent, the more likely it is; the\n"
                    "distance of the values has no influence"
                )
                    .formerly("recombination_method"),
                settingGroup(
                    "population_growth",
                    setting(
                        "growth_rate",
                        &S::growth_rate,
                        "Specifies the number of individuals added per iteration"
                    ),
                    setting(
                        "max_population_size",
                        &S::max_population_size,
                        "The size the population does not grow beyond, if growth_rate is set. A "
                        "step\n"
                        "of the growth is taken whole: the population ends at the last size that\n"
                        "fits, and does not grow at all if the first step does not fit"
                    )
                ),
                setting(
                    "stall_counter_threshold",
                    &S::stall_counter_threshold,
                    "0: never. The number of iterations without improvement after which\n"
                    "the adaption state of the parents, all but the best, is reset. Under\n"
                    "step_control ONE_FIFTH and CSA this holds for int32 and bool parameters\n"
                    "only: the common step width of the floating-point ones is not reset"
                )
            )
        );
    }

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GParentChildSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }

protected:
    /**
     * @brief Refuses settings that do not fit (the base's check() first). Protected for the
     * reason GOptimizationAlgorithmSettings::check() is: the one public check of an algorithm's
     * settings is GOptimizationAlgorithmBase::checkSettings().
     */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief The GParentChildAlgorithm class adds the notion of parents and children to
 * the GOptimizationAlgorithmBase class. The evolutionary adaptation is realized
 * through the cycle of adaption, evaluation, and sorting, as defined in this
 * class.
 *
 * It forms the base class for either multi populations (i.e. evolutionary algorithms
 * that may act on other optimization algorithms (including themselves), or a hierarchy of
 * algorithms acting on parameter objects.
 *
 * Populations are collections of individuals, which themselves are objects
 * exhibiting at least the GGenome class' API, most notably the GGenome::evaluate()
 * function.
 *
 * In order to add parents to an instance of this class use the default constructor,
 * then add at least one GGenome-derivative to it, and set the sizes in its settings().
 * The population will then be "filled up" with missing individuals as required, before the
 * optimization starts.
 */
class GParentChildAlgorithm // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::
        GReflectiveInterfaceBaseT<GParentChildAlgorithm, GOptimizationAlgorithmBase> {
    /////////////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief Single declaration of this class's local data members. Drives the
     * GReflectiveInterfaceBaseT-generated serialize()/load_()/compare_() from one place.
     */
    template <typename self_type>
    auto localMembers_(this self_type &) {
        // The settings are held by the most derived class (settings())
        return std::make_tuple();
    }
    /////////////////////////////////////////////////////////////////////////////

    // The test-access point: the unit tests count the parents the one parent choice draws
    friend struct GParentChildAlgorithmTestAccess;

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceBaseT-generated name_()/compare token. */
    static constexpr std::string_view class_name = "GParentChildAlgorithm";

    /***************************************************************************/
    GParentChildAlgorithm() = default;
    /**
     * @brief A standard copy constructor
     * @param cp Another GParentChildAlgorithm object to be copied
     */
    GParentChildAlgorithm(const GParentChildAlgorithm &cp) = default;
    ~GParentChildAlgorithm() override = default;

    /**
     * @brief The settings of this algorithm (its most derived settings struct)
     * @return The settings
     */
    [[nodiscard]] GParentChildSettings &settings() override = 0;
    /** @brief The settings of this algorithm @return The settings */
    [[nodiscard]] const GParentChildSettings &settings() const override = 0;

    /**
     * @brief Retrieve the number of parents as set by the user. The parents are the first individuals
     * of the population: individualAs<T>(i) with i < nParents() is a parent.
     */
    std::size_t nParents() const;
    /** @brief Calculates the current number of children from the number of parents and the size of the vector. */
    std::size_t nChildren() const;
    /** @brief Retrieves the expected number of children (population size less parents) */
    std::size_t defaultNChildren() const;

    /**
     * @brief Hands this mu/lambda algorithm an adaption config to use; it is copied here, so a later
     * change of @p config does not reach the algorithm. adjustPopulation_() adopts the copy (after
     * validating it matches the population's genome and gives every active group an adaptor)
     * instead of deriving the default from the genome. Transient run scratch -- NOT serialized.
     */
    void setAdaptionConfig(const GAdaptionConfig &config);
    /**
     * @brief Hands this algorithm the rules of an adaption file (-a "ea(adaption=<file>)"), which
     * adjustPopulation_() resolves for the population's genome at the start of a run. In place of a
     * configuration given with setAdaptionConfig(): the one given last counts. Transient, as the
     * configuration is. A null pointer clears both, so that the default is derived again.
     */
    void setAdaptionRules(std::shared_ptr<const GAdaptionRules> rules);

    /**
     * @brief Whether an adaption config was given with setAdaptionConfig(), or the rules of an
     * adaption file with setAdaptionRules()
     * @return true if one was given (it is then adopted in place of the derived default)
     */
    [[nodiscard]] bool hasAdaptionConfig() const {
        return provided_adaption_config_.has_value() or adaption_rules_ != nullptr;
    }

    /**
     * @brief The OA-owned adaption config adopted at the start of a run, for telemetry.
     * @return The adaption configuration currently in effect, or nullptr before the first run; the
     *         algorithm owns it and may replace it when the next run starts
     */
    const GAdaptionConfig *adaptionConfig() const override {
        return adaption_config_ ? &*adaption_config_ : nullptr;
    }

protected:
    /**
     * @brief The number of parents the running attempt works with: that of the settings, grown with
     * the population by the restarts
     * @return The number
     */
    [[nodiscard]] std::size_t runParents_() const {
        return grownSize_(this->settings().n_parents, this->attemptGrowth_());
    }

    /***************************************************************************/
    // Virtual or overridden protected functions

    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceBaseT base.

    /**
     * @brief Retrieves the evaluation range in a given iteration and sorting scheme. Protected so
     * the derived algorithms' evaluatePopulation_() can call it.
     * @return A tuple holding the [start, end) index range of individuals to be evaluated
     */
    virtual std::tuple<std::size_t, std::size_t> getEvaluationRange_() const {
        // Default shared by the parent/child algorithms (the EA): submit everything in the first
        // iteration of a run (so pluggable optimization monitors need not distinguish between
        // algorithms; of it, the consumer evaluates what is due), and only the children afterwards --
        // from the first parent not yet evaluated,
        // should a run resumed from a checkpoint have been given more parents than it held.
        if(this->inFirstIteration()) {
            return {0, this->size()};
        }
        auto const parents_end =
            population().begin() + static_cast<std::ptrdiff_t>(this->nParents());
        auto const first_due = std::find_if(population().begin(), parents_end, [](auto const &p) {
            return p->is_due_for_processing();
        });
        return {static_cast<std::size_t>(first_due - population().begin()), this->size()};
    }

    /**
     * @brief Writes the numbers of the automatic self-adaption rates, and of the automatic adaption
     * probability of the int32 and bool groups, into the configuration this
     * run adopted (resolveAutomaticRates()) and states them in the log. The
     * default is the unscaled rate; an algorithm with a step control of its own (the EA) overrides
     * it. Called once per run, by adjustPopulation_().
     * @param cfg The configuration of the run
     */
    virtual void adoptAdaptionRates_(GAdaptionConfig &cfg) const;
    /**
     * @brief States in the log what resolveAutomaticRates() chose, if anything: a line with the
     * automatic adaption probability of the int32 and bool groups, and one with the automatic
     * self-adaption rates, a number per kind of group
     * @param counts The groups by kind, as resolveAutomaticRates() returned them
     * @param cfg The configuration of the run
     * @param scaled_c The constant of the dimension-scaled rate, or nothing for the unscaled one
     * @param rule Names the rule behind the rates, for the log ("" for the unscaled rate)
     */
    void logAutomaticRates_(
        const AdaptionRateCounts &counts,
        const GAdaptionConfig &cfg,
        std::optional<double> scaled_c,
        std::string_view rule
    ) const;

private:
    /** @brief The function checks that the population size meets the requirements and resizes the population to the appropriate size, if required. */
    void adjustPopulation_() override;

protected:
    /** @brief Resets the adaption state of the parents, all but the best; an algorithm may reset less */
    void actOnStalls_() override;
    /** @brief Performs initialization work before the optimization loop starts */
    void init() override;
    /** @brief Builds the run state of a new run: the adaption state in the slots' scratch */
    void initRunState_() override;

    /***************************************************************************/

    /** @brief This function is called from GOptimizationAlgorithmBase::optimize() and performs the actual recombination */
    virtual void recombine();

    /** @brief Retrieves the adaption range in a given iteration and sorting scheme. */
    std::tuple<std::size_t, std::size_t> adaptionRange() const;

    /** @brief This helper function marks parents as parents and children as children. */
    void markParents();
    /** @brief This helper function marks children as children */
    void markChildren();

    /**
     * @brief Reconciles the population after a job submission: admits late (asynchronous) returns,
     * re-orders parents to the front, refills to the nominal size with clones, and re-marks
     * parents/children. Shared by all mu/lambda algorithms (the EA); the per-algorithm selection
     * scheme runs afterwards in selectBest_().
     */
    void fixAfterJobSubmission();

    /**
     * @brief Takes over the adaption configuration, or the rules of an adaption file, that another
     * algorithm was given; load_() does not, as they are no part of a checkpoint
     * @param cp The other algorithm
     */
    void takeAdaptionFrom_(const GParentChildAlgorithm &cp) {
        provided_adaption_config_ = cp.provided_adaption_config_;
        adaption_rules_ = cp.adaption_rules_;
    }

    /** @brief Increases the population size if requested by the user */
    void performScheduledPopulationGrowth();
    /**
     * @brief Whether performScheduledPopulationGrowth() grows the population when it is called
     * next
     * @return true if the population grows
     */
    [[nodiscard]] bool populationGrowthDue_() const;

    /***************************************************************************/
    /**
     * @brief transient: the OA-owned adaption configuration in effect for this run:
     * a copy of the externally-provided config (validated and copied in adjustPopulation_(), so that
     * what the algorithm rewrites -- the EA's step control -- stays with it), or the derived
     * default. Run scratch: NOT serialized, NOT compared, NOT part of localMembers_(); a clone
     * re-adopts it at the start of its own run. Read-only during the parallel adaptChildren_, so it
     * is shared safely.
     */
    std::optional<GAdaptionConfig> adaption_config_;

    /**
     * @brief transient: an optionally externally-supplied adaption configuration (set via
     * setAdaptionConfig(), for a typed algorithm object). When
     * present, adjustPopulation_() uses it (validating it against the population's genome) in place
     * of the layout-derived default.
     * Transient run scratch: NOT serialized, NOT compared, NOT part of localMembers_().
     */
    std::optional<GAdaptionConfig> provided_adaption_config_;
    /**
     * @brief transient: the rules of an adaption file (setAdaptionRules()), resolved for the
     * population's genome at the start of a run. NOT serialized, NOT compared.
     */
    std::shared_ptr<const GAdaptionRules> adaption_rules_;

    /**
     * @brief This function implements the logic that constitutes evolutionary algorithms;
     * protected so that a derived algorithm can wrap it (GMetaEvolutionaryAlgorithm drops an
     * interrupted iteration)
     */
    Fitness cycleLogic_() override;

    /**
     * @brief The default repair, for an algorithm of parents and children: a filled slot is no trial of
     * its own, so its individual carries no parent id, and the measurement of the children's
     * success leaves it out as it does a child made by cross-over. The first iteration evaluates the
     * parents too. A start individual the algorithm was given (by the user, or by the algorithm before
     * it in a chain) is not replaced when its evaluation reports an error: nothing is repaired, and
     * the algorithm ends early. A parent the algorithm filled in at random is drawn anew while
     * further rounds follow, and takes a copy of an evaluated individual, as any other slot, when none
     * does. A parent that did not come back in time takes a copy, since its result may still come as
     * a late return, and so does any at a halt.
     */
    void repairSlots_(
        std::span<std::unique_ptr<Genome::GGenome>> items,
        const Gem::Courtier::GBatchOutcome &outcome,
        bool more_rounds
    ) override;

    /**
     * @brief Whether a position holds a parent that the algorithm filled in at random at the start of
     * the run, and which the first iteration, still running, evaluates
     * @param position A position in the population @return true if it does
     */
    [[nodiscard]] bool isRandomStartParent_(std::size_t position) const;

private:
    /***************************************************************************/
    // Virtual or overridden private functions

    /** @brief As many as the population holds @return They, and the key of its size */
    [[nodiscard]] GStartIndividualsUsed startIndividualsUsed_() const override {
        return {.n = settings().population_size, .setting = "population.size"};
    }
    /**
     * @brief The first child that is made from the parents: the one behind the parents, in the first
     * iteration the one behind the individuals given, which are evaluated as they are
     * @return Its position (the size of the population if there is none)
     */
    [[nodiscard]] std::size_t firstMadeChild_() const;

    /** @brief Emits a name for this class / object */
    std::string name_() const override;
    /**
     * @brief Creates a deep clone of this object (pure virtual here; implemented by concrete algorithms)
     * @return A pointer to a freshly allocated deep copy of this object
     */
    GOptimizationAlgorithmBase *clone_() const override = 0;

    /** @brief Calculates the fitness of all required individuals; to be re-implemented in derived classes */
    void evaluatePopulation_() override = 0;

    /**
     * @brief Returns the name of this optimization algorithm
     * @return The human-readable name of the algorithm
     */
    std::string getAlgorithmName_() const override = 0;

    /**
     * @brief The nominal size of the population: the setting population_size, grown by the restarts
     * @return The nominal size
     */
    [[nodiscard]] std::size_t configuredPopulationSize_() const override;

    /** @brief The setting stall_counter_threshold @return It */
    [[nodiscard]] std::uint32_t stallActionThreshold_() const override {
        return settings().stall_counter_threshold;
    }

    /**
     * @brief The evaluations of the next iteration: its evaluation range, grown by a scheduled
     * population growth
     * @return The exact number of evaluations the next iteration requests
     */
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override;
    /**
     * @brief The evaluations of the first iteration of a new attempt
     * @param growth The growth of its population
     * @return The size of the population, all of which is drawn or made anew
     */
    [[nodiscard]] std::optional<std::uint64_t> attemptEvaluations_(double growth) const override {
        return grownSize_(settings().population_size, growth);
    }

    /**
     * @brief Adapts all children of this population in parallel, driven by the OA-owned adaption
     * config. Uniform across all mu/lambda algorithms, so it is concrete here (was duplicated
     * verbatim in each parent/child algorithm).
     */
    virtual void adaptChildren_();
    /** @brief Choose new parents, based on the selection scheme set by the user */
    virtual void selectBest_() = 0;

    /**
     * @brief Some error checks related to population sizes (implemented per algorithm, e.g.
     * GEvolutionaryAlgorithm; invoked from GParentChildAlgorithm::init).
     */
    virtual void populationSanityChecks_() const = 0;

    /***************************************************************************/

    /** @brief This function assigns a new value to each child individual */
    void doRecombine();

    /** @brief Where a child comes from: a copy of one parent, or a cross-over of two */
    struct Origin {
        std::size_t parent = 0;              ///< The parent slot the child is a copy of
        std::optional<std::size_t> combiner; ///< The parent slot whose tails a cross-over takes
    };
    /** @brief Draws the origin of every child */
    [[nodiscard]] std::vector<Origin> drawOrigins_(double amalgamation_probability);
    /** @brief Fills the child slots from their origins */
    void fillChildren_(const std::vector<Origin> &origins);

    /***************************************************************************/
    // Data

    /// transient: access to uniformly distributed random numbers, stateless between draws
    std::uniform_int_distribution<std::size_t> uniform_int_distribution_;

    /***************************************************************************/
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
