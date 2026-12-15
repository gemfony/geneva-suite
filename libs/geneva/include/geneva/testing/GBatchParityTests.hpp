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
 * @file GBatchParityTests.hpp
 *
 * @brief The check that a marshaller and its evaluation backend score individuals as their
 * evaluate() does, for Catch2 test programs: `checkBatchParity<T>()`.
 *
 * @page testing_batch_parity Testing a marshaller and its backend
 *
 * A problem evaluated by the batch consumer (`--consumer batch`) has two definitions of its
 * fitness: its `evaluate()`, which every other consumer runs, and what its marshaller packs and its
 * evaluation backend computes from the packed batch (a CUDA kernel, an external program, a
 * backend of one's own). `evaluate()` stays the one definition; `checkBatchParity<T>()` checks that
 * the batch path agrees with it. It makes random individuals of the problem, evaluates each one
 * through `process()` -- as a CPU consumer does -- and the whole batch as the batch consumer does
 * (`pack()`, the problem constants, the backend's `evaluate()`, `unpack()`), and checks every
 * result of the batch against the result of `evaluate()`, within a relative tolerance.
 *
 * The tolerance is measured, not guessed: a backend that computes as `evaluate()` does gives the
 * same results (tolerance 0); one that rounds differently -- a device that fuses a multiply and an
 * add, or computes in float -- differs in the last places, and its test states what it measured.
 * A packed parameter left out, a result read from the wrong item or a constant the backend
 * misreads moves a result by far more. The backend is initialized by the caller (as the batch
 * consumer does with `initialize(marshaller)`, or by an entry of its own, such as the CUDA
 * backend's `acquireKernel()`):
 *
 * @code
 * #include <catch2/catch_test_macros.hpp>
 * #include "geneva/testing/GBatchParityTests.hpp"
 *
 * TEST_CASE("The batch path scores MyProblem as evaluate() does", "[myproblem]") {
 *     Gem::Geneva::GGenomeMarshallerT<double> marshaller;
 *     MyBackend backend;
 *     backend.initialize(marshaller);
 *     Gem::Geneva::Testing::checkBatchParity<MyProblem>(marshaller, backend);
 * }
 * @endcode
 *
 * No library includes this header: Catch2 is needed by the test program that does.
 */

#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard header files go here
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// Catch2 headers go here
#include <catch2/catch_test_macros.hpp>

// Geneva headers go here
#include "common/GCommonEnums.hpp"
#include "courtier/batch/GEvaluationBackendIT.hpp"
#include "courtier/batch/GEvaluationMarshallerIT.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/testing/GIndividualTests.hpp" // evaluatedRawResults(), makeTestObject()

namespace Gem::Geneva::Testing {

/******************************************************************************/
/**
 * @brief What checkBatchParity() evaluates, and how closely the two paths must agree.
 *
 * @tparam T The problem class
 */
template <typename T>
struct GBatchParitySettings {
    std::size_t n_individuals = 8; ///< The random individuals of the batch
    /**
     * The largest deviation of a result of the batch from the result of evaluate(), relative to the
     * latter (0: equal), as measured for the backend
     */
    double relative_tolerance = 0.;
    /**
     * Makes an individual as a run gets it (from the class's factory, say); empty:
     * makeTestObject<T>()
     */
    std::function<std::shared_ptr<T>()> make_individual;
    /**
     * Changes each individual after its random initialization, before either path evaluates it
     * (empty: nothing) -- to keep it away from a case the two paths may decide differently by
     * rounding, for one
     */
    std::function<void(T &)> prepare;
};

/******************************************************************************/
/**
 * @brief Evaluates random individuals of @p T through @p marshaller and @p backend, as the batch
 * consumer does, and checks every result against evaluate() (see the page
 * @ref testing_batch_parity).
 *
 * @tparam T The problem class
 * @tparam scalar_type The scalar of the marshaller and the backend
 * @param marshaller The problem's marshaller
 * @param backend The backend, initialized
 * @param settings The batch and the tolerance
 * @return The largest relative deviation found, so that a test can report the margin it has
 */
template <typename T, typename scalar_type>
double checkBatchParity(
    const Gem::Courtier::Batch::GEvaluationMarshallerIT<Genome::GGenome, scalar_type> &marshaller,
    Gem::Courtier::Batch::GEvaluationBackendIT<scalar_type> &backend,
    const GBatchParitySettings<T> &settings = {}
) {
    INFO("Tested problem class: " << Gem::Common::typeName<T>() << ", backend " << backend.name());
    REQUIRE(settings.n_individuals > 0);

    // The batch, and the results of evaluate() of a clone of each of its individuals
    std::vector<std::unique_ptr<Genome::GGenome>> batch;
    std::vector<std::vector<double>> expected;
    for(std::size_t i = 0; i < settings.n_individuals; ++i) {
        std::shared_ptr<T> individual;
        REQUIRE_NOTHROW(
            individual = settings.make_individual ? settings.make_individual()
                                                  : Gem::Common::Testing::makeTestObject<T>()
        );
        REQUIRE(individual);
        REQUIRE_NOTHROW(individual->randomInit(ActivityMode::ALL));
        if(settings.prepare) {
            settings.prepare(*individual);
        }
        std::unique_ptr<Genome::GGenome> reference = individual->clone();
        expected.push_back(evaluatedRawResults(*reference));
        individual->mark_as_due_for_processing();
        batch.push_back(individual->clone());
    }

    // The batch path, as the batch consumer takes it
    const std::size_t n_results = marshaller.resultsPerItem(batch.front());
    std::vector<scalar_type> parameters;
    REQUIRE_NOTHROW(marshaller.pack(batch, parameters));
    REQUIRE(parameters.size() == batch.size() * marshaller.itemDimension(batch.front()));
    const std::vector<std::byte> constants = marshaller.problemConstants();
    std::vector<scalar_type> results(batch.size() * n_results);
    std::vector<std::string> failures(batch.size());
    const Gem::Courtier::Batch::BatchView<scalar_type> view{
        .parameters = parameters,
        .n_items = batch.size(),
        .dim = marshaller.itemDimension(batch.front()),
        .constants = constants,
        .results = results,
        .n_results = n_results,
        .failures = failures
    };
    REQUIRE_NOTHROW(backend.evaluate(view));
    marshaller.unpack(batch, view, 0.);

    double largest = 0.;
    for(std::size_t i = 0; i < batch.size(); ++i) {
        INFO("Individual " << i << ": " << failures[i]);
        REQUIRE(failures[i].empty());
        REQUIRE(batch[i]->is_processed());
        const std::vector<double> got = batch[i]->rawFitnesses();
        REQUIRE(got.size() == expected[i].size());
        for(std::size_t k = 0; k < got.size(); ++k) {
            const double deviation = std::abs(got[k] - expected[i][k]);
            const double relative =
                expected[i][k] != 0. ? deviation / std::abs(expected[i][k]) : deviation;
            largest = std::max(largest, relative);
            INFO(
                "result " << k << ": the batch " << got[k] << ", evaluate() " << expected[i][k]
                          << ", relative deviation " << relative
            );
            CHECK(deviation <= settings.relative_tolerance * std::abs(expected[i][k]));
        }
    }
    return largest;
}

/******************************************************************************/

} /* namespace Gem::Geneva::Testing */
