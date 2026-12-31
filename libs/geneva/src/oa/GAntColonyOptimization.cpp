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

#include "geneva/oa/GAntColonyOptimization.hpp"

#include "hap/GRandomDistributionsT.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <random>
#include <ranges>
#include <span>
#include <tuple>
#include <vector>

#include "common/GChecks.hpp"
#include "common/GEnumerate.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "geneva/GPersonalityTraits.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GPopulationTools.hpp"

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GAntColonyOptimization) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

using Gem::Geneva::ActivityMode;

/******************************************************************************/
/**
 * Refuses settings that do not fit: the base's, an archive of fewer than two solutions, no ants, and
 * a q below 1e-150 or an xi that is not positive.
 */
void GAntColonyOptimizationSettings::check() const {
    GOptimizationAlgorithmSettings::check();
    Gem::Common::checkThat(
        archive_size >= 2,
        "archive_size is ",
        archive_size,
        "; it must be at least 2"
    );
    Gem::Common::checkThat(n_ants > 0, "n_ants is ", n_ants, "; it must be at least 1");
    // The weights divide by 2 (q archive_size)^2, which is 0 for a smaller q; long before, only the best
    // solution is chosen
    Gem::Common::checkThat(q >= 1e-150, "q is ", q, "; it must be at least 1e-150");
    Gem::Common::checkThat(xi > 0., "xi is ", xi, "; it must be > 0");
    submission.checkWaitsForAll("ant colony optimization");
}

/******************************************************************************/
/**
 * The nominal size of the population: the archive size k.
 *
 * @return The archive size
 */
std::size_t GAntColonyOptimization::configuredPopulationSize_() const {
    return settings_.archive_size;
}

/******************************************************************************/
/**
 * Resets the settings of this population to what was configured when optimize() was issued.
 */
void GAntColonyOptimization::resetToOptimizationStart_() {
    n_fp_parms_ = 0;
    archive_.clear();
    archive_choice_ = {};

    GOptimizationAlgorithmT<GAntColonyOptimization>::resetToOptimizationStart_();
}

/******************************************************************************/
/**
 * Sizes the population to the archive size k and does error checks. Runs at setup, BEFORE
 * setIndividualPersonalities() and init(), so every slot (including the freshly cloned ones) receives a
 * personality. The working population hosts the k seed solutions for the first evaluation (and,
 * thereafter, the m ants in its first m slots).
 */
void GAntColonyOptimization::adjustPopulation_() {
    if(settings_.n_ants > settings_.archive_size) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The number of ants (" << settings_.n_ants << ") exceeds the archive size ("
            << settings_.archive_size << ")." << '\n'
        );
    }

    this->leaveOutRepeatedGiven_(1);
    this->resizePopulation_(settings_.archive_size, SlotFill::CLONE);
}

/******************************************************************************/
/**
 * Does some preparatory work before every start of a run: determines the floating-point parameter
 * count, computes the ranked selection probabilities and checks the archive against k and the genome.
 * The archive of a new run is empty (its first iteration fills it, see initRunState_()); a resumed run
 * goes on with the archive of its checkpoint.
 */
void GAntColonyOptimization::init() {
    GOptimizationAlgorithmT<GAntColonyOptimization>::init();

    // ACOR samples in the normalized internal coordinate (boundary-agnostic): a bounded parameter occupies
    // the unit interval and an out-of-range sample is folded back by the genome on assignment, so only the
    // count of active floating point parameters is needed.
    n_fp_parms_ = this->requireFloatingPointGenome_("Ant Colony Optimization");

    computeSelectionProbabilities();
    Gem::Common::checkThat(
        archive_.empty() ||
            (archive_.size() == settings_.archive_size &&
             std::ranges::all_of(
                 archive_,
                 [this](ACOSolution const &sol) { return sol.parms.size() == n_fp_parms_; }
             )),
        "The archive does not fit the population: expected ",
        settings_.archive_size,
        " solutions with ",
        n_fp_parms_,
        " floating point parameters, found ",
        archive_.size(),
        " solutions."
    );
}

/******************************************************************************/
/**
 * Builds the run state of a new run: seeds the initial archive into the first k population slots (the
 * first ones keep the individuals the run was given; the rest are randomized uniformly inside the box).
 */
void GAntColonyOptimization::initRunState_() {
    GOptimizationAlgorithmT<GAntColonyOptimization>::initRunState_();
    seedInitialArchive();
}

/******************************************************************************/
/**
 * Seeds the k initial candidates into the first k population slots: the first ones keep the individuals
 * the run was given unchanged, the others are randomized uniformly within the parameter bounds. The
 * archive itself starts EMPTY and is sized to k here; it is filled from those slots once the first
 * cycleLogic_() iteration has evaluated them (an unevaluated seed has no fitness to be ranked by).
 */
void GAntColonyOptimization::seedInitialArchive() {
    archive_.clear();
    archive_.setMaxSize(settings_.archive_size);

    // The first members are the individuals given and stay untouched; the others are drawn within the
    // bounds (reuses the genome's randomInit channel).
    for(std::size_t l = this->nGiven_(); l < settings_.archive_size; ++l) {
        population().at(l)->randomInit(ActivityMode::ADAPTED);
    }
}

/******************************************************************************/
/**
 * Reads an evaluated population slot back into an archivable record. The parameters are read back
 * from the genome so that any constrained folding applied during evaluation is reflected in the
 * archive, and the fitness is the EA/ES min-only transformed one, so MaxMode is handled
 * transparently (the archive is always ranked as a minimization).
 */
ACOSolution GAntColonyOptimization::solutionFromSlot(std::size_t pos) {
    const auto &ind = (*population().at(pos));

    ACOSolution sol;
    sol.parms = ind.internalFpValues(ActivityMode::ADAPTED);
    sol.fitness = minOnlyTransformedFitness(ind);
    return sol;
}

/******************************************************************************/
/**
 * Retrieve the number of processable items in the current iteration. While the archive is empty (in
 * the first iteration of a new run) the whole seeded archive (k individuals) is evaluated; afterwards,
 * and in every iteration of a resumed run, only the m newly constructed ants are evaluated.
 */
std::size_t GAntColonyOptimization::getNProcessableItems_() const {
    return archive_.empty() ? settings_.archive_size : settings_.n_ants;
}

/******************************************************************************/
/**
 * The evaluations the next iteration requests (the look-ahead of the limit on evaluations): the
 * items cycleLogic_() submits, getNProcessableItems_(), without the seeds that arrived evaluated. The
 * count is exact.
 *
 * @return The number of evaluations of the next iteration
 */
std::optional<std::uint64_t> GAntColonyOptimization::nextIterationEvaluations_() const {
    std::size_t const n = this->getNProcessableItems_();
    return archive_.empty() ? countDue(population() | std::views::take(n))
                            : static_cast<std::uint64_t>(n);
}

/******************************************************************************/
/**
 * Builds the roulette wheel over the archive ranks from the ranked Gaussian weights. The weight of
 * archive member l (rank l = 1 is best) is
 *
 *   w_l = (1 / (q k sqrt(2 pi))) exp( -(l-1)^2 / (2 q^2 k^2) ),  l = 1..k,
 *
 * and it is chosen with the probability p_l = w_l / sum_j w_j. Because the normalization constant
 * cancels in p_l, only the exponential factor needs to be evaluated.
 */
void GAntColonyOptimization::computeSelectionProbabilities() {
    const double qk = settings_.q * static_cast<double>(settings_.archive_size);
    const double denom_exp = 2. * qk * qk; // 2 q^2 k^2
    std::vector<double> weights(settings_.archive_size);
    for(auto &&[l, w] : Gem::Common::enumerate(weights)) {
        // rank is l+1, so (rank-1) == l
        const auto rank_minus_one = static_cast<double>(l);
        w = std::exp(-(rank_minus_one * rank_minus_one) / denom_exp);
    }
    archive_choice_ = std::discrete_distribution<std::size_t>(weights.begin(), weights.end());
}

/******************************************************************************/
/**
 * Constructs the m new ant solutions for this iteration and writes them into the first m population
 * slots. Each ant is built dimension by dimension and independently: a guiding archive member is chosen
 * by roulette wheel, its xi-scaled mean-distance bandwidth is computed, and the new coordinate is
 * sampled from a Gaussian kernel. This is an ES-style mutation that reuses the inherited RNG (gr_) and
 * hap's normal distribution, exactly as GSepCmaEvolutionStrategy / GStandardPSO2011 do.
 */
// clang-format off
//! [acor-construct-ants]
void GAntColonyOptimization::constructAnts() {
    Gem::Hap::GNormalDistributionT<double> gauss;
    for(std::size_t a = 0; a < settings_.n_ants; ++a) {
        std::vector<double> x_new(n_fp_parms_, 0.);

        for(std::size_t i = 0; i < n_fp_parms_; ++i) {
            // 1. Choose a guiding archive member by roulette wheel on {p_l}; l is its
            //    RANK in the best-first archive, the order the ranked weights refer to.
            const std::size_t l = archive_choice_(gr_);
            const double mu = archive_.at(l).parms[i];

            // 2. xi-scaled average distance of member l to all others in dim i.
            double sum_dist = 0.;
            for(std::size_t e = 0; e < settings_.archive_size; ++e) {
                if(e == l) {
                    continue;
                }
                sum_dist += std::fabs(archive_.at(e).parms[i] - mu);
            }
            // The mean-distance bandwidth, floored against a dimensionless fraction of
            // the (normalized) range so a collapsed archive cannot drive sigma to zero
            // and stall the search prematurely. The floor limits how close the search comes to
            // an optimum; for a float parameter its resolution, up to 6e-8 of the range, does.
            const double sigma = std::max(
                settings_.xi * sum_dist / static_cast<double>(settings_.archive_size - 1),
                1.e-8
            );

            // 3. Sample the new coordinate ~ N(mu, sigma).
            x_new[i] = gauss(gr_, decltype(gauss)::param_type(mu, sigma));
        }

        // Write the sampled vector through the genome; the constrained parameter
        // objects fold/clamp it into the feasible box automatically. The assignment marks the
        // slot due for evaluation.
        population().at(a)->setInternalFpValues(x_new, ActivityMode::ADAPTED);
    }
}
//! [acor-construct-ants]
// clang-format on

/******************************************************************************/
/**
 * Merges the freshly evaluated m ants (population slots 0..m-1) into the archive, without the slots
 * of failed ants, which hold copies of others: a point counted twice narrows the kernels. Ranking the union
 * best-first and dropping everything past the best k is the bounded priority queue's own contract, so
 * this is one bulk add rather than an append/sort/truncate sequence.
 */
void GAntColonyOptimization::updateArchive() {
    std::vector<ACOSolution> new_ants;
    new_ants.reserve(settings_.n_ants);
    for(std::size_t a = 0; a < settings_.n_ants; ++a) {
        if(not outcome_.slots.at(a).filled) {
            new_ants.push_back(solutionFromSlot(a));
        }
    }

    archive_.add(std::move(new_ants), /* replace = */ false);
}

/******************************************************************************/
/**
 * Submits the relevant population sub-range to the one process consumer and waits for processed items:
 * the k seeds while the archive is empty, otherwise the m newly constructed ants (population slots
 * 0..m-1). Mirrors the stock EA's submission path (workOnPopulation reconciles the contiguous range in
 * place).
 */
void GAntColonyOptimization::evaluatePopulation_() {
    outcome_ = this->workOnPopulation(0, this->getNProcessableItems_());
}

/******************************************************************************/
/**
 * The bests of an iteration are those it evaluated, as cycleLogic_() reports them: the seeds in the first
 * one, afterwards the ants, which stand in the first slots. The slots behind the ants still hold seeds of
 * the first iteration.
 *
 * @param best_individuals The archive of the iteration
 */
void GAntColonyOptimization::updateIterationBestsPQ_(
    Genome::GGenomeFixedSizePriorityQueue &best_individuals
) {
    auto const n_evaluated = static_cast<std::ptrdiff_t>(outcome_.slots.size());
    best_individuals.addClone(
        population().begin(),
        population().begin() + n_evaluated,
        /* replace = */ true
    );
}

/******************************************************************************/
/**
 * Draws failed seeds anew and leaves the rest to the default (see the header).
 *
 * @param items The individuals submitted
 * @param outcome The outcome of the submission so far
 * @param more_rounds Whether an individual marked due will be evaluated
 */
void GAntColonyOptimization::repairSlots_(
    std::span<std::unique_ptr<Genome::GGenome>> items,
    const Gem::Courtier::GBatchOutcome &outcome,
    bool more_rounds
) {
    if(archive_.empty() && more_rounds) {
        redrawSlots_(items, outcome);
    }
    GOptimizationAlgorithmBase::repairSlots_(items, outcome, more_rounds);
}

/******************************************************************************/
/**
 * The actual business logic to be performed during each iteration.
 *
 *   - while the archive is empty (the first iteration of a new run): the k seed candidates were
 *     written into the first k population slots by initRunState_(); evaluate all k and read them into the
 *     archive, which ranks them best-first.
 *   - otherwise (later iterations, and every iteration of a resumed run): construct m new ants
 *     (sampling from the ranked archive), evaluate them, then merge them into the archive and
 *     truncate to k.
 *
 * The global best is retained across iterations by the base class's global priority queue, which is fed
 * the whole population every iteration; cycleLogic_ therefore reports the best (raw, transformed)
 * fitness among the individuals actually evaluated this iteration.
 *
 * @return The best fitness found in this iteration
 */
Fitness GAntColonyOptimization::cycleLogic_() {
    const std::size_t n_eval = this->getNProcessableItems_(); // before the seeds fill the archive

    if(not archive_.empty()) {
        // Sample m new ants from the current (ranked) archive, then evaluate and merge.
        constructAnts();
        evaluatePopulation_();
        updateArchive();
    }
    else {
        // Initial archive evaluation: slots 0..k-1 already hold the seeds. Reading them into the
        // (still empty) archive ranks them best-first in the same step.
        evaluatePopulation_();

        std::vector<ACOSolution> seeds;
        seeds.reserve(settings_.archive_size);
        for(std::size_t l = 0; l < settings_.archive_size; ++l) {
            seeds.push_back(solutionFromSlot(l));
        }
        archive_.add(std::move(seeds), /* replace = */ true);
    }

    // Report the best (raw, transformed) fitness among the individuals evaluated in this iteration
    return bestFitness(std::span(population()).first(n_eval));
}

/******************************************************************************/
/**
 * Changes this algorithm for the standard tests: the base's change and its archive size.
 *
 * @return Whether the algorithm was changed (always true)
 */
bool GAntColonyOptimization::modifyForTest() {
    GOptimizationAlgorithmBase::modifyForTest();
    settings_.archive_size = settings_.archive_size + 1;
    return true;
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
