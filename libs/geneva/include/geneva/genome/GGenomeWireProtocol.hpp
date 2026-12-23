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
#include <cstdint>
#include <vector>

// Geneva headers go here
#include "common/GArchiveNamed.hpp" // archiveNamed
#include "common/GLogger.hpp"
#include "courtier/GWireProtocolT.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GIndividualProcessingResult.hpp"

namespace Gem::Geneva::Genome {

/******************************************************************************/
/**
 * What a message MEANS in Geneva's use of the courtier transport.
 *
 * Courtier owns the frame vocabulary (GFrameKind) and never learns these: it carries the tag as an
 * opaque number and hands it back to the seam below. Geneva alone decides what each one implies.
 *
 * The values are part of the wire format and are therefore stable.
 *
 * A worker may change the individual it processes: a pre- or a post-processor that runs on it may
 * replace its parameters (a client that runs an optimization of its own on the individual does so
 * in a post-processor). The return then carries the whole individual, so that the server holds the
 * parameters its results belong to.
 *
 * - `EVALUATE`: server -> worker, evaluate this individual.
 * - `EVALUATION`: worker -> server, the computed results of an individual whose genome the worker
 *   did not change (a GEvaluationResults).
 * - `EVALUATED_AND_MODIFIED`: worker -> server, the whole individual, whose genome (its parameter
 *   values or its layout) the worker changed.
 */
//! [courtier-geneva-commands#1]
enum class GenevaCommand : std::uint32_t {
    EVALUATE = 0,              ///< server -> worker: evaluate this
    EVALUATION = 1,            ///< worker -> server: the results only
    EVALUATED_AND_MODIFIED = 2 ///< worker -> server: the whole individual
};
//! [courtier-geneva-commands#1]

/******************************************************************************/
/**
 * The payload of an `EVALUATION` message: exactly the two OUTPUTS an evaluation produces.
 *
 * A worker that did not change the genome has nothing to return but these -- the result store and the
 * feasibility level. Everything else about the individual (its parameters, its structural layout, its
 * pre-/post-processors, the shared problem policy, the algorithm-owned scratch) the server already holds
 * and keeps. The payload therefore has the size of the two arrays, and it does not grow with whatever
 * data a derived individual happens to carry.
 *
 * Courtier never reads this: it is the library payload of a RESULT frame, relayed as opaque content.
 *
 * `results` holds one {raw, transformed, set} entry per criterion; `validity_level` is the computed
 * feasibility level (<= 1 means feasible).
 */
//! [courtier-geneva-commands#2]
struct GEvaluationResults {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;

    /**
     * @brief (De)serialises the results and the validity level.
     * @tparam archive_type The GArchive codec type
     * @param ar The archive to read from / write to
     * @param version The (unused) serialization version number
     */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] unsigned version) {
        Gem::Common::archiveNamed(ar, "results", results);
        Gem::Common::archiveNamed(ar, "validity_level", validity_level);
    }
    ///////////////////////////////////////////////////////////////////////

    std::vector<GIndividualProcessingResult> results; ///< per criterion
    double validity_level = 0.;                       ///< feasibility
};
//! [courtier-geneva-commands#2]

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */

namespace Gem::Courtier {

/******************************************************************************/
/**
 * Geneva's answers to the three questions courtier cannot answer about a message.
 *
 * This specialization is defined in a header that GGenome.hpp itself includes, so no translation unit
 * can instantiate a courtier transport for a Geneva individual without it -- the primary template's
 * degenerate protocol can never be picked up by accident.
 */
template <>
struct GWireProtocolT<Gem::Geneva::Genome::GGenome> {
    /** @brief An ordinary return carries only what an evaluation produced. */
    using payload_type = Gem::Geneva::Genome::GEvaluationResults;

    /** @brief @return The tag on a dispatched work item: evaluate it. */
    static std::uint32_t workTag() {
        return static_cast<std::uint32_t>(Gem::Geneva::Genome::GenevaCommand::EVALUATE);
    }

    /**
     * @brief Worker side: chooses the message a processed individual comes back as.
     *
     * An evaluation reads the genome and does not change it; only a pre- or a post-processor may (a
     * post-processor that refines the individual by an optimization of its own replaces its
     * parameters). An individual whose processing wrote neither a parameter value nor the layout --
     * the overwhelmingly common case -- answers with an `EVALUATION`: the two computed outputs,
     * nothing else. One whose processing wrote one goes back whole, as `EVALUATED_AND_MODIFIED`, also
     * if the values written are those it had. The functions that write record it
     * (GProcessable::beforeContentChange_()); nothing is compared. The choice is a message type, not a
     * flag inside a payload.
     *
     * @param item The processed individual
     * @param tag Receives the GenevaCommand describing the return
     * @param payload Receives the computed results, for an `EVALUATION`
     * @return true if the whole individual travels back, false if @p payload replaces it
     */
    static bool buildReturn(
        const Gem::Geneva::Genome::GGenome &item,
        std::uint32_t &tag,
        payload_type &payload
    ) {
        if(contentChanged(item)) {
            tag = static_cast<std::uint32_t>(
                Gem::Geneva::Genome::GenevaCommand::EVALUATED_AND_MODIFIED
            );
            return true;
        }
        tag = static_cast<std::uint32_t>(Gem::Geneva::Genome::GenevaCommand::EVALUATION);
        payload.results = item.storedResults();
        payload.validity_level = item.validityLevel();
        return false;
    }

    /**
     * @brief Server side: writes a returned message onto the live population element it belongs to.
     *
     * The element is reconciled in place -- its heap address is load-bearing (a concurrent per-individual
     * prefetch may hold a snapshot of population addresses across the submission), so nothing is swapped
     * out. The OA-owned scratch is never re-copied: it is stripped on the wire and the element's own copy
     * is the live one.
     *
     * @param slot The live population element the return belongs to
     * @param tag The GenevaCommand the worker chose
     * @param payload The computed results, for an `EVALUATION`
     * @param item The returned individual, for an `EVALUATED_AND_MODIFIED`
     */
    static void applyReturn(
        Gem::Geneva::Genome::GGenome &slot,
        std::uint32_t tag,
        const payload_type *payload,
        const Gem::Geneva::Genome::GGenome *item
    ) {
        using Gem::Geneva::Genome::GenevaCommand;
        switch(static_cast<GenevaCommand>(tag)) {
        case GenevaCommand::EVALUATION:
            if(payload != nullptr) {
                // The genome, the layout and the algorithm-owned scratch stay the element's own: the
                // worker changed none of them, and the server has held them correctly all along.
                slot.setStoredResults(payload->results);
                slot.setValidityLevel(payload->validity_level);
            }
            break;

        case GenevaCommand::EVALUATED_AND_MODIFIED:
            if(item != nullptr) {
                slot.absorbGenomeFrom(*item); // the worker changed the genome -> take it
                slot.absorbResultsFrom(*item);
            }
            break;

        default:
            GEM_LOGGER << "Got a return carrying the unexpected geneva command " << tag << '\n'
                       << "The return is ignored; the slot keeps its previous state." << '\n'
                       << GEM_WARNING;
            break;
        }
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier */
