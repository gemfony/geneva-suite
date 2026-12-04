/**
 * @file GFMinIndividual.cpp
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

#include "GFMinIndividual.hpp"

#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"

#include <algorithm>
#include <any>
#include <functional>
#include <ranges>
#include <utility>

namespace Gem::Geneva {

/*******************************************************************************************/
/**
 * Allows to set the demo function
 *
 * @param target_function The id of the demo function
 */
void GFMinIndividual::setTargetFunction(TargetFunction target_function) {
    target_function_ = target_function;
}

/*******************************************************************************************/
/**
 * Allows to retrieve the demo function
 *
 * @return The id of the currently selected demo function
 */
TargetFunction GFMinIndividual::getTargetFunction() const {
    return target_function_;
}

/*******************************************************************************************/
/**
 * Retrieves the average value of sigma used in Gauss adaptors. Note: This function is highly
 * dependent on the parameter object loaded into this class. It is not meant for general
 * consumption; it lets an optimization monitor demo extract further information.
 *
 * @return The average value of sigma used in Gauss adaptors
 */
double GFMinIndividual::getAverageSigma() const {
    // The Gauss adaptor configuration is part of the OA-owned config (the genome is
    // structure-only), and the live evolving sigma is OA-owned scratch carried on the individual
    // itself (its GAuxiliaryStore). An individual queried in isolation (as here) is detached from
    // its slot, so this reports the configured SEED sigma the factory stamped at construction.
    return seed_sigma_;
}

/******************************************************************************/
/**
 * The actual value calculation takes place here
 *
 * @return The value of this object, as calculated with the evaluation function
 */
std::vector<double> GFMinIndividual::evaluate() {
    // Retrieve the parameters
    auto const par_vec = this->parameterValues<double>();

    // Perform the actual calculation
    switch(target_function_) {
    //-----------------------------------------------------------
    // A simple, multi-dimensional parabola
    case TargetFunction::GFM_PARABOLA:
        return {parabola(par_vec)};

    //-----------------------------------------------------------
    // A "noisy" parabola, i.e. a parabola with a very large
    // number of overlaid local optima
    case TargetFunction::GFM_NOISYPARABOLA:
        return {noisyParabola(par_vec)};
        //-----------------------------------------------------------
    };

    // Make the compiler happy
    return {0.};
}

/******************************************************************************/
/**
 * A simple n-dimensional parabola
 */
double GFMinIndividual::parabola(const std::vector<double> &par_vec) {
    return std::ranges::fold_left(
        par_vec | std::views::transform([](double x) { return Gem::Common::gsquared(x); }),
        0.,
        std::plus{}
    );
}

/******************************************************************************/
/**
 * A "noisy" parabola
 */
double GFMinIndividual::noisyParabola(const std::vector<double> &par_vec) {
    const double xsquared = std::ranges::fold_left(
        par_vec | std::views::transform([](double x) { return Gem::Common::gsquared(x); }),
        0.,
        std::plus{}
    );

    return (cos(xsquared) + 2.) * xsquared;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////

/******************************************************************************/
/**
 * Builds the flat genome's STRUCTURE only: one constrained-double group of par_dim values sharing a
 * single sigma. The adaptor settings live on the OA-owned config (see buildAdaptionConfig()), not in
 * the structure-only genome.
 */
Genome::GenomeData GFMinIndividual::buildGenome(const Config &c) {
    Genome::GGenomeBuilder b;
    b.addDoubles(
        c.par_dim,
        Genome::Bounds{.lower = c.min_var, .upper = c.max_var}
    ); // structure only; the adaptor lives on the OA config
    return b.build();
}

/******************************************************************************/
/**
 * Builds the OA-owned adaption configuration for a genome produced by this factory: the single shared
 * double group gets a Gauss adaptor with the configured parameters.
 */
std::shared_ptr<OptimizationAlgorithms::GAdaptionConfig>
GFMinIndividual::buildAdaptionConfig(const Genome::GGenome &sample, const Config &c) {
    namespace OA = Gem::Geneva::OptimizationAlgorithms;
    auto cfg = OA::makeAdaptionConfig(sample);
    for(std::size_t i = 0; i < cfg->doubleGroups().size(); i++) {
        cfg->groupDouble(i).gauss(
            {.sigma = c.sigma,
             .sigma_sigma = c.sigma_sigma,
             .min_sigma = c.min_sigma,
             .max_sigma = c.max_sigma,
             .adaption_probability = c.ad_prob}
        );
    }
    return cfg;
}

/******************************************************************************/
/**
 * Per-object post-config hook: applies the target function and stamps the seed sigma for the
 * getAverageSigma() telemetry hook.
 */
void GFMinIndividual::applyConfig(GFMinIndividual &ind, const Config &c) {
    ind.setTargetFunction(c.target_function);
    ind.seed_sigma_ = c.sigma;
}

/******************************************************************************/

} // namespace Gem::Geneva
