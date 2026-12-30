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
#include <array>
#include <string>
#include <string_view>
#include <utility>

// Geneva headers go here
#include "common/GCommonEnums.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief What ends: the action of a halt criterion (Halt), and what the setting on_unresolved asks for when an
 * algorithm cannot go on with a submission, because one that needs every value has a slot without a result
 * after its retries and copies, or because nothing of a submission could be evaluated at all
 */
enum class HaltAction : Gem::Common::ENUMBASETYPE {
    END_ALGORITHM = 0, ///< The algorithm ends and hands its best on (to the next of a chain)
    /**
     * The whole run ends. With on_unresolved optimize() throws with what was observed; a halt criterion is a
     * regular end
     */
    END_RUN = 1
};

/** @brief The names of the actions, as a configuration file holds them */
constexpr auto gem_enum_names(HaltAction) {
    return std::to_array<std::pair<HaltAction, std::string_view>>(
        {{HaltAction::END_ALGORITHM, "END_ALGORITHM"}, {HaltAction::END_RUN, "END_RUN"}}
    );
}

/******************************************************************************/
/** @brief What a halt says about the search, for a reader or a statistic; it steers nothing */
enum class HaltKind : Gem::Common::ENUMBASETYPE {
    STANDSTILL = 0,   ///< The search gets no further; a new one from another start may
    LIMIT = 1,        ///< A limit cut the search off
    GOAL_REACHED = 2, ///< A value as good as asked for was found
    STOPPED = 3,      ///< The user stopped it, by a signal, a call or the termination file
    WORK_DONE = 4     ///< The algorithm has done all it had to do (a scan, an error estimate)
};

/** @brief The names of the kinds */
constexpr auto gem_enum_names(HaltKind) {
    return std::to_array<std::pair<HaltKind, std::string_view>>(
        {{HaltKind::STANDSTILL, "STANDSTILL"},
         {HaltKind::LIMIT, "LIMIT"},
         {HaltKind::GOAL_REACHED, "GOAL_REACHED"},
         {HaltKind::STOPPED, "STOPPED"},
         {HaltKind::WORK_DONE, "WORK_DONE"}}
    );
}

/******************************************************************************/
/**
 * @brief What a halt criterion gives when it is reached: what is to end, what that says about the search, the
 * name of the criterion, and why() with the numbers of the case
 */
struct Halt {
    HaltAction action = HaltAction::END_ALGORITHM; ///< What ends
    HaltKind kind = HaltKind::LIMIT;               ///< What it says about the search
    std::string name; ///< The name of the criterion; of a setting's limit its key ("max_duration")
    std::string reason; ///< The text of why()

    /** @brief Why the run halted, with the numbers of the case, as the log says it @return The text */
    [[nodiscard]] const std::string &why() const noexcept {
        return reason;
    }
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
