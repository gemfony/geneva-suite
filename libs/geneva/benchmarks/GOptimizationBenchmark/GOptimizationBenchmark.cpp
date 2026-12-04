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
            std::size_t const n_tests = gbc.getNTests();
            std::vector<xyWE> result_vec; // Will hold the results for each dimension
            std::vector<xyWE> timing_vec; // Will hold the results for each dimension
            std::vector<std::uint32_t> dim_vec =
                gbc.getParDim(); // Will hold the dimensions for each test row
            std::vector<std::uint32_t>::iterator it;
            std::string function_name;
            std::string function_code;
            std::tuple<double, double> var_boundaries;

            // Read the GFunctionIndividual configuration once. GFunctionIndividual is a flat individual driven by
            // the generic GIndividualFactory; this benchmark needs a different genome DIMENSION per row, so it
            // builds individuals directly through the static hooks (buildGenome / applyConfig / buildAdaptionConfig)
            // rather than through the factory (whose par_dim comes fixed from the config file).
            // The file also holds the base GGenome options, which buildConfigured() reads; they are
            // bound here as well, so that they are not unknown keys of this read.
            Individuals::GFunctionIndividual::Config gfi_cfg;
            {
                Gem::Common::GParserBuilder gpb;
                Gem::Common::registerFileSettings(gpb, gfi_cfg);
                Individuals::GFunctionIndividual base_options;
                base_options.addConfigurationOptions(gpb);
                gpb.parseConfigFile(Individuals::GFUNCTIONINDIVIDUALCONFIGFILE);
            }

            for(it = dim_vec.begin(); it != dim_vec.end(); ++it) {
                // Individual test results go here
                std::vector<double> best_result;
                // The time consumed until the optimization was terminated
                std::vector<double> time_consumed;
                // Holds timing measurements
                std::chrono::system_clock::time_point start_time;
                std::chrono::system_clock::time_point end_time;

                std::cout << "Starting new measurement with dimension " << *it << '\n';

                // Set the appropriate dimension of the function individuals
                gfi_cfg.par_dim = *it;

                // Run the desired number of tests
                for(std::size_t test = 0; test < n_tests; test++) {
                    // Create a GOptimizer-object for the loop
                    GOptimizer go_loop(geneva);

                    // Build a fresh individual for this dimension, fully configured the way the factory's get_as<>()
                    // would be (base options + demo function from the config file), but with the swept par_dim.
                    std::shared_ptr<Individuals::GFunctionIndividual> const g =
                        Individuals::GFunctionIndividual::buildConfigured(
                            gfi_cfg,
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
                        Individuals::GFunctionIndividual::buildAdaptionConfig(*g, gfi_cfg)
                    );

                    // Start recording of time
                    start_time = std::chrono::system_clock::now();

                    // Perform the actual optimization and extract the best individual
                    auto const p = go_loop.optimize()
                                       .getBestGlobalIndividual<Individuals::GFunctionIndividual>();

                    end_time = std::chrono::system_clock::now();

                    // Extract the function name in the first test row
                    if(it == dim_vec.begin() && test == 0) {
                        function_name = Individuals::GFunctionIndividual::getStringRepresentation(
                            p->getDemoFunction()
                        );
                        function_code = Individuals::GFunctionIndividual::get2DROOTFunction(
                            p->getDemoFunction()
                        );
                        var_boundaries =
                            std::tuple<double, double>{gfi_cfg.min_var, gfi_cfg.max_var};
                    }

                    // Add the fitness to the result vector
                    best_result.push_back(p->raw_fitness(0));

                    // Add timing information to the result vector
                    time_consumed.push_back(
                        std::chrono::duration<double>(end_time - start_time).count()
                    );
                }

                // Post process the vector, extracting mean and sigma
                std::tuple<double, double> result_y = GStandardDeviation<double>(best_result);
                std::tuple<double, double> timing2 = GStandardDeviation<double>(time_consumed);

                std::cout << '\n'
                          << "best result = " << std::get<0>(result_y) << " +/- "
                          << std::get<1>(result_y) << '\n'
                          << "timing      = " << std::get<0>(timing2) << " +/- "
                          << std::get<1>(timing2) << " s" << '\n'
                          << '\n';

                xyWE const result_e(
                    static_cast<double>(*it),
                    0.,
                    std::get<0>(result_y),
                    std::get<1>(result_y)
                );
                xyWE const timing_e(
                    static_cast<double>(*it),
                    0.,
                    std::get<0>(timing2),
                    std::get<1>(timing2)
                );

                result_vec.push_back(result_e);
                timing_vec.push_back(timing_e);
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
            (*timing_ptr) & timing_vec;
            (*gopt_ptr) & result_vec;

            // Create the canvas
            std::string const canvas_label =
                "Optimization benchmarks for function " + function_name;
            GPlotDesigner gpd(canvas_label, 1, 2);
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
