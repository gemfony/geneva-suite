/**
 * @file GOptimizationBenchmark.cpp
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

// Standard header files go here
#include <algorithm>
#include <chrono>
#include <iostream>

// Boost header files go here

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "dietrich/GPlotDesigner.hpp"
#include "geneva/GOptimizer.hpp"

#include "GOptimizationBenchmarkConfig.hpp"

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"

using namespace Gem::Geneva;
using namespace Gem::Common;
using namespace Gem::Dietrich;
using namespace Gem::Geneva::Benchmarks;

using xyWE = std::tuple<double, double, double, double>; // xy-values with errors

// NOLINTNEXTLINE(readability-function-size) -- single benchmark main: GOptimizer setup, the benchmark sweep and the resulting plotting all belong to one run
int main(int argc, char **argv) {
    // Geneva on courtier's launcher; every test below builds a GOptimizer of its own
    return runOptimization(
        argc,
        argv,
        {.produce = [&](GOptimizer & /*go*/, const GOptimizationDescription &geneva) -> int {
            // Load benchmark configuration options
            GOptimizationBenchmarkConfig const gbc("./config/GOptimizationBenchmark.json");

            // Loop over all dimensions and the number of tests in each dimension
            std::size_t const nTests = gbc.getNTests();
            std::vector<xyWE> resultVec; // Will hold the results for each dimension
            std::vector<xyWE> timingVec; // Will hold the results for each dimension
            std::vector<std::uint32_t> dimVec =
                gbc.getParDim(); // Will hold the dimensions for each test row
            std::vector<std::uint32_t>::iterator it;
            std::string functionName;
            std::string functionCode;
            std::tuple<double, double> varBoundaries;

            // Read the GFunctionIndividual configuration once. GFunctionIndividual is a flat individual driven by
            // the generic GIndividualFactory; this benchmark needs a different genome DIMENSION per row, so it
            // builds individuals directly through the static hooks (buildGenome / applyConfig / buildAdaptionConfig)
            // rather than through the factory (whose par_dim comes fixed from the config file).
            // The file also holds the base GGenome options, which buildConfigured() reads; they are
            // bound here as well, so that they are not unknown keys of this read.
            Individuals::GFunctionIndividual::Config gfiCfg;
            {
                Gem::Common::GParserBuilder gpb;
                Gem::Common::registerFileSettings(gpb, gfiCfg);
                Individuals::GFunctionIndividual base_options;
                base_options.addConfigurationOptions(gpb);
                gpb.parseConfigFile(Individuals::GFUNCTIONINDIVIDUALCONFIGFILE);
            }

            for(it = dimVec.begin(); it != dimVec.end(); ++it) {
                // Individual test results go here
                std::vector<double> bestResult;
                // The time consumed until the optimization was terminated
                std::vector<double> timeConsumed;
                // Holds timing measurements
                std::chrono::system_clock::time_point startTime, endTime;

                std::cout << "Starting new measurement with dimension " << *it << std::endl;

                // Set the appropriate dimension of the function individuals
                gfiCfg.par_dim = *it;

                // Run the desired number of tests
                for(std::size_t test = 0; test < nTests; test++) {
                    // Create a GOptimizer-object for the loop
                    GOptimizer go_loop(geneva);

                    // Build a fresh individual for this dimension, fully configured the way the factory's get_as<>()
                    // would be (base options + demo function from the config file), but with the swept par_dim.
                    std::shared_ptr<Individuals::GFunctionIndividual> const g =
                        Individuals::GFunctionIndividual::buildConfigured(
                            gfiCfg,
                            Individuals::GFUNCTIONINDIVIDUALCONFIGFILE
                        );

                    Gem::Common::checkThat(
                        g->getParameterSize() == *it,
                        "parameter size of individual != requested size: ",
                        g->getParameterSize(),
                        " / ",
                        *it
                    );
                    Gem::Common::checkThat(
                        go_loop.empty(),
                        "go contains ",
                        go_loop.size(),
                        " items when it should be empty."
                    );

                    // Make an individual known to the optimizer
                    go_loop.push_back(g);

                    // The genome carries only structure; the adaptor lives on an OA-owned config built from the
                    // same parameters (rebuilt here from g, whose dimension varies per measurement). Register it
                    // for the adapting algorithms (EA / SA).
                    go_loop.registerAdaptionConfig(
                        Individuals::GFunctionIndividual::buildAdaptionConfig(*g, gfiCfg)
                    );

                    // Start recording of time
                    startTime = std::chrono::system_clock::now();

                    // Perform the actual optimization and extract the best individual
                    auto const p = go_loop.optimize()
                                       .getBestGlobalIndividual<Individuals::GFunctionIndividual>();

                    endTime = std::chrono::system_clock::now();

                    // Extract the function name in the first test row
                    if(it == dimVec.begin() && test == 0) {
                        functionName = Individuals::GFunctionIndividual::getStringRepresentation(
                            p->getDemoFunction()
                        );
                        functionCode = Individuals::GFunctionIndividual::get2DROOTFunction(
                            p->getDemoFunction()
                        );
                        varBoundaries = std::tuple<double, double>{gfiCfg.min_var, gfiCfg.max_var};
                    }

                    // Add the fitness to the result vector
                    bestResult.push_back(p->raw_fitness(0));

                    // Add timing information to the result vector
                    timeConsumed.push_back(
                        std::chrono::duration<double>(endTime - startTime).count()
                    );
                }

                // Post process the vector, extracting mean and sigma
                std::tuple<double, double> resultY = GStandardDeviation<double>(bestResult);
                std::tuple<double, double> timing2 = GStandardDeviation<double>(timeConsumed);

                std::cout << std::endl
                          << "best result = " << std::get<0>(resultY) << " +/- "
                          << std::get<1>(resultY) << std::endl
                          << "timing      = " << std::get<0>(timing2) << " +/- "
                          << std::get<1>(timing2) << " s" << std::endl
                          << std::endl;

                xyWE const resultE(double(*it), 0., std::get<0>(resultY), std::get<1>(resultY));
                xyWE const timingE(double(*it), 0., std::get<0>(timing2), std::get<1>(timing2));

                resultVec.push_back(resultE);
                timingVec.push_back(timingE);
            }

            //-------------------------------------------------------------------------
            // Create plots from the result vector

            auto const timing_ptr = std::make_shared<GGraph2ED>();
            timing_ptr->setPlotMode(graphPlotMode::CURVE);
            timing_ptr->setPlotLabel("Timings of optimization runs [s]");
            timing_ptr->setXAxisLabel("Function Dimension");
            timing_ptr->setYAxisLabel("Seconds consumed");

            auto const gopt_ptr = std::make_shared<GGraph2ED>();
            gopt_ptr->setPlotMode(graphPlotMode::CURVE);
            gopt_ptr->setPlotLabel("Best measurements and errors");
            gopt_ptr->setXAxisLabel("Function Dimension");
            gopt_ptr->setYAxisLabel("Best Result");

            // Add the data to the plots
            (*timing_ptr) & timingVec;
            (*gopt_ptr) & resultVec;

            // Create the canvas
            std::string const canvasLabel = "Optimization benchmarks for function " + functionName;
            GPlotDesigner gpd(canvasLabel, 1, 2);
            gpd.setCanvasDimensions(800, 1200);

            // Register the two plots
            gpd.registerPlotter(timing_ptr);
            gpd.registerPlotter(gopt_ptr);

            // Emit the result file
            gpd.writeToFile(gbc.getResultFileName());
            return 0;
        }}
    );
}
