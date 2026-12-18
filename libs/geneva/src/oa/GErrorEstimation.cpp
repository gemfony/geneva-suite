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
#include <exception>
#include <filesystem>
#include <format>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <boost/json/array.hpp>
#include <boost/json/object.hpp>

#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GJsonIO.hpp"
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

/**
 * @brief The kind of the error of a parameter: "profiled" (from a valid covariance, correlations
 * included), "parameter-fixed" (from its own curvature, the others held), "none" (no positive
 * curvature)
 * @param e The estimate @param j The parameter @return The kind
 */
std::string_view errorKind(const GHesseErrorResult &e, std::size_t j) {
    if(e.covariance_valid) {
        return "profiled";
    }
    return e.parameter_errors[j] > 0. ? "parameter-fixed" : "none";
}

/**
 * @brief What the condition number of an estimate is, in words
 * @param e The estimate @return The words
 */
std::string_view conditionMeaning(const GHesseErrorResult &e) {
    if(not e.condition_from_eigenvalues) {
        return "the ratio of the diagonal curvatures, blind to correlations";
    }
    return e.covariance_valid ? "the ratio of the eigenvalues of the Hessian"
                              : "0: the Hessian is not positive definite";
}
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
 * @brief A new run forgets the estimate of the run before it and removes its result file, so that a
 * run that ends early holds no estimate and leaves no file that would pass for one.
 */
void GErrorEstimation::initRunState_() {
    GOptimizationAlgorithmBase::initRunState_();
    estimate_ = GHesseErrorResult{};
    if(settings_.result_file) {
        // A file that cannot be removed is no reason to end the run: the estimate is written over it
        std::error_code error;
        std::filesystem::remove(*settings_.result_file, error);
        if(error) {
            GEM_LOGGER
                << "The error estimation could not remove the result file of an earlier run, "
                << settings_.result_file->string() << ": " << error.message() << '\n'
                << GEM_WARNING;
        }
    }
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
 * MINOS bounds for MINOS, the dimension up to which both are computed, and the ranges of the
 * parameters in the normalized coordinate: [-0.5, 0.5) for a bounded one (its upper end excluded, as
 * the genome excludes it), none for an unbounded one.
 *
 * @param centre The individual the estimate is made at
 * @return The options
 */
GHesseErrorOptions GErrorEstimation::hesseOptions_(const Genome::GGenome &centre) const {
    GHesseErrorOptions opts;
    opts.up = settings_.error_definition;
    opts.full_covariance = settings_.mode != ErrorEstimationMode::DIAGONAL;
    opts.minos = settings_.mode == ErrorEstimationMode::MINOS;
    opts.max_full_dim = settings_.max_full_dimension;
    constexpr double INF = std::numeric_limits<double>::infinity();
    for(const auto &bounds : centre.fpBounds(ActivityMode::ADAPTED)) {
        opts.lower.push_back(bounds ? -0.5 : -INF);
        opts.upper.push_back(bounds ? std::nextafter(0.5, 0.) : INF);
    }
    return opts;
}

/******************************************************************************/
/**
 * @brief The evaluations of the iteration, an upper bound: the population (only the individuals that
 * are due are evaluated), 2n probes for each round of the diagonal's step adaption and 2n(n-1) for the
 * rest of the Hessian. MINOS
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
    return this->size() + (2 * n * GHesseError::MAX_STEP_ROUNDS) + (full ? 2 * n * (n - 1) : 0);
}

/******************************************************************************/
/**
 * @brief The one iteration: the population is evaluated where it is due, the estimate is made at its
 * best individual (the centre), converted to the user's units (toUserUnits_()), written to the log and
 * to the result file.
 *
 * The probes are taken in the normalized internal coordinate, in which each parameter's range has
 * width 1, so that one first step (finite_step per mill) fits all of them and the MINOS profiles
 * descend on a well-scaled objective; no probe leaves the range of its parameter.
 *
 * The objective is the raw value of the main criterion, negated for a maximized one: what the user's
 * evaluate() returns, never what an evaluation policy made of it (a sigmoid would change every
 * curvature). A probe that violates a constraint of the individual has a raw value under the policy
 * SIMPLE only; under WORST_CASE_FOR_INVALID and SIGMOID it has none, and the estimate ends without a
 * result, saying so (the minimum lies at a constraint).
 *
 * @return The best fitness of the population (the centre's)
 */
Fitness GErrorEstimation::cycleLogic_() {
    this->evaluatePopulation_();

    const auto centre_it = std::ranges::min_element(population(), GBestFirst{});
    const auto centre = static_cast<std::size_t>(std::distance(population().begin(), centre_it));
    const Genome::GGenome &centre_ind = *population().at(centre);
    const bool maximized = centre_ind.settings().max_mode == MaxMode::MAXIMIZE;
    const double sign = maximized ? -1. : 1.;
    const EvaluationPolicy policy = centre_ind.settings().eval_policy;

    /// Thrown when a probe violates a constraint and has no raw value
    struct GConstraintReached : std::exception {};
    const std::vector<double> x_internal = centre_ind.internalFpValues(ActivityMode::ADAPTED);
    const std::vector<double> steps(x_internal.size(), settings_.finite_step / 1000.);
    GHesseErrorResult estimate;
    try {
        estimate = GHesseError::estimate(
            [this, centre, sign, policy](std::vector<std::vector<double>> const &points) {
                std::vector<double> values;
                for(const auto &probe : this->evaluateCopies_(centre, points)) {
                    if(policy != EvaluationPolicy::SIMPLE && not probe->isValid()) {
                        throw GConstraintReached{};
                    }
                    values.push_back(sign * probe->rawFitness(0));
                }
                return values;
            },
            x_internal,
            sign * centre_ind.rawFitness(0),
            steps,
            hesseOptions_(centre_ind)
        );
        toUserUnits_(estimate, centre_ind);
    }
    catch(const GConstraintReached &) {
        estimate = GHesseErrorResult{};
        estimate.up = settings_.error_definition;
        estimate.parameters = centre_ind.fpParameterValues(ActivityMode::ADAPTED);
        estimate.f_min = sign * centre_ind.rawFitness(0);
        estimate.problem = std::format(
            "a probe violates a constraint of the individual, and the evaluation policy {} gives "
            "it no value of the objective: the best individual lies at a constraint, where the "
            "curvature is no error (the policy SIMPLE evaluates such a probe)",
            Gem::Common::enumName(policy)
        );
    }
    // The user's values: a maximized objective was estimated negated
    estimate.maximized = maximized;
    estimate.f_min *= sign;
    estimate.better_value *= sign;
    estimate_ = std::move(estimate);

    this->logEstimate_();
    this->writeResultFile_();
    return bestFitness(population());
}

/******************************************************************************/
/**
 * @brief Converts an estimate made in the normalized internal coordinate to the user's units.
 *
 * The internal coordinate maps to the user's value affinely, x = anchor + u * scale; the anchor and the
 * scale of each parameter are read off a copy of the centre at the internal points 0 and 1/4. The
 * errors, the covariance and the MINOS bounds are multiplied with the scale, a better point goes through
 * the whole map, and the point of the estimate is the centre's own values. The condition number stays
 * that of the normalized coordinate, where it compares the curvatures relative to the ranges.
 *
 * @param estimate The estimate, changed in place
 * @param centre The individual the estimate was made at
 */
void GErrorEstimation::toUserUnits_(GHesseErrorResult &estimate, const Genome::GGenome &centre) {
    const std::size_t n = estimate.parameter_errors.size();
    constexpr double QUARTER = 0.25;
    const auto probe = centre.clone();
    probe->setInternalFpValues(std::vector<double>(n, 0.), ActivityMode::ADAPTED);
    const std::vector<double> at_zero = probe->fpParameterValues(ActivityMode::ADAPTED);
    probe->setInternalFpValues(std::vector<double>(n, QUARTER), ActivityMode::ADAPTED);
    const std::vector<double> at_quarter = probe->fpParameterValues(ActivityMode::ADAPTED);
    std::vector<double> scale(n, 0.);
    for(std::size_t j = 0; j < n; ++j) {
        scale[j] = (at_quarter[j] - at_zero[j]) / QUARTER;
    }

    estimate.parameters = centre.fpParameterValues(ActivityMode::ADAPTED);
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
    for(std::size_t j = 0; j < estimate.better_point.size(); ++j) {
        estimate.better_point[j] = at_zero[j] + (estimate.better_point[j] * scale[j]);
    }
}

/******************************************************************************/
/**
 * @brief Writes the estimate to the log: the fitness at the best individual (the user's value; a
 * maximized one says so), the error definition and the mode; why something is not valid; one line per
 * parameter with its value, its error and the kind of the error (errorKind()), a mark for a parameter
 * measured at a bound and the MINOS bounds with how each side ended; the correlation matrix of two to
 * MAX_LOGGED_CORRELATIONS parameters with a valid covariance; the condition number and what it is;
 * the evaluations. A centre that is not the minimum is warned about with the better point.
 */
// NOLINTNEXTLINE(readability-function-size) -- one table, written line by line
void GErrorEstimation::logEstimate_() const {
    const GHesseErrorResult &e = estimate_;
    const std::size_t n = e.parameters.size();
    std::string text = std::format(
        "The parameter errors at the best individual (fitness {:.10g}{}), error definition UP = "
        "{}, mode {}:\n",
        e.f_min,
        e.maximized ? ", maximized: the estimate is made on its negation" : "",
        e.up,
        Gem::Common::enumName(settings_.mode)
    );
    if(not e.problem.empty()) {
        text += std::format("  NOT VALID{}: {}\n", e.valid ? " AS A COVARIANCE" : "", e.problem);
    }
    if(settings_.mode != ErrorEstimationMode::DIAGONAL && n > settings_.max_full_dimension) {
        text += std::format("  only the diagonal: {} parameters > max_full_dimension\n", n);
    }
    if(e.minimum_not_reached) {
        text += "  NOT VALID AT THE MINIMUM: the best individual is not the minimum (see the "
                "warning)\n";
    }
    const auto minos_side = [](MinosStatus status, double distance, char sign) {
        switch(status) {
        case MinosStatus::CROSSED:
            return std::format("{}{:.6g}", sign, distance);
        case MinosStatus::AT_LIMIT:
            return std::format("{}{:.6g} (the limit of the range)", sign, distance);
        default:
            return std::format("{}? ({})", sign, Gem::Common::enumName(status));
        }
    };
    for(std::size_t j = 0; j < e.parameter_errors.size(); ++j) {
        text += std::format(
            "  parameter {}: {:.8g} +/- {:.6g} ({}{}){}",
            j,
            e.parameters[j],
            e.parameter_errors[j],
            errorKind(e, j),
            j < e.at_bound.size() && e.at_bound[j] ? ", one-sided at a bound" : "",
            e.minimum_not_reached ? " (not at the minimum)" : ""
        );
        if(j < e.minos_low_status.size() && e.minos_low_status[j] != MinosStatus::NOT_COMPUTED) {
            text += std::format(
                ", MINOS {} {}",
                minos_side(e.minos_low_status[j], e.minos_low[j], '-'),
                minos_side(e.minos_high_status[j], e.minos_high[j], '+')
            );
        }
        text += '\n';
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
        "  condition number {:.4g} ({}; normalized coordinates, a large value flags a flat "
        "direction), {} evaluations",
        e.condition_number,
        conditionMeaning(e),
        e.n_evaluations
    );
    GEM_LOGGER << text << '\n' << (e.valid ? GEM_LOGGING : GEM_WARNING);

    if(e.minimum_not_reached) {
        std::string point;
        for(const double x : e.better_point) {
            point += std::format("{}{:.8g}", point.empty() ? "" : ", ", x);
        }
        GEM_LOGGER << std::format(
                          "The error estimation evaluated a point better than the best individual "
                          "(fitness {:.10g} against {:.10g}):\n  ({})\nThe best individual is not "
                          "the minimum, and its errors are not those of the minimum. Run the "
                          "minimizer again from that point and estimate there.",
                          e.better_value,
                          e.f_min,
                          point
                      )
                   << '\n'
                   << GEM_WARNING;
    }
}

/******************************************************************************/
/**
 * @brief Writes the estimate to the file of the setting result_file as one JSON object (the
 * directory is created, the file replaced as a whole): the fields of GHesseErrorResult in the user's
 * units, the enumerations by name, the kind of each error (error_kinds: profiled, parameter-fixed,
 * none), what the condition number is (condition_number_of) and the correlations of a valid
 * covariance (empty otherwise, as the covariance). A number that is not finite is written as null. A
 * file that cannot be written is warned about: the estimate is in the log and in errorEstimate().
 */
// NOLINTNEXTLINE(readability-function-size) -- one document, field by field
void GErrorEstimation::writeResultFile_() const {
    if(not settings_.result_file) {
        return;
    }
    const GHesseErrorResult &e = estimate_;
    const auto number = [](double x) -> boost::json::value {
        return std::isfinite(x) ? boost::json::value(x) : boost::json::value(nullptr);
    };
    const auto array = [&number](const std::vector<double> &v) {
        boost::json::array a;
        for(const double x : v) {
            a.emplace_back(number(x));
        }
        return a;
    };
    const auto matrix = [&array](const std::vector<std::vector<double>> &m) {
        boost::json::array rows;
        for(const auto &row : m) {
            rows.emplace_back(array(row));
        }
        return rows;
    };
    const auto statuses = [](const std::vector<MinosStatus> &v) {
        boost::json::array a;
        for(const MinosStatus s : v) {
            a.emplace_back(Gem::Common::enumName(s));
        }
        return a;
    };
    std::vector<std::vector<double>> correlations;
    if(e.covariance_valid) {
        correlations = e.covariance;
        for(std::size_t i = 0; i < correlations.size(); ++i) {
            for(std::size_t j = 0; j < correlations[i].size(); ++j) {
                correlations[i][j] =
                    e.covariance[i][j] / std::sqrt(e.covariance[i][i] * e.covariance[j][j]);
            }
        }
    }
    boost::json::array kinds;
    boost::json::array at_bound;
    for(std::size_t j = 0; j < e.parameter_errors.size(); ++j) {
        kinds.emplace_back(errorKind(e, j));
        at_bound.emplace_back(j < e.at_bound.size() && e.at_bound[j]);
    }
    const boost::json::object document{
        {"valid", e.valid},
        {"problem", e.problem},
        {"up", number(e.up)},
        {"maximized", e.maximized},
        {"f_min", number(e.f_min)},
        {"parameters", array(e.parameters)},
        {"parameter_errors", array(e.parameter_errors)},
        {"error_kinds", kinds},
        {"at_bound", at_bound},
        {"covariance_valid", e.covariance_valid},
        {"covariance", matrix(e.covariance)},
        {"correlations", matrix(correlations)},
        {"condition_number", number(e.condition_number)},
        {"condition_number_of", conditionMeaning(e)},
        {"minos_valid", e.minos_valid},
        {"minos_low", array(e.minos_low)},
        {"minos_high", array(e.minos_high)},
        {"minos_low_status", statuses(e.minos_low_status)},
        {"minos_high_status", statuses(e.minos_high_status)},
        {"n_evaluations", e.n_evaluations},
        {"minimum_not_reached", e.minimum_not_reached},
        {"better_point", array(e.better_point)},
        {"better_value", number(e.better_value)}
    };
    const std::filesystem::path &file = *settings_.result_file;
    try {
        if(file.has_parent_path()) {
            std::filesystem::create_directories(file.parent_path());
        }
        Gem::Common::writeJsonFile(file, document);
    }
    catch(const std::exception &ex) {
        GEM_LOGGER << "The error estimation could not write its result file " << file.string()
                   << ": " << ex.what() << '\n'
                   << GEM_WARNING;
    }
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
