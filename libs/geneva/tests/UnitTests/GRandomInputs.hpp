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

/**
 * @file GRandomInputs.hpp
 *
 * @brief The random inputs of the tests that check a property on many drawn cases: a seeded engine of
 * the standard library and the draws both the genome properties and the stress test of the algorithms
 * need. The seed is printed with a failure, so that the same inputs can be drawn again
 * (G_PROPERTY_SEED=<seed> in the environment).
 */

#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <utility>

#include "common/GCommonHelperFunctionsT.hpp"

namespace Gem::Geneva::Tests {

/******************************************************************************/
/**
 * The seed of a test case: G_PROPERTY_SEED if it is set, else from the system's random device. The
 * caller prints it with every failure (INFO).
 */
inline std::uint64_t propertySeed() {
    if(const auto given = Gem::Common::environmentVariableAs<std::uint64_t>("G_PROPERTY_SEED")) {
        return *given;
    }
    std::random_device device;
    return (std::uint64_t{device()} << 32U) ^ std::uint64_t{device()};
}

using engine_type = std::mt19937_64;

/** @brief A uniform number in [lo, hi) @return It */
inline double uniform(engine_type &engine, double lo, double hi) {
    return std::uniform_real_distribution<double>(lo, hi)(engine);
}

/** @brief A uniform integer in [lo, hi] @return It */
template <typename T>
T uniformInt(engine_type &engine, T lo, T hi) {
    return std::uniform_int_distribution<T>(lo, hi)(engine);
}

/** @brief Whether an event of probability @p p happens @return It */
inline bool chance(engine_type &engine, double p) {
    return std::bernoulli_distribution(p)(engine);
}

/**
 * @brief Floating-point bounds over many magnitudes: an offset of up to 1e6 and a width from 1e-3
 * to 1e6 (narrow boxes far from 0 are the hard case of the normalized coordinate)
 * @return lower and upper, lower < upper in T
 */
template <typename T>
std::pair<T, T> randomFpBounds(engine_type &engine) {
    const double offset = uniform(engine, -1., 1.) * std::pow(10., uniform(engine, -3., 6.));
    const double width = std::pow(10., uniform(engine, -3., 6.));
    const auto lo = static_cast<T>(offset);
    auto hi = static_cast<T>(offset + width);
    if(not(hi > lo)) {
        hi = std::nextafter(lo, std::numeric_limits<T>::max());
    }
    return {lo, hi};
}

/******************************************************************************/

} /* namespace Gem::Geneva::Tests */
