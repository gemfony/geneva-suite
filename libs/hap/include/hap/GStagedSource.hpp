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
#include <cstdint>

namespace Gem::Hap {

/******************************************************************************/
/**
 * The number of 64-bit words a STAGED proxy copies per claim, and the size of each of its two private
 * chunks: large enough that the claim costs a negligible fraction of a draw.
 */
inline constexpr std::size_t STAGED_CHUNK_WORDS = 4096;

namespace Detail {

/******************************************************************************/
/**
 * @brief Copies the next chunk (STAGED_CHUNK_WORDS words) of the process-wide staging ring into dst.
 *
 * The ring is common's Gem::Common::Concurrency::GSPMCStagingRingT, filled by a background thread
 * (see there for the claim and the refill).
 */
void stagedClaim(std::uint64_t *dst);

/******************************************************************************/

} /* namespace Detail */
} /* namespace Gem::Hap */
