/**
 * @file GHapTests.hpp
 *
 * Tests for the hap library
 */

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
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <limits>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

// Boost header files go here
#include <catch2/catch_test_macros.hpp>

// Geneva header files go here
#include "common/GCommonEnums.hpp"
#include "common/GExceptions.hpp"
#include "hap/GRandomDistributionsT.hpp"
#include "hap/GRandomT.hpp"

using namespace Gem::Hap;

/********************************************************************************************/
/**
 * The unit tests for this library
 */
class GHapTests {
public:
    /***********************************************************************************/
    // The default constructor
    GHapTests() = default;

    /***********************************************************************************/
    /**
	 * Test of features that are expected to work
	 */
    void no_failure_expected() {
        seedsStayDistinct();
        GRandomT<RandomSource::LOCAL> local;
        GRandomT<RandomSource::QUEUE> queue;
        uniformIntCoversRange(local);
        uniformIntCoversRange(queue);
        extremeBoundsDoNotThrow(local);
        extremeBoundsDoNotThrow(queue);
    }

    /***********************************************************************************/
    /**
	 * Test features that are expected to fail
	 */
    void failures_expected() {
        { /* nothing */
        }
    }

    /***********************************************************************************/
private:
    /***********************************************************************************/
    /**
     * Checks that the seeds of the factory stay distinct, also across the refills of its batch
     */
    void seedsStayDistinct() const {
        // Check that we are running with more seeds than the amount of
        // pre-fabricated seeds, i.e. that we cross at least one batch refill
        CHECK(n_seeds_ > DEFAULT_SEED_VECTOR_SIZE);

        // Check that we always get different seeds
        // A throw fails the test case (Catch2 reports it); wrapping the draw in CHECK_NOTHROW
        // would instead go on with an uninitialized value
        seed_type last_seed = randomFactory()->getSeed();

        // Seeds must stay distinct ACROSS batch refills, not merely between neighbours. The
        // seed collection is (re)generated in batches of DEFAULT_SEED_VECTOR_SIZE; a batch
        // generated from a std::seed_seq that is not re-entropied reproduces the previous one
        // verbatim, so the seeds would repeat with a period of DEFAULT_SEED_VECTOR_SIZE while
        // every ADJACENT pair still differs -- which a neighbour-only comparison cannot see.
        // Collect the whole run and count distinct values instead.
        //
        // Inv 18: this is a behavioural band, not a reproduced sequence. Seeds are drawn
        // from a 2^32 space, so for n_seeds_ = 1e5 the expected number of birthday
        // collisions is n^2/2^33 ~ 1.2; the bound below leaves ample room for chance
        // repeats while repeating batches (>= 90% duplicates) miss it by orders of magnitude.
        std::set<seed_type> distinct_seeds;
        distinct_seeds.insert(last_seed);
        for(std::size_t s = 0; s < n_seeds_ - 1; s++) {
            seed_type const current_seed = randomFactory()->getSeed();
            CHECK(last_seed != current_seed);
            distinct_seeds.insert(current_seed);
            last_seed = current_seed;
        }

        const std::size_t max_tolerated_repeats = 64;
        INFO(
            "distinct seeds: " << distinct_seeds.size() << " out of " << n_seeds_
                               << " drawn (batch size " << DEFAULT_SEED_VECTOR_SIZE << ')'
        );
        CHECK(distinct_seeds.size() + max_tolerated_repeats >= n_seeds_);
    }

    /***********************************************************************************/
    /**
     * Checks that uniform_int(min,max) covers the entire range, including the upper boundary
     *
     * @param gr The random number proxy to draw from
     */
    void uniformIntCoversRange(GRandomBase &gr) const {
        constexpr std::int32_t MINRANDOM = -10;
        constexpr std::int32_t MAXRANDOM = 10;

        std::uniform_int_distribution<std::int32_t> uniform_int_distribution(MINRANDOM, MAXRANDOM);

        std::vector<std::int32_t> random_hist(21, 0); // 21 positions from -10 to 10

        for(std::size_t i = 0; i < n_tests_; i++) {
            // Produce a single random number. A throw fails the test case (Catch2 reports it);
            // wrapping the draw in CHECK_NOTHROW would instead go on with an uninitialized value
            const std::int32_t rand_val = uniform_int_distribution(gr);

            // Is it in the allowed range ?
            CHECK((rand_val >= MINRANDOM && rand_val <= MAXRANDOM));

            // Add the value to the vector
            CHECK_NOTHROW(random_hist.at(static_cast<std::size_t>(rand_val - MINRANDOM)) += 1);
        }

        // Due to the large number of entries, we should have > 0 entries in all positions
        for(const std::int32_t entries : random_hist) {
            CHECK(entries > 0);
        }
    }

    /***********************************************************************************/
    /**
     * Checks that drawing from uniform_int(min,max) with extreme boundaries does not throw
     *
     * @param gr The random number proxy to draw from
     */
    void extremeBoundsDoNotThrow(GRandomBase &gr) const {
        std::uniform_int_distribution<std::int32_t> uniform_int_distribution(
            -std::numeric_limits<std::int32_t>::max(),
            std::numeric_limits<std::int32_t>::max()
        );

        volatile std::int32_t rand_val = 0;
        for(std::size_t i = 0; i < n_tests_; i++) {
            CHECK_NOTHROW(rand_val = uniform_int_distribution(gr));
        }
    }

    const std::size_t n_tests_ = 100000;
    const std::size_t n_seeds_ = 100000;
};

/********************************************************************************************/
