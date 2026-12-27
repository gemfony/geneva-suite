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

// The MPI transport's ends, listener and connector (GMPIPeerTransport.hpp) on the in-memory
// stand-in for MPI of GMPIFakeCalls.hpp: what the MPI transport does beyond the rules every
// transport keeps (those are run on it by GCourtierPeerRulesTests): the greeting, a close before
// it, the limits of a message and of a close, a failed poll, the listener's stop and end, the
// connector. In one process, under ThreadSanitizer, without mpirun.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>

#include "GDemoProcessingContainers.hpp"
#include "GInProcessTestSupport.hpp"
#include "GMPIFakeCalls.hpp"
#include "GPeerTestRole.hpp"
#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/concurrency/GCompletionLatch.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/consumers/GPeerConsumerT.hpp"
#include "courtier/transport/GIoContext.hpp"
#include "courtier/transport/GMPIPeerTransport.hpp"
#include "courtier/transport/GPeerClientT.hpp"
#include "courtier/transport/GPeerI.hpp"

using Gem::Courtier::GWirePeerId;
using Gem::Courtier::Consumers::GIoContext;
using Gem::Courtier::Consumers::GMPIConnector;
using Gem::Courtier::Consumers::GMPIListener;
using Gem::Courtier::Consumers::GMPIPeerOptions;
using Gem::Courtier::Consumers::GPeerClose;
using Gem::Courtier::Consumers::GPeerI;
using Gem::Courtier::Tests::flushed;
using Gem::Courtier::Tests::GExecutorHold;
using Gem::Courtier::Tests::GIoThreads;
using Gem::Courtier::Tests::GMPIFakeWorld;
using Gem::Courtier::Tests::GRole;
using Gem::Courtier::Tests::makeRole;

using namespace std::chrono_literals;

namespace {

constexpr auto PATIENCE = 5s; // how long a test waits for something that is due at once

using Gem::Common::Testing::eventually;

/**
 * @brief @return The options of the tests' ends: the drain at the end of the work is short (some
 * tests have ranks that never receive)
 */
GMPIPeerOptions optionsWith() {
    GMPIPeerOptions options{.name = "test"};
    options.poll.drain_grace = 300ms;
    return options;
}

/******************************************************************************/
/**
 * The submitter's side as a shell has it: a listener on rank 0 and a pool its peers' handlers run
 * on; every peer is given a Role. At the end the pool is joined, then the listener ends its work,
 * then the pool's context goes, then the listener (GPeerI.hpp, rule 7).
 */
class GMaster {
public:
    /** @brief @param world The communicator @param options How the ends are set up */
    explicit GMaster(
        const std::shared_ptr<GMPIFakeWorld> &world,
        GMPIPeerOptions options = optionsWith(),
        std::size_t n_threads = 4
    )
      : listener_(std::make_unique<GMPIListener>(world->calls(0), std::move(options)))
      , pool_(n_threads) { /* nothing */
    }
    ~GMaster() {
        pool_.join();
        if(started_) {
            listener_->endWork();
        }
    }
    GMaster(const GMaster &) = delete;
    GMaster(GMaster &&) = delete;
    GMaster &operator=(const GMaster &) = delete;
    GMaster &operator=(GMaster &&) = delete;

    /**
     * @brief Starts the listener; every peer gets a role that @p prepare may set up
     * @param prepare Called for every new role, with the rank, before its peer is started
     */
    void start(std::function<void(GRole &, GWirePeerId)> prepare = {}) {
        listener_->start(
            pool_.executor(),
            [this,
             prepare = std::move(prepare)](const std::shared_ptr<GPeerI> &peer, GWirePeerId id) {
                const auto role = makeRole();
                if(prepare) {
                    prepare(*role, id);
                }
                {
                    const std::scoped_lock lock(mutex_);
                    roles_.emplace_back(id, role);
                }
                role->start(peer);
            }
        );
        started_ = true;
    }

    /** @brief @param id A rank @return Its role, once it has been made */
    std::shared_ptr<GRole> role(GWirePeerId id) const {
        const std::scoped_lock lock(mutex_);
        for(const auto &[rank, role] : roles_) {
            if(rank == id) {
                return role;
            }
        }
        return nullptr;
    }
    /** @brief @return The ranks whose roles have been made */
    std::set<GWirePeerId> ranks() const {
        const std::scoped_lock lock(mutex_);
        std::set<GWirePeerId> ranks;
        for(const auto &[rank, role] : roles_) {
            ranks.insert(rank);
        }
        return ranks;
    }
    /**
     * @brief @return Whether no peer holds a role any more (only this object does). When no
     * handler runs.
     */
    bool rolesLetGo() const {
        const std::scoped_lock lock(mutex_);
        return std::ranges::all_of(roles_, [](const auto &entry) {
            return entry.second.use_count() == 1;
        });
    }

    GMPIListener &listener() {
        return *listener_;
    }
    GIoThreads &pool() {
        return pool_;
    }

private:
    std::unique_ptr<GMPIListener> listener_; ///< Destroyed after the pool's context
    GIoThreads pool_;                        ///< Where the peers' handlers run
    bool started_ = false;                   ///< start() was called
    mutable std::mutex mutex_;               ///< Guards roles_
    /// The roles made (their peers hold them too, until they let go)
    std::vector<std::pair<GWirePeerId, std::shared_ptr<GRole>>> roles_;
};

/******************************************************************************/
/**
 * A client's side: a connector on rank @p rank and one thread for its poll and its end; the end the
 * connector makes is started for a Role. At the end the thread is joined, then the connector goes
 * (it ends the poll), then the context (GPeerI.hpp, rule 7).
 */
class GClient {
public:
    /**
     * @brief @param world The communicator @param rank This client's rank
     * @param options How the end is set up
     */
    GClient(
        const std::shared_ptr<GMPIFakeWorld> &world,
        int rank,
        GMPIPeerOptions options = optionsWith()
    )
      : connector_(std::make_unique<GMPIConnector>(world->calls(rank), std::move(options))) {
        connector_->connect(
            pool_.executor(),
            [role = role_](const std::shared_ptr<GPeerI> &peer, std::string_view) {
                if(peer) {
                    role->start(peer);
                }
            }
        );
    }
    ~GClient() {
        pool_.join();
        connector_.reset();
    }
    GClient(const GClient &) = delete;
    GClient(GClient &&) = delete;
    GClient &operator=(const GClient &) = delete;
    GClient &operator=(GClient &&) = delete;

    /** @brief @return The role of this client's end */
    GRole &role() {
        return *role_;
    }
    /** @brief @return The connector */
    GMPIConnector &connector() {
        return *connector_;
    }
    /** @brief @return The client's io thread (its end and its poll run there) */
    boost::asio::any_io_executor executor() {
        return pool_.executor();
    }

private:
    std::shared_ptr<GRole> role_ = makeRole(); ///< The role of the end
    std::unique_ptr<GMPIConnector> connector_; ///< Destroyed after the thread is joined
    GIoThreads pool_{1};                       ///< The client's io thread
};

} /* anonymous namespace */

/******************************************************************************/
/**
 * The greeting: a client's end opens when the listener of the submitter has started, not before;
 * the listener makes a peer for every other rank, with the rank as its id.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE(
    "MPI transport: a client's end opens on the greeting of the listener",
    "[courtier][mpi]"
) {
    auto world = std::make_shared<GMPIFakeWorld>(4);
    GMaster master(world);
    GClient one(world, 1);
    GClient two(world, 2);
    GClient three(world, 3);

    // The clients' polls have looked a number of times and found no greeting: nothing is opened
    REQUIRE(eventually([&] {
        return world->counts(1).probes > 20 && world->counts(3).probes > 20;
    }));
    REQUIRE(flushed(one.executor(), PATIENCE));
    CHECK(one.role().events().empty());

    master.start();
    REQUIRE(eventually([&] {
        return one.role().events().size() == 1 && two.role().events().size() == 1 &&
               three.role().events().size() == 1;
    }));
    CHECK(one.role().events().front() == "open");
    REQUIRE(eventually([&] { return master.ranks().size() == 3; }));
    CHECK(master.ranks() == std::set<GWirePeerId>{1, 2, 3});
    const auto master_one = master.role(1);
    REQUIRE(master_one != nullptr);
    // The role is listed before its end's start() has run on the pool (GPeerI.hpp, rule 2)
    REQUIRE(eventually([&] { return not master_one->events().empty(); }));
    CHECK(master_one->events() == std::vector<std::string>{"open"});

    one.role().close(GPeerClose::NORMAL);
    REQUIRE(eventually([&] { return one.role().nClosed() == 1; }));
    CHECK(one.role().events().back() == "closed:CLOSED_HERE:NORMAL");
    REQUIRE(eventually([&] { return master_one->nClosed() == 1; }));
    CHECK(master_one->events().back() == "closed:CLOSED_THERE:NORMAL");
}

/******************************************************************************/
/**
 * A client whose role closes before the greeting has arrived ends at once, without on_open, with
 * CLOSED_HERE (whether a master is there or not); a master that starts later sees that rank's end
 * closed.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE("MPI transport: a close before the greeting", "[courtier][mpi]") {
    auto world = std::make_shared<GMPIFakeWorld>(2);
    GMaster master(world, optionsWith());
    GClient client(world, 1, optionsWith());
    REQUIRE(eventually([&] { return world->counts(1).probes > 0; })); // the poll runs
    client.role().close(GPeerClose::NORMAL);
    REQUIRE(eventually([&] { return client.role().nClosed() == 1; })); // at once, without a master
    CHECK(client.role().events() == std::vector<std::string>{"closed:CLOSED_HERE:NORMAL"});
    REQUIRE(eventually([&] { return world->counts(1).sends == 1; })); // the close is out
    master.start();
    REQUIRE(eventually([&] {
        const auto role = master.role(1);
        return role != nullptr && role->nClosed() == 1;
    }));
}

/******************************************************************************/
/**
 * A message longer than the limit is not sent: the end fails, reported on its executor and not
 * inside send() (rule 3), and the other end hears a close that says ERROR.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE("MPI transport: a message longer than the limit", "[courtier][mpi]") {
    const auto world = std::make_shared<GMPIFakeWorld>(2);
    GMPIPeerOptions options = optionsWith();
    options.max_message_bytes = 8;
    GMaster master(world, options);
    GClient client(world, 1, options);
    master.start([](GRole &role, GWirePeerId) {
        role.when_open = [](GRole &self) { self.send("123456789"); }; // nine bytes
    });
    REQUIRE(eventually([&] { return master.role(1) != nullptr; }));
    const auto role = master.role(1);
    REQUIRE(role != nullptr);
    REQUIRE(eventually([&] { return role->nClosed() == 1 && client.role().nClosed() == 1; }));
    CHECK(role->events() == std::vector<std::string>{"open", "closed:FAILED:NORMAL"});
    CHECK(role->nNested() == 0);
    CHECK(client.role().events() == std::vector<std::string>{"open", "closed:CLOSED_THERE:ERROR"});
}

/******************************************************************************/
/**
 * A poll that fails ends every end of the process as FAILED, also one not started yet -- and every
 * client rank is told (a close that says ERROR): a client that is not told waits until its
 * keep-alive finds the submitter silent, or for ever without one.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE("MPI transport: a failed poll ends every end", "[courtier][mpi]") {
    const bool before_start = GENERATE(true, false);
    const auto world = std::make_shared<GMPIFakeWorld>(3);
    GMaster master(world);
    GClient client_one(world, 1);
    GClient client_two(world, 2);
    if(before_start) {
        world->throwOnce(0, GMPIFakeWorld::GFault::PROBE);
    }
    master.start();
    REQUIRE(eventually([&] { return master.ranks().size() == 2; }));
    const auto one = master.role(1);
    const auto two = master.role(2);
    REQUIRE(one != nullptr);
    REQUIRE(two != nullptr);
    if(not before_start) {
        REQUIRE(eventually([&] {
            return one->events().size() == 1 && two->events().size() == 1 &&
                   client_one.role().events().size() == 1 && client_two.role().events().size() == 1;
        }));
        world->throwOnce(0, GMPIFakeWorld::GFault::PROBE);
    }
    REQUIRE(eventually([&] { return one->nClosed() == 1 && two->nClosed() == 1; }));
    CHECK(one->events().back() == "closed:FAILED:NORMAL");
    CHECK(two->events().back() == "closed:FAILED:NORMAL");
    REQUIRE(eventually([&] {
        return client_one.role().nClosed() == 1 && client_two.role().nClosed() == 1;
    }));
    CHECK(client_one.role().events().back() == "closed:CLOSED_THERE:ERROR");
    CHECK(client_two.role().events().back() == "closed:CLOSED_THERE:ERROR");
}

/******************************************************************************/
/**
 * The listener's endWork() lets go of the ends that have not ended (the shell's threads were stuck
 * past the grace, say): each tells its client rank that the run has ended, before the poll ends.
 * The server's end of rank 1 is started late on purpose, so that a test that joined the pool once
 * the clients are open, without waiting for the server's ends, fails every time.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE("MPI transport: the end of the listener's work tells the clients", "[courtier][mpi]") {
    constexpr auto SERVER_START_HOLD = 500ms;
    const auto world = std::make_shared<GMPIFakeWorld>(3);
    GMaster master(world);
    GClient client_one(world, 1);
    GClient client_two(world, 2);
    // The clients' ends open on the greeting, which goes out before the listener hands the peers
    // over; the server's end of rank 1 is started only after the hold (its open handler is then
    // posted to the pool), long after the clients are open.
    master.start([&](GRole &, GWirePeerId rank) {
        if(rank == 1) {
            std::this_thread::sleep_for(SERVER_START_HOLD);
        }
    });
    // The server's ends are open too: a handler still queued on the pool when it is joined never
    // runs, and the peer it holds would keep its role (rolesLetGo() below). The roles are looked
    // up inside the wait, so that the test holds none of them afterwards.
    const auto open_here = [&](GWirePeerId rank) {
        const auto role = master.role(rank);
        return role != nullptr && role->events().size() == 1;
    };
    REQUIRE(eventually([&] {
        return open_here(1) && open_here(2) && client_one.role().events().size() == 1 &&
               client_two.role().events().size() == 1;
    }));
    master.pool().join(); // no session runs: nobody closes the ends
    master.listener().endWork();
    REQUIRE(eventually([&] {
        return client_one.role().nClosed() == 1 && client_two.role().nClosed() == 1;
    }));
    CHECK(client_one.role().events().back() == "closed:CLOSED_THERE:RUN_ENDED");
    CHECK(client_two.role().events().back() == "closed:CLOSED_THERE:RUN_ENDED");
    CHECK(master.rolesLetGo());
}

/******************************************************************************/
/**
 * A stop whose bound is hit, then the end of the listener's work: the calls of on_peer not yet
 * made are dropped (the shell's threads have gone), and every client rank is still told that the
 * run has ended. Rank 1's on_peer is held past the stop's bound and past the start of endWork(),
 * so rank 2's call is the one that must not be made.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE(
    "MPI transport: the end of the listener's work after a stop whose bound was hit",
    "[courtier][mpi]"
) {
    // Longer than the stop's bound of one second, with a second's margin for endWork() to stop
    // the poll's context while rank 1's call still runs
    constexpr auto ON_PEER_HOLD = 2s;
    const auto world = std::make_shared<GMPIFakeWorld>(3);
    GMaster master(world);
    GClient client_one(world, 1);
    GClient client_two(world, 2);
    master.start([&](GRole &, GWirePeerId rank) {
        if(rank == 1) {
            std::this_thread::sleep_for(ON_PEER_HOLD);
        }
    });
    master.listener().stop(); // the bound is hit: rank 1's call has not returned
    master.pool().join();
    master.listener().endWork(); // joins the poll's thread once rank 1's call has returned
    CHECK(master.ranks() == std::set<GWirePeerId>{1});
    REQUIRE(eventually([&] {
        return client_one.role().nClosed() == 1 && client_two.role().nClosed() == 1;
    }));
    CHECK(client_one.role().events().back() == "closed:CLOSED_THERE:RUN_ENDED");
    CHECK(client_two.role().events().back() == "closed:CLOSED_THERE:RUN_ENDED");
}

/******************************************************************************/
/**
 * A rank whose session cannot be made (an exception in on_peer) is closed with an error at once,
 * also before its end was started; the other ranks are served.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE("MPI transport: a rank whose session cannot be made is told", "[courtier][mpi]") {
    const auto world = std::make_shared<GMPIFakeWorld>(3);
    GMaster master(world);
    GClient client_one(world, 1);
    GClient client_two(world, 2);
    master.start([](GRole &, GWirePeerId rank) {
        if(rank == 1) {
            throw std::runtime_error("the test cannot make this session");
        }
    });
    REQUIRE(eventually([&] { return client_one.role().nClosed() == 1; }));
    CHECK(client_one.role().events().back() == "closed:CLOSED_THERE:ERROR");
    REQUIRE(eventually([&] { return client_two.role().events().size() == 1; }));
    CHECK(client_two.role().events().front() == "open");
    CHECK(client_two.role().nClosed() == 0);
}

/******************************************************************************/
/**
 * The listener's stop() returns when every rank's peer has reached the shell (on_peer has
 * returned for each), so that a stop right after the start tells every rank; endWork() lets the
 * peers that have not ended go without on_closed.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE("MPI transport: the listener's stop and end", "[courtier][mpi]") {
    constexpr int N_RANKS = 9;
    const auto world = std::make_shared<GMPIFakeWorld>(N_RANKS);
    GMaster master(world);
    master.start([](GRole &, GWirePeerId) { std::this_thread::sleep_for(20ms); });
    master.listener().stop();
    CHECK(master.ranks().size() == static_cast<std::size_t>(N_RANKS - 1));

    const auto all_open = [&] {
        for(GWirePeerId rank = 1; rank < static_cast<GWirePeerId>(N_RANKS); ++rank) {
            const auto role = master.role(rank);
            if(role == nullptr || role->events().size() != 1) {
                return false;
            }
        }
        return true;
    };
    REQUIRE(eventually(all_open));
    master.pool().join();
    master.listener().endWork();
    CHECK(master.rolesLetGo());
    CHECK(master.listener().stopGrace() == 1s); // a constant: nothing waits for an answer
}

/******************************************************************************/
/**
 * The listener hands its peers over (on_peer) on the poll's thread, not on the shell's executor
 * (GListenerI::start()): while the one session thread is busy, every rank's session is made all
 * the same. The roles are told of the open on the session thread, once it is free again.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE(
    "MPI transport: the peers reach the shell while every session thread is busy",
    "[courtier][mpi]"
) {
    const auto world = std::make_shared<GMPIFakeWorld>(4);
    GMaster master(world, optionsWith(), 1);
    GClient one(world, 1);
    const GClient two(world, 2);
    const GClient three(world, 3);
    std::atomic<bool> holding{false};
    const auto release = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    boost::asio::post(master.pool().executor(), [&holding, release] {
        holding.store(true);
        std::ignore = release->wait_for(3 * PATIENCE); // longer than the check waits
    });
    REQUIRE(eventually([&] { return holding.load(); }));

    master.start();
    CHECK(eventually([&] { return master.ranks().size() == 3; }));
    const auto role = master.role(1);
    REQUIRE(role != nullptr);
    CHECK(role->events().empty()); // its handlers wait for the session thread
    release->count_down();

    REQUIRE(eventually([&] { return role->events().size() == 1; }));
    CHECK(role->events().front() == "open");
    REQUIRE(eventually([&] { return one.role().events().size() == 1; }));
    CHECK(one.role().events().front() == "open");
}

/******************************************************************************/
/** An MPI client has one connection for the whole run; cancel() keeps done from being called. */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE("MPI transport: the connector", "[courtier][mpi]") {
    const auto world = std::make_shared<GMPIFakeWorld>(2);
    GIoThreads pool(1);
    auto connector = std::make_unique<GMPIConnector>(world->calls(1), optionsWith());
    CHECK_FALSE(connector->reconnectable());

    SECTION("a second connect() reports no connection") {
        std::atomic<int> peers{0};
        std::atomic<int> refusals{0};
        const auto done = [&](const std::shared_ptr<GPeerI> &peer, std::string_view why) {
            if(peer) {
                peers.fetch_add(1);
                peer->start({});
            }
            else if(not why.empty()) {
                refusals.fetch_add(1);
            }
        };
        connector->connect(pool.executor(), done);
        connector->connect(pool.executor(), done);
        REQUIRE(eventually([&] { return peers.load() + refusals.load() == 2; }));
        CHECK(peers.load() == 1);
        CHECK(refusals.load() == 1);
    }

    SECTION("cancel() before the attempt is reported") {
        std::atomic<bool> called{false};
        const auto held = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
        boost::asio::post(pool.executor(), [held] { held->wait(); });
        connector->connect(pool.executor(), [&](const std::shared_ptr<GPeerI> &, std::string_view) {
            called.store(true);
        });
        connector->cancel();
        held->count_down();
        REQUIRE(
            flushed(pool.executor(), PATIENCE)
        ); // the report would have been posted before this
        CHECK_FALSE(called.load());
    }

    SECTION("the submitter's rank has no connector") {
        CHECK_THROWS(GMPIConnector(world->calls(0), optionsWith()));
    }

    pool.join();
    connector.reset();
}

/******************************************************************************/
/**
 * The poll of the submitter runs on a thread of its own: a session that takes longer over a message
 * than the poll's drain grace changes nothing for its client.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE("MPI transport: a slow session does not hold up the poll", "[courtier][mpi]") {
    // One session thread, held by rank 1's session while it handles a message: the poll has a
    // thread of its own, so rank 2's message is received meanwhile, and rank 1's close arrives.
    auto world = std::make_shared<GMPIFakeWorld>(3);
    GMPIPeerOptions options = optionsWith();
    GMaster master(world, options, 1);
    GClient one(world, 1, options);
    GClient two(world, 2, options);
    one.role().when_open = [](GRole &role) {
        role.send("M");
        role.close(GPeerClose::NORMAL);
    };
    std::atomic<bool> holding{false};
    const auto release = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    master.start([&holding, release](GRole &role, GWirePeerId rank) {
        if(rank == 1) {
            role.when_message = [&holding, release](GRole &, const std::string &) {
                holding.store(true);
                std::ignore = release->wait_for(3 * PATIENCE); // longer than the check waits
            };
        }
    });
    REQUIRE(eventually([&] { return holding.load(); }));
    REQUIRE(eventually([&] { return two.role().events().size() == 1; })); // open
    const auto received = world->counts(0).receives;
    boost::asio::post(two.executor(), [&two] { two.role().send("N"); });
    CHECK(eventually([&] { return world->counts(0).receives > received; }));
    release->count_down();

    REQUIRE(eventually([&] { return one.role().nClosed() == 1; }));
    CHECK(one.role().events().back() == "closed:CLOSED_HERE:NORMAL");
    const auto role = master.role(1);
    REQUIRE(role != nullptr);
    REQUIRE(eventually([&] { return role->nClosed() == 1; }));
    CHECK(
        role->events() == std::vector<std::string>{"open", "msg:M", "closed:CLOSED_THERE:NORMAL"}
    );
}

/******************************************************************************/
/**
 * A client's io context runs out of work once its end has ended and its sends have completed: the
 * poll's chain ends by itself (GPeerI.hpp, rule 7), and the role goes.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE(
    "MPI transport: a client's context runs out of work when its end has ended",
    "[courtier][mpi]"
) {
    const auto world = std::make_shared<GMPIFakeWorld>(2);
    GMaster master(world);
    master.start();

    GIoContext ctx; // no work guard
    auto connector = std::make_unique<GMPIConnector>(world->calls(1), optionsWith());
    auto role = makeRole();
    const std::weak_ptr<GRole> weak_role = role;
    connector->connect(
        ctx.get_executor(),
        [role](const std::shared_ptr<GPeerI> &peer, std::string_view) {
            role->when_open = [](GRole &self) { self.close(GPeerClose::NORMAL); };
            role->start(peer);
        }
    );
    role.reset();
    std::atomic<bool> returned{false};
    std::thread runner([&] {
        ctx.run();
        returned.store(true);
    });
    const bool ran_out = eventually([&] { return returned.load(); });
    if(not ran_out) {
        ctx.stop();
    }
    runner.join();
    CHECK(ran_out);
    CHECK(weak_role.expired());
    connector.reset();
}

/******************************************************************************/
/**
 * A submitter that never starts tells the clients that wait for its greeting that the run has ended;
 * they end without having been opened. Nothing waits for an answer: the announcement returns before
 * the stop grace, also when a rank never receives.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE("MPI transport: a listener that never starts announces the end", "[courtier][mpi]") {
    const bool all_there = GENERATE(true, false);
    auto world = std::make_shared<GMPIFakeWorld>(3);
    auto listener = std::make_unique<GMPIListener>(world->calls(0), optionsWith());
    GClient one(world, 1);
    std::unique_ptr<GClient> two;
    if(all_there) {
        two = std::make_unique<GClient>(world, 2);
    }
    REQUIRE(eventually([&] { return world->counts(1).probes > 0; })); // waits for the greeting

    const auto begin = std::chrono::steady_clock::now();
    listener->announceEndWithoutStart();
    const auto took = std::chrono::steady_clock::now() - begin;
    REQUIRE(eventually([&] { return one.role().nClosed() == 1; }));
    CHECK(one.role().events() == std::vector<std::string>{"closed:CLOSED_THERE:RUN_ENDED"});
    if(all_there) {
        REQUIRE(eventually([&] { return two->role().nClosed() == 1; }));
        CHECK(two->role().events() == std::vector<std::string>{"closed:CLOSED_THERE:RUN_ENDED"});
    }
    // rank 2, if it is not there, never receives: nothing waits for it beyond the drain
    CHECK(took < listener->stopGrace());
}

/******************************************************************************/
/**
 * A result longer than the client's MPI end can carry is returned as failed (the item comes back
 * flagged), and the client keeps its connection: handed to the end,
 * it would end the connection. Rank 1's end carries at most 2000 bytes, an item of 1000 numbers
 * about 8000; rank 2 serves normally.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE(
    "MPI transport: a result longer than the end can carry is returned as failed",
    "[courtier][mpi]"
) {
    using item_type = Gem::Courtier::GRandomNumberContainer;
    using client_type = Gem::Courtier::Consumers::GPeerClientT<item_type>;
    using Gem::Courtier::Consumers::GPeerClientOptions;
    const auto world = std::make_shared<GMPIFakeWorld>(3);
    Gem::Courtier::GPeerConsumerT<item_type> shell(
        "limit shell",
        std::make_unique<GMPIListener>(world->calls(0), optionsWith()),
        2,
        Gem::Common::SerializationMode::BINARY
    );
    shell.startServer();

    GMPIPeerOptions limited_options = optionsWith();
    limited_options.max_message_bytes = 2000;
    auto limited = std::make_shared<client_type>(
        std::make_unique<GMPIConnector>(world->calls(1), limited_options),
        GPeerClientOptions{.name = "limited"}
    );
    auto unlimited = std::make_shared<client_type>(
        std::make_unique<GMPIConnector>(world->calls(2), optionsWith()),
        GPeerClientOptions{.name = "unlimited"}
    );
    std::jthread run_limited([&limited] { limited->run(); });
    std::jthread run_unlimited([&unlimited] { unlimited->run(); });

    std::vector<std::unique_ptr<item_type>> items;
    items.reserve(20);
    for(int i = 0; i < 20; ++i) {
        items.push_back(std::make_unique<item_type>(1000));
    }
    shell.processBatch(std::span(items.data(), items.size()), Gem::Courtier::waitForAll());
    shell.stopServer();
    run_limited.join();
    run_unlimited.join();
    CHECK(limited->nProcessed() > 0); // it evaluated items and returned them as failed
    CHECK(
        limited->connectionEnd() == Gem::Courtier::Consumers::GPeerEnd::CLOSED_THERE
    ); // told the end
    CHECK_FALSE(limited->terminalErrorFlagged());
    CHECK(unlimited->nProcessed() > 0);
}

/******************************************************************************/
/**
 * A client's end waits for the greeting: without a submitter it never opens, and the client gives
 * up at its first-contact limit (--first_contact_limit); once greeted it is open, and the limit
 * no longer applies, however long the submitter has no work for it.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE(
    "MPI transport: a client waits for the greeting up to its first-contact limit",
    "[courtier][mpi]"
) {
    using client_type = Gem::Courtier::Consumers::GPeerClientT<Gem::Courtier::GFaultyContainer>;
    using Gem::Courtier::Consumers::GPeerClientOptions;
    auto world = std::make_shared<GMPIFakeWorld>(2);
    const auto make_client = [&world] {
        return std::make_shared<client_type>(
            std::make_unique<GMPIConnector>(world->calls(1), optionsWith()),
            GPeerClientOptions{.name = "greeting test", .first_contact_limit = 1s}
        );
    };

    SECTION("no submitter: the client gives up at the limit") {
        auto client = make_client();
        std::atomic<bool> returned{false};
        std::jthread runner([&] {
            client->run();
            returned.store(true);
        });
        CHECK(eventually([&] { return returned.load(); }));
        runner.join();
        CHECK(client->connections() == 0);
        CHECK(client->terminalErrorFlagged());
    }

    SECTION("greeted: the limit no longer applies") {
        Gem::Courtier::GPeerConsumerT<Gem::Courtier::GFaultyContainer> shell(
            "greeting shell",
            std::make_unique<GMPIListener>(world->calls(0), optionsWith()),
            1,
            Gem::Common::SerializationMode::BINARY
        );
        shell.startServer();
        auto client = make_client();
        std::atomic<bool> returned{false};
        std::jthread runner([&] {
            client->run();
            returned.store(true);
        });
        REQUIRE(eventually([&] { return shell.connectedClients() == 1U; })); // greeted, it asks
        // Past the limit, and past two halt polls that look at it, the client still waits
        std::this_thread::sleep_for(1s + 2 * Gem::Courtier::CLIENT_HALT_POLL_INTERVAL + 500ms);
        CHECK_FALSE(returned.load());
        shell.stopServer();
        CHECK(eventually([&] { return returned.load(); }));
        runner.join();
        CHECK(client->connectionEnd() == Gem::Courtier::Consumers::GPeerEnd::CLOSED_THERE);
        CHECK_FALSE(client->terminalErrorFlagged());
    }
}

/******************************************************************************/
/**
 * A communicator of the submitter's rank alone has no client rank, and an MPI job keeps its ranks:
 * the listener refuses to start, with a text that says what is missing and how the program is
 * started, instead of waiting for ever; the shell's startServer() passes the refusal on, and the
 * shell stops without anything to tell.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE("MPI transport: a communicator of one rank is refused at the start", "[courtier][mpi]") {
    const auto world = std::make_shared<GMPIFakeWorld>(1);
    const auto refusal = [](const std::function<void()> &start) {
        try {
            start();
        }
        catch(const std::exception &e) {
            return std::string{e.what()};
        }
        return std::string{};
    };

    SECTION("the listener") {
        GMPIListener listener(world->calls(0), optionsWith());
        GIoThreads pool(1);
        const std::string what = refusal([&] {
            listener.start(pool.executor(), [](const std::shared_ptr<GPeerI> &, GWirePeerId) {});
        });
        CHECK(what.contains("has no client rank"));
        CHECK(what.contains("at least two processes"));
        pool.join();
    }

    SECTION("the shell") {
        Gem::Courtier::GPeerConsumerT<Gem::Courtier::GFaultyContainer> shell(
            "one-rank shell",
            std::make_unique<GMPIListener>(world->calls(0), optionsWith()),
            1,
            Gem::Common::SerializationMode::BINARY
        );
        const auto begin = std::chrono::steady_clock::now();
        const std::string what = refusal([&] { shell.startServer(); });
        CHECK(what.contains("has no client rank"));
        shell.stopServer();
        CHECK(std::chrono::steady_clock::now() - begin < PATIENCE);
    }
}

/******************************************************************************/
/**
 * The signs of life on the ends: the submitter's end of a rank that has been heard from and then
 * neither sends nor receives ends as SILENT after more than two intervals and at most three (and a
 * margin); the loss is noted with the calls, and the rank is sent a close that says ERROR, which it
 * reads when it runs again.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size) -- linear; Catch2 macros count
TEST_CASE("MPI transport: the end of a rank that falls silent ends as SILENT", "[courtier][mpi]") {
    // Intervals long enough that a loaded host or a sanitizer build ends the silence within one
    // more of them
    constexpr auto INTERVAL = 500ms;
    constexpr auto MARGIN = INTERVAL;
    const auto world = std::make_shared<GMPIFakeWorld>(2);
    GMPIPeerOptions options = optionsWith();
    options.poll.keep_alive = INTERVAL;
    GMaster master(world, options);
    GClient client(world, 1); // without an interval of its own: it sends nothing by itself
    master.start();
    REQUIRE(eventually([&] {
        const auto role = master.role(1);
        return role != nullptr && role->events().size() == 1 && client.role().events().size() == 1;
    }));
    const auto role = master.role(1);

    // The client's role says one thing and then nothing; then its rank does not run at all
    const auto spoke_at = std::chrono::steady_clock::now();
    boost::asio::post(client.executor(), [&client] { client.role().send("a last word"); });
    GExecutorHold stopped(client.executor());
    REQUIRE(eventually([&] { return role->nClosed() == 1; }));
    const auto silent_after = std::chrono::steady_clock::now() - spoke_at;
    CHECK(
        role->events() ==
        std::vector<std::string>{"open", "msg:a last word", "closed:SILENT:NORMAL"}
    );
    CHECK(silent_after > 2 * INTERVAL);
    CHECK(silent_after <= 3 * INTERVAL + MARGIN);
    CHECK(world->lostRanks(0) == std::vector<int>{1});
    const auto tags = world->waitingTags(1);
    CHECK(std::ranges::find(tags, Gem::Courtier::TAG_PEER_CLOSE) != tags.end());

    stopped.release();
    REQUIRE(eventually([&] { return client.role().nClosed() == 1; }));
    CHECK(client.role().events().back() == "closed:CLOSED_THERE:ERROR");
}

/******************************************************************************/
/**
 * An MPI job keeps its ranks: the listener, and the server through it, knows how many clients there
 * can be before the first has connected.
 */
TEST_CASE("MPI transport: the listener knows how many clients there can be", "[courtier][mpi]") {
    const auto world = std::make_shared<GMPIFakeWorld>(3);
    const GMPIListener listener(world->calls(0), optionsWith());
    CHECK(listener.maxClients() == std::optional<std::size_t>(2));
    const Gem::Courtier::GPeerConsumerT<Gem::Courtier::GFaultyContainer> shell(
        "three-rank shell",
        std::make_unique<GMPIListener>(world->calls(0), optionsWith()),
        1,
        Gem::Common::SerializationMode::BINARY
    );
    CHECK(shell.maxClients() == std::optional<std::size_t>(2));
}

/******************************************************************************/
/** The listener names the poll's keep-alive interval to its clients (0: none). */
TEST_CASE("MPI transport: the listener names the keep-alive interval", "[courtier][mpi]") {
    const auto world = std::make_shared<GMPIFakeWorld>(2);
    const GMPIListener without(world->calls(0), optionsWith());
    CHECK(without.keepAlive() == 0ms);
    GMPIPeerOptions options = optionsWith();
    options.poll.keep_alive = 1500ms;
    const GMPIListener with(world->calls(0), options);
    CHECK(with.keepAlive() == 1500ms);
}
/******************************************************************************/
/**
 * What an end that waits for its greeting is sent before it -- a message of the role, a message
 * with a tag the transport does not know -- is dropped with a warning that names it: neither reaches
 * the role, and the end opens all the same when the greeting comes.
 */
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- linear; Catch2 macros count
TEST_CASE("MPI transport: what comes before the greeting is dropped and named", "[courtier][mpi]") {
    const auto log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const Gem::Common::GScopeExitT reset_log([] { GEM_LOGGER.resetLogTargets(); });
    constexpr int UNKNOWN_TAG = 4711;
    const auto world = std::make_shared<GMPIFakeWorld>(2);
    GMaster master(world);
    GClient one(world, 1);

    world->inject(0, 1, Gem::Courtier::TAG_PEER_MESSAGE, "too early");
    world->inject(0, 1, UNKNOWN_TAG, "of no tag");
    REQUIRE(eventually([&] {
        return not log->messagesWith(
                          {"a message from rank 0 that came before the greeting was dropped"}
               )
                       .empty() &&
               not log->messagesWith(
                          {"a message with the unknown tag 4711 from rank 0 was dropped"}
               )
                       .empty();
    }));
    REQUIRE(flushed(one.executor(), PATIENCE));
    CHECK(one.role().events().empty());

    master.start();
    REQUIRE(eventually([&] { return not one.role().events().empty(); }));
    REQUIRE(flushed(one.executor(), PATIENCE));
    CHECK(one.role().events() == std::vector<std::string>{"open"});
}

/******************************************************************************/
/** A listener is refused without calls to MPI, and a second start of it is refused. */
TEST_CASE(
    "MPI transport: a listener without calls or started twice is refused",
    "[courtier][mpi]"
) {
    std::string what;
    try {
        GMPIListener without_calls(nullptr, optionsWith());
    }
    catch(const std::exception &e) {
        what = e.what();
    }
    CHECK(what.contains("No calls to MPI were given"));

    const auto world = std::make_shared<GMPIFakeWorld>(2);
    GMaster master(world);
    master.start();
    what.clear();
    try {
        master.listener().start(
            master.pool().executor(),
            [](const std::shared_ptr<GPeerI> &, GWirePeerId) {}
        );
    }
    catch(const std::exception &e) {
        what = e.what();
    }
    CHECK(what.contains("The listener has been started before"));
}

/******************************************************************************/
/**
 * What reaches an end before it can handle it waits, and is handled in the order it came: messages
 * before the start of the submitter's end, and on a client's end the greeting, the messages behind
 * it and the close. Nothing of it may be lost, or the role waits for ever.
 */
TEST_CASE("MPI transport: what arrives before the start waits for it", "[courtier][mpi]") {
    using Gem::Courtier::Consumers::GMPIPeer;
    using Gem::Courtier::Consumers::GMPIPollCore;
    boost::asio::io_context ctx;
    const auto make_end = [&ctx](GMPIPeer::GOpening opening) {
        return std::make_shared<GMPIPeer>(
            std::weak_ptr<GMPIPollCore>{},
            ctx.get_executor(),
            1,
            opening,
            optionsWith()
        );
    };
    const auto role = makeRole();
    SECTION("the submitter's end") {
        const auto end = make_end(GMPIPeer::GOpening::AT_START);
        for(const char *const text : {"one", "two", "three"}) {
            end->received(Gem::Courtier::TAG_PEER_MESSAGE, text);
        }
        CHECK(role->events().empty());
        role->start(end);
        ctx.run();
        CHECK(
            role->events() == std::vector<std::string>{"open", "msg:one", "msg:two", "msg:three"}
        );
        end->abort();
    }
    SECTION("a client's end, up to the close") {
        const auto end = make_end(GMPIPeer::GOpening::AT_GREETING);
        end->received(Gem::Courtier::TAG_PEER_OPEN, "");
        end->received(Gem::Courtier::TAG_PEER_MESSAGE, "one");
        end->received(Gem::Courtier::TAG_PEER_CLOSE, "");
        end->received(Gem::Courtier::TAG_PEER_MESSAGE, "after the close");
        role->start(end);
        ctx.run();
        CHECK(
            role->events() ==
            std::vector<std::string>{"open", "msg:one", "closed:CLOSED_THERE:NORMAL"}
        );
        CHECK(end->ended());
    }
}

/******************************************************************************/
/**
 * The two ways an end ends without a close of its role. abort(): the role is told, once, and
 * nothing after it. discard(), when the poll lets go of the end: the role is let go without a word.
 */
TEST_CASE("MPI transport: an end that is aborted or let go is over", "[courtier][mpi]") {
    using Gem::Courtier::Consumers::GMPIPeer;
    using Gem::Courtier::Consumers::GMPIPollCore;
    boost::asio::io_context ctx;
    const auto end = std::make_shared<GMPIPeer>(
        std::weak_ptr<GMPIPollCore>{},
        ctx.get_executor(),
        1,
        GMPIPeer::GOpening::AT_START,
        optionsWith()
    );
    const auto role = makeRole();
    role->start(end);
    ctx.run();
    ctx.restart();
    REQUIRE(role->events() == std::vector<std::string>{"open"});
    REQUIRE(role.use_count() > 1); // the end holds its role

    std::vector<std::string> expected{"open"};
    SECTION("abort()") {
        end->abort();
        expected.emplace_back("closed:CLOSED_HERE:NORMAL");
    }
    SECTION("abort() twice, and a close after it") {
        end->abort();
        end->abort();
        end->close(GPeerClose::ERROR);
        expected.emplace_back("closed:CLOSED_HERE:NORMAL");
    }
    SECTION("discard()") {
        end->discard();
    }
    end->received(Gem::Courtier::TAG_PEER_MESSAGE, "too late");
    ctx.run();
    CHECK(role->events() == expected);
    CHECK(end->ended());
    CHECK(role.use_count() == 1); // the role is let go
}
