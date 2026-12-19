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

// The client over any connector (GPeerClientT), against the server's shell (GPeerConsumerT) on the
// in-process transport: the requirements of the client -- its halts and the end of the run, the
// parallel evaluations and the item processor, items that cannot be read, processed or encoded,
// connecting and its limits, lost connections and the resend of results, its own close.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <future>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <semaphore>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <boost/asio/any_io_executor.hpp>

#include "GDemoProcessingContainers.hpp"
#include "GInProcessPeer.hpp"
#include "GInProcessTestSupport.hpp"
#include "common/GGemCommit.hpp"
#include "common/GLogger.hpp"
#include "common/GModuleManifest.hpp"
#include "common/GMoveOnlyFunctionT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GStopRequest.hpp"
#include "common/concurrency/GCompletionLatch.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GChildProcess.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GCommandContainerT.hpp"
#include "courtier/GProcessingContainerT.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/GWireCodec.hpp"
#include "courtier/consumers/GPeerConsumerT.hpp"
#include "courtier/transport/GPeerClientT.hpp"
#include "courtier/transport/GPeerI.hpp"
#include "weft/testing/GAllocationHook.hpp"

using Gem::Common::Testing::GCapturedLog;
using Gem::Courtier::GCommandContainerT;
using Gem::Courtier::GFaultyContainer;
using Gem::Courtier::GFrameKind;
using Gem::Courtier::GWirePeerId;
using Gem::Courtier::makeBatch;
using Gem::Courtier::Consumers::GListenerI;
using Gem::Courtier::Consumers::GPeerClientOptions;
using Gem::Courtier::Consumers::GPeerClose;
using Gem::Courtier::Consumers::GPeerEnd;
using Gem::Courtier::Consumers::GPeerHandlers;
using Gem::Courtier::Consumers::GPeerI;
using Gem::Courtier::Tests::GInProcessConnector;
using Gem::Courtier::Tests::GInProcessListener;
using Gem::Courtier::Tests::GInProcessListenerRef;
using Gem::Courtier::Tests::GInProcessPeer;
using Gem::Courtier::Tests::GInProcessPeerWatch;
using Gem::Courtier::Tests::GInProcessRoute;
using Gem::Courtier::Tests::GIoThreads;
using namespace std::chrono_literals;

namespace {

constexpr auto PATIENCE = 10s; // how long a test waits for something that is due soon
constexpr auto BIN = Gem::Common::SerializationMode::BINARY;

using client_type = Gem::Courtier::Consumers::GPeerClientT<GFaultyContainer>;

using Gem::Common::Testing::eventually;

/******************************************************************************/
/**
 * @brief The teardown of a test world: waits, at most PATIENCE, until @p done is set (its client
 * threads have returned from run()). A client that does not end is the sign of a failure the test
 * has already reported (a REQUIRE that failed, say); joining it would hang the process until
 * ctest's timeout, and Catch2's report of the failure would be lost. So the process ends here,
 * after the report has been flushed, with a failure.
 * @param done Whether the clients have ended @param world Which world, for the message
 */
template <typename done_type>
void endsOrExits(const done_type &done, std::string_view world) {
    if(eventually([&done] { return done(); })) {
        return;
    }
    std::cout.flush();
    std::cerr << world << ": a client did not end within " << PATIENCE.count()
              << " s of the teardown; the test process ends here (see the failure above)\n";
    std::cerr.flush();
    std::_Exit(EXIT_FAILURE);
}

/******************************************************************************/
/**
 * A batch that runs in a thread of its own while a test drives its clients. If the test leaves
 * before the batch is done (a REQUIRE that failed), the batch would wait for its items for ever,
 * and its future, destroyed first, with it: so the server is stopped first, which ends the batch.
 */
class GBatchRun {
public:
    /** @brief @param run The batch, running @param stop Stops its server (idempotent) */
    GBatchRun(std::future<void> run, std::function<void()> stop)
      : run_(std::move(run))
      , stop_(std::move(stop)) { /* nothing */
    }
    /** @brief Stops the server if the batch is not done; the future then waits for it */
    ~GBatchRun() {
        if(run_.valid() && run_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            try {
                stop_();
            }
            catch(...) { // NOLINT(bugprone-empty-catch) -- a test's teardown goes on
            }
        }
    }
    GBatchRun(const GBatchRun &) = delete;
    GBatchRun(GBatchRun &&) = default;
    GBatchRun &operator=(const GBatchRun &) = delete;
    GBatchRun &operator=(GBatchRun &&) = delete;

    /** @brief Waits for the batch and rethrows what it threw */
    void get() {
        run_.get();
    }
    /** @brief @param patience How long @return The state of the batch after waiting so long */
    template <typename duration_type>
    [[nodiscard]] std::future_status wait_for(duration_type patience) const {
        return run_.wait_for(patience);
    }

private:
    std::future<void> run_;
    std::function<void()> stop_;
};

/******************************************************************************/
/**
 * What the server's ends of all connections saw: PULLs that have no answer (WORK) yet, per
 * connection and at most, the RESULTs that arrived, and the frames of other kinds a client sent.
 */
struct ServerCounts {
    std::atomic<std::size_t> max_unanswered{0}; ///< The most PULLs without an answer, anywhere
    std::atomic<std::size_t> n_pulls{0};        ///< PULL frames received
    std::atomic<std::size_t> n_results{0};      ///< RESULT frames received
    std::atomic<std::size_t> n_other{0};        ///< Frames of any other kind received
    std::atomic<std::size_t> n_work{0};         ///< WORK frames sent
    std::atomic<std::size_t> over_answered{0};  ///< WORKs sent beyond the PULLs received

    /** @brief Notes the unanswered requests of one connection @param n Their number */
    void unanswered(std::size_t n) {
        std::size_t seen = max_unanswered.load();
        while(n > seen && not max_unanswered.compare_exchange_weak(seen, n)) {
        }
    }
};

/** @brief @param bytes An encoded frame @return Its kind (read from its head) */
GFrameKind kindOf(const std::string &bytes) {
    GCommandContainerT<GFaultyContainer> frame{GFrameKind::NONE};
    std::ignore = Gem::Courtier::frameHeadFromString(std::string_view{bytes}, frame, BIN);
    return frame.kind();
}

/**
 * A server's end that counts: it stands between the session and the in-process end, and notes
 * every request that arrives and every answer the session sends. Everything happens on the
 * strand of the end it wraps, so its own counts need no lock. It is owned by the handlers it
 * installs on that end and refers to it weakly, as a role does (GPeerI.hpp, rule 4).
 */
class GCountingPeer final
  : public GPeerI
  , public std::enable_shared_from_this<GCountingPeer> {
public:
    /** @brief @param inner The end it wraps @param counts Where it reports */
    GCountingPeer(const std::shared_ptr<GPeerI> &inner, std::shared_ptr<ServerCounts> counts)
      : inner_(inner)
      , executor_(inner->executor())
      , counts_(std::move(counts)) { /* nothing */
    }

    /** @brief Installs counting handlers around @p handlers on the wrapped end */
    void start(GPeerHandlers handlers) override {
        const auto inner = inner_.lock();
        if(not inner) {
            return;
        }
        const auto self = this->shared_from_this();
        inner->start(
            GPeerHandlers{
                .on_open = std::move(handlers.on_open),
                .on_message =
                    [self,
                     on_message = std::move(handlers.on_message)](std::string &&message) mutable {
                        const GFrameKind kind = kindOf(message);
                        if(kind == GFrameKind::PULL) {
                            ++self->requests_;
                            self->counts_->n_pulls.fetch_add(1);
                            self->counts_->unanswered(self->requests_ - self->answers_);
                        }
                        else if(kind == GFrameKind::RESULT) {
                            self->counts_->n_results.fetch_add(1);
                        }
                        else {
                            self->counts_->n_other.fetch_add(1);
                        }
                        on_message(std::move(message));
                    },
                .on_closed = std::move(handlers.on_closed),
            }
        );
    }
    /** @brief Counts an answer and forwards @param message The message */
    void send(Gem::Courtier::Consumers::GMessage message) override {
        const GFrameKind kind = kindOf(*message);
        if(kind == GFrameKind::WORK) {
            ++answers_;
            if(answers_ > requests_) {
                counts_->over_answered.fetch_add(1);
            }
            counts_->n_work.fetch_add(1);
        }
        if(const auto inner = inner_.lock()) {
            inner->send(std::move(message));
        }
    }
    /** @brief Forwards @param how See GPeerI */
    void close(GPeerClose how) override {
        if(const auto inner = inner_.lock()) {
            inner->close(how);
        }
    }
    /** @brief Forwards */
    void abort() override {
        if(const auto inner = inner_.lock()) {
            inner->abort();
        }
    }
    /**
     * @brief @return The wrapped end's executor, kept from start() on: GPeerI::executor() always
     * answers, also once the wrapped end has gone (a wake-up may post to it then)
     */
    [[nodiscard]] boost::asio::any_io_executor executor() override {
        return executor_;
    }

private:
    std::weak_ptr<GPeerI> inner_;           ///< The wrapped end
    boost::asio::any_io_executor executor_; ///< The wrapped end's executor, kept
    std::shared_ptr<ServerCounts> counts_;  ///< Where it reports
    std::size_t requests_ = 0;              ///< PULLs received (on the strand)
    std::size_t answers_ = 0;               ///< WORKs sent (on the strand)
};

/** @brief A listener that wraps every server end in a GCountingPeer; otherwise the in-process one */
class GCountingListener final : public GListenerI {
public:
    /** @brief @param listener The in-process listener @param counts Where the ends report */
    GCountingListener(
        std::shared_ptr<GInProcessListener> listener,
        std::shared_ptr<ServerCounts> counts
    )
      : listener_(std::move(listener))
      , counts_(std::move(counts)) { /* nothing */
    }
    /** @brief Wraps the ends @param executor See GListenerI @param on_peer See GListenerI */
    void start(boost::asio::any_io_executor executor, on_peer_type on_peer) override {
        listener_->start(
            std::move(executor),
            [counts = counts_,
             on_peer =
                 std::move(on_peer)](const std::shared_ptr<GPeerI> &peer, GWirePeerId id) mutable {
                on_peer(std::make_shared<GCountingPeer>(peer, counts), id);
            }
        );
    }
    /** @brief Forwards */
    void stop() override {
        listener_->stop();
    }
    /** @brief Forwards */
    void endWork() override {
        listener_->endWork();
    }
    /** @brief Forwards @return The in-process listener's grace */
    [[nodiscard]] std::chrono::milliseconds stopGrace() const override {
        return listener_->stopGrace();
    }
    /** @brief Forwards @return The listener's interval */
    [[nodiscard]] std::chrono::milliseconds keepAlive() const override {
        return listener_->keepAlive();
    }

private:
    std::shared_ptr<GInProcessListener> listener_; ///< The in-process listener
    std::shared_ptr<ServerCounts> counts_;         ///< Where the ends report
};

/******************************************************************************/
/** @brief Evaluations as a client's item processor sees them: per item, at the same time, in all */
struct Evaluations {
    std::mutex mutex;
    std::map<std::size_t, std::size_t> per_item; ///< Item number -> how often it was evaluated
    std::size_t now = 0;                         ///< Evaluated at this moment
    std::size_t most = 0;                        ///< The most at the same time
    std::atomic<std::size_t> total{0};           ///< All evaluations

    /** @brief @param item The item's number @return How often it was evaluated */
    std::size_t of(std::size_t item) {
        const std::scoped_lock lock(mutex);
        const auto it = per_item.find(item);
        return it == per_item.end() ? 0 : it->second;
    }
    /** @brief @return The most evaluations at the same time */
    std::size_t mostAtOnce() {
        const std::scoped_lock lock(mutex);
        return most;
    }
};

/**
 * @brief An item processor that counts, takes @p duration, and marks the item processed.
 * @param evaluations Where it counts @param duration How long an evaluation takes
 */
Gem::Courtier::GItemProcessorT<GFaultyContainer> countingProcessor(
    const std::shared_ptr<Evaluations> &evaluations,
    std::chrono::milliseconds duration
) {
    return [evaluations, duration](GFaultyContainer &item) {
        {
            const std::scoped_lock lock(evaluations->mutex);
            ++evaluations->per_item[item.get_stored_number()];
            ++evaluations->now;
            evaluations->most = std::max(evaluations->most, evaluations->now);
        }
        evaluations->total.fetch_add(1);
        std::this_thread::sleep_for(duration);
        {
            const std::scoped_lock lock(evaluations->mutex);
            --evaluations->now;
        }
        item.markAsProcessedWith({true});
    };
}

/******************************************************************************/
/** @brief A server's shell with a counting in-process listener, and clients that run in threads */
class GWorld {
public:
    /** @brief @param options What the in-process pairs are made with */
    explicit GWorld(GInProcessListener::Options options = {})
      : listener_(std::make_shared<GInProcessListener>(options))
      , counts_(std::make_shared<ServerCounts>())
      , shell_("Shell", std::make_unique<GCountingListener>(listener_, counts_), 2, BIN) {
        shell_.startServer();
    }

    /** @brief Stops the server and joins the clients */
    ~GWorld() {
        shell_.stopServer();
        endsOrExits([this] { return this->clientsDone(); }, "World");
        threads_.clear();
    }
    GWorld(const GWorld &) = delete;
    GWorld(GWorld &&) = delete;
    GWorld &operator=(const GWorld &) = delete;
    GWorld &operator=(GWorld &&) = delete;

    /**
     * @brief Makes a client and runs it in a thread of its own.
     * @param options Its settings
     * @param evaluations Where its item processor counts
     * @param duration How long an evaluation takes
     * @param watch Where its connector records the client end (may be empty)
     * @param setup Done with the client before it runs
     * @return The client
     */
    template <typename setup_type>
    std::shared_ptr<client_type> client(
        GPeerClientOptions options,
        const std::shared_ptr<Evaluations> &evaluations,
        std::chrono::milliseconds duration,
        const std::shared_ptr<GInProcessPeerWatch> &watch,
        const setup_type &setup
    ) {
        return this->client(
            std::make_unique<GInProcessConnector>(route_, true, watch),
            std::move(options),
            evaluations,
            duration,
            setup
        );
    }

    /**
     * @brief Makes a client over @p connector and runs it in a thread of its own.
     * @param connector How it connects (to route(), say)
     * @param options Its settings
     * @param evaluations Where its item processor counts
     * @param duration How long an evaluation takes
     * @param setup Done with the client before it runs
     * @return The client
     */
    template <typename setup_type>
    std::shared_ptr<client_type> client(
        std::unique_ptr<Gem::Courtier::Consumers::GConnectorI> connector,
        GPeerClientOptions options,
        const std::shared_ptr<Evaluations> &evaluations,
        std::chrono::milliseconds duration,
        const setup_type &setup
    ) {
        auto client = std::make_shared<client_type>(std::move(connector), std::move(options));
        client->setItemProcessor(countingProcessor(evaluations, duration));
        setup(*client);
        const auto &done = done_.emplace_back(std::make_shared<std::atomic<bool>>(false));
        threads_.emplace_back([client, done] {
            client->run();
            done->store(true);
        });
        return client;
    }

    /** @brief @return The listener of the shell */
    [[nodiscard]] const std::shared_ptr<GInProcessListener> &listener() const {
        return listener_;
    }
    /** @brief @return Where the clients connect to */
    [[nodiscard]] GInProcessRoute &route() {
        return *route_;
    }
    /** @brief @return Where the clients connect to, to be shared with a connector */
    [[nodiscard]] std::shared_ptr<GInProcessRoute> sharedRoute() const {
        return route_;
    }
    /** @brief @return The shell */
    Gem::Courtier::GPeerConsumerT<GFaultyContainer> &shell() {
        return shell_;
    }
    /** @brief @return What the server's ends counted */
    ServerCounts &counts() {
        return *counts_;
    }
    /** @brief @return What the server's ends counted, to be read after this world has gone */
    [[nodiscard]] std::shared_ptr<ServerCounts> sharedCounts() const {
        return counts_;
    }
    /** @brief @return Whether every client's run() has returned */
    bool clientsDone() const {
        return std::ranges::all_of(done_, [](const auto &d) { return d->load(); });
    }

    /**
     * @brief Submits @p items and waits for the batch, at most PATIENCE; stops the server if it
     * is not done by then (which ends the batch).
     * @return Whether the batch was done in time
     */
    bool runBatch(std::vector<std::unique_ptr<GFaultyContainer>> &items) {
        auto batch = std::async(std::launch::async, [&] {
            outcome_ = shell_.processBatch(
                std::span(items.data(), items.size()),
                Gem::Courtier::waitForAll()
            );
        });
        const bool done = batch.wait_for(PATIENCE) == std::future_status::ready;
        if(not done) {
            shell_.stopServer();
        }
        batch.get();
        return done;
    }

    /** @brief @return The outcome of the last batch of runBatch() */
    [[nodiscard]] const Gem::Courtier::GBatchOutcome &outcome() const {
        return outcome_;
    }

private:
    Gem::Courtier::GBatchOutcome outcome_; ///< The outcome of the last batch of runBatch()
    std::shared_ptr<GInProcessListener> listener_;
    /// Where the clients' connectors connect to (the listener, until a test changes it)
    std::shared_ptr<GInProcessRoute> route_ = std::make_shared<GInProcessRoute>(listener_);
    std::shared_ptr<ServerCounts> counts_;
    Gem::Courtier::GPeerConsumerT<GFaultyContainer> shell_;
    std::vector<std::shared_ptr<std::atomic<bool>>> done_;
    std::vector<std::jthread> threads_; ///< Joined first, while the shell still exists
};

/** @brief A client set up without anything more */
constexpr auto AS_IS = [](client_type &) {};

} /* anonymous namespace */

/******************************************************************************/
/**
 * A client with an item limit sends its last result and closes; the server has every result. Every
 * result is a RESULT, and none asks for anything: the client asks with PULLs.
 */
TEST_CASE(
    "GPeerClientT: a client with an item limit sends its last result and closes",
    "[courtier][peer][client]"
) {
    constexpr std::uint32_t LIMIT = 3;
    const auto evaluations = std::make_shared<Evaluations>();
    GWorld world;
    const auto client = world.client(
        GPeerClientOptions{.name = "limited client", .mode = BIN, .prefetch_depth = 1},
        evaluations,
        20ms,
        nullptr,
        [](client_type &c) { c.setProcessMax(LIMIT); }
    );
    auto items = makeBatch(LIMIT);
    REQUIRE(world.runBatch(items));
    REQUIRE(eventually([&] { return world.clientsDone(); }));
    CHECK(evaluations->total.load() == LIMIT);
    CHECK(world.counts().n_results.load() == LIMIT);
    CHECK(world.counts().n_other.load() == 0);
    CHECK(client->connectionEnd() == GPeerEnd::CLOSED_HERE);
}

/******************************************************************************/
/**
 * When the server announces the end of the run, a client drops the items it holds and has not
 * begun to evaluate; the one being evaluated runs to its end.
 */
TEST_CASE(
    "GPeerClientT: after RUN_ENDED a held item is not evaluated",
    "[courtier][peer][client]"
) {
    auto evaluations = std::make_shared<Evaluations>();
    auto items = makeBatch(2);
    {
        GWorld world;
        const auto watch = std::make_shared<GInProcessPeerWatch>();
        const auto client = world.client(
            GPeerClientOptions{
                .name = "holding client",
                .mode = BIN,
                .prefetch_depth = 2,
                .parallel_evaluations = 1
            },
            evaluations,
            500ms,
            watch,
            AS_IS
        );
        // The batch ends with the run, before a result can come back: its slots are then
        // outstanding.
        const auto policy = Gem::Courtier::waitForAll();
        auto batch = std::async(std::launch::async, [&] {
            world.shell().processBatch(std::span(items.data(), items.size()), policy);
        });
        // One item is evaluated, the other held (or still being decoded): the run ends now.
        REQUIRE(eventually([&] { return evaluations->total.load() == 1; }));
        REQUIRE(eventually([&] { return world.counts().n_work.load() == 2; }));
        // The client holds the second item: the HELLO and both WORKs have reached it
        REQUIRE(eventually([&] {
            const auto end = watch->last();
            return end && end->nDelivered() >= 3;
        }));
        world.shell().stopServer();
        batch.get();
        REQUIRE(eventually([&] { return world.clientsDone(); }));
    }
    CHECK(evaluations->total.load() == 1);
    CHECK(evaluations->of(0) + evaluations->of(1) == 1);
}

/******************************************************************************/
/**
 * A client evaluates no more items at once than its parallel evaluations allow, and uses its
 * item processor for every one.
 */
TEST_CASE(
    "GPeerClientT: the parallel evaluations bound the evaluations and the item processor does them",
    "[courtier][peer][client]"
) {
    const auto evaluations = std::make_shared<Evaluations>();
    GWorld world;
    world.client(
        GPeerClientOptions{
            .name = "wide client",
            .mode = BIN,
            .prefetch_depth = 4,
            .parallel_evaluations = 2
        },
        evaluations,
        10ms,
        nullptr,
        AS_IS
    );
    auto items = makeBatch(24);
    REQUIRE(world.runBatch(items));
    CHECK(evaluations->total.load() == 24);
    CHECK(evaluations->mostAtOnce() == 2);
    for(std::size_t i = 0; i < items.size(); ++i) {
        INFO("item " << i);
        CHECK(evaluations->of(i) == 1); // by the processor, once
    }
}

namespace {

// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<std::size_t> decodes_started{0}; ///< Work items whose decoding has begun
std::atomic<std::size_t> decodes_done{0};    ///< Work items decoded
std::atomic<int> decode_delay_ms{0};         ///< How long decoding a work item takes
std::atomic<bool> first_waits_for_second{
    false
}; ///< The first evaluation waits for the second decode
std::atomic<bool> decoded_meanwhile{
    false
}; ///< The second item was decoded during the first evaluation
std::atomic<std::size_t> evaluating_now{0};  ///< Evaluations in progress
std::atomic<std::size_t> evaluating_most{0}; ///< The most evaluations at the same time
std::atomic<std::size_t> n_evaluated{0};     ///< Evaluations begun
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

/**
 * @brief Resets what the watched items record @param decode_ms How long a decode takes
 * @param first_waits Whether the first evaluation waits for the second decode
 */
void resetWatch(int decode_ms, bool first_waits) {
    decodes_started.store(0);
    decodes_done.store(0);
    decode_delay_ms.store(decode_ms);
    first_waits_for_second.store(first_waits);
    decoded_meanwhile.store(false);
    evaluating_now.store(0);
    evaluating_most.store(0);
    n_evaluated.store(0);
}

/** @brief A work item that records its decoding on the client and its evaluations */
class GWatchedItem final : public Gem::Courtier::GProcessingContainerT<GWatchedItem, bool> {
    friend struct Gem::Weft::GAccess;

    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamedBase<Gem::Courtier::GProcessingContainerT<GWatchedItem, bool>>(
            ar,
            "GProcessingContainerT_GWatchedItem",
            *this
        );
        if constexpr(not Gem::Common::archive_is_saving_v<archive_type>) {
            if(this->is_due_for_processing()) { // a work item, on the client
                decodes_started.fetch_add(1);
                std::this_thread::sleep_for(std::chrono::milliseconds(decode_delay_ms.load()));
                decodes_done.fetch_add(1);
            }
        }
    }

public:
    /** @brief The default constructor (also for loading) */
    GWatchedItem()
      : Gem::Courtier::GProcessingContainerT<GWatchedItem, bool>(1) { /* nothing */
    }

private:
    /** @brief Counts; the first evaluation may wait for the second item to be decoded */
    void process_([[maybe_unused]] const std::vector<bool> &res_vec) override {
        const std::size_t now = evaluating_now.fetch_add(1) + 1;
        std::size_t most = evaluating_most.load();
        while(now > most && not evaluating_most.compare_exchange_weak(most, now)) {
        }
        if(n_evaluated.fetch_add(1) == 0 && first_waits_for_second.load()) {
            decoded_meanwhile.store(
                eventually([] { return decodes_done.load() >= 2; }, std::chrono::milliseconds(1000))
            );
        }
        else {
            std::this_thread::sleep_for(50ms);
        }
        evaluating_now.fetch_sub(1);
    }
};

/** @brief @return The options of the client of a GWatchWorldT: depth 2, one evaluation at a time */
GPeerClientOptions watchedClient() {
    return GPeerClientOptions{
        .name = "watched client",
        .mode = BIN,
        .prefetch_depth = 2,
        .parallel_evaluations = 1
    };
}

/**
 * @brief A server's shell for items of the given type, and one client
 * @tparam item_type The work item
 */
template <typename item_type>
class GWatchWorldT {
public:
    /** @brief @param options The settings of the client */
    explicit GWatchWorldT(GPeerClientOptions options = watchedClient())
      : listener_(std::make_shared<GInProcessListener>(GInProcessListener::Options{}))
      , shell_("Shell", std::make_unique<GInProcessListenerRef>(listener_), 2, BIN)
      , client_(
            std::make_shared<Gem::Courtier::Consumers::GPeerClientT<item_type>>(
                std::make_unique<GInProcessConnector>(std::make_shared<GInProcessRoute>(listener_)),
                std::move(options)
            )
        ) {
        shell_.startServer();
        runner_ = std::jthread([client = client_] { client->run(); });
    }
    /** @brief Stops the server and joins the client */
    ~GWatchWorldT() {
        shell_.stopServer();
        runner_ = std::jthread{};
    }
    GWatchWorldT(const GWatchWorldT &) = delete;
    GWatchWorldT(GWatchWorldT &&) = delete;
    GWatchWorldT &operator=(const GWatchWorldT &) = delete;
    GWatchWorldT &operator=(GWatchWorldT &&) = delete;

    /** @brief @return The shell */
    Gem::Courtier::GPeerConsumerT<item_type> &shell() {
        return shell_;
    }

    /**
     * @brief Submits @p n items; the batch may end with the run (its slots are then
     * outstanding) @param n How many @return The batch, running
     */
    std::future<void> submit(std::size_t n) {
        items_.clear();
        for(std::size_t i = 0; i < n; ++i) {
            items_.push_back(std::make_unique<item_type>());
        }
        return std::async(std::launch::async, [this] {
            const auto policy = Gem::Courtier::waitForAll();
            shell_.processBatch(std::span(items_.data(), items_.size()), policy);
        });
    }

private:
    std::shared_ptr<GInProcessListener> listener_;
    Gem::Courtier::GPeerConsumerT<item_type> shell_;
    std::shared_ptr<Gem::Courtier::Consumers::GPeerClientT<item_type>> client_;
    std::vector<std::unique_ptr<item_type>> items_;
    std::jthread runner_;
};

} /* anonymous namespace */

/******************************************************************************/
/**
 * When the server announces the end of the run while an item is still being decoded, that item is
 * not evaluated once it is decoded.
 */
TEST_CASE(
    "GPeerClientT: after RUN_ENDED an item still being decoded is not evaluated",
    "[courtier][peer][client]"
) {
    resetWatch(500, false);
    {
        GWatchWorldT<GWatchedItem> world;
        auto batch = world.submit(2);
        // The first item is decoded and evaluated; the second is being decoded: the run ends now.
        REQUIRE(eventually([] { return decodes_started.load() == 2; }));
        REQUIRE(decodes_done.load() == 1);
        world.shell().stopServer();
        batch.get();
    }
    CHECK(decodes_done.load() == 2);
    CHECK(n_evaluated.load() == 1);
}

namespace {

// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<int> poisoned_loads_left{0}; ///< How many loads of a poisoned item still fail
std::atomic<int> failed_loads{0};        ///< Loads of a work item that failed, for whatever reason
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

/**
 * A work item with a blob that travels send-once (by value the first time a client gets it, by id
 * afterwards), as GGenome's layout does. A poisoned item fails to load, before its blob is read,
 * as long as poisonedLoadsLeft says so.
 */
class GLayoutItem final : public Gem::Courtier::GProcessingContainerT<GLayoutItem, bool> {
    friend struct Gem::Weft::GAccess;

    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        using Gem::Common::archiveNamed;
        Gem::Common::archiveNamedBase<Gem::Courtier::GProcessingContainerT<GLayoutItem, bool>>(
            ar,
            "GProcessingContainerT_GLayoutItem",
            *this
        );
        archiveNamed(ar, "poisoned_", poisoned_);
        if constexpr(not Gem::Common::archive_is_saving_v<archive_type>) {
            if(poisoned_ && poisoned_loads_left.fetch_sub(1) > 0) {
                failed_loads.fetch_add(1);
                throw std::runtime_error("this test makes the first load of the item fail");
            }
        }

        const auto *ctx = Gem::Courtier::GWireSerializationScope::current();
        const Gem::Courtier::GWireBlobId id{7, 7};
        bool interned = false;
        bool present = true;
        if constexpr(Gem::Common::archive_is_saving_v<archive_type>) {
            interned =
                ctx != nullptr && ctx->enabled && ctx->may_intern_blobs && ctx->registry != nullptr;
            if(interned) {
                if(not ctx->registry->contains(id)) {
                    ctx->registry->set(id, layout_);
                }
                present = not ctx->registry->peerHas(ctx->peer, id);
                if(present) {
                    ctx->registry->markPeerHas(ctx->peer, id);
                }
            }
        }
        archiveNamed(ar, "interned", interned);
        archiveNamed(ar, "present", present);
        if(present) {
            archiveNamed(ar, "layout_", layout_);
            if constexpr(not Gem::Common::archive_is_saving_v<archive_type>) {
                if(interned && ctx != nullptr && ctx->registry != nullptr) {
                    ctx->registry->set(id, layout_);
                }
            }
            return;
        }
        if constexpr(not Gem::Common::archive_is_saving_v<archive_type>) {
            if(ctx == nullptr || ctx->registry == nullptr || not ctx->registry->get(id, layout_)) {
                failed_loads.fetch_add(1);
                throw std::runtime_error(
                    "the layout is referenced by an id the client does not know"
                );
            }
        }
    }

public:
    /** @brief The default constructor (also for loading) */
    GLayoutItem()
      : Gem::Courtier::GProcessingContainerT<GLayoutItem, bool>(1) { /* nothing */
    }

private:
    /** @brief Nothing to compute */
    void process_([[maybe_unused]] const std::vector<bool> &res_vec) override { /* nothing */
    }

    bool poisoned_ = true; ///< Whether a load of this item may fail (see poisonedLoadsLeft)
    std::string layout_ = "layout"; ///< The blob
};

} /* anonymous namespace */

/******************************************************************************/
/**
 * A client that cannot load an item returns it as failed -- a RESULT of the ids in the head of its
 * WORK, without a result -- and stays. The server fails that slot (the policy fills it) and sends the
 * client its blobs in full again: the item's blob never reached the client, and an item that
 * referred to it by id could not be loaded either. The batch is done; exactly one load failed.
 */
TEST_CASE(
    "GPeerClientT: an item the client cannot load comes back and the next brings its blob",
    "[courtier][peer][client]"
) {
    poisoned_loads_left.store(1);
    failed_loads.store(0);
    bool done = false;
    {
        GWatchWorldT<GLayoutItem> world(
            GPeerClientOptions{.name = "layout client", .mode = BIN, .prefetch_depth = 1}
        );
        auto batch = world.submit(3);
        done = batch.wait_for(PATIENCE) == std::future_status::ready;
        if(not done) {
            world.shell().stopServer();
        }
        batch.get();
    }
    CHECK(done);
    CHECK(failed_loads.load() == 1);
}

namespace {

/** @brief Arms save faults for the length of a test, and disarms them at its end */
struct ArmedSaveFaults {
    ArmedSaveFaults() {
        GFaultyContainer::armSaveFaults(std::numeric_limits<std::size_t>::max());
    }
    ~ArmedSaveFaults() {
        GFaultyContainer::armSaveFaults(0);
    }
    ArmedSaveFaults(const ArmedSaveFaults &) = delete;
    ArmedSaveFaults(ArmedSaveFaults &&) = delete;
    ArmedSaveFaults &operator=(const ArmedSaveFaults &) = delete;
    ArmedSaveFaults &operator=(ArmedSaveFaults &&) = delete;
};

/** @brief @param mode How item 0 fails @return Item 0, which fails so, and item 1, which does not */
std::vector<std::unique_ptr<GFaultyContainer>> oneBadOneGood(Gem::Courtier::FaultMode mode) {
    std::vector<std::unique_ptr<GFaultyContainer>> items;
    items.push_back(std::make_unique<GFaultyContainer>(0, mode));
    items.push_back(std::make_unique<GFaultyContainer>(1));
    return items;
}

} /* anonymous namespace */

/**
 * An item the server cannot encode ends as failed and is reported so; it is not put back and
 * served again. The client's other item is evaluated once.
 */
TEST_CASE(
    "GPeerClientT: an item the server cannot encode ends as failed",
    "[courtier][peer][client]"
) {
    const ArmedSaveFaults armed;
    const auto evaluations = std::make_shared<Evaluations>();
    GWorld world;
    world.client(
        GPeerClientOptions{.name = "client", .mode = BIN, .prefetch_depth = 2},
        evaluations,
        5ms,
        nullptr,
        AS_IS
    );
    auto items = oneBadOneGood(Gem::Courtier::FaultMode::THROW_SAVING);
    REQUIRE(world.runBatch(items));
    CHECK(evaluations->of(0) == 0);
    CHECK(evaluations->of(1) == 1);
    CHECK(world.counts().n_work.load() == 1);
    CHECK(world.shell().requeuedCount() == 0);
    REQUIRE(items[0] != nullptr);
    CHECK(items[0]->has_errors());
    CHECK(world.outcome().slots[0].state == Gem::Courtier::SlotState::ERROR_REPORTED);
    CHECK(world.outcome().slots[1].state == Gem::Courtier::SlotState::EVALUATED);
}

/**
 * A result the client cannot encode is returned as failed, as an evaluation that threw is: the
 * client stays, the item is not served again, and the slot ends as failed.
 */
TEST_CASE(
    "GPeerClientT: a result the client cannot encode is returned as failed",
    "[courtier][peer][client]"
) {
    const ArmedSaveFaults armed;
    const auto evaluations = std::make_shared<Evaluations>();
    GWorld world;
    const auto client = world.client(
        GPeerClientOptions{.name = "client", .mode = BIN, .prefetch_depth = 1},
        evaluations,
        5ms,
        nullptr,
        AS_IS
    );
    auto items = oneBadOneGood(Gem::Courtier::FaultMode::THROW_SAVING_RESULT);
    REQUIRE(world.runBatch(items));
    CHECK(evaluations->of(0) == 1);
    CHECK(evaluations->of(1) == 1);
    CHECK(world.counts().n_work.load() == 2);
    CHECK(world.shell().requeuedCount() == 0);
    CHECK_FALSE(world.clientsDone());
    REQUIRE(items[0] != nullptr);
    CHECK(items[0]->has_errors());
    CHECK(world.outcome().slots[0].state == Gem::Courtier::SlotState::ERROR_REPORTED);
}

/******************************************************************************/
/**
 * A client that reaches its item limit starts no evaluation after it, sends the results of those
 * that run as they finish, and closes when none runs: nothing it evaluated is put back. Depth 4,
 * two parallel evaluations, limit 2: two items are evaluated and two held; the first result lets a held item start,
 * the second reaches the limit and the other held item is dropped; the third result is sent before
 * the close. A second client then evaluates the rest; no item is evaluated twice.
 */
TEST_CASE(
    "GPeerClientT: at its item limit a client starts nothing new and sends what it evaluates",
    "[courtier][peer][client]"
) {
    const auto limited = std::make_shared<Evaluations>();
    const auto other = std::make_shared<Evaluations>();
    GWorld world;
    world.client(
        GPeerClientOptions{
            .name = "limited client",
            .mode = BIN,
            .prefetch_depth = 4,
            .parallel_evaluations = 2
        },
        limited,
        300ms,
        nullptr,
        [](client_type &c) { c.setProcessMax(2); }
    );
    auto items = makeBatch(8);
    auto batch = std::async(std::launch::async, [&] { return world.runBatch(items); });
    const bool limited_done = eventually([&] { return world.clientsDone(); });
    // The client's close follows its last RESULT on the connection, and the server's end reads in
    // order: once the client's session has left the shell, every RESULT it sent has been counted.
    const bool limited_closed = eventually([&] { return world.shell().nActiveSessions() == 0; });
    const std::size_t n_results = world.counts().n_results.load();
    world.client(
        GPeerClientOptions{.name = "other client", .mode = BIN},
        other,
        5ms,
        nullptr,
        AS_IS
    );
    REQUIRE(batch.get());
    REQUIRE(limited_done);
    REQUIRE(limited_closed);
    CHECK(limited->total.load() == 3);
    CHECK(n_results == 3);
    for(std::size_t i = 0; i < items.size(); ++i) {
        INFO("item " << i);
        CHECK(limited->of(i) + other->of(i) == 1);
    }
}

/******************************************************************************/
// A client that is still connecting notices a halt: the connector's attempt is given up and run()
// returns.

namespace {

/** @brief A connector whose attempt never completes; it keeps the executor busy until cancel() */
class GNeverConnector final : public Gem::Courtier::Consumers::GConnectorI {
public:
    /**
     * @brief Keeps the attempt, and work on @p executor @param executor Where it would run
     * @param done Never called
     */
    void connect(boost::asio::any_io_executor executor, done_type done) override {
        done_ = std::move(done);
        work_.emplace(boost::asio::make_work_guard(executor));
    }
    /** @brief Gives the attempt up */
    void cancel() override {
        n_cancels_->fetch_add(1);
        done_ = nullptr;
        work_.reset();
    }
    /** @brief @return true */
    [[nodiscard]] bool reconnectable() const override {
        return true;
    }
    /** @brief @return How often cancel() was called */
    [[nodiscard]] std::shared_ptr<std::atomic<int>> cancels() const {
        return n_cancels_;
    }

private:
    done_type done_;
    std::optional<boost::asio::executor_work_guard<boost::asio::any_io_executor>> work_;
    std::shared_ptr<std::atomic<int>> n_cancels_ = std::make_shared<std::atomic<int>>(0);
};

} /* anonymous namespace */

TEST_CASE(
    "GPeerClientT: a client that is still connecting notices a halt",
    "[courtier][peer][client]"
) {
    auto connector = std::make_unique<GNeverConnector>();
    const auto cancels = connector->cancels();
    const auto client = std::make_shared<client_type>(
        std::move(connector),
        GPeerClientOptions{.name = "connecting client", .mode = BIN}
    );
    auto done = std::make_shared<std::atomic<bool>>(false);
    const std::jthread runner([client, done] {
        client->run();
        done->store(true);
    });
    std::this_thread::sleep_for(100ms);
    const auto asked = std::chrono::steady_clock::now();
    client->flagCloseRequested();
    const bool returned =
        eventually([&done] { return done->load(); }, std::chrono::milliseconds(5000));
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - asked
    );
    INFO("run() returned after " << took.count() << " ms");
    REQUIRE(returned);
    CHECK(took < 2500ms);
    CHECK(cancels->load() >= 1);
}

/******************************************************************************/
/**
 * A client cannot evaluate more items than it holds, nor none: m above n, and m = 0, are refused
 * when the client is built, with a message that names both.
 */
TEST_CASE(
    "GPeerClientT: more parallel evaluations than the prefetch depth are refused",
    "[courtier][peer][client]"
) {
    const auto build = [](std::size_t depth, std::size_t parallel) {
        return std::make_shared<client_type>(
            std::make_unique<GNeverConnector>(),
            GPeerClientOptions{
                .name = "client",
                .mode = BIN,
                .prefetch_depth = depth,
                .parallel_evaluations = parallel
            }
        );
    };
    CHECK_THROWS_WITH(
        build(2, 3),
        Catch::Matchers::ContainsSubstring("evaluate 3 items at the same time") &&
            Catch::Matchers::ContainsSubstring("it holds at most 2")
    );
    CHECK_THROWS_WITH(build(2, 0), Catch::Matchers::ContainsSubstring("evaluate 0 items"));
    CHECK_NOTHROW(build(3, 3));
    CHECK_NOTHROW(build(3, 1));
}

/******************************************************************************/
// Connecting: a client may start before its server; it gives up at its first-contact limit, also
// inside an attempt that never completes; an open connection is not held against the limit.

TEST_CASE(
    "GPeerClientT: a client whose attempt never completes ends at its first-contact limit",
    "[courtier][peer][client]"
) {
    auto connector = std::make_unique<GNeverConnector>();
    const auto cancels = connector->cancels();
    const auto client = std::make_shared<client_type>(
        std::move(connector),
        GPeerClientOptions{.name = "limited client", .mode = BIN, .first_contact_limit = 1s}
    );
    auto done = std::make_shared<std::atomic<bool>>(false);
    const std::jthread runner([client, done] {
        client->run();
        done->store(true);
    });
    const bool returned = eventually([&done] { return done->load(); }, 5000ms);
    if(not returned) {
        client->flagCloseRequested(); // so that the runner can be joined
    }
    REQUIRE(returned);
    CHECK(client->terminalErrorFlagged());
    CHECK(cancels->load() >= 1);
}

TEST_CASE(
    "GPeerClientT: a client started before its server connects once the server is there",
    "[courtier][peer][client]"
) {
    const auto evaluations = std::make_shared<Evaluations>();
    GWorld world;
    world.route().clear(); // connects are refused
    world.client(
        GPeerClientOptions{.name = "early client", .mode = BIN},
        evaluations,
        1ms,
        nullptr,
        AS_IS
    );
    // It tries again and again, and does not give up
    REQUIRE(eventually([&] { return world.route().nRefused() >= 3; }));
    CHECK_FALSE(world.clientsDone());

    world.route().set(world.listener());
    auto items = makeBatch(5);
    REQUIRE(world.runBatch(items));
    CHECK(evaluations->total.load() == 5);
}

TEST_CASE(
    "GPeerClientT: a client that reaches no server ends at its first-contact limit",
    "[courtier][peer][client]"
) {
    const auto evaluations = std::make_shared<Evaluations>();
    GWorld world;
    world.route().clear();
    const auto client = world.client(
        GPeerClientOptions{.name = "limited client", .mode = BIN, .first_contact_limit = 1s},
        evaluations,
        1ms,
        nullptr,
        AS_IS
    );
    REQUIRE(eventually([&] { return world.clientsDone(); }));
    CHECK(client->terminalErrorFlagged());
}

TEST_CASE(
    "GPeerClientT: an open connection without work is not held against the first-contact limit",
    "[courtier][peer][client]"
) {
    const auto evaluations = std::make_shared<Evaluations>();
    GWorld world;
    const auto client = world.client(
        GPeerClientOptions{.name = "parked client", .mode = BIN, .first_contact_limit = 1s},
        evaluations,
        1ms,
        nullptr,
        AS_IS
    );
    std::this_thread::sleep_for(2500ms); // parked: no answer, and less than the contact time
    CHECK_FALSE(world.clientsDone());

    auto items = makeBatch(3);
    REQUIRE(world.runBatch(items));
    CHECK(evaluations->total.load() == 3);
    CHECK_FALSE(client->terminalErrorFlagged());
}

namespace {

/** @brief A gate an item processor waits at until the test opens it */
struct Gate {
    Gem::Common::Concurrency::GCompletionLatch opened{1}; ///< Counted down once to open it
    std::atomic<std::size_t> waiting{0};                  ///< Evaluations that arrived

    /** @brief Opens the gate (once) */
    void open() {
        if(not open_.exchange(true)) {
            opened.count_down();
        }
    }

private:
    std::atomic<bool> open_{false};
};

/**
 * @brief An item processor that counts (as countingProcessor()), and waits at @p gate before it
 * marks the item processed.
 * @param evaluations Where it counts @param gate Where it waits
 */
Gem::Courtier::GItemProcessorT<GFaultyContainer>
gatedProcessor(const std::shared_ptr<Evaluations> &evaluations, const std::shared_ptr<Gate> &gate) {
    return [evaluations, gate](GFaultyContainer &item) {
        {
            const std::scoped_lock lock(evaluations->mutex);
            ++evaluations->per_item[item.get_stored_number()];
        }
        evaluations->total.fetch_add(1);
        gate->waiting.fetch_add(1);
        std::ignore = gate->opened.wait_for(PATIENCE);
        item.markAsProcessedWith({true});
    };
}

/**
 * @brief @param options The settings of a client @return A client that is set up with a gated
 * processor @param evaluations Where it counts @param gate Where it waits
 */
auto withGate(const std::shared_ptr<Evaluations> &evaluations, const std::shared_ptr<Gate> &gate) {
    return [evaluations, gate](client_type &client) {
        client.setItemProcessor(gatedProcessor(evaluations, gate));
    };
}

/**
 * @brief A listener whose server ends close every connection as soon as it is open, and its
 * threads. It refers to nothing else.
 */
class GDroppingServer {
public:
    /**
     * @brief @param how What the close says; NORMAL: closed at once (no HELLO), ERROR: greeted with
     * a HELLO and closed with ERROR on the client's first message
     */
    explicit GDroppingServer(GPeerClose how = GPeerClose::NORMAL) {
        listener_->start(io_.executor(), [how](const std::shared_ptr<GPeerI> &peer, GWirePeerId) {
            const std::weak_ptr<GPeerI> weak = peer;
            peer->start(
                GPeerHandlers{
                    .on_open =
                        [weak, how] {
                            if(const auto end = weak.lock(); end && how == GPeerClose::ERROR) {
                                end->send(
                                    Gem::Courtier::Consumers::makeMessage(
                                        Gem::Courtier::buildHello<GFaultyContainer>(BIN, 0ms)
                                    )
                                );
                            }
                        },
                    .on_message =
                        // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved)
                    [weak, how](std::string &&) {
                        if(const auto end = weak.lock(); end && how == GPeerClose::ERROR) {
                            end->close(GPeerClose::ERROR);
                        }
                    },
                    .on_closed = [](GPeerEnd, GPeerClose, std::string_view) {},
                }
            );
            if(how == GPeerClose::NORMAL) {
                peer->close(GPeerClose::NORMAL);
            }
        });
    }
    /** @brief Stops the listener while its threads run */
    ~GDroppingServer() {
        try {
            listener_->stop();
        }
        catch(...) { // NOLINT(bugprone-empty-catch) -- it does not throw here
        }
        listener_->endWork();
    }
    GDroppingServer(const GDroppingServer &) = delete;
    GDroppingServer(GDroppingServer &&) = delete;
    GDroppingServer &operator=(const GDroppingServer &) = delete;
    GDroppingServer &operator=(GDroppingServer &&) = delete;

    /** @brief @return The listener (for a route) */
    [[nodiscard]] const std::shared_ptr<GInProcessListener> &listener() const {
        return listener_;
    }

private:
    GIoThreads io_{2};
    std::shared_ptr<GInProcessListener> listener_ =
        std::make_shared<GInProcessListener>(GInProcessListener::Options{});
};

} /* anonymous namespace */

/******************************************************************************/
/**
 * A result that is finished while the client has no connection is delivered on the next one, once:
 * the item is not evaluated a second time.
 */
TEST_CASE(
    "GPeerClientT: a result finished while there is no connection is delivered once",
    "[courtier][peer][client]"
) {
    const auto evaluations = std::make_shared<Evaluations>();
    auto gate = std::make_shared<Gate>();
    const auto watch = std::make_shared<GInProcessPeerWatch>();
    GWorld world;
    auto client = world.client(
        GPeerClientOptions{.name = "losing client", .mode = BIN},
        evaluations,
        0ms,
        watch,
        withGate(evaluations, gate)
    );
    auto items = makeBatch(1);
    auto batch = std::async(std::launch::async, [&] { return world.runBatch(items); });
    REQUIRE(eventually([&] { return gate->waiting.load() == 1; }));

    world.route().clear();
    watch->last()->sever();
    REQUIRE(eventually([&] { return client->losses() == 1; }));
    gate->open(); // the result is finished while every attempt is refused
    std::this_thread::sleep_for(300ms);
    CHECK(world.listener()->nConnections() == 1);

    world.route().set(world.listener());
    REQUIRE(batch.get());
    CHECK(evaluations->of(0) == 1);
    CHECK(world.listener()->nConnections() == 2);
    CHECK(client->resultsResent() == 0); // it had never been sent
}

/******************************************************************************/
/**
 * A client at depth 1 whose request waits at the server (no work) loses its connection: on the
 * next one it asks again and works.
 */
TEST_CASE(
    "GPeerClientT: a parked client at depth 1 works after a loss",
    "[courtier][peer][client]"
) {
    const auto evaluations = std::make_shared<Evaluations>();
    const auto watch = std::make_shared<GInProcessPeerWatch>();
    GWorld world;
    const auto client = world.client(
        GPeerClientOptions{.name = "parked client", .mode = BIN},
        evaluations,
        1ms,
        watch,
        AS_IS
    );
    REQUIRE(eventually([&] { return world.shell().parkedCount() == 1; })); // its PULL waits
    watch->last()->sever();
    REQUIRE(eventually([&] { return world.listener()->nConnections() == 2; }));

    auto items = makeBatch(3);
    REQUIRE(world.runBatch(items));
    CHECK(evaluations->total.load() == 3);
}

/******************************************************************************/
/**
 * A server that closes with ERROR (a message whose head it could not read) ends the connection,
 * not the client: it connects again.
 */
TEST_CASE(
    "GPeerClientT: a connection the server closes with ERROR is a loss",
    "[courtier][peer][client]"
) {
    const auto evaluations = std::make_shared<Evaluations>();
    const GDroppingServer erring(GPeerClose::ERROR);
    GWorld world;
    world.route().set(erring.listener());
    auto client = world.client(
        GPeerClientOptions{.name = "client", .mode = BIN},
        evaluations,
        1ms,
        nullptr,
        AS_IS
    );
    REQUIRE(eventually([&] { return client->losses() >= 1; }));
    world.route().set(world.listener());
    auto items = makeBatch(2);
    REQUIRE(world.runBatch(items));
    CHECK(evaluations->total.load() == 2);
    CHECK_FALSE(client->terminalErrorFlagged());
}

/******************************************************************************/
/**
 * Contact. A server that accepts and drops at once sends no HELLO, so gives no contact: the pause grows, and the
 * reconnect limit, counted from the end of the last connection that had contact, ends the client.
 */
TEST_CASE(
    "GPeerClientT: a server that drops every connection at once does not keep a client",
    "[courtier][peer][client]"
) {
    const auto evaluations = std::make_shared<Evaluations>();
    const auto watch = std::make_shared<GInProcessPeerWatch>();
    const GDroppingServer dropping;
    GWorld world;
    const auto client = world.client(
        GPeerClientOptions{.name = "limited client", .mode = BIN, .reconnect_limit = 3s},
        evaluations,
        1ms,
        watch,
        AS_IS
    );
    auto items = makeBatch(1);
    REQUIRE(world.runBatch(items)); // a HELLO: contact

    world.route().set(dropping.listener()); // no HELLO there
    const auto lost = std::chrono::steady_clock::now();
    watch->last()->sever();
    REQUIRE(eventually([&] { return world.clientsDone(); }));
    const auto took = std::chrono::steady_clock::now() - lost;
    CHECK(client->terminalErrorFlagged());
    CHECK(took >= 3s);
    CHECK(took < 6s);
    // Pauses of 0.125-0.25, 0.25-0.5, 0.5-1, 1-2 s ... within about 3 s
    INFO("connections dropped: " << dropping.listener()->nConnections());
    CHECK(dropping.listener()->nConnections() <= 7);
}

/**
 * A connection that had contact long ago (a parked client) and is then lost: the reconnect limit
 * counts from the loss, not from the last answer.
 */
TEST_CASE(
    "GPeerClientT: the reconnect limit counts from the end of the connection",
    "[courtier][peer][client]"
) {
    const auto evaluations = std::make_shared<Evaluations>();
    const auto watch = std::make_shared<GInProcessPeerWatch>();
    GWorld world;
    const auto client = world.client(
        GPeerClientOptions{.name = "patient client", .mode = BIN, .reconnect_limit = 1500ms},
        evaluations,
        1ms,
        watch,
        AS_IS
    );
    auto first = makeBatch(1);
    REQUIRE(world.runBatch(first));      // a HELLO: contact
    std::this_thread::sleep_for(2500ms); // parked for longer than the limit

    world.route().clear();
    watch->last()->sever();
    std::this_thread::sleep_for(500ms);
    world.route().set(world.listener());
    REQUIRE(eventually([&] { return world.listener()->nConnections() == 2; }));
    CHECK_FALSE(world.clientsDone());
    auto second = makeBatch(1, 1);
    REQUIRE(world.runBatch(second));
    CHECK_FALSE(client->terminalErrorFlagged());
}

namespace {

// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<std::size_t> gated_decodes{0};   ///< Work items whose decoding on a client has begun
std::atomic<std::size_t> held_decode{1};     ///< Which decode waits (0: the first)
std::atomic<bool> decode_held{false};        ///< That decode waits while this is set
std::atomic<bool> decode_waits{false};       ///< That decode has begun to wait
std::atomic<std::size_t> processed_saves{0}; ///< Encodings of an evaluated item so far
/// Which encoding of an evaluated item waits (0: the first); none by default
std::atomic<std::size_t> held_save{std::numeric_limits<std::size_t>::max()};
std::atomic<bool> save_held{false};  ///< That encoding waits while this is set
std::atomic<bool> save_waits{false}; ///< That encoding has begun to wait
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

/**
 * @brief A work item whose decode on a client waits as long as the test holds it: the
 * heldDecode-th one (0: the first) of the process; and whose heldSave-th encoding as an evaluated
 * item (a result) waits likewise
 */
class GHeldDecodeItem final : public Gem::Courtier::GProcessingContainerT<GHeldDecodeItem, bool> {
    friend struct Gem::Weft::GAccess;

    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamedBase<Gem::Courtier::GProcessingContainerT<GHeldDecodeItem, bool>>(
            ar,
            "GProcessingContainerT_GHeldDecodeItem",
            *this
        );
        if constexpr(Gem::Common::archive_is_saving_v<archive_type>) {
            if(this->is_processed() && processed_saves.fetch_add(1) == held_save.load()) {
                save_waits.store(true);
                eventually([] { return not save_held.load(); }, std::chrono::milliseconds(10'000));
            }
        }
        else {
            if(this->is_due_for_processing() && gated_decodes.fetch_add(1) == held_decode.load()) {
                decode_waits.store(true);
                eventually(
                    [] { return not decode_held.load(); },
                    std::chrono::milliseconds(10'000)
                );
            }
        }
    }

public:
    /** @brief The default constructor (also for loading) */
    GHeldDecodeItem()
      : Gem::Courtier::GProcessingContainerT<GHeldDecodeItem, bool>(1) { /* nothing */
    }

private:
    /** @brief Nothing to compute */
    void process_([[maybe_unused]] const std::vector<bool> &res_vec) override { /* nothing */
    }
};

/**
 * @brief Holds nothing of GHeldDecodeItem, and counts from 0, from its construction on and again
 * after its destruction: a case that uses the holds declares one first and then sets the hold it
 * needs. A case that fails half-way (a REQUIRE) would otherwise leave its hold set for the next
 * case, whose encodings or decodes would then wait unasked.
 */
class GHeldStateReset final {
public:
    /** @brief Resets the holds */
    GHeldStateReset() {
        reset();
    }
    /** @brief Resets the holds again */
    ~GHeldStateReset() {
        reset();
    }
    GHeldStateReset(const GHeldStateReset &) = delete;
    GHeldStateReset(GHeldStateReset &&) = delete;
    GHeldStateReset &operator=(const GHeldStateReset &) = delete;
    GHeldStateReset &operator=(GHeldStateReset &&) = delete;

private:
    /** @brief Nothing held, nothing counted */
    static void reset() {
        gated_decodes.store(0);
        held_decode.store(std::numeric_limits<std::size_t>::max());
        decode_held.store(false);
        decode_waits.store(false);
        processed_saves.store(0);
        held_save.store(std::numeric_limits<std::size_t>::max());
        save_held.store(false);
        save_waits.store(false);
    }
};

} /* anonymous namespace */

/**
 * A second loss long after the first: the reconnect limit counts from the end of the connection
 * that was just lost, also while its messages are still being decoded -- not from the end of the
 * first one, which lies further back than the limit.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one linear scenario; Catch2's macros count
TEST_CASE(
    "GPeerClientT: a second loss long after the first is not held against the reconnect limit",
    "[courtier][peer][client]"
) {
    const GHeldStateReset held_state;
    held_decode.store(3); // the second item of the second batch
    decode_held.store(true);
    using held_client_type = Gem::Courtier::Consumers::GPeerClientT<GHeldDecodeItem>;
    auto listener = std::make_shared<GInProcessListener>(GInProcessListener::Options{});
    const auto watch = std::make_shared<GInProcessPeerWatch>();
    const auto make_items = [] {
        std::vector<std::unique_ptr<GHeldDecodeItem>> items;
        items.push_back(std::make_unique<GHeldDecodeItem>());
        items.push_back(std::make_unique<GHeldDecodeItem>());
        return items;
    };
    auto first = make_items();
    auto second = make_items();
    std::shared_ptr<held_client_type> client;
    bool done = false;
    {
        Gem::Courtier::GPeerConsumerT<GHeldDecodeItem>
            shell("Shell", std::make_unique<GInProcessListenerRef>(listener), 2, BIN);
        shell.startServer();
        client = std::make_shared<held_client_type>(
            std::make_unique<GInProcessConnector>(
                std::make_shared<GInProcessRoute>(listener),
                true,
                watch
            ),
            GPeerClientOptions{.name = "held client", .mode = BIN, .reconnect_limit = 2s}
        );
        const std::jthread runner([client] { client->run(); });
        shell.processBatch(std::span(first.data(), first.size()), Gem::Courtier::waitForAll());
        watch->last()->sever(); // the first loss, of a connection with contact
        REQUIRE(eventually([&] { return listener->nConnections() == 2; }));
        std::this_thread::sleep_for(2500ms); // longer than the limit since the first loss

        auto batch = std::async(std::launch::async, [&] {
            shell.processBatch(
                std::span(second.data(), second.size()),
                Gem::Courtier::waitForAll()
            );
        });
        REQUIRE(eventually([] { return decode_waits.load(); }));
        watch->last()->sever(); // the second loss, while an answer of it is decoded
        REQUIRE(eventually([&] { return client->losses() == 2; }));
        // The halt poll looks at the limits while the decode is held
        std::this_thread::sleep_for(Gem::Courtier::CLIENT_HALT_POLL_INTERVAL + 500ms);
        CHECK_FALSE(client->terminalErrorFlagged());
        decode_held.store(false);

        done = batch.wait_for(PATIENCE) == std::future_status::ready;
        if(not done) {
            shell.stopServer();
        }
        batch.get();
        shell.stopServer();
    }
    CHECK(done);
    CHECK(client->connections() == 3);
    CHECK_FALSE(client->terminalErrorFlagged());
}

namespace {

/**
 * @brief A connector whose attempts wait while it is held, then go to the in-process connector it
 * wraps. Held from the test thread; released there.
 */
class GGatedConnector final : public Gem::Courtier::Consumers::GConnectorI {
public:
    /** @brief @param inner The connector the attempts go to */
    explicit GGatedConnector(std::unique_ptr<GInProcessConnector> inner)
      : inner_(std::move(inner)) { /* nothing */
    }
    /**
     * @brief An attempt goes to the inner connector, or waits while held
     * @param executor Where it runs @param done What is told the outcome
     */
    void connect(boost::asio::any_io_executor executor, done_type done) override {
        const std::scoped_lock lock(state_->mutex);
        if(state_->held) {
            state_->work.emplace(boost::asio::make_work_guard(executor)); // as a transport would
            state_->executor = std::move(executor);
            state_->done = std::move(done);
            state_->waiting = true;
            return;
        }
        inner_->connect(std::move(executor), std::move(done));
    }
    /** @brief Gives up an attempt, also one that waits */
    void cancel() override {
        const std::scoped_lock lock(state_->mutex);
        state_->done = nullptr;
        state_->waiting = false;
        state_->work.reset();
        inner_->cancel();
    }
    /** @brief @return true */
    [[nodiscard]] bool reconnectable() const override {
        return true;
    }

    /** @brief What the test holds on to: the gate, after the client has taken the connector */
    struct State {
        std::mutex mutex;
        bool held = false;
        bool waiting = false;
        boost::asio::any_io_executor executor;
        done_type done;
        /// Keeps the client's executor busy while an attempt waits
        std::optional<boost::asio::executor_work_guard<boost::asio::any_io_executor>> work;
    };
    /** @brief @return The gate */
    [[nodiscard]] std::shared_ptr<State> state() const {
        return state_;
    }
    /** @brief Attempts wait from now on @param state The gate */
    static void hold(const std::shared_ptr<State> &state) {
        const std::scoped_lock lock(state->mutex);
        state->held = true;
    }
    /** @brief @param state The gate @return Whether an attempt waits at it */
    [[nodiscard]] static bool waiting(const std::shared_ptr<State> &state) {
        const std::scoped_lock lock(state->mutex);
        return state->waiting;
    }
    /**
     * @brief Lets a waiting attempt go on; it is refused (reported on the client's executor)
     * @param state The gate
     */
    static void release(const std::shared_ptr<State> &state) {
        const std::scoped_lock lock(state->mutex);
        state->held = false;
        if(state->waiting && state->done) {
            state->waiting = false;
            boost::asio::post(state->executor, [done = std::move(state->done)] mutable {
                done(nullptr, "the server refuses");
            });
        }
        state->work.reset();
    }

private:
    std::unique_ptr<GInProcessConnector> inner_;
    std::shared_ptr<State> state_ = std::make_shared<State>();
};

/**
 * @brief A server's end that replaces one message it sends -- the n-th of all ends of its
 * listener, counted from 0 -- by a frame a client cannot accept (a RESULT, which only clients
 * send)
 */
class GCorruptingPeer final
  : public GPeerI
  , public std::enable_shared_from_this<GCorruptingPeer> {
public:
    /**
     * @brief @param inner The end it wraps @param sent The count shared by the listener's ends
     * @param at Which message @param corrupted Set once it has been replaced
     */
    GCorruptingPeer(
        const std::shared_ptr<GPeerI> &inner,
        std::shared_ptr<std::atomic<std::size_t>> sent,
        std::size_t at,
        std::shared_ptr<std::atomic<bool>> corrupted
    )
      : inner_(inner)
      , executor_(inner->executor())
      , sent_(std::move(sent))
      , at_(at)
      , corrupted_(std::move(corrupted)) { /* nothing */
    }
    /**
     * @brief Forwards; the handlers it installs on the wrapped end own this end (as a role is
     * owned, GPeerI.hpp rule 4) @param handlers See GPeerI
     */
    void start(GPeerHandlers handlers) override {
        const auto inner = inner_.lock();
        if(not inner) {
            return;
        }
        inner->start(
            GPeerHandlers{
                .on_open = std::move(handlers.on_open),
                .on_message = [self = this->shared_from_this(),
                               on_message = std::move(handlers.on_message)](
                                  std::string &&message
                              ) mutable { on_message(std::move(message)); },
                .on_closed = std::move(handlers.on_closed),
            }
        );
    }
    /** @brief Forwards, or sends the bad frame @param message See GPeerI */
    void send(Gem::Courtier::Consumers::GMessage message) override {
        if(sent_->fetch_add(1) == at_) {
            const GCommandContainerT<GHeldDecodeItem> bad{GFrameKind::RESULT};
            message =
                Gem::Courtier::Consumers::makeMessage(Gem::Courtier::wireEncode(bad, nullptr, BIN));
            corrupted_->store(true);
        }
        if(const auto inner = inner_.lock()) {
            inner->send(std::move(message));
        }
    }
    /** @brief Forwards @param how See GPeerI */
    void close(GPeerClose how) override {
        if(const auto inner = inner_.lock()) {
            inner->close(how);
        }
    }
    /** @brief Forwards */
    void abort() override {
        if(const auto inner = inner_.lock()) {
            inner->abort();
        }
    }
    /** @brief @return The wrapped end's executor, kept */
    [[nodiscard]] boost::asio::any_io_executor executor() override {
        return executor_;
    }

private:
    std::weak_ptr<GPeerI> inner_;
    boost::asio::any_io_executor executor_;
    std::shared_ptr<std::atomic<std::size_t>> sent_;
    std::size_t at_;
    std::shared_ptr<std::atomic<bool>> corrupted_;
};

/** @brief A listener whose ends are CorruptingPeers; otherwise the in-process one */
class GCorruptingListener final : public GListenerI {
public:
    /**
     * @brief @param listener The in-process listener @param at Which message is replaced
     * @param corrupted Set once it has been
     */
    GCorruptingListener(
        std::shared_ptr<GInProcessListener> listener,
        std::size_t at,
        std::shared_ptr<std::atomic<bool>> corrupted
    )
      : listener_(std::move(listener))
      , at_(at)
      , corrupted_(std::move(corrupted)) { /* nothing */
    }
    /** @brief Wraps the ends @param executor See GListenerI @param on_peer See GListenerI */
    void start(boost::asio::any_io_executor executor, on_peer_type on_peer) override {
        listener_->start(
            std::move(executor),
            [sent = sent_, at = at_, corrupted = corrupted_, on_peer = std::move(on_peer)](
                const std::shared_ptr<GPeerI> &peer,
                GWirePeerId id
            ) mutable { on_peer(std::make_shared<GCorruptingPeer>(peer, sent, at, corrupted), id); }
        );
    }
    /** @brief Forwards */
    void stop() override {
        listener_->stop();
    }
    /** @brief Forwards */
    void endWork() override {
        listener_->endWork();
    }
    /** @brief Forwards @return The in-process listener's grace */
    [[nodiscard]] std::chrono::milliseconds stopGrace() const override {
        return listener_->stopGrace();
    }
    /** @brief Forwards @return The listener's interval */
    [[nodiscard]] std::chrono::milliseconds keepAlive() const override {
        return listener_->keepAlive();
    }

private:
    std::shared_ptr<GInProcessListener> listener_;
    std::size_t at_;
    std::shared_ptr<std::atomic<bool>> corrupted_;
    std::shared_ptr<std::atomic<std::size_t>> sent_ = std::make_shared<std::atomic<std::size_t>>(0);
};

/**
 * @brief A shell for GHeldDecodeItem and one client of it, in-process; the batches end with the
 * run if they cannot be completed (their slots are filled with clones)
 */
class GHeldWorld {
public:
    using held_client_type = Gem::Courtier::Consumers::GPeerClientT<GHeldDecodeItem>;

    /**
     * @brief @param options The client's settings @param processor How it evaluates (empty: at
     * once) @param corrupt_at Which message of the server is replaced by a frame a client cannot
     * accept (GCorruptingPeer); none by default
     */
    explicit GHeldWorld(
        GPeerClientOptions options,
        Gem::Courtier::GItemProcessorT<GHeldDecodeItem> processor = {},
        std::size_t corrupt_at = std::numeric_limits<std::size_t>::max()
    )
      : shell_(
            "Shell",
            std::make_unique<GCorruptingListener>(listener_, corrupt_at, corrupted_),
            2,
            BIN
        ) {
        shell_.startServer();
        auto gated = std::make_unique<GGatedConnector>(
            std::make_unique<GInProcessConnector>(route_, true, watch_)
        );
        gate_ = gated->state();
        client_ = std::make_shared<held_client_type>(std::move(gated), std::move(options));
        if(processor) {
            client_->setItemProcessor(std::move(processor));
        }
        runner_ = std::jthread([client = client_, done = done_] {
            client->run();
            done->store(true);
        });
    }
    /** @brief Stops the server (the client ends with it) and joins the client */
    ~GHeldWorld() {
        try {
            shell_.stopServer();
            GGatedConnector::release(gate_);
        }
        catch(...) { // NOLINT(bugprone-empty-catch) -- a test's teardown goes on
        }
        client_->flagCloseRequested();
        endsOrExits([this] { return done_->load(); }, "HeldWorld");
        runner_ = std::jthread{};
    }
    GHeldWorld(const GHeldWorld &) = delete;
    GHeldWorld(GHeldWorld &&) = delete;
    GHeldWorld &operator=(const GHeldWorld &) = delete;
    GHeldWorld &operator=(GHeldWorld &&) = delete;

    /** @brief @param items A batch @return It, running; not fatal if it cannot be completed */
    GBatchRun batch(std::vector<std::unique_ptr<GHeldDecodeItem>> &items) {
        return {
            std::async(
                std::launch::async,
                [this, &items] {
                    const auto policy = Gem::Courtier::waitForAll();
                    shell_.processBatch(std::span(items.data(), items.size()), policy);
                }
            ),
            [this] { shell_.stopServer(); }
        };
    }

    [[nodiscard]] held_client_type &client() {
        return *client_;
    }
    [[nodiscard]] Gem::Courtier::GPeerConsumerT<GHeldDecodeItem> &shell() {
        return shell_;
    }
    [[nodiscard]] GInProcessRoute &route() {
        return *route_;
    }
    [[nodiscard]] GInProcessPeerWatch &watch() {
        return *watch_;
    }
    /** @brief @return The server end of the last connection, if it still exists */
    [[nodiscard]] std::shared_ptr<GInProcessPeer> serverEnd() {
        return listener_->lastServerEnd();
    }
    [[nodiscard]] const std::shared_ptr<GGatedConnector::State> &gate() const {
        return gate_;
    }
    [[nodiscard]] bool clientDone() const {
        return done_->load();
    }
    /** @brief @return Whether the server has sent the bad frame */
    [[nodiscard]] bool corrupted() const {
        return corrupted_->load();
    }

private:
    std::shared_ptr<GInProcessListener> listener_ =
        std::make_shared<GInProcessListener>(GInProcessListener::Options{});
    std::shared_ptr<GInProcessRoute> route_ = std::make_shared<GInProcessRoute>(listener_);
    std::shared_ptr<GInProcessPeerWatch> watch_ = std::make_shared<GInProcessPeerWatch>();
    std::shared_ptr<std::atomic<bool>> corrupted_ = std::make_shared<std::atomic<bool>>(false);
    Gem::Courtier::GPeerConsumerT<GHeldDecodeItem> shell_;
    std::shared_ptr<GGatedConnector::State> gate_;
    std::shared_ptr<held_client_type> client_;
    std::shared_ptr<std::atomic<bool>> done_ = std::make_shared<std::atomic<bool>>(false);
    std::jthread runner_;
};

/** @brief @param n How many @return n held-decode items */
std::vector<std::unique_ptr<GHeldDecodeItem>> heldItems(std::size_t n) {
    std::vector<std::unique_ptr<GHeldDecodeItem>> items;
    items.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        items.push_back(std::make_unique<GHeldDecodeItem>());
    }
    return items;
}

} /* anonymous namespace */

/******************************************************************************/
/**
 * After its own close with ERROR (here: a frame a client cannot accept) the client starts nothing
 * new: of the items it holds (depth 3, one evaluation at a time) only the one being evaluated is
 * evaluated; the held one is dropped (the server puts it back).
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one linear scenario; Catch2's macros count
TEST_CASE(
    "GPeerClientT: after its close with ERROR a client starts no evaluation",
    "[courtier][peer][client]"
) {
    const GHeldStateReset held_state;
    const auto permits = std::make_shared<std::counting_semaphore<4>>(0);
    auto started = std::make_shared<std::atomic<int>>(0);
    // What the client logs goes here for the duration of this test.
    const auto log = std::make_shared<GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const Gem::Common::GScopeExitT reset_log([] { GEM_LOGGER.resetLogTargets(); });
    {
        GHeldWorld world(
            GPeerClientOptions{.name = "client", .mode = BIN, .prefetch_depth = 3},
            [permits, started](GHeldDecodeItem &item) {
                started->fetch_add(1);
                permits->acquire();
                item.markAsProcessedWith({true});
            },
            3 // the server's fourth message (after the HELLO and two WORKs) is a bad frame
        );
        auto items = heldItems(3);
        auto batch = world.batch(items);
        REQUIRE(eventually([&] { return started->load() == 1 && world.corrupted(); }));
        // The client has read the bad frame (after the HELLO and two WORKs) and ends. Its delivery
        // alone is not enough: the client decodes on its compute pool, so an evaluation released
        // before the decoded frame reaches the io thread may end first and start the held item.
        // The log line is written on the io thread just before the client begins to end.
        REQUIRE(eventually([&] {
            return not log->messagesWith({"a frame of a kind a server does not send"}).empty();
        }));
        permits->release(3);
        REQUIRE(eventually([&] { return world.clientDone(); }));
        world.shell().stopServer();
        batch.get();
    }
    CHECK(started->load() == 1);
}

namespace {

/**
 * @brief A batch that may end without its results: its slots are then outstanding
 * @param world Where it runs @param items Its items @return It, running
 */
GBatchRun openBatch(GWorld &world, std::vector<std::unique_ptr<GFaultyContainer>> &items) {
    return {
        std::async(
            std::launch::async,
            [&world, &items] {
                const auto policy = Gem::Courtier::waitForAll();
                world.shell().processBatch(std::span(items.data(), items.size()), policy);
            }
        ),
        [&world] { world.shell().stopServer(); }
    };
}

} /* anonymous namespace */

/**
 * The server's end closes with ERROR (as a session does after a message it cannot read) while a
 * client that halts sends the result of its last evaluation and closes. A result that arrives
 * after the server's end was closed, but before its close went out, is handed to the session and
 * checked in; one that arrives after the server's close went out is dropped there. The client
 * does not know which (delivery is best effort) and ends; a dropped result is not lost to the run:
 * the server hands the item out again when the connection ends, and another client evaluates it.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one linear scenario in two orders; Catch2's macros count
TEST_CASE(
    "GPeerClientT: a result is not lost when the server's end closes as the client closes",
    "[courtier][peer][client]"
) {
    const bool server_close_out_first = GENERATE(true, false);
    const auto evaluations = std::make_shared<Evaluations>();
    const auto second = std::make_shared<Evaluations>();
    auto gate = std::make_shared<Gate>();
    const auto watch = std::make_shared<GInProcessPeerWatch>();
    auto client_close_out = std::make_shared<std::atomic<bool>>(false);
    watch->setOnMade([client_close_out](GInProcessPeer &end) {
        end.setTransmitHook([client_close_out](std::string_view payload) {
            if(payload.size() == 1) {
                client_close_out->store(true); // a close's word (a frame is longer)
            }
        });
    });
    std::vector<std::unique_ptr<GFaultyContainer>> items;
    items.push_back(std::make_unique<GFaultyContainer>(17));
    bool done_by_first = false;
    bool batch_done = false;
    {
        GWorld world;
        const auto client = world.client(
            GPeerClientOptions{.name = "halting client", .mode = BIN},
            evaluations,
            0ms,
            watch,
            withGate(evaluations, gate)
        );
        auto batch = openBatch(world, items);
        REQUIRE(eventually([&] { return gate->waiting.load() == 1; }));
        auto server_end = world.listener()->lastServerEnd();
        REQUIRE(server_end);

        // The strand of the server's end is held: what the client sends waits there, and so does
        // the server's own close, in the order of the calls.
        const auto release = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
        boost::asio::post(server_end->executor(), [held = release] { held->wait_for(PATIENCE); });
        if(server_close_out_first) {
            server_end->close(GPeerClose::ERROR); // goes out before the result arrives
        }
        client->flagCloseRequested(); // the client closes once its evaluation has ended
        gate->open();
        REQUIRE(eventually([&] { return client_close_out->load(); })); // the result, the close
        if(not server_close_out_first) {
            server_end->close(GPeerClose::ERROR); // after the result arrived, before it is read
        }
        release->count_down();
        REQUIRE(eventually([&] { return world.clientsDone(); }));
        // Done at once when the session checked the result in; not done when it was dropped
        done_by_first =
            batch.wait_for(server_close_out_first ? 0s : PATIENCE) == std::future_status::ready;
        if(not done_by_first) { // the item is handed out again, to a second client
            world.client(
                GPeerClientOptions{.name = "second client", .mode = BIN},
                second,
                0ms,
                nullptr,
                AS_IS
            );
        }
        batch_done = batch.wait_for(PATIENCE) == std::future_status::ready;
        world.shell().stopServer();
        batch.get();
    }
    CHECK(batch_done);
    CHECK(evaluations->of(17) == 1);
    CHECK(done_by_first == not server_close_out_first);
    CHECK(second->of(17) == (server_close_out_first ? 1U : 0U));
}

namespace {

/** @brief What a GLateWorkPeer shares with the test */
struct LateWork {
    std::atomic<std::size_t> n_work{0}; ///< WORK frames that reached the end
    std::atomic<bool> held{false};      ///< The second WORK frame is held back
    std::atomic<bool> delivered{false}; ///< ... and was handed to the client after its close()
};

/**
 * @brief A client's end that holds the second WORK frame back and hands it to the client right
 * after the client's close(), on the end's executor -- as a transport hands on what arrives after
 * close() until its own close has gone out. It is owned by the handlers it installs on the end it
 * wraps, as a role is (rule 4).
 */
class GLateWorkPeer final
  : public GPeerI
  , public std::enable_shared_from_this<GLateWorkPeer> {
public:
    /** @brief @param inner The end it wraps @param late Shared with the test */
    GLateWorkPeer(const std::shared_ptr<GPeerI> &inner, std::shared_ptr<LateWork> late)
      : inner_(inner)
      , executor_(inner->executor())
      , late_(std::move(late)) { /* nothing */
    }
    /** @brief Wraps the client's on_message @param handlers See GPeerI */
    void start(GPeerHandlers handlers) override {
        const auto inner = inner_.lock();
        if(not inner) {
            return;
        }
        on_message_ = std::make_shared<Gem::Common::GMoveOnlyFunctionT<void(std::string &&)>>(
            std::move(handlers.on_message)
        );
        inner->start(
            GPeerHandlers{
                .on_open = std::move(handlers.on_open),
                .on_message =
                    [self = this->shared_from_this()](std::string &&message) {
                        if(kindOf(message) == GFrameKind::WORK &&
                           self->late_->n_work.fetch_add(1) == 1) {
                            self->held_ = std::move(message);
                            self->late_->held.store(true);
                            return;
                        }
                        (*self->on_message_)(std::move(message));
                    },
                .on_closed = std::move(handlers.on_closed),
            }
        );
    }
    /** @brief Forwards @param message See GPeerI */
    void send(Gem::Courtier::Consumers::GMessage message) override {
        if(const auto inner = inner_.lock()) {
            inner->send(std::move(message));
        }
    }
    /**
     * @brief Forwards, then hands the held WORK to the client (on the client's thread)
     * @param how See GPeerI
     */
    void close(GPeerClose how) override {
        if(const auto inner = inner_.lock()) {
            inner->close(how);
        }
        if(held_) {
            boost::asio::post(
                executor_,
                [on_message = on_message_, late = late_, message = std::move(*held_)] mutable {
                    (*on_message)(std::move(message));
                    late->delivered.store(true);
                }
            );
            held_.reset();
        }
    }
    /** @brief Forwards */
    void abort() override {
        if(const auto inner = inner_.lock()) {
            inner->abort();
        }
    }
    /** @brief @return The wrapped end's executor */
    [[nodiscard]] boost::asio::any_io_executor executor() override {
        return executor_;
    }

private:
    std::weak_ptr<GPeerI> inner_;
    boost::asio::any_io_executor executor_;
    std::shared_ptr<LateWork> late_;
    std::shared_ptr<Gem::Common::GMoveOnlyFunctionT<void(std::string &&)>> on_message_;
    std::optional<std::string> held_; ///< On the client's thread
};

/** @brief An in-process connector whose ends are LateWorkPeers */
class GLateWorkConnector final : public Gem::Courtier::Consumers::GConnectorI {
public:
    /** @brief @param inner The in-process connector @param late Shared with the ends */
    GLateWorkConnector(std::unique_ptr<GInProcessConnector> inner, std::shared_ptr<LateWork> late)
      : inner_(std::move(inner))
      , late_(std::move(late)) { /* nothing */
    }
    /** @brief @param executor Where it runs @param done What is told the outcome */
    void connect(boost::asio::any_io_executor executor, done_type done) override {
        inner_->connect(
            std::move(executor),
            [late = late_, done = std::move(done)](
                const std::shared_ptr<GPeerI> &peer,
                std::string_view error
            ) mutable { done(peer ? std::make_shared<GLateWorkPeer>(peer, late) : nullptr, error); }
        );
    }
    /** @brief Forwards */
    void cancel() override {
        inner_->cancel();
    }
    /** @brief @return true */
    [[nodiscard]] bool reconnectable() const override {
        return true;
    }

private:
    std::unique_ptr<GInProcessConnector> inner_;
    std::shared_ptr<LateWork> late_;
};

} /* anonymous namespace */

/**
 * Depth 2, one evaluation at a time: the client evaluates item A; the WORK of item B is held back
 * by its end. The client halts: A's result goes out, then the close, and B's WORK reaches the
 * client after its close(). The client starts nothing; the server puts B back when the connection
 * ends, and a second client evaluates it.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one linear scenario; Catch2's macros count
TEST_CASE(
    "GPeerClientT: work that arrives after the client's close is not evaluated and goes elsewhere",
    "[courtier][peer][client]"
) {
    const auto first = std::make_shared<Evaluations>();
    const auto second = std::make_shared<Evaluations>();
    auto gate = std::make_shared<Gate>();
    auto late = std::make_shared<LateWork>();
    std::vector<std::unique_ptr<GFaultyContainer>> items = makeBatch(2);
    bool batch_done = false;
    {
        GWorld world;
        const auto client = std::make_shared<client_type>(
            std::make_unique<GLateWorkConnector>(
                std::make_unique<GInProcessConnector>(
                    std::make_shared<GInProcessRoute>(world.listener()),
                    true,
                    nullptr
                ),
                late
            ),
            GPeerClientOptions{
                .name = "halting client",
                .mode = BIN,
                .prefetch_depth = 2,
                .parallel_evaluations = 1
            }
        );
        client->setItemProcessor(gatedProcessor(first, gate));
        auto done = std::make_shared<std::atomic<bool>>(false);
        const std::jthread runner([client, done] {
            client->run();
            done->store(true);
        });
        auto batch = openBatch(world, items);
        REQUIRE(eventually([&] { return gate->waiting.load() == 1 && late->held.load(); }));
        client->flagCloseRequested(); // A's result, then the close
        gate->open();
        REQUIRE(eventually([&] { return late->delivered.load(); })); // B, after the close()
        REQUIRE(eventually([&] { return done->load(); }));
        world.client(
            GPeerClientOptions{.name = "second client", .mode = BIN},
            second,
            0ms,
            nullptr,
            AS_IS
        );
        batch_done = batch.wait_for(PATIENCE) == std::future_status::ready;
        world.shell().stopServer();
        batch.get();
    }
    CHECK(batch_done);
    CHECK(first->total.load() == 1);  // A only
    CHECK(second->total.load() == 1); // B, given out again
    for(std::size_t i = 0; i < items.size(); ++i) {
        INFO("item " << i);
        CHECK(first->of(i) + second->of(i) == 1);
    }
}

/******************************************************************************/
/**
 * A result is always a RESULT, and it asks for nothing: the client asks for every item with a PULL,
 * and the server answers each PULL with one WORK. The client keeps no more PULLs unanswered than
 * its depth.
 */
TEST_CASE(
    "GPeerClientT: every result is a RESULT and every item is asked for with a PULL",
    "[courtier][peer][client]"
) {
    constexpr std::size_t N_ITEMS = 20;
    const auto evaluations = std::make_shared<Evaluations>();
    std::shared_ptr<ServerCounts> counts;
    {
        GWorld world;
        counts = world.sharedCounts();
        world.client(
            GPeerClientOptions{.name = "client", .mode = BIN, .prefetch_depth = 2},
            evaluations,
            5ms,
            nullptr,
            AS_IS
        );
        auto items = makeBatch(N_ITEMS);
        REQUIRE(world.runBatch(items));
    }
    CHECK(evaluations->total.load() == N_ITEMS);
    CHECK(counts->n_results.load() == N_ITEMS);
    CHECK(counts->n_work.load() == N_ITEMS);
    CHECK(counts->n_other.load() == 0);
    CHECK(counts->max_unanswered.load() <= 2);
    CHECK(counts->over_answered.load() == 0);
}

/******************************************************************************/
// A server of another build: its HELLO names another commit, or another program. The client ends
// with a terminal error, and asks for nothing. Where one side's program has no identity, the client
// goes on, and its log says so once per run.

namespace {

/// The commit a server of another build names in its HELLO (no build has it)
constexpr std::string_view OTHER_COMMIT = "0123456789abcdef0123456789abcdef01234567-dirty";
/// The Geneva release the test servers name in their HELLO
constexpr std::string_view OTHER_VERSION = "0.0.1-other";

/**
 * @brief A listener whose server ends greet with a HELLO of a given build and program, and count
 * what their clients send, and the HELLOs of this build among it; and its threads
 */
class GGreetingServer {
public:
    /**
     * @param build The Geneva commit the HELLO names @param program The program it names
     * @param end_after 0: no connection is closed by the server; n: each connection is closed at the
     * client's first message, with ERROR on the first n - 1 connections and RUN_ENDED on the n-th
     * @param later_build The Geneva commit the HELLO names from the second connection on (empty:
     * @p build)
     */
    GGreetingServer(
        std::string build,
        std::string program,
        std::size_t end_after = 0,
        std::string later_build = {}
    ) {
        listener_->start(
            io_.executor(),
            [first_build = std::move(build),
             later_build = std::move(later_build),
             program = std::move(program),
             end_after,
             received = received_,
             hellos = hellos_,
             connections = connections_](const std::shared_ptr<GPeerI> &peer, GWirePeerId) {
                const std::size_t connection = connections->fetch_add(1) + 1;
                const GPeerClose how =
                    connection < end_after ? GPeerClose::ERROR : GPeerClose::RUN_ENDED;
                const std::string build =
                    connection > 1 && not later_build.empty() ? later_build : first_build;
                const std::weak_ptr<GPeerI> weak = peer;
                peer->start(
                    GPeerHandlers{
                        .on_open =
                            [weak, build, program] {
                                if(const auto end = weak.lock()) {
                                    GCommandContainerT<GFaultyContainer> hello{GFrameKind::NONE};
                                    hello.setHello(build, program, 0ms, std::string(OTHER_VERSION));
                                    end->send(
                                        Gem::Courtier::Consumers::makeMessage(
                                            Gem::Courtier::containerToString(hello, BIN)
                                        )
                                    );
                                }
                            },
                        .on_message =
                            [weak, received, hellos, end_after, how](const std::string &message) {
                                received->fetch_add(1);
                                GCommandContainerT<GFaultyContainer> frame{GFrameKind::NONE};
                                try {
                                    Gem::Courtier::frameHeadFromString(message, frame, BIN);
                                }
                                catch(...) { // NOLINT(bugprone-empty-catch) -- counted above
                                }
                                if(frame.kind() == GFrameKind::HELLO &&
                                   frame.build() == Gem::Common::gemCommit() &&
                                   frame.release() == GEM_VERSION_STRING) {
                                    hellos->fetch_add(1);
                                }
                                if(const auto end = weak.lock(); end && end_after > 0) {
                                    end->close(how);
                                }
                            },
                        .on_closed = [](GPeerEnd, GPeerClose, std::string_view) {},
                    }
                );
            }
        );
    }
    /** @brief Stops the listener while its threads run */
    ~GGreetingServer() {
        try {
            listener_->stop();
        }
        catch(...) { // NOLINT(bugprone-empty-catch) -- it does not throw here
        }
        listener_->endWork();
    }
    GGreetingServer(const GGreetingServer &) = delete;
    GGreetingServer(GGreetingServer &&) = delete;
    GGreetingServer &operator=(const GGreetingServer &) = delete;
    GGreetingServer &operator=(GGreetingServer &&) = delete;

    /** @brief @return The listener (for a route) */
    [[nodiscard]] const std::shared_ptr<GInProcessListener> &listener() const {
        return listener_;
    }
    /** @brief @return How many messages the clients sent */
    [[nodiscard]] std::size_t received() const {
        return received_->load();
    }
    /** @brief @return How many of them were a HELLO of this build (a client that does not match) */
    [[nodiscard]] std::size_t hellos() const {
        return hellos_->load();
    }

private:
    GIoThreads io_{2};
    std::shared_ptr<GInProcessListener> listener_ =
        std::make_shared<GInProcessListener>(GInProcessListener::Options{});
    std::shared_ptr<std::atomic<std::size_t>> received_ =
        std::make_shared<std::atomic<std::size_t>>(0);
    std::shared_ptr<std::atomic<std::size_t>> hellos_ =
        std::make_shared<std::atomic<std::size_t>>(0);
    std::shared_ptr<std::atomic<std::size_t>> connections_ =
        std::make_shared<std::atomic<std::size_t>>(0);
};

/**
 * @brief Runs a client against @p server until it ends.
 * @param server The server it connects to
 * @return The client, which has ended (checked)
 */
std::shared_ptr<client_type> runClientAgainst(const GGreetingServer &server) {
    const auto evaluations = std::make_shared<Evaluations>();
    GWorld world;
    world.route().set(server.listener());
    auto client = world.client(
        GPeerClientOptions{.name = "client", .mode = BIN},
        evaluations,
        1ms,
        nullptr,
        AS_IS
    );
    CHECK(eventually([&] { return world.clientsDone(); }));
    return client;
}

} /* anonymous namespace */

/******************************************************************************/
// The server alone sets the keep-alive interval: it names it in the HELLO, and the client hands it
// to its end (GPeerI::setKeepAlive()), which the in-process pair records.
TEST_CASE(
    "GPeerClientT: the client hands the keep-alive interval of the HELLO to its end",
    "[courtier][peer][client]"
) {
    const auto evaluations = std::make_shared<Evaluations>();
    auto watch = std::make_shared<GInProcessPeerWatch>();
    GWorld world(GInProcessListener::Options{.keep_alive = 250ms});
    world.client(GPeerClientOptions{.name = "client", .mode = BIN}, evaluations, 1ms, watch, AS_IS);
    REQUIRE(eventually([&] {
        const auto end = watch->last();
        return end != nullptr && end->keepAlive() == 250ms;
    }));
}

// The HELLO a server sends names the commit of its Geneva sources, and a client of the same build
// accepts it.
TEST_CASE(
    "GPeerClientT: the HELLO names the Geneva commit of the server",
    "[courtier][peer][client]"
) {
    const std::string hello = Gem::Courtier::buildHello<GFaultyContainer>(BIN, 0ms);
    GCommandContainerT<GFaultyContainer> got{GFrameKind::NONE};
    REQUIRE_NOTHROW(Gem::Courtier::containerFromString(hello, got, BIN));
    CHECK(got.kind() == GFrameKind::HELLO);
    CHECK(got.build() == Gem::Common::gemCommit());
    CHECK(got.release() == GEM_VERSION_STRING);
    CHECK(Gem::Courtier::helloMismatch(got).empty());
}

// A stop request is the client's halt; the client looks at it at once, not at its next halt poll
// (CLIENT_HALT_POLL_INTERVAL). The stop request cannot be cleared, so the case runs in a child.
TEST_CASE(
    "GPeerClientT: a stop request ends the client at once",
    "[courtier][peer][client][stop-request]"
) {
    namespace Testing = Gem::Common::Testing;
    CHECK(Testing::passed(Testing::inChild([] {
        const auto evaluations = std::make_shared<Evaluations>();
        GWorld world;
        world.client(
            GPeerClientOptions{.name = "client", .mode = BIN},
            evaluations,
            1ms,
            nullptr,
            AS_IS
        );
        std::this_thread::sleep_for(200ms); // the client runs, and its halt poll is far off
        const auto requested_at = std::chrono::steady_clock::now();
        Gem::Common::requestStop();
        const bool ended = eventually([&] { return world.clientsDone(); }, 5s);
        const auto took = std::chrono::steady_clock::now() - requested_at;
        return ended && took <
                            std::chrono::milliseconds(Gem::Courtier::CLIENT_HALT_POLL_INTERVAL) / 2
                 ? Testing::CHILD_PASSED
                 : Testing::CHILD_FAILED;
    })));
}

TEST_CASE("GPeerClientT: a server of another build ends the client", "[courtier][peer][client]") {
    const auto evaluations = std::make_shared<Evaluations>();
    // What the client logs goes here for the duration of this test.
    const auto log = std::make_shared<GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const Gem::Common::GScopeExitT reset_log([] { GEM_LOGGER.resetLogTargets(); });
    const GGreetingServer other{std::string(OTHER_COMMIT), ""};
    GWorld world;
    world.route().set(other.listener());
    const auto client = world.client(
        GPeerClientOptions{.name = "client", .mode = BIN},
        evaluations,
        1ms,
        nullptr,
        AS_IS
    );
    REQUIRE(eventually([&] { return world.clientsDone(); }));
    CHECK(client->terminalErrorFlagged());
    CHECK(client->losses() == 0);
    CHECK(client->connections() == 1); // it did not come back
    // The server counts on its own threads: the client may be done before they have run.
    CHECK(eventually([&] { return other.received() == 1; })); // it asked for nothing,
    CHECK(eventually([&] { return other.hellos() == 1; }));   // but said who it is
    // The log names both commits, and this build's version for the reader.
    CHECK_FALSE(log->messagesWith({"The server was built from another commit",
                                   OTHER_COMMIT,
                                   OTHER_VERSION,
                                   Gem::Common::gemCommit(),
                                   GEM_VERSION_STRING})
                    .empty());
}

// The HELLO is checked on every connection, not only on the first: a server that comes back as
// another build (an upgrade behind the same address) ends the client as well.
TEST_CASE(
    "GPeerClientT: a server that comes back as another build ends the client",
    "[courtier][peer][client]"
) {
    const auto log = std::make_shared<GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const Gem::Common::GScopeExitT reset_log([] { GEM_LOGGER.resetLogTargets(); });
    // The first connection names this build and ends with ERROR at the client's PULL; the second
    // names another build.
    const GGreetingServer
        server{std::string(Gem::Common::gemCommit()), "", 2, std::string(OTHER_COMMIT)};
    const auto client = runClientAgainst(server);
    CHECK(client->terminalErrorFlagged());
    CHECK(client->connections() == 2); // it did not come back a third time
    // The server counts on its own threads: the client may be done before they have run.
    CHECK(eventually([&] { return server.received() == 2; })); // a PULL on the first, on the second
    CHECK(eventually([&] { return server.hellos() == 1; }));   // only its HELLO
    CHECK_FALSE(
        log->messagesWith({"The server was built from another commit", OTHER_COMMIT}).empty()
    );
}

// The identity of the program is one per process (Gem::Common::setProgramIdentity()), so this case
// runs in a ctest entry of its own (GCourtierPeerClientProgramTests) and sets it half way: first
// this client's program has none, then it has one.
TEST_CASE(
    "GPeerClientT: the program identity of the HELLO is checked where both sides have one",
    "[courtier][peer][client][programidentity]"
) {
    REQUIRE(Gem::Common::programIdentity().empty());
    const std::string own_commit{Gem::Common::gemCommit()};
    // What the clients log goes here for the duration of this test.
    const auto log = std::make_shared<GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const Gem::Common::GScopeExitT reset_log([] { GEM_LOGGER.resetLogTargets(); });

    // This client's program has no identity: not checked; the client says so once, though it is
    // greeted twice (the server ends the first connection with ERROR, the second with RUN_ENDED).
    {
        const GGreetingServer server{own_commit, "the server's program", 2};
        const auto client = runClientAgainst(server);
        CHECK_FALSE(client->terminalErrorFlagged());
        CHECK(client->connections() == 2);
        CHECK(
            log->messagesWith({"not checked", "this client's program has no identity"}).size() == 1
        );
    }

    Gem::Common::setProgramIdentity("this program");

    // The server's program has no identity: the same, from the other side.
    {
        const GGreetingServer server{own_commit, "", 2};
        const auto client = runClientAgainst(server);
        CHECK_FALSE(client->terminalErrorFlagged());
        CHECK(client->connections() == 2);
        CHECK(
            log->messagesWith({"not checked", "the server's program has no identity"}).size() == 1
        );
    }

    // The server's program has another identity: the client ends, as for another Geneva commit,
    // and the log names both identities.
    {
        const GGreetingServer server{own_commit, "another program", 0};
        const auto client = runClientAgainst(server);
        CHECK(client->terminalErrorFlagged());
        CHECK(client->connections() == 1); // it did not come back
        // The server counts on its own threads: the client may be done before they have run.
        CHECK(eventually([&] { return server.received() == 1; })); // it asked for nothing,
        CHECK(eventually([&] { return server.hellos() == 1; }));   // but said who it is
        CHECK_FALSE(log->messagesWith(
                           {"The server runs another program", "another program", "this program"}
        )
                        .empty());
    }

    // A server of this process names both texts, and a client of this process accepts them.
    const std::string hello = Gem::Courtier::buildHello<GFaultyContainer>(BIN, 0ms);
    GCommandContainerT<GFaultyContainer> got{GFrameKind::NONE};
    REQUIRE_NOTHROW(Gem::Courtier::containerFromString(hello, got, BIN));
    CHECK(got.build() == own_commit);
    CHECK(got.program() == "this program");
    CHECK(Gem::Courtier::helloMismatch(got).empty());
    CHECK(Gem::Courtier::helloProgramUnchecked(got).empty());
}

/******************************************************************************/
// No exception of any type leaves a compute thread: when what follows the evaluation throws
// something that is not a std::exception (here the library's return seam, GWireProtocolT::
// buildReturn()), the item is returned to the server as failed and the client goes on.

namespace {

/**
 * @brief A work item whose return seam (GWireProtocolT::buildReturn(), below) throws something
 * that is not a std::exception: what follows its evaluation fails on the compute thread.
 */
class GReturnThrowsItem final
  : public Gem::Courtier::GProcessingContainerT<GReturnThrowsItem, bool> {
    friend struct Gem::Weft::GAccess;

    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamedBase<
            Gem::Courtier::GProcessingContainerT<GReturnThrowsItem, bool>>(
            ar,
            "GProcessingContainerT_GReturnThrowsItem",
            *this
        );
    }

public:
    /** @brief The default constructor (also for loading) */
    GReturnThrowsItem()
      : Gem::Courtier::GProcessingContainerT<GReturnThrowsItem, bool>(1) { /* nothing */
    }

private:
    /** @brief Nothing to evaluate */
    void process_([[maybe_unused]] const std::vector<bool> &res_vec) override { /* nothing */
    }
};

} /* anonymous namespace */

namespace Gem::Courtier {
/**
 * @brief The wire seam of GReturnThrowsItem: the default one, except that building the return
 * throws something that is not a std::exception.
 */
template <>
struct GWireProtocolT<GReturnThrowsItem> {
    using payload_type = GNoLibraryPayload;
    static std::uint32_t workTag() {
        return 0;
    }
    static bool buildReturn(
        [[maybe_unused]] const GReturnThrowsItem &item,
        [[maybe_unused]] std::uint32_t &tag,
        [[maybe_unused]] payload_type &payload
    ) {
        throw 42; // NOLINT(bugprone-std-exception-baseclass) -- not a std::exception on purpose
    }
    static void applyReturn(
        GReturnThrowsItem &slot,
        [[maybe_unused]] std::uint32_t tag,
        [[maybe_unused]] const payload_type *payload,
        const GReturnThrowsItem *item
    ) {
        if(item != nullptr) {
            slot.absorbResultsFrom(*item);
        }
    }
};
} /* namespace Gem::Courtier */

TEST_CASE(
    "GPeerClientT: an item that cannot be returned is returned as failed",
    "[courtier][peer][client]"
) {
    bool done = false;
    {
        GWatchWorldT<GReturnThrowsItem> world(
            GPeerClientOptions{.name = "client", .mode = BIN, .prefetch_depth = 1}
        );
        auto batch = world.submit(2); // both fail; the policy fills their slots
        done = batch.wait_for(PATIENCE) == std::future_status::ready;
        if(not done) {
            world.shell().stopServer();
        }
        batch.get();
        CHECK(world.shell().requeuedCount() == 0); // failed, not handed out again
    }
    CHECK(done);
}

/******************************************************************************/
// --- a result is sent in the buffer it was encoded in -------------------------------------------
// A client encodes a RESULT on a compute thread and hands the bytes to its io thread, which sends
// them as a shared message. The message is the buffer the encoder filled: no copy is made on the
// io thread. The allocation hook of this executable lets a test see which buffers threads that
// evaluate items allocated and still hold.

namespace {
/// Whether this thread evaluates items (set by the item processor of the test below)
bool &evaluatesItems() {
    thread_local bool evaluates = false;
    return evaluates;
}

/**
 * The buffers of at least MIN_SIZE bytes that threads evaluating items allocated and have not
 * freed yet, while armed. Plain storage under a mutex: nothing here allocates.
 */
class GEvaluatorBuffers final : public Gem::Weft::Testing::GAllocationObserver {
public:
    static constexpr std::size_t MIN_SIZE = 64; ///< Smaller allocations are not recorded

    /**
     * @brief Records @p p, if armed and allocated by an evaluating thread @param size Its size
     *
     * @p p is not a pointer to const although only its address is kept: gcc takes a pointer to
     * const as a read of the memory, which is fresh from malloc() here, and warns of it
     * (-Wmaybe-uninitialized).
     */
    void allocated(void *p, std::size_t size) noexcept override {
        if(size < MIN_SIZE || not evaluatesItems()) {
            return;
        }
        const std::scoped_lock lock(mutex_);
        for(auto &slot : slots_) {
            if(slot == nullptr) {
                slot = p;
                return;
            }
        }
        overflowed_ = true;
    }
    /** @brief Forgets @p p, if it was recorded */
    void released(void *p) noexcept override {
        const std::scoped_lock lock(mutex_);
        for(auto &slot : slots_) {
            if(slot == p) {
                slot = nullptr;
            }
        }
    }
    /** @brief @return Whether @p p is a buffer an evaluating thread allocated and still holds */
    [[nodiscard]] bool holds(const void *p) const {
        const std::scoped_lock lock(mutex_);
        return std::ranges::find(slots_, p) != slots_.end();
    }
    /** @brief @return Whether more buffers were live than recorded */
    [[nodiscard]] bool overflowed() const {
        const std::scoped_lock lock(mutex_);
        return overflowed_;
    }
    /** @brief Starts (true) or stops recording @param on Which */
    void arm(bool on) noexcept {
        Gem::Weft::Testing::setAllocationObserver(on ? this : nullptr);
    }

private:
    mutable std::mutex mutex_;
    std::array<const void *, 4096> slots_{};
    bool overflowed_ = false;
};

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the allocation functions record here
constinit GEvaluatorBuffers evaluator_buffers{};
} // namespace

namespace {
/** @brief What a client end sent as RESULTs: how many, and how many were the encoder's buffer */
struct SentResults {
    std::atomic<std::size_t> n{0};                 ///< RESULTs sent
    std::atomic<std::size_t> in_encoder_buffer{0}; ///< ... of which in a buffer an evaluator made
};

/**
 * A client end that checks each RESULT it is handed before it forwards it. A role refers to its end
 * weakly (GPeerI.hpp, rule 4): like GCountingPeer, it is owned by the handlers it installs on the end
 * it wraps, and refers to that end weakly.
 */
class GResultCheckingPeer final
  : public GPeerI
  , public std::enable_shared_from_this<GResultCheckingPeer> {
public:
    /** @brief @param inner The end it wraps @param sent Where it reports */
    GResultCheckingPeer(const std::shared_ptr<GPeerI> &inner, std::shared_ptr<SentResults> sent)
      : inner_(inner)
      , executor_(inner->executor())
      , sent_(std::move(sent)) { /* nothing */
    }
    /** @brief Installs @p handlers on the wrapped end, which then owns this end too */
    void start(GPeerHandlers handlers) override {
        const auto inner = inner_.lock();
        if(not inner) {
            return;
        }
        inner->start(
            GPeerHandlers{
                .on_open = std::move(handlers.on_open),
                .on_message = [self = this->shared_from_this(),
                               on_message = std::move(handlers.on_message)](
                                  std::string &&message
                              ) mutable { on_message(std::move(message)); },
                .on_closed = std::move(handlers.on_closed),
            }
        );
    }
    /** @brief Checks a RESULT and forwards @param message The message */
    void send(Gem::Courtier::Consumers::GMessage message) override {
        if(message && kindOf(*message) == GFrameKind::RESULT) {
            sent_->n.fetch_add(1);
            if(message->size() >= GEvaluatorBuffers::MIN_SIZE &&
               evaluator_buffers.holds(message->data())) {
                sent_->in_encoder_buffer.fetch_add(1);
            }
        }
        if(const auto inner = inner_.lock()) {
            inner->send(std::move(message));
        }
    }
    /** @brief Forwards @param how See GPeerI */
    void close(GPeerClose how) override {
        if(const auto inner = inner_.lock()) {
            inner->close(how);
        }
    }
    /** @brief Forwards */
    void abort() override {
        if(const auto inner = inner_.lock()) {
            inner->abort();
        }
    }
    /** @brief @return The wrapped end's executor, kept (see GCountingPeer) */
    [[nodiscard]] boost::asio::any_io_executor executor() override {
        return executor_;
    }
    /** @brief @return The wrapped end's limit */
    [[nodiscard]] std::size_t maxMessageBytes() const override {
        const auto inner = inner_.lock();
        return inner ? inner->maxMessageBytes() : GPeerI::maxMessageBytes();
    }
    /** @brief Forwards @param interval See GPeerI */
    void setKeepAlive(std::chrono::milliseconds interval) override {
        if(const auto inner = inner_.lock()) {
            inner->setKeepAlive(interval);
        }
    }

private:
    std::weak_ptr<GPeerI> inner_;           ///< The wrapped end
    boost::asio::any_io_executor executor_; ///< The wrapped end's executor, kept
    std::shared_ptr<SentResults> sent_;     ///< Where it reports
};

/** @brief An in-process connector whose client ends are ResultCheckingPeers */
class GResultCheckingConnector final : public Gem::Courtier::Consumers::GConnectorI {
public:
    /** @brief @param route Where the server is @param sent Where the ends report */
    GResultCheckingConnector(
        std::shared_ptr<GInProcessRoute> route,
        std::shared_ptr<SentResults> sent
    )
      : inner_(std::move(route), true)
      , sent_(std::move(sent)) { /* nothing */
    }
    /**
     * @brief Connects as the in-process connector does, and wraps the end
     * @param executor See GConnectorI @param done See GConnectorI
     */
    void connect(boost::asio::any_io_executor executor, done_type done) override {
        inner_.connect(
            std::move(executor),
            [sent = sent_, done = std::move(done)](
                const std::shared_ptr<GPeerI> &peer,
                std::string_view why
            ) mutable {
                if(not peer) {
                    done(nullptr, why);
                    return;
                }
                // The client holds its end weakly: the in-process end keeps this one, from start()
                const auto checking = std::make_shared<GResultCheckingPeer>(peer, sent);
                done(checking, why);
            }
        );
    }
    /** @brief Forwards */
    void cancel() override {
        inner_.cancel();
    }
    /** @brief @return What the in-process connector answers */
    [[nodiscard]] bool reconnectable() const override {
        return inner_.reconnectable();
    }

private:
    GInProcessConnector inner_;         ///< Makes the ends
    std::shared_ptr<SentResults> sent_; ///< Where the ends report
};
} // namespace

TEST_CASE(
    "GPeerClientT: a result is sent in the buffer it was encoded in",
    "[courtier][peer][client]"
) {
    // The io thread's handler that sends an encoded RESULT is mutable, so its captured bytes are
    // not const and makeMessage() does not copy the whole message once more.
    constexpr std::uint32_t LIMIT = 4;
    const auto sent = std::make_shared<SentResults>();
    const auto evaluations = std::make_shared<Evaluations>();
    evaluator_buffers.arm(true);
    {
        // Disarmed also when a check below fails half-way, so that no later case is observed
        const Gem::Common::GScopeExitT disarm([] { evaluator_buffers.arm(false); });
        GWorld world;
        const auto client = world.client(
            std::make_unique<GResultCheckingConnector>(world.sharedRoute(), sent),
            GPeerClientOptions{.name = "checked client", .mode = BIN, .prefetch_depth = 1},
            evaluations,
            0ms,
            [](client_type &c) {
                c.setProcessMax(LIMIT);
                c.setItemProcessor([](GFaultyContainer &item) {
                    evaluatesItems() = true; // the RESULT is encoded on this thread next
                    item.markAsProcessedWith({true});
                });
            }
        );
        auto items = makeBatch(LIMIT);
        REQUIRE(world.runBatch(items));
        REQUIRE(eventually([&] { return world.clientsDone(); }));
    }
    CHECK_FALSE(evaluator_buffers.overflowed());
    CHECK(sent->n.load() == LIMIT);
    CHECK(sent->in_encoder_buffer.load() == sent->n.load());
}
/******************************************************************************/
// A client whose connector cannot try again (a transport whose server cannot come back) ends at
// the first connection it does not get, as a terminal error: waiting would be for ever. A client
// that may try again but has run out of its time limit ends while it waits between attempts,
// without one: the limit is the user's, not a failure.

TEST_CASE(
    "GPeerClientT: a client that cannot try again ends at its first failed attempt",
    "[courtier][peer][client]"
) {
    const auto evaluations = std::make_shared<Evaluations>();
    GWorld world;
    world.route().clear(); // connects are refused
    const auto client = world.client(
        std::make_unique<GInProcessConnector>(world.sharedRoute(), false),
        GPeerClientOptions{.name = "one-shot client", .mode = BIN},
        evaluations,
        1ms,
        AS_IS
    );
    REQUIRE(eventually([&] { return world.clientsDone(); }));
    CHECK(client->terminalErrorFlagged());
    CHECK(client->connections() == 0);
    CHECK(world.route().nRefused() == 1);
}

TEST_CASE(
    "GPeerClientT: a time limit ends a client that waits between attempts",
    "[courtier][peer][client]"
) {
    const auto evaluations = std::make_shared<Evaluations>();
    GWorld world;
    world.route().clear(); // connects are refused
    const auto client = world.client(
        GPeerClientOptions{.name = "timed client", .mode = BIN},
        evaluations,
        1ms,
        nullptr,
        [](client_type &c) { c.setMaxTime(std::chrono::milliseconds(300)); }
    );
    REQUIRE(eventually([&] { return world.clientsDone(); }));
    CHECK_FALSE(client->terminalErrorFlagged());
    CHECK(client->connections() == 0);
    CHECK(world.route().nRefused() >= 1);
}

/******************************************************************************/
/**
 * An idle client still holds its last RESULT when its connection is lost (no WORK followed it);
 * it sends it once more on the next connection, marked so in its head, and the server counts it
 * as a duplicate of a result it has: its batch has closed. Guards against a "lost" late return
 * counted, and warned about, for every idle client that reconnects.
 */
TEST_CASE(
    "GPeerClientT: a result sent once more after a loss is a duplicate at the server",
    "[courtier][peer][client]"
) {
    const auto evaluations = std::make_shared<Evaluations>();
    const auto watch = std::make_shared<GInProcessPeerWatch>();
    GWorld world;
    const auto client = world.client(
        GPeerClientOptions{.name = "idle client", .mode = BIN},
        evaluations,
        0ms,
        watch,
        AS_IS
    );
    auto items = makeBatch(1);
    REQUIRE(world.runBatch(items));
    REQUIRE(eventually([&] { return world.shell().parkedCount() == 1; })); // its next PULL waits
    watch->last()->sever();
    REQUIRE(eventually([&] { return client->resultsResent() == 1; }));
    REQUIRE(eventually([&] { return world.shell().lateDuplicateCount() == 1; }));
    CHECK(world.shell().lateReturnDroppedCount() == 0);
}
