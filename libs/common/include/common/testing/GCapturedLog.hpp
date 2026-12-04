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
 * @file GCapturedLog.hpp
 *
 * @brief A log target that keeps what it is given, so that a test can look at what was logged.
 */

#pragma once

// Standard header files go here
#include <algorithm>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

// Geneva header files go here
#include "common/GLogger.hpp"

namespace Gem::Common::Testing {

/******************************************************************************/
/**
 * @brief A log target that keeps every message it is given, in order
 *
 * A message logged with a source is kept as "[source] message". The logger may call it from any
 * thread.
 */
class GCapturedLog final : public Gem::Common::GBaseLogTarget {
public:
    using Gem::Common::GBaseLogTarget::log;
    using Gem::Common::GBaseLogTarget::logWithSource;

    /** @brief Keeps @p message */
    void log(std::string const &message) const override {
        std::scoped_lock const lock(mutex_);
        messages_.push_back(message);
    }
    /** @brief Keeps @p message, preceded by its @p extension in brackets */
    void logWithSource(std::string const &message, std::string const &extension) const override {
        std::string line = "[";
        line.append(extension).append("] ").append(message);
        this->log(line);
    }
    /** @return The messages kept so far */
    [[nodiscard]] std::vector<std::string> messages() const {
        std::scoped_lock const lock(mutex_);
        return messages_;
    }
    /**
     * @brief The messages kept so far that contain every one of @p parts
     *
     * @param parts The texts a message must contain, anywhere and in any order
     * @return Those messages, in order
     */
    [[nodiscard]] std::vector<std::string>
    messagesWith(std::initializer_list<std::string_view> parts) const {
        std::vector<std::string> found;
        std::scoped_lock const lock(mutex_);
        std::ranges::copy_if(
            messages_,
            std::back_inserter(found),
            [parts](std::string const &message) {
                return std::ranges::all_of(parts, [&message](std::string_view part) {
                    return message.contains(part);
                });
            }
        );
        return found;
    }

private:
    mutable std::mutex mutex_;                  ///< Guards messages_
    mutable std::vector<std::string> messages_; ///< What was logged, in order
};

/******************************************************************************/

} /* namespace Gem::Common::Testing */
