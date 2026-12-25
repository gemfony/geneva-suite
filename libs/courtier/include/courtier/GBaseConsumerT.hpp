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

// Standard headers
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex> // std::once_flag
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// std::convertible_to, for the item's own clone() (clone_item_())
#include <concepts>

// Geneva headers (reused from the common + courtier libraries)
#include "common/GEnumerate.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/concurrency/GBackoff.hpp" // the intervals of the lines about a running batch
#include "common/record/GRecorder.hpp"     // the end-of-run report (recordEndOfRun())
#include "courtier/GCourtierEnums.hpp"     // ProcessingStatus
#include "courtier/GProcessable.hpp"       // the non-generic work-item lifecycle base
#include "courtier/GReturnTimes.hpp"       // GReturnTimeFigures
#include "courtier/GSlotOutcome.hpp"
#include "courtier/GSubmissionPolicy.hpp"

namespace Gem::Courtier {

/******************************************************************************/
/**
 * Base class for courtier consumers. A consumer is handed a *batch* -- a std::span over the
 * submitter's work items to process -- together with a GSubmissionPolicy, evaluates it by that
 * policy and returns the outcome of every slot (GBatchOutcome). There is no "guaranteed full
 * return" assumption anywhere: an evaluation can always fail or never return. The consumer
 * executes; the submitter decides what to do with a slot that holds no evaluated item.
 *
 * Concrete consumers implement only dispatch_(): "evaluate these items, blocking until each has
 * returned (PROCESSED) or failed (EXCEPTION_CAUGHT/ERROR_FLAGGED) or -- for networked consumers --
 * the batch closed by the policy (left DO_PROCESS: outstanding)". The shared round loop in
 * processBatch() retries failed items by the policy and builds the outcome.
 *
 * @tparam processable_type The concrete work-item type evaluated by this consumer
 */
template <typename processable_type>
class GBaseConsumerT {
public:
    using item_ptr = std::unique_ptr<processable_type>;

    GBaseConsumerT() = default;
    virtual ~GBaseConsumerT() = default;

    GBaseConsumerT(const GBaseConsumerT &) = delete;
    GBaseConsumerT(GBaseConsumerT &&) = delete;
    GBaseConsumerT &operator=(const GBaseConsumerT &) = delete;
    GBaseConsumerT &operator=(GBaseConsumerT &&) = delete;

    /***************************************************************************/
    /**
     * @brief Hands back (transfers ownership of) the late returns the consumer kept for
     * @p submitter -- results that came back after their batch had closed, kept when the
     * submitter's policy says so (GSubmissionPolicy::keep_late_returns) -- and forgets them.
     * Nobody takes another submitter's late returns, and none carries the demand of the submission it
     * belonged to (setContentMayChange()). Default: none; local consumers never close a
     * batch early. Networked consumers override this (GNetworkedConsumerT).
     * @param submitter The submitter (GSubmissionPolicy::submitter)
     * @return Its late returns (ownership transferred); empty if the consumer keeps none
     */
    virtual std::vector<item_ptr>
    getLateReturns([[maybe_unused]] const SUBMISSION_UUID_TYPE &submitter) {
        return {};
    }

    /***************************************************************************/
    /**
     * @brief As getLateReturns(), but waits first, up to one time limit of @p policy, until @p n
     * late returns of its submitter are kept: a submitter that ends after a batch it closed early
     * (a user such as Geneva's parameter scan, at its last batch) takes what comes in that time.
     * The wait ends at once without a limit, and at the policy's wait end. Default: no wait; a
     * local consumer keeps no late returns. A networked consumer waits (GNetworkedConsumerT).
     * @param policy The submitter's policy (its submitter, limit and wait end)
     * @param n How many late returns the submitter waits for
     * @return Its late returns (ownership transferred)
     */
    virtual std::vector<item_ptr>
    awaitLateReturns(const GSubmissionPolicy &policy, [[maybe_unused]] std::size_t n) {
        return this->getLateReturns(policy.submitter);
    }

    /***************************************************************************/
    /**
     * @brief How many clients are connected to this consumer now: the one question about its
     * clients that every consumer answers, so that a caller need not know the transport. A
     * consumer without clients (a local one) answers 0, the default; a networked consumer that
     * cannot tell answers std::nullopt (GNetworkedConsumerT); one that can, its count. From any
     * thread.
     * @return The number of connected clients, or std::nullopt if this consumer cannot tell
     */
    [[nodiscard]] virtual std::optional<std::size_t> connectedClients() const {
        return 0;
    }

    /**
     * @brief How many clients can ever be connected to this consumer, where that is fixed from the
     * start (an MPI job keeps the ranks it was started with). The default: no such number, further
     * clients may come. From any thread.
     * @return The number, or std::nullopt if there is none
     */
    [[nodiscard]] virtual std::optional<std::size_t> maxClients() const {
        return std::nullopt;
    }

    /***************************************************************************/
    /**
     * @brief The figures of a submitter's recent return times, as the consumer measures them (from
     * the hand-out of an item to its result), for the submitter's log and monitors. The default
     * measures none: a local consumer has no limit to derive from them. A networked consumer
     * answers (GNetworkedConsumerT). From any thread.
     * @param submitter The submitter (GSubmissionPolicy::submitter)
     * @return The figures, or nothing
     */
    [[nodiscard]] virtual std::optional<GReturnTimeFigures>
    returnTimes([[maybe_unused]] const SUBMISSION_UUID_TYPE &submitter) const {
        return std::nullopt;
    }

    /**
     * @brief Forgets what the consumer keeps for @p submitter (its return times, its late returns),
     * when the submitter's run has ended. The default keeps nothing. From any thread.
     * @param submitter The submitter (GSubmissionPolicy::submitter)
     */
    virtual void
    forgetSubmitter([[maybe_unused]] const SUBMISSION_UUID_TYPE &submitter) noexcept { /* nothing */
    }

    /***************************************************************************/
    /** @brief The figures of a consumer at the end of a run, as (name, value) pairs */
    using figures_type = std::vector<std::pair<std::string, std::uint64_t>>;

    /**
     * @brief The counters this consumer keeps, for the end-of-run report (recordEndOfRun()). The
     * default has none: a local consumer counts nothing worth a report. A consumer that counts
     * overrides it (the networked ones: GNetworkedConsumerT). Read, not reset.
     * @return The figures, by name
     */
    [[nodiscard]] virtual figures_type endOfRunFigures() const {
        return {};
    }

    /**
     * @brief The end-of-run report: appends one row of endOfRunFigures(), after the name of the
     * consumer, to the stream "courtier" of the recorder (Gem::Common::Record), and closes the
     * stream, so the file is complete at once. A consumer without figures records nothing (and so
     * creates no file). courtier's launcher calls it when it releases its consumer, also after an
     * exception or a stop request. A program may draw the report as well, with a plot sink of
     * dietrich added to the stream before it is declared:
     * @code
     * Gem::Dietrich::GDataLog layout("End of run", 1, 1);
     * Gem::Dietrich::GPlotSpec spec(Gem::Dietrich::PlotKind::GRAPH_2D);
     * spec.columns = {"requeued", "dropped_returns"};
     * layout.declareSeries(spec);
     * recorder().addSink("courtier", std::make_unique<Gem::Dietrich::GPlotSink>(layout));
     * @endcode
     * @param consumer The name of the consumer (its mnemonic)
     */
    void recordEndOfRun(std::string const &consumer) const {
        figures_type figures = this->endOfRunFigures();
        if(figures.empty()) {
            return;
        }
        std::vector<Gem::Common::Record::GColumn> columns{
            {.name = "consumer", .type = Gem::Common::Record::ColumnType::TEXT}
        };
        Gem::Common::Record::GRow row{consumer};
        for(auto &[name, value] : figures) {
            columns.push_back(
                {.name = std::move(name), .type = Gem::Common::Record::ColumnType::UNSIGNED}
            );
            row.emplace_back(value);
        }
        auto stream = Gem::Common::Record::recorder().stream("courtier", std::move(columns));
        stream.append(std::move(row));
        stream.close();
    }

    /***************************************************************************/
    /**
     * @brief How a submitter repairs the slots of its batch that have no result (processBatch()):
     * called with the whole batch, its outcome so far and whether an item that is marked due will
     * still be evaluated. For each slot that is unresolved in the outcome (GSlotOutcome::
     * unresolved()) it may
     *  - leave the slot as it is: it stays without a result and is offered again after the next
     *    round, if there is one;
     *  - put an evaluated item in, by loading into the item or replacing the pointer: the slot is
     *    filled (GSlotOutcome::filled);
     *  - change or replace the item and mark it due: it is evaluated in the next round.
     * It may not empty a slot, nor take the result from a slot that has one. An outstanding item is
     * not to be marked due unchanged, since its result may still come late and the same content
     * would count twice; a further copy of it is the policy's max_copies.
     *
     * The callable has the range to itself while it runs (the contract of dispatch_()).
     */
    using repair_fn_type = std::function<
        void(std::span<item_ptr> items, const GBatchOutcome &outcome, bool more_rounds)>;

    /**
     * @brief One call of a repair callable with what belongs to it: the check that it kept to its
     * contract and the note of the filled slots. An item left due although nothing is
     * evaluated any more is taken out of processing, its slot stays without a result. Used by
     * processBatch(); a submitter that evaluates a batch without a consumer calls it for its own
     * outcome.
     * @param items The batch @param outcome Its outcome so far; the filled slots are noted in it
     * @param repair The callable
     * @param more_rounds Whether an item marked due will be evaluated
     * @throws Gem::Common::GException if the callable emptied a slot or took a result away
     */
    static void repairSlots(
        std::span<item_ptr> items,
        GBatchOutcome &outcome,
        const repair_fn_type &repair,
        bool more_rounds
    ) {
        std::vector<bool> held_item(items.size());
        std::ranges::transform(items, held_item.begin(), [](const item_ptr &item) {
            return item != nullptr;
        });
        repair(items, outcome, more_rounds);
        for(std::size_t k = 0; k < items.size(); ++k) {
            if(not held_item[k]) {
                continue; // the slot was empty before
            }
            const item_ptr &item = items[k];
            GSlotOutcome &slot = outcome.slots[k];
            Gem::Common::checkThat(
                item != nullptr,
                "The repair of a batch emptied slot ",
                k,
                "; a slot keeps an item"
            );
            if(not slot.unresolved()) {
                Gem::Common::checkThat(
                    item->is_processed(),
                    "The repair of a batch took the result from slot ",
                    k,
                    " (",
                    item->processingStatusAsStr(),
                    "); it may change only slots without a result"
                );
                continue;
            }
            if(item->is_due_for_processing() && not more_rounds) {
                item->mark_as_ignorable();
            }
            slot.filled = item->is_processed();
        }
    }

    /***************************************************************************/
    /**
     * Evaluates a batch in place, by @p policy, and says how every slot ended. Only the items
     * that are due for processing (GProcessable::is_due_for_processing()) are evaluated; an item
     * that is already processed is left as it is -- not evaluated again, not sent anywhere -- so a
     * submitter may hand over a whole range of which only some items changed.
     *
     * An item whose evaluation reports an error is evaluated again, in a further round, up to
     * policy.max_failed_retries times; then its slot is "error reported", with what each attempt
     * reported. Every attempt evaluates the item as it was submitted: where a pre-processor would run
     * again on what it has changed already, a copy of the item is kept while there are retries, and
     * the item takes its content back from it (keepOrRestore_()). A slot that the consumer leaves
     * outstanding (a networked consumer closes a batch by the policy, see GNetworkedConsumerT) is
     * "outstanding". When the producer's wait end (policy.wait_end: a stop request, a deadline, a
     * termination file) is reached, the call returns after the round that saw it: nothing is
     * retried, the slots not evaluated yet are outstanding, and the outcome says so
     * (GBatchOutcome::wait_ended).
     *
     * For the time of the call every item carries whether its content may change while it is
     * processed (policy.content_may_change, setContentMayChange()); no item keeps a demand
     * afterwards. A slot that holds no evaluated item when the call returns keeps its item,
     * left with the error it reported or, if outstanding, out of processing (UNPROCESSED); the
     * submitter decides what happens to it. The consumer never ends the program.
     *
     * With @p repair the submitter decides during the call: once no slot is left to retry and some
     * have no result, the callable is called (repair_fn_type), and the items it marked due are
     * evaluated in a further round, each with retries of its own. That repeats at most
     * policy.max_repair_rounds times, and not after the wait end was reached. A call that says that
     * nothing more is evaluated is the last one, so that it can fill what is left; so is a call
     * after which no item is due. The callable runs in the submitter's thread; an exception it throws
     * leaves this function.
     *
     * If the policy lets a batch close early (min_evaluated_share below 1), a few items must not
     * hold it: in every round after the first, of retries or of repairs, an overdue item is given
     * up, and a round for which the consumer has no limit is not begun (laterRoundPolicy_()). An
     * item that no client has taken yet is not overdue, as in the first round.
     *
     * @param items The batch of (uniquely owned) work items to evaluate, in place
     * @param policy How slow, missing and failed evaluations are treated
     * @param repair Repairs the slots without a result (not given: they stay as they are)
     * @return The outcome of every slot, in the order of @p items
     * @throws Gem::Common::GException if an item is neither due nor processed (taken out of
     *         processing, or left failed by an earlier submission), or if the policy does not fit;
     *         no slot is changed then; or if @p repair broke its contract (repairSlots())
     */
    // NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity) -- one coherent round loop (dispatch, per-slot classification against the policy, the retries) sharing the per-slot state throughout
    GBatchOutcome processBatch(
        std::span<item_ptr> items,
        const GSubmissionPolicy &policy,
        const repair_fn_type &repair = {}
    ) {
        using Gem::Courtier::ProcessingStatus;

        policy.check();

        GBatchOutcome outcome;
        const std::size_t n = items.size();
        outcome.slots.resize(n);
        if(n == 0) {
            return outcome;
        }

        // Only a slot that is due is processed. A processed one keeps its result untouched, and any
        // other status is the submitter's mistake, refused before a slot is changed.
        for(auto &&[pos, item] : Gem::Common::enumerate(items)) {
            if(item && not item->is_due_for_processing() && not item->is_processed()) {
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "processBatch(): the work item in slot " << pos << " is neither due for "
                    << "processing nor processed (" << item->processingStatusAsStr() << ")." << '\n'
                    << "Mark an item due (mark_as_due_for_processing()) before submitting it."
                    << '\n'
                );
            }
        }
        // The demand on the content belongs to this submission: it goes with it, however it ends
        const Gem::Common::GScopeExitT demand_ends([items] {
            for(const item_ptr &item : items) {
                if(item) {
                    setContentMayChange(*item, true);
                }
            }
        });
        // Setting DO_PROCESS again forgets a processing begun in an earlier submission that did not
        // end.
        std::vector<bool> pending(n, false);
        for(auto &&[pos, item] : Gem::Common::enumerate(items)) {
            if(not item || item->is_processed()) {
                outcome.slots[static_cast<std::size_t>(pos)].state = SlotState::NOT_DUE;
            }
            if(not item) {
                continue;
            }
            if(item->is_due_for_processing()) {
                item->set_processing_status(ProcessingStatus::DO_PROCESS);
                pending[static_cast<std::size_t>(pos)] = true;
            }
            setContentMayChange(*item, policy.content_may_change);
        }
        if(std::ranges::none_of(pending, std::identity{})) {
            return outcome; // nothing is due: no round
        }

        std::vector<GSlotReport> reports(n);
        std::vector<item_ptr> submitted(n); // per slot: the item as submitted, if a retry needs it
        RepairRounds repairs{.policy = policy, .earlier_attempts = std::vector<std::size_t>(n, 0)};
        while(std::ranges::any_of(pending, std::identity{})) {
            // Consumer-specific evaluation of this round, directly over the batch span: only the
            // DO_PROCESS slots are evaluated, each result written into its own slot
            std::ranges::fill(reports, GSlotReport{});
            if(policy.max_failed_retries > 0) {
                for(std::size_t k = 0; k < n; ++k) {
                    if(pending[k]) {
                        const bool first_attempt =
                            outcome.slots[k].attempts.size() == repairs.earlier_attempts[k];
                        keepOrRestore_(items[k], submitted[k], first_attempt);
                    }
                }
            }
            this->dispatch_(items, repairs.policy, reports);
            const bool wait_over = policy.wait_end.reached();
            const std::optional<GSubmissionPolicy> later = policy.min_evaluated_share < 1.
                                                             ? this->laterRoundPolicy_(policy)
                                                             : std::optional(policy);
            const bool last_round = wait_over || not later;

            // The error messages of this round, each with the number of items that failed with it:
            // one mistake in an evaluation fails every item the same way
            std::vector<std::pair<std::string, std::size_t>> failures;
            for(std::size_t k = 0; k < n; ++k) {
                if(not pending[k]) {
                    continue;
                }
                GSlotOutcome &slot = outcome.slots[k];
                const auto st = items[k]->processingStatus();
                if(st == ProcessingStatus::PROCESSED) {
                    slot.state = SlotState::EVALUATED;
                    pending[k] = false;
                }
                else if(
                    st == ProcessingStatus::EXCEPTION_CAUGHT ||
                    st == ProcessingStatus::ERROR_FLAGGED
                ) {
                    std::string message = items[k]->storedErrorDescriptions();
                    if(const auto f = std::ranges::find(
                           failures,
                           message,
                           &decltype(failures)::value_type::first
                       );
                       f != failures.end()) {
                        ++f->second;
                    }
                    else {
                        failures.emplace_back(message, 1);
                    }
                    GProcessingOutcome observed = items[k]->processingOutcome();
                    slot.attempts.push_back(
                        GAttempt{
                            .message = std::move(message),
                            .exit_code = observed.program_exit_code,
                            .signal = observed.program_signal,
                            .output_tail = std::move(observed.program_output_tail),
                            .duration = reports[k].duration
                        }
                    );
                    // A retry rides out a transient fault; a deterministic one keeps failing
                    if(slot.attempts.size() - repairs.earlier_attempts[k] <=
                           policy.max_failed_retries &&
                       not last_round) {
                        items[k]->set_processing_status(ProcessingStatus::DO_PROCESS);
                    }
                    else {
                        slot.state = SlotState::ERROR_REPORTED;
                        pending[k] = false;
                    }
                }
                else {
                    // Still DO_PROCESS: the consumer closed the batch without it, or gave it up.
                    // Taking it out of processing keeps a further round from selecting it again.
                    slot.state = reports[k].given_up ? SlotState::GIVEN_UP : SlotState::OUTSTANDING;
                    slot.outstanding_for = reports[k].outstanding_for;
                    slot.copies = reports[k].copies;
                    items[k]->set_processing_status(ProcessingStatus::UNPROCESSED);
                    pending[k] = false;
                }
            }

            // Each message once, with its count (and not once per item)
            for(const auto &[message, count] : failures) {
                GEM_LOGGER << count << " work item(s) of a batch failed with:" << '\n'
                           << message << GEM_ERROR;
            }
            outcome.wait_ended = wait_over && outcome.anyUnresolved();
            if(repair && outcome.anyUnresolved() &&
               std::ranges::none_of(pending, std::identity{})) {
                beginRepairRound_(items, outcome, repair, last_round, repairs, pending);
            }
            repairs.policy = later.value_or(policy);
        }
        return outcome;
    }

protected:
    /// How long a batch waits without a limit before it writes its first line about the wait
    static constexpr std::chrono::seconds FIRST_LINE_WITHOUT_LIMIT{10};
    /// The longest interval between two lines about the wait of one batch (the interval doubles)
    static constexpr std::chrono::hours LONGEST_LINE_INTERVAL{1};

    /**
     * @brief The intervals between the lines about a batch that still runs in this process:
     * FIRST_LINE_WITHOUT_LIMIT at first, then twice the last, up to LONGEST_LINE_INTERVAL, so that
     * a long wait writes few lines
     * @return A backoff whose next() is the next interval
     */
    [[nodiscard]] static Gem::Common::Concurrency::GBackoff lineIntervals_() {
        return {FIRST_LINE_WITHOUT_LIMIT, LONGEST_LINE_INTERVAL};
    }

    /**
     * @brief For a consumer that evaluates in this process: says once, with the first batch, that
     * the time fields of a submission policy (overdue_basis, overdue_factor, overdue_after,
     * max_copies, on_copies_used_up, min_evaluated_share) have no effect here -- it waits for every
     * evaluation, since one that runs in this process cannot be left behind
     * @param consumer The name of the consumer, for the line
     */
    void sayTimeFieldsHaveNoEffect_(std::string_view consumer) {
        std::call_once(time_fields_said_, [consumer] {
            GEM_LOGGER << "The " << consumer << " consumer evaluates in this process and waits "
                       << "for every evaluation: the time fields of a submission policy" << '\n'
                       << "(overdue_basis, overdue_factor, overdue_after, max_copies, "
                       << "on_copies_used_up, min_evaluated_share) have no effect here" << '\n'
                       << GEM_LOGGING;
        });
    }

    /**
     * @brief For a consumer that evaluates in this process: the line about a batch that still
     * runs, with how long and how many of its items are not finished
     * @param consumer The name of the consumer @param n_items The items of the batch
     * @param open How many are not finished @param waited How long it runs
     */
    static void sayStillRunning_(
        std::string_view consumer,
        std::size_t n_items,
        std::size_t open,
        std::chrono::duration<double> waited
    ) {
        GEM_LOGGER << "A batch of " << n_items << " items of the " << consumer
                   << " consumer still runs after " << waited.count() << " s: " << open
                   << " not finished" << '\n'
                   << GEM_LOGGING;
    }

    /***************************************************************************/
    /**
     * Consumer-specific evaluation of one round, directly over the batch span. The consumer processes
     * exactly the slots whose status is DO_PROCESS (skipping null slots and slots in any other state),
     * leaving each evaluated item PROCESSED or -- on a caught processing exception -- EXCEPTION_CAUGHT/
     * ERROR_FLAGGED, or -- for a networked consumer that closes the batch by @p policy before the
     * item came back, or any consumer once policy.wait_end is reached -- DO_PROCESS (outstanding).
     * When it returns, no other thread reads or writes the range or its items any more; a result that
     * comes later goes to the late returns of its submitter.
     * A consumer starts no evaluation once the wait end is reached, and one that waits for
     * results returns then. It writes into @p reports how long each evaluation
     * took as it saw it, and for an outstanding slot how long it has been out and its copies. Must
     * not let exceptions escape (a failed evaluation is reported via the item's status, not by
     * throwing).
     *
     * A consumer that evaluates a copy elsewhere (e.g. a remote client) writes the resulting object back
     * into its originating span slot in place; a consumer that mutates each item in place leaves the
     * pointers untouched. No working copy of the batch is made -- the span is the submitter's own
     * view of its items.
     *
     * @param items The batch span to evaluate in place; the consumer acts on the DO_PROCESS slots and
     *        writes each (possibly replaced) result straight back into the same slot
     * @param policy The submitter's policy (a networked consumer acts by it)
     * @param reports One report per slot of @p items, zeroed before the round
     */
    virtual void dispatch_(
        std::span<item_ptr> items,
        const GSubmissionPolicy &policy,
        std::span<GSlotReport> reports
    ) = 0;

    /**
     * @brief The policy of the rounds after the first of a batch that may close early: under it every
     * item that was handed out is given up at a limit, so that no such round waits for ever. The
     * default is the policy itself: a consumer that evaluates in this process leaves no evaluation
     * behind and has no limit.
     * @param policy The submitter's policy
     * @return The policy, or nothing if the consumer has no limit to give: no such round is begun
     */
    [[nodiscard]] virtual std::optional<GSubmissionPolicy>
    laterRoundPolicy_(const GSubmissionPolicy &policy) const {
        return policy;
    }

    /***************************************************************************/
    /**
     * @brief Clean, fatal exit when a consumer cannot go on at all (a batch it cannot route, an
     * item it cannot copy). Not an internal fault, so it exits cleanly via GEM_LOGEXIT rather than
     * std::terminate()-ing with a core dump.
     * @param msg The human-readable reason for the fatal exit (logged before exiting)
     */
    void fatal_(const std::string &msg) const {
        GEM_LOGGER << "In Gem::Courtier consumer:" << '\n'
                   << "FATAL: " << msg << '\n'
                   << GEM_LOGEXIT(EXIT_FAILURE);
    }

    /***************************************************************************/
    /**
     * @brief Deep-clones one (uniquely owned) work item into a fresh owning item. In this order:
     * the clone function, if one was set (setCloneFunction()); else the item's own clone(), if it
     * yields the item pointer (so a polymorphic base such as Geneva's GGenome is copied with its
     * dynamic type, not sliced); else copy construction (correct for leaf/concrete item types).
     * Used by the networked consumers when handing a session a copy to ship.
     * @param src The (borrowed) uniquely owned work item to clone from
     * @return A fresh owning copy of @p src; an empty item_ptr if cloning is impossible (after fatal exit)
     */
    [[nodiscard]] item_ptr clone_item_(const item_ptr &src) const {
        if(clone_fn_) {
            return clone_fn_(src);
        }
        if constexpr(requires(const processable_type &item) {
                         { item.clone() } -> std::convertible_to<item_ptr>;
                     }) {
            return src->clone();
        }
        else if constexpr(std::is_copy_constructible_v<processable_type>) {
            return std::make_unique<processable_type>(*src);
        }
        else {
            this->fatal_(
                "cloning a work item needs a clone function (setCloneFunction), a clone() "
                "member function that yields the item pointer, or a copy-constructible work "
                "item."
            );
        }
        return {};
    }

public:
    /***************************************************************************/
    /**
     * @brief Sets the function that copies a work item, used before anything else (see
     * clone_item_()). Without one, an item is copied through its own clone() if that yields the
     * item pointer -- which covers a polymorphic base such as Geneva's GGenome -- and by copy
     * construction otherwise. A function is needed only for an item type that has no fitting
     * clone() and must not be copy-constructed, or to copy in a special way (a test double).
     * @param fn The deep-clone functor taking a borrowed source item and returning a fresh owning copy
     */
    void setCloneFunction(std::function<item_ptr(const item_ptr &)> fn) {
        clone_fn_ = std::move(fn);
    }

private:
    /***************************************************************************/
    /** @brief What the round loop of processBatch() keeps about the repair of its batch */
    struct RepairRounds {
        GSubmissionPolicy policy;                  ///< The policy of the next round
        std::vector<std::size_t> earlier_attempts; ///< Per slot: the attempts of replaced items
        std::size_t n_rounds = 0;                  ///< The repair rounds begun
    };

    /**
     * @brief Before the first attempt of an item with a pre-processor, keeps a copy of it; before a
     * retry, gives the item its content back from that copy, so that the pre-processor does not run on
     * what it has changed already. The object stays the same where its type can be loaded
     * (a user such as Geneva's GGenome) or assigned; one that can only be cloned is replaced by the copy.
     * @param item The item, due for processing @param submitted Its copy, if one is kept
     * @param first_attempt Whether the item was not evaluated yet as it is now
     */
    void keepOrRestore_(item_ptr &item, item_ptr &submitted, bool first_attempt) const {
        if constexpr(requires { hasActivePreProcessor(*item); }) {
            if(first_attempt) {
                submitted = hasActivePreProcessor(*item) ? this->clone_item_(item) : nullptr;
            }
            else if(submitted) {
                const bool may_change = contentMayChange(*item); // the submission's demand
                if constexpr(requires { item->load(*submitted); }) {
                    item->load(*submitted);
                }
                else if constexpr(std::is_copy_assignable_v<processable_type> && not requires {
                                      item->clone();
                                  }) {
                    *item = *submitted;
                }
                else {
                    item = this->clone_item_(submitted);
                }
                // A clone function of the user may build a fresh item, which knows neither
                item->set_processing_status(ProcessingStatus::DO_PROCESS);
                setContentMayChange(*item, may_change);
            }
        }
    }

    /**
     * @brief Has the submitter repair the slots without a result and makes the items it marked due
     * pending for the next round (processBatch())
     * @param items The batch @param outcome Its outcome so far @param repair The callable
     * @param last_round Whether nothing more is evaluated
     * @param repairs The state of the repair @param pending Per slot, whether it is evaluated next
     */
    static void beginRepairRound_(
        std::span<item_ptr> items,
        GBatchOutcome &outcome,
        const repair_fn_type &repair,
        bool last_round,
        RepairRounds &repairs,
        std::vector<bool> &pending
    ) {
        // An item the callable takes out of the batch is not to keep the demand of the submission
        for(std::size_t k = 0; k < items.size(); ++k) {
            if(outcome.slots[k].unresolved()) {
                setContentMayChange(*items[k], true);
            }
        }
        const bool more_rounds =
            repairs.n_rounds < repairs.policy.max_repair_rounds && not last_round;
        repairSlots(items, outcome, repair, more_rounds);
        for(std::size_t k = 0; k < items.size(); ++k) {
            if(outcome.slots[k].unresolved() && items[k]->is_due_for_processing()) {
                // The status first: it forgets a processing begun before, which would keep the item's
                // demand as it is
                items[k]->set_processing_status(ProcessingStatus::DO_PROCESS);
                setContentMayChange(*items[k], repairs.policy.content_may_change);
                repairs.earlier_attempts[k] = outcome.slots[k].attempts.size();
                pending[k] = true;
            }
        }
        ++repairs.n_rounds;
    }

    std::function<item_ptr(const item_ptr &)> clone_fn_; ///< The clone function, if one was set
    std::once_flag time_fields_said_; ///< transient: whether the time fields' line was written
};

/******************************************************************************/

} /* namespace Gem::Courtier */
