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

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard headers go here
#include <atomic>
#include <chrono>
#include <cstddef>
#include <optional>

// Boost headers go here
#include <boost/asio/executor_work_guard.hpp>

// Geneva headers go here
#include "common/concurrency/GThreadGroup.hpp"
#include "courtier/transport/GIoContext.hpp"

namespace Gem::Courtier::Consumers {

/******************************************************************************/
/**
 * How long a listener's stop() waits for the work under way on its strand (a new client it takes
 * on) before it logs that the work did not stop and returns (GListenerI::stop())
 */
inline constexpr std::chrono::milliseconds LISTENER_STOP_BOUND{1000};

/******************************************************************************/
/**
 * An io context (GIoContext) and the threads that run it: start() makes the threads, join() stops
 * the context and joins them. A transport's listener moves its bytes on one (websocket, MQTT) or
 * runs its poll there (MPI); the shell of a networked consumer (GPeerConsumerT) runs its sessions
 * on one.
 *
 * Whatever is made on the context (a strand, a socket, a timer) is declared after this object, so
 * that it goes before the context. Its threads are joined by its owner before the owner's other
 * members go: the destructor joins as well, but only after those members (declared later) are gone.
 *
 * @par Threads
 * start() and join() are called by the owner, one at a time; running() from any thread.
 */
class GIoThreads {
public:
    /** @brief A context without threads; start() makes them */
    GIoThreads() = default;
    /** @brief Joins the threads if join() has not done so */
    ~GIoThreads() {
        try {
            this->join();
        }
        // NOLINTNEXTLINE(bugprone-empty-catch): only a join from a thread of its own throws
        catch(...) {
        }
    }

    GIoThreads(const GIoThreads &) = delete;
    GIoThreads(GIoThreads &&) = delete;
    GIoThreads &operator=(const GIoThreads &) = delete;
    GIoThreads &operator=(GIoThreads &&) = delete;

    /**
     * @brief Makes @p n_threads threads that run the context until join(). If a thread cannot be
     * made, the threads made so far are joined and the context is made ready to run again, as if
     * start() had not been called, and the exception reaches the caller.
     * @param n_threads The number of threads
     */
    void start(std::size_t n_threads) {
        guard_.emplace(context_.get_executor());
        try {
            threads_.create_threads([this] { context_.run(); }, n_threads);
        }
        catch(...) {
            guard_.reset();
            context_.stop();
            threads_.join_all();
            context_.restart();
            throw;
        }
        running_.store(true);
    }

    /**
     * @brief Stops the context and joins the threads; idempotent. Not on one of its threads.
     * @return Whether threads ran until now
     * @throws GException if called on one of its threads (GThreadGroup::join_all())
     */
    bool join() {
        if(not running_.exchange(false)) {
            return false;
        }
        guard_.reset();
        context_.stop();
        threads_.join_all();
        return true;
    }

    /** @brief @return Whether the threads run (start() has returned, join() not yet) */
    [[nodiscard]] bool running() const noexcept {
        return running_.load();
    }

    /** @brief @return The context, to make strands, sockets and timers on and to post to */
    [[nodiscard]] GIoContext &context() noexcept {
        return context_;
    }

private:
    GIoContext context_; ///< The context the threads run
    /// Keeps the threads in run() while there is no work
    std::optional<boost::asio::executor_work_guard<GIoContext::executor_type>> guard_;
    Gem::Common::Concurrency::GThreadGroup threads_; ///< The threads
    std::atomic<bool> running_{false};               ///< The threads run
};

/******************************************************************************/

} /* namespace Gem::Courtier::Consumers */
