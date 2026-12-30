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
 * Tests of the halt of an algorithm's run: every built-in criterion gives a Halt with its name, its kind and its
 * text, a chain keeps one for each algorithm, and a run resumed from a checkpoint has one of its own. A stop
 * request holds for the whole process, so its case is in GFailedEvaluationExerciser.cpp.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "common/GHmsDuration.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Catch::Matchers::ContainsSubstring;
using OA::HaltAction;
using OA::HaltKind;

namespace {

/** The squares of two doubles in [-5, 5), or the same value everywhere */
template <bool IS_FLAT>
class GHaltProblemT : public Genome::GGenomeT<GHaltProblemT<IS_FLAT>> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = IS_FLAT ? "HaltTestsPlain" : "HaltTestsSphere";

    GHaltProblemT() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(3.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->template parameterValues<double>();
        return {IS_FLAT ? 1. : (x[0] * x[0]) + (x[1] * x[1])};
    }
};
using GSphere = GHaltProblemT<false>;
using GPlain = GHaltProblemT<true>;

/** Notes whether an algorithm had a halt while its run went on */
class GHaltWatcher final
  : public Gem::Common::GReflectiveInterfaceT<GHaltWatcher, OA::GMonitorBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "HaltTestsWatcher";

    int n_with = 0;    ///< The calls during the run that found a halt
    int n_without = 0; ///< Those that found none

private:
    void observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &alg) override {
        if(when != Gem::Geneva::InfoMode::END) {
            ++(alg.lastHalt() ? n_with : n_without);
        }
    }
};

/** @brief An algorithm without a limit but on iterations @param iterations It (0: none) */
template <typename algorithm_type>
std::shared_ptr<algorithm_type> quiet(std::uint32_t iterations) {
    auto alg = std::make_shared<algorithm_type>();
    alg->settings().max_iterations = iterations;
    alg->settings().max_stall_iterations = 0;
    alg->settings().report_interval = 0;
    alg->settings().emit_termination_reason = false;
    return alg;
}

/** @brief The name of a halt, empty if there is none @param halt It @return The name */
std::string nameOf(std::optional<OA::Halt> const &halt) {
    return halt ? halt->name : "";
}

/** @brief The halt of a run from one start @param alg The algorithm @param start The problem @return It */
OA::Halt haltOf(OA::GOptimizationAlgorithmBase &alg, Genome::GGenome const &start = GSphere()) {
    alg.push_back(start.clone());
    alg.optimize();
    OA::Halt const halt = alg.lastHalt().value_or(OA::Halt{});
    CHECK_FALSE(halt.name.empty());
    CHECK_FALSE(halt.why().empty());
    return halt;
}
} // namespace

/******************************************************************************/

TEST_CASE("every limit of the settings gives a halt with its name", "[oa][halt]") {
    // Guards against a criterion that ends a run without saying so, or that is taken for another one
    auto const check = [](OA::Halt const &halt, std::string const &name, HaltKind kind) {
        CHECK(halt.name == name);
        CHECK(halt.kind == kind);
        CHECK(halt.action == HaltAction::END_ALGORITHM);
    };
    SECTION("iterations") {
        auto const halt = haltOf(*quiet<OA::GSepCmaEvolutionStrategy>(3));
        check(halt, "max_iterations", HaltKind::LIMIT);
        CHECK_THAT(halt.why(), ContainsSubstring("3"));
    }
    SECTION("evaluations") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->settings().max_evaluations = 20;
        auto const halt = haltOf(*alg);
        check(halt, "max_evaluations", HaltKind::LIMIT);
        CHECK_THAT(halt.why(), ContainsSubstring("the limit of 20 evaluations"));
    }
    SECTION("stalls") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->settings().max_stall_iterations = 4;
        check(haltOf(*alg, GPlain()), "max_stall_iterations", HaltKind::STANDSTILL);
    }
    SECTION("duration") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::seconds(1)};
        check(haltOf(*alg), "max_duration", HaltKind::LIMIT);
    }
    SECTION("quality") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->settings().quality_threshold = 1.;
        check(haltOf(*alg), "quality_threshold", HaltKind::GOAL_REACHED);
    }
    SECTION("termination file") {
        Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt");
        auto const file = scratch.path() / "stop";
        Gem::Common::touchTime(file);
        // As if it were modified after the start of the run
        std::filesystem::last_write_time(
            file,
            std::filesystem::file_time_type::clock::now() + std::chrono::hours(1)
        );
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(0);
        alg->settings().termination_file = file;
        auto const halt = haltOf(*alg);
        check(halt, "termination_file", HaltKind::STOPPED);
        CHECK_THAT(halt.why(), ContainsSubstring(file.string()));

        // It also ends the wait for a submission of an algorithm that needs every value
        auto const cgd = quiet<OA::GConjugateGradientDescent>(0);
        cgd->settings().termination_file = file;
        check(haltOf(*cgd), "termination_file", HaltKind::STOPPED);
    }
}

/******************************************************************************/

TEST_CASE("an algorithm with a criterion of its own gives its halt", "[oa][halt]") {
    SECTION("gradient descent on a plain has no descent") {
        auto const halt = haltOf(*quiet<OA::GConjugateGradientDescent>(0), GPlain());
        CHECK(halt.name == "no_descent");
        CHECK(halt.kind == HaltKind::STANDSTILL);
    }
    SECTION("CMA-ES has converged") {
        auto const halt = haltOf(*quiet<OA::GCmaEvolutionStrategy>(0));
        CHECK(halt.name == "tol_x");
        CHECK(halt.kind == HaltKind::STANDSTILL);
    }
    SECTION("a scan is complete") {
        auto const scan = quiet<OA::GParameterScan>(0);
        scan->settings().parameter_options = "s(20)";
        auto const halt = haltOf(*scan);
        CHECK(halt.name == "scan_complete");
        CHECK(halt.kind == HaltKind::WORK_DONE);
    }
    SECTION("the errors have been estimated") {
        auto const errors = quiet<OA::GErrorEstimation>(0);
        errors->settings().result_file.reset();
        auto const halt = haltOf(*errors);
        CHECK(halt.name == "errors_estimated");
        CHECK(halt.kind == HaltKind::WORK_DONE);
    }
}

/******************************************************************************/

TEST_CASE("the halt belongs to the last run and to its end", "[oa][halt]") {
    SECTION("there is none before a run and while one goes on") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(2);
        alg->settings().report_interval = 1;
        auto const watcher = std::make_shared<GHaltWatcher>();
        alg->registerMonitor(watcher);
        CHECK_FALSE(alg->lastHalt().has_value());
        for(int run = 0; run < 2; ++run) { // the second one forgets the halt of the first
            haltOf(*alg);
            alg->resetToOptimizationStart();
        }
        CHECK(watcher->n_with == 0);
        CHECK(watcher->n_without > 0);
    }
    SECTION("of several criteria the first in their order counts") {
        auto const alg = quiet<OA::GSepCmaEvolutionStrategy>(1);
        alg->settings().quality_threshold = 1000.;
        CHECK(haltOf(*alg).name == "max_iterations");
    }
    SECTION("a checkpoint does not hold it") {
        Gem::Common::Testing::GScratchDirectory const scratch("geneva-halt-resume");
        auto const first = quiet<OA::GSepCmaEvolutionStrategy>(5);
        first->settings().checkpoint_interval = 1000;
        first->settings().checkpoint_directory = scratch.path();
        haltOf(*first);
        std::filesystem::path checkpoint;
        for(auto const &entry : std::filesystem::directory_iterator(scratch.path())) {
            if(entry.path().filename().string().contains("-final-")) {
                checkpoint = entry.path();
            }
        }
        REQUIRE_FALSE(checkpoint.empty());

        auto const resumed = quiet<OA::GSepCmaEvolutionStrategy>(5);
        resumed->loadCheckpoint(checkpoint);
        CHECK_FALSE(resumed->lastHalt().has_value());
        resumed->optimize(resumed->iteration() + 1); // it ends at once, by the same limit
        CHECK(nameOf(resumed->lastHalt()) == "max_iterations");
    }
}

/******************************************************************************/

TEST_CASE("every algorithm of a chain keeps its halt", "[oa][goptimizer][halt]") {
    // A quality threshold that is reached ends its algorithm only: the chain goes on with the next one
    Gem::Geneva::GOptimizer go;
    CHECK_THROWS(go.lastHalt()); // no run yet
    auto const quality = quiet<OA::GSepCmaEvolutionStrategy>(0);
    quality->settings().quality_threshold = 1.;
    auto const simplex = quiet<OA::GNelderMead>(7);
    auto const errors = quiet<OA::GErrorEstimation>(0);
    errors->settings().result_file.reset();
    go.addAlgorithm(quality);
    go.addAlgorithm(simplex);
    go.addAlgorithm(errors);
    go.push_back(std::make_unique<GSphere>());
    go.optimize();

    CHECK(nameOf(quality->lastHalt()) == "quality_threshold");
    CHECK(nameOf(simplex->lastHalt()) == "max_iterations");
    CHECK(simplex->iteration() == 7);
    CHECK(nameOf(go.lastHalt()) == "errors_estimated");
}
