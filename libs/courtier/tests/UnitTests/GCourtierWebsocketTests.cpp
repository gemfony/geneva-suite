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
 * Tests of the websocket consumer over loopback sockets: a GWebsocketConsumerT server and
 * GWebsocketClientT clients in threads of this process. A red means a batch that a real server and
 * its clients cannot complete, an item evaluated twice, or a bound that a batch did not keep.
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "common/GEnumerate.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/GWireCodec.hpp"
#include "courtier/consumers/GWebsocketConsumerT.hpp"
#include "courtier/transport/GWebsocketTransportT.hpp" // the (reused) client

#include "GTcpRelay.hpp"

using Gem::Courtier::FaultMode;
using Gem::Courtier::GFaultyContainer;
using Gem::Courtier::makeBatch;
namespace Courtier = Gem::Courtier;
namespace Consumers = Gem::Courtier::Consumers;

namespace {

using item_ptr = std::unique_ptr<GFaultyContainer>;
// The wire codec exercised over the real socket: the GArchive flat-binary format (the networked
// default). This carries a GEM-encoded work item end-to-end through the websocket consumer/session path.
constexpr auto BIN = Gem::Common::SerializationMode::BINARY;

/// How long a batch may take over loopback sockets before the case gives it up
constexpr auto BATCH_BOUND = std::chrono::seconds(60);

/**
 * @brief Submits @p items to @p consumer on a thread of its own and waits for them, at most
 * BATCH_BOUND: a batch that does not come back (an item lost on the wire) is released by the
 * server's stop, so that the case fails instead of hanging
 * @param outcome Receives the outcome of the batch, if not null
 * @return Whether the batch came back in time
 */
bool submitBounded(
    Courtier::GWebsocketConsumerT<GFaultyContainer> &consumer,
    std::vector<item_ptr> &items,
    const Courtier::GSubmissionPolicy &policy,
    Courtier::GBatchOutcome *outcome = nullptr
) {
    auto batch = std::async(std::launch::async, [&consumer, &items, &policy, outcome] {
        Courtier::GBatchOutcome result =
            consumer.processBatch(std::span<item_ptr>(items.data(), items.size()), policy);
        if(outcome != nullptr) {
            *outcome = std::move(result);
        }
    });
    const bool done = batch.wait_for(BATCH_BOUND) == std::future_status::ready;
    if(not done) {
        consumer.stopServer();
    }
    batch.get();
    return done;
}

/**
 * @brief Runs @p items through a websocket server and @p n_clients clients over loopback sockets.
 * Given @p evaluations (one counter per item number), every client counts there each evaluation it
 * runs, by the item's stored number, and then evaluates the item as it would without.
 * @return The outcome of the batch
 */
Courtier::GBatchOutcome runOverSockets(
    std::vector<item_ptr> &items,
    const Courtier::GSubmissionPolicy &policy,
    std::size_t n_clients = 1,
    std::size_t prefetch_depth = 1,
    std::vector<std::atomic<int>> *evaluations = nullptr
) {
    Courtier::GBatchOutcome outcome;
    Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = BIN,
        .n_threads = 2,
        .client_prefetch_depth = prefetch_depth,
    };
    const auto consumer = std::make_shared<Courtier::GWebsocketConsumerT<GFaultyContainer>>(config);
    consumer->startServer();
    config.port = consumer->port(); // the server chose a free port; its clients are told

    std::vector<std::shared_ptr<Consumers::GWebsocketClientT<GFaultyContainer>>> clients;
    std::vector<std::jthread> client_threads;
    std::atomic<bool> any_threw{false};
    for(std::size_t c = 0; c < n_clients; ++c) {
        const auto client =
            std::make_shared<Consumers::GWebsocketClientT<GFaultyContainer>>(config);
        if(evaluations != nullptr) {
            client->setItemProcessor([evaluations](GFaultyContainer &item) {
                evaluations->at(item.get_stored_number()).fetch_add(1);
                static_cast<void>(item.process());
            });
        }
        clients.push_back(client);
        client_threads.emplace_back([client, &any_threw] {
            try {
                client->run();
            }
            catch(...) {
                any_threw.store(true);
            }
        });
    }

    CHECK(submitBounded(*consumer, items, policy, &outcome));

    for(const auto &client : clients) {
        client->flagCloseRequested();
    }
    for(auto &t : client_threads) {
        if(t.joinable()) {
            t.join();
        }
    }
    consumer->stopServer();

    CHECK_FALSE(any_threw.load());
    return outcome;
}

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE(
    "courtier(websocket): a clean batch is fully evaluated over real sockets",
    "[courtier][websocket][net]"
) {
    auto items = makeBatch(120);
    runOverSockets(items, Courtier::GSubmissionPolicy::allValues());
    CHECK(items.size() == 120);
    CHECK(countProcessed(items) == 120);
}

TEST_CASE("courtier(websocket): several clients share the batch", "[courtier][websocket][net]") {
    auto items = makeBatch(200);
    runOverSockets(items, Courtier::GSubmissionPolicy::allValues(), /*n_clients=*/4);
    CHECK(countProcessed(items) == 200);
}

TEST_CASE(
    "courtier(websocket): throwing items are reported as failed",
    "[courtier][websocket][net]"
) {
    auto items = makeBatch(60, 0, {3, 11, 27, 48}, FaultMode::THROW_PROCESSING);
    const auto outcome =
        runOverSockets(items, Courtier::GSubmissionPolicy::population(), /*n_clients=*/2);
    CHECK(items.size() == 60);
    CHECK(countProcessed(items) == 56);
    CHECK(outcome.count(Courtier::SlotState::ERROR_REPORTED) == 4);
    CHECK(outcome.slots[27].state == Courtier::SlotState::ERROR_REPORTED);
}

TEST_CASE(
    "courtier(websocket): prefetching clients evaluate the whole batch",
    "[courtier][websocket][net]"
) {
    // Each client holds several items in flight at once (overlapping fetch/compute/return); every slot
    // must still come back, and every item is evaluated exactly once: a re-send under prefetch would
    // also leave every slot processed. Fewer clients than the prefetch depth, so the depth genuinely
    // multiplexes work onto each connection.
    constexpr std::size_t N = 200;
    auto items = makeBatch(N);
    std::vector<std::atomic<int>> evaluations(N);
    runOverSockets(
        items,
        Courtier::GSubmissionPolicy::allValues(),
        /*n_clients=*/2,
        /*prefetch_depth=*/8,
        &evaluations
    );
    CHECK(items.size() == N);
    CHECK(countProcessed(items) == N);
    for(const auto &[i, n] : Gem::Common::enumerate(evaluations)) {
        INFO("item " << i);
        CHECK(n.load() == 1);
    }
}

TEST_CASE(
    "courtier(websocket): prefetch + throwing items are reported as failed",
    "[courtier][websocket][net]"
) {
    // Combine prefetch with faulty items: the multi-item CheckoutLease and the round loop must
    // cooperate so failed slots are reported and every other slot comes back evaluated.
    auto items = makeBatch(120, 0, {5, 17, 39, 64, 88, 103}, FaultMode::THROW_PROCESSING);
    const auto outcome = runOverSockets(
        items,
        Courtier::GSubmissionPolicy::population(),
        /*n_clients=*/3,
        /*prefetch_depth=*/4
    );
    CHECK(items.size() == 120);
    CHECK(countProcessed(items) == 114);
    CHECK(outcome.count(Courtier::SlotState::ERROR_REPORTED) == 6);
}

/******************************************************************************/
// A client holds n items and evaluates m of them at a time; m is 1 unless it is set. A client of
// a default configuration with a depth of 3 therefore never evaluates two items at once; with
// m = 2 it evaluates two at once, never three.

namespace {

/** @brief How many evaluations ran at once, at most */
struct AtOnce {
    std::mutex mutex;
    std::size_t now = 0;
    std::size_t most = 0;
};

/**
 * @brief Runs a batch through one websocket client of @p config whose evaluations take a while,
 * and counts how many ran at once @param config The family's configuration (depth and m)
 * @return The largest number of evaluations at once
 */
std::size_t mostAtOnce(Courtier::GWebsocketConsumerConfig config) {
    constexpr std::size_t ITEMS = 18;
    const auto consumer = std::make_shared<Courtier::GWebsocketConsumerT<GFaultyContainer>>(config);
    consumer->startServer();
    config.port = consumer->port();
    const auto at_once = std::make_shared<AtOnce>();
    const auto client = std::make_shared<Consumers::GWebsocketClientT<GFaultyContainer>>(config);
    client->setItemProcessor([at_once](GFaultyContainer &item) {
        {
            const std::scoped_lock lock(at_once->mutex);
            at_once->most = std::max(at_once->most, ++at_once->now);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        {
            const std::scoped_lock lock(at_once->mutex);
            --at_once->now;
        }
        item.markAsProcessedWith({true});
    });
    std::jthread runner([client] { client->run(); });
    auto items = makeBatch(ITEMS);
    CHECK(submitBounded(*consumer, items, Courtier::GSubmissionPolicy::allValues()));
    client->flagCloseRequested();
    runner.join();
    consumer->stopServer();
    CHECK(countProcessed(items) == ITEMS);
    const std::scoped_lock lock(at_once->mutex);
    return at_once->most;
}

} /* anonymous namespace */

TEST_CASE(
    "courtier(websocket): a client evaluates one item at a time unless told otherwise",
    "[courtier][websocket][net]"
) {
    const Courtier::GWebsocketConsumerConfig defaults;
    CHECK(defaults.client_parallel_evaluations == 1);
    Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = BIN,
        .n_threads = 2,
        .client_prefetch_depth = 3,
    };
    CHECK(mostAtOnce(config) == 1);

    config.client_parallel_evaluations = 2;
    CHECK(mostAtOnce(config) == 2);
}

/******************************************************************************/

// The items are checked one by one; the complexity counted is that of Catch2's macros.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
TEST_CASE(
    "courtier(websocket): only the items that are due are sent to a client",
    "[courtier][websocket][net][due]"
) {
    // Guards against a processed item of a submitted range being sent over the wire again.
    constexpr std::size_t ITEMS = 8;
    Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = BIN,
        .n_threads = 2,
    };
    auto consumer = std::make_shared<Courtier::GWebsocketConsumerT<GFaultyContainer>>(config);
    consumer->startServer();
    config.port = consumer->port();

    // The client counts every item it is sent, by the item's number
    const auto received = std::make_shared<std::vector<std::size_t>>(ITEMS, 0);
    const auto received_mutex = std::make_shared<std::mutex>();
    const auto client = std::make_shared<Consumers::GWebsocketClientT<GFaultyContainer>>(config);
    client->setItemProcessor([received, received_mutex](GFaultyContainer &item) {
        {
            const std::scoped_lock lock(*received_mutex);
            ++received->at(item.get_stored_number());
        }
        item.markAsProcessedWith({true});
    });
    std::jthread runner([client] { client->run(); });

    auto items = makeBatch(ITEMS);
    const auto submit = [&consumer, &items] {
        consumer->processBatch(
            std::span<item_ptr>(items.data(), items.size()),
            Courtier::GSubmissionPolicy::allValues()
        );
    };
    submit();
    items[2]->mark_as_due_for_processing();
    items[5]->mark_as_due_for_processing();
    submit();

    client->flagCloseRequested();
    runner.join();
    consumer->stopServer();

    CHECK(countProcessed(items) == ITEMS);
    const std::scoped_lock lock(*received_mutex);
    for(std::size_t i = 0; i < ITEMS; ++i) {
        CHECK(received->at(i) == ((i == 2 || i == 5) ? 2U : 1U));
    }
}

/******************************************************************************/

TEST_CASE(
    "courtier(websocket): a client whose server vanishes ends at its reconnect limit",
    "[courtier][websocket][net]"
) {
    // Every fatal client transport path (read/write error, decode failure, invalid command) tears
    // the connection down, so the 1-second halt-poll timer does not keep io_context::run() alive
    // forever -- the client terminates instead of hanging. A minimal one-shot server stands in for
    // a crashed server process: it
    // completes the websocket handshake, greets the client with HELLO (contact), reads its first
    // pull, closes its acceptor and hard-closes the TCP socket without a websocket close handshake. The
    // client connects again, is refused, and its run() must return BY ITSELF at its reconnect
    // limit (no flagCloseRequested from the outside).
    namespace Websocket = boost::beast::websocket;
    using boost::asio::ip::tcp;

    boost::asio::io_context server_ioc;
    tcp::acceptor acceptor(
        server_ioc,
        tcp::endpoint(boost::asio::ip::address_v4::loopback(), /*port=*/0)
    );
    const unsigned short port = acceptor.local_endpoint().port();

    std::jthread const server_thread([&acceptor] {
        boost::system::error_code ec;
        tcp::socket sock = acceptor.accept(ec);
        if(ec) {
            return;
        }
        Websocket::stream<tcp::socket> ws(std::move(sock));
        ws.accept(ec); // the server side of the websocket handshake
        if(ec) {
            return;
        }
        ws.binary(true);
        ws.write(
            boost::asio::buffer(
                Courtier::buildHello<GFaultyContainer>(BIN, std::chrono::milliseconds::zero())
            ),
            ec
        );
        boost::beast::flat_buffer buf;
        std::ignore = ws.read(buf, ec);   // the client's first PULL frame
        std::ignore = acceptor.close(ec); // the server process is gone: connects are refused
        // No close frame: slam the TCP connection shut like a killed server process.
        std::ignore = ws.next_layer().close(ec);
    });

    const auto client = std::make_shared<Consumers::GWebsocketClientT<GFaultyContainer>>(
        Courtier::GWebsocketConsumerConfig{
            .ip = "127.0.0.1",
            .port = port,
            .serialization_mode = BIN,
            .client_reconnect_limit = {std::chrono::seconds(2)}
        }
    );
    std::atomic<bool> returned{false};
    std::jthread const client_thread([client, &returned] {
        try {
            client->run();
        }
        catch(...) { // NOLINT(bugprone-empty-catch) -- a throw still counts as returning
        }
        returned.store(true);
    });

    // The client must come back on its own within a generous bound.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while(not returned.load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(returned.load());
    CHECK(client->losses() == 1);
    CHECK(client->terminalErrorFlagged()); // the limit, not a halt from outside

    if(not returned.load()) {
        // Rescue a hung client so the jthread can join and the test
        // FAILS instead of deadlocking the suite.
        client->flagCloseRequested();
    }
}

/******************************************************************************/
// A TCP connection whose websocket handshake has not completed is a session of the server, but not
// a connected client (connectedClients(), what a benchmark waits for): only a client that has
// spoken is.
TEST_CASE(
    "courtier(websocket): a connection without a handshake is not a connected client",
    "[courtier][websocket][net]"
) {
    using boost::asio::ip::tcp;
    Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = BIN,
        .n_threads = 2
    };
    auto consumer = std::make_shared<Courtier::GWebsocketConsumerT<GFaultyContainer>>(config);
    consumer->startServer();
    config.port = consumer->port();

    boost::asio::io_context own;
    tcp::socket raw(own);
    raw.connect({boost::asio::ip::address_v4::loopback(), config.port});
    const auto patience = std::chrono::seconds(10);
    const auto until = [&](auto condition) {
        const auto deadline = std::chrono::steady_clock::now() + patience;
        while(not condition() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return condition();
    };
    REQUIRE(until([&] { return consumer->nActiveSessions() == 1; }));
    CHECK(consumer->connectedClients() == std::optional<std::size_t>{0});

    const auto client = std::make_shared<Consumers::GWebsocketClientT<GFaultyContainer>>(config);
    std::jthread client_thread([client] { client->run(); });
    REQUIRE(until([&] { return consumer->connectedClients() == 1U; }));
    CHECK(consumer->nActiveSessions() == 2);

    client->flagCloseRequested();
    client_thread.join();
    boost::system::error_code ignored;
    std::ignore = raw.close(ignored);
    consumer->stopServer();
}

/******************************************************************************/
// A client for which there is no work is not sent away to ask again after a pause: its session is
// parked with the consumer and answers as soon as there is an item. So an idle client causes no
// traffic, and no pause adds to an iteration.
//
// Checked without timing: after an idle phase every client is parked; a batch is evaluated
// completely; afterwards every client is parked again. With a prefetch depth above one a session owes several answers but is
// parked once.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one linear scenario, run for two prefetch depths
TEST_CASE(
    "courtier(websocket): idle clients are parked and not sent away",
    "[courtier][websocket][net][park]"
) {
    constexpr std::size_t CLIENTS = 4;
    constexpr std::size_t ITEMS = 40;

    for(const std::size_t prefetch_depth : {std::size_t{1}, std::size_t{3}}) {
        Courtier::GWebsocketConsumerConfig config{
            .ip = "127.0.0.1",
            .serialization_mode = BIN,
            .n_threads = 2,
            .client_prefetch_depth = prefetch_depth,
        };
        auto consumer = std::make_shared<Courtier::GWebsocketConsumerT<GFaultyContainer>>(config);
        consumer->startServer();
        config.port = consumer->port(); // the server chose a free port; its clients are told

        std::vector<std::shared_ptr<Consumers::GWebsocketClientT<GFaultyContainer>>> clients;
        std::vector<std::jthread> client_threads;
        for(std::size_t c = 0; c < CLIENTS; ++c) {
            clients.push_back(
                std::make_shared<Consumers::GWebsocketClientT<GFaultyContainer>>(config)
            );
            client_threads.emplace_back([client = clients.back()] { client->run(); });
        }

        const auto all_parked = [&consumer] {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while(consumer->parkedCount() != CLIENTS &&
                  std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return consumer->parkedCount() == CLIENTS;
        };

        CHECK(all_parked());
        CHECK(consumer->emptyCheckoutCount() == 0);

        // On a thread of its own and with a limit: if the parked sessions were not woken, the
        // batch would wait forever, and the test is to fail, not to hang.
        auto items = makeBatch(ITEMS);
        const auto batch = std::async(std::launch::async, [&] {
            consumer->processBatch(
                std::span<item_ptr>(items.data(), items.size()),
                Courtier::GSubmissionPolicy::allValues()
            );
        });
        if(batch.wait_for(std::chrono::seconds(15)) != std::future_status::ready) {
            consumer->stopServer(); // releases the waiting batch
            batch.wait();
            for(const auto &client : clients) {
                client->flagCloseRequested();
            }
            FAIL("the batch was not served");
        }
        CHECK(countProcessed(items) == ITEMS);

        CHECK(all_parked()); // each client's last result was a request for more
        CHECK(consumer->emptyCheckoutCount() == 0);

        for(const auto &client : clients) {
            client->flagCloseRequested();
        }
        client_threads.clear(); // joins

        // The clients are gone while their sessions were parked. The list of parked callers must
        // not keep a session alive: each one ends with its connection.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while(consumer->nActiveSessions() != 0 && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(consumer->nActiveSessions() == 0);

        // Their entries are still in the list of parked callers, ahead of the client that comes
        // now. One item means one wake-up, and it must not be spent on a session that has ended.
        CHECK(consumer->parkedCount() == CLIENTS);
        const auto late_client =
            std::make_shared<Consumers::GWebsocketClientT<GFaultyContainer>>(config);
        std::jthread late_thread([late_client] { late_client->run(); });
        const auto late_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while(consumer->parkedCount() != CLIENTS + 1 &&
              std::chrono::steady_clock::now() < late_deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        REQUIRE(consumer->parkedCount() == CLIENTS + 1);

        auto one_item = makeBatch(1);
        const auto one_batch = std::async(std::launch::async, [&] {
            consumer->processBatch(
                std::span<item_ptr>(one_item.data(), one_item.size()),
                Courtier::GSubmissionPolicy::allValues()
            );
        });
        if(one_batch.wait_for(std::chrono::seconds(15)) != std::future_status::ready) {
            consumer->stopServer(); // releases the waiting batch
            one_batch.wait();
            late_client->flagCloseRequested();
            FAIL("the wake-up for the item did not reach the client that is there");
        }
        CHECK(countProcessed(one_item) == 1);

        // The late client ends before the server stops: a server that stops first leaves the
        // client's close unanswered, and the client waits for its idle limit (30 s by default).
        late_client->flagCloseRequested();
        late_thread.join();
        consumer->stopServer();
    }
}

/******************************************************************************/
// Connecting over sockets: a halt during a handshake the server never answers ends the client at
// once; a client started while nothing accepts connects once something does.

TEST_CASE(
    "courtier(websocket): a halt during an unanswered handshake ends the client at once",
    "[courtier][websocket][net]"
) {
    using boost::asio::ip::tcp;
    // The kernel completes the TCP connect (the backlog); nobody ever answers the handshake.
    boost::asio::io_context server_ioc;
    const tcp::acceptor acceptor(
        server_ioc,
        tcp::endpoint(boost::asio::ip::address_v4::loopback(), /*port=*/0)
    );
    const auto client = std::make_shared<Consumers::GWebsocketClientT<GFaultyContainer>>(
        Courtier::GWebsocketConsumerConfig{
            .ip = "127.0.0.1",
            .port = acceptor.local_endpoint().port(),
            .serialization_mode = BIN
        }
    );
    std::atomic<bool> returned{false};
    std::jthread const client_thread([client, &returned] {
        client->run();
        returned.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const auto asked = std::chrono::steady_clock::now();
    client->flagCloseRequested();
    const auto deadline = asked + std::chrono::seconds(40); // beyond the handshake limit (30 s)
    while(not returned.load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto took = std::chrono::steady_clock::now() - asked;
    REQUIRE(returned.load());
    CHECK(took < std::chrono::seconds(3));
}

TEST_CASE(
    "courtier(websocket): a client started while nothing accepts connects later",
    "[courtier][websocket][net]"
) {
    Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = BIN,
        .n_threads = 2
    };
    auto consumer = std::make_shared<Courtier::GWebsocketConsumerT<GFaultyContainer>>(config);
    consumer->startServer();
    Gem::Courtier::Tests::GTcpRelay relay(consumer->port());
    relay.setAccepting(false);
    config.port = relay.port();

    const auto client = std::make_shared<Consumers::GWebsocketClientT<GFaultyContainer>>(config);
    std::atomic<bool> returned{false};
    std::jthread client_thread([client, &returned] {
        client->run();
        returned.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(1500)); // refused meanwhile
    CHECK_FALSE(returned.load());
    CHECK(relay.nConnections() == 0);

    relay.setAccepting(true);
    auto items = makeBatch(5);
    auto batch = std::async(std::launch::async, [&] {
        consumer->processBatch(
            std::span<item_ptr>(items.data(), items.size()),
            Courtier::GSubmissionPolicy::allValues()
        );
    });
    const bool done = batch.wait_for(std::chrono::seconds(20)) == std::future_status::ready;
    if(not done) {
        consumer->stopServer();
    }
    batch.get();
    CHECK(done);
    CHECK(countProcessed(items) == 5);
    client->flagCloseRequested();
    client_thread.join();
}
