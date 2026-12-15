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
#include "geneva/GNamespaceAliases.hpp"

// Standard header files go here
#include <string>
#include <string_view>
#include <tuple>

// Geneva headers go here
#include "common/GReflectiveInterfaceT.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GMonitorStream.hpp"

namespace Gem::Geneva {

/******************************************************************************/
/**
 * The base of the monitors that record a stream: the name of the stream, which also names its
 * files ("<name>.csv", for a plotting monitor "<name>.C"), and the stream itself (GMonitorStream).
 * A recording monitor declares the stream at INIT when it is not open and appends one row per
 * recorded item; the stream ends with the run or with the monitor, and a run resumed from a
 * checkpoint appends to it. Two monitors of one class in one process need different stream names.
 */
// The qualified name of the base stays in one piece: Doxygen does not resolve a base split after
// "::", and the list of the public API (docs/api-surface) would miss the inherited members.
// clang-format off
class GRecordingMonitor // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GReflectiveInterfaceBaseT<
        GRecordingMonitor,
        Gem::Geneva::OptimizationAlgorithms::GMonitorBase> {
    // clang-format on
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief The members of this slice: the name of the stream; the stream is transient */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(Gem::Common::makeMember("stream_name_", self.stream_name_));
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the generated name_() and compare token */
    static constexpr std::string_view class_name = "GRecordingMonitor";

    ~GRecordingMonitor() override = default;

    /** @brief Sets the name of the stream, which also names its files */
    void setStreamName(std::string stream_name);
    /** @brief The name of the stream */
    [[nodiscard]] std::string streamName() const;

protected:
    /** @brief A monitor that records into the stream of the given default name */
    explicit GRecordingMonitor(std::string stream_name);
    /** @brief The copy constructor; the copy has no stream of its own (GMonitorStream) */
    GRecordingMonitor(const GRecordingMonitor &cp) = default;

    OA::GMonitorStream stream_; ///< transient: the stream of the running job; a copy has none

private:
    std::string stream_name_; ///< The name of the stream
};

/******************************************************************************/

} /* namespace Gem::Geneva */
