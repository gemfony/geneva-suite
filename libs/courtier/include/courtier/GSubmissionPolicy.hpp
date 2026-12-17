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
#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>

#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp" // modifiedAfter()
#include "common/GSettings.hpp"
#include "common/GStopRequest.hpp"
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
 * @brief What ends the wait for a batch before its policy closes it, set by the producer for each
 * submission (not a setting): a stop request (Gem::Common::stopRequested()), always; a deadline,
 * such as the rest of the producer's own time limit; a file whose modification after a time ends
 * the producer's run. A consumer that is waiting then returns, its open slots outstanding, and
 * starts no further evaluation of the batch. Neither a stop request nor a file can wake a waiting
 * thread, so a waiting consumer looks at least every POLL_INTERVAL.
 */
struct WaitEnd {
    /// How often a waiting consumer looks whether the wait ends
    static constexpr std::chrono::milliseconds POLL_INTERVAL{500};

    /// When the wait ends (not set: no deadline)
    std::optional<std::chrono::steady_clock::time_point> deadline;
    /// A file whose modification after since ends the wait (not set: none)
    std::optional<std::filesystem::path> termination_file;
    /// The time after which a modification of termination_file counts, on the file clock
    std::filesystem::file_time_type since;

    /**
     * @brief Whether the wait ends now
     * @return true if a stop was requested, the deadline has passed or the termination file was
     *         modified after since
     */
    [[nodiscard]] bool reached() const {
        return Gem::Common::stopRequested() ||
               (deadline && std::chrono::steady_clock::now() >= *deadline) ||
               (termination_file && Gem::Common::modifiedAfter(*termination_file, since));
    }

    /** @brief Compares two wait ends @return Whether they are equal */
    bool operator==(const WaitEnd &) const = default;
};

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
 * min_returned_share of 1, when its time limit has passed AND that share is evaluated; the results
 * that come later are then kept for the submitter (keep_late_returns, required for such a batch).
 *
 * Three presets cover the producers of an optimization (grid() for one that walks a grid and goes
 * on with a gap where an item is given up): allValues() for one that needs every value
 * (a gradient descent) or waits for every one (a population algorithm that cannot take a result
 * of an earlier iteration) and population() for one that goes on with most of a population and
 * takes the late results into a later iteration (an evolutionary algorithm). Their numbers were
 * measured with networked clients (evaluations of 50 ms and 5 s mixed, a hanging client, a slow-down
 * during the run): a share of 0.9 went on about ten times faster than waiting for all and lost no
 * result (the slow ones came as late returns); three times the median, or the longest, covers the
 * spread of ordinary evaluations and a slow-down of up to three; one copy recovered a hanging client
 * every time, where more copies only copied slow items again. An algorithm holds its
 * policy as a block "submission" of its settings (keys()), so that a user may change its fields in
 * the configuration file or set the whole struct in code.
 *
 * No limit is below two keep-alive intervals of the transport (GNetworkedConsumerT): a lost client
 * is found by its connection first. With websocket's default ping interval of 15 s that is 30 s, so
 * for evaluations far below 30 s the time rules do not act, and a hanging client whose process
 * still answers costs one wait of about 30 s; a lower ping interval shortens it.
 */
//! [courtier-submission-policy#2]
struct GSubmissionPolicy {
    /// The share of the batch that must be back before it may close (1: all)
    double min_returned_share = 1.;
    /// The figure of the submitter's recent return times an item is compared with
    OverdueBasis overdue_basis = OverdueBasis::LONGEST;
    /// An item is overdue after this times the basis
    double overdue_factor = 3.;
    /**
     * A time the user states; replaces the estimate when set, and an item still open after its
     * copies at that time is given up whatever on_copies_used_up says (not set: the estimate). It
     * may lie below two keep-alive intervals: the user stated it.
     */
    std::optional<std::chrono::milliseconds> overdue_after;
    /// The copies of an overdue item, one after another (0: none)
    std::size_t max_copies = 1;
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
    /**
     * What ends the wait for a batch besides the policy (a stop request always). Set by the
     * producer for its submissions, not by a user.
     */
    WaitEnd wait_end{};

    /***************************************************************************/
    /**
     * @brief For a producer that needs every value (a gradient descent, a line search, the simplex
     * of Nelder-Mead): the whole batch is waited for; an overdue item goes out once as a copy, and
     * then the consumer waits, logging what it waits for. The longest recent
     * return time is the yardstick, since such a producer cannot go on without the value.
     * @return The preset
     */
    static GSubmissionPolicy allValues() {
        return GSubmissionPolicy{
            .min_returned_share = 1.,
            .overdue_basis = OverdueBasis::LONGEST,
            .overdue_factor = 3.,
            .overdue_after = std::nullopt,
            .max_copies = 1,
            .on_copies_used_up = OnCopiesUsedUp::WAIT,
            .max_failed_retries = 0,
            .keep_late_returns = false,
            .submitter = {0, 0},
            .wait_end = {}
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
            .submitter = {0, 0},
            .wait_end = {}
        };
    }

    /***************************************************************************/
    /**
     * @brief For a producer that walks a grid (a parameter scan): as allValues(), but an item
     * whose copy is used up and that is still out is given up (OnCopiesUsedUp::GIVE_UP): the
     * producer goes on with a gap there, and the item's result is kept as a late return, which
     * fills the gap when it comes.
     * @return The preset
     */
    static GSubmissionPolicy grid() {
        GSubmissionPolicy policy = allValues();
        policy.on_copies_used_up = OnCopiesUsedUp::GIVE_UP;
        policy.keep_late_returns = true;
        return policy;
    }

    /**
     * @brief The keys of the block "submission" of an algorithm's configuration file
     * (Gem::Common::GSettings.hpp; the submitter is no setting)
     * @return The description
     */
    static auto keys() {
        using Gem::Common::setting;
        using S = GSubmissionPolicy;
        return std::make_tuple(
            setting(
                "min_returned_share",
                &S::min_returned_share,
                "The share of a batch that must be back before it may close (1: all), in ]0, 1].\n"
                "Below 1 a batch also closes when its time limit has passed AND this share is "
                "back"
            ),
            setting(
                "overdue_basis",
                &S::overdue_basis,
                "The figure of the recent return times an item is compared with: LONGEST,\n"
                "MEDIAN or MEAN"
            ),
            setting(
                "overdue_factor",
                &S::overdue_factor,
                "An item is overdue after this times the basis (> 0)"
            ),
            setting(
                "overdue_after",
                &S::overdue_after,
                "null: the estimate from the return times. A time in milliseconds after which an\n"
                "item is overdue; an item still open after its copies at that time is given up"
            ),
            setting(
                "max_copies",
                &S::max_copies,
                "0: none. The copies of an overdue item that go to a free client, one after\n"
                "another; the first result counts"
            ),
            setting(
                "on_copies_used_up",
                &S::on_copies_used_up,
                "What happens when the copies are used up: WAIT, with a log line at intervals, or\n"
                "GIVE_UP: the batch returns without the item"
            ),
            setting(
                "max_failed_retries",
                &S::max_failed_retries,
                "0: none. How often an item whose evaluation reported an error is evaluated again"
            ),
            setting(
                "keep_late_returns",
                &S::keep_late_returns,
                "Whether a result that comes back after its batch closed is kept for the\n"
                "algorithm"
            )
        );
    }

    /**
     * @brief Refuses values that do not fit -- among them a batch that may close early
     * (min_returned_share below 1) without keeping the late returns, which would throw away every
     * evaluation slower than the others
     * @throws Gem::Common::GException naming the case
     */
    void check() const {
        Gem::Common::checkThat(
            min_returned_share > 0. && min_returned_share <= 1.,
            "The submission policy's min_returned_share ",
            min_returned_share,
            " is not in ]0, 1]"
        );
        Gem::Common::checkThat(
            overdue_factor > 0.,
            "The submission policy's overdue_factor ",
            overdue_factor,
            " is not positive"
        );
        Gem::Common::checkThat(
            min_returned_share >= 1. || keep_late_returns,
            "The submission policy lets a batch close before all its items are back "
            "(min_returned_share ",
            min_returned_share,
            ") but keeps no late returns (keep_late_returns false): an evaluation that is slower "
            "than the others would be lost. Keep late returns, or wait for all (1)"
        );
        Gem::Common::checkThat(
            not overdue_after.has_value() || overdue_after->count() > 0,
            "The submission policy's overdue_after is not positive"
        );
    }

    /**
     * @brief Serializes the policy, each setting under its key (not the submitter, not the wait end)
     * @param ar The archive
     */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }

    /** @brief Compares two policies @return Whether they are equal */
    bool operator==(const GSubmissionPolicy &) const = default;
};

/******************************************************************************/

} /* namespace Gem::Courtier */
