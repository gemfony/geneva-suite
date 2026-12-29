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
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "common/GExceptions.hpp"
#include "common/GFactoryT.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GProviderT.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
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

namespace {
/** Another class of the same layout as GChainPoint */
class GOtherPoint final : public Genome::GGenomeT<GOtherPoint> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "OptimizerChainTestsOtherPoint";

    GOtherPoint() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(3.0);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {this->parameterValues<double>().front()};
    }
};

/** A content creator that makes points with the given bound */
class GPointCreator final : public Gem::Common::GFactoryT<Genome::GGenome> {
public:
    explicit GPointCreator(double bound)
      : Gem::Common::GFactoryT<Genome::GGenome>("not-read.json")
      , bound_(bound) { /* nothing */
    }
    [[nodiscard]] std::unique_ptr<Gem::Common::GFactoryT<Genome::GGenome>> clone() const override {
        return std::make_unique<GPointCreator>(*this);
    }

protected:
    std::unique_ptr<Genome::GGenome> get_() override {
        return std::make_unique<GChainPoint>(2, bound_);
    }
    std::unique_ptr<Genome::GGenome> getObject_(Gem::Common::GParserBuilder & /*gpb*/) override {
        return this->get_();
    }
    void configureProduct_(std::unique_ptr<Genome::GGenome> & /*p*/) override { /* nothing */
    }

private:
    double bound_;
};
} // namespace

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
TEST_CASE("the default algorithm that runs is the object registered", "[oa][goptimizer]") {
    // Guards against a copy that runs in its place, whose monitors and results nobody can read
    auto const ea = smallEA(3);
    auto const counter = std::make_shared<GStageCounter>();
    ea->registerMonitor(counter);
    GOptimizer go;
    go.registerDefaultAlgorithm(ea);
    go.push_back(std::make_unique<GChainPoint>());
    go.optimize();
    CHECK(go.getRegisteredAlgorithms().at(0) == ea);
    CHECK(counter->n_init == 1);
    CHECK(counter->n_iteration == 3);
    CHECK(counter->n_end == 1);
    CHECK(ea->nEvaluations() == 8 + (2 * 6));

    go.optimize(); // a second run goes through the same object
    CHECK(counter->n_iteration == 6);
}

/******************************************************************************/
TEST_CASE("start individuals of different layouts are refused", "[oa][goptimizer][refusal]") {
    // An algorithm combines the values of its individuals. Guards against reads past the end of the
    // shorter one, and against candidates of two problems in one run.
    using Catch::Matchers::ContainsSubstring;
    auto const other = GENERATE(
        table<std::string, std::size_t, double>(
            {{"fewer parameters", 1, 5.}, {"more parameters", 40, 5.}, {"other bounds", 2, 100.}}
        )
    );
    auto const &[what, n, bound] = other;
    CAPTURE(what);
    auto const refusal = ContainsSubstring("the start individual 1 has another layout");

    SECTION("given to GOptimizer, whatever the first algorithm") {
        for(std::string const mnemonic : {"ea", "swarm", "spso2011", "gsa", "acor", "nm", "ps"}) {
            CAPTURE(mnemonic);
            std::shared_ptr<Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase>> provider;
            REQUIRE(Gem::Geneva::oaFactoryStore()->get(mnemonic, provider));
            std::shared_ptr<OA::GOptimizationAlgorithmBase> const algorithm = provider->provide();
            algorithm->settings().max_iterations = 1;
            algorithm->settings().report_interval = 0;
            GOptimizer go;
            go.addAlgorithm(algorithm);
            go.push_back(std::make_unique<GChainPoint>());
            go.push_back(std::make_unique<GChainPoint>(n, bound));
            CHECK_THROWS_WITH(go.optimize(), refusal);
            CHECK(algorithm->nEvaluations() == 0);
        }
    }
    SECTION("given to an algorithm used alone") {
        auto const ea = smallEA(1);
        ea->push_back(std::make_unique<GChainPoint>());
        ea->push_back(std::make_unique<GChainPoint>(n, bound));
        CHECK_THROWS_WITH(ea->optimize(), refusal);
    }
}

/******************************************************************************/
TEST_CASE("an algorithm alone says how to go on after a run that threw", "[oa][refusal]") {
    using Catch::Matchers::ContainsSubstring;
    auto const ea = smallEA(1);
    ea->settings().on_unresolved = OA::OnUnresolved::END_RUN;
    ea->push_back(std::make_unique<GChainPoint>());
    GChainPoint::setFunction([](std::vector<double> const &) -> double {
        throw Gem::Common::GException(Gem::Common::GErrorStreamer() << "no value" << '\n');
    });
    CHECK_THROWS(ea->optimize());
    GChainPoint::setFunction({});
    CHECK_THROWS_WITH(ea->optimize(), ContainsSubstring("resetToOptimizationStart()"));

    ea->resetToOptimizationStart(); // what the text says works
    ea->push_back(std::make_unique<GChainPoint>());
    CHECK_NOTHROW(ea->optimize());
}

/******************************************************************************/
TEST_CASE("the meta-EA takes the adaption of the EA it is made from", "[oa][meta]") {
    // Guards against step widths that are given to the EA and replaced by a default in the meta-EA
    auto const ea = smallEA(1);
    CHECK_FALSE(OA::GMetaEvolutionaryAlgorithm(*ea).hasAdaptionConfig());

    GChainPoint const point;
    OA::GAdaptionConfig config(point);
    config.groupDouble(0).gauss({.sigma = 0.077});
    ea->setAdaptionConfig(config);
    OA::GMetaEvolutionaryAlgorithm meta(*ea);
    CHECK(meta.hasAdaptionConfig());
    meta.settings().report_interval = 0;
    meta.push_back(point.clone());
    meta.optimize();
    REQUIRE(meta.adaptionConfig() != nullptr);
    CHECK(meta.adaptionConfig()->doubleGroups().at(0).start_sigma == 0.077);

    // The rules of an adaption file, as -a "ea(adaption=<file>)" gives them
    ea->setAdaptionRules(
        std::make_shared<OA::GAdaptionRules const>(GENEVA_ADAPTION_DIR
                                                   "/GMetaOptimizerProgramIndividual.json")
    );
    CHECK(OA::GMetaEvolutionaryAlgorithm(*ea).hasAdaptionConfig());
}

/******************************************************************************/
TEST_CASE("a checkpoint of another problem is not resumed", "[oa][goptimizer][resume][refusal]") {
    // Guards against a program whose problem has changed since, and which goes on with the old one
    // without a word
    using Catch::Matchers::ContainsSubstring;
    namespace Fs = std::filesystem;
    auto const directory = Gem::Common::Testing::scratchPath("geneva-checkpoint-other-problem");
    {
        auto const ea = smallEA(2);
        ea->settings().checkpoint_interval = 1000;
        ea->settings().checkpoint_directory = directory;
        GOptimizer go;
        go.addAlgorithm(ea);
        go.push_back(std::make_unique<GChainPoint>());
        go.optimize();
    }
    Fs::path checkpoint;
    for(auto const &entry : Fs::directory_iterator(directory)) {
        if(entry.path().filename().string().contains("-final-")) {
            checkpoint = entry.path();
        }
    }
    REQUIRE_FALSE(checkpoint.empty());

    Gem::Geneva::GOptimizationDescription description;
    Gem::Common::GParserBuilder gpb;
    description.addOptions(gpb);
    Gem::Common::Testing::GCommandLine command_line({"--checkpoint", checkpoint.string()});
    (void)gpb.parseCommandLine(command_line.argc(), command_line.argv());
    auto const ea = smallEA(4);
    auto const resume = [&](std::function<void(GOptimizer &)> const &give_problem) {
        GOptimizer go(description);
        go.addAlgorithm(ea);
        give_problem(go);
        go.optimize();
    };

    SECTION("the program's own problem goes on, from a seed, a content creator or neither") {
        for(int k = 0; k < 3; ++k) {
            CAPTURE(k);
            resume([k](GOptimizer &go) {
                if(k == 0) {
                    go.push_back(std::make_unique<GChainPoint>());
                }
                if(k == 1) {
                    go.registerContentCreator(std::make_shared<GPointCreator>(5.));
                }
            });
            CHECK(ea->startIteration() == 2);
            CHECK(ea->iteration() == 4);
        }
    }
    SECTION("another one is refused with the difference and the way to a new run") {
        auto const refused = [&](std::function<void(GOptimizer &)> const &give_problem,
                                 std::string const &difference) {
            CAPTURE(difference);
            CHECK_THROWS_WITH(
                resume(give_problem),
                ContainsSubstring(difference) && ContainsSubstring("--start_individual") &&
                    ContainsSubstring("belongs to another problem")
            );
        };
        refused(
            [](GOptimizer &go) { go.push_back(std::make_unique<GChainPoint>(2, 100.)); },
            "double parameter 0 has the bounds -5 to 5, not the bounds -100 to 100"
        );
        refused(
            [](GOptimizer &go) {
                go.registerContentCreator(std::make_shared<GPointCreator>(100.));
            },
            "not the bounds -100 to 100"
        );
        refused(
            [](GOptimizer &go) { go.push_back(std::make_unique<GChainPoint>(5)); },
            "2 double, 0 float, 0 int32 and 0 bool parameter(s) against 5 double"
        );
        refused(
            [](GOptimizer &go) { go.push_back(std::make_unique<GOtherPoint>()); },
            "is of the class"
        );

        // The algorithm keeps nothing of the refused checkpoint
        CHECK(ea->empty());
        CHECK_FALSE(ea->resumedFromCheckpoint());
        CHECK(ea->nEvaluations() == 0);
    }
    SECTION("an algorithm used alone resumes it as before") {
        ea->loadCheckpoint(checkpoint);
        CHECK_NOTHROW(ea->optimize());
        CHECK(ea->iteration() == 4);
    }
    Fs::remove_all(directory);
}

/******************************************************************************/
