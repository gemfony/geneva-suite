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
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>

// Geneva headers go here
#include "common/GCommonEnums.hpp"

namespace Gem::Common {

/******************************************************************************/
/** @brief What ended a wait (WaitEnd::cause()), in the order in which a WaitEnd looks */
enum class WaitEndCause : ENUMBASETYPE {
    NONE = 0,             ///< Nothing: the wait goes on
    STOP_REQUEST = 1,     ///< A stop was requested (stopRequested())
    TERMINATION_FILE = 2, ///< The termination file was modified after the start
    DEADLINE = 3          ///< The deadline has passed
};

/** @brief The names of the causes, for messages */
constexpr auto gem_enum_names(WaitEndCause) {
    return std::to_array<std::pair<WaitEndCause, std::string_view>>(
        {{WaitEndCause::NONE, "NONE"},
         {WaitEndCause::STOP_REQUEST, "STOP_REQUEST"},
         {WaitEndCause::TERMINATION_FILE, "TERMINATION_FILE"},
         {WaitEndCause::DEADLINE, "DEADLINE"}}
    );
}

/******************************************************************************/
/**
 * @brief What ends a wait, or a run, besides its own condition: a stop request
 * (stopRequested()), always; a file whose modification after a time ends it (the termination
 * file of a user such as Geneva's optimization algorithms); a deadline, such as the rest of a
 * time limit. A file cannot wake a waiting thread, so one that waits looks at least every
 * POLL_INTERVAL; a stop request can: a wait that is to end at once at one is woken through
 * stopToken() as well. Where several threads ask often, a GWaitEndSampler asks for them.
 */
struct WaitEnd {
    /// How often a waiting thread looks whether the wait ends
    static constexpr std::chrono::milliseconds POLL_INTERVAL{500};

    /// When the wait ends (not set: no deadline)
    std::optional<std::chrono::steady_clock::time_point> deadline;
    /// A file whose modification after since ends the wait (not set: none)
    std::optional<std::filesystem::path> termination_file;
    /// The time after which a modification of termination_file counts, on the file clock
    std::filesystem::file_time_type since;

    /**
     * @brief What ends the wait now: a stop request, else the termination file, else the deadline
     * @return The first of them that holds, or WaitEndCause::NONE
     */
    [[nodiscard]] WaitEndCause cause() const;

    /**
     * @brief Whether the wait ends now
     * @return true if a stop was requested, the termination file was modified after since or the
     *         deadline has passed
     */
    [[nodiscard]] bool reached() const {
        return this->cause() != WaitEndCause::NONE;
    }

    /** @brief Compares two wait ends @return Whether they are equal */
    bool operator==(const WaitEnd &) const = default;
};

/******************************************************************************/
/**
 * Asks a WaitEnd for threads that ask often -- a worker before each item, a waiting consumer at
 * every wake-up: the stop request and the deadline at every call, the termination file at most
 * every WaitEnd::POLL_INTERVAL (one thread looks at the file, the others take its last answer), so
 * that no thread pays for a file status call on every question.
 * @par Threads
 * reached() may be called from any number of threads at once. The WaitEnd must outlive the sampler.
 */
class GWaitEndSampler {
public:
    /** @brief Asks @p end, which must outlive this object @param end The wait end */
    explicit GWaitEndSampler(const WaitEnd &end) noexcept
      : end_(end) { /* nothing */
    }

    GWaitEndSampler(const GWaitEndSampler &) = delete;
    GWaitEndSampler(GWaitEndSampler &&) = delete;
    GWaitEndSampler &operator=(const GWaitEndSampler &) = delete;
    GWaitEndSampler &operator=(GWaitEndSampler &&) = delete;
    ~GWaitEndSampler() = default;

    /**
     * @brief Whether the wait ends: as WaitEnd::reached(), the termination file looked at no more
     * often than every WaitEnd::POLL_INTERVAL (once it was modified, the answer stays)
     * @return true once the wait end is reached
     */
    [[nodiscard]] bool reached() const;

private:
    const WaitEnd &end_; ///< What is asked
    /// When the file is looked at next, as steady_clock ticks (the first call looks at once)
    mutable std::atomic<std::chrono::steady_clock::rep> next_file_look_{
        std::chrono::steady_clock::time_point::min().time_since_epoch().count()
    };
    mutable std::atomic<bool> file_modified_{false}; ///< What the file showed when last looked at
};

/******************************************************************************/

} /* namespace Gem::Common */
