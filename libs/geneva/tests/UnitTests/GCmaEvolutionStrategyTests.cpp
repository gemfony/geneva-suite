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
 * Tests of the CMA evolution strategy with the full covariance matrix: what it finds where the parameters
 * depend on each other, what its matrix learns, its rates and weights for small and large populations, its
 * state in an archive, and when it ends or refuses a run.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/json.hpp>

#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GEigenSystem.hpp"
#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"

#include "GArchiveNumbers.hpp"
#include "GSphereTestIndividual.hpp"

namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Catch::Matchers::ContainsSubstring;
using Gem::Geneva::Tests::GFlatSphereT;

namespace Gem::Geneva::OptimizationAlgorithms {
/** The constants the strategy derives from n and lambda, and one update from a given population */
struct GCmaEvolutionStrategyTestAccess {
    /** The rates and weights */
    struct Rates {
        double c_1;
        double c_mu;
        double c_c;
        double mu_eff;
        std::size_t mu;
        std::size_t interval;
        std::vector<double> weights;
    };
    static Rates rates(std::size_t n, std::size_t lambda) {
        GCmaEvolutionStrategy cma;
        cma.settings_.lambda = lambda;
        cma.n_ = n;
        cma.setUpStrategyParameters();
        return {
            .c_1 = cma.c_1_,
            .c_mu = cma.c_mu_,
            .c_c = cma.c_c_,
            .mu_eff = cma.mu_eff_,
            .mu = cma.mu_,
            .interval = cma.decomposition_interval_,
            .weights = cma.weights_
        };
    }
    /** @brief The matrix after one update from the population of @p cma, of which slot @p failed is a copy */
    static std::vector<std::vector<double>>
    matrixAfterUpdate(GCmaEvolutionStrategy &cma, std::size_t failed) {
        cma.settings_.lambda = cma.size();
        cma.adjustPopulation_();
        cma.initRunState_();
        cma.init();
        cma.m_.assign(cma.n_, 0.5);
        for(auto const &p : cma.population()) {
            cma.drawn_.push_back(p->internalFpValues());
        }
        cma.outcome_.slots.resize(cma.size());
        cma.outcome_.slots.at(failed).filled = true;
        cma.updateDistribution(cma.rankPopulation());
        return cma.c_;
    }
    /**
     * @brief The penalties of the samples @p drawn of @p cma, whose mean lies at @p mean with the step size
     * 0.04 and the unit matrix
     */
    static std::vector<double> penalties(
        GCmaEvolutionStrategy &cma,
        std::vector<double> const &mean,
        std::vector<std::vector<double>> const &drawn
    ) {
        cma.settings_.lambda = cma.size();
        cma.adjustPopulation_();
        cma.initRunState_();
        cma.init();
        cma.m_ = mean;
        cma.sigma_ = 0.04;
        cma.drawn_ = drawn;
        return cma.penalties_();
    }
};
} /* namespace Gem::Geneva::OptimizationAlgorithms */

namespace {
using OA::GCmaEvolutionStrategyTestAccess;

/// The parameters of the test functions
constexpr std::size_t N = 10;
/// The ratio of the largest to the smallest curvature of the rotated ellipsoid
constexpr double CONDITION = 1e6;

/** @brief x mirrored at the plane orthogonal to (1, ..., N), which mixes all coordinates @param x It */
std::vector<double> mirrored(std::vector<double> x) {
    double along = 0.;
    double length_sq = 0.;
    for(std::size_t j = 0; j < x.size(); ++j) {
        auto const v = static_cast<double>(j + 1);
        along += v * x[j];
        length_sq += v * v;
    }
    for(std::size_t j = 0; j < x.size(); ++j) {
        x[j] -= 2. * along / length_sq * static_cast<double>(j + 1);
    }
    return x;
}

/** @brief The curvature of the ellipsoid along its axis i @param i The axis @return It */
double curvature(std::size_t i) {
    return std::pow(CONDITION, static_cast<double>(i) / static_cast<double>(N - 1));
}

/** An ellipsoid around (optimum, ..., optimum) whose axes are parallel to no coordinate, started at 3 */
class GRotatedEllipsoid : public Gem::Geneva::Genome::GGenomeT<GRotatedEllipsoid> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "CmaRotatedEllipsoid";

    /** @param optimum Every parameter of the minimum, within [-5, 5) */
    explicit GRotatedEllipsoid(double optimum = 1.)
      : optimum_(optimum) {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(N, Gem::Geneva::Genome::Bounds{-5., 5.}).init(3.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto x = this->parameterValues<double>();
        for(double &v : x) {
            v -= optimum_;
        }
        x = mirrored(std::move(x));
        double sum = 0.;
        for(std::size_t i = 0; i < N; ++i) {
            sum += curvature(i) * x[i] * x[i];
        }
        return {sum};
    }

private:
    double optimum_; ///< transient: the evaluations of these tests stay in this process
};

/** A slope down to the corner (-5, ..., -5), up to 100 times as steep in one parameter as in another */
class GSlopeToCorner : public Gem::Geneva::Genome::GGenomeT<GSlopeToCorner> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "CmaSlopeToCorner";

    GSlopeToCorner() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(N, Gem::Geneva::Genome::Bounds{-5., 5.}).init(3.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        double sum = 0.;
        for(std::size_t j = 0; j < N; ++j) {
            sum +=
                std::pow(100., static_cast<double>(j) / static_cast<double>(N - 1)) * (x[j] + 5.);
        }
        return {sum};
    }
};

/** Rosenbrock's function: a curved valley, minimum 0 at (1, ..., 1), started at -1 */
class GRosenbrock : public Gem::Geneva::Genome::GGenomeT<GRosenbrock> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "CmaRosenbrock";

    GRosenbrock() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(N, Gem::Geneva::Genome::Bounds{-5., 5.}).init(-1.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        double sum = 0.;
        for(std::size_t j = 0; j + 1 < N; ++j) {
            double const bend = (x[j] * x[j]) - x[j + 1];
            sum += (100. * bend * bend) + ((x[j] - 1.) * (x[j] - 1.));
        }
        return {sum};
    }
};

/** Doubles, floats and integers in one individual; the value depends on all of them */
class GMixedTypes : public Gem::Geneva::Genome::GGenomeT<GMixedTypes> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "CmaMixedTypes";

    GMixedTypes() {
        namespace Genome = Gem::Geneva::Genome;
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(3.);
        b.add<float>(2, Genome::Unbounded{.init_range = {-1.F, 1.F}}).init(3.F);
        b.add<std::int32_t>(2, Genome::Bounds{0, 10}).init(7);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double sum = 0.;
        for(double const x : this->parameterValues<double>()) {
            sum += (x - 1.) * (x - 1.);
        }
        for(double const x : this->parameterValues<float>()) {
            sum += (x - 1.) * (x - 1.);
        }
        for(double const x : this->parameterValues<std::int32_t>()) {
            sum += x * x;
        }
        return {sum};
    }
};

/** Two parameters whose curvatures differ by 1e18, beyond what a covariance matrix of doubles holds */
class GTooNarrow : public Gem::Geneva::Genome::GGenomeT<GTooNarrow> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "CmaTooNarrow";

    GTooNarrow() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(2, Gem::Geneva::Genome::Bounds{-5., 5.}).init(3.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        return {(1e18 * x[0] * x[0]) + (x[1] * x[1])};
    }
};

/** A function of three parameters with the same value everywhere */
class GPlain : public Gem::Geneva::Genome::GGenomeT<GPlain> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "CmaPlain";

    GPlain() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(3, Gem::Geneva::Genome::Bounds{-5., 5.}).init(1.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {1.};
    }
};

/** @brief A strategy without a limit on stalls that reports nothing @param iterations Its iterations */
template <typename algorithm_type>
std::unique_ptr<algorithm_type> quiet(std::uint32_t iterations) {
    auto cma = std::make_unique<algorithm_type>();
    cma->settings().max_iterations = iterations;
    cma->settings().max_stall_iterations = 0;
    cma->settings().report_interval = 0;
    cma->settings().emit_termination_reason = false;
    return cma;
}

/** @brief The best value a strategy reaches on a problem @param problem It @param evaluations At most */
template <typename algorithm_type>
double bestOn(Gem::Geneva::Genome::GGenome const &problem, std::uint64_t evaluations) {
    auto const cma = quiet<algorithm_type>(0);
    cma->settings().max_evaluations = evaluations;
    cma->push_back(problem.clone());
    cma->optimize();
    return cma->bestGlobalFitness().raw;
}

/** @brief The least value of up to three runs that end when one has passed the bar @param run The run */
template <typename run_type>
double bestOfThree(double bar, run_type const &run) {
    double best = run();
    for(int rerun = 1; rerun < 3 and best >= bar; ++rerun) {
        best = std::min(best, run());
    }
    return best;
}

/** @brief The numbers of a member of an algorithm @param alg It @param name The member @return They */
std::vector<double> numbersOf(OA::GOptimizationAlgorithmBase const &alg, std::string const &name) {
    auto const doc = boost::json::parse(alg.toString(Gem::Common::SerializationMode::JSON));
    std::vector<double> numbers;
    Gem::Geneva::Tests::collectNumbers(*Gem::Geneva::Tests::findMember(doc, name), numbers);
    return numbers;
}
} // namespace

/******************************************************************************/

TEST_CASE("CMA-ES converges on the sphere", "[geneva][cmaes]") {
    CHECK(bestOfThree(1e-12, [] {
              return bestOn<OA::GCmaEvolutionStrategy>(GFlatSphereT<N>(), 4000);
          }) < 1e-12);
}

TEST_CASE("CMA-ES solves a rotated ellipsoid that sep-CMA-ES cannot", "[geneva][cmaes]") {
    // The reason for the full matrix: the narrow directions lie across the axes, where a diagonal matrix
    // cannot follow them. Guards against a matrix that learns the variances of the axes alone.
    constexpr std::uint64_t EVALUATIONS = 10000;
    constexpr double BAR = 1e-8;
    CHECK(bestOfThree(BAR, [] {
              return bestOn<OA::GCmaEvolutionStrategy>(GRotatedEllipsoid(), EVALUATIONS);
          }) < BAR);
    for(int run = 0; run < 3; ++run) {
        CHECK(bestOn<OA::GSepCmaEvolutionStrategy>(GRotatedEllipsoid(), EVALUATIONS) > 1.);
    }
}

TEST_CASE("CMA-ES finds a narrow optimum beside the bounds", "[geneva][cmaes]") {
    // Many samples lie beyond a bound. The steps to the points evaluated for them lie across the narrow axes. Guards
    // against such a step entering the update and letting sigma grow by orders of magnitude, which threw the search out of the
    // valley again and again until its numbers overflowed.
    for(double const optimum : {4.5, 4.99, -5.}) {
        CAPTURE(optimum);
        CHECK(bestOfThree(1e-8, [optimum] {
                  return bestOn<OA::GCmaEvolutionStrategy>(GRotatedEllipsoid(optimum), 20000);
              }) < 1e-8);
    }
}

TEST_CASE("CMA-ES runs into the corner of a slope", "[geneva][cmaes]") {
    // The mean settles beyond the bounds, and the point on them is evaluated. Without a penalty and with
    // folded samples the search needs about 6000 evaluations to close in on the corner, so it takes 1200.
    CHECK(bestOfThree(1e-8, [] {
              return bestOn<OA::GCmaEvolutionStrategy>(GSlopeToCorner(), 3000);
          }) < 1e-8);
}

TEST_CASE("the penalties of CMA-ES follow the spread of the values", "[geneva][cmaes]") {
    // By hand: the values 1, 2, 4, 9 have the interquartile range 3.5, in units of the variance 0.0016 that
    // is 2187.5, so the weights are set to 4375; that of the first coordinate, whose mean lies 5 standard
    // deviations outside, grows by exp(0.036495 tanh(2/3)).
    auto const penalties_of = [](std::vector<double> const &mean) {
        OA::GCmaEvolutionStrategy cma;
        for(double const value : {1., 2., 4., 9.}) {
            auto p = std::make_unique<GFlatSphereT<2>>();
            p->setInternalFpValues(std::vector<double>{std::sqrt(value) / 10., 0.});
            p->process();
            cma.push_back(std::move(p));
        }
        return GCmaEvolutionStrategyTestAccess::penalties(
            cma,
            mean,
            {{0.74, -0.55}, {0.74, 0.}, {0.2, -0.55}, {0.2, 0.}}
        );
    };
    auto const outside = penalties_of({0.7, 0.});
    REQUIRE(outside.size() == 4);
    CHECK(std::abs(outside[0] - 134.178) < 1e-2);
    CHECK(std::abs(outside[1] - 128.709) < 1e-2);
    CHECK(std::abs(outside[2] - 5.469) < 1e-2);
    CHECK(outside[3] == 0.); // within the bounds
    // While the mean lies within the bounds there is no weight yet
    CHECK(penalties_of({0.4, 0.}) == std::vector<double>(4, 0.));
}

TEST_CASE("CMA-ES follows the curved valley of Rosenbrock's function", "[geneva][cmaes]") {
    // The local minimum near (-1, 1, ..., 1) has a value of about 4: one run in several ends there
    CHECK(bestOfThree(1e-8, [] {
              return bestOn<OA::GCmaEvolutionStrategy>(GRosenbrock(), 20000);
          }) < 1e-8);
}

TEST_CASE("CMA-ES learns the inverse Hessian of an ellipsoid", "[geneva][cmaes]") {
    // With H = R^T D R the matrix D^(1/2) R C R^T D^(1/2) is a multiple of the unit matrix if C is one of
    // the inverse of H. The condition number of H is 1e6; what is left of it is the scatter of the samples.
    double const ratio = bestOfThree(30., [] {
        auto const cma = quiet<OA::GCmaEvolutionStrategy>(600);
        cma->push_back(GRotatedEllipsoid().clone());
        cma->optimize();
        auto const flat = numbersOf(*cma, "C_");
        REQUIRE(flat.size() == N * N);
        std::vector<std::vector<double>> m(N);
        for(std::size_t j = 0; j < N; ++j) { // the rows of C R^T
            auto const row = flat.begin() + static_cast<std::ptrdiff_t>(j * N);
            m[j] = mirrored(std::vector<double>(row, row + N));
        }
        std::vector<std::vector<double>> product(N, std::vector<double>(N));
        for(std::size_t k = 0; k < N; ++k) {
            std::vector<double> column(N);
            for(std::size_t j = 0; j < N; ++j) {
                column[j] = m[j][k];
            }
            column = mirrored(std::move(column));
            for(std::size_t j = 0; j < N; ++j) {
                product[j][k] = std::sqrt(curvature(j)) * column[j] * std::sqrt(curvature(k));
            }
        }
        auto const values = Gem::Common::eigenSystem(product).values;
        return values.front() > 0. ? values.back() / values.front() : CONDITION;
    });
    CHECK(ratio < 30.);
}

/******************************************************************************/

TEST_CASE("CMA-ES searches with 1000 offspring in an iteration", "[geneva][cmaes]") {
    // With many clients the iterations count, not the evaluations. The matrix is learned in a few of them.
    auto const best = bestOfThree(1e-8, [] {
        auto const cma = quiet<OA::GCmaEvolutionStrategy>(150);
        cma->settings().lambda = 1000;
        cma->push_back(GRotatedEllipsoid().clone());
        cma->optimize();
        CHECK(cma->nEvaluations() == (std::uint64_t{1000} * cma->iteration()) + 1);
        return cma->bestGlobalFitness().raw;
    });
    CHECK(best < 1e-8);
}

TEST_CASE(
    "the rates and weights of CMA-ES keep their limits for every population",
    "[geneva][cmaes]"
) {
    // The limits the tutorial derives: rates that sum to 1 at most, positive weights with the sum 1,
    // negative ones that leave the matrix positive definite, and no growth of the matrix without samples
    for(std::size_t const n : {1, 2, 3, 10, 40, 100, 200}) {
        for(std::size_t const lambda : {0, 4, 5, 6, 7, 10, 100, 1000, 10000}) {
            CAPTURE(n, lambda);
            auto const r = GCmaEvolutionStrategyTestAccess::rates(n, lambda);
            auto const size = lambda != 0
                                ? lambda
                                : static_cast<std::size_t>(
                                      4 + std::floor(3. * std::log(static_cast<double>(n)))
                                  );
            REQUIRE(r.weights.size() == size);
            CHECK(r.mu == size / 2);
            CHECK(r.c_1 > 0.);
            CHECK(r.c_mu > 0.);
            CHECK(r.c_1 + r.c_mu <= 1.);
            CHECK(r.c_c > 0.);
            CHECK(r.c_c <= 1.);
            CHECK(r.interval >= 1);
            CHECK(std::ranges::is_sorted(r.weights, std::greater{}));
            auto const parents = r.weights.begin() + static_cast<std::ptrdiff_t>(r.mu);
            double const positive = std::accumulate(r.weights.begin(), parents, 0.);
            double const negative = -std::accumulate(parents, r.weights.end(), 0.);
            CHECK(std::abs(positive - 1.) < 1e-12);
            CHECK(negative >= 0.);
            // Eq. 59: what is taken in one direction at most is less than what is left of the matrix
            double const kept = 1. - r.c_1 - r.c_mu * (positive - negative);
            CHECK(static_cast<double>(n) * r.c_mu * negative <= kept + 1e-12);
            CHECK(kept <= 1. + 1e-12);
        }
    }
    // Table 1 by hand for n = 10 and its default population of 10
    auto const r = GCmaEvolutionStrategyTestAccess::rates(10, 0);
    CHECK(std::abs(r.mu_eff - 3.1673) < 1e-4);
    CHECK(std::abs(r.c_1 - (2. / ((11.3 * 11.3) + r.mu_eff))) < 1e-15);
    CHECK(std::abs(r.c_c - ((4. + (r.mu_eff / 10.)) / (14. + (r.mu_eff / 5.)))) < 1e-15);
    CHECK(
        std::abs(r.c_mu - (2. * (r.mu_eff - 1.75 + (1. / r.mu_eff)) / (144. + r.mu_eff))) < 1e-15
    );
    // Eq. 50: the negative weights take as much from the matrix as the others add, so it does not decay
    double const sum = std::accumulate(r.weights.begin(), r.weights.end(), 0.);
    CHECK(std::abs(r.c_1 + (r.c_mu * sum)) < 1e-15);
}

TEST_CASE("CMA-ES gives the copy in a failed slot no weight", "[geneva][cmaes]") {
    // The last ranks have the most negative weights. Guards against the copy of a good point, which takes the
    // last rank, shrinking the matrix along the step to that point.
    auto const matrix = [](double copied) {
        OA::GCmaEvolutionStrategy cma;
        for(double const x : {0.1, 1., 2., 3., -2., copied}) {
            auto p = std::make_unique<GFlatSphereT<2>>();
            p->setInternalFpValues(std::vector<double>{x / 10., x / 20.});
            p->process();
            cma.push_back(std::move(p));
        }
        return GCmaEvolutionStrategyTestAccess::matrixAfterUpdate(cma, 5);
    };
    CHECK(matrix(0.1) == matrix(4.));
}

/******************************************************************************/

TEST_CASE(
    "the state of CMA-ES survives its archive and a second run starts anew",
    "[geneva][cmaes]"
) {
    auto const cma = quiet<OA::GCmaEvolutionStrategy>(30);
    cma->push_back(GRotatedEllipsoid().clone());
    cma->optimize();
    auto const matrix = numbersOf(*cma, "C_");
    REQUIRE(matrix.size() == N * N);
    CHECK(matrix != std::vector<double>(N * N, 0.));
    for(std::size_t j = 0; j < N; ++j) {
        for(std::size_t k = 0; k < j; ++k) {
            CHECK(matrix[(j * N) + k] == matrix[(k * N) + j]);
        }
    }
    for(auto const mode :
        {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
        OA::GCmaEvolutionStrategy restored;
        restored.fromString(cma->toString(mode), mode);
        for(std::string const member :
            {"C_",
             "m_",
             "sigma_",
             "p_sigma_",
             "p_c_",
             "gamma_",
             "value_spreads_",
             "best_values_"}) {
            CAPTURE(member);
            CHECK(numbersOf(restored, member) == numbersOf(*cma, member));
        }
    }

    cma->resetToOptimizationStart();
    cma->push_back(GFlatSphereT<3>().clone()); // another dimension: the matrix is built anew
    REQUIRE_NOTHROW(cma->optimize());
    CHECK(numbersOf(*cma, "C_").size() == 9);
}

TEST_CASE("CMA-ES moves doubles and floats and leaves integers alone", "[geneva][cmaes]") {
    double const best = bestOfThree(98. + 1e-6, [] {
        auto const cma = quiet<OA::GCmaEvolutionStrategy>(150);
        cma->push_back(std::make_unique<GMixedTypes>());
        cma->optimize();
        auto const found = cma->getBestGlobalIndividual<GMixedTypes>();
        CHECK(found->parameterValues<std::int32_t>() == std::vector<std::int32_t>{7, 7});
        return found->rawFitness();
    });
    CHECK(best < 98. + 1e-6); // the integers contribute 2 * 49
}

/******************************************************************************/

TEST_CASE("CMA-ES solves a hard problem with its shipped settings", "[geneva][cmaes]") {
    // The matrix is learned over many iterations without a better value. Guards against a limit on such
    // iterations that ends the run before it is learned.
    CHECK(OA::GCmaEvolutionStrategySettings().max_stall_iterations == 0);
    CHECK(bestOfThree(1e-8, [] {
              OA::GCmaEvolutionStrategy cma;
              cma.settings().report_interval = 0;
              cma.settings().emit_termination_reason = false;
              cma.push_back(GRotatedEllipsoid().clone());
              cma.optimize();
              return cma.bestGlobalFitness().raw;
          }) < 1e-8);
}

/******************************************************************************/

TEST_CASE("CMA-ES ends when it cannot go on and says why", "[geneva][cmaes]") {
    auto const end_of = [](Gem::Geneva::Genome::GGenome const &problem,
                           std::string const &reason,
                           std::vector<OA::SearchEnd> const &ends) {
        auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
        auto const cma = quiet<OA::GCmaEvolutionStrategy>(20000);
        cma->settings().emit_termination_reason = true;
        cma->push_back(problem.clone());
        cma->optimize();
        CHECK(cma->iteration() < 20000);
        CHECK_FALSE(cma->earlyEnd().has_value());
        CHECK(log->messagesWith({reason}).size() == 1);
        REQUIRE(cma->searchEnd().has_value());
        CHECK(std::ranges::contains(ends, *cma->searchEnd()));
        return std::pair(cma->bestGlobalFitness().raw, cma->iteration());
    };
    using enum OA::SearchEnd;
    SECTION("a converged search ends at 1e-12 of its start width") {
        CHECK(end_of(GRotatedEllipsoid(), "converged to 1e-12", {WIDTHS_TOO_SMALL}).first < 1e-15);
    }
    SECTION("also one whose optimum lies in the middle of the range") {
        // There the mean shrinks with the steps, so that a step changes it for ever
        auto const [best, iterations] =
            end_of(GRotatedEllipsoid(0.), "converged to 1e-12", {WIDTHS_TOO_SMALL});
        CHECK(best < 1e-15);
        CHECK(iterations < 1000);
    }
    SECTION("a search in single precision ends when a step changes no parameter") {
        end_of(
            GMixedTypes(),
            "too small to change a parameter",
            {COORDINATE_STEP_TOO_SMALL, AXIS_STEP_TOO_SMALL}
        );
    }
    SECTION("a valley narrower than the numbers can tell ends it") {
        end_of(GTooNarrow(), "condition number", {MATRIX_TOO_NARROW});
    }
    SECTION("a search on a plain ends after 10 + ceil(30 n / lambda) equal values") {
        // Three parameters and the default population of 7
        CHECK(end_of(GPlain(), "all the same", {EQUAL_VALUES}).second == 23);
    }
    SECTION("a search cut off by a limit has no reason to end") {
        auto const cma = quiet<OA::GCmaEvolutionStrategy>(5);
        CHECK_FALSE(cma->searchEnd().has_value());
        cma->push_back(GRotatedEllipsoid().clone());
        cma->optimize();
        CHECK(cma->iteration() == 5);
        CHECK_FALSE(cma->searchEnd().has_value());
    }
    SECTION("min_iterations keeps a converged search going without harm") {
        auto const cma = quiet<OA::GCmaEvolutionStrategy>(0);
        cma->settings().min_iterations = 3000;
        cma->push_back(GRotatedEllipsoid().clone());
        CHECK_NOTHROW(cma->optimize());
        CHECK(cma->bestGlobalFitness().raw < 1e-15);
    }
}

TEST_CASE("CMA-ES refuses more parameters than its matrix is made for", "[geneva][cmaes]") {
    auto const cma = quiet<OA::GCmaEvolutionStrategy>(1);
    cma->push_back(GFlatSphereT<201>().clone());
    CHECK_THROWS_WITH(
        cma->optimize(),
        ContainsSubstring("at most 200") && ContainsSubstring("has 201") &&
            ContainsSubstring("sepcma")
    );
}
