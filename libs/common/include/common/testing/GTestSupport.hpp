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
 * a bounded wait for a condition, the lines of a file, a command line to parse and an environment
 * variable set for a scope. They need neither Catch2 nor anything of the collection, so a test
 * program and a helper program that a test starts may both include this header.
 */

#pragma once

// Standard header files go here
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <utility>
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
 * so each call gives a path a test may create anew. The path holds the process id: a child process
 * (inChild()) that calls this gets another one than its parent.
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
/**
 * @brief A new, empty directory at scratchPath() of @p name
 *
 * @param name The name of the directory
 * @return Its path
 */
inline std::filesystem::path scratchDirectory(std::string const &name) {
    auto directory = scratchPath(name);
    std::filesystem::create_directories(directory);
    return directory;
}

/******************************************************************************/
/** @brief The number of entries in a directory @param dir The directory @return The number */
inline std::size_t entriesIn(std::filesystem::path const &dir) {
    return static_cast<std::size_t>(std::distance(
        std::filesystem::directory_iterator(dir),
        std::filesystem::directory_iterator()
    ));
}

/******************************************************************************/
/**
 * @brief Polls @p condition, once a millisecond, until it holds or @p patience has passed
 *
 * @param condition What is waited for
 * @param patience How long at most
 * @return Whether the condition held in time
 */
template <typename condition_type>
bool eventually(
    condition_type condition,
    std::chrono::milliseconds patience = std::chrono::milliseconds{std::chrono::seconds(10)}
) {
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
/**
 * @brief A command line as main() receives it, built from words, for a test that parses one
 *
 * The program name "prog" comes first; argv() ends with a null pointer. The pointers point into
 * the object's own strings, so it is neither copied nor moved.
 */
class GCommandLine {
public:
    /**
     * @brief Builds the command line from its arguments
     *
     * @param args The words after the program name
     */
    explicit GCommandLine(std::vector<std::string> args)
      : args_(std::move(args)) {
        args_.insert(args_.begin(), "prog");
        pointers_.reserve(args_.size() + 1);
        for(auto &arg : args_) {
            pointers_.push_back(arg.data());
        }
        pointers_.push_back(nullptr);
    }
    GCommandLine(GCommandLine const &) = delete;
    GCommandLine(GCommandLine &&) = delete;
    GCommandLine &operator=(GCommandLine const &) = delete;
    GCommandLine &operator=(GCommandLine &&) = delete;
    ~GCommandLine() = default;

    /** @brief The number of words, the program name included */
    [[nodiscard]] int argc() const {
        return static_cast<int>(args_.size());
    }
    /** @brief The words as main()'s argv */
    [[nodiscard]] char **argv() {
        return pointers_.data();
    }

private:
    std::vector<std::string> args_;
    std::vector<char *> pointers_;
};

/******************************************************************************/
/**
 * @brief Sets an environment variable for its lifetime and restores the earlier state afterwards
 *
 * The environment of a process is not thread safe: a test sets a variable only while no other
 * thread of its own reads or writes the environment.
 */
class GScopedEnvironmentVariable {
public:
    /**
     * @brief Sets the variable
     *
     * @param name The name of the variable
     * @param value Its value for the lifetime of this object
     */
    GScopedEnvironmentVariable(std::string name, std::string const &value)
      : name_(std::move(name)) {
        // NOLINTNEXTLINE(concurrency-mt-unsafe): see the class comment
        if(char const *earlier = std::getenv(name_.c_str())) {
            earlier_ = std::string(earlier);
        }
        // NOLINTNEXTLINE(concurrency-mt-unsafe): see the class comment
        ::setenv(name_.c_str(), value.c_str(), 1);
    }
    /** @brief Restores the value the variable had before, or removes it */
    ~GScopedEnvironmentVariable() {
        if(earlier_) {
            // NOLINTNEXTLINE(concurrency-mt-unsafe): see the class comment
            ::setenv(name_.c_str(), earlier_->c_str(), 1);
        }
        else {
            // NOLINTNEXTLINE(concurrency-mt-unsafe): see the class comment
            ::unsetenv(name_.c_str());
        }
    }
    GScopedEnvironmentVariable(GScopedEnvironmentVariable const &) = delete;
    GScopedEnvironmentVariable(GScopedEnvironmentVariable &&) = delete;
    GScopedEnvironmentVariable &operator=(GScopedEnvironmentVariable const &) = delete;
    GScopedEnvironmentVariable &operator=(GScopedEnvironmentVariable &&) = delete;

private:
    std::string name_;
    std::optional<std::string> earlier_;
};

/******************************************************************************/

} /* namespace Gem::Common::Testing */
