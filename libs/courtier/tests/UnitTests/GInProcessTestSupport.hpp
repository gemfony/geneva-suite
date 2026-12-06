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
#include <cstddef>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// Boost headers go here
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>

// Geneva headers go here
#include "common/concurrency/GCompletionLatch.hpp"
#include "courtier/transport/GPeerI.hpp"

/******************************************************************************/
/**
 * @file
 * What the tests of the roles over the in-process transport (GInProcessPeer.hpp) share: an io
 * context with threads of its own and a hold on the one thread of an executor.
 */

namespace Gem::Courtier::Tests {

/******************************************************************************/
/** @brief An io context with a few threads; stops and joins them when it goes */
class GIoThreads {
public:
    /** @brief @param n_threads How many threads run the context */
    explicit GIoThreads(std::size_t n_threads = 4) {
        for(std::size_t i = 0; i < n_threads; ++i) {
            threads_.emplace_back([this] { ctx_.run(); });
        }
    }
    /** @brief Stops the context and joins its threads */
    ~GIoThreads() {
        guard_.reset();
        ctx_.stop();
        threads_.clear(); // joins
    }
    GIoThreads(const GIoThreads &) = delete;
    GIoThreads(GIoThreads &&) = delete;
    GIoThreads &operator=(const GIoThreads &) = delete;
    GIoThreads &operator=(GIoThreads &&) = delete;

    /** @brief @return The executor of the context */
    boost::asio::any_io_executor executor() {
        return ctx_.get_executor();
    }

private:
    boost::asio::io_context ctx_; ///< The context the threads run
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_ =
        boost::asio::make_work_guard(ctx_); ///< Keeps the threads in run() until the end
    std::vector<std::jthread> threads_;     ///< The threads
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

} /* namespace Gem::Courtier::Tests */
