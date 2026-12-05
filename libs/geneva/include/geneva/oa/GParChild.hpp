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
#include "geneva/oa/GBaseParChildPersonalityTraits.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"

namespace Gem::Geneva::Genome {
class GGenome;
} // namespace Gem::Geneva::Genome

namespace Gem::Geneva::OptimizationAlgorithms {

// The OA-owned adaption configuration, built from the population's shared genome layout.
class GAdaptionConfig;
class GAdaptionRules;
struct AdaptionRateCounts;

/******************************************************************************/
/**
 * @brief The settings of the algorithms with parents and children (GParChild): the base's, the size
 * of the population and the number of its parents, its growth, and how children are made from
 * parents.
 */
struct GParChildSettings : GOptimizationAlgorithmSettings {
    /**
     * The likelihood for a child to be created by cross-over rather than by duplication (it may
     * be mutated nevertheless), in [0, 1]
     */
    double amalgamation_probability = DEFAULTAMALGAMATIONLIKELIHOOD;
    /// The size of the population (parents and children); a scheduled growth raises it in a run
    std::size_t population_size = DEFAULTEAPOPULATIONSIZE;
    std::size_t n_parents = DEFAULTEANPARENTS; ///< The number of parents
    /// The recombination method
    duplicationScheme recombination_method = duplicationScheme::RANDOMDUPLICATIONSCHEME;
    std::size_t growth_rate = 0; ///< The number of individuals added per iteration (0: none)
    /// The size up to which the population grows, if growth_rate is set
    std::size_t max_population_size = 0;
    /**
     * The number of iterations without improvement after which the adaption state of the parents,
     * all but the best, is reset (0: never)
     */
    std::uint32_t stall_counter_threshold = 0;

    /**
     * @brief The description of the settings: the base's and this struct's
     * @return A tuple of the entries
     */
    static auto keys() {
        using S = GParChildSettings;
        using Gem::Common::setting;
        using Gem::Common::settingGroup;
        return std::tuple_cat(
            GOptimizationAlgorithmSettings::keys(),
            std::make_tuple(
                setting(
                    "amalgamation_probability",
                    &S::amalgamation_probability,
                    "The probability for parent individuals to be \"fused\" together\n"
                    "rather than \"just\" being created through duplication schemes"
                ),
                settingGroup(
                    "population",
                    setting("size", &S::population_size, "The total size of the population "),
                    setting("n_parents", &S::n_parents, "The number of parents in the population")
                ),
                setting(
                    "recombination_method",
                    &S::recombination_method,
                    "The recombination method. Options\n"
                    "RANDOMDUPLICATIONSCHEME: random selection from available parents (the "
                    "default)\n"
                    "VALUEDUPLICATIONSCHEME: selection according to the parent's value"
                ),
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
                        "Specifies the maximum amount of individuals in the population\n"
                        "if growth is enabled"
                    )
                ),
                setting(
                    "stall_counter_threshold",
                    &S::stall_counter_threshold,
                    "0: never. The number of iterations without improvement after which\n"
                    "the adaption state of the parents, all but the best, is reset"
                )
            )
        );
    }

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GParChildSettings &) const = default;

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
 * @brief The GParChild class adds the notion of parents and children to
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
class GParChild // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GReflectiveInterfaceBaseT<GParChild, GOptimizationAlgorithmBase> {
    /////////////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief Single declaration of this class'es local data members. Drives the
     * GReflectiveInterfaceBaseT-generated serialize()/load_()/compare_() from one place.
     */
    template <typename self_type>
    auto localMembers_(this self_type &) {
        // The settings are held by the most derived class (settings())
        return std::make_tuple();
    }
    /////////////////////////////////////////////////////////////////////////////

    // The test-access point: the unit tests count the parents the one parent choice draws
    friend struct GParChildTestAccess;

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceBaseT-generated name_()/compare token. */
    static constexpr std::string_view class_name = "GParChild";

    /***************************************************************************/
    /** @brief The default constructor */
    GParChild() = default;
    /**
     * @brief A standard copy constructor
     * @param cp Another GParChild object to be copied
     */
    GParChild(const GParChild &cp) = default;
    /** @brief The standard destructor */
    ~GParChild() override = default;

    /**
     * @brief The settings of this algorithm (its most derived settings struct)
     * @return The settings
     */
    [[nodiscard]] GParChildSettings &settings() override = 0;
    /** @brief The settings of this algorithm @return The settings */
    [[nodiscard]] const GParChildSettings &settings() const override = 0;

    /** @brief Retrieve the number of parents as set by the user */
    std::size_t getNParents() const;
    /** @brief Calculates the current number of children from the number of parents and the size of the vector. */
    std::size_t getNChildren() const;
    /** @brief Retrieves the expected number of children (population size less parents) */
    std::size_t getDefaultNChildren() const;

    /***************************************************************************/
    /**
     * Retrieves a specific parent individual and casts it to the desired type. The C++20
     * `requires std::derived_from` constraint below makes this overload visible to the compiler only when
     * parent_type is a derivative of GGenome.
     *
     * @tparam parent_type The concrete individual type to cast the parent to (must derive from GGenome)
     * @param parent_id The id of the parent that should be returned
     * @return A converted shared_ptr to the parent
     */
    template <typename parent_type>
        requires std::derived_from<parent_type, Genome::GGenome>
    std::shared_ptr<parent_type> getParentIndividual(std::size_t parent_id) {
        Gem::Common::checkThat(
            parent_id < this->getNParents(),
            "no parent ",
            parent_id,
            " among ",
            this->getNParents()
        );

        // Does error checks on the conversion internally
        return Gem::Common::g_ptr_conversion<Genome::GGenome, parent_type>(
            *(population().begin() + parent_id)
        );
    }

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
        return provided_adaption_config_ != nullptr or adaption_rules_ != nullptr;
    }

    /**
     * @brief The OA-owned adaption config adopted at the start of a run, for telemetry.
     * @return A shared_ptr to the adaption configuration currently in effect
     */
    std::shared_ptr<const GAdaptionConfig> getAdaptionConfig() const override {
        return adaption_config_;
    }

protected:
    /***************************************************************************/
    // Virtual or overridden protected functions

    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceBaseT base.

    /**
     * @brief Retrieves the evaluation range in a given iteration and sorting scheme. Protected so
     * the derived algorithms' evaluatePopulation_() can call it.
     * @return A tuple holding the [start, end) index range of individuals to be evaluated
     */
    virtual std::tuple<std::size_t, std::size_t> getEvaluationRange_() const {
        // Default shared by the parent/child algorithms (EA / SA): submit everything in the first
        // iteration of a run (so pluggable optimization monitors need not distinguish between
        // algorithms; of it, the consumer evaluates what is due), and only the children afterwards --
        // from the first parent not yet evaluated,
        // should a run resumed from a checkpoint have been given more parents than it held.
        if(this->inFirstIteration()) {
            return {0, this->size()};
        }
        auto const parents_end =
            population().begin() + static_cast<std::ptrdiff_t>(this->getNParents());
        auto const first_due = std::find_if(population().begin(), parents_end, [](auto const &p) {
            return p->is_due_for_processing();
        });
        return {static_cast<std::size_t>(first_due - population().begin()), this->size()};
    }

    /**
     * @brief Writes the numbers of the automatic self-adaption rates into the configuration this
     * run adopted (resolveAutomaticRates()) and states them in the log. The
     * default is the unscaled rate; an algorithm with a step control of its own (the EA) overrides
     * it. Called once per run, by adjustPopulation_().
     * @param cfg The configuration of the run
     */
    virtual void adoptAdaptionRates_(GAdaptionConfig &cfg) const;
    /**
     * @brief States in the log the automatic self-adaption rates resolveAutomaticRates() chose, if
     * there are any: one line, a number per kind of group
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
    /** @brief Resets the settings of this population to what was configured when the optimize()-call was issued */
    void resetToOptimizationStart_() override;

    /** @brief performs initialization work before the optimization loop starts */
    void init() override;
    /** @brief Builds the run state of a new run: the adaption state in the slots' scratch */
    void initRunState_() override;
    /** @brief Does any necessary finalization work atfer the optimization loop has ended */
    void finalize() override;

    /***************************************************************************/

    /** @brief This function is called from GOptimizationAlgorithmBase::optimize() and performs the actual recombination */
    virtual void recombine();

    /** @brief Retrieves the adaption range in a given iteration and sorting scheme. */
    std::tuple<std::size_t, std::size_t> getAdaptionRange() const;

    /** @brief This helper function marks parents as parents and children as children. */
    void markParents();
    /** @brief This helper function marks children as children */
    void markChildren();

    /**
     * @brief Reconciles the population after a job submission: admits late (asynchronous) returns,
     * re-orders parents to the front, refills to the nominal size with clones, and re-marks
     * parents/children. Shared by all mu/lambda algorithms (EA, SA); the per-algorithm selection
     * scheme runs afterwards in selectBest_().
     */
    void fixAfterJobSubmission();

    /**
     * @brief EA/SA reuse late returns: an asynchronously-returned child is admitted as an extra
     * candidate and kept only if the subsequent selection finds it competitive.
     * @return true (mu/lambda algorithms reap late returns)
     */
    bool reapsLateReturns() const override {
        return true;
    }
    /**
     * @brief EA/SA admit a late return only from the current or immediately-preceding iteration: a child
     * evaluated in iteration N typically returns during N+1, so a one-generation window catches exactly
     * those late returns and drops staler ones.
     * @return 1 (a one-generation age window)
     */
    std::uint32_t lateReturnMaxAge() const override {
        return 1;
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

    /***************************************************************************/
    /**
     * @brief transient: the OA-owned adaption configuration in effect for this run: the
     * a copy of the externally-provided config (validated and copied in adjustPopulation_(), so that
     * what the algorithm rewrites -- the EA's step control -- stays with it), or the derived
     * default. Run scratch: NOT serialized, NOT compared, NOT part of localMembers(); a clone
     * re-adopts it at the start of its own run. Read-only during the parallel adaptChildren_, so it
     * is shared safely.
     */
    std::shared_ptr<GAdaptionConfig> adaption_config_;

    /**
     * @brief transient: an optionally externally-supplied adaption configuration (set via
     * setAdaptionConfig(), for a typed algorithm object). When
     * present, adjustPopulation_() uses it (validating it against the population's genome) in place
     * of the layout-derived default.
     * Transient run scratch: NOT serialized, NOT compared, NOT part of localMembers().
     */
    std::shared_ptr<const GAdaptionConfig> provided_adaption_config_;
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

private:
    /***************************************************************************/
    // Virtual or overridden private functions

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

    /** @brief Retrieve the number of processible items in the current iteration. */
    std::size_t getNProcessableItems_() const override;

    /**
     * @brief The nominal size of the population: the setting population_size
     * @return The nominal size
     */
    [[nodiscard]] std::size_t configuredPopulationSize_() const override;

    /** @brief Gives individuals an opportunity to update their internal structures */
    void actOnStalls_() override;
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
     * @brief Adapts all children of this population in parallel, driven by the OA-owned adaption
     * config. Uniform across all mu/lambda algorithms, so it is concrete here (was duplicated
     * verbatim in EA and SA).
     */
    virtual void adaptChildren_();
    /** @brief Choose new parents, based on the selection scheme set by the user */
    virtual void selectBest_() = 0;

    /**
     * @brief Some error checks related to population sizes (implemented per algorithm, e.g.
     * GEvolutionaryAlgorithm / GSimulatedAnnealing; invoked from GParChild::init).
     */
    virtual void populationSanityChecks_() const = 0;

    /***************************************************************************/

    /** @brief This function assigns a new value to each child individual */
    void doRecombine();
    /** @brief doRecombine() helper: builds the value-duplication weight (threshold) vector. */
    [[nodiscard]] std::vector<double> buildRecombinationThresholds() const;
    /** @brief doRecombine() fast path: sequential parent selection + parallel deep-copy (no cross-over). */
    void recombineParallel(const std::vector<double> &threshold);
    /** @brief recombineParallel() phase 1: pick each child's parent slot sequentially (on the orchestration thread). */
    [[nodiscard]] std::vector<std::size_t>
    selectParentsForChildren(std::size_t n_children, const std::vector<double> &threshold);
    /**
     * @brief The one choice of a parent for a child, by the recombination scheme: the parent-slot
     * index (both paths, the parallel and the serial one, draw through it).
     */
    [[nodiscard]] std::size_t selectParentForChild(const std::vector<double> &threshold);
    /** @brief recombineParallel() phase 2: deep-copy each selected parent into its child slot in parallel. */
    void copyParentsIntoChildrenParallel(const std::vector<std::size_t> &parent_pos);
    /** @brief doRecombine() serial path: per-child cross-over / duplication (original behaviour). */
    void recombineSerial(const std::vector<double> &threshold);
    /** @brief recombineSerial() body for a single child slot: cross-over (amalgamation) or duplication. */
    void recombineOneSerial(
        const std::unique_ptr<Genome::GGenome> &child,
        const std::vector<double> &threshold,
        std::bernoulli_distribution &amalgamation_wanted
    );
    /**
     * @brief recombineOneSerial() duplication path: load the parent selectParentForChild() chooses
     * into one child slot.
     */
    void duplicateForChild(
        const std::unique_ptr<Genome::GGenome> &child,
        const std::vector<double> &threshold
    );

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

/******************************************************************************/
