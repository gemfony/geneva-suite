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
 * @brief Builds the genome of the problem with its default number of criteria (numberOfCriteria()).
 *
 * @param problem The problem the individual evaluates
 * @param n_parameters The number of parameters, at least minNumberOfParameters()
 */
GParetoBenchmarkIndividual::GParetoBenchmarkIndividual(
    const paretoBenchmark problem,
    const std::size_t n_parameters
)
  : GParetoBenchmarkIndividual(problem, n_parameters, numberOfCriteria(problem)) { /* nothing */
}

/******************************************************************************/
/**
 * @brief Builds the genome of the problem: n_parameters doubles in [0, 1), each its own adaption group,
 * starting at 0.5, and n_criteria criteria.
 *
 * @param problem The problem the individual evaluates
 * @param n_parameters The number of parameters, at least minNumberOfParameters()
 * @param n_criteria The number of criteria: 2 for ZDT1 and ZDT2, at least 2 for DTLZ2
 */
GParetoBenchmarkIndividual::GParetoBenchmarkIndividual(
    const paretoBenchmark problem,
    const std::size_t n_parameters,
    const std::size_t n_criteria
)
  : problem_(problem) {
    Gem::Common::checkThat(
        paretoBenchmark::DTLZ2 == problem ? n_criteria >= 2 : n_criteria == 2,
        "the problem ",
        problem,
        " does not take ",
        n_criteria,
        " criteria"
    );
    Gem::Common::checkThat(
        n_parameters >= minNumberOfParameters(problem, n_criteria),
        "the problem ",
        problem,
        " takes at least ",
        minNumberOfParameters(problem, n_criteria),
        " parameters, not ",
        n_parameters
    );
    Genome::GGenomeBuilder b;
    b.addDoubles(n_parameters, Genome::Bounds{.lower = 0., .upper = 1.}).init(0.5).separateGroups();
    this->setGenome(b.build());
    this->setNumberOfResults(n_criteria);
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
 * @brief The default number of criteria of a problem.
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
 * @param n_criteria The number of criteria
 * @return The number of criteria, for each of the problems
 */
std::size_t GParetoBenchmarkIndividual::minNumberOfParameters(
    [[maybe_unused]] const paretoBenchmark problem,
    const std::size_t n_criteria
) {
    return n_criteria;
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
        cfg->groupDouble(i).gauss(
            {.sigma = 0.1,
             .sigma_sigma = OptimizationAlgorithms::automatic,
             .min_sigma = 0.001,
             .max_sigma = 0.5,
             .adaption_probability = 1.}
        );
    }
    return cfg;
}

/******************************************************************************/
/**
 * @brief The criteria of the problem at the current parameters, as the documentation of
 * paretoBenchmark states them.
 *
 * @return As many values as the individual has criteria, all to be minimized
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
        std::size_t const m = this->numberOfResults();
        double g = 0.;
        for(std::size_t i = m - 1; i < x.size(); ++i) {
            g += (x[i] - 0.5) * (x[i] - 0.5);
        }
        // Criterion k (from 0) takes the cosines of the first m - 1 - k angles and, from k = 1 on, the
        // sine of the angle after them
        std::vector<double> f(m, 1. + g);
        for(std::size_t k = 0; k < m; ++k) {
            for(std::size_t j = 0; j + 1 + k < m; ++j) {
                f[k] *= std::cos(x[j] * std::numbers::pi / 2.);
            }
            if(k > 0) {
                f[k] *= std::sin(x[m - 1 - k] * std::numbers::pi / 2.);
            }
        }
        return f;
    }
    }

    Gem::Common::checkThat(false, "unknown benchmark problem ", problem_);
    return {};
}

/******************************************************************************/

} /* namespace Gem::Geneva::Individuals */
