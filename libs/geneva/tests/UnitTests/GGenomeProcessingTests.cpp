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
 * @brief Tests of the candidate-solution hierarchy (GGenome / GGenomeT) and of its processing:
 * value-channel round-trips, evaluation and the acceptance of external results, the result of one
 * criterion (GIndividualProcessingResult), the serialization round-trips, clone independence, the
 * layout-keyed countParameters cache and its invalidation when the layout changes, the problem store,
 * cross-over, and the batch path of process() on a host stand-in (marshalling, the parallel gather).
 * A red names the processing step whose contract broke.
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <ranges>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "courtier/GWireSerializationContext.hpp" // the worker-side wire scope
#include "geneva/GenevaHelperFunctions.hpp"       // minOnlyTransformedFitness
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GProblemStoreT.hpp"
#include "geneva/oa/GParentChildPersonalityTraits.hpp" // the parent id the cross-over keeps

#include "common/GSerializableFunctionObjectT.hpp" // the pre-processor of process(evaluation)
#include "common/testing/GTestSupport.hpp"         // eventually()
#include "geneva/individuals/GBenchmarkFunctions.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp" // GSphereConstraint

#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"             // the error reports of the batch path
#include "courtier/GConsumerRegistry.hpp" // the process consumer of an algorithm
#include "courtier/GCourtierEnums.hpp"    // the files of the batch consumer and the program backend
#include "courtier/GLauncherT.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/batch/GBatchConsumerT.hpp" // the batch path, on a host stand-in backend
#include "courtier/batch/GMarshallerProviderT.hpp"
#include "courtier/batch/GProgramBackendT.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeMarshallerT.hpp"
#include "geneva/oa/GAdaption.hpp" // makeAdaptionConfig
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/testing/GBatchParityTests.hpp"

#include "GOptimizationAlgorithmBaseTestAccess.hpp" // populationOf()

using namespace Gem::Geneva; // ActivityMode, serializationMode helpers
using namespace Gem::Geneva::Genome;
using Catch::Approx;

namespace Gem::Tests {

/******************************************************************************/
/**
 * A minimal flat individual: a sphere over its double channel, with optional int32
 * and bool channels so the parameter-count cache can be exercised across channels. Adds no data members,
 * so clone/load/compare come from the CRTP base + GGenome.
 */
class GNewSphere : public GGenomeT<GNewSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "NewSphere";

    GNewSphere() {
        buildGenome(3, 2, 4);
    }
    GNewSphere(std::size_t nd, std::size_t ni, std::size_t nb) {
        buildGenome(nd, ni, nb);
    }

    /** @brief Rebuilds this individual's genome with a different structure (re-keys the count cache). */
    void rebuild(std::size_t nd, std::size_t ni, std::size_t nb) {
        buildGenome(nd, ni, nb);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {std::ranges::fold_left(
            v | std::views::transform([](double x) { return x * x; }),
            0.,
            std::plus{}
        )};
    }

private:
    void buildGenome(std::size_t nd, std::size_t ni, std::size_t nb) {
        GGenomeBuilder b;
        b.add<double>(nd, Genome::Bounds{-10., 10.})
            .init(1.0); // structure only; the adaptor lives on the OA config
        if(ni > 0) {
            b.add<std::int32_t>(ni, Genome::Bounds{-5, 5});
        }
        if(nb > 0) {
            b.add<bool>(nb).separateGroups();
        }
        this->setGenome(b.build());
    }
};

} // namespace Gem::Tests

using Gem::Tests::GNewSphere;

namespace Gem::Tests {

/******************************************************************************/
/**
 * A single-criterion flat individual (a sphere over three doubles) evaluated through its virtual
 * evaluate(), for the cases that compare the results of the evaluation paths of process().
 */
class GSeamSphere : public GGenomeT<GSeamSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "SeamSphere";

    GSeamSphere() {
        GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-10., 10.}).init(1.0); // structure only
        this->setGenome(b.build());
    }

protected:
    /** @brief The evaluation hook: the sum of squares of the genome's external parameters (size-1 vector). */
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {std::ranges::fold_left(
            v | std::views::transform([](double x) { return x * x; }),
            0.,
            std::plus{}
        )};
    }
};

/******************************************************************************/
/**
 * A three-criterion flat individual evaluated through its virtual evaluate(), which returns the full
 * raw result vector (main criterion first), for the cases that check how the secondary results of
 * each evaluation path of process() are stored.
 */
class GSeamMulti : public GGenomeT<GSeamMulti> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "SeamMulti";

    GSeamMulti() {
        GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-10., 10.}).init(1.0); // structure only
        this->setGenome(b.build());
        this->setNumberOfResults(3); // three evaluation criteria
    }

protected:
    /**
     * @brief The evaluation hook: one distinguishable criterion per parameter (main result first), returned
     * as the full raw result vector.
     */
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return std::vector<double>{
            v.at(0) * v.at(0),
            2. * v.at(1) * v.at(1),
            3. * v.at(2) * v.at(2)
        };
    }
};

} // namespace Gem::Tests

using Gem::Tests::GSeamMulti;
using Gem::Tests::GSeamSphere;

/******************************************************************************/
TEST_CASE("GGenome: a fresh flat individual evaluates and reaches PROCESSED", "[candidate]") {
    GNewSphere ind(3, 0, 0); // 3 doubles, all initialised to 1.0

    // setGenome() marks the item due for processing.
    REQUIRE(ind.is_due_for_processing());

    const auto first = ind.process();

    CHECK(ind.is_processed());
    // sum of squares of three 1.0 values == 3.0
    CHECK(first.rawFitness() == Approx(3.0));
    CHECK(ind.rawFitness(0) == Approx(3.0));
    CHECK(ind.transformedFitness(0) == Approx(3.0)); // SIMPLE: transformed == raw
}

/******************************************************************************/
// The output operator of GFunctionIndividual writes to the stream it is given, not to std::cout,
// so printing an individual into a file or a string produces its dump.
TEST_CASE(
    "GFunctionIndividual: operator<< writes to the stream it is given",
    "[candidate][print]"
) {
    Individuals::GFunctionIndividual ind; // the default demo function, the parabola
    GGenomeBuilder b;
    b.add<double>(2, Genome::Bounds{-10., 10.}).init(1.0);
    ind.setGenome(b.build());
    ind.process();
    REQUIRE(ind.is_processed());

    std::ostringstream direct;
    direct << ind;
    CHECK_THAT(direct.str(), Catch::Matchers::ContainsSubstring("Raw fitness: "));
    CHECK_THAT(direct.str(), Catch::Matchers::ContainsSubstring("1: 1"));

    std::ostringstream via_pointer;
    via_pointer << std::make_unique<Individuals::GFunctionIndividual>(ind);
    CHECK(via_pointer.str() == direct.str());
}

/******************************************************************************/
// The pointer overload of GFunctionIndividual's output operator dereferenced its argument without a
// check, so printing an empty pointer (e.g. the result of a run that produced no individual) was
// undefined behaviour -- a crash in practice.
TEST_CASE(
    "GFunctionIndividual: operator<< prints an empty pointer as (null)",
    "[candidate][print]"
) {
    const std::unique_ptr<Individuals::GFunctionIndividual> empty;
    std::ostringstream out;
    out << empty;
    CHECK(out.str() == "(null)\n");
}

/******************************************************************************/
TEST_CASE("GGenome: parameterValues / setParameterValues round-trip", "[candidate]") {
    GNewSphere ind(4, 0, 0);

    auto const before = ind.parameterValues<double>();
    REQUIRE(before.size() == 4);

    std::vector<double> written{-3.5, 0.0, 2.25, 9.99};
    ind.setParameterValues<double>(written);

    auto const after = ind.parameterValues<double>();
    REQUIRE(after.size() == written.size());
    for(std::size_t i = 0; i < written.size(); ++i) {
        CHECK(after[i] == Approx(written[i]));
    }
    // Writing parameters marks the item for reprocessing.
    CHECK(ind.is_due_for_processing());
}

/******************************************************************************/
TEST_CASE("GGenome: an external evaluation result is accepted verbatim", "[candidate][external]") {
    GNewSphere ind(3, 0, 0);
    REQUIRE(ind.is_due_for_processing());

    // Inject a pre-computed raw result instead of letting evaluate() run.
    const double injected = 42.5;
    ind.process(std::vector<GIndividualProcessingResult>{GIndividualProcessingResult(injected)});

    CHECK(ind.is_processed());
    CHECK(ind.rawFitness(0) == Approx(injected));
    CHECK(ind.transformedFitness(0) == Approx(injected)); // SIMPLE
}

/******************************************************************************/
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent serialization sweep (BINARY/JSON) via the shared check_format() helper
TEST_CASE(
    "GGenome: a processed candidate round-trips its structure and results and values in "
    "BINARY/JSON",
    "[candidate][serialize]"
) {
    using Gem::Common::SerializationMode;

    GNewSphere ind(5, 2, 3);
    ind.process(); // give it results to carry across the wire

    const auto check_format = [&](SerializationMode mode) {
        GNewSphere restored;
        restored.fromString(ind.toString(mode), mode);
        // Structure preserved
        CHECK(restored.layout()->layoutId() == ind.layout()->layoutId());
        CHECK(restored.countParameters<double>() == ind.countParameters<double>());
        CHECK(restored.countParameters<std::int32_t>() == ind.countParameters<std::int32_t>());
        CHECK(restored.countParameters<bool>() == ind.countParameters<bool>());
        // Results preserved
        REQUIRE(restored.is_processed());
        CHECK(restored.rawFitness(0) == Approx(ind.rawFitness(0)));
        // Values preserved
        auto const a = ind.parameterValues<double>();
        auto const b = restored.parameterValues<double>();
        REQUIRE(a.size() == b.size());
        for(std::size_t i = 0; i < a.size(); ++i) {
            CHECK(a[i] == Approx(b[i]));
        }
    };

    check_format(SerializationMode::BINARY);
    check_format(SerializationMode::JSON);
}

/******************************************************************************/
TEST_CASE("GGenome: clone is independent of the original", "[candidate]") {
    GNewSphere ind(4, 0, 0);
    ind.process();

    auto clone = ind.clone<GNewSphere>();
    REQUIRE(clone);

    // Mutating the clone must not touch the original: guards against a clone that shares its value
    // storage with the original
    auto const before = ind.parameterValues<double>();
    clone->randomInit(ActivityMode::ALL);

    auto const orig_v = ind.parameterValues<double>();
    auto const clone_v = clone->parameterValues<double>();
    CHECK(orig_v == before);
    CHECK(orig_v != clone_v);

    // The original still holds its evaluated state; the clone has been re-randomized and is dirty.
    CHECK(ind.is_processed());
    CHECK(clone->is_due_for_processing());
}

/******************************************************************************/
TEST_CASE(
    "GGenome: countParameters is cached and re-keyed on layout change",
    "[candidate][cache]"
) {
    GNewSphere ind(3, 2, 4); // 3 doubles, 2 int32, 4 bool, 0 float

    SECTION("counts are correct and stable across repeated queries (cache hit)") {
        for(int rep = 0; rep < 3; ++rep) {
            CHECK(ind.countParameters<double>() == 3u);
            CHECK(ind.countParameters<float>() == 0u);
            CHECK(ind.countParameters<std::int32_t>() == 2u);
            CHECK(ind.countParameters<bool>() == 4u);
            CHECK(ind.countFpParameters() == 3u);
        }
    }

    SECTION("the cache is invalidated when the genome's layout changes") {
        // Prime the cache for the original structure.
        REQUIRE(ind.countParameters<double>() == 3u);
        REQUIRE(ind.countParameters<std::int32_t>() == 2u);
        REQUIRE(ind.countParameters<bool>() == 4u);

        // Install a structurally different layout: counts must follow.
        ind.rebuild(5, 0, 1);
        CHECK(ind.countParameters<double>() == 5u);
        CHECK(ind.countParameters<std::int32_t>() == 0u);
        CHECK(ind.countParameters<bool>() == 1u);

        // Restore a structure identical to the original: counts must match it again (re-keying works,
        // and a recycled layout address cannot alias because the cache pins the layout it is keyed to).
        ind.rebuild(3, 2, 4);
        CHECK(ind.countParameters<double>() == 3u);
        CHECK(ind.countParameters<std::int32_t>() == 2u);
        CHECK(ind.countParameters<bool>() == 4u);
    }

    SECTION("the cache is re-keyed when another layout is loaded") {
        GNewSphere other(1, 1, 1);
        // Prime both caches with their own structures.
        REQUIRE(other.countParameters<double>() == 1u);
        REQUIRE(ind.countParameters<double>() == 3u);

        // load() copies ind's layout into other: its cache must follow, not report its old counts
        other.load(ind);
        CHECK(other.countParameters<double>() == 3u);
        CHECK(other.countParameters<std::int32_t>() == 2u);
        CHECK(other.countParameters<bool>() == 4u);

        // A clone counts the parameters of its own layout
        auto const cloned = ind.clone<GNewSphere>();
        CHECK(cloned->countParameters<double>() == 3u);
        CHECK(cloned->countParameters<std::int32_t>() == 2u);
        CHECK(cloned->countParameters<bool>() == 4u);
    }
}

/******************************************************************************/
/**
 * A concrete individual evaluates at the single call site through its virtual evaluate(), the one
 * evaluation hook. Dispatch is by the vtable: no per-instance thunk,
 * no factory install.
 */
TEST_CASE(
    "GGenome: a single-criterion individual evaluates via evaluate()",
    "[candidate][evaluator]"
) {
    GSeamSphere a;
    a.setParameterValues<double>(std::vector<double>{2.0, -3.0, 4.0}); // sum of squares == 29
    CHECK(a.process().rawFitness() == Approx(29.0));

    GNewSphere b(3, 0, 0); // three doubles initialised to 1.0 -> sum of squares == 3
    CHECK(b.process().rawFitness() == Approx(3.0));
}

/******************************************************************************/
/**
 * evaluate() returns the full raw result vector, so every criterion of a multi-criterion individual
 * is populated from the one return value (runEvaluation_ writes the secondaries).
 */
TEST_CASE(
    "GGenome: member evaluate() populates all criteria (multi-criterion)",
    "[candidate][evaluator]"
) {
    GSeamMulti ind;
    ind.setParameterValues<double>(
        std::vector<double>{2.0, 3.0, 4.0}
    ); // criteria: {4, 2*9=18, 3*16=48}
    REQUIRE(ind.numberOfResults() == 3u);
    ind.process();

    CHECK(ind.rawFitness(0) == Approx(4.0));
    CHECK(ind.rawFitness(1) == Approx(18.0));
    CHECK(ind.rawFitness(2) == Approx(48.0));
}

/******************************************************************************/
/**
 * Dispatch is by vtable, so a clone -- and, by the same mechanism, a deserialized copy on an MPI
 * worker / from a checkpoint -- evaluates correctly with NO thunk to re-install. The evaluator is
 * intrinsic to the type.
 */
TEST_CASE("GGenome: a cloned individual evaluates via the vtable", "[candidate][evaluator]") {
    GSeamSphere parent;
    parent.setParameterValues<double>(std::vector<double>{1.0, 2.0, 2.0}); // 1+4+4 == 9

    auto child = parent.clone<GSeamSphere>();
    REQUIRE(child);
    CHECK(child->process().rawFitness() == Approx(9.0));
}

/******************************************************************************/
/**
 * The load-once problem store: fills exactly once, reads immutably, and refuses a read-before-load.
 */
TEST_CASE("GProblemStoreT: loads once and reads immutably", "[candidate][store]") {
    Gem::Geneva::Genome::GProblemStoreT<std::vector<double>> store;

    CHECK_FALSE(store.loaded());
    CHECK_THROWS(store.get()); // read before load is a programming error

    int fill_count = 0;
    const auto fill = [&fill_count] {
        ++fill_count;
        return std::vector<double>{1.5, 2.5, 3.5};
    };

    store.ensureLoaded(fill);
    REQUIRE(store.loaded());
    REQUIRE(fill_count == 1);
    CHECK(store.get() == std::vector<double>{1.5, 2.5, 3.5});

    // A second ensureLoaded() is a no-op: the payload is immutable after the first fill.
    store.ensureLoaded([] { return std::vector<double>{9.9}; });
    CHECK(fill_count == 1);
    CHECK(store.get() == std::vector<double>{1.5, 2.5, 3.5});
}

/******************************************************************************/
/**
 * A result that is not a number is an evaluation error, like an exception thrown by evaluate(),
 * not the fitness of a processed individual: no comparison orders a NaN, so every sort of a
 * population by fitness would be undefined from then on.
 */
namespace Gem::Tests {

class GNaNSphere : public GGenomeT<GNaNSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "NaNSphere";

    GNaNSphere() {
        GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-10., 10.}).init(1.0);
        this->setGenome(b.build());
    }

protected:
    /** @brief A fitness function that divides zero by zero, as a simulation may for some input. */
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {std::numeric_limits<double>::quiet_NaN()};
    }
};

} // namespace Gem::Tests

TEST_CASE("GGenome: a result that is not a number is an evaluation error", "[candidate][status]") {
    Gem::Tests::GNaNSphere ind;
    REQUIRE(ind.is_due_for_processing());

    CHECK_THROWS_AS(ind.process(), Gem::Courtier::GProcessingException);
    CHECK(ind.has_errors());
    CHECK_FALSE(ind.is_processed());
    // The NaN is not readable as a result: an individual that is not processed has none
    CHECK_THROWS(ind.rawFitness(0));

    // The same holds for a result computed elsewhere and handed in
    Gem::Tests::GNaNSphere external;
    CHECK_THROWS_AS(
        external.process([](const Gem::Geneva::Genome::GGenome &) {
            return std::vector<double>{std::numeric_limits<double>::quiet_NaN()};
        }),
        Gem::Courtier::GProcessingException
    );
    CHECK(external.has_errors());
}

TEST_CASE(
    "GGenome: an infinite result has a transformed fitness that can be ordered",
    "[candidate][status]"
) {
    // An infinite result of the worst side is kept, and under every evaluation policy and direction its
    // transformed and min-only fitness are numbers too. Guards against the sigmoid turning it into
    // NaN (infinity divided by infinity), which no sort by fitness can order.
    double const inf = std::numeric_limits<double>::infinity();
    for(auto const policy :
        {EvaluationPolicy::SIMPLE,
         EvaluationPolicy::WORST_CASE_FOR_INVALID,
         EvaluationPolicy::SIGMOID}) {
        for(auto const m : {MaxMode::MINIMIZE, MaxMode::MAXIMIZE}) {
            double const raw = m == MaxMode::MINIMIZE ? inf : -inf; // the worst side
            GNewSphere ind(2, 0, 0);
            ind.settings().eval_policy = policy;
            ind.settings().max_mode = m;
            REQUIRE_NOTHROW(ind.process([raw](const Gem::Geneva::Genome::GGenome &) {
                return std::vector<double>{raw};
            }));
            CHECK(ind.rawFitness(0) == raw);
            double const expected = (policy == EvaluationPolicy::SIGMOID)
                                      ? std::copysign(ind.settings().barrier, raw)
                                      : raw;
            CHECK(ind.transformedFitness(0) == expected);
            CHECK_FALSE(std::isnan(minOnlyTransformedFitness(ind)));
        }
    }
}

/******************************************************************************/
/**
 * The best value possible can be replaced by no other, so that a mistake in evaluate() (the logarithm of
 * 0, an error code with the wrong sign) would be the result of the run.
 */
namespace Gem::Tests {

/** @brief Returns the results it was given */
class GGivenResults : public GGenomeT<GGivenResults> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GivenResults";

    explicit GGivenResults(std::vector<double> results = {0.})
      : results_(std::move(results)) {
        GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-10., 10.}).init(1.0);
        this->setGenome(b.build());
        this->setNumberOfResults(results_.size());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return results_;
    }

private:
    std::vector<double> results_; ///< Test scaffolding, no part of the individual
};

/** @brief The results as they are handed in from elsewhere */
std::vector<GIndividualProcessingResult> handedIn(std::vector<double> const &raw) {
    std::vector<GIndividualProcessingResult> results;
    results.reserve(raw.size());
    for(double const x : raw) {
        results.emplace_back(x);
    }
    return results;
}

} // namespace Gem::Tests

TEST_CASE("GGenome: the best value possible is an evaluation error", "[candidate][status]") {
    // Guards against a run whose result is a mistake of evaluate() that no candidate can replace.
    using Catch::Matchers::ContainsSubstring;
    using Gem::Courtier::GProcessingException;
    double const inf = std::numeric_limits<double>::infinity();
    double const largest = std::numeric_limits<double>::max();
    auto const m = GENERATE(MaxMode::MINIMIZE, MaxMode::MAXIMIZE);
    double const sign = m == MaxMode::MINIMIZE ? 1. : -1.; // of the worst side
    std::string const direction = m == MaxMode::MINIMIZE ? "when minimizing" : "when maximizing";
    double const size = GENERATE_COPY(inf, largest);
    std::size_t const n = GENERATE(1UZ, 3UZ);
    CAPTURE(direction, size, n);

    auto const individual = [m](std::vector<double> const &raw) {
        auto ind = std::make_unique<Gem::Tests::GGivenResults>(raw);
        ind->settings().max_mode = m;
        return ind;
    };
    for(std::size_t k = 0; k < n; ++k) { // the criterion that has the value
        std::vector<double> best(n, 1.);
        best[k] = -sign * size;
        std::string const named = "Result " + std::to_string(k) + " of the evaluation is ";

        auto const evaluated = individual(best);
        CHECK_THROWS_WITH(
            evaluated->process(),
            ContainsSubstring(named) && ContainsSubstring(direction) &&
                ContainsSubstring("worstCase()")
        );
        CHECK(evaluated->has_errors());
        CHECK_FALSE(evaluated->is_processed());

        auto const by_function = individual(best);
        CHECK_THROWS_AS(
            by_function->process([&best](const GGenome &) { return best; }),
            GProcessingException
        );
        auto const with_results = individual(best);
        CHECK_THROWS_AS(with_results->process(Gem::Tests::handedIn(best)), GProcessingException);
        // As a batch (a GPU, an external program) completes it
        auto const in_batch = individual(best);
        in_batch->beginProcessing();
        CHECK_THROWS_AS(
            in_batch->completeProcessing(Gem::Tests::handedIn(best)),
            GProcessingException
        );
        CHECK(in_batch->has_errors());

        // The worst side is a result
        std::vector<double> worst(n, 1.);
        worst[k] = sign * size;
        auto const without_value = individual(worst);
        CHECK_NOTHROW(without_value->process());
        CHECK(without_value->rawFitness(k) == sign * size);
    }
}

/******************************************************************************/
/**
 * Cross-over asks for a position between two values only in a channel that has two values or
 * more: the request throws for a channel with a single value, so an individual with one boolean
 * beside its doubles would end an evolutionary algorithm with amalgamation in the first cross-over.
 */
namespace Gem::Tests {

class GOneBoolSphere : public GGenomeT<GOneBoolSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GOneBoolSphere";

    GOneBoolSphere() {
        GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-10., 10.}).init(1.0);
        b.add<bool>().init(true);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {(v.at(0) * v.at(0)) + (v.at(1) * v.at(1)) + (v.at(2) * v.at(2))};
    }
};

} // namespace Gem::Tests

TEST_CASE("GGenome: cross-over with a single value of one type", "[candidate]") {
    Gem::Tests::GOneBoolSphere const a;
    Gem::Tests::GOneBoolSphere b;
    b.setParameterValues<double>(std::vector<double>{2., 2., 2.});
    b.setParameterValues<bool>(std::vector<bool>{false});

    std::unique_ptr<Gem::Geneva::Genome::GGenome> child;
    REQUIRE_NOTHROW(child = a.crossOverWith(b));
    REQUIRE(child);

    // The doubles are a head of a and a tail of b; the single boolean has no position to cross at
    // and stays that of a
    auto const d = child->parameterValues<double>();
    REQUIRE(d.size() == 3);
    CHECK(d.at(0) == 1.);
    CHECK(d.at(2) == 2.);
    auto const flags = child->parameterValues<bool>();
    REQUIRE(flags.size() == 1);
    CHECK(flags.at(0) == true);
}

/******************************************************************************/
// process(evaluation): the evaluation a caller supplies is called where process() would call
// evaluate(), inside the processing lifecycle (precondition, pre-processing, feasibility gate,
// timing, exception funneling).

namespace Gem::Tests {

/**
 * @brief What the cases of process(evaluation) observe: the calls of GCountingSphere::evaluate()
 * and the order in which the pre-processor and the supplied evaluation ran.
 */
struct SuppliedEvaluationLog {
    std::size_t evaluate_calls = 0;
    std::vector<std::string> order;
};
// Observed by single-threaded test cases only.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
SuppliedEvaluationLog supplied_evaluation_log;

/**
 * A single-criterion flat individual (three doubles, all 1.0) whose evaluate() counts its calls in
 * suppliedEvaluationLog, so a case can prove that process(evaluation) did not call it.
 */
class GCountingSphere : public GGenomeT<GCountingSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GCountingSphere";

    GCountingSphere() {
        GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-10., 10.}).init(1.0); // structure only
        this->setGenome(b.build());
    }

protected:
    /** @brief Counts the call; the sum of squares of the double channel. */
    [[nodiscard]] std::vector<double> evaluate() const override {
        ++supplied_evaluation_log.evaluate_calls;
        auto const v = this->parameterValues<double>();
        return {std::ranges::fold_left(
            v | std::views::transform([](double x) { return x * x; }),
            0.,
            std::plus{}
        )};
    }
};

/** @brief A pre-processor that assigns 2.0 to every double parameter and logs "pre". */
class GParameterSettingPreProcessor : public Gem::Common::GSerializableFunctionObjectT<GGenome> {
public:
    GParameterSettingPreProcessor() = default;

protected:
    bool process_(GGenome &p) override {
        supplied_evaluation_log.order.emplace_back("pre");
        p.setParameterValues<double>(std::vector<double>(p.countParameters<double>(), 2.0));
        return true;
    }

private:
    [[nodiscard]] Gem::Common::GSerializableFunctionObjectT<GGenome> *clone_() const override {
        // The raw return is the clone_() contract.
        return new GParameterSettingPreProcessor(*this);
    }
};

} // namespace Gem::Tests

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- a section per lifecycle rule
TEST_CASE(
    "GGenome: process(evaluation) calls the supplied evaluation inside the processing lifecycle",
    "[candidate][evaluation]"
) {
    using Gem::Courtier::GProcessingException;
    using Gem::Courtier::ProcessingStatus;
    using Gem::Tests::GCountingSphere;
    using Gem::Tests::supplied_evaluation_log;

    supplied_evaluation_log = {};
    std::size_t evaluation_calls = 0;

    GCountingSphere ind;
    ind.set_processing_status(ProcessingStatus::DO_PROCESS);
    REQUIRE(ind.is_due_for_processing());

    SECTION("the evaluation is used") {
        ind.process([&evaluation_calls](const GGenome &) {
            ++evaluation_calls;
            return std::vector<double>{42.};
        });
        CHECK(ind.processingStatus() == ProcessingStatus::PROCESSED);
        CHECK(ind.rawFitness(0) == 42.);
        CHECK(evaluation_calls == 1);
        CHECK(supplied_evaluation_log.evaluate_calls == 0);
    }

    SECTION("pre-processing comes first") {
        ind.registerPreProcessor(std::make_unique<Gem::Tests::GParameterSettingPreProcessor>());
        std::vector<double> seen;
        ind.process([&seen](const GGenome &candidate) {
            supplied_evaluation_log.order.emplace_back("evaluation");
            seen = candidate.parameterValues<double>();
            return std::vector<double>{1.};
        });
        CHECK(seen == std::vector<double>(3, 2.0));
        CHECK(supplied_evaluation_log.order == std::vector<std::string>{"pre", "evaluation"});
    }

    SECTION("the feasibility gate") {
        // All parameters are 1.0: the norm sqrt(3) lies outside a sphere of radius 0.5.
        ind.addConstraint(Gem::Geneva::Individuals::GSphereConstraint(0.5));
        ind.settings().eval_policy = EvaluationPolicy::WORST_CASE_FOR_INVALID;
        CHECK_NOTHROW(ind.process([&evaluation_calls](const GGenome &) {
            ++evaluation_calls;
            return std::vector<double>{1.};
        }));
        CHECK(evaluation_calls == 0);
        CHECK(ind.rawFitness(0) == ind.worstCase());
    }

    SECTION("the timing") {
        ind.process([](const GGenome &) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            return std::vector<double>{1.};
        });
        CHECK(std::get<1>(ind.processingTimes()) >= 0.02);
    }

    SECTION("an exception") {
        CHECK_THROWS_AS(
            ind.process([](const GGenome &) -> std::vector<double> {
                throw std::runtime_error("injected");
            }),
            GProcessingException
        );
        CHECK(ind.processingStatus() == ProcessingStatus::EXCEPTION_CAUGHT);
        CHECK(ind.storedErrorDescriptions().contains("injected"));
    }

    SECTION("a wrong number of results") {
        CHECK_THROWS_AS(
            ind.process([](const GGenome &) { return std::vector<double>{1., 2.}; }),
            GProcessingException
        );
        CHECK(ind.processingStatus() == ProcessingStatus::EXCEPTION_CAUGHT);
    }

    SECTION("an empty evaluation") {
        CHECK_THROWS_AS(ind.process(GGenome::evaluation_function{}), Gem::Common::GException);
        CHECK(ind.processingStatus() == ProcessingStatus::DO_PROCESS);
    }

    SECTION("an item that is not due") {
        ind.set_processing_status(ProcessingStatus::UNPROCESSED);
        CHECK_THROWS(ind.process([&evaluation_calls](const GGenome &) {
            ++evaluation_calls;
            return std::vector<double>{1.};
        }));
        CHECK(evaluation_calls == 0);
    }
}

/******************************************************************************/
// The batch path: a batch is evaluated by a backend at once, between the marshaller's pack() and
// unpack(). It keeps the processing contract of the CPU path: the pre-processor runs before the
// backend sees the values, the processing time covers the evaluation of the batch, the
// post-processor runs on the evaluated item, and an item whose processing fails fails alone.

namespace Gem::Tests {

/**
 * @brief A host stand-in for a backend: the fitness of an item is the sum of squares of its row.
 * It logs "device" and stays inside evaluate() for 20 ms.
 */
class GSumOfSquaresBackend final : public Gem::Courtier::Batch::GEvaluationBackendIT<double> {
public:
    void initialize(const Gem::Courtier::Batch::GMarshallerBase & /*marshaller*/) override {
        /* nothing to prepare */
    }

    void evaluate(const Gem::Courtier::Batch::BatchView<double> &batch) override {
        supplied_evaluation_log.order.emplace_back("device");
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        for(std::size_t i = 0; i < batch.n_items; ++i) {
            double sum = 0.;
            for(const double x : batch.parameters.subspan(i * batch.dim, batch.dim)) {
                sum += x * x;
            }
            batch.results[i] = sum;
        }
    }

    [[nodiscard]] std::string name() const override {
        return "sum-of-squares";
    }
};

/** @brief A post-processor that logs "post" and whether the item was already processed. */
class GLoggingPostProcessor : public Gem::Common::GSerializableFunctionObjectT<GGenome> {
public:
    GLoggingPostProcessor() = default;

protected:
    bool process_(GGenome &p) override {
        supplied_evaluation_log.order.emplace_back(p.is_processed() ? "post" : "post-unprocessed");
        return true;
    }

private:
    [[nodiscard]] Gem::Common::GSerializableFunctionObjectT<GGenome> *clone_() const override {
        // The raw return is the clone_() contract.
        return new GLoggingPostProcessor(*this);
    }
};

/** @brief A backend that fails: evaluate() throws. */
class GFailingBackend final : public Gem::Courtier::Batch::GEvaluationBackendIT<double> {
public:
    void initialize(const Gem::Courtier::Batch::GMarshallerBase & /*marshaller*/) override {
        /* nothing to prepare */
    }

    void evaluate(const Gem::Courtier::Batch::BatchView<double> & /*batch*/) override {
        throw std::runtime_error("device failed");
    }

    [[nodiscard]] std::string name() const override {
        return "failing";
    }
};

/** @brief A post-processor that stays inside for 200 ms. */
class GSlowPostProcessor : public Gem::Common::GSerializableFunctionObjectT<GGenome> {
public:
    GSlowPostProcessor() = default;

protected:
    bool process_(GGenome & /*p*/) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        return true;
    }

private:
    [[nodiscard]] Gem::Common::GSerializableFunctionObjectT<GGenome> *clone_() const override {
        // The raw return is the clone_() contract.
        return new GSlowPostProcessor(*this);
    }
};

/** @brief A pre-processor that installs a genome with one more parameter. */
class GGrowingPreProcessor : public Gem::Common::GSerializableFunctionObjectT<GGenome> {
public:
    GGrowingPreProcessor() = default;

protected:
    bool process_(GGenome &p) override {
        GGenomeBuilder b;
        b.add<double>(p.countParameters<double>() + 1, Genome::Bounds{-10., 10.}).init(1.0);
        p.setGenome(b.build());
        return true;
    }

private:
    [[nodiscard]] Gem::Common::GSerializableFunctionObjectT<GGenome> *clone_() const override {
        // The raw return is the clone_() contract.
        return new GGrowingPreProcessor(*this);
    }
};

/** @brief A pre-processor that takes its item out of processing. */
class GUnsubmittingPreProcessor : public Gem::Common::GSerializableFunctionObjectT<GGenome> {
public:
    GUnsubmittingPreProcessor() = default;

protected:
    bool process_(GGenome &p) override {
        p.mark_as_ignorable();
        return true;
    }

private:
    [[nodiscard]] Gem::Common::GSerializableFunctionObjectT<GGenome> *clone_() const override {
        // The raw return is the clone_() contract.
        return new GUnsubmittingPreProcessor(*this);
    }
};

/**
 * @brief A marshaller that writes the results of a batch back through process(result) instead of
 * completing the begun processing.
 */
class GProcessWritingMarshaller final : public Gem::Geneva::GGenomeMarshallerT<double> {
public:
    void unpack(
        std::span<const item_ptr> items,
        const Gem::Courtier::Batch::BatchView<double> &batch,
        double /*evaluation_time*/
    ) const override {
        for(std::size_t i = 0; i < items.size(); ++i) {
            items[i]->process(
                std::vector<GIndividualProcessingResult>{
                    GIndividualProcessingResult(batch.results[i])
                }
            );
        }
    }
};

/**
 * @brief Unpacks one result per item, and no failure, into @p items through @p marshaller
 * @param marshaller The marshaller
 * @param items The batch, packed by @p marshaller
 * @param results One result per item
 */
void unpackOneEach(
    const Gem::Courtier::Batch::GEvaluationMarshallerIT<GGenome, double> &marshaller,
    std::span<const std::unique_ptr<GGenome>> items,
    std::vector<double> results
) {
    std::vector<std::string> failures(items.size());
    marshaller.unpack(
        items,
        Gem::Courtier::Batch::BatchView<double>{
            .parameters = {},
            .n_items = items.size(),
            .dim = 0,
            .constants = {},
            .results = results,
            .n_results = 1,
            .failures = failures
        },
        0.
    );
}

/** @brief A pre- or post-processor that throws. */
class GThrowingProcessor : public Gem::Common::GSerializableFunctionObjectT<GGenome> {
public:
    GThrowingProcessor() = default;

protected:
    bool process_(GGenome & /*p*/) override {
        throw std::runtime_error("processor failed");
    }

private:
    [[nodiscard]] Gem::Common::GSerializableFunctionObjectT<GGenome> *clone_() const override {
        // The raw return is the clone_() contract.
        return new GThrowingProcessor(*this);
    }
};

/** @brief A log target that counts the error reports (GEM_ERROR) that contain a text */
class GErrorReportCounter : public Gem::Common::GBaseLogTarget {
public:
    explicit GErrorReportCounter(std::string text)
      : text_(std::move(text)) {
    }
    void log(
        std::string const &message,
        Gem::Common::LogType severity,
        std::string const & /* source */
    ) const override {
        if(severity == Gem::Common::LogType::ERROR_REPORT && message.contains(text_)) {
            ++count;
        }
    }
    mutable std::atomic<std::size_t> count{0};

private:
    std::string text_;
};

} // namespace Gem::Tests

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- a section per lifecycle rule
TEST_CASE(
    "GGenome: the batch path keeps the processing contract of the CPU path",
    "[candidate][batch]"
) {
    using Gem::Courtier::ProcessingStatus;
    using Gem::Tests::GCountingSphere;
    using Gem::Tests::supplied_evaluation_log;

    supplied_evaluation_log = {};
    std::vector<std::unique_ptr<GGenome>> batch;
    batch.reserve(3);
    for(int i = 0; i < 3; ++i) {
        batch.push_back(std::make_unique<GCountingSphere>());
    }

    using Gem::Courtier::GSubmissionPolicy;
    using Gem::Courtier::Batch::GBatchConsumerT;
    GBatchConsumerT<GGenome, double> consumer(
        std::make_unique<GGenomeMarshallerT<double>>(),
        std::make_unique<Gem::Tests::GSumOfSquaresBackend>()
    );

    SECTION("the pre-processor runs before the backend, the post-processor after it") {
        for(auto &item : batch) {
            item->registerPreProcessor(
                std::make_unique<Gem::Tests::GParameterSettingPreProcessor>()
            );
            item->registerPostProcessor(std::make_unique<Gem::Tests::GLoggingPostProcessor>());
        }
        consumer.processBatch(batch, GSubmissionPolicy::allValues());

        CHECK(
            supplied_evaluation_log.order ==
            std::vector<std::string>{"pre", "pre", "pre", "device", "post", "post", "post"}
        );
        for(const auto &item : batch) {
            CHECK(item->processingStatus() == ProcessingStatus::PROCESSED);
            CHECK(item->rawFitness(0) == 12.); // the backend saw the pre-processed 2.0, not 1.0
            CHECK(std::get<1>(item->processingTimes()) >= 0.02); // covers the batch's evaluation
        }
        CHECK(supplied_evaluation_log.evaluate_calls == 0);
    }

    SECTION("the processing time is the batch's evaluation, not the other items' processing") {
        // Each post-processor takes 200 ms; a window per item from its own pre- to its own
        // post-processing would count the post-processors of the items before it (0.2 s, 0.4 s).
        for(auto &item : batch) {
            item->registerPostProcessor(std::make_unique<Gem::Tests::GSlowPostProcessor>());
        }
        consumer.processBatch(batch, GSubmissionPolicy::allValues());
        for(const auto &item : batch) {
            CHECK(item->processingStatus() == ProcessingStatus::PROCESSED);
            CHECK(std::get<1>(item->processingTimes()) >= 0.02);
            CHECK(std::get<1>(item->processingTimes()) < 0.19);
            CHECK(std::get<2>(item->processingTimes()) >= 0.2);
        }
    }

    SECTION("a pre-processor that changes the dimension is refused before the buffer is written") {
        batch[0]->registerPreProcessor(std::make_unique<Gem::Tests::GGrowingPreProcessor>());
        for(auto &item : batch) {
            item->set_processing_status(ProcessingStatus::DO_PROCESS);
        }
        const GGenomeMarshallerT<double> marshaller;
        std::vector<double> params;
        CHECK_THROWS_WITH(
            marshaller.pack(batch, params),
            Catch::Matchers::ContainsSubstring("must not change the number of parameters")
        );
    }

    SECTION("results written back through process() are refused on a begun item") {
        for(auto &item : batch) {
            item->registerPreProcessor(
                std::make_unique<Gem::Tests::GParameterSettingPreProcessor>()
            );
            item->set_processing_status(ProcessingStatus::DO_PROCESS);
        }
        const Gem::Tests::GProcessWritingMarshaller marshaller;
        std::vector<double> params;
        marshaller.pack(batch, params);
        CHECK_THROWS_AS(
            Gem::Tests::unpackOneEach(marshaller, batch, std::vector<double>(3, 12.)),
            Gem::Common::GException
        );
        CHECK(
            supplied_evaluation_log.order == std::vector<std::string>{"pre", "pre", "pre"}
        ); // not run a second time
        CHECK(batch[0]->processingStatus() == ProcessingStatus::DO_PROCESS);
        CHECK_NOTHROW(batch[0]->completeProcessing({GIndividualProcessingResult(12.)}));
    }

    SECTION("a failing backend fails the items; they are begun again when resubmitted") {
        GBatchConsumerT<GGenome, double> failing(
            std::make_unique<GGenomeMarshallerT<double>>(),
            std::make_unique<Gem::Tests::GFailingBackend>()
        );
        for(auto &item : batch) {
            item->registerPreProcessor(
                std::make_unique<Gem::Tests::GParameterSettingPreProcessor>()
            );
        }
        const Gem::Courtier::GBatchOutcome outcome =
            failing.processBatch(batch, GSubmissionPolicy::allValues());
        CHECK(outcome.count(Gem::Courtier::SlotState::ERROR_REPORTED) == batch.size());
        for(const auto &slot : outcome.slots) {
            REQUIRE(slot.attempts.size() == 1);
            CHECK_THAT(
                slot.attempts.front().message,
                Catch::Matchers::ContainsSubstring("device failed")
            );
        }
        for(const auto &item : batch) {
            CHECK(item->processingStatus() == ProcessingStatus::EXCEPTION_CAUGHT);
        }

        // Un-submitted and submitted again, an item is not begun any more
        for(auto &item : batch) {
            item->set_processing_status(ProcessingStatus::DO_PROCESS);
        }
        batch[0]->set_processing_status(ProcessingStatus::UNPROCESSED);
        batch[0]->set_processing_status(ProcessingStatus::DO_PROCESS);
        CHECK_THROWS_AS(
            batch[0]->completeProcessing({GIndividualProcessingResult(3.)}),
            Gem::Common::GException
        );

        // A working backend processes the resubmitted batch: each item is begun anew
        supplied_evaluation_log = {};
        consumer.processBatch(batch, GSubmissionPolicy::allValues());
        CHECK(
            supplied_evaluation_log.order == std::vector<std::string>{"pre", "pre", "pre", "device"}
        );
        for(const auto &item : batch) {
            CHECK(item->processingStatus() == ProcessingStatus::PROCESSED);
        }
    }

    SECTION("an item whose pre- or post-processor throws fails alone") {
        // On the marshaller directly, whose rule this is
        batch[0]->registerPreProcessor(std::make_unique<Gem::Tests::GThrowingProcessor>());
        batch[1]->registerPostProcessor(std::make_unique<Gem::Tests::GThrowingProcessor>());
        for(auto &item : batch) {
            item->set_processing_status(ProcessingStatus::DO_PROCESS);
        }
        const GGenomeMarshallerT<double> marshaller;
        std::vector<double> params;
        // Each failure ends its item's task in the marshaller, which reports it once
        const auto reports = std::make_shared<Gem::Tests::GErrorReportCounter>("processor failed");
        GEM_LOGGER.addLogTarget(reports);
        CHECK_NOTHROW(marshaller.pack(batch, params));
        CHECK(params == std::vector<double>(9, 1.));
        CHECK_NOTHROW(
            Gem::Tests::unpackOneEach(marshaller, batch, std::vector<double>{-1., 3., 3.})
        );
        GEM_LOGGER.resetLogTargets();
        CHECK(reports->count == 2);

        CHECK(batch[0]->processingStatus() == ProcessingStatus::EXCEPTION_CAUGHT);
        CHECK(batch[0]->storedErrorDescriptions().contains("processor failed"));
        CHECK(batch[1]->processingStatus() == ProcessingStatus::EXCEPTION_CAUGHT);
        CHECK(batch[1]->storedErrorDescriptions().contains("processor failed"));
        CHECK(batch[2]->processingStatus() == ProcessingStatus::PROCESSED);
        CHECK(batch[2]->rawFitness(0) == 3.);
    }

    SECTION("a completion needs a beginning and results") {
        GGenome &item = *batch[0];
        item.set_processing_status(ProcessingStatus::DO_PROCESS);
        const std::vector<GIndividualProcessingResult> res{GIndividualProcessingResult(3.)};
        CHECK_THROWS_AS(item.completeProcessing(res), Gem::Common::GException);
        item.beginProcessing();
        CHECK_THROWS_AS(item.completeProcessing({}), Gem::Common::GException);
        CHECK(item.processingStatus() == ProcessingStatus::DO_PROCESS);
        CHECK_NOTHROW(item.completeProcessing(res));
        CHECK(item.processingStatus() == ProcessingStatus::PROCESSED);
        CHECK_THROWS_AS(item.completeProcessing(res), Gem::Common::GException); // not twice

        // A begun item that is un-submitted and submitted again must be begun again
        item.set_processing_status(ProcessingStatus::DO_PROCESS);
        item.beginProcessing();
        item.set_processing_status(ProcessingStatus::UNPROCESSED);
        item.set_processing_status(ProcessingStatus::DO_PROCESS);
        CHECK_THROWS_AS(item.completeProcessing(res), Gem::Common::GException);

        // So does a submission of a begun item that is due already (DO_PROCESS to DO_PROCESS)
        item.beginProcessing();
        item.set_processing_status(ProcessingStatus::DO_PROCESS);
        CHECK_THROWS_AS(item.completeProcessing(res), Gem::Common::GException);

        // A clone of a begun item is not begun
        item.set_processing_status(ProcessingStatus::DO_PROCESS);
        item.beginProcessing();
        auto copy = item.clone();
        CHECK(copy->processingStatus() == ProcessingStatus::DO_PROCESS);
        CHECK_THROWS_AS(copy->completeProcessing(res), Gem::Common::GException);
        CHECK_NOTHROW(item.completeProcessing(res));

        // Results adopted with markAsProcessedWith() end a begun processing: the item is refused
        // for its status, not as begun, and a new submission must be begun again
        item.set_processing_status(ProcessingStatus::DO_PROCESS);
        item.beginProcessing();
        item.markAsProcessedWith(res);
        CHECK_THROWS_WITH(
            item.process(res),
            Catch::Matchers::ContainsSubstring("Function called while processing_status_")
        );
        item.mark_as_due_for_processing();
        CHECK_THROWS_AS(item.completeProcessing(res), Gem::Common::GException);

        // So does a new submission of a begun item (e.g. its values were changed after the
        // pre-processor ran)
        item.beginProcessing();
        item.mark_as_due_for_processing();
        CHECK_THROWS_AS(item.completeProcessing(res), Gem::Common::GException);
        item.beginProcessing();
        CHECK_NOTHROW(item.completeProcessing(res));
        CHECK(item.processingStatus() == ProcessingStatus::PROCESSED);
    }
}

/******************************************************************************/
// The gather of a large batch is split over the threads of the marshaller's gather pool. Every
// item has its own row of the buffer, so the parallel gather must write what a serial one writes.

namespace Gem::Tests {

/**
 * @brief A flat individual with @p n bounded parameters of one type, double or float (a marshaller
 * packs a genome of its own scalar only), whose external values are range-folded when they are
 * gathered.
 */
class GOneChannelGenome : public GGenomeT<GOneChannelGenome> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "OneChannelGenome";

    GOneChannelGenome()
      : GOneChannelGenome(1, false) {
    }
    GOneChannelGenome(const std::size_t n, const bool of_floats) {
        GGenomeBuilder b;
        if(of_floats) {
            b.add<float>(n, Genome::Bounds{-5.f, 5.f});
        }
        else {
            b.add<double>(n, Genome::Bounds{-10., 10.});
        }
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/**
 * @brief The threads on which pre-processors ran (shared by a pre-processor and its clones). With
 * await_second set, the first pre-processor waits (at most ten seconds) until another thread has
 * entered one: a gather split into parts then shows two threads whatever order the pool runs the
 * parts in, and a gather that is serial shows one after the wait.
 */
struct PreProcessingThreads {
    std::mutex mutex;
    std::set<std::thread::id> ids;
    bool await_second = false;
    bool awaited = false;

    /** @brief The number of threads seen so far */
    std::size_t count() {
        const std::scoped_lock lock(mutex);
        return ids.size();
    }
};

/** @brief A pre-processor that records the thread it runs on and changes nothing. */
class GThreadRecordingPreProcessor : public Gem::Common::GSerializableFunctionObjectT<GGenome> {
public:
    explicit GThreadRecordingPreProcessor(std::shared_ptr<PreProcessingThreads> threads)
      : threads_(std::move(threads)) {
    }

protected:
    bool process_(GGenome & /*p*/) override {
        bool wait = false;
        {
            const std::scoped_lock lock(threads_->mutex);
            threads_->ids.insert(std::this_thread::get_id());
            wait = threads_->await_second && not threads_->awaited;
            threads_->awaited = true;
        }
        if(wait) {
            (void)Gem::Common::Testing::eventually([this] { return threads_->count() > 1; });
        }
        return true;
    }

private:
    [[nodiscard]] Gem::Common::GSerializableFunctionObjectT<GGenome> *clone_() const override {
        // The raw return is the clone_() contract.
        return new GThreadRecordingPreProcessor(*this);
    }

    std::shared_ptr<PreProcessingThreads> threads_;
};

/**
 * @brief A due batch of @p n_items randomly initialized GOneChannelGenome items with @p n values of
 * @p scalar_type each
 */
template <typename scalar_type>
std::vector<std::unique_ptr<GGenome>> oneChannelBatch(std::size_t n_items, std::size_t n) {
    std::vector<std::unique_ptr<GGenome>> batch;
    for(std::size_t i = 0; i < n_items; ++i) {
        auto item = std::make_unique<GOneChannelGenome>(n, std::is_same_v<scalar_type, float>);
        item->randomInit(ActivityMode::ALL);
        item->set_processing_status(Gem::Courtier::ProcessingStatus::DO_PROCESS);
        batch.push_back(std::move(item));
    }
    return batch;
}

/**
 * @brief Checks that pack() of a batch writes, bit for bit, what packing its items one at a
 * time (always serial) writes, for batches small enough to stay serial and large enough to be
 * split into parts, one of them of a size that the number of parts does not divide.
 */
template <typename scalar_type>
void checkParallelGatherEqualsSerialGather() {
    const GGenomeMarshallerT<scalar_type> marshaller;
    constexpr std::size_t N = 1000;
    for(const std::size_t n_items : {1UZ, 7UZ, 100UZ, 333UZ}) {
        CAPTURE(n_items);
        auto batch = oneChannelBatch<scalar_type>(n_items, N);
        const auto threads = std::make_shared<PreProcessingThreads>();
        threads->await_second = n_items >= 100;
        for(auto &item : batch) {
            item->registerPreProcessor(std::make_unique<GThreadRecordingPreProcessor>(threads));
        }
        std::vector<std::unique_ptr<GGenome>> singles;
        singles.reserve(batch.size());
        for(const auto &item : batch) {
            singles.push_back(item->clone());
        }

        std::vector<scalar_type> params;
        marshaller.pack(batch, params);
        // The threads of the gather, before the serial reference below adds the calling thread
        std::set<std::thread::id> gather_threads;
        {
            const std::scoped_lock lock(threads->mutex);
            gather_threads = threads->ids;
        }

        std::vector<scalar_type> serial;
        for(const auto &single : singles) {
            std::vector<scalar_type> row;
            marshaller.pack(std::span(&single, 1), row);
            serial.insert(serial.end(), row.begin(), row.end());
        }

        REQUIRE(params.size() == serial.size());
        REQUIRE(params.size() == n_items * batch.front()->template countParameters<scalar_type>());
        CHECK(std::memcmp(params.data(), serial.data(), params.size() * sizeof(scalar_type)) == 0);
        // The batches of 100 and 333 items are large enough to be gathered by several threads
        if(n_items >= 100) {
            CHECK(gather_threads.size() > 1);
        }
        else {
            CHECK(gather_threads == std::set<std::thread::id>{std::this_thread::get_id()});
        }
    }
}

} // namespace Gem::Tests

TEST_CASE(
    "GGenomeMarshallerT: a parallel gather writes the buffer of a serial gather",
    "[candidate][batch]"
) {
    SECTION("double marshaller") {
        Gem::Tests::checkParallelGatherEqualsSerialGather<double>();
    }
    SECTION("float marshaller") {
        Gem::Tests::checkParallelGatherEqualsSerialGather<float>();
    }
}

TEST_CASE(
    "GGenomeMarshallerT: an exception thrown in a parallel gather reaches the caller",
    "[candidate][batch]"
) {
    // Two items in different parts of the batch change their dimension in their pre-processors.
    // The pack() call returns (no part is left running) and throws the failure of the first.
    auto batch = Gem::Tests::oneChannelBatch<double>(333, 1000);
    batch[50]->registerPreProcessor(std::make_unique<Gem::Tests::GGrowingPreProcessor>());
    batch[300]->registerPreProcessor(std::make_unique<Gem::Tests::GGrowingPreProcessor>());
    const GGenomeMarshallerT<double> marshaller;
    std::vector<double> params;
    CHECK_THROWS_WITH(
        marshaller.pack(batch, params),
        Catch::Matchers::ContainsSubstring("Work item 50 has 1001 parameters") &&
            Catch::Matchers::ContainsSubstring("must not change the number of parameters")
    );
    // The marshaller stays usable after the failure
    auto fresh = Gem::Tests::oneChannelBatch<double>(333, 1000);
    CHECK_NOTHROW(marshaller.pack(fresh, params));
    CHECK(params.size() == 333UZ * 1000UZ);
}

TEST_CASE(
    "GGenome: a pre-processor that takes the item out of processing fails the processing",
    "[candidate]"
) {
    // The processing of an item that is no longer due must not go on to PROCESSED; like any other
    // failing step, it is recorded on the item.
    using Gem::Courtier::ProcessingStatus;
    Gem::Tests::GCountingSphere item;
    item.registerPreProcessor(std::make_unique<Gem::Tests::GUnsubmittingPreProcessor>());
    item.set_processing_status(ProcessingStatus::DO_PROCESS);
    CHECK_THROWS_AS(item.process(), Gem::Courtier::GProcessingException);
    CHECK(item.processingStatus() == ProcessingStatus::EXCEPTION_CAUGHT);
    CHECK(item.storedErrorDescriptions().contains("changed the processing status"));
}

/******************************************************************************/
/**
 * Cross-over in place: a child slot loaded from the best parent takes the tail of each value channel of
 * the other parent, from one position on, as the cross-over of a clone did. The position lies between
 * two values; the parents differ in every value, so the result shows the position it was drawn at.
 */
namespace Gem::Tests {

/** @brief A genome with a channel of every kind, each with more than one value. */
class GAllChannels : public GGenomeT<GAllChannels> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "AllChannels";

    GAllChannels() {
        GGenomeBuilder b;
        b.add<double>(6, Genome::Bounds{-10., 10.}).init(1.);
        b.add<float>(5, Genome::Unbounded{.init_range = {-1.F, 1.F}}).init(0.5F);
        b.add<std::int32_t>(7, Genome::Bounds{0, 20}).init(3);
        b.add<bool>(4);
        this->setGenome(b.build());
    }

    /** @brief Gives every value of every channel its own value, derived from @p seed. */
    void fill(int seed) {
        std::vector<double> d(6);
        std::vector<float> f(5);
        std::vector<std::int32_t> i(7);
        std::vector<bool> b(4);
        for(std::size_t k = 0; k < d.size(); ++k) {
            d[k] = (0.37 * static_cast<double>(seed)) + (1.3 * static_cast<double>(k)) - 5.;
        }
        for(std::size_t k = 0; k < f.size(); ++k) {
            f[k] = (0.11F * static_cast<float>(seed)) - (2.7F * static_cast<float>(k));
        }
        for(std::size_t k = 0; k < i.size(); ++k) {
            i[k] = static_cast<std::int32_t>((seed + (2 * static_cast<int>(k))) % 21);
        }
        for(auto &&k : b) {
            k = (seed % 2 == 0);
        }
        this->setParameterValues<double>(d);
        this->setParameterValues<float>(f);
        this->setParameterValues<std::int32_t>(i);
        this->setParameterValues<bool>(b);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/**
 * @brief Checks that @p child holds, in the channel of type T, the values of @p head before one position
 * in [1, n) and those of @p tail from it on -- a one-point cross-over at that position.
 * @param exact Whether the values must be equal bit for bit (else up to rounding)
 */
template <typename T>
void checkSplice(const GGenome &child, const GGenome &head, const GGenome &tail, bool exact) {
    auto const c = child.parameterValues<T>();
    auto const h = head.parameterValues<T>();
    auto const t = tail.parameterValues<T>();
    REQUIRE(c.size() == h.size());
    REQUIRE(c.size() == t.size());
    const auto same = [&](T x, T y) {
        if constexpr(std::is_floating_point_v<T>) {
            return exact ? x == y : x == Catch::Approx(y).epsilon(1e-6);
        }
        else {
            return x == y;
        }
    };
    std::size_t pos = 1;
    while(pos < c.size() && same(c[pos], h[pos])) {
        ++pos;
    }
    REQUIRE(pos < c.size()); // a position was drawn: the tail of the other parent is there
    std::vector<T> expected(h.begin(), h.begin() + static_cast<std::ptrdiff_t>(pos));
    expected.insert(expected.end(), t.begin() + static_cast<std::ptrdiff_t>(pos), t.end());
    for(std::size_t k = 0; k < c.size(); ++k) {
        CHECK(same(c[k], expected[k]));
    }
}

} // namespace Gem::Tests

TEST_CASE("GGenome: cross-over in place equals the cross-over of a copy", "[candidate]") {
    using Gem::Tests::checkSplice;
    using Gem::Tests::GAllChannels;
    using ParChild = Gem::Geneva::OptimizationAlgorithms::GParentChildPersonalityTraits;

    GAllChannels best;
    best.fill(1);
    auto parent_traits = std::make_unique<ParChild>();
    parent_traits->setParentId(3);
    best.setPersonality(std::move(parent_traits));
    best.scratch().setNAdaptions(9);
    best.process(); // processed: a crossed child must become due for processing again
    REQUIRE_FALSE(best.is_due_for_processing());

    // The parents of one population share their layout; the other parent here is a copy of the best
    auto other = best.clone<GAllChannels>();
    other->fill(2);
    other->resetPersonality();

    for(int round = 0; round < 20; ++round) {      // positions are drawn at random: several rounds
        auto child = other->clone<GAllChannels>(); // a child slot that held something else
        child->load(best);
        child->crossOverInPlace(*other);

        // Same layout: the parents' values arrive bit for bit
        checkSplice<double>(*child, best, *other, true);
        checkSplice<float>(*child, best, *other, true);
        checkSplice<std::int32_t>(*child, best, *other, true);
        checkSplice<bool>(*child, best, *other, true);

        // The scratch and the parent id are those of the best parent; the child is due for processing
        CHECK(child->is_due_for_processing());
        CHECK(child->scratch().nAdaptions() == 9);
        CHECK(child->personalityTraits<ParChild>().parentId() == 3);

        // The copying form gives the same
        auto const copy = best.crossOverWith(*other);
        checkSplice<double>(*copy, best, *other, true);
        checkSplice<std::int32_t>(*copy, best, *other, true);
        CHECK(copy->is_due_for_processing());
    }

    // Parents with layouts of their own (equal, not shared): the other parent's values arrive through
    // their external values
    GAllChannels foreign;
    foreign.fill(4);
    for(int round = 0; round < 20; ++round) {
        auto child = best.clone<GAllChannels>();
        child->crossOverInPlace(foreign);
        checkSplice<double>(*child, best, foreign, false);
        checkSplice<float>(*child, best, foreign, false);
        checkSplice<std::int32_t>(*child, best, foreign, false);
        checkSplice<bool>(*child, best, foreign, false);
    }
}

/******************************************************************************/
// The result of one criterion: a raw fitness, and a transformed one that is either set (by value, by
// a function of the raw one, or as the raw one) or, until then, equal to the raw one and marked as
// not set. reset() starts over in each of the three ways. An empty function is refused, and the
// result is left as it was.
TEST_CASE("GIndividualProcessingResult keeps a raw and a transformed fitness", "[candidate]") {
    using Catch::Matchers::ContainsSubstring;
    auto const twice = [](double x) { return 2. * x; };

    GIndividualProcessingResult raw_only(3.);
    CHECK(raw_only.rawFitness() == 3.);
    CHECK(raw_only.transformedFitness() == 3.);
    CHECK_FALSE(raw_only.transformedFitnessSet());

    GIndividualProcessingResult const both(3., 5.);
    CHECK(both.transformedFitness() == 5.);
    CHECK(both.transformedFitnessSet());

    GIndividualProcessingResult const by_function(3., twice);
    CHECK(by_function.transformedFitness() == 6.);
    CHECK(by_function.transformedFitnessSet());
    CHECK_THROWS_WITH(
        GIndividualProcessingResult(3., std::function<double(double)>{}),
        ContainsSubstring("Received an empty transformation function")
    );

    raw_only.setTransformedFitnessWith(twice);
    CHECK(raw_only.transformedFitness() == 6.);
    CHECK(raw_only.transformedFitnessSet());
    CHECK_THROWS_WITH(
        raw_only.setTransformedFitnessWith({}),
        ContainsSubstring("Function object f is empty")
    );
    CHECK(raw_only.transformedFitness() == 6.);
    raw_only.setTransformedFitnessTo(-1.);
    CHECK(raw_only.transformedFitness() == -1.);
    raw_only.setTransformedFitnessToRaw();
    CHECK(raw_only.transformedFitness() == 3.);

    raw_only.reset(4.);
    CHECK(raw_only.rawFitness() == 4.);
    CHECK(raw_only.transformedFitness() == 4.);
    CHECK_FALSE(raw_only.transformedFitnessSet());
    raw_only.reset(4., 7.);
    CHECK(raw_only.transformedFitness() == 7.);
    CHECK(raw_only.transformedFitnessSet());
    raw_only.reset(5., twice);
    CHECK(raw_only.rawFitness() == 5.);
    CHECK(raw_only.transformedFitness() == 10.);
    CHECK_THROWS_WITH(
        raw_only.reset(6., std::function<double(double)>{}),
        ContainsSubstring("Function object f is empty")
    );
    CHECK(raw_only.rawFitness() == 5.);
}

/******************************************************************************/
// A genome is packed whole or not at all: a marshaller of one scalar refuses a genome that also
// has parameters of another type (guards against those parameters being left out of the packed
// row silently, so that a backend evaluates an incomplete genome), and a batch whose items have
// layouts of the same length but different structure. Both are refused before any item's
// processing begins.
TEST_CASE(
    "GGenomeMarshallerT: a genome with parameters of another type or a mixed batch is refused",
    "[candidate][batch]"
) {
    using Catch::Matchers::ContainsSubstring;
    using Gem::Courtier::ProcessingStatus;
    const auto genome_of = [](const auto &build) {
        auto item = std::make_unique<Gem::Tests::GCountingSphere>();
        GGenomeBuilder b;
        build(b);
        item->setGenome(b.build());
        item->set_processing_status(ProcessingStatus::DO_PROCESS);
        return std::unique_ptr<GGenome>(std::move(item));
    };
    const GGenomeMarshallerT<double> marshaller;
    std::vector<double> params;

    std::vector<std::unique_ptr<GGenome>> mixed_types;
    mixed_types.push_back(genome_of([](GGenomeBuilder &b) {
        b.add<double>(3, Genome::Bounds{-10., 10.}).init(1.0);
        b.add<std::int32_t>(2, Genome::Bounds{0, 10});
    }));
    CHECK_THROWS_WITH(
        marshaller.pack(mixed_types, params),
        ContainsSubstring("work item 0 has 2 parameters of other types (of 5)")
    );
    CHECK(mixed_types[0]->processingStatus() == ProcessingStatus::DO_PROCESS);
    CHECK_FALSE(mixed_types[0]->has_errors());

    std::vector<std::unique_ptr<GGenome>> mixed_layouts;
    mixed_layouts.push_back(genome_of([](GGenomeBuilder &b) {
        b.add<double>(3, Genome::Bounds{-10., 10.}).init(1.0);
    }));
    mixed_layouts.push_back(genome_of([](GGenomeBuilder &b) {
        b.add<double>(3, Genome::Bounds{-5., 5.}).init(1.0); // the same length, other bounds
    }));
    CHECK(marshaller.itemDimension(mixed_layouts[0]) == marshaller.itemDimension(mixed_layouts[1]));
    CHECK_THROWS_WITH(
        marshaller.pack(mixed_layouts, params),
        ContainsSubstring("Work item 1 has another layout than work item 0")
    );

    // A batch of one layout and one type is packed
    std::vector<std::unique_ptr<GGenome>> uniform;
    uniform.reserve(2);
    for(int i = 0; i < 2; ++i) {
        uniform.push_back(genome_of([](GGenomeBuilder &b) {
            b.add<double>(3, Genome::Bounds{-10., 10.}).init(1.0);
        }));
    }
    CHECK_NOTHROW(marshaller.pack(uniform, params));
    CHECK(params == std::vector<double>(6, 1.));
}

namespace {
/**
 * @brief A marshaller that packs the containers it is given; its problem constants are static
 * unless it is told otherwise
 */
class GContainerMarshaller final : public GGenomeMarshallerT<double> {
public:
    explicit GContainerMarshaller(std::vector<std::string> paths, bool static_constants = true)
      : paths_(std::move(paths))
      , static_constants_(static_constants) { /* nothing */
    }

    [[nodiscard]] std::vector<std::string> packedContainers() const override {
        return paths_;
    }

    [[nodiscard]] bool problemConstantsStatic() const override {
        return static_constants_;
    }

private:
    std::vector<std::string> paths_;
    bool static_constants_;
};

/** @brief A batch of one item whose container "a" holds @p n_a values 1, "b" @p n_b values 2 */
std::vector<std::unique_ptr<GGenome>> twoContainerBatch(std::size_t n_a, std::size_t n_b) {
    auto item = std::make_unique<Gem::Tests::GCountingSphere>();
    GGenomeBuilder b;
    b.addContainer("a").add<double>(n_a, Genome::Bounds{-10., 10.}).init(1.);
    b.addContainer("b").add<double>(n_b, Genome::Bounds{-10., 10.}).init(2.);
    item->setGenome(b.build());
    item->set_processing_status(Gem::Courtier::ProcessingStatus::DO_PROCESS);
    std::vector<std::unique_ptr<GGenome>> batch;
    batch.push_back(std::move(item));
    return batch;
}
} // namespace

TEST_CASE(
    "GGenomeMarshallerT: packed containers are rows in the order the marshaller names",
    "[candidate][batch]"
) {
    using Catch::Matchers::ContainsSubstring;
    // "a" holds 1, "b" holds 2 2 2 and its container "c" 3, in this order in the genome
    const auto batch_of = [] {
        auto item = std::make_unique<Gem::Tests::GCountingSphere>();
        GGenomeBuilder b;
        b.addContainer("a").add<double>(1, Genome::Bounds{-10., 10.}).init(1.);
        auto bc = b.addContainer("b");
        bc.add<double>(3, Genome::Bounds{-10., 10.}).init(2.);
        bc.addContainer("c").add<double>(1, Genome::Bounds{-10., 10.}).init(3.);
        item->setGenome(b.build());
        item->set_processing_status(Gem::Courtier::ProcessingStatus::DO_PROCESS);
        std::vector<std::unique_ptr<GGenome>> batch;
        batch.push_back(std::move(item));
        return batch;
    };
    std::vector<double> params;

    const GContainerMarshaller b_then_a({"b", "a"});
    CHECK_THROWS_WITH(b_then_a.containerTable(), ContainsSubstring("no batch has been packed"));
    b_then_a.pack(batch_of(), params);
    CHECK(params == std::vector<double>{2., 2., 2., 3., 1.});
    CHECK(b_then_a.containerTable() == std::vector<double>{2., 0., 4., 4., 1.});
    // Without packed containers the row is the genome in its order
    const GGenomeMarshallerT<double> whole;
    whole.pack(batch_of(), params);
    CHECK(params == std::vector<double>{1., 2., 2., 2., 3.});
    CHECK(whole.containerTable() == std::vector<double>{0.});

    // A container that does not exist, a parameter in no packed container, one in two, and one in
    // two while another is in none (as many values as the genome has)
    CHECK_THROWS_WITH(
        GContainerMarshaller({"a", "x"}).pack(batch_of(), params),
        ContainsSubstring("no packed container \"x\"")
    );
    CHECK_THROWS_WITH(
        GContainerMarshaller({"a", "b/c"}).pack(batch_of(), params),
        ContainsSubstring("hold 2 values of the genome's 5")
    );
    CHECK_THROWS_WITH(
        GContainerMarshaller({"a", "b", "b/c"}).pack(batch_of(), params),
        ContainsSubstring("hold 6 values of the genome's 5")
    );
    CHECK_THROWS_WITH(
        GContainerMarshaller({"b", "b/c"}).pack(batch_of(), params),
        ContainsSubstring("hold 5 values of the genome's 5")
    );
}

// A marshaller plans the rows anew when the layout of the batches changes (guards against a plan
// kept from another layout, which would pack its containers at the wrong positions); under static
// problem constants, which would keep the container table of the old layout, the change is refused.
TEST_CASE("GGenomeMarshallerT: a batch of another layout is planned anew", "[candidate][batch]") {
    std::vector<double> params;
    const GContainerMarshaller changing({"b", "a"}, false);
    changing.pack(twoContainerBatch(1, 2), params);
    CHECK(params == std::vector<double>{2., 2., 1.});
    CHECK(changing.containerTable() == std::vector<double>{2., 0., 2., 2., 1.});
    changing.pack(twoContainerBatch(3, 1), params);
    CHECK(params == std::vector<double>{2., 1., 1., 1.});
    CHECK(changing.containerTable() == std::vector<double>{2., 0., 1., 1., 3.});

    const GContainerMarshaller fixed({"b", "a"});
    fixed.pack(twoContainerBatch(1, 2), params);
    fixed.pack(twoContainerBatch(1, 2), params); // the same layout again
    CHECK_THROWS_WITH(
        fixed.pack(twoContainerBatch(3, 1), params),
        Catch::Matchers::ContainsSubstring("another layout than the batch before")
    );
    CHECK(fixed.containerTable() == std::vector<double>{2., 0., 2., 2., 1.});
}

/******************************************************************************/
// The batch path end to end: GFunctionIndividual is optimized for a few iterations through
// --consumer batch, its batches evaluated by an external program (the courtier tests' evaluator,
// the sum of squares, the parabola's fitness), one call per batch.
TEST_CASE(
    "GFunctionIndividual is optimized through the batch consumer and the program backend",
    "[candidate][batch][program]"
) {
    namespace Fs = std::filesystem;
    const Fs::path base = Gem::Common::Testing::processScratchPath("geneva-batch-program-test");
    Fs::remove_all(base);
    Fs::create_directories(base);
    Fs::create_directories("config");
    std::ofstream(Fs::path(Gem::Courtier::BATCH_CONSUMER_CONFIG_FILE))
        << R"({ "backend": { "value": "program" } })" << '\n';
    std::ofstream(Fs::path(Gem::Courtier::PROGRAM_BACKEND_CONFIG_FILE))
        << R"({ "program_name": { "value": ")" << GEM_BATCH_TEST_EVALUATOR << R"(" } })" << '\n';
    Gem::Courtier::Batch::registerMarshaller<GGenomeMarshallerT<double>>();

    auto const factory = std::make_shared<Individuals::GFunctionIndividualFactory>(
        base / "GFunctionIndividual.json"
    );
    const auto proto = factory->get_as<Individuals::GFunctionIndividual>();
    auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 6;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 3;
    ea->settings().report_interval = 0;
    ea->setAdaptionConfig(
        OA::GAdaptionRules(GENEVA_ADAPTION_DIR "/GFunctionIndividual.json").resolve(*proto)
    );

    Gem::Common::Testing::GCommandLine command_line({"--consumer", "batch"});
    {
        Gem::Geneva::GOptimizationDescription geneva;
        Gem::Courtier::GLauncherT<GGenome> launcher(
            command_line.argc(),
            command_line.argv(),
            base / "GOptimizer.json"
        );
        const int code = launcher.run(geneva, {.produce = [&] {
                                          Gem::Geneva::GOptimizer go(geneva);
                                          go.registerContentCreator(factory);
                                          go.addAlgorithm(ea);
                                          REQUIRE_NOTHROW(go.optimize());
                                          return 0;
                                      }});
        CHECK(code == 0);
    }
    Gem::Courtier::Batch::marshallerProviderStore<GGenome>()->remove(
        Gem::Courtier::Batch::marshallerKey<GGenome>()
    );

    CHECK(ea->iteration() == 3);
    const auto best = ea->getBestGlobalIndividual<Individuals::GFunctionIndividual>();
    REQUIRE(best);
    const auto values = best->parameterValues<double>();
    double sum_of_squares = 0.;
    for(const double x : values) {
        sum_of_squares += x * x;
    }
    // The program's result is the parabola's own fitness
    CHECK(best->rawFitness(0) == Catch::Approx(sum_of_squares).epsilon(1e-9));
    Fs::remove_all(base);
}

/******************************************************************************/
// The program backend scores GFunctionIndividual as its evaluate() does: the courtier tests'
// evaluator computes the parabola's sum of squares in the same order, and the values reach it and
// come back as JSON numbers that read back exactly, so the two paths give the same results
// (measured: equal in 400 comparisons; a tolerance of 0). Guards against a value that loses its
// last bit on the way, as a document parsed with less than full precision does.
TEST_CASE(
    "The program backend scores GFunctionIndividual as its evaluate() does",
    "[candidate][batch][program]"
) {
    namespace Fs = std::filesystem;
    const Fs::path base = Gem::Common::Testing::processScratchPath("geneva-batch-parity-test");
    Fs::remove_all(base);
    Fs::create_directories(base);
    const Fs::path config = base / "GProgramBackend.json";
    std::ofstream(config) << R"({ "program_name": { "value": ")" << GEM_BATCH_TEST_EVALUATOR
                          << R"(" } })" << '\n';

    const GGenomeMarshallerT<double> marshaller;
    Gem::Courtier::Batch::GProgramBackendT<double> backend(config);
    backend.initialize(marshaller);
    Individuals::GFunctionIndividualFactory factory(base / "GFunctionIndividual.json");
    const double largest = Testing::checkBatchParity<Individuals::GFunctionIndividual>(
        marshaller,
        backend,
        {.n_individuals = 16,
         .make_individual = [&] { return factory.get_as<Individuals::GFunctionIndividual>(); }}
    );
    CHECK(largest == 0.);
    Fs::remove_all(base);
}

/******************************************************************************/
// A function id that GFunctionIndividual does not know fails the evaluation. Guards against a result
// of 0, which looks like a perfect one.
TEST_CASE(
    "GFunctionIndividual with an unknown function reports an error",
    "[candidate][processing]"
) {
    auto const file = Gem::Common::Testing::scratchPath("unknown-function.json");
    auto const ind =
        Individuals::GFunctionIndividualFactory(file).get_as<Individuals::GFunctionIndividual>();
    CHECK_NOTHROW(ind->clone()->process()); // a known function
    ind->setDemoFunction(static_cast<Individuals::SolverFunction>(99));
    CHECK(std::isnan(Gem::Geneva::Benchmarks::eval(99, std::vector{1., 2.}.data(), 2)));
    CHECK_THROWS_WITH(ind->process(), Catch::Matchers::ContainsSubstring("not a number"));
    CHECK(ind->has_errors());
}

/******************************************************************************/
// An external program that answers NaN for one candidate of a batch fails that candidate alone, as
// an evaluate() that returns NaN does. Guards against one failed fit of a Python evaluator costing a
// whole batch.
TEST_CASE(
    "A NaN from the program backend fails its candidate alone",
    "[candidate][batch][program]"
) {
    namespace Fs = std::filesystem;
    const Fs::path base = Gem::Common::Testing::scratchDirectory("geneva-batch-nan-test");
    const Fs::path config = base / "GProgramBackend.json";
    std::ofstream(config) << R"({ "program_name": { "value": ")" << GEM_BATCH_TEST_EVALUATOR
                          << R"(" }, "custom_options": { "value": "--negative-nan" } })" << '\n';
    using consumer_type = Gem::Courtier::Batch::GBatchConsumerT<GGenome, double>;
    consumer_type consumer(
        std::make_unique<GGenomeMarshallerT<double>>(),
        std::make_unique<Gem::Courtier::Batch::GProgramBackendT<double>>(config)
    );
    Individuals::GFunctionIndividualFactory factory(base / "GFunctionIndividual.json");
    std::vector<std::unique_ptr<GGenome>> batch;
    for(const double first : {1., -1., 2., 3.}) {
        auto const ind = factory.get_as<Individuals::GFunctionIndividual>();
        std::vector<double> values(ind->countParameters<double>(), 0.);
        values.at(0) = first;
        ind->setParameterValues<double>(values);
        batch.push_back(ind->clone());
    }
    const Gem::Courtier::GBatchOutcome outcome = consumer.processBatch(
        std::span<std::unique_ptr<GGenome>>(batch.data(), batch.size()),
        Gem::Courtier::GSubmissionPolicy::allValues()
    );
    CHECK(outcome.count(Gem::Courtier::SlotState::ERROR_REPORTED) == 1);
    CHECK(batch.at(1)->has_errors());
    CHECK_THAT(outcome.describe(), Catch::Matchers::ContainsSubstring("not a number (NaN)"));
    for(const auto &[pos, square] : {std::pair{0, 1.}, std::pair{2, 4.}, std::pair{3, 9.}}) {
        REQUIRE(batch.at(pos)->is_processed());
        CHECK(batch.at(pos)->rawFitness(0) == square);
    }
    Fs::remove_all(base);
}

/******************************************************************************/
// A call of a batch backend that fails as a whole costs its batch one more call, not the run: the
// batch consumer calls the backend once more before the algorithm sees the batch.

namespace Gem::Tests {

/** @brief A backend whose first call fails as a whole (it throws); later calls compute the sum of squares. */
class GFailsFirstCallBackend final : public Gem::Courtier::Batch::GEvaluationBackendIT<double> {
public:
    void initialize(const Gem::Courtier::Batch::GMarshallerBase & /*marshaller*/) override {
        /* nothing to prepare */
    }

    void evaluate(const Gem::Courtier::Batch::BatchView<double> &batch) override {
        if(calls_++ == 0) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer() << "the call of the backend failed" << '\n'
            );
        }
        for(std::size_t i = 0; i < batch.n_items; ++i) {
            double sum = 0.;
            for(const double x : batch.parameters.subspan(i * batch.dim, batch.dim)) {
                sum += x * x;
            }
            batch.results[i] = sum;
        }
    }

    [[nodiscard]] std::string name() const override {
        return "fails-first-call";
    }

private:
    std::size_t calls_ = 0; ///< The calls so far (on the consumer's one evaluation thread)
};

} // namespace Gem::Tests

TEST_CASE(
    "GGenome: an EA on the batch consumer goes on after a backend call that failed once",
    "[batch][oa]"
) {
    // Guards against one failed call of a batch backend ending the run: the call's exception would
    // reach the algorithm.
    namespace OA = Gem::Geneva::OptimizationAlgorithms;
    using Gem::Courtier::Batch::GBatchConsumerT;
    const auto consumer = std::make_shared<GBatchConsumerT<GGenome, double>>(
        std::make_unique<GGenomeMarshallerT<double>>(),
        std::make_unique<Gem::Tests::GFailsFirstCallBackend>()
    );
    Gem::Courtier::GConsumerRegistryT<GGenome>::instance().setConsumer(consumer);

    const auto ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 8;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 2;
    ea->settings().max_stall_iterations = 0;
    ea->settings().report_interval = 0;
    auto cfg = OA::makeAdaptionConfig(Gem::Tests::GCountingSphere());
    cfg.groupDouble(0).gauss(
        {.sigma = 0.5,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-3,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    );
    ea->setAdaptionConfig(cfg);
    ea->push_back(Gem::Tests::GCountingSphere().clone());

    ea->optimize();
    Gem::Courtier::GConsumerRegistryT<GGenome>::instance().clear();

    CHECK(ea->iteration() == 2); // both iterations ran
    for(const auto &ind : Gem::Tests::populationOf(*ea)) {
        CHECK(ind->is_processed());
    }
}

/******************************************************************************/
// A derived individual may take its fitness from outside (setFitness_()). The rules of its problem
// apply as in an evaluation: a candidate that violates a constraint gets the value the policy names,
// a feasible one the transform of the policy.
namespace {
class GGivenFitness : public Genome::GGenomeT<GGivenFitness> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ProcessingTestsGivenFitness";

    GGivenFitness() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-10., 10.}).init(3.);
        this->setGenome(b.build());
        this->setNumberOfResults(2);
    }
    void take(std::vector<double> const &fitness) {
        this->setFitness_(fitness);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        throw std::logic_error("not evaluated here");
    }
};
} // namespace

TEST_CASE("GGenome: a fitness given from outside follows the evaluation policy", "[candidate]") {
    using Gem::Geneva::EvaluationPolicy;
    using Gem::Geneva::Individuals::GSphereConstraint;
    GGivenFitness ind;
    ind.take({5., 7.});
    CHECK(ind.is_processed());
    CHECK(ind.rawFitness(0) == 5.);
    CHECK(ind.rawFitness(1) == 7.);
    CHECK(ind.transformedFitness(1) == 7.);

    CHECK_THROWS_AS(ind.take({5.}), Gem::Common::GException);
    CHECK_THROWS_AS(ind.take({5., 7., 9.}), Gem::Common::GException);
    CHECK(ind.rawFitness(1) == 7.); // a refused fitness changes nothing

    // The norm of (3, 3) lies beyond the radius 2: infeasible
    ind.addConstraint(GSphereConstraint(2.));
    ind.settings().eval_policy = EvaluationPolicy::WORST_CASE_FOR_INVALID;
    ind.take({5., 7.});
    CHECK_FALSE(ind.isFeasible());
    CHECK(ind.rawFitness(0) == ind.worstCase());
    CHECK(ind.transformedFitness(1) == ind.worstCase());

    ind.settings().eval_policy = EvaluationPolicy::SIGMOID;
    ind.take({5., 7.});
    CHECK(ind.rawFitness(0) == ind.worstCase());
    CHECK(
        ind.transformedFitness(0) == Catch::Approx(ind.checkConstraints() * ind.settings().barrier)
    );

    // Within the radius: the sigmoid of the value given
    ind.setParameterValues<double>(std::vector<double>{1., 1.});
    ind.take({5., 1000.});
    CHECK(ind.isFeasible());
    CHECK(ind.rawFitness(1) == 1000.);
    // At the scale of the sigmoid (1000) half of the barrier (10000) is reached
    CHECK(ind.transformedFitness(1) == Catch::Approx(5000.));

    ind.setParameterValues<double>(std::vector<double>{3., 3.});
    ind.settings().eval_policy = EvaluationPolicy::SIMPLE; // the constraint is looked at only
    ind.take({5., 7.});
    CHECK_FALSE(ind.isFeasible());
    CHECK(ind.rawFitness(0) == 5.);
}
