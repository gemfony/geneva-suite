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

#include "common/concurrency/GThreadGroup.hpp"

#include <algorithm>
#include <cstddef>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "common/GChecks.hpp"

namespace Gem::Common::Concurrency {

/******************************************************************************/
/**
 * @brief Takes over a running thread.
 *
 * @param thrd The thread. One that runs nothing (default constructed, joined or moved from) is ignored.
 * If the call throws (no memory), the thread stays with the caller
 */
void GThreadGroup::add_thread(std::jthread &&thrd) {
    if(not thrd.joinable()) {
        return;
    }
    std::scoped_lock const guard(mutex_);
    threads_.push_back(std::move(thrd)); // allocates first, then moves, which cannot fail
}

/******************************************************************************/
/**
 * @brief Asks all threads to stop, then waits until each of them has ended.
 *
 * The group is not locked while the call waits, so its threads may still call into the group. A thread
 * that enters the group meanwhile may be missed; a further call joins it.
 *
 * @throws GException if the caller is a thread of the group, which cannot wait for itself. No thread
 * was asked to stop then
 */
void GThreadGroup::join_all() {
    // The elements stay where they are, and none is removed before the group ends (clearThreads() is
    // called by the thread pool alone, after its join_all())
    std::vector<std::jthread *> members;
    {
        std::scoped_lock const guard(mutex_);
        members.reserve(threads_.size());
        for(auto &member : threads_) {
            members.push_back(&member);
        }
    }
    checkThat(
        std::ranges::none_of(
            members,
            [self = std::this_thread::get_id()](auto const *m) { return m->get_id() == self; }
        ),
        "GThreadGroup::join_all() was called from a thread of the group, which cannot join itself"
    );
    // All are asked before the first is waited for: a thread may end only after another one has
    for(auto *member : members) {
        member->request_stop();
    }
    for(auto *member : members) {
        if(member->joinable()) {
            member->join();
        }
    }
}

/******************************************************************************/
/**
 * @brief The number of threads in the group, joined ones included.
 * @return The number
 */
std::size_t GThreadGroup::size() const {
    std::scoped_lock const guard(mutex_);
    return threads_.size();
}

/******************************************************************************/
/**
 * @brief Removes all threads from the group. For GThreadPool, which calls it after join_all(): it ends
 * the references create_thread() returned.
 */
void GThreadGroup::clearThreads() {
    std::scoped_lock const guard(mutex_);
    threads_.clear();
}

/******************************************************************************/

} /* namespace Gem::Common::Concurrency */
