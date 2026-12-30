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
 * A submission says whether the content of its items may change while they are processed
 * (GSubmissionPolicy::content_may_change). Under the demand that it may not, every function of a
 * genome that writes a value or the layout refuses a pre- or post-processor; without it the change
 * is recorded, and a worker returns the whole individual. Conjugate gradient, Nelder-Mead, the error
 * estimation and the parameter scan make the demand; an algorithm after them does not inherit it.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "GInProcessPeer.hpp"
#include "common/GLogger.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GSerializableFunctionObjectT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "courtier/GCommandContainerT.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/batch/GBatchConsumerT.hpp"
#include "courtier/consumers/GPeerConsumerT.hpp"
#include "courtier/consumers/GStdThreadConsumerT.hpp"
#include "courtier/transport/GPeerClientT.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeMarshallerT.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GPostProcessorT.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE
#include "weft/GBinaryArchive.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Catch::Matchers::ContainsSubstring;
using Gem::Geneva::ActivityMode;
using Genome::GGenome;

namespace Gem::Tests {

/******************************************************************************/
/** A sphere over two doubles in [-10, 10), started at (2, 2) */
class GContentSphere final : public Genome::GGenomeT<GContentSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ContentTestsSphere";

    GContentSphere() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-10., 10.}).init(2.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {(v[0] * v[0]) + (v[1] * v[1])};
    }
};

/******************************************************************************/
/// How many evaluations of a GTransientItem, or of its batch, are still to fail
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<int> transient_faults{0};

/** @brief Uses up one fault @return Whether one was left */
bool consumeTransientFault() {
    int left = transient_faults.load();
    while(left > 0 && not transient_faults.compare_exchange_weak(left, left - 1)) {
    }
    return left > 0;
}

/** An individual with one parameter, started at 7, that evaluates to twice its value */
class GTransientItem final : public Genome::GGenomeT<GTransientItem> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ContentTestsTransientItem";

    GTransientItem() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-100., 100.}).init(7.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        if(consumeTransientFault()) {
            throw std::runtime_error("a transient fault");
        }
        return {2. * this->parameterValues<double>()[0]};
    }
};

/** A pre-processor that adds 1 to every parameter */
class GAddingPreProcessor final
  : public Gem::Common::GReflectiveInterfaceT<
        GAddingPreProcessor,
        Gem::Common::GSerializableFunctionObjectT<GGenome>> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "ContentTestsAddingPreProcessor";

protected:
    bool process_(GGenome &p) override {
        auto v = p.parameterValues<double>();
        for(double &x : v) {
            x += 1.;
        }
        p.setParameterValues<double>(v);
        return true;
    }
};

/******************************************************************************/
/** @brief How often a processor of these tests was called, and how often its write went through */
struct ProcessorCalls {
    std::atomic<std::size_t> called{0};
    std::atomic<std::size_t> wrote{0};
};
/** @brief The one count of this process; a case sets it to 0 @return The count */
ProcessorCalls &processorCalls() {
    static ProcessorCalls calls;
    return calls;
}
/** @brief Sets the count to 0 */
void resetProcessorCalls() {
    processorCalls().called = 0;
    processorCalls().wrote = 0;
}

/**
 * A pre-processor that halves the first parameter; with a point given, only of an individual whose
 * first two parameters are that point
 */
class GHalvingPreProcessor final
  : public Gem::Common::GReflectiveInterfaceT<
        GHalvingPreProcessor,
        Gem::Common::GSerializableFunctionObjectT<GGenome>> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(Gem::Common::makeMember("only_at_", self.only_at_));
    }

public:
    static constexpr std::string_view class_name = "ContentTestsHalvingPreProcessor";

    GHalvingPreProcessor() = default;
    explicit GHalvingPreProcessor(std::vector<double> only_at)
      : only_at_(std::move(only_at)) { /* nothing */
    }

protected:
    bool process_(GGenome &p) override {
        ++processorCalls().called;
        auto v = p.parameterValues<double>();
        if(not only_at_.empty() &&
           (std::abs(v[0] - only_at_[0]) > 1e-9 || std::abs(v[1] - only_at_[1]) > 1e-9)) {
            return false;
        }
        v[0] /= 2.;
        p.setParameterValues<double>(v);
        ++processorCalls().wrote;
        return true;
    }

private:
    std::vector<double> only_at_; ///< The point it acts on (empty: every one)
};

/**
 * A post-processor that gives the individual the parameters and the fitness of an evaluated copy
 * with a halved first parameter, as the shipped post-optimizers do
 */
class GHalvingPostProcessor final
  : public Gem::Common::
        GReflectiveInterfaceT<GHalvingPostProcessor, Gem::Geneva::GPostProcessorBaseT<GGenome>> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "ContentTestsHalvingPostProcessor";

protected:
    bool raw_processing_(GGenome &p) override {
        ++processorCalls().called;
        auto better = p.clone<GGenome>();
        better->clearPostProcessor();
        auto v = better->parameterValues<double>();
        v[0] /= 2.;
        better->setParameterValues<double>(v);
        better->process();
        p.cannibalize(*better);
        ++processorCalls().wrote;
        return true;
    }
};

/******************************************************************************/
/** @brief A short, quiet run of an algorithm @param iterations How many iterations */
template <typename algorithm_type>
std::shared_ptr<algorithm_type> quietRun(std::uint32_t iterations = 2) {
    auto alg = std::make_shared<algorithm_type>();
    alg->settings().max_iterations = iterations;
    alg->settings().max_stall_iterations = 0;
    alg->settings().report_interval = 0;
    if constexpr(std::same_as<algorithm_type, OA::GErrorEstimation>) {
        alg->settings().result_file.reset(); // the shards of the suite share a working directory
    }
    if constexpr(std::same_as<algorithm_type, OA::GParameterScan>) {
        alg->settings().parameter_options = "d(0, -1., 1., 3), d(1, -1., 1., 3)";
        alg->settings().scan_mode = OA::ScanMode::GRID;
        alg->settings().population_size = 3;
        alg->settings().max_iterations = 0;
    }
    return alg;
}

/** @brief Calls @p f with the type of each algorithm that demands unchanged items */
template <typename f_type>
void forEachDemandingAlgorithm(f_type const &f) {
    f.template operator()<OA::GConjugateGradientDescent>();
    f.template operator()<OA::GNelderMead>();
    f.template operator()<OA::GErrorEstimation>();
    f.template operator()<OA::GParameterScan>();
}

/** @brief @param item A processed item @return Whether a worker returns the whole of it */
bool returnsWhole(GGenome const &item) {
    std::uint32_t tag = 0;
    Gem::Courtier::GWireProtocolT<GGenome>::payload_type payload;
    bool const whole = Gem::Courtier::GWireProtocolT<GGenome>::buildReturn(item, tag, payload);
    auto const modified = static_cast<std::uint32_t>(Genome::GenevaCommand::EVALUATED_AND_MODIFIED);
    CHECK((tag == modified) == whole);
    return whole;
}

} // namespace Gem::Tests

GEM_REGISTER_ARCHIVABLE(Gem::Tests::GContentSphere)        // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Tests::GHalvingPreProcessor)  // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Tests::GTransientItem)        // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Tests::GAddingPreProcessor)   // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Tests::GHalvingPostProcessor) // NOLINT

using namespace Gem::Tests;

/******************************************************************************/
TEST_CASE(
    "a change in a processing begun and completed apart is returned to the server",
    "[content][wire][processing]"
) {
    // An environment that evaluates a whole batch at once (a GPU) begins and completes the
    // processing of an item apart. Guards against a worker that then returns the results only: the
    // server would pair the results of the changed parameters with the old parameters.
    GContentSphere item;
    std::vector<Genome::GIndividualProcessingResult> const result{
        Genome::GIndividualProcessingResult(5.)
    };

    SECTION("changed by the pre-processor") {
        item.registerPreProcessor(std::make_unique<GHalvingPreProcessor>());
        item.beginProcessing();
        item.completeProcessing(result);
        CHECK(item.parameterValues<double>()[0] == 1.);
        CHECK(returnsWhole(item));
    }
    SECTION("changed by the post-processor") {
        item.registerPostProcessor(std::make_unique<GHalvingPostProcessor>());
        item.beginProcessing();
        item.completeProcessing(result);
        CHECK(item.parameterValues<double>()[0] == 1.);
        CHECK(returnsWhole(item));
    }
    SECTION("not changed") {
        item.registerPreProcessor(
            std::make_unique<GHalvingPreProcessor>(std::vector<double>{7., 7.})
        );
        item.beginProcessing();
        item.completeProcessing(result);
        CHECK_FALSE(returnsWhole(item));
    }
}

/******************************************************************************/
TEST_CASE(
    "a processor that changes the points of cgd or nm or errors ends the algorithm early",
    "[oa][content]"
) {
    // These algorithms use a value as that of the point they submitted. Guards against a run that
    // goes on with values of other points.
    auto const run = []<typename algorithm_type> {
        INFO(algorithm_type::oa_mnemonic);
        resetProcessorCalls();
        auto const alg = quietRun<algorithm_type>();
        auto ind = std::make_unique<GContentSphere>();
        ind->registerPreProcessor(std::make_unique<GHalvingPreProcessor>());
        alg->push_back(std::move(ind));
        alg->optimize();
        CHECK(processorCalls().called > 0);
        CHECK(processorCalls().wrote == 0);
        CHECK(alg->earlyEnd().has_value());
    };
    run.operator()<OA::GConjugateGradientDescent>();
    run.operator()<OA::GNelderMead>();
    run.operator()<OA::GErrorEstimation>();
}

/******************************************************************************/
TEST_CASE("cmaes takes the values of points a processor has changed", "[oa][content]") {
    // It learns from the points it drew, whatever was evaluated for them, and keeps the changed point as its
    // best. Guards against a refusal, and against a search that a processor leads astray.
    resetProcessorCalls();
    auto const cma = quietRun<OA::GCmaEvolutionStrategy>();
    cma->settings().max_iterations = 100;
    auto ind = std::make_unique<GContentSphere>();
    ind->registerPreProcessor(std::make_unique<GHalvingPreProcessor>());
    cma->push_back(std::move(ind));
    cma->optimize();
    CHECK(processorCalls().wrote > 0);
    CHECK_FALSE(cma->earlyEnd().has_value());
    auto const best = cma->getBestGlobalIndividual<GContentSphere>();
    CHECK(best->rawFitness() < 1e-6);
    auto const x = best->parameterValues<double>();
    CHECK(best->rawFitness() == (x[0] * x[0]) + (x[1] * x[1]));
}

/******************************************************************************/
TEST_CASE("a scan leaves out the point a processor would change", "[oa][content]") {
    // The grid is 3 x 3; the pre-processor acts on the point (1, 0) only and would make another
    // point of it. Guards against a scan that records a value for a point it did not visit.
    resetProcessorCalls();
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const reset([] { GEM_LOGGER.resetLogTargets(); });

    auto const scan = quietRun<OA::GParameterScan>();
    auto ind = std::make_unique<GContentSphere>();
    ind->registerPreProcessor(std::make_unique<GHalvingPreProcessor>(std::vector<double>{1., 0.}));
    scan->push_back(std::move(ind));
    scan->optimize();
    CHECK(processorCalls().called == 9);
    CHECK(processorCalls().wrote == 0);
    CHECK_FALSE(scan->earlyEnd().has_value());
    CHECK_FALSE(log->messagesWith({"gap(s) in iteration"}).empty());
}

/******************************************************************************/
TEST_CASE(
    "a post-processor named for an algorithm that needs unchanged points is refused at the start",
    "[oa][content]"
) {
    // It would run in full and then fail, for every item. Guards against finding that out item by
    // item.
    forEachDemandingAlgorithm([]<typename algorithm_type> {
        std::string const mnemonic(algorithm_type::oa_mnemonic);
        INFO(mnemonic);
        resetProcessorCalls();
        auto post = std::make_unique<GHalvingPostProcessor>();
        post->allowPostProcessingFor("all"); // the name beside it still counts
        post->allowPostProcessingFor(mnemonic);
        auto ind = std::make_unique<GContentSphere>();
        ind->registerPostProcessor(std::move(post));
        auto const alg = quietRun<algorithm_type>();
        alg->push_back(std::move(ind));
        CHECK_THROWS_WITH(alg->optimize(), ContainsSubstring("allowPostProcessingFor"));
        CHECK(processorCalls().called == 0);
    });
}

/******************************************************************************/
TEST_CASE(
    "a post-processor for all algorithms does not run where points may not change",
    "[oa][content]"
) {
    // One log line per run says so. Under the evolutionary algorithm it runs.
    auto const run = []<typename algorithm_type> {
        resetProcessorCalls();
        auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        Gem::Common::GScopeExitT const reset([] { GEM_LOGGER.resetLogTargets(); });
        auto post = std::make_unique<GHalvingPostProcessor>();
        post->allowPostProcessingFor("all");
        auto const alg = quietRun<algorithm_type>();
        for(int i = 0; i < 2; ++i) {
            auto ind = std::make_unique<GContentSphere>();
            ind->registerPostProcessor(post->clone());
            alg->push_back(std::move(ind));
        }
        alg->optimize();
        CHECK_FALSE(alg->earlyEnd().has_value());
        return std::pair{
            processorCalls().called.load(),
            log->messagesWith({"post-processor", "does not run"}).size()
        };
    };
    forEachDemandingAlgorithm([&run]<typename algorithm_type> {
        INFO(algorithm_type::oa_mnemonic);
        auto const [called, lines] = run.template operator()<algorithm_type>();
        CHECK(called == 0);
        CHECK(lines == 1);
    });
    auto const [called, lines] = run.operator()<OA::GEvolutionaryAlgorithm>();
    CHECK(called > 0);
    CHECK(lines == 0);
}

/******************************************************************************/
TEST_CASE("the successor of cgd does not inherit its demand", "[oa][content]") {
    // The post-processor is allowed for the evolutionary algorithm only, so cgd succeeds. The
    // evolutionary algorithm evaluates inline: no consumer puts a demand of its own on the
    // individuals, and one left over from cgd would refuse the post-processor.
    resetProcessorCalls();
    Gem::Geneva::GOptimizer go;
    auto post = std::make_unique<GHalvingPostProcessor>();
    post->allowPostProcessingFor("ea");
    auto ind = std::make_unique<GContentSphere>();
    ind->registerPostProcessor(std::move(post));
    go.push_back(std::move(ind));
    go.addAlgorithm(quietRun<OA::GConjugateGradientDescent>());
    auto const ea = quietRun<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 6;
    ea->settings().n_parents = 2;
    ea->setInlineEvaluation(true);
    go.addAlgorithm(ea);
    CHECK_NOTHROW(go.optimize());
    CHECK(go.earlyEnds().empty());
    CHECK(processorCalls().called > 0);
    CHECK(processorCalls().wrote == processorCalls().called);
}

/******************************************************************************/
TEST_CASE("a chain is refused before its first algorithm starts", "[oa][content]") {
    // The post-processor is named for the last algorithm of the chain. Guards against a refusal
    // that comes when the algorithms before it have run for hours.
    forEachDemandingAlgorithm([]<typename algorithm_type> {
        std::string const mnemonic(algorithm_type::oa_mnemonic);
        INFO(mnemonic);
        resetProcessorCalls();
        auto post = std::make_unique<GHalvingPostProcessor>();
        post->allowPostProcessingFor("ea");
        post->allowPostProcessingFor(mnemonic);
        auto ind = std::make_unique<GContentSphere>();
        ind->registerPostProcessor(std::move(post));
        Gem::Geneva::GOptimizer go;
        go.push_back(std::make_unique<GContentSphere>()); // every seed is looked at
        go.push_back(std::move(ind));
        go.addAlgorithm(quietRun<OA::GEvolutionaryAlgorithm>());
        go.addAlgorithm(quietRun<algorithm_type>());
        CHECK_THROWS_WITH(
            go.optimize(),
            ContainsSubstring("allowPostProcessingFor") && ContainsSubstring(mnemonic)
        );
        CHECK(processorCalls().called == 0);
    });
}

/******************************************************************************/
/******************************************************************************/
// Every function that writes a value or the layout

namespace Gem::Tests {

/** A genome with two or more parameters in each of its four channels */
class GContentChannels final : public Genome::GGenomeT<GContentChannels> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ContentTestsAllChannels";

    GContentChannels() {
        this->setGenome(structure(1.));
    }

    /** @brief @param start The start value of the numbers @return The genome's data */
    static Genome::GGenomeData structure(double start) {
        Genome::GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-10., 10.}).init(start);
        b.add<float>(3, Genome::Bounds{-10.F, 10.F}).init(static_cast<float>(start));
        b.add<std::int32_t>(3, Genome::Bounds{-10, 10}).init(static_cast<std::int32_t>(start));
        b.add<bool>(3).init(true);
        return b.build();
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {this->parameterValues<double>()[0]};
    }
};

/** A processor that runs a function of the case on the individual (it does not travel) */
class GCallingProcessor final : public Gem::Common::GSerializableFunctionObjectT<GGenome> {
public:
    explicit GCallingProcessor(std::function<void(GGenome &)> call)
      : call_(std::move(call)) { /* nothing */
    }

protected:
    bool process_(GGenome &p) override {
        call_(p);
        return true;
    }

private:
    [[nodiscard]] Gem::Common::GSerializableFunctionObjectT<GGenome> *clone_() const override {
        return new GCallingProcessor(*this);
    }
    std::function<void(GGenome &)> call_; ///< What it does
};

/** @brief A function that writes a value channel or the layout of the individual it gets */
struct ContentWriter {
    std::string_view name;                ///< Its name
    std::function<void(GGenome &)> write; ///< The call
    bool needs_result = false;            ///< Whether the individual must be evaluated
};

/** @brief @return An evaluated GContentChannels with other values than a new one */
std::unique_ptr<GGenome> evaluatedOther() {
    auto other = std::make_unique<GContentChannels>();
    other->setGenome(GContentChannels::structure(3.));
    other->process();
    return other;
}

/**
 * Every function of a genome that writes a value channel or its layout, whole-object loads and
 * de-serialization included. A new one is added here.
 */
std::vector<ContentWriter> contentWriters() {
    constexpr auto BIN = Gem::Common::SerializationMode::BINARY;
    std::vector<ContentWriter> writers{
        {"setGenome", [](GGenome &p) { p.setGenome(GContentChannels::structure(2.)); }},
        {"setParameterValues<double>",
         [](GGenome &p) { p.setParameterValues<double>(std::vector<double>(3, 2.)); }},
        {"setParameterValues<float>",
         [](GGenome &p) { p.setParameterValues<float>(std::vector<float>(3, 2.F)); }},
        {"setParameterValues<int32>",
         [](GGenome &p) { p.setParameterValues<std::int32_t>(std::vector<std::int32_t>(3, 2)); }},
        {"setParameterValues<bool>",
         [](GGenome &p) { p.setParameterValues<bool>(std::vector<bool>(3, false)); }},
        {"setFpParameterValues",
         [](GGenome &p) { p.setFpParameterValues(std::vector<double>(6, 2.)); }},
        {"setInternalFpValues",
         [](GGenome &p) { p.setInternalFpValues(std::vector<double>(6, 0.25)); }},
        {"writableInternalValues<double>",
         [](GGenome &p) { Genome::writableInternalValues<double>(p)[0] = 0.25; }},
        {"writableInternalValues<float>",
         [](GGenome &p) { Genome::writableInternalValues<float>(p)[0] = 0.25F; }},
        {"writableInternalValues<int32>",
         [](GGenome &p) { Genome::writableInternalValues<std::int32_t>(p)[0] = 2; }},
        {"writableInternalValues<bool>",
         [](GGenome &p) { Genome::writableInternalValues<bool>(p)[0] = 0; }},
        {"foldConstrainedValuesInPlace", [](GGenome &p) { p.foldConstrainedValuesInPlace(); }},
        {"randomInit", [](GGenome &p) { p.randomInit(ActivityMode::ALL); }},
        {"modifyForTest", [](GGenome &p) { p.modifyForTest(); }},
        {"crossOverInPlace", [](GGenome &p) { p.crossOverInPlace(*evaluatedOther()); }},
        {"cannibalize, as the one that takes",
         [](GGenome &p) { p.cannibalize(*evaluatedOther()); }},
        {"cannibalize, as the one that is emptied",
         [](GGenome &p) { evaluatedOther()->cannibalize(p); },
         true},
        {"absorbGenomeFrom", [](GGenome &p) { p.absorbGenomeFrom(*evaluatedOther()); }},
        {"load", [](GGenome &p) { p.load(*evaluatedOther()); }},
        {"loadContentFrom",
         [](GGenome &p) { static_cast<void>(p.loadContentFrom(*evaluatedOther())); }},
        {"fromString", [](GGenome &p) { p.fromString(evaluatedOther()->toString(BIN), BIN); }},
        {"an archive read into it", [](GGenome &p) {
             auto const other = evaluatedOther();
             Gem::Weft::GBinaryOArchive oa;
             oa &Gem::Weft::makeNvp("item", dynamic_cast<GContentChannels &>(*other));
             Gem::Weft::GBinaryIArchive ia(oa.str());
             ia &Gem::Weft::makeNvp("item", dynamic_cast<GContentChannels &>(p));
         }},
    };
    return writers;
}

/** @brief The values and the layout of an individual, as they are stored */
auto contentOf(GGenome const &p) {
    auto const copy = [](auto values) { return std::vector(values.begin(), values.end()); };
    return std::tuple{
        copy(p.internalDoubleValues()),
        copy(p.internalFloatValues()),
        copy(p.internalInt32Values()),
        copy(p.internalBoolValues()),
        p.layout()
    };
}

} // namespace Gem::Tests

GEM_REGISTER_ARCHIVABLE(Gem::Tests::GContentChannels) // NOLINT

/******************************************************************************/
// NOLINTNEXTLINE(readability-function-cognitive-complexity): one table, each step of the processing
TEST_CASE(
    "every function that writes a value or the layout is refused or recorded in processing",
    "[content][processing]"
) {
    using Gem::Courtier::ProcessingStatus;
    std::vector<Genome::GIndividualProcessingResult> const result{
        Genome::GIndividualProcessingResult(5.)
    };
    for(auto const &writer : contentWriters()) {
        INFO(writer.name);
        for(bool const before : {true, false}) {
            if(before && writer.needs_result) {
                continue;
            }
            INFO((before ? "pre-processor" : "post-processor"));
            auto const with_writer = [&] {
                auto p = std::make_unique<GContentChannels>();
                auto processor = std::make_unique<GCallingProcessor>(writer.write);
                if(before) {
                    p->registerPreProcessor(std::move(processor));
                }
                else {
                    p->registerPostProcessor(std::move(processor));
                }
                return p;
            };

            auto const refusing = with_writer();
            setContentMayChange(*refusing, false);
            auto const content = contentOf(*refusing);
            CHECK_THROWS_WITH(
                refusing->process(),
                ContainsSubstring("in its processing is refused")
            );
            CHECK(refusing->processingStatus() == ProcessingStatus::EXCEPTION_CAUGHT);
            CHECK(contentOf(*refusing) == content);
            CHECK_FALSE(contentChanged(*refusing));

            auto const recording = with_writer();
            try {
                recording->process();
            }
            catch(Gem::Courtier::GProcessingException const &) {
                // A pre-processor that takes over an evaluated individual leaves an item that is
                // not due any more: its processing fails, but the change stands
                CHECK(before);
            }
            CHECK(contentChanged(*recording));
            CHECK(returnsWhole(*recording));
        }
        if(not writer.needs_result) {
            // Between the two halves of a processing begun and completed apart
            GContentChannels refusing;
            setContentMayChange(refusing, false);
            refusing.beginProcessing();
            auto const content = contentOf(refusing);
            CHECK_THROWS_WITH(writer.write(refusing), ContainsSubstring("is refused"));
            CHECK(contentOf(refusing) == content);
            CHECK_NOTHROW(refusing.completeProcessing(result));

            GContentChannels recording;
            recording.beginProcessing();
            writer.write(recording);
            CHECK(contentChanged(recording));
        }
        // Outside of processing the demand has no effect
        GContentChannels outside;
        if(writer.needs_result) {
            outside.process();
        }
        setContentMayChange(outside, false);
        CHECK_NOTHROW(writer.write(outside));
        CHECK_FALSE(contentChanged(outside));
    }
}

/******************************************************************************/
TEST_CASE("a processor under the demand is free to change its copies", "[content][processing]") {
    // An optimization in a post-processor evaluates copies of the individual, whose own
    // pre-processor may change them. Guards against a copy that keeps the demand of the submission
    // its original belongs to.
    resetProcessorCalls();
    GContentSphere item;
    item.registerPreProcessor(
        std::make_unique<GHalvingPreProcessor>(std::vector<double>{7., 7.}) // not at (2, 2)
    );
    double best = 0.;
    item.registerPostProcessor(std::make_unique<GCallingProcessor>([&best](GGenome &p) {
        auto start = p.clone<GGenome>();
        CHECK(contentMayChange(*start));
        Genome::prepareForHandOver(*start);
        start->clearPostProcessor();
        start->registerPreProcessor(std::make_unique<GHalvingPreProcessor>());
        start->mark_as_due_for_processing();
        auto const ea = quietRun<OA::GEvolutionaryAlgorithm>();
        ea->settings().population_size = 6;
        ea->settings().n_parents = 2;
        ea->setInlineEvaluation(true);
        ea->push_back(std::move(start));
        ea->optimize();
        best = ea->getBestGlobalIndividual<GGenome>()->rawFitness(0);
    }));
    setContentMayChange(item, false);
    item.process();
    CHECK(item.is_processed());
    CHECK(processorCalls().wrote > 0);
    CHECK(best < item.rawFitness(0));
    CHECK_FALSE(contentChanged(item));

    // Outside of processing the copy, e.g. the one a client gets, carries the demand
    CHECK_FALSE(contentMayChange(*item.clone()));
}

/******************************************************************************/
TEST_CASE(
    "a processor that changes its item and processes it again leaves the change recorded",
    "[content][processing]"
) {
    GContentSphere item;
    item.registerPostProcessor(std::make_unique<GCallingProcessor>([](GGenome &p) {
        p.vetoPostProcessing(true);
        p.setParameterValues<double>(std::vector<double>{1., 1.});
        p.process();
        p.vetoPostProcessing(false);
    }));
    item.process();
    CHECK(item.rawFitness(0) == 2.);
    CHECK(returnsWhole(item));
}

/******************************************************************************/
// The demand through the consumers

namespace Gem::Tests {

/** A host backend: the fitness of an item is the sum of squares of its row */
class GContentBackend final : public Gem::Courtier::Batch::GEvaluationBackendIT<double> {
public:
    void initialize(const Gem::Courtier::Batch::GMarshallerBase & /*marshaller*/) override {
        /* nothing to prepare */
    }
    void evaluate(const Gem::Courtier::Batch::BatchView<double> &batch) override {
        for(std::size_t i = 0; i < batch.n_items; ++i) {
            batch.results[i] = 0.;
            for(double const x : batch.parameters.subspan(i * batch.dim, batch.dim)) {
                batch.results[i] += x * x;
            }
        }
    }
    [[nodiscard]] std::string name() const override {
        return "content-tests";
    }
};

/**
 * @brief Submits individuals whose pre-processor, post-processor or no processor changes them, with
 * and without the demand, and checks what comes back
 * @param consumer The consumer
 */
void checkConsumer(Gem::Courtier::GBaseConsumerT<GGenome> &consumer) {
    using Gem::Courtier::SlotState;
    for(bool const may_change : {false, true, false}) {
        INFO("the content may change: " << may_change);
        std::vector<std::unique_ptr<GGenome>> items;
        for(int i = 0; i < 6; ++i) {
            items.push_back(std::make_unique<GContentSphere>());
            if(i % 3 == 0) {
                items.back()->registerPreProcessor(std::make_unique<GHalvingPreProcessor>());
            }
            else if(i % 3 == 1) {
                items.back()->registerPostProcessor(std::make_unique<GHalvingPostProcessor>());
            }
        }
        auto policy = Gem::Courtier::GSubmissionPolicy::allValues();
        policy.content_may_change = may_change;
        auto const outcome = consumer.processBatch(items, policy);
        for(std::size_t i = 0; i < items.size(); ++i) {
            INFO("item " << i);
            auto const values = items[i]->parameterValues<double>();
            CHECK(contentMayChange(*items[i])); // the demand ended with the submission
            if(i % 3 == 2) {
                CHECK(outcome.slots[i].state == SlotState::EVALUATED);
                CHECK(values == std::vector<double>{2., 2.});
            }
            else if(may_change) {
                CHECK(outcome.slots[i].state == SlotState::EVALUATED);
                CHECK(values == std::vector<double>{1., 2.});
                CHECK(items[i]->rawFitness(0) == 5.);
            }
            else {
                CHECK(outcome.slots[i].state == SlotState::ERROR_REPORTED);
                REQUIRE_FALSE(outcome.slots[i].attempts.empty());
                CHECK(
                    outcome.slots[i].attempts[0].message.contains("in its processing is refused")
                );
                CHECK(values == std::vector<double>{2., 2.});
            }
        }
    }
}

/** A host backend: the fitness of an item is twice its first parameter; it fails while faults are left */
class GTransientBackend final : public Gem::Courtier::Batch::GEvaluationBackendIT<double> {
public:
    void initialize(const Gem::Courtier::Batch::GMarshallerBase & /*marshaller*/) override {
        /* nothing to prepare */
    }
    void evaluate(const Gem::Courtier::Batch::BatchView<double> &batch) override {
        for(std::size_t i = 0; i < batch.n_items; ++i) {
            if(consumeTransientFault()) {
                batch.failures[i] = "a transient fault";
            }
            batch.results[i] = 2. * batch.parameters[i * batch.dim];
        }
    }
    [[nodiscard]] std::string name() const override {
        return "content-tests-transient";
    }
};

/**
 * @brief Submits an individual at 7 with a pre-processor x -> x + 1, whose first evaluation fails,
 * with one retry, and checks that the retry evaluated 8 and not 9
 * @param consumer The consumer
 */
void checkRetry(Gem::Courtier::GBaseConsumerT<GGenome> &consumer) {
    std::vector<std::unique_ptr<GGenome>> items;
    items.push_back(std::make_unique<GTransientItem>());
    items.front()->registerPreProcessor(std::make_unique<GAddingPreProcessor>());
    GGenome const *const kept = items.front().get();
    transient_faults = 1;
    auto policy = Gem::Courtier::GSubmissionPolicy::allValues();
    policy.max_copies = 0;
    policy.max_failed_retries = 1;
    auto const outcome = consumer.processBatch(items, policy);
    CHECK(transient_faults.load() == 0);
    REQUIRE(outcome.slots[0].state == Gem::Courtier::SlotState::EVALUATED);
    CHECK(outcome.slots[0].attempts.size() == 1);
    CHECK(items.front().get() == kept);
    CHECK(items.front()->parameterValues<double>() == std::vector<double>{8.});
    CHECK(items.front()->rawFitness(0) == 16.);
}

/**
 * @brief Calls @p check with a peer consumer that serves one in-process client
 * @param check What is done with the consumer
 */
void overTheNetwork(std::function<void(Gem::Courtier::GBaseConsumerT<GGenome> &)> const &check) {
    using Gem::Courtier::Tests::GInProcessConnector;
    using Gem::Courtier::Tests::GInProcessListener;
    using Gem::Courtier::Tests::GInProcessListenerRef;
    using Gem::Courtier::Tests::GInProcessRoute;
    constexpr auto BIN = Gem::Common::SerializationMode::BINARY;
    auto const listener = std::make_shared<GInProcessListener>(GInProcessListener::Options{});
    Gem::Courtier::GPeerConsumerT<GGenome>
        consumer("ContentShell", std::make_unique<GInProcessListenerRef>(listener), 2, BIN);
    consumer.startServer();
    auto const client = std::make_shared<Gem::Courtier::Consumers::GPeerClientT<GGenome>>(
        std::make_unique<GInProcessConnector>(std::make_shared<GInProcessRoute>(listener)),
        Gem::Courtier::Consumers::GPeerClientOptions{.name = "ContentClient", .mode = BIN}
    );
    std::jthread const client_thread([client] { client->run(); });
    Gem::Common::GScopeExitT const stop([&consumer] { consumer.stopServer(); });
    check(consumer);
}

} // namespace Gem::Tests

// A retry evaluates the individual as it was submitted. Guards against a pre-processor that runs once
// more on what it has changed: on a client too, since a changed individual goes back whole, also
// when its evaluation failed.
TEST_CASE("a retry starts from the individual as it was submitted", "[content][retry]") {
    SECTION("threads") {
        Gem::Courtier::GStdThreadConsumerT<GGenome> consumer(
            Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 2}
        );
        checkRetry(consumer);
    }
    SECTION("batch") {
        Gem::Courtier::Batch::GBatchConsumerT<GGenome, double> consumer(
            std::make_unique<Gem::Geneva::GGenomeMarshallerT<double>>(),
            std::make_unique<GTransientBackend>()
        );
        checkRetry(consumer);
    }
    SECTION("network") {
        overTheNetwork(checkRetry);
    }
}

TEST_CASE("the demand holds on threads and in a batch and over the network", "[content]") {
    SECTION("threads") {
        Gem::Courtier::GStdThreadConsumerT<GGenome> consumer(
            Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 2}
        );
        checkConsumer(consumer);
    }
    SECTION("batch") {
        Gem::Courtier::Batch::GBatchConsumerT<GGenome, double> consumer(
            std::make_unique<Gem::Geneva::GGenomeMarshallerT<double>>(),
            std::make_unique<GContentBackend>()
        );
        checkConsumer(consumer);
    }
    SECTION("network") {
        overTheNetwork(checkConsumer);
    }
}

/******************************************************************************/
TEST_CASE(
    "a change by a client's own item processor is refused or returned",
    "[content][wire][processing]"
) {
    // A client may be given a function that processes its items in place of process(). Guards
    // against one that changes the individual before or after it calls process(): the server would
    // pair the results of the changed parameters with the old parameters.
    using Frame = Gem::Courtier::GCommandContainerT<GGenome>;
    using Gem::Courtier::ProcessingStatus;
    auto const halve = [](GGenome &p) {
        p.setParameterValues<double>(std::vector<double>{1., 2.});
    };
    bool const before = GENERATE(true, false);
    INFO((before ? "before process()" : "after process()"));
    Gem::Courtier::GItemProcessorT<GGenome> processor([before, halve](GGenome &p) {
        if(before) {
            halve(p);
        }
        p.process();
        if(not before) {
            halve(p);
            p.process();
        }
    });
    auto const processed = [&processor](bool may_change) {
        auto item = std::make_unique<GContentSphere>();
        setContentMayChange(*item, may_change);
        Frame frame{Gem::Courtier::GFrameKind::WORK};
        frame.setItem(std::move(item));
        Gem::Courtier::processWorkFrame(frame, "content-tests", &processor);
        return frame.releaseItem();
    };

    auto const refused = processed(false);
    CHECK(refused->has_errors());
    CHECK(refused->storedErrorDescriptions().contains("in its processing is refused"));
    CHECK(refused->parameterValues<double>() == std::vector<double>{2., 2.});
    CHECK_FALSE(returnsWhole(*refused));

    auto const changed = processed(true);
    CHECK(changed->is_processed());
    CHECK(changed->rawFitness(0) == 5.);
    CHECK(returnsWhole(*changed));
    // The call is over: the item is not in processing any more
    setContentMayChange(*changed, false);
    CHECK_NOTHROW(halve(*changed));
}

/******************************************************************************/
namespace Gem::Tests {

/** A consumer that begins the processing of its items and then fails */
class GBeginningConsumer final : public Gem::Courtier::GBaseConsumerT<GGenome> {
    void dispatch_(
        std::span<item_ptr> items,
        const Gem::Courtier::GSubmissionPolicy & /*policy*/,
        std::span<Gem::Courtier::GSlotReport> /*reports*/
    ) override {
        for(auto const &item : items) {
            item->beginProcessing();
        }
        throw std::runtime_error("the consumer fails");
    }
};

/** A sphere whose random initialization changes a member of its own before the parameters */
class GOwnRandomInit final : public Genome::GGenomeT<GOwnRandomInit> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ContentTestsOwnRandomInit";

    GOwnRandomInit() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-10., 10.}).init(2.);
        this->setGenome(b.build());
    }
    bool own_changed = false; ///< transient: what the test looks at

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {this->parameterValues<double>()[0]};
    }
    bool randomInit_(ActivityMode am) override {
        own_changed = true;
        return GGenome::randomInit_(am);
    }
};

} // namespace Gem::Tests

TEST_CASE("the demand reaches and leaves an item that is begun", "[content][processing]") {
    auto policy = Gem::Courtier::GSubmissionPolicy::allValues();
    policy.content_may_change = false;
    std::vector<std::unique_ptr<GGenome>> items;
    items.push_back(std::make_unique<GContentSphere>());

    SECTION("begun before the submission") {
        items[0]->registerPostProcessor(std::make_unique<GHalvingPostProcessor>());
        items[0]->beginProcessing();
        Gem::Courtier::GStdThreadConsumerT<GGenome> consumer;
        auto const outcome = consumer.processBatch(items, policy);
        CHECK(outcome.slots[0].state == Gem::Courtier::SlotState::ERROR_REPORTED);
        CHECK(items[0]->parameterValues<double>() == std::vector<double>{2., 2.});
    }
    SECTION("still begun when the submission ends") {
        GBeginningConsumer consumer;
        CHECK_THROWS(consumer.processBatch(items, policy));
    }
    CHECK(contentMayChange(*items[0]));
}

/******************************************************************************/
TEST_CASE("an override of randomInit_ is not reached under the demand", "[content][processing]") {
    GOwnRandomInit item;
    item.registerPreProcessor(std::make_unique<GCallingProcessor>([](GGenome &p) {
        p.randomInit(ActivityMode::ALL);
    }));
    setContentMayChange(item, false);
    CHECK_THROWS_AS(item.process(), Gem::Courtier::GProcessingException);
    CHECK_FALSE(item.own_changed);
}
