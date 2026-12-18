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

#include "geneva/oa/GErrorEstimation.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "common/GChecks.hpp"
#include "common/GLogger.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GPopulationTools.hpp"

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GErrorEstimation) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

using Gem::Common::checkThat;

namespace {
/// The number of parameters up to which the log shows the correlation matrix
constexpr std::size_t MAX_LOGGED_CORRELATIONS = 10;
} /* namespace */

/******************************************************************************/
/**
 * @brief Refuses settings that do not fit: the base's, a finite step outside ]0, 1000], an error
 * definition or a maximal full dimension that is not positive, and a minimum of more than one
 * iteration or of a duration (the estimate is one iteration; more would repeat it).
 */
void GErrorEstimationSettings::check() const {
    GOptimizationAlgorithmSettings::check();
    submission.check();
    checkThat(
        finite_step > 0. && finite_step <= 1000.,
        "finite_step is ",
        finite_step,
        "; it must lie in ]0, 1000]"
    );
    checkThat(error_definition > 0., "error_definition is ", error_definition, "; it must be > 0");
    checkThat(max_full_dimension > 0, "max_full_dimension is 0; it must be at least 1");
    checkThat(
        min_iterations <= 1 && min_duration.value.count() == 0,
        "The error estimation makes its estimate in one iteration and ends; min_iterations (",
        min_iterations,
        ") must be at most 1 and min_duration 0"
    );
}

/******************************************************************************/
/**
 * @brief A new run forgets the estimate of the run before it, so that a run that ends early holds no
 * estimate.
 */
void GErrorEstimation::initRunState_() {
    GOptimizationAlgorithmBase::initRunState_();
    estimate_ = GHesseErrorResult{};
}

/******************************************************************************/
/**
 * @brief Checks that the individuals have floating-point parameters, and keeps the population as it
 * was given: its size is the configured size.
 */
void GErrorEstimation::adjustPopulation_() {
    static_cast<void>(this->requireFloatingPointGenome_("The error estimation"));
    this->setConfiguredPopulationSize(this->size());
}

/******************************************************************************/
/**
 * @brief Evaluates the individuals of the population that are due; an evaluated one keeps its result.
 */
void GErrorEstimation::evaluatePopulation_() {
    this->workOnPopulation(0, population().size());
}

/******************************************************************************/
/**
 * @brief The options of GHesseError: the error definition, the covariance for FULL and MINOS, the
 * MINOS bounds for MINOS, and the dimension up to which both are computed.
 *
 * @return The options
 */
GHesseErrorOptions GErrorEstimation::hesseOptions_() const {
    GHesseErrorOptions opts;
    opts.up = settings_.error_definition;
    opts.full_covariance = settings_.mode != ErrorEstimationMode::DIAGONAL;
    opts.minos = settings_.mode == ErrorEstimationMode::MINOS;
    opts.max_full_dim = settings_.max_full_dimension;
    return opts;
}

/******************************************************************************/
/**
 * @brief The evaluations of the iteration: the population (an upper bound -- only the individuals that
 * are due are evaluated), 2n probes for the diagonal and 2n(n-1) for the rest of the Hessian. MINOS
 * states nothing: its profiles re-minimize until they converge, so a limit on evaluations is refused
 * with it.
 *
 * @return The number of evaluations, or nothing for MINOS
 */
std::optional<std::uint64_t> GErrorEstimation::nextIterationEvaluations_() const {
    const std::uint64_t n = population().front()->countFpParameters(ActivityMode::ADAPTED);
    const bool full =
        settings_.mode != ErrorEstimationMode::DIAGONAL && n <= settings_.max_full_dimension;
    if(full && settings_.mode == ErrorEstimationMode::MINOS) {
        return std::nullopt;
    }
    return this->size() + (2 * n) + (full ? 2 * n * (n - 1) : 0);
}

/******************************************************************************/
/**
 * @brief The one iteration: the population is evaluated where it is due, the estimate is made at its
 * best individual (the centre) and converted to the user's units, and written to the log.
 *
 * The probes are taken in the normalized internal coordinate, in which each parameter's range has
 * width 1, so that one step (finite_step per mill) fits all of them and the MINOS profiles descend on
 * a well-scaled objective. The internal coordinate maps to the user's value affinely, x = anchor + u *
 * scale; the scale of each parameter is read off a copy of the centre at the internal points 0 and
 * 1/4, and the errors, the covariance and the MINOS bounds are multiplied with it. The condition
 * number stays that of the normalized coordinate, where it compares the curvatures relative to the
 * ranges.
 *
 * @return The best fitness of the population (the centre's)
 */
Fitness GErrorEstimation::cycleLogic_() {
    this->evaluatePopulation_();

    const auto centre_it = std::ranges::min_element(population(), GBestFirst{});
    const auto centre = static_cast<std::size_t>(std::distance(population().begin(), centre_it));
    const Genome::GGenome &centre_ind = *population().at(centre);

    const std::vector<double> x_internal = centre_ind.internalFpValues(ActivityMode::ADAPTED);
    const std::size_t n = x_internal.size();
    const std::vector<double> steps(n, settings_.finite_step / 1000.);
    GHesseErrorResult estimate = GHesseError::estimate(
        [this, centre](std::vector<std::vector<double>> const &points) {
            return this->evaluateProbes_(centre, points);
        },
        x_internal,
        minOnlyTransformedFitness(centre_ind),
        steps,
        hesseOptions_()
    );

    // The scale of the affine map of each parameter, from the user's values at two internal points
    constexpr double QUARTER = 0.25;
    const auto probe = centre_ind.clone();
    probe->setInternalFpValues(std::vector<double>(n, 0.), ActivityMode::ADAPTED);
    const std::vector<double> at_zero = probe->fpParameterValues(ActivityMode::ADAPTED);
    probe->setInternalFpValues(std::vector<double>(n, QUARTER), ActivityMode::ADAPTED);
    const std::vector<double> at_quarter = probe->fpParameterValues(ActivityMode::ADAPTED);
    std::vector<double> scale(n, 0.);
    for(std::size_t j = 0; j < n; ++j) {
        scale[j] = (at_quarter[j] - at_zero[j]) / QUARTER;
    }

    estimate.parameters = centre_ind.fpParameterValues(ActivityMode::ADAPTED);
    for(std::size_t j = 0; j < n; ++j) {
        estimate.parameter_errors[j] *= scale[j];
    }
    for(std::size_t i = 0; i < estimate.covariance.size(); ++i) {
        for(std::size_t j = 0; j < estimate.covariance[i].size(); ++j) {
            estimate.covariance[i][j] *= scale[i] * scale[j];
        }
    }
    for(std::size_t j = 0; j < estimate.minos_low.size(); ++j) {
        estimate.minos_low[j] *= scale[j];
        estimate.minos_high[j] *= scale[j];
    }
    estimate_ = std::move(estimate);

    this->logEstimate_();
    return bestFitness(population());
}

/******************************************************************************/
/**
 * @brief Writes the estimate to the log: the error definition and what was computed, one line per
 * parameter (its value, its error and, with valid MINOS bounds, those), the correlation matrix of two
 * to MAX_LOGGED_CORRELATIONS parameters, the condition number and the evaluations.
 */
void GErrorEstimation::logEstimate_() const {
    const GHesseErrorResult &e = estimate_;
    if(not e.valid) {
        GEM_LOGGER << "The error estimation found no positive curvature at the best individual "
                      "(fitness "
                   << e.f_min << "), so it has no error to report" << '\n'
                   << GEM_WARNING;
        return;
    }
    const std::size_t n = e.parameters.size();
    std::string text = std::format(
        "The parameter errors at the best individual (fitness {:.10g}), error definition UP = {}, "
        "{} "
        "errors{}:\n",
        e.f_min,
        e.up,
        e.covariance_valid ? "profiled" : "parameter-fixed",
        (settings_.mode != ErrorEstimationMode::DIAGONAL && n > settings_.max_full_dimension)
            ? std::format(" (only the diagonal: {} parameters > max_full_dimension)", n)
            : std::string()
    );
    for(std::size_t j = 0; j < n; ++j) {
        text += std::format(
            "  parameter {}: {:.8g} +/- {:.6g}",
            j,
            e.parameters[j],
            e.parameter_errors[j]
        );
        if(e.minos_valid) {
            text += std::format(" (MINOS -{:.6g} +{:.6g})", e.minos_low[j], e.minos_high[j]);
        }
        text += '\n';
    }
    if(settings_.mode == ErrorEstimationMode::MINOS && not e.minos_valid &&
       n <= settings_.max_full_dimension) {
        text += "  MINOS could not bracket every bound: the symmetric errors stand alone\n";
    }
    if(e.covariance_valid && n >= 2 && n <= MAX_LOGGED_CORRELATIONS) {
        text += "  correlations:\n";
        for(std::size_t i = 0; i < n; ++i) {
            text += "   ";
            for(std::size_t j = 0; j < n; ++j) {
                const double rho =
                    e.covariance[i][j] / std::sqrt(e.covariance[i][i] * e.covariance[j][j]);
                // A value that rounds to 0 is shown as 0, not as -0.0000
                text += std::format(" {:7.4f}", std::abs(rho) < 5e-5 ? 0. : rho);
            }
            text += '\n';
        }
    }
    text += std::format(
        "  curvature condition number {:.4g} (normalized coordinates; a large value flags a flat "
        "direction), {} evaluations",
        e.condition_number,
        e.n_evaluations
    );
    GEM_LOGGER << text << '\n' << GEM_LOGGING;
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
