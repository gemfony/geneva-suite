/**
 * @file GStarterIndividual.cpp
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

#include "GStarterIndividual.hpp"

#include "common/GChecks.hpp"
#include "common/GEnumerate.hpp"

#include <algorithm>
#include <any>
#include <functional>
#include <ranges>

namespace Gem::Geneva {

/******************************************************************************/
/**
 * Allows to set the demo function
 *
 * @param target_function The id of the demo function
 */
void GStarterIndividual::setTargetFunction(TargetFunction target_function) {
    target_function_ = target_function;
}

/******************************************************************************/
/**
 * Allows to retrieve the demo function
 *
 * @return The id of the currently selected demo function
 */
TargetFunction GStarterIndividual::targetFunction() const {
    return target_function_;
}

/******************************************************************************/
/**
 * Emit information about this individual
 */
// clang-format off
//! [results-print]
std::string GStarterIndividual::print() {
    std::ostringstream result;

    // Retrieve the parameters
    auto const par_vec = this->parameterValues<double>();

    result << "GStarterIndividual with target function "
           << (target_function_ == TargetFunction::PARABOLA ? " PARABOLA"
                                                           : " NOISY PARABOLA")
           << '\n'
           << "and raw fitness " << this->rawFitness(0)
           << " has the following parameter values:" << '\n';

    for(auto const& [i, x] : Gem::Common::enumerate(par_vec)) {
        result << i << ": " << x << '\n';
    }

    return result.str();
}
//! [results-print]
// clang-format on

/******************************************************************************/
/**
 * The actual value calculation takes place here
 *
 * @return The value of this object, as calculated with the evaluation function
 */
//! [quickstart-evaluate]
std::vector<double> GStarterIndividual::evaluate() const {
    // Retrieve the parameters
    auto const par_vec = this->parameterValues<double>();

    // Perform the actual calculation
    switch(target_function_) {
    //-----------------------------------------------------------
    // A simple, multi-dimensional parabola
    case TargetFunction::PARABOLA:
        return {parabola(par_vec)};

    //-----------------------------------------------------------
    // A "noisy" parabola, i.e. a parabola with a very large
    // number of overlaid local optima
    case TargetFunction::NOISY_PARABOLA:
        return {noisyParabola(par_vec)};
        //-----------------------------------------------------------
    };

    // Make the compiler happy
    return {0.};
}
//! [quickstart-evaluate]

/******************************************************************************/
/**
 * A simple n-dimensional parabola
 */
double GStarterIndividual::parabola(const std::vector<double> &par_vec) const {
    return std::ranges::fold_left(
        par_vec | std::views::transform([](double x) { return x * x; }),
        0.,
        std::plus{}
    );
}

/******************************************************************************/
/**
 * A "noisy" parabola
 */
double GStarterIndividual::noisyParabola(const std::vector<double> &par_vec) const {
    const double xsquared = std::ranges::fold_left(
        par_vec | std::views::transform([](double x) { return x * x; }),
        0.,
        std::plus{}
    );

    return (cos(xsquared) + 2.) * xsquared;
}

/******************************************************************************/
/**
 * @brief Changes this individual for the standard tests: the genome's change (which random-initialises
 * every parameter) and the target function, the one member this class adds.
 *
 * @return Whether the individual was changed (always true)
 */
bool GStarterIndividual::modifyForTest() {
    Genome::GGenome::modifyForTest();
    target_function_ = (target_function_ == TargetFunction::PARABOLA)
                         ? TargetFunction::NOISY_PARABOLA
                         : TargetFunction::PARABOLA;
    return true;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * Allows to output a GStarterIndividual (or convert it to a string) via its operator<<
 */
std::ostream &operator<<(std::ostream &stream, const std::unique_ptr<GStarterIndividual> &gsi_ptr) {
    stream << gsi_ptr->print();
    return stream;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////

/******************************************************************************/
/**
 * Builds the flat genome's STRUCTURE only: one constrained double per start value, in [lower, upper). The start value is the genome's initial value; the
 * optimization algorithm random-initialises within bounds. How the values change is the adapting
 * algorithm's (its adaption file, GStarterAdaption.json).
 */
//! [quickstart-buildgenome#1]
Genome::GGenomeData GStarterIndividual::buildGenome(const Config &c) {
    //! [quickstart-buildgenome#1]
    c.check(); // the Config of a caller that did not read it from a file

    // clang-format off
    //! [quickstart-buildgenome#2]
    Genome::GGenomeBuilder b;
    for(std::size_t i = 0; i < c.start_values.size(); i++) {
        b.add<double>(Genome::Bounds{.lower = c.lower_boundaries.at(i),
                                   .upper = c.upper_boundaries.at(i)})
            .init(c.start_values.at(i));
    }
    return b.build();
}
    //! [quickstart-buildgenome#2]
// clang-format on

/******************************************************************************/
/**
 * Per-object post-config hook: stamps the (non-genome) target function.
 */
void GStarterIndividual::applyConfig(GStarterIndividual &ind, const Config &c) {
    ind.setTargetFunction(c.target_function);
}

/******************************************************************************/

} // namespace Gem::Geneva
