/**
 * @file GenevaStandardTests.cpp
 */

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

#include <catch2/catch_template_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

// All classes that will be tested in this file
#include "GNeuralNetworkTestData.hpp"
#include "GTestIndividual1.hpp"
#include "GTestIndividual2.hpp"
#include "GTestIndividual3.hpp"
#include "geneva/individuals/GDelayIndividual.hpp"
#include "geneva/individuals/GExternalEvaluatorIndividual.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/individuals/GLineFitIndividual.hpp"
#include "geneva/individuals/GMetaOptimizerIndividualT.hpp"
#include "geneva/individuals/GNeuralNetworkIndividual.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (probe types)
// Optimization algorithms (each names its personality traits) and the store they register in
#include "geneva/oa/GAntColonyOptimization.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMetaOptimizationMonitor.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "geneva/oa/GSimulatedAnnealing.hpp"
#include "geneva/oa/GStandardPSO2011.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"
#include "hap/GRandomT.hpp"
// Constraints
#include "geneva/genome/GConstraint.hpp"
// Pluggable optimization monitors
#include "geneva/oa/GPluggableOptimizationMonitors.hpp"

#include "common/GJsonIO.hpp"
#include "common/testing/GStandardTests.hpp"
#include "geneva/testing/GIndividualTests.hpp"

#include <boost/json/value_to.hpp>

using namespace Gem::Geneva;
using Gem::Common::Testing::GEqualityPrinter;

// ============================================================================
// makeTestObject specializations for classes without a public default constructor. They must be
// visible where the standard tests are instantiated below.
// ============================================================================

namespace Gem::Common::Testing {

/** @brief Individuals::GTestIndividual2 -- public constructor (size, genome structure). */
template <>
inline std::shared_ptr<Individuals::GTestIndividual2>
makeTestObject<Individuals::GTestIndividual2>() {
    return std::make_shared<Individuals::GTestIndividual2>(
        static_cast<std::size_t>(100),
        Individuals::ParameterType::UNBOUNDED_PER_PARAMETER
    );
}

/** @brief Individuals::GLineFitIndividual -- public constructor taking a vector of {x,y} sample points. */
template <>
inline std::shared_ptr<Individuals::GLineFitIndividual>
makeTestObject<Individuals::GLineFitIndividual>() {
    std::vector<std::tuple<double, double>> const
        data_points{{0., 0.}, {1., 1.}, {2., 2.}, {3., 3.}};
    return std::make_shared<Individuals::GLineFitIndividual>(data_points);
}

/**
 * @brief Individuals::GNeuralNetworkIndividual -- its default constructor is private; the parameterized one
 * is used with the default settings.
 */
template <>
inline std::shared_ptr<Individuals::GNeuralNetworkIndividual>
makeTestObject<Individuals::GNeuralNetworkIndividual>() {
    return std::make_shared<Individuals::GNeuralNetworkIndividual>(
        Individuals::GNeuralNetworkIndividual::Config{}.min_var,
        Individuals::GNeuralNetworkIndividual::Config{}.max_var
    );
}

} // namespace Gem::Common::Testing

// ============================================================================
// The type lists. The algorithms are listed ONCE; their personality traits are derived from that list
// at compile time, and a test below compares the list with what the library registers, so a built-in
// algorithm that is left out turns the suite red.
// ============================================================================

namespace {

/** @brief Every built-in algorithm that registers a factory in oaFactoryStore() (GBuiltinAlgorithms.cpp). */
using registered_algorithm_types = std::tuple<
    OA::GAntColonyOptimization,
    OA::GConjugateGradientDescent,
    OA::GEvolutionaryAlgorithm,
    OA::GGeneralizedSimulatedAnnealing,
    OA::GNelderMead,
    OA::GParameterScan,
    OA::GSepCmaEvolutionStrategy,
    OA::GSimulatedAnnealing,
    OA::GStandardPSO2011,
    OA::GSwarmAlgorithm>;

/** @brief A list of types with every type once, in the order of first appearance. */
template <typename result_type, typename... Ts>
struct UniqueTypes {
    using type = result_type;
};
template <typename... done_type, typename T, typename... rest_type>
struct UniqueTypes<std::tuple<done_type...>, T, rest_type...> {
    using type = UniqueTypes<
        std::conditional_t<
            (std::is_same_v<T, done_type> || ...),
            std::tuple<done_type...>,
            std::tuple<done_type..., T>>,
        rest_type...>::type;
};

/**
 * @brief The personality traits the algorithms of a list name, each once (several algorithms share
 * GPositionPersonalityTraits).
 */
template <typename list_type>
struct PersonalityTraitsOf;
template <typename... algorithm_type>
struct PersonalityTraitsOf<std::tuple<algorithm_type...>> {
    using type =
        UniqueTypes<std::tuple<>, typename algorithm_type::personality_traits_type...>::type;
};

/**
 * @brief All algorithm types under the standard tests. GMetaEvolutionaryAlgorithm is added by hand: it
 * carries the EA's personality traits, so its mnemonic would be "ea", and it is not registered in the
 * factory store -- the store comparison below cannot see it.
 */
using algorithm_types = decltype(std::tuple_cat(
    std::declval<registered_algorithm_types>(),
    std::declval<std::tuple<OA::GMetaEvolutionaryAlgorithm>>()
));

/** @brief The personality traits of all registered algorithms (MetaEA's are the EA's). */
using trait_types = PersonalityTraitsOf<registered_algorithm_types>::type;

/** @brief The individuals under the standard tests. */
using individual_types = std::tuple<
    Individuals::GTestIndividual1,
    Individuals::GTestIndividual2,
    Individuals::GTestIndividual3,
    Individuals::GLineFitIndividual,
    Individuals::GFunctionIndividual,
    Individuals::GDelayIndividual,
    Individuals::GExternalEvaluatorIndividual,
    Individuals::GMetaOptimizerIndividualT<Individuals::GFunctionIndividual>,
    Individuals::GNeuralNetworkIndividual>;

/**
 * @brief The concrete GConstraint subclasses defined in GFunctionIndividual.hpp, and the combiner.
 * Their own members (the constants, the combiner's group and policy) are not changed by
 * modifyForTest(), which they inherit from their root; the focused round-trip TEST_CASEs below and
 * GConstraintTests cover those members.
 */
using constraint_types = std::tuple<
    Individuals::GDoubleSumConstraint,
    Individuals::GSphereConstraint,
    Individuals::GDoubleSumGapConstraint,
    Genome::GConstraintCombiner>;

/** @brief The pluggable optimization monitors under the standard tests. */
using monitor_types = std::tuple<
    GStandardMonitor,
    GFitnessMonitor,
    GCollectiveMonitor,
    GProgressPlotMonitor,
    GAllSolutionsMonitor,
    GNAdaptionsMonitor,
    GAdaptorPropertyMonitorT<double>,
    GProcessingTimesMonitor,
    GMetaOptimizationMonitor>;

/**
 * @brief The mnemonics of the registered algorithms, sorted.
 * @return One mnemonic per algorithm of registered_algorithm_types
 */
template <typename... algorithm_type>
std::vector<std::string> mnemonicsOf(std::tuple<algorithm_type...> const * /* list */) {
    std::vector<std::string> mnemonics{std::string(algorithm_type::oa_mnemonic)...};
    std::ranges::sort(mnemonics);
    return mnemonics;
}

/** @brief Every type of a list can be changed for the standard tests, so their round-trips run. */
template <typename list_type>
constexpr bool all_modifiable_for_test_v = false;
template <typename... Ts>
constexpr bool all_modifiable_for_test_v<std::tuple<Ts...>> =
    (Gem::Common::Testing::ModifiableForTest<Ts> && ...);

static_assert(all_modifiable_for_test_v<trait_types>);
static_assert(all_modifiable_for_test_v<individual_types>);
static_assert(all_modifiable_for_test_v<constraint_types>);
static_assert(all_modifiable_for_test_v<algorithm_types>);
static_assert(all_modifiable_for_test_v<monitor_types>);

} // anonymous namespace

TEST_CASE(
    "Every algorithm in the factory store is in the standard tests' algorithm list",
    "[geneva][standard]"
) {
    std::vector<std::string> const listed =
        mnemonicsOf(static_cast<registered_algorithm_types const *>(nullptr));
    std::vector<std::string> stored = oaFactoryStore()->keys();
    std::ranges::sort(stored);

    std::vector<std::string> missing_from_list;
    std::ranges::set_difference(stored, listed, std::back_inserter(missing_from_list));
    for(auto const &mnemonic : missing_from_list) {
        FAIL_CHECK(
            "The library registers algorithm \""
            << mnemonic << "\", but registered_algorithm_types does not list it"
        );
    }

    std::vector<std::string> missing_from_store;
    std::ranges::set_difference(listed, stored, std::back_inserter(missing_from_store));
    for(auto const &mnemonic : missing_from_store) {
        FAIL_CHECK(
            "registered_algorithm_types lists algorithm \""
            << mnemonic << "\", but the library does not register it"
        );
    }

    CHECK(listed == stored);
}

// ============================================================================
// Standard tests — no failure expected
// ============================================================================

TEMPLATE_LIST_TEST_CASE("checkRoundTrips — trait types", "[geneva][standard]", trait_types) {
    Gem::Common::Testing::checkRoundTrips<TestType>();
}

TEMPLATE_LIST_TEST_CASE(
    "checkRoundTrips — individual types",
    "[geneva][standard]",
    individual_types
) {
    if constexpr(std::same_as<TestType, Individuals::GNeuralNetworkIndividual>) {
        Individuals::Testing::provideNeuralNetworkTrainingData();
    }
    Gem::Common::Testing::checkRoundTrips<TestType>();
}

TEMPLATE_LIST_TEST_CASE(
    "checkRoundTrips — constraint types",
    "[geneva][standard]",
    constraint_types
) {
    Gem::Common::Testing::checkRoundTrips<TestType>();
}

TEMPLATE_LIST_TEST_CASE(
    "checkRoundTrips — algorithm types",
    "[geneva][standard]",
    algorithm_types
) {
    Gem::Common::Testing::checkRoundTrips<TestType>();
}

TEMPLATE_LIST_TEST_CASE("checkRoundTrips — monitor types", "[geneva][standard]", monitor_types) {
    Gem::Common::Testing::checkRoundTrips<TestType>();
}

// ============================================================================
// The tests of what only a problem class can get wrong (geneva/testing/GIndividualTests.hpp)
// ============================================================================

/**
 * @brief The individuals whose objects of makeTestObject() hold their parameters. The others of
 * individual_types get them from their factory and have test cases of their own below (and
 * GExternalEvaluatorIndividual in GExternalEvaluatorIndividualTests.cpp).
 */
using kit_individual_types = std::tuple<
    Individuals::GTestIndividual1,
    Individuals::GTestIndividual2,
    Individuals::GTestIndividual3,
    Individuals::GLineFitIndividual,
    Individuals::GNeuralNetworkIndividual>;

TEMPLATE_LIST_TEST_CASE(
    "checkIndividual — individual types",
    "[geneva][standard][individual-kit]",
    kit_individual_types
) {
    if constexpr(std::same_as<TestType, Individuals::GNeuralNetworkIndividual>) {
        Individuals::Testing::provideNeuralNetworkTrainingData();
    }
    Gem::Geneva::Testing::checkIndividual<TestType>();
}

TEST_CASE("checkIndividual — GFunctionIndividual", "[geneva][standard][individual-kit]") {
    Individuals::GFunctionIndividualFactory factory;
    Gem::Geneva::Testing::checkIndividual<Individuals::GFunctionIndividual>(
        {.make_individual = [&] { return factory.get_as<Individuals::GFunctionIndividual>(); }}
    );
}

// Its evaluation draws its result at random, on purpose: it stands for an evaluation that takes time.
TEST_CASE("checkIndividual — GDelayIndividual", "[geneva][standard][individual-kit]") {
    Gem::Geneva::Testing::checkIndividual<Individuals::GDelayIndividual>(
        {.repeatable_evaluation = false}
    );
}

// Its evaluation is an inner optimization, stochastic as every search (Invariant 18).
TEST_CASE(
    "checkIndividual — GMetaOptimizerIndividualT<GFunctionIndividual>",
    "[geneva][standard][individual-kit]"
) {
    using meta_type = Individuals::GMetaOptimizerIndividualT<Individuals::GFunctionIndividual>;
    auto const sub_factory = std::make_shared<Individuals::GFunctionIndividualFactory>();
    Individuals::GMetaOptimizerIndividualFactoryT<Individuals::GFunctionIndividual> factory(
        Individuals::GMETAOPTIMIZERINDIVIDUAL_CONFIG_FILE
    );
    factory.registerIndividualFactory(sub_factory);
    Gem::Geneva::Testing::checkIndividual<meta_type>(
        {.repeatable_evaluation = false, .n_random_inits = 10, .make_individual = [&] {
             return factory.get_as<meta_type>();
         }}
    );
}

// ============================================================================
// Standard tests — failures expected
// ============================================================================

TEMPLATE_LIST_TEST_CASE(
    "checkMisuse — trait types",
    "[geneva][standard][failures-expected]",
    trait_types
) {
    Gem::Common::Testing::checkMisuse<TestType>();
}

TEMPLATE_LIST_TEST_CASE(
    "checkMisuse — individual types",
    "[geneva][standard][failures-expected]",
    individual_types
) {
    if constexpr(std::same_as<TestType, Individuals::GNeuralNetworkIndividual>) {
        Individuals::Testing::provideNeuralNetworkTrainingData();
    }
    Gem::Common::Testing::checkMisuse<TestType>();
}

TEMPLATE_LIST_TEST_CASE(
    "checkMisuse — constraint types",
    "[geneva][standard][failures-expected]",
    constraint_types
) {
    Gem::Common::Testing::checkMisuse<TestType>();
}

TEMPLATE_LIST_TEST_CASE(
    "checkMisuse — algorithm types",
    "[geneva][standard][failures-expected]",
    algorithm_types
) {
    Gem::Common::Testing::checkMisuse<TestType>();
}

TEMPLATE_LIST_TEST_CASE(
    "checkMisuse — monitor types",
    "[geneva][standard][failures-expected]",
    monitor_types
) {
    Gem::Common::Testing::checkMisuse<TestType>();
}

// ============================================================================
// Targeted (de)serialization round-trips for the concrete GConstraint
// subclasses in GFunctionIndividual.hpp. The standard tests change them only through their
// root's modifyForTest(), which does not reach their own constants; these cases set the constants
// to non-default values, so the serialize path of the constants is validated here.
// ============================================================================
TEST_CASE("GDoubleSumConstraint round-trips in BINARY/JSON", "[geneva][serialization]") {
    using Gem::Common::SerializationMode;

    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        // Non-default value so the round-trip actually exercises the member
        // (the default is 1.0; a serialize that dropped it would still pass at 1.0).
        Individuals::GDoubleSumConstraint const original(3.5);
        Individuals::GDoubleSumConstraint restored(2.0);

        REQUIRE_NOTHROW(restored.fromString(original.toString(mode), mode));

        GEqualityPrinter const gep(
            "GDoubleSumConstraint-roundtrip",
            pow(10, -7),
            Gem::Common::CE_WITH_MESSAGES
        );
        CHECK(gep.isSimilar(restored, original));
    }
}

TEST_CASE("GSphereConstraint round-trips in BINARY/JSON", "[geneva][serialization]") {
    using Gem::Common::SerializationMode;

    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        // Non-default value (default 1.0): GSphereConstraint::serialize() must store diameter_.
        Individuals::GSphereConstraint const original(3.5);
        Individuals::GSphereConstraint restored(2.0);

        REQUIRE_NOTHROW(restored.fromString(original.toString(mode), mode));

        GEqualityPrinter const gep(
            "GSphereConstraint-roundtrip",
            pow(10, -7),
            Gem::Common::CE_WITH_MESSAGES
        );
        CHECK(gep.isSimilar(restored, original));
    }
}

TEST_CASE("GDoubleSumGapConstraint round-trips in BINARY/JSON", "[geneva][serialization]") {
    using Gem::Common::SerializationMode;

    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        // Non-default values (defaults 1.0 / 0.5) so both members are exercised.
        Individuals::GDoubleSumGapConstraint const original(3.5, 1.25);
        Individuals::GDoubleSumGapConstraint restored(2.0, 0.25);

        REQUIRE_NOTHROW(restored.fromString(original.toString(mode), mode));

        GEqualityPrinter const gep(
            "GDoubleSumGapConstraint-roundtrip",
            pow(10, -7),
            Gem::Common::CE_WITH_MESSAGES
        );
        CHECK(gep.isSimilar(restored, original));
    }
}

// GExternalEvaluatorIndividual::serialize() stores run_id_: a non-default run_id_ must survive a
// round-trip in both modes.
TEST_CASE(
    "GExternalEvaluatorIndividual round-trips run_id_ in BINARY/JSON",
    "[geneva][serialization]"
) {
    using Gem::Common::SerializationMode;

    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        Individuals::GExternalEvaluatorIndividual original;
        original.setRunId("custom-run-id-xyz");
        Individuals::GExternalEvaluatorIndividual restored;
        restored.setRunId("other-run-id");

        REQUIRE_NOTHROW(restored.fromString(original.toString(mode), mode));

        GEqualityPrinter const gep(
            "GExternalEvaluatorIndividual-runid-roundtrip",
            pow(10, -7),
            Gem::Common::CE_WITH_MESSAGES
        );
        CHECK(gep.isSimilar(restored, original));
    }
}

// OA::GOptimizationAlgorithmBase is the central serialised class for all optimization algorithms
// (checkpoints + network transport). This test sets several OA::GOptimizationAlgorithmBase settings
// -- settings().checkpoint_directory, a path, among them -- to NON-DEFAULT values and verifies they survive
// a round-trip in both modes, guarding against silently dropping a member.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent serialization sweep (BINARY/JSON) for OA::GOptimizationAlgorithmBase's members
TEST_CASE(
    "OA::GOptimizationAlgorithmBase (via GEvolutionaryAlgorithm) round-trips its members incl. the "
    "checkpoint path",
    "[geneva][serialization]"
) {
    using Gem::Common::SerializationMode;

    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        OA::GEvolutionaryAlgorithm original;
        // Set several OA::GOptimizationAlgorithmBase settings to non-default values through settings().
        // "." is an always-existing directory, so the checkpoint location creates nothing.
        original.settings().checkpoint_directory = ".";
        original.settings().checkpoint_base_name = "custom_checkpoint_base";
        original.settings().checkpoint_interval = 7;
        original.settings().max_iterations = 4242;
        original.settings().report_interval = 13;
        original.settings().max_stall_iterations = 99;

        OA::GEvolutionaryAlgorithm restored;
        // Deliberately different starting values, so the round-trip has to overwrite them.
        restored.settings().max_iterations = 1;
        restored.settings().report_interval = 1;

        REQUIRE_NOTHROW(restored.fromString(original.toString(mode), mode));

        // Explicit getter checks: these would catch a dropped member that the
        // structural compare might otherwise tolerate.
        CHECK(restored.settings().checkpoint_directory == original.settings().checkpoint_directory);
        CHECK(restored.settings().checkpoint_base_name == original.settings().checkpoint_base_name);
        CHECK(restored.settings().checkpoint_interval == 7);
        CHECK(restored.settings().max_iterations == 4242);
        CHECK(restored.settings().report_interval == 13);
        CHECK(restored.settings().max_stall_iterations == 99);

        GEqualityPrinter const gep(
            "OA::GOptimizationAlgorithmBase-roundtrip",
            pow(10, -7),
            Gem::Common::CE_WITH_MESSAGES
        );
        CHECK(gep.isSimilar(restored, original));
    }
}

// GGenome serializes, loads and compares the members of a single localMembers_() declaration.
// GGenome is the central serialised base for all individuals. This test gives members of that list
// values other than those of the object it loads into -- the assigned iteration, the parameter
// values and, through evaluation, the stored result and the processing status -- and checks them by
// getter after an in-memory load() (clone path) and after a wire round-trip in both modes; a member
// dropped from serialize()/load_()/compare_() keeps the value of the target, which the getters see
// even where compare() uses the same list. The shared optimization direction (carried by the
// policy) is checked alongside. Exercised on the concrete GTestIndividual1 (a GGenome subclass).
TEST_CASE(
    "GGenome (via GTestIndividual1) round-trips its serialised members",
    "[geneva][serialization]"
) {
    using Gem::Common::SerializationMode;

    auto const make_original = [] {
        Individuals::GTestIndividual1 ind;
        ind.setAssignedIteration(7);
        ind.settings().max_mode = MaxMode::MAXIMIZE;
        ind.setParameterValues<double>(std::vector<double>(ind.countParameters<double>(), 0.5));
        ind.process();
        return ind;
    };
    // GTestIndividual1 is a parabola over 100 values; at 0.5 each it evaluates to 25
    auto const check_restored = [](const Individuals::GTestIndividual1 &restored) {
        CHECK(restored.assignedIteration() == 7);
        CHECK(restored.settings().max_mode == MaxMode::MAXIMIZE);
        CHECK(
            restored.parameterValues<double>() ==
            std::vector<double>(restored.countParameters<double>(), 0.5)
        );
        CHECK(restored.is_processed());
        CHECK(restored.rawFitness(0) == 25.);
    };

    // --- in-memory load() (clone path) ---
    {
        Individuals::GTestIndividual1 const original = make_original();
        Individuals::GTestIndividual1 restored; // defaults

        REQUIRE_NOTHROW(restored.load(original));
        check_restored(restored);

        GEqualityPrinter const gep(
            "GGenome-load-roundtrip",
            pow(10, -7),
            Gem::Common::CE_WITH_MESSAGES
        );
        CHECK(gep.isSimilar(restored, original));
    }

    // --- wire round-trip in both modes ---
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        Individuals::GTestIndividual1 const original = make_original();
        Individuals::GTestIndividual1 restored; // defaults

        REQUIRE_NOTHROW(restored.fromString(original.toString(mode), mode));
        check_restored(restored);

        GEqualityPrinter const gep("GGenome-roundtrip", pow(10, -7), Gem::Common::CE_WITH_MESSAGES);
        CHECK(gep.isSimilar(restored, original));
    }
}

// OA::GSwarmAlgorithm serializes, loads and compares through a single localMembers_() declaration
// (the unconditional members) plus a manual tail for the conditionally-reconstructed
// neighborhood/global-best members. This test sets several of these members to NON-DEFAULT values
// and verifies they survive a wire round-trip AND an in-memory load() (clone path), guarding
// against the default-value masking that hides a dropped member.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent serialization sweep (load() clone path + BINARY/JSON wire round-trip) for OA::GSwarmAlgorithm's tied members
TEST_CASE(
    "OA::GSwarmAlgorithm round-trips its members in BINARY/JSON and via load()",
    "[geneva][serialization]"
) {
    using Gem::Common::SerializationMode;

    auto const make_original = [] {
        OA::GSwarmAlgorithm a;
        // Non-default values for several of the localMembers_()-tied members.
        a.settings().c_personal = 1.75;
        a.settings().c_neighborhood = 2.25;
        a.settings().c_global = 3.5;
        a.settings().c_velocity = 0.875;
        a.settings().velocity_range_percentage = 0.42;
        a.settings().update_rule = OA::UpdateRule::LINEAR;
        a.settings().repulsion_threshold = 17;
        a.settings().random_fill_up = false;
        return a;
    };

    auto const check_getters = [](const OA::GSwarmAlgorithm &restored) {
        CHECK(restored.settings().c_personal == 1.75);
        CHECK(restored.settings().c_neighborhood == 2.25);
        CHECK(restored.settings().c_global == 3.5);
        CHECK(restored.settings().c_velocity == 0.875);
        CHECK(restored.settings().velocity_range_percentage == 0.42);
        CHECK(restored.settings().update_rule == OA::UpdateRule::LINEAR);
        CHECK(restored.settings().repulsion_threshold == 17);
        CHECK(restored.neighborhoodsFilledUpRandomly() == false);
    };

    // --- in-memory load() (clone path) ---
    {
        OA::GSwarmAlgorithm const original = make_original();
        OA::GSwarmAlgorithm restored;
        restored.settings().c_personal = 0.1;
        restored.settings().random_fill_up = true;

        REQUIRE_NOTHROW(restored.load(original));
        check_getters(restored);

        GEqualityPrinter const gep(
            "GSwarmAlgorithm-load-roundtrip",
            pow(10, -7),
            Gem::Common::CE_WITH_MESSAGES
        );
        CHECK(gep.isSimilar(restored, original));
    }

    // --- wire round-trip in both modes ---
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        OA::GSwarmAlgorithm const original = make_original();
        OA::GSwarmAlgorithm restored;
        restored.settings().c_personal = 0.1;
        restored.settings().random_fill_up = true;

        REQUIRE_NOTHROW(restored.fromString(original.toString(mode), mode));
        check_getters(restored);

        GEqualityPrinter const gep(
            "GSwarmAlgorithm-roundtrip",
            pow(10, -7),
            Gem::Common::CE_WITH_MESSAGES
        );
        CHECK(gep.isSimilar(restored, original));
    }
}

// OA::GParameterScan serializes, loads and compares through a single localMembers_() declaration
// (the plain members) plus a manual tail (the scan-parameter vectors, whose element type lacks the
// Gemfony common interface, and the load-only transient cycle_logic_halt_). This test sets several
// of the plain members to NON-DEFAULT values and verifies they survive a
// wire round-trip AND an in-memory load() (clone path).
TEST_CASE(
    "OA::GParameterScan round-trips its members in BINARY/JSON and via load()",
    "[geneva][serialization]"
) {
    using Gem::Common::SerializationMode;

    auto const make_original = [] {
        OA::GParameterScan a;
        // Non-default values for the localMembers_()-tied plain members.
        a.settings().scan_mode = OA::ScanMode::AROUND_START; // default is random
        a.settings().scan_sigma = 0.25;                      // default is 0.05
        a.settings().scan_sigma_absolute = true;             // default is false
        a.settings().scan_flip_probability = 0.3;            // default is 0.1
        a.settings().parameter_options = "s(7)";             // seven random scans of all parameters
        return a;
    };

    auto const check_getters = [](const OA::GParameterScan &restored) {
        CHECK(restored.settings().scan_mode == OA::ScanMode::AROUND_START);
        CHECK(restored.settings().scan_sigma == 0.25);
        CHECK(restored.settings().scan_sigma_absolute);
        CHECK(restored.settings().scan_flip_probability == 0.3);
        CHECK(restored.settings().parameter_options == "s(7)");
    };

    // --- in-memory load() (clone path) ---
    {
        OA::GParameterScan const original = make_original();
        OA::GParameterScan restored;
        restored.settings().scan_mode = OA::ScanMode::RANDOM;

        REQUIRE_NOTHROW(restored.load(original));
        check_getters(restored);

        GEqualityPrinter const gep(
            "GParameterScan-load-roundtrip",
            pow(10, -7),
            Gem::Common::CE_WITH_MESSAGES
        );
        CHECK(gep.isSimilar(restored, original));
    }

    // --- wire round-trip in both modes ---
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        OA::GParameterScan const original = make_original();
        OA::GParameterScan restored;
        restored.settings().scan_mode = OA::ScanMode::RANDOM;

        REQUIRE_NOTHROW(restored.fromString(original.toString(mode), mode));
        check_getters(restored);

        GEqualityPrinter const gep(
            "GParameterScan-roundtrip",
            pow(10, -7),
            Gem::Common::CE_WITH_MESSAGES
        );
        CHECK(gep.isSimilar(restored, original));
    }
}

// The four concrete scan-parameter leaves (GBScanPar, GInt32ScanPar, GDScanPar, GFScanPar) carry the
// scan of one parameter: its position, range and step, and in grid mode its pre-computed grid, around the
// start its centre and spread. A checkpoint and a copy of the scan hold them, so every leaf survives a
// wire round-trip (BINARY, JSON) and an in-memory load() with all of it, in both modes; a member left out
// of the member list would come back as the value of the object it was loaded into.
namespace {
template <typename leaf_type, typename T>
void checkScanParRoundTrip(OA::ScanMode mode, T lower, T upper, T centre) {
    using Gem::Common::SerializationMode;
    Genome::GParPropSpecT<T> spec;
    spec.index = 2;
    spec.lower_boundary = lower;
    spec.upper_boundary = upper;
    spec.n_steps = 3;
    leaf_type original(spec, mode, centre, 0.3);
    original.goToNextItem(); // a position other than the first

    // The objects loaded into differ in every member
    Genome::GParPropSpecT<T> other;
    other.index = 0;
    other.lower_boundary = upper;
    other.upper_boundary = upper;
    other.n_steps = 2;
    GEqualityPrinter const gep("GScanPar-roundtrip", pow(10, -7), Gem::Common::CE_WITH_MESSAGES);
    {
        leaf_type restored(other, OA::ScanMode::RANDOM);
        REQUIRE_NOTHROW(restored.load(original));
        CHECK(gep.isSimilar(restored, original));
    }
    for(auto const ser_mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        leaf_type restored(other, OA::ScanMode::RANDOM);
        REQUIRE_NOTHROW(restored.fromString(original.toString(ser_mode), ser_mode));
        CHECK(gep.isSimilar(restored, original));
        CHECK(restored.currentItemPos() == 1);
        CHECK(restored.getSpec().lower_boundary == lower);
        if(OA::ScanMode::AROUND_START == mode) {
            // The draws of the restored leaf scatter around the centre with the spread 0.3 (the
            // standard deviation, or for a boolean the flip probability), not around the values
            // of the object it was loaded into
            Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
            constexpr std::size_t N_DRAWS = 20000;
            double sum = 0.;
            double sum_sq = 0.;
            for(std::size_t k = 0; k < N_DRAWS; ++k) {
                // a boolean counts its flips: |x - centre| is 1 for a flip, 0 otherwise
                auto const x = static_cast<double>(restored.getCurrentItem(gr));
                double const d = std::is_same_v<T, bool> ? std::abs(x - static_cast<double>(centre))
                                                         : x - static_cast<double>(centre);
                sum += d;
                sum_sq += d * d;
            }
            double const mean = sum / N_DRAWS;
            if constexpr(std::is_same_v<T, bool>) {
                CHECK(std::abs(mean - 0.3) < 0.03); // the share of flips
            }
            else {
                // integers: rounding adds about 1/12 to the variance of 0.09
                double const sd = std::sqrt((sum_sq / N_DRAWS) - (mean * mean));
                CHECK(std::abs(mean) < 0.05);
                CHECK(sd > 0.25);
                CHECK(sd < (std::is_integral_v<T> ? 0.48 : 0.35));
            }
        }
    }
}
} // namespace

TEST_CASE(
    "OA::GParameterScan's scan parameters round-trip in every mode (all four leaf types)",
    "[geneva][serialization][ps]"
) {
    for(auto const mode : {OA::ScanMode::GRID, OA::ScanMode::AROUND_START}) {
        CAPTURE(mode);
        checkScanParRoundTrip<OA::GDScanPar>(mode, -5., 5., 1.5);
        checkScanParRoundTrip<OA::GFScanPar>(mode, -5.F, 5.F, -1.5F);
        checkScanParRoundTrip<OA::GInt32ScanPar>(mode, -5, 5, 3);
        checkScanParRoundTrip<OA::GBScanPar>(mode, false, true, true);
    }
}

// A minimal concrete GCommonInterfaceT root that carries one member of each divergent-participation kind
// -- plain, load-only and transient -- used to pin the member-descriptor policy matrix directly. The real
// classes exercise these indirectly, but this isolates the axis that distinguishes makeTransientMember
// from makeLoadOnlyMember: a transient member IS part of comparable identity yet is NOT serialized,
// whereas a load-only member is neither compared nor serialized. No other single test pins that on
// its own (GOptimizationAlgorithmBase's best_iteration_individuals_pq_ is a transient member).
namespace {
class GPolicyProbe
  : public Gem::Common::
        GReflectiveInterfaceT<GPolicyProbe, Gem::Common::GCommonInterfaceT<GPolicyProbe>> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("plain_", self.plain),
            Gem::Common::makeLoadOnlyMember("loadonly_", self.loadonly),
            Gem::Common::makeTransientMember("transient_", self.transient)
        );
    }

public:
    static constexpr std::string_view class_name = "GPolicyProbe";
    GPolicyProbe() = default;

    int plain = 0;     ///< serialized + loaded + compared
    int loadonly = 0;  ///< loaded only (skipped by both serialize and compare)
    int transient = 0; ///< loaded + compared, but NOT serialized

protected:
};
} // anonymous namespace

GEM_REGISTER_ARCHIVABLE(GPolicyProbe) // NOLINT

TEST_CASE(
    "member descriptor policies: transient is compared yet not serialized (vs load-only)",
    "[geneva][serialization]"
) {
    using Gem::Common::SerializationMode;

    GPolicyProbe a;
    a.plain = 1;
    a.loadonly = 2;
    a.transient = 3;

    // --- load(): every kind is copied in memory ---
    {
        GPolicyProbe b;
        b.load(a);
        CHECK(b.plain == 1);
        CHECK(b.loadonly == 2);  // load-only IS loaded
        CHECK(b.transient == 3); // transient IS loaded
    }

    // --- compare: plain and transient are part of identity; load-only is not ---
    GEqualityPrinter const gep("policy-probe", 0., Gem::Common::CE_WITH_MESSAGES);
    {
        GPolicyProbe c = a;
        c.loadonly = 999;         // differs only in the load-only member ...
        CHECK(gep.isEqual(c, a)); // ... yet still equal: load-only is skipped by compare
    }
    {
        GPolicyProbe c = a;
        c.transient = 999;            // differs only in the transient member ...
        CHECK(not gep.isEqual(c, a)); // ... NOT equal: a transient member IS compared
    }
    {
        GPolicyProbe c = a;
        c.plain = 999;
        CHECK(not gep.isEqual(c, a)); // a plain member is compared
    }

    // --- serialize: only the plain member travels; load-only and transient are skipped ---
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        GPolicyProbe restored; // members default to 0
        restored.fromString(a.toString(mode), mode);
        CHECK(restored.plain == 1);     // serialized -> survives the wire
        CHECK(restored.loadonly == 0);  // skipped -> stays at its default
        CHECK(restored.transient == 0); // skipped -> stays at its default
    }
}

// A guard for makeBaseObjectMember: a minimal stateful, serializable, copy-assignable base
// (GProbeBase) carried through a derived that folds onto the mixin. It pins the three axes of a base-object
// descriptor -- serialize as baseObject, load via the base's operator= (base-slice copy), and CmpSkip --
// which is the tool the GGenome fold uses for its GProcessable base.
namespace {
struct GProbeBase {
    int base_val = 0;
    /** @brief Serialization of the base slice (public so baseObject can reach it). */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamed(ar, "base_val_", base_val);
    }
};

class GBaseObjectProbe
  : public GProbeBase
  , public Gem::Common::
        GReflectiveInterfaceT<GBaseObjectProbe, Gem::Common::GCommonInterfaceT<GBaseObjectProbe>> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeBaseObjectMember<GProbeBase>("GProbeBase", self),
            Gem::Common::makeMember("d_", self.d)
        );
    }

    // Disambiguating serialize(): both GProbeBase and the mixin declare serialize().
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::serializeMembers(ar, this->localMembers_());
    }

public:
    static constexpr std::string_view class_name = "GBaseObjectProbe";
    GBaseObjectProbe() = default;

    int d = 0; ///< a plain derived member (serialized + loaded + compared)

protected:
};
} // anonymous namespace

GEM_REGISTER_ARCHIVABLE(GBaseObjectProbe) // NOLINT

TEST_CASE(
    "member descriptor policies: makeBaseObjectMember carries a stateful base",
    "[geneva][serialization]"
) {
    using Gem::Common::SerializationMode;

    GBaseObjectProbe a;
    a.base_val = 7; // in the GProbeBase slice
    a.d = 3;        // in the derived

    // --- load(): both the base slice and the derived member are copied ---
    {
        GBaseObjectProbe b;
        b.load(a);
        CHECK(b.base_val == 7); // base slice loaded via LoadBaseSlice (Base::operator=)
        CHECK(b.d == 3);
    }

    // --- compare: the base is NOT part of comparable identity (CmpSkip); the derived member IS ---
    GEqualityPrinter const gep("base-object-probe", 0., Gem::Common::CE_WITH_MESSAGES);
    {
        GBaseObjectProbe c = a;
        c.base_val = 999;         // differs only in the base slice ...
        CHECK(gep.isEqual(c, a)); // ... still equal: the base is CmpSkip
    }
    {
        GBaseObjectProbe c = a;
        c.d = 999;
        CHECK(not gep.isEqual(c, a)); // the derived member is compared
    }

    // --- serialize: the base slice travels via baseObject ---
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        GBaseObjectProbe restored;
        restored.fromString(a.toString(mode), mode);
        CHECK(restored.base_val == 7); // base slice survived via baseObject
        CHECK(restored.d == 3);
    }
}

// ============================================================================
// Copy assignment is as deep as copy construction. Both classes below write their copy constructor
// by hand (a deep clone of a pointer member); an implicit copy assignment would share that member
// with its source.
// ============================================================================

TEST_CASE(
    "GSwarmAlgorithmPersonalityTraits: an assigned copy does not share the personal best",
    "[geneva][copy]"
) {
    auto const best = std::make_shared<Individuals::GTestIndividual1>();
    best->process(); // registerPersonalBest() wants a processed individual

    OA::GSwarmAlgorithmPersonalityTraits source;
    source.registerPersonalBest(*best);

    OA::GSwarmAlgorithmPersonalityTraits assigned;
    assigned = source;

    REQUIRE(assigned.personalBest());
    // registerPersonalBest() loads into the stored individual in place, so a shared one would carry a
    // later registration on the copy back into the source.
    CHECK(assigned.personalBest().get() != source.personalBest().get());
}

TEST_CASE(
    "GCollectiveMonitor: an assigned copy does not share the registered monitors",
    "[geneva][copy]"
) {
    auto const member = std::make_shared<GFitnessMonitor>();

    GCollectiveMonitor source;
    source.registerMonitor(member); // registration shares the monitor with the caller

    GCollectiveMonitor const constructed(source); // deep, the reference
    GCollectiveMonitor assigned;
    assigned = source;

    // A change to the source's monitor must not reach the assigned copy.
    REQUIRE(member->modifyForTest());
    GEqualityPrinter const gep("collective-assignment", 0., Gem::Common::CE_WITH_MESSAGES);
    CHECK(gep.isEqual(assigned, constructed));
}

namespace {
/** @brief An EA factory that shows the test the object it deep-copies */
class GEAFactoryProbe : public OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm> {
public:
    using OA::GOptimizationAlgorithmFactoryT<
        OA::GEvolutionaryAlgorithm>::GOptimizationAlgorithmFactoryT;

    /** @return The registered monitor, not owned */
    [[nodiscard]] OA::GMonitorBase const *monitor() const {
        return this->pluggable_om_.get();
    }
};
} // anonymous namespace

TEST_CASE("GOAFactoryT: an assigned copy does not share the monitor", "[geneva][copy]") {
    GEAFactoryProbe source(std::filesystem::path("./config/source.json"));
    source.registerMonitor(std::make_shared<GFitnessMonitor>());

    GEAFactoryProbe assigned(std::filesystem::path("./config/assigned.json"));
    assigned = source;

    REQUIRE(assigned.monitor());
    CHECK(assigned.monitor() != source.monitor());
    CHECK(assigned.configFile() == source.configFile());
}

// ============================================================================
// Meta-optimizer: the search genome is built from the EA tunable manifest and
// read back by name (no MOT_* index math). This pins that the manifest -> genome
// -> readTuned() chain reproduces the manifest's values under their names, and
// that the derived getters (ad_prob etc.) compute correctly.
// ============================================================================

TEST_CASE(
    "Meta-optimizer genome is built from the tunable manifest and read by name",
    "[geneva][meta]"
) {
    using Meta = Individuals::GMetaOptimizerIndividualT<Individuals::GFunctionIndividual>;
    namespace Knob = OA::EaTunable;

    auto const p = std::make_shared<Meta>();
    const auto manifest = OA::GEvolutionaryAlgorithm::tunableManifest();
    Meta::addContent(*p, manifest);

    // The defaults come straight from the manifest, addressed by name.
    CHECK(p->getNParents() == 1);
    CHECK(p->getNChildren() == 100);
    CHECK(std::abs(p->getMinSigma() - 0.001) < 1e-9);
    CHECK(std::abs(p->getSigmaRange() - 0.2) < 1e-9);
    CHECK(std::abs(p->getSigmaSigma() - 0.1) < 1e-9);
    // getAdProb = min_ad_prob + ad_prob_start_pct * ad_prob_range = 0 + 1 * 0.9.
    CHECK(std::abs(p->getAdProb() - 0.9) < 1e-9);

    // A reordered / re-valued manifest still reads back correctly by name: build with custom values and
    // confirm the named getters follow the values, not any fixed position.
    auto custom = manifest;
    auto const set_knob = [&custom](const char *name, double init, double lo, double hi) {
        for(auto &tp : custom) {
            if(tp.name == name) {
                tp.init = init;
                tp.lower = lo;
                tp.upper = hi;
            }
        }
    };
    set_knob(Knob::N_PARENTS, 3, 1, 6);
    set_knob(Knob::N_CHILDREN, 42, 5, 250);
    set_knob(Knob::MIN_SIGMA, 0.01, 0.001, 0.1);
    set_knob(Knob::SIGMA_SIGMA, 0.5, 0., 1.);

    auto const q = std::make_shared<Meta>();
    Meta::addContent(*q, custom);
    CHECK(q->getNParents() == 3);
    CHECK(q->getNChildren() == 42);
    CHECK(std::abs(q->getMinSigma() - 0.01) < 1e-9);
    CHECK(std::abs(q->getSigmaSigma() - 0.5) < 1e-9);
}

// ============================================================================
// Every point of the meta-optimizer's default search space is an evolutionary algorithm that runs:
// the corner with the most parents and the fewest children fits each sorting mode, also a comma
// selection, which needs at least twice as many individuals as parents (6 parents and 5 children
// would make the sub-run of such a point throw).
// ============================================================================

TEST_CASE("The meta-optimizer's default search space fits every sorting mode", "[geneva][meta]") {
    namespace Knob = OA::EaTunable;
    double max_parents = 0.;
    double min_children = 0.;
    for(const auto &tp : OA::GEvolutionaryAlgorithm::tunableManifest()) {
        if(tp.name == std::string(Knob::N_PARENTS)) {
            max_parents = tp.upper;
        }
        if(tp.name == std::string(Knob::N_CHILDREN)) {
            min_children = tp.lower;
        }
    }
    REQUIRE(max_parents >= 1.);
    REQUIRE(min_children >= 1.);
    for(const auto mode :
        {OA::SortingMode::MU_PLUS_NU_SINGLE,
         OA::SortingMode::MU_COMMA_NU_SINGLE,
         OA::SortingMode::MU_COMMA_NU_KEEP_BEST_SINGLE,
         OA::SortingMode::MU_PLUS_NU_PARETO,
         OA::SortingMode::MU_COMMA_NU_PARETO}) {
        OA::GEvolutionaryAlgorithmSettings s;
        s.sorting_mode = mode;
        s.n_parents = static_cast<std::size_t>(max_parents);
        s.population_size = static_cast<std::size_t>(max_parents + min_children);
        CHECK_NOTHROW(s.check());
    }
}

// ============================================================================
// The meta-optimizer factory's configuration file sets the start value and the search range of
// the knobs under the keys that existing configuration files use (CODING-STYLE 4.4: keys are
// frozen). Without a file the factory writes one with these keys and the manifest's defaults.
// ============================================================================

namespace {
/** @brief The meta genome a factory produced: values and bounds per channel, in manifest order */
struct MetaSearchSpace {
    std::vector<std::int32_t> int_values, int_lower, int_upper;
    std::vector<double> values, lower, upper;
};

/** @brief Produces one meta individual from the configuration file @p config_file */
MetaSearchSpace producedSearchSpace(std::filesystem::path const &config_file) {
    auto const sub_factory = std::make_shared<Individuals::GFunctionIndividualFactory>(
        config_file.parent_path() / "GFunctionIndividual.json"
    );
    Individuals::GMetaOptimizerIndividualFactoryT<Individuals::GFunctionIndividual> factory(
        config_file
    );
    factory.registerIndividualFactory(sub_factory);
    auto p =
        factory.get_as<Individuals::GMetaOptimizerIndividualT<Individuals::GFunctionIndividual>>();

    MetaSearchSpace s;
    s.int_values = p->parameterValues<std::int32_t>();
    for(auto const &b : p->bounds<std::int32_t>()) {
        REQUIRE(b.has_value());
        s.int_lower.push_back(b.value_or(Genome::Bounds<std::int32_t>{}).lower);
        s.int_upper.push_back(b.value_or(Genome::Bounds<std::int32_t>{}).upper);
    }
    s.values = p->parameterValues<double>();
    for(auto const &b : p->bounds<double>()) {
        REQUIRE(b.has_value());
        s.lower.push_back(b.value_or(Genome::Bounds<double>{}).lower);
        s.upper.push_back(b.value_or(Genome::Bounds<double>{}).upper);
    }
    return s;
}

/** @brief Whether two vectors of genome values agree (the genome may round a value it stores) */
bool sameValues(std::vector<double> const &a, std::vector<double> const &b) {
    return a.size() == b.size() &&
           std::ranges::equal(a, b, [](double x, double y) { return std::abs(x - y) < 1e-9; });
}

/** @brief A fresh, empty directory for one test's configuration files */
std::filesystem::path freshConfigDirectory(std::string const &name) {
    // One directory per process: two test runs at the same time (of two build trees, say) must not
    // remove or overwrite each other's files
    const auto dir = Gem::Common::Testing::processScratchPath(name);
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}
} // namespace

TEST_CASE(
    "Meta-optimizer factory: without a configuration file the knobs keep the manifest's defaults",
    "[geneva][meta]"
) {
    const auto dir = freshConfigDirectory("geneva-meta-config-defaults");
    const auto config_file = dir / "GMetaOptimizerIndividual.json";
    const MetaSearchSpace s = producedSearchSpace(config_file);

    MetaSearchSpace expected;
    for(const auto &tp : OA::GEvolutionaryAlgorithm::tunableManifest()) {
        if(tp.is_integer) {
            expected.int_values.push_back(static_cast<std::int32_t>(tp.init));
            expected.int_lower.push_back(static_cast<std::int32_t>(tp.lower));
            expected.int_upper.push_back(static_cast<std::int32_t>(tp.upper));
        }
        else {
            expected.values.push_back(tp.init);
            expected.lower.push_back(tp.lower);
            expected.upper.push_back(tp.upper);
        }
    }
    CHECK(s.int_values == expected.int_values);
    CHECK(s.int_lower == expected.int_lower);
    CHECK(s.int_upper == expected.int_upper);
    CHECK(sameValues(s.values, expected.values));
    CHECK(sameValues(s.lower, expected.lower));
    CHECK(sameValues(s.upper, expected.upper));

    // The file the factory wrote carries today's keys, each with its default
    const auto written = Gem::Common::parseJsonFile(config_file).as_object();
    const std::vector<std::pair<std::string, double>> keys{
        {"init_n_parents", 1.},
        {"n_parents_lb", 1.},
        {"n_parents_ub", 5.},
        {"init_n_children", 100.},
        {"n_children_lb", 5.},
        {"n_children_ub", 250.},
        {"init_amalgamation_probability", 0.},
        {"amalgamation_probability_lb", 0.},
        {"amalgamation_probability_ub", 1.},
        {"init_min_adaption_probability", 0.},
        {"min_adaption_probability_lb", 0.},
        {"min_adaption_probability_ub", 0.1},
        {"init_adaption_probability_range", 0.9},
        {"adaption_probability_range_lb", 0.1},
        {"adaption_probability_range_ub", 0.9},
        {"init_adaption_probability_start_percentage", 1.},
        {"init_adapt_adaption_probability", 0.1},
        {"adapt_adaption_probability_lb", 0.},
        {"adapt_adaption_probability_ub", 1.},
        {"init_min_sigma", 0.001},
        {"min_sigma_lb", 0.001},
        {"min_sigma_ub", 0.09999},
        {"init_sigma_range", 0.2},
        {"sigma_range_lb", 0.1},
        {"sigma_range_ub", 0.9},
        {"init_sigma_range_percentage", 1.},
        {"init_sigma_sigma", 0.1},
        {"sigma_sigma_lb", 0.},
        {"sigma_sigma_ub", 1.}
    };
    for(const auto &[key, default_value] : keys) {
        INFO(key);
        REQUIRE(written.contains(key));
        CHECK(boost::json::value_to<double>(written.at(key).at("default")) == default_value);
    }
    // The two start positions within a band have no range keys: their range is [0, 1]
    for(const char *absent :
        {"adaption_probability_start_percentage_lb",
         "adaption_probability_start_percentage_ub",
         "sigma_range_percentage_lb",
         "sigma_range_percentage_ub"}) {
        INFO(absent);
        CHECK(not written.contains(absent));
    }
}

TEST_CASE(
    "Meta-optimizer factory: a configuration file with today's keys sets every knob",
    "[geneva][meta]"
) {
    const auto dir = freshConfigDirectory("geneva-meta-config-keys");
    const auto config_file = dir / "GMetaOptimizerIndividual.json";
    {
        std::ofstream out(config_file);
        out << R"({
            "init_n_parents": { "value": 2 },
            "n_parents_lb": { "value": 1 },
            "n_parents_ub": { "value": 4 },
            "init_n_children": { "value": 20 },
            "n_children_lb": { "value": 10 },
            "n_children_ub": { "value": 40 },
            "init_amalgamation_probability": { "value": 0.2 },
            "amalgamation_probability_lb": { "value": 0.1 },
            "amalgamation_probability_ub": { "value": 0.6 },
            "init_min_adaption_probability": { "value": 0.01 },
            "min_adaption_probability_lb": { "value": 0.005 },
            "min_adaption_probability_ub": { "value": 0.05 },
            "init_adaption_probability_range": { "value": 0.5 },
            "adaption_probability_range_lb": { "value": 0.2 },
            "adaption_probability_range_ub": { "value": 0.8 },
            "init_adaption_probability_start_percentage": { "value": 0.5 },
            "init_adapt_adaption_probability": { "value": 0.2 },
            "adapt_adaption_probability_lb": { "value": 0.05 },
            "adapt_adaption_probability_ub": { "value": 0.7 },
            "init_min_sigma": { "value": 0.01 },
            "min_sigma_lb": { "value": 0.002 },
            "min_sigma_ub": { "value": 0.05 },
            "init_sigma_range": { "value": 0.3 },
            "sigma_range_lb": { "value": 0.15 },
            "sigma_range_ub": { "value": 0.6 },
            "init_sigma_range_percentage": { "value": 0.25 },
            "init_sigma_sigma": { "value": 0.3 },
            "sigma_sigma_lb": { "value": 0.1 },
            "sigma_sigma_ub": { "value": 0.9 }
        })";
    }
    const MetaSearchSpace s = producedSearchSpace(config_file);

    // n_parents, n_children
    CHECK(s.int_values == std::vector<std::int32_t>{2, 20});
    CHECK(s.int_lower == std::vector<std::int32_t>{1, 10});
    CHECK(s.int_upper == std::vector<std::int32_t>{4, 40});
    // amalgamation, min_ad_prob, ad_prob_range, ad_prob_start_pct, adapt_ad_prob, min_sigma,
    // sigma_range, sigma_range_pct, sigma_sigma
    CHECK(sameValues(s.values, {0.2, 0.01, 0.5, 0.5, 0.2, 0.01, 0.3, 0.25, 0.3}));
    CHECK(sameValues(s.lower, {0.1, 0.005, 0.2, 0., 0.05, 0.002, 0.15, 0., 0.1}));
    CHECK(sameValues(s.upper, {0.6, 0.05, 0.8, 1., 0.7, 0.05, 0.6, 1., 0.9}));
}

// ============================================================================
// The options of a tunable manifest come from its knobs alone (tunableSettings()): every knob of a
// test manifest, including one added to it, is registered with its default and range and is set
// from a file; an integer knob refuses a value with a fraction.
// ============================================================================

TEST_CASE(
    "Meta-optimizer: every knob of a tunable manifest is an option with its default and range",
    "[geneva][meta]"
) {
    const auto dir = freshConfigDirectory("geneva-meta-tunable-options");
    std::vector<OA::TunableParam> manifest{
        {"count", true, 3., 1., 9., "number of things", "", false},
        {"rate", false, 0.5, 0.1, 0.9, "rate of things", "speed", false},
        {"share", false, 0.25, 0., 1., "share of things", "", true}
    };
    // A knob added to the manifest needs nothing else
    manifest.push_back({"weight", false, 2., 1., 4., "weight of things", "", false});

    // The defaults: the file written from the registered options
    const auto description = Individuals::tunableSettings(manifest);
    CHECK(description.size() == 3 + 3 + 1 + 3);
    {
        auto knobs = manifest;
        Gem::Common::GParserBuilder gpb;
        Gem::Common::registerFileSettings(gpb, knobs, description);
        CHECK(gpb.numberOfFileOptions() == 3 + 3 + 1 + 3);
        gpb.writeConfigFile(dir / "defaults.json");
    }
    const auto written = Gem::Common::parseJsonFile(dir / "defaults.json").as_object();
    const std::vector<std::pair<std::string, double>> defaults{
        {"init_count", 3.},
        {"count_lb", 1.},
        {"count_ub", 9.},
        {"init_speed", 0.5},
        {"speed_lb", 0.1},
        {"speed_ub", 0.9},
        {"init_share", 0.25},
        {"init_weight", 2.},
        {"weight_lb", 1.},
        {"weight_ub", 4.}
    };
    for(const auto &[key, default_value] : defaults) {
        INFO(key);
        REQUIRE(written.contains(key));
        CHECK(boost::json::value_to<double>(written.at(key).at("default")) == default_value);
    }
    CHECK(
        written.at("init_count").at("default").is_int64()
    ); // an integer knob is read as an integer
    CHECK(not written.contains("share_lb"));
    CHECK(not written.contains("share_ub"));

    // The values: a file sets every knob; the fixed range stays as it is
    {
        std::ofstream out(dir / "values.json");
        out << R"({
            "init_count": { "value": 4 }, "count_lb": { "value": 2 }, "count_ub": { "value": 7 },
            "init_speed": { "value": 0.3 }, "speed_lb": { "value": 0.2 }, "speed_ub": { "value": 0.4 },
            "init_share": { "value": 0.75 },
            "init_weight": { "value": 3 }, "weight_lb": { "value": 2.5 }, "weight_ub": { "value": 3.5 }
        })";
    }
    std::vector<OA::TunableParam> knobs = manifest;
    {
        Gem::Common::GParserBuilder gpb;
        Gem::Common::registerFileSettings(gpb, knobs, description);
        gpb.parseConfigFile(dir / "values.json");
    }
    const std::vector<std::array<double, 3>>
        expected{{4., 2., 7.}, {0.3, 0.2, 0.4}, {0.75, 0., 1.}, {3., 2.5, 3.5}};
    REQUIRE(knobs.size() == expected.size());
    for(std::size_t i = 0; i < knobs.size(); ++i) {
        INFO(knobs[i].name);
        CHECK(std::abs(knobs[i].init - expected[i][0]) < 1e-12);
        CHECK(std::abs(knobs[i].lower - expected[i][1]) < 1e-12);
        CHECK(std::abs(knobs[i].upper - expected[i][2]) < 1e-12);
    }

    // An integer knob is refused a value with a fraction
    {
        std::ofstream out(dir / "fraction.json");
        out << R"({ "init_count": { "value": 2.5 } })";
    }
    std::vector<OA::TunableParam> refused = manifest;
    Gem::Common::GParserBuilder gpb;
    Gem::Common::registerFileSettings(gpb, refused, description);
    CHECK_THROWS(gpb.parseConfigFile(dir / "fraction.json"));
    CHECK(refused[0].init == 3.); // the knob keeps its value
}

// ============================================================================
// The names of geneva's enums (gem_enum_names()): every name is pinned, as reports and benchmark
// configurations quote them, and each name leads back to its value.
// ============================================================================

TEST_CASE("geneva's enums: every value has its name", "[geneva][names]") {
    using Gem::Common::Testing::checkEnumNames;
    checkEnumNames<AdaptionMode>(
        {{AdaptionMode::ALWAYS, "ALWAYS"},
         {AdaptionMode::WITH_PROBABILITY, "WITH_PROBABILITY"},
         {AdaptionMode::NEVER, "NEVER"}}
    );
    checkEnumNames<EvaluationPolicy>(
        {{EvaluationPolicy::SIMPLE, "SIMPLE"},
         {EvaluationPolicy::WORST_CASE_FOR_INVALID, "WORST_CASE_FOR_INVALID"},
         {EvaluationPolicy::SIGMOID, "SIGMOID"}}
    );
    using Individuals::MetaOptimizationTarget;
    checkEnumNames<MetaOptimizationTarget>(
        {{MetaOptimizationTarget::BEST_FITNESS, "BEST_FITNESS"},
         {MetaOptimizationTarget::MIN_SOLVER_CALLS, "MIN_SOLVER_CALLS"},
         {MetaOptimizationTarget::MC_MIN_SOLVER_BEST_FITNESS, "MC_MIN_SOLVER_BEST_FITNESS"}}
    );
    using Individuals::SolverFunction;
    checkEnumNames<SolverFunction>(
        {{SolverFunction::PARABOLA, "PARABOLA"},
         {SolverFunction::NOISY_PARABOLA, "NOISY_PARABOLA"},
         {SolverFunction::ROSENBROCK, "ROSENBROCK"},
         {SolverFunction::ACKLEY, "ACKLEY"},
         {SolverFunction::RASTRIGIN, "RASTRIGIN"},
         {SolverFunction::SCHWEFEL, "SCHWEFEL"},
         {SolverFunction::SALOMON, "SALOMON"},
         {SolverFunction::NEG_PARABOLA, "NEG_PARABOLA"},
         {SolverFunction::ACKLEY_CANONICAL, "ACKLEY_CANONICAL"},
         {SolverFunction::GRIEWANK, "GRIEWANK"},
         {SolverFunction::LEVY, "LEVY"},
         {SolverFunction::STYBLINSKI_TANG, "STYBLINSKI_TANG"},
         {SolverFunction::ELLIPSOID, "ELLIPSOID"},
         {SolverFunction::MICHALEWICZ, "MICHALEWICZ"},
         {SolverFunction::ZAKHAROV, "ZAKHAROV"}}
    );
    checkEnumNames<OA::ScanMode>(
        {{OA::ScanMode::RANDOM, "RANDOM"},
         {OA::ScanMode::GRID, "GRID"},
         {OA::ScanMode::AROUND_START, "AROUND_START"}}
    );

    // The meta-optimizer's report and an individual's JSON carry the names
    using Meta = Individuals::GMetaOptimizerIndividualT<Individuals::GFunctionIndividual>;
    auto const p = std::make_shared<Meta>();
    Meta::addContent(*p, OA::GEvolutionaryAlgorithm::tunableManifest());
    CHECK(p->print(false).contains("Optimization target: \"BEST_FITNESS\""));
    CHECK(p->toJSON().at("transformationPolicy").as_string() == "SIMPLE");
}
