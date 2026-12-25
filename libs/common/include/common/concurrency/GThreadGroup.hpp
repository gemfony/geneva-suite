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

// Standard header files go here
#include <cstddef>
#include <list>
#include <mutex>
#include <thread>
#include <utility>

namespace Gem::Common::Concurrency {

// Forward declaration
class GThreadPool;

/******************************************************************************/
/**
 * @brief Threads that are started one after the other and joined together.
 *
 * The group owns its threads. A thread stays in the group after it was joined, and size() counts it,
 * until the group is destroyed; a reference that create_thread() returned is valid that long.
 *
 * join_all() asks every thread to stop before it waits for the first one. A callable that takes a
 * std::stop_token as its first parameter sees this request; any other callable runs to its end. A group
 * that is destroyed without join_all() asks and joins its threads one by one (std::jthread).
 *
 * Which thread may call: create_thread(), create_threads(), add_thread() and size() any thread, also one
 * of the group, at any time before the destruction of the group begins; join_all() one thread at a time,
 * and none of the group. The group is locked while it starts a thread, so a new thread that calls into
 * the group at once waits until create_thread() has returned.
 */
class GThreadGroup {
    friend class GThreadPool;

public:
    GThreadGroup() = default;
    ~GThreadGroup() = default;
    GThreadGroup(GThreadGroup const &) = delete;
    GThreadGroup(GThreadGroup &&) = delete;
    GThreadGroup &operator=(GThreadGroup const &) = delete;
    GThreadGroup &operator=(GThreadGroup &&) = delete;

    /**
     * @brief Starts a thread in the group. If the call throws, no thread was started, and the group is
     * as it was
     *
     * @tparam F The type of the callable
     * @tparam args_type The types of the arguments
     * @param f What the thread runs, as the constructor of std::jthread takes it
     * @param args The arguments of @p f, copied or moved into the thread
     * @return The new thread, to read its id or handle or to ask it to stop; join_all() joins it
     */
    template <typename F, typename... args_type>
    std::jthread &create_thread(F &&f, args_type &&...args) {
        const std::scoped_lock guard(mutex_);
        // The list allocates the element first and starts the thread in it; nothing can fail after that.
        // A thread started before there is room for it would have to be joined here if the room is
        // missing, and might never end.
        return threads_.emplace_back(std::forward<F>(f), std::forward<args_type>(args)...);
    }

    /**
     * @brief Starts several threads that run copies of the same callable. If a call throws, the threads
     * started before it stay in the group
     *
     * @tparam F The type of the callable
     * @param f What each thread runs
     * @param n_threads The number of threads
     */
    template <typename F>
    void create_threads(F const &f, std::size_t n_threads) {
        for(std::size_t i = 0; i < n_threads; ++i) {
            create_thread(f);
        }
    }

    /** @brief Takes over a running thread */
    void add_thread(std::jthread &&thrd);

    /** @brief Asks all threads to stop and waits until they have ended */
    void join_all();

    /** @brief The number of threads in the group, joined ones included */
    std::size_t size() const;

private:
    /** @brief Removes all threads from the group */
    void clearThreads();

    mutable std::mutex mutex_;        ///< Guards the list, not the threads in it
    std::list<std::jthread> threads_; ///< The threads; an element of a list never moves
};

/******************************************************************************/

} /* namespace Gem::Common::Concurrency */
