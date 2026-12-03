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
 * @file GIndividualTests.hpp
 *
 * @brief The tests of what only a problem class can get wrong, for Catch2 test programs:
 * `checkIndividual<T>()`.
 *
 * @page testing_problem_classes Testing a problem class
 *
 * A problem class -- a class derived from `Genome::GGenomeT<T>` with an `evaluate()` of its own --
 * passes two kits of tests. The standard tests of `common/testing/GStandardTests.hpp`
 * (`checkRoundTrips<T>()`, `checkMisuse<T>()`) check that copies, clones and archive round trips
 * of an object equal the original. `checkIndividual<T>()` of this header checks what a networked or
 * resumed run rests on and what those tests cannot see, because it needs an evaluation:
 *
 * - the class is registered for checkpoints and the network (`GGenomeT` registers it under its
 *   `class_name`);
 * - `evaluate()` returns as many results as the class declares criteria, and gives the same
 *   results twice for the same parameters;
 * - a clone, and an object sent through a binary and a JSON archive as a client gets it, give the
 *   same results as the original when they are evaluated, and an evaluated object carries its
 *   results through the archive;
 * - a random initialization keeps every parameter inside its bounds.
 *
 * A class that keeps state outside its `localMembers_()` -- a cache, a file handle, a counter --
 * passes the standard tests and fails here: its clone, or the copy a client evaluates, gives other
 * results. A test program includes this header, links Catch2 and calls the kit inside a test case:
 *
 * @code
 * #include <catch2/catch_test_macros.hpp>
 * #include "geneva/testing/GIndividualTests.hpp"
 *
 * TEST_CASE("MyProblem passes the problem-class tests", "[myproblem]") {
 *     Gem::Geneva::Testing::checkIndividual<MyProblem>();
 * }
 * @endcode
 *
 * Objects are made with `Gem::Common::Testing::makeTestObject<T>()`, which a test program
 * specializes for a class without a public default constructor; a class whose objects get their
 * parameters from a factory is checked with objects of the factory:
 * `checkIndividual<T>({.make_individual = [&] { return factory.get_as<T>(); }})`. An `evaluate()`
 * that is stochastic on purpose (a noisy measurement, an inner optimization) gives different
 * results for the same parameters; such a class is checked with
 * `checkIndividual<T>({.repeatable_evaluation = false})`,
 * which keeps every check that does not compare two evaluations. No library includes this header:
 * Catch2 is needed by the test program that does.
 */

#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard header files go here
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <typeinfo>
#include <vector>

// Catch2 headers go here
#include <catch2/catch_test_macros.hpp>

// Geneva headers go here
#include "common/GCommonEnums.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/GTypeToStringT.hpp"
#include "common/testing/GStandardTests.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "weft/GPolymorphicRegistry.hpp"

namespace Gem::Geneva::Testing {

/******************************************************************************/
/**
 * @brief What checkIndividual() may assume about a problem class, and how it makes the objects it
 * checks.
 *
 * @tparam T The problem class
 */
template <typename T>
struct GIndividualCheckSettings {
    /**
     * Whether evaluate() is a function of the parameters alone; false for a class whose evaluate()
     * is stochastic on purpose, so that no two evaluations are compared
     */
    bool repeatable_evaluation = true;
    /// How many random initializations are checked against the bounds
    std::size_t n_random_inits = 100;
    /// Makes an object as a run gets it (from the class's factory, say); empty: makeTestObject<T>()
    std::function<std::shared_ptr<T>()> make_individual;
};

/******************************************************************************/
/**
 * @brief Makes an object for the checks, as the settings say.
 *
 * @param settings The settings of the check
 * @return The object
 */
template <typename T>
std::shared_ptr<T> makeIndividualForCheck(GIndividualCheckSettings<T> const &settings) {
    std::shared_ptr<T> candidate;
    REQUIRE_NOTHROW(
        candidate = settings.make_individual ? settings.make_individual()
                                             : Gem::Common::Testing::makeTestObject<T>()
    );
    REQUIRE(candidate);
    return candidate;
}

/******************************************************************************/
/**
 * @brief Evaluates a candidate as an algorithm or a client does (process()) and returns its raw
 * results, one per criterion. The candidate is marked for processing first, so it is evaluated
 * also when it was evaluated before.
 *
 * @param candidate The candidate to evaluate
 * @return The raw results of the evaluation
 */
inline std::vector<double> evaluatedRawResults(Genome::GGenome &candidate) {
    candidate.mark_as_due_for_processing();
    INFO(
        "evaluate() must return as many results as the class declares (setNumberOfResults()), and "
        "must not throw for parameters inside the bounds"
    );
    REQUIRE_NOTHROW(candidate.process());
    REQUIRE(candidate.is_processed());
    return candidate.raw_fitness_vec();
}

/******************************************************************************/
/**
 * @brief The class is registered for checkpoints and the network: without the registration a run
 * on threads works, and the first checkpoint or the first candidate sent to a client fails.
 */
template <typename T>
void testRegisteredForArchives() {
    INFO(
        "The class " << Gem::Common::typeName<T>()
                     << " is not registered for checkpoints and the network. Derive it from "
                        "Genome::GGenomeT with a class_name of its own."
    );
    CHECK(Gem::Weft::GPolymorphicRegistry<Genome::GGenome>::registered(typeid(T)));
}

/******************************************************************************/
/**
 * @brief evaluate() returns as many results as the class declares criteria and, unless it is
 * stochastic on purpose, the same results for the same parameters.
 *
 * @param settings What the class allows to assume
 */
template <typename T>
void testEvaluation(GIndividualCheckSettings<T> const &settings) {
    std::shared_ptr<T> const candidate = makeIndividualForCheck(settings);
    std::size_t const n_criteria = candidate->numberOfResults();
    REQUIRE(n_criteria > 0);

    std::vector<double> const first = evaluatedRawResults(*candidate);
    CHECK(first.size() == n_criteria);

    if(settings.repeatable_evaluation) {
        INFO(
            "A second evaluation of the same parameters gave other results: evaluate() depends on "
            "state outside the parameters"
        );
        CHECK(evaluatedRawResults(*candidate) == first);
    }
}

/******************************************************************************/
/**
 * @brief A clone, and copies sent through a binary and a JSON archive as a client gets them
 * (through a pointer to the genome root, so that the registration is used), give the same results
 * as the original when they are evaluated, unless evaluate() is stochastic on purpose; an evaluated
 * candidate carries its results through either archive.
 *
 * @param settings What the class allows to assume
 */
template <typename T>
void testCopiesEvaluateAlike(GIndividualCheckSettings<T> const &settings) {
    using Gem::Common::serializationMode;

    std::shared_ptr<T> const original = makeIndividualForCheck(settings);
    REQUIRE_NOTHROW(Gem::Common::Testing::modifyForTestIfAvailable(*original));

    // The copies are made before the original is evaluated, as a client gets an unevaluated one
    std::vector<std::shared_ptr<Genome::GGenome>> copies;
    std::vector<std::string> how;
    std::shared_ptr<Genome::GGenome> clone;
    REQUIRE_NOTHROW(clone = original->clone());
    copies.push_back(clone);
    how.emplace_back("a clone");
    for(auto const mode : {serializationMode::GEM_BINARY, serializationMode::GEM_JSON}) {
        std::shared_ptr<Genome::GGenome> const as_root = original;
        std::shared_ptr<Genome::GGenome> restored;
        REQUIRE_NOTHROW(
            restored = Gem::Common::sharedPtrFromString<Genome::GGenome>(
                Gem::Common::sharedPtrToString(as_root, mode),
                mode
            )
        );
        REQUIRE(restored);
        CHECK(typeid(*restored) == typeid(T));
        copies.push_back(restored);
        how.emplace_back(std::string("a copy through the archive ") + Gem::Common::enumName(mode));
    }

    std::vector<double> const results = evaluatedRawResults(*original);
    if(settings.repeatable_evaluation) {
        for(std::size_t i = 0; i < copies.size(); ++i) {
            INFO(
                how[i] << " gave other results than its original: the class keeps state that its "
                          "localMembers_() do not list"
            );
            CHECK(evaluatedRawResults(*copies[i]) == results);
        }
    }

    for(auto const mode : {serializationMode::GEM_BINARY, serializationMode::GEM_JSON}) {
        INFO("An evaluated candidate sent through the archive " << Gem::Common::enumName(mode));
        std::shared_ptr<Genome::GGenome> const as_root = original;
        std::shared_ptr<Genome::GGenome> restored;
        REQUIRE_NOTHROW(
            restored = Gem::Common::sharedPtrFromString<Genome::GGenome>(
                Gem::Common::sharedPtrToString(as_root, mode),
                mode
            )
        );
        REQUIRE(restored);
        CHECK(restored->is_processed());
        CHECK(restored->raw_fitness_vec() == results);
    }
}

/******************************************************************************/
/**
 * @brief The parameters of one type lie inside their bounds.
 *
 * @param candidate The candidate whose parameters are checked
 * @param what Names the parameters' type in a failure
 */
template <typename par_type>
void checkInsideBounds(Genome::GGenome const &candidate, char const *what) {
    if(candidate.countParameters<par_type>(activityMode::ALLPARAMETERS) == 0) {
        return;
    }
    std::vector<par_type> const values =
        candidate.parameterValues<par_type>(activityMode::ALLPARAMETERS);
    std::vector<par_type> lower;
    std::vector<par_type> upper;
    candidate.boundaries<par_type>(lower, upper, activityMode::ALLPARAMETERS);
    REQUIRE(lower.size() == values.size());
    REQUIRE(upper.size() == values.size());
    for(std::size_t i = 0; i < values.size(); ++i) {
        INFO(
            "The " << what << " parameter " << i << " is " << values[i] << ", outside its bounds ["
                   << lower[i] << ", " << upper[i] << "]"
        );
        CHECK(lower[i] <= values[i]);
        CHECK(values[i] <= upper[i]);
    }
}

/******************************************************************************/
/**
 * @brief A random initialization, as an algorithm makes it for its start population, keeps every
 * parameter inside its bounds.
 *
 * @param settings How many initializations are checked
 */
template <typename T>
void testRandomInitInsideBounds(GIndividualCheckSettings<T> const &settings) {
    std::shared_ptr<T> const candidate = makeIndividualForCheck(settings);
    for(std::size_t n = 0; n < settings.n_random_inits; ++n) {
        REQUIRE_NOTHROW(candidate->randomInit(activityMode::ALLPARAMETERS));
        checkInsideBounds<double>(*candidate, "double");
        checkInsideBounds<float>(*candidate, "float");
        checkInsideBounds<std::int32_t>(*candidate, "std::int32_t");
    }
}

/******************************************************************************/
/**
 * @brief The tests of what only a problem class can get wrong (see the page
 * @ref testing_problem_classes): registration, the number of results and their repeatability, the
 * results of clones and of copies through either archive, random initialization inside the bounds.
 * A test program runs the standard tests (checkRoundTrips(), checkMisuse()) beside it.
 *
 * @tparam T The problem class
 * @param settings What the class allows to assume
 */
template <typename T>
void checkIndividual(GIndividualCheckSettings<T> const &settings = {}) {
    INFO("Tested problem class: " << Gem::Common::typeName<T>());
    testRegisteredForArchives<T>();
    testEvaluation<T>(settings);
    testCopiesEvaluateAlike<T>(settings);
    testRandomInitInsideBounds<T>(settings);
}

/******************************************************************************/

} /* namespace Gem::Geneva::Testing */
