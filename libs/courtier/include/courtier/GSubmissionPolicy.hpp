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

#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GHmsDuration.hpp"
#include "common/GSettings.hpp"
#include "common/GWaitEnd.hpp"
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
    WAIT = 0,   ///< Keep waiting, with a log line at an interval that doubles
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
 * min_evaluated_share of 1, when that share is evaluated and every item still open has been handed
 * out and is overdue; the results that come later are then kept for the submitter
 * (keep_late_returns, required for such a batch).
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
 * A limit above a year counts as a year, so that a very large overdue_factor or overdue_after means
 * "never". No limit is below two keep-alive intervals of the transport (GNetworkedConsumerT): a lost client
 * is found by its connection first. With websocket's default ping interval of 15 s that is 30 s, so
 * for evaluations far below 30 s the time rules do not act, and a hanging client whose process
 * still answers costs one wait of about 30 s; a lower ping interval shortens it.
 */
//! [courtier-submission-policy#2]
struct GSubmissionPolicy {
    /// The share of the batch that must be evaluated before it may close (1: all)
    double min_evaluated_share = 1.;
    /// The figure of the submitter's recent return times an item is compared with
    OverdueBasis overdue_basis = OverdueBasis::LONGEST;
    /// An item is overdue after this times the basis
    double overdue_factor = 3.;
    /**
     * A time the user states; replaces the estimate when set, and an item still open after its
     * copies at that time is given up whatever on_copies_used_up says (not set: the estimate). It
     * may lie below two keep-alive intervals: the user stated it.
     */
    std::optional<Gem::Common::GHmsDuration> overdue_after;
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
     * Whether the content of an item may change while it is processed (by its pre- or
     * post-processor). A submitter that takes a result for that of the content it submitted (a user
     * such as Geneva's conjugate gradient descent) says false: a processor that tries to change the
     * item is refused, wherever the item is processed, and the evaluation fails. It holds for this
     * submission only: the consumer puts it on every item it submits and takes it off when the item
     * is back. What it cannot see is said at GProcessable::beforeContentChange_(). Set by the
     * producer for its submissions, not by a user: no setting makes a producer correct that cannot
     * work with changed items.
     */
    bool content_may_change = true;
    /**
     * In how many rounds items that the submitter's repair callable marked due are evaluated
     * (GBaseConsumerT::processBatch(); 0: none, the callable can only fill slots). No effect
     * without a callable. Set by the producer for its submissions, not by a user.
     */
    std::size_t max_repair_rounds = 3;
    /**
     * The submitter: return times and late returns are kept per submitter. Set by the producer
     * for its submissions, not by a user; {0, 0} is the anonymous submitter.
     */
    SUBMISSION_UUID_TYPE submitter{0, 0};
    /**
     * What ends the wait for a batch before the policy closes it (a stop request always; a
     * deadline, such as the rest of the producer's own time limit; a file whose modification ends
     * the producer's run). A consumer that is waiting then returns, its open slots outstanding,
     * and starts no further evaluation of the batch. Set by the producer for its submissions, not
     * by a user.
     */
    Gem::Common::WaitEnd wait_end{};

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
            .min_evaluated_share = 1.,
            .overdue_basis = OverdueBasis::LONGEST,
            .overdue_factor = 3.,
            .overdue_after = std::nullopt,
            .max_copies = 1,
            .on_copies_used_up = OnCopiesUsedUp::WAIT,
            .max_failed_retries = 0,
            .keep_late_returns = false,
            .content_may_change = true,
            .max_repair_rounds = 3,
            .submitter = {0, 0},
            .wait_end = {}
        };
    }

    /***************************************************************************/
    /**
     * @brief For a producer that goes on with most of a population (a user such as Geneva's
     * evolutionary algorithm or swarm): the batch closes when everything is back, or when
     * min_evaluated_share of it is evaluated and every item still open is overdue (overdue_factor
     * times the median recent return time). No copies are made; results that come later are kept
     * for the submitter, whose selection decides about them.
     * @return The preset
     */
    static GSubmissionPolicy population() {
        return GSubmissionPolicy{
            .min_evaluated_share = 0.9,
            .overdue_basis = OverdueBasis::MEDIAN,
            .overdue_factor = 3.,
            .overdue_after = std::nullopt,
            .max_copies = 0,
            .on_copies_used_up = OnCopiesUsedUp::WAIT,
            .max_failed_retries = 0,
            .keep_late_returns = true,
            .content_may_change = true,
            .max_repair_rounds = 3,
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
     * (Gem::Common::GSettings.hpp; what the producer sets for its submissions is no setting)
     * @return The description
     */
    static auto keys() {
        using Gem::Common::setting;
        using S = GSubmissionPolicy;
        return std::make_tuple(
            setting(
                "min_evaluated_share",
                &S::min_evaluated_share,
                "The share of a batch that must be evaluated before it may close (1: all), in\n"
                "]0, 1]; an item that came back with an error does not count. Below 1 a batch "
                "also\n"
                "closes when this share is evaluated AND every item still open has been handed "
                "out\n"
                "and is overdue"
            )
                .formerly("min_returned_share"),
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
                "null: the estimate from the return times. A time, as hh:mm:ss, mm:ss or seconds,\n"
                "after which an item is overdue; an item still open after its copies at that time "
                "is\n"
                "given up"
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
     * (min_evaluated_share below 1) without keeping the late returns, which would throw away every
     * evaluation slower than the others
     * @throws Gem::Common::GException naming the case
     */
    void check() const {
        Gem::Common::checkThat(
            min_evaluated_share > 0. && min_evaluated_share <= 1.,
            "The submission policy's min_evaluated_share ",
            min_evaluated_share,
            " is not in ]0, 1]"
        );
        Gem::Common::checkThat(
            overdue_factor > 0.,
            "The submission policy's overdue_factor ",
            overdue_factor,
            " is not positive"
        );
        Gem::Common::checkThat(
            min_evaluated_share >= 1. || keep_late_returns,
            "The submission policy lets a batch close before all its items are back "
            "(min_evaluated_share ",
            min_evaluated_share,
            ") but keeps no late returns (keep_late_returns false): an evaluation that is slower "
            "than the others would be lost. Keep late returns, or wait for all (1)"
        );
        Gem::Common::checkThat(
            not overdue_after.has_value() || overdue_after->value.count() > 0,
            "The submission policy's overdue_after is not positive"
        );
    }

    /**
     * @brief As check(), for a producer that takes no late results: it refuses as well a
     * min_evaluated_share below 1, since a batch that closed early would lose the producer's
     * slowest evaluations
     * @param producer The producer, for the message (a user such as Geneva names the algorithm)
     * @throws Gem::Common::GException naming the case
     */
    void checkWaitsForAll(std::string_view producer) const {
        this->check();
        Gem::Common::checkThat(
            min_evaluated_share >= 1.,
            producer,
            " takes no late results: its submission policy's min_evaluated_share ",
            min_evaluated_share,
            " must be 1 (it waits for every evaluation)"
        );
    }

    /**
     * @brief Serializes the policy, each setting under its key (not what the producer sets for its
     * submissions: content_may_change, max_repair_rounds, the submitter, the wait end)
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
