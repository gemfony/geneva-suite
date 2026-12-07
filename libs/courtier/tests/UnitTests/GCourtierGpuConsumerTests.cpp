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
 * Tests of the GPU consumer. Most need no device: the consumer is built around a stand-in backend
 * that computes on the host. They cover what the consumer itself is responsible for: batches of
 * several concurrent submitters reach the device one at a time and from one thread, and only the
 * slots that are due are evaluated. The cases tagged [cuda] run the CUDA backend on a device and
 * are registered (GCourtierCudaBackendTests) only where the host has one.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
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
#include "common/GCommonEnums.hpp"
#include "common/GScopeExitT.hpp"
#include "common/concurrency/GCompletionLatch.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/gpu/GGPUBackendFactory.hpp"
#include "courtier/gpu/GGPUConsumer.hpp"

using Gem::Courtier::FaultMode;
using Gem::Courtier::GFaultyContainer;
using Gem::Courtier::GSubmissionPolicy;
using Gem::Courtier::makeBatch;
using Gem::Courtier::ProcessingStatus;
using Gem::Courtier::GPU::GGPUConsumerT;
using Gem::Courtier::GPU::GGPUDeviceBackendIT;
using Gem::Courtier::GPU::GGPUEvaluableIT;
using Gem::Courtier::GPU::KernelSpec;
using namespace std::chrono_literals;

namespace {

using item_ptr = std::unique_ptr<GFaultyContainer>;

/** @brief What the stand-ins observe, shared with the test. */
struct Observations {
    std::atomic<int> inside{0};             ///< Callers currently inside the backend
    std::atomic<int> max_inside{0};         ///< The largest number of callers seen inside at once
    std::atomic<std::size_t> mismatches{0}; ///< Results that did not belong to their item
    std::atomic<std::size_t> foreign_thread_calls{
        0
    }; ///< evaluate() calls not made by the first caller's thread
    std::atomic<std::thread::id> device_thread; ///< The thread of the first evaluate() call
};

/**
 * @brief A backend that "evaluates" on the host: the fitness of an item is its first parameter. It
 * stays inside evaluate() for a while, so two unserialized callers are certain to overlap.
 */
class GStandInBackend final : public GGPUDeviceBackendIT<double> {
public:
    explicit GStandInBackend(std::shared_ptr<Observations> seen)
      : seen_(std::move(seen)) { /* nothing */
    }

    void initialize(const KernelSpec & /*spec*/) override { /* nothing to compile */
    }

    void evaluate(
        const double *params,
        int n_items,
        int dim,
        std::span<const std::byte> /*pconst*/,
        double *results_out,
        int /*threads_per_item*/,
        std::size_t /*shared_memory_per_block*/,
        std::size_t /*scratch_bytes_per_item*/
    ) override {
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
        for(int i = 0; i < n_items; ++i) {
            results_out[i] = params[static_cast<std::size_t>(i) * static_cast<std::size_t>(dim)];
        }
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
class GStandInMarshaller final : public GGPUEvaluableIT<GFaultyContainer, double> {
public:
    explicit GStandInMarshaller(std::shared_ptr<Observations> seen)
      : seen_(std::move(seen)) { /* nothing */
    }

    [[nodiscard]] std::size_t itemDimension(const item_ptr & /*item*/) const override {
        return 1;
    }

    void flatten(std::span<const item_ptr> items, std::vector<double> &params_out) const override {
        params_out.resize(items.size());
        for(std::size_t i = 0; i < items.size(); ++i) {
            params_out[i] = static_cast<double>(items[i]->get_stored_number());
        }
    }

    void scatter(
        std::span<const item_ptr> items,
        const std::vector<double> &fitness,
        double /*evaluation_time*/
    ) const override {
        for(std::size_t i = 0; i < items.size(); ++i) {
            if(fitness[i] != static_cast<double>(items[i]->get_stored_number())) {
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
class GCountingBackend final : public GGPUDeviceBackendIT<double> {
public:
    explicit GCountingBackend(std::shared_ptr<std::size_t> n_evaluated)
      : n_evaluated_(std::move(n_evaluated)) { /* nothing */
    }

    void initialize(const KernelSpec & /*spec*/) override { /* nothing to compile */
    }

    void evaluate(
        const double *params,
        int n_items,
        int dim,
        std::span<const std::byte> /*pconst*/,
        double *results_out,
        int /*threads_per_item*/,
        std::size_t /*shared_memory_per_block*/,
        std::size_t /*scratch_bytes_per_item*/
    ) override {
        *n_evaluated_ += static_cast<std::size_t>(n_items);
        for(int i = 0; i < n_items; ++i) {
            results_out[i] = params[static_cast<std::size_t>(i) * static_cast<std::size_t>(dim)];
        }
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
class GSelectiveMarshaller final : public GGPUEvaluableIT<GFaultyContainer, double> {
public:
    explicit GSelectiveMarshaller(std::size_t missing)
      : missing_(missing) { /* nothing */
    }

    [[nodiscard]] std::size_t itemDimension(const item_ptr & /*item*/) const override {
        return 1;
    }

    void flatten(std::span<const item_ptr> items, std::vector<double> &params_out) const override {
        params_out.resize(items.size());
        for(std::size_t i = 0; i < items.size(); ++i) {
            if(not items[i]) {
                ++null_items_seen;
                params_out[i] = 0.;
                continue;
            }
            params_out[i] = static_cast<double>(items[i]->get_stored_number());
        }
    }

    void scatter(
        std::span<const item_ptr> items,
        const std::vector<double> & /*fitness*/,
        double /*evaluation_time*/
    ) const override {
        for(const auto &item : items) {
            if(not item) {
                ++null_items_seen;
                continue;
            }
            const std::size_t visits = ++scatter_visits[item->get_stored_number()];
            if(item->get_stored_number() == missing_ && visits == 1) {
                continue; // stays DO_PROCESS: missing, resubmitted by the consumer
            }
            const bool first_result = marked_.insert(item->get_stored_number()).second;
            item->markAsProcessedWith({first_result});
        }
    }

    mutable std::size_t null_items_seen = 0; ///< Null slots handed to the marshaller
    mutable std::map<std::size_t, std::size_t> scatter_visits; ///< Scatters per stored number

private:
    std::size_t missing_;
    mutable std::set<std::size_t> marked_; ///< The stored numbers already given a result
};

/**
 * @brief The order in which the lifecycle steps and the device saw a batch. Written on the
 * device thread, read by the test after processBatch() has returned.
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
class GLoggingBackend final : public GGPUDeviceBackendIT<double> {
public:
    void initialize(const KernelSpec & /*spec*/) override { /* nothing to compile */
    }

    void evaluate(
        const double *params,
        int n_items,
        int dim,
        std::span<const std::byte> /*pconst*/,
        double *results_out,
        int /*threads_per_item*/,
        std::size_t /*shared_memory_per_block*/,
        std::size_t /*scratch_bytes_per_item*/
    ) override {
        lifecycleLog().emplace_back("device");
        std::this_thread::sleep_for(20ms);
        for(int i = 0; i < n_items; ++i) {
            results_out[i] = params[static_cast<std::size_t>(i) * static_cast<std::size_t>(dim)];
        }
    }

    [[nodiscard]] std::string name() const override {
        return "logging";
    }
};

/**
 * @brief A marshaller that keeps the processing rule of GGPUEvaluableIT for a
 * GProcessingContainerT item: flatten() begins each item, scatter() completes it.
 */
class GLifecycleMarshaller final : public GGPUEvaluableIT<GFaultyContainer, double> {
public:
    [[nodiscard]] std::size_t itemDimension(const item_ptr & /*item*/) const override {
        return 1;
    }

    void flatten(std::span<const item_ptr> items, std::vector<double> &params_out) const override {
        params_out.resize(items.size());
        for(std::size_t i = 0; i < items.size(); ++i) {
            try {
                items[i]->beginProcessing();
            }
            // NOLINTNEXTLINE(bugprone-empty-catch): recorded on the item; it fails alone
            catch(const Gem::Courtier::GProcessingException &) {
            }
            params_out[i] = static_cast<double>(items[i]->get_stored_number());
        }
    }

    void scatter(
        std::span<const item_ptr> items,
        const std::vector<double> & /*fitness*/,
        const double evaluation_time
    ) const override {
        for(const auto &item : items) {
            if(not item->is_due_for_processing()) {
                continue;
            }
            try {
                item->completeProcessing({true}, evaluation_time);
            }
            // NOLINTNEXTLINE(bugprone-empty-catch): recorded on the item; it fails alone
            catch(const Gem::Courtier::GProcessingException &) {
            }
        }
    }
};

/** @brief The launch parameters a backend was given: threads per item, shared memory per block. */
using launch_log = std::vector<std::pair<int, std::size_t>>;

/** @brief The device memory per item each launch was given for the kernel's own use. */
using scratch_log = std::vector<std::size_t>;

/**
 * @brief A backend that logs the launch parameters of each batch (into @p scratch, if given, the
 * device memory per item); the fitness of an item is its first parameter. A block of its device
 * holds @p max_threads threads (0: it cannot tell).
 */
class GLaunchLoggingBackend final : public GGPUDeviceBackendIT<double> {
public:
    explicit GLaunchLoggingBackend(
        std::shared_ptr<launch_log> launches,
        int max_threads = 0,
        std::shared_ptr<scratch_log> scratch = nullptr
    )
      : launches_(std::move(launches))
      , scratch_(std::move(scratch))
      , max_threads_(max_threads) { /* nothing */
    }

    void initialize(const KernelSpec & /*spec*/) override { /* nothing to compile */
    }

    void evaluate(
        const double *params,
        int n_items,
        int dim,
        std::span<const std::byte> /*pconst*/,
        double *results_out,
        int threads_per_item,
        std::size_t shared_memory_per_block,
        std::size_t scratch_bytes_per_item
    ) override {
        launches_->emplace_back(threads_per_item, shared_memory_per_block);
        if(scratch_) {
            scratch_->push_back(scratch_bytes_per_item);
        }
        for(int i = 0; i < n_items; ++i) {
            results_out[i] = params[static_cast<std::size_t>(i) * static_cast<std::size_t>(dim)];
        }
    }

    [[nodiscard]] int maxThreadsPerBlock() const override {
        return max_threads_;
    }

    [[nodiscard]] std::string name() const override {
        return "launch-logging";
    }

private:
    std::shared_ptr<launch_log> launches_;
    std::shared_ptr<scratch_log> scratch_;
    int max_threads_;
};

/**
 * @brief Marshals a GFaultyContainer as three parameters and asks for @p threads threads per item
 * (32 by default), @p bytes_per_parameter bytes of shared memory per parameter (100) and 1000 bytes
 * of device memory per item and parameter.
 */
class GSharedMemoryMarshaller final : public GGPUEvaluableIT<GFaultyContainer, double> {
public:
    explicit GSharedMemoryMarshaller(int threads = 32, std::size_t bytes_per_parameter = 100)
      : threads_(threads)
      , bytes_per_parameter_(bytes_per_parameter) { /* nothing */
    }

    [[nodiscard]] std::size_t itemDimension(const item_ptr & /*item*/) const override {
        return 3;
    }

    void flatten(std::span<const item_ptr> items, std::vector<double> &params_out) const override {
        params_out.assign(items.size() * 3, 0.);
    }

    void scatter(
        std::span<const item_ptr> items,
        const std::vector<double> & /*fitness*/,
        double /*evaluation_time*/
    ) const override {
        for(const auto &item : items) {
            item->markAsProcessedWith({true});
        }
    }

    [[nodiscard]] int parallelWorkPerItem() const override {
        return threads_;
    }

    [[nodiscard]] std::size_t sharedMemoryPerBlock(std::size_t dim) const override {
        return bytes_per_parameter_ * dim;
    }

    [[nodiscard]] std::size_t scratchBytesPerItem(std::size_t dim) const override {
        return 1000 * dim;
    }

private:
    int threads_;
    std::size_t bytes_per_parameter_;
};

/**
 * @brief A backend whose device evaluates four items at once; it logs the launch geometry it was
 * asked about and returns the first parameter of each item.
 */
class GFourPerWaveBackend final : public GGPUDeviceBackendIT<double> {
public:
    explicit GFourPerWaveBackend(std::shared_ptr<launch_log> asked)
      : asked_(std::move(asked)) { /* nothing */
    }

    void initialize(const KernelSpec & /*spec*/) override { /* nothing to compile */
    }

    void evaluate(
        const double * /*params*/,
        int n_items,
        int /*dim*/,
        std::span<const std::byte> /*pconst*/,
        double *results_out,
        int /*threads_per_item*/,
        std::size_t /*shared_memory_per_block*/,
        std::size_t /*scratch_bytes_per_item*/
    ) override {
        std::fill_n(results_out, n_items, 0.);
    }

    [[nodiscard]] std::size_t
    itemsPerWave(int threads_per_item, std::size_t shared_memory_per_block) const override {
        asked_->emplace_back(threads_per_item, shared_memory_per_block);
        return 4;
    }

    [[nodiscard]] std::string name() const override {
        return "four-per-wave";
    }

private:
    std::shared_ptr<launch_log> asked_;
};

/** @brief A log target that keeps the warnings it is handed. */
struct WarningCapture final : Gem::Common::GBaseLogTarget {
    void log(const std::string &msg) const override {
        messages.push_back(msg);
    }
    void logWithSource(const std::string &msg, const std::string & /*extension*/) const override {
        messages.push_back(msg);
    }
    /** @brief The messages that name waves @return Their number */
    [[nodiscard]] std::size_t waveWarnings() const {
        return static_cast<std::size_t>(std::ranges::count_if(messages, [](const std::string &m) {
            return m.contains(" waves of ");
        }));
    }
    mutable std::vector<std::string> messages;
};

} /* anonymous namespace */

TEST_CASE(
    "courtier(gpu): batches of concurrent submitters reach the device one at a time and from one "
    "thread",
    "[courtier][gpu]"
) {
    constexpr std::size_t N = 64;
    constexpr int ROUNDS = 5;

    const auto seen = std::make_shared<Observations>();
    GGPUConsumerT<GFaultyContainer, double> consumer(
        std::make_unique<GStandInBackend>(seen),
        std::make_shared<GStandInMarshaller>(seen)
    );
    CHECK(consumer.activeBackendName() == "stand-in");

    auto batch_a = makeBatch(N, 0);
    auto batch_b = makeBatch(N, 1000);

    // Both submitters start together and submit several rounds each, as two algorithms sharing the
    // one process consumer would.
    Gem::Common::Concurrency::GCompletionLatch start{1};
    const auto submit = [&](std::vector<item_ptr> &batch) {
        start.wait();
        for(int r = 0; r < ROUNDS; ++r) {
            consumer.processBatch(
                std::span<item_ptr>(batch.data(), batch.size()),
                GSubmissionPolicy::full_success_or_fatal()
            );
        }
    };
    {
        const std::jthread a(submit, std::ref(batch_a));
        const std::jthread b(submit, std::ref(batch_b));
        start.count_down();
    }

    CHECK(seen->max_inside.load() == 1);           // never two batches on the device at once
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
    "courtier(gpu): only the slots that are due are evaluated; null slots are skipped",
    "[courtier][gpu]"
) {
    constexpr std::size_t MISSING = 2;

    const auto n_evaluated = std::make_shared<std::size_t>(0);
    const auto marshaller = std::make_shared<GSelectiveMarshaller>(MISSING);
    GGPUConsumerT<GFaultyContainer, double> consumer(
        std::make_unique<GCountingBackend>(n_evaluated),
        marshaller
    );

    // A null slot first, then three items. Item MISSING does not come back in the first round, so
    // the second round has a null slot, two processed slots and one due slot.
    std::vector<item_ptr> batch;
    batch.push_back(nullptr);
    batch.push_back(std::make_unique<GFaultyContainer>(1, FaultMode::NONE));
    batch.push_back(std::make_unique<GFaultyContainer>(MISSING, FaultMode::NONE));
    batch.push_back(std::make_unique<GFaultyContainer>(3, FaultMode::NONE));
    const GFaultyContainer *const first_address = batch[1].get();

    consumer.processBatch(
        std::span<item_ptr>(batch.data(), batch.size()),
        GSubmissionPolicy::full_success_or_fatal()
    );

    CHECK(*n_evaluated == 4); // three items in the first round, the missing one in the second
    CHECK(marshaller->null_items_seen == 0);
    CHECK(batch[0] == nullptr);
    CHECK(batch[1].get() == first_address); // the items stay in their slots
    for(std::size_t slot = 1; slot < batch.size(); ++slot) {
        REQUIRE(batch[slot]);
        CHECK(batch[slot]->processingStatus() == ProcessingStatus::PROCESSED);
        // Evaluated once only: a processed slot was not evaluated again in the second round.
        CHECK(batch[slot]->storedResult() == true);
        CHECK(
            marshaller->scatter_visits[batch[slot]->get_stored_number()] ==
            (slot == MISSING ? 2U : 1U)
        );
    }
}

TEST_CASE(
    "courtier(gpu): a processing container keeps the processing contract on the GPU path",
    "[courtier][gpu]"
) {
    // The processing can be split around a device evaluation for every processable item, not only
    // for geneva's individuals: GProcessable::beginProcessing() and
    // GProcessingContainerT::completeProcessing().
    lifecycleLog().clear();
    GGPUConsumerT<GFaultyContainer, double> consumer(
        std::make_unique<GLoggingBackend>(),
        std::make_shared<GLifecycleMarshaller>()
    );
    std::vector<item_ptr> batch = makeBatch(2, 1);
    for(auto &item : batch) {
        item->registerPreProcessor(std::make_shared<GLoggingPreProcessor>());
    }

    consumer.processBatch(
        std::span<item_ptr>(batch.data(), batch.size()),
        GSubmissionPolicy::full_success_or_fatal()
    );

    CHECK(lifecycleLog() == std::vector<std::string>{"pre", "pre", "device"});
    for(const auto &item : batch) {
        CHECK(item->processingStatus() == ProcessingStatus::PROCESSED);
        CHECK(item->storedResult() == true);
        CHECK(std::get<1>(item->processingTimes()) >= 0.02); // the device evaluation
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
    "courtier(gpu): the marshaller's shared memory per block reaches the launch",
    "[courtier][gpu]"
) {
    // A marshaller that does not ask for shared memory or device memory per item gets none
    CHECK(GStandInMarshaller(std::make_shared<Observations>()).sharedMemoryPerBlock(7) == 0);
    CHECK(GStandInMarshaller(std::make_shared<Observations>()).scratchBytesPerItem(7) == 0);

    const auto launches = std::make_shared<launch_log>();
    const auto scratch = std::make_shared<scratch_log>();
    GGPUConsumerT<GFaultyContainer, double> consumer(
        std::make_unique<GLaunchLoggingBackend>(launches, 0, scratch),
        std::make_shared<GSharedMemoryMarshaller>()
    );
    std::vector<item_ptr> batch = makeBatch(4, 1);
    consumer.processBatch(
        std::span<item_ptr>(batch.data(), batch.size()),
        GSubmissionPolicy::full_success_or_fatal()
    );

    // One launch, sized for the batch's three parameters per item
    CHECK(*launches == launch_log{{32, 300}});
    CHECK(*scratch == scratch_log{3000});
    for(const auto &item : batch) {
        CHECK(item->is_processed());
    }
}

// The consumer refuses, before the launch, more threads per item than a block of the kernel holds
// on the device, and more shared memory per block than a launch gets (48 KB); the limits
// themselves are accepted.
TEST_CASE(
    "courtier(gpu): a launch the device cannot run is refused before it starts",
    "[courtier][gpu]"
) {
    using Catch::Matchers::ContainsSubstring;
    const auto run = [](std::shared_ptr<launch_log> const &launches,
                        int max_threads,
                        std::shared_ptr<GSharedMemoryMarshaller> marshaller) {
        GGPUConsumerT<GFaultyContainer, double> consumer(
            std::make_unique<GLaunchLoggingBackend>(launches, max_threads),
            std::move(marshaller)
        );
        std::vector<item_ptr> batch = makeBatch(2, 1);
        consumer.processBatch(
            std::span<item_ptr>(batch.data(), batch.size()),
            GSubmissionPolicy::full_success_or_fatal()
        );
    };
    constexpr std::size_t MAX_SHARED = 48UZ * 1024UZ;
    const auto launches = std::make_shared<launch_log>();

    CHECK_THROWS_WITH(
        run(launches, 16, std::make_shared<GSharedMemoryMarshaller>(32)),
        ContainsSubstring("asks for 32 threads per item") &&
            ContainsSubstring("a block of this kernel holds at most 16")
    );
    CHECK_THROWS_WITH(
        run(launches, 0, std::make_shared<GSharedMemoryMarshaller>(32, MAX_SHARED / 3 + 1)),
        ContainsSubstring("asks for " + std::to_string(3 * (MAX_SHARED / 3 + 1)) + " bytes") &&
            ContainsSubstring("more than the 49152 bytes a launch gets")
    );
    CHECK(launches->empty()); // nothing reached the device

    CHECK_NOTHROW(run(launches, 32, std::make_shared<GSharedMemoryMarshaller>(32, MAX_SHARED / 3)));
    CHECK_NOTHROW(run(launches, 0, std::make_shared<GSharedMemoryMarshaller>(1024)));
    CHECK(*launches == launch_log{{32, MAX_SHARED}, {1024, 300}});
}

// A batch larger than the items the device evaluates at once takes several waves: the consumer
// says so once, with the numbers; a batch that fits one wave is not reported.
TEST_CASE(
    "courtier(gpu): a batch above the device's wave is reported once and one within it not at all",
    "[courtier][gpu]"
) {
    const auto capture = std::make_shared<WarningCapture>();
    GEM_LOGGER.addLogTarget(capture);
    const Gem::Common::GScopeExitT reset_log([] { GEM_LOGGER.resetLogTargets(); });
    const auto run = [](GGPUConsumerT<GFaultyContainer, double> &consumer, std::size_t n) {
        std::vector<item_ptr> batch = makeBatch(n, 1);
        consumer.processBatch(
            std::span<item_ptr>(batch.data(), batch.size()),
            GSubmissionPolicy::full_success_or_fatal()
        );
    };

    {
        const auto asked = std::make_shared<launch_log>();
        GGPUConsumerT<GFaultyContainer, double> fits(
            std::make_unique<GFourPerWaveBackend>(asked),
            std::make_shared<GSharedMemoryMarshaller>()
        );
        run(fits, 4);
        run(fits, 1);
        CHECK(capture->waveWarnings() == 0);
        // The wave is the one of the launch: its threads per item and shared memory
        CHECK(*asked == launch_log{{32, 300}, {32, 300}});
    }

    GGPUConsumerT<GFaultyContainer, double> above(
        std::make_unique<GFourPerWaveBackend>(std::make_shared<launch_log>()),
        std::make_shared<GSharedMemoryMarshaller>()
    );
    run(above, 9);
    run(above, 13); // reported once

    REQUIRE(capture->waveWarnings() == 1);
    for(const auto &m : capture->messages) {
        if(m.contains(" waves of ")) {
            CHECK(m.contains("population 9 needs 3 waves of 4 candidates"));
        }
    }
}

// The backend names itself as a configuration spells it: the name of its BackendKind. No device is
// needed to ask; a build without the CUDA toolkit has no such backend and nothing to check.
TEST_CASE(
    "courtier(gpu): the CUDA backend is named as the configuration names it",
    "[courtier][gpu]"
) {
    using Gem::Courtier::GPU::BackendKind;
    if(!Gem::Courtier::GPU::backendAvailable(BackendKind::CUDA)) {
        SKIP("CUDA is not compiled into this build");
    }
    const auto backend = Gem::Courtier::GPU::makeBackend<double>(BackendKind::CUDA);
    CHECK(backend->name() == "CUDA");
    CHECK(backend->name() == Gem::Common::enumName(BackendKind::CUDA));
}

// The CUDA backend on a device: each block of a launch gets the dynamic shared memory asked for (a
// kernel that writes the size its block got). Registered only where this host has a CUDA device.
TEST_CASE(
    "courtier(gpu): the CUDA backend gives each block the shared memory asked for",
    "[courtier][gpu][cuda]"
) {
    const std::filesystem::path kernel =
        std::filesystem::current_path() / "GCourtierSharedMemoryKernel.cu";
    std::ofstream(kernel) << R"(
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item) {
    extern __shared__ double cache[];
    unsigned int bytes = 0;
    asm("mov.u32 %0, %%dynamic_smem_size;" : "=r"(bytes));
    const int item = blockIdx.x;
    if(threadIdx.x == 0 && item < n_items) {
        cache[0] = bytes; // the memory is there
        results[item] = cache[0];
    }
}
)";
    auto backend = Gem::Courtier::GPU::makeBackend<double>(Gem::Courtier::GPU::BackendKind::CUDA);
    KernelSpec spec;
    spec.path = kernel.string();
    spec.launch.block_x = 32;
    backend->initialize(spec);

    const std::vector<double> params(3, 0.);
    for(const std::size_t shared : {8UL, 4096UL, 40000UL}) {
        std::vector<double> results(3, -1.);
        backend->evaluate(params.data(), 3, 1, {}, results.data(), 32, shared, 0);
        CHECK(results == std::vector<double>(3, static_cast<double>(shared)));
    }

    // A wave holds at least one item of the launch geometry, and fewer when each block asks for
    // more shared memory or each item for more threads
    const std::size_t small = backend->itemsPerWave(32, 8);
    CHECK(small >= 1);
    CHECK(backend->itemsPerWave(32, 40000) < small);
    CHECK(backend->itemsPerWave(1, 8) == 32 * small);
}

// The CUDA backend on a device: each launch reads the problem constants it is given, also when
// they lie where the previous launch's lay and have its size (guards against a blob that is sent
// once and recognized by its address, so that new constants in a reused buffer go unseen).
// Registered only where this host has a CUDA device.
TEST_CASE(
    "courtier(gpu): the CUDA backend reads changed problem constants at the same address",
    "[courtier][gpu][cuda]"
) {
    const std::filesystem::path kernel =
        std::filesystem::current_path() / "GCourtierProblemConstantsKernel.cu";
    std::ofstream(kernel) << R"(
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item) {
    const int item = blockIdx.x * blockDim.x + threadIdx.x;
    if(item < n_items) {
        results[item] = reinterpret_cast<const double *>(pconst)[0];
    }
}
)";
    auto backend = Gem::Courtier::GPU::makeBackend<double>(Gem::Courtier::GPU::BackendKind::CUDA);
    KernelSpec spec;
    spec.path = kernel.string();
    spec.launch.block_x = 32;
    backend->initialize(spec);

    const std::vector<double> params(2, 0.);
    std::vector<double> blob{1.};
    for(const double value : {1., 2., 2., 3.}) {
        blob[0] = value; // the same buffer, the same size
        const auto bytes = std::as_bytes(std::span(blob));
        std::vector<double> results(2, -1.);
        backend->evaluate(params.data(), 2, 1, bytes, results.data(), 1, 0, 0);
        CHECK(results == std::vector<double>(2, value));
    }
}

// The CUDA backend on a device: with more than one thread per item, each item gets one block of
// exactly that many threads, whatever block size the configuration sets, and the kernel joins the
// parts of its item inside the block in a fixed order. Registered only where this host has a CUDA
// device.
TEST_CASE(
    "courtier(gpu): the CUDA backend launches one block per item with several threads per item",
    "[courtier][gpu][cuda]"
) {
    const std::filesystem::path kernel =
        std::filesystem::current_path() / "GCourtierBlockPerItemKernel.cu";
    std::ofstream(kernel) << R"(
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item) {
    extern __shared__ double parts[];
    const int item = blockIdx.x;
    const int t = threadIdx.x;
    if(item >= n_items) {
        return;
    }
    parts[t] = params[item * dim] * (t + 1); // this thread's part of the item
    __syncthreads();
    for(int d = blockDim.x / 2; d > 0; d /= 2) { // a fixed tree
        if(t < d) {
            parts[t] += parts[t + d];
        }
        __syncthreads();
    }
    if(t == 0) {
        results[item] = parts[0];
    }
}
)";
    auto backend = Gem::Courtier::GPU::makeBackend<double>(Gem::Courtier::GPU::BackendKind::CUDA);
    KernelSpec spec;
    spec.path = kernel.string();
    spec.launch.block_x = 32; // not the threads of an item
    backend->initialize(spec);

    // A block of the kernel may hold at least the threads below, and at most what a device allows
    CHECK(backend->maxThreadsPerBlock() >= 256);
    CHECK(backend->maxThreadsPerBlock() <= 1024);

    constexpr std::size_t N_ITEMS = 5;
    constexpr std::size_t DIM = 2;
    std::vector<double> params(N_ITEMS * DIM, 0.);
    for(std::size_t i = 0; i < N_ITEMS; ++i) {
        params[i * DIM] = static_cast<double>(i) + 1.;
    }
    for(const int threads : {64, 256}) {
        INFO(threads << " threads per item");
        std::vector<double> results(N_ITEMS, -1.);
        backend->evaluate(
            params.data(),
            static_cast<int>(N_ITEMS),
            static_cast<int>(DIM),
            {},
            results.data(),
            threads,
            static_cast<std::size_t>(threads) * sizeof(double),
            0
        );
        for(std::size_t i = 0; i < N_ITEMS; ++i) {
            CHECK(results[i] == (static_cast<double>(i) + 1.) * threads * (threads + 1) / 2);
        }
    }

    // A wave is counted in the blocks actually launched: one per item, whatever block_x is set
    auto other = Gem::Courtier::GPU::makeBackend<double>(Gem::Courtier::GPU::BackendKind::CUDA);
    spec.launch.block_x = 1024;
    other->initialize(spec);
    for(const int threads : {64, 256}) {
        INFO(threads << " threads per item");
        const auto shared = static_cast<std::size_t>(threads) * sizeof(double);
        CHECK(backend->itemsPerWave(threads, shared) >= 1);
        CHECK(backend->itemsPerWave(threads, shared) == other->itemsPerWave(threads, shared));
    }
}

// The CUDA backend on a device: each item gets its own device memory of the size asked for, which
// one thread of the item writes and another reads after the block synchronized; a kernel that does
// not declare the two arguments of that memory runs unchanged. Registered only where this host has
// a CUDA device.
TEST_CASE(
    "courtier(gpu): the CUDA backend gives each item the device memory asked for",
    "[courtier][gpu][cuda]"
) {
    const std::filesystem::path kernel =
        std::filesystem::current_path() / "GCourtierScratchKernel.cu";
    std::ofstream(kernel) << R"(
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item,
    unsigned char *scratch, unsigned long long scratch_bytes_per_item) {
    const int item = blockIdx.x;
    if(item >= n_items) {
        return;
    }
    double *mine = reinterpret_cast<double *>(scratch + item * scratch_bytes_per_item);
    const unsigned long long n = scratch_bytes_per_item / sizeof(double);
    for(unsigned long long k = threadIdx.x; k < n; k += blockDim.x) {
        mine[k] = params[item * dim] + k;
    }
    __syncthreads();
    if(threadIdx.x == blockDim.x - 1) {
        double sum = 0.;
        for(unsigned long long k = 0; k < n; ++k) {
            sum += mine[k];
        }
        results[item] = sum;
    }
}
)";
    auto backend = Gem::Courtier::GPU::makeBackend<double>(Gem::Courtier::GPU::BackendKind::CUDA);
    KernelSpec spec;
    spec.path = kernel.string();
    backend->initialize(spec);

    constexpr int N_ITEMS = 4;
    std::vector<double> params(N_ITEMS);
    for(int i = 0; i < N_ITEMS; ++i) {
        params[static_cast<std::size_t>(i)] = 1000. * (i + 1);
    }
    for(const std::size_t n : {1UZ, 300UZ, 5000UZ}) { // the buffer grows with the size asked for
        INFO(n << " doubles per item");
        std::vector<double> results(N_ITEMS, -1.);
        backend->evaluate(params.data(), N_ITEMS, 1, {}, results.data(), 64, 0, n * sizeof(double));
        for(int i = 0; i < N_ITEMS; ++i) {
            const auto nd = static_cast<double>(n);
            CHECK(results[static_cast<std::size_t>(i)] == 1000. * (i + 1) * nd + nd * (nd - 1) / 2);
        }
    }

    const std::filesystem::path plain =
        std::filesystem::current_path() / "GCourtierNoScratchKernel.cu";
    std::ofstream(plain) << R"(
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item) {
    const int item = blockIdx.x * blockDim.x + threadIdx.x;
    if(item < n_items) {
        results[item] = 2. * params[item * dim];
    }
}
)";
    auto other = Gem::Courtier::GPU::makeBackend<double>(Gem::Courtier::GPU::BackendKind::CUDA);
    spec.path = plain.string();
    spec.launch.block_x = 32;
    other->initialize(spec);
    std::vector<double> results(N_ITEMS, -1.);
    other->evaluate(params.data(), N_ITEMS, 1, {}, results.data(), 1, 0, 64);
    CHECK(results == std::vector<double>{2000., 4000., 6000., 8000.});
}

/**
 * @brief Marshals a GFaultyContainer as its stored number, asks for two preprocessor definitions
 * of the kernel and records the results it is given, in batch order.
 */
class GDefinitionsMarshaller final : public GGPUEvaluableIT<GFaultyContainer, double> {
public:
    [[nodiscard]] std::size_t itemDimension(const item_ptr & /*item*/) const override {
        return 1;
    }

    void flatten(std::span<const item_ptr> items, std::vector<double> &params_out) const override {
        params_out.resize(items.size());
        for(std::size_t i = 0; i < items.size(); ++i) {
            items[i]->beginProcessing();
            params_out[i] = static_cast<double>(items[i]->get_stored_number());
        }
    }

    void scatter(
        std::span<const item_ptr> items,
        const std::vector<double> &results,
        double evaluation_time
    ) const override {
        received.assign(results.begin(), results.end());
        for(const auto &item : items) {
            item->completeProcessing({true}, evaluation_time);
        }
    }

    [[nodiscard]] std::vector<std::string> kernelDefinitions() const override {
        return {"GEM_TEST_FACTOR=3", "GEM_TEST_FLAG"};
    }

    mutable std::vector<double> received; ///< The results of the last batch
};

// The CUDA backend on a device: the definitions the marshaller asks for reach the compilation of
// the kernel source, a name with a value and a name alone; a prebuilt module cannot take them and
// is refused. Registered only where this host has a CUDA device.
TEST_CASE(
    "courtier(gpu): the marshaller's kernel definitions reach the compiled kernel",
    "[courtier][gpu][cuda]"
) {
    using Catch::Matchers::ContainsSubstring;
    const std::filesystem::path kernel =
        std::filesystem::current_path() / "GCourtierDefinitionsKernel.cu";
    std::ofstream(kernel) << R"(
#ifndef GEM_TEST_FACTOR
#define GEM_TEST_FACTOR 1
#endif
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item) {
    const int item = blockIdx.x * blockDim.x + threadIdx.x;
    if(item < n_items) {
        double r = params[item * dim] * GEM_TEST_FACTOR;
#ifdef GEM_TEST_FLAG
        r += 0.5;
#endif
        results[item] = r;
    }
}
)";
    const std::filesystem::path config =
        std::filesystem::current_path() / "GCourtierDefinitionsConsumer.json";
    std::ofstream(config) << R"({ "kernel_path": { "value": ")" << kernel.string()
                          << R"(" }, "block_x": { "value": 32 } })";

    const auto marshaller = std::make_shared<GDefinitionsMarshaller>();
    GGPUConsumerT<GFaultyContainer, double> consumer(config.string(), marshaller);
    std::vector<item_ptr> batch = makeBatch(4, 1);
    consumer.processBatch(
        std::span<item_ptr>(batch.data(), batch.size()),
        GSubmissionPolicy::full_success_or_fatal()
    );
    REQUIRE(marshaller->received.size() == batch.size());
    for(std::size_t i = 0; i < batch.size(); ++i) {
        CHECK(
            marshaller->received[i] == static_cast<double>(batch[i]->get_stored_number()) * 3 + 0.5
        );
    }

    auto backend = Gem::Courtier::GPU::makeBackend<double>(Gem::Courtier::GPU::BackendKind::CUDA);
    KernelSpec prebuilt;
    prebuilt.path = (std::filesystem::current_path() / "GCourtierDefinitionsKernel.ptx").string();
    prebuilt.definitions = {"GEM_TEST_FLAG"};
    CHECK_THROWS_WITH(
        backend->initialize(prebuilt),
        ContainsSubstring("cannot take the 1 preprocessor definition(s)")
    );
}

// The CUDA backend on a device: a consumer whose backend failed to initialize keeps no backend, so
// that the next batch tries again and reports the same reason, and succeeds once the cause is gone
// (guards against a later batch reaching a backend without a kernel and failing with a driver
// error). Registered only where this host has a CUDA device.
TEST_CASE(
    "courtier(gpu): a backend whose initialization failed is initialized again by the next batch",
    "[courtier][gpu][cuda]"
) {
    const std::filesystem::path kernel =
        std::filesystem::current_path() / "GCourtierRetriedKernel.cu";
    std::filesystem::remove(kernel); // the first two batches find no kernel
    const std::filesystem::path config =
        std::filesystem::current_path() / "GCourtierRetriedConsumer.json";
    std::ofstream(config) << R"({ "kernel_path": { "value": ")" << kernel.string()
                          << R"(" }, "block_x": { "value": 32 } })";

    const auto marshaller = std::make_shared<GDefinitionsMarshaller>();
    GGPUConsumerT<GFaultyContainer, double> consumer(config.string(), marshaller);
    const auto failure_of_a_batch = [&consumer] {
        std::vector<item_ptr> batch = makeBatch(4, 1);
        try {
            consumer.processBatch(
                std::span<item_ptr>(batch.data(), batch.size()),
                GSubmissionPolicy::full_success_or_fatal()
            );
        }
        catch(const std::exception &e) {
            return std::string(e.what());
        }
        return std::string();
    };

    using Catch::Matchers::ContainsSubstring;
    CHECK_THAT(failure_of_a_batch(), ContainsSubstring("does not exist"));
    CHECK(consumer.activeBackendName() == "(uninitialised)");
    CHECK_THAT(failure_of_a_batch(), ContainsSubstring("does not exist"));

    std::ofstream(kernel) << R"(
extern "C" __global__ void evaluate(const double *params, int n_items, int dim,
    const unsigned char *pconst, int pconst_size, double *results, int threads_per_item) {
    const int item = blockIdx.x * blockDim.x + threadIdx.x;
    if(item < n_items) {
        results[item] = params[item * dim];
    }
}
)";
    CHECK(failure_of_a_batch().empty());
    CHECK(consumer.activeBackendName() == "CUDA");
    CHECK(marshaller->received.size() == 4);
}
