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

#include "common/GWaitEnd.hpp"

// Geneva header files go here
#include "common/GCommonHelperFunctions.hpp" // modifiedAfter()
#include "common/GStopRequest.hpp"

namespace Gem::Common {

/******************************************************************************/
/**
 * @brief What ends the wait now (see the header)
 * @return The first cause that holds, or WaitEndCause::NONE
 */
WaitEndCause WaitEnd::cause() const {
    if(stopRequested()) {
        return WaitEndCause::STOP_REQUEST;
    }
    if(termination_file && modifiedAfter(*termination_file, since)) {
        return WaitEndCause::TERMINATION_FILE;
    }
    if(deadline && std::chrono::steady_clock::now() >= *deadline) {
        return WaitEndCause::DEADLINE;
    }
    return WaitEndCause::NONE;
}

/******************************************************************************/
/**
 * @brief Whether the wait ends, the file looked at no more often than every POLL_INTERVAL (see
 * the header). The thread that moves the time of the next look on looks at the file; the others
 * take the last answer.
 * @return true once the wait end is reached
 */
bool GWaitEndSampler::reached() const {
    const auto now = std::chrono::steady_clock::now();
    if(stopRequested() || (end_.deadline && now >= *end_.deadline)) {
        return true;
    }
    if(not end_.termination_file) {
        return false;
    }
    const auto ticks = now.time_since_epoch().count();
    auto due = next_file_look_.load(std::memory_order_relaxed);
    if(ticks >= due &&
       next_file_look_.compare_exchange_strong(
           due,
           (now + WaitEnd::POLL_INTERVAL).time_since_epoch().count(),
           std::memory_order_relaxed
       ) &&
       modifiedAfter(*end_.termination_file, end_.since)) {
        file_modified_.store(true, std::memory_order_release);
    }
    return file_modified_.load(std::memory_order_acquire);
}

/******************************************************************************/

} /* namespace Gem::Common */
