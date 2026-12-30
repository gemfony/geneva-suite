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
 * A documentation program for the manual's section on halt criteria: two criteria of a program's own. One gives
 * the whole run a budget of evaluations, the other ends the coarse search as soon as it stands still at a good
 * value, so that a fine search goes on from there. Afterwards the program reads why each algorithm of the chain
 * ended. Its test checks that both criteria did their work and that the result is the best of the run.
 */

#include <cstddef>
#include <cstdint>
#include <format>
#include <iostream>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "common/GCommonEnums.hpp" // enumName()
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GHalt.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"

using namespace Gem::Geneva;

namespace {

/** The Rosenbrock function of four parameters: a bent valley with the minimum 0 at (1, 1, 1, 1) */
class GValley final : public Genome::GGenomeT<GValley> {
public:
    static constexpr bool genome_only = true; // the genome is all the state there is
    static constexpr std::string_view class_name = "GValley";

    GValley() {
        Genome::GGenomeBuilder builder;
        builder.add<double>(4, Genome::Bounds{.lower = -5., .upper = 5.}).init(-3.);
        this->setGenome(builder.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        double sum = 0.;
        for(std::size_t i = 0; i + 1 < x.size(); ++i) {
            double const off = x[i + 1] - (x[i] * x[i]);
            sum += (100. * off * off) + ((1. - x[i]) * (1. - x[i]));
        }
        return {sum};
    }
};

} // anonymous namespace

/******************************************************************************/
int main() {
    // A coarse search, a fine one and a third, each without a limit of its own
    auto const coarse = std::make_shared<OA::GEvolutionaryAlgorithm>();
    auto const fine = std::make_shared<OA::GSepCmaEvolutionStrategy>();
    auto const third = std::make_shared<OA::GNelderMead>();
    GOptimizer go;
    for(std::shared_ptr<OA::GOptimizationAlgorithmBase> const &algorithm :
        std::vector<std::shared_ptr<OA::GOptimizationAlgorithmBase>>{coarse, fine, third}) {
        algorithm->settings().max_iterations = 0;
        algorithm->settings().max_stall_iterations = 0;
        algorithm->settings().report_interval = 0;
        go.addAlgorithm(algorithm);
    }
    go.push_back(std::make_unique<GValley>());

    //! [own-halt-criteria-run]
    // For the whole run: registered with GOptimizer, asked in every algorithm of the chain
    std::uint64_t const budget = 20'000;
    go.registerHaltCriterion([budget](OA::HaltContext const &now) -> std::optional<OA::Halt> {
        if(now.run.evaluations < budget) {
            return std::nullopt; // not reached: go on
        }
        return OA::Halt{
            .action = OA::HaltAction::END_RUN, // no further algorithm
            .kind = OA::HaltKind::LIMIT,
            .name = "run_budget",
            .reason = std::format(
                "the run has used {} evaluations of its budget of {}.",
                now.run.evaluations,
                budget
            )
        };
    });
    //! [own-halt-criteria-run]

    //! [own-halt-criteria-algorithm]
    // For one algorithm: registered with it
    coarse->registerHaltCriterion([](OA::HaltContext const &now) -> std::optional<OA::Halt> {
        auto const stalls = now.algorithm.stallCounter();
        if(stalls < 5 or now.run.best.raw >= 50.) {
            return std::nullopt;
        }
        return OA::Halt{
            .action = OA::HaltAction::END_ALGORITHM, // the next algorithm goes on
            .kind = OA::HaltKind::STANDSTILL,
            .name = "good_enough_for_fine_search",
            .reason = std::format(
                "the best value is {:.3g} and has not improved for {} iterations.",
                now.run.best.raw,
                stalls
            )
        };
    });
    //! [own-halt-criteria-algorithm]

    //! [own-halt-criteria-reasons]
    auto const best = go.optimize().getBestGlobalIndividual<GValley>();
    for(auto const &algorithm : go.getRegisteredAlgorithms()) {
        std::cout << algorithm->algorithmMnemonic() << ": ";
        if(auto const &halt = algorithm->lastHalt()) {
            std::cout << halt->name << " (" << Gem::Common::enumName(halt->kind) << ", "
                      << Gem::Common::enumName(halt->action) << ") after "
                      << algorithm->nEvaluations() << " evaluations: " << halt->why() << '\n';
        }
        else {
            std::cout << "did not run\n";
        }
    }
    if(auto const &halt = go.lastHalt()) { // that of the last algorithm that ran
        std::cout << "The run ended by " << halt->name << '\n';
    }
    std::cout << "Best value of the run: " << std::format("{:.3g}", best->rawFitness(0)) << '\n';
    //! [own-halt-criteria-reasons]

    auto const ended_by = [](auto const &algorithm, std::string_view name) {
        return algorithm->lastHalt() and algorithm->lastHalt()->name == name;
    };
    return ended_by(coarse, "good_enough_for_fine_search") and ended_by(fine, "run_budget") and
                   not third->lastHalt() and best->rawFitness(0) < 50.
             ? 0
             : 1;
}
