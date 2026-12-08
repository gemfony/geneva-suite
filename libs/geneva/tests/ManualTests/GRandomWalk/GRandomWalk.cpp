/**
 * @file GRandomWalk.cpp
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

/*
 * Draws the two-dimensional random walk that the adaption of a genome of two doubles makes, for
 * each of the four genome structures of GTestIndividual2, into result.C (a ROOT macro): N_POINTS
 * adaptions without selection. As a registered test it also checks the walk: a bounded value
 * that leaves [-10, 10], or a walk that never leaves its start, ends the program with 1.
 */

// Standard header files go here
#include <cstddef>
#include <iostream>
#include <memory>
#include <string>

// Geneva header files go here
#include "GTestIndividual2.hpp"
#include "dietrich/plotting/GDataLog.hpp"
#include "geneva/oa/GAdaption.hpp"

using namespace Gem::Common;
using namespace Gem::Dietrich;
using namespace Gem::Geneva;
using namespace Gem::Geneva::Individuals;

const std::size_t N_POINTS = 1000;

int main() {
    std::string const caption = "Random walks by adaption of the four genome structures";
    GDataLog log(caption, 2, 2);

    for(auto const &[structure, name] : gem_enum_names(ParameterType{})) {
        GPlotSpec spec(PlotKind::GRAPH_2D);
        spec.plot_mode = GraphPlotMode::CURVE;
        spec.name = std::string(name);
        spec.x_label = "x";
        spec.y_label = "y";
        auto const walk = log.declareSeries(spec);

        auto const gti_ptr = std::make_shared<GTestIndividual2>(2, structure);
        bool const bounded = structure == ParameterType::BOUNDED_SHARED ||
                             structure == ParameterType::BOUNDED_PER_PARAMETER;

        // One adaptor held across the walk, so the self-adapting sigma persists between steps: the
        // adaption state is the algorithm's, and a standalone individual is adapted through it
        Gem::Geneva::OptimizationAlgorithms::GStandaloneAdaptor adaptor(
            *gti_ptr,
            gti_ptr->testAdaptionConfig()
        );

        auto const start = gti_ptr->parameterValues<double>();
        bool moved = false;
        for(std::size_t i = 0; i < N_POINTS; i++) {
            auto const par = gti_ptr->parameterValues<double>();
            log.append(walk, par[0], par[1]);
            moved = moved || par != start;
            for(double const x : par) {
                if(bounded && (x < -10. || x > 10.)) {
                    std::cout << "FAIL: " << name << ": the value " << x << " left [-10, 10]"
                              << '\n';
                    return 1;
                }
            }

            adaptor.adapt(*gti_ptr);
        }
        if(not moved) {
            std::cout << "FAIL: " << name << ": the walk never left its start" << '\n';
            return 1;
        }
    }

    // Emit the result file
    log.writeToFile("result.C", PlotBackend::ROOT);
    return 0;
}
