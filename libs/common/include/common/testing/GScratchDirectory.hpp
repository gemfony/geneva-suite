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
 * @file GScratchDirectory.hpp
 *
 * @brief A directory of a test's own that is the working directory while the test runs, for a
 * test of code that writes into the working directory.
 */

#pragma once

// Standard header files go here
#include <filesystem>
#include <set>
#include <string>
#include <system_error>

// Geneva header files go here
#include "common/testing/GTestSupport.hpp"

namespace Gem::Common::Testing {

/******************************************************************************/
/**
 * @brief Creates an empty directory, makes it the working directory and, when it goes out of scope,
 * returns to the earlier working directory and removes the directory with everything in it
 *
 * The directory is processScratchPath() of the name given, so two runs of one test program at the
 * same time do not meet. Two guards alive in one process need two names. The working directory is
 * a property of the process: a test that holds a guard starts no thread of its own that depends on
 * another working directory.
 */
class GScratchDirectory {
public:
    /**
     * @brief Creates the directory, removing what an earlier run of this process left at its path,
     * and makes it the working directory
     *
     * @param name The name of the directory, below the temporary directory of this process
     */
    explicit GScratchDirectory(std::string const &name)
      : previous_(std::filesystem::current_path())
      , path_(processScratchPath(name)) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
        std::filesystem::current_path(path_);
    }
    GScratchDirectory(GScratchDirectory const &) = delete;
    GScratchDirectory(GScratchDirectory &&) = delete;
    GScratchDirectory &operator=(GScratchDirectory const &) = delete;
    GScratchDirectory &operator=(GScratchDirectory &&) = delete;
    /** @brief Returns to the earlier working directory and removes the directory; throws nothing */
    ~GScratchDirectory() {
        std::error_code ignored;
        std::filesystem::current_path(previous_, ignored);
        std::filesystem::remove_all(path_, ignored);
    }

    /** @brief The absolute path of the directory */
    [[nodiscard]] std::filesystem::path const &path() const {
        return path_;
    }
    /** @brief The names of the entries of the directory */
    [[nodiscard]] std::set<std::string> entries() const {
        std::set<std::string> names;
        for(auto const &entry : std::filesystem::directory_iterator(path_)) {
            names.insert(entry.path().filename().string());
        }
        return names;
    }

private:
    std::filesystem::path previous_; ///< The working directory before
    std::filesystem::path path_;     ///< The directory
};

/******************************************************************************/

} /* namespace Gem::Common::Testing */
