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

// Standard header files go here
#include <cstdlib>
#include <string>

#include <unistd.h> // execl()

// Catch2 headers go here
#include <catch2/catch_test_macros.hpp>

// Geneva header files go here
#include "common/GScopeExitT.hpp"
#include "common/testing/GChildProcess.hpp"

namespace Gem::Tests {

/**
 * @brief Gives a test case that requests a stop a process of its own: a request is not taken back
 * (common/GStopRequest.hpp), so every later case of the same process would inherit it, also where a
 * filter by name chose this hidden case along with others. In the process of the test suite the case
 * is run by a child, a new start of this program (a forked process alone has no random numbers,
 * GRandomFactory), and must pass there.
 *
 *     if(not inProcessOfItsOwn("[.my-stop-case]")) {
 *         return;
 *     }
 *
 * @param tag The tag that chooses this case alone
 * @return Whether this is the child, which goes on with the case
 */
inline bool inProcessOfItsOwn(std::string const &tag) {
    constexpr auto CHILD_MARK = "GENEVA_STOP_CASE_CHILD";
    if(std::getenv(CHILD_MARK) != nullptr) { // NOLINT(concurrency-mt-unsafe): set before any thread
        return true;
    }
    ::setenv(CHILD_MARK, "1", 1); // NOLINT(concurrency-mt-unsafe): no thread of a test reads it
    Gem::Common::GScopeExitT const unmark([] {
        ::unsetenv(CHILD_MARK); // NOLINT(concurrency-mt-unsafe): as above
    });
    CHECK(Gem::Common::Testing::passed(Gem::Common::Testing::inChild([&tag] {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): the interface of POSIX
        ::execl("/proc/self/exe", "GenevaStandardTests", tag.c_str(), nullptr);
        return Gem::Common::Testing::CHILD_FAILED; // the program could not be started
    })));
    return false;
}

} /* namespace Gem::Tests */
