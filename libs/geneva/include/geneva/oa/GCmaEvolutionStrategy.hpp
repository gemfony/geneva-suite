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
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "geneva/oa/GActionCriterionT.hpp"
#include "geneva/oa/GHaltCriterionT.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"
#include "geneva/oa/GSearchDistributionAlgorithm.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief The settings of the CMA evolution strategy: those of every algorithm with a search
 * distribution. The number of parents is no setting: it follows from lambda, as do all rates.
 */
struct GCmaEvolutionStrategySettings : GSearchDistributionSettings {
    /**
     * How often an offspring beyond a bound is drawn anew at most (0: never; see "Bounds" of
     * GCmaEvolutionStrategy). The default is the number of Biedrzycki 2020
     */
    std::size_t max_redraws = 100;

    /**
     * @brief The defaults. There is no limit on the iterations, neither on all of them nor on those without
     * improvement: the search learns for longer than the 20 of the other algorithms without a better value,
     * the iterations it needs grow with the number of parameters (thousands for 40), and it ends by itself
     * (see "The end of a search" below). Where evaluations are expensive, set max_evaluations or
     * max_duration
     */
    GCmaEvolutionStrategySettings() {
        max_iterations = 0;
        max_stall_iterations = 0;
    }

    /**
     * @brief The description of the settings: the base's, with what this algorithm says about one
     * @return A tuple of the entries
     */
    static auto keys() {
        using S = GCmaEvolutionStrategySettings;
        using Gem::Common::setting;
        return std::tuple_cat(
            Gem::Common::addToComment(
                GSearchDistributionSettings::keys(),
                "max_stall_iterations",
                "No limit is needed: the search ends by itself. It may learn for long without\n"
                "a better value, the longer the more parameters there are"
            ),
            std::make_tuple(setting(
                "max_redraws",
                &S::max_redraws,
                "0: never. How often an offspring beyond a bound is drawn anew at most. If none\n"
                "of the draws lies inside, it is evaluated on the bound, with a penalty. Drawing\n"
                "anew finds the better ones of many optima far more often. Take 0 if the optimum\n"
                "is expected in a corner, with most parameters on a bound: with up to about 10\n"
                "parameters the search then often needs a half to a tenth of the evaluations"
            ))
        );
    }

    /** @brief Refuses settings that do not fit (the base's check() first) */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GCmaEvolutionStrategySettings &) const = default;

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
 * @brief The CMA evolution strategy with the full covariance matrix: it learns how the parameters
 * depend on each other, for problems of up to MAX_PARAMETERS floating-point parameters.
 *
 * @details
 * The strategy samples its offspring from one normal distribution
 * \f$\mathcal{N}(\mathbf{m},\sigma^{2}\mathbf{C})\f$ and adapts the mean, the step size and the matrix
 * \f$\mathbf{C}\f$ from their ranking. On a function that is a parabola near its optimum, \f$\mathbf{C}\f$
 * approaches the inverse of the Hessian up to a factor, so that a narrow valley in any direction is
 * searched like a sphere. GSepCmaEvolutionStrategy holds the diagonal of the matrix alone: it learns
 * faster and costs less, but cannot follow a valley that is not parallel to an axis. All equation numbers
 * are those of version 2 of Hansen's tutorial.
 *
 * @par Sampling (eq. 38 to 40)
 * With the eigenvectors of \f$\mathbf{C}\f$ in the columns of \f$\mathbf{B}\f$ and the roots of its
 * eigenvalues in the diagonal matrix \f$\mathbf{D}\f$,
 * \f[
 *   \mathbf{z}_k\sim\mathcal{N}(\mathbf{0},\mathbf{I}),\quad \mathbf{y}_k=\mathbf{B}\mathbf{D}\mathbf{z}_k,
 *   \quad \mathbf{x}_k=\mathbf{m}+\sigma\mathbf{y}_k,\quad k=1,\dots,\lambda.
 * \f]
 * The samples are independent, not in mirrored pairs as those of sepcma: the two of a pair have the same
 * \f$\mathbf{y}\mathbf{y}^T\f$, so that the negative weight of the worse one would take back what the
 * better one adds to \f$\mathbf{C}\f$.
 *
 * @par Update of the matrix (eq. 45 to 47)
 * \f[
 *   \mathbf{C}\leftarrow\bigl(1+c_1\delta(h_\sigma)-c_1-c_\mu\textstyle\sum_j w_j\bigr)\mathbf{C}
 *     +c_1\mathbf{p}_c\mathbf{p}_c^T+c_\mu\sum_{i=1}^{\lambda}w_i^\circ\,\mathbf{y}_{i:\lambda}\mathbf{y}_{i:\lambda}^T,
 *   \qquad w_i^\circ=w_i\cdot\begin{cases}1&w_i\ge 0\\
 *     n/\lVert\mathbf{C}^{-1/2}\mathbf{y}_{i:\lambda}\rVert^2&w_i<0\end{cases}
 * \f]
 * The weights of the worse half of the offspring are negative: \f$\mathbf{C}\f$ shrinks along steps that led
 * to bad points. Their sum is bounded (eq. 50 to 53) such that \f$\mathbf{C}\f$ stays positive definite.
 *
 * @par Rates (table 1, eq. 56 to 58)
 * \f[
 *   c_c=\frac{4+\mu_{\mathrm{eff}}/n}{n+4+2\mu_{\mathrm{eff}}/n},\quad
 *   c_1=\frac{2}{(n+1.3)^2+\mu_{\mathrm{eff}}},\quad
 *   c_\mu=\min\Bigl(1-c_1,\;2\,\frac{1/4+\mu_{\mathrm{eff}}+1/\mu_{\mathrm{eff}}-2}
 *     {(n+2)^2+\mu_{\mathrm{eff}}}\Bigr).
 * \f]
 * They hold for a large population as well: \f$c_1+c_\mu\le 1\f$ for every \f$\mu_{\mathrm{eff}}\f$.
 *
 * @par Decomposition
 * \f$\mathbf{B}\f$ and \f$\mathbf{D}\f$ are computed anew every
 * \f$\max(1,\lfloor 1/(10n(c_1+c_\mu))\rfloor)\f$ iterations (section B.2), with a large population in each.
 * An iteration costs \f$O(\lambda n^2)\f$ operations and a decomposition \f$O(n^3)\f$.
 *
 * @par The end of a search (section B.3)
 * Besides the halt criteria of every algorithm the run ends when a step has become too small to change the
 * mean in the type of a parameter, along one coordinate (NoEffectCoord) or along a principal axis
 * (NoEffectAxis), when all widths of the distribution have fallen below \f$10^{-12}\f$ of the initial one
 * (TolX; near the middle of a range, where a coordinate is 0, a step always changes it), when the condition number of \f$\mathbf{C}\f$ exceeds \f$10^{14}\f$ (ConditionCov), and when
 * the best values of the last \f$10+\lceil 30n/\lambda\rceil\f$ iterations are all the same
 * (EqualFunValues), or when the medians of the best and of the median values have not improved over the last
 * fifth of the iterations, at least \f$120+30n/\lambda\f$ and at most 20000 (Stagnation). A growth
 * of the step size by \f$10^4\f$ (TolXUp) is no reason: a search with a start width a
 * million times too small finds its width by itself. lastHalt() says which
 * of them holds; each is a class of its own (GNoEffectCoord, GNoEffectAxis, GTolX, GConditionCov,
 * GEqualFunValues, GStagnation), of which a program can combine an object with other criteria. If
 * min_iterations or min_duration keeps the run going, the search goes on from the last matrix that
 * was positive definite.
 *
 * @par Bounds
 * A sample with a coordinate beyond a bound is drawn anew as a whole, \f$\mathbf{z}_k\f$ included, at most
 * max_redraws times (100; Biedrzycki 2020). The samples are then those of the distribution within the bounds, and the update takes
 * no step whose value belongs to another point. Coordinates without bounds are not asked.
 *
 * If the last draw lies outside as well, its individual is evaluated at the point of the range closest to it, on
 * the bound, but the update takes the draw as it is. In the ranking alone a penalty is added to its value,
 * \f$\frac{1}{n}\sum_i\gamma_i\,(x_i^{\mathrm{feas}}-x_i)^2\f$ (Hansen et al. 2009, eq. 12). The weights
 * \f$\gamma_i\f$ are 0 until the mean leaves the range; they then follow the spread of the values (addendum of
 * 2011). The mean may lie beyond a bound. Biedrzycki's study moves such a draw to the bound without a penalty; the
 * penalty is a deviation of this class.
 *
 * Whether a draw inside is found depends on the number of parameters, since the share of such draws is about the
 * product of the shares of the coordinates. In the first ten iterations, with the shipped initial width, 100 new
 * draws suffice for nearly every sample of 10 parameters and for hardly any of 40. Later they suffice as soon as the
 * distribution has become narrow beside the range. New draws that do not help cost time, no evaluations: about a
 * microsecond for each parameter and sample.
 *
 * An optimum in a corner of the range is the price: few draws lie inside there, and the steps have to shrink
 * first. On a slope in 10 parameters the search takes two to three times the evaluations it takes with the penalty
 * alone, with 500 offspring about eleven times, and with 5 parameters more. With max_redraws = 0 the penalty alone
 * treats the bounds: every draw beyond all bounds of a corner is evaluated in the corner itself. Where evaluations
 * are expensive and most parameters are expected on a bound, that is the better choice.
 *
 * Where many parameters end on their bounds and do not depend on each other, sepcma needs far fewer evaluations.
 *
 * The start individual is treated as in GSepCmaEvolutionStrategy.
 * Parameters of other types than double and float stay as they are.
 *
 * With several fitness criteria the first one alone is used (a warning says so).
 *
 * @note Written from the cited publications alone; no existing implementation was consulted.
 *
 * @par References
 * - N. Hansen, A. Ostermeier, "Completely Derandomized Self-Adaptation in Evolution Strategies",
 *   Evolutionary Computation 9(2):159-195, 2001.
 * - N. Hansen, "The CMA Evolution Strategy: A Tutorial", arXiv:1604.00772v2, 2023.
 * - N. Hansen, A. S. P. Niederberger, L. Guzzella, P. Koumoutsakos, "A Method for Handling Uncertainty in
 *   Evolutionary Optimization with an Application to Feedback Control of Combustion", IEEE Transactions on
 *   Evolutionary Computation 13(1):180-197, 2009, with the author's errata and addenda of 2011 (the penalty).
 * - R. Biedrzycki, "Handling bound constraints in CMA-ES: An experimental study", Swarm and Evolutionary
 *   Computation 52, 100627, 2020 (drawing anew).
 */
class GCmaEvolutionStrategy // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOptimizationAlgorithmT<GCmaEvolutionStrategy, GSearchDistributionAlgorithm> {
public:
    // Identifiers consumed by the GOptimizationAlgorithmT scaffold.
    static constexpr std::string_view class_name = "GCmaEvolutionStrategy";
    static constexpr std::string_view oa_algorithm_name =
        "CMA Evolution Strategy (full matrix, up to 200 parameters)";
    static constexpr std::string_view oa_mnemonic = "cmaes";
    /**
     * @brief The personality traits getPersonalityTraits_() hands out, the per-individual scratch
     * of this algorithm.
     */
    using personality_traits_type = GPositionPersonalityTraits;

    /**
     * The floating-point parameters at most; a run with more is refused. The decomposition of the matrix
     * takes about a tenth of a second for as many, and its time grows with their third power
     */
    static constexpr std::size_t MAX_PARAMETERS = 200;

private:
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    // The test-access point: the unit tests check the rates and weights for many sizes; no public function
    // shows them.
    friend struct GCmaEvolutionStrategyTestAccess;

    /** @brief Single declaration of this class's local data members (drives serialize/load/compare). */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("settings_", self.settings_),
            Gem::Common::makeMember("C_", self.c_),
            Gem::Common::makeMember("gamma_", self.gamma_),
            Gem::Common::makeMember("value_spreads_", self.value_spreads_)
        );
    }
    ///////////////////////////////////////////////////////////////////////

public:
    class GNoEffectCoord;
    class GNoEffectAxis;
    class GConditionCov;

    /** @brief The default constructor */
    GCmaEvolutionStrategy();
    GCmaEvolutionStrategy(const GCmaEvolutionStrategy &) = default;
    ~GCmaEvolutionStrategy() override = default;

    /** @brief The settings struct of this algorithm */
    using settings_type = GCmaEvolutionStrategySettings;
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
     * @brief Changes this algorithm for the standard tests: the base's change and the initial sigma
     * @return Whether the algorithm was changed (always true)
     */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): it calls the base's
    bool modifyForTest();

protected:
    /***************************************************************************/
    // Virtual or overridden protected functions. load_() and compare_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base.

    /** @brief Resets the settings of this population to what was configured when optimize() was issued */
    void resetToOptimizationStart_() override;
    /** @brief Checks that the matrix fits the genome and decomposes it, besides the work of the base */
    void init() override;
    /** @brief Builds the run state of a new run: that of the base and the unit matrix */
    void initRunState_() override;

private:
    /***************************************************************************/
    // What the base asks

    /** @brief The weights of all lambda ranks before their normalization @return The weights */
    [[nodiscard]] std::vector<double> rawWeights_() const override;
    /** @brief Sets the rates of the matrix, the negative weights and the interval of the decompositions */
    void setCovarianceRates_() override;
    /** @brief The step B D z @return The step */
    [[nodiscard]] std::vector<double> spread_(const std::vector<double> &z) const override;
    /** @brief Coordinate j of B D z @return The coordinate, by n operations instead of n^2 */
    [[nodiscard]] double spreadAt_(const std::vector<double> &z, std::size_t j) const override;
    /** @brief B D^-1 B^T y @return A vector as long as the draw the step comes from */
    [[nodiscard]] std::vector<double> whiten_(const std::vector<double> &y) const override;
    /** @brief The penalties of the samples beyond a bound; adapts their weights first */
    [[nodiscard]] std::vector<double> penalties_() override;
    /** @brief The variance of coordinate j @param j The coordinate @return c_[j][j] */
    [[nodiscard]] double variance_(std::size_t j) const override {
        return c_[j][j];
    }
    /** @brief The median of the spreads of the values in the last iterations, this one included */
    std::optional<double> medianSpread();
    /** @brief Adapts the weights of the penalties to the values and to where the mean lies */
    void adaptPenaltyWeights();
    /** @brief The update takes the samples as they were drawn (see "Bounds" above) @return true */
    [[nodiscard]] bool learnsFromDraws_() const override {
        return true;
    }
    /** @brief The setting max_redraws @return It */
    [[nodiscard]] std::size_t maxRedraws_() const override {
        return settings_.max_redraws;
    }
    /** @brief The rank-one and rank-mu update of the matrix */
    void learnCovariance_(const std::vector<std::vector<double>> &steps, double delta_h) override;

    /**
     * @brief Computes the principal axes and the widths along them from the matrix
     * @return Whether the matrix is positive definite; if not, the axes and widths stay as they were
     */
    bool decompose();
    /** @brief Decomposes the matrix after an update and keeps the distribution within the numbers */
    void renewAxes();
    /** @brief Goes back to the matrix that was decomposed last */
    void restoreMatrix();
    /** @brief Whether a step changes a coordinate of the mean in its type */
    [[nodiscard]] bool movesMean(std::size_t j, double step) const;

    /***************************************************************************/
    std::vector<std::vector<double>> c_; ///< The covariance matrix, symmetric to the last digit

    std::vector<double> gamma_; ///< The weights of the penalties, 0 until the mean leaves the range
    /// The spreads of the values in the last iterations, each in units of the variance of the samples
    std::vector<double> value_spreads_;

    /// transient: the eigenvectors of the matrix (columns of B, here rows), computed by decompose()
    std::vector<std::vector<double>> axes_;
    std::vector<double> widths_; ///< transient: the roots of its eigenvalues (D), by decompose()
    std::size_t decomposition_interval_ = 1; ///< transient: from the rates, setCovarianceRates_()
    std::size_t n_updates_ = 0; ///< transient: the updates of the matrix since it was decomposed

    settings_type settings_; ///< The settings of this algorithm
};

/******************************************************************************/
/**
 * NoEffectCoord of the tutorial: a step of 0.2 standard deviations changes a coordinate of the mean
 * no more, in the type of its parameter ("no_effect_coord", STANDSTILL)
 */
class GCmaEvolutionStrategy::GNoEffectCoord final
  : public GActionCriterionT<GNoEffectCoord, GHaltCriterionT<GCmaEvolutionStrategy>> {
public:
    /** @brief The constructor @param action What ends */
    explicit GNoEffectCoord(HaltAction action = HaltAction::END_ALGORITHM)
      : GActionCriterionT(action, "no_effect_coord", HaltKind::STANDSTILL) { /* nothing */
    }

private:
    [[nodiscard]] std::optional<Halt>
    checkAlgorithm_(GCmaEvolutionStrategy const &cma, HaltContext const &now) override;
};

/******************************************************************************/
/**
 * NoEffectAxis of the tutorial: a step of 0.1 standard deviations along a principal axis, another
 * one in each iteration, changes no coordinate of the mean ("no_effect_axis", STANDSTILL)
 */
class GCmaEvolutionStrategy::GNoEffectAxis final
  : public GActionCriterionT<GNoEffectAxis, GHaltCriterionT<GCmaEvolutionStrategy>> {
public:
    /** @brief The constructor @param action What ends */
    explicit GNoEffectAxis(HaltAction action = HaltAction::END_ALGORITHM)
      : GActionCriterionT(action, "no_effect_axis", HaltKind::STANDSTILL) { /* nothing */
    }

private:
    [[nodiscard]] std::optional<Halt>
    checkAlgorithm_(GCmaEvolutionStrategy const &cma, HaltContext const &now) override;
};

/******************************************************************************/
/**
 * ConditionCov of the tutorial: the condition number of the covariance matrix exceeds 1e14
 * ("condition_cov", STANDSTILL)
 */
class GCmaEvolutionStrategy::GConditionCov final
  : public GActionCriterionT<GConditionCov, GHaltCriterionT<GCmaEvolutionStrategy>> {
public:
    /** @brief The constructor @param action What ends */
    explicit GConditionCov(HaltAction action = HaltAction::END_ALGORITHM)
      : GActionCriterionT(action, "condition_cov", HaltKind::STANDSTILL) { /* nothing */
    }

private:
    [[nodiscard]] std::optional<Halt>
    checkAlgorithm_(GCmaEvolutionStrategy const &cma, HaltContext const &now) override;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
