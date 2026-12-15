/**
 * @file GMyProblem.cpp
 */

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

/**
 * The problem of section 6 of docs/writing-optimization-problems.md (GMyProblem.hpp)
 */

#include "GMyProblem.hpp"

/******************************************************************************/
/**
 * Builds the structure of the genome: the configured number of doubles in [-10, 10), one adaption group
 *
 * @param config The values of the configuration file
 * @return The structure of the genome
 */
Gem::Geneva::Genome::GGenomeData GMyProblem::buildGenome(const Config &config) {
    Gem::Geneva::Genome::GGenomeBuilder b;
    b.add<double>(config.n_parameters, Gem::Geneva::Genome::Bounds{.lower = -10., .upper = 10.})
        .init(1.0);
    return b.build();
}

/******************************************************************************/
/**
 * The sum of the squares of the parameters
 *
 * @return The one criterion
 */
std::vector<double> GMyProblem::evaluate() const {
    double sum = 0.;
    for(double const v : this->parameterValues<double>()) {
        sum += v * v;
    }
    return {sum};
}

/******************************************************************************/
