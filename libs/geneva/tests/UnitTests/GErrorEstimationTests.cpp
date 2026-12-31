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
 * The algorithm GErrorEstimation ("errors"): the parameter errors at the best individual it is given,
 * in the user's units, after any algorithm; its count of evaluations, its settings and checkpoint, and
 * the keys of the error estimate that conjugate gradient descent no longer has.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/json/parse.hpp>

#include "common/GCommonHelperFunctions.hpp"
#include "common/GJsonIO.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/GFaultInjector.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GConstraint.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Catch::Matchers::ContainsSubstring;

namespace {

/// The number of parameters of the test's sphere
constexpr std::size_t N_SPHERE = 3;

/**
 * A sphere f = sum x_k^2 of N_SPHERE doubles in [-25, 25), started at 3: its curvature is 2 in every
 * direction, so the error of every parameter with the error definition UP is sqrt(UP), at every point
 */
class GErrorSphere final : public Genome::GGenomeT<GErrorSphere> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GErrorSphere";

    GErrorSphere() {
        Genome::GGenomeBuilder b;
        b.add<double>(N_SPHERE, Genome::Bounds{-25., 25.}).init(3.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double s = 0.;
        for(double const x : this->parameterValues<double>()) {
            s += x * x;
        }
        return {s};
    }
};

/** @brief An error estimation of a short, quiet run with the given mode and error definition */
std::shared_ptr<OA::GErrorEstimation> errorsOf(OA::ErrorEstimationMode mode, double up = 1.) {
    auto errors = std::make_shared<OA::GErrorEstimation>();
    errors->settings().mode = mode;
    errors->settings().error_definition = up;
    errors->settings().report_interval = 0;
    errors->settings().result_file.reset(); // the shards of the suite share a working directory
    return errors;
}

/** @brief A short evolutionary algorithm for the sphere */
std::shared_ptr<OA::GEvolutionaryAlgorithm> sphereEA() {
    auto ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 20;
    ea->settings().n_parents = 4;
    ea->settings().max_iterations = 300;
    ea->settings().max_stall_iterations = 0;
    ea->settings().report_interval = 0;
    auto cfg = OA::makeAdaptionConfig(GErrorSphere());
    cfg.groupDouble(0).gauss(
        {.sigma = 0.5,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-4,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    );
    ea->setAdaptionConfig(cfg);
    return ea;
}

/** @brief A conjugate gradient descent for the sphere */
std::shared_ptr<OA::GConjugateGradientDescent> sphereCGD() {
    auto cgd = std::make_shared<OA::GConjugateGradientDescent>();
    cgd->settings().max_iterations = 200;
    cgd->settings().report_interval = 0;
    return cgd;
}

/**
 * @brief Runs a chain of GOptimizer: @p first, then @p errors, on the sphere
 * @return The best individual of the run
 */
std::unique_ptr<GErrorSphere> runChain(
    const std::shared_ptr<OA::GOptimizationAlgorithmBase> &first,
    const std::shared_ptr<OA::GErrorEstimation> &errors
) {
    Gem::Geneva::GOptimizer go;
    go.push_back(std::make_unique<GErrorSphere>());
    go.addAlgorithm(first);
    go.addAlgorithm(errors);
    return go.optimize().getBestGlobalIndividual<GErrorSphere>();
}

/**
 * @brief Checks an estimate on the sphere: errors sqrt(UP), the covariance UP times the unit matrix,
 * the MINOS bounds of the profile around the centre, made at the best individual of the run
 * @param e The estimate. @param best The best individual of the run
 * @param mode The mode of the estimate. @param up Its error definition
 */
void checkSphereEstimate(
    const OA::GHesseErrorResult &e,
    const GErrorSphere &best,
    OA::ErrorEstimationMode mode,
    double up
) {
    using EM = OA::ErrorEstimationMode;
    REQUIRE(e.valid);
    CHECK(e.up == up);
    CHECK(e.parameters == best.parameterValues<double>());
    CHECK(e.f_min == best.rawFitness(0));
    REQUIRE(e.parameter_errors.size() == N_SPHERE);
    for(double const err : e.parameter_errors) {
        CHECK(std::abs(err - std::sqrt(up)) < 1e-6);
    }
    CHECK(e.covariance_valid == (mode != EM::DIAGONAL));
    if(e.covariance_valid) {
        for(std::size_t i = 0; i < N_SPHERE; ++i) {
            for(std::size_t j = 0; j < N_SPHERE; ++j) {
                CHECK(std::abs(e.covariance[i][j] - (i == j ? up : 0.)) < 1e-6);
            }
        }
    }
    CHECK(e.minos_valid == (mode == EM::MINOS));
    if(e.minos_valid) {
        // The profile of x_j re-minimizes the other parameters to 0, so it reaches f_min + UP at
        // x_j^2 = f_min + UP: the bounds measured from the centre x0_j are sqrt(f_min + UP) -+ x0_j,
        // sqrt(UP) when the centre is the minimum
        const double reach = std::sqrt(e.f_min + up);
        for(std::size_t j = 0; j < N_SPHERE; ++j) {
            CHECK(std::abs(e.minos_error_low[j] - (reach + e.parameters[j])) < 1e-6);
            CHECK(std::abs(e.minos_error_high[j] - (reach - e.parameters[j])) < 1e-6);
        }
    }
}

/**
 * The sphere of N_SPHERE doubles in [-25, 25), started at 3, with an evaluation policy, an optimization
 * direction (maximized: its negation) and optionally the constraint x0 >= 0, started at x0 = 0
 */
class GPolicySphere final : public Genome::GGenomeT<GPolicySphere> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GPolicySphere";

    /**
     * @param policy The evaluation policy @param mode The direction
     * @param constrained Whether x0 >= 0 is a constraint (and x0 starts at it)
     */
    explicit GPolicySphere(
        Gem::Geneva::EvaluationPolicy policy = Gem::Geneva::EvaluationPolicy::SIMPLE,
        Gem::Geneva::MaxMode mode = Gem::Geneva::MaxMode::MINIMIZE,
        bool constrained = false
    )
      : sign_(mode == Gem::Geneva::MaxMode::MAXIMIZE ? -1. : 1.) {
        Genome::GGenomeBuilder b;
        b.add<double>(N_SPHERE, Genome::Bounds{-25., 25.}).init(constrained ? 0. : 3.);
        this->setGenome(b.build());
        this->settings().eval_policy = policy;
        this->settings().max_mode = mode;
        if(constrained) {
            this->addConstraint(GNonNegativeFirst());
        }
    }

    /** @brief x0 >= 0 */
    class GNonNegativeFirst final
      : public Gem::Common::GReflectiveInterfaceT<GNonNegativeFirst, Genome::GConstraint> {
        friend struct Gem::Common::GReflectiveInterfaceAccess;
        template <typename self_type>
        auto localMembers_(this self_type & /* self */) {
            return std::make_tuple();
        }

    public:
        static constexpr std::string_view class_name = "GErrorTestsNonNegativeFirst";

    protected:
        [[nodiscard]] double check_(const Genome::GGenome *cp) const override {
            return cp->parameterValues<double>().at(0) < 0. ? 2. : 0.;
        }
    };

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double s = 0.;
        for(double const x : this->parameterValues<double>()) {
            s += x * x;
        }
        return {sign_ * s};
    }

private:
    double sign_; // the direction of the test, not part of a checkpoint
};

/**
 * The flat sum: f = (a + b)^2 of two doubles in [-5, 5), started at 1 and 2 -- the objective determines
 * a + b only
 */
class GFlatSum final : public Genome::GGenomeT<GFlatSum> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GFlatSum";

    GFlatSum() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(1.);
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(2.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [a, b] = this->parameterValues<double, 2>();
        return {(a + b) * (a + b)};
    }
};

/** A minimum in x and y with the errors x_error and 0.3; no value where x exceeds its minimum by edge */
class GMinimumBesideEdge final : public Genome::GGenomeT<GMinimumBesideEdge> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GErrorTestsMinimumBesideEdge";

    GMinimumBesideEdge() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(std::vector<double>{x_min, 0.});
        this->setGenome(b.build());
    }

    // The evaluated copies of a test share these
    inline static double x_min = 1.;    ///< The minimum in x
    inline static double x_error = 0.3; ///< The error of x
    inline static double edge = 0.;     ///< How far beyond the minimum the values end

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [x, y] = this->parameterValues<double, 2>();
        double const a = (x - x_min) / x_error;
        double const b = y / 0.3;
        return {x > x_min + edge ? this->worstCase() : (a * a) + (b * b)};
    }
};

/** An objective without a value anywhere */
class GWithoutValue final : public Genome::GGenomeT<GWithoutValue> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GErrorTestsWithoutValue";

    GWithoutValue() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(3.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {std::numeric_limits<double>::infinity()};
    }
};

/**
 * f = (x + 1)^2 + y^2 with x in [0, 5) and y in [-5, 5), started at (0, 0): the minimum of x lies
 * beyond its bound, the best point is at the bound
 */
class GBoundedMinimum final : public Genome::GGenomeT<GBoundedMinimum> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GBoundedMinimum";

    GBoundedMinimum() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{0., 5.}).init(0.);
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(0.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [x, y] = this->parameterValues<double, 2>();
        return {((x + 1.) * (x + 1.)) + (y * y)};
    }
};

/** x^2 + 1.6 x y + y^2 with x in [-5, 5) and y in [-0.1, 5): y soon reaches its bound where x grows */
class GBoundedCorrelated final : public Genome::GGenomeT<GBoundedCorrelated> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GBoundedCorrelated";

    GBoundedCorrelated() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(0.);
        b.add<double>(1, Genome::Bounds{-0.1, 5.}).init(0.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [x, y] = this->parameterValues<double, 2>();
        return {(x * x) + (1.6 * x * y) + (y * y)};
    }
};

/**
 * @brief chi^2 of a decay A exp(-t / tau) to eight measurements (A = 10, tau = 2, t = 0.5..4, error
 * 0.6, drawn once with a fixed seed): two correlated parameters, a chi^2 that is not a parabola
 * @param amplitude A @param tau tau @return chi^2
 */
double decayChi2(double amplitude, double tau) {
    static const std::vector<std::pair<double, double>> POINTS = [] {
        // The same data in every run: a fixed seed
        // NOLINTNEXTLINE(bugprone-random-generator-seed)
        std::mt19937 engine(7);
        std::normal_distribution<double> noise(0., 0.6);
        std::vector<std::pair<double, double>> v;
        for(std::size_t i = 1; i <= 8; ++i) {
            const double t = 0.5 * static_cast<double>(i);
            v.emplace_back(t, (10. * std::exp(-t / 2.)) + noise(engine));
        }
        return v;
    }();
    double sum = 0.;
    for(const auto &[t, y] : POINTS) {
        const double r = (y - (amplitude * std::exp(-t / tau))) / 0.6;
        sum += r * r;
    }
    return sum;
}

/** The fit of decayChi2(): A in [1, 20), tau in [0.5, 6), started at (5, 1) */
class GDecayFit final : public Genome::GGenomeT<GDecayFit> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GErrorTestsDecayFit";

    GDecayFit() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{1., 20.}).init(5.);
        b.add<double>(1, Genome::Bounds{0.5, 6.}).init(1.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [amplitude, tau] = this->parameterValues<double, 2>();
        return {decayChi2(amplitude, tau)};
    }
};

/**
 * @brief The estimate of the error estimation on one individual, its start, without a search
 * @param individual The individual @param mode The mode @param file The result file, if any
 * @return The algorithm after its run
 */
std::shared_ptr<OA::GErrorEstimation> estimateAt(
    std::unique_ptr<Genome::GGenome> individual,
    OA::ErrorEstimationMode mode,
    std::optional<std::filesystem::path> file = std::nullopt
) {
    auto errors = errorsOf(mode);
    errors->settings().result_file = std::move(file);
    errors->push_back(std::move(individual));
    errors->optimize();
    return errors;
}

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE(
    "The error estimation gives the errors of the sphere in the user's units after a gradient "
    "descent and after an evolutionary algorithm",
    "[oa][errors]"
) {
    // Every mode, UP 1 and 4, after two algorithms that reach the minimum in different ways
    // (checkSphereEstimate()). A red means that the estimate depends on the algorithm before it, is
    // not in the user's units, or is not made at the best individual.
    using EM = OA::ErrorEstimationMode;
    using maker_type = std::function<std::shared_ptr<OA::GOptimizationAlgorithmBase>()>;
    for(auto const &[name, first] :
        {std::pair<std::string, maker_type>{"cgd", [] { return sphereCGD(); }},
         {"ea", [] { return sphereEA(); }}}) {
        for(EM const mode : {EM::DIAGONAL, EM::FULL, EM::MINOS}) {
            for(double const up : {1., 4.}) {
                CAPTURE(name, mode, up);
                auto const errors = errorsOf(mode, up);
                auto const best = runChain(first(), errors);
                REQUIRE(best);
                checkSphereEstimate(errors->errorEstimate(), *best, mode, up);
            }
        }
    }
}

/******************************************************************************/

TEST_CASE("The error estimation counts its evaluations and keeps a limit on them", "[oa][errors]") {
    // One unevaluated start individual and n = 3 parameters: the iteration announces an upper bound,
    // 1 + 2n per round of the step adaption (at most MAX_STEP_ROUNDS), 2n(n-1) more for the full
    // Hessian and 2n for the ellipse check, which is on by default. With the limit set to that
    // bound the run counts the start and every probe; a limit below it leaves no room for the one
    // iteration; MINOS, whose profiles are not bounded, refuses a limit. Above max_full_dimension
    // FULL computes the diagonal only. A red means that the count or the announcement is wrong.
    using EM = OA::ErrorEstimationMode;
    constexpr std::uint64_t N = N_SPHERE;
    constexpr std::uint64_t DIAGONAL_BOUND =
        1 + (2 * N * OA::GHesseError::MAX_STEP_ROUNDS) + (2 * N);
    constexpr std::uint64_t FULL_BOUND = DIAGONAL_BOUND + (2 * N * (N - 1));
    const auto run = [](EM mode, std::uint64_t limit, std::size_t max_full_dimension = 64) {
        auto errors = errorsOf(mode);
        errors->settings().max_evaluations = limit;
        errors->settings().max_full_dimension = max_full_dimension;
        errors->push_back(std::make_unique<GErrorSphere>());
        errors->optimize();
        return errors;
    };
    const auto diagonal = run(EM::DIAGONAL, DIAGONAL_BOUND);
    CHECK(diagonal->nEvaluations() <= DIAGONAL_BOUND);
    CHECK(diagonal->nEvaluations() == diagonal->errorEstimate().n_evaluations + 1);
    CHECK(diagonal->iteration() == 1);

    const auto full = run(EM::FULL, FULL_BOUND);
    CHECK(full->nEvaluations() <= FULL_BOUND);
    CHECK(full->nEvaluations() == full->errorEstimate().n_evaluations + 1);
    CHECK(full->errorEstimate().covariance_valid);

    CHECK_THROWS_WITH(run(EM::FULL, FULL_BOUND - 1), ContainsSubstring("leaves no room"));
    CHECK_THROWS_WITH(
        run(EM::MINOS, 1000),
        ContainsSubstring("does not support the limit max_evaluations")
    );

    const auto above = run(EM::FULL, DIAGONAL_BOUND, 2);
    CHECK(above->errorEstimate().valid);
    CHECK_FALSE(above->errorEstimate().covariance_valid);
    CHECK(above->errorEstimate().covariance.empty());
}

/******************************************************************************/

TEST_CASE(
    "A configuration file names the mode of the error estimation and refuses the error keys of "
    "conjugate gradient descent",
    "[oa][errors][config]"
) {
    // The mode is read by its name and refused outside its enumeration. A file of conjugate gradient
    // descent that still holds a key of the error estimate is refused with where it went. A red
    // means that such a key is ignored silently or the message does not name the algorithm.
    const auto load = [](auto &algorithm, std::string const &text) {
        Gem::Common::GParserBuilder gpb;
        algorithm.addConfigurationOptions(gpb);
        gpb.loadFromDocument(boost::json::parse(text));
    };
    OA::GErrorEstimation errors;
    load(errors, R"({ "mode": { "value": "MINOS" }, "error_definition": { "value": 0.5 } })");
    CHECK(errors.settings().mode == OA::ErrorEstimationMode::MINOS);
    CHECK(errors.settings().error_definition == 0.5);
    CHECK_THROWS_WITH(
        load(errors, R"({ "mode": { "value": 7 } })"),
        ContainsSubstring(R"("mode")")
    );

    OA::GConjugateGradientDescent cgd;
    for(const char *const key : {"error_estimation", "error_definition"}) {
        CAPTURE(key);
        CHECK_THROWS_WITH(
            load(cgd, std::string(R"({ ")") + key + R"(": { "value": 1 } })"),
            ContainsSubstring(std::string("\"") + key + "\"") &&
                ContainsSubstring(R"(is the algorithm "errors" now)")
        );
    }
}

/******************************************************************************/

TEST_CASE("The checkpoint of the error estimation holds its estimate", "[oa][errors]") {
    // The final checkpoint of a run holds the estimate, and a run resumed from it ends without a
    // further iteration and with the same estimate. A red means that the estimate is lost.
    namespace Fs = std::filesystem;
    const Fs::path directory = Gem::Common::Testing::processScratchPath("geneva-errors-checkpoint");
    Fs::remove_all(directory);
    auto const errors = errorsOf(OA::ErrorEstimationMode::FULL);
    errors->settings().checkpoint_interval = 1;
    errors->settings().checkpoint_directory = directory;
    errors->push_back(std::make_unique<GErrorSphere>());
    errors->optimize();
    REQUIRE(errors->errorEstimate().covariance_valid);

    Fs::path final_checkpoint;
    for(const auto &entry : Fs::directory_iterator(directory)) {
        if(entry.path().filename().string().contains("-final-")) {
            final_checkpoint = entry.path();
        }
    }
    REQUIRE_FALSE(final_checkpoint.empty());
    OA::GErrorEstimation resumed;
    resumed.settings().report_interval = 0;
    resumed.loadCheckpoint(final_checkpoint);
    CHECK(resumed.errorEstimate() == errors->errorEstimate());
    resumed.optimize(resumed.iteration() + 1);
    CHECK(resumed.errorEstimate() == errors->errorEstimate());
    Fs::remove_all(directory);
}

/******************************************************************************/

TEST_CASE(
    "The error estimation says when the best individual it is given is not the minimum",
    "[oa][errors]"
) {
    // After a short evolutionary algorithm the best individual lies beside the minimum of the
    // sphere: a probe of the full Hessian is better, and the result names it, with its value (the
    // sphere there), and the log warns. After a converged gradient descent no probe and no point of a
    // MINOS profile is better beyond the tolerance. A red means that an estimate at a point that is
    // not the minimum is given as if it were.
    using EM = OA::ErrorEstimationMode;
    const auto log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    auto const short_ea = sphereEA();
    short_ea->settings().max_iterations = 3;
    auto const after_ea = errorsOf(EM::FULL);
    REQUIRE(runChain(short_ea, after_ea));
    GEM_LOGGER.resetLogTargets();
    const auto &e = after_ea->errorEstimate();
    REQUIRE(e.valid);
    CHECK(e.minimum_not_reached);
    REQUIRE(e.better_point.size() == N_SPHERE);
    CHECK(e.better_value < e.f_min);
    double sphere = 0.;
    for(double const x : e.better_point) {
        sphere += x * x;
    }
    CHECK(std::abs(sphere - e.better_value) < 1e-9 * (1. + e.better_value));
    CHECK(log->messagesWith({"evaluated a point better than the best individual"}).size() == 1);
    CHECK(log->messagesWith({"NOT VALID AT THE MINIMUM"}).size() == 1);

    for(EM const mode : {EM::FULL, EM::MINOS}) {
        CAPTURE(mode);
        auto const after_cgd = errorsOf(mode);
        REQUIRE(runChain(sphereCGD(), after_cgd));
        CHECK_FALSE(after_cgd->errorEstimate().minimum_not_reached);
        CHECK(after_cgd->errorEstimate().better_point.empty());
        CHECK(after_cgd->errorEstimate().better_value == after_cgd->errorEstimate().f_min);
    }
}

/******************************************************************************/

namespace {
/** @brief Fails every evaluation */
class GFailEvery final : public Gem::Geneva::GFaultInjector {
public:
    Fault evaluate(const Genome::GGenome & /*item*/, Gem::Hap::GRandomBase & /*gr*/) override {
        return Fault::FLAG_ERROR;
    }
};
} /* anonymous namespace */

TEST_CASE("The error estimation writes its estimate to its result file", "[oa][errors]") {
    // The file holds every field of the estimate and reads back to it, with the correlations of
    // the covariance; a run without an estimate removes the file of the run before. A red means
    // that a command-line user reads other numbers than a program, or an old estimate.
    namespace Fs = std::filesystem;
    const Fs::path file =
        Gem::Common::Testing::processScratchPath("geneva-errors-result") / "out" / "errors.json";
    Fs::remove_all(file.parent_path());
    auto const errors = errorsOf(OA::ErrorEstimationMode::MINOS);
    errors->settings().result_file = file;
    REQUIRE(runChain(sphereEA(), errors));
    const auto &e = errors->errorEstimate();
    REQUIRE(Fs::exists(file));

    const auto doc = Gem::Common::parseJsonFile(file).as_object();
    const auto vector = [&doc](const char *key) {
        std::vector<double> v;
        for(const auto &x : doc.at(key).as_array()) {
            v.push_back(x.to_number<double>());
        }
        return v;
    };
    const auto matrix = [&doc](const char *key) {
        std::vector<std::vector<double>> m;
        for(const auto &row : doc.at(key).as_array()) {
            m.emplace_back();
            for(const auto &x : row.as_array()) {
                m.back().push_back(x.to_number<double>());
            }
        }
        return m;
    };
    CHECK(doc.at("valid").as_bool() == e.valid);
    CHECK(doc.at("up").to_number<double>() == e.up);
    CHECK(doc.at("f_min").to_number<double>() == e.f_min);
    CHECK(vector("parameters") == e.parameters);
    CHECK(vector("parameter_errors") == e.parameter_errors);
    CHECK(doc.at("covariance_valid").as_bool() == e.covariance_valid);
    CHECK(matrix("covariance") == e.covariance);
    CHECK(doc.at("condition_number").to_number<double>() == e.condition_number);
    CHECK(doc.at("minos_valid").as_bool() == e.minos_valid);
    CHECK(vector("minos_error_low") == e.minos_error_low);
    CHECK(vector("minos_error_high") == e.minos_error_high);
    CHECK(doc.at("n_evaluations").to_number<std::size_t>() == e.n_evaluations);
    CHECK(doc.at("minimum_not_reached").as_bool() == e.minimum_not_reached);
    CHECK(vector("better_point") == e.better_point);
    CHECK(doc.at("better_value").to_number<double>() == e.better_value);
    const auto correlations = matrix("correlations");
    REQUIRE(correlations.size() == N_SPHERE);
    for(std::size_t i = 0; i < N_SPHERE; ++i) {
        for(std::size_t j = 0; j < N_SPHERE; ++j) {
            CHECK(
                std::abs(
                    correlations[i][j] -
                    e.covariance[i][j] / std::sqrt(e.covariance[i][i] * e.covariance[j][j])
                ) < 1e-15
            );
        }
    }

    // Every evaluation fails: the run ends early without an estimate, and the old file is gone
    auto const failing = errorsOf(OA::ErrorEstimationMode::DIAGONAL);
    failing->settings().result_file = file;
    failing->push_back(std::make_unique<GErrorSphere>());
    Gem::Geneva::GFaultInjectorRegistry::set(std::make_unique<GFailEvery>());
    failing->optimize();
    Gem::Geneva::GFaultInjectorRegistry::clear();
    CHECK_FALSE(failing->errorEstimate().valid);
    CHECK_FALSE(Fs::exists(file));
    Fs::remove_all(file.parent_path().parent_path());
}

/******************************************************************************/

TEST_CASE(
    "The error estimation measures the raw objective whatever the evaluation policy",
    "[oa][errors]"
) {
    // Under SIGMOID the fitness the algorithms rank by is a sigmoid of the raw value; the errors are
    // those of the raw objective (sqrt(UP) for the sphere). A probe that violates a constraint has
    // a value under SIMPLE only: under WORST_CASE_FOR_INVALID and SIGMOID the estimate at a
    // constraint ends without a result and says why. A red means errors of a transformed or a
    // worst-case value.
    using EP = Gem::Geneva::EvaluationPolicy;
    using EM = OA::ErrorEstimationMode;
    const auto sigmoid = estimateAt(std::make_unique<GPolicySphere>(EP::SIGMOID), EM::FULL);
    REQUIRE(sigmoid->errorEstimate().covariance_valid);
    for(double const e : sigmoid->errorEstimate().parameter_errors) {
        CHECK(std::abs(e - 1.) < 1e-6);
    }
    CHECK(sigmoid->errorEstimate().f_min == 27.);

    for(EP const policy : {EP::WORST_CASE_FOR_INVALID, EP::SIGMOID}) {
        CAPTURE(policy);
        const auto at_constraint = estimateAt(
            std::make_unique<GPolicySphere>(policy, Gem::Geneva::MaxMode::MINIMIZE, true),
            EM::FULL
        );
        CHECK_FALSE(at_constraint->errorEstimate().valid);
        CHECK(at_constraint->errorEstimate().problem.contains("violates a constraint"));
    }
    const auto simple = estimateAt(
        std::make_unique<GPolicySphere>(EP::SIMPLE, Gem::Geneva::MaxMode::MINIMIZE, true),
        EM::FULL
    );
    REQUIRE(simple->errorEstimate().covariance_valid);
    CHECK(std::abs(simple->errorEstimate().parameter_errors[0] - 1.) < 1e-6);
}

/******************************************************************************/

TEST_CASE("The error estimation keeps an error that it has measured", "[oa][errors]") {
    // With the default settings. Guards against an error of 0 and no covariance where the step grows
    // into a region without values after it has measured the curvature.
    for(double const edge : {0.0012, 0.0015, 0.0018, 0.002, 0.003, 0.01}) {
        CAPTURE(edge);
        GMinimumBesideEdge::x_min = 1.;
        GMinimumBesideEdge::x_error = 0.3;
        GMinimumBesideEdge::edge = edge;
        const auto oa =
            estimateAt(std::make_unique<GMinimumBesideEdge>(), OA::ErrorEstimationMode::FULL);
        auto const &e = oa->errorEstimate();
        CHECK(e.problem.empty());
        CHECK(e.covariance_valid);
        CHECK(std::abs(e.parameter_errors[0] - 0.3) < 1e-3);
        CHECK(std::abs(e.parameter_errors[1] - 0.3) < 1e-3);
    }
}

/******************************************************************************/

TEST_CASE(
    "The error estimation beside a bound and an edge does not leave the range",
    "[oa][errors]"
) {
    // The minimum lies 0.0005 below the bound and the values end between the two. Guards against an
    // exception out of optimize(), which took the result of the search before it with it.
    using EM = OA::ErrorEstimationMode;
    for(EM const mode : {EM::FULL, EM::MINOS}) {
        CAPTURE(mode);
        GMinimumBesideEdge::x_min = 4.9995;
        GMinimumBesideEdge::x_error = 0.001;
        GMinimumBesideEdge::edge = 0.00005;
        std::shared_ptr<OA::GErrorEstimation> oa;
        REQUIRE_NOTHROW(oa = estimateAt(std::make_unique<GMinimumBesideEdge>(), mode));
        auto const &e = oa->errorEstimate();
        CHECK(e.problem.empty());
        CHECK(e.covariance_valid);
        CHECK(std::abs(e.parameter_errors[0] - 0.001) < 1e-6);
        CHECK(std::abs(e.parameter_errors[1] - 0.3) < 1e-4);
    }
}

/******************************************************************************/

TEST_CASE("The error estimation at a point without a value says so", "[oa][errors]") {
    // Guards against an exception out of optimize() in place of an estimate that names the reason.
    using EM = OA::ErrorEstimationMode;
    for(EM const mode : {EM::DIAGONAL, EM::FULL, EM::MINOS}) {
        CAPTURE(mode);
        const auto oa = estimateAt(std::make_unique<GWithoutValue>(), mode);
        CHECK_FALSE(oa->errorEstimate().valid);
        CHECK(oa->errorEstimate().problem.contains("no valid value at the point"));
        CHECK(oa->errorEstimate().parameters == std::vector<double>{3., 3.});
        CHECK(oa->errorEstimate().parameter_errors == std::vector<double>{0., 0.});
    }
}

/******************************************************************************/

TEST_CASE(
    "The error estimation reports a maximized objective in the user's sign",
    "[oa][errors][config]"
) {
    // The negated sphere maximized: the estimate is made on its negation (errors 1), f_min is the
    // user's value -27, and the log and the file say that the objective is maximized. A red means
    // a value of the wrong sign without a word.
    namespace Fs = std::filesystem;
    const Fs::path file = Gem::Common::Testing::processScratchPath("geneva-errors-max") / "e.json";
    const auto log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const auto max = estimateAt(
        std::make_unique<GPolicySphere>(
            Gem::Geneva::EvaluationPolicy::SIMPLE,
            Gem::Geneva::MaxMode::MAXIMIZE
        ),
        OA::ErrorEstimationMode::FULL,
        file
    );
    GEM_LOGGER.resetLogTargets();
    const auto &e = max->errorEstimate();
    REQUIRE(e.covariance_valid);
    CHECK(e.maximized);
    CHECK(e.f_min == -27.);
    CHECK(std::abs(e.parameter_errors[0] - 1.) < 1e-6);
    CHECK(log->messagesWith({"maximized: the estimate is made on its negation"}).size() == 1);
    const auto doc = Gem::Common::parseJsonFile(file).as_object();
    CHECK(doc.at("maximized").as_bool());
    CHECK(doc.at("f_min").to_number<double>() == -27.);
    Fs::remove_all(file.parent_path());
}

/******************************************************************************/

TEST_CASE(
    "The result file names the kind of each error and has no correlations without a covariance",
    "[oa][errors][config]"
) {
    // f = (a + b)^2 has a singular Hessian: no covariance, the errors parameter-fixed, said per
    // parameter in the log and the file; the file holds no correlations (an empty matrix, never a
    // NaN or null) and says what its condition number is. A valid covariance makes every error
    // profiled. A red means an error whose kind a reader cannot tell, or a correlation of nothing.
    namespace Fs = std::filesystem;
    const Fs::path file =
        Gem::Common::Testing::processScratchPath("geneva-errors-kinds") / "e.json";
    const auto log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const auto flat = estimateAt(std::make_unique<GFlatSum>(), OA::ErrorEstimationMode::FULL, file);
    GEM_LOGGER.resetLogTargets();
    REQUIRE(flat->errorEstimate().valid);
    CHECK_FALSE(flat->errorEstimate().covariance_valid);
    CHECK(
        log->messagesWith({"(parameter-fixed)", "NOT VALID AS A COVARIANCE", "singular"}).size() ==
        1
    );
    const std::string text = Gem::Common::loadTextDataFromFile(file);
    CHECK_FALSE(text.contains("null"));
    CHECK_FALSE(text.contains("nan"));
    const auto doc = Gem::Common::parseJsonFile(file).as_object();
    CHECK(doc.at("correlations").as_array().empty());
    CHECK(doc.at("covariance").as_array().empty());
    for(const auto &kind : doc.at("error_kinds").as_array()) {
        CHECK(kind.as_string() == "parameter-fixed");
    }
    CHECK(doc.at("problem").as_string().subview().contains("singular"));
    CHECK(doc.at("condition_number_of").as_string().subview().contains("not positive definite"));

    const auto sphere =
        estimateAt(std::make_unique<GErrorSphere>(), OA::ErrorEstimationMode::FULL, file);
    const auto doc2 = Gem::Common::parseJsonFile(file).as_object();
    for(const auto &kind : doc2.at("error_kinds").as_array()) {
        CHECK(kind.as_string() == "profiled");
    }
    CHECK(doc2.at("correlations").as_array().size() == N_SPHERE);
    CHECK(doc2.at("condition_number_of").as_string().subview().contains("eigenvalues"));
    Fs::remove_all(file.parent_path());
}

/******************************************************************************/

TEST_CASE(
    "A result file that cannot be removed or written is warned about and the run goes on",
    "[oa][errors]"
) {
    // The path of the result file is a directory with a file in it: it can be neither removed nor
    // replaced. The run ends normally with its estimate and two warnings. A red means a run that
    // throws away its estimate for a file.
    namespace Fs = std::filesystem;
    const Fs::path dir =
        Gem::Common::Testing::processScratchPath("geneva-errors-blocked") / "e.json";
    Fs::create_directories(dir);
    std::ofstream(dir / "occupied") << "x";
    const auto log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    std::shared_ptr<OA::GErrorEstimation> errors;
    REQUIRE_NOTHROW(
        errors = estimateAt(std::make_unique<GErrorSphere>(), OA::ErrorEstimationMode::FULL, dir)
    );
    GEM_LOGGER.resetLogTargets();
    CHECK(errors->errorEstimate().covariance_valid);
    CHECK(log->messagesWith({"could not remove the result file"}).size() == 1);
    CHECK(log->messagesWith({"could not write its result file"}).size() == 1);
    Fs::remove_all(dir.parent_path());
}

/******************************************************************************/

TEST_CASE(
    "The error estimation does not fold its probes at a bound and marks the parameter",
    "[oa][errors]"
) {
    // The best point at the bound x = 0 of a minimum beyond it: a probe below 0 would be folded back
    // into the range, and its second difference would be the slope, not the curvature -- a tiny
    // error. The estimate measures x one-sided (error 1 with the curvature 2 and UP 1), marks it, and
    // the log says so; MINOS reports the limit on the low side. A red means a tiny error reported at
    // a bound as if valid.
    const auto log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const auto errors =
        estimateAt(std::make_unique<GBoundedMinimum>(), OA::ErrorEstimationMode::MINOS);
    GEM_LOGGER.resetLogTargets();
    const auto &e = errors->errorEstimate();
    REQUIRE(e.covariance_valid);
    REQUIRE(e.at_bound.size() == 2);
    CHECK(e.at_bound[0]);
    CHECK_FALSE(e.at_bound[1]);
    CHECK(std::abs(e.parameter_errors[0] - 1.) < 1e-6);
    CHECK(std::abs(e.parameter_errors[1] - 1.) < 1e-6);
    CHECK(e.minos_low_status[0] == OA::MinosStatus::AT_LIMIT);
    CHECK(e.minos_error_low[0] == 0.);
    CHECK_FALSE(e.minos_valid);
    CHECK(log->messagesWith({"one-sided at a bound", "the limit of the range"}).size() == 1);
}

/******************************************************************************/

TEST_CASE("MINOS names the other parameter that stood at its bound", "[oa][errors]") {
    // Upwards y rests at -0.1, where x^2 - 0.16 x + 0.01 reaches UP 1 at x = 1.0782; downwards y follows
    // and x reaches 1 / 0.6. Guards against an interval that is given without a word on why it is not the
    // symmetric one, in the log and in the result file.
    namespace Fs = std::filesystem;
    const Fs::path file =
        Gem::Common::Testing::processScratchPath("geneva-errors-at-bound") / "errors.json";
    const auto log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const auto errors =
        estimateAt(std::make_unique<GBoundedCorrelated>(), OA::ErrorEstimationMode::MINOS, file);
    GEM_LOGGER.resetLogTargets();
    const auto &e = errors->errorEstimate();
    REQUIRE(e.covariance_valid);
    CHECK(e.minos_high_status[0] == OA::MinosStatus::CROSSED);
    CHECK(std::abs(e.minos_error_high[0] - (0.08 + std::sqrt(0.9964))) < 1e-5);
    CHECK(std::abs(e.minos_error_low[0] - (1. / 0.6)) < 1e-5);
    CHECK(e.minos_high_others_at_bound[0] == std::vector<std::size_t>{1});
    CHECK(e.minos_low_others_at_bound[0].empty());
    CHECK(log->messagesWith({"parameter 0", "(parameter 1 at a bound)"}).size() == 1);
    const auto doc = Gem::Common::parseJsonFile(file).as_object();
    const auto &others = doc.at("minos_high_others_at_bound").as_array();
    REQUIRE(others.size() == 2);
    REQUIRE(others[0].as_array().size() == 1);
    CHECK(others[0].as_array()[0].to_number<int>() == 1);
    CHECK(doc.at("minos_low_others_at_bound").as_array()[0].as_array().empty());
    Fs::remove_all(file.parent_path());
}

/******************************************************************************/

TEST_CASE(
    "MINOS converges on the profiles of a non-parabolic fit and finds their crossings",
    "[oa][errors]"
) {
    // The decay fit after a gradient descent, MINOS with UP 1. The reference profile of each
    // parameter is chi^2 minimised over the other by a golden-section search at each value; its
    // crossings of chi^2_min + UP, found by bisection from the point of the estimate, must be the
    // MINOS bounds within 1e-4 of the error. A red means a profile whose Newton steps reach the
    // accuracy of their differences and are reported as not converged, or a bound that is short.
    auto const errors = errorsOf(OA::ErrorEstimationMode::MINOS);
    auto const cgd = sphereCGD();
    cgd->settings().max_iterations = 2000;
    Gem::Geneva::GOptimizer go;
    go.push_back(std::make_unique<GDecayFit>());
    go.addAlgorithm(cgd);
    go.addAlgorithm(errors);
    go.optimize();
    const auto &e = errors->errorEstimate();
    REQUIRE(e.covariance_valid);
    CHECK_FALSE(e.minimum_not_reached);
    for(std::size_t j = 0; j < 2; ++j) {
        CAPTURE(j);
        CHECK(e.minos_low_status[j] == OA::MinosStatus::CROSSED);
        CHECK(e.minos_high_status[j] == OA::MinosStatus::CROSSED);
    }
    REQUIRE(e.minos_valid);

    const auto profile = [](std::size_t j, double value) {
        const std::size_t k = 1 - j;
        double lo = k == 0 ? 1. : 0.5;
        double hi = k == 0 ? 20. : 6.;
        const auto at = [&](double other) {
            return j == 0 ? decayChi2(value, other) : decayChi2(other, value);
        };
        const double r = (std::sqrt(5.) - 1.) / 2.;
        for(std::size_t it = 0; it < 200; ++it) {
            const double m1 = hi - (r * (hi - lo));
            const double m2 = lo + (r * (hi - lo));
            if(at(m1) < at(m2)) {
                hi = m2;
            }
            else {
                lo = m1;
            }
        }
        return at(0.5 * (lo + hi));
    };
    const double target = e.f_min + 1.;
    for(std::size_t j = 0; j < 2; ++j) {
        CAPTURE(j);
        const double x0 = e.parameters[j];
        const auto crossing = [&](double outside) {
            double inside = x0;
            for(std::size_t it = 0; it < 100; ++it) {
                const double mid = 0.5 * (inside + outside);
                (profile(j, mid) < target ? inside : outside) = mid;
            }
            return 0.5 * (inside + outside);
        };
        const double sigma = e.parameter_errors[j];
        CHECK(std::abs(e.minos_error_low[j] - (x0 - crossing(x0 - (5. * sigma)))) < 1e-4 * sigma);
        CHECK(std::abs(e.minos_error_high[j] - (crossing(x0 + (5. * sigma)) - x0)) < 1e-4 * sigma);
    }
}

/******************************************************************************/

TEST_CASE(
    "The error estimation checks its ellipse and draws contours in the user's units",
    "[oa][errors][ellipse][contour]"
) {
    // The sphere f = sum x_k^2 is quadratic, its errors sqrt(UP) in every direction: each end of an
    // axis of the ellipse check rises by UP, and the contour of each pair at level k is the circle of
    // radius sqrt(k UP + f_min - f_rest) around the profile's minimum (the other parameter re-minimized
    // to 0) -- in the user's units, whatever the normalized coordinate the estimate works in. The
    // result file holds both, field by field. A pair that names a parameter the individuals do not have
    // is refused at the start of the run. A red means a check or a contour in the wrong units, or a
    // result file that differs from errorEstimate().
    namespace Fs = std::filesystem;
    const Fs::path file =
        Gem::Common::Testing::processScratchPath("geneva-errors-contours") / "errors.json";
    Fs::remove_all(file.parent_path());
    auto const errors = errorsOf(OA::ErrorEstimationMode::FULL, 0.5);
    errors->settings().ellipse_check = true;
    errors->settings().contour_pairs = {"0,1", "2,0"};
    errors->settings().contour_levels = {1., 4.};
    errors->settings().contour_points = 8;
    errors->settings().result_file = file;
    REQUIRE(runChain(sphereCGD(), errors));
    const auto &e = errors->errorEstimate();
    REQUIRE(e.covariance_valid);

    REQUIRE(e.ellipse_axes.size() == N_SPHERE);
    CHECK(e.ellipse_from_covariance);
    for(const auto &axis : e.ellipse_axes) {
        double length = 0.;
        for(const double d : axis.displacement) {
            length += d * d;
        }
        CHECK(std::abs(std::sqrt(length) - std::sqrt(0.5)) < 1e-6);
        CHECK(std::abs(axis.rise_low - 1.) < 1e-4);
        CHECK(std::abs(axis.rise_high - 1.) < 1e-4);
    }
    CHECK(e.ellipse_holds);

    REQUIRE(e.contours.size() == 4);
    for(const auto &c : e.contours) {
        CAPTURE(c.first, c.second, c.level);
        REQUIRE(c.status.size() == 9);
        double rest = 0.; // f of the parameters that are not on the contour, re-minimized to 0
        for(std::size_t k = 0; k < N_SPHERE; ++k) {
            if(k != c.first && k != c.second) {
                rest += e.parameters[k] * e.parameters[k];
            }
        }
        for(std::size_t m = 0; m < c.status.size(); ++m) {
            CHECK(c.status[m] == OA::MinosStatus::CROSSED);
            const double r2 =
                (c.first_values[m] * c.first_values[m]) + (c.second_values[m] * c.second_values[m]);
            CHECK(std::abs(r2 - (e.f_min - rest + (c.level * 0.5))) < 1e-6);
        }
    }
    CHECK(e.contours[2].first == 2);
    CHECK(e.contours[2].second == 0);

    const auto doc = Gem::Common::parseJsonFile(file).as_object();
    const auto vector = [](const boost::json::value &v) {
        std::vector<double> out;
        for(const auto &x : v.as_array()) {
            out.push_back(x.to_number<double>());
        }
        return out;
    };
    CHECK(doc.at("ellipse_from_covariance").as_bool() == e.ellipse_from_covariance);
    CHECK(doc.at("ellipse_holds").as_bool() == e.ellipse_holds);
    CHECK(doc.at("ellipse_max_deviation").to_number<double>() == e.ellipse_max_deviation);
    const auto &axes = doc.at("ellipse_axes").as_array();
    REQUIRE(axes.size() == e.ellipse_axes.size());
    for(std::size_t a = 0; a < axes.size(); ++a) {
        const auto &axis = axes[a].as_object();
        CHECK(vector(axis.at("displacement")) == e.ellipse_axes[a].displacement);
        CHECK(axis.at("rise_low").to_number<double>() == e.ellipse_axes[a].rise_low);
        CHECK(axis.at("rise_high").to_number<double>() == e.ellipse_axes[a].rise_high);
        CHECK(axis.at("status_low").as_string() == "MEASURED");
        CHECK(axis.at("status_high").as_string() == "MEASURED");
    }
    const auto &contours = doc.at("contours").as_array();
    REQUIRE(contours.size() == e.contours.size());
    for(std::size_t k = 0; k < contours.size(); ++k) {
        const auto &c = contours[k].as_object();
        CHECK(c.at("first").to_number<std::size_t>() == e.contours[k].first);
        CHECK(c.at("second").to_number<std::size_t>() == e.contours[k].second);
        CHECK(c.at("level").to_number<double>() == e.contours[k].level);
        CHECK(vector(c.at("first_values")) == e.contours[k].first_values);
        CHECK(vector(c.at("second_values")) == e.contours[k].second_values);
        for(const auto &status : c.at("status").as_array()) {
            CHECK(status.as_string() == "CROSSED");
        }
    }
    Fs::remove_all(file.parent_path());

    // Without the options the result holds neither
    auto const plain = errorsOf(OA::ErrorEstimationMode::FULL);
    plain->settings().ellipse_check = false;
    REQUIRE(runChain(sphereCGD(), plain));
    CHECK(plain->errorEstimate().ellipse_axes.empty());
    CHECK(plain->errorEstimate().contours.empty());

    // The sphere has three parameters, 0 to 2
    auto const wrong = errorsOf(OA::ErrorEstimationMode::FULL);
    wrong->settings().contour_pairs = {"0,3"};
    CHECK_THROWS_WITH(
        runChain(sphereCGD(), wrong),
        ContainsSubstring("contour_pairs names the parameters 0 and 3")
    );
}

/******************************************************************************/

namespace {
/** @brief f = x^2 + y^2 + x^4 at the start (0, 0), its minimum: not quadratic within its errors */
class GQuarticBowl final : public Genome::GGenomeT<GQuarticBowl> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GQuarticBowl";

    GQuarticBowl() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-25., 25.}).init(0.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [x, y] = this->parameterValues<double, 2>();
        return {(x * x) + (y * y) + (x * x * x * x)};
    }
};
} /* anonymous namespace */

TEST_CASE("The ellipse check takes no result away", "[oa][errors][ellipse]") {
    // The check, on by default, looks where the estimate itself does not
    using EM = OA::ErrorEstimationMode;
    const auto warnings = [](OA::GErrorEstimation &errors) {
        const auto log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        errors.optimize();
        GEM_LOGGER.resetLogTargets();
        return log->messagesWith({"The ellipse check finds"}).size();
    };
    for(EM const mode : {EM::DIAGONAL, EM::FULL}) {
        // The constraint x0 >= 0 lies within the error of 1, but beyond the probes of the
        // curvature: the errors are those of the sphere, and the check says that they reach where
        // there is no value
        auto const near = errorsOf(mode);
        auto sphere = std::make_unique<GPolicySphere>(
            Gem::Geneva::EvaluationPolicy::WORST_CASE_FOR_INVALID,
            Gem::Geneva::MaxMode::MINIMIZE,
            true
        );
        std::vector<double> x(N_SPHERE, 0.);
        x[0] = 0.5;
        sphere->setParameterValues<double>(x);
        near->push_back(std::move(sphere));
        CHECK(warnings(*near) == 1);
        REQUIRE(near->errorEstimate().valid);
        CHECK(std::abs(near->errorEstimate().parameter_errors[0] - 1.) < 1e-6);
        CHECK_FALSE(near->errorEstimate().ellipse_holds);

        // Errors wider than the ranges: no end can be measured, and there is nothing to warn about
        auto const wide = errorsOf(mode);
        wide->settings().error_definition = 1e4;
        wide->push_back(std::make_unique<GErrorSphere>());
        CHECK(warnings(*wide) == 0);
        CHECK(wide->errorEstimate().valid);
    }
}

/******************************************************************************/

TEST_CASE("The error estimation warns when its ellipse check fails", "[oa][errors][ellipse]") {
    // f = x^2 + y^2 + x^4 is not quadratic within the errors: the check fails, the log says that the
    // HESSE errors are not to be trusted and names MINOS and the contours, and the table says that the
    // model does not hold. A red means a failed check that a command-line user is not told about.
    auto const errors = errorsOf(OA::ErrorEstimationMode::FULL);
    errors->push_back(std::make_unique<GQuarticBowl>());
    const auto log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    errors->optimize();
    GEM_LOGGER.resetLogTargets();
    const auto &e = errors->errorEstimate();
    REQUIRE(e.covariance_valid);
    CHECK_FALSE(e.ellipse_holds);
    CHECK(e.ellipse_max_deviation > 0.5);
    CHECK(log->messagesWith({"THE QUADRATIC MODEL DOES NOT HOLD"}).size() == 1);
    CHECK(
        log->messagesWith(
               {"the HESSE errors are not to be trusted", "MINOS (mode MINOS)", "contours"}
        )
            .size() == 1
    );
}

/******************************************************************************/

namespace {
/** A bowl of a double and a float without bounds, whose value has any scale; it counts infinite points */
class GScaledBowl final : public Genome::GGenomeT<GScaledBowl> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ErrorEstimationTestsScaledBowl";

    GScaledBowl() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Unbounded{.init_range = {-1., 1.}}).init(0.);
        b.add<float>(1, Genome::Unbounded{.init_range = {-1.F, 1.F}}).init(0.F);
        this->setGenome(b.build());
    }

    inline static std::atomic<double> scale{1.};            ///< The factor of the value
    inline static std::atomic<std::size_t> n_not_finite{0}; ///< The points that were not finite

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double sum = 0.;
        for(double const x : this->fpParameterValues()) {
            n_not_finite += std::isfinite(x) ? 0 : 1;
            sum += scale * x * x;
        }
        return {sum};
    }
};
} // namespace

TEST_CASE(
    "The error estimation stays within the numbers at any scale of the value",
    "[oa][errors]"
) {
    auto const errors = errorsOf(OA::ErrorEstimationMode::MINOS, 2e-6);
    errors->settings().ellipse_check = true;
    errors->settings().contour_pairs = {"0,1"};
    GScaledBowl::n_not_finite = 0;
    SECTION("a curvature so small that an error leaves the type of its parameter") {
        // The end of an axis of the error ellipsoid was evaluated at infinity
        GScaledBowl::scale = 1e-310;
        errors->push_back(std::make_unique<GScaledBowl>());
        CHECK_NOTHROW(errors->optimize());
    }
    SECTION("a curvature so large that the covariance cannot be inverted") {
        // The profiles read an inverse that was not there; now they say that they found nothing
        GScaledBowl::scale = 1e300;
        errors->push_back(std::make_unique<GScaledBowl>());
        CHECK_NOTHROW(errors->optimize());
        auto const &e = errors->errorEstimate();
        REQUIRE(e.covariance_valid);
        CHECK_FALSE(e.minos_valid);
        for(auto const status : e.minos_high_status) {
            CHECK(status == OA::MinosStatus::NOT_CONVERGED);
        }
    }
    CHECK(GScaledBowl::n_not_finite == 0);
    CHECK_FALSE(errors->earlyEnd().has_value());
}
