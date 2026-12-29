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
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Geneva headers go here
#include "common/record/GRecorder.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

class GOptimizationAlgorithmBase;

/******************************************************************************/
/**
 * The stream of a pluggable monitor (GMonitorBase) in the recorder (Gem::Common::Record), and
 * what every shipped monitor's rows share. A monitor holds one as a member:
 *
 * - **Transient.** It is no part of the monitor's configuration: a copy of it is empty,
 *   so a monitor's copy constructor can stay defaulted and a clone has no stream of its own; an
 *   assigned monitor keeps its own stream.
 * - **Declared at INIT.** A monitor declares its stream (declare()) at INIT when it is not
 *   open (isOpen()): at the first INIT, and after the stream was closed. In a GOptimizer chain
 *   the later algorithms find it open and record into the same stream. A run resumed from a
 *   checkpoint appends to the files (GStreamOptions::resume), after cutting them back to the
 *   checkpoint: the rows recorded after it by the earlier run are dropped (declare()).
 * - **The first three columns.** Every row begins with "algorithm" (its name), "iteration" (the
 *   algorithm's own iteration) and "chain_iteration": the iteration counted through a GOptimizer
 *   chain, so that a plot over it does not jump back when the next algorithm starts at 0 (row()).
 *   The algorithm knows how many iterations of the chain ran before it
 *   (GOptimizationAlgorithmBase::chainOffset()); a checkpoint carries that number, so a run
 *   resumed from a checkpoint of a later algorithm of a chain goes on counting where it stood.
 */
class GMonitorStream {
public:
    /** @brief An empty holder */
    GMonitorStream() = default;
    /**
     * @brief A copy is empty: the stream belongs to the object that declared it
     * @param cp The holder copied from (its stream is not taken)
     */
    GMonitorStream([[maybe_unused]] GMonitorStream const &cp) { /* nothing */
    }
    /**
     * @brief The target keeps its own stream @param cp The holder assigned from (nothing is
     * taken) @return This holder
     */
    GMonitorStream &operator=([[maybe_unused]] GMonitorStream const &cp) {
        return *this;
    }
    /** @brief Takes over the stream of another holder */
    GMonitorStream(GMonitorStream &&) noexcept = default;
    /** @brief Closes this holder's stream and takes over that of another */
    GMonitorStream &operator=(GMonitorStream &&) noexcept = default;
    /** @brief Closes the stream (GStream) */
    ~GMonitorStream() = default;

    /** @brief Declares the stream: the three first columns, then the monitor's own */
    void declare(
        std::string const &name,
        std::vector<Gem::Common::Record::GColumn> columns,
        GOptimizationAlgorithmBase const &goa,
        std::vector<std::unique_ptr<Gem::Common::Record::GSink>> sinks = {}
    );
    /** @brief The start of a row: the values of the three first columns */
    [[nodiscard]] Gem::Common::Record::GRow row(GOptimizationAlgorithmBase const &goa);
    /**
     * @brief The start of a row of the last iteration that ran, for a monitor called at END: the
     * algorithm has counted on by then
     */
    [[nodiscard]] Gem::Common::Record::GRow lastRow(GOptimizationAlgorithmBase const &goa);
    /** @brief Appends a row that begins with row() */
    void append(Gem::Common::Record::GRow row);
    /** @brief Whether the holder has a stream that is open */
    [[nodiscard]] bool isOpen() const;

private:
    /** @brief The algorithm's current iteration counted through a GOptimizer chain */
    [[nodiscard]] static std::uint64_t chainIteration(GOptimizationAlgorithmBase const &goa);

    Gem::Common::Record::GStream stream_; ///< The stream
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
