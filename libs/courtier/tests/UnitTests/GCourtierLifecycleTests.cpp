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
 * Tests of the lifetime of the websocket server: a consumer is destroyed when
 * its last reference is dropped, whether or not stopServer() was called first, and destroying it
 * frees the listening port and ends its clients. A client given an item processor processes every
 * item through it and keeps running when it throws.
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <boost/asio.hpp>

#include "GDemoProcessingContainers.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/consumers/GWebsocketConsumerT.hpp"
#include "courtier/transport/GWebsocketTransportT.hpp"

using Gem::Courtier::FaultMode;
using Gem::Courtier::GBaseClientT;
using Gem::Courtier::GBatchOutcome;
using Gem::Courtier::GFaultyContainer;
using Gem::Courtier::GSubmissionPolicy;
using Gem::Courtier::SlotState;
using Gem::Courtier::Consumers::GWebsocketClientT;
using namespace std::chrono_literals;

namespace {

using WebsocketConsumer = Gem::Courtier::GWebsocketConsumerT<GFaultyContainer>;
using item_ptr = std::unique_ptr<GFaultyContainer>;

constexpr auto BIN = Gem::Common::SerializationMode::BINARY;

/** @brief Builds a started server on a port the system chooses. */
std::shared_ptr<WebsocketConsumer> startedServer() {
    auto consumer = std::make_shared<WebsocketConsumer>(
        Gem::Courtier::GWebsocketConsumerConfig{.serialization_mode = BIN, .n_threads = 2}
    );
    consumer->startServer();
    return consumer;
}

/** @brief Builds a client of the server on @p port. */
std::shared_ptr<GBaseClientT<GFaultyContainer>> matchingClient(unsigned short port) {
    return std::make_shared<GWebsocketClientT<GFaultyContainer>>(
        Gem::Courtier::GWebsocketConsumerConfig{
            .ip = "127.0.0.1",
            .port = port,
            .serialization_mode = BIN,
        }
    );
}

/** @brief Whether a TCP connection to @p port on this host is refused. */
bool connectIsRefused(unsigned short port) {
    boost::asio::io_context ctx;
    boost::asio::ip::tcp::socket socket(ctx);
    boost::system::error_code ec;
    std::ignore = socket.connect({boost::asio::ip::address_v4::loopback(), port}, ec);
    return static_cast<bool>(ec);
}

} /* anonymous namespace */

TEST_CASE(
    "courtier(lifecycle): dropping the last reference destroys the server and frees its port",
    "[courtier][lifecycle][net]"
) {
    auto consumer = startedServer();
    const unsigned short port = consumer->port();
    const std::weak_ptr<WebsocketConsumer> watch = consumer;

    // No stopServer(): the destructor has to do it. A pending accept that owned the consumer would
    // keep it alive here, with its io threads running and its port open.
    consumer.reset();

    CHECK(watch.expired());
    CHECK(connectIsRefused(port));
}

// The server listens on the address of its configuration: on 127.0.0.1 it is reached there, and an
// address that is no IP address stops its start with a message that names it. (Which addresses
// reach a listener: GCourtierWebsocketTransportTests.)
TEST_CASE(
    "courtier(lifecycle): the server listens on the address of its configuration",
    "[courtier][lifecycle][net]"
) {
    WebsocketConsumer local(
        Gem::Courtier::GWebsocketConsumerConfig{
            .listen_address = "127.0.0.1",
            .serialization_mode = BIN,
            .n_threads = 2
        }
    );
    local.startServer();
    CHECK_FALSE(connectIsRefused(local.port()));
    local.stopServer();

    WebsocketConsumer named(
        Gem::Courtier::GWebsocketConsumerConfig{
            .listen_address = "localhost",
            .serialization_mode = BIN,
            .n_threads = 2
        }
    );
    std::string message;
    try {
        named.startServer();
    }
    catch(const std::exception &e) {
        message = e.what();
    }
    CHECK(message.contains("\"localhost\""));
}

TEST_CASE(
    "courtier(lifecycle): stopServer() may be called more than once and the server is still "
    "destroyed",
    "[courtier][lifecycle][net]"
) {
    auto consumer = startedServer();
    const unsigned short port = consumer->port();
    const std::weak_ptr<WebsocketConsumer> watch = consumer;

    consumer->stopServer();
    CHECK(connectIsRefused(port)); // the port is free as soon as stopServer() has returned
    consumer->stopServer();

    consumer.reset();
    CHECK(watch.expired());
}

TEST_CASE(
    "courtier(lifecycle): the clients of a destroyed server terminate on their own",
    "[courtier][lifecycle][net]"
) {
    constexpr std::size_t N_CLIENTS = 2;
    constexpr std::size_t N_ITEMS = 16;

    auto consumer = startedServer();
    const std::weak_ptr<WebsocketConsumer> watch = consumer;

    std::vector<std::shared_ptr<GBaseClientT<GFaultyContainer>>> clients;
    std::atomic<std::size_t> returned{0};
    std::atomic<bool> any_threw{false};
    std::vector<std::jthread> client_threads;
    for(std::size_t c = 0; c < N_CLIENTS; ++c) {
        clients.push_back(matchingClient(consumer->port()));
        client_threads.emplace_back([client = clients.back(), &returned, &any_threw] {
            try {
                client->run();
            }
            catch(...) {
                any_threw.store(true);
            }
            returned.fetch_add(1);
        });
    }

    // A batch that the clients evaluate: afterwards they are connected and idle.
    std::vector<item_ptr> items;
    items.reserve(N_ITEMS);
    for(std::size_t i = 0; i < N_ITEMS; ++i) {
        items.push_back(std::make_unique<GFaultyContainer>(i, FaultMode::NONE));
    }
    consumer->processBatch(
        std::span<item_ptr>(items.data(), items.size()),
        GSubmissionPolicy::allValues()
    );

    consumer.reset(); // the server goes away without a word to its clients
    CHECK(watch.expired());

    // The clients notice (a closed connection, or a refused one) and return without being told --
    // and promptly: a timer left armed on a client's io context would hold it back for seconds.
    const auto give_up_at = std::chrono::steady_clock::now() + 5s;
    while(returned.load() < N_CLIENTS && std::chrono::steady_clock::now() < give_up_at) {
        std::this_thread::sleep_for(20ms);
    }
    CHECK(returned.load() == N_CLIENTS);
    CHECK_FALSE(any_threw.load());

    for(const auto &client : clients) {
        client->flagCloseRequested(); // ends a client that is still running, so the test can finish
    }
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- three batches, then the shutdown
TEST_CASE(
    "courtier(lifecycle): a client processes its items through its item processor",
    "[courtier][lifecycle][net]"
) {
    constexpr std::size_t N_CLIENTS = 2;
    constexpr std::size_t N_ITEMS = 32;
    constexpr std::size_t FAILING_FROM = 1000; // the processor throws for items numbered from here

    auto consumer = startedServer();

    // GFaultyContainer's own process_() stores the result true; the processor stores false. A
    // socket client may call it from several compute threads at once: the counter is atomic.
    std::atomic<std::size_t> calls{0};
    std::vector<std::shared_ptr<GBaseClientT<GFaultyContainer>>> clients;
    std::atomic<std::size_t> returned{0};
    std::atomic<bool> any_threw{false};
    std::vector<std::jthread> client_threads;
    for(std::size_t c = 0; c < N_CLIENTS; ++c) {
        clients.push_back(matchingClient(consumer->port()));
        clients.back()->setItemProcessor([&calls](GFaultyContainer &item) {
            calls.fetch_add(1);
            if(item.get_stored_number() >= FAILING_FROM) {
                throw std::runtime_error("injected by the test's item processor");
            }
            item.markAsProcessedWith({false});
        });
        client_threads.emplace_back([client = clients.back(), &returned, &any_threw] {
            try {
                client->run();
            }
            catch(...) {
                any_threw.store(true);
            }
            returned.fetch_add(1);
        });
    }

    const auto batch = [](bool with_failures) {
        std::vector<item_ptr> items;
        items.reserve(N_ITEMS);
        for(std::size_t i = 0; i < N_ITEMS; ++i) {
            const bool fails = with_failures && i % 4 == 0;
            items.push_back(
                std::make_unique<GFaultyContainer>(fails ? FAILING_FROM + i : i, FaultMode::NONE)
            );
        }
        return items;
    };
    const auto all_marked = [](const std::vector<item_ptr> &items) {
        return std::ranges::all_of(items, [](const item_ptr &item) {
            return item && item->is_processed() && not item->storedResult();
        });
    };

    // 1. Every item goes through a processor.
    auto first = batch(false);
    consumer->processBatch(
        std::span<item_ptr>(first.data(), first.size()),
        GSubmissionPolicy::allValues()
    );
    CHECK(all_marked(first));
    CHECK(calls.load() == N_ITEMS);

    // 2. A processor that throws leaves its item flagged, and the batch reports it.
    auto second = batch(true);
    const GBatchOutcome outcome = consumer->processBatch(
        std::span<item_ptr>(second.data(), second.size()),
        GSubmissionPolicy::population()
    );
    for(std::size_t i = 0; i < N_ITEMS; ++i) {
        INFO("slot " << i);
        const bool fails = i % 4 == 0;
        CHECK(outcome.slots[i].state == (fails ? SlotState::ERROR_REPORTED : SlotState::EVALUATED));
        CHECK(second[i]->has_errors() == fails);
    }
    CHECK(calls.load() == 2 * N_ITEMS);

    // 3. Both clients kept running after their processors threw.
    auto third = batch(false);
    consumer->processBatch(
        std::span<item_ptr>(third.data(), third.size()),
        GSubmissionPolicy::allValues()
    );
    CHECK(all_marked(third));
    CHECK(calls.load() == 3 * N_ITEMS);
    CHECK(returned.load() == 0); // neither client has left run() while its server is there

    consumer.reset(); // the clients notice and return on their own
    const auto give_up_at = std::chrono::steady_clock::now() + 5s;
    while(returned.load() < N_CLIENTS && std::chrono::steady_clock::now() < give_up_at) {
        std::this_thread::sleep_for(20ms);
    }
    CHECK(returned.load() == N_CLIENTS);
    CHECK_FALSE(any_threw.load());

    for(const auto &client : clients) {
        client->flagCloseRequested(); // ends a client that is still running, so the test can finish
    }
}
