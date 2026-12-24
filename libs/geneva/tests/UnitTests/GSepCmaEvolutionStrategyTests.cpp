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
 * Tests of the separable CMA evolution strategy through its public interface: how its settings lambda
 * and mu shape the population of a run. The refusal of an invalid initial sigma is checked with its
 * message in GAlgorithmSettingsTests.cpp; the convergence cases are in GOptimizationAlgorithmsTests.cpp.
 */

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "common/testing/GTestSupport.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"

#include "GSphereTestIndividual.hpp"

namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Geneva::Tests::GFlatSphereT;

namespace {
/// The iterations of a run of evaluationsOfFourIterations()
constexpr std::uint32_t ITERATIONS = 4;

/**
 * @brief The evaluations of a run of four iterations on a 5-dimensional sphere
 * @param lambda The setting lambda @param mu The setting mu @return The number of evaluations
 */
std::uint64_t evaluationsOfFourIterations(std::size_t lambda, std::size_t mu) {
    auto const cma = std::make_shared<OA::GSepCmaEvolutionStrategy>();
    cma->settings().lambda = lambda;
    cma->settings().mu = mu;
    cma->settings().max_iterations = ITERATIONS;
    cma->settings().max_stall_iterations = 0;
    cma->settings().report_interval = 0;
    cma->push_back(GFlatSphereT<5>().clone());
    cma->optimize();
    REQUIRE(cma->iteration() == ITERATIONS);
    return cma->nEvaluations();
}

/** The sphere around (1, ..., 1), or around 0, over five doubles or floats in [-5, 5), started at 3 */
template <typename T, bool AROUND_ZERO>
class GSphereAroundT : public Gem::Geneva::Genome::GGenomeT<GSphereAroundT<T, AROUND_ZERO>> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = std::array<std::string_view, 4>{
        "SepCmaDoubleSphereAtOne",
        "SepCmaDoubleSphereAtZero",
        "SepCmaFloatSphereAtOne",
        "SepCmaFloatSphereAtZero"
    }[(std::is_same_v<T, float> ? 2 : 0) + (AROUND_ZERO ? 1 : 0)];

    GSphereAroundT() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<T>(5, Gem::Geneva::Genome::Bounds{T(-5), T(5)}).init(T(3));
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double sum = 0.;
        for(double const x : this->template parameterValues<T>()) {
            double const d = AROUND_ZERO ? x : x - 1.;
            sum += d * d;
        }
        return {sum};
    }
};
} // namespace

/******************************************************************************/

TEST_CASE(
    "GSepCmaEvolutionStrategy: lambda sets the offspring of an iteration and is derived when 0",
    "[geneva][sepcma]"
) {
    // Every iteration samples lambda offspring anew. lambda 0 derives the textbook default
    // 4 + floor(3 ln n), 8 for n = 5; mu 0 takes lambda / 2. A red means that the population size of a
    // run is not the one the settings describe.
    CHECK(evaluationsOfFourIterations(6, 3) == std::uint64_t{ITERATIONS} * 6);
    CHECK(evaluationsOfFourIterations(0, 0) == std::uint64_t{ITERATIONS} * 8);
    CHECK(evaluationsOfFourIterations(4, 4) == std::uint64_t{ITERATIONS} * 4);
}

TEST_CASE(
    "GSepCmaEvolutionStrategy: a lambda or mu that does not fit is refused and not corrected",
    "[geneva][sepcma][settings]"
) {
    using Catch::Matchers::ContainsSubstring;
    OA::GSepCmaEvolutionStrategy cma;
    for(std::size_t const lambda : {1, 2, 3}) {
        cma.settings().lambda = lambda;
        CHECK_THROWS_WITH(
            cma.checkSettings(),
            ContainsSubstring("lambda is " + std::to_string(lambda))
        );
    }
    cma.settings().lambda = 6;
    cma.settings().mu = 7;
    CHECK_THROWS_WITH(
        cma.checkSettings(),
        ContainsSubstring("mu is 7") && ContainsSubstring("lambda (6)")
    );
    cma.settings().mu = 6;
    CHECK_NOTHROW(cma.checkSettings());

    // The automatic lambda depends on the problem: 8 for five parameters
    CHECK_THROWS_WITH(
        evaluationsOfFourIterations(0, 9),
        ContainsSubstring("mu is 9") && ContainsSubstring("lambda (8)")
    );
}

/******************************************************************************/

/******************************************************************************/

TEST_CASE(
    "GSepCmaEvolutionStrategy: a reset makes the next run start from its own start",
    "[geneva][sepcma]"
) {
    // resetToOptimizationStart() forgets the distribution of the run before (mean, step size,
    // covariance, paths), so a second run on the same object behaves like a first one: it samples
    // lambda offspring per iteration and starts at the sigma of its settings. A red means that a
    // second run goes on with the shrunken step size of the first and makes (almost) no progress, or
    // that it carries a distribution of another dimension.
    auto const cma = std::make_shared<OA::GSepCmaEvolutionStrategy>();
    cma->settings().lambda = 6;
    cma->settings().max_iterations = 30;
    cma->settings().max_stall_iterations = 0;
    cma->settings().report_interval = 0;
    cma->push_back(GFlatSphereT<5>().clone());
    cma->optimize();
    double const first_best = cma->bestGlobalFitness().raw;
    CHECK(first_best < 45.);

    cma->resetToOptimizationStart();
    CHECK(cma->empty());
    CHECK(cma->iteration() == 0);
    cma->push_back(GFlatSphereT<3>().clone()); // another dimension: the state is built anew
    REQUIRE_NOTHROW(cma->optimize());
    CHECK(cma->nEvaluations() == std::uint64_t{30} * 6);
    CHECK(cma->bestGlobalFitness().raw < 3. * 9.); // the 3-dimensional start is f = 27
}

/******************************************************************************/

TEST_CASE(
    "GSepCmaEvolutionStrategy: a run resumed from its checkpoint goes on with its distribution",
    "[geneva][sepcma]"
) {
    // The checkpoint carries the mean, the step size, the covariance and the paths; a run resumed
    // from it continues the search instead of starting again at the initial sigma, so it ends at least as
    // well as the run that wrote it. A red means that the resumed run fails on the loaded state or
    // loses its best.
    namespace Fs = std::filesystem;
    Fs::path const cp_dir = Gem::Common::Testing::processScratchPath("geneva-sepcma-resume-test");
    Fs::remove_all(cp_dir);

    auto const first = std::make_shared<OA::GSepCmaEvolutionStrategy>();
    first->settings().max_iterations = 20;
    first->settings().max_stall_iterations = 0;
    first->settings().report_interval = 0;
    first->settings().checkpoint_interval = 1000; // the first iteration and the final one
    first->settings().checkpoint_directory = cp_dir.string();
    first->settings().checkpoint_base_name = "sepcma.cp";
    first->push_back(GFlatSphereT<5>().clone());
    first->optimize();
    double const first_best = first->bestGlobalFitness().raw;

    Fs::path final_checkpoint;
    for(auto const &entry : Fs::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            final_checkpoint = entry.path();
        }
    }
    REQUIRE(not final_checkpoint.empty());

    auto const resumed = std::make_shared<OA::GSepCmaEvolutionStrategy>();
    resumed->loadCheckpoint(final_checkpoint);
    Fs::remove_all(cp_dir);
    resumed->settings().max_iterations = 40;
    resumed->settings().checkpoint_interval = 0;
    REQUIRE_NOTHROW(resumed->optimize(resumed->iteration() + 1));
    CHECK(resumed->iteration() == 40);
    CHECK(resumed->bestGlobalFitness().raw <= first_best);
}

/******************************************************************************/

/** A sphere over two parameters without bounds, one of which starts far from the init range */
template <typename T>
class GFarStartT : public Gem::Geneva::Genome::GGenomeT<GFarStartT<T>> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name =
        std::is_same_v<T, float> ? "SepCmaFarStartFloat" : "SepCmaFarStartDouble";

    /** @param start The start value of the first parameter */
    explicit GFarStartT(T start = 1) {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<T>(
             2,
             Gem::Geneva::Genome::Unbounded{.init_range = {T(-1), T(1)}}
        ).init(std::vector<T>{start, T(0.5)});
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->template parameterValues<T>();
        // Near the start: a sample that ran away gets no value
        double const far = std::abs(static_cast<double>(x[0]));
        return {
            far < 1e21 && std::abs(x[1]) < T(1e6) ? far + std::abs(static_cast<double>(x[1]))
                                                  : std::numeric_limits<double>::infinity()
        };
    }
};

TEMPLATE_TEST_CASE(
    "GSepCmaEvolutionStrategy: a start far from the init range does not drive the search away",
    "[geneva][sepcma]",
    float,
    double
) {
    // A step of the init range's width is lost in the rounding of the first parameter: every sample has
    // its start value. Guards against the rounding of the mean being taken for a step of the
    // distribution, which then grew until the samples were infinite.
    std::mt19937_64 engine(std::random_device{}());
    for(int run = 0; run < 100; ++run) {
        double const exponent = std::uniform_real_distribution<double>(17., 20.)(engine);
        auto const start = run == 0 ? static_cast<TestType>(1234500044707594240.)
                                    : static_cast<TestType>(std::pow(10., exponent));
        CAPTURE(start);
        OA::GSepCmaEvolutionStrategy cma;
        cma.settings().max_iterations = 25;
        cma.settings().max_stall_iterations = 0;
        cma.settings().report_interval = 0;
        cma.settings().emit_termination_reason = false;
        cma.push_back(std::make_unique<GFarStartT<TestType>>(start));
        CHECK_NOTHROW(cma.optimize());
        for(auto const &ind : cma) {
            CHECK(std::isfinite(ind->rawFitness()));
        }
    }
}

/******************************************************************************/

TEMPLATE_TEST_CASE(
    "GSepCmaEvolutionStrategy: a run goes on after its samples have become one point",
    "[geneva][sepcma]",
    (GSphereAroundT<float, false>),
    (GSphereAroundT<float, true>),
    (GSphereAroundT<double, false>),
    (GSphereAroundT<double, true>)
) {
    // Far more iterations than the search needs, without a limit on stalls. Guards against a step width
    // that shrinks below what the parameters' type can tell apart: the rounding of the mean, divided by
    // it, let the variances explode until a sample was infinite, and optimize() ended with that
    // exception. Now the search stands still.
    for(int run = 0; run < 3; ++run) {
        OA::GSepCmaEvolutionStrategy cma;
        cma.settings().max_iterations = 3000;
        cma.settings().max_stall_iterations = 0;
        cma.settings().report_interval = 0;
        cma.settings().emit_termination_reason = false;
        cma.push_back(TestType().clone());
        CHECK_NOTHROW(cma.optimize());
        CHECK(cma.iteration() == 3000);
        CHECK(cma.template getBestGlobalIndividual<TestType>()->rawFitness() < 1e-10);
    }
}
