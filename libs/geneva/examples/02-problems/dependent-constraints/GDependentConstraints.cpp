/**
 * @file GDependentConstraints.cpp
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
#include <iostream>

// Boost header files go here

// Geneva header files go here
#include "common/GCommandLineParser.hpp" // registerCLSettings() needs the command-line proxies
#include "common/GSettings.hpp"
#include "geneva/GOptimizer.hpp"

// The individual that should be optimized
#include "geneva/individuals/GFunctionIndividual.hpp"

using namespace Gem::Geneva;

/** The program's own options, in the launcher's command line and help text */
struct ProgramOptions {
    bool print_valid = false;                ///< --valid_only
    bool use_raw_fitness = false;            ///< --use_raw_fitness
    std::optional<std::string> monitor_spec; ///< --monitor_spec
    bool observe_boundaries = false;         ///< --observe_boundaries

    /** @brief The options @return The description */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(
            setting(
                "valid_only",
                &ProgramOptions::print_valid,
                "Enforces output of valid solutions only"
            ),
            setting(
                "use_raw_fitness",
                &ProgramOptions::use_raw_fitness,
                "Plot untransformed fitness value, even if a transformation takes place for the "
                "purpose of optimization"
            ),
            setting(
                "monitor_spec",
                &ProgramOptions::monitor_spec,
                "Allows you to specify variables to be monitored like this: \"d(0, -10, 10)\" (a "
                "double, by its index)"
            ),
            setting(
                "observe_boundaries",
                &ProgramOptions::observe_boundaries,
                "Only plot inside of specified boundaries (no effect, when --monitor_spec hasn't "
                "been "
                "set)"
            )
        );
    }
};

// NOLINTNEXTLINE(readability-function-size) -- example dependent-constraints' main(): a single linear setup script (CLI options, GOptimizer construction, constraint-combiner wiring, adaption-config registration, run); splitting would scatter tightly sequential one-shot setup steps
int main(int argc, char **argv) {
    ProgramOptions options;
    auto &[print_valid, use_raw_fitness, monitor_spec, observe_boundaries] = options;
    auto const user_options = [&](Gem::Common::GParserBuilder &gpb) {
        Gem::Common::registerCLSettings(gpb, options);
    };

    return runOptimization(
        argc,
        argv,
        {.user_options = user_options, .optimize = [&](GOptimizer &go) -> int {
             //---------------------------------------------------------------------------
             // Create a factory for GFunctionIndividual objects and perform
             // any necessary initial work.
             auto const gfi_ptr = std::make_shared<Individuals::GFunctionIndividualFactory>();

             // We want the GFunctionIndividual objects to always use bounded parameters. This is expressed in the
             // config file (config/GFunctionIndividual.json: "parameter_type": "BOUNDED_PER_PARAMETER") rather
             // than through a factory setter -- the generic GIndividualFactoryT re-applies its config file on
             // every produced object, so a programmatic setter would not stick. The same file chooses how
             // invalid individuals are evaluated: this example ships "eval_policy": "USESIGMOID"
             // (config/config-overrides.json in its source directory); with the default,
             // USESIMPLEEVALUATION, the constraints would not influence the search.

             //---------------------------------------------------------------------------
             // Register a progress plotter with the global optimization algorithm factory
             if(monitor_spec) {
                 auto const progplot_ptr = std::make_shared<GProgressPlotMonitor>();

                 progplot_ptr->setProfileSpec(*monitor_spec);
                 progplot_ptr->setObserveBoundaries(observe_boundaries);
                 progplot_ptr->setMonitorValidOnly(
                     print_valid
                 ); // Only record valid parameters, when print_valid is set to true
                 progplot_ptr->setUseRawEvaluation(
                     use_raw_fitness
                 ); // Use untransformed evaluation values for logging

                 go.registerMonitor(progplot_ptr);
             }

             //---------------------------------------------------------------------------
             // Add a number of start values to the go object. We also add some constraint definitions here.
             for(std::size_t i = 0; i < 10; i++) {
                 std::shared_ptr<Individuals::GFunctionIndividual> const p =
                     gfi_ptr->get_as<Individuals::GFunctionIndividual>();

                 // Create the constraint objects
                 Individuals::GDoubleSumConstraint const doublesum_constraint(1.);
                 Individuals::GSphereConstraint const sphere_constraint(3.);
                 // The sum of all variables must be 1 +/- 0.05
                 Individuals::GDoubleSumGapConstraint const gap_constraint(1., 0.05);

                 // Give the constraints to the individual. Constraints are C++ objects (classes
                 // derived from Genome::GConstraint), the general, type-safe way to formulate
                 // arbitrary dependent constraints. Several are combined by the individual's setting
                 // constraint_combiner_policy (config/GFunctionIndividual.json; MULTIPLYINVALID by
                 // default: the product of the levels of the violated ones).
                 p->addConstraint(doublesum_constraint);
                 p->addConstraint(sphere_constraint);
                 p->addConstraint(gap_constraint);

                 go.push_back(p);
             }

             //---------------------------------------------------------------------------

             // How the parameters change is the adapting algorithm's, given with it as its adaption
             // file: -a "ea(adaption=GFunctionIndividual.json)" (the file of Geneva's adaption
             // directory, which the build places beside the program).

             // Perform the actual optimization
             auto const p =
                 go.optimize().getBestGlobalIndividual<Individuals::GFunctionIndividual>();

             // Here you can do something with the best individual ("p") found.
             // We simply print its content here, by means of an operator<< implemented
             // in the GFunctionIndividual code.
             std::cout << "Best result found:" << '\n' << p << '\n';

             // The evaluation policy of this example's configuration (USESIGMOID) makes an invalid
             // individual worse than every valid one, so the best one found fulfils the constraints.
             if(not p->isValid()) {
                 std::cerr << "The best result found violates the constraints\n";
                 return 1;
             }
             return 0;
         }}
    );
}
