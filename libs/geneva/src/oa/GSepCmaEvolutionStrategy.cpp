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

#include "hap/GRandomDistributionsT.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
#include <tuple>
#include <utility>
#include <vector>

#include "common/GChecks.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "geneva/GPersonalityTraits.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GPopulationTools.hpp"

#include "GUserUnits.hpp"

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GSepCmaEvolutionStrategy) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

using Gem::Geneva::ActivityMode;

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
/**
 * The default constructor. We start with a single individual; the population is grown to lambda
 * offspring in adjustPopulation_() once the dimension n is known.
 */
GSepCmaEvolutionStrategy::GSepCmaEvolutionStrategy() {
    // A sep-CMA-ES is not a parent/child population: there is just a search distribution sampled into
    // lambda offspring. We start small; adjustPopulation_() grows the population to lambda at setup.
    this->setConfiguredPopulationSize(1);
}

/******************************************************************************/
/**
 * Refuses settings that do not fit: the base's, a lambda of 1 to 3, a mu above lambda (above an automatic
 * lambda, which depends on the problem, when the run starts) and an initial step size that is not
 * positive.
 */
void GSepCmaEvolutionStrategySettings::check() const {
    GOptimizationAlgorithmSettings::check();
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
    if(lambda != 0) {
        checkParentsFit(mu, lambda);
    }
    submission.checkWaitsForAll("sep-CMA-ES");
}

/******************************************************************************/

/******************************************************************************/

/******************************************************************************/

/******************************************************************************/

/******************************************************************************/

/******************************************************************************/

/******************************************************************************/

/******************************************************************************/

/******************************************************************************/

/******************************************************************************/

/******************************************************************************/

double GSepCmaEvolutionStrategy::sigma() const {
    return sigma_;
}

/******************************************************************************/
/**
 * Resets the settings of this population to what was configured when optimize() was issued.
 */
void GSepCmaEvolutionStrategy::resetToOptimizationStart_() {
    n_ = 0;
    sigma_ = 0.;
    m_.clear();
    c_diag_.clear();
    p_sigma_.clear();
    p_c_.clear();
    mu_eff_ = 0.;
    c_sigma_ = d_sigma_ = c_c_ = c_1_ = c_mu_ = chi_n_ = 0.;
    weights_.clear();

    GOptimizationAlgorithmT<GSepCmaEvolutionStrategy>::resetToOptimizationStart_();
}

/******************************************************************************/
/**
 * Determines the dimension n_ from the first individual. No parameter bounds are needed: the strategy
 * works in the normalized internal coordinate and an out-of-range sample is folded back into range by the
 * genome on assignment (no clamping in the algorithm).
 */
void GSepCmaEvolutionStrategy::determineDimension() {
    n_ = this->requireFloatingPointGenome_("sep-CMA-ES");
}

/******************************************************************************/
/**
 * Derives lambda, mu, the recombination weights and all dimension-scaled strategy constants once the
 * dimension n_ is known.
 *
 * Constant choices follow Hansen, "The CMA Evolution Strategy: A Tutorial" (arXiv:1604.00772v1,
 * 2016; version 2 of 2023 changes the rank-mu rate), except c_c = 4/(n+4), which is that of Ros &
 * Hansen (PPSN 2008), and the weights ln(mu + 1/2) - ln i, which equal the tutorial's
 * ln((lambda+1)/2) - ln i for mu = lambda/2 and an even lambda. The separable (diagonal)
 * modification of Ros & Hansen scales the rank-1/rank-mu learning rates by the sep-CMA factor
 * (n+2)/3 so that the whole update is O(n). These are the canonical defaults; they carry the 1/n
 * and 1/sqrt(n) dimension scalings the stock self-adaptive ES lacks.
 */
void GSepCmaEvolutionStrategy::setUpStrategyParameters() {
    const auto n = static_cast<double>(n_);

    // --- lambda (population size). Textbook default 4 + floor(3 ln n). -----------
    lambda_ = settings_.lambda != 0 ? settings_.lambda
                                    : static_cast<std::size_t>(4 + std::floor(3. * std::log(n)));

    // --- mu (parents) and the positive log recombination weights ----------------
    mu_ = settings_.mu != 0 ? settings_.mu : lambda_ / 2;
    checkParentsFit(mu_, lambda_); // lambda may be automatic

    // Preliminary (unnormalized) weights w_i' = ln(mu + 0.5) - ln(i), i = 1..mu .
    weights_.assign(mu_, 0.);
    double w_sum = 0.;
    double w_sq_sum = 0.;
    for(std::size_t i = 0; i < mu_; ++i) {
        double const w =
            std::log(static_cast<double>(mu_) + 0.5) - std::log(static_cast<double>(i + 1));
        weights_[i] = w;
        w_sum += w;
    }
    // Normalize so that sum(w_i) = 1 .
    for(double &w : weights_) {
        w /= w_sum;
    }
    for(double const w : weights_) {
        w_sq_sum += w * w;
    }
    // Variance-effective selection mass mu_eff = 1 / sum(w_i^2) .
    mu_eff_ = 1. / w_sq_sum;

    // --- step-size control (CSA) ------------------------------------------------
    // c_sigma ~ (mu_eff + 2) / (n + mu_eff + 5)  -- O(1/n) cumulation rate.
    c_sigma_ = (mu_eff_ + 2.) / (n + mu_eff_ + 5.);
    // damping d_sigma = 1 + 2*max(0, sqrt((mu_eff-1)/(n+1)) - 1) + c_sigma .
    d_sigma_ = 1. + (2. * (std::max)(0., std::sqrt((mu_eff_ - 1.) / (n + 1.)) - 1.)) + c_sigma_;

    // --- covariance adaptation (separable / diagonal) ---------------------------
    // c_c ~ 4/n -- O(1/n) cumulation rate for the rank-1 path.
    c_c_ = 4. / (n + 4.);
    // Full-CMA learning rates ...
    double const c_1_full = 2. / ((n + 1.3) * (n + 1.3) + mu_eff_);
    double const c_mu_full =
        (std::min)(1. - c_1_full,
                   2. * (mu_eff_ - 2. + 1. / mu_eff_) / ((n + 2.) * (n + 2.) + mu_eff_));
    // ... scaled up by the sep-CMA factor (n+2)/3 (Ros & Hansen 2008). This makes the diagonal model
    // learn variances ~n times faster than full CMA would, which is exactly why sep-CMA converges fast
    // at very high n.
    const double sep_factor = (n + 2.) / 3.;
    c_1_ = (std::min)(1., c_1_full * sep_factor);
    c_mu_ = (std::min)(1. - c_1_, c_mu_full * sep_factor);

    // E[||N(0,I)||] ~ sqrt(n) (1 - 1/(4n) + 1/(21 n^2)) .
    chi_n_ = std::sqrt(n) * (1. - 1. / (4. * n) + 1. / (21. * n * n));
}

/******************************************************************************/
/**
 * Sizes the population to lambda offspring and seeds the search distribution. Runs at setup, BEFORE
 * setIndividualPersonalities() and init(), so every slot (including the freshly cloned ones) receives a
 * personality.
 */
void GSepCmaEvolutionStrategy::adjustPopulation_() {
    // Determine the dimension n from the first individual (the base refuses a run without one),
    // then derive lambda/mu/weights/constants.
    determineDimension();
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
void GSepCmaEvolutionStrategy::init() {
    GOptimizationAlgorithmT<GSepCmaEvolutionStrategy>::init();

    Gem::Common::checkThat(
        m_.size() == n_ && c_diag_.size() == n_ && p_sigma_.size() == n_ && p_c_.size() == n_,
        "The distribution state does not fit the population: ",
        n_,
        " floating point parameters, a mean of ",
        m_.size()
    );
    farthest_ = farthestInternalValues(*population().at(0));
}

/******************************************************************************/
/**
 * Builds the run state of a new run: the distribution is centred on the first individual, with the
 * initial step size, a unit diagonal covariance and empty evolution paths. The initial step size is a
 * dimensionless fraction of the parameter range: parameters live in the normalized internal
 * coordinate (interval width 1), so settings_.initial_sigma is used directly.
 */
void GSepCmaEvolutionStrategy::initRunState_() {
    GOptimizationAlgorithmT<GSepCmaEvolutionStrategy>::initRunState_();

    m_ = population().at(0)->internalFpValues(ActivityMode::ADAPTED);
    sigma_ = settings_.initial_sigma;
    c_diag_.assign(n_, 1.);
    p_sigma_.assign(n_, 0.);
    p_c_.assign(n_, 0.);
}

/******************************************************************************/
/**
 * Samples lambda offspring from the current distribution into the population.
 *   x_k = m + sigma * sqrt(C) o N(0,I)
 */
void GSepCmaEvolutionStrategy::sampleOffspring() {
    // The first iteration left the start individual behind the offspring
    population().resize(lambda_);

    Gem::Hap::GNormalDistributionT<double> norm(0., 1.);
    std::vector<double> z(n_, 0.); // current standard-normal draw; mirrored on the odd offspring

    for(std::size_t k = 0; k < lambda_; ++k) {
        // Mirrored sampling (Brockhoff et al. 2010; with weighted recombination Auger et al. 2011):
        // offspring come in antithetic pairs x = m +/- sigma*sqrt(C)*z. Every pair is mirrored; the
        // pairwise selection of Auger et al. is not applied (see the class documentation).
        if(k % 2 == 0) {
            for(std::size_t i = 0; i < n_; ++i) {
                z[i] = norm(gr_);
            }
        }
        else {
            for(std::size_t i = 0; i < n_; ++i) {
                z[i] = -z[i];
            }
        }
        std::vector<double> x(n_);
        for(std::size_t i = 0; i < n_; ++i) {
            // A search that crosses a large part of its type takes steps of that size: a sample
            // beyond the type is held at its end
            x[i] = std::clamp(
                m_[i] + (sigma_ * std::sqrt(c_diag_[i]) * z[i]),
                -farthest_[i],
                farthest_[i]
            );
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
std::optional<std::uint64_t> GSepCmaEvolutionStrategy::nextIterationEvaluations_() const {
    return lambda_ + (this->inFirstIteration() ? countDue(population() | std::views::take(1)) : 0);
}

/******************************************************************************/
/**
 * Submits the population to the one process consumer and waits for processed items. Mirrors the stock
 * EA's submission path (workOnPopulation reconciles the range in place): the slot of a failed
 * individual comes back with a copy of an evaluated one, so the population keeps its size; the
 * outcome says which slots these are. It is kept for the offspring alone.
 */
void GSepCmaEvolutionStrategy::evaluatePopulation_() {
    outcome_ = this->workOnPopulation(0, this->size());
    outcome_.slots.resize(lambda_);
}

/******************************************************************************/
/**
 * Returns the indices of the lambda offspring sorted best-first for selection. The copy of another
 * offspring in the slot of a failed evaluation is ranked behind every offspring that was evaluated,
 * in its order otherwise: it is no sample of the distribution, and as a copy it would take a second
 * weight for the point it copies.
 */
std::vector<std::size_t> GSepCmaEvolutionStrategy::rankPopulation() const {
    std::vector<std::size_t> idx(lambda_);
    std::ranges::iota(idx, 0);
    std::ranges::stable_sort(idx, GBestFirst{}, [this](std::size_t i) {
        return population().at(i).get();
    });
    std::ranges::stable_partition(idx, [this](std::size_t i) {
        return i >= outcome_.slots.size() || not outcome_.slots[i].filled;
    });
    return idx;
}

/******************************************************************************/
/**
 * Performs the mean / sigma / C / path updates from the ranked offspring.
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent numeric kernel: the textbook (sep-)CMA-ES update sequence (weighted-mean recombination -> CSA evolution path -> rank-1 path with h_sigma stall guard -> step-size update -> diagonal covariance update), each phase consuming the previous phase's output (m_old, y_w, sigma_old, ...); splitting would scatter one tightly sequential algorithm
void GSepCmaEvolutionStrategy::updateDistribution(const std::vector<std::size_t> &ranked) {
    // The ranking has lambda >= mu entries, and the mu weights are positive and sum to 1
    const std::size_t mu = mu_;

    // --- weighted recombination of the mu best -> new mean ----------------------
    std::vector<std::vector<double>> selected(mu);
    for(std::size_t i = 0; i < mu; ++i) {
        selected[i] = population().at(ranked[i])->internalFpValues(ActivityMode::ADAPTED);
    }

    // The step of the mean is formed from the steps of the samples, which are small where the samples lie
    // together. As the difference of two means it would hold their rounding, which is of the size of
    // the mean and not of sigma, and which the division by a small sigma blows up.
    const std::vector<double> m_old = m_;
    std::vector<double> step(n_, 0.);
    for(std::size_t i = 0; i < mu; ++i) {
        for(std::size_t j = 0; j < n_; ++j) {
            step[j] += weights_[i] * (selected[i][j] - m_old[j]);
        }
    }

    // y_w = (m - m_old) / sigma  -- the weighted mean step in N(0,I) units
    std::vector<double> y_w(n_, 0.);
    for(std::size_t j = 0; j < n_; ++j) {
        m_[j] = m_old[j] + step[j];
        y_w[j] = step[j] / sigma_;
    }

    // --- CSA step-size path: p_sigma = (1-c_sigma) p_sigma
    //                                 + sqrt(c_sigma(2-c_sigma) mu_eff) C^{-1/2} y_w
    // For the diagonal model C^{-1/2} y_w  =  y_w / sqrt(C) component-wise.
    const double cs_factor = std::sqrt(c_sigma_ * (2. - c_sigma_) * mu_eff_);
    double ps_norm_sq = 0.;
    for(std::size_t j = 0; j < n_; ++j) {
        p_sigma_[j] =
            ((1. - c_sigma_) * p_sigma_[j]) + (cs_factor * (y_w[j] / std::sqrt(c_diag_[j])));
        ps_norm_sq += p_sigma_[j] * p_sigma_[j];
    }
    const double ps_norm = std::sqrt(ps_norm_sq);

    // --- rank-1 path p_c, with the h_sigma stalling switch ----------------------
    // h_sigma guards the rank-1 update against an over-long step early on.
    const std::uint32_t gen = this->iteration() + 1;
    double const hsig_threshold =
        (1.4 + 2. / (static_cast<double>(n_) + 1.)) * chi_n_ *
        std::sqrt(1. - std::pow(1. - c_sigma_, 2. * static_cast<double>(gen)));
    bool const h_sigma = ps_norm < hsig_threshold;

    const double pc_factor = std::sqrt(c_c_ * (2. - c_c_) * mu_eff_);
    for(std::size_t j = 0; j < n_; ++j) {
        p_c_[j] = ((1. - c_c_) * p_c_[j]) + (h_sigma ? pc_factor * y_w[j] : 0.);
    }

    // --- step-size update (CSA): sigma *= exp( c_sigma/d_sigma * (||p_sigma||/chi_n - 1) )
    // Capture the sigma that actually generated this generation's samples BEFORE the
    // CSA update: the rank-mu covariance update below must normalize the sample steps
    // by that sigma_old (as the rank-1 path does via y_w), not by the just-updated value.
    const double sigma_old = sigma_;
    sigma_ *= std::exp((c_sigma_ / d_sigma_) * (ps_norm / chi_n_ - 1.));

    // --- diagonal covariance update (rank-1 + rank-mu) --------------------------
    if(settings_.use_diagonal_cma) {
        // Loss-of-variance compensation when h_sigma == 0.
        double const delta_hsig = (1. - (h_sigma ? 1. : 0.)) * c_c_ * (2. - c_c_);
        for(std::size_t j = 0; j < n_; ++j) {
            double rank_mu = 0.;
            for(std::size_t i = 0; i < mu; ++i) {
                double const yj = (selected[i][j] - m_old[j]) / sigma_old;
                rank_mu += weights_[i] * yj * yj;
            }
            c_diag_[j] = ((1. - c_1_ - c_mu_) * c_diag_[j]) +
                         (c_1_ * (p_c_[j] * p_c_[j] + delta_hsig * c_diag_[j])) + (c_mu_ * rank_mu);
        }
    }

    // Guard sigma against under-/overflow.
    if(not std::isfinite(sigma_) || sigma_ <= 0.) {
        sigma_ = settings_.initial_sigma;
    }
    if(settings_.use_diagonal_cma) {
        rescaleDistribution();
    }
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
 * tutorial ends a run in that state (section B.3, NoEffectCoord). Here the coordinate keeps the
 * rounding error as its standard deviation, half to one unit in the last place: enough to go on.
 */
void GSepCmaEvolutionStrategy::rescaleDistribution() {
    // The coordinates stand in the order of internalFpValues(): the doubles, then the floats
    const std::size_t n_double =
        population().front()->countParameters<double>(ActivityMode::ADAPTED);
    const auto least_width = []<typename T>(T mean) {
        using limits = std::numeric_limits<T>;
        return static_cast<double>((std::max)(limits::epsilon() / 2 * std::abs(mean),
                                              limits::min()));
    };

    std::vector<double> width(n_);
    for(std::size_t j = 0; j < n_; ++j) {
        width[j] =
            (std::max)(sigma_ * std::sqrt(c_diag_[j]),
                       j < n_double ? least_width(m_[j]) : least_width(static_cast<float>(m_[j])));
    }

    const double widest = std::ranges::max(width);
    for(std::size_t j = 0; j < n_; ++j) {
        const double ratio = width[j] / widest;
        c_diag_[j] = (std::max)(ratio * ratio, 1.e-300); // sqrt(C) stays well-defined
        p_c_[j] *= sigma_ / widest;
    }
    sigma_ = widest;
}

/******************************************************************************/
/**
 * The actual business logic performed during each iteration.
 */
//! [algo-ea:sepcma-cycle]
Fitness GSepCmaEvolutionStrategy::cycleLogic_() {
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
    if(outcome_.count(Gem::Courtier::SlotState::EVALUATED) >= mu_) {
        updateDistribution(rankPopulation());
    }

    // 4) Report the best fitness of this iteration by the first criterion, the start included.
    return bestFitness(population());
}
//! [algo-ea:sepcma-cycle]

/******************************************************************************/
/**
 * Changes this algorithm for the standard tests: the base's change, the initial sigma and the
 * diagonal-CMA switch.
 *
 * @return Whether the algorithm was changed (always true)
 */
bool GSepCmaEvolutionStrategy::modifyForTest() {
    GOptimizationAlgorithmBase::modifyForTest();
    settings_.initial_sigma = settings_.initial_sigma + 0.1;
    settings_.use_diagonal_cma = not settings_.use_diagonal_cma;
    return true;
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
