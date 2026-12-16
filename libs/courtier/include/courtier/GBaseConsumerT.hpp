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
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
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
#include "common/record/GRecorder.hpp" // the end-of-run report (recordEndOfRun())
#include "courtier/GCourtierEnums.hpp" // ProcessingStatus
#include "courtier/GProcessable.hpp"   // the non-generic work-item lifecycle base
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
     * @brief Enables and sizes the consumer's late-return buffer for the population of the
     * algorithm that reaps it: results that come back AFTER their batch was already reconciled are
     * retained (instead of dropped) for the submitter to reap. @p population_size == 0 disables it.
     * Default: a no-op -- local (thread-pool) consumers never produce late returns. A networked
     * consumer sizes the buffer from its own settings (late_return_capacity_factor times the
     * population, kept for late_return_max_age dispatch rounds).
     */
    virtual void enableLateReturns(std::size_t /*population_size*/) {
    }

    /**
     * @brief Hands back (transfers ownership of) the work items the consumer buffered as late returns,
     * emptying the buffer. Default: none. Networked consumers override this to drain their buffer.
     * @return The buffered late-return items (ownership transferred); empty if the consumer buffers none
     */
    virtual std::vector<item_ptr> getLateReturns() {
        return {};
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
     * recorder().addSink("courtier", std::make_shared<Gem::Dietrich::GPlotSink>(layout));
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
     * Evaluates a batch in place, by @p policy, and says how every slot ended. Only the items
     * that are due for processing (GProcessable::is_due_for_processing()) are evaluated; an item
     * that is already processed is left as it is -- not evaluated again, not sent anywhere -- so a
     * submitter may hand over a whole range of which only some items changed.
     *
     * An item whose evaluation reports an error is evaluated again up to
     * policy.max_failed_retries times; then its slot is "error reported", with what each attempt
     * reported. A slot that the consumer leaves outstanding (a networked consumer closes a batch
     * by the policy, see GNetworkedConsumerT) is "outstanding". If nothing of the batch could be
     * evaluated and only errors came back, the batch is evaluated once more before the call
     * returns: a fault of a whole batch (a backend call that failed) costs one more round, not the
     * submitter's run. A slot that holds no evaluated item when the call returns keeps its item,
     * left with the error it reported or, if outstanding, out of processing (UNPROCESSED); the
     * submitter decides what happens to it. The consumer never ends the program.
     *
     * Not handled yet, and refused: OnCopiesUsedUp::GIVE_UP and a stated time (overdue_after).
     *
     * @param items The batch of (uniquely owned) work items to evaluate, in place
     * @param policy How slow, missing and failed evaluations are treated
     * @return The outcome of every slot, in the order of @p items
     * @throws Gem::Common::GException if an item is neither due nor processed (taken out of
     *         processing, or left failed by an earlier submission), or if the policy asks for what
     *         is not handled yet or does not fit; no slot is changed then
     */
    // NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity) -- one coherent round loop (dispatch, per-slot classification against the policy, the one further round of a batch that only failed) sharing the per-slot state throughout
    GBatchOutcome processBatch(std::span<item_ptr> items, const GSubmissionPolicy &policy) {
        using Gem::Courtier::ProcessingStatus;

        checkPolicy(policy);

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
        // A substitute of an earlier submission is one no longer. Setting DO_PROCESS again forgets a
        // processing begun in an earlier submission that did not end.
        std::vector<bool> pending(n, false);
        for(auto &&[pos, item] : Gem::Common::enumerate(items)) {
            if(not item) {
                continue;
            }
            markAsSubstitute(*item, false);
            if(item->is_due_for_processing()) {
                item->set_processing_status(ProcessingStatus::DO_PROCESS);
                pending[static_cast<std::size_t>(pos)] = true;
            }
        }
        if(std::ranges::none_of(pending, std::identity{})) {
            return outcome; // nothing is due: no round
        }

        bool any_evaluated = false;
        bool further_round_taken = false;
        std::vector<GSlotReport> reports(n);
        while(std::ranges::any_of(pending, std::identity{})) {
            // Consumer-specific evaluation of this round, directly over the batch span: only the
            // DO_PROCESS slots are evaluated, each result written into its own slot
            std::ranges::fill(reports, GSlotReport{});
            this->dispatch_(items, policy, reports);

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
                    any_evaluated = true;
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
                    slot.attempts.push_back(
                        GAttempt{.message = std::move(message), .duration = reports[k].duration}
                    );
                    // A retry rides out a transient fault; a deterministic one keeps failing
                    if(slot.attempts.size() <= policy.max_failed_retries) {
                        items[k]->set_processing_status(ProcessingStatus::DO_PROCESS);
                    }
                    else {
                        slot.state = SlotState::ERROR_REPORTED;
                        pending[k] = false;
                    }
                }
                else {
                    // Still DO_PROCESS: the consumer closed the batch without it. Taking it out of
                    // processing keeps a further round from selecting it again.
                    slot.state = SlotState::OUTSTANDING;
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

            // Nothing of the batch could be evaluated, and only errors came back: a fault of the
            // whole batch (a failed backend call) is given one more round
            if(std::ranges::none_of(pending, std::identity{}) && not any_evaluated &&
               not further_round_taken && outcome.count(SlotState::ERROR_REPORTED) > 0 &&
               outcome.count(SlotState::OUTSTANDING) == 0) {
                further_round_taken = true;
                GEM_LOGGER << "No work item of a batch could be evaluated; the batch is evaluated "
                           << "once more" << '\n'
                           << GEM_WARNING;
                for(std::size_t k = 0; k < n; ++k) {
                    if(outcome.slots[k].state == SlotState::ERROR_REPORTED) {
                        outcome.slots[k].state = SlotState::EVALUATED;
                        items[k]->set_processing_status(ProcessingStatus::DO_PROCESS);
                        pending[k] = true;
                    }
                }
            }
        }
        return outcome;
    }

    /***************************************************************************/
    /**
     * @brief Refuses a policy whose values do not fit, or that asks for what is not handled yet:
     * giving an item up after its copies (OnCopiesUsedUp::GIVE_UP) and a time the user states
     * (overdue_after)
     * @param policy The policy
     * @throws Gem::Common::GException naming the case
     */
    static void checkPolicy(const GSubmissionPolicy &policy) {
        Gem::Common::checkThat(
            policy.min_returned_share > 0. && policy.min_returned_share <= 1.,
            "The submission policy's min_returned_share ",
            policy.min_returned_share,
            " is not in ]0, 1]"
        );
        Gem::Common::checkThat(
            policy.overdue_factor > 0.,
            "The submission policy's overdue_factor ",
            policy.overdue_factor,
            " is not positive"
        );
        Gem::Common::checkThat(
            policy.on_copies_used_up == OnCopiesUsedUp::WAIT,
            "The submission policy asks to give an item up after its copies "
            "(on_copies_used_up GIVE_UP); this version only waits (WAIT)"
        );
        Gem::Common::checkThat(
            not policy.overdue_after.has_value(),
            "The submission policy states a time after which an item is overdue (overdue_after); "
            "this version only takes the estimate from the measured return times (leave it not set)"
        );
    }

protected:
    /***************************************************************************/
    /**
     * Consumer-specific evaluation of one round, directly over the batch span. The consumer processes
     * exactly the slots whose status is DO_PROCESS (skipping null slots and slots in any other state),
     * leaving each evaluated item PROCESSED or -- on a caught processing exception -- EXCEPTION_CAUGHT/
     * ERROR_FLAGGED, or -- for a networked consumer that closes the batch by @p policy before the
     * item came back -- DO_PROCESS (outstanding). It writes into @p reports how long each evaluation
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
    std::function<item_ptr(const item_ptr &)> clone_fn_; ///< The clone function, if one was set
};

/******************************************************************************/

} /* namespace Gem::Courtier */
