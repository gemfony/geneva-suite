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

#pragma once

// Standard headers go here
#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <vector>

// Boost headers go here
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>

// Geneva headers go here
#include "common/concurrency/GCompletionLatch.hpp"
#include "common/concurrency/GThreadGroup.hpp"
#include "courtier/GCommandContainerT.hpp"
#include "courtier/transport/GIoContext.hpp"
#include "courtier/transport/GPeerI.hpp"

/******************************************************************************/
/**
 * @file
 * What the tests of the roles and transports share: an io context with threads of its own, a hold
 * on the one thread of an executor, a wait for the handlers of an executor, a watch on whether its
 * threads have ended, a port that refuses connections and the kind of an encoded frame.
 */

namespace Gem::Courtier::Tests {

/******************************************************************************/
/**
 * @brief An io context with threads of its own (a GThreadGroup), stopped and joined when it goes,
 * or let run out of work first. An exception that leaves a thread's run() is counted (escaped()),
 * not let end the process.
 */
class GIoThreads {
public:
    /** @brief What the destructor does with handlers still pending */
    enum class AtEnd {
        STOP, ///< Stops the context at once: join()
        DRAIN ///< Lets the threads run out of work first: drain()
    };

    /**
     * @brief @param n_threads How many threads run the context
     * @param at_end What the destructor does with handlers still pending
     */
    explicit GIoThreads(std::size_t n_threads = 4, AtEnd at_end = AtEnd::STOP)
      : at_end_(at_end)
      , idle_(std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(n_threads)) {
        for(std::size_t i = 0; i < n_threads; ++i) {
            threads_.create_thread([this, idle = idle_] {
                try {
                    ctx_.run();
                }
                catch(...) {
                    escaped_.fetch_add(1);
                }
                idle->count_down();
            });
        }
    }
    /** @brief join() or drain(), as the constructor was told */
    ~GIoThreads() {
        if(at_end_ == AtEnd::DRAIN) {
            this->drain();
        }
        else {
            this->join();
        }
    }
    GIoThreads(const GIoThreads &) = delete;
    GIoThreads(GIoThreads &&) = delete;
    GIoThreads &operator=(const GIoThreads &) = delete;
    GIoThreads &operator=(GIoThreads &&) = delete;

    /** @brief @return The executor of the context */
    boost::asio::any_io_executor executor() {
        return ctx_.get_executor();
    }

    /** @brief Stops the context and joins its threads: no handler runs afterwards. Repeatable */
    void join() {
        guard_.reset();
        ctx_.stop();
        threads_.join_all();
    }

    /**
     * @brief Lets the threads run out of work (at most @p patience), then join(); the context
     * stays @param patience How long the pending work may take at most
     */
    void drain(std::chrono::milliseconds patience = std::chrono::seconds(5)) {
        guard_.reset();
        std::ignore = idle_->wait_for(patience);
        this->join();
    }

    /** @brief Destroys the pending handlers; after join() */
    void shutdown() {
        ctx_.shutdown();
    }

    /** @brief @return How many exceptions have left a thread's run() */
    [[nodiscard]] int escaped() const {
        return escaped_.load();
    }

private:
    AtEnd at_end_;                             ///< What the destructor does
    std::atomic<int> escaped_{0};              ///< Exceptions that have left run()
    Gem::Courtier::Consumers::GIoContext ctx_; ///< The context the threads run
    boost::asio::executor_work_guard<Gem::Courtier::Consumers::GIoContext::executor_type> guard_ =
        boost::asio::make_work_guard(ctx_); ///< Keeps the threads in run() until the end
    /// Counted down by each thread when it leaves run()
    std::shared_ptr<Gem::Common::Concurrency::GCompletionLatch> idle_;
    Gem::Common::Concurrency::GThreadGroup threads_; ///< The threads
};

/******************************************************************************/
/**
 * @brief Holds the thread of an executor with one thread (a process that does not run) from its
 * construction until release() or its destruction: a handler posted there waits.
 */
class GExecutorHold {
public:
    /** @brief Returns when the thread is held @param executor The executor (one thread) */
    explicit GExecutorHold(const boost::asio::any_io_executor &executor) {
        boost::asio::post(executor, [held = held_, released = released_] {
            held->count_down();
            released->wait();
        });
        held_->wait();
    }
    /** @brief Releases the thread, if release() has not */
    // NOLINTNEXTLINE(bugprone-exception-escape): release() counts the latch down once only, so its check cannot fail
    ~GExecutorHold() {
        this->release();
    }
    GExecutorHold(const GExecutorHold &) = delete;
    GExecutorHold(GExecutorHold &&) = delete;
    GExecutorHold &operator=(const GExecutorHold &) = delete;
    GExecutorHold &operator=(GExecutorHold &&) = delete;

    /** @brief Lets the thread go on; once */
    void release() {
        if(not done_) {
            done_ = true;
            released_->count_down();
        }
    }

private:
    using latch_type = Gem::Common::Concurrency::GCompletionLatch;
    std::shared_ptr<latch_type> held_ = std::make_shared<latch_type>(1);     ///< The thread is held
    std::shared_ptr<latch_type> released_ = std::make_shared<latch_type>(1); ///< It may go on
    bool done_ = false; ///< release() was called
};

/******************************************************************************/
/**
 * @brief Watches n threads of an executor for their end. n handlers that wait for each other are
 * posted, so they occupy n distinct threads; each leaves a thread_local mark there that counts the
 * thread as ended when it exits. A joined thread has run its thread_local destructors, so after the
 * join the count is exact, and no other thread of the process is counted.
 *
 * The mark makes the exit slow on purpose: it waits EXIT_DELAY before it counts the thread. A call
 * that joins the threads returns only after that, so a check right after it sees every thread
 * ended; a call that only stops them returns while they are still in their exit, so the same check
 * sees fewer. The delay can turn a check red only when the join is missing.
 */
class GThreadEndWatch {
public:
    /// How long a marked thread's exit waits before it counts the thread as ended
    static constexpr std::chrono::milliseconds EXIT_DELAY{100};

    /**
     * @brief Returns once n threads of @p executor are marked, or after @p patience (marked())
     * @param executor The executor whose threads are watched
     * @param n How many of its threads
     * @param patience How long at most to wait for them
     */
    GThreadEndWatch(
        const boost::asio::any_io_executor &executor,
        std::size_t n,
        std::chrono::seconds patience = std::chrono::seconds(30)
    ) {
        const auto arrived = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(n);
        for(std::size_t i = 0; i < n; ++i) {
            boost::asio::post(executor, [arrived, ended = ended_, patience] {
                endMark().counters.push_back(ended);
                arrived->count_down();
                std::ignore = arrived->wait_for(patience); // hold the thread until all are marked
            });
        }
        marked_ = arrived->wait_for(patience);
    }

    /** @brief @return Whether n distinct threads were marked */
    [[nodiscard]] bool marked() const {
        return marked_;
    }
    /** @brief @return How many of the marked threads have ended */
    [[nodiscard]] std::size_t nEnded() const {
        // relaxed: read after the join of the threads, which orders their ends before this
        return ended_->load(std::memory_order_relaxed);
    }

private:
    /** @brief Counts its thread as ended in every watch that marked it, when the thread exits */
    struct GEndMark {
        std::vector<std::shared_ptr<std::atomic<std::size_t>>> counters; ///< The watches
        GEndMark() = default;
        ~GEndMark() {
            if(not counters.empty()) {
                std::this_thread::sleep_for(EXIT_DELAY);
            }
            for(const auto &ended : counters) {
                // relaxed: the join that waits for this thread orders the count before its reader
                ended->fetch_add(1, std::memory_order_relaxed);
            }
        }
        GEndMark(const GEndMark &) = delete;
        GEndMark(GEndMark &&) = delete;
        GEndMark &operator=(const GEndMark &) = delete;
        GEndMark &operator=(GEndMark &&) = delete;
    };
    /** @brief @return The mark of the calling thread */
    static GEndMark &endMark() {
        thread_local GEndMark mark;
        return mark;
    }

    /// How many of the marked threads have ended
    std::shared_ptr<std::atomic<std::size_t>> ended_ =
        std::make_shared<std::atomic<std::size_t>>(0);
    bool marked_ = false; ///< n distinct threads were marked
};

/******************************************************************************/
/**
 * @brief Waits until every handler posted to @p executor before this call has run (an executor with
 * one thread, or a strand, runs them in the order they were posted)
 * @param executor The executor
 * @param patience How long at most
 * @return Whether they ran in time
 */
inline bool
flushed(const boost::asio::any_io_executor &executor, std::chrono::milliseconds patience) {
    const auto done = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    boost::asio::post(executor, [done] { done->count_down(); });
    return done->wait_for(patience);
}

/******************************************************************************/
/**
 * @brief A port that refuses connections for as long as this object lives: it is bound and does
 * not listen, so no other process can take it meanwhile
 */
class GClosedPort {
public:
    GClosedPort()
      : socket_(ctx_) {
        socket_.open(boost::asio::ip::tcp::v4());
        socket_.bind(boost::asio::ip::tcp::endpoint(boost::asio::ip::address_v4::loopback(), 0));
    }
    /** @brief @return The port */
    [[nodiscard]] unsigned short port() const {
        return socket_.local_endpoint().port();
    }

private:
    boost::asio::io_context ctx_;         ///< Never runs
    boost::asio::ip::tcp::socket socket_; ///< Bound, not listening
};

/******************************************************************************/
/**
 * @brief The kind of an encoded frame, read from its head
 * @tparam item_type The work item of the run
 * @param bytes The frame, in binary form
 * @return Its kind
 */
template <typename item_type>
GFrameKind kindOf(const std::string &bytes) {
    GCommandContainerT<item_type> frame{GFrameKind::NONE};
    std::ignore =
        frameHeadFromString(std::string_view{bytes}, frame, Gem::Common::SerializationMode::BINARY);
    return frame.kind();
}

/******************************************************************************/

} /* namespace Gem::Courtier::Tests */
