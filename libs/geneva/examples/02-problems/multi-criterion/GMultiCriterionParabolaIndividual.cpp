/**
 * @file GMultiCriterionParabolaIndividual.cpp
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

#include "GMultiCriterionParabolaIndividual.hpp"

#include "geneva/genome/GProblemStoreT.hpp"

#include <utility>

//! [problem-store#1]
namespace {
/**
 * @brief The module's load-once store of per-criterion minima -- this problem's
 * hardware-independent constant data. Filled once from the config (in applyConfig) and
 * read by the free evaluator. A function-local static keeps its initialization order
 * well-defined across translation units.
 */
Gem::Geneva::Genome::GProblemStoreT<std::vector<double>> &minimaStore() {
    static Gem::Geneva::Genome::GProblemStoreT<std::vector<double>> store;
    return store;
}
} // namespace
//! [problem-store#1]

namespace Gem::Geneva {
/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
     * The evaluation hook: one parabola per criterion around its own minimum, with the minima read from the
     * module's load-once store. The first entry is the main result.
     *
     * @return The per-criterion raw results (size == the number of minima)
     */
//! [problem-multicriterion#2]
std::vector<double> GMultiCriterionParabolaIndividual::evaluate() const {
    //! [problem-store#3]
    const std::vector<double> &minima = minimaStore().get();
    //! [problem-store#3]

    auto const par_vec = this->parameterValues<double>(); // Retrieve the (external) parameters

    std::vector<double> results(par_vec.size());
    for(std::size_t i = 0; i < par_vec.size(); i++) {
        results[i] = Gem::Common::gsquared(par_vec[i] - minima[i]);
    }
    return results;
}
//! [problem-multicriterion#2]

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////

/******************************************************************************/
/**
 * Builds the flat genome's STRUCTURE only: one constrained double per minimum, in
 * [par_min, par_max]. applyConfig() draws the start values. How the values change is the adapting
 * algorithm's.
 */
Genome::GGenomeData GMultiCriterionParabolaIndividual::buildGenome(const Config &c) {
    const std::vector<double> minima = Gem::Common::stringToDoubleVec(c.minima);

    Genome::GGenomeBuilder b;
    for(std::size_t npar = 0; npar < minima.size(); npar++) {
        b.add<double>(Genome::Bounds{.lower = c.par_min, .upper = c.par_max});
    }
    return b.build();
}

/******************************************************************************/
/**
 * Per-object post-config hook: the number of results equals the number of parabolas
 * (= the number of minima), the per-criterion minima are stored in the module's load-once store for
 * evaluate(), and the start values are drawn, which would otherwise all lie in the middle of the range.
 */
void GMultiCriterionParabolaIndividual::applyConfig(
    GMultiCriterionParabolaIndividual &ind,
    const Config &c
) {
    //! [problem-multicriterion#1]
    std::vector<double> minima = Gem::Common::stringToDoubleVec(c.minima);
    ind.setNumberOfResults(minima.size());
    //! [problem-multicriterion#1]
    // Load the minima once into the module's store; the free evaluator reads them from there. The
    // number of results is genome structure (per-instance), so it stays on the individual.
    //! [problem-store#2]
    minimaStore().ensureLoaded([&minima] { return std::move(minima); });
    //! [problem-store#2]
    ind.randomInit(ActivityMode::ADAPTED);
}

/******************************************************************************/
} // namespace Gem::Geneva
