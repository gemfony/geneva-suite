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
namespace {
/** @brief The value below which a share of the numbers lies @param v They, sorted, at least one @param share */
double quantile(std::vector<double> const &v, double share) {
    const double at = share * static_cast<double>(v.size() - 1);
    const auto below = static_cast<std::size_t>(at);
    const std::size_t above = (std::min)(below + 1, v.size() - 1);
    return v[below] + ((at - static_cast<double>(below)) * (v[above] - v[below]));
}

/**
 * @brief Whether the median of the last 30 % of the values is not better than that of the first 30 %
 * @param values The values of the last iterations, in their order @return Whether it is not
 */
bool stagnates(std::vector<double> const &values) {
    const auto n = static_cast<std::ptrdiff_t>(0.3 * static_cast<double>(values.size()));
    std::vector<double> first(values.begin(), values.begin() + n);
    std::vector<double> last(values.end() - n, values.end());
    std::ranges::sort(first);
    std::ranges::sort(last);
    return quantile(last, 0.5) >= quantile(first, 0.5);
}

/** @brief The halt of a search that can get no further @param name The criterion @param why Its text @return It */
Halt standstill(std::string_view name, std::string_view why) {
    return {
        .kind = HaltKind::STANDSTILL,
        .name = std::string(name),
        .reason = std::format("the CMA evolution strategy cannot go on: {}.", why)
    };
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
    median_values_.clear();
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
    median_values_.clear();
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
 * very narrow matrix make an eigenvalue negative or 0. customHalt_() has a reason by then, but the minimum
 * number of iterations or the minimum duration may keep the run going.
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
    // The histories customHalt_() looks at: the last fifth of the iterations, within limits
    best_values_.push_back(values.front());
    median_values_.push_back(quantile(values, 0.5));
    const std::size_t window =
        std::clamp<std::size_t>(this->iteration() / 5, nStagnationValues(), 20000);
    for(auto *const history : {&best_values_, &median_values_}) {
        if(history->size() > window) {
            history->erase(history->begin(), history->end() - static_cast<std::ptrdiff_t>(window));
        }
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
       (not is_set || this->iteration() == 1)) {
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
 * The iterations a search has made at least before it can count as stagnating, 120 + 30 n / lambda.
 *
 * @return Their number
 */
std::size_t GCmaEvolutionStrategy::nStagnationValues() const {
    return 120 + ((30 * n_) / lambda_);
}

/******************************************************************************/
/**
 * Why the search cannot go on, by those criteria of section B.3 of the tutorial that no setting of every algorithm
 * covers: a step of 0.2 standard deviations changes a coordinate of the mean no more, nor does one of 0.1
 * along a principal axis, another one in each iteration, change any coordinate, the widths of the
 * distribution and the steps of its path are all below 1e-12 of the initial width, the condition number of the
 * matrix exceeds 1e14, the best values of the last iterations are the same, or neither the best nor the median
 * values have improved over the last fifth of the search (Stagnation). A growth of the step size by
 * 1e4 (TolXUp) is no reason: a search with a start width a million times too small finds its width by itself.
 *
 * @return The reason; not set while the search can go on
 */
std::optional<Halt> GCmaEvolutionStrategy::customHalt_() const {
    constexpr double MAX_AXIS_RATIO = 1e7; // the root of the condition number
    constexpr double LEAST_WIDTH = 1e-12;  // in units of the initial one
    const auto coordinates = std::views::iota(std::size_t{0}, n_);
    const std::size_t a = this->iteration() % n_;
    if(std::ranges::any_of(coordinates, [this](std::size_t j) {
           return not movesMean(j, 0.2 * sigma_ * std::sqrt(c_[j][j]));
       })) {
        return standstill(
            "no_effect_coord",
            "its steps have become too small to change a parameter"
        );
    }
    if(std::ranges::none_of(coordinates, [this, a](std::size_t j) {
           return movesMean(j, 0.1 * sigma_ * widths_[a] * axes_[a][j]);
       })) {
        return standstill(
            "no_effect_axis",
            "its steps along one axis have become too small to change a parameter"
        );
    }
    const double least = LEAST_WIDTH * settings_.initial_sigma;
    if(std::ranges::all_of(coordinates, [this, least](std::size_t j) {
           return sigma_ * std::sqrt(c_[j][j]) < least && sigma_ * std::abs(p_c_[j]) < least;
       })) {
        return standstill("tol_x", "it has converged to 1e-12 of its initial width");
    }
    if(widths_.back() > MAX_AXIS_RATIO * widths_.front()) {
        return standstill(
            "condition_cov",
            "the condition number of the covariance matrix exceeds 1e14"
        );
    }
    const std::size_t n_compared = nComparedValues();
    if(best_values_.size() >= n_compared &&
       std::ranges::all_of(
           best_values_ | std::views::reverse | std::views::take(n_compared),
           [this](double v) { return v == best_values_.back(); }
       )) {
        return standstill(
            "equal_fun_values",
            "the best values of the last iterations are all the same"
        );
    }
    if(best_values_.size() >= nStagnationValues() && stagnates(best_values_) &&
       stagnates(median_values_)) {
        return standstill("stagnation", "the values have become no better over many iterations");
    }
    return std::nullopt;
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
