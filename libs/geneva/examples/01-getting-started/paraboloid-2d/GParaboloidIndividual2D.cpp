/**
 * @file GParaboloidIndividual2D.cpp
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

#include "GParaboloidIndividual2D.hpp"

#include <algorithm>
#include <functional>
#include <ranges>

namespace Gem::Geneva {

/********************************************************************************************/
/**
 * The default constructor. This function will add two double parameters to this individual,
 * each of which has a constrained value range [-10:10].
 */
//! [problem-constructor]
GParaboloidIndividual2D::GParaboloidIndividual2D() {
    // Build a flat genome of two constrained doubles in [-10., 10.[, each
    // its own adaption group, adapted as the algorithm's adaption defaults or an adaption file say.
    // The genome holds structure only; the adaptor lives on the OA config.
    Genome::GGenomeBuilder b;
    for(std::size_t npar = 0; npar < 2; npar++) {
        b.add<double>(Genome::Bounds{.lower = -10., .upper = 10.});
    }
    this->setGenome(b.build());

    // Per-parameter random initialization within bounds.
    this->randomInit(ActivityMode::ALL);
}
//! [problem-constructor]

/********************************************************************************************/
/**
 * Builds the flat genome structure: two constrained doubles in [par_min, par_max[, each its own Gauss group
 * (the same structure the constructor builds; how the values change is the adapting algorithm's).
 *
 * @param c The configuration providing the parameter bounds
 * @return The structure-only genome data
 */
Genome::GGenomeData GParaboloidIndividual2D::buildGenome(const Config &c) {
    Genome::GGenomeBuilder b;
    for(std::size_t npar = 0; npar < 2; npar++) {
        b.add<double>(
            Genome::Bounds{.lower = c.par_min, .upper = c.par_max}
        ); // structure only; the adaptor lives on the OA config
    }
    return b.build();
}

/********************************************************************************************/
/**
 * Draws the start values within the bounds. Without this every start individual would lie in the middle
 * of the range, which is the optimum of this problem.
 *
 * @param ind The individual, with the genome buildGenome() made
 */
void GParaboloidIndividual2D::applyConfig(GParaboloidIndividual2D &ind, const Config & /*c*/) {
    ind.randomInit(ActivityMode::ADAPTED);
}

/********************************************************************************************/
/**
 * The evaluation hook: the sum of squares of the genome's external parameters (single criterion).
 *
 * @return The raw fitness as a one-element vector
 */
// clang-format off
//! [problem-evaluate]
std::vector<double> GParaboloidIndividual2D::evaluate() const {
    auto const par_vec = this->parameterValues<double>(); // Retrieve the (external) parameters

    // Do the actual calculation (a single criterion -> a one-element result vector)
    return {std::ranges::fold_left(
        par_vec | std::views::transform([](double d) { return d * d; }),
        0.,
        std::plus{}
    )};
}
//! [problem-evaluate]
// clang-format on

/********************************************************************************************/

} // namespace Gem::Geneva
