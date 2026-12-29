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

// What ends a wait (common/GWaitEnd.hpp): the order of its causes, and a sampler that looks at the
// termination file no more often than every POLL_INTERVAL. A stop request cannot be cleared in a
// process, so no case here requests one.

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <thread>
#include <vector>

#include "common/GCommonHelperFunctions.hpp" // touchTime()
#include "common/GWaitEnd.hpp"
#include "common/testing/GScratchDirectory.hpp"

using namespace std::chrono_literals;
using Gem::Common::GWaitEndSampler;
using Gem::Common::WaitEnd;
using Gem::Common::WaitEndCause;

TEST_CASE("WaitEnd: the termination file and the deadline end a wait", "[common][wait-end]") {
    const Gem::Common::Testing::GScratchDirectory scratch("gem-wait-end-cause");
    const std::filesystem::path file = scratch.path() / "stop-the-run";

    WaitEnd end;
    CHECK(end.cause() == WaitEndCause::NONE);
    CHECK_FALSE(end.reached());

    end.deadline = std::chrono::steady_clock::now() - 1ms;
    CHECK(end.cause() == WaitEndCause::DEADLINE);

    // A file that does not exist was not modified; the file comes before the deadline
    end.termination_file = file;
    end.since = Gem::Common::touchTime(file);
    CHECK(end.cause() == WaitEndCause::DEADLINE);
    std::this_thread::sleep_for(20ms); // a later time stamp
    static_cast<void>(Gem::Common::touchTime(file));
    CHECK(end.cause() == WaitEndCause::TERMINATION_FILE);
    CHECK(end.reached());
}

// The sampler answers as the wait end does, the file looked at every POLL_INTERVAL at most, from
// many threads at once. Guards against a file status call for every item a worker begins.
TEST_CASE(
    "GWaitEndSampler: the termination file is looked at once per poll interval",
    "[common][wait-end]"
) {
    const Gem::Common::Testing::GScratchDirectory scratch("gem-wait-end-sampler");
    const std::filesystem::path file = scratch.path() / "stop-the-run";
    WaitEnd end;
    end.termination_file = file;
    end.since = Gem::Common::touchTime(file);
    const GWaitEndSampler sampler(end);
    const auto first_look = std::chrono::steady_clock::now();
    CHECK_FALSE(sampler.reached()); // the first question looks at the file

    std::this_thread::sleep_for(20ms);
    static_cast<void>(Gem::Common::touchTime(file));
    const bool at_once = sampler.reached();
    if(std::chrono::steady_clock::now() - first_look < WaitEnd::POLL_INTERVAL - 100ms) {
        CHECK_FALSE(at_once); // modified, but not looked at again yet
    }

    // Many threads ask until it is seen; it is seen within about one poll interval
    const auto modified = std::chrono::steady_clock::now();
    std::atomic<bool> seen{false};
    constexpr int N_ASKERS = 8;
    std::vector<std::jthread> askers;
    askers.reserve(N_ASKERS);
    for(int t = 0; t < N_ASKERS; ++t) {
        askers.emplace_back([&] {
            while(not seen.load() && std::chrono::steady_clock::now() - modified < 5s) {
                if(sampler.reached()) {
                    seen.store(true);
                }
            }
        });
    }
    askers.clear();
    CHECK(seen.load());
    CHECK(std::chrono::steady_clock::now() - modified < WaitEnd::POLL_INTERVAL + 1s);
    CHECK(sampler.reached()); // once modified, the answer stays

    // The deadline is asked at every call
    WaitEnd passed;
    passed.deadline = std::chrono::steady_clock::now() - 1ms;
    const GWaitEndSampler asked_every_time(passed);
    CHECK(asked_every_time.reached());
}
