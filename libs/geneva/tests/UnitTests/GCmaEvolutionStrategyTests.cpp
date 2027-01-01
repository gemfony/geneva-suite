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
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <random>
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
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GHalt.hpp"
#include "geneva/oa/GHaltCriterion.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "hap/GRandomT.hpp"

#include "GArchiveNumbers.hpp"
#include "GOptimizationAlgorithmBaseTestAccess.hpp"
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
        double c_sigma;
        double d_sigma;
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
            .c_sigma = cma.c_sigma_,
            .d_sigma = cma.d_sigma_,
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
    /** Prepares @p cma for its population, with the unit matrix @param mean The mean @param sigma sigma */
    static void prepare(GCmaEvolutionStrategy &cma, std::vector<double> const &mean, double sigma) {
        cma.settings_.lambda = cma.size();
        cma.adjustPopulation_();
        cma.initRunState_();
        cma.init();
        cma.m_ = mean;
        cma.sigma_ = sigma;
        cma.outcome_.slots.resize(cma.size());
    }
    /** Takes slot @p slot of @p cma for that of a failed evaluation */
    static void setFailed(GCmaEvolutionStrategy &cma, std::size_t slot) {
        cma.outcome_.slots.at(slot).filled = true;
    }
    /** The penalties of the samples @p drawn of @p cma, after an adaption of their weights */
    static std::vector<double>
    penalties(GCmaEvolutionStrategy &cma, std::vector<std::vector<double>> const &drawn) {
        cma.drawn_ = drawn;
        return cma.penalties_();
    }
    /** The samples of the last iteration as they were drawn, by slot */
    static std::vector<std::vector<double>> const &drawn(GCmaEvolutionStrategy const &cma) {
        return cma.drawn_;
    }
    /** A strategy that counts what it draws */
    class GCountingStrategy : public GCmaEvolutionStrategy {
    public:
        mutable std::size_t n_steps = 0; ///< transient: the whole steps computed
        mutable std::size_t n_coordinates =
            0; ///< transient: the single coordinates of steps computed

    private:
        [[nodiscard]] std::vector<double> spread_(std::vector<double> const &z) const override {
            ++n_steps;
            return GCmaEvolutionStrategy::spread_(z);
        }
        [[nodiscard]] double spreadAt_(std::vector<double> const &z, std::size_t j) const override {
            ++n_coordinates;
            return GCmaEvolutionStrategy::spreadAt_(z, j);
        }
    };
    static std::vector<double> const &penaltyWeights(GCmaEvolutionStrategy const &cma) {
        return cma.gamma_;
    }
    static void setPaths(
        GCmaEvolutionStrategy &cma,
        std::vector<double> const &p_sigma,
        std::vector<double> const &p_c
    ) {
        cma.p_sigma_ = p_sigma;
        cma.p_c_ = p_c;
    }
    /**
     * What an update makes of the distribution. sigma and C count by their product alone, as sigma and p_c do,
     * so the products stand here: the covariances sigma^2 C and the path sigma p_c
     */
    struct Updated {
        std::vector<double> mean;
        std::vector<double> p_sigma;
        std::vector<double> path;
        std::vector<std::vector<double>> covariance;
    };
    /** The updates of the matrix of @p cma since its last decomposition */
    static std::size_t updatesSinceDecomposition(GCmaEvolutionStrategy const &cma) {
        return cma.n_updates_;
    }
    /** One update of @p cma from the samples @p drawn */
    static Updated
    update(GCmaEvolutionStrategy &cma, std::vector<std::vector<double>> const &drawn) {
        cma.drawn_ = drawn;
        cma.updateDistribution(cma.rankPopulation());
        Updated u{.mean = cma.m_, .p_sigma = cma.p_sigma_, .path = cma.p_c_, .covariance = cma.c_};
        for(double &p : u.path) {
            p *= cma.sigma_;
        }
        for(auto &row : u.covariance) {
            for(double &c : row) {
                c *= cma.sigma_ * cma.sigma_;
            }
        }
        return u;
    }
    /** The name of the criterion by which @p cma cannot go on; empty if it can */
    static std::string whyItEnds(GCmaEvolutionStrategy const &cma) {
        return GOptimizationAlgorithmBaseTestAccess::ownHalt(cma);
    }
    /** The same with the matrix @p c */
    static std::string
    whyItEnds(GCmaEvolutionStrategy &cma, std::vector<std::vector<double>> const &c) {
        cma.c_ = c;
        REQUIRE(cma.decompose());
        return whyItEnds(std::as_const(cma));
    }
    /** The matrix and sigma after an update without a step, from the matrix @p c and @p sigma */
    static std::pair<std::vector<std::vector<double>>, double> afterRestFrom(
        GCmaEvolutionStrategy &cma,
        std::vector<std::vector<double>> const &c,
        double sigma
    ) {
        cma.c_ = c;
        cma.sigma_ = sigma;
        cma.learnCovariance_({}, 0.);
        return {cma.c_, cma.sigma_};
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

/** The same with 200 parameters */
class GManyPlain : public Gem::Geneva::Genome::GGenomeT<GManyPlain> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "CmaManyPlain";

    GManyPlain() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(200, Gem::Geneva::Genome::Bounds{-5., 5.}).init(1.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {1.};
    }
};

/** Is never reached, and calls a function after each iteration */
class GAfterEach final : public OA::GHaltCriterion {
public:
    explicit GAfterEach(std::function<void()> f)
      : GHaltCriterion("after_each", OA::HaltKind::LIMIT)
      , f_(std::move(f)) {
    }

private:
    [[nodiscard]] std::optional<OA::Halt> check_(OA::HaltContext const & /*now*/) override {
        f_();
        return std::nullopt;
    }
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone_() const override {
        return std::make_unique<GAfterEach>(*this);
    }

    std::function<void()> f_;
};

/** Two parameters of which nothing is known but noise */
class GPureNoise : public Gem::Geneva::Genome::GGenomeT<GPureNoise> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "CmaPureNoise";

    GPureNoise() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(2, Gem::Geneva::Genome::Bounds{-5., 5.}).init(1.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        Gem::Hap::GRandom gr;
        return {std::uniform_real_distribution<double>(0., 1.)(gr)};
    }
};

/** An ellipsoid of two parameters across the axes, with the condition number 1e6, from the start 3 */
class GSmallEllipsoid : public Gem::Geneva::Genome::GGenomeT<GSmallEllipsoid> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "CmaSmallEllipsoid";

    /** @param optimum Both parameters of the minimum */
    explicit GSmallEllipsoid(double optimum = 1.)
      : optimum_(optimum) {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(2, Gem::Geneva::Genome::Bounds{-5., 5.}).init(3.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        double const sum = x[0] + x[1] - (2. * optimum_);
        double const difference = x[0] - x[1];
        return {(1e6 * sum * sum) + (difference * difference)};
    }

private:
    double optimum_; ///< transient: the evaluations of these tests stay in this process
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
    // Only a 1024th of the space around the corner lies within the bounds, so the steps shrink there: a search
    // takes about 4000 evaluations. Guards against one that stands still before it reaches the corner
    CHECK(bestOfThree(1e-8, [] {
              return bestOn<OA::GCmaEvolutionStrategy>(GSlopeToCorner(), 10000);
          }) < 1e-8);
}

TEST_CASE("CMA-ES without new draws runs into a corner with few evaluations", "[geneva][cmaes]") {
    // What max_redraws = 0 is for: about 1300 evaluations, where new draws need about 3200. Guards against a 0
    // that still draws anew
    CHECK(bestOfThree(1e-6, [] {
              auto const cma = quiet<OA::GCmaEvolutionStrategy>(0);
              cma->settings().max_redraws = 0;
              cma->settings().max_evaluations = 2000;
              cma->push_back(std::make_unique<GSlopeToCorner>());
              cma->optimize();
              return cma->bestGlobalFitness().raw;
          }) < 1e-6);
}

namespace {
/** A sphere of any number of parameters, in [-5, 5) or without bounds, started and centred at a value */
class GSphereAt : public Gem::Geneva::Genome::GGenomeT<GSphereAt> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "CmaSphereAt";

    GSphereAt()
      : GSphereAt(1, 0., true) { /* nothing */
    }
    /** @param n The parameters @param centre Each at the start and the minimum @param bounded With bounds */
    GSphereAt(std::size_t n, double centre, bool bounded)
      : centre_(centre) {
        Gem::Geneva::Genome::GGenomeBuilder b;
        if(bounded) {
            b.add<double>(n, Gem::Geneva::Genome::Bounds{-5., 5.}).init(centre);
        }
        else {
            b.add<double>(n, Gem::Geneva::Genome::Unbounded{.init_range = {-5., 5.}}).init(centre);
        }
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double sum = 0.;
        for(double const x : this->parameterValues<double>()) {
            sum += (x - centre_) * (x - centre_);
        }
        return {sum};
    }

private:
    double centre_ = 0.; ///< transient: the evaluations of these tests stay in this process
};

/** @brief How many samples of the last iteration lie beyond a bound @param cma The strategy */
std::size_t nBeyond(OA::GCmaEvolutionStrategy const &cma) {
    return static_cast<std::size_t>(
        std::ranges::count_if(GCmaEvolutionStrategyTestAccess::drawn(cma), [](auto const &x) {
            return std::ranges::any_of(x, [](double v) { return v < -0.5 || v >= 0.5; });
        })
    );
}

/** Rastrigin's function of 10 parameters in [-5, 5), its optimum and the start at random places */
class GRastrigin : public Gem::Geneva::Genome::GGenomeT<GRastrigin> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "CmaRastrigin";

    GRastrigin() {
        Gem::Hap::GRandom gr;
        std::vector<double> start;
        for(std::size_t j = 0; j < N; ++j) {
            optimum_.push_back(std::uniform_real_distribution<double>(-4., 4.)(gr));
            start.push_back(std::uniform_real_distribution<double>(-5., 5.)(gr));
        }
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(N, Gem::Geneva::Genome::Bounds{-5., 5.}).init(0.);
        this->setGenome(b.build());
        this->setFpParameterValues(start);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        double sum = 0.;
        for(std::size_t j = 0; j < N; ++j) {
            double const z = x[j] - optimum_[j];
            sum += 10. + (z * z) - (10. * std::cos(2. * std::numbers::pi * z));
        }
        return {sum};
    }

private:
    std::vector<double>
        optimum_; ///< transient: the evaluations of these tests stay in this process
};
} // namespace

TEST_CASE("CMA-ES draws a sample beyond a bound anew", "[geneva][cmaes]") {
    // The start lies on a corner, where three of four draws of two parameters lie outside. Guards against steps
    // that are learned with the value of another point, the one on the bound
    auto const cma = quiet<OA::GCmaEvolutionStrategy>(1);
    cma->settings().lambda = 50;
    cma->push_back(std::make_unique<GSphereAt>(2, -5., true));
    for(int iteration = 0; iteration < 10; ++iteration) {
        cma->optimize();
        CHECK(GCmaEvolutionStrategyTestAccess::drawn(*cma).size() == 50);
        CHECK(nBeyond(*cma) == 0);
    }
}

TEST_CASE("CMA-ES goes on where no draw lies within the bounds", "[geneva][cmaes]") {
    SECTION("a sample is drawn anew 100 times, then it stands at the bound") {
        // One parameter and a width of 1e12 ranges: a new draw asks for one coordinate
        GCmaEvolutionStrategyTestAccess::GCountingStrategy cma;
        cma.settings().lambda = 20;
        cma.settings().initial_sigma = 1e12;
        cma.settings().max_iterations = 1;
        cma.settings().report_interval = 0;
        cma.settings().emit_termination_reason = false;
        cma.push_back(std::make_unique<GSphereAt>(1, 0., true));
        cma.optimize();
        CHECK(cma.n_coordinates == std::size_t{20} * 100);
        CHECK(nBeyond(cma) == 20);
    }
    SECTION("the setting says how often, and 0 that it is not drawn anew") {
        for(std::size_t const max_redraws : {std::size_t{0}, std::size_t{7}}) {
            GCmaEvolutionStrategyTestAccess::GCountingStrategy cma;
            cma.settings().lambda = 20;
            cma.settings().initial_sigma = 1e12;
            cma.settings().max_iterations = 1;
            cma.settings().max_redraws = max_redraws;
            cma.settings().report_interval = 0;
            cma.settings().emit_termination_reason = false;
            cma.push_back(std::make_unique<GSphereAt>(1, 0., true));
            cma.optimize();
            CHECK(cma.n_coordinates == 20 * max_redraws);
            CHECK(nBeyond(cma) == 20);
        }
    }
    SECTION("the search finds the optimum from a start width of 1000 ranges") {
        CHECK(bestOfThree(1e-8, [] {
                  auto const cma = quiet<OA::GCmaEvolutionStrategy>(0);
                  cma->settings().initial_sigma = 1000.;
                  cma->settings().max_evaluations = 20000;
                  cma->push_back(std::make_unique<GSphereAt>(N, 1., true));
                  cma->optimize();
                  return cma->bestGlobalFitness().raw;
              }) < 1e-8);
    }
}

TEST_CASE("CMA-ES draws each sample once where there are no bounds", "[geneva][cmaes]") {
    GCmaEvolutionStrategyTestAccess::GCountingStrategy cma;
    cma.settings().lambda = 20;
    cma.settings().initial_sigma = 100.;
    cma.settings().max_iterations = 5;
    cma.settings().report_interval = 0;
    cma.settings().emit_termination_reason = false;
    cma.push_back(std::make_unique<GSphereAt>(3, 0., false));
    cma.optimize();
    CHECK(cma.n_steps == std::size_t{5} * 20);
    CHECK(cma.n_coordinates == 0);
}

TEST_CASE("CMA-ES finds the best of many local optima within bounds", "[geneva][cmaes]") {
    // About two of three searches find it; fewer than one of five do if they learn from draws beyond the bounds,
    // which narrows the distribution before it has found the right valley
    constexpr int RUNS = 16;
    constexpr int ENOUGH = 7;
    int most = 0;
    for(int round = 0; round < 3 && most < ENOUGH; ++round) {
        int solved = 0;
        for(int run = 0; run < RUNS && solved < ENOUGH; ++run) {
            auto const cma = quiet<OA::GCmaEvolutionStrategy>(0);
            cma->settings().lambda = 500;
            cma->settings().max_evaluations = 100000;
            cma->settings().quality_threshold = 1e-6;
            cma->push_back(std::make_unique<GRastrigin>());
            cma->optimize();
            solved += cma->bestGlobalFitness().raw <= 1e-6 ? 1 : 0;
        }
        most = std::max(most, solved);
    }
    CHECK(most >= ENOUGH);
}

namespace {
/** x0^2 + 10 x1^2 in [-5, 5), times a factor */
class GWorkedExample : public Gem::Geneva::Genome::GGenomeT<GWorkedExample> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "CmaWorkedExample";
    static inline std::atomic<double> factor{1.};

    GWorkedExample() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(2, Gem::Geneva::Genome::Bounds{-5., 5.}).init(0.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        return {factor * ((x[0] * x[0]) + (10. * x[1] * x[1]))};
    }
};

/** @brief A strategy that holds four evaluated points @param points They, in internal coordinates */
std::unique_ptr<OA::GCmaEvolutionStrategy> holding(std::vector<std::vector<double>> const &points) {
    auto cma = quiet<OA::GCmaEvolutionStrategy>(0);
    for(auto const &x : points) {
        auto p = std::make_unique<GWorkedExample>();
        p->setInternalFpValues(x);
        p->process();
        cma->push_back(std::move(p));
    }
    return cma;
}

/** Points with the values 1, 2, 4 and 9 times GWorkedExample::factor */
std::vector<std::vector<double>> const
    POINTS_1249{{0.1, 0.}, {std::numbers::sqrt2 / 10., 0.}, {0.2, 0.}, {0.3, 0.}};
} // namespace

TEST_CASE("the penalties of CMA-ES follow the spread of the values", "[geneva][cmaes]") {
    // By hand: the values 1, 2, 4, 9 have the interquartile range 3.5, in units of the variance 0.0016 that
    // is 2187.5, so the weights are set to 4375; that of the first coordinate, whose mean lies 5 standard
    // deviations outside, grows by exp(0.036495 tanh(2/3)) = 1.0214963.
    using Access = GCmaEvolutionStrategyTestAccess;
    Gem::Common::GScopeExitT const reset([] { GWorkedExample::factor = 1.; });
    std::vector<std::vector<double>> const
        drawn{{0.74, -0.55}, {0.74, 0.}, {0.2, -0.55}, {0.2, 0.}};
    auto const evaluate =
        [](OA::GCmaEvolutionStrategy &cma, double factor, std::uint32_t iteration) {
            GWorkedExample::factor = factor;
            for(auto const &p : OA::GOptimizationAlgorithmBaseTestAccess::population(cma)) {
                p->mark_as_due_for_processing();
                p->process();
            }
            OA::GOptimizationAlgorithmBaseTestAccess::setIteration(cma, iteration);
        };
    auto const close = [](std::vector<double> const &found, std::vector<double> const &expected) {
        REQUIRE(found.size() == expected.size());
        for(std::size_t i = 0; i < found.size(); ++i) {
            CAPTURE(i, found[i], expected[i]);
            CHECK(std::abs(found[i] - expected[i]) <= 1e-5 * std::abs(expected[i]));
        }
    };
    auto const cma = holding(POINTS_1249);

    SECTION("over three iterations") {
        // The iterations are those of an attempt: one that begins later counts as the first one does
        std::uint32_t const start = GENERATE(0, 100);
        CAPTURE(start);
        OA::GOptimizationAlgorithmBaseTestAccess::setAttemptStart(*cma, start);
        Access::prepare(*cma, {0.7, 0.}, 0.04);
        OA::GOptimizationAlgorithmBaseTestAccess::setIteration(*cma, start);
        close(Access::penalties(*cma, drawn), {134.1773, 128.7085, 5.46875, 0.});
        close(Access::penaltyWeights(*cma), {4469.0464, 4375.});
        // The second iteration sets them anew, to twice the median of 2187.5 and 218.75
        evaluate(*cma, 0.1, start + 1);
        Access::penalties(*cma, drawn);
        close(Access::penaltyWeights(*cma), {2457.9755, 2406.25});
        // The median is 218.75 now: weights above five times that fall by exp(-0.024330) = 0.9759637
        evaluate(*cma, 1e-6, start + 2);
        Access::penalties(*cma, drawn);
        close(Access::penaltyWeights(*cma), {2450.466, 2348.4126});
    }
    SECTION("the copy in a failed slot has no part in the spread") {
        // 1, 2, 4 have the interquartile range 1.5
        Access::prepare(*cma, {0.7, 0.}, 0.04);
        Access::setFailed(*cma, 3);
        Access::penalties(*cma, drawn);
        close(Access::penaltyWeights(*cma), {1915.3056, 1875.});
    }
    SECTION("while the mean lies within the bounds there is no weight") {
        Access::prepare(*cma, {0.4, 0.}, 0.04);
        CHECK(Access::penalties(*cma, drawn) == std::vector<double>(4, 0.));
    }
    SECTION("values near the largest double give no weight that is infinite") {
        // Their spread is 1.2e308, twice that no double. A weight of infinity made the penalty of a
        // coordinate within its bounds 0 * infinity, and the ranking sorted NaN
        Access::prepare(*cma, {0.7, 0.}, 0.04);
        evaluate(*cma, 1.92e305 / 3.5, 0);
        auto const penalties = Access::penalties(*cma, drawn);
        CHECK(std::ranges::none_of(penalties, [](double p) { return std::isnan(p); }));
        CHECK(penalties[3] == 0.);
        CHECK(std::ranges::all_of(Access::penaltyWeights(*cma), [](double g) {
            return std::isfinite(g);
        }));
    }
}

TEST_CASE("an update of CMA-ES gives the numbers of the equations", "[geneva][cmaes]") {
    // One iteration computed apart from this code: mean (0.4, -0.2), sigma 0.3, the unit matrix, four draws, of
    // which the first two lie beyond the bound of the first parameter
    using Access = GCmaEvolutionStrategyTestAccess;
    std::vector<std::vector<double>> const
        drawn{{0.55, -0.5}, {0.7, -0.08}, {0.16, -0.11}, {0.34, 0.16}};
    auto const cma = holding(
        {{std::nextafter(0.5, 0.), -0.5}, {std::nextafter(0.5, 0.), -0.08}, drawn[2], drawn[3]}
    );
    Access::prepare(*cma, {0.4, -0.2}, 0.3);
    auto const near = [](double found, double expected) {
        CAPTURE(found, expected);
        CHECK(std::abs(found - expected) < 2e-6);
    };
    auto const check = [&near](
                           Access::Updated const &u,
                           double sigma,
                           std::array<double, 2> const &p_sigma,
                           std::array<double, 2> const &p_c,
                           std::array<double, 3> const &c
                       ) {
        near(u.mean[0], 0.265752);
        near(u.mean[1], -0.104125);
        near(u.p_sigma[0], p_sigma[0]);
        near(u.p_sigma[1], p_sigma[1]);
        near(u.path[0], sigma * p_c[0]);
        near(u.path[1], sigma * p_c[1]);
        near(u.covariance[0][0], sigma * sigma * c[0]);
        near(u.covariance[0][1], sigma * sigma * c[1]);
        near(u.covariance[1][1], sigma * sigma * c[2]);
    };
    SECTION("the first iteration") {
        check(
            Access::update(*cma, drawn),
            0.254054,
            {-0.436130, 0.311469},
            {-0.503166, 0.359343},
            {0.927968, 0.024901, 0.756424}
        );
    }
    SECTION("the fourth point has no value") {
        Access::setFailed(*cma, 3);
        check(
            Access::update(*cma, drawn),
            0.254054,
            {-0.436130, 0.311469},
            {-0.503166, 0.359343},
            {0.880887, -0.014567, 0.803505}
        );
    }
    SECTION("a long path of the step size stops the path of the matrix") {
        OA::GOptimizationAlgorithmBaseTestAccess::setIteration(*cma, 5);
        Access::setPaths(*cma, {-3., 2.}, {-1., 1.});
        check(
            Access::update(*cma, drawn),
            0.415983,
            {-2.209224, 1.493531},
            {-0.365948, 0.365948},
            {1.048913, 0.032494, 0.897458}
        );
    }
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
    CHECK(std::abs(r.c_sigma - ((r.mu_eff + 2.) / (15. + r.mu_eff))) < 1e-15);
    CHECK(std::abs(r.d_sigma - (1. + r.c_sigma)) < 1e-15);
    // A population large beside n: the damping has its second summand
    auto const large = GCmaEvolutionStrategyTestAccess::rates(10, 1000);
    CHECK(
        std::abs(
            large.d_sigma - (1. + 2. * (std::sqrt((large.mu_eff - 1.) / 11.) - 1.) + large.c_sigma)
        ) < 1e-12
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
    // The matrix is learned over many iterations, also without a better value. Guards against a limit on the
    // iterations that ends the run before it is learned: the search ends by itself.
    CHECK(OA::GCmaEvolutionStrategySettings().max_iterations == 0);
    CHECK(OA::GCmaEvolutionStrategySettings().max_stall_iterations == 0);
    CHECK(bestOfThree(1e-8, [] {
              OA::GCmaEvolutionStrategy cma;
              cma.settings().report_interval = 0;
              cma.settings().emit_termination_reason = false;
              cma.push_back(GRotatedEllipsoid().clone());
              cma.optimize();
              REQUIRE(cma.lastHalt().has_value());
              CHECK(cma.lastHalt()->kind == OA::HaltKind::STANDSTILL);
              return cma.bestGlobalFitness().raw;
          }) < 1e-8);
}

/******************************************************************************/

TEST_CASE(
    "CMA-ES counts the iterations of its equations in an attempt",
    "[geneva][cmaes][restart]"
) {
    using Access = GCmaEvolutionStrategyTestAccess;
    SECTION("the path of the rank-one update is stalled by the same rule in every attempt") {
        // The threshold rises with the iterations; between its first and its last value the count decides
        auto const path_after = [](double length, std::uint32_t iteration, std::uint32_t start) {
            auto const cma = holding(POINTS_1249);
            Access::prepare(*cma, {0., 0.}, 0.1);
            Access::setPaths(*cma, {length, 0.}, {0., 0.});
            OA::GOptimizationAlgorithmBaseTestAccess::setIteration(*cma, iteration);
            OA::GOptimizationAlgorithmBaseTestAccess::setAttemptStart(*cma, start);
            return Access::update(*cma, POINTS_1249).path;
        };
        int n_decided = 0;
        for(int k = 0; k < 80; ++k) {
            double const length = 0.1 * k;
            CAPTURE(length);
            CHECK(path_after(length, 1000, 1000) == path_after(length, 0, 0));
            n_decided += path_after(length, 1000, 0) != path_after(length, 0, 0) ? 1 : 0;
        }
        CHECK(n_decided > 0);
    }
    SECTION("the histories of the values keep the last fifth of the attempt") {
        // 120 + 30 n / lambda values are the least, more than a fifth of 400 iterations
        auto const cma = quiet<OA::GCmaEvolutionStrategy>(10400);
        cma->settings().min_iterations = 10399;
        cma->push_back(GPlain().clone());
        cma->optimize(10000); // the attempt begins with this iteration
        auto const doc = boost::json::parse(cma->toString(Gem::Common::SerializationMode::JSON));
        auto const *values = Gem::Geneva::Tests::findMember(doc, "best_values_");
        REQUIRE(values != nullptr);
        std::vector<double> numbers;
        Gem::Geneva::Tests::collectNumbers(*values, numbers);
        CHECK(numbers.size() > 50);
        CHECK(numbers.size() < 300);
    }
    SECTION("the decomposition at the start of an attempt begins the count of the updates anew") {
        // In so many dimensions a decomposition serves two updates
        auto const cma = quiet<OA::GCmaEvolutionStrategy>(0);
        cma->settings().max_stall_iterations = 2;
        cma->settings().max_restarts = 1;
        cma->settings().population_growth = 1.;
        std::vector<std::size_t> counts;
        cma->registerHaltCriterion(std::make_shared<GAfterEach>([&] {
            counts.push_back(Access::updatesSinceDecomposition(*cma));
        }));
        cma->push_back(GManyPlain().clone());
        cma->optimize();
        CHECK(counts == std::vector<std::size_t>{1, 0, 1, 1, 0, 1});
    }
}

/******************************************************************************/

TEST_CASE("CMA-ES ends when it cannot go on and says why", "[geneva][cmaes]") {
    auto const end_of = [](Gem::Geneva::Genome::GGenome const &problem, std::string const &reason) {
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
        return std::pair(cma->bestGlobalFitness().raw, cma->iteration());
    };
    SECTION("a converged search ends at 1e-12 of its start width") {
        CHECK(end_of(GRotatedEllipsoid(), "converged to 1e-12").first < 1e-15);
    }
    SECTION("also one whose optimum lies in the middle of the range") {
        // There the mean shrinks with the steps, so that a step changes it for ever
        auto const [best, iterations] = end_of(GRotatedEllipsoid(0.), "converged to 1e-12");
        CHECK(best < 1e-15);
        CHECK(iterations < 1000);
    }
    SECTION("a search in single precision ends when a step changes no parameter") {
        end_of(GMixedTypes(), "too small to change a parameter");
    }
    SECTION("a valley narrower than the numbers can tell ends it") {
        end_of(GTooNarrow(), "condition number");
    }
    SECTION("a search on a plain ends after 10 + ceil(30 n / lambda) equal values") {
        // Three parameters and the default population of 7
        CHECK(end_of(GPlain(), "all the same").second == 23);
    }
    SECTION("a search cut off by a limit has no reason to end") {
        auto const cma = quiet<OA::GCmaEvolutionStrategy>(5);
        cma->push_back(GRotatedEllipsoid().clone());
        cma->optimize();
        CHECK(cma->iteration() == 5);
        CHECK(GCmaEvolutionStrategyTestAccess::whyItEnds(*cma).empty());
    }
    SECTION("min_iterations keeps a converged search going without harm") {
        auto const cma = quiet<OA::GCmaEvolutionStrategy>(0);
        cma->settings().min_iterations = 3000;
        cma->push_back(GRotatedEllipsoid().clone());
        CHECK_NOTHROW(cma->optimize());
        CHECK(cma->bestGlobalFitness().raw < 1e-15);
    }
}

TEST_CASE("CMA-ES tells the reasons to end a search apart", "[geneva][cmaes]") {
    // Near 0.25 the doubles are 5.6e-17 apart
    using Access = GCmaEvolutionStrategyTestAccess;
    auto const cma = holding(POINTS_1249);
    auto const end =
        [&cma](double sigma, std::vector<std::vector<double>> const &c, std::uint32_t it) {
            Access::prepare(*cma, {0.25, 0.25}, sigma);
            OA::GOptimizationAlgorithmBaseTestAccess::setIteration(*cma, it);
            return Access::whyItEnds(*cma, c);
        };
    std::vector<std::vector<double>> const unit{{1., 0.}, {0., 1.}};
    CHECK(end(1e-12, unit, 0).empty());
    CHECK(end(1e-17, unit, 0) == "no_effect_coord");
    CHECK(end(1e-15, unit, 0) == "tol_x"); // 0.2 of it still moves the mean
    Access::setPaths(*cma, {0., 0.}, {1e4, 0.});
    CHECK(Access::whyItEnds(*cma).empty()); // the path still takes long steps
    // Widths of 1 along (1, 1) and 1e-6 along (1, -1): the second one is looked at in every other iteration
    double const c = (1. - 1e-12) / 2.;
    std::vector<std::vector<double>> const narrow{{(1. + 1e-12) / 2., c}, {c, (1. + 1e-12) / 2.}};
    CHECK(end(1e-11, narrow, 0) == "no_effect_axis");
    // The axis is that of the iteration within the attempt
    OA::GOptimizationAlgorithmBaseTestAccess::setAttemptStart(*cma, 1);
    CHECK(end(1e-11, narrow, 1) == "no_effect_axis");
    CHECK(end(1e-11, narrow, 2) != "no_effect_axis");
    OA::GOptimizationAlgorithmBaseTestAccess::setAttemptStart(*cma, 0);
    CHECK(end(1e-11, narrow, 1).empty());
    CHECK(end(0.3, {{1., 0.}, {0., 1e-15}}, 0) == "condition_cov");
}

TEST_CASE("CMA-ES keeps its distribution usable far beyond convergence", "[geneva][cmaes]") {
    // An update without a step only lets the matrix fade by a factor. Guards against a matrix that is no longer
    // positive definite, and against a sigma or a matrix that runs out of the numbers
    using Access = GCmaEvolutionStrategyTestAccess;
    auto const cma = holding(POINTS_1249);
    Access::prepare(*cma, {0.25, 0.25}, 0.1);
    std::vector<std::vector<double>> const unit{{1., 0.}, {0., 1.}};
    double const keep = 1. - Access::rates(2, 4).c_1;

    SECTION("a matrix with a negative eigenvalue gives way to the last one without") {
        auto const [c, sigma] = Access::afterRestFrom(*cma, {{1., 2.}, {2., 1.}}, 0.1);
        CHECK(c == unit);
        CHECK(sigma == 0.1);
    }
    SECTION("the largest variance is taken into sigma") {
        auto const [c, sigma] = Access::afterRestFrom(*cma, {{1e200, 0.}, {0., 1e198}}, 1e-101);
        CHECK(c[0][0] == 1.);
        CHECK(std::abs(c[1][1] - 0.01) < 1e-15);
        CHECK(std::abs(sigma - (0.1 * std::sqrt(keep))) < 1e-12);
    }
    SECTION("sigma stays above the rounding of the mean") {
        // Below it every sample equals the mean, and sigma would fall for ever
        auto const [c, sigma] = Access::afterRestFrom(*cma, unit, 1e-300);
        CHECK(sigma == std::numeric_limits<double>::epsilon() / 2 * 0.25);
    }
}

TEST_CASE("a search of CMA-ES in pure noise ends as stagnating", "[geneva][cmaes]") {
    // With 2 parameters and 6 offspring not before 130 iterations. Guards against a search that goes on for ever
    // where nothing improves
    auto const cma = quiet<OA::GCmaEvolutionStrategy>(20000);
    cma->push_back(std::make_unique<GPureNoise>());
    cma->optimize();
    CHECK(cma->iteration() >= 130);
    CHECK(cma->iteration() < 20000);
    CHECK(GCmaEvolutionStrategyTestAccess::whyItEnds(*cma) == "stagnation");
}

TEST_CASE("CMA-ES keeps its result where a minimum keeps the run going", "[geneva][cmaes]") {
    // The search has converged after some 100 iterations. Guards against a matrix or a sigma that breaks then, and
    // against an end that costs the program its result
    for(std::size_t const lambda : {0, 100, 1000}) {
        for(double const optimum : {1., 5.}) {
            CAPTURE(lambda, optimum);
            auto const cma = quiet<OA::GCmaEvolutionStrategy>(0);
            cma->settings().lambda = lambda;
            cma->settings().min_iterations = 400;
            cma->settings().on_unresolved = OA::HaltAction::END_RUN;
            cma->push_back(std::make_unique<GSmallEllipsoid>(optimum));
            REQUIRE_NOTHROW(cma->optimize());
            CHECK_FALSE(cma->earlyEnd().has_value());
            CHECK(cma->iteration() >= 400);
            CHECK_FALSE(GCmaEvolutionStrategyTestAccess::whyItEnds(*cma).empty());
            CHECK(cma->bestGlobalFitness().raw < 1e-15);
        }
    }
}

TEST_CASE("CMA-ES improves a good start with its shipped settings", "[geneva][cmaes]") {
    // The first steps are wide, so the first hundreds of iterations find nothing better than the start. Guards
    // against a limit that ends the run by then
    auto const solves = [](OA::GCmaEvolutionStrategy &cma) {
        cma.settings().report_interval = 0;
        cma.settings().emit_termination_reason = false;
        cma.optimize();
        return cma.bestGlobalFitness().raw;
    };
    SECTION("alone") {
        CHECK(bestOfThree(1e-8, [&solves] {
                  OA::GCmaEvolutionStrategy cma;
                  auto start = std::make_unique<GRotatedEllipsoid>();
                  start->setInternalFpValues(std::vector<double>(N, 0.102));
                  cma.push_back(std::move(start));
                  return solves(cma);
              }) < 1e-8);
    }
    SECTION("behind the evolutionary algorithm") {
        CHECK(bestOfThree(1e-8, [&solves] {
                  auto const ea = quiet<OA::GEvolutionaryAlgorithm>(50);
                  ea->push_back(GRotatedEllipsoid().clone());
                  ea->optimize();
                  OA::GCmaEvolutionStrategy cma;
                  for(auto const &p : Gem::Tests::populationOf(*ea)) {
                      cma.push_back(p->clone());
                  }
                  return solves(cma);
              }) < 1e-8);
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
