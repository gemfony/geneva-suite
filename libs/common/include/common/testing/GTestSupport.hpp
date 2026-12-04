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
 * @file GTestSupport.hpp
 *
 * @brief Small helpers that test programs of every library share: paths to write to of their own,
 * a bounded wait for a condition and the lines of a file. They need neither Catch2 nor anything of the collection, so a test
 * program and a helper program that a test starts may both include this header.
 */

#pragma once

// Standard header files go here
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

// POSIX headers go here
#include <unistd.h> // getpid(): processScratchPath()

namespace Gem::Common::Testing {

/******************************************************************************/
/**
 * @brief The path below the temporary directory that a test of this process writes to under @p name
 *
 * @p name is split into its stem and its extension; the path is
 * `<temporary directory>/<stem>_<process id><extension>`. Two runs of one test program at the same
 * time (two shards of one suite, two build trees, a run by hand beside ctest) thus never write,
 * refuse or remove each other's files. Nothing is created: a test creates the directory it needs and
 * removes what it creates.
 *
 * @param name A file name with its extension, or a directory name
 * @return The path of this process for @p name
 */
inline std::filesystem::path processScratchPath(std::string const &name) {
    std::filesystem::path const parts(name);
    return std::filesystem::temp_directory_path() /
           (parts.stem().string() + "_" + std::to_string(::getpid()) + parts.extension().string());
}

/******************************************************************************/
/**
 * @brief A path for @p name in the scratch directory of this process, with nothing at it
 *
 * The directory (processScratchPath("gem_test_scratch")) is created if it is missing; whatever is
 * at the path already -- a file or a directory a section of the same test case left -- is removed,
 * so each call gives a path a test may create anew.
 *
 * @param name A file or directory name, with the extension a test needs
 * @return The path
 */
inline std::filesystem::path scratchPath(std::string const &name) {
    auto const directory = processScratchPath("gem_test_scratch");
    std::filesystem::create_directories(directory);
    auto path = directory / name;
    std::filesystem::remove_all(path);
    return path;
}

/******************************************************************************/
/** How long eventually() waits unless it is told: room for something that is due soon on a loaded host */
constexpr std::chrono::milliseconds EVENTUALLYPATIENCE{std::chrono::seconds(10)};

/******************************************************************************/
/**
 * @brief Polls @p condition, once a millisecond, until it holds or @p patience has passed
 *
 * @param condition What is waited for
 * @param patience How long at most
 * @return Whether the condition held in time
 */
template <typename condition_type>
bool eventually(condition_type condition, std::chrono::milliseconds patience = EVENTUALLYPATIENCE) {
    const auto give_up_at = std::chrono::steady_clock::now() + patience;
    while(std::chrono::steady_clock::now() < give_up_at) {
        if(condition()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return condition();
}

/******************************************************************************/
/**
 * @brief The lines of a file, every one of them
 *
 * Unlike Gem::Common::loadTextLinesFromFile(), which leaves out empty lines, so that a test sees a
 * stray empty line a writer produced. A file that cannot be read has no lines.
 *
 * @param file The file
 * @return Its lines, without their line ends
 */
inline std::vector<std::string> linesOf(std::filesystem::path const &file) {
    std::ifstream in(file);
    std::vector<std::string> lines;
    for(std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    return lines;
}

/******************************************************************************/

} /* namespace Gem::Common::Testing */
