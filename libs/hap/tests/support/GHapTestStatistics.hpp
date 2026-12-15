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

/*
 * The statistics that hap's tests compute over drawn numbers, kept in one place so that every test
 * measures a property the same way. Each function returns a number whose value for a sound source
 * is known (stated at the function); the tests compare it with that value within a band wide enough
 * that a sound source never leaves it (Invariant 18: the draws are not reproducible). The mean and
 * the standard deviation come from Gem::Common::standardDeviation().
 */

#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Gem::Hap::Testing {

/**
 * @brief The fraction of set bits among the words; 0.5 for a sound source.
 *
 * @param words The words drawn
 * @return The number of set bits divided by the number of bits
 */
inline double bitFraction(std::span<const std::uint64_t> words) {
    std::uint64_t ones = 0;
    for(auto const w : words) {
        ones += static_cast<std::uint64_t>(std::popcount(w));
    }
    return static_cast<double>(ones) / (64. * static_cast<double>(words.size()));
}

/**
 * @brief Whether no word occurs twice. Among a few million 64-bit words of a sound source a
 * repeat has a chance below 1e-6; a word served twice, a stuck or a constant source repeats.
 *
 * @param words The words drawn (taken by value: they are sorted)
 * @return true if all words differ
 */
inline bool allDistinct(std::vector<std::uint64_t> words) {
    std::ranges::sort(words);
    return std::ranges::adjacent_find(words) == words.end();
}

/**
 * @brief Maps a word to [0,1) by its 53 highest bits, as hap's own distributions do.
 *
 * @param w The word
 * @return A value in [0,1)
 */
inline double toUnit(std::uint64_t w) {
    return static_cast<double>(w >> 11U) * 0x1.0p-53;
}

/**
 * @brief The Kolmogorov-Smirnov distance between the values and the uniform distribution on [0,1).
 *
 * For n values of a sound source it is below 1.95/sqrt(n) with probability 0.999.
 *
 * @param values Values in [0,1) (taken by value: they are sorted)
 * @return The largest distance between the empirical and the uniform distribution function
 */
inline double ksDistanceToUniform(std::vector<double> values) {
    std::ranges::sort(values);
    auto const n = static_cast<double>(values.size());
    double d = 0.;
    for(std::size_t i = 0; i < values.size(); ++i) {
        double const hi = static_cast<double>(i + 1) / n;
        double const lo = static_cast<double>(i) / n;
        d = std::max({d, hi - values[i], values[i] - lo});
    }
    return d;
}

/**
 * @brief The chi-squared statistic of the highest eight bits of the words over 256 buckets.
 *
 * It has 255 degrees of freedom: for a sound source it is below 330.5 with probability 0.999.
 *
 * @param words The words drawn
 * @return The chi-squared statistic
 */
inline double chiSquaredOfTopByte(std::span<const std::uint64_t> words) {
    std::vector<std::uint64_t> buckets(256, 0);
    for(auto const w : words) {
        buckets[w >> 56U]++;
    }
    double const expected = static_cast<double>(words.size()) / 256.;
    double chi2 = 0.;
    for(auto const observed : buckets) {
        double const diff = static_cast<double>(observed) - expected;
        chi2 += diff * diff / expected;
    }
    return chi2;
}

/**
 * @brief The correlation of each value with the next; 0 for a sound source, with a standard error
 * of 1/sqrt(n).
 *
 * @param values The values in the order they were drawn
 * @return The lag-1 serial correlation coefficient
 */
inline double lag1Correlation(std::span<const double> values) {
    double mean = 0.;
    for(double const x : values) {
        mean += x;
    }
    mean /= static_cast<double>(values.size());
    double num = 0.;
    double den = 0.;
    for(std::size_t i = 0; i + 1 < values.size(); ++i) {
        num += (values[i] - mean) * (values[i + 1] - mean);
    }
    for(double const x : values) {
        den += (x - mean) * (x - mean);
    }
    return num / den;
}

} /* namespace Gem::Hap::Testing */
