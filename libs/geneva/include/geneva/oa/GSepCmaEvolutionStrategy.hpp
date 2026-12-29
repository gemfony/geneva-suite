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
#include <cstddef>
#include <string_view>
#include <tuple>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief The settings of the separable CMA evolution strategy: the base's, the numbers of offspring
 * and parents, the covariance adaptation, the selection and the initial step size.
 */
struct GSepCmaEvolutionStrategySettings : GOptimizationAlgorithmSettings {
    /// The number of offspring per generation, at least 4 (0: the textbook default 4 + floor(3 ln n))
    std::size_t lambda = 0;
    std::size_t mu = 0;           ///< The number of selected parents, at most lambda (0: lambda/2)
    bool use_diagonal_cma = true; ///< Whether to run the diagonal covariance update
    double initial_sigma = 0.3;   ///< The initial global step size, a fraction of the range (> 0)

    /**
     * How slow, missing and failed evaluations are treated (the all-values preset: the algorithm
     * takes no late results, so it waits for every one)
     */
    Gem::Courtier::GSubmissionPolicy submission = Gem::Courtier::GSubmissionPolicy::allValues();

    /**
     * @brief The description of the settings: the base's and this struct's
     * @return A tuple of the entries
     */
    static auto keys() {
        using S = GSepCmaEvolutionStrategySettings;
        using Gem::Common::setting;
        return std::tuple_cat(
            GOptimizationAlgorithmSettings::keys(),
            std::make_tuple(
                setting(
                    "lambda",
                    &S::lambda,
                    "0: the textbook default 4 + floor(3*ln(n)). The number of offspring\n"
                    "sampled per generation (lambda), at least 4"
                ),
                setting(
                    "mu",
                    &S::mu,
                    "0: lambda/2. The number of selected parents (mu), at most lambda"
                ),
                setting(
                    "use_diagonal_cma",
                    &S::use_diagonal_cma,
                    "Whether to run the separable (diagonal) covariance adaptation.\n"
                    "If false, the algorithm is a pure CSA-ES (step-size control only)."
                ),
                setting(
                    "initial_sigma",
                    &S::initial_sigma,
                    "The initial global step size sigma, as a fraction of the parameter range."
                ),
                Gem::Common::settingBlock("submission", &S::submission)
            )
        );
    }

    /** @brief Refuses settings that do not fit (the base's check() first) */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GSepCmaEvolutionStrategySettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief A from-scratch, high-dimensional derandomized evolution strategy: separable CMA-ES with
 * cumulative step-size adaptation (CSA), usable at \f$ n \gtrsim 10^4 \f$ parameters thanks to an
 * \f$ O(n) \f$ per-generation cost.
 *
 * @details
 * Unlike the classic \f$(\mu,\lambda)\f$ self-adaptive ES (GEvolutionaryAlgorithm), which mutates a
 * @e per-individual step size, this strategy maintains a single multivariate-normal search distribution
 * \f$ \mathcal{N}\!\bigl(\mathbf{m},\,\sigma^{2}\mathbf{C}\bigr) \f$ inside the algorithm object and
 * adapts its moments from the ranked offspring. The state is
 * \f[
 *   \mathbf{m}\in\mathbb{R}^{n},\quad \sigma>0,\quad
 *   \mathbf{C}=\operatorname{diag}(c_{1},\dots,c_{n}),\quad
 *   \mathbf{p}_{\sigma}\in\mathbb{R}^{n},\quad \mathbf{p}_{c}\in\mathbb{R}^{n},
 * \f]
 * i.e. the mean, a global step size, a @e diagonal covariance (the separable simplification, giving
 * \f$O(n)\f$ storage/time instead of the \f$O(n^{2})\f$ of full CMA-ES), and two evolution paths.
 *
 * @par Sampling and recombination
 * Each generation draws \f$\lambda\f$ offspring (\f$\odot\f$ is the element-wise product) using
 * @b mirrored @b sampling (Brockhoff et al. 2010; with weighted recombination Auger et al. 2011) —
 * antithetic pairs that share one Gaussian draw,
 * \f[
 *   \mathbf{x}_{2k-1}=\mathbf{m}+\sigma\,\sqrt{\mathbf{C}}\odot\mathbf{z}_{k},\qquad
 *   \mathbf{x}_{2k}=\mathbf{m}-\sigma\,\sqrt{\mathbf{C}}\odot\mathbf{z}_{k},\qquad
 *   \mathbf{z}_{k}\sim\mathcal{N}(\mathbf{0},\mathbf{I}),
 * \f]
 * Every pair is mirrored and no pairwise selection is applied (Auger et al. select at most one
 * member of a pair, against a bias of the step size). On the sphere and on an ellipsoid the
 * mirrored pairs converge faster than independent draws, and the step follows the distance to the
 * optimum. It then
 * evaluates them through the single process consumer (transport-agnostic, mirroring the stock EA's
 * submission path), ranks them, and recombines the best \f$\mu\f$ with positive logarithmic weights
 * \f[
 *   w_{i}=\frac{w_{i}'}{\sum_{j=1}^{\mu}w_{j}'},\qquad
 *   w_{i}'=\ln\!\Bigl(\mu+\tfrac{1}{2}\Bigr)-\ln i,\qquad
 *   \mu_{\mathrm{eff}}=\Bigl(\textstyle\sum_{i=1}^{\mu}w_{i}^{2}\Bigr)^{-1}.
 * \f]
 * With the sorted, normalised steps \f$\mathbf{y}_{i}=(\mathbf{x}_{i:\lambda}-\mathbf{m})/\sigma\f$ and
 * \f$\langle\mathbf{y}\rangle_{w}=\sum_{i=1}^{\mu}w_{i}\mathbf{y}_{i}\f$, the mean moves as
 * \f$ \mathbf{m}\leftarrow\mathbf{m}+\sigma\,\langle\mathbf{y}\rangle_{w} \f$.
 *
 * @par The start individual
 * The start individual is the first mean. The first iteration of a run evaluates it beside the
 * \f$\lambda\f$ offspring, in the same submission; one that arrives evaluated keeps its result. It counts
 * for the archives of the best individuals, the best fitness, the stall counter and the quality
 * threshold, but takes no part in the ranking and the update, so that the search is the published one.
 * The population has \f$\lambda+1\f$ members in that iteration. If its evaluation fails, the run goes on
 * with the offspring.
 *
 * @par Step-size control (CSA)
 * \f[
 *   \mathbf{p}_{\sigma}\leftarrow(1-c_{\sigma})\,\mathbf{p}_{\sigma}
 *     +\sqrt{c_{\sigma}(2-c_{\sigma})\,\mu_{\mathrm{eff}}}\;
 *     \mathbf{C}^{-1/2}\langle\mathbf{y}\rangle_{w},\qquad
 *   \sigma\leftarrow\sigma\,\exp\!\Biggl(\frac{c_{\sigma}}{d_{\sigma}}
 *     \biggl(\frac{\lVert\mathbf{p}_{\sigma}\rVert}{\chi_{n}}-1\biggr)\Biggr),
 * \f]
 * where \f$\chi_{n}=\mathbb{E}\lVert\mathcal{N}(\mathbf{0},\mathbf{I})\rVert
 * \approx\sqrt{n}\,\bigl(1-\tfrac{1}{4n}+\tfrac{1}{21n^{2}}\bigr)\f$ and \f$\mathbf{C}^{-1/2}\f$ is
 * element-wise on the diagonal.
 *
 * @par Limits of the numbers
 * Only the standard deviations \f$\sigma\sqrt{c_j}\f$ say where samples fall. After each update
 * \f$\sigma\f$ and \f$\mathbf{C}\f$ (and \f$\mathbf{p}_c\f$ with them) are scaled so that the largest
 * \f$c_j\f$ is 1; the distribution stays the same, and neither of the two can overflow while the other
 * shrinks. No standard deviation falls below the rounding error of its mean value in the type of the
 * parameter: a coordinate whose samples all equal the mean would never move again, and as a step of 0 in
 * \f$\mathbf{p}_{\sigma}\f$ it would shrink \f$\sigma\f$ for ever. Hansen's tutorial ends a run in that
 * state (criterion NoEffectCoord); here a search that has converged goes on in steps of the last digits
 * until a halt criterion of the run ends it. With @c use_diagonal_cma = @c false there is one width for
 * all coordinates and no such limit: \f$\sigma\f$ goes on shrinking and the search stands still. A sample
 * of a parameter without bounds that would lie beyond what its type holds is held shortly before the end.
 *
 * @par Covariance update (rank-1 + optional rank-\f$\mu\f$, diagonal)
 * With the Heaviside stall switch \f$h_{\sigma}\f$ on \f$\lVert\mathbf{p}_{\sigma}\rVert\f$,
 * \f[
 *   \mathbf{p}_{c}\leftarrow(1-c_{c})\,\mathbf{p}_{c}
 *     +h_{\sigma}\sqrt{c_{c}(2-c_{c})\,\mu_{\mathrm{eff}}}\;\langle\mathbf{y}\rangle_{w},
 *   \qquad
 *   c_{j}\leftarrow(1-c_{1}-c_{\mu})\,c_{j}
 *     +c_{1}\,p_{c,j}^{2}
 *     +c_{\mu}\sum_{i=1}^{\mu}w_{i}\,y_{i,j}^{2},\quad j=1,\dots,n.
 * \f]
 * Setting @c use_diagonal_cma = @c false disables this block, leaving a pure CSA-ES (covariance level 0).
 *
 * @par Dimension-scaled constants (the property the stock self-adaptive EA lacks)
 * \f[
 *   \lambda=4+\lfloor 3\ln n\rfloor,\quad \mu=\lfloor\lambda/2\rfloor,\quad
 *   c_{\sigma}=\frac{\mu_{\mathrm{eff}}+2}{n+\mu_{\mathrm{eff}}+5},\quad
 *   d_{\sigma}=1+2\max\!\Bigl(0,\sqrt{\tfrac{\mu_{\mathrm{eff}}-1}{n+1}}-1\Bigr)+c_{\sigma},\quad
 *   c_{c}\sim\frac{4}{n}.
 * \f]
 * The rank-1 / rank-\f$\mu\f$ rates are the full-CMA values
 * \f$ c_{1}^{\text{full}}=\tfrac{2}{(n+1.3)^{2}+\mu_{\mathrm{eff}}} \f$,
 * \f$ c_{\mu}^{\text{full}}=\min\!\bigl(1-c_{1}^{\text{full}},\,
 * \tfrac{2(\mu_{\mathrm{eff}}-2+1/\mu_{\mathrm{eff}})}{(n+2)^{2}+\mu_{\mathrm{eff}}}\bigr) \f$
 * multiplied by the separable factor \f$\tfrac{n+2}{3}\f$ (Ros & Hansen 2008), which lets the diagonal
 * model adapt fast enough to be worthwhile at large \f$n\f$.
 *
 * With several fitness criteria the first one alone is used (a warning says so); for a front of trade-offs
 * take GEvolutionaryAlgorithm in one of its Pareto modes.
 *
 * @note Clean-room implementation: derived solely from the cited publications (the equations above), not
 * adapted from any existing CMA-ES codebase — keeping it free of copyleft entanglement with Geneva's
 * Apache-2.0 licence. Behaviour may be cross-checked black-box against a reference (e.g. pycma on BBOB),
 * but no third-party source was consulted.
 *
 * @par References
 * - N. Hansen, A. Ostermeier, "Completely Derandomized Self-Adaptation in Evolution Strategies",
 *   Evolutionary Computation 9(2):159-195, 2001.
 * - N. Hansen, "The CMA Evolution Strategy: A Tutorial", arXiv:1604.00772v1, 2016 (the constants
 *   except c_c, which is that of Ros & Hansen 2008).
 * - R. Ros, N. Hansen, "A Simple Modification in CMA-ES Achieving Linear Time and Space Complexity",
 *   Parallel Problem Solving from Nature (PPSN X), LNCS 5199:296-305, 2008.
 * - D. Brockhoff, A. Auger, N. Hansen, D. V. Arnold, T. Hohm, "Mirrored Sampling and Sequential
 *   Selection for Evolution Strategies", Parallel Problem Solving from Nature (PPSN XI), LNCS
 *   6238:11-21, 2010.
 * - A. Auger, D. Brockhoff, N. Hansen, "Mirrored Sampling in Evolution Strategies With Weighted
 *   Recombination", GECCO 2011, pp. 861-868.
 */
class GSepCmaEvolutionStrategy // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOptimizationAlgorithmT<GSepCmaEvolutionStrategy> {
public:
    // Identifiers consumed by the GOptimizationAlgorithmT scaffold.
    static constexpr std::string_view class_name = "GSepCmaEvolutionStrategy";
    static constexpr std::string_view oa_algorithm_name = "Separable CMA / CSA Evolution Strategy";
    static constexpr std::string_view oa_mnemonic = "sepcma";
    /**
     * @brief The personality traits getPersonalityTraits_() hands out, the per-individual scratch
     * of this algorithm.
     */
    using personality_traits_type = GPositionPersonalityTraits;

private:
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    // The test-access point: the unit tests pin the order of the ranking on a hand-made population
    // (GPopulationToolsTests.cpp); no public function ranks the offspring alone.
    friend struct GSepCmaEvolutionStrategyTestAccess;

    /** @brief Single declaration of this class's local data members (drives serialize/load/compare). */
    // The member list is written ONCE, in the static template helper below; the two localMembers_()
    // overloads are trivial forwarders. self_type is deduced as the (const) class type.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("settings_", self.settings_),
            Gem::Common::makeMember("sigma_", self.sigma_),
            Gem::Common::makeMember("m_", self.m_),
            Gem::Common::makeMember("C_", self.c_diag_),
            Gem::Common::makeMember("p_sigma_", self.p_sigma_),
            Gem::Common::makeMember("p_c_", self.p_c_)
        );
    }

    // serialize(), load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base (via GOptimizationAlgorithmT) from class_name and localMembers_().
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The default constructor */
    GSepCmaEvolutionStrategy();
    GSepCmaEvolutionStrategy(const GSepCmaEvolutionStrategy &) = default;
    ~GSepCmaEvolutionStrategy() override = default;

    /** @brief The settings struct of this algorithm */
    using settings_type = GSepCmaEvolutionStrategySettings;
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
     * @brief The current global step size sigma: after an update with the diagonal covariance, the
     * largest standard deviation of a coordinate @return sigma
     */
    double sigma() const;

    /**
     * @brief Changes this algorithm for the standard tests: the base's change, the initial sigma and the
     * diagonal-CMA switch. @return Whether the algorithm was changed (always true)
     */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): it calls the base's
    bool modifyForTest();

protected:
    /***************************************************************************/
    // Virtual or overridden protected functions

    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceT base.

    /** @brief Resets the settings of this population to what was configured when optimize() was issued */
    void resetToOptimizationStart_() override;

    /** @brief Does any necessary initialization work before the optimization cycle starts */
    void init() override;
    /** @brief Builds the run state of a new run: the distribution around the first individual */
    void initRunState_() override;
    /***************************************************************************/

private:
    /***************************************************************************/
    // Overloaded or virtual base functions. name_(), clone_(), getAlgorithmName_(),
    // getAlgorithmMnemonic_() are generated by the GOptimizationAlgorithmT scaffold.

    /** @brief The actual business logic performed during each iteration */
    Fitness cycleLogic_() override;
    /** @brief Submits the population to the one process consumer and waits for processed items */
    void evaluatePopulation_() override;

    /**
     * @brief The evaluations of the next iteration (exact)
     * @return The lambda offspring, and in the first iteration of a run the start, if it is due
     */
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override;

    /** @brief Sizes the population to lambda offspring (and derives n / constants) and does error checks */
    void adjustPopulation_() override;

    /***************************************************************************/
    // Algorithm-internal helpers

    /** @brief Determines the dimension n from the first individual */
    void determineDimension();
    /** @brief Derives lambda/mu/weights/constants once the dimension n is known */
    void setUpStrategyParameters();
    /** @brief Samples lambda offspring from the current distribution into the population */
    void sampleOffspring();
    /**
     * @brief Returns the indices of the lambda offspring sorted best-first for selection, the slots
     * whose evaluation failed (they hold copies, see repairSlots_()) last
     */
    std::vector<std::size_t> rankPopulation() const;
    /** @brief Performs the mean / sigma / C / path updates from the ranked offspring */
    void updateDistribution(const std::vector<std::size_t> &ranked);
    /**
     * @brief Scales sigma and C so that the largest variance is 1, and widens the coordinates that
     * are too narrow for the precision of their parameters
     */
    void rescaleDistribution();

    /***************************************************************************/
    // User-facing strategy parameters (configured by the user / factory)

    /// transient: the number of offspring per generation (from the setting lambda), adjustPopulation_()
    std::size_t lambda_ = 0;
    /// transient: the number of selected parents (from the setting mu), adjustPopulation_()
    std::size_t mu_ = 0;

    /***************************************************************************/
    // Internal distribution state (initialized at setup, evolves each cycle)

    /// transient: the number of floating point parameters, from the genome in adjustPopulation_()
    std::size_t n_ = 0;
    double sigma_ = 0.;           ///< The current global step size
    std::vector<double> m_;       ///< The distribution mean
    std::vector<double> c_diag_;  ///< The diagonal covariance (per-coordinate variance)
    std::vector<double> p_sigma_; ///< The conjugate evolution path (CSA)
    std::vector<double> p_c_;     ///< The anisotropic evolution path (rank-1)
    /// transient: how far from 0 a sample may lie, infinite with bounds; from the genome in init()
    std::vector<double> farthest_;

    /***************************************************************************/
    // Derived strategy constants, transient: setUpStrategyParameters() computes them from the
    // settings and the dimension at the start of every run, a resumed one included

    double mu_eff_ = 0.;          ///< transient: variance-effective selection mass
    double c_sigma_ = 0.;         ///< transient: CSA step-size cumulation rate
    double d_sigma_ = 0.;         ///< transient: CSA step-size damping
    double c_c_ = 0.;             ///< transient: cumulation rate for the rank-1 path
    double c_1_ = 0.;             ///< transient: rank-1 covariance learning rate
    double c_mu_ = 0.;            ///< transient: rank-mu covariance learning rate
    double chi_n_ = 0.;           ///< transient: expectation of ||N(0,I)||
    std::vector<double> weights_; ///< transient: positive recombination weights (length mu), sum 1

    /// transient: the outcome of the iteration's submission, which says whose slots were filled
    Gem::Courtier::GBatchOutcome outcome_;

    settings_type settings_; ///< The settings of this algorithm
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
