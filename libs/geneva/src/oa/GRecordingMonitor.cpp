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

#include "geneva/oa/GRecordingMonitor.hpp"

#include <string>
#include <utility>

namespace Gem::Geneva {

/******************************************************************************/
/**
 * @brief A monitor that records into the stream of the given default name
 *
 * @param stream_name The default name of the stream of the monitor
 */
GRecordingMonitor::GRecordingMonitor(std::string stream_name)
  : stream_name_(std::move(stream_name)) {
}

/******************************************************************************/
/**
 * @brief Sets the name of the stream, which also names its files
 *
 * @param stream_name The name of the stream
 */
void GRecordingMonitor::setStreamName(std::string stream_name) {
    stream_name_ = std::move(stream_name);
}

/******************************************************************************/
/**
 * @brief The name of the stream
 *
 * @return The name of the stream
 */
std::string GRecordingMonitor::streamName() const {
    return stream_name_;
}

/******************************************************************************/

} /* namespace Gem::Geneva */
