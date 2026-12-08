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

// NOTE: library-private header, included by gemfony-hap's sources and its tests; not installed.

// Standard headers go here
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

// Geneva headers go here
#include "hap/GXoshiro256pp.hpp" // Detail::splitmix64

namespace Gem::Hap::Detail {

/******************************************************************************/
/**
 * @brief A bulk engine of LANES independent xoshiro256++ streams, written interleaved, in standard
 * C++ without intrinsics.
 *
 * The state is four words per lane, and a step is the scalar step of GXoshiro256pp applied to every
 * lane in a loop over the lanes: loops of this shape are what the compilers vectorize (with AVX2
 * where the library is compiled for it, NEON on AArch64), so one source serves every architecture.
 * The lanes are seeded from one splitmix64 sequence, lane after lane, as the SIMD engines
 * (GXoshiro256ppSimd) do: lane k is the scalar engine seeded with
 * seed + 4k * 0x9e3779b97f4a7c15.
 *
 * Algorithm: David Blackman and Sebastiano Vigna, xoshiro256++ 1.0, public domain (CC0); this is an
 * independent implementation.
 */
class GXoshiro256ppLanes {
public:
    /// The number of streams advanced together: four 64-bit words fill an AVX2 register
    static constexpr std::size_t LANES = 4;
    using result_type = std::uint64_t;

    /**
     * @brief Seeds all lanes from one 64-bit value, expanded by splitmix64.
     *
     * @param seed The seed
     */
    explicit GXoshiro256ppLanes(result_type seed) noexcept {
        for(std::size_t lane = 0; lane < LANES; ++lane) {
            for(auto &word : s_) {
                word[lane] = splitmix64(seed);
            }
        }
    }

    /**
     * @brief Writes n words to dst: whole blocks of LANES words directly, a last partial block
     * through a buffer.
     *
     * @param dst The destination; it must hold n words
     * @param n The number of words
     */
    void generate(result_type *dst, std::size_t n) noexcept {
        std::size_t i = 0;
        for(; i + LANES <= n; i += LANES) {
            next(dst + i);
        }
        if(i < n) {
            std::array<result_type, LANES> tail{};
            next(tail.data());
            for(std::size_t j = 0; i < n; ++i, ++j) {
                dst[i] = tail[j];
            }
        }
    }

private:
    /**
     * @brief Advances every lane once and writes the output of lane k to out[k].
     *
     * @param out The destination of the LANES outputs
     */
    void next(result_type *out) noexcept {
        for(std::size_t l = 0; l < LANES; ++l) {
            out[l] = std::rotl(s_[0][l] + s_[3][l], 23) + s_[0][l];
            const result_type t = s_[1][l] << 17U;
            s_[2][l] ^= s_[0][l];
            s_[3][l] ^= s_[1][l];
            s_[1][l] ^= s_[2][l];
            s_[0][l] ^= s_[3][l];
            s_[2][l] ^= t;
            s_[3][l] = std::rotl(s_[3][l], 45);
        }
    }

    /// The state: s_[word][lane]
    std::array<std::array<result_type, LANES>, 4> s_{};
};

/******************************************************************************/

} /* namespace Gem::Hap::Detail */
