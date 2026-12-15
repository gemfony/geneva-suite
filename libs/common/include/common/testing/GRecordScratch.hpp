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
 * @file GRecordScratch.hpp
 *
 * @brief A directory of a test's own that is the directory of the recorder while the test runs.
 */

#pragma once

// Standard header files go here
#include <chrono>
#include <filesystem>
#include <string>
#include <system_error>

// Geneva header files go here
#include "common/GLogger.hpp"
#include "common/record/GRecorder.hpp"
#include "common/testing/GTestSupport.hpp"

namespace Gem::Common::Testing {

/******************************************************************************/
/**
 * @brief Sets a fresh directory as the directory of the recorder and, when it goes out of scope,
 * resets the log targets (which closes the stream of a GRecordLogTarget), closes every stream of
 * the recorder and removes the directory with everything in it
 *
 * The directory is `processScratchPath(prefix) / <tag>_<time>`: unique per process, test case and
 * moment. The recorder creates it when the first stream opens.
 */
class GRecordScratch {
public:
    /**
     * @brief Chooses the directory and sets it as the recorder's directory
     *
     * @param prefix The name of the directory of this process below the temporary directory
     * @param tag The name of the test case, which makes the directory unique within the process
     */
    GRecordScratch(std::string const &prefix, std::string const &tag)
      : dir_(
            processScratchPath(prefix) /
            (tag + "_" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))
        ) {
        Record::recorder().setDirectory(dir_);
    }
    GRecordScratch(GRecordScratch const &) = delete;
    GRecordScratch(GRecordScratch &&) = delete;
    GRecordScratch &operator=(GRecordScratch const &) = delete;
    GRecordScratch &operator=(GRecordScratch &&) = delete;
    /** @brief Resets the log targets, closes the recorder's streams and removes the directory */
    ~GRecordScratch() {
        GEM_LOGGER.resetLogTargets();
        Record::recorder().closeAll();
        std::error_code ignored;
        std::filesystem::remove_all(dir_, ignored);
    }

    /** @brief The directory */
    [[nodiscard]] std::filesystem::path const &path() const {
        return dir_;
    }
    /** @brief The path of @p name in the directory */
    std::filesystem::path operator/(std::string const &name) const {
        return dir_ / name;
    }

private:
    std::filesystem::path dir_;
};

/******************************************************************************/

} /* namespace Gem::Common::Testing */
