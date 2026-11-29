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

// Boost headers go here

// Geneva headers go here

namespace Gem::Common::Concurrency {

/******************************************************************************/
/**
 * Tells the first of its callers that it is the first: first() returns true exactly once, however
 * many threads ask at the same time. For a condition that is reported the first time it occurs and
 * passed over in silence afterwards:
 *
 * @code
 * static Gem::Common::Concurrency::GOnce warned; // once per process
 * if(warned.first()) {
 *     GEM_LOGGER << "..." << GEM_WARNING;
 * }
 * @endcode
 *
 * As a static it means once per process, as a member once per object. Unlike std::call_once, the
 * other callers do not wait until the first one has finished what it does on its turn; a caller
 * that needs that (work done once, whose result every caller uses) takes std::call_once or
 * GLoadOnceCellT.
 *
 * @par Threads
 * first() may be called from any number of threads at once. Once it has returned true, a call
 * costs one load and writes nothing.
 */
class GOnce {
public:
    /** @brief No call has been the first yet */
    GOnce() noexcept = default;

    GOnce(const GOnce &) = delete;
    GOnce(GOnce &&) = delete;
    GOnce &operator=(const GOnce &) = delete;
    GOnce &operator=(GOnce &&) = delete;
    ~GOnce() = default;

    /** @brief Whether this is the first call. @return true for exactly one call, false for every
     *  other one */
    [[nodiscard]] bool first() noexcept {
        // The load spares the write to the shared flag once the first call has passed
        return not done_.load(std::memory_order_relaxed) &&
               not done_.exchange(true, std::memory_order_relaxed);
    }

private:
    std::atomic<bool> done_{false}; ///< Whether the first call has passed
};

/******************************************************************************/

} /* namespace Gem::Common::Concurrency */
