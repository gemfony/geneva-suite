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

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/json/parse.hpp>

#include "common/GJsonIO.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/GFaultInjector.hpp"
#include "geneva/GOptimizer.hpp"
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
    go.push_back(std::make_shared<GErrorSphere>());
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
            CHECK(std::abs(e.minos_low[j] - (reach + e.parameters[j])) < 1e-6);
            CHECK(std::abs(e.minos_high[j] - (reach - e.parameters[j])) < 1e-6);
        }
    }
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
    // One unevaluated start individual and n = 3 parameters: 1 + 2n evaluations for the diagonal,
    // 2n(n-1) more for the full Hessian, which the iteration announces exactly. A limit one below
    // leaves no room for the one iteration; MINOS, whose profiles are not bounded, refuses a limit.
    // Above max_full_dimension FULL computes the diagonal only. A red means that the count or the
    // announcement is wrong.
    using EM = OA::ErrorEstimationMode;
    const auto run = [](EM mode, std::uint64_t limit, std::size_t max_full_dimension = 64) {
        auto errors = errorsOf(mode);
        errors->settings().max_evaluations = limit;
        errors->settings().max_full_dimension = max_full_dimension;
        errors->push_back(std::make_unique<GErrorSphere>());
        errors->optimize();
        return errors;
    };
    const auto diagonal = run(EM::DIAGONAL, 7);
    CHECK(diagonal->nEvaluations() == 7);
    CHECK(diagonal->errorEstimate().n_evaluations == 6);
    CHECK(diagonal->iteration() == 1);

    const auto full = run(EM::FULL, 19);
    CHECK(full->nEvaluations() == 19);
    CHECK(full->errorEstimate().n_evaluations == 18);
    CHECK(full->errorEstimate().covariance_valid);

    CHECK_THROWS_WITH(run(EM::FULL, 18), ContainsSubstring("leaves no room"));
    CHECK_THROWS_WITH(
        run(EM::MINOS, 1000),
        ContainsSubstring("does not support the limit max_evaluations")
    );

    const auto above = run(EM::FULL, 7, 2);
    CHECK(above->nEvaluations() == 7);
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
    CHECK(vector("minos_low") == e.minos_low);
    CHECK(vector("minos_high") == e.minos_high);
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
