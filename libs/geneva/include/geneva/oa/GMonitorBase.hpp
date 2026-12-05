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
#include <tuple>

// Geneva headers go here
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "geneva/GOptimizationEnums.hpp" // InfoMode

namespace Gem::Geneva::OptimizationAlgorithms {

// Forward declaration -- GMonitorBase only takes a reference to the algorithm base, so it needs no
// definition. This is the seam that keeps the (large) GOptimizationAlgorithmBase definition out of
// the include set of monitor-only consumers.
class GOptimizationAlgorithmBase;

/*
 * A monitor watches an optimization algorithm: registered with GOptimizer, an algorithm or its
 * factory, it is called at the start of each algorithm, after every iteration and at its end, and
 * emits what it is made for. A monitor derives from GMonitorBase and implements its private hook
 * observe_().
 */

/*******************************************************************************/
/////////////////////////////////////////////////////////////////////////////////
/*******************************************************************************/
/**
 * The base class -- and the CRTP category root -- of all pluggable optimization
 * monitors.
 *
 * The pluggable-monitor hierarchy is its own category root: it derives directly from
 * Gem::Common::GCommonInterfaceT<GMonitorBase>, so its pointers are unrelated to
 * those of any other category. The common infrastructure
 * (clone/load/compare/name/IO/serialize) is supplied by the CRTP base, instantiated for
 * this root.
 */
// The qualified name of the base stays in one piece: Doxygen does not resolve a base split after
// "::", and the list of the public API (docs/api-surface) would miss the inherited members.
// clang-format off
class GMonitorBase
  : public Gem::Common::GReflectiveInterfaceBaseT<
        GMonitorBase,
        Gem::Common::GCommonInterfaceT<GMonitorBase>> {
    // clang-format on
    ///////////////////////////////////////////////////////////////////////
    // GReflectiveInterfaceAccess lets the GReflectiveInterfaceBaseT base reach this class's
    // localMembers_(); this abstract root is never reconstructed on load.
    friend struct Gem::Common::GReflectiveInterfaceAccess;

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceBaseT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GMonitorBase";

    /***************************************************************************/
    // Defaulted constructors, destructor and assignment operators

    GMonitorBase() = default;
    GMonitorBase(GMonitorBase const &cp) = default;
    GMonitorBase(GMonitorBase &&cp) = default;

    ~GMonitorBase() override = default;

    GMonitorBase &operator=(GMonitorBase const &) = default;
    GMonitorBase &operator=(GMonitorBase &&) = default;

    /***************************************************************************/
    /**
     * @brief Calls the hook observe_() of the monitor: the algorithm calls it at the start, after
     * each iteration and at the end.
     */
    void observe(InfoMode when, GOptimizationAlgorithmBase const &algorithm);

    /**
     * @brief Allows to set the use_raw_evaluation_ variable.
     */
    void setUseRawEvaluation(bool use_raw);

    /**
     * @brief Allows to retrieve the value of the use_raw_evaluation_ variable.
     */
    [[nodiscard]] bool getUseRawEvaluation() const;

    /**
     * @brief Changes this monitor for the standard tests: whether it reports raw evaluations. A
     *  monitor that adds members calls this function and changes its own.
     * @return Whether the monitor was changed (always true)
     */
    bool modifyForTest();

protected:
    /************************************************************************/
    /**
     * @brief Single declaration of this class'es local data members.
     *
     * @return A tuple of named members used by the comparison and serialization framework
     */
    // The member list is written ONCE, in the static template helper below; the two localMembers()
    // overloads are trivial forwarders. self_type is deduced as the (const) class type.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("use_raw_evaluation_", self.use_raw_evaluation_)
        );
    }

    // load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceBaseT base (clone_ stays pure -- this is the abstract
    // category root) from class_name and the localMembers_() declaration above.

    /***************************************************************************/
    // Data

    bool use_raw_evaluation_ = false; ///< Whether the raw (untransformed) evaluation is reported

private:
    /**
     * @brief The hook a monitor implements: what it does at the start of an algorithm, after each
     * iteration and at the end (pure virtual).
     *
     * @param when The stage: InfoMode::INIT, InfoMode::ITERATION or InfoMode::END
     * @param algorithm The algorithm being monitored; valid during the call only
     */
    virtual void observe_(InfoMode when, GOptimizationAlgorithmBase const &algorithm) = 0;
};

/*******************************************************************************/
/////////////////////////////////////////////////////////////////////////////////
/*******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
