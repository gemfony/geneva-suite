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

using namespace Gem::Geneva; // Genome:: for the genome, OA:: for the algorithms

class GMyProblem : public Genome::GGenomeT<GMyProblem> {    // CRTP: pass yourself
public:
    static constexpr bool genome_only = true;                    // no data beyond the genome
    static constexpr std::string_view class_name = "MyProblem"; // its name, also its archive tag
    GMyProblem() { buildGenome(); }                              // build the STRUCTURE in the ctor

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();            // read the (range-folded) values
        double sum = 0.;
        for(double const v : x) { sum += v * v; }
        return {sum};                                              // one entry per criterion
    }

private:
    void buildGenome() {
        Genome::GGenomeBuilder b;
        b.add<double>(5, Genome::Bounds{-10., 10.}).init(1.0);     // STRUCTURE only, no adaptor
        this->setGenome(b.build());
    }
};
//! [guide-problem]
// clang-format on
// NOLINTEND(modernize-use-designated-initializers)

#include <iostream>

#include "geneva/GOptimizer.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"

/**
 * The genome of section 2: each kind of parameter the builder adds
 */
class GBuilderTour : public Genome::GGenomeT<GBuilderTour> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "BuilderTour";

    GBuilderTour() {
        // The guide's short form of a range, as in section 1
        // NOLINTBEGIN(modernize-use-designated-initializers)
        // clang-format off
        //! [guide-builder]
        Genome::GGenomeBuilder b;
        b.add<double>(Genome::Bounds{-1., 1.}).init(0.);              // double in [-1, 1), start 0
        b.add<double>(4, Genome::Bounds{-2., 2.});                    // ONE group of 4 doubles
        b.add<double>(3, Genome::Bounds{-3., 3.}).separateGroups();   // 3 independent groups of 1
        b.add<double>(8, Genome::Unbounded{.init_range = {-1., 1.}}); // no bounds
        b.add<std::int32_t>(3, Genome::Bounds{0, 9});                 // int32s in [0, 9]
        b.add<bool>(2).separateGroups();                              // booleans
        b.add<double>(2, Genome::Bounds{-1., 1.}).label("position");  // a label for the config
        this->setGenome(b.build());
        //! [guide-builder]
        // clang-format on
        // NOLINTEND(modernize-use-designated-initializers)
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/**
 * The genome of section 2's containers: two layers of a network, each in a container of its own
 */
class GContainerTour : public Genome::GGenomeT<GContainerTour> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ContainerTour";

    GContainerTour() {
        // The guide's short form of a range, as in section 1
        // NOLINTBEGIN(modernize-use-designated-initializers)
        // clang-format off
        //! [guide-containers]
        Genome::GGenomeBuilder b;
        auto hidden = b.addContainer("hidden");                       // a container in the root
        hidden.add<double>(8, Genome::Bounds{-2., 2.}).label("weights");
        hidden.add<double>(4, Genome::Bounds{-2., 2.}).label("biases");
        auto output = b.addContainer("output");
        output.add<double>(4, Genome::Bounds{-2., 2.}).label("weights");
        output.addContainer("bias").add<double>(Genome::Bounds{-2., 2.}); // path "output/bias"
        this->setGenome(b.build());
        //! [guide-containers]
        // clang-format on
        // NOLINTEND(modernize-use-designated-initializers)
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/**
 * Section 3: an adaption configuration of section 2's genome, authored group by group
 * @return The configuration
 */
OA::GAdaptionConfig authorAdaption() {
    // clang-format off
    //! [guide-adaption]
    GBuilderTour const proto;                                       // a prototype (section 2)
    auto cfg = OA::makeAdaptionConfig(proto);
    cfg.groupDouble(0).gauss({.sigma = 0.5, .max_sigma = 2.});      // Gauss; rest keeps defaults
    cfg.groupInt32(0).int32Gauss({.sigma = 0.5, .max_sigma = 2.});  // integer Gaussian
    cfg.groupBool(0).flip({.adaption_probability = 1.});            // bit-flip
    cfg.forLabel("position").gauss({.sigma = 0.3, .sigma_sigma = 0.4}); // configure by label
    //! [guide-adaption]
    // clang-format on
    return cfg;
}

/**
 * Section 4: a genome adapted outside an algorithm
 */
void adaptStandalone() {
    GMyProblem genome;
    auto const cfg = OA::defaultAdaptionConfig(genome);
    // clang-format off
    //! [guide-standalone]
    OA::GStandaloneAdaptor adaptor(genome, cfg);
    adaptor.adapt(genome);                              // mutates in place
    //! [guide-standalone]
    // clang-format on
}

/**
 * Section 5: the derived default with numbers of one's own, for an algorithm object of one's own
 * @param go The optimizer
 * @param proto A prototype of the problem
 */
void addAdaptingAlgorithm(Gem::Geneva::GOptimizer &go, GMyProblem const &proto) {
    // clang-format off
    //! [guide-defaults]
    auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->setAdaptionConfig(OA::defaultAdaptionConfig(proto, {.sigma = 0.1}));
    go.addAlgorithm(ea);
    //! [guide-defaults]
    // clang-format on
}

int main() {
    GMyProblem const proto;
    GBuilderTour const tour;
    GContainerTour const layers;
    auto const cfg = authorAdaption();
    adaptStandalone();
    Gem::Geneva::GOptimizer go;
    addAdaptingAlgorithm(go, proto);
    std::cout << "The guide's genomes hold " << proto.countParameters<double>() << " and "
              << tour.countParameters<double>() << " doubles; the container \"output\" holds "
              << layers.parameterValues<double>(Genome::ContainerPath{"output"}).size() << "\n";
    return 0;
}
