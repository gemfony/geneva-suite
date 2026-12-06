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
 * @brief Tests of GScratchDirectory (common/testing/GScratchDirectory.hpp): the working directory
 * changes into a fresh directory and is restored, the directory is removed, and two guards of one
 * process do not meet.
 */

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "common/record/GRecorder.hpp"
#include "common/testing/GRecordScratch.hpp"
#include "common/testing/GScratchDirectory.hpp"

using Gem::Common::Testing::GRecordScratch;
using Gem::Common::Testing::GScratchDirectory;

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
    "GScratchDirectory: two guards of one process have directories of their own",
    "[common][testing]"
) {
    GScratchDirectory const first("gem_scratch_directory_first");
    {
        GScratchDirectory const second("gem_scratch_directory_second");
        CHECK(first.path() != second.path());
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
