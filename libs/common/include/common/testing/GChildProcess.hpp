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
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <optional>

#include <sys/wait.h> // waitpid()
#include <unistd.h>   // fork()

// Catch2 headers go here
#include <catch2/catch_test_macros.hpp>

// Geneva header files go here
#include "common/testing/GTestSupport.hpp"

/******************************************************************************/
/**
 * @file
 * Runs a part of a test in a child process of its own, for the tests whose state cannot be undone
 * in the test process -- the stop request of common/GStopRequest.hpp cannot be cleared. The child
 * reports through its exit code. For the tests of every library.
 */

namespace Gem::Common::Testing {

/** @brief The exit code of a child whose checks all held */
inline constexpr int CHILD_PASSED = 0;
/** @brief The exit code of a child whose check failed */
inline constexpr int CHILD_FAILED = 1;

/**
 * @brief Waits for the end of a child process, at most for @p patience; one that still runs then is
 * killed
 *
 * @param child The child
 * @param patience How long at most
 * @return The status of waitpid(); none if the child had to be killed or is no child of this process
 */
inline std::optional<int> awaitChild(pid_t child, std::chrono::milliseconds patience) {
    int status = 0;
    pid_t ended = 0;
    const bool in_time = eventually(
        [&] {
            ended = ::waitpid(child, &status, WNOHANG);
            return ended != 0;
        },
        patience
    );
    if(not in_time) {
        ::kill(child, SIGKILL);
        ::waitpid(child, &status, 0);
    }
    return ended == child ? std::optional<int>(status) : std::nullopt;
}

/**
 * @brief Runs @p body in a child process and returns how the child ended. A child that still runs
 * after @p patience hangs: it is killed and the test case fails.
 *
 * @param body Returns the child's exit code; an exception ends the child with 2
 * @param patience How long the child may take
 * @return The status of waitpid()
 */
template <typename body_type>
int inChild(
    body_type const &body,
    std::chrono::milliseconds patience = std::chrono::milliseconds{std::chrono::minutes(2)}
) {
    const pid_t child = ::fork();
    REQUIRE(child >= 0);
    if(child == 0) {
        int code = 2;
        try {
            code = body();
        }
        catch(...) { // NOLINT(bugprone-empty-catch): the exit code reports it
        }
        std::_Exit(code);
    }
    const std::optional<int> status = awaitChild(child, patience);
    INFO(
        "without a status, the child hung and was killed after "
        << patience.count() << " ms, or it could not be waited for"
    );
    REQUIRE(status.has_value());
    return status.value_or(-1); // it has one, or the case has ended above
}

/** @brief Whether the child ended normally with CHILD_PASSED */
inline bool passed(int status) {
    return WIFEXITED(status) && WEXITSTATUS(status) == CHILD_PASSED;
}

} /* namespace Gem::Common::Testing */
