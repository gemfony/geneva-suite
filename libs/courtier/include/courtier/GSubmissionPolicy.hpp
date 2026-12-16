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

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

#include "common/GCommonEnums.hpp"
#include "courtier/GCourtierEnums.hpp" // SUBMISSION_UUID_TYPE

namespace Gem::Courtier {

/******************************************************************************/
//! [courtier-submission-policy#1]
/**
 * @brief The yardstick of "overdue": which figure of a submitter's recent return times an item's
 * time in flight is compared with (times overdue_factor)
 */
enum class OverdueBasis : Gem::Common::ENUMBASETYPE {
    LONGEST = 0, ///< The longest recent return time (a producer that needs every value)
    MEDIAN = 1,  ///< Their median (a population: a few very long ones do not pull it up)
    MEAN = 2     ///< Their mean
};

/** @brief The names of the yardsticks, as a configuration file holds them */
constexpr auto gem_enum_names(OverdueBasis) {
    return std::to_array<std::pair<OverdueBasis, std::string_view>>(
        {{OverdueBasis::LONGEST, "LONGEST"},
         {OverdueBasis::MEDIAN, "MEDIAN"},
         {OverdueBasis::MEAN, "MEAN"}}
    );
}

/**
 * @brief What a consumer does with an item whose copies are used up and that is still out
 */
enum class OnCopiesUsedUp : Gem::Common::ENUMBASETYPE {
    WAIT = 0,   ///< Keep waiting, with a log line at fixed intervals
    GIVE_UP = 1 ///< Return with the slot "outstanding, given up"
};

/** @brief The names of the actions, as a configuration file holds them */
constexpr auto gem_enum_names(OnCopiesUsedUp) {
    return std::to_array<std::pair<OnCopiesUsedUp, std::string_view>>(
        {{OnCopiesUsedUp::WAIT, "WAIT"}, {OnCopiesUsedUp::GIVE_UP, "GIVE_UP"}}
    );
}
//! [courtier-submission-policy#1]

/******************************************************************************/
/**
 * A submission policy tells the consumer how to treat a batch (a std::span over the submitter's
 * work items) whose evaluations are slow, missing or fail. The consumer acts by it; the submitter
 * decides what to do with the outcome of every slot (GBatchOutcome) when the call returns.
 *
 * How long an evaluation takes is not known beforehand, and a slow one looks like a hanging one. A
 * networked consumer therefore measures the return times of each submitter (from the hand-out of
 * an item to its result) and calls an item overdue after overdue_factor times a figure of the
 * recent ones (overdue_basis); before the first results there is no estimate and no limit. An
 * overdue item goes to a free client as a copy, one copy after another, at most max_copies; the
 * first result counts. A batch closes when all its items are back, or, below a
 * min_returned_share of 1, when its time limit has passed AND that share is back.
 *
 * Two presets cover the producers of an optimization: allValues() for one that needs every value
 * (a gradient descent) and population() for one that goes on with most of a population (an
 * evolutionary algorithm). Their numbers are first choices, to be measured.
 */
//! [courtier-submission-policy#2]
struct GSubmissionPolicy {
    /// The share of the batch that must be back before it may close (1: all)
    double min_returned_share = 1.;
    /// The figure of the submitter's recent return times an item is compared with
    OverdueBasis overdue_basis = OverdueBasis::LONGEST;
    /// An item is overdue after this times the basis
    double overdue_factor = 3.;
    /// A time the user states; replaces the estimate when set (not set: the estimate)
    std::optional<std::chrono::milliseconds> overdue_after;
    /// The copies of an overdue item, one after another (0: none)
    std::size_t max_copies = 3;
    /// What happens when the copies are used up
    OnCopiesUsedUp on_copies_used_up = OnCopiesUsedUp::WAIT;
    /// How often an item whose evaluation reported an error is evaluated again (0: never)
    std::size_t max_failed_retries = 0;
    /// Whether a result that comes back after its batch closed is kept for this submitter
    bool keep_late_returns = false;
    //! [courtier-submission-policy#2]
    /**
     * The submitter: return times and late returns are kept per submitter. Set by the producer
     * for its submissions, not by a user; {0, 0} is the anonymous submitter.
     */
    SUBMISSION_UUID_TYPE submitter{0, 0};

    /***************************************************************************/
    /**
     * @brief For a producer that needs every value (a gradient descent, a line search, the simplex
     * of Nelder-Mead): the whole batch is waited for; an overdue item goes out as a copy, up to
     * three times, and then the consumer waits, logging what it waits for. The longest recent
     * return time is the yardstick, since such a producer cannot go on without the value.
     * @return The preset
     */
    static GSubmissionPolicy allValues() {
        return GSubmissionPolicy{
            .min_returned_share = 1.,
            .overdue_basis = OverdueBasis::LONGEST,
            .overdue_factor = 3.,
            .overdue_after = std::nullopt,
            .max_copies = 3,
            .on_copies_used_up = OnCopiesUsedUp::WAIT,
            .max_failed_retries = 0,
            .keep_late_returns = false,
            .submitter = {0, 0}
        };
    }

    /***************************************************************************/
    /**
     * @brief For a producer that goes on with most of a population (an evolutionary algorithm,
     * simulated annealing, a swarm): the batch closes when everything is back, or when its time
     * limit (overdue_factor times the median recent return time) has passed AND
     * min_returned_share of it is back. No copies are made; results that come later are kept for
     * the submitter, whose selection decides about them.
     * @return The preset
     */
    static GSubmissionPolicy population() {
        return GSubmissionPolicy{
            .min_returned_share = 0.9,
            .overdue_basis = OverdueBasis::MEDIAN,
            .overdue_factor = 3.,
            .overdue_after = std::nullopt,
            .max_copies = 0,
            .on_copies_used_up = OnCopiesUsedUp::WAIT,
            .max_failed_retries = 0,
            .keep_late_returns = true,
            .submitter = {0, 0}
        };
    }

    /** @brief Compares two policies @return Whether they are equal */
    bool operator==(const GSubmissionPolicy &) const = default;
};

/******************************************************************************/

} /* namespace Gem::Courtier */
