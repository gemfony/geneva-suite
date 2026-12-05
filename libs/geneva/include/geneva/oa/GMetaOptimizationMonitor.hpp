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
#include <cstddef>
#include <string>
#include <string_view>
#include <tuple>

// Geneva headers go here
#include "common/GReflectiveInterfaceT.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GMonitorStream.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"

namespace Gem::Geneva {

/******************************************************************************/
/**
 * Follows a meta-optimization: in each reported iteration it records, for each of the best
 * candidates of the iteration (at most setNBest(), default 3), its rank, its raw primary fitness and
 * the value of every knob (OA::GMetaUmbrellaI::knobs()), as CSV, and a GPlotSink draws the fitness
 * and each knob over the iterations ("<stream>.C"; with more than one candidate per iteration as
 * points, else as curves). The columns of the knobs come from the first candidate it sees; it serves
 * every umbrella that implements OA::GMetaUmbrellaI (GMetaOptimizerIndividualT and
 * GMetaOptimizerProgramIndividual) and refuses another individual. Its stream (default
 * "meta_optimization") is declared at the first INIT, ends with the run, and a run resumed from a
 * checkpoint appends to it.
 */
class GMetaOptimizationMonitor // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GReflectiveInterfaceT<
        GMetaOptimizationMonitor,
        Gem::Geneva::OptimizationAlgorithms::GMonitorBase> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief Single declaration of this class'es local data members; the stream is transient */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("n_best_", self.n_best_),
            Gem::Common::make_member("stream_name_", self.stream_name_)
        );
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the generated name_() and compare token */
    static constexpr std::string_view class_name = "GMetaOptimizationMonitor";

    /** @brief The default constructor */
    GMetaOptimizationMonitor() = default;
    /** @brief The copy constructor; the copy has no stream of its own (GMonitorStream) */
    GMetaOptimizationMonitor(const GMetaOptimizationMonitor &cp) = default;
    /** @brief The destructor */
    ~GMetaOptimizationMonitor() override = default;

    /** @brief Sets the name of the stream, which also names its files */
    void setStreamName(std::string stream_name);
    /** @brief The name of the stream */
    [[nodiscard]] std::string getStreamName() const;
    /** @brief Sets how many of the best candidates of an iteration are recorded (at least 1) */
    void setNBest(std::size_t n_best);
    /** @brief How many of the best candidates of an iteration are recorded */
    [[nodiscard]] std::size_t getNBest() const;

private:
    /** @brief Declares the stream at the first INIT and records the best at ITERATION */
    void observe_(InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override;

    std::size_t n_best_ = 3;                        ///< The candidates recorded per iteration
    std::string stream_name_ = "meta_optimization"; ///< The name of the stream
    OA::GMonitorStream stream_; ///< transient: the stream of the running job; a copy has none
};

/******************************************************************************/

} /* namespace Gem::Geneva */
