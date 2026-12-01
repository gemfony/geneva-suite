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
 * Convergence checks for the from-scratch continuous Ant Colony Optimization (ACOR, Socha & Dorigo 2008)
 * algorithm on a flat-genome sphere individual. ACOR is an FP-only archive-based global optimizer that
 * needs no adaption config (it samples new solutions from a ranked archive of elite solutions rather than
 * mutating via adaptors).
 */

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <memory>
#include <string_view>
#include <vector>

#include "common/GTemplateClassName.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAntColonyOptimization.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace {

/******************************************************************************/
/**
 * A flat-genome sphere individual: a configurable number of constrained doubles in [-5, 5), started at
 * 3.0 (so the initial fitness is n_dim * 9). Authored entirely through the builder; ACOR needs NO
 * adaption config. fitness = sum of squares (optimum: the origin).
 */
template <std::size_t N_DIM>
class SphereACOR : public Genome::GGenomeT<SphereACOR<N_DIM>> {
public:
    using genome_only =
        void; // b2: genome-only flat leaf -- opt into GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name =
        Gem::Common::templateClassName<"SphereACOR", N_DIM>();

public:
    SphereACOR() {
        Genome::GGenomeBuilder b;
        b.addDoubles(N_DIM, Genome::Bounds{-5., 5.})
            .init(3.0); // structure only; ACOR needs no adaptor
        this->setGenome(b.build());
    }
    SphereACOR(const SphereACOR &) = default;

protected:
    std::vector<double> evaluate() override {
        auto const v = this->template parameterValues<double>();
        double s = 0.;
        for(double const x : v) {
            s += x * x;
        }
        return {s};
    }
};

/** @brief Sphere value of the best individual, also asserting the constraints held. */
template <std::size_t N_DIM>
double bestSphere(const SphereACOR<N_DIM> &best) {
    auto const v = best.template parameterValues<double>();
    double s = 0.;
    for(double const x : v) {
        s += x * x;
        CHECK(x >= -5.0);
        CHECK(x < 5.0);
    }
    return s;
}

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE("Ant Colony Optimization optimizes a 5-dim flat sphere", "[acor]") {
    auto pop = std::make_shared<OA::GAntColonyOptimization>();
    pop->settings().archive_size = 50;
    pop->settings().n_ants = 2;
    pop->settings().max_iterations = 2000;
    pop->settings().max_stall_iterations =
        0; // 0 == disabled: run the full budget so the archive fully converges
    pop->settings().report_interval = 100000;
    pop->push_back(SphereACOR<5>().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<SphereACOR<5>>();
    REQUIRE(best);
    CHECK(bestSphere<5>(*best) < 1.e-2); // far below the f = 5 * 9 = 45 start
}

/******************************************************************************/

TEST_CASE("Ant Colony Optimization optimizes a 10-dim flat sphere", "[acor]") {
    auto pop = std::make_shared<OA::GAntColonyOptimization>();
    pop->settings().archive_size = 50;
    pop->settings().n_ants = 2;
    pop->settings().max_iterations = 3000;
    pop->settings().max_stall_iterations =
        0; // 0 == disabled: run the full budget so the archive fully converges
    pop->settings().report_interval = 100000;
    pop->push_back(SphereACOR<10>().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<SphereACOR<10>>();
    REQUIRE(best);
    CHECK(bestSphere<10>(*best) < 1.0); // well below the f = 10 * 9 = 90 start
}

/******************************************************************************/

TEST_CASE("Ant Colony Optimization parameter validation", "[acor]") {
    auto acor = std::make_shared<OA::GAntColonyOptimization>();

    acor->settings().archive_size = 25;
    CHECK(acor->settings().archive_size == 25);
    acor->settings().n_ants = 4;
    CHECK(acor->settings().n_ants == 4);
    acor->settings().q = 0.5;
    CHECK(acor->settings().q == 0.5);
    acor->settings().xi = 0.7;
    CHECK(acor->settings().xi == 0.7);

    // setSettings() refuses values that do not fit, and keeps the settings as they were
    const auto refused = [&acor](auto change) {
        auto s = acor->settings();
        change(s);
        CHECK_THROWS(acor->setSettings(s));
        CHECK(acor->settings().archive_size == 25);
    };
    refused([](auto &s) { s.archive_size = 1; }); // need at least 2 archive members
    refused([](auto &s) { s.n_ants = 0; });       // need at least 1 ant
    refused([](auto &s) { s.q = 0.; });           // q must be > 0
    refused([](auto &s) { s.xi = -1.; });         // xi must be > 0
}

/******************************************************************************/
