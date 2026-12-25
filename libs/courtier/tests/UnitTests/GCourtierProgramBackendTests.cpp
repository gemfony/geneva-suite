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
 * Tests of the program backend of the batch consumer: one call of an external program per batch.
 * The program is a tiny evaluator the test build makes (programs/GBatchTestEvaluator.cpp), so no
 * special hardware or interpreter is needed.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/batch/GBatchConsumerT.hpp"
#include "courtier/batch/GProgramBackendT.hpp"

using Gem::Courtier::Batch::BatchView;
using Gem::Courtier::Batch::GMarshallerBase;
using Gem::Courtier::Batch::GProgramBackendT;

namespace {

/**
 * @brief Writes a configuration of the program backend that runs the test evaluator
 * @param name The file's name in the process's scratch directory
 * @param options The custom options (a misbehaviour of the evaluator), empty for none
 * @param time_limit The time limit, in seconds (0: none)
 * @return The file
 */
std::filesystem::path
programConfig(const std::string &name, const std::string &options = "", int time_limit = 0) {
    const auto file = Gem::Common::Testing::processScratchPath(name);
    std::ofstream out(file);
    out << R"({ "program_name": { "value": ")" << GEM_BATCH_TEST_EVALUATOR << R"(" }, )"
        << R"("evaluation_time_limit": { "value": ")" << time_limit << R"(" })";
    if(not options.empty()) {
        out << R"(, "custom_options": { "value": ")" << options << R"(" })";
    }
    out << " }\n";
    return file;
}

/** @brief The buffers of a batch and their view */
template <typename scalar_type>
struct Batch {
    std::vector<scalar_type> parameters;
    std::vector<scalar_type> results;
    std::vector<std::string> failures;
    std::vector<std::byte> constants;
    std::size_t n_items = 0;
    std::size_t dim = 0;
    std::size_t n_results = 1;

    /** @brief The view of the buffers @return It */
    [[nodiscard]] BatchView<scalar_type> view() {
        results.assign(n_items * n_results, scalar_type(-1));
        failures.assign(n_items, std::string());
        return BatchView<scalar_type>{
            .parameters = parameters,
            .n_items = n_items,
            .dim = dim,
            .constants = constants,
            .results = results,
            .n_results = n_results,
            .failures = failures
        };
    }
};

/**
 * @brief Evaluates @p batch with a program backend of @p config
 * @param config The backend's configuration file
 * @param batch The batch
 */
template <typename scalar_type>
void evaluateBatch(const std::filesystem::path &config, Batch<scalar_type> &batch) {
    GProgramBackendT<scalar_type> backend(config);
    const GMarshallerBase marshaller;
    backend.initialize(marshaller);
    backend.evaluate(batch.view());
}

/**
 * @brief A marshaller of GFaultyContainer items with two parameters each, (stored number - 2, 1),
 * that completes each item with its results and fails it with its failure
 */
class GTwoValuesMarshaller final
  : public Gem::Courtier::Batch::GEvaluationMarshallerIT<Gem::Courtier::GFaultyContainer, double> {
public:
    [[nodiscard]] std::size_t itemDimension(const item_ptr & /*item*/) const override {
        return 2;
    }
    [[nodiscard]] std::size_t resultsPerItem(const item_ptr & /*item*/) const override {
        return 1;
    }
    void pack(std::span<const item_ptr> items, std::vector<double> &parameters) const override {
        parameters.clear();
        for(const auto &item : items) {
            item->beginProcessing();
            parameters.push_back(static_cast<double>(item->get_stored_number()) - 2.);
            parameters.push_back(1.);
        }
    }
    void unpack(
        std::span<const item_ptr> items,
        const BatchView<double> &batch,
        double evaluation_time
    ) const override {
        received.assign(batch.results.begin(), batch.results.end());
        for(std::size_t i = 0; i < items.size(); ++i) {
            if(not batch.failures[i].empty()) {
                Gem::Courtier::Batch::failProcessing(
                    *items[i],
                    batch.failures[i],
                    evaluation_time,
                    batch.failedCall()
                );
                continue;
            }
            items[i]->completeProcessing({true}, evaluation_time);
        }
    }

    mutable std::vector<double> received; ///< The results of the last batch
};

} // namespace

TEST_CASE(
    "courtier(program): one call evaluates a batch with several results per item",
    "[courtier][program]"
) {
    Batch<double>
        batch{.parameters = {1., 2., 0., 3., 2., 2.}, .n_items = 3, .dim = 2, .n_results = 2};
    evaluateBatch(programConfig("GProgramBackendRows.json"), batch);
    CHECK(batch.results == std::vector<double>{5., 6., 9., 10., 8., 9.});
    CHECK(batch.failures == std::vector<std::string>(3));

    // A float batch is evaluated alike
    Batch<float> narrow{.parameters = {1.f, 2.f}, .n_items = 1, .dim = 2, .n_results = 1};
    evaluateBatch(programConfig("GProgramBackendFloat.json"), narrow);
    CHECK(narrow.results == std::vector<float>{5.f});

    // The problem constants reach the program as a file of raw bytes
    const double offset = 100.;
    const auto bytes = std::as_bytes(std::span(&offset, 1));
    Batch<double> with_constants{.parameters = {1., 2.}, .n_items = 1, .dim = 2, .n_results = 1};
    with_constants.constants.assign(bytes.begin(), bytes.end());
    evaluateBatch(programConfig("GProgramBackendConstants.json"), with_constants);
    CHECK(with_constants.results == std::vector<double>{105.});
}

TEST_CASE(
    "courtier(program): an item the program marks invalid fails alone",
    "[courtier][program]"
) {
    using Catch::Matchers::ContainsSubstring;
    Batch<double> batch{.parameters = {1., 2., -1., 0., 3., 0.}, .n_items = 3, .dim = 2};
    evaluateBatch(programConfig("GProgramBackendInvalid.json", "--negative-invalid"), batch);
    CHECK(batch.failures[0].empty());
    CHECK_THAT(batch.failures[1], ContainsSubstring("marked the candidate as invalid"));
    CHECK(batch.failures[2].empty());
    CHECK(batch.results[0] == 5.);
    CHECK(batch.results[2] == 9.);
}

TEST_CASE(
    "courtier(program): a NaN result is that of its item and the others keep theirs",
    "[courtier][program]"
) {
    // Python's json.dump writes NaN, which is no JSON. Guards against one such result making the
    // document malformed, which fails the whole batch.
    Batch<double> batch{.parameters = {1., 2., -1., 0., 3., 0.}, .n_items = 3, .dim = 2};
    evaluateBatch(programConfig("GProgramBackendNaN.json", "--negative-nan"), batch);
    CHECK(batch.failures == std::vector<std::string>(3));
    CHECK(batch.results[0] == 5.);
    CHECK(std::isnan(batch.results[1]));
    CHECK(batch.results[2] == 9.);
}

TEST_CASE(
    "courtier(program): a failed call fails every item of its batch with the reason",
    "[courtier][program]"
) {
    using Catch::Matchers::ContainsSubstring;
    const auto failures_with = [](const std::string &name, const std::string &options, int limit) {
        Batch<double> batch{.parameters = {1., 2.}, .n_items = 2, .dim = 1};
        evaluateBatch(programConfig(name, options, limit), batch);
        CHECK(batch.failures[0] == batch.failures[1]);
        return batch.failures[0];
    };
    CHECK_THAT(failures_with("GProgramBackendCrash.json", "--crash", 0), ContainsSubstring("exit"));
    CHECK_THAT(
        failures_with("GProgramBackendSilent.json", "--silent", 0),
        ContainsSubstring("wrote no result file")
    );
    CHECK_THAT(
        failures_with("GProgramBackendGarbage.json", "--garbage", 0),
        ContainsSubstring("malformed")
    );
    CHECK_THAT(
        failures_with("GProgramBackendSlow.json", "--sleep", 1),
        ContainsSubstring("time limit")
    );
}

TEST_CASE(
    "courtier(program): the batch consumer evaluates through the registered program backend",
    "[courtier][program]"
) {
    // The backend is registered under "program" when the library is loaded; its own configuration
    // file is the one the registry's backend reads, in the working directory.
    const auto consumer_config =
        Gem::Common::Testing::processScratchPath("GBatchConsumerProgram.json");
    std::ofstream(consumer_config) << R"({ "backend": { "value": "program" } })" << '\n';
    std::filesystem::create_directories("config");
    std::filesystem::copy_file(
        programConfig("GProgramBackendRegistered.json", "--negative-invalid"),
        Gem::Courtier::PROGRAM_BACKEND_CONFIG_FILE,
        std::filesystem::copy_options::overwrite_existing
    );

    auto owned_marshaller = std::make_unique<GTwoValuesMarshaller>();
    const auto *const marshaller = owned_marshaller.get(); // the consumer owns it
    Gem::Courtier::Batch::GBatchConsumerT<Gem::Courtier::GFaultyContainer, double> consumer(
        std::move(owned_marshaller),
        consumer_config
    );
    auto batch = Gem::Courtier::makeBatch(3, 1); // stored numbers 1, 2, 3: first values -1, 0, 1
    const Gem::Courtier::GBatchOutcome outcome = consumer.processBatch(
        std::span<std::unique_ptr<Gem::Courtier::GFaultyContainer>>(batch.data(), batch.size()),
        Gem::Courtier::waitForAll()
    );
    CHECK(consumer.activeBackendName() == "program");
    REQUIRE(marshaller->received.size() == 3);
    CHECK(marshaller->received[1] == 1.);
    CHECK(marshaller->received[2] == 2.);
    CHECK(batch[1]->is_processed());
    CHECK(batch[2]->is_processed());
    // The program marked it invalid
    CHECK(outcome.slots[0].state == Gem::Courtier::SlotState::ERROR_REPORTED);
    CHECK(batch[0]->has_errors());
}

/******************************************************************************/
// A call of the program that fails as a whole fails every item of the batch, and each slot's
// outcome carries how the program ended and the end of its output, as an external evaluator's
// does. Guards against a failed batch whose outcome says only that it failed.
TEST_CASE(
    "courtier(program): a failed call's exit status and output reach every slot's outcome",
    "[courtier][program]"
) {
    using Catch::Matchers::ContainsSubstring;
    Gem::Courtier::Batch::GBatchConsumerT<Gem::Courtier::GFaultyContainer, double> consumer(
        std::make_unique<GTwoValuesMarshaller>(),
        std::make_unique<GProgramBackendT<double>>(
            programConfig("GProgramBackendCrash.json", "--crash")
        )
    );
    auto batch = Gem::Courtier::makeBatch(2, 1);
    const Gem::Courtier::GBatchOutcome outcome = consumer.processBatch(
        std::span<std::unique_ptr<Gem::Courtier::GFaultyContainer>>(batch.data(), batch.size()),
        Gem::Courtier::waitForAll()
    );
    REQUIRE(outcome.count(Gem::Courtier::SlotState::ERROR_REPORTED) == 2);
    for(const auto &slot : outcome.slots) {
        REQUIRE(slot.attempts.size() == 1);
        CHECK(slot.attempts[0].exit_code == std::optional<int>(3));
        CHECK_THAT(slot.attempts[0].output_tail, ContainsSubstring("gives up on this batch"));
    }
    CHECK_THAT(outcome.describe(), ContainsSubstring("exit status 3"));
}
