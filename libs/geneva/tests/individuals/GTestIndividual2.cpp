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

#include "GTestIndividual2.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include <algorithm>
#include <cstddef>
#include <functional>
#include <istream>
#include <memory>
#include <ostream>
#include <ranges>
#include <utility>
#include <vector>

namespace Gem::Geneva::Individuals {

/******************************************************************************/
/**
 * @brief The default constructor -- private, as it is only needed for (de-)serialization purposes
 */
GTestIndividual2::GTestIndividual2() = default;

/******************************************************************************/
/**
 * @brief The standard constructor
 *
 * @param n_objects The number of double parameters the genome holds
 * @param structure Bounded or unbounded parameters, in one adaption group or in one each
 */
GTestIndividual2::GTestIndividual2(std::size_t n_objects, ParameterType structure) {
    Genome::GGenomeBuilder b;
    switch(structure) {
    case ParameterType::UNBOUNDED_SHARED:
        b.add<double>(n_objects, Genome::Unbounded{.init_range = {-10., 10.}});
        break;

    case ParameterType::BOUNDED_SHARED:
        b.add<double>(n_objects, Genome::Bounds{-10., 10.});
        break;

    case ParameterType::UNBOUNDED_PER_PARAMETER:
        b.add<double>(n_objects, Genome::Unbounded{.init_range = {-10., 10.}}).separateGroups();
        break;

    case ParameterType::BOUNDED_PER_PARAMETER:
        b.add<double>(n_objects, Genome::Bounds{-10., 10.}).separateGroups();
        break;

    default:
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "Invalid genome structure requested: " << structure << '\n'
        );
    }

    this->setGenome(b.build());
}

/******************************************************************************/
/**
 * @brief The copy constructor
 */
GTestIndividual2::GTestIndividual2(const GTestIndividual2 &) = default;

/******************************************************************************/
/**
 * @brief The standard destructor
 */
GTestIndividual2::~GTestIndividual2() = default;

/******************************************************************************/
/**
 * @brief Builds the OA-owned adaption configuration for this individual
 *
 * Every double group of this genome gets a Gauss adaptor (sigma 0.025 / sigma_sigma 0.1 / [0, 1] /
 * ad_prob 1).
 *
 * @return The adaption configuration covering all double groups
 */
OptimizationAlgorithms::GAdaptionConfig GTestIndividual2::testAdaptionConfig() const {
    namespace OA = Gem::Geneva::OptimizationAlgorithms;
    auto cfg = OA::makeAdaptionConfig(*this);
    for(std::size_t i = 0; i < cfg.doubleGroups().size(); i++) {
        cfg.groupDouble(i).gauss(
            {.sigma = 0.025,
             .sigma_sigma = 0.1,
             .min_sigma = 0.,
             .max_sigma = 1.,
             .adaption_probability = 1.}
        );
    }
    return cfg;
}

/******************************************************************************/
/**
 * @brief The actual fitness calculation takes place here.
 *
 * Computes the sum of the squares of all double parameters (a parabola).
 *
 * @return The fitness as a one-element vector (single criterion)
 */
std::vector<double> GTestIndividual2::evaluate() const {
    // We just calculate the square of all double values
    auto const par_vec = this->parameterValues<double>();

    // Calculate the value of the parabola
    return {std::ranges::fold_left(
        par_vec | std::views::transform([](double x) { return Gem::Common::gsquared(x); }),
        0.,
        std::plus{}
    )};
}

/******************************************************************************/

} /* namespace Gem::Geneva::Individuals */
