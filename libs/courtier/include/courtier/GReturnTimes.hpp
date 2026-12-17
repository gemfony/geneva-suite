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
 * so that its figures follow when evaluations get slower or faster during a run. It holds at least
 * CAPACITY return times, and at least the submitter's largest batch (noteBatch()).
 *
 * The figures are an estimate only once they can be trusted (estimates()): the first results of a
 * batch are its fastest, and a limit taken from them would call the ordinary evaluations overdue.
 * So the submitter must have completed a batch (noteBatchCompleted()), or half of its largest batch
 * (and two at least) must have come back -- then the median of the window is about the quarter of
 * the batch's times, not its fastest one, while a first batch with an item that never returns still
 * gets a limit. Not thread-safe: its owner guards it.
 */
class GReturnTimesWindow {
public:
    /**
     * The number of return times kept at least (and at least the submitter's largest batch): the
     * median followed a fourfold slow-down within one batch, the longest at the first slow return
     */
    static constexpr std::size_t CAPACITY = 100;

    /**
     * @brief Adds a return time, dropping the oldest when the window is full
     * @param took The time from the hand-out of an item to its result
     */
    void add(std::chrono::duration<double> took) {
        while(times_.size() >= capacity()) {
            times_.pop_front();
        }
        times_.push_back(took.count());
        figures_.reset();
    }

    /**
     * @brief Notes a batch of the submitter: the window holds at least its largest batch
     * @param n_items The items of the batch that are evaluated
     */
    void noteBatch(std::size_t n_items) noexcept {
        largest_batch_ = std::max(largest_batch_, n_items);
    }

    /**
     * @brief Notes that a batch of the submitter came back complete; its return times count as a
     * whole batch's only if at least half of the largest batch was evaluated (an item that reported
     * an error gives no return time)
     * @param n_evaluated How many items of the batch were evaluated
     */
    void noteBatchCompleted(std::size_t n_evaluated) noexcept {
        batch_completed_ =
            batch_completed_ || (n_evaluated > 0 && 2 * n_evaluated >= largest_batch_);
    }

    /** @brief @return Whether the window holds no return time yet */
    [[nodiscard]] bool empty() const noexcept {
        return times_.empty();
    }

    /**
     * @brief Whether the figures are an estimate a limit may be taken from (see the class comment)
     * @return true once a batch was completed or half of the largest batch came back
     */
    [[nodiscard]] bool estimates() const noexcept {
        return not times_.empty() &&
               (batch_completed_ ||
                times_.size() >= std::max<std::size_t>(2, (largest_batch_ + 1) / 2));
    }

    /**
     * @brief The figures of the window, computed once per change
     * @return They, or nothing before the first return time
     */
    [[nodiscard]] std::optional<GReturnTimeFigures> figures() const {
        if(times_.empty()) {
            return std::nullopt;
        }
        if(not figures_) {
            std::vector<double> sorted(times_.begin(), times_.end());
            std::ranges::sort(sorted);
            const std::size_t n = sorted.size();
            const double median =
                n % 2 == 1 ? sorted[n / 2] : 0.5 * (sorted[(n / 2) - 1] + sorted[n / 2]);
            const double sum = std::accumulate(sorted.begin(), sorted.end(), 0.);
            figures_ = GReturnTimeFigures{
                .count = n,
                .longest = std::chrono::duration<double>(sorted.back()),
                .median = std::chrono::duration<double>(median),
                .mean = std::chrono::duration<double>(sum / static_cast<double>(n))
            };
        }
        return figures_;
    }

    /**
     * @brief The figures a limit may be taken from
     * @return They, or nothing before they are an estimate (estimates())
     */
    [[nodiscard]] std::optional<GReturnTimeFigures> estimate() const {
        return estimates() ? figures() : std::nullopt;
    }

private:
    /** @brief @return How many return times the window holds at most */
    [[nodiscard]] std::size_t capacity() const noexcept {
        return std::max(CAPACITY, largest_batch_);
    }

    std::deque<double> times_;      ///< The return times in seconds, oldest first
    std::size_t largest_batch_ = 0; ///< The submitter's largest batch so far
    bool batch_completed_ = false;  ///< Whether a batch of the submitter came back complete
    /// transient: the figures of times_, computed on demand and forgotten at the next add()
    mutable std::optional<GReturnTimeFigures> figures_;
};

/******************************************************************************/

} /* namespace Gem::Courtier */
