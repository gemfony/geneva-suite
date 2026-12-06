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

// The MPI poll (GMPIPollCore) on the in-memory stand-in for MPI of GMPIFakeCalls.hpp: in one
// process, under ThreadSanitizer, without mpirun.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/strand.hpp>

#include "GInProcessTestSupport.hpp"
#include "GMPIFakeCalls.hpp"
#include "common/concurrency/GThreadGroup.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/transport/GIoContext.hpp"
#include "courtier/transport/GMPIPollCore.hpp"
#include "courtier/transport/GPeerI.hpp" // makeMessage()

using Gem::Common::Concurrency::GThreadGroup;
using Gem::Common::Testing::eventually;
using Gem::Courtier::Consumers::GIoContext;
using Gem::Courtier::Consumers::GMPIPollCore;
using Gem::Courtier::Consumers::GMPIPollReceiverI;
using Gem::Courtier::Consumers::GMPIPollTiming;
using Gem::Courtier::Consumers::makeMessage;
using Gem::Courtier::Tests::GExecutorHold;
using Gem::Courtier::Tests::GMPIFakeWorld;

using namespace std::chrono_literals;

namespace {

using clock_type = std::chrono::steady_clock;

/******************************************************************************/
/** @brief An io context with threads of its own, which can be stopped and then shut down */
class GThreads {
public:
    /** @brief @param n_threads How many threads run the context */
    explicit GThreads(std::size_t n_threads) {
        for(std::size_t i = 0; i < n_threads; ++i) {
            threads_.create_thread([this] {
                // An exception that leaves run() is counted, not let end the process
                try {
                    ctx_.run();
                }
                catch(...) {
                    escaped_.fetch_add(1);
                }
            });
        }
    }
    /** @brief Stops and joins, if that has not been done */
    ~GThreads() {
        this->join();
    }
    GThreads(const GThreads &) = delete;
    GThreads(GThreads &&) = delete;
    GThreads &operator=(const GThreads &) = delete;
    GThreads &operator=(GThreads &&) = delete;

    /** @brief @return The executor of the context */
    boost::asio::any_io_executor executor() {
        return ctx_.get_executor();
    }

    /** @brief Stops the context and joins its threads: no handler runs afterwards */
    void join() {
        guard_.reset();
        ctx_.stop();
        threads_.join_all();
    }

    /** @brief Destroys the pending handlers; after join() */
    void shutdown() {
        ctx_.shutdown();
    }

    /** @brief @return How many exceptions have left run() */
    int escaped() const {
        return escaped_.load();
    }

private:
    std::atomic<int> escaped_{0}; ///< Exceptions that have left run()
    GIoContext ctx_;              ///< The context
    boost::asio::executor_work_guard<GIoContext::executor_type> guard_ =
        boost::asio::make_work_guard(ctx_);
    GThreadGroup threads_; ///< Its threads
};

/******************************************************************************/
/**
 * @brief Ends a test's poll in the order its owner would: no handler runs, shutdown(), the pending
 * handlers go, then the poll
 * @return What shutdown() gave up
 */
std::size_t
finish(std::shared_ptr<GMPIPollCore> &core, std::initializer_list<GThreads *> contexts) {
    for(auto *threads : contexts) {
        threads->join();
    }
    const std::size_t given_up = core->shutdown();
    for(auto *threads : contexts) {
        threads->shutdown();
    }
    core.reset();
    return given_up;
}

/******************************************************************************/
/** @brief A receiver that records what it gets, on a strand of the executor it is given */
class GReceiver final : public GMPIPollReceiverI {
public:
    using on_message_type = std::function<void(int, const std::string &)>;

    /**
     * @brief @param executor Where the strand is made @param on_message Called for every message
     * before it is recorded
     */
    explicit GReceiver(
        const boost::asio::any_io_executor &executor,
        on_message_type on_message = {}
    )
      : strand_(boost::asio::make_strand(executor))
      , on_message_(std::move(on_message)) { /* nothing */
    }

    boost::asio::any_io_executor executor() override {
        return strand_;
    }

    void received(int tag, std::string &&message) override {
        if(on_message_) {
            on_message_(tag, message);
        }
        const std::scoped_lock lock(mutex_);
        messages_.emplace_back(tag, std::move(message));
    }

    void discard() override {
        discards_.fetch_add(1);
    }

    void pollFailed(const std::string &reason) override {
        const std::scoped_lock lock(mutex_);
        failures_.push_back(reason);
        messages_at_failure_ = messages_.size();
    }

    void silent() override {
        silents_.fetch_add(1);
    }

    /** @brief @return How often silent() was called */
    int silents() const {
        return silents_.load();
    }

    /** @brief @return The reasons pollFailed() was called with */
    std::vector<std::string> failures() const {
        const std::scoped_lock lock(mutex_);
        return failures_;
    }

    /** @brief @return How many messages had arrived when pollFailed() was called */
    std::size_t messagesAtFailure() const {
        const std::scoped_lock lock(mutex_);
        return messages_at_failure_;
    }

    /** @brief @return What arrived so far, in order */
    std::vector<std::pair<int, std::string>> messages() const {
        const std::scoped_lock lock(mutex_);
        return messages_;
    }

    /** @brief @return How many messages arrived so far */
    std::size_t count() const {
        const std::scoped_lock lock(mutex_);
        return messages_.size();
    }

    /** @brief @return How often discard() was called */
    int discards() const {
        return discards_.load();
    }

private:
    boost::asio::strand<boost::asio::any_io_executor> strand_;
    on_message_type on_message_;
    mutable std::mutex mutex_;
    std::vector<std::pair<int, std::string>> messages_;
    std::vector<std::string> failures_;
    std::size_t messages_at_failure_ = 0;
    std::atomic<int> discards_{0};
    std::atomic<int> silents_{0};
};

} /* anonymous namespace */

/******************************************************************************/
TEST_CASE("The defaults of the poll's timing are the constants and an unusable timing is refused") {
    const GMPIPollTiming timing;
    CHECK(timing.pause_min == Gem::Courtier::MPI_PEER_POLL_PAUSE_MIN);
    CHECK(timing.pause_max == Gem::Courtier::MPI_PEER_POLL_PAUSE_MAX);
    CHECK(timing.rounds == 16);
    CHECK(timing.drain_grace == Gem::Courtier::MPI_PEER_DRAIN_GRACE);
    CHECK(Gem::Courtier::MPI_PEER_POLL_PAUSE_MIN == 50us);
    CHECK(Gem::Courtier::MPI_PEER_POLL_PAUSE_MAX == 1ms);
    CHECK(Gem::Courtier::MPI_PEER_DRAIN_GRACE == 2s);

    const auto world = std::make_shared<GMPIFakeWorld>(2);
    GThreads threads(1);
    CHECK_THROWS(std::make_shared<GMPIPollCore>(nullptr, threads.executor()));
    CHECK_THROWS(
        std::make_shared<GMPIPollCore>(
            world->calls(0),
            threads.executor(),
            GMPIPollTiming{.pause_min = 0us}
        )
    );
    CHECK_THROWS(
        std::make_shared<GMPIPollCore>(
            world->calls(0),
            threads.executor(),
            GMPIPollTiming{.pause_min = 2ms, .pause_max = 1ms}
        )
    );
    CHECK_THROWS(
        std::make_shared<GMPIPollCore>(
            world->calls(0),
            threads.executor(),
            GMPIPollTiming{.rounds = 0}
        )
    );
}

/******************************************************************************/
TEST_CASE("Receivers are added before the start and one per rank of the communicator") {
    const auto world = std::make_shared<GMPIFakeWorld>(3);
    GThreads threads(1);
    auto core = std::make_shared<GMPIPollCore>(world->calls(0), threads.executor());

    CHECK_THROWS(core->addReceiver(3, std::make_shared<GReceiver>(threads.executor())));
    CHECK_THROWS(core->addReceiver(-1, std::make_shared<GReceiver>(threads.executor())));
    CHECK_THROWS(core->addReceiver(1, nullptr));
    core->addReceiver(1, std::make_shared<GReceiver>(threads.executor()));
    CHECK_THROWS(core->addReceiver(1, std::make_shared<GReceiver>(threads.executor())));
    core->start();
    CHECK_THROWS(core->addReceiver(2, std::make_shared<GReceiver>(threads.executor())));
    CHECK_THROWS(core->startSend(3, Gem::Courtier::TAG_PEER_MESSAGE, makeMessage("x")));

    std::ignore = finish(core, {&threads});
    CHECK(world->violations().empty());
}

/******************************************************************************/
TEST_CASE(
    "The messages of one rank reach its receiver in the order they were sent whatever their tags"
) {
    constexpr int N_MESSAGES = 400;
    const auto world = std::make_shared<GMPIFakeWorld>(3);
    GThreads poll_threads(4);
    GThreads receiver_threads(4);
    auto core = std::make_shared<GMPIPollCore>(world->calls(0), poll_threads.executor());
    auto from_1 = std::make_shared<GReceiver>(receiver_threads.executor());
    auto from_2 = std::make_shared<GReceiver>(receiver_threads.executor());
    core->addReceiver(1, from_1);
    core->addReceiver(2, from_2);
    core->start();

    // Three tags in turn; every seventh message is empty.
    std::vector<std::pair<int, std::string>> expected;
    expected.reserve(N_MESSAGES);
    for(int i = 0; i < N_MESSAGES; ++i) {
        expected.emplace_back(50 + (i % 3), i % 7 == 0 ? std::string{} : std::to_string(i));
    }
    for(int i = 0; i < N_MESSAGES; ++i) {
        const auto &[tag, text] = expected[static_cast<std::size_t>(i)];
        world->inject(1, 0, tag, text);
        world->inject(2, 0, tag, text);
    }

    REQUIRE(eventually(
        [&] { return from_1->count() == N_MESSAGES && from_2->count() == N_MESSAGES; },
        20s
    ));
    std::ignore = finish(core, {&poll_threads, &receiver_threads});
    CHECK(from_1->messages() == expected);
    CHECK(from_2->messages() == expected);
    CHECK(world->violations().empty());
}

/******************************************************************************/
TEST_CASE("A send during the longest pause is followed by a look within a bound") {
    // A pause of 30 s: without the kick of the send, the next look would come 30 s later.
    auto world = std::make_shared<GMPIFakeWorld>(2);
    GThreads threads(1);
    auto core = std::make_shared<GMPIPollCore>(
        world->calls(1),
        threads.executor(),
        GMPIPollTiming{.pause_min = 30s, .pause_max = 30s}
    );
    core->addReceiver(0, std::make_shared<GReceiver>(threads.executor()));
    core->start();

    REQUIRE(eventually([&] { return world->counts(1).probes >= 1; }, 5s));
    std::this_thread::sleep_for(100ms); // the chain sleeps now
    const auto probes_before = world->counts(1).probes;
    REQUIRE(probes_before == 1);

    const auto sent_at = clock_type::now();
    core->startSend(0, 50, makeMessage("a request"));
    const bool looked = eventually([&] { return world->counts(1).probes > probes_before; }, 5s);
    const auto took = clock_type::now() - sent_at;
    INFO(
        "the next look came after "
        << std::chrono::duration_cast<std::chrono::milliseconds>(took).count() << " ms"
    );
    CHECK(looked);

    std::ignore = finish(core, {&threads});
    CHECK(world->violations().empty());
}

/******************************************************************************/
TEST_CASE("Without traffic the pause grows to its upper bound and the poll keeps looking") {
    auto world = std::make_shared<GMPIFakeWorld>(2);
    GThreads threads(1);
    auto core = std::make_shared<GMPIPollCore>(world->calls(1), threads.executor());
    core->addReceiver(0, std::make_shared<GReceiver>(threads.executor()));
    core->start();

    REQUIRE(eventually([&] { return world->counts(1).probes >= 1; }, 5s));
    const auto probes_before = world->counts(1).probes;
    std::this_thread::sleep_for(300ms);
    const auto probes = world->counts(1).probes - probes_before;
    std::ignore = finish(core, {&threads});

    // One look per millisecond at most once the pause has grown (it takes five looks to get there);
    // a pause that stays at 50 us would look about 6000 times.
    INFO("looks in 300 ms: " << probes);
    CHECK(probes <= 450);
    CHECK(probes >= 10);
}

/******************************************************************************/
TEST_CASE(
    "A send that never completes ends the chain the drain grace after the last receiver and is "
    "given up"
) {
    constexpr auto GRACE = 300ms;
    const auto world = std::make_shared<GMPIFakeWorld>(2);
    world->swallow(0); // rank 0 receives nothing
    GIoContext io;
    const auto core = std::make_shared<GMPIPollCore>(
        world->calls(1),
        io.get_executor(),
        GMPIPollTiming{.drain_grace = GRACE}
    );
    core->addReceiver(0, std::make_shared<GReceiver>(io.get_executor()));
    core->start();
    core->startSend(0, 50, makeMessage(std::string(1000, 'x')));
    core->receiverEnded(0);

    // As on a client: run() returns when the chain has ended.
    std::atomic<bool> returned{false};
    const auto started_at = clock_type::now();
    std::atomic<clock_type::duration> took{};
    GThreadGroup thread;
    thread.create_thread([&] {
        io.run();
        took.store(clock_type::now() - started_at);
        returned.store(true);
    });
    const bool ended = eventually([&] { return returned.load(); }, 10s);
    if(not ended) {
        io.stop();
    }
    thread.join_all();
    REQUIRE(ended);
    CHECK(took.load() >= GRACE - 20ms);

    const std::size_t given_up = core->shutdown();
    io.shutdown();
    CHECK(given_up == 1);
    CHECK(world->counts(1).given_up == 1);
    CHECK(world->sendsUnderWay() == 0);
    CHECK(world->violations().empty());
}

/******************************************************************************/
TEST_CASE("Two ends that answer each other drain and their runs return without the grace") {
    // The grace is long, so a run that returns quickly has not waited for it.
    const auto world = std::make_shared<GMPIFakeWorld>(2);
    const GMPIPollTiming timing{.drain_grace = 30s};
    GIoContext master_io;
    GIoContext client_io;
    const auto master =
        std::make_shared<GMPIPollCore>(world->calls(0), master_io.get_executor(), timing);
    const auto client =
        std::make_shared<GMPIPollCore>(world->calls(1), client_io.get_executor(), timing);
    const std::weak_ptr<GMPIPollCore> master_weak = master;
    const std::weak_ptr<GMPIPollCore> client_weak = client;

    // The master answers and ends; the client ends when it has the answer.
    master->addReceiver(
        1,
        std::make_shared<GReceiver>(
            master_io.get_executor(),
            [master_weak](int, const std::string &) {
                if(const auto core = master_weak.lock()) {
                    core->startSend(1, 50, makeMessage("an answer"));
                    core->receiverEnded(1);
                }
            }
        )
    );
    client->addReceiver(
        0,
        std::make_shared<GReceiver>(
            client_io.get_executor(),
            [client_weak](int, const std::string &) {
                if(const auto core = client_weak.lock()) {
                    core->receiverEnded(0);
                }
            }
        )
    );
    master->start();
    client->start();
    client->startSend(0, 50, makeMessage("a request"));

    std::atomic<int> returned{0};
    GThreadGroup threads;
    threads.create_thread([&] {
        master_io.run();
        returned.fetch_add(1);
    });
    threads.create_thread([&] {
        client_io.run();
        returned.fetch_add(1);
    });
    const bool ended = eventually([&] { return returned.load() == 2; }, 10s);
    if(not ended) {
        master_io.stop();
        client_io.stop();
    }
    threads.join_all();
    REQUIRE(ended);
    CHECK(master->shutdown() == 0);
    CHECK(client->shutdown() == 0);
    master_io.shutdown();
    client_io.shutdown();
    CHECK(world->counts(0).receives == 1);
    CHECK(world->counts(1).receives == 1);
    CHECK(world->sendsUnderWay() == 0);
    CHECK(world->violations().empty());
}

/******************************************************************************/
TEST_CASE("A receiver that takes long does not hold up the poll") {
    // As on a master: the poll on a context of its own, the receivers on another one with a single
    // thread, which the first message blocks.
    constexpr auto BLOCK = 600ms;
    auto world = std::make_shared<GMPIFakeWorld>(3);
    GThreads poll_thread(1);
    GThreads receiver_thread(1);
    auto core = std::make_shared<GMPIPollCore>(world->calls(0), poll_thread.executor());
    std::atomic<bool> blocking{false};
    core->addReceiver(
        1,
        std::make_shared<GReceiver>(
            receiver_thread.executor(),
            [&blocking, BLOCK](int, const std::string &) {
                blocking.store(true);
                std::this_thread::sleep_for(BLOCK);
                blocking.store(false);
            }
        )
    );
    auto from_2 = std::make_shared<GReceiver>(receiver_thread.executor());
    core->addReceiver(2, from_2);
    core->start();

    world->inject(1, 0, 50, "a slow one");
    REQUIRE(eventually([&] { return blocking.load(); }, 5s));
    const auto blocked_at = clock_type::now();
    for(int i = 0; i < 10; ++i) {
        world->inject(2, 0, 50, std::to_string(i));
    }
    const bool all_received =
        eventually([&] { return world->counts(0).receives == 11; }, BLOCK / 2);
    const bool still_blocking = blocking.load() && clock_type::now() - blocked_at < BLOCK;
    CHECK(all_received);
    CHECK(still_blocking);

    REQUIRE(eventually([&] { return from_2->count() == 10; }, 5s));
    std::ignore = finish(core, {&poll_thread, &receiver_thread});
    CHECK(world->violations().empty());
}

/******************************************************************************/
TEST_CASE("The fake MPI notices a second receiver") {
    const auto world = std::make_shared<GMPIFakeWorld>(2);
    world->inject(1, 0, 50, "one");
    auto calls = world->calls(0);
    GThreadGroup other;
    other.create_thread([&calls] { REQUIRE(calls->probe().has_value()); });
    other.join_all();
    // The other thread's probe has not been followed by its receive: this probe is a second receiver.
    std::ignore = calls->probe();
    CHECK_FALSE(world->violations().empty());
}

/******************************************************************************/
TEST_CASE("Only one chain receives also on an executor with several threads and with many sends") {
    constexpr int N_PER_RANK = 600;
    const auto world = std::make_shared<GMPIFakeWorld>(4);
    GThreads poll_threads(4);
    GThreads receiver_threads(4);
    auto core = std::make_shared<GMPIPollCore>(world->calls(0), poll_threads.executor());
    const std::weak_ptr<GMPIPollCore> weak = core;
    std::vector<std::shared_ptr<GReceiver>> receivers;
    for(int rank = 1; rank < 4; ++rank) {
        // Every message is answered: many sends, each with its kick.
        receivers.push_back(
            std::make_shared<GReceiver>(
                receiver_threads.executor(),
                [weak, rank](int, const std::string &) {
                    if(const auto c = weak.lock()) {
                        c->startSend(rank, 50, makeMessage("an answer"));
                    }
                }
            )
        );
        core->addReceiver(rank, receivers.back());
    }
    core->start();
    for(int i = 0; i < N_PER_RANK; ++i) {
        for(int rank = 1; rank < 4; ++rank) {
            world->inject(rank, 0, 50, std::to_string(i));
        }
    }
    REQUIRE(eventually(
        [&] {
            return receivers[0]->count() == N_PER_RANK && receivers[1]->count() == N_PER_RANK &&
                   receivers[2]->count() == N_PER_RANK;
        },
        20s
    ));
    std::ignore = finish(core, {&poll_threads, &receiver_threads});
    const auto violations = world->violations();
    INFO("first violation: " << (violations.empty() ? std::string{"none"} : violations.front()));
    CHECK(violations.empty());
}

/******************************************************************************/
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one linear scenario; the count comes from the assertion macros
TEST_CASE("shutdown() gives up what has not completed and lets go of every receiver once") {
    auto world = std::make_shared<GMPIFakeWorld>(3);
    world->swallow(2);
    GThreads threads(1);
    auto core = std::make_shared<GMPIPollCore>(world->calls(0), threads.executor());
    const auto one = std::make_shared<GReceiver>(threads.executor());
    const auto two = std::make_shared<GReceiver>(threads.executor());
    core->addReceiver(1, one);
    core->addReceiver(2, two);
    core->start();
    core->startSend(1, 50, makeMessage("never read")); // rank 1 has nobody that receives
    core->startSend(2, 50, makeMessage("swallowed"));
    REQUIRE(eventually([&] { return world->counts(0).probes >= 2; }, 5s));

    threads.join();
    CHECK(core->shutdown() == 2);
    CHECK(one->discards() == 1);
    CHECK(two->discards() == 1);
    CHECK(world->counts(0).given_up == 2);
    CHECK(world->sendsUnderWay() == 0);
    CHECK(world->waiting(1) == 0); // the cancel took the message back

    CHECK(core->shutdown() == 0);
    CHECK(one->discards() == 1);
    core->startSend(1, 50, makeMessage("too late"));
    CHECK(world->counts(0).sends == 2);

    threads.shutdown();
    core.reset();
    CHECK(world->violations().empty());
}

/******************************************************************************/
TEST_CASE("Messages sent back to back are kept and not copied until their sends are over") {
    // The poll sends the bytes of the shared message it is given, without a copy, and keeps a share
    // of it until the send is over: a sender may let go of its own share right after startSend().
    // The stand-in for MPI reads the bytes only when the other rank receives them, so a message that
    // went too early would arrive changed (or be read after it was freed: ASan, TSan).
    const auto world = std::make_shared<GMPIFakeWorld>(2);
    GThreads threads(2);
    auto sender = std::make_shared<GMPIPollCore>(world->calls(1), threads.executor());
    auto receiver_core = std::make_shared<GMPIPollCore>(world->calls(0), threads.executor());
    auto receiver = std::make_shared<GReceiver>(threads.executor());
    sender->addReceiver(0, std::make_shared<GReceiver>(threads.executor()));
    receiver_core->addReceiver(1, receiver);
    sender->start();

    // Empty ones, short ones (whose bytes a std::string keeps inside itself) and long ones
    std::vector<std::string> texts;
    texts.reserve(12);
    for(std::size_t i = 0; i < 12; ++i) {
        texts.push_back(
            i % 3 == 0 ? std::string{}
                       : std::string(
                             i % 3 == 1 ? 5 : 100000 + i,
                             static_cast<char>('a' + static_cast<int>(i))
                         )
        );
    }
    std::vector<std::weak_ptr<const std::string>> sent;
    for(const auto &text : texts) {
        auto message = makeMessage(text);
        sent.push_back(message);
        sender->startSend(0, 50, message);
        message.reset(); // the sender lets go at once
    }
    // Nothing has been received yet: the poll holds every message itself (it made no copy)
    CHECK(std::ranges::none_of(sent, [](const auto &weak) { return weak.expired(); }));

    receiver_core->start();
    REQUIRE(eventually([&] { return receiver->count() == texts.size(); }, 10s));
    const auto arrived = receiver->messages();
    for(std::size_t i = 0; i < texts.size(); ++i) {
        CHECK(arrived[i].first == 50);
        CHECK(arrived[i].second == texts[i]);
    }
    // Once the sends are over, the poll lets go of the messages
    CHECK(eventually(
        [&] { return std::ranges::all_of(sent, [](const auto &weak) { return weak.expired(); }); },
        10s
    ));

    threads.join();
    CHECK(sender->shutdown() == 0);
    CHECK(receiver_core->shutdown() == 0);
    threads.shutdown();
    sender.reset();
    receiver_core.reset();
    CHECK(world->sendsUnderWay() == 0);
    CHECK(world->violations().empty());
}

/******************************************************************************/
TEST_CASE("A message from a rank without a receiver is received and dropped") {
    auto world = std::make_shared<GMPIFakeWorld>(3);
    GThreads threads(1);
    auto core = std::make_shared<GMPIPollCore>(world->calls(0), threads.executor());
    auto one = std::make_shared<GReceiver>(threads.executor());
    core->addReceiver(1, one);
    core->start();
    world->inject(2, 0, 50, "from nobody");
    world->inject(2, 0, 50, "from nobody again");
    world->inject(1, 0, 50, "from one");

    REQUIRE(eventually([&] { return one->count() == 1; }, 5s));
    CHECK(eventually([&] { return world->waiting(0) == 0; }, 5s));
    std::ignore = finish(core, {&threads});
    CHECK(world->counts(0).receives == 3);
    CHECK(world->violations().empty());
}

/******************************************************************************/
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one linear scenario; the count comes from the assertion macros
TEST_CASE("A call of the poll that throws ends the chain and tells every receiver once") {
    using GFault = GMPIFakeWorld::GFault;
    const auto fault = GENERATE(GFault::PROBE, GFault::RECEIVE, GFault::TEST_SOME);
    const bool standard = GENERATE(true, false);
    INFO("fault " << static_cast<int>(fault) << (standard ? ", a std::exception" : ", an int"));

    auto world = std::make_shared<GMPIFakeWorld>(3);
    world->swallow(2);
    GThreads poll_threads(1);
    GThreads receiver_threads(2);
    auto core = std::make_shared<GMPIPollCore>(world->calls(0), poll_threads.executor());
    auto one = std::make_shared<GReceiver>(receiver_threads.executor());
    auto two = std::make_shared<GReceiver>(receiver_threads.executor());
    core->addReceiver(1, one);
    core->addReceiver(2, two);
    core->start();

    world->inject(1, 0, 50, "before");
    REQUIRE(eventually([&] { return one->count() == 1; }, 5s));
    core->startSend(2, 50, makeMessage("swallowed")); // never completes: shutdown() gives it up
    REQUIRE(eventually([&] { return world->counts(0).probes >= 3; }, 5s));
    CHECK(one->failures().empty());
    CHECK(two->failures().empty());

    world->throwOnce(0, fault, standard);
    world->inject(1, 0, 51, "the message the fault strikes");

    CHECK(
        eventually([&] { return one->failures().size() == 1 && two->failures().size() == 1; }, 5s)
    );
    CHECK(poll_threads.escaped() == 0);
    const auto reasons = one->failures();
    CHECK((reasons.size() == 1 && not reasons.front().empty())); // the reason is told

    // Nothing is delivered afterwards, and nothing more is looked for
    const auto probes = world->counts(0).probes;
    world->inject(2, 0, 52, "after");
    std::this_thread::sleep_for(100ms);
    CHECK(world->counts(0).probes == probes);
    CHECK(one->count() == one->messagesAtFailure());
    CHECK(two->count() == 0);
    CHECK(one->failures().size() == 1);
    CHECK(two->failures().size() == 1);

    CHECK(finish(core, {&poll_threads, &receiver_threads}) == 1);
    CHECK(world->sendsUnderWay() == 0);
    CHECK(one->discards() == 1);
    CHECK(two->discards() == 1);
}

/******************************************************************************/
// startSend() is allowed from any thread, also while shutdown() runs: a send that has begun is taken
// over by shutdown() and given up, never left with its bytes freed. Each round has a sender that
// sends without pause to a rank that never receives (each send takes 200 us in the fake, between
// the poll's look at its end and the hand-over) while shutdown() runs.
TEST_CASE("A send from another thread during shutdown() is taken over or dropped and never lost") {
    constexpr int N_ROUNDS = 50;
    int n_lost = 0;
    for(int round = 0; round < N_ROUNDS; ++round) {
        const auto world = std::make_shared<GMPIFakeWorld>(2);
        world->swallow(1);
        world->delaySends(200us);
        GThreads threads(1);
        auto core = std::make_shared<GMPIPollCore>(world->calls(0), threads.executor());
        core->addReceiver(1, std::make_shared<GReceiver>(threads.executor()));
        core->start();

        std::atomic<bool> stop{false};
        std::thread sender([&] {
            while(not stop.load()) {
                core->startSend(1, 50, makeMessage("to nobody"));
            }
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(1 + round % 3));
        threads.join();
        std::ignore = core->shutdown();
        stop.store(true);
        sender.join();
        n_lost += static_cast<int>(world->sendsUnderWay());

        threads.shutdown();
        core.reset();
        CHECK(world->violations().empty());
    }
    CHECK(n_lost == 0);
}

/******************************************************************************/
TEST_CASE("A poll whose owner did not call shutdown() gives up its sends when it goes") {
    auto world = std::make_shared<GMPIFakeWorld>(2);
    world->swallow(1);
    GThreads threads(1);
    auto core = std::make_shared<GMPIPollCore>(world->calls(0), threads.executor());
    const auto one = std::make_shared<GReceiver>(threads.executor());
    core->addReceiver(1, one);
    core->start();
    core->startSend(1, 50, makeMessage("swallowed"));
    REQUIRE(eventually([&] { return world->counts(0).probes >= 2; }, 5s));

    threads.join();
    threads.shutdown();
    core.reset(); // without shutdown()
    CHECK(world->sendsUnderWay() == 0);
    CHECK(world->counts(0).given_up == 1);
    CHECK(one->discards() == 1);
}

/******************************************************************************/
TEST_CASE("The sends under way are looked at once per link and not once per message received") {
    // A send that never completes stays under way; then many messages arrive at once.
    constexpr int N_MESSAGES = 160;
    const auto world = std::make_shared<GMPIFakeWorld>(3);
    world->swallow(2);
    GThreads threads(1);
    auto core = std::make_shared<GMPIPollCore>(world->calls(1), threads.executor());
    auto receiver = std::make_shared<GReceiver>(threads.executor());
    core->addReceiver(0, receiver);
    core->addReceiver(2, std::make_shared<GReceiver>(threads.executor()));
    core->startSend(2, 50, makeMessage("never received"));
    for(int i = 0; i < N_MESSAGES; ++i) {
        world->inject(0, 1, 50, std::to_string(i));
    }
    core->start();
    REQUIRE(eventually([&] { return receiver->count() == N_MESSAGES; }, 10s));

    // Every look at the sends tests the one under way (the fake counts those looks)
    const auto counts = world->counts(1);
    INFO("messages received " << counts.receives << ", looks at the sends " << counts.test_somes);
    CHECK(counts.receives == static_cast<std::uint64_t>(N_MESSAGES));
    CHECK(counts.test_somes < counts.receives); // more than one message per look

    std::ignore = finish(core, {&threads});
    CHECK(world->violations().empty());
}

/******************************************************************************/
// The signs of life (GMPIPollCore, its class comment): short intervals, so that every case takes
// well under a second.

namespace {

/**
 * @brief Ends the polls of two ranks as finish() ends one: no handler of either runs any more
 * before either is shut down (a poll that ran on alone could find the other silent)
 */
void finishTwo(
    std::shared_ptr<GMPIPollCore> &first,
    std::shared_ptr<GMPIPollCore> &second,
    GThreads &first_threads,
    GThreads &second_threads
) {
    first_threads.join();
    second_threads.join();
    std::ignore = first->shutdown();
    std::ignore = second->shutdown();
    first_threads.shutdown();
    second_threads.shutdown();
    first.reset();
    second.reset();
}

/** @brief @param tags Tags @param tag A tag @return How often @p tag is among @p tags */
std::size_t countOf(const std::vector<int> &tags, int tag) {
    return static_cast<std::size_t>(std::ranges::count(tags, tag));
}

} /* anonymous namespace */

/******************************************************************************/
TEST_CASE("Signs of life: two ends that send nothing stay open over several intervals by pings") {
    constexpr auto INTERVAL = 50ms;
    const auto world = std::make_shared<GMPIFakeWorld>(2);
    GThreads zero_threads(1);
    GThreads one_threads(1);
    const GMPIPollTiming timing{.keep_alive = INTERVAL};
    auto zero = std::make_shared<GMPIPollCore>(world->calls(0), zero_threads.executor(), timing);
    auto one = std::make_shared<GMPIPollCore>(world->calls(1), one_threads.executor(), timing);
    const auto from_one = std::make_shared<GReceiver>(zero_threads.executor());
    const auto from_zero = std::make_shared<GReceiver>(one_threads.executor());
    zero->addReceiver(1, from_one);
    one->addReceiver(0, from_zero);
    zero->start();
    one->start();

    std::this_thread::sleep_for(8 * INTERVAL);
    finishTwo(zero, one, zero_threads, one_threads);
    CHECK(from_one->silents() == 0);
    CHECK(from_zero->silents() == 0);
    CHECK(world->lostRanks(0).empty());
    CHECK(world->lostRanks(1).empty());
    // Each was sent a ping about every interval, and none reached a receiver
    CHECK(world->counts(0).receives >= 4);
    CHECK(world->counts(1).receives >= 4);
    CHECK(from_one->count() == 0);
    CHECK(from_zero->count() == 0);
    CHECK(world->violations().empty());
}

/******************************************************************************/
TEST_CASE("Signs of life: a rank that was never heard from is not judged") {
    constexpr auto INTERVAL = 30ms;
    const auto world = std::make_shared<GMPIFakeWorld>(2);
    GThreads threads(1);
    auto core = std::make_shared<GMPIPollCore>(
        world->calls(0),
        threads.executor(),
        GMPIPollTiming{.keep_alive = INTERVAL}
    );
    const auto from_one = std::make_shared<GReceiver>(threads.executor());
    core->addReceiver(1, from_one); // rank 1 has no poll: it never sends
    core->start();

    std::this_thread::sleep_for(10 * INTERVAL);
    const auto pings = countOf(world->waitingTags(1), Gem::Courtier::TAG_PEER_PING);
    std::ignore = finish(core, {&threads});
    CHECK(from_one->silents() == 0);
    CHECK(world->lostRanks(0).empty());
    CHECK(pings >= 5); // it was sent signs of life all the same
    CHECK(world->violations().empty());
}

/******************************************************************************/
TEST_CASE("Signs of life: a late tick judges nobody and starts every rank's time afresh") {
    constexpr auto INTERVAL = 100ms;
    auto world = std::make_shared<GMPIFakeWorld>(2);
    GThreads zero_threads(1);
    GThreads one_threads(1);
    const GMPIPollTiming timing{.keep_alive = INTERVAL};
    auto zero = std::make_shared<GMPIPollCore>(world->calls(0), zero_threads.executor(), timing);
    auto one = std::make_shared<GMPIPollCore>(world->calls(1), one_threads.executor(), timing);
    auto from_one = std::make_shared<GReceiver>(zero_threads.executor());
    zero->addReceiver(1, from_one);
    one->addReceiver(0, std::make_shared<GReceiver>(one_threads.executor()));
    zero->start();
    one->start();
    REQUIRE(eventually([&] { return world->counts(0).receives >= 1; }, 5s)); // rank 1 was heard

    {
        const GExecutorHold one_stopped(one_threads.executor()); // rank 1 falls silent for good
        std::size_t pings_before = 0;
        {
            // Rank 0 does not run for longer than one and a half intervals: its tick comes late,
            // when rank 1 has been silent for more than two intervals
            const GExecutorHold zero_stopped(zero_threads.executor());
            std::this_thread::sleep_for(3 * INTERVAL);
            pings_before = countOf(world->waitingTags(1), Gem::Courtier::TAG_PEER_PING);
        }
        // The late tick has run when its ping is there (a rank judged silent gets none): it has
        // judged nobody
        REQUIRE(eventually(
            [&] {
                return countOf(world->waitingTags(1), Gem::Courtier::TAG_PEER_PING) > pings_before;
            },
            5s
        ));
        CHECK(from_one->silents() == 0);
        const auto released = clock_type::now();
        // Its time began afresh: it is judged after two more intervals without anything
        REQUIRE(eventually([&] { return from_one->silents() == 1; }, 5s));
        CHECK(clock_type::now() - released > 2 * INTERVAL - 30ms);
    }
    finishTwo(zero, one, zero_threads, one_threads);
    CHECK(world->lostRanks(0) == std::vector<int>{1});
    CHECK(world->violations().empty());
}

/******************************************************************************/
TEST_CASE("Signs of life: a message other than a ping counts as a sign of life") {
    constexpr auto INTERVAL = 100ms;
    const auto world = std::make_shared<GMPIFakeWorld>(2);
    GThreads threads(1);
    auto core = std::make_shared<GMPIPollCore>(
        world->calls(0),
        threads.executor(),
        GMPIPollTiming{.keep_alive = INTERVAL}
    );
    const auto from_one = std::make_shared<GReceiver>(threads.executor());
    core->addReceiver(1, from_one);
    core->start();

    // Rank 1 has no poll of its own, so it sends no pings: it is heard once by a ping (injected),
    // then only by other messages, more often than the interval
    world->inject(1, 0, Gem::Courtier::TAG_PEER_PING, std::string{});
    const auto until = clock_type::now() + 6 * INTERVAL;
    while(clock_type::now() < until) {
        world->inject(1, 0, Gem::Courtier::TAG_PEER_MESSAGE, "a sign of life");
        std::this_thread::sleep_for(INTERVAL / 10);
    }
    const auto tags = world->waitingTags(1);
    std::ignore = finish(core, {&threads});
    CHECK(from_one->silents() == 0);
    CHECK(world->lostRanks(0).empty());
    // Rank 0 pinged it at every tick all the same
    CHECK(countOf(tags, Gem::Courtier::TAG_PEER_PING) >= 4);
    // The messages reached the receiver; the ping did not
    const auto messages = from_one->messages();
    CHECK(messages.size() >= 20);
    CHECK(std::ranges::all_of(messages, [](const auto &message) {
        return message.first == Gem::Courtier::TAG_PEER_MESSAGE;
    }));
    CHECK(world->violations().empty());
}
