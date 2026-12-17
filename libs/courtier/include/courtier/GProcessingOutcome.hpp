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

// Standard headers go here
#include <optional>
#include <string>

// Geneva headers go here
#include "common/GArchiveNamed.hpp" // archiveNamed
#include "courtier/GCourtierEnums.hpp"

namespace Gem::Courtier {

/******************************************************************************/
/**
 * The processing LIFECYCLE a worker reports back for one dispatched slot -- courtier's own half of a
 * RESULT frame.
 *
 * Everything here is transport/scheduling state that courtier itself acts on: the status decides whether
 * the reconciliation loop sees a slot as processed, failed or missing; the error text is what a failure
 * reports; the timings say how long the stages took; the correlation id routes the return to its slot. None
 * of it says anything about the PROBLEM being solved -- that lives in the frame's library tag and payload,
 * which courtier only relays.
 *
 * Carrying the lifecycle in the frame rather than inside a returned work item is what makes a
 * payload-only return possible at all: a library may answer with a small results record instead of a whole
 * work item, and the slot's status/timing/routing still arrive intact.
 */
struct GProcessingOutcome {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;

    /**
     * @brief (De)serialises the outcome. Written in the head of WORK and RESULT frames (see
     * GFrameHead), where it names the item.
     * @tparam archive_type The GArchive codec type
     * @param ar The archive to read from / write to
     * @param version The (unused) serialization version number
     */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        using Gem::Common::archiveNamed;
        archiveNamed(ar, "status", status);
        archiveNamed(ar, "error_descriptions", error_descriptions);
        archiveNamed(ar, "pre_processing_time", pre_processing_time);
        archiveNamed(ar, "processing_time", processing_time);
        archiveNamed(ar, "post_processing_time", post_processing_time);
        archiveNamed(ar, "program_exit_code", program_exit_code);
        archiveNamed(ar, "program_signal", program_signal);
        archiveNamed(ar, "program_output_tail", program_output_tail);
        archiveNamed(ar, "correlation_id", correlation_id);
        archiveNamed(ar, "submission_uuid_hi", submission_uuid[0]);
        archiveNamed(ar, "submission_uuid_lo", submission_uuid[1]);
    }
    ///////////////////////////////////////////////////////////////////////

    ProcessingStatus status = ProcessingStatus::UNPROCESSED; ///< How the evaluation ended
    std::string error_descriptions;   ///< Accumulated error text (empty on success)
    double pre_processing_time = 0.;  ///< Pre-processing duration (seconds)
    double processing_time = 0.;      ///< Processing duration (seconds)
    double post_processing_time = 0.; ///< Post-processing duration (seconds)
    /// A failed external program: its exit status, if it exited (not set: not known)
    std::optional<int> program_exit_code;
    std::optional<int> program_signal;      ///< A failed external program: the signal that ended it
    std::string program_output_tail;        ///< A failed external program: the end of its output
    CORRELATION_ID_TYPE correlation_id = 0; ///< (batch, slot) routing token of the slot
    /**
     * The item's stable lineage id; its first half names the process that handed the item out and
     * is checked at check-in
     */
    SUBMISSION_UUID_TYPE submission_uuid{0, 0};
};

/******************************************************************************/

} /* namespace Gem::Courtier */
