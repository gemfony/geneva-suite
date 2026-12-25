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
 * @file
 * @brief What GOptimizer and an algorithm do with the objects a program hands them -- algorithms,
 * monitors, start individuals -- during a run, after it and when it breaks off.
 */

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "common/GExceptions.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE

using Gem::Geneva::GOptimizer;
namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace {

/** Doubles in [-5, 5), 3.0 at the start; the sum of their squares, or what the test sets */
class GChainPoint : public Genome::GGenomeT<GChainPoint> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "OptimizerChainTestsPoint";
    using function_type = std::function<double(std::vector<double> const &)>;

    explicit GChainPoint(std::size_t n = 2, double bound = 5.) {
        Genome::GGenomeBuilder b;
        b.add<double>(n, Genome::Bounds{-bound, bound}).init(3.0);
        this->setGenome(b.build());
    }
    /** @brief Sets what evaluate() returns @param f The function (empty: the sum of the squares) */
    static void setFunction(function_type f) {
        function_ = std::move(f);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        if(function_) {
            return {function_(x)};
        }
        double s = 0.;
        for(double const v : x) {
            s += v * v;
        }
        return {s};
    }

private:
    inline static function_type function_;
};

/** Counts its calls by stage */
class GStageCounter final
  : public Gem::Common::GReflectiveInterfaceT<GStageCounter, OA::GMonitorBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "OptimizerChainTestsStageCounter";

    int n_init = 0;      ///< The calls at INIT
    int n_iteration = 0; ///< The calls at ITERATION
    int n_end = 0;       ///< The calls at END

private:
    void observe_(
        Gem::Geneva::InfoMode when,
        OA::GOptimizationAlgorithmBase const & /*algorithm*/
    ) override {
        switch(when) {
        case Gem::Geneva::InfoMode::INIT:
            ++n_init;
            break;
        case Gem::Geneva::InfoMode::ITERATION:
            ++n_iteration;
            break;
        case Gem::Geneva::InfoMode::END:
            ++n_end;
            break;
        }
    }
};

/** @brief An EA of eight individuals @param iterations How many iterations it runs @return It */
std::shared_ptr<OA::GEvolutionaryAlgorithm> smallEA(std::uint32_t iterations) {
    auto ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 8;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = iterations;
    ea->settings().max_stall_iterations = 0;
    ea->settings().emit_termination_reason = false;
    return ea;
}

} // namespace

GEM_REGISTER_ARCHIVABLE(GStageCounter) // NOLINT

/******************************************************************************/
TEST_CASE("a halt within an iteration leaves an algorithm its monitors", "[oa][goptimizer][halt]") {
    // A scan that writes checkpoints goes back to the state before the iteration that a halt breaks
    // off. Guards against clones in place of the registered monitors, which then never see the end of
    // the run, and against a start iteration that is forgotten.
    namespace Fs = std::filesystem;
    using namespace std::chrono_literals;
    constexpr std::uint32_t FIRST = 7;
    auto const directory = Gem::Common::Testing::scratchPath("geneva-halt-monitors");
    std::int32_t const checkpoint_interval = GENERATE(0, 1000);
    CAPTURE(checkpoint_interval);

    // The first iteration is evaluated at once, the first evaluations of the second end beyond
    // max_duration; the population is larger than any number of threads, so that some do not begin
    constexpr std::size_t N = 1000;
    std::atomic<std::size_t> n_evaluated{0};
    auto const until = std::chrono::steady_clock::now() + 1200ms;
    GChainPoint::setFunction([&n_evaluated, until](std::vector<double> const &x) {
        if(++n_evaluated > N) {
            std::this_thread::sleep_until(until);
        }
        return x[0];
    });
    OA::GParameterScan scan;
    scan.settings().parameter_options = "s(100000)";
    scan.settings().population_size = N;
    scan.settings().max_duration = Gem::Common::GHmsDuration{600ms};
    scan.settings().checkpoint_interval = checkpoint_interval;
    scan.settings().checkpoint_directory = directory;
    scan.settings().emit_termination_reason = false;
    auto const counter = std::make_shared<GStageCounter>();
    scan.registerMonitor(counter);
    scan.push_back(std::make_unique<GChainPoint>());
    scan.optimize(FIRST);
    std::this_thread::sleep_until(until + 100ms); // the evaluations given up have ended
    GChainPoint::setFunction({});
    Fs::remove_all(directory);

    REQUIRE(scan.haltedWithinIteration().has_value());
    CHECK(counter->n_init == 1);
    CHECK(counter->n_iteration == 1);
    CHECK(counter->n_end == 1);
    CHECK(scan.iteration() == FIRST + 1);
    CHECK(scan.startIteration() == FIRST);
}

/******************************************************************************/
TEST_CASE("GOptimizer takes only its own monitors from an algorithm", "[oa][goptimizer]") {
    // Guards against a program's monitor of an algorithm that is silent in the second run with it
    auto const ea = smallEA(3);
    auto const of_the_algorithm = std::make_shared<GStageCounter>();
    ea->registerMonitor(of_the_algorithm);
    for(int run = 1; run <= 2; ++run) {
        CAPTURE(run);
        GOptimizer go;
        auto const of_the_run = std::make_shared<GStageCounter>();
        go.registerMonitor(of_the_run);
        go.addAlgorithm(ea);
        go.push_back(std::make_unique<GChainPoint>());
        go.optimize();
        CHECK(of_the_algorithm->n_iteration == 3 * run);
        CHECK(of_the_algorithm->n_end == run);
        CHECK(of_the_run->n_iteration == 3); // not called by the run after it
    }
}

/******************************************************************************/
TEST_CASE("GOptimizer runs again after a run that threw", "[oa][goptimizer]") {
    // Guards against individuals left in the algorithm, which the next run refused with a text
    // about an algorithm's scratch
    auto const ea = smallEA(3);
    ea->settings().on_unresolved = OA::OnUnresolved::END_RUN;
    auto const counter = std::make_shared<GStageCounter>();
    GOptimizer go;
    go.registerMonitor(counter);
    go.addAlgorithm(ea);
    go.push_back(std::make_unique<GChainPoint>());
    GChainPoint::setFunction([](std::vector<double> const &) -> double {
        throw Gem::Common::GException(Gem::Common::GErrorStreamer() << "no value" << '\n');
    });
    CHECK_THROWS(go.optimize());
    GChainPoint::setFunction({});
    CHECK(ea->empty());
    CHECK_FALSE(ea->hasMonitors());

    counter->n_iteration = 0;
    REQUIRE_NOTHROW(go.optimize());
    CHECK(counter->n_iteration == 3); // registered once, not once per run
    CHECK(go.getBestGlobalIndividual<GChainPoint>()->rawFitness(0) <= 18.);
}

/******************************************************************************/
