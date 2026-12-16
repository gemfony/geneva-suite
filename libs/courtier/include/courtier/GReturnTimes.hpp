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

#include "common/GGlobalDefines.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <deque>
#include <numeric>
#include <optional>
#include <vector>

#include "courtier/GSubmissionPolicy.hpp" // OverdueBasis

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The figures of a submitter's recent return times (from the hand-out of an item to its
 * result, as a networked consumer sees it)
 */
struct GReturnTimeFigures {
    std::size_t count = 0;                   ///< How many return times the figures cover
    std::chrono::duration<double> longest{}; ///< The longest of them
    std::chrono::duration<double> median{};  ///< Their median
    std::chrono::duration<double> mean{};    ///< Their mean

    /**
     * @brief The figure a policy compares an item's time in flight with
     * @param basis Which figure
     * @return It
     */
    [[nodiscard]] std::chrono::duration<double> of(OverdueBasis basis) const noexcept {
        switch(basis) {
        case OverdueBasis::LONGEST:
            return longest;
        case OverdueBasis::MEDIAN:
            return median;
        case OverdueBasis::MEAN:
            return mean;
        }
        return longest;
    }
};

/******************************************************************************/
/**
 * @brief A sliding window of the last return times of one submitter, across all its submissions,
 * so that its figures follow when evaluations get slower or faster during a run. Not thread-safe:
 * its owner guards it.
 */
class GReturnTimesWindow {
public:
    /**
     * The number of return times kept: a first choice, to be measured together with the numbers
     * of the presets of GSubmissionPolicy
     */
    static constexpr std::size_t CAPACITY = 100;

    /**
     * @brief Adds a return time, dropping the oldest when the window is full
     * @param took The time from the hand-out of an item to its result
     */
    void add(std::chrono::duration<double> took) {
        if(times_.size() == CAPACITY) {
            times_.pop_front();
        }
        times_.push_back(took.count());
    }

    /** @brief @return Whether the window holds no return time yet */
    [[nodiscard]] bool empty() const noexcept {
        return times_.empty();
    }

    /**
     * @brief The figures of the window
     * @return They, or nothing before the first return time
     */
    [[nodiscard]] std::optional<GReturnTimeFigures> figures() const {
        if(times_.empty()) {
            return std::nullopt;
        }
        std::vector<double> sorted(times_.begin(), times_.end());
        std::ranges::sort(sorted);
        const std::size_t n = sorted.size();
        const double median =
            n % 2 == 1 ? sorted[n / 2] : 0.5 * (sorted[(n / 2) - 1] + sorted[n / 2]);
        const double sum = std::accumulate(sorted.begin(), sorted.end(), 0.);
        return GReturnTimeFigures{
            .count = n,
            .longest = std::chrono::duration<double>(sorted.back()),
            .median = std::chrono::duration<double>(median),
            .mean = std::chrono::duration<double>(sum / static_cast<double>(n))
        };
    }

private:
    std::deque<double> times_; ///< The return times in seconds, oldest first
};

/******************************************************************************/

} /* namespace Gem::Courtier */
