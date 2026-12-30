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
#include <limits>
#include <optional>
#include <ranges>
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
namespace {
/** @brief The value below which a share of the numbers lies @param v They, sorted, at least one @param share */
double quantile(std::vector<double> const &v, double share) {
    const double at = share * static_cast<double>(v.size() - 1);
    const auto below = static_cast<std::size_t>(at);
    const std::size_t above = (std::min)(below + 1, v.size() - 1);
    return v[below] + ((at - static_cast<double>(below)) * (v[above] - v[below]));
}

/** @brief Why a search cannot go on, in words @param end The reason @return The text */
std::string_view reasonOf(SearchEnd end) {
    switch(end) {
    case SearchEnd::COORDINATE_STEP_TOO_SMALL:
        return "its steps have become too small to change a parameter";
    case SearchEnd::AXIS_STEP_TOO_SMALL:
        return "its steps along one axis have become too small to change a parameter";
    case SearchEnd::WIDTHS_TOO_SMALL:
        return "it has converged to 1e-12 of its initial width";
    case SearchEnd::MATRIX_TOO_NARROW:
        return "the condition number of the covariance matrix exceeds 1e14";
    case SearchEnd::EQUAL_VALUES:
        break;
    }
    return "the best values of the last iterations are all the same";
}
} // namespace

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
    best_values_.clear();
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
    best_values_.clear();
    for(std::size_t j = 0; j < n_; ++j) {
        c_[j][j] = 1.;
    }
}

/******************************************************************************/
/**
 * Computes the eigenvectors of the matrix and the roots of its eigenvalues.
 *
 * @return Whether the matrix is positive definite; if not, the axes and widths stay as they were
 */
bool GCmaEvolutionStrategy::decompose() {
    auto eigen = Gem::Common::eigenSystem(c_);
    if(eigen.values.front() <= 0.) {
        return false;
    }
    axes_ = std::move(eigen.vectors);
    widths_ = std::move(eigen.values);
    for(double &width : widths_) {
        width = std::sqrt(width);
    }
    n_updates_ = 0;
    return true;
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
 * interquartile range, without penalties, in units of the variance of the samples. An invalid candidate has
 * no value, and a copy in the slot of a failed evaluation is no sample. The best of the values joins the list
 * of the last ones as well.
 *
 * @return The median of the last spreads; nothing if this iteration has none
 */
std::optional<double> GCmaEvolutionStrategy::medianSpread() {
    std::vector<double> values;
    for(std::size_t i = 0; i < lambda_; ++i) {
        const double value = minOnlyTransformedFitness(*population()[i]);
        if(not isFilled_(i) && std::abs(value) < std::numeric_limits<double>::max()) {
            values.push_back(value);
        }
    }
    if(values.empty()) {
        return std::nullopt;
    }
    std::ranges::sort(values);
    best_values_.push_back(values.front());
    if(best_values_.size() > nComparedValues()) {
        best_values_.erase(best_values_.begin());
    }
    double trace = 0.;
    for(std::size_t j = 0; j < n_; ++j) {
        trace += c_[j][j];
    }
    const auto n = static_cast<double>(n_);
    const double spread =
        (quantile(values, 0.75) - quantile(values, 0.25)) / (sigma_ * sigma_ * trace / n);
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
    return quantile(spreads, 0.5);
}

/******************************************************************************/
/**
 * Adapts the weights of the penalties (Hansen et al. 2009, section IV.B, with points 2 and 3 of the addendum).
 * They are set when the mean lies beyond a bound for the first time, or in the second iteration, to twice the
 * median of the spreads of the values; the weight of a coordinate then grows while its mean lies far outside,
 * and one that is large beside the spreads falls.
 */
void GCmaEvolutionStrategy::adaptPenaltyWeights() {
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
       (not is_set || this->iteration() == 1)) {
        std::ranges::fill(gamma_, 2. * *median);
    }
    const double damping = (std::min)(1., mu_eff_ / (10. * n)) / 2.;
    const double threshold = 3. * (std::max)(1., std::sqrt(n) / mu_eff_);
    for(std::size_t j = 0; j < n_; ++j) {
        gamma_[j] *= std::exp(damping * std::tanh((std::max)(0., outside[j] - threshold) / 3.));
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
            penalties[i] += gamma_[j] * beyond * beyond / static_cast<double>(n_);
        }
    }
    return penalties;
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

    if(++n_updates_ >= decomposition_interval_ && not decompose()) {
        endEarly_(
            "the covariance matrix is no longer positive definite: its condition number has "
            "gone beyond the digits of a double"
        );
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
/**
 * The iterations whose best values are compared, 10 + ceil(30 n / lambda).
 *
 * @return Their number
 */
std::size_t GCmaEvolutionStrategy::nComparedValues() const {
    return 10 + ((30 * n_) + lambda_ - 1) / lambda_;
}

/******************************************************************************/
/**
 * Why the search cannot go on, by those criteria of section B.3 of the tutorial that no setting of every algorithm
 * covers: a step of 0.2 standard deviations changes a coordinate of the mean no more, nor does one of 0.1
 * along a principal axis, another one in each iteration, change any coordinate, the widths of the
 * distribution and the steps of its path are all below 1e-12 of the initial width, the condition number of the
 * matrix exceeds 1e14, or the best values of the last iterations are the same. A growth of the step size by
 * 1e4 (TolXUp) is no reason: a search with a start width a million times too small finds its width by itself.
 *
 * @return The reason; not set while the search can go on
 */
std::optional<SearchEnd> GCmaEvolutionStrategy::searchEnd() const {
    constexpr double MAX_AXIS_RATIO = 1e7; // the root of the condition number
    constexpr double LEAST_WIDTH = 1e-12;  // in units of the initial one
    if(widths_.empty() || population().empty()) {
        return std::nullopt;
    }
    const auto coordinates = std::views::iota(std::size_t{0}, n_);
    const std::size_t a = this->iteration() % n_;
    if(std::ranges::any_of(coordinates, [this](std::size_t j) {
           return not movesMean(j, 0.2 * sigma_ * std::sqrt(c_[j][j]));
       })) {
        return SearchEnd::COORDINATE_STEP_TOO_SMALL;
    }
    if(std::ranges::none_of(coordinates, [this, a](std::size_t j) {
           return movesMean(j, 0.1 * sigma_ * widths_[a] * axes_[a][j]);
       })) {
        return SearchEnd::AXIS_STEP_TOO_SMALL;
    }
    const double least = LEAST_WIDTH * settings_.initial_sigma;
    if(std::ranges::all_of(coordinates, [this, least](std::size_t j) {
           return sigma_ * std::sqrt(c_[j][j]) < least && sigma_ * std::abs(p_c_[j]) < least;
       })) {
        return SearchEnd::WIDTHS_TOO_SMALL;
    }
    if(widths_.back() > MAX_AXIS_RATIO * widths_.front()) {
        return SearchEnd::MATRIX_TOO_NARROW;
    }
    if(best_values_.size() == nComparedValues() &&
       std::ranges::all_of(best_values_, [this](double v) { return v == best_values_.front(); })) {
        return SearchEnd::EQUAL_VALUES;
    }
    return std::nullopt;
}

/******************************************************************************/
/**
 * Whether the search cannot go on, and the reason in the log.
 *
 * @return Whether it cannot
 */
bool GCmaEvolutionStrategy::customHalt_() const {
    const std::optional<SearchEnd> end = searchEnd();
    if(end && settings_.emit_termination_reason) {
        GEM_LOGGER << "The CMA evolution strategy cannot go on: " << reasonOf(*end) << ".\n"
                   << GEM_LOGGING;
    }
    return end.has_value();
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
