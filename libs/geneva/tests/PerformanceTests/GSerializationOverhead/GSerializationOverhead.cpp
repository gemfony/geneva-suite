/**
 * @file GSerializationOverhead.cpp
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
 * Measures, for genomes of 1 to 100 doubles in each of the four genome structures of
 * GTestIndividual2, the time of N_MEASUREMENTS adaptions and of N_MEASUREMENTS serialization round
 * trips, and draws them into result.C (a ROOT macro). As a registered test it also checks the round
 * trip: an object read back from its serialization must equal the object written, else the program
 * ends with 1 (the times are not checked).
 */

// Standard header files go here
#include <chrono>
#include <cstddef>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

// Geneva header files go here
#include "GTestIndividual2.hpp"
#include "common/GFatalReport.hpp"
#include "dietrich/GPlotDesigner.hpp"
#include "geneva/oa/GAdaption.hpp"

// The number of consecutive adaptions, and of consecutive round trips, of one measurement
const std::size_t N_MEASUREMENTS = 100;
// The largest genome measured: sizes 1 to 9 in steps of 1, then 10 to MAX_SIZE in steps of 10
const std::size_t MAX_SIZE = 100;

// The serialization mode of the round trips
const Gem::Common::SerializationMode SER_MODE = Gem::Common::SerializationMode::BINARY;

using namespace Gem::Common;
using namespace Gem::Dietrich;
using namespace Gem::Geneva;
using namespace Gem::Geneva::Individuals;

int main() {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    std::string const caption = "Times for adaption and serialization (" +
                                Gem::Common::to_string(N_MEASUREMENTS) +
                                " measurements each; serialization in " +
                                std::string(serializationModeToString(SER_MODE)) + ")";
    auto const &structures = gem_enum_names(ParameterType{});
    GPlotDesigner gpd(caption, 2, structures.size());

    for(auto const &[structure, name] : structures) {
        auto const adapt_graph = std::make_shared<GGraph2D>();
        auto const ser_graph = std::make_shared<GGraph2D>();
        for(auto const &[graph, what] :
            {std::pair{adapt_graph, "Adaption"}, std::pair{ser_graph, "Serialization"}}) {
            graph->setPlotMode(Gem::Dietrich::GraphPlotMode::CURVE);
            graph->setPlotLabel(std::string(name) + " / " + what);
            graph->setXAxisLabel("Number of parameters");
            graph->setYAxisLabel("Time (s)");
        }

        for(std::size_t s = 1; s <= MAX_SIZE; s += (s < 10 ? 1 : 10)) {
            auto const gti_ptr = std::make_shared<GTestIndividual2>(s, structure);

            // One adaptor held across the measurement loop: the adaption state is the algorithm's,
            // and a standalone individual is adapted through it
            OptimizationAlgorithms::GStandaloneAdaptor adaptor(
                *gti_ptr,
                gti_ptr->testAdaptionConfig()
            );

            auto const pre_adapt = std::chrono::steady_clock::now();
            for(std::size_t i = 0; i < N_MEASUREMENTS; i++) {
                adaptor.adapt(*gti_ptr);
            }
            auto const post_adapt = std::chrono::steady_clock::now();

            // The round trip, checked once outside the timed loop
            GTestIndividual2 read_back(1, ParameterType::UNBOUNDED_SHARED);
            read_back.fromString(gti_ptr->toString(SER_MODE), SER_MODE);
            if(read_back != *gti_ptr) {
                std::cout << "FAIL: a genome of " << s << " doubles (" << name
                          << ") differs after a round trip" << '\n';
                return 1;
            }

            auto const pre_serialization = std::chrono::steady_clock::now();
            for(std::size_t i = 0; i < N_MEASUREMENTS; i++) {
                gti_ptr->fromString(gti_ptr->toString(SER_MODE), SER_MODE);
            }
            auto const post_serialization = std::chrono::steady_clock::now();

            adapt_graph->add(
                static_cast<double>(s),
                std::chrono::duration<double>(post_adapt - pre_adapt).count()
            );
            ser_graph->add(
                static_cast<double>(s),
                std::chrono::duration<double>(post_serialization - pre_serialization).count()
            );
        }

        gpd.registerPlotter(adapt_graph);
        gpd.registerPlotter(ser_graph);
    }

    // Emit the result file
    gpd.writeToFile("result.C");
    return 0;
}
