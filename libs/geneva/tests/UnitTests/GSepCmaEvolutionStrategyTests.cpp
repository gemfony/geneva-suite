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
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <atomic>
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

#include <boost/json.hpp>

#include "common/testing/GTestSupport.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "hap/GRandomT.hpp"

#include "GArchiveNumbers.hpp"
#include "GOptimizationAlgorithmBaseTestAccess.hpp"
#include "GSphereTestIndividual.hpp"

namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Geneva::Tests::GFlatSphereT;
using Gem::Tests::populationOf;

namespace {
/// The iterations of a run of evaluationsOfFourIterations()
constexpr std::uint32_t ITERATIONS = 4;

/**
 * @brief The evaluations of a run of four iterations on a 5-dimensional sphere
 * @param lambda The setting lambda @param mu The setting mu @return The number of evaluations
 */
std::uint64_t evaluationsOfFourIterations(std::size_t lambda, std::size_t mu) {
    auto const cma = std::make_unique<OA::GSepCmaEvolutionStrategy>();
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

/** @brief The numbers of a member of an algorithm @param alg It @param name The member @return They */
std::vector<double> numbersOf(OA::GSepCmaEvolutionStrategy const &alg, std::string const &name) {
    auto const doc = boost::json::parse(alg.toString(Gem::Common::SerializationMode::JSON));
    std::vector<double> numbers;
    Gem::Geneva::Tests::collectNumbers(*Gem::Geneva::Tests::findMember(doc, name), numbers);
    return numbers;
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
    // run is not the one the settings describe. The first iteration evaluates the start beside them.
    CHECK(evaluationsOfFourIterations(6, 3) == (std::uint64_t{ITERATIONS} * 6) + 1);
    CHECK(evaluationsOfFourIterations(0, 0) == (std::uint64_t{ITERATIONS} * 8) + 1);
    CHECK(evaluationsOfFourIterations(4, 4) == (std::uint64_t{ITERATIONS} * 4) + 1);
}

namespace {
/** The sphere over two doubles in [-5, 5), started at its minimum; counts, and fails where it is told */
class GSphereFromMinimum : public Gem::Geneva::Genome::GGenomeT<GSphereFromMinimum> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "SepCmaSphereFromMinimum";
    /// Which evaluations fail
    enum class Fails : std::uint8_t {
        NONE,
        START,
        OTHERS,
        ALL_BUT_TWO_OTHERS
    };
    static inline std::atomic<Fails> fails{Fails::NONE};
    static inline std::atomic<int> n_at_start{0}; ///< The evaluations of the start
    static inline std::atomic<int> n_others{0};   ///< Those of other points

    GSphereFromMinimum() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(2, Gem::Geneva::Genome::Bounds{-5., 5.}).init(0.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        bool const at_start = x[0] == 0. and x[1] == 0.;
        n_at_start += at_start ? 1 : 0;
        int const n_before = at_start ? 0 : n_others++;
        if(fails == (at_start ? Fails::START : Fails::OTHERS) or
           (fails == Fails::ALL_BUT_TWO_OTHERS and n_before >= 2)) {
            return {std::numeric_limits<double>::quiet_NaN()};
        }
        return {(x[0] * x[0]) + (x[1] * x[1])};
    }
};

/** @brief A sep-CMA-ES of six offspring that starts at the minimum @param iterations Its iterations */
std::unique_ptr<OA::GSepCmaEvolutionStrategy> fromMinimum(std::uint32_t iterations) {
    GSphereFromMinimum::fails = GSphereFromMinimum::Fails::NONE;
    GSphereFromMinimum::n_at_start = 0;
    GSphereFromMinimum::n_others = 0;
    auto cma = std::make_unique<OA::GSepCmaEvolutionStrategy>();
    cma->settings().lambda = 6;
    cma->settings().max_iterations = iterations;
    cma->settings().max_stall_iterations = 0;
    cma->settings().report_interval = 0;
    cma->push_back(std::make_unique<GSphereFromMinimum>());
    return cma;
}
} // namespace

TEST_CASE(
    "GSepCmaEvolutionStrategy: a run evaluates its start and knows its value",
    "[sepcma][oa]"
) {
    using Catch::Matchers::ContainsSubstring;
    using Fails = GSphereFromMinimum::Fails;

    SECTION("a start that is due is evaluated once and is among the bests") {
        for(std::uint32_t const iterations : {1U, 5U}) {
            CAPTURE(iterations);
            auto const cma = fromMinimum(iterations);
            cma->optimize();
            CHECK(GSphereFromMinimum::n_at_start == 1);
            CHECK(cma->nEvaluations() == (std::uint64_t{iterations} * 6) + 1);
            CHECK(cma->bestGlobalFitness().raw == 0.);
            CHECK(cma->getBestGlobalIndividual<GSphereFromMinimum>()->rawFitness(0) == 0.);
            CHECK(cma->stallCounter() == iterations - 1); // nothing is better than the start
            // It counts for the first iteration only; the later ones hold the offspring alone
            CHECK((cma->bestIterationFitness().raw == 0.) == (iterations == 1));
            CHECK(cma->size() == (iterations == 1 ? 7 : 6));
        }
    }
    SECTION("a start that arrives evaluated is not evaluated again, and its value counts") {
        auto const cma = fromMinimum(50);
        populationOf(*cma).at(0)->process();
        cma->settings().quality_threshold = 0.;
        cma->optimize();
        CHECK(GSphereFromMinimum::n_at_start == 1);
        CHECK(cma->iteration() == 1); // the threshold was reached before the run
        CHECK(cma->nEvaluations() == 6);
    }
    SECTION("the start is part of the limit on evaluations") {
        auto const cma = fromMinimum(50);
        cma->settings().max_evaluations = 13;
        cma->optimize();
        CHECK(cma->nEvaluations() == 13);
        CHECK(cma->iteration() == 2);

        auto const too_few = fromMinimum(50);
        too_few->settings().max_evaluations = 6;
        CHECK_THROWS_WITH(too_few->optimize(), ContainsSubstring("leaves no room"));
    }
    SECTION("a start whose evaluation fails does not end the run") {
        auto const cma = fromMinimum(5);
        GSphereFromMinimum::fails = Fails::START;
        cma->optimize();
        CHECK_FALSE(cma->earlyEnd().has_value());
        CHECK(cma->iteration() == 5);
        CHECK(cma->bestGlobalFitness().raw > 0.);
    }
    SECTION("a run whose offspring all fail hands its start on") {
        auto const cma = fromMinimum(5);
        GSphereFromMinimum::fails = Fails::OTHERS;
        cma->optimize();
        CHECK(cma->earlyEnd().has_value()); // the second iteration has no value at all
        CHECK(cma->iteration() == 1);
        CHECK(cma->getBestGlobalIndividual<GSphereFromMinimum>()->rawFitness(0) == 0.);
    }
    SECTION("the start is none of the samples an update needs") {
        // Two of the three parents were evaluated, and the start: the distribution stays as it is
        auto const cma = fromMinimum(1);
        GSphereFromMinimum::fails = Fails::ALL_BUT_TWO_OTHERS;
        cma->optimize();
        CHECK_FALSE(cma->earlyEnd().has_value());
        CHECK(cma->sigma() == cma->settings().initial_sigma);
        auto const mean = numbersOf(*cma, "m_");
        CHECK(mean == std::vector<double>{0., 0.});
    }
    SECTION("the start does not take part in the update") {
        // It has the best value of all, but the mean moves away from it as the offspring say
        auto const cma = fromMinimum(1);
        cma->optimize();
        auto const mean = numbersOf(*cma, "m_");
        REQUIRE(mean.size() == 2);
        std::vector<double> expected(2, 0.);
        std::vector<Gem::Geneva::Genome::GGenome const *> offspring;
        for(auto const &p : populationOf(*cma)) {
            if(p->rawFitness(0) > 0.) {
                offspring.push_back(p.get());
            }
        }
        REQUIRE(offspring.size() == 6);
        std::ranges::sort(offspring, {}, [](auto const *p) { return p->rawFitness(0); });
        double sum = 0.;
        for(std::size_t i = 0; i < 3; ++i) { // the weights ln(mu + 1/2) - ln i, normalized
            double const w = std::log(3.5) - std::log(static_cast<double>(i + 1));
            sum += w;
            for(std::size_t j = 0; j < 2; ++j) {
                expected[j] += w * offspring[i]->internalFpValues()[j];
            }
        }
        for(std::size_t j = 0; j < 2; ++j) {
            CHECK(std::abs(mean[j] - (expected[j] / sum)) < 1e-12);
        }
    }
}

/******************************************************************************/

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
    auto const cma = std::make_unique<OA::GSepCmaEvolutionStrategy>();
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
    CHECK(cma->nEvaluations() == (std::uint64_t{30} * 6) + 1);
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

    auto const first = std::make_unique<OA::GSepCmaEvolutionStrategy>();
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

    auto const resumed = std::make_unique<OA::GSepCmaEvolutionStrategy>();
    resumed->loadCheckpoint(final_checkpoint);
    Fs::remove_all(cp_dir);
    resumed->settings().max_iterations = 40;
    resumed->settings().checkpoint_interval = 0;
    REQUIRE_NOTHROW(resumed->optimize(resumed->iteration() + 1));
    CHECK(resumed->iteration() == 40);
    // The start was evaluated once, by the run that wrote the checkpoint
    CHECK(resumed->nEvaluations() == (std::uint64_t{40} * 8) + 1);
    CHECK(resumed->bestGlobalFitness().raw <= first_best);
    // The values the halt criteria compare go on as well
    CHECK(numbersOf(*first, "best_values_").size() == 20);
    CHECK(numbersOf(*resumed, "best_values_").size() == 40);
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
        // A sample that ran away gets no value. The search widens x1 until it shows beside the last
        // digit of x0, up to some 1e6; one that runs away passes 1e12.
        double const far = std::abs(static_cast<double>(x[0]));
        double const other = std::abs(static_cast<double>(x[1]));
        return {far < 1e21 && other < 1e12 ? far + other : std::numeric_limits<double>::infinity()};
    }
};

TEMPLATE_TEST_CASE(
    "GSepCmaEvolutionStrategy: a start far from the init range does not drive the search away",
    "[geneva][sepcma]",
    float,
    double
) {
    // A step of the init range's width is lost in the rounding of the first parameter: at first every
    // sample has its start value. Guards against the rounding of the mean being taken for a step of the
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

namespace {
/** A bowl around 0 over one parameter without bounds, started at half the largest value of its type */
template <typename T>
class GEndOfTypeT : public Gem::Geneva::Genome::GGenomeT<GEndOfTypeT<T>> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name =
        std::is_same_v<T, float> ? "SepCmaEndOfTypeFloat" : "SepCmaEndOfTypeDouble";
    /// The evaluations that could read their parameter
    static inline std::atomic<std::uint64_t> n_read{0};

    GEndOfTypeT() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<T>(
             1,
             Gem::Geneva::Genome::Unbounded{.init_range = {T(-1), T(1)}}
        ).init(std::numeric_limits<T>::max() / 2);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double const x = this->template parameterValues<T>()[0];
        ++n_read;
        return {std::abs(x)};
    }
};
} // namespace

TEMPLATE_TEST_CASE(
    "GSepCmaEvolutionStrategy: no sample lies beyond the largest value of its type",
    "[geneva][sepcma]",
    float,
    double
) {
    // The search crosses half the range of the type, so its steps grow to that size. Guards against a
    // sample that no longer fits into the type, whose evaluation fails.
    for(int run = 0; run < 25; ++run) {
        GEndOfTypeT<TestType>::n_read = 0;
        OA::GSepCmaEvolutionStrategy cma;
        cma.settings().max_iterations = 150;
        cma.settings().max_stall_iterations = 0;
        cma.settings().report_interval = 0;
        cma.settings().emit_termination_reason = false;
        cma.push_back(std::make_unique<GEndOfTypeT<TestType>>());
        CHECK_NOTHROW(cma.optimize());
        CHECK(GEndOfTypeT<TestType>::n_read == cma.nEvaluations());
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
    // Far more iterations than the search needs: the minimum keeps it going when it would end.
    // Guards against a step width that shrinks below what the parameters' type can tell apart: the
    // rounding of the mean, divided by it, let the variances explode until a sample was infinite,
    // and optimize() ended with that exception.
    for(int run = 0; run < 3; ++run) {
        OA::GSepCmaEvolutionStrategy cma;
        cma.settings().min_iterations = 3000;
        cma.settings().max_iterations = 4000;
        cma.settings().report_interval = 0;
        cma.settings().emit_termination_reason = false;
        cma.push_back(TestType().clone());
        CHECK_NOTHROW(cma.optimize());
        CHECK(cma.iteration() >= 3000);
        CHECK(cma.template getBestGlobalIndividual<TestType>()->rawFitness() < 1e-10);
    }
}

/******************************************************************************/

namespace {
/**
 * A ravine across the axes over twenty parameters in [-5, 5), started at 3: the value rises a million
 * times as fast with the sum of the parameters as in every other direction. A diagonal covariance
 * cannot follow it, so the search creeps on for thousands of iterations.
 */
template <typename T>
class GRavineT : public Gem::Geneva::Genome::GGenomeT<GRavineT<T>> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name =
        std::is_same_v<T, float> ? "SepCmaRavineFloat" : "SepCmaRavineDouble";

    GRavineT() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<T>(20, Gem::Geneva::Genome::Bounds{T(-5), T(5)}).init(T(3));
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double sum = 0.;
        double squares = 0.;
        for(double const x : this->template parameterValues<T>()) {
            sum += x - 1.;
            squares += (x - 1.) * (x - 1.);
        }
        return {(1e6 * sum * sum) + squares};
    }
};
} // namespace

TEMPLATE_TEST_CASE(
    "GSepCmaEvolutionStrategy: a search that creeps on for long keeps every coordinate alive",
    "[geneva][sepcma]",
    float,
    double
) {
    // Two or three wide coordinates take over such a search and the others narrow down. Guards against
    // coordinates so narrow that all their samples equal the mean: they let sigma shrink for ever, the
    // variances of the others grew to make up for it, and after some 9000 iterations one of them was
    // infinite and optimize() ended with that exception.
    OA::GSepCmaEvolutionStrategy cma;
    cma.settings().min_iterations = 10000;
    cma.settings().max_iterations = 10001;
    cma.settings().report_interval = 0;
    cma.settings().emit_termination_reason = false;
    cma.push_back(std::make_unique<GRavineT<TestType>>());
    CHECK_NOTHROW(cma.optimize());
    CHECK(cma.iteration() >= 10000);

    auto const mean = numbersOf(cma, "m_");
    auto const variance = numbersOf(cma, "C_");
    REQUIRE(mean.size() == 20);
    REQUIRE(variance.size() == 20);
    CHECK(std::ranges::max(variance) == 1.); // sigma is the largest standard deviation
    for(std::size_t j = 0; j < mean.size(); ++j) {
        CAPTURE(j, mean[j], variance[j], cma.sigma());
        double const rounding = std::numeric_limits<TestType>::epsilon() / 2 * std::abs(mean[j]);
        CHECK(cma.sigma() * std::sqrt(variance[j]) >= 0.99 * rounding);
    }
}

/******************************************************************************/

namespace {
/**
 * @brief What the end of a run with the shipped settings is
 * @param start The problem
 * @return The algorithm
 */
std::unique_ptr<OA::GSepCmaEvolutionStrategy>
ranWithDefaults(Gem::Geneva::Genome::GGenome const &start, bool use_diagonal_cma = true) {
    auto cma = std::make_unique<OA::GSepCmaEvolutionStrategy>();
    cma->settings().use_diagonal_cma = use_diagonal_cma;
    cma->settings().report_interval = 0;
    cma->settings().emit_termination_reason = false;
    cma->push_back(start.clone());
    cma->optimize();
    REQUIRE(cma->lastHalt().has_value());
    return cma;
}

/**
 * The sphere around (1, ..., 1) of 40 parameters in [-5, 5), started close to its middle, or noise
 * alone
 */
template <bool IS_NOISE>
class GCloseStartT : public Gem::Geneva::Genome::GGenomeT<GCloseStartT<IS_NOISE>> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name =
        IS_NOISE ? "SepCmaPureNoise" : "SepCmaCloseStart";

    GCloseStartT() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(IS_NOISE ? 2 : 40, Gem::Geneva::Genome::Bounds{-5., 5.}).init(1.2);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        if(IS_NOISE) {
            thread_local Gem::Hap::GRandom gr;
            return {std::uniform_real_distribution<double>(0., 1.)(gr)};
        }
        double sum = 0.;
        for(double const x : this->template parameterValues<double>()) {
            sum += (x - 1.) * (x - 1.);
        }
        return {sum};
    }
};

/** The same value everywhere */
class GSepCmaPlain : public Gem::Geneva::Genome::GGenomeT<GSepCmaPlain> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "SepCmaPlain";

    GSepCmaPlain() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(3, Gem::Geneva::Genome::Bounds{-5., 5.}).init(3.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {1.};
    }
};
} // namespace

TEST_CASE("sep-CMA-ES ends by itself with its shipped settings", "[geneva][sepcma][halt]") {
    // No limit on the iterations: guards against a run that never ends, and against one that a
    // limit ends before its first wide samples have found anything better than the start
    using Algorithm = OA::GSepCmaEvolutionStrategy;
    CHECK(OA::GSepCmaEvolutionStrategySettings().max_iterations == 0);
    CHECK(OA::GSepCmaEvolutionStrategySettings().max_stall_iterations == 0);
    auto const ended_by = []<typename criterion_type>(Algorithm const &cma) {
        return dynamic_cast<criterion_type const *>(
                   cma.lastHalt().value_or(OA::Halt{}).criterion.get()
               ) != nullptr;
    };
    SECTION("a start close to the optimum converges") {
        bool const use_diagonal_cma = GENERATE(true, false);
        CAPTURE(use_diagonal_cma);
        auto const cma = ranWithDefaults(GCloseStartT<false>(), use_diagonal_cma);
        CHECK(ended_by.template operator()<Algorithm::GTolX>(*cma));
        CHECK(cma->lastHalt().value_or(OA::Halt{}).kind == OA::HaltKind::STANDSTILL);
        CHECK(cma->bestGlobalFitness().raw < 1e-15);
    }
    SECTION("in single precision the values stand still") {
        auto const cma = ranWithDefaults(GSphereAroundT<float, false>());
        CHECK_FALSE(ended_by.template operator()<Algorithm::GTolX>(*cma));
        CHECK(cma->lastHalt().value_or(OA::Halt{}).kind == OA::HaltKind::STANDSTILL);
        CHECK(cma->bestGlobalFitness().raw < 1e-10);
    }
    SECTION("a plain after 10 + ceil(30 n / lambda) equal values") {
        auto const cma = ranWithDefaults(GSepCmaPlain());
        CHECK(ended_by.template operator()<Algorithm::GEqualFunValues>(*cma));
        CHECK(cma->iteration() == 23); // three parameters and the default population of 7
    }
    SECTION("noise stagnates") {
        auto const cma = ranWithDefaults(GCloseStartT<true>());
        CHECK(ended_by.template operator()<Algorithm::GStagnation>(*cma));
        CHECK(cma->iteration() >= 130); // with 2 parameters and 6 offspring not earlier
    }
}

/******************************************************************************/

namespace {
/** Which evaluations of GFaultySphereT have a value */
enum class FaultyPart {
    ALL,      ///< None has one: each is worstCase()
    SOME,     ///< Those of one iteration in the middle of the search are worstCase()
    MOST_FAIL ///< Three of four throw
};

/** The sphere around (1, ..., 1) of five parameters, some of whose evaluations have no value */
template <typename T, FaultyPart PART>
class GFaultySphereT : public Gem::Geneva::Genome::GGenomeT<GFaultySphereT<T, PART>> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = std::array<std::string_view, 3>{
        "SepCmaAllInvalid",
        "SepCmaSomeInvalid",
        "SepCmaMostFail"
    }[static_cast<std::size_t>(PART)];
    static inline std::atomic<int> n_evaluated{0}; ///< The evaluations of the run

    GFaultySphereT() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<T>(5, Gem::Geneva::Genome::Bounds{T(-5), T(5)}).init(T(3));
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        int const k = n_evaluated++;
        if(PART == FaultyPart::ALL or (PART == FaultyPart::SOME and k >= 401 and k < 409)) {
            return {this->worstCase()};
        }
        if(PART == FaultyPart::MOST_FAIL and k % 4 != 0) {
            throw std::runtime_error("this evaluation fails");
        }
        double sum = 0.;
        for(double const x : this->template parameterValues<T>()) {
            sum += (x - 1.) * (x - 1.);
        }
        return {sum};
    }
};
} // namespace

TEMPLATE_TEST_CASE(
    "a search in which no evaluation has a value ends",
    "[geneva][sepcma][cmaes][halt]",
    OA::GSepCmaEvolutionStrategy,
    OA::GCmaEvolutionStrategy
) {
    // In single precision the widths never fall to 1e-12. Guards against a run that nothing ends.
    // The number of iterations is a safety net
    GFaultySphereT<float, FaultyPart::ALL>::n_evaluated = 0;
    TestType search;
    search.settings().max_iterations = 1000;
    search.settings().report_interval = 0;
    search.settings().emit_termination_reason = false;
    search.push_back(std::make_unique<GFaultySphereT<float, FaultyPart::ALL>>());
    search.optimize();
    CHECK(search.lastHalt().value_or(OA::Halt{}).kind == OA::HaltKind::STANDSTILL);
}

TEST_CASE("a search ends in which too few evaluations succeed", "[geneva][sepcma][halt]") {
    // Two of eight samples have a value, fewer than the four parents: the distribution stays as it
    // is
    using Problem = GFaultySphereT<double, FaultyPart::MOST_FAIL>;
    Problem::n_evaluated = 0;
    OA::GSepCmaEvolutionStrategy search;
    search.settings().submission.max_failed_retries = 0;
    search.settings().max_iterations = 3000;
    search.settings().report_interval = 0;
    search.settings().emit_termination_reason = false;
    search.push_back(std::make_unique<Problem>());
    search.optimize();
    CHECK(search.lastHalt().value_or(OA::Halt{}).kind == OA::HaltKind::STANDSTILL);
}

TEST_CASE("one iteration without a value does not end a good search", "[geneva][sepcma][halt]") {
    using Problem = GFaultySphereT<double, FaultyPart::SOME>;
    Problem::n_evaluated = 0;
    auto const cma = ranWithDefaults(Problem());
    CHECK(Problem::n_evaluated > 409);
    CHECK(cma->bestGlobalFitness().raw < 1e-15);
}

/******************************************************************************/

namespace {
/** One value of seven improves with every iteration, the others stay the same */
class GLoneImprover : public Gem::Geneva::Genome::GGenomeT<GLoneImprover> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "SepCmaLoneImprover";
    static inline std::atomic<int> n_evaluated{0}; ///< The evaluations of the run

    GLoneImprover() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(3, Gem::Geneva::Genome::Bounds{-5., 5.}).init(3.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        int const k = n_evaluated++;
        return {k % 7 == 0 ? -static_cast<double>(k) : 1.};
    }
};
} // namespace

TEST_CASE("a search stagnates only if best and median do", "[geneva][sepcma][halt]") {
    // Guards against a search that ends although its best value improves all the time
    GLoneImprover::n_evaluated = 0;
    OA::GSepCmaEvolutionStrategy cma; // with 3 parameters and 7 offspring from 132 iterations on
    cma.settings().max_iterations = 200;
    cma.settings().report_interval = 0;
    cma.settings().emit_termination_reason = false;
    cma.push_back(std::make_unique<GLoneImprover>());
    cma.optimize();
    CHECK(cma.lastHalt().value_or(OA::Halt{}).name == "max_iterations");
}

TEST_CASE("the values compared are those of the last fifth of a search", "[geneva][sepcma][halt]") {
    // At least 120 + 30 n / lambda = 130 of them. Guards against a long search judged by its last
    // moments
    OA::GSepCmaEvolutionStrategy cma;
    cma.settings().min_iterations = 1000;
    cma.settings().max_iterations = 1001;
    cma.settings().report_interval = 0;
    cma.settings().emit_termination_reason = false;
    cma.push_back(GFlatSphereT<2>().clone());
    cma.optimize();
    CHECK(numbersOf(cma, "best_values_").size() == (cma.iteration() - 1) / 5);
}
