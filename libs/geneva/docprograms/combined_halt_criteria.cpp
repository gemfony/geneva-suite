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
 * A documentation program for the manual's section on halt criteria: a program asks for the reason
 * by which an algorithm ends itself. The CMA evolution strategy ends when its search has converged.
 * If the value is good, the whole run is over; if not, it is a local minimum, and the next
 * algorithm of the chain goes on. Two limits hold for the whole run. The test checks that the
 * second algorithm ran in just one of the two cases.
 */

#include <chrono>
#include <cstddef>
#include <format>
#include <iostream>
#include <memory>
#include <string_view>
#include <vector>

#include "common/GHmsDuration.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GHalt.hpp"
#include "geneva/oa/GHaltCriteria.hpp"

using namespace Gem::Geneva;

namespace {

/**
 * The Rosenbrock function of five parameters: the minimum 0 at (1, ..., 1), and a local one of 3.93
 * near (-1, 1, ..., 1)
 */
class GTwoValleys final : public Genome::GGenomeT<GTwoValleys> {
public:
    static constexpr bool genome_only = true; // the genome is all the state there is
    static constexpr std::string_view class_name = "GTwoValleys";

    GTwoValleys() {
        Genome::GGenomeBuilder builder;
        builder.add<double>(5, Genome::Bounds{.lower = -5., .upper = 5.}).init(-3.);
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
    auto const search = std::make_shared<OA::GCmaEvolutionStrategy>();
    auto const second = std::make_shared<OA::GEvolutionaryAlgorithm>();
    second->settings().max_iterations = 50;
    search->settings().report_interval = second->settings().report_interval = 0;
    GOptimizer go;
    go.addAlgorithm(search);
    go.addAlgorithm(second);
    go.push_back(std::make_unique<GTwoValleys>());

    //! [combined-halt-criteria]
    // Converged is the search's own reason to end, after which the next algorithm goes on.
    // Together with a good value it ends the whole run
    go.registerHaltCriterion(
        OA::allOf(
            {std::make_shared<OA::GCmaEvolutionStrategy::GTolX>(),
             std::make_shared<OA::GQualityCriterion>(1e-10)},
            OA::HaltAction::END_RUN
        )
    );
    // Limits of the whole run, as --max_run_evaluations and --max_run_duration set them
    go.setMaxRunEvaluations(100'000);
    go.setMaxRunDuration(Gem::Common::GHmsDuration{std::chrono::minutes(10)});
    //! [combined-halt-criteria]

    auto const best = go.optimize().getBestGlobalIndividual<GTwoValleys>();
    for(auto const &algorithm : go.getRegisteredAlgorithms()) {
        auto const &halt = algorithm->lastHalt();
        std::cout << algorithm->algorithmMnemonic() << ": "
                  << (halt ? halt->name + ", because " + halt->why() : "did not run") << '\n';
    }
    std::cout << "Best value of the run: " << std::format("{:.3g}", best->rawFitness(0)) << '\n';

    auto const halt = search->lastHalt().value_or(OA::Halt{});
    bool const is_good = halt.name == "all_of(tol_x, quality_threshold)";
    return (not is_good or search->bestGlobalFitness().raw <= 1e-10) and
                   is_good != second->lastHalt().has_value()
             ? 0
             : 1;
}
