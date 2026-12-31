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
 * A documentation program for the manual's section on halt criteria. A class of the program's own
 * gives the whole run a budget of evaluations; two ready-made criteria, combined with allOf(), end
 * the coarse search as soon as it stands still at a good value, so that a fine search goes on from
 * there. Afterwards the program reads why each algorithm of the chain ended, and asks whether the
 * budget ended the run. Its test checks that both criteria did their work and that the result is
 * the best of the run.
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
#include "geneva/oa/GHaltCriteria.hpp"
#include "geneva/oa/GHaltCriterion.hpp"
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

/******************************************************************************/
//! [own-halt-criteria-class]
/** A budget of evaluations for the whole run */
class GRunBudget final : public OA::GHaltCriterion {
public:
    explicit GRunBudget(std::uint64_t evaluations)
      : GHaltCriterion("run_budget", OA::HaltKind::LIMIT)
      , evaluations_(evaluations) {
    }

private:
    /** @brief Asked after every iteration */
    [[nodiscard]] std::optional<OA::Halt> check_(OA::HaltContext const &now) override {
        if(now.run.evaluations < evaluations_) {
            return std::nullopt; // not reached: go on
        }
        return endRun( // no further algorithm; endAlgorithm() would hand over to the next one
            std::format("{} of {} evaluations are used", now.run.evaluations, evaluations_)
        );
    }
    /** @brief A copy, for a copy of an algorithm */
    [[nodiscard]] std::unique_ptr<GHaltCriterion> clone_() const override {
        return std::make_unique<GRunBudget>(*this);
    }

    std::uint64_t evaluations_;
};
//! [own-halt-criteria-class]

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

    //! [own-halt-criteria-register]
    // For the whole run: registered with GOptimizer, asked in every algorithm of the chain
    go.registerHaltCriterion(std::make_shared<GRunBudget>(20'000));

    // For one algorithm: registered with it. It hands over to the next one when nothing better was
    // found for 2 iterations and the best value of the run is 50 or below
    coarse->registerHaltCriterion(
        OA::allOf(
            {std::make_shared<OA::GStallCriterion>(2),
             std::make_shared<OA::GQualityCriterion>(50.)},
            OA::HaltAction::END_ALGORITHM
        )
    );
    //! [own-halt-criteria-register]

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
            std::cout << (algorithm->earlyEnd() ? "ended early" : "did not run") << '\n';
        }
    }
    std::cout << "Best value of the run: " << std::format("{:.3g}", best->rawFitness(0)) << '\n';
    //! [own-halt-criteria-reasons]

    //! [own-halt-criteria-type]
    // The type says which criterion it was: here, whether the budget ended the run
    auto const halt = go.lastHalt().value_or(OA::Halt{}); // that of the last algorithm that ran
    bool const is_used_up = dynamic_cast<GRunBudget const *>(halt.criterion.get()) != nullptr;
    std::cout << "The budget is " << (is_used_up ? "used up" : "not used up") << '\n';
    //! [own-halt-criteria-type]

    if(not is_used_up or third->lastHalt()) {
        return 1;
    }
    // How far a search gets is chance: 75 tells the test to run the program again
    auto const &handed_over = coarse->lastHalt();
    return handed_over and
                   handed_over->name == "all_of(max_stall_iterations, quality_threshold)" and
                   best->rawFitness(0) < 50.
             ? 0
             : 75;
}
