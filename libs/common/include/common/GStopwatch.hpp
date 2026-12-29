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
#include <algorithm>
#include <chrono>
#include <optional>

// Boost headers go here

// Geneva headers go here

namespace Gem::Common {

/******************************************************************************/
/**
 * Measures the time since it was started (constructed, or restarted). It reads the steady clock,
 * which a correction of the system time does not move, so a step of the wall clock neither shortens
 * nor stretches what it measures.
 *
 * @par Threads
 * A value type without a lock: const reads may run concurrently, restart() needs the one owner.
 */
class GStopwatch {
public:
    /** @brief The clock it reads */
    using clock = std::chrono::steady_clock;

    /** @brief Starts the stopwatch */
    GStopwatch() noexcept = default;

    /** @brief The time since the start. @return The elapsed time in the clock's unit */
    [[nodiscard]] clock::duration elapsed() const noexcept {
        return clock::now() - start_;
    }

    /** @brief The time since the start in seconds. @return The elapsed time in seconds */
    [[nodiscard]] double elapsedSeconds() const noexcept {
        return std::chrono::duration<double>(elapsed()).count();
    }

    /** @brief Starts the measurement again from now */
    void restart() noexcept {
        start_ = clock::now();
    }

private:
    clock::time_point start_ = clock::now(); ///< When the measurement started
};

/******************************************************************************/
/**
 * A limit of time, measured from its start (construction, or restart()) on a GStopwatch. A limit of
 * zero or less means none: it never expires.
 *
 * @par Threads
 * A value type without a lock, as GStopwatch.
 */
class GTimeLimit {
public:
    /** @brief The unit of the limit */
    using duration = std::chrono::duration<double>;

    /** @brief A time limit of zero, that is none; the measurement starts now */
    GTimeLimit() noexcept = default;

    /** @brief A time limit from now. @param limit The limit; zero or less means none */
    explicit GTimeLimit(duration limit) noexcept
      : limit_(limit) {
    }

    /**
     * @brief Whether the limit has been reached. @return true once the limit has passed; never
     * for a limit of zero or less
     */
    [[nodiscard]] bool expired() const noexcept {
        return hasLimit() && stopwatch_.elapsed() >= limit_;
    }

    /**
     * @brief The time left until the limit. @return Zero once the limit has expired;
     * duration::max() for a limit of zero or less
     */
    [[nodiscard]] duration remaining() const noexcept {
        if(not hasLimit()) {
            return duration::max();
        }
        return std::max(limit_ - duration(stopwatch_.elapsed()), duration::zero());
    }

    /**
     * @brief The point in time at which the limit is reached, for a wait that takes one.
     * @return None for a limit of zero or less; now for a limit that has expired; the end of the
     * clock for a limit beyond it
     */
    [[nodiscard]] std::optional<GStopwatch::clock::time_point> deadline() const noexcept {
        using clock = GStopwatch::clock;
        if(not hasLimit()) {
            return std::nullopt;
        }
        const auto now = clock::now();
        const duration left = this->remaining();
        if(left >= clock::time_point::max() - now) {
            return clock::time_point::max();
        }
        return now + std::chrono::duration_cast<clock::duration>(left);
    }

    /** @brief The time since the start. @return The elapsed time in the clock's unit */
    [[nodiscard]] GStopwatch::clock::duration elapsed() const noexcept {
        return stopwatch_.elapsed();
    }

    /** @brief The limit. @return The limit; zero or less means none */
    [[nodiscard]] duration limit() const noexcept {
        return limit_;
    }

    /**
     * @brief Changes the limit; the measurement goes on from the same start.
     * @param limit The new limit; zero or less means none
     */
    void setLimit(duration limit) noexcept {
        limit_ = limit;
    }

    /** @brief Starts the measurement again from now; the limit stays */
    void restart() noexcept {
        stopwatch_.restart();
    }

private:
    /** @brief Whether a limit is set. @return false for a limit of zero or less */
    [[nodiscard]] bool hasLimit() const noexcept {
        return limit_ > duration::zero();
    }

    GStopwatch stopwatch_;              ///< Measures the time since the start
    duration limit_ = duration::zero(); ///< The limit; zero or less means none
};

/******************************************************************************/

} /* namespace Gem::Common */
