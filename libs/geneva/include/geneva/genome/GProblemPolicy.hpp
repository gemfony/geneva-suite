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

// Standard header files go here
#include <limits>
#include <memory>
#include <tuple>

// Boost header files go here

// Geneva header files go here
#include "common/GCommonMathHelperFunctionsT.hpp" // rationalSigmoid
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GMemberReflectionT.hpp" // makeMember / serializeMembers / loadMembers
#include "common/GSettings.hpp"          // setting(), serializeSettings()
#include "geneva/GOptimizationEnums.hpp" // MaxMode, EvaluationPolicy, the sigmoid constants
#include "geneva/genome/GConstraint.hpp"

namespace Gem::Geneva::Genome {

/******************************************************************************/
// Forward declaration: the constraint inspects an entity's parameter values via the value API
// (fpParameterValues) declared on the algorithm-facing base GGenome.
class GGenome;

/******************************************************************************/
/**
 * @brief The settings of a genome: the optimization direction and the treatment of invalid
 * solutions (the keys eval_policy, sigmoid_scale, barrier and max_mode of an individual's
 * configuration file). Every individual has them (GGenome::settings()). They live in the problem
 * policy that an individual shares with its clones, so a change made through one individual reaches
 * all of them; it is made before a run only (GGenome::settings()) and checked when a run starts, or
 * at once by GGenome::checkSettings().
 */
struct GGenomeSettings {
    /// What to do with a solution flagged invalid by the constraint
    EvaluationPolicy eval_policy = EvaluationPolicy::SIMPLE;
    /// The raw fitness at which the sigmoid transform reaches half of the barrier (> 0)
    double sigmoid_scale = 1000.;
    /// The extreme (barrier) values of the sigmoid transform (> 0)
    double barrier = 10000.;
    /// The optimization direction (the algorithms always see a minimization problem)
    MaxMode max_mode = MaxMode::MINIMIZE;
    /// How the invalidities of several violated constraints (GGenome::addConstraint()) combine
    ConstraintCombinerPolicy constraint_combiner_policy =
        ConstraintCombinerPolicy::MULTIPLY_INVALID;

    /**
     * @brief The description of the settings (the keys of the configuration file)
     * @return A tuple of the entries
     */
    static auto keys() {
        using S = GGenomeSettings;
        using Gem::Common::setting;
        return std::make_tuple(
            setting(
                "eval_policy",
                &S::eval_policy,
                "Specifies which strategy should be used to calculate the evaluation:\n"
                "SIMPLE: Always call the evaluation function, even for invalid "
                "solutions\n"
                "WORST_CASE_FOR_INVALID: Assign the worst possible value to our fitness and "
                "evaluate only valid solutions\n"
                "SIGMOID: Assign the invalidity times the sigmoid barrier to "
                "invalid solutions, apply a sigmoid function to valid evaluations\n"
            ),
            setting(
                "sigmoid_scale",
                &S::sigmoid_scale,
                "When using a sigmoid function to transform the individual's fitness,\n"
                "this parameter is the raw fitness at which half of the barrier is reached: the\n"
                "larger it is, the flatter is the curve.\n"
                "The parameter must have a value > 0."
            )
                .formerly("steepness"),
            setting(
                "barrier",
                &S::barrier,
                "When using a sigmoid function to transform the individual's fitness,\n"
                "this parameter sets the upper/lower boundary of the sigmoid.\n"
                "The parameter must have a value > 0."
            ),
            setting(
                "max_mode",
                &S::max_mode,
                "Specifies whether the individual should be maximized (MAXIMIZE) or minimized "
                "(MINIMIZE)\n"
                "Note that minimization is the by far most common option."
            ),
            setting(
                "constraint_combiner_policy",
                &S::constraint_combiner_policy,
                "How the invalidities of several violated constraints are combined:\n"
                "MULTIPLY_INVALID: their product; ADD_INVALID: their sum"
            )
        );
    }

    /** @brief Refuses settings that do not fit: the scale of the sigmoid and its barrier must be > 0 */
    void check() const {
        Gem::Common::checkThat(
            sigmoid_scale > 0.,
            "sigmoid_scale is ",
            sigmoid_scale,
            "; it must be > 0"
        );
        Gem::Common::checkThat(barrier > 0., "barrier is ", barrier, "; it must be > 0");
    }

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GGenomeSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::serializeSettings(ar, *this);
    }
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief The shared, problem-uniform feasibility and ranking policy.
 *
 * In a Geneva population every candidate solves the SAME problem, so the rules that turn a raw fitness
 * into a ranked, feasibility-aware evaluation -- the optimization direction (MaxMode), the policy for
 * invalid solutions (EvaluationPolicy), the sigmoid transform parameters, and the constraints --
 * are identical across the whole population. GProblemPolicy holds that shared 1:N policy in one place;
 * an individual and its clones reference a single policy instance in memory. Individuals that a
 * factory makes one by one each have a policy of their own, with the same rules; one individual takes
 * part in the policy of another with GGenome::sharePolicyOf(). GGenome::policy() shows the rules and
 * does not let them be changed: that is done through an individual that follows them.
 * On the wire and in checkpoints the policy is serialized by value with every individual: a remote
 * worker receives the current rules with each work item (so no synchronization is needed), and
 * GOptimizationAlgorithmBase::loadCheckpoint() re-shares one policy across the restored population.
 *
 * The per-individual state that genuinely differs (the computed invalidity and the stored results)
 * stays on GGenome. Only the population-uniform rules live here.
 *
 * A constraint reads parameter values via the genome value API (e.g. fpParameterValues) declared on
 * GGenome; checkConstraints() therefore takes a GGenome and is defined in the .cpp, where GGenome
 * is a complete type.
 *
 * This is a plain serialisable holder (not a GCommonInterfaceT category root): it is shared, not
 * deep-cloned per individual, so it needs no clone/compare category machinery -- only value semantics
 * (the copy constructor deep-clones the constraints so two policies never share one constraint object)
 * and Weft serialization for checkpointing and the wire.
 */
class GProblemPolicy {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;

    /**
     * @brief The single declaration of the policy's members -- the settings plus the (polymorphic,
     * deep-cloned) constraints -- from which serialize() and the copy are derived.
     * @return A tuple of named member references
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("settings_", self.settings_),
            Gem::Common::makeCloneableContainerMember("constraints_", self.constraints_)
        );
    }

    /**
     * @brief Serialises the shared policy through localMembers_().
     * @tparam archive_type The GArchive codec type
     * @param ar The archive to (de)serialise with
     * @param version The (unused) serialization version number
     */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::serializeMembers(ar, this->localMembers_());
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The default constructor (the default settings, no constraints) */
    GProblemPolicy() = default;

    /**
     * @brief The copy constructor. Deep-clones the constraints so the copy and the original never
     * share one constraint instance. Defined in the .cpp.
     */
    GProblemPolicy(GProblemPolicy const &cp);

    GProblemPolicy(GProblemPolicy &&) noexcept = default;

    /**
     * @brief The copy assignment operator. Deep-clones the constraints. Defined in the .cpp.
     */
    GProblemPolicy &operator=(GProblemPolicy const &cp);

    GProblemPolicy &operator=(GProblemPolicy &&) noexcept = default;

    ~GProblemPolicy() = default;

    /***************************************************************************/
    // The settings

    /**
     * @brief The settings; a change through this reference is checked when a run starts
     * @return The settings
     */
    [[nodiscard]] GGenomeSettings &settings() {
        return settings_;
    }
    /** @brief The settings @return The settings */
    [[nodiscard]] const GGenomeSettings &settings() const {
        return settings_;
    }

    /**
     * @brief @return The worst-case evaluation value for the current direction
     * (lowest representable double in MAXIMIZE mode, highest in MINIMIZE mode)
     */
    [[nodiscard]] double worstCase() const {
        return (MaxMode::MAXIMIZE == settings_.max_mode) ? std::numeric_limits<double>::lowest()
                                                         : std::numeric_limits<double>::max();
    }
    /**
     * @brief @return The best-case evaluation value for the current direction
     * (highest representable double in MAXIMIZE mode, lowest in MINIMIZE mode)
     */
    [[nodiscard]] double bestCase() const {
        return (MaxMode::MAXIMIZE == settings_.max_mode) ? std::numeric_limits<double>::max()
                                                         : std::numeric_limits<double>::lowest();
    }

    /**
     * @brief Applies the rational sigmoid transform to a raw fitness value, using this policy's barrier
     * and scale. Used to map a valid solution's raw fitness to its transformed (ranked) value when
     * the evaluation policy is SIGMOID.
     * @param raw_value The raw fitness value to transform
     * @return The sigmoid-transformed fitness value
     */
    [[nodiscard]] double sigmoidTransform(double raw_value) const {
        return Gem::Common::rationalSigmoid(raw_value, settings_.barrier, settings_.sigmoid_scale);
    }

    /***************************************************************************/
    // Constraints

    /**
     * @brief Adds a constraint to this policy. The constraint is cloned, so the policy owns its own
     * copy and distinct policies never share one constraint object.
     * @param constraint The constraint to add
     */
    void addConstraint(const GConstraint &constraint);

    /** @brief Removes every constraint of this policy */
    void clearConstraints() {
        constraints_.clear();
    }

    /** @brief @return true if this policy has at least one constraint */
    [[nodiscard]] bool hasConstraint() const {
        return not constraints_.empty();
    }

    /**
     * @brief The invalidity of a candidate: its constraints, combined by the setting
     * constraint_combiner_policy (combineConstraints()); <= 1 is feasible. Without constraints the
     * level is 0. Defined in the .cpp, where GGenome is a complete type.
     */
    [[nodiscard]] double checkConstraints(const GGenome &genome) const;

private:
    /***************************************************************************/
    // Data -- the population-uniform feasibility / ranking rules.

    /** @brief The settings: the optimization direction and the treatment of invalid solutions */
    GGenomeSettings settings_;

    /** @brief The constraints every candidate is checked against (none: always valid) */
    std::vector<std::unique_ptr<GConstraint>> constraints_;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
