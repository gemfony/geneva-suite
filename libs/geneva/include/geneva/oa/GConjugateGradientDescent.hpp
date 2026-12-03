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
#include "geneva/oa/GHesseError.hpp"
#include "geneva/oa/GLineSearch.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * Selects how the search direction is built from the (finite-difference) gradient. Steepest descent is
 * the beta == 0 special case (also selected by the mnemonic "gd"). The nonlinear
 * conjugate gradient (CG) variants differ in their choice of beta; LBFGS builds its quasi-Newton
 * direction with the two-loop recursion over the last m (s,y) pairs.
 */
// NOLINTBEGIN(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
//! [algo-gd-gradient-method-enum]
enum class gradientMethod : std::uint8_t {
    CONJUGATE_PR_PLUS = 0, ///< Polak-Ribiere+ nonlinear CG with restarts (the default)
    STEEPEST_DESCENT = 1,  ///< Plain steepest descent (beta == 0)
    CONJUGATE_FR = 2,      ///< Fletcher-Reeves (beta = g.g / g_prev.g_prev)
    CONJUGATE_HS = 3,      ///< Hestenes-Stiefel+ (beta = g.y / d_prev.y, y = g-g_prev)
    CONJUGATE_DY = 4,      ///< Dai-Yuan (beta = g.g / d_prev.(g-g_prev))
    LBFGS = 5              ///< Limited-memory BFGS quasi-Newton (last m (s,y) pairs)
};
//! [algo-gd-gradient-method-enum]
// NOLINTEND(readability-identifier-naming)

/**
 * Selects whether (and how thoroughly) a MINUIT-style parameter-error estimate is computed at the
 * minimum once the descent has converged. Opt-in (off by default).
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class errorEstimationMode : std::uint8_t {
    NONE = 0, ///< No error estimate (the default)
    DIAGONAL =
        1, ///< Cheap, always-affordable parameter-fixed (parabolic) errors from the Hessian diagonal
    FULL = 2, ///< Full Hessian -> covariance -> correlation-aware errors (small dimension only)
    MINOS =
        3 ///< MINOS asymmetric errors: profiled (re-minimised) UP-contour bounds, low dimension only
};

// Numeric streaming opt-in for the two enums above; must precede their first
// streaming use (see numeric_enum_values_v in GCommonEnums.hpp).
} /* namespace Gem::Geneva::OptimizationAlgorithms */
namespace Gem::Common {
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::OptimizationAlgorithms::gradientMethod> =
    numeric_enum_range<
        Gem::Geneva::OptimizationAlgorithms::gradientMethod::CONJUGATE_PR_PLUS,
        Gem::Geneva::OptimizationAlgorithms::gradientMethod::LBFGS>();
template <>
inline constexpr auto
    numeric_enum_values_v<Gem::Geneva::OptimizationAlgorithms::errorEstimationMode> =
        numeric_enum_range<
            Gem::Geneva::OptimizationAlgorithms::errorEstimationMode::NONE,
            Gem::Geneva::OptimizationAlgorithms::errorEstimationMode::MINOS>();

/**
 * @brief The names of the search-direction rules, as a configuration file holds them (see
 * enum_names_v in GCommonEnums.hpp)
 */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::OptimizationAlgorithms::gradientMethod> =
    std::to_array<std::pair<Gem::Geneva::OptimizationAlgorithms::gradientMethod, std::string_view>>(
        {{Gem::Geneva::OptimizationAlgorithms::gradientMethod::CONJUGATE_PR_PLUS,
          "CONJUGATE_PR_PLUS"},
         {Gem::Geneva::OptimizationAlgorithms::gradientMethod::STEEPEST_DESCENT,
          "STEEPEST_DESCENT"},
         {Gem::Geneva::OptimizationAlgorithms::gradientMethod::CONJUGATE_FR, "CONJUGATE_FR"},
         {Gem::Geneva::OptimizationAlgorithms::gradientMethod::CONJUGATE_HS, "CONJUGATE_HS"},
         {Gem::Geneva::OptimizationAlgorithms::gradientMethod::CONJUGATE_DY, "CONJUGATE_DY"},
         {Gem::Geneva::OptimizationAlgorithms::gradientMethod::LBFGS, "LBFGS"}}
    );

/** @brief The names of the error-estimation modes, as a configuration file holds them */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::OptimizationAlgorithms::errorEstimationMode> =
    std::to_array<
        std::pair<Gem::Geneva::OptimizationAlgorithms::errorEstimationMode, std::string_view>>(
        {{Gem::Geneva::OptimizationAlgorithms::errorEstimationMode::NONE, "NONE"},
         {Gem::Geneva::OptimizationAlgorithms::errorEstimationMode::DIAGONAL, "DIAGONAL"},
         {Gem::Geneva::OptimizationAlgorithms::errorEstimationMode::FULL, "FULL"},
         {Gem::Geneva::OptimizationAlgorithms::errorEstimationMode::MINOS, "MINOS"}}
    );
} /* namespace Gem::Common */
namespace Gem::Geneva::OptimizationAlgorithms {

// The operator re-export for Gem::Geneva::OptimizationAlgorithms lives in
// GOptimizationAlgorithmBase.hpp (included above).

/**
 * Default values for the conjugate gradient descent. They mirror the plain
 * gradient descent so a user coming from a plain gradient descent can switch to "cgd" without re-tuning.
 */
constexpr std::size_t DEFAULTCGDSTARTINGPOINTS = 1;
constexpr double DEFAULTCGDFINITESTEP = 0.001;
constexpr double DEFAULTCGDSTEPSIZE = 0.1;
constexpr std::size_t DEFAULTCGDLBFGSMEMORY =
    10; ///< Default L-BFGS history size m (gradient_method LBFGS only)

/******************************************************************************/
/**
 * @brief The settings of conjugate gradient descent: the base's, the starting points, the steps,
 * the search-direction rule and the error estimate at convergence.
 */
struct GConjugateGradientDescentSettings : GOptimizationAlgorithmSettings {
    /// The number of simultaneous, independent descents (> 0)
    std::size_t n_starting_points = DEFAULTCGDSTARTINGPOINTS;
    /// The size of the difference-quotient step, in per mill of the value range (in ]0, 1000])
    double finite_step = DEFAULTCGDFINITESTEP;
    /// The size of the initial trial step along the search direction, in per mill (in ]0, 1000])
    double step_size = DEFAULTCGDSTEPSIZE;
    /// The search-direction rule (STEEPEST_DESCENT is what "gd" selects)
    gradientMethod gradient_method = gradientMethod::CONJUGATE_PR_PLUS;
    /// The L-BFGS history size m (LBFGS only; > 0)
    std::size_t lbfgs_memory = DEFAULTCGDLBFGSMEMORY;
    bool central_differences = false; ///< O(h^2) central differences instead of O(h) forward ones
    /// The parameter-error estimate at convergence
    errorEstimationMode error_estimation = errorEstimationMode::NONE;
    double error_definition = 1.; ///< The MINUIT error definition UP (1 = chi^2, 0.5 = -logL; > 0)
    /// How often a failed evaluation is evaluated again before the run ends
    std::size_t max_failed_retries = 0;

    /**
     * @brief The description of the settings: the base's and this struct's
     * @return A tuple of the entries
     */
    static auto settings() {
        using S = GConjugateGradientDescentSettings;
        using Gem::Common::setting;
        return std::tuple_cat(
            GOptimizationAlgorithmSettings::settings(),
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
                    "range of a parameter"
                ),
                setting(
                    "step_size",
                    &S::step_size,
                    "The size of the INITIAL trial step along the search direction\n"
                    "(in per mill of the value range); the line search then refines it"
                ),
                setting(
                    "gradient_method",
                    &S::gradient_method,
                    "The search-direction rule: CONJUGATE_PR_PLUS = Polak-Ribiere+ conjugate "
                    "gradient\n"
                    "(the default), STEEPEST_DESCENT = plain steepest descent (the former "
                    "\"gd\"),\n"
                    "CONJUGATE_FR = Fletcher-Reeves, CONJUGATE_HS = Hestenes-Stiefel+,\n"
                    "CONJUGATE_DY = Dai-Yuan, LBFGS = L-BFGS (limited-memory quasi-Newton)"
                ),
                setting(
                    "lbfgs_memory",
                    &S::lbfgs_memory,
                    "The L-BFGS history size m (number of (s, y) curvature pairs kept per "
                    "starting\n"
                    "point); only used when gradient_method = LBFGS. Larger m approximates the "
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
                setting(
                    "error_estimation",
                    &S::error_estimation,
                    "MINUIT-style parameter-error estimate at convergence:\n"
                    "NONE (default), DIAGONAL = diagonal (parabolic) errors,\n"
                    "FULL = full Hessian -> covariance (small dimension only),\n"
                    "MINOS = asymmetric (profiled) errors (small dimension only)"
                ),
                setting(
                    "error_definition",
                    &S::error_definition,
                    "The MINUIT error definition UP: the objective increase\n"
                    "defining one standard deviation (1 = chi^2, 0.5 = -logL)"
                ),
                setting(
                    "max_failed_retries",
                    &S::max_failed_retries,
                    "How often a failed evaluation is evaluated again before the run ends\n"
                    "(0: the first failure ends the run)"
                )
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
 * direction that is conjugate to (or quasi-Newton-scaled relative to) the previous ones.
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
 * value range (so every coordinate is probed on its own scale).
 *
 * @par Search direction
 * The new search direction \f$ \mathbf{d}_k \f$ is built from the gradient and the previous direction
 * \f$ \mathbf{d}_{k-1} \f$,
 * \f[
 *   \mathbf{d}_k = -\mathbf{g}_k + \beta_k\,\mathbf{d}_{k-1},\qquad \mathbf{d}_0 = -\mathbf{g}_0,
 * \f]
 * where \f$ \beta_k \f$ selects the method (the setting gradient_method). With
 * \f$ \mathbf{y}_k=\mathbf{g}_k-\mathbf{g}_{k-1} \f$ the supported variants are
 * \f[
 *   \beta^{\mathrm{SD}}=0,\quad
 *   \beta^{\mathrm{FR}}=\frac{\mathbf{g}_k^{\!\top}\mathbf{g}_k}{\mathbf{g}_{k-1}^{\!\top}\mathbf{g}_{k-1}},\quad
 *   \beta^{\mathrm{PR+}}=\frac{\mathbf{g}_k^{\!\top}\mathbf{y}_k}{\mathbf{g}_{k-1}^{\!\top}\mathbf{g}_{k-1}},\quad
 *   \beta^{\mathrm{HS}}=\frac{\mathbf{g}_k^{\!\top}\mathbf{y}_k}{\mathbf{d}_{k-1}^{\!\top}\mathbf{y}_k},\quad
 *   \beta^{\mathrm{DY}}=\frac{\mathbf{g}_k^{\!\top}\mathbf{g}_k}{\mathbf{d}_{k-1}^{\!\top}\mathbf{y}_k},
 * \f]
 * for steepest descent (SD), Fletcher-Reeves (FR), Polak-Ribière (PR+, the default), Hestenes-Stiefel
 * (HS) and Dai-Yuan (DY). \f$ \beta_k \f$ is clamped to \f$ \max(0,\beta) \f$ (the "+" automatic
 * restart, keeping every variant globally convergent), capped to avoid blow-up when the denominator
 * nearly vanishes, and forced to \f$ 0 \f$ both periodically (a conjugate direction loses accuracy after
 * about \f$ n \f$ steps) and on a Powell restart when successive gradients are insufficiently orthogonal,
 * \f$ |\mathbf{g}_k^{\!\top}\mathbf{g}_{k-1}| / \lVert\mathbf{g}_k\rVert^2 \ge 0.1 \f$.
 *
 * @par L-BFGS option
 * With gradient_method LBFGS the direction is the quasi-Newton step \f$ \mathbf{d}_k=-H_k\mathbf{g}_k \f$,
 * where the inverse-Hessian approximation \f$ H_k \f$ is defined implicitly by the last \f$ m \f$ curvature
 * pairs \f$ (\mathbf{s}_i,\mathbf{y}_i) \f$ with \f$ \mathbf{s}_i=\mathbf{x}_i-\mathbf{x}_{i-1} \f$ and
 * \f$ \mathbf{y}_i=\mathbf{g}_i-\mathbf{g}_{i-1} \f$. It is recovered by the two-loop recursion (Nocedal)
 * without ever forming \f$ H_k \f$, using the initial scaling
 * \f$ \gamma = (\mathbf{s}^{\!\top}\mathbf{y})/(\mathbf{y}^{\!\top}\mathbf{y}) \f$ from the newest pair
 * (\f$ \gamma=1 \f$ when no pair is available, i.e. plain steepest descent).
 *
 * @par Step and batch model
 * A descent safeguard forces \f$ \mathbf{d}_k=-\mathbf{g}_k \f$ whenever a stale direction fails
 * \f$ \mathbf{g}_k^{\!\top}\mathbf{d}_k<0 \f$, after which the next point is
 * \f$ \mathbf{x}_{k+1}=\mathbf{x}_k+\lambda\,\mathbf{d}_k \f$. The step length \f$ \lambda \f$ comes
 * from a backtracking line search under the Armijo sufficient-decrease condition (GLineSearch): its
 * first trial step is step_size / finite_step times the difference-quotient step, and each round
 * evaluates several shorter trial steps at once, as one batch through the algorithm's consumer, which
 * fits Geneva's batch evaluation model. A starting point for which no trial step decreases the
 * objective enough stays where it is. Only difference quotients of the objective are used; no analytic
 * gradient is required. Optional post-run parameter-error estimates (errorEstimationMode: DIAGONAL /
 * FULL / MINOS) can be computed from the Hessian but do not influence the optimization itself.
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
     * @brief Single declaration of this class'es local data members.
     *
     * @return A tuple of named members used by the comparison and serialization framework
     */
    // The member list is written ONCE, in the static template helper below; the two localMembers()
    // overloads are trivial forwarders. self_type is deduced as the (const) class type.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("settings_", self.settings_),
            Gem::Common::make_member("n_fp_parms_first_", self.n_fp_parms_first_)
        );
    }

    // serialize(), load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base (via GOptimizationAlgorithmT) from class_name and localMembers_().

    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The default constructor */
    GConjugateGradientDescent() = default;
    /**
     * @brief A standard copy constructor.
     */
    GConjugateGradientDescent(const GConjugateGradientDescent &) = default;
    /** @brief The destructor */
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
    /**
     * @brief Checks settings (settings_type::check()) and takes them over
     * @param settings The settings
     */
    void setSettings(const settings_type &settings) {
        settings.check();
        settings_ = settings;
    }

    /**
     * @brief Retrieves the most recent convergence error estimate (valid only if one was requested).
     */
    GHesseErrorResult getLastErrorEstimate() const;

protected:
    /***************************************************************************/
    // Virtual or overridden protected functions

private:
    /**
     * @brief Need-all algorithm: a missing or failed evaluation cannot be tolerated, so it submits
     * through courtier under full-success-or-fatal, a failed evaluation evaluated again up to
     * max_failed_retries times (a setting).
     *
     * @return The full-success-or-fatal submission policy
     */
    Gem::Courtier::GSubmissionPolicy getSubmissionPolicy_() const override {
        auto policy = Gem::Courtier::GSubmissionPolicy::full_success_or_fatal();
        policy.max_failed_retries = settings_.max_failed_retries;
        return policy;
    }

protected:
    /**
     * @brief Adds local configuration options to a GParserBuilder object.
     */
    void addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) override;

    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceT base.

    /** @brief Resets the settings of this population to what was configured when the optimize()-call was issued */
    void resetToOptimizationStart_() override;

    /** @brief Does some preparatory work before the optimization starts */
    void init() override;
    /** @brief Builds the run state of a new run: starting points, children, conjugate-gradient memory */
    void initRunState_() override;
    /** @brief Does any necessary finalization work */
    void finalize() override;

    /** @brief Rebuilds the difference-quotient children of the starting points that moved */
    void updateChildParameters();

    /** @brief Performs a gradient step for every starting point (driver; see the phase helpers below) */
    void updateParentIndividuals();

    /** @brief Installs any missing conjugate-gradient / L-BFGS scratch blocks on a central slot's store */
    void ensureGradientScratch_(Genome::GAuxiliaryStore &cg_scratch) const;

    /**
     * @brief Computes the normalised finite-difference (proxy) gradient of one starting point
     */
    std::vector<double>
    computeProxyGradient_(std::size_t starting_point, double parent_fitness) const;

    /**
     * @brief Builds the L-BFGS quasi-Newton direction -H_k g_k, updating the curvature history
     */
    std::vector<double> lbfgsDirection_(
        Genome::GAuxiliaryStore &cg_scratch,
        const std::vector<double> &parm_vec,
        const std::vector<double> &gradient,
        bool history_valid,
        bool periodic_restart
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
    std::tuple<double, double> cycleLogic_() override;
    /** @brief Triggers fitness calculation of a number of individuals */
    void evaluatePopulation_() override;

    /**
     * @brief Retrieve a GPersonalityTraits object belonging to this algorithm.
     */
    std::shared_ptr<GPersonalityTraits> getPersonalityTraits_() const override;

    /**
     * @brief The evaluations of the next iteration, an upper bound: the population and, after the
     * first iteration, the largest line search of every starting point
     * @return An upper bound of the evaluations of the next iteration
     */
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override;
    /** @brief Determines the sizes of the population and does some error checks */
    void adjustPopulation_() override;

    /** @brief Recomputes the dimensionless adjusted_finite_step_ (settings_.finite_step/1000) */
    void updateDerivedQuantities();
    /** @brief (Re-)initialises the per-starting-point conjugate-gradient state */
    void resetCGState();
    /**
     * @brief Evaluates a batch of trial parameter vectors (line-search probes) as clones of the
     * given starting point, submitted through the same consumer the algorithm uses, and returns one
     * min-only fitness per probe.
     */
    std::vector<double>
    evaluateProbes(std::size_t starting_point, std::vector<std::vector<double>> const &points);

    /***************************************************************************/
    // Data

    std::size_t n_fp_parms_first_ =
        0; ///< The amount of active floating point values per individual

    /// transient: the most recent error estimate, a result of the run for the caller
    GHesseErrorResult last_error_estimate_;

    /**
     * transient: the dimensionless difference-quotient step (settings_.finite_step/1000, a fraction of the
     * normalized parameter range), recomputed in init(). Uniform across parameters, since the
     * step is taken in the normalized internal coordinate, so no per-parameter boundary vectors.
     */
    double adjusted_finite_step_ = 0.;

    // The per-starting-point conjugate-gradient memory (g_{k-1} / d_{k-1} / history-valid flag)
    // lives on the OA scratch of each starting point's central individual slot, as POD blocks keyed
    // AUXKEY_CGD_PREV_GRADIENT / _PREV_DIRECTION / _HISTORY_VALID (see GConjugateGradientDescent.cpp).
    // It remains transient (recomputed during optimization, neither serialized nor restored).

    /** @brief Checks the settings (settings_type::check()) */
    void checkSettings_() const override {
        settings_.check();
    }

    settings_type settings_; ///< The settings of this algorithm
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
