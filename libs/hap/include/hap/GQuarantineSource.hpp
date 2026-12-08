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
 * The number of 64-bit words a QUARANTINE proxy reads in place per claimed span.
 */
inline constexpr std::size_t QUARANTINE_CHUNK_WORDS = 4096;

namespace Detail {

/******************************************************************************/
/**
 * @brief Claims the next span (QUARANTINE_CHUNK_WORDS words) of the process-wide staging ring, to be
 * read in place.
 *
 * The ring is common's Gem::Common::Concurrency::GSPMCStagingRingT, filled by a background thread;
 * the conditions under which a read that meets a refill is harmless are stated there.
 */
const std::uint64_t *quarantineClaimSpan();

/******************************************************************************/

} /* namespace Detail */
} /* namespace Gem::Hap */
