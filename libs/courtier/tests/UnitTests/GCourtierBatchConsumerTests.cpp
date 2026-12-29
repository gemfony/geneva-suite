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
 * Tests of the batch consumer. They need no device and no program: the consumer is built around
 * stand-in backends that compute on the host. They cover what the consumer itself is responsible
 * for: batches of several concurrent submitters reach the backend one at a time and from one
 * thread, only the slots that are due are evaluated, several results per item and a failure of one
 * item reach the marshaller, a batch of mixed shapes is refused, the backend registry is asked by
 * the name of the configuration, and a backend whose initialization failed is made anew. The CUDA
 * backend's launch decisions, which need no device, are tested here as well.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "GSimNetTestSupport.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GSettings.hpp"
#include "common/concurrency/GCompletionLatch.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GSubmissionPolicy.hpp" // the policy of waitForAll()
#include "courtier/batch/GBatchConsumerProviderT.hpp"
#include "courtier/batch/GBatchConsumerT.hpp"
#include "courtier/batch/GCUDABackendT.hpp" // the launch decisions, which need no device
#include "courtier/consumers/GStdThreadConsumerT.hpp"

using Gem::Courtier::FaultMode;
using Gem::Courtier::GFaultyContainer;
using Gem::Courtier::makeBatch;
using Gem::Courtier::ProcessingStatus;
using Gem::Courtier::Batch::BatchView;
using Gem::Courtier::Batch::GBatchConsumerT;
using Gem::Courtier::Batch::GEvaluationBackendIT;
using Gem::Courtier::Batch::GEvaluationMarshallerIT;
using Gem::Courtier::Batch::GMarshallerBase;
using namespace std::chrono_literals;

namespace {

using item_ptr = std::unique_ptr<GFaultyContainer>;

/** @brief What the stand-ins observe, shared with the test. */
struct Observations {
    std::atomic<int> inside{0};             ///< Callers currently inside the backend
    std::atomic<int> max_inside{0};         ///< The largest number of callers seen inside at once
    std::atomic<std::size_t> mismatches{0}; ///< Results that did not belong to their item
    /// evaluate() calls not made by the first caller's thread
    std::atomic<std::size_t> foreign_thread_calls{0};
    std::atomic<std::thread::id> device_thread; ///< The thread of the first evaluate() call
};

/**
 * @brief Writes the first parameter of each item as its every result
 * @param batch The batch
 */
void firstParameterAsResults(const BatchView<double> &batch) {
    for(std::size_t i = 0; i < batch.n_items; ++i) {
        for(std::size_t k = 0; k < batch.n_results; ++k) {
            batch.results[i * batch.n_results + k] = batch.parameters[i * batch.dim];
        }
    }
}

/**
 * @brief A backend that "evaluates" on the host: the fitness of an item is its first parameter. It
 * stays inside evaluate() for a while, so two unserialized callers are certain to overlap.
 */
class GStandInBackend final : public GEvaluationBackendIT<double> {
public:
    explicit GStandInBackend(std::shared_ptr<Observations> seen)
      : seen_(std::move(seen)) { /* nothing */
    }

    void initialize(const GMarshallerBase & /*marshaller*/) override { /* nothing to prepare */
    }

    void evaluate(const BatchView<double> &batch) override {
        std::thread::id expected{}; // no thread yet
        if(not seen_->device_thread.compare_exchange_strong(expected, std::this_thread::get_id()) &&
           expected != std::this_thread::get_id()) {
            seen_->foreign_thread_calls.fetch_add(1);
        }
        const int now = seen_->inside.fetch_add(1) + 1;
        int seen_max = seen_->max_inside.load();
        while(now > seen_max && not seen_->max_inside.compare_exchange_weak(seen_max, now)) {
            /* retry */
        }
        std::this_thread::sleep_for(20ms);
        firstParameterAsResults(batch);
        seen_->inside.fetch_sub(1);
    }

    [[nodiscard]] std::string name() const override {
        return "stand-in";
    }

private:
    std::shared_ptr<Observations> seen_;
};

/**
 * @brief Marshals a GFaultyContainer as one parameter, its stored number, and checks on the way
 * back that each result is the one computed for its own item.
 */
class GStandInMarshaller final : public GEvaluationMarshallerIT<GFaultyContainer, double> {
public:
    explicit GStandInMarshaller(std::shared_ptr<Observations> seen)
      : seen_(std::move(seen)) { /* nothing */
    }

    [[nodiscard]] std::size_t itemDimension(const item_ptr & /*item*/) const override {
        return 1;
    }
    [[nodiscard]] std::size_t resultsPerItem(const item_ptr & /*item*/) const override {
        return 1;
    }

    void pack(std::span<const item_ptr> items, std::vector<double> &parameters) const override {
        parameters.resize(items.size());
        for(std::size_t i = 0; i < items.size(); ++i) {
            parameters[i] = static_cast<double>(items[i]->get_stored_number());
        }
    }

    void unpack(
        std::span<const item_ptr> items,
        const BatchView<double> &batch,
        double /*evaluation_time*/
    ) const override {
        for(std::size_t i = 0; i < items.size(); ++i) {
            if(batch.results[i] != static_cast<double>(items[i]->get_stored_number())) {
                seen_->mismatches.fetch_add(1);
            }
            items[i]->markAsProcessedWith({true});
        }
    }

private:
    std::shared_ptr<Observations> seen_;
};

/**
 * @brief A backend that "evaluates" on the host (the fitness of an item is its first parameter)
 * and counts the items it was asked for.
 */
class GCountingBackend final : public GEvaluationBackendIT<double> {
public:
    explicit GCountingBackend(std::shared_ptr<std::size_t> n_evaluated)
      : n_evaluated_(std::move(n_evaluated)) { /* nothing */
    }

    void initialize(const GMarshallerBase & /*marshaller*/) override { /* nothing to prepare */
    }

    void evaluate(const BatchView<double> &batch) override {
        *n_evaluated_ += batch.n_items;
        firstParameterAsResults(batch);
    }

    [[nodiscard]] std::string name() const override {
        return "counting";
    }

private:
    std::shared_ptr<std::size_t> n_evaluated_;
};

/**
 * @brief Marshals a GFaultyContainer as its stored number. The item with number @p missing is
 * left unprocessed the first time it comes back (as if it had gone missing), so the consumer
 * sees a second round in which the other items are already processed. Each item's stored
 * result tells whether it was the first result given to that item. Null items are counted, not
 * touched.
 */
class GSelectiveMarshaller final : public GEvaluationMarshallerIT<GFaultyContainer, double> {
public:
    explicit GSelectiveMarshaller(std::size_t missing)
      : missing_(missing) { /* nothing */
    }

    [[nodiscard]] std::size_t itemDimension(const item_ptr & /*item*/) const override {
        return 1;
    }
    [[nodiscard]] std::size_t resultsPerItem(const item_ptr & /*item*/) const override {
        return 1;
    }

    void pack(std::span<const item_ptr> items, std::vector<double> &parameters) const override {
        parameters.resize(items.size());
        for(std::size_t i = 0; i < items.size(); ++i) {
            if(not items[i]) {
                ++null_items_seen;
                parameters[i] = 0.;
                continue;
            }
            parameters[i] = static_cast<double>(items[i]->get_stored_number());
        }
    }

    void unpack(
        std::span<const item_ptr> items,
        const BatchView<double> & /*batch*/,
        double /*evaluation_time*/
    ) const override {
        for(const auto &item : items) {
            if(not item) {
                ++null_items_seen;
                continue;
            }
            const std::size_t visits = ++unpack_visits[item->get_stored_number()];
            if(item->get_stored_number() == missing_ && visits == 1) {
                // fails once: evaluated again by the consumer, within the policy's retries
                Gem::Courtier::Batch::failProcessing(*item, "fails once", 0.);
                continue;
            }
            const bool first_result = marked_.insert(item->get_stored_number()).second;
            item->markAsProcessedWith({first_result});
        }
    }

    mutable std::size_t null_items_seen = 0; ///< Null slots handed to the marshaller
    mutable std::map<std::size_t, std::size_t> unpack_visits; ///< Unpacks per stored number

private:
    std::size_t missing_;
    mutable std::set<std::size_t> marked_; ///< The stored numbers already given a result
};

/**
 * @brief The order in which the lifecycle steps and the backend saw a batch. Written on the
 * evaluation thread, read by the test after processBatch() has returned.
 */
std::vector<std::string> &lifecycleLog() {
    static std::vector<std::string> log;
    return log;
}

/** @brief A pre-processor of a GFaultyContainer that only logs "pre". */
class GLoggingPreProcessor final
  : public Gem::Common::GSerializableFunctionObjectT<GFaultyContainer> {
public:
    GLoggingPreProcessor() = default;

protected:
    bool process_(GFaultyContainer & /*p*/) override {
        lifecycleLog().emplace_back("pre");
        return true;
    }

private:
    [[nodiscard]] Gem::Common::GSerializableFunctionObjectT<GFaultyContainer> *
    clone_() const override {
        // The raw return is the clone_() contract.
        return new GLoggingPreProcessor(*this);
    }
};

/**
 * @brief A backend that logs "device", stays inside evaluate() for 20 ms and returns the first
 * parameter of each item.
 */
class GLoggingBackend final : public GEvaluationBackendIT<double> {
public:
    void initialize(const GMarshallerBase & /*marshaller*/) override { /* nothing to prepare */
    }

    void evaluate(const BatchView<double> &batch) override {
        lifecycleLog().emplace_back("device");
        std::this_thread::sleep_for(20ms);
        firstParameterAsResults(batch);
    }

    [[nodiscard]] std::string name() const override {
        return "logging";
    }
};

/**
 * @brief A marshaller that keeps the processing rule of GEvaluationMarshallerIT for a
 * GProcessingContainerT item: pack() begins each item, unpack() completes it, or fails it with the
 * reason the backend wrote. It records the results it is given, row by row, and asks for
 * @p n_results results per item.
 */
class GLifecycleMarshaller final : public GEvaluationMarshallerIT<GFaultyContainer, double> {
public:
    explicit GLifecycleMarshaller(std::size_t n_results = 1)
      : n_results_(n_results) { /* nothing */
    }

    [[nodiscard]] std::size_t itemDimension(const item_ptr & /*item*/) const override {
        return 1;
    }
    [[nodiscard]] std::size_t resultsPerItem(const item_ptr & /*item*/) const override {
        return n_results_;
    }

    void pack(std::span<const item_ptr> items, std::vector<double> &parameters) const override {
        parameters.resize(items.size());
        for(std::size_t i = 0; i < items.size(); ++i) {
            try {
                items[i]->beginProcessing();
            }
            // NOLINTNEXTLINE(bugprone-empty-catch): recorded on the item; it fails alone
            catch(const Gem::Courtier::GProcessingException &) {
            }
            parameters[i] = static_cast<double>(items[i]->get_stored_number());
        }
    }

    void unpack(
        std::span<const item_ptr> items,
        const BatchView<double> &batch,
        const double evaluation_time
    ) const override {
        received.clear();
        for(std::size_t i = 0; i < items.size(); ++i) {
            const auto row = batch.results.subspan(i * batch.n_results, batch.n_results);
            received.emplace_back(row.begin(), row.end());
            if(not batch.failures[i].empty()) {
                Gem::Courtier::Batch::failProcessing(*items[i], batch.failures[i], evaluation_time);
                continue;
            }
            if(not items[i]->is_due_for_processing()) {
                continue;
            }
            try {
                items[i]->completeProcessing({true}, evaluation_time);
            }
            // NOLINTNEXTLINE(bugprone-empty-catch): recorded on the item; it fails alone
            catch(const Gem::Courtier::GProcessingException &) {
            }
        }
    }

    mutable std::vector<std::vector<double>> received; ///< The result rows of the last batch

private:
    std::size_t n_results_;
};

/**
 * @brief A backend that writes, for each item, its first parameter plus k as its result k, and a
 * failure for the items whose first parameter is @p failing
 */
class GRowsBackend final : public GEvaluationBackendIT<double> {
public:
    explicit GRowsBackend(double failing = -1.)
      : failing_(failing) { /* nothing */
    }

    void initialize(const GMarshallerBase & /*marshaller*/) override { /* nothing to prepare */
    }

    void evaluate(const BatchView<double> &batch) override {
        for(std::size_t i = 0; i < batch.n_items; ++i) {
            const double first = batch.parameters[i * batch.dim];
            for(std::size_t k = 0; k < batch.n_results; ++k) {
                batch.results[i * batch.n_results + k] = first + static_cast<double>(k);
            }
            if(first == failing_) {
                batch.failures[i] = "the stand-in cannot evaluate this item";
            }
        }
    }

    [[nodiscard]] std::string name() const override {
        return "rows";
    }

private:
    double failing_;
};

/** @brief A backend whose first calls fail as a whole (they throw); then it evaluates as GRowsBackend */
class GFailingCallsBackend final : public GEvaluationBackendIT<double> {
public:
    explicit GFailingCallsBackend(std::size_t failing_calls)
      : failing_calls_(failing_calls) { /* nothing */
    }

    void initialize(const GMarshallerBase &marshaller) override {
        rows_.initialize(marshaller);
    }

    void evaluate(const BatchView<double> &batch) override {
        if(calls_++ < failing_calls_) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer() << "the device was busy" << '\n'
            );
        }
        rows_.evaluate(batch);
    }

    [[nodiscard]] std::string name() const override {
        return "failing-calls";
    }

    /** @return The calls so far */
    [[nodiscard]] std::size_t calls() const {
        return calls_;
    }

private:
    std::size_t failing_calls_;
    std::size_t calls_ = 0;
    GRowsBackend rows_;
};

/**
 * @brief A marshaller whose items report as many results as their stored number (a batch of
 * mixed shapes); it never packs, as the consumer refuses the batch before
 */
class GMixedShapesMarshaller final : public GEvaluationMarshallerIT<GFaultyContainer, double> {
public:
    [[nodiscard]] std::size_t itemDimension(const item_ptr & /*item*/) const override {
        return 1;
    }
    [[nodiscard]] std::size_t resultsPerItem(const item_ptr &item) const override {
        return item->get_stored_number();
    }
    void
    pack(std::span<const item_ptr> /*items*/, std::vector<double> & /*parameters*/) const override {
        packed = true;
    }
    void unpack(std::span<const item_ptr>, const BatchView<double> &, double) const override {
        /* never reached */
    }

    mutable bool packed = false; ///< Whether pack() was called
};

/**
 * @brief A registered backend whose initialization fails as long as @p initializations_failing
 * says so; it counts the backends made. The fitness of an item is its first parameter.
 */
class GFlakyInitBackend final : public GEvaluationBackendIT<double> {
public:
    GFlakyInitBackend() {
        ++made;
    }

    void initialize(const GMarshallerBase & /*marshaller*/) override {
        if(initializations_failing > 0) {
            --initializations_failing;
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer() << "the stand-in cannot be initialized\n"
            );
        }
    }

    void evaluate(const BatchView<double> &batch) override {
        firstParameterAsResults(batch);
    }

    [[nodiscard]] std::string name() const override {
        return "flaky";
    }

    static inline std::size_t made = 0;                    ///< Backends made so far
    static inline std::size_t initializations_failing = 0; ///< Initializations still to fail
};

/** @brief A float backend of the registry that only names itself */
class GFloatOnlyBackend final : public GEvaluationBackendIT<float> {
public:
    void initialize(const GMarshallerBase & /*marshaller*/) override { /* nothing to prepare */
    }
    void evaluate(const BatchView<float> & /*batch*/) override { /* nothing to evaluate */
    }
    [[nodiscard]] std::string name() const override {
        return "float-only";
    }
};

/**
 * @brief Writes a batch consumer's configuration file that names @p backend
 * @param name The file's name in the process's scratch directory
 * @param backend The backend's name
 * @return The file
 */
std::filesystem::path batchConfig(const std::string &name, const std::string &backend) {
    const auto file = Gem::Common::Testing::processScratchPath(name);
    std::ofstream(file) << R"({ "backend": { "value": ")" << backend << R"(" } })" << '\n';
    return file;
}

/**
 * @brief Submits @p batch to @p consumer, a failed item evaluated again once
 * @param consumer The consumer
 * @param batch The batch
 */
template <typename consumer_type>
void submit(consumer_type &consumer, std::vector<item_ptr> &batch) {
    auto policy = Gem::Courtier::waitForAll();
    policy.max_failed_retries = 1;
    consumer.processBatch(std::span<item_ptr>(batch.data(), batch.size()), policy);
}

/**
 * @brief Submits @p batch to @p consumer without a retry and says why it could not be evaluated
 * @param consumer The consumer
 * @param batch The batch
 * @return The error every slot reported (empty if every item was evaluated); a slot whose error
 *         differs from the first is reported as "slots differ"
 */
template <typename consumer_type>
std::string failureOf(consumer_type &consumer, std::vector<item_ptr> &batch) {
    const Gem::Courtier::GBatchOutcome outcome = consumer.processBatch(
        std::span<item_ptr>(batch.data(), batch.size()),
        Gem::Courtier::waitForAll()
    );
    if(outcome.count(Gem::Courtier::SlotState::EVALUATED) == outcome.slots.size()) {
        return {};
    }
    std::string first = outcome.slots.front().attempts.empty()
                          ? std::string("no attempt")
                          : outcome.slots.front().attempts.front().message;
    for(const auto &slot : outcome.slots) {
        if(slot.state != Gem::Courtier::SlotState::ERROR_REPORTED || slot.attempts.empty() ||
           slot.attempts.front().message != first) {
            return "slots differ";
        }
    }
    return first;
}

} /* anonymous namespace */

TEST_CASE(
    "courtier(batch): batches of concurrent submitters reach the backend one at a time and from "
    "one thread",
    "[courtier][batch]"
) {
    constexpr std::size_t N = 64;
    constexpr int ROUNDS = 5;

    const auto seen = std::make_shared<Observations>();
    GBatchConsumerT<GFaultyContainer, double> consumer(
        std::make_unique<GStandInMarshaller>(seen),
        std::make_unique<GStandInBackend>(seen)
    );
    CHECK(consumer.activeBackendName() == "(uninitialised)");

    auto batch_a = makeBatch(N, 0);
    auto batch_b = makeBatch(N, 1000);

    // Both submitters start together and submit several rounds each, as two algorithms sharing the
    // one process consumer would.
    Gem::Common::Concurrency::GCompletionLatch start{1};
    const auto submit_rounds = [&](std::vector<item_ptr> &batch) {
        start.wait();
        for(int r = 0; r < ROUNDS; ++r) {
            submit(consumer, batch);
        }
    };
    {
        const std::jthread a(submit_rounds, std::ref(batch_a));
        const std::jthread b(submit_rounds, std::ref(batch_b));
        start.count_down();
    }

    CHECK(consumer.activeBackendName() == "stand-in");
    CHECK(seen->max_inside.load() == 1);           // never two batches in the backend at once
    CHECK(seen->foreign_thread_calls.load() == 0); // and always from the same thread
    CHECK(seen->device_thread.load() != std::this_thread::get_id());
    CHECK(seen->mismatches.load() == 0); // every result reached the item it was computed for
    for(const auto &batch : {std::cref(batch_a), std::cref(batch_b)}) {
        for(const auto &it : batch.get()) {
            CHECK(it->is_processed());
        }
    }
}

// One linear scenario: the cognitive-complexity score comes from the expansion of the Catch2
// assertion macros in the per-slot loop, not from branching.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST_CASE(
    "courtier(batch): only the slots that are due are evaluated; null slots are skipped",
    "[courtier][batch]"
) {
    constexpr std::size_t MISSING = 2;

    const auto n_evaluated = std::make_shared<std::size_t>(0);
    auto owned_marshaller = std::make_unique<GSelectiveMarshaller>(MISSING);
    const auto *const marshaller = owned_marshaller.get(); // the consumer owns it
    GBatchConsumerT<GFaultyContainer, double> consumer(
        std::move(owned_marshaller),
        std::make_unique<GCountingBackend>(n_evaluated)
    );

    // A null slot first, then three items. Item MISSING fails in the first round, so the second
    // round has a null slot, two processed slots and one due slot.
    std::vector<item_ptr> batch;
    batch.push_back(nullptr);
    batch.push_back(std::make_unique<GFaultyContainer>(1, FaultMode::NONE));
    batch.push_back(std::make_unique<GFaultyContainer>(MISSING, FaultMode::NONE));
    batch.push_back(std::make_unique<GFaultyContainer>(3, FaultMode::NONE));
    const GFaultyContainer *const first_address = batch[1].get();

    submit(consumer, batch);

    CHECK(*n_evaluated == 4); // three items in the first round, the failed one in the second
    CHECK(marshaller->null_items_seen == 0);
    CHECK(batch[0] == nullptr);
    CHECK(batch[1].get() == first_address); // the items stay in their slots
    for(std::size_t slot = 1; slot < batch.size(); ++slot) {
        REQUIRE(batch[slot]);
        CHECK(batch[slot]->processingStatus() == ProcessingStatus::PROCESSED);
        // Evaluated once only: a processed slot was not evaluated again in the second round.
        CHECK(batch[slot]->storedResult() == true);
        CHECK(
            marshaller->unpack_visits[batch[slot]->get_stored_number()] ==
            (slot == MISSING ? 2U : 1U)
        );
    }
}

TEST_CASE(
    "courtier(batch): a processing container keeps the processing contract on the batch path",
    "[courtier][batch]"
) {
    // The processing can be split around the evaluation of a batch for every processable item,
    // not only for a user's individuals: GProcessable::beginProcessing() and
    // GProcessingContainerT::completeProcessing().
    lifecycleLog().clear();
    GBatchConsumerT<GFaultyContainer, double> consumer(
        std::make_unique<GLifecycleMarshaller>(),
        std::make_unique<GLoggingBackend>()
    );
    std::vector<item_ptr> batch = makeBatch(2, 1);
    for(auto &item : batch) {
        item->registerPreProcessor(std::make_unique<GLoggingPreProcessor>());
    }

    submit(consumer, batch);

    CHECK(lifecycleLog() == std::vector<std::string>{"pre", "pre", "device"});
    for(const auto &item : batch) {
        CHECK(item->processingStatus() == ProcessingStatus::PROCESSED);
        CHECK(item->storedResult() == true);
        CHECK(std::get<1>(item->processingTimes()) >= 0.02); // the evaluation of the batch
    }

    GFaultyContainer &item = *batch[0];
    item.set_processing_status(ProcessingStatus::DO_PROCESS);
    item.beginProcessing();

    // A copy of a begun item is not begun
    GFaultyContainer copy(item);
    CHECK_THROWS_AS(copy.completeProcessing({true}), Gem::Common::GException);

    // Results given to a begun item belong to completeProcessing(): process() would run the
    // pre-processor a second time.
    CHECK_THROWS_AS(item.process({true}), Gem::Common::GException);
    CHECK(item.processingStatus() == ProcessingStatus::DO_PROCESS);
    CHECK_NOTHROW(item.completeProcessing({true}));
    CHECK(item.processingStatus() == ProcessingStatus::PROCESSED);

    // A new submission of a begun item must be begun again
    item.set_processing_status(ProcessingStatus::DO_PROCESS);
    item.beginProcessing();
    item.mark_as_due_for_processing();
    CHECK_THROWS_AS(item.completeProcessing({true}), Gem::Common::GException);
}

TEST_CASE(
    "courtier(batch): several results per item reach the marshaller and a failed item fails alone",
    "[courtier][batch]"
) {
    using Catch::Matchers::ContainsSubstring;
    auto owned_marshaller = std::make_unique<GLifecycleMarshaller>(3);
    const auto *const marshaller = owned_marshaller.get(); // the consumer owns it
    GBatchConsumerT<GFaultyContainer, double> consumer(
        std::move(owned_marshaller),
        std::make_unique<GRowsBackend>(2.) // the item with the stored number 2 fails
    );
    std::vector<item_ptr> batch = makeBatch(3, 1); // stored numbers 1, 2, 3
    const GFaultyContainer *const failing = batch[1].get();
    const Gem::Courtier::GBatchOutcome outcome = consumer.processBatch(
        std::span<item_ptr>(batch.data(), batch.size()),
        Gem::Courtier::waitForAll()
    );

    // Each item's row holds its results in order
    CHECK(
        marshaller->received ==
        std::vector<std::vector<double>>{{1., 2., 3.}, {2., 3., 4.}, {3., 4., 5.}}
    );
    // The failed item alone is reported, in its own slot; the others are processed
    CHECK(batch[0]->processingStatus() == ProcessingStatus::PROCESSED);
    CHECK(batch[2]->processingStatus() == ProcessingStatus::PROCESSED);
    CHECK(batch[1]->has_errors());
    CHECK(batch[1].get() == failing);
    CHECK(outcome.slots[0].state == Gem::Courtier::SlotState::EVALUATED);
    CHECK(outcome.slots[1].state == Gem::Courtier::SlotState::ERROR_REPORTED);
    CHECK(outcome.slots[2].state == Gem::Courtier::SlotState::EVALUATED);

    // The failure is recorded on the item as an exception out of its evaluation would be
    GFaultyContainer item(7, FaultMode::NONE);
    item.set_processing_status(ProcessingStatus::DO_PROCESS);
    item.beginProcessing();
    Gem::Courtier::Batch::failProcessing(item, "the backend cannot evaluate it", 0.5);
    CHECK(item.processingStatus() == ProcessingStatus::EXCEPTION_CAUGHT);
    CHECK_THAT(item.storedErrorDescriptions(), ContainsSubstring("the backend cannot evaluate it"));
    CHECK(std::get<1>(item.processingTimes()) == 0.5);
    // An item that is not due any more is left as it is
    Gem::Courtier::Batch::failProcessing(item, "again", 0.);
    CHECK_FALSE(item.storedErrorDescriptions().contains("again"));
}

TEST_CASE(
    "courtier(batch): a batch whose items differ in their number of results is refused",
    "[courtier][batch]"
) {
    using Catch::Matchers::ContainsSubstring;
    auto owned_marshaller = std::make_unique<GMixedShapesMarshaller>();
    const auto *const marshaller = owned_marshaller.get(); // the consumer owns it
    GBatchConsumerT<GFaultyContainer, double> consumer(
        std::move(owned_marshaller),
        std::make_unique<GRowsBackend>()
    );
    std::vector<item_ptr> batch = makeBatch(2, 1); // one result, then two
    CHECK_THAT(
        failureOf(consumer, batch),
        ContainsSubstring("item 1 has 1 parameters and 2 results, item 0 1 and 1")
    );
    CHECK_FALSE(marshaller->packed);
}

TEST_CASE(
    "courtier(batch): the configured backend is taken from the registry and an unknown one is "
    "refused naming the registered ones",
    "[courtier][batch]"
) {
    using Catch::Matchers::ContainsSubstring;
    using Gem::Courtier::Batch::backendProviderStore;
    using Gem::Courtier::Batch::registerBackend;
    if(not backendProviderStore<double>()->contains("rows")) {
        registerBackend<GRowsBackend>("rows");
    }
    if(not backendProviderStore<float>()->contains("float-only")) {
        registerBackend<GFloatOnlyBackend>("float-only");
    }
    CHECK_THROWS_WITH(
        registerBackend<GRowsBackend>("rows"),
        ContainsSubstring("registered already")
    );

    // A registered backend evaluates a batch
    auto owned_marshaller = std::make_unique<GLifecycleMarshaller>(2);
    const auto *const marshaller = owned_marshaller.get(); // the consumer owns it
    GBatchConsumerT<GFaultyContainer, double> consumer(
        std::move(owned_marshaller),
        batchConfig("GBatchConsumerRows.json", "rows")
    );
    std::vector<item_ptr> batch = makeBatch(2, 5);
    submit(consumer, batch);
    CHECK(consumer.activeBackendName() == "rows");
    CHECK(marshaller->received == std::vector<std::vector<double>>{{5., 6.}, {6., 7.}});

    // An unknown name is refused when the consumer is built, with the names there are
    const auto unknown = [](const std::string &backend) {
        try {
            const GBatchConsumerT<GFaultyContainer, double> refused(
                std::make_unique<GLifecycleMarshaller>(2),
                batchConfig("GBatchConsumerUnknown.json", backend)
            );
        }
        catch(const Gem::Common::GException &e) {
            return std::string(e.what());
        }
        return std::string();
    };
    const std::string none = unknown("no-such-backend");
    CHECK_THAT(none, ContainsSubstring("backend 'no-such-backend' is not registered for double"));
    CHECK_THAT(none, ContainsSubstring("The registered double backends: "));
    CHECK_THAT(none, ContainsSubstring("rows"));
    CHECK_THAT(
        unknown("float-only"),
        ContainsSubstring(
            "'float-only' is not registered for double values: the backend has no "
            "double form"
        )
    );
    if(not backendProviderStore<double>()->contains("cuda")) {
        CHECK_THAT(unknown("cuda"), ContainsSubstring("this build has no CUDA backend"));
    }
}

TEST_CASE(
    "courtier(batch): a backend whose initialization failed is made anew by the next batch",
    "[courtier][batch]"
) {
    // Guards against a later batch reaching a backend that was never initialized: each batch
    // tries again, with a new backend from the registry, and reports the reason again.
    using Catch::Matchers::ContainsSubstring;
    if(not Gem::Courtier::Batch::backendProviderStore<double>()->contains("flaky")) {
        Gem::Courtier::Batch::registerBackend<GFlakyInitBackend>("flaky");
    }
    GFlakyInitBackend::made = 0;
    GFlakyInitBackend::initializations_failing = 2;
    GBatchConsumerT<GFaultyContainer, double> consumer(
        std::make_unique<GLifecycleMarshaller>(),
        batchConfig("GBatchConsumerFlaky.json", "flaky")
    );
    const auto failure_of_a_batch = [&consumer] {
        std::vector<item_ptr> batch = makeBatch(2, 1);
        return failureOf(consumer, batch);
    };

    CHECK_THAT(failure_of_a_batch(), ContainsSubstring("the stand-in cannot be initialized"));
    CHECK(consumer.activeBackendName() == "(uninitialised)");
    CHECK_THAT(failure_of_a_batch(), ContainsSubstring("the stand-in cannot be initialized"));
    CHECK(failure_of_a_batch().empty());
    CHECK(consumer.activeBackendName() == "flaky");
    CHECK(GFlakyInitBackend::made == 3);
}

TEST_CASE(
    "courtier(batch): a supplied backend whose initialization failed is tried again and then used",
    "[courtier][batch]"
) {
    // The caller supplied one backend, and there is no other: guards against a failed
    // initialization that loses it, so that a later batch has none.
    using Catch::Matchers::ContainsSubstring;
    GFlakyInitBackend::made = 0;
    GFlakyInitBackend::initializations_failing = 2;
    GBatchConsumerT<GFaultyContainer, double> consumer(
        std::make_unique<GLifecycleMarshaller>(),
        std::make_unique<GFlakyInitBackend>()
    );
    for(int i = 0; i < 2; ++i) {
        std::vector<item_ptr> batch = makeBatch(2, 1);
        CHECK_THAT(
            failureOf(consumer, batch),
            ContainsSubstring("the stand-in cannot be initialized")
        );
        CHECK(consumer.activeBackendName() == "(uninitialised)");
    }
    for(int i = 0; i < 2; ++i) {
        std::vector<item_ptr> batch = makeBatch(2, 1);
        CHECK(failureOf(consumer, batch).empty());
        CHECK(consumer.activeBackendName() == "flaky");
    }
    CHECK(GFlakyInitBackend::made == 1);

    // One that never succeeds goes with its consumer
    GFlakyInitBackend::initializations_failing = 1;
    {
        GBatchConsumerT<GFaultyContainer, double> unused(
            std::make_unique<GLifecycleMarshaller>(),
            std::make_unique<GFlakyInitBackend>()
        );
        std::vector<item_ptr> batch = makeBatch(1, 1);
        CHECK_FALSE(failureOf(unused, batch).empty());
    }
    GFlakyInitBackend::initializations_failing = 0;
}

// The CUDA backend refuses, before the launch, more threads per item than a block of the kernel
// holds on the device, and more shared memory per block than a launch gets (48 KB); the limits
// themselves are accepted. The decision needs no device.
namespace {

/** @brief A post-processor that submits a batch of its own to a consumer, for a refinement, say */
class GSubmittingPostProcessor final
  : public Gem::Common::GSerializableFunctionObjectT<GFaultyContainer> {
public:
    GSubmittingPostProcessor() = default;
    /// The consumer it submits to; outlives the batch
    static inline Gem::Courtier::GBaseConsumerT<GFaultyContainer> *consumer = nullptr;

protected:
    bool process_(GFaultyContainer & /*p*/) override {
        auto inner = makeBatch(2, 100);
        consumer->processBatch(
            std::span<item_ptr>(inner.data(), inner.size()),
            Gem::Courtier::waitForAll()
        );
        return true;
    }

private:
    [[nodiscard]] Gem::Common::GSerializableFunctionObjectT<GFaultyContainer> *
    clone_() const override {
        // The raw return is the clone_() contract.
        return new GSubmittingPostProcessor(*this);
    }
};

/** @brief A backend whose first call waits until the test lets it go */
class GHeldBackend final : public GEvaluationBackendIT<double> {
public:
    using latch_type = Gem::Common::Concurrency::GCompletionLatch;
    /** @brief @param entered Counted down in the first call @param release Ends its wait */
    GHeldBackend(std::shared_ptr<latch_type> entered, std::shared_ptr<latch_type> release)
      : entered_(std::move(entered))
      , release_(std::move(release)) { /* nothing */
    }
    void initialize(const GMarshallerBase & /*marshaller*/) override { /* nothing to prepare */
    }
    void evaluate(const BatchView<double> &batch) override {
        if(calls_++ == 0) {
            entered_->count_down();
            std::ignore = release_->wait_for(10s);
        }
        firstParameterAsResults(batch);
    }
    [[nodiscard]] std::string name() const override {
        return "held";
    }

private:
    std::shared_ptr<latch_type> entered_;
    std::shared_ptr<latch_type> release_;
    std::size_t calls_ = 0;
};

} // namespace

// A pre- or post-processor runs on the one evaluation thread. A batch it submits to the same consumer
// is refused, and the item fails with the reason. Guards against a batch that waits for itself.
TEST_CASE(
    "courtier(batch): a batch submitted from the evaluation of a batch is refused",
    "[courtier][batch]"
) {
    GBatchConsumerT<GFaultyContainer, double> consumer{
        std::make_unique<GLifecycleMarshaller>(),
        std::make_unique<GRowsBackend>()
    };
    GSubmittingPostProcessor::consumer = &consumer;
    auto batch = makeBatch(1);
    batch.front()->registerPostProcessor(std::make_unique<GSubmittingPostProcessor>());
    auto failure = std::async(std::launch::async, [&] { return failureOf(consumer, batch); });
    if(failure.wait_for(20s) != std::future_status::ready) {
        // The consumer waits for itself, so neither it nor the future can be destroyed
        std::cerr << "the inner batch was not refused: the consumer waits for itself" << '\n';
        std::abort();
    }
    const std::string reason = failure.get();
    INFO(reason);
    CHECK(reason.contains(
        "processBatch() of the batch consumer was called from a task of the same GThreadPool"
    ));
}

// The wait of a submitter ends while its batch is queued behind another one: the batch is not begun
// when its turn comes. Guards against a stop request or a deadline after which every queued batch is
// still evaluated.
TEST_CASE(
    "courtier(batch): a queued batch is not begun once its wait end is reached",
    "[courtier][batch][waitend]"
) {
    using latch_type = Gem::Common::Concurrency::GCompletionLatch;
    const auto entered = std::make_shared<latch_type>(1);
    const auto release = std::make_shared<latch_type>(1);
    GBatchConsumerT<GFaultyContainer, double> consumer{
        std::make_unique<GLifecycleMarshaller>(),
        std::make_unique<GHeldBackend>(entered, release)
    };
    auto first = makeBatch(1);
    auto running = std::async(std::launch::async, [&] { return failureOf(consumer, first); });
    const bool in_backend = entered->wait_for(10s);

    auto queued = makeBatch(2, 10);
    auto policy = Gem::Courtier::GSubmissionPolicy::allValues();
    policy.wait_end.deadline = std::chrono::steady_clock::now() + 300ms;
    auto waiting = std::async(std::launch::async, [&] {
        return consumer.processBatch(std::span<item_ptr>(queued.data(), queued.size()), policy);
    });
    std::this_thread::sleep_until(*policy.wait_end.deadline + 10ms);
    release->count_down(); // the first batch ends, and the turn of the second one comes
    const Gem::Courtier::GBatchOutcome outcome = waiting.get();
    CHECK(running.get().empty());
    REQUIRE(in_backend);
    CHECK(outcome.wait_ended);
    CHECK(outcome.count(Gem::Courtier::SlotState::OUTSTANDING) == 2);
    CHECK(std::ranges::none_of(queued, [](const item_ptr &p) { return p->is_processed(); }));
}

TEST_CASE("courtier(batch): a CUDA launch the device cannot run is refused", "[courtier][batch]") {
    using Catch::Matchers::ContainsSubstring;
    using Gem::Courtier::Batch::checkCudaLaunch;
    constexpr std::size_t MAX_SHARED = 48UZ * 1024UZ;

    CHECK_THROWS_WITH(
        checkCudaLaunch(32, 0, 16),
        ContainsSubstring("asks for 32 threads per item") &&
            ContainsSubstring("a block of this kernel holds at most 16")
    );
    CHECK_THROWS_WITH(
        checkCudaLaunch(32, MAX_SHARED + 1, 0),
        ContainsSubstring("asks for " + std::to_string(MAX_SHARED + 1) + " bytes") &&
            ContainsSubstring("more than the 49152 bytes a launch gets")
    );
    CHECK_NOTHROW(checkCudaLaunch(32, MAX_SHARED, 32));
    CHECK_NOTHROW(checkCudaLaunch(1024, 300, 0)); // a device that cannot tell is not refused
}

// A batch larger than the items the device evaluates at once takes several waves: the warning
// says so with the numbers; a batch that fits one wave, or a wave that is unknown, gives none.
TEST_CASE(
    "courtier(batch): a CUDA batch above the device's wave is warned about and one within it not",
    "[courtier][batch]"
) {
    using Gem::Courtier::Batch::cudaWaveWarning;
    CHECK(cudaWaveWarning(4, 4, "cuda").empty());
    CHECK(cudaWaveWarning(1, 4, "cuda").empty());
    CHECK(cudaWaveWarning(9, 0, "cuda").empty());
    CHECK(cudaWaveWarning(9, 4, "cuda").contains("population 9 needs 3 waves of 4 candidates"));
}

namespace {

/** @brief The configuration of GFileBackend: one key */
struct GFileBackendConfig {
    double scale = 1.; ///< A factor

    /** @brief The keys @return The description */
    static auto keys() {
        return std::make_tuple(
            Gem::Common::setting("scale", &GFileBackendConfig::scale, "A factor")
        );
    }
};

/** @brief A user's backend with a configuration file of its own, ./config/GFileBackend.json */
class GFileBackend final : public GEvaluationBackendIT<double> {
public:
    void initialize(const GMarshallerBase & /*marshaller*/) override {
        config_ = Gem::Common::readSettings<GFileBackendConfig>(CONFIG_FILE);
    }
    void evaluate(const BatchView<double> &batch) override {
        for(std::size_t i = 0; i < batch.n_items; ++i) {
            batch.results[i] = config_.scale * batch.parameters[i * batch.dim];
        }
    }
    // NOLINTNEXTLINE(modernize-use-string-view): an override of a virtual
    [[nodiscard]] std::string name() const override {
        return "test-file";
    }
    void materializeConfigFile() const override {
        (void)Gem::Common::readSettings<GFileBackendConfig>(CONFIG_FILE);
    }

    static constexpr std::string_view CONFIG_FILE = "./config/GFileBackend.json"; ///< Its file

private:
    GFileBackendConfig config_; ///< Read in initialize()
};

} // namespace

// Under --update_configs the batch consumer's provider writes its own file, the CUDA backend's
// (also in a build without it) and the file of every registered backend, a user's own included.
// The files of an earlier run are removed first, so that only what this run writes is found.
TEST_CASE(
    "The batch consumer's provider writes the file of every registered backend",
    "[courtier][batch][configfiles]"
) {
    namespace Fs = std::filesystem;
    for(const std::string_view file :
        {Gem::Courtier::BATCH_CONSUMER_CONFIG_FILE,
         Gem::Courtier::CUDA_BACKEND_CONFIG_FILE,
         Gem::Courtier::PROGRAM_BACKEND_CONFIG_FILE,
         GFileBackend::CONFIG_FILE}) {
        Fs::remove(Fs::path(file));
        REQUIRE_FALSE(Fs::exists(Fs::path(file)));
    }
    Gem::Courtier::Batch::registerBackend<GFileBackend>("test-file");
    Gem::Courtier::Batch::GBatchConsumerProviderT<GFaultyContainer>().materializeConfigFiles();
    CHECK(Fs::exists(Gem::Courtier::BATCH_CONSUMER_CONFIG_FILE));
    CHECK(Fs::exists(Gem::Courtier::CUDA_BACKEND_CONFIG_FILE));
    CHECK(Fs::exists(Gem::Courtier::PROGRAM_BACKEND_CONFIG_FILE));
    CHECK(Fs::exists(GFileBackend::CONFIG_FILE));
    Gem::Courtier::Batch::backendProviderStore<double>()->remove("test-file");
}

/******************************************************************************/
// A call of the backend that fails as a whole (it throws) is made once more before the submitter
// sees the batch; a second failure fails the items with its reason, and the submitter's policy
// decides about them. Guards against one busy device ending a run, against a backend that keeps
// failing being called for ever, and against a consumer that ends its submitter by throwing.
TEST_CASE(
    "courtier(batch): a backend call that fails as a whole is made once more",
    "[courtier][batch]"
) {
    using Catch::Matchers::ContainsSubstring;
    SECTION("one failed call: the batch is evaluated by the second") {
        auto backend = std::make_unique<GFailingCallsBackend>(1);
        const GFailingCallsBackend *const watch = backend.get();
        GBatchConsumerT<GFaultyContainer, double> consumer(
            std::make_unique<GLifecycleMarshaller>(2),
            std::move(backend)
        );
        std::vector<item_ptr> batch = makeBatch(3, 5);
        submit(consumer, batch);
        CHECK(std::ranges::all_of(batch, [](const item_ptr &p) { return p->is_processed(); }));
        CHECK(consumer.activeBackendName() == "failing-calls");
        CHECK(watch->calls() == 2);
    }
    SECTION("two failed calls: the items fail with the reason") {
        GBatchConsumerT<GFaultyContainer, double> consumer(
            std::make_unique<GLifecycleMarshaller>(2),
            std::make_unique<GFailingCallsBackend>(2)
        );
        std::vector<item_ptr> batch = makeBatch(3, 5);
        CHECK_THAT(failureOf(consumer, batch), ContainsSubstring("the device was busy"));
    }
}

/******************************************************************************/
// The contract of GBaseConsumerT::dispatch_(), for every kind of consumer: a new one joins the list.

namespace {

/** @brief What a test sees of the slots of a batch: the item, its number and how it stands */
using slots_type = std::vector<std::tuple<const GFaultyContainer *, std::size_t, ProcessingStatus>>;

/** @brief @param items A batch @return What its slots hold now */
slots_type slotsOf(std::span<const item_ptr> items) {
    slots_type slots;
    for(const item_ptr &item : items) {
        slots.emplace_back(item.get(), item->get_stored_number(), item->processingStatus());
    }
    return slots;
}

/** @brief A consumer for the test of the contract */
struct ConsumerCase {
    std::string name;
    std::shared_ptr<Gem::Courtier::GBaseConsumerT<GFaultyContainer>> consumer;
    unsigned int evaluation_ms = 0;               ///< How long an evaluation takes
    std::function<void()> result_arrives = [] {}; ///< A result comes while the submitter repairs
    std::size_t n_late = 0;                       ///< The late returns it leaves
};

/**
 * @brief Submits four items, of which one fails and others still run when the wait ends, and
 * checks that nothing changes in the batch while the submitter repairs it
 * @param c The consumer
 */
void checkRangeIsTheSubmitters(const ConsumerCase &c) {
    CAPTURE(c.name);
    std::vector<item_ptr> batch;
    batch.reserve(4);
    for(std::size_t i = 0; i < 4; ++i) {
        batch.push_back(
            i == 1 ? std::make_unique<GFaultyContainer>(i, FaultMode::THROW_PROCESSING)
                   : std::make_unique<GFaultyContainer>(i, FaultMode::SLEEP, c.evaluation_ms)
        );
    }
    auto policy = Gem::Courtier::waitForAll();
    policy.keep_late_returns = true;
    policy.wait_end.deadline = std::chrono::steady_clock::now() + 500ms;
    std::size_t n_calls = 0;
    c.consumer->processBatch(
        std::span(batch),
        policy,
        [&](std::span<item_ptr> items, const Gem::Courtier::GBatchOutcome &, bool) {
            ++n_calls;
            const slots_type before = slotsOf(items);
            c.result_arrives();
            std::this_thread::sleep_for(500ms); // an evaluation left behind would end meanwhile
            CHECK(slotsOf(items) == before);
        }
    );
    CHECK(n_calls == 1);
    const auto late = c.consumer->getLateReturns({0, 0});
    CHECK(late.size() == c.n_late);
    for(const item_ptr &item : late) {
        CHECK(item->is_processed());
        CHECK(std::ranges::find(batch, item) == batch.end());
    }
}

} // anonymous namespace

TEST_CASE(
    "courtier(repair): a batch belongs to its submitter while it repairs it",
    "[courtier][repair]"
) {
    // Guards against a consumer whose dispatch round returns while one of its threads, or a client,
    // still writes into the batch
    checkRangeIsTheSubmitters(
        {.name = "thread pool",
         .consumer = std::make_shared<Gem::Courtier::GStdThreadConsumerT<GFaultyContainer>>(
             Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 2}
         ),
         .evaluation_ms = 800} // it runs when the wait ends
    );
    checkRangeIsTheSubmitters(
        {.name = "batch",
         .consumer = std::make_shared<GBatchConsumerT<GFaultyContainer, double>>(
             std::make_unique<GSelectiveMarshaller>(/* missing */ 1),
             std::make_unique<GLoggingBackend>()
         )}
    );

    // Clients that return all but one item in time, and that one while the submitter repairs
    auto const networked = std::make_shared<Gem::Courtier::Tests::GSimNetConsumer>();
    item_ptr slow;
    std::jthread clients([&networked, &slow] {
        for(std::size_t i = 0; i < 4; ++i) {
            auto p = Gem::Courtier::Tests::checkoutWithin(*networked);
            if(not p) {
                return;
            }
            if(p->get_stored_number() == 2) {
                slow = std::move(p);
                continue;
            }
            try {
                p->process();
            }
            catch(const Gem::Courtier::GProcessingException &) {
                static_cast<void>(p->has_errors()); // recorded on the item, which goes back
            }
            networked->checkin(std::move(p));
        }
    });
    checkRangeIsTheSubmitters(
        {.name = "networked",
         .consumer = networked,
         .result_arrives =
             [&] {
                 clients.join();
                 REQUIRE(slow);
                 slow->process();
                 networked->checkin(std::move(slow));
             },
         .n_late = 1}
    );
}
