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

// Standard headers go here
#include <cstdint>
#include <iosfwd>
#include <memory>
#include <optional>
#include <span>
#include <tuple>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GExceptions.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GActionCriterionT.hpp"
#include "geneva/oa/GHaltCriterionT.hpp"
#include "geneva/oa/GLineSearch.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * Selects how the search direction is built from the (finite-difference) gradient. Steepest descent is
 * the beta == 0 special case. The nonlinear
 * conjugate gradient (CG) variants differ in their choice of beta; LBFGS builds its quasi-Newton
 * direction with the two-loop recursion over the last m (s,y) pairs.
 */
//! [algo-gd-gradient-method-enum]
enum class DirectionRule : std::uint8_t {
    CONJUGATE_PR_PLUS = 0, ///< Polak-Ribiere+ nonlinear CG with restarts
    STEEPEST_DESCENT = 1,  ///< Plain steepest descent (beta == 0)
    CONJUGATE_FR = 2,      ///< Fletcher-Reeves (beta = g.g / g_prev.g_prev)
    CONJUGATE_HS = 3,      ///< Hestenes-Stiefel+ (beta = g.y / d_prev.y, y = g-g_prev)
    CONJUGATE_DY = 4,      ///< Dai-Yuan (beta = g.g / d_prev.(g-g_prev))
    LBFGS = 5              ///< Limited-memory BFGS quasi-Newton, last m (s,y) pairs (the default)
};
//! [algo-gd-gradient-method-enum]

/**
 * @brief The names of the search-direction rules, as a configuration file holds them
 */
constexpr auto gem_enum_names(DirectionRule) {
    return std::to_array<std::pair<DirectionRule, std::string_view>>(
        {{DirectionRule::CONJUGATE_PR_PLUS, "CONJUGATE_PR_PLUS"},
         {DirectionRule::STEEPEST_DESCENT, "STEEPEST_DESCENT"},
         {DirectionRule::CONJUGATE_FR, "CONJUGATE_FR"},
         {DirectionRule::CONJUGATE_HS, "CONJUGATE_HS"},
         {DirectionRule::CONJUGATE_DY, "CONJUGATE_DY"},
         {DirectionRule::LBFGS, "LBFGS"}}
    );
}

// The operator re-export for Gem::Geneva::OptimizationAlgorithms lives in
// GOptimizationAlgorithmBase.hpp (included above).

/******************************************************************************/
/**
 * @brief The settings of conjugate gradient descent: the base's, the starting points, the steps and
 * the search-direction rule.
 */
struct GConjugateGradientDescentSettings : GOptimizationAlgorithmSettings {
    /// The number of simultaneous, independent descents (> 0)
    std::size_t n_starting_points = 1;
    /// The size of the difference-quotient step, in per mill of the value range (in ]0, 1000])
    double finite_step = 0.01;
    /**
     * The size of the first step of a descent: the largest change of a parameter, in per mill of its
     * value range (in ]0, 1000])
     */
    double first_step = 0.1;
    /// The search-direction rule (STEEPEST_DESCENT: steepest descent)
    DirectionRule direction_rule = DirectionRule::LBFGS;
    /// The L-BFGS history size m (LBFGS only; > 0)
    std::size_t lbfgs_memory = 10;
    bool central_differences = false; ///< O(h^2) central differences instead of O(h) forward ones
    /// How slow, missing and failed evaluations are treated (the all-values preset)
    Gem::Courtier::GSubmissionPolicy submission = Gem::Courtier::GSubmissionPolicy::allValues();

    /**
     * @brief The description of the settings: the base's and this struct's
     * @return A tuple of the entries
     */
    static auto keys() {
        using S = GConjugateGradientDescentSettings;
        using Gem::Common::setting;
        return std::tuple_cat(
            Gem::Common::addToComment(
                GOptimizationAlgorithmSettings::keys(),
                "max_stall_iterations",
                "The limit is a safeguard here: the algorithm ends by itself when no starting\n"
                "point finds a descent any more"
            ),
            std::make_tuple(
                setting(
                    "n_starting_points",
                    &S::n_starting_points,
                    "The number of simultaneous conjugate gradient descents"
                ),
                setting(
                    "finite_step",
                    &S::finite_step,
                    "The size of the adjustment in the difference quotient,\n"
                    "specified in per mill of the allowed or expected value\n"
                    "range of a parameter. The change of the function over it must exceed\n"
                    "the noise of its value and the last digit it is given with: take a\n"
                    "larger step where the value is noisy or has few digits. A smaller one\n"
                    "(0.001) comes closer to the minimum where the function is smooth and\n"
                    "computed in full double precision"
                ),
                setting(
                    "first_step",
                    &S::first_step,
                    "The size of the FIRST step of a descent: the largest change of a parameter\n"
                    "in the first trial, in per mill of its value range. The line search tries\n"
                    "longer and shorter steps. Later steps start from the length L-BFGS expects,\n"
                    "with the other rules from the length of the step before. It is used again\n"
                    "after a step that failed"
                )
                    .formerly("step_size"),
                setting(
                    "direction_rule",
                    &S::direction_rule,
                    "The search-direction rule: LBFGS = L-BFGS, limited-memory quasi-Newton\n"
                    "(the default), CONJUGATE_PR_PLUS = Polak-Ribiere+ conjugate gradient,\n"
                    "CONJUGATE_FR = Fletcher-Reeves, CONJUGATE_HS = Hestenes-Stiefel+,\n"
                    "CONJUGATE_DY = Dai-Yuan, STEEPEST_DESCENT = plain steepest descent (the\n"
                    "former \"gd\")"
                )
                    .formerly("gradient_method"),
                setting(
                    "lbfgs_memory",
                    &S::lbfgs_memory,
                    "The L-BFGS history size m (number of (s, y) curvature pairs kept per "
                    "starting\n"
                    "point); only used when direction_rule = LBFGS. Larger m approximates the "
                    "inverse\n"
                    "Hessian better at the cost of m*n storage and O(m*n) work per iteration"
                ),
                setting(
                    "central_differences",
                    &S::central_differences,
                    "Use the O(h^2) central-difference gradient (two probe evaluations per "
                    "direction)\n"
                    "instead of the default O(h) forward difference (one probe). More accurate,\n"
                    "but doubles the per-iteration evaluation cost"
                ),
                Gem::Common::settingBlock("submission", &S::submission)
            )
        );
    }

    /** @brief Refuses settings that do not fit (the base's check() first) */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GConjugateGradientDescentSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }
};

/******************************************************************************/
/**
 * @brief An approximate non-linear conjugate-gradient / quasi-Newton local optimizer that needs no
 * analytic gradient: the gradient is estimated by finite differences and the step is taken along a
 * quasi-Newton direction (L-BFGS, the default) or along one that is conjugate to the previous ones.
 *
 * @details
 * For each of \f$ n_\text{start} \f$ independent starting points the population holds one "parent"
 * followed by the difference-quotient "children" used to probe the gradient. At the current point
 * \f$ \mathbf{x}_k \f$ the gradient component in direction \f$ j \f$ is a finite-difference quotient,
 * either @e forward (\f$ O(h) \f$, one probe per direction) or, optionally
 * (the setting central_differences), @e central (\f$ O(h^2) \f$, two probes per direction):
 * \f[
 *   g_{k,j} = \frac{f(\mathbf{x}_k + h_j\mathbf{e}_j) - f(\mathbf{x}_k)}{h_j}
 *   \qquad\text{or}\qquad
 *   g_{k,j} = \frac{f(\mathbf{x}_k + h_j\mathbf{e}_j) - f(\mathbf{x}_k - h_j\mathbf{e}_j)}{2 h_j},
 * \f]
 * where the probe size \f$ h_j \f$ is the configured finite step taken as a fraction of the parameter's
 * value range (so every coordinate is probed on its own scale). A probe never leaves the bounds of its
 * parameter: near one, a forward difference is taken inward and a central one over the part inside.
 *
 * @par What it is made for
 * Smooth functions. The error of a forward difference grows with the probe size and limits how
 * close a descent comes to the minimum; the default, 1e-5 of the range, leaves room for a value
 * with about six digits, as an external program may print it. For a function computed in full
 * double precision a finite_step of 0.001 per mill comes closer. Where the value carries more
 * noise, finite_step must be large enough for the change of the function over a probe to exceed the
 * noise. A function with kinks (absolute values, maxima of several terms) has no gradient where it
 * matters most, and a descent can end at a kink far from the minimum; Nelder-Mead (mnemonic "nm")
 * needs no gradient.
 *
 * @par Bounds and invalid regions
 * A trial step stops at the bound of a bounded parameter. A parameter that is at its bound and would
 * descend out of its range is held for the iteration: its component of the gradient and of the
 * direction is 0, and the others descend as if it were a constant (the projected gradient with a set
 * of held parameters, after D. P. Bertsekas, "Projected Newton methods for optimization problems with
 * simple constraints", SIAM J. Control and Optimization 20, 1982). Which ones are held is decided anew
 * in every iteration; when it changes, the descent begins anew. A parameter whose probe lies in an
 * invalid region (its value is not finite or the worst case) is held in the same way; with central
 * differences it is probed on the valid side and held only if the descent leads to the invalid one.
 * The descent therefore stops at a constraint that ties several parameters together and does not
 * follow it.
 *
 * @par Search direction
 * The setting direction_rule chooses how the search direction \f$ \mathbf{d}_k \f$ is built: by default as
 * the quasi-Newton direction of L-BFGS (below), else from the gradient and the previous direction
 * \f$ \mathbf{d}_{k-1} \f$,
 * \f[
 *   \mathbf{d}_k = -\mathbf{g}_k + \beta_k\,\mathbf{d}_{k-1},\qquad \mathbf{d}_0 = -\mathbf{g}_0,
 * \f]
 * where \f$ \beta_k \f$ depends on the rule. With
 * \f$ \mathbf{y}_k=\mathbf{g}_k-\mathbf{g}_{k-1} \f$ the supported variants are
 * \f[
 *   \beta^{\mathrm{SD}}=0,\quad
 *   \beta^{\mathrm{FR}}=\frac{\mathbf{g}_k^{\!\top}\mathbf{g}_k}{\mathbf{g}_{k-1}^{\!\top}\mathbf{g}_{k-1}},\quad
 *   \beta^{\mathrm{PR+}}=\frac{\mathbf{g}_k^{\!\top}\mathbf{y}_k}{\mathbf{g}_{k-1}^{\!\top}\mathbf{g}_{k-1}},\quad
 *   \beta^{\mathrm{HS}}=\frac{\mathbf{g}_k^{\!\top}\mathbf{y}_k}{\mathbf{d}_{k-1}^{\!\top}\mathbf{y}_k},\quad
 *   \beta^{\mathrm{DY}}=\frac{\mathbf{g}_k^{\!\top}\mathbf{g}_k}{\mathbf{d}_{k-1}^{\!\top}\mathbf{y}_k},
 * \f]
 * for steepest descent (SD), Fletcher-Reeves (FR), Polak-Ribière (PR+), Hestenes-Stiefel
 * (HS) and Dai-Yuan (DY). \f$ \beta_k \f$ is clamped to \f$ \max(0,\beta) \f$ (the "+" automatic
 * restart, keeping every variant globally convergent), capped to avoid blow-up when the denominator
 * nearly vanishes, and forced to \f$ 0 \f$ both periodically (a conjugate direction loses accuracy after
 * about \f$ n \f$ steps) and on a Powell restart when successive gradients are insufficiently orthogonal,
 * \f$ |\mathbf{g}_k^{\!\top}\mathbf{g}_{k-1}| / \lVert\mathbf{g}_k\rVert^2 \ge 0.1 \f$.
 *
 * @par L-BFGS (the default)
 * With direction_rule LBFGS (Liu and Nocedal, "On the limited memory BFGS method for large scale
 * optimization", Math. Programming 45, 1989) the direction is the quasi-Newton step \f$
 * \mathbf{d}_k=-H_k\mathbf{g}_k \f$, where the inverse-Hessian approximation \f$ H_k \f$ is defined
 * implicitly by the last \f$ m \f$ curvature pairs \f$ (\mathbf{s}_i,\mathbf{y}_i) \f$ with \f$
 * \mathbf{s}_i=\mathbf{x}_i-\mathbf{x}_{i-1} \f$ and
 * \f$ \mathbf{y}_i=\mathbf{g}_i-\mathbf{g}_{i-1} \f$. It is recovered by the two-loop recursion (Nocedal)
 * without ever forming \f$ H_k \f$, using the initial scaling
 * \f$ \gamma = (\mathbf{s}^{\!\top}\mathbf{y})/(\mathbf{y}^{\!\top}\mathbf{y}) \f$ from the newest pair
 * (\f$ \gamma=1 \f$ when no pair is available, i.e. plain steepest descent).
 * The periodic restart of the conjugate directions does not apply to it: the history is bounded by
 * \f$ m \f$ pairs, and a pair is taken only if \f$ \mathbf{s}_i^{\!\top}\mathbf{y}_i>0 \f$. It is
 * dropped only after a search without a step, and when a parameter becomes held or free (above).
 *
 * @par Which rule
 * On quadratic functions of differing sensitivities, on the function of Rosenbrock, with kinks and with
 * noise, L-BFGS came as close to the minimum as the conjugate rules for the same number of evaluations
 * or closer, with few and small exceptions (2 to 40 parameters, medians of 21 starts). The pairs
 * describe a curvature that hardly changes. Where the function flattens towards its minimum, as a fourth power
 * does, they are outdated at every step, and a conjugate rule needs fewer evaluations for a first,
 * rough result. L-BFGS keeps 2 m numbers more per parameter and starting point, which counts only for
 * very many parameters.
 *
 * @par Step and batch model
 * A descent safeguard forces \f$ \mathbf{d}_k=-\mathbf{g}_k \f$ whenever a stale direction fails
 * \f$ \mathbf{g}_k^{\!\top}\mathbf{d}_k<0 \f$, after which the next point is
 * \f$ \mathbf{x}_{k+1}=\mathbf{x}_k+\lambda\,\mathbf{d}_k \f$. The step length \f$ \lambda \f$ comes
 * from a line search under the Armijo sufficient-decrease condition (GLineSearch), which evaluates
 * several trial lengths at once, as one batch through the algorithm's consumer, takes the lowest
 * trial and refines it once. The lengths are tried around an expected one. In the first iteration,
 * and after a search without a step, that is the length whose largest change of a parameter is
 * first_step per mill of its range; later it is the length that promises the same first-order
 * change as the step before, \f$ \lambda_{k-1}\,\mathbf{g}_{k-1}^{\!\top}\mathbf{d}_{k-1} /
 * \mathbf{g}_k^{\!\top}\mathbf{d}_k \f$, and 1 for an L-BFGS direction built from curvature pairs.
 * The path of a descent therefore depends neither on the scale of the function value nor on the unit
 * of a parameter whose range is scaled with it. A starting point for which no trial step decreases the
 * objective enough stays where it is. Only difference quotients of the objective are used; no analytic
 * gradient is required. The parameter errors at the minimum are the work of the algorithm
 * GErrorEstimation (mnemonic "errors"), run after this one.
 *
 * @par The end of a descent
 * A starting point where every slope is 0, leads out of the range of its parameter or cannot be
 * measured has no direction to descend in, as on a step of a piecewise constant function. One where a
 * search along the steepest descent from the first length on found no lower value has tried everything:
 * it is as close to a minimum as its difference quotients lead, or at a kink, and is not searched
 * again. When one or the other holds for all starting points, the run ends and says so (after
 * min_iterations and min_duration): a further iteration would evaluate nothing and change nothing.
 *
 * @par What counts for the best
 * Everything a descent evaluates: the starting points, their difference-quotient children and every
 * trial of a line search. The archives of the best individuals see all of them, and so does the best
 * fitness of an iteration, on which bestGlobalFitness(), the stall counter and quality_threshold rest.
 * The best reported is therefore the best evaluated, the archive and bestGlobalFitness() agree after
 * every iteration, and an iteration counts as stalled when nothing it evaluated improved on the best
 * known. On a function with noise the best can be a trial whose value the starting point did not
 * reach again when it moved there. The path of the descent does not depend on any of this. When an
 * iteration breaks off, its evaluated trials stay in the population and join the archive with it, and
 * bestGlobalFitness() follows the archive, as for every algorithm.
 */
class GConjugateGradientDescent // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOptimizationAlgorithmT<GConjugateGradientDescent> {
public:
    // Identifiers consumed by the GOptimizationAlgorithmT scaffold.
    static constexpr std::string_view class_name = "GConjugateGradientDescent";
    static constexpr std::string_view oa_algorithm_name = "Conjugate Gradient Descent";
    static constexpr std::string_view oa_mnemonic = "cgd";
    /**
     * @brief The personality traits getPersonalityTraits_() hands out: an individual only needs to
     * know its position in the population.
     */
    using personality_traits_type = GPositionPersonalityTraits;

private:
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief Single declaration of this class's local data members.
     *
     * @return A tuple of named members used by the comparison and serialization framework
     */
    // The member list is written ONCE, in the static template helper below; the two localMembers_()
    // overloads are trivial forwarders. self_type is deduced as the (const) class type.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("settings_", self.settings_),
            Gem::Common::makeMember("n_fp_parms_", self.n_fp_parms_),
            Gem::Common::makeMember("ended_at_first_step_", self.ended_at_first_step_)
        );
    }

    // serialize(), load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base (via GOptimizationAlgorithmT) from class_name and localMembers_().

    ///////////////////////////////////////////////////////////////////////

public:
    class GNoDescent;

    /** @brief The default constructor */
    GConjugateGradientDescent();
    /**
     * @brief A standard copy constructor.
     */
    GConjugateGradientDescent(const GConjugateGradientDescent &) = default;
    ~GConjugateGradientDescent() override = default;

    /** @brief The settings struct of this algorithm */
    using settings_type = GConjugateGradientDescentSettings;
    /**
     * @brief The settings of this algorithm; a change takes effect at the start of the next run,
     * which checks them @return The settings
     */
    [[nodiscard]] settings_type &settings() override {
        return settings_;
    }
    /** @brief The settings of this algorithm @return The settings */
    [[nodiscard]] const settings_type &settings() const override {
        return settings_;
    }

protected:
    /***************************************************************************/
    // Virtual or overridden protected functions

private:
    /**
     * @brief A slot without an evaluated individual ends this algorithm early
     * @return true
     */
    [[nodiscard]] bool needsEveryValue_() const override {
        return true;
    }
    /** @brief A value is that of the point it submitted @return true */
    [[nodiscard]] bool demandsUnchangedItems_() const override {
        return true;
    }

protected:
    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceT base.

    /** @brief Does some preparatory work before the optimization starts */
    void init() override;
    /** @brief Builds the run state of a new run: starting points, children, conjugate-gradient memory */
    void initRunState_() override;
    /**
     * @brief Registers the settings in the configuration file, and the keys of the algorithm
     * "errors" that a file of this algorithm may still hold, so that such a file is refused naming it
     */
    void addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) override;

    /** @brief Rebuilds the difference-quotient children of the starting points that moved */
    void updateChildParameters();

    /**
     * @brief Performs a gradient step for every starting point (driver; see the phase helpers below)
     * @return Whether a line search evaluated a trial, for any starting point
     */
    bool updateParentIndividuals();

    /** @brief Installs any missing conjugate-gradient / L-BFGS scratch blocks on a central slot's store */
    void ensureGradientScratch_(Genome::GAuxiliaryStore &cg_scratch) const;

    /**
     * @brief Computes the normalised finite-difference (proxy) gradient of one starting point
     */
    std::vector<double>
    computeProxyGradient_(std::size_t starting_point, double parent_fitness) const;

    /**
     * @brief The options of a line search: the first length to try and the limits of the length
     */
    GLineSearchOptions lineSearchOptions_(
        Genome::GAuxiliaryStore const &cg_scratch,
        const std::vector<double> &direction,
        double g_dot_d,
        std::vector<Genome::Bounds<double>> const &limits
    ) const;

    /** @brief Decides which parameters are held in this iteration, at a bound or without a quotient */
    static std::vector<bool> holdParameters_(
        Genome::GAuxiliaryStore &cg_scratch,
        const std::vector<double> &x,
        std::vector<Genome::Bounds<double>> const &limits,
        std::vector<double> &gradient
    );

    /**
     * @brief Builds the L-BFGS quasi-Newton direction -H_k g_k, updating the curvature history
     */
    std::vector<double> lbfgsDirection_(
        Genome::GAuxiliaryStore &cg_scratch,
        const std::vector<double> &parm_vec,
        const std::vector<double> &gradient,
        bool history_valid
    ) const;

    /**
     * @brief Builds the steepest-descent / conjugate-gradient-family search direction
     */
    std::vector<double> conjugateDirection_(
        const std::vector<double> &gradient,
        std::span<const double> prev_gradient,
        std::span<const double> prev_direction,
        bool history_valid,
        bool periodic_restart
    ) const;

    // name_(), clone_(), getAlgorithmName_(), getAlgorithmMnemonic_()
    // are generated by the GOptimizationAlgorithmT scaffold from the oa_* identifiers above.

    /***************************************************************************/

private:
    /***************************************************************************/
    // Virtual or overridden private functions

    /**
     * @brief The actual business logic to be performed during each iteration.
     */
    Fitness cycleLogic_() override;
    /** @brief Triggers fitness calculation of a number of individuals */
    void evaluatePopulation_() override;
    /** @brief Offers the population and the trials of the line searches to the global archive */
    void updateGlobalBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) override;
    /** @brief Offers the population and the trials to the archive of the iteration */
    void updateIterationBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) override;
    /** @brief Evaluates trial points of a line search and keeps the best of them for the archives */
    std::vector<double>
    evaluateTrials_(std::size_t starting_point, std::vector<std::vector<double>> const &points);

    /**
     * @brief The evaluations of the next iteration, an upper bound: the population and, after the
     * first iteration, the largest line search of every starting point
     * @return An upper bound of the evaluations of the next iteration
     */
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override;
    /** @brief Determines the sizes of the population and does some error checks */
    void adjustPopulation_() override;
    /** @brief Draws the floating-point parameters of a new start @param start It */
    void drawStart_(Genome::GGenome &start) const override {
        drawFloatingPointStart_(start);
    }
    /** @brief One start individual for each @return Their number and the key that sets it */
    [[nodiscard]] GStartIndividualsUsed startIndividualsUsed_() const override {
        return {.n = settings_.n_starting_points, .setting = "n_starting_points"};
    }

    /**
     * @brief The dimensionless difference-quotient step: settings_.finite_step per mill of the
     * normalized parameter range, the same for all parameters @return The step
     */
    [[nodiscard]] double finiteStep() const {
        return settings_.finite_step / 1000.;
    }
    /** @brief The step of a probe of a difference quotient, inside the limits of its parameter */
    [[nodiscard]] double
    probeStep_(double x, Genome::Bounds<double> const &limits, std::size_t probe) const;
    /** @brief The population position of a forward probe (its backward probe follows it) */
    [[nodiscard]] std::size_t
    probePosition_(std::size_t starting_point, std::size_t direction) const;
    /** @brief (Re-)initialises the per-starting-point conjugate-gradient state */
    void resetCGState();
    /** @brief Installs the zeroed conjugate-gradient / L-BFGS scratch blocks on a central slot's store */
    void installGradientScratch_(Genome::GAuxiliaryStore &cg_scratch) const;

    /***************************************************************************/
    // Data

    std::size_t n_fp_parms_ = 0; ///< The amount of active floating point values per individual

    // The per-starting-point conjugate-gradient memory (g_{k-1}, d_{k-1} and the length of
    // that step, or the mark of a search not to be repeated) lives on the OA scratch of each starting point's central individual slot, as POD blocks
    // keyed AUX_KEY_CGD_PREV_GRADIENT / _PREV_DIRECTION / _PREV_LENGTH (see
    // GConjugateGradientDescent.cpp). A checkpoint holds it with the individual, so that a resumed
    // run goes on as an uninterrupted one.

    settings_type settings_; ///< The settings of this algorithm
    /**
     * The setting first_step if no starting point could go on with it in the current iteration, else
     * 0; set by each iteration. A checkpoint holds it, so that a run resumed from the final one of a
     * run that ended this way does nothing more, unless it is given another first_step
     */
    double ended_at_first_step_ = 0.;
    /**
     * transient: the best trials of the line searches of the current iteration, as many as an archive
     * holds; the archives, which a checkpoint holds, take them at the end of the iteration
     */
    Genome::GGenomeFixedSizePriorityQueue trials_;
};

/******************************************************************************/
/**
 * No starting point has anything left to try, neither a direction to descend in nor a step along it
 * ("no_descent", STANDSTILL)
 */
class GConjugateGradientDescent::GNoDescent final
  : public GActionCriterionT<GNoDescent, GHaltCriterionT<GConjugateGradientDescent>> {
public:
    /** @brief The constructor @param action What ends */
    explicit GNoDescent(HaltAction action = HaltAction::END_ALGORITHM)
      : GActionCriterionT(action, "no_descent", HaltKind::STANDSTILL) { /* nothing */
    }

private:
    [[nodiscard]] std::optional<Halt>
    checkAlgorithm_(GConjugateGradientDescent const &cgd, HaltContext const &now) override;
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
