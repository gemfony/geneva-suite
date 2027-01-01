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
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GSettings.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/oa/GActionCriterionT.hpp"
#include "geneva/oa/GHaltCriterionT.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief The settings of every algorithm that samples from an adapted normal distribution: the base's,
 * the number of offspring, the initial step size and the submission
 */
struct GSearchDistributionSettings : GGrowingPopulationSettings {
    /// The number of offspring per generation, at least 4 (0: the textbook default 4 + floor(3 ln n))
    std::size_t lambda = 0;
    double initial_sigma = 0.3; ///< The initial global step size, a fraction of the range (> 0)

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
        using S = GSearchDistributionSettings;
        using Gem::Common::setting;
        return std::tuple_cat(
            GGrowingPopulationSettings::keys(),
            std::make_tuple(
                setting(
                    "lambda",
                    &S::lambda,
                    "0: the textbook default 4 + floor(3*ln(n)). The number of offspring\n"
                    "sampled per generation (lambda), at least 4. Where evaluations run in\n"
                    "parallel, take at least as many as can run at once"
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

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GSearchDistributionSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }

protected:
    /** @brief Refuses settings that do not fit; a derived struct's check() calls this one first */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief What the evolution strategies with an adapted covariance matrix have in common: they hold one
 * normal distribution \f$\mathcal{N}(\mathbf{m},\sigma^2\mathbf{C})\f$, sample all offspring of an
 * iteration from it, and move it towards the best of them.
 *
 * @details
 * This class holds the mean, the global step size \f$\sigma\f$ and the two evolution paths. It samples,
 * submits and ranks the offspring, evaluates the start individual beside them in the first iteration, moves
 * the mean, controls the step size (cumulative step-size adaptation) and updates the path of the rank-one
 * update, by the equations of N. Hansen, "The CMA Evolution Strategy: A Tutorial", arXiv:1604.00772.
 * A derived algorithm holds \f$\mathbf{C}\f$ and says what depends on its form: how a standard normal draw
 * becomes a step (spread_()) and back (whiten_()), how the matrix learns (learnCovariance_()) and
 * at which rates (setCovarianceRates_()), the weights before their normalization (rawWeights_()), and
 * whether the samples come in mirrored pairs (samplesInPairs_()).
 *
 * @par The end of a search (section B.3 of the tutorial)
 * Three halt criteria are ready for a derived algorithm, whose constructor registers those that
 * suit it (registerOwnHaltCriterion_()): GTolX, GEqualFunValues and GStagnation. The values they
 * compare are kept here and are part of a checkpoint.
 */
class GSearchDistributionAlgorithm // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::
        GReflectiveInterfaceBaseT<GSearchDistributionAlgorithm, GOptimizationAlgorithmBase> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief Single declaration of this class's local data members (drives serialize/load/compare). */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        // The settings are held by the most derived class (settings())
        return std::make_tuple(
            Gem::Common::makeMember("sigma_", self.sigma_),
            Gem::Common::makeMember("m_", self.m_),
            Gem::Common::makeMember("p_sigma_", self.p_sigma_),
            Gem::Common::makeMember("p_c_", self.p_c_),
            Gem::Common::makeMember("best_values_", self.best_values_),
            Gem::Common::makeMember("median_values_", self.median_values_)
        );
    }
    ///////////////////////////////////////////////////////////////////////

public:
    class GTolX;
    class GEqualFunValues;
    class GStagnation;

    /** @brief The class name, consumed by the GReflectiveInterfaceBaseT-generated name_()/compare token. */
    static constexpr std::string_view class_name = "GSearchDistributionAlgorithm";

    /** @brief The default constructor */
    GSearchDistributionAlgorithm();
    GSearchDistributionAlgorithm(const GSearchDistributionAlgorithm &) = default;
    ~GSearchDistributionAlgorithm() override = default;

    /**
     * @brief The settings of this algorithm; a change takes effect at the start of the next run,
     * which checks them @return The settings
     */
    [[nodiscard]] GSearchDistributionSettings &settings() override = 0;
    /** @brief The settings of this algorithm @return The settings */
    [[nodiscard]] const GSearchDistributionSettings &settings() const override = 0;

    /** @brief The current global step size sigma @return sigma */
    [[nodiscard]] double sigma() const;

protected:
    /***************************************************************************/
    // What a derived algorithm says

    /**
     * @brief The recombination weights before their normalization, by rank, best first and falling, for
     * the current lambda_ and n_. The positive ones are the parents' (mu_ of them) and are then scaled to
     * the sum 1; ranks beyond the last weight have none
     * @return The weights
     */
    [[nodiscard]] virtual std::vector<double> rawWeights_() const = 0;
    /**
     * @brief Sets c_c_ and c_mu_ and adjusts c_1_, which holds the rate for a full matrix, and the weights
     * that are not positive. Called when the other constants are known
     */
    virtual void setCovarianceRates_() = 0;
    /**
     * @brief What is added to the value of an offspring in the ranking, for each of them (empty: nothing).
     * Called once in every iteration that updates the distribution, before the update
     */
    [[nodiscard]] virtual std::vector<double> penalties_() {
        return {};
    }
    /** @brief Whether every second sample mirrors the one before it at the mean @return Whether it does */
    [[nodiscard]] virtual bool samplesInPairs_() const {
        return false;
    }
    /** @brief A step of the distribution, C^(1/2) z @param z A standard normal draw @return The step */
    [[nodiscard]] virtual std::vector<double> spread_(const std::vector<double> &z) const = 0;
    /**
     * @brief Coordinate j of spread_(z), for a draw of which a few coordinates may be enough
     * @param z A standard normal draw @param j The coordinate @return The coordinate of the step
     */
    [[nodiscard]] virtual double spreadAt_(const std::vector<double> &z, std::size_t j) const {
        return spread_(z)[j];
    }
    /** @brief The inverse of spread_() but for a rotation, C^(-1/2) y @param y A step @return It */
    [[nodiscard]] virtual std::vector<double> whiten_(const std::vector<double> &y) const = 0;
    /**
     * @brief The variance of coordinate j, an entry of the diagonal of C
     * @param j It
     * @return The variance
     */
    [[nodiscard]] virtual double variance_(std::size_t j) const = 0;
    /**
     * @brief Whether the update takes the samples as they were drawn, also beyond a bound, instead of the
     * values the individuals hold, which a bound folds back into the range. A sample beyond a bound is
     * then drawn anew, at most maxRedraws_() times, and its individual stands at the bound if that does not
     * help @return Whether it does
     */
    [[nodiscard]] virtual bool learnsFromDraws_() const {
        return false;
    }
    /**
     * @brief How often a sample beyond a bound is drawn anew at most, for an algorithm that learns from the
     * draws @return The number, by default 0: never
     */
    [[nodiscard]] virtual std::size_t maxRedraws_() const {
        return 0;
    }
    /**
     * @brief Updates C from the steps of an iteration and the path p_c_, which has taken its own
     * @param steps The steps (x - m) / sigma by rank, one for each weight; fewer if evaluations failed
     * @param delta_h What makes up for the variance a stalled path does not add (0 if it is not stalled)
     */
    virtual void
    learnCovariance_(const std::vector<std::vector<double>> &steps, double delta_h) = 0;

    /***************************************************************************/
    // Virtual or overridden protected functions

    /** @brief Resets the settings of this population to what was configured when optimize() was issued */
    void resetToOptimizationStart_() override;
    /** @brief Does any necessary initialization work before the optimization cycle starts */
    void init() override;
    /** @brief Builds the run state of a new run: the distribution around the first individual */
    void initRunState_() override;
    /** @brief Sizes the population to lambda offspring (and derives n / constants) and does error checks */
    void adjustPopulation_() override;

    /***************************************************************************/
    // Algorithm-internal helpers

    /** @brief Derives lambda, mu, the weights and the constants once the dimension n is known */
    void setUpStrategyParameters();
    /**
     * @brief Returns the indices of the lambda offspring sorted best-first for selection, the slots
     * whose evaluation failed (they hold copies, see repairSlots_()) last
     */
    [[nodiscard]] std::vector<std::size_t> rankPopulation();
    /** @brief Performs the mean / sigma / C / path updates from the ranked offspring */
    void updateDistribution(const std::vector<std::size_t> &ranked);
    /**
     * @brief Sets sigma and scales the path p_c_, which is measured in it, so that the two mean what they did.
     * For a derived algorithm that takes a factor out of C, so that sigma and C do not drift apart
     */
    void setStepSize_(double sigma);
    /** @brief The rounding error of coordinate j of the mean in its type; narrower samples all equal the mean */
    [[nodiscard]] double leastWidth_(std::size_t j) const;
    /** @brief Whether the parameter at position j is a double, else a float @return Whether it is */
    [[nodiscard]] bool isDouble_(std::size_t j) const;
    /** @brief Whether a slot of the outcome holds a copy instead of the sample whose evaluation failed */
    [[nodiscard]] bool isFilled_(std::size_t slot) const;
    /**
     * @brief The min-only transformed values of this iteration's samples, without penalties
     * @return The values, sorted; an invalid candidate has none, and a copy in the slot of a failed
     * evaluation is no sample
     */
    [[nodiscard]] std::vector<double> sampleValues_() const;
    /**
     * @brief The value below which a share of the numbers lies
     * @param v They, sorted, at least one
     * @param share It
     */
    [[nodiscard]] static double quantile_(std::vector<double> const &v, double share);
    /** @brief The value of coordinate j moved to the bound it lies beyond, if there is one */
    [[nodiscard]] double withinBounds_(std::size_t j, double value) const;
    /** @brief A value of coordinate j as the type of its parameter holds it @return The value */
    [[nodiscard]] double asStored_(std::size_t j, double value) const;

    /***************************************************************************/
    // The distribution, initialized at the start of a run, evolves each cycle

    double sigma_ = 0.;           ///< The current global step size
    std::vector<double> m_;       ///< The distribution mean
    std::vector<double> p_sigma_; ///< The conjugate evolution path (CSA)
    std::vector<double> p_c_;     ///< The anisotropic evolution path (rank-1)

    /***************************************************************************/
    // Derived sizes and strategy constants, transient: computed from the settings and the dimension
    // at the start of every run, a resumed one included

    std::size_t n_ = 0; ///< transient: the number of floating point parameters, from the genome
    std::size_t lambda_ = 0; ///< transient: the number of offspring per generation
    std::size_t mu_ = 0;     ///< transient: the number of selected parents
    double mu_eff_ = 0.;     ///< transient: variance-effective selection mass
    double c_sigma_ = 0.;    ///< transient: CSA step-size cumulation rate
    double d_sigma_ = 0.;    ///< transient: CSA step-size damping
    double c_c_ = 0.;        ///< transient: cumulation rate for the rank-1 path
    double c_1_ = 0.;        ///< transient: rank-1 covariance learning rate
    double c_mu_ = 0.;       ///< transient: rank-mu covariance learning rate
    double chi_n_ = 0.;      ///< transient: expectation of ||N(0,I)||
    /// transient: the recombination weights by rank, the mu positive ones with the sum 1
    std::vector<double> weights_;

    /// transient: the outcome of the iteration's submission, which says whose slots were filled
    Gem::Courtier::GBatchOutcome outcome_;
    /// transient: the samples of the iteration as they were drawn, by slot (only with learnsFromDraws_())
    std::vector<std::vector<double>> drawn_;

private:
    /***************************************************************************/
    /** @brief The actual business logic performed during each iteration */
    Fitness cycleLogic_() override;
    /** @brief Submits the population to the one process consumer and waits for processed items */
    void evaluatePopulation_() override;
    /**
     * @brief The evaluations of the next iteration (exact)
     * @return The lambda offspring, and in the first iteration of a run the start, if it is due
     */
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override;
    /**
     * @brief The samples of an iteration are its whole submission: if a halt finds all of them still
     * out, it drops the iteration @return true
     */
    [[nodiscard]] bool keepsStateBefore_() const override {
        return true;
    }
    /** @brief The number of offspring in an attempt @param growth Its growth @return The number */
    [[nodiscard]] std::size_t lambdaFor(double growth) const;
    /**
     * @brief The evaluations of the first iteration of a new attempt
     * @param growth The growth of its population
     * @return The offspring and the start
     */
    [[nodiscard]] std::optional<std::uint64_t> attemptEvaluations_(double growth) const override;
    /** @brief Draws the floating-point parameters of a new start @param start It */
    void drawStart_(Genome::GGenome &start) const override {
        drawFloatingPointStart_(start);
    }
    /** @brief Coordinate j of a sample, held within its type @return The coordinate */
    [[nodiscard]] double sampleAt(std::size_t j, double step) const;
    /** @brief The sample of a standard normal draw @return m + sigma C^(1/2) z */
    [[nodiscard]] std::vector<double> sampleOf(const std::vector<double> &z) const;
    /** @brief The first coordinate beyond a bound, beginning at from @return Its position, if any */
    template <std::invocable<std::size_t> coordinate_type>
    [[nodiscard]] std::optional<std::size_t>
    firstBeyond(coordinate_type const &coordinate, std::size_t from = 0) const;
    /** @brief Draws a sample anew until it lies within the bounds @return The last one drawn */
    [[nodiscard]] std::vector<double> drawAnew(std::size_t beyond);
    /** @brief Samples lambda offspring from the current distribution into the population */
    void sampleOffspring();
    /** @brief The steps (x - m) / sigma of the offspring, best first, one for each weight */
    [[nodiscard]] std::vector<std::vector<double>>
    stepsByRank(const std::vector<std::size_t> &ranked) const;
    /** @brief Adds the best and the median value of this iteration to those of the last ones */
    void recordValues();
    /** @brief The iterations whose best values GEqualFunValues compares @return Their number */
    [[nodiscard]] std::size_t nComparedValues() const;
    /**
     * @brief The iterations a search has made at least before it can stagnate
     * @return Their number
     */
    [[nodiscard]] std::size_t nStagnationValues() const;
    /** @brief Updates both evolution paths and the step size with the step of the mean */
    bool updatePaths(const std::vector<double> &y_w);

    /// The best values of the last iterations, without penalties, for the halt criteria
    std::vector<double> best_values_;
    std::vector<double> median_values_; ///< The median values of the same iterations

    /// transient: the bounds of the coordinates, infinite without bounds; from the genome in init()
    std::vector<Genome::Bounds<double>> limits_;
    /// transient: how far from 0 a sample may lie, infinite with bounds; from the genome in init()
    std::vector<double> farthest_;
};

/******************************************************************************/
/**
 * TolX of the tutorial: the standard deviations of all coordinates and the steps of the path p_c
 * are below 1e-12 of the initial width ("tol_x", STANDSTILL)
 */
class GSearchDistributionAlgorithm::GTolX final
  : public GActionCriterionT<GTolX, GHaltCriterionT<GSearchDistributionAlgorithm>> {
public:
    /** @brief The constructor @param action What ends */
    explicit GTolX(HaltAction action = HaltAction::END_ALGORITHM)
      : GActionCriterionT(action, "tol_x", HaltKind::STANDSTILL) { /* nothing */
    }

private:
    [[nodiscard]] std::optional<Halt>
    checkAlgorithm_(GSearchDistributionAlgorithm const &search, HaltContext const &now) override;
};

/******************************************************************************/
/**
 * EqualFunValues of the tutorial: the best values of the last 10 + ceil(30 n / lambda) iterations
 * are all the same ("equal_fun_values", STANDSTILL)
 */
class GSearchDistributionAlgorithm::GEqualFunValues final
  : public GActionCriterionT<GEqualFunValues, GHaltCriterionT<GSearchDistributionAlgorithm>> {
public:
    /** @brief The constructor @param action What ends */
    explicit GEqualFunValues(HaltAction action = HaltAction::END_ALGORITHM)
      : GActionCriterionT(action, "equal_fun_values", HaltKind::STANDSTILL) { /* nothing */
    }

private:
    [[nodiscard]] std::optional<Halt>
    checkAlgorithm_(GSearchDistributionAlgorithm const &search, HaltContext const &now) override;
};

/******************************************************************************/
/**
 * Stagnation of the tutorial: over the last fifth of the iterations, at least 120 + 30 n / lambda
 * and at most 20000, neither the best nor the median values have improved: the median of the last
 * 30 % of them is not better than that of the first 30 % ("stagnation", STANDSTILL)
 */
class GSearchDistributionAlgorithm::GStagnation final
  : public GActionCriterionT<GStagnation, GHaltCriterionT<GSearchDistributionAlgorithm>> {
public:
    /** @brief The constructor @param action What ends */
    explicit GStagnation(HaltAction action = HaltAction::END_ALGORITHM)
      : GActionCriterionT(action, "stagnation", HaltKind::STANDSTILL) { /* nothing */
    }

private:
    [[nodiscard]] std::optional<Halt>
    checkAlgorithm_(GSearchDistributionAlgorithm const &search, HaltContext const &now) override;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
