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
#include <cmath>
#include <cstddef>
#include <format>
#include <iostream>
#include <memory>
#include <random>
#include <string_view>
#include <vector>

// Geneva header files go here
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GErrorEstimation.hpp"

using namespace Gem::Geneva;

namespace {

/// The parameters the data are drawn with: the amplitude and the lifetime of the decay
constexpr double TRUE_AMPLITUDE = 10.;
constexpr double TRUE_TAU = 3.;
/// The error of every measured point
constexpr double POINT_ERROR = 0.3;

/**
 * @brief Twenty measurements of an exponential decay A exp(-t / tau) at t = 0.5, 1, ..., 10, each with
 * the error POINT_ERROR, drawn once with a fixed seed
 * @return The times and the measured values
 */
const std::vector<std::pair<double, double>> &measurements() {
    static const std::vector<std::pair<double, double>> POINTS = [] {
        // A fixed seed: the same measurements in every run, so that the fit is the same
        std::mt19937 engine(2026); // NOLINT(bugprone-random-generator-seed)
        std::normal_distribution<double> noise(0., POINT_ERROR);
        std::vector<std::pair<double, double>> v;
        for(std::size_t i = 1; i <= 20; ++i) {
            const double t = 0.5 * static_cast<double>(i);
            v.emplace_back(t, (TRUE_AMPLITUDE * std::exp(-t / TRUE_TAU)) + noise(engine));
        }
        return v;
    }();
    return POINTS;
}

/**
 * A fit of the decay to the measurements: its fitness is chi^2, the sum of the squared deviations in
 * units of the point errors, of the amplitude in [0.5, 30) and the lifetime in [0.5, 10)
 */
class GDecayFit final : public Genome::GGenomeT<GDecayFit> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GDecayFit";

    GDecayFit() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{.lower = 0.5, .upper = 30.}).init(5.);
        b.add<double>(1, Genome::Bounds{.lower = 0.5, .upper = 10.}).init(1.);
        this->setGenome(b.build());
    }

protected:
    /** @brief chi^2 of the decay @return It */
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [amplitude, tau] = this->parameterValues<double, 2>();
        double chi2 = 0.;
        for(const auto &[t, y] : measurements()) {
            const double r = (y - (amplitude * std::exp(-t / tau))) / POINT_ERROR;
            chi2 += r * r;
        }
        return {chi2};
    }
};

} /* anonymous namespace */

/**
 * The optimization, on the process that submits the work: an evolutionary algorithm searches, a
 * conjugate gradient descent refines, and the error estimation gives the errors of the fitted
 * parameters at the best individual. The result is read from the error estimation after the run.
 *
 * @param go The GOptimizer of the run
 * @return The exit code: 0 if the estimate was made and covers the true parameters
 */
int optimize(GOptimizer &go) {
    go.push_back(std::make_unique<GDecayFit>());

    //! [errors-chain#1]
    // A chain that ends in the error estimate (-a ea,cgd,errors on the command line). The error
    // definition stays at its default, 1, as the fitness is a chi^2
    go.addAlgorithm("ea");
    go.addAlgorithm("cgd");
    go.addAlgorithm("errors");
    //! [errors-chain#1]

    go.optimize();

    //! [errors-chain#2]
    // The algorithms of the chain stay with GOptimizer after the run: the estimate is read from the
    // error estimation, in the user's units
    for(const auto &algorithm : go.getRegisteredAlgorithms()) {
        const auto errors = std::dynamic_pointer_cast<OA::GErrorEstimation>(algorithm);
        if(not errors) {
            continue;
        }
        const OA::GHesseErrorResult &e = errors->errorEstimate();
        if(not e.covariance_valid) {
            std::cout << "No covariance could be estimated\n";
            return 75; // the search ended too early this time: another run may get there
        }
        if(e.minimum_not_reached) {
            // The errors are those of a point beside the minimum: run the minimizer again from
            // e.better_point and estimate there
            std::cout << "The best individual is not the minimum\n";
            return 75;
        }
        const double rho = e.covariance[0][1] / (e.parameter_errors[0] * e.parameter_errors[1]);
        std::cout << std::format(
            "A   = {:.4f} +/- {:.4f}\ntau = {:.4f} +/- {:.4f}\ncorrelation {:.3f}, chi^2 {:.2f}\n",
            e.parameters[0],
            e.parameter_errors[0],
            e.parameters[1],
            e.parameter_errors[1],
            rho,
            e.f_min
        );
        //! [errors-chain#2]
        // The data were drawn with the true parameters: a fit that is right lies within a few errors
        const bool covers =
            std::abs(e.parameters[0] - TRUE_AMPLITUDE) < 4. * e.parameter_errors[0] &&
            std::abs(e.parameters[1] - TRUE_TAU) < 4. * e.parameter_errors[1];
        std::cout
            << (covers ? "The fit covers the true parameters\n"
                       : "The fit misses the true parameters\n");
        return covers ? 0 : 75;
    }
    std::cout << "The chain has no error estimation (-a replaced it?)\n";
    return 1;
}

/******************************************************************************/

/********************************************************************************
 * This example fits a model to measured data and asks for the errors of its parameters: the chain of
 * algorithms ends in the error estimation ("errors"), which searches nothing but measures the
 * curvature of chi^2 around the best fit -- the MINUIT-style HESSE errors and the correlation.
 ********************************************************************************/
int main(int argc, char **argv) {
    return runOptimization(argc, argv, {.optimize = [&](GOptimizer &go) { return optimize(go); }});
}
