/**
 * @file GParameterObjectUsagePatterns.cpp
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
#include "common/GArchiveNamed.hpp"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <iostream>
#include <ranges>
#include <string_view>
#include <tuple>
#include <vector>

// Boost header files go here
#include <boost/json.hpp>

// Geneva header files go here
#include "common/GCommonHelperFunctions.hpp"
#include "common/GConfigEmission.hpp"
#include "common/GFatalReport.hpp"
#include "common/GJsonIO.hpp"
#include "common/record/GRecorder.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/oa/GAdaption.hpp"

using namespace Gem::Geneva;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

/******************************************************************************/
/**
 * A minimal flat individual, used here only to demonstrate genome inspection /
 * adaption. It carries no extra members, so the CRTP base GGenomeT
 * supplies clone_(); only a constructor (which authors the genome) and a trivial
 * evaluate() remain.
 */
class GDemoIndividual : public Genome::GGenomeT<GDemoIndividual> {
public:
    using genome_only =
        void; // b2: genome-only flat leaf -- opt into GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GDemoIndividual";

    GDemoIndividual() {
        // The builder declares only the genome's STRUCTURE; the adaptors live on an OA-owned config
        // of the program (demoAdaptionConfig()).
        Genome::GGenomeBuilder b;
        b.addDoubles(
            2,
            Genome::Bounds{.lower = -10., .upper = 10.}
        ); // two doubles in [-10, 10), one adaption group
        b.addInt32(Genome::Bounds{.lower = 0, .upper = 5}); // one int32 in [0, 5]
        this->setGenome(b.build());
        this->randomInit(activityMode::ALLPARAMETERS);
    }

protected:
    std::vector<double> evaluate() override {
        auto const v = this->parameterValues<double>();
        return {std::ranges::fold_left(
            v | std::views::transform([](double x) { return x * x; }),
            0.,
            std::plus{}
        )};
    }
};

/******************************************************************************/
/**
 * The adaption configuration this program uses for a GDemoIndividual: a Gauss adaptor on the double
 * group, a flip adaptor on the int. It belongs to the program (the algorithm's side), not to the
 * individual, which describes only its parameters.
 */
//! [adaptors-mixed-channels]
std::shared_ptr<OA::GAdaptionConfig> demoAdaptionConfig(const GDemoIndividual &ind) {
    auto cfg = OA::makeAdaptionConfig(ind);
    cfg->groupDouble(0).gauss(
        {.sigma = 0.5,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-3,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    );
    cfg->groupInt32(0).flip({.adaption_probability = 1.});
    return cfg;
}
//! [adaptors-mixed-channels]

/******************************************************************************/
/**
 * Prints the shape of a freshly built genome: the per-channel value arrays and
 * the number of adaption groups registered for each channel.
 */
void printGenome(const std::string &title, const Genome::GenomeData &g) {
    std::cout << title << '\n';
    std::cout << "  double values (" << g.dv.size() << "): ";
    for(double const v : g.dv) {
        std::cout << v << ' ';
    }
    std::cout << "\n  float  values (" << g.fv.size() << "): ";
    for(float const v : g.fv) {
        std::cout << v << ' ';
    }
    std::cout << "\n  int32  values (" << g.iv.size() << "): ";
    for(std::int32_t const v : g.iv) {
        std::cout << v << ' ';
    }
    std::cout << "\n  bool   values (" << g.bv.size() << "): ";
    for(std::uint8_t const v : g.bv) {
        std::cout << static_cast<int>(v) << ' ';
    }
    std::cout << "\n  adaption groups -> double: " << g.layout->d.groups.size()
              << ", float: " << g.layout->f.groups.size()
              << ", int32: " << g.layout->i.groups.size() << ", bool: " << g.layout->b.groups.size()
              << "\n\n";
}

/******************************************************************************/
/**
 * This example demonstrates how a flat genome is authored with the GGenomeBuilder
 * and how it is inspected. All parameters of an individual are declared once via
 * the builder.
 */
// NOLINTNEXTLINE(readability-function-size) -- single demo main walking through the flat-genome usage patterns end to end (config emission, builder use, inspection)
int main(int argc, char *const *argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    // --update_configs: materialize the one configuration file this demo owns (the GFunctionIndividual
    // factory's), then exit. Constructing the factory with GParserBuilder in update-in-place mode
    // creates/rewrites ./config/GFunctionIndividual.json from code defaults.
    if(Gem::Common::configEmissionRequested(argc, argv)) {
        Gem::Common::beginConfigEmission();
        Individuals::GFunctionIndividualFactory(Individuals::GFUNCTIONINDIVIDUALCONFIGFILE).get();
        Gem::Common::finishConfigEmission();
        return 0;
    }

    //===========================================================================
    // 1) A complete individual's genome, dumped to a JSON document.
    //    The factory produces an individual with a full flat genome from its JSON
    //    config; toJSON() serialises that genome's parameters.

    {
        auto const gfi_ptr = std::make_shared<Individuals::GFunctionIndividualFactory>(
            Individuals::GFUNCTIONINDIVIDUALCONFIGFILE
        );

        std::shared_ptr<Genome::GGenome> const gfi_test = gfi_ptr->get();

        // Make sure the individual is "clean", i.e. the processed flag is set
        gfi_test->set_processing_status(Gem::Courtier::processingStatus::DO_PROCESS);
        gfi_test->process();

        boost::json::object doc;
        doc["parameterset"] = gfi_test->toJSON();
        Gem::Common::writeJsonFile("result.json", doc);

        // Now run this program and see the file "result.json" for the output
    }

    //===========================================================================
    // 2) Authoring patterns: STRUCTURE with the GGenomeBuilder, ADAPTORS on the config.
    //
    // The genome carries only structure. The GGenomeBuilder declares the parameter groups and tunes
    // the init policy (.init / .perimeter / .adaptionMode); the *adaptors* live on an OA-owned
    // GAdaptionConfig built from the finished genome and authored through a fluent API that mirrors the
    // builder one-to-one (groupDouble(i).gauss(...) / groupInt32(i).flip({...}) / forLabel(...)). The
    // optimization algorithm is then handed that config: setAdaptionConfig() on a typed algorithm, or
    // the same numbers in an adaption file, -a "ea(adaption=<file>)".
    //
    // Every parameter type has the same calls, and a call says what its numbers are:
    //   addDoubles(n, Genome::Bounds{lower, upper})               -- n bounded parameters, ONE adaption group
    //   addDoubles(n, Genome::Unbounded{.init_range = {lo, hi}})  -- n parameters without bounds
    //   addDouble(...)                                            -- a single parameter
    //   .init(value) / .init(vector)                              -- start values
    //   .separateGroups()                                         -- each parameter its own adaption group

    { // Constrained doubles: a single scalar (group 0), a shared-sigma group (1), and an array (2 & 3).
        Genome::GGenomeBuilder b;
        b.addDouble(Genome::Bounds{.lower = -10., .upper = 10.}).init(1.);
        b.addDoubles(3, Genome::Bounds{.lower = -5., .upper = 5.});
        b.addDoubles(2, Genome::Bounds{.lower = -1., .upper = 1.}).separateGroups();
        auto const genome = b.build();
        auto const cfg = std::make_shared<OA::GAdaptionConfig>(*genome.layout);
        for(std::size_t i = 0; i < cfg->doubleGroups().size(); i++) {
            cfg->groupDouble(i).gauss(
                {.sigma = 0.5,
                 .sigma_sigma = 0.8,
                 .min_sigma = 1e-3,
                 .max_sigma = 2.,
                 .adaption_probability = 1.}
            ); // the same Gauss config on each group
        }
        printGenome("Constrained doubles (single + group + array):", genome);
    }

    { // Doubles without bounds: the init range says where a random start is drawn and how wide a Gauss
        // step is, but it is NOT a constraint (no folding takes place).
        Genome::GGenomeBuilder b;
        b.addDouble(Genome::Unbounded{.init_range = {0., 1.}}).init(0.5); // left un-adapted here
        b.addDoubles(4, Genome::Unbounded{.init_range = {-10., 10.}});
        auto const genome = b.build();
        auto const cfg = std::make_shared<OA::GAdaptionConfig>(*genome.layout);
        cfg->groupDouble(1).gauss(
            {.sigma = 0.025,
             .sigma_sigma = 0.1,
             .min_sigma = 0.,
             .max_sigma = 1.,
             .adaption_probability = 1.}
        ); // group 1 is the group of four
        printGenome("Unbounded (plain) doubles:", genome);
    }

    { // Floats behave exactly like doubles, on their own value channel.
        Genome::GGenomeBuilder b;
        b.addFloat(Genome::Bounds{.lower = -2.f, .upper = 2.f}).init(0.f);
        auto const genome = b.build();
        auto const cfg = std::make_shared<OA::GAdaptionConfig>(*genome.layout);
        cfg->groupFloat(0).gauss(
            {.sigma = 0.5f,
             .sigma_sigma = 0.8f,
             .min_sigma = 1e-3f,
             .max_sigma = 2.f,
             .adaption_probability = 1.f}
        );
        printGenome("Constrained floats:", genome);
    }

    { // A bi-gaussian adaptor (two superimposed gaussians) on a constrained double.
        Genome::GGenomeBuilder b;
        b.addDouble(Genome::Bounds{.lower = -10., .upper = 10.}).init(0.);
        auto const genome = b.build();
        auto const cfg = std::make_shared<OA::GAdaptionConfig>(*genome.layout);
        cfg->groupDouble(0).biGauss(
            {.sigma1 = 0.5,
             .sigma_sigma1 = 0.8,
             .min_sigma1 = 1e-3,
             .max_sigma1 = 2.,
             .sigma2 = 0.5,
             .sigma_sigma2 = 0.8,
             .min_sigma2 = 1e-3,
             .max_sigma2 = 2.,
             .delta = 0.5,
             .sigma_delta = 0.8,
             .min_delta = 0.,
             .max_delta = 2.,
             .adaption_probability = 1.}
        );
        printGenome("Constrained double with a bi-gaussian adaptor:", genome);
    }

    { // Integer parameters: an integer Gauss adaptor and a flip adaptor.
        Genome::GGenomeBuilder b;
        b.addInt32(Genome::Bounds{.lower = -100, .upper = 100}).init(0);
        b.addInt32s(3, Genome::Bounds{.lower = 0, .upper = 9});
        auto const genome = b.build();
        auto const cfg = std::make_shared<OA::GAdaptionConfig>(*genome.layout);
        cfg->groupInt32(0).intGauss(
            {.sigma = 2.,
             .sigma_sigma = 0.8,
             .min_sigma = 1.,
             .max_sigma = 5.,
             .adaption_probability = 1.}
        );
        cfg->groupInt32(1).flip({.adaption_probability = 1.});
        printGenome("Constrained int32 (gauss + flip):", genome);
    }

    { // Boolean parameters: a single switch and a group, both flip-adapted.
        Genome::GGenomeBuilder b;
        b.addBool().init(true);
        b.addBools(4);
        auto const genome = b.build();
        auto const cfg = std::make_shared<OA::GAdaptionConfig>(*genome.layout);
        cfg->groupBool(0).flip({.adaption_probability = 1.});
        cfg->groupBool(1).flip({.adaption_probability = 0.5});
        printGenome("Booleans (single + group):", genome);
    }

    { // Per-group tuning: the structural policy (.init / .perimeter / adaptionMode(NEVER) -- a frozen,
        // "inactive" group) stays on the builder; the adaptor is authored on the config for the active groups.
        //! [problem-handle-tuning#1]
        Genome::GGenomeBuilder b;
        b.addDoubles(2, Genome::Bounds{.lower = -10., .upper = 10.}).init(3.);
        b.addDoubles(2, Genome::Bounds{.lower = -10., .upper = 10.}).perimeter(-1., 1.);
        b.addDoubles(2, Genome::Bounds{.lower = -10., .upper = 10.})
            .adaptionMode(adaptionMode::NEVER); // frozen
        //! [problem-handle-tuning#1]
        //! [problem-handle-tuning#3]
        auto const genome = b.build();
        //! [problem-handle-tuning#3]
        auto const cfg = std::make_shared<OA::GAdaptionConfig>(*genome.layout);
        // Author the Gauss adaptor on every group; the frozen group (built adaptionMode::NEVER) is
        // inactive, so the adaption kernel skips it regardless.
        for(std::size_t i = 0; i < cfg->doubleGroups().size(); i++) {
            cfg->groupDouble(i).gauss(
                {.sigma = 0.5,
                 .sigma_sigma = 0.8,
                 .min_sigma = 1e-3,
                 .max_sigma = 2.,
                 .adaption_probability = 1.}
            );
        }
        printGenome("Per-group init / perimeter / frozen:", genome);
    }

    //===========================================================================
    // 3) Inspecting and mutating a flat individual.

    {
        GDemoIndividual ind;

        auto const dvals = ind.parameterValues<double>();
        std::cout << "GDemoIndividual double values: ";
        for(double const v : dvals) {
            std::cout << v << ' ';
        }
        std::cout << '\n';

        auto const ivals = ind.parameterValues<std::int32_t>();
        std::cout << "GDemoIndividual int32 values: ";
        for(std::int32_t const v : ivals) {
            std::cout << v << ' ';
        }
        std::cout << '\n';

        std::vector<double> lower;
        std::vector<double> upper;
        ind.boundaries(lower, upper);
        std::cout << "Double boundaries:";
        for(auto const &[lo, hi] : std::views::zip(lower, upper)) {
            std::cout << " [" << lo << ", " << hi << "]";
        }
        std::cout << '\n';

        // Mutate the parameters. The adaption state + logic are OA-owned; a standalone
        // individual drives them via a self-owned scratch + the config it authors (StandaloneAdapter).
        // We expect changes.
        OA::StandaloneAdapter(ind, demoAdaptionConfig(ind)).adapt(ind);
        auto const after = ind.parameterValues<double>();
        std::cout << "GDemoIndividual double values after adapt(): ";
        for(double const v : after) {
            std::cout << v << ' ';
        }
        std::cout << '\n';

        // Record the values through common's recorder: a stream with one typed column per
        // parameter, written to records/demo_individual.csv in the working directory
        namespace Record = Gem::Common::Record;
        {
            auto values = Record::recorder().stream<double, double, std::int32_t>(
                "demo_individual",
                {"var0", "var1", "var2"}
            );
            values.append(after.at(0), after.at(1), ind.parameterValues<std::int32_t>().at(0));
        } // the stream is closed with its handle
        std::cout << "GDemoIndividual as recorded:" << '\n'
                  << Gem::Common::loadTextDataFromFile(
                         Record::recorder().directory() / "demo_individual.csv"
                     );
    }

    //===========================================================================

    return 0;
}
