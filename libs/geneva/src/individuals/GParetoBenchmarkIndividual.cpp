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

#include "geneva/individuals/GParetoBenchmarkIndividual.hpp"

#include <cmath>
#include <cstddef>
#include <memory>
#include <numbers>
#include <vector>

#include "common/GChecks.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"

namespace Gem::Geneva::Individuals {

/******************************************************************************/
/**
 * @brief Builds the genome of the problem: n_parameters doubles in [0, 1), each its own adaption group,
 * starting at 0.5, and as many criteria as the problem has.
 *
 * @param problem The problem the individual evaluates
 * @param n_parameters The number of parameters, at least minNumberOfParameters(problem)
 */
GParetoBenchmarkIndividual::GParetoBenchmarkIndividual(
    const paretoBenchmark problem,
    const std::size_t n_parameters
)
  : problem_(problem) {
    Gem::Common::checkThat(
        n_parameters >= minNumberOfParameters(problem),
        "the problem ",
        problem,
        " takes at least ",
        minNumberOfParameters(problem),
        " parameters, not ",
        n_parameters
    );
    Genome::GGenomeBuilder b;
    b.addDoubles(n_parameters, Genome::Bounds{0., 1.}).init(0.5).separateGroups();
    this->setGenome(b.build());
    this->setNumberOfResults(numberOfCriteria(problem));
}

/******************************************************************************/
/**
 * @brief The problem this individual evaluates.
 *
 * @return The problem
 */
paretoBenchmark GParetoBenchmarkIndividual::getProblem() const noexcept {
    return problem_;
}

/******************************************************************************/
/**
 * @brief The number of criteria of a problem.
 *
 * @param problem The problem
 * @return 2 for ZDT1 and ZDT2, 3 for DTLZ2
 */
std::size_t GParetoBenchmarkIndividual::numberOfCriteria(const paretoBenchmark problem) {
    return paretoBenchmark::DTLZ2 == problem ? 3 : 2;
}

/******************************************************************************/
/**
 * @brief The smallest number of parameters a problem takes: one more than the parameters that place a
 * point along the front, so that the distance from the front has a parameter of its own.
 *
 * @param problem The problem
 * @return 2 for ZDT1 and ZDT2, 3 for DTLZ2
 */
std::size_t GParetoBenchmarkIndividual::minNumberOfParameters(const paretoBenchmark problem) {
    return numberOfCriteria(problem);
}

/******************************************************************************/
/**
 * @brief A Gauss adaption config for this genome: every parameter adapts with sigma 0.1 of its range,
 * an automatic sigma_sigma, sigma within [0.001, 0.5] and probability 1.
 *
 * @return The config
 */
std::shared_ptr<OptimizationAlgorithms::GAdaptionConfig>
GParetoBenchmarkIndividual::buildAdaptionConfig() const {
    auto cfg = OptimizationAlgorithms::makeAdaptionConfig(*this);
    for(std::size_t i = 0; i < cfg->doubleGroups().size(); ++i) {
        cfg->groupDouble(i).gauss(0.1, OptimizationAlgorithms::automatic, 0.001, 0.5, 1.);
    }
    return cfg;
}

/******************************************************************************/
/**
 * @brief The criteria of the problem at the current parameters, as the documentation of
 * paretoBenchmark states them.
 *
 * @return Two (ZDT1, ZDT2) or three (DTLZ2) values, all to be minimized
 */
std::vector<double> GParetoBenchmarkIndividual::evaluate() {
    auto const x = this->parameterValues<double>();
    auto const n = static_cast<double>(x.size());

    switch(problem_) {
    case paretoBenchmark::ZDT1:
    case paretoBenchmark::ZDT2: {
        double tail = 0.;
        for(std::size_t i = 1; i < x.size(); ++i) {
            tail += x[i];
        }
        double const f1 = x[0];
        double const g = 1. + (9. * tail / (n - 1.));
        double const h =
            paretoBenchmark::ZDT1 == problem_ ? 1. - std::sqrt(f1 / g) : 1. - ((f1 / g) * (f1 / g));
        return {f1, g * h};
    }

    case paretoBenchmark::DTLZ2: {
        double g = 0.;
        for(std::size_t i = 2; i < x.size(); ++i) {
            g += (x[i] - 0.5) * (x[i] - 0.5);
        }
        double const a = x[0] * std::numbers::pi / 2.;
        double const b = x[1] * std::numbers::pi / 2.;
        return {
            (1. + g) * std::cos(a) * std::cos(b),
            (1. + g) * std::cos(a) * std::sin(b),
            (1. + g) * std::sin(a)
        };
    }
    }

    Gem::Common::checkThat(false, "unknown benchmark problem ", problem_);
    return {};
}

/******************************************************************************/

} /* namespace Gem::Geneva::Individuals */
