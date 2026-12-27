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
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

// Geneva headers go here
#include "GDemoProcessingContainers.hpp"
#include "GLateReturnTestSupport.hpp"
#include "courtier/GCommandContainerT.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/consumers/GNetworkedConsumerT.hpp"

/******************************************************************************/
/**
 * @file
 * The capacity of a networked consumer for late returns, asked of a consumer of any family.
 */

namespace Gem::Courtier::Tests {

/******************************************************************************/
/**
 * @brief How many of @p n_items late returns a consumer keeps: a program sees the setting
 * late_return_capacity_factor only in this number
 * @param consumer The consumer @param n_items The size of the batch @return The number
 */
inline std::size_t
keptLateReturns(GNetworkedConsumerT<GFaultyContainer> &consumer, std::size_t n_items) {
    std::vector<std::unique_ptr<GFaultyContainer>> items;
    items.reserve(n_items);
    for(std::size_t i = 0; i < n_items; ++i) {
        items.push_back(std::make_unique<GFaultyContainer>(i));
    }
    return returnLate(
               consumer,
               items,
               [](std::unique_ptr<GFaultyContainer> item) {
                   item->process();
                   GCommandContainerT<GFaultyContainer> frame{GFrameKind::RESULT};
                   frame.setOutcome(item->processingOutcome());
                   frame.setItem(std::move(item));
                   return frame;
               }
    ).size();
}

/******************************************************************************/

} /* namespace Gem::Courtier::Tests */
