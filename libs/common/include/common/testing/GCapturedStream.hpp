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
#include <ostream>
#include <sstream>
#include <streambuf>
#include <string>

namespace Gem::Common::Testing {

/******************************************************************************/
/**
 * @brief Collects what is written to a stream of the process (std::cout, std::cerr, std::clog)
 * while it lives, and gives the stream its buffer back when it goes out of scope, also when a
 * check or an exception ends the test case in between
 *
 * What the stream receives does not reach the terminal meanwhile. The guards of one stream end in
 * the reverse order of their start.
 */
class GCapturedStream {
public:
    /** @brief Starts to collect @param stream The stream; it must outlive the guard */
    explicit GCapturedStream(std::ostream &stream)
      : stream_(stream)
      , previous_(stream.rdbuf(captured_.rdbuf())) { /* nothing */
    }
    GCapturedStream(GCapturedStream const &) = delete;
    GCapturedStream(GCapturedStream &&) = delete;
    GCapturedStream &operator=(GCapturedStream const &) = delete;
    GCapturedStream &operator=(GCapturedStream &&) = delete;
    /** @brief Gives the stream its buffer back */
    ~GCapturedStream() {
        stream_.rdbuf(previous_);
    }

    /** @brief What was written so far @return The text */
    [[nodiscard]] std::string text() const {
        return captured_.str();
    }

private:
    std::ostringstream captured_; ///< Holds what was written
    std::ostream &stream_;        ///< The stream
    std::streambuf *previous_;    ///< Its own buffer
};

/******************************************************************************/

} /* namespace Gem::Common::Testing */
