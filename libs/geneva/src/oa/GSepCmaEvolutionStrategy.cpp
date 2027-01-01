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

#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"

#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <vector>

#include "common/GChecks.hpp"

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GSepCmaEvolutionStrategy) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
namespace {
/**
 * @brief Refuses more parents than offspring
 * @param mu The setting mu @param lambda The number of offspring in effect
 */
void checkParentsFit(std::size_t mu, std::size_t lambda) {
    Gem::Common::checkThat(
        mu <= lambda,
        "mu is ",
        mu,
        "; it must be at most lambda (",
        lambda,
        "), or 0 for lambda/2"
    );
}
} // namespace

/******************************************************************************/
/** @brief The default constructor: registers the halt criteria of the algorithm */
GSepCmaEvolutionStrategy::GSepCmaEvolutionStrategy() {
    this->registerOwnHaltCriterion_(std::make_shared<GTolX>());
    this->registerOwnHaltCriterion_(std::make_shared<GEqualFunValues>());
    this->registerOwnHaltCriterion_(std::make_shared<GStagnation>());
}

/******************************************************************************/
/**
 * Refuses settings that do not fit: the base's and a mu above lambda (above an automatic lambda, which
 * depends on the problem, when the run starts).
 */
void GSepCmaEvolutionStrategySettings::check() const {
    GSearchDistributionSettings::check();
    if(lambda != 0) {
        checkParentsFit(mu, lambda);
    }
    submission.checkWaitsForAll("sep-CMA-ES");
}

/******************************************************************************/
/**
 * Resets the settings of this population to what was configured when optimize() was issued.
 */
void GSepCmaEvolutionStrategy::resetToOptimizationStart_() {
    c_diag_.clear();
    GSearchDistributionAlgorithm::resetToOptimizationStart_();
}

/******************************************************************************/
/**
 * The weights ln(mu + 1/2) - ln i of the mu parents, which equal the tutorial's ln((lambda+1)/2) - ln i for
 * mu = lambda/2 and an even lambda.
 *
 * @return The weights before their normalization
 */
std::vector<double> GSepCmaEvolutionStrategy::rawWeights_() const {
    const std::size_t mu =
        settings_.mu != 0 ? grownSize_(settings_.mu, attemptGrowth_()) : lambda_ / 2;
    checkParentsFit(mu, lambda_); // lambda may be automatic
    std::vector<double> weights;
    for(std::size_t i = 1; i <= mu; ++i) {
        weights.push_back(
            std::log(static_cast<double>(mu) + 0.5) - std::log(static_cast<double>(i))
        );
    }
    return weights;
}

/******************************************************************************/
/**
 * The rates of the diagonal update. c_c = 4/(n+4) is that of Ros & Hansen (PPSN 2008), who also scale the
 * learning rates of the full matrix by (n+2)/3: the diagonal model learns its variances about n times faster,
 * which is why it converges fast at very high n. The rank-mu rate of the full matrix is that of version 1
 * of Hansen's tutorial (arXiv:1604.00772v1, 2016; version 2 of 2023 changes it).
 */
void GSepCmaEvolutionStrategy::setCovarianceRates_() {
    const auto n = static_cast<double>(n_);
    c_c_ = 4. / (n + 4.);
    const double c_mu_full =
        (std::min)(1. - c_1_, 2. * (mu_eff_ - 2. + 1. / mu_eff_) / ((n + 2.) * (n + 2.) + mu_eff_));
    const double sep_factor = (n + 2.) / 3.;
    c_1_ = (std::min)(1., c_1_ * sep_factor);
    c_mu_ = (std::min)(1. - c_1_, c_mu_full * sep_factor);
}

/******************************************************************************/
/**
 * Checks that the covariance -- seeded by initRunState_() or held by the checkpoint of a resumed run --
 * fits the genome, besides the work of the base.
 */
void GSepCmaEvolutionStrategy::init() {
    GSearchDistributionAlgorithm::init();
    Gem::Common::checkThat(
        c_diag_.size() == n_,
        "The covariance does not fit the population: ",
        n_,
        " floating point parameters, ",
        c_diag_.size(),
        " variances"
    );
}

/******************************************************************************/
/**
 * Builds the run state of a new run: that of the base and a unit covariance.
 */
void GSepCmaEvolutionStrategy::initRunState_() {
    GSearchDistributionAlgorithm::initRunState_();
    c_diag_.assign(n_, 1.);
}

/******************************************************************************/
/** @brief sqrt(C) z, element by element @param z A standard normal draw @return The step */
std::vector<double> GSepCmaEvolutionStrategy::spread_(const std::vector<double> &z) const {
    std::vector<double> y(n_);
    for(std::size_t j = 0; j < n_; ++j) {
        y[j] = std::sqrt(c_diag_[j]) * z[j];
    }
    return y;
}

/** @brief y / sqrt(C), element by element @param y A step @return The draw it comes from */
std::vector<double> GSepCmaEvolutionStrategy::whiten_(const std::vector<double> &y) const {
    std::vector<double> z(n_);
    for(std::size_t j = 0; j < n_; ++j) {
        z[j] = y[j] / std::sqrt(c_diag_[j]);
    }
    return z;
}

/******************************************************************************/
/**
 * The rank-one and rank-mu update of the diagonal (none with use_diagonal_cma false).
 *
 * @param steps The steps of the parents, best first
 * @param delta_h What makes up for the variance a stalled path does not add
 */
void GSepCmaEvolutionStrategy::learnCovariance_(
    const std::vector<std::vector<double>> &steps,
    double delta_h
) {
    if(not settings_.use_diagonal_cma) {
        return;
    }
    for(std::size_t j = 0; j < n_; ++j) {
        double rank_mu = 0.;
        for(std::size_t i = 0; i < steps.size(); ++i) {
            rank_mu += weights_[i] * steps[i][j] * steps[i][j];
        }
        c_diag_[j] = ((1. - c_1_ - c_mu_) * c_diag_[j]) +
                     (c_1_ * (p_c_[j] * p_c_[j] + delta_h * c_diag_[j])) + (c_mu_ * rank_mu);
    }
    rescaleDistribution();
}

/******************************************************************************/
/**
 * Scales sigma and C so that the largest variance is 1, and widens each coordinate that has become too
 * narrow for its parameter.
 *
 * Samples depend on the standard deviations sigma * sqrt(c_j) alone. Without the scaling sigma and C
 * drift apart without limit, their products unchanged, until one of them overflows. The path p_c is
 * measured in units of sigma and is scaled with it.
 *
 * A coordinate narrower than the rounding error of its mean has the mean as every sample. It then adds
 * nothing to p_sigma, which CSA takes for steps that are too short, so that sigma shrinks for ever; and
 * without a step of its own it never moves again, whatever the function asks for later. Hansen's
 * tutorial ends a run in that state (section B.3, NoEffectCoord), but the other coordinates may
 * have a long way to go. Here the coordinate keeps the
 * rounding error as its standard deviation, half to one unit in the last place: enough to go on.
 */
void GSepCmaEvolutionStrategy::rescaleDistribution() {
    std::vector<double> width(n_);
    for(std::size_t j = 0; j < n_; ++j) {
        width[j] = (std::max)(sigma_ * std::sqrt(c_diag_[j]), leastWidth_(j));
    }

    const double widest = std::ranges::max(width);
    for(std::size_t j = 0; j < n_; ++j) {
        const double ratio = width[j] / widest;
        c_diag_[j] = (std::max)(ratio * ratio, 1.e-300); // sqrt(C) stays well-defined
    }
    setStepSize_(widest);
}

/******************************************************************************/
/**
 * Changes this algorithm for the standard tests: the base's change, the initial sigma and the
 * diagonal-CMA switch.
 *
 * @return Whether the algorithm was changed (always true)
 */
bool GSepCmaEvolutionStrategy::modifyForTest() {
    GSearchDistributionAlgorithm::modifyForTest();
    settings_.initial_sigma = settings_.initial_sigma + 0.1;
    settings_.use_diagonal_cma = not settings_.use_diagonal_cma;
    return true;
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
