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

#include "geneva/oa/GSearchDistributionAlgorithm.hpp"

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include "common/GChecks.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GPopulationTools.hpp"
#include "hap/GRandomDistributionsT.hpp"

#include "GUserUnits.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

using Gem::Geneva::ActivityMode;

/******************************************************************************/
/**
 * Refuses settings that do not fit: the base's, a lambda of 1 to 3 and an initial step size that is not
 * positive.
 */
void GSearchDistributionSettings::check() const {
    GGrowingPopulationSettings::check();
    Gem::Common::checkThat(
        initial_sigma > 0.,
        "initial_sigma is ",
        initial_sigma,
        "; it must be > 0"
    );
    Gem::Common::checkThat(
        lambda == 0 || lambda >= 4,
        "lambda is ",
        lambda,
        "; it must be at least 4, or 0 for the textbook default"
    );
}

/******************************************************************************/
/**
 * The default constructor. There is no parent/child population, just a distribution sampled into lambda
 * offspring. We start with a single individual; adjustPopulation_() grows the population to lambda once
 * the dimension n is known.
 */
GSearchDistributionAlgorithm::GSearchDistributionAlgorithm() {
    this->setConfiguredPopulationSize(1);
}

/******************************************************************************/

double GSearchDistributionAlgorithm::sigma() const {
    return sigma_;
}

/******************************************************************************/
/**
 * Resets the settings of this population to what was configured when optimize() was issued.
 */
void GSearchDistributionAlgorithm::resetToOptimizationStart_() {
    n_ = 0;
    sigma_ = 0.;
    m_.clear();
    p_sigma_.clear();
    p_c_.clear();
    best_values_.clear();
    median_values_.clear();
    drawn_.clear();
    weights_.clear();
    mu_eff_ = c_sigma_ = d_sigma_ = c_c_ = c_1_ = c_mu_ = chi_n_ = 0.;

    GOptimizationAlgorithmBase::resetToOptimizationStart_();
}

/******************************************************************************/
/**
 * The number of offspring in an attempt: lambda of the settings or eq. 48 of the tutorial, grown.
 */
std::size_t GSearchDistributionAlgorithm::lambdaFor(double growth) const {
    const auto n = static_cast<double>((std::max)(n_, std::size_t{1})); // 0 before the first run
    return grownSize_(
        settings().lambda != 0 ? settings().lambda
                               : static_cast<std::size_t>(4 + std::floor(3. * std::log(n))),
        growth
    );
}

/******************************************************************************/
/** @brief The offspring and the start of a new attempt (see the header) */
std::optional<std::uint64_t>
GSearchDistributionAlgorithm::attemptEvaluations_(double growth) const {
    return lambdaFor(growth) + 1;
}

/******************************************************************************/
/**
 * Derives lambda, mu, the recombination weights and all dimension-scaled strategy constants once the
 * dimension n_ is known, by table 1 of Hansen's tutorial (the equations named here); those of the
 * covariance matrix are left to the derived algorithm (setCovarianceRates_()).
 */
void GSearchDistributionAlgorithm::setUpStrategyParameters() {
    const auto n = static_cast<double>(n_);

    // Eq. 48
    lambda_ = lambdaFor(attemptGrowth_());

    // The positive weights sum to 1 (eq. 53); mu_eff = 1 / sum(w_i^2) over them (eq. 8)
    weights_ = rawWeights_();
    mu_ =
        static_cast<std::size_t>(std::ranges::count_if(weights_, [](double w) { return w > 0.; }));
    const double w_sum =
        std::accumulate(weights_.begin(), weights_.begin() + static_cast<std::ptrdiff_t>(mu_), 0.);
    double w_sq_sum = 0.;
    for(double &w : weights_ | std::views::take(mu_)) {
        w /= w_sum;
        w_sq_sum += w * w;
    }
    mu_eff_ = 1. / w_sq_sum;

    // Step-size control, eq. 55
    c_sigma_ = (mu_eff_ + 2.) / (n + mu_eff_ + 5.);
    d_sigma_ = 1. + (2. * (std::max)(0., std::sqrt((mu_eff_ - 1.) / (n + 1.)) - 1.)) + c_sigma_;

    // E[||N(0,I)||] ~ sqrt(n) (1 - 1/(4n) + 1/(21 n^2)) .
    chi_n_ = std::sqrt(n) * (1. - 1. / (4. * n) + 1. / (21. * n * n));

    // Eq. 57
    c_1_ = 2. / ((n + 1.3) * (n + 1.3) + mu_eff_);
    setCovarianceRates_();
}

/******************************************************************************/
/**
 * Sizes the population to lambda offspring. Runs at setup, BEFORE setIndividualPersonalities() and
 * init(), so every slot (including the freshly cloned ones) receives a personality.
 *
 * The strategy works in the normalized internal coordinate. A sample out of range is folded back into it by
 * the genome on assignment, or stands on the bound if the algorithm learns from the draws (sampleOffspring()).
 */
void GSearchDistributionAlgorithm::adjustPopulation_() {
    if(not this->isRestart_()) {
        n_ = this->requireFloatingPointGenome_(this->algorithmName());
    }
    setUpStrategyParameters();

    // Grow the population to lambda offspring, all clones of the prototype.
    this->resizePopulation_(lambda_, SlotFill::CLONE);
    this->setConfiguredPopulationSize(lambda_);
}

/******************************************************************************/
/**
 * Does any necessary initialization work before every start of a run: checks that the distribution
 * state -- seeded by initRunState_() or held by the checkpoint of a resumed run -- fits the genome, and
 * finds how far the samples can go.
 */
void GSearchDistributionAlgorithm::init() {
    GOptimizationAlgorithmBase::init();

    Gem::Common::checkThat(
        m_.size() == n_ && p_sigma_.size() == n_ && p_c_.size() == n_,
        "The distribution state does not fit the population: ",
        n_,
        " floating point parameters, a mean of ",
        m_.size()
    );
    farthest_ = farthestInternalValues(*population().at(0));
    limits_ = internalFpLimits(*population().at(0), ActivityMode::ADAPTED);
}

/******************************************************************************/
/**
 * Builds the run state of a new run: the distribution is centred on the first individual, with the
 * initial step size and empty evolution paths; a derived algorithm adds the unit matrix. The initial step
 * size is a dimensionless fraction of the parameter range: parameters live in the normalized internal
 * coordinate (interval width 1), so the setting is used directly.
 */
void GSearchDistributionAlgorithm::initRunState_() {
    GOptimizationAlgorithmBase::initRunState_();

    m_ = population().at(0)->internalFpValues(ActivityMode::ADAPTED);
    sigma_ = settings().initial_sigma;
    p_sigma_.assign(n_, 0.);
    p_c_.assign(n_, 0.);
    best_values_.clear();
    median_values_.clear();
}

/******************************************************************************/
/**
 * Coordinate j of a sample, m_j + sigma y_j. A search that crosses a large part of its type takes steps of
 * that size: a sample beyond the type is held at its end.
 *
 * @param j The coordinate @param step Coordinate j of the step y = C^(1/2) z @return The coordinate
 */
double GSearchDistributionAlgorithm::sampleAt(std::size_t j, double step) const {
    return std::clamp(m_[j] + (sigma_ * step), -farthest_[j], farthest_[j]);
}

/** @brief The sample m + sigma C^(1/2) z @param z A standard normal draw @return The sample */
std::vector<double> GSearchDistributionAlgorithm::sampleOf(const std::vector<double> &z) const {
    std::vector<double> x = spread_(z);
    for(std::size_t j = 0; j < n_; ++j) {
        x[j] = sampleAt(j, x[j]);
    }
    return x;
}

/**
 * The first coordinate of a sample that lies beyond a bound. Coordinates without bounds are not asked for.
 *
 * @param coordinate Gives the coordinate of the sample at a position
 * @param from The position to begin at; those before it come last
 * @return Its position; nothing if the sample lies within all bounds
 */
template <std::invocable<std::size_t> coordinate_type>
std::optional<std::size_t> GSearchDistributionAlgorithm::firstBeyond(
    coordinate_type const &coordinate,
    std::size_t from
) const {
    for(std::size_t i = 0; i < n_; ++i) {
        const std::size_t j = (from + i) % n_;
        if(std::isinf(limits_[j].upper)) {
            continue;
        }
        const double value = coordinate(j);
        if(value != withinBounds_(j, value)) {
            return j;
        }
    }
    return std::nullopt;
}

/**
 * Draws a sample anew, as a whole, until it lies within the bounds, at most maxRedraws_() times (R. Biedrzycki,
 * "Handling bound constraints in CMA-ES: An experimental study", Swarm and Evolutionary Computation 52,
 * 100627, 2020). The first coordinate found beyond a bound decides, which spares the rest of the step.
 *
 * @param beyond The coordinate of the former sample that lies beyond a bound; it is looked at first
 * @return The last sample drawn; it lies beyond a bound if all of them do
 */
std::vector<double> GSearchDistributionAlgorithm::drawAnew(std::size_t beyond) {
    Gem::Hap::GNormalDistributionT<double> norm(0., 1.);
    std::vector<double> z(n_);
    std::optional<std::size_t> found = beyond;
    for(std::size_t i = 0; i < maxRedraws_() && found; ++i) {
        std::ranges::generate(z, [&] { return norm(gr_); });
        found = firstBeyond([&](std::size_t j) { return sampleAt(j, spreadAt_(z, j)); }, *found);
    }
    return sampleOf(z);
}

/******************************************************************************/
/**
 * Samples lambda offspring from the current distribution into the population, x_k = m + sigma C^(1/2) z_k
 * (eq. 38 to 40). With mirrored sampling every second one takes the draw of the one before it with the
 * opposite sign. An algorithm that learns from the draws draws a sample beyond a bound anew (drawAnew()).
 */
void GSearchDistributionAlgorithm::sampleOffspring() {
    // The first iteration left the start individual behind the offspring
    population().resize(lambda_);
    drawn_.resize(lambda_);

    Gem::Hap::GNormalDistributionT<double> norm(0., 1.);
    std::vector<double> z(n_, 0.);

    for(std::size_t k = 0; k < lambda_; ++k) {
        const bool mirrors = k % 2 == 1 && samplesInPairs_();
        for(double &z_i : z) {
            z_i = mirrors ? -z_i : norm(gr_);
        }
        std::vector<double> x = sampleOf(z);

        // From a draw beyond a bound the update would learn the value of another point, the one on the
        // bound. It is drawn anew; if no draw lies inside, the individual stands at the bound
        if(learnsFromDraws_()) {
            if(maxRedraws_() != 0) {
                if(const auto beyond = firstBeyond([&x](std::size_t j) { return x[j]; })) {
                    x = drawAnew(*beyond);
                }
            }
            drawn_[k] = x;
            for(std::size_t j = 0; j < n_; ++j) {
                x[j] = withinBounds_(j, x[j]);
            }
        }

        // Write the sampled values into the individual. A bounded coordinate that overshot its range is
        // folded back into range by the genome on assignment (its farthest_ is infinite). The assignment
        // marks it due for evaluation.
        population().at(k)->setInternalFpValues(x, ActivityMode::ADAPTED);
    }
}

/******************************************************************************/
/**
 * The evaluations the next iteration requests: the offspring, and in the first iteration of a run the
 * start individual, which stands in the first slot until it is sampled anew, if it is due.
 *
 * @return The number of evaluations of the next iteration
 */
std::optional<std::uint64_t> GSearchDistributionAlgorithm::nextIterationEvaluations_() const {
    return lambda_ + (this->inFirstIteration() ? countDue(population() | std::views::take(1)) : 0);
}

/******************************************************************************/
/**
 * Submits the population to the one process consumer and waits for processed items. Mirrors the stock
 * EA's submission path (workOnPopulation reconciles the range in place): the slot of a failed
 * individual comes back with a copy of an evaluated one, so the population keeps its size; the
 * outcome says which slots these are. It is kept for the offspring alone.
 */
void GSearchDistributionAlgorithm::evaluatePopulation_() {
    outcome_ = this->workOnPopulation(0, this->size());
    outcome_.slots.resize(lambda_);
}

/******************************************************************************/
/**
 * Whether a slot of the outcome holds a copy of another offspring instead of the sample whose evaluation
 * failed.
 *
 * @param slot The position of the slot @return Whether it does
 */
bool GSearchDistributionAlgorithm::isFilled_(std::size_t slot) const {
    return slot < outcome_.slots.size() && outcome_.slots[slot].filled;
}

/** @brief Sets sigma and scales the path p_c_, which is measured in it @param sigma The new step size */
void GSearchDistributionAlgorithm::setStepSize_(double sigma) {
    for(double &p : p_c_) {
        p *= sigma_ / sigma;
    }
    sigma_ = sigma;
}

/** @brief The rounding error of coordinate j of the mean in the type of its parameter @param j The coordinate */
double GSearchDistributionAlgorithm::leastWidth_(std::size_t j) const {
    const auto of = []<typename T>(T mean) {
        using limits = std::numeric_limits<T>;
        return static_cast<double>((std::max)(limits::epsilon() / 2 * std::abs(mean),
                                              limits::min()));
    };
    return isDouble_(j) ? of(m_[j]) : of(static_cast<float>(m_[j]));
}

/** @brief Whether the parameter at position j is a double, else a float @param j The position */
bool GSearchDistributionAlgorithm::isDouble_(std::size_t j) const {
    // The coordinates stand in the order of internalFpValues(): the doubles, then the floats
    return j < population().front()->countParameters<double>(ActivityMode::ADAPTED);
}

/** @brief The value of coordinate j moved to the bound it lies beyond, if any @param j It @param value It */
double GSearchDistributionAlgorithm::withinBounds_(std::size_t j, double value) const {
    return std::clamp(value, limits_[j].lower, limits_[j].upper);
}

/** @brief A value of coordinate j as the type of its parameter holds it @param j It @param value The value */
double GSearchDistributionAlgorithm::asStored_(std::size_t j, double value) const {
    return isDouble_(j) ? value : static_cast<double>(static_cast<float>(value));
}

/** @brief The value below which a share of the numbers lies, linear between two (see the header) */
double GSearchDistributionAlgorithm::quantile_(std::vector<double> const &v, double share) {
    const double at = share * static_cast<double>(v.size() - 1);
    const auto below = static_cast<std::size_t>(at);
    const std::size_t above = (std::min)(below + 1, v.size() - 1);
    return v[below] + ((at - static_cast<double>(below)) * (v[above] - v[below]));
}

/******************************************************************************/
/** @brief The values of this iteration's samples, sorted (see the header) */
std::vector<double> GSearchDistributionAlgorithm::sampleValues_() const {
    std::vector<double> values;
    for(std::size_t i = 0; i < lambda_; ++i) {
        const double value = minOnlyTransformedFitness(*population()[i]);
        if(not isFilled_(i) && std::abs(value) < std::numeric_limits<double>::max()) {
            values.push_back(value);
        }
    }
    std::ranges::sort(values);
    return values;
}

/******************************************************************************/
/**
 * Adds the best and the median value of this iteration to the histories GEqualFunValues and
 * GStagnation look at, which keep the last fifth of the iterations, within limits. Every iteration
 * enters them, one without a valid value with the worst value there is, so that a search that finds
 * none ends as well.
 */
void GSearchDistributionAlgorithm::recordValues() {
    const std::vector<double> values = sampleValues_();
    constexpr double WORST = std::numeric_limits<double>::max();
    best_values_.push_back(values.empty() ? WORST : values.front());
    median_values_.push_back(values.empty() ? WORST : quantile_(values, 0.5));
    const std::size_t window =
        std::clamp<std::size_t>(this->attemptIteration_() / 5, nStagnationValues(), 20000);
    for(auto *const history : {&best_values_, &median_values_}) {
        if(history->size() > window) {
            history->erase(history->begin(), history->end() - static_cast<std::ptrdiff_t>(window));
        }
    }
}

/******************************************************************************/
/**
 * Returns the indices of the lambda offspring sorted best-first for selection. The copy of another
 * offspring in the slot of a failed evaluation is ranked behind every offspring that was evaluated,
 * in its order otherwise: it is no sample of the distribution, and as a copy it would take a second
 * weight for the point it copies.
 */
std::vector<std::size_t> GSearchDistributionAlgorithm::rankPopulation() {
    std::vector<std::size_t> idx(lambda_);
    std::ranges::iota(idx, 0);
    std::ranges::stable_sort(idx, GBestFirst{}, [this](std::size_t i) {
        return population().at(i).get();
    });
    const std::vector<double> penalties = penalties_();
    if(not penalties.empty()) {
        std::ranges::stable_sort(idx, {}, [&](std::size_t i) {
            return minOnlyTransformedFitness(*population()[i]) + penalties[i];
        });
    }
    std::ranges::stable_partition(idx, [this](std::size_t i) { return not isFilled_(i); });
    return idx;
}

/******************************************************************************/
/**
 * The steps y_i = (x_i - m) / sigma of the offspring (eq. 41), one for each weight. The copies in the slots of
 * failed evaluations stand behind the others and take no part, whatever the weight of their rank.
 *
 * @param ranked The positions of the offspring, best first
 * @return The steps, best first
 */
std::vector<std::vector<double>>
GSearchDistributionAlgorithm::stepsByRank(const std::vector<std::size_t> &ranked) const {
    const auto n_samples = static_cast<std::size_t>(
        std::ranges::count_if(ranked, [this](std::size_t i) { return not isFilled_(i); })
    );
    std::vector<std::vector<double>> steps((std::min)(weights_.size(), n_samples));
    for(std::size_t i = 0; i < steps.size(); ++i) {
        steps[i] = learnsFromDraws_()
                     ? drawn_.at(ranked[i])
                     : population().at(ranked[i])->internalFpValues(ActivityMode::ADAPTED);
        for(std::size_t j = 0; j < n_; ++j) {
            steps[i][j] = (steps[i][j] - m_[j]) / sigma_;
        }
    }
    return steps;
}

/******************************************************************************/
/**
 * Updates both evolution paths with the step of the mean, and the step size by its path.
 *
 * @param y_w The step of the mean in units of sigma
 * @return Whether the path of the rank-one update took the step (h_sigma). It is stalled while the step size
 * is far too small, so that the variances do not grow too fast
 */
bool GSearchDistributionAlgorithm::updatePaths(const std::vector<double> &y_w) {
    // The path of the step size, eq. 43
    const double cs_factor = std::sqrt(c_sigma_ * (2. - c_sigma_) * mu_eff_);
    const std::vector<double> z_w = whiten_(y_w);
    double ps_norm_sq = 0.;
    for(std::size_t j = 0; j < n_; ++j) {
        p_sigma_[j] = ((1. - c_sigma_) * p_sigma_[j]) + (cs_factor * z_w[j]);
        ps_norm_sq += p_sigma_[j] * p_sigma_[j];
    }
    const double ps_norm = std::sqrt(ps_norm_sq);

    // The path of the rank-one update, eq. 45
    const std::uint32_t gen = this->attemptIteration_() + 1;
    const double hsig_threshold =
        (1.4 + 2. / (static_cast<double>(n_) + 1.)) * chi_n_ *
        std::sqrt(1. - std::pow(1. - c_sigma_, 2. * static_cast<double>(gen)));
    const bool h_sigma = ps_norm < hsig_threshold;
    const double pc_factor = std::sqrt(c_c_ * (2. - c_c_) * mu_eff_);
    for(std::size_t j = 0; j < n_; ++j) {
        p_c_[j] = ((1. - c_c_) * p_c_[j]) + (h_sigma ? pc_factor * y_w[j] : 0.);
    }

    // The step size, eq. 44, guarded against under- and overflow
    sigma_ *= std::exp((c_sigma_ / d_sigma_) * (ps_norm / chi_n_ - 1.));
    if(not std::isfinite(sigma_) || sigma_ <= 0.) {
        sigma_ = settings().initial_sigma;
    }
    return h_sigma;
}

/******************************************************************************/
/**
 * Performs the mean / sigma / C / path updates from the ranked offspring.
 *
 * @param ranked The positions of the offspring, best first; at least mu of them were evaluated
 */
void GSearchDistributionAlgorithm::updateDistribution(const std::vector<std::size_t> &ranked) {
    const std::vector<std::vector<double>> steps = stepsByRank(ranked);

    // The step of the mean (eq. 41, 42) is formed from the steps of the samples, which are small where the
    // samples lie together. As the difference of two means it would hold their rounding, which is of the
    // size of the mean and not of sigma, and which the division by a small sigma blows up.
    std::vector<double> y_w(n_, 0.);
    for(std::size_t i = 0; i < mu_; ++i) {
        for(std::size_t j = 0; j < n_; ++j) {
            y_w[j] += weights_[i] * steps[i][j];
        }
    }
    for(std::size_t j = 0; j < n_; ++j) {
        m_[j] += sigma_ * y_w[j];
    }

    // The matrix, eq. 46 and 47; delta(h_sigma) makes up for the variance a stalled path does not add
    const bool h_sigma = updatePaths(y_w);
    learnCovariance_(steps, h_sigma ? 0. : c_c_ * (2. - c_c_));
}

/******************************************************************************/
/**
 * The actual business logic performed during each iteration.
 */
//! [algo-ea:sepcma-cycle]
Fitness GSearchDistributionAlgorithm::cycleLogic_() {
    // 1) Sample lambda offspring from the current distribution. The start individual, whose slot
    // they take, goes behind them in the first iteration of a run.
    std::unique_ptr<Genome::GGenome> start;
    if(this->inFirstIteration()) {
        start = population().at(0)->clone();
    }
    sampleOffspring();
    if(start) {
        population().push_back(std::move(start));
    }

    // 2) Evaluate the population through the one process consumer.
    evaluatePopulation_();

    // 3) Rank and select; update the search distribution. The update needs mu different samples:
    // with fewer the copies would pull the mean and shrink the variances, so the distribution
    // stays as it is and the next iteration samples from it again.
    recordValues();
    if(outcome_.count(Gem::Courtier::SlotState::EVALUATED) >= mu_) {
        updateDistribution(rankPopulation());
    }

    // 4) Report the best fitness of this iteration by the first criterion, the start included.
    return bestFitness(population());
}
//! [algo-ea:sepcma-cycle]

/******************************************************************************/
/**
 * @brief The iterations whose best values are compared, 10 + ceil(30 n / lambda)
 * @return Their number
 */
std::size_t GSearchDistributionAlgorithm::nComparedValues() const {
    return 10 + ((30 * n_) + lambda_ - 1) / lambda_;
}

/**
 * @brief The iterations before a search can count as stagnating, 120 + 30 n / lambda
 * @return Their number
 */
std::size_t GSearchDistributionAlgorithm::nStagnationValues() const {
    return 120 + ((30 * n_) / lambda_);
}

/******************************************************************************/
/**
 * @brief Reached when the distribution is that narrow
 * @param search The algorithm
 * @return The halt
 */
std::optional<Halt> GSearchDistributionAlgorithm::GTolX::checkAlgorithm_(
    GSearchDistributionAlgorithm const &search,
    HaltContext const & /*now*/
) {
    constexpr double LEAST_WIDTH = 1e-12; // in units of the initial one
    const double least = LEAST_WIDTH * search.settings().initial_sigma;
    if(not std::ranges::all_of(
           std::views::iota(std::size_t{0}, search.n_),
           [&search, least](std::size_t j) {
               return search.sigma_ * std::sqrt(search.variance_(j)) < least &&
                      search.sigma_ * std::abs(search.p_c_[j]) < least;
           }
       )) {
        return std::nullopt;
    }
    return this->endWithAction("the search has converged to 1e-12 of its initial width");
}

/******************************************************************************/
/**
 * @brief Reached when the last best values are the same
 * @param search The algorithm
 * @return The halt
 */
std::optional<Halt> GSearchDistributionAlgorithm::GEqualFunValues::checkAlgorithm_(
    GSearchDistributionAlgorithm const &search,
    HaltContext const & /*now*/
) {
    const std::vector<double> &values = search.best_values_;
    const std::size_t n_compared = search.nComparedValues();
    if(values.size() < n_compared ||
       not std::ranges::all_of(
           values | std::views::reverse | std::views::take(n_compared),
           [&values](double v) { return v == values.back(); }
       )) {
        return std::nullopt;
    }
    return this->endWithAction(
        std::format("the best values of the last {} iterations are all the same", n_compared)
    );
}

/******************************************************************************/
namespace {
/**
 * @brief The median of some numbers, without sorting them all: a long search asks for it in every
 * iteration
 * @param v They, at least one @return It; between the two in the middle, if their number is even
 */
double medianOf(std::vector<double> v) {
    const auto middle = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::ranges::nth_element(v, middle);
    if(v.size() % 2 == 1) {
        return *middle;
    }
    const double below = *std::max_element(v.begin(), middle);
    return below + (0.5 * (*middle - below));
}

/**
 * @brief Whether the median of the last 30 % of the values is not better than that of the first 30
 * %
 * @param values The values of the last iterations, in their order @return Whether it is not
 */
bool stagnates(std::vector<double> const &values) {
    const auto n = static_cast<std::ptrdiff_t>(0.3 * static_cast<double>(values.size()));
    return medianOf({values.end() - n, values.end()}) >=
           medianOf({values.begin(), values.begin() + n});
}
} // namespace

/******************************************************************************/
/** @brief Reached when the values improve no more @param search The algorithm @return The halt */
std::optional<Halt> GSearchDistributionAlgorithm::GStagnation::checkAlgorithm_(
    GSearchDistributionAlgorithm const &search,
    HaltContext const & /*now*/
) {
    if(search.best_values_.size() < search.nStagnationValues() ||
       not stagnates(search.best_values_) || not stagnates(search.median_values_)) {
        return std::nullopt;
    }
    return this->endWithAction(
        std::format(
            "the values have become no better over the last {} iterations",
            search.best_values_.size()
        )
    );
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
