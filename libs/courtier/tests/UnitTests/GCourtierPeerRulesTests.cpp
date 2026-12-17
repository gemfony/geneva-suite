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

// The rules of GPeerI.hpp, checked on every transport that can run in one process: the in-process
// pair of GInProcessPeer.hpp -- the reference the roles are tested against --, the MPI
// transport's ends (GMPIPeer) on the in-memory stand-in for MPI of GMPIFakeCalls.hpp, and, where
// courtier has it, the MQTT transport's ends (GMqttPeer) on the tests' own broker. The cases
// that need what one transport alone can do (a fault of the in-process pair) run on that one; the
// websocket peer has rule tests of its own (GCourtierWebsocketPeerTests).

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>

#include "GInProcessPeer.hpp"
#include "GInProcessTestSupport.hpp"
#include "GMPIFakeCalls.hpp"
#include "GPeerTestRole.hpp"
#ifdef GCOURTIER_MQTT_BROKER_DIR
#include "GMqttTestSupport.hpp"
#endif
#include "common/concurrency/GCompletionLatch.hpp"
#include "common/concurrency/GThreadGroup.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/transport/GIoContext.hpp"
#include "courtier/transport/GMPIPeerTransport.hpp"
#include "courtier/transport/GMPIPollCore.hpp"
#include "courtier/transport/GPeerI.hpp"

using Gem::Common::Concurrency::GThreadGroup;
using Gem::Courtier::GWirePeerId;
using Gem::Courtier::Consumers::GIoContext;
using Gem::Courtier::Consumers::GMPIPeer;
using Gem::Courtier::Consumers::GMPIPeerOptions;
using Gem::Courtier::Consumers::GMPIPollCore;
using Gem::Courtier::Consumers::GPeerClose;
using Gem::Courtier::Consumers::GPeerEnd;
using Gem::Courtier::Consumers::GPeerHandlers;
using Gem::Courtier::Consumers::GPeerI;
using Gem::Courtier::Tests::GInProcessConnector;
using Gem::Courtier::Tests::GInProcessFaults;
using Gem::Courtier::Tests::GInProcessListener;
using Gem::Courtier::Tests::GInProcessPeer;
using Gem::Courtier::Tests::GInProcessRoute;
using Gem::Courtier::Tests::GIoThreads;
using Gem::Courtier::Tests::GMPIFakeWorld;
using Gem::Courtier::Tests::GRole;
using Gem::Courtier::Tests::makeRole;
#ifdef GCOURTIER_MQTT_BROKER_DIR
using Gem::Courtier::Consumers::GMqttConnector;
using Gem::Courtier::Consumers::GMqttOptions;
using Gem::Courtier::Consumers::GMqttPeer;
using Gem::Courtier::Tests::GMqttServer;
using Gem::Courtier::Tests::mqttConnect;
using Gem::Courtier::Tests::mqttTestOptions;
#endif
using namespace std::chrono_literals;

namespace {

constexpr auto PATIENCE = 5s; // how long a test waits for something that is due at once

using Gem::Common::Testing::eventually;

/** @brief Two ends on one executor, with the given faults */
auto pairOn(
    const boost::asio::any_io_executor &executor,
    GInProcessFaults first = {},
    GInProcessFaults second = {}
) {
    return GInProcessPeer::makePair(executor, first, executor, second);
}

/******************************************************************************/
/**
 * The transports the cases of the rules are run on (one set of rule tests for every transport).
 * Each makes the two ends of a connection on threads of its own, and says when what the first end
 * has handed over has reached the second end's executor (arrived()).
 */

/** @brief The in-process pair of GInProcessPeer.hpp */
class GInProcessTransport {
public:
    using peer_type = GInProcessPeer;

    /** @brief @return The executor of the threads */
    boost::asio::any_io_executor executor() {
        return io_.executor();
    }

    /** @brief @return The two ends */
    std::pair<std::shared_ptr<GInProcessPeer>, std::shared_ptr<GInProcessPeer>> pair() {
        auto [a, b] = pairOn(io_.executor());
        const auto handed_over = std::make_shared<std::atomic<std::size_t>>(0);
        handed_over_ = handed_over;
        a->setTransmitHook([handed_over](std::string_view) { handed_over->fetch_add(1); });
        return {a, b};
    }

    /**
     * @brief @param n A number @return Whether @p n messages (closes included) of the first end of
     * the last pair have been posted to the second end's strand
     */
    [[nodiscard]] bool arrived(std::size_t n) const {
        return handed_over_ && handed_over_->load() >= n;
    }

private:
    GIoThreads io_;                                         ///< The threads
    std::shared_ptr<std::atomic<std::size_t>> handed_over_; ///< See arrived()
};

/**
 * The MPI transport's ends (GMPIPeer) on the in-memory stand-in for MPI: every pair is a
 * communicator of two ranks, each with its poll. The threads are joined before the polls are ended
 * (GMPIPollCore::shutdown()), and the context goes after them.
 */
class GMpiTransport {
public:
    using peer_type = GMPIPeer;

    GMpiTransport() {
        for(std::size_t i = 0; i < 4; ++i) {
            threads_.create_thread([this] { ctx_.run(); });
        }
    }
    ~GMpiTransport() {
        guard_.reset();
        ctx_.stop();
        threads_.join_all();
        for(const auto &core : cores_) {
            std::ignore = core->shutdown();
        }
        ctx_.shutdown();
    }
    GMpiTransport(const GMpiTransport &) = delete;
    GMpiTransport(GMpiTransport &&) = delete;
    GMpiTransport &operator=(const GMpiTransport &) = delete;
    GMpiTransport &operator=(GMpiTransport &&) = delete;

    /** @brief @return The executor of the threads */
    boost::asio::any_io_executor executor() {
        return ctx_.get_executor();
    }

    /**
     * @brief @return The two ends: rank 0's end of the connection to rank 1, and rank 1's end of
     * the connection to rank 0
     */
    std::pair<std::shared_ptr<GMPIPeer>, std::shared_ptr<GMPIPeer>> pair() {
        world_ = std::make_shared<GMPIFakeWorld>(2);
        const GMPIPeerOptions options{.name = "MPI pair"};
        auto first_core = std::make_shared<GMPIPollCore>(world_->calls(0), ctx_.get_executor());
        auto second_core = std::make_shared<GMPIPollCore>(world_->calls(1), ctx_.get_executor());
        const auto a = std::make_shared<GMPIPeer>(
            first_core,
            ctx_.get_executor(),
            1,
            GMPIPeer::GOpening::AT_START,
            options
        );
        const auto b = std::make_shared<GMPIPeer>(
            second_core,
            ctx_.get_executor(),
            0,
            GMPIPeer::GOpening::AT_START,
            options
        );
        first_core->addReceiver(1, a);
        second_core->addReceiver(0, b);
        first_core->start();
        second_core->start();
        cores_.push_back(std::move(first_core));
        cores_.push_back(std::move(second_core));
        return {a, b};
    }

    /**
     * @brief @param n A number @return Whether @p n messages (closes included) of the first end of
     * the last pair have been received by the second rank's poll (and posted to its end's strand)
     */
    [[nodiscard]] bool arrived(std::size_t n) const {
        return world_ && world_->counts(1).receives >= n;
    }

private:
    GIoContext ctx_; ///< The context of the polls and the ends
    boost::asio::executor_work_guard<GIoContext::executor_type> guard_ =
        boost::asio::make_work_guard(ctx_);
    GThreadGroup threads_;                             ///< Its threads
    std::vector<std::shared_ptr<GMPIPollCore>> cores_; ///< Every poll made, to be ended
    std::shared_ptr<GMPIFakeWorld> world_;             ///< The communicator of the last pair
};

#ifdef GCOURTIER_MQTT_BROKER_DIR
/**
 * The MQTT transport's ends (GMqttPeer) on the tests' broker, made as a server and a client make
 * them: the first end is a client's, from its connector, the second the server's end of the same
 * connection, from the listener. Every pair is a connection of its own (a new id, two MQTT
 * clients). The client's ends run on a strand of a context of their own; the server's handlers on
 * the listener's shell threads (GMqttServer). The client's context is stopped first, the connector
 * goes before it, the server last.
 */
class GMqttTransport {
public:
    using peer_type = GMqttPeer;

    GMqttTransport()
      : options_(mqttTestOptions())
      , server_(options_)
      , connector_(options_) { /* nothing */
    }
    /**
     * @brief Closes the ends the cases left open, waits for them, then lets the client's context
     * run out of work
     */
    ~GMqttTransport() {
        for(const auto &weak : ends_) {
            if(const auto end = weak.lock()) {
                end->close(GPeerClose::NORMAL);
            }
        }
        std::ignore = eventually([this] {
            return std::ranges::all_of(ends_, [](const std::weak_ptr<GMqttPeer> &weak) {
                const auto end = weak.lock();
                return not end || end->ended();
            });
        });
        client_io_.drain();
    }
    GMqttTransport(const GMqttTransport &) = delete;
    GMqttTransport(GMqttTransport &&) = delete;
    GMqttTransport &operator=(const GMqttTransport &) = delete;
    GMqttTransport &operator=(GMqttTransport &&) = delete;

    /** @brief @return The executor of the client's ends */
    boost::asio::any_io_executor executor() {
        return client_io_.executor();
    }

    /** @brief @return The two ends of a new connection: the client's and the server's */
    std::pair<std::shared_ptr<GMqttPeer>, std::shared_ptr<GMqttPeer>> pair() {
        auto [client_end, error] =
            mqttConnect(connector_, boost::asio::make_strand(client_io_.executor()));
        REQUIRE(client_end);
        const std::size_t index = n_pairs_++;
        REQUIRE(eventually([&] { return server_.nPeers() > index; }));
        second_ = std::static_pointer_cast<GMqttPeer>(server_.peer(index));
        const auto first = std::static_pointer_cast<GMqttPeer>(client_end);
        ends_.emplace_back(first);
        ends_.emplace_back(second_);
        return {first, second_};
    }

    /**
     * @brief @param n A number @return Whether @p n messages of the first end of the last pair
     * have arrived at the second end (handed to its strand, or waiting for its start)
     */
    [[nodiscard]] bool arrived(std::size_t n) const {
        return second_ && second_->received() >= n;
    }

private:
    GMqttOptions options_; ///< The broker, and a topic prefix of this transport's
    GMqttServer server_;   ///< The listener, and the threads of its ends' handlers
    GIoThreads client_io_{2, GIoThreads::AtEnd::DRAIN}; ///< Where the client's ends run
    GMqttConnector connector_;                          ///< Makes the client's ends
    std::size_t n_pairs_ = 0;                           ///< Connections made
    std::shared_ptr<GMqttPeer> second_;                 ///< The server's end of the last pair
    std::vector<std::weak_ptr<GMqttPeer>> ends_;        ///< Every end made, closed at the end
};
#define GEM_PEER_RULE_TRANSPORTS GInProcessTransport, GMpiTransport, GMqttTransport
#else
#define GEM_PEER_RULE_TRANSPORTS GInProcessTransport, GMpiTransport
#endif

/**
 * @brief Holds the strand of @p executor until the latch it returns is counted down
 * @param executor A strand @return The latch
 */
std::shared_ptr<Gem::Common::Concurrency::GCompletionLatch>
holdStrand(const boost::asio::any_io_executor &executor) {
    auto release = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    boost::asio::post(executor, [held = release] { held->wait(); });
    return release;
}

/**
 * @brief Waits, at most PATIENCE, until every handler posted to @p executor before this call has
 * run (a strand runs its handlers in the order they were posted)
 * @param executor A strand @return Whether they ran in time
 */
bool flushed(const boost::asio::any_io_executor &executor) {
    const auto done = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    boost::asio::post(executor, [done] { done->count_down(); });
    return done->wait_for(PATIENCE);
}

/**
 * @brief The value @p future brings, waited for at most PATIENCE: a handler that never runs (a
 * stuck strand) fails the case instead of letting it hang
 * @param future Set by a handler @return Its value
 */
template <typename value_type>
value_type within(std::future<value_type> future) {
    REQUIRE(future.wait_for(PATIENCE) == std::future_status::ready);
    return future.get();
}

} /* anonymous namespace */

/******************************************************************************/
/**
 * Rule 1: nothing is reported before start(), and on_open comes before any message. Messages that
 * reach an end before it is started are kept, not lost. After a close() made before the end opened
 * (on its strand, for these transports) on_open is not delivered, nor is any message that arrived
 * before (rule 6).
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- linear; Catch2 macros count
TEMPLATE_TEST_CASE(
    "Peer rules: rule 1 -- two phases",
    "[courtier][peer]",
    GEM_PEER_RULE_TRANSPORTS
) {
    TestType transport;

    SECTION("on_open precedes the messages that arrived before start()") {
        auto [a, b] = transport.pair();
        const auto role_a = makeRole();
        const auto role_b = makeRole();
        role_a->when_open = [](GRole &role) {
            role.send("m1");
            role.send("m2");
            role.send("m3");
        };
        role_a->start(a);
        REQUIRE(eventually([&] { return role_a->events().size() == 1; }));
        REQUIRE(eventually([&] { return transport.arrived(3); }));
        REQUIRE(flushed(b->executor())); // what arrived has been handled by b
        CHECK(role_b->events().empty());

        role_b->start(b);
        REQUIRE(eventually([&] { return role_b->events().size() == 4; }));
        CHECK(role_b->events() == std::vector<std::string>{"open", "msg:m1", "msg:m2", "msg:m3"});
        CHECK(role_a->nNested() == 0);
        CHECK(role_b->nNested() == 0);
    }

    SECTION(
        "after close() on_open is not delivered, also when close() precedes the open; nor is "
        "any message then"
    ) {
        auto [a, b] = transport.pair();
        const auto role_a = makeRole();
        const auto role_b = makeRole();
        std::atomic<bool> sent{false};
        role_b->when_open = [&sent](GRole &role) {
            role.send("early");
            sent.store(true);
        };
        // The strand of a is held, so that the message of b arrives at a before a is opened, and
        // start()'s work runs only after close() was called.
        const auto release = holdStrand(a->executor());
        role_b->start(b);
        REQUIRE(eventually([&] { return sent.load(); }));
        role_a->start(a);
        a->close(GPeerClose::NORMAL);
        release->count_down();
        REQUIRE(eventually([&] { return role_a->nClosed() == 1; }));
        CHECK(role_a->events() == std::vector<std::string>{"closed:CLOSED_HERE:NORMAL"});
    }
}

/******************************************************************************/
/**
 * Rules 2 and 3: a close() from another thread right after start() is ordered after start()'s
 * work (the end is opened, then closed; the role is told of the open only if its close() came
 * after it, rule 6), and no handler runs inside a call of GPeerI -- also not when a role sends and
 * closes from inside its handlers.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- linear; Catch2 macros count
TEMPLATE_TEST_CASE(
    "Peer rules: rules 2 and 3 -- one executor and no handler inside a call",
    "[courtier][peer]",
    GEM_PEER_RULE_TRANSPORTS
) {
    TestType transport;
    constexpr int ROUNDS = 100;
    for(int round = 0; round < ROUNDS; ++round) {
        auto [a, b] = transport.pair();
        const auto role_a = makeRole();
        const auto role_b = makeRole();
        role_a->when_open = [](GRole &role) { role.send("ping"); };
        role_b->when_message = [](GRole &role, const std::string &message) {
            role.send("echo " + message);
            role.close(GPeerClose::NORMAL);
        };
        role_b->start(b);
        role_a->start(a);
        if(round % 2 == 0) {
            role_a->close(GPeerClose::NORMAL); // from this thread, right after start()
        }

        REQUIRE(eventually([&] { return role_a->nClosed() == 1 && role_b->nClosed() == 1; }));
        const auto events_a = role_a->events();
        REQUIRE_FALSE(events_a.empty());
        // Closed right after start(): on_open only if the open came before the close (rule 6)
        CHECK((events_a.front() == "open" || round % 2 == 0));
        CHECK(events_a.back().starts_with("closed:"));
        CHECK(role_a->nNested() == 0);
        CHECK(role_b->nNested() == 0);
    }
}

/******************************************************************************/
/**
 * Rule 5: on_closed is called exactly once while the executor runs -- when one end closes, when
 * both close at once from two threads, and when close() is called twice.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- linear; Catch2 macros count
TEMPLATE_TEST_CASE(
    "Peer rules: rule 5 -- on_closed exactly once",
    "[courtier][peer]",
    GEM_PEER_RULE_TRANSPORTS
) {
    TestType transport;
    constexpr int ROUNDS = 100;
    for(int round = 0; round < ROUNDS; ++round) {
        auto [a, b] = transport.pair();
        auto role_a = makeRole();
        auto role_b = makeRole();
        role_a->start(a);
        role_b->start(b);
        REQUIRE(eventually([&] {
            return role_a->events().size() == 1 && role_b->events().size() == 1;
        }));

        {
            std::jthread const closer_a([&] {
                role_a->close(GPeerClose::NORMAL);
                role_a->close(GPeerClose::ERROR); // idempotent
            });
            std::jthread const closer_b([&] { role_b->close(GPeerClose::RUN_ENDED); });
        }

        // An end reports its end after it has ended: wait for the reports. Once both ends have
        // ended nothing is on its way between them any more (each end ends on the other's last
        // message), so a second report could only come from a handler already on one of the two
        // strands: when those have run, the count is final.
        REQUIRE(eventually([&] { return role_a->nClosed() >= 1 && role_b->nClosed() >= 1; }));
        REQUIRE(eventually([&] { return a->ended() && b->ended(); }));
        REQUIRE(flushed(a->executor()));
        REQUIRE(flushed(b->executor()));
        CHECK(role_a->nClosed() == 1);
        CHECK(role_b->nClosed() == 1);
    }
}

/******************************************************************************/
/**
 * Rule 6: a close sends what was handed to send() before it, and what the close says reaches the
 * other end; a send() after close() is dropped; what arrives after close() is delivered until this
 * end's close has gone out, and not after; abort() reports at once; the first close decides.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- linear; Catch2 macros count
TEMPLATE_TEST_CASE(
    "Peer rules: rule 6 -- what a close sends and what it stops",
    "[courtier][peer]",
    GEM_PEER_RULE_TRANSPORTS
) {
    TestType transport;

    SECTION("everything sent before the close arrives, in order, before the close") {
        constexpr int N_MESSAGES = 50;
        auto [a, b] = transport.pair();
        const auto role_a = makeRole();
        const auto role_b = makeRole();
        role_a->when_open = [](GRole &role) {
            for(int i = 0; i < N_MESSAGES; ++i) {
                role.send(std::to_string(i));
            }
            role.close(GPeerClose::RUN_ENDED);
            role.send("late"); // after close(): dropped
        };
        role_b->start(b);
        role_a->start(a);
        REQUIRE(eventually([&] { return role_a->nClosed() == 1 && role_b->nClosed() == 1; }));

        std::vector<std::string> expected{"open"};
        for(int i = 0; i < N_MESSAGES; ++i) {
            expected.push_back("msg:" + std::to_string(i));
        }
        expected.emplace_back("closed:CLOSED_THERE:RUN_ENDED");
        CHECK(role_b->events() == expected);
        CHECK(role_a->events().back() == "closed:CLOSED_HERE:NORMAL");
    }

    SECTION("what arrives after close() and before this end's close has gone out is delivered") {
        constexpr std::size_t N_MESSAGES = 100;
        constexpr std::size_t CLOSE_AT = 10;
        auto [a, b] = transport.pair();
        const auto role_a = makeRole();
        const auto role_b = makeRole();
        role_a->when_open = [](GRole &role) {
            for(std::size_t i = 0; i < N_MESSAGES; ++i) {
                role.send(std::to_string(i));
            }
        };
        role_b->when_message = [](GRole &role, const std::string &) {
            if(role.nMessages() == CLOSE_AT) {
                role.close(GPeerClose::NORMAL);
            }
        };
        role_b->start(b);
        // The strand of b is held until everything a sent has reached it: all of it arrives at b's
        // role before b's close goes out, which b's role asks for at the tenth message.
        const auto release = holdStrand(b->executor());
        role_a->start(a);
        REQUIRE(eventually([&] { return transport.arrived(N_MESSAGES); }));
        release->count_down();
        REQUIRE(eventually([&] { return role_a->nClosed() == 1 && role_b->nClosed() == 1; }));
        CHECK(role_b->nMessages() == N_MESSAGES);
        CHECK(role_b->events().back() == "closed:CLOSED_HERE:NORMAL");
        CHECK(role_a->events().back() == "closed:CLOSED_THERE:NORMAL");
    }

    SECTION("what arrives after this end's close has gone out is not delivered") {
        auto [a, b] = transport.pair();
        auto role_a = makeRole();
        const auto role_b = makeRole();
        role_a->start(a);
        role_b->start(b);
        REQUIRE(eventually([&] {
            return role_a->events().size() == 1 && role_b->events().size() == 1;
        }));
        // The strand of a is held; a sends one more message before it hears of b's close, which
        // has gone out by then.
        const auto release = holdStrand(a->executor());
        boost::asio::post(a->executor(), [&role_a] { role_a->send("late"); });
        role_b->close(GPeerClose::NORMAL);
        release->count_down();
        REQUIRE(eventually([&] { return role_a->nClosed() == 1 && role_b->nClosed() == 1; }));
        CHECK(role_b->events() == std::vector<std::string>{"open", "closed:CLOSED_HERE:NORMAL"});
    }

    SECTION("abort() reports at once; the other end hears a close") {
        auto [a, b] = transport.pair();
        const auto role_a = makeRole();
        const auto role_b = makeRole();
        role_a->start(a);
        role_b->start(b);
        REQUIRE(eventually([&] {
            return role_a->events().size() == 1 && role_b->events().size() == 1;
        }));

        const auto closed_in_abort = std::make_shared<std::promise<int>>();
        boost::asio::post(a->executor(), [closed_in_abort, role_a, peer = a] {
            peer->abort();
            closed_in_abort->set_value(role_a->nClosed());
        });
        CHECK(within(closed_in_abort->get_future()) == 1);
        CHECK(role_a->events().back() == "closed:CLOSED_HERE:NORMAL");
        REQUIRE(eventually([&] { return role_b->nClosed() == 1; }));
        CHECK(role_b->events().back() == "closed:CLOSED_THERE:NORMAL");
    }

    SECTION("the first close decides what the other end is told") {
        auto [a, b] = transport.pair();
        const auto role_a = makeRole();
        const auto role_b = makeRole();
        role_a->start(a);
        role_b->start(b);
        REQUIRE(eventually([&] { return role_b->events().size() == 1; }));
        a->close(GPeerClose::ERROR);
        a->close(GPeerClose::RUN_ENDED); // changes nothing
        REQUIRE(eventually([&] { return role_b->nClosed() == 1; }));
        CHECK(role_b->events().back() == "closed:CLOSED_THERE:ERROR");
    }
}
/******************************************************************************/
/** Rule 1, for the in-process pair: a peer that cannot be opened reports FAILED without on_open. */
TEST_CASE("Peer rules (in-process): rule 1 -- a peer that cannot be opened", "[courtier][peer]") {
    GIoThreads io;
    auto [a, b] = pairOn(io.executor(), GInProcessFaults{.fail_start = true});
    auto role_a = makeRole();
    role_a->start(a);
    REQUIRE(eventually([&] { return role_a->nClosed() == 1; }));
    CHECK(role_a->events() == std::vector<std::string>{"closed:FAILED:NORMAL"});
}

/******************************************************************************/
/**
 * Rule 4: the peer owns the role through its handlers and drops them after on_closed (the role,
 * which nobody else holds, then goes); the role holds the peer weakly, so the ends go too. And
 * an open end keeps its executor's context running. (Two linear scenarios; the size and the
 * complexity the linter counts come from Catch2's macros and the local stopper class.)
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
TEST_CASE("Peer rules (in-process): rule 4 -- ownership", "[courtier][peer]") {
    SECTION("roles and peers go when the connection has ended") {
        GIoThreads io;
        std::weak_ptr<GRole> weak_role_a;
        std::weak_ptr<GRole> weak_role_b;
        std::weak_ptr<GPeerI> weak_a;
        std::weak_ptr<GPeerI> weak_b;
        {
            auto [a, b] = pairOn(io.executor());
            auto role_a = makeRole();
            const auto role_b = makeRole();
            role_a->start(a);
            role_b->start(b);
            weak_role_a = role_a;
            weak_role_b = role_b;
            weak_a = a;
            weak_b = b;
            REQUIRE(eventually([&] { return role_a->events().size() == 1; }));
        }
        // Only the peers hold the roles now, and only their pending work holds the peers.
        CHECK_FALSE(weak_role_a.expired());
        CHECK_FALSE(weak_a.expired());

        if(const auto a = weak_a.lock()) {
            a->close(GPeerClose::NORMAL);
        }
        CHECK(eventually([&] {
            return weak_role_a.expired() && weak_role_b.expired() && weak_a.expired() &&
                   weak_b.expired();
        }));
    }

    SECTION("an open end keeps the context running; it stops when the end has ended") {
        boost::asio::io_context ctx; // no work guard
        auto [a, b] = pairOn(ctx.get_executor());
        const auto role_a = makeRole();
        auto role_b = makeRole();
        role_a->start(a);
        role_b->start(b);

        std::atomic<bool> returned{false};
        std::jthread const runner([&] {
            ctx.run();
            returned.store(true);
        });
        /** Stops the context before the runner is joined, whatever the checks found */
        class GStopper {
        public:
            explicit GStopper(boost::asio::io_context &ctx)
              : ctx_(ctx) { /* nothing */
            }
            GStopper(const GStopper &) = delete;
            GStopper(GStopper &&) = delete;
            GStopper &operator=(const GStopper &) = delete;
            GStopper &operator=(GStopper &&) = delete;
            ~GStopper() {
                ctx_.stop();
            }

        private:
            boost::asio::io_context &ctx_;
        };
        const GStopper stopper{ctx};

        CHECK(eventually([&] { return role_b->events().size() == 1; }));
        // The context still runs handlers after both ends have opened: it has not run out of work
        const auto ran = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
        boost::asio::post(ctx, [ran] { ran->count_down(); });
        CHECK(ran->wait_for(PATIENCE));
        CHECK_FALSE(returned.load());

        role_a->close(GPeerClose::NORMAL);
        CHECK(eventually([&] { return returned.load(); }));
    }
}

/******************************************************************************/
/**
 * The switches of the in-process pair: an end that loses messages after a number of them still
 * hears the close. (abort(), and the first close's word, are cases of rule 6 for every transport.)
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- linear; Catch2 macros count
TEST_CASE("Peer rules (in-process): the close protocol and the switches", "[courtier][peer]") {
    GIoThreads io;

    SECTION("an end that loses what comes after three messages") {
        auto [a, b] = pairOn(io.executor(), {}, GInProcessFaults{.deliver_at_most = 3});
        auto role_a = makeRole();
        auto role_b = makeRole();
        role_a->when_open = [](GRole &role) {
            for(int i = 0; i < 10; ++i) {
                role.send(std::to_string(i));
            }
            role.close(GPeerClose::NORMAL);
        };
        role_b->start(b);
        role_a->start(a);
        REQUIRE(eventually([&] { return role_a->nClosed() == 1 && role_b->nClosed() == 1; }));
        CHECK(role_b->nMessages() == 3);
    }
}

/******************************************************************************/
/**
 * The in-process listener and connector: a connection per connect(), the server end handed to
 * on_peer with a fresh id, none after stop(); done is not called after cancel(); endWork().
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- linear; Catch2 macros count
TEST_CASE("Peer rules (in-process): listener and connector", "[courtier][peer]") {
    const auto listener = std::make_shared<GInProcessListener>(GInProcessListener::Options{
        .stop_grace = 1500ms,
    });
    CHECK(listener->stopGrace() == 1500ms);
    // The connector goes after the threads its ends run on, the ends kept here before them
    GInProcessConnector connector(std::make_shared<GInProcessRoute>(listener));
    GIoThreads io;

    std::mutex mutex;
    std::vector<std::pair<std::shared_ptr<GPeerI>, GWirePeerId>> server_ends;
    listener->start(io.executor(), [&](std::shared_ptr<GPeerI> peer, GWirePeerId id) {
        const std::scoped_lock lock(mutex);
        server_ends.emplace_back(std::move(peer), id);
    });

    auto strand = boost::asio::make_strand(io.executor());
    CHECK(connector.reconnectable());

    // done runs on the strand; the futures carry its result to this thread.
    const auto connect = [&] {
        const auto outcome = std::make_shared<std::promise<std::shared_ptr<GPeerI>>>();
        auto future = outcome->get_future();
        boost::asio::post(strand, [&, outcome] {
            connector.connect(strand, [outcome](std::shared_ptr<GPeerI> peer, std::string_view) {
                outcome->set_value(std::move(peer));
            });
        });
        return future;
    };

    auto client_end = within(connect());
    REQUIRE(client_end != nullptr);
    REQUIRE(eventually([&] {
        const std::scoped_lock lock(mutex);
        return server_ends.size() == 1;
    }));

    // The two ends are connected.
    auto server_role = makeRole();
    auto client_role = makeRole();
    client_role->when_open = [](GRole &role) { role.send("hello"); };
    {
        const std::scoped_lock lock(mutex);
        CHECK(server_ends.front().second == 1);
        server_role->start(server_ends.front().first);
    }
    client_role->start(client_end);
    CHECK(eventually([&] { return server_role->nMessages() == 1; }));

    CHECK(within(connect()) != nullptr);
    REQUIRE(eventually([&] {
        const std::scoped_lock lock(mutex);
        return server_ends.size() == 2 && server_ends.back().second == 2;
    }));

    // cancel(): done is not called.
    std::atomic<bool> called{false};
    const auto issued = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    boost::asio::post(strand, [&] {
        connector.connect(strand, [&called](const std::shared_ptr<GPeerI> &, std::string_view) {
            called.store(true);
        });
        connector.cancel();
        issued->count_down();
    });
    REQUIRE(issued->wait_for(PATIENCE));
    REQUIRE(flushed(strand)); // done would have been posted to the strand before this
    CHECK_FALSE(called.load());

    // After stop() there are no new connections.
    listener->stop();
    CHECK(within(connect()) == nullptr);

    client_role->close(GPeerClose::NORMAL);
    CHECK(eventually([&] { return client_role->nClosed() == 1 && server_role->nClosed() == 1; }));

    // endWork() is due when no handler of the listener runs: every on_peer call has been made
    // (two connections, none after stop()).
    {
        const std::scoped_lock lock(mutex);
        server_ends.clear();
    }
    listener->endWork();
    CHECK(listener->workEnded());
}

/******************************************************************************/
/**
 * An end of the pair never outlives the io context its strand lives on: while the server's end hands
 * its close to the client's end (held there, on a server thread), the client's context is
 * destroyed. The client's end goes with it, not later on the server's thread, and the server's end
 * does not post into the context that has gone.
 */
TEST_CASE("Peer rules (in-process): an end does not outlive its io context", "[courtier][peer]") {
    GIoThreads server;
    auto client_ctx = std::make_unique<boost::asio::io_context>();
    auto [server_end, client_end] =
        GInProcessPeer::makePair(server.executor(), {}, client_ctx->get_executor(), {});

    const auto in_hook = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    const auto release = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    bool hooked = false; // on the server end's strand only
    server_end->setTransmitHook([&in_hook, release, &hooked](std::string_view) {
        if(hooked) {
            return;
        }
        hooked = true;
        in_hook->count_down();
        release->wait_for(PATIENCE);
    });
    server_end->start(GPeerHandlers{});
    client_end->start(GPeerHandlers{});
    client_ctx->poll(); // the client's end opens: it is owned by the wait pending on its strand
    const std::weak_ptr<GInProcessPeer> client_weak = client_end;
    client_end.reset();
    REQUIRE_FALSE(client_weak.expired());

    // The server's end hands its CLOSE over, and is held there.
    server_end->close(GPeerClose::NORMAL);
    REQUIRE(in_hook->wait_for(PATIENCE));

    // The client's context goes, and with it everything that owns the client's end.
    client_ctx.reset();
    CHECK(client_weak.expired());

    release->count_down();
    REQUIRE(eventually([&] { return server_end->ended(); }));
}

/******************************************************************************/
/**
 * abort() at teardown, before the work of start() has run (its context never ran): the end does not
 * open afterwards, and the role hears the end once, when that work runs.
 */
TEST_CASE(
    "Peer rules (in-process): an end aborted before its start has run does not open",
    "[courtier][peer]"
) {
    boost::asio::io_context ctx; // no thread runs it yet
    auto [end, other] = GInProcessPeer::makePair(ctx.get_executor(), {}, ctx.get_executor(), {});
    std::size_t n_opened = 0; // on ctx's thread, which is this one
    std::size_t n_closed = 0;
    end->start(
        GPeerHandlers{
            .on_open = [&n_opened] { ++n_opened; },
            .on_message = {},
            .on_closed = [&n_closed](GPeerEnd, GPeerClose, std::string_view) { ++n_closed; },
        }
    );
    other->start(GPeerHandlers{});
    end->abort();
    ctx.run_for(300ms);
    CHECK(n_opened == 0);
    CHECK(n_closed == 1);
    CHECK(end->ended());
}

/******************************************************************************/
/**
 * An on_peer that throws: as with the websocket listener, the exception does not leave the thread
 * that runs it (the listener's own; GListenerI::start()), which goes on calling on_peer for the next
 * connection, and the call is counted out, so that stop() does not wait for it until its bound.
 */
TEST_CASE("Peer rules (in-process): an on_peer that throws is counted out", "[courtier][peer]") {
    const bool standard = GENERATE(true, false);
    INFO((standard ? "on_peer throws a std::exception" : "on_peer throws an int"));
    const auto listener = std::make_shared<GInProcessListener>(GInProcessListener::Options{
        .stop_bound = 5s,
    });
    GIoThreads io(1); // the server ends' handlers

    std::atomic<int> calls{0};
    listener->start(io.executor(), [&calls, standard](const std::shared_ptr<GPeerI> &, GWirePeerId) {
        calls.fetch_add(1);
        if(standard) {
            throw std::runtime_error("on_peer refused by the test");
        }
        throw 42; // NOLINT(bugprone-std-exception-baseclass) -- not a std::exception, on purpose
    });
    auto first_end = listener->connect_(io.executor());
    REQUIRE(first_end != nullptr);
    REQUIRE(eventually([&] { return calls.load() == 1; }));
    auto second_end = listener->connect_(io.executor());
    REQUIRE(second_end != nullptr);
    CHECK(eventually([&] { return calls.load() == 2; })); // the listener's thread goes on

    const auto stop_began = std::chrono::steady_clock::now();
    listener->stop();
    const auto took = std::chrono::steady_clock::now() - stop_began;
    CHECK(listener->nStopBoundsHit() == 0);
    CHECK(took < 2s);

    first_end.reset();
    second_end.reset();
    listener->endWork();
}

/******************************************************************************/
/**
 * A cut connection ends as a reset: both ends report FAILED, no close travels, and what was handed
 * over just before the cut and has not been delivered yet is not delivered.
 */
TEST_CASE("Peer rules (in-process): a severed connection fails at both ends", "[courtier][peer]") {
    GIoThreads io;
    auto [a, b] = pairOn(io.executor());
    auto role_a = makeRole();
    auto role_b = makeRole();
    role_a->start(a);
    role_b->start(b);
    REQUIRE(eventually([&] {
        return not role_a->events().empty() && not role_b->events().empty();
    }));
    boost::asio::post(a->executor(), [role_a] { role_a->send("delivered"); });
    REQUIRE(eventually([&] { return role_b->nMessages() == 1; }));

    // The message is on its way when the connection is cut: the other end's strand is held until
    // the cut has been made, so that it cannot have been delivered before.
    const auto cut = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    boost::asio::post(b->executor(), [cut] { cut->wait(); });
    boost::asio::post(a->executor(), [role_a, a, &cut] {
        role_a->send("lost");
        a->sever();
        cut->count_down();
    });
    REQUIRE(eventually([&] { return role_a->nClosed() == 1 && role_b->nClosed() == 1; }));
    REQUIRE(flushed(a->executor())); // what was on its way has been handled
    REQUIRE(flushed(b->executor()));
    CHECK(role_a->events().back() == "closed:FAILED:NORMAL");
    CHECK(role_b->events().back() == "closed:FAILED:NORMAL");
    CHECK(role_b->nMessages() == 1);
    CHECK(role_a->nClosed() == 1);
    CHECK(role_b->nClosed() == 1);
}

/******************************************************************************/
/**
 * A connector connects to the listener its route points at when it connects, and a route without
 * one refuses.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- linear; Catch2 macros count
TEST_CASE("Peer rules (in-process): a route can be switched and cleared", "[courtier][peer]") {
    const auto first = std::make_shared<GInProcessListener>(GInProcessListener::Options{});
    const auto second = std::make_shared<GInProcessListener>(GInProcessListener::Options{});
    const auto route = std::make_shared<GInProcessRoute>(first);
    // The connector goes after the threads its ends run on, the ends kept here before them
    GInProcessConnector connector(route);
    GIoThreads io;
    std::mutex mutex;
    std::vector<std::shared_ptr<GPeerI>> server_ends;
    const auto keep = [&](std::shared_ptr<GPeerI> peer, GWirePeerId) {
        const std::scoped_lock lock(mutex);
        server_ends.push_back(std::move(peer));
    };
    first->start(io.executor(), keep);
    second->start(io.executor(), keep);

    auto strand = boost::asio::make_strand(io.executor());
    const auto connect = [&] {
        const auto outcome = std::make_shared<std::promise<std::shared_ptr<GPeerI>>>();
        auto future = outcome->get_future();
        boost::asio::post(strand, [&, outcome] {
            connector.connect(strand, [outcome](std::shared_ptr<GPeerI> peer, std::string_view) {
                outcome->set_value(std::move(peer));
            });
        });
        return within(std::move(future));
    };

    std::vector<std::shared_ptr<GPeerI>> client_ends;
    client_ends.push_back(connect());
    CHECK(client_ends.back() != nullptr);
    CHECK(first->nConnections() == 1);

    route->set(second);
    client_ends.push_back(connect());
    CHECK(client_ends.back() != nullptr);
    CHECK(first->nConnections() == 1);
    CHECK(second->nConnections() == 1);

    route->clear();
    CHECK(connect() == nullptr);
    CHECK(first->nConnections() == 1);
    CHECK(second->nConnections() == 1);

    first->stop();
    second->stop();
    client_ends.clear();
    {
        const std::scoped_lock lock(mutex);
        server_ends.clear();
    }
    first->endWork();
    second->endWork();
}
