/**
 * @file guide_sections.cpp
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

/**
 * Sections 1 to 5 of docs/writing-optimization-problems.md as one program. Each marked region is a
 * code block of the guide, which the test ApiSurfaceUnchanged compares with the guide, so that the
 * guide shows code that compiles and runs; what lies between the regions supplies the names a block
 * takes from its section. The program of section 4 is MyOptimizer.cpp, the module of section 6
 * MyProblemModule.cpp.
 */

// The guide writes a range as Bounds{lower, upper}, the short form a user reads most easily.
// NOLINTBEGIN(modernize-use-designated-initializers)
// clang-format off
//! [guide-problem]
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"

namespace Genome = Gem::Geneva::Genome;

class MyProblem : public Genome::GGenomeT<MyProblem> {    // CRTP: pass yourself
public:
    using genome_only = void;                                      // no data members beyond the genome
    static constexpr std::string_view class_name = "MyProblem";   // its name, also its archive tag
    MyProblem() { buildGenome(); }                                 // build the STRUCTURE in the ctor

protected:
    std::vector<double> evaluate() override {
        auto const x = this->parameterValues<double>();            // read the (range-folded) values
        double sum = 0.;
        for(double const v : x) { sum += v * v; }
        return {sum};                                              // one entry per criterion; minimized by default
    }

private:
    void buildGenome() {
        Genome::GGenomeBuilder b;
        b.addDoubles(5, Genome::Bounds{-10., 10.}).init(1.0);      // STRUCTURE only -- no adaptor here
        this->setGenome(b.build());
    }
};
//! [guide-problem]
// clang-format on
// NOLINTEND(modernize-use-designated-initializers)

#include <iostream>

#include "geneva/GOptimizer.hpp"
#include "geneva/oa/GAdaption.hpp"

namespace OA = Gem::Geneva::OptimizationAlgorithms;

/**
 * The genome of section 2: each kind of parameter the builder adds
 */
class BuilderTour : public Genome::GGenomeT<BuilderTour> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "BuilderTour";

    BuilderTour() {
        // The guide's short form of a range, as in section 1
        // NOLINTBEGIN(modernize-use-designated-initializers)
        // clang-format off
        //! [guide-builder]
        Genome::GGenomeBuilder b;
        b.addDouble(Genome::Bounds{-1., 1.}).init(0.);               // one double in [-1, 1), starting at 0
        b.addDoubles(4, Genome::Bounds{-2., 2.});                    // ONE group of 4 doubles (shared adaptor later)
        b.addDoubles(3, Genome::Bounds{-3., 3.}).separateGroups();   // 3 independent groups of 1
        b.addDoubles(8, Genome::Unbounded{.init_range = {-1., 1.}}); // doubles WITHOUT bounds; the range is where a random start is drawn
        b.addInt32s(3, Genome::Bounds{0, 9});                        // int32s in [0, 9], both ends included
        b.addBools(2).separateGroups();                              // booleans
        b.addDoubles(2, Genome::Bounds{-1., 1.}).label("position");  // a label groups params for config-by-label
        this->setGenome(b.build());
        //! [guide-builder]
        // clang-format on
        // NOLINTEND(modernize-use-designated-initializers)
    }

protected:
    std::vector<double> evaluate() override {
        return {0.};
    }
};

/**
 * Section 3: an adaption configuration of section 2's genome, authored group by group
 * @return The configuration
 */
std::shared_ptr<OA::GAdaptionConfig> authorAdaption() {
    using MyProblem = BuilderTour; // the structure section 3 reads is the one section 2 built
    // clang-format off
    //! [guide-adaption]
    namespace OA = Gem::Geneva::OptimizationAlgorithms;

    MyProblem const proto;                                             // a prototype: the structure of section 2
    auto cfg = OA::makeAdaptionConfig(proto);
    cfg->groupDouble(0).gauss({.sigma = 0.5, .sigma_sigma = OA::automatic, .min_sigma = 1e-3, .max_sigma = 2., .adaption_probability = 1.});       // sigma, sigma_sigma, min, max, ad_prob
    cfg->groupInt32(0).intGauss({.sigma = 0.5, .sigma_sigma = OA::automatic, .min_sigma = 1e-3, .max_sigma = 2., .adaption_probability = 1.});    // integer Gaussian
    cfg->groupBool(0).flip({.adaption_probability = 1.});                                        // bit-flip
    cfg->forLabel("position").gauss({.sigma = 0.3, .sigma_sigma = 0.4, .min_sigma = 1e-3, .max_sigma = 1., .adaption_probability = 1.});          // configure by structural label
    //! [guide-adaption]
    // clang-format on
    return cfg;
}

/**
 * Section 4: a genome adapted outside an algorithm
 */
void adaptStandalone() {
    MyProblem genome;
    auto const cfg = OA::defaultAdaptionConfig(genome);
    // clang-format off
    //! [guide-standalone]
    OA::StandaloneAdapter adapter(genome, cfg);
    adapter.adapt(genome);                              // mutates in place
    //! [guide-standalone]
    // clang-format on
}

/**
 * Section 5: the derived default with numbers of one's own, registered for every adapting algorithm
 * @param go The optimizer
 * @param proto A prototype of the problem
 */
void registerDefaults(Gem::Geneva::GOptimizer &go, MyProblem const &proto) {
    // clang-format off
    //! [guide-defaults]
    go.registerAdaptionConfig(OA::defaultAdaptionConfig(proto, {.sigma = 0.1}));
    //! [guide-defaults]
    // clang-format on
}

int main() {
    MyProblem const proto;
    BuilderTour const tour;
    auto const cfg = authorAdaption();
    adaptStandalone();
    Gem::Geneva::GOptimizer go;
    registerDefaults(go, proto);
    std::cout << "The guide's genomes hold " << proto.countParameters<double>() << " and "
              << tour.countParameters<double>() << " doubles\n";
    return 0;
}
