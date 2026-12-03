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
#include <chrono>

// Boost headers go here

// Geneva headers go here
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"

namespace Gem::Common::Concurrency {

/******************************************************************************/
/**
 * The pause of a wait that is repeated until something comes: it starts at a shortest pause,
 * doubles with every pause up to a longest one, and starts short again after a success (reset()).
 * A poll of MPI requests, a client that connects again after a lost connection and a listener that
 * waits for its broker pause this way.
 *
 * @par Threads
 * A value type without a lock: each user owns its own and calls it from one thread at a time (a
 * strand, or the one thread that waits). A random spread of the pause, where a user wants one, is
 * the user's (it draws from the pause next() returns).
 */
class GBackoff {
public:
    /** @brief The unit of the pauses; a coarser one converts to it */
    using duration = std::chrono::nanoseconds;

    /**
     * @brief Constructs the backoff; its first pause is @p pause_min.
     *
     * @param pause_min The first pause, and the pause after reset()
     * @param pause_max The longest pause
     * @throws gem_exception unless 0 < pause_min <= pause_max (check())
     */
    GBackoff(duration pause_min, duration pause_max)
      : min_(pause_min)
      , max_(pause_max)
      , next_(pause_min) {
        check(pause_min, pause_max);
    }

    /**
     * @brief Refuses pauses that a backoff cannot use: it starts at @p pause_min and doubles the
     * pause up to @p pause_max, so both must be positive and in order. The constructor's check, for
     * a caller that is to refuse the pauses before it starts what it will wait for.
     *
     * @param pause_min The first pause
     * @param pause_max The longest pause
     * @throws gem_exception unless 0 < pause_min <= pause_max; the text names both values
     */
    static void check(duration pause_min, duration pause_max) {
        if(pause_min.count() <= 0 || pause_max < pause_min) {
            using micro = std::chrono::duration<double, std::micro>; // the text says microseconds
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer()
                << "The pauses of a backoff must satisfy 0 < pause_min <= pause_max, but "
                << "pause_min is " << micro(pause_min).count() << " us and pause_max is "
                << micro(pause_max).count() << " us" << '\n'
            );
        }
    }

    /**
     * @brief The next pause: the first is the shortest one, each further one twice the one
     * before, at most the longest one
     */
    [[nodiscard]] duration next() noexcept {
        const duration pause = next_;
        next_ = next_ > max_ / 2 ? max_ : 2 * next_; // 2 * next_ cannot overflow
        return pause;
    }

    /** @brief After a success: the next pause is the shortest one again */
    void reset() noexcept {
        next_ = min_;
    }

private:
    duration min_;  ///< The first pause, and the pause after reset()
    duration max_;  ///< The longest pause
    duration next_; ///< What next() returns
};

/******************************************************************************/

} /* namespace Gem::Common::Concurrency */
