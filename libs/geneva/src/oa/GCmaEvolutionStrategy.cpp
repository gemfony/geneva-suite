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

#include "geneva/oa/GCmaEvolutionStrategy.hpp"

#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/GChecks.hpp"
#include "common/GEigenSystem.hpp"
#include "common/GLogger.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GCmaEvolutionStrategy) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/** @brief The default constructor: registers the halt criteria of the algorithm */
GCmaEvolutionStrategy::GCmaEvolutionStrategy() {
    this->registerOwnHaltCriterion_(std::make_shared<GNoEffectCoord>());
    this->registerOwnHaltCriterion_(std::make_shared<GNoEffectAxis>());
    this->registerOwnHaltCriterion_(std::make_shared<GTolX>());
    this->registerOwnHaltCriterion_(std::make_shared<GConditionCov>());
    this->registerOwnHaltCriterion_(std::make_shared<GEqualFunValues>());
    this->registerOwnHaltCriterion_(std::make_shared<GStagnation>());
}

/******************************************************************************/

void GCmaEvolutionStrategySettings::check() const {
    GSearchDistributionSettings::check();
    submission.checkWaitsForAll("CMA-ES");
}

/******************************************************************************/
/**
 * Resets the settings of this population to what was configured when optimize() was issued.
 */
void GCmaEvolutionStrategy::resetToOptimizationStart_() {
    c_.clear();
    gamma_.clear();
    value_spreads_.clear();
    axes_.clear();
    widths_.clear();
    n_updates_ = 0;
    GSearchDistributionAlgorithm::resetToOptimizationStart_();
}

/******************************************************************************/
/**
 * The weights ln((lambda+1)/2) - ln i of all ranks (eq. 49): positive for the better half, the parents,
 * negative for the worse one.
 *
 * @return The weights before their normalization
 */
std::vector<double> GCmaEvolutionStrategy::rawWeights_() const {
    const double middle = std::log((static_cast<double>(lambda_) + 1.) / 2.);
    std::vector<double> weights;
    for(std::size_t i = 1; i <= lambda_; ++i) {
        weights.push_back(middle - std::log(static_cast<double>(i)));
    }
    return weights;
}

/******************************************************************************/
/**
 * Sets the rates of the matrix and scales the negative weights by table 1 of the tutorial, and the interval
 * of the decompositions by its section B.2.
 */
void GCmaEvolutionStrategy::setCovarianceRates_() {
    Gem::Common::checkThat(
        n_ <= MAX_PARAMETERS,
        "The CMA evolution strategy (cmaes) learns a matrix of n x n entries for n floating-point "
        "parameters and takes at most ",
        MAX_PARAMETERS,
        " of them; the individual has ",
        n_,
        ". The separable strategy (sepcma) takes any number"
    );
    const auto n = static_cast<double>(n_);

    // Eq. 56 and 58; alpha_cov is 2
    c_c_ = (4. + (mu_eff_ / n)) / (n + 4. + (2. * mu_eff_ / n));
    c_mu_ =
        (std::min)(1. - c_1_,
                   2. * (0.25 + mu_eff_ + (1. / mu_eff_) - 2.) / ((n + 2.) * (n + 2.) + mu_eff_));

    // The negative weights sum to minus the smallest of three bounds: no decay of the matrix (eq. 50), no
    // more information than their number holds (eq. 51), and a matrix that stays positive definite (eq. 52)
    double sum = 0.;
    double sq_sum = 0.;
    for(const double w : weights_ | std::views::drop(mu_)) {
        sum -= w;
        sq_sum += w * w;
    }
    const double mu_eff_minus = sum * sum / sq_sum;
    const double bound =
        (std::
             min)({1. + (c_1_ / c_mu_), 1. + (2. * mu_eff_minus / (mu_eff_ + 2.)), (1. - c_1_ - c_mu_) / (n * c_mu_)});
    for(double &w : weights_ | std::views::drop(mu_)) {
        w *= bound / sum; // eq. 53
    }

    decomposition_interval_ =
        static_cast<std::size_t>((std::max)(1., std::floor(1. / (10. * n * (c_1_ + c_mu_)))));
}

/******************************************************************************/
/**
 * Checks that the matrix -- seeded by initRunState_() or held by the checkpoint of a resumed run -- fits the
 * genome, and decomposes it, besides the work of the base.
 */
void GCmaEvolutionStrategy::init() {
    GSearchDistributionAlgorithm::init();
    Gem::Common::checkThat(
        c_.size() == n_ && gamma_.size() == n_ && decompose(),
        "The covariance matrix does not fit the population: ",
        n_,
        " floating point parameters, ",
        c_.size(),
        " rows, or it is not positive definite"
    );
    n_updates_ = 0; // of an earlier run or attempt
}

/******************************************************************************/
/**
 * Builds the run state of a new run: that of the base and the unit matrix.
 */
void GCmaEvolutionStrategy::initRunState_() {
    GSearchDistributionAlgorithm::initRunState_();
    c_.assign(n_, std::vector<double>(n_, 0.));
    gamma_.assign(n_, 0.);
    value_spreads_.clear();
    for(std::size_t j = 0; j < n_; ++j) {
        c_[j][j] = 1.;
    }
}

/******************************************************************************/
/**
 * Computes the eigenvectors of the matrix and the roots of its eigenvalues, and takes the largest variance out of
 * the matrix into sigma. Samples depend on their product alone; without this the two drift apart when a
 * converged search is kept going, until one of them overflows.
 *
 * @return Whether the matrix is positive definite; if not, the axes and widths stay as they were
 */
bool GCmaEvolutionStrategy::decompose() {
    if(not std::ranges::all_of(c_ | std::views::join, [](double c) { return std::isfinite(c); })) {
        return false;
    }
    auto eigen = Gem::Common::eigenSystem(c_);
    if(eigen.values.front() <= 0.) {
        return false;
    }
    double largest = 0.;
    for(std::size_t j = 0; j < n_; ++j) {
        largest = (std::max)(largest, c_[j][j]);
    }
    for(double &c : c_ | std::views::join) {
        c /= largest;
    }
    setStepSize_(sigma_ * std::sqrt(largest));
    axes_ = std::move(eigen.vectors);
    widths_ = std::move(eigen.values);
    for(double &width : widths_) {
        width = std::sqrt(width / largest);
    }
    return true;
}

/******************************************************************************/
/**
 * Goes back to the matrix that was decomposed last, B D^2 B^T: beyond the digits of a double the updates of a
 * very narrow matrix make an eigenvalue negative or 0. A halt criterion is reached by then, but the
 * minimum number of iterations or the minimum duration may keep the run going.
 */
void GCmaEvolutionStrategy::restoreMatrix() {
    for(std::size_t j = 0; j < n_; ++j) {
        for(std::size_t k = j; k < n_; ++k) {
            double sum = 0.;
            for(std::size_t a = 0; a < n_; ++a) {
                sum += widths_[a] * widths_[a] * axes_[a][j] * axes_[a][k];
            }
            c_[j][k] = sum;
            c_[k][j] = sum;
        }
    }
}

/******************************************************************************/
/** @brief The step B D z (eq. 39) @param z A standard normal draw @return The step */
std::vector<double> GCmaEvolutionStrategy::spread_(const std::vector<double> &z) const {
    std::vector<double> y(n_, 0.);
    for(std::size_t a = 0; a < n_; ++a) {
        const double along = widths_[a] * z[a];
        for(std::size_t j = 0; j < n_; ++j) {
            y[j] += along * axes_[a][j];
        }
    }
    return y;
}

/** @brief Coordinate j of the step B D z @param z A standard normal draw @param j It @return Its value */
double GCmaEvolutionStrategy::spreadAt_(const std::vector<double> &z, std::size_t j) const {
    double y_j = 0.;
    for(std::size_t a = 0; a < n_; ++a) {
        y_j += widths_[a] * z[a] * axes_[a][j];
    }
    return y_j;
}

/** @brief C^(-1/2) y = B D^-1 B^T y (eq. 43, 46) @param y A step @return The vector */
std::vector<double> GCmaEvolutionStrategy::whiten_(const std::vector<double> &y) const {
    std::vector<double> z(n_, 0.);
    for(std::size_t a = 0; a < n_; ++a) {
        double along = 0.;
        for(std::size_t j = 0; j < n_; ++j) {
            along += axes_[a][j] * y[j];
        }
        along /= widths_[a];
        for(std::size_t j = 0; j < n_; ++j) {
            z[j] += along * axes_[a][j];
        }
    }
    return z;
}

/******************************************************************************/
/**
 * Enters the spread of the values of this iteration into the list of the last ones (addendum, eq. 2): their
 * interquartile range, without penalties, in units of the variance of the samples.
 *
 * @return The median of the last spreads; nothing if this iteration has none
 */
std::optional<double> GCmaEvolutionStrategy::medianSpread() {
    const std::vector<double> values = sampleValues_();
    if(values.empty()) {
        return std::nullopt;
    }
    double trace = 0.;
    for(std::size_t j = 0; j < n_; ++j) {
        trace += c_[j][j];
    }
    const auto n = static_cast<double>(n_);
    const double spread =
        (quantile_(values, 0.75) - quantile_(values, 0.25)) / (sigma_ * sigma_ * trace / n);
    if(not std::isfinite(spread)) {
        return std::nullopt;
    }
    value_spreads_.push_back(spread);
    if(value_spreads_.size() >
       static_cast<std::size_t>(20. + (3. * n / static_cast<double>(lambda_)))) {
        value_spreads_.erase(value_spreads_.begin());
    }
    std::vector<double> spreads = value_spreads_;
    std::ranges::sort(spreads);
    return quantile_(spreads, 0.5);
}

/******************************************************************************/
/**
 * Adapts the weights of the penalties (Hansen et al. 2009, section IV.B, with points 2 and 3 of the addendum).
 * They are set when the mean lies beyond a bound for the first time, or in the second iteration, to twice the
 * median of the spreads of the values; the weight of a coordinate then grows while its mean lies far outside,
 * and one that is large beside the spreads falls.
 */
void GCmaEvolutionStrategy::adaptPenaltyWeights() {
    // Values near the largest double have spreads whose double is infinite
    constexpr double MOST_WEIGHT = std::numeric_limits<double>::max() / 4.;
    const std::optional<double> median = medianSpread();
    if(not median) {
        return;
    }
    const auto n = static_cast<double>(n_);
    std::vector<double> outside(n_); // how far the mean lies beyond a bound, in standard deviations
    for(std::size_t j = 0; j < n_; ++j) {
        outside[j] = std::abs(m_[j] - withinBounds_(j, m_[j])) / (sigma_ * std::sqrt(c_[j][j]));
    }
    const bool is_set = std::ranges::any_of(gamma_, [](double g) { return g > 0.; });
    if(std::ranges::any_of(outside, [](double d) { return d > 0.; }) &&
       (not is_set || this->attemptIteration_() == 1)) {
        std::ranges::fill(gamma_, (std::min)(2. * *median, MOST_WEIGHT));
    }
    const double damping = (std::min)(1., mu_eff_ / (10. * n)) / 2.;
    const double threshold = 3. * (std::max)(1., std::sqrt(n) / mu_eff_);
    for(std::size_t j = 0; j < n_; ++j) {
        gamma_[j] =
            (std::min)(gamma_[j] *
                           std::exp(
                               damping * std::tanh((std::max)(0., outside[j] - threshold) / 3.)
                           ),
                       MOST_WEIGHT);
        if(gamma_[j] > 5. * *median) {
            gamma_[j] *= std::exp(damping * -2. / 3.);
        }
    }
}

/******************************************************************************/
/**
 * The penalties 1/n sum gamma_j (x_feas,j - x_j)^2 of the samples (Hansen et al. 2009, eq. 12, with all
 * xi_j = 1 by the addendum), after the adaption of the weights.
 *
 * @return The penalty of each offspring, by its position
 */
std::vector<double> GCmaEvolutionStrategy::penalties_() {
    adaptPenaltyWeights();
    std::vector<double> penalties(lambda_, 0.);
    for(std::size_t i = 0; i < lambda_; ++i) {
        for(std::size_t j = 0; j < n_; ++j) {
            const double beyond = drawn_[i][j] - withinBounds_(j, drawn_[i][j]);
            if(beyond != 0.) {
                penalties[i] += gamma_[j] * beyond * beyond / static_cast<double>(n_);
            }
        }
    }
    return penalties;
}

/******************************************************************************/
/**
 * Decomposes the matrix, or goes back to the last one that was positive definite, and keeps sigma above the
 * rounding of the mean.
 */
void GCmaEvolutionStrategy::renewAxes() {
    if(not decompose()) {
        restoreMatrix();
    }
    n_updates_ = 0;
    // The largest variance is 1. A sigma below the rounding of the mean would leave every sample at the mean;
    // as steps of 0 they let sigma shrink for ever
    double least = 0.;
    for(std::size_t j = 0; j < n_; ++j) {
        least = (std::max)(least, leastWidth_(j));
    }
    if(sigma_ < least) {
        setStepSize_(least);
    }
}

/******************************************************************************/
/**
 * The rank-one and rank-mu update of the matrix with positive and negative weights (eq. 46, 47), and its
 * decomposition when it is due. Every entry is computed once and written to both of its places.
 *
 * @param steps The steps of the offspring, best first; the worst ranks are missing if evaluations failed
 * @param delta_h What makes up for the variance a stalled path does not add
 */
void GCmaEvolutionStrategy::learnCovariance_(
    const std::vector<std::vector<double>> &steps,
    double delta_h
) {
    double weight_sum = 0.;
    std::vector<double> scaled(steps.size()); // c_mu times the weights of eq. 46
    for(std::size_t i = 0; i < steps.size(); ++i) {
        weight_sum += weights_[i];
        scaled[i] = c_mu_ * weights_[i];
        if(weights_[i] < 0.) {
            double norm_sq = 0.;
            for(const double z : whiten_(steps[i])) {
                norm_sq += z * z;
            }
            // A sample that equals the mean has no direction to take variance from
            scaled[i] *= norm_sq > 0. ? static_cast<double>(n_) / norm_sq : 0.;
        }
    }

    const double keep = 1. + (c_1_ * delta_h) - c_1_ - (c_mu_ * weight_sum);
    for(std::size_t j = 0; j < n_; ++j) {
        std::vector<double> row(n_, 0.);
        for(std::size_t i = 0; i < steps.size(); ++i) {
            const double factor = scaled[i] * steps[i][j];
            for(std::size_t k = j; k < n_; ++k) {
                row[k] += factor * steps[i][k];
            }
        }
        for(std::size_t k = j; k < n_; ++k) {
            c_[j][k] = (keep * c_[j][k]) + (c_1_ * p_c_[j] * p_c_[k]) + row[k];
            c_[k][j] = c_[j][k];
        }
    }

    if(++n_updates_ >= decomposition_interval_) {
        renewAxes();
    }
}

/******************************************************************************/
/**
 * Whether a step changes a coordinate of the mean, in the type of its parameter.
 *
 * @param j The coordinate @param step The step
 * @return Whether it does
 */
bool GCmaEvolutionStrategy::movesMean(std::size_t j, double step) const {
    return asStored_(j, m_[j] + step) != asStored_(j, m_[j]);
}

/******************************************************************************/
/** @brief Reached when one coordinate stands still @param cma The algorithm @return The halt */
std::optional<Halt> GCmaEvolutionStrategy::GNoEffectCoord::checkAlgorithm_(
    GCmaEvolutionStrategy const &cma,
    HaltContext const & /*now*/
) {
    if(std::ranges::all_of(std::views::iota(std::size_t{0}, cma.n_), [&cma](std::size_t j) {
           return cma.movesMean(j, 0.2 * cma.sigma_ * std::sqrt(cma.c_[j][j]));
       })) {
        return std::nullopt;
    }
    return this->endWithAction(
        "the steps of the search have become too small to change a parameter"
    );
}

/******************************************************************************/
/** @brief Reached when an axis moves nothing @param cma The algorithm @return The halt */
std::optional<Halt> GCmaEvolutionStrategy::GNoEffectAxis::checkAlgorithm_(
    GCmaEvolutionStrategy const &cma,
    HaltContext const & /*now*/
) {
    const std::size_t a = cma.attemptIteration_() % cma.n_;
    if(std::ranges::any_of(std::views::iota(std::size_t{0}, cma.n_), [&cma, a](std::size_t j) {
           return cma.movesMean(j, 0.1 * cma.sigma_ * cma.widths_[a] * cma.axes_[a][j]);
       })) {
        return std::nullopt;
    }
    return this->endWithAction(
        "the steps of the search along one axis have become too small to change a parameter"
    );
}

/******************************************************************************/
/** @brief Reached when the matrix is that narrow @param cma The algorithm @return The halt */
std::optional<Halt> GCmaEvolutionStrategy::GConditionCov::checkAlgorithm_(
    GCmaEvolutionStrategy const &cma,
    HaltContext const & /*now*/
) {
    constexpr double MAX_AXIS_RATIO = 1e7; // the root of the condition number
    if(cma.widths_.back() <= MAX_AXIS_RATIO * cma.widths_.front()) {
        return std::nullopt;
    }
    return this->endWithAction("the condition number of the covariance matrix exceeds 1e14");
}

/******************************************************************************/
/**
 * Changes this algorithm for the standard tests: the base's change and the initial sigma.
 *
 * @return Whether the algorithm was changed (always true)
 */
bool GCmaEvolutionStrategy::modifyForTest() {
    GSearchDistributionAlgorithm::modifyForTest();
    settings_.initial_sigma = settings_.initial_sigma + 0.1;
    return true;
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
