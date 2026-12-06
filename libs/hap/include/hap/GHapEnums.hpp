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
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>

// Boost headers go here

// Geneva headers go here
#include "common/GCommonEnums.hpp"
#include "common/concurrency/GQueueCommon.hpp" // for QueueBackend

namespace Gem::Hap {
/******************************************************************************/
// For bi_normal_distribution

/******************************************************************************/
// The constants of the random factory (GRandomFactory). They are fixed here, not build switches:
// the package size and the queue type are part of installed classes whose inline code a program
// compiles, so a program and the library must agree on them.

/**
 * The number of random words in one package (random_container, a std::array member). A QUEUE proxy
 * takes one package from the factory's queue per DEFAULT_ARRAY_SIZE draws, so the size spreads the
 * cost of the queue over many draws.
 */
inline constexpr std::size_t DEFAULT_ARRAY_SIZE = 10000;

/**
 * The capacity of the factory's buffers of packages. The producers FILL the fresh-package buffer
 * to capacity, so this is a deliberate hap-specific memory budget, NOT the generic queue default
 * (Gem::Common::DEFAULT_BUFFER_SIZE == 5000, which at DEFAULT_ARRAY_SIZE doubles per package would pin
 * ~400 MB of RSS). 64 packages (~5 MB) are ample head-room: consumers drain at most a handful of
 * packages per proxy refill while the producer pool refills continuously; a persistent shortfall
 * shows up in nGetTimeouts() rather than being hidden by a huge buffer.
 */
inline constexpr std::size_t DEFAULT_FACTORY_BUFFER_SIZE = 64;

/**
 * The MPMC-queue backend of the factory's package buffers: the std::deque-backed queue. The
 * preallocated ring buffer is an interface-identical alternative (see
 * Gem::Common::Concurrency::GMPMCQueueT); the choice is part of the factory's member types.
 */
inline constexpr Gem::Common::Concurrency::QueueBackend FACTORY_QUEUE_BACKEND =
    Gem::Common::Concurrency::QueueBackend::DEQUE;

/**
 * How long, in milliseconds, getNewRandomContainer() waits for a package before it returns empty
 * and the proxy tries again: short enough that a draw finds out soon when no producer is left.
 */
inline constexpr std::uint16_t DEFAULT_FACTORY_GET_WAIT = 200;

/**
 * How many seeds getSeed() makes from one batch of fresh entropy before it draws the next batch.
 */
inline constexpr std::size_t DEFAULT_SEED_VECTOR_SIZE = 2000;

/**
 * The fallback number of threads that simultaneously produce [0,1[ random numbers when the core
 * count cannot be determined, and the floor for the hardware-derived count (see
 * autoProducerThreadCount()).
 */
inline constexpr std::uint16_t DEFAULT_01_PRODUCER_THREADS = 2;

/** @brief Divisor applied to Gem::Common::getNHardwareThreads() when auto-sizing the RNG producer pool. */
inline constexpr unsigned int PRODUCER_THREADS_HW_DIVISOR = 4;
/** @brief Upper clamp on the auto-sized producer count (bounds fresh-queue lock contention). */
inline constexpr std::uint16_t MAX_AUTO_PRODUCER_THREADS = 8;

/******************************************************************************/
/**
 * The source strategy a Gem::Hap::GRandomT<source> proxy uses to obtain random numbers.
 *
 * The integer values are fixed (QUEUE=0, LOCAL=1, STAGED=2, QUARANTINE=3), so a streamed or
 * serialized value keeps its meaning.
 */
enum class RandomSource : Gem::Common::ENUMBASETYPE {
    QUEUE = 0, ///< numbers are taken from the central factory (the package queue) -- the default
    LOCAL = 1, ///< numbers are produced locally, from a per-proxy engine seeded by the factory
    STAGED =
        2, ///< numbers are claimed in chunks from a shared, bulk-filled staging pool into a per-proxy double buffer (a number can be handed out twice)
    QUARANTINE =
        3 ///< numbers are read in place from N rotating, bulk-filled pools (benign-race; relies on aligned-64-bit atomicity; a number can be handed out twice)
};

/** @brief The names of the random sources (see gem_enum_names() in GCommonEnums.hpp) */
constexpr auto gem_enum_names(RandomSource) {
    return std::to_array<std::pair<RandomSource, std::string_view>>(
        {{RandomSource::QUEUE, "QUEUE"},
         {RandomSource::LOCAL, "LOCAL"},
         {RandomSource::STAGED, "STAGED"},
         {RandomSource::QUARANTINE, "QUARANTINE"}}
    );
}

/******************************************************************************/
// Re-export the shared numeric enum stream operators (see GCommonEnums.hpp) into Gem::Hap, so
// that argument-dependent lookup finds them for the enums above.
using Gem::Common::operator<<;
using Gem::Common::operator>>;

/******************************************************************************/
} /* namespace Gem::Hap */
