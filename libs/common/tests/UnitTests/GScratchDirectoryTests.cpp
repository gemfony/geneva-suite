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

/**
 * @file
 * @brief Tests of the helpers in common/testing: a wait, a captured stream and an awaited child
 * process tell success from failure; GScratchDirectory (common/testing/GScratchDirectory.hpp): the working directory
 * changes into a fresh directory and is restored, the directory is removed, and two guards of one
 * process do not meet.
 */

#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

#include <sys/wait.h>
#include <unistd.h>

#include <catch2/catch_test_macros.hpp>

#include "common/record/GRecorder.hpp"
#include "common/testing/GCapturedStream.hpp"
#include "common/testing/GChildProcess.hpp"
#include "common/testing/GRecordScratch.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "common/testing/GTestSupport.hpp"

using Gem::Common::Testing::awaitChild;
using Gem::Common::Testing::entriesIn;
using Gem::Common::Testing::eventually;
using Gem::Common::Testing::GCapturedStream;
using Gem::Common::Testing::GRecordScratch;
using Gem::Common::Testing::GScratchDirectory;
using Gem::Common::Testing::scratchDirectory;

namespace Fs = std::filesystem;

TEST_CASE(
    "GScratchDirectory: the working directory is restored afterwards and the directory removed",
    "[common][testing]"
) {
    auto const before = Fs::current_path();
    Fs::path directory;
    {
        GScratchDirectory const scratch("gem_scratch_directory_cwd");
        directory = scratch.path();
        CHECK(Fs::equivalent(Fs::current_path(), directory));
        std::ofstream("written.txt") << "text";
        CHECK(scratch.entries() == std::set<std::string>{"written.txt"});
    }
    CHECK(Fs::current_path() == before);
    CHECK_FALSE(Fs::exists(directory));
}

TEST_CASE(
    "GScratchDirectory: a nested guard writes into its own directory and restores the outer one",
    "[common][testing]"
) {
    GScratchDirectory const first("gem_scratch_directory_first");
    {
        GScratchDirectory const second("gem_scratch_directory_second");
        std::ofstream("in_second.txt") << "x";
        CHECK(first.entries().empty());
    }
    CHECK(Fs::equivalent(Fs::current_path(), first.path()));
    CHECK(Fs::exists(first.path()));
}

TEST_CASE(
    "GRecordScratch: the recorder writes into the directory and it is gone afterwards",
    "[common][testing]"
) {
    Fs::path directory;
    {
        GRecordScratch const scratch("gem_record_scratch_tests", "stream");
        directory = scratch.path();
        CHECK(scratch / "a.csv" == directory / "a.csv");
        CHECK(Gem::Common::Record::recorder().directory() == directory);
        auto stream = Gem::Common::Record::recorder().stream<std::uint64_t>("a", {"n"});
        stream.append(std::uint64_t{1});
        CHECK(Fs::exists(directory / "a.csv"));
    }
    CHECK_FALSE(Fs::exists(directory));
}

/******************************************************************************/

TEST_CASE("scratchDirectory(): each call gives an empty directory", "[common][testing]") {
    auto const dir = scratchDirectory("scratch-directory-test");
    CHECK(entriesIn(dir) == 0);
    std::ofstream(dir / "left-over") << "x";
    CHECK(entriesIn(dir) == 1);
    CHECK(scratchDirectory("scratch-directory-test") == dir);
    CHECK(entriesIn(dir) == 0);
    Fs::remove_all(dir);
}

TEST_CASE("eventually(): tells a condition that came from one that did not", "[common][testing]") {
    int asked = 0;
    CHECK(eventually([&asked] { return ++asked == 3; }));
    CHECK(asked == 3);
    CHECK_FALSE(eventually([] { return false; }, std::chrono::milliseconds(20)));
}

TEST_CASE(
    "GCapturedStream: the stream is itself again when an exception ends the scope",
    "[common][testing]"
) {
    std::ostringstream stream;
    std::string text;
    try {
        GCapturedStream const captured(stream);
        stream << "captured";
        text = captured.text();
        throw std::runtime_error("leaves the scope");
    }
    catch(std::runtime_error const &) {
        stream << "after";
    }
    CHECK(text == "captured");
    CHECK(stream.str() == "after");
}

TEST_CASE(
    "awaitChild(): a child that hangs is killed and told from one that ends",
    "[common][testing]"
) {
    auto const child_that = [](auto const &body) {
        pid_t const child = ::fork();
        REQUIRE(child >= 0);
        if(child == 0) {
            body();
            std::_Exit(3);
        }
        return child;
    };
    auto const ended = awaitChild(child_that([] {}), std::chrono::seconds(30));
    REQUIRE(ended.has_value());
    CHECK(WIFEXITED(ended.value()));
    CHECK(WEXITSTATUS(ended.value()) == 3);

    pid_t const hanging = child_that([] { std::this_thread::sleep_for(std::chrono::minutes(2)); });
    CHECK_FALSE(awaitChild(hanging, std::chrono::milliseconds(50)));
    CHECK(::kill(hanging, 0) == -1); // it is gone
}
