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
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <sstream>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

// Geneva headers
#include "common/GEnumerate.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp" // GEM_LOGGER << ... << GEM_WARNING (late-return drop warning)
#include "common/GMoveOnlyFunctionT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GStopRequest.hpp" // stopToken(): a stop request wakes the waits; requestStop()
#include "common/GWaitEnd.hpp"     // GWaitEndSampler, the wait end of a batch
#include "common/concurrency/GAgingStoreT.hpp" // the shared aging keyed+FIFO store (late-return facility)
#include "common/concurrency/GBackoff.hpp"               // the growing interval of the wait lines
#include "common/concurrency/GMPMCQueueT.hpp"            // the list of parked callers
#include "common/concurrency/GThreadSafeKeyedStoreT.hpp" // the per-session in-flight store (CheckoutLease)
#include "courtier/GBaseConsumerT.hpp"
#include "courtier/GCommandContainerT.hpp"  // the RESULT frame checkin() consumes
#include "courtier/GCourtierEnums.hpp"      // CORRELATION_ID_TYPE, DispatchState
#include "courtier/GProcessable.hpp"        // Detail::fromThisProcess (the foreign-return check)
#include "courtier/GReturnTimes.hpp"        // the return times of each submitter
#include "courtier/GServerSessionLogic.hpp" // GWakeFn, GCheckoutResult
#include "courtier/GWireProtocolT.hpp"      // the library seam that interprets a return
#include "courtier/consumers/GNetworkedConsumerConfig.hpp" // the user's limits

namespace Gem::Courtier {

/******************************************************************************/
/**
 * Base class for networked courtier consumers (websocket, MQTT, MPI). It owns the work machinery
 * that turns the synchronous reconcile-the-span contract of GBaseConsumerT into the asynchronous,
 * checkout/return world of remote clients -- and it does so for many concurrent submitters at once
 * (the fan-in design), so several submitters can each submit to the same shared client pool
 * simultaneously (e.g. a user such as Geneva's meta-optimization over a population of inner
 * algorithms).
 *
 *  - dispatch_(items) registers the round's items as a new batch (the scheduling state lives ON each
 *    item -- its DispatchState -- so there are no per-item side queues; each call borrows the caller's
 *    round vector, it never owns/copies the items). It then blocks until every slot of its batch
 *    reaches DONE, or until a batch whose policy allows it closes early (see below); items left
 *    DO_PROCESS are outstanding, reported to the submitter by the inherited round loop.
 *  - checkout()/checkin() are the queue endpoints a transport's session calls. checkout() serves the
 *    next pending slot, round-robin interleaved across all currently-active batches (so concurrent
 *    submitters make progress together, not one whole batch after another). checkin() matches a
 *    returned (deserialized) result to its slot by id and writes it back.
 *
 * The wire correlation token is `(batch_id, slot)`: batch_id selects which submitter's batch a
 * result belongs to (so two concurrent batches' slot 0s never collide), slot the index within that
 * batch. A result whose batch_id is no
 * longer active (a late arrival from a batch that already timed out / finished) never reaches a
 * live slot -- this is what makes copies of an item safe. A batch holds at most
 * maxBatchSize() items (the range of the slot index).
 *
 * Borrow contract: the
 * batch's vector is borrowed for the duration of dispatch_; the consumer reads/serializes/schedules
 * through it but never takes ownership. It writes into the items in place -- a returned result in
 * checkin() (applyProcessingOutcome(), then GWireProtocolT::applyReturn()), a failure, and each
 * item's dispatch state -- but never replaces, frees or moves one during dispatch_: the submitter
 * stays the sole owner of its items, and their addresses do not change there.
 *
 * Time limits come from the submitter's policy (GSubmissionPolicy) and from the return times the
 * consumer measures, per submitter (returnTimes()): from the hand-out of an item that returned to its
 * result, a sliding window across all the submitter's batches that holds at least its largest batch,
 * forgotten when the submitter's run ends (forgetSubmitter()). So a slow evaluation is learned with
 * its whole time, while the wait for a hanging one is not part of the time of the copy that came
 * back. Where it is not known which hand-out returned (a result sent once more on a new
 * connection), the first one counts, an upper bound. Before the submitter has completed a batch or
 * half of its largest batch has come back there is no estimate (GReturnTimesWindow::estimates())
 * and no limit: a batch then waits for all its items; only the later rounds of a batch that may
 * close early take their limit from fewer return times (laterRoundPolicy_()). A lost client is
 * noticed by its connection (every transport gives signs of life), and the session puts back what
 * it held at once (CheckoutLease); the limit is never below two keep-alive intervals, so that this
 * comes first and two mechanisms never act on one case. The consequence: with websocket's default
 * ping interval of 15 s no limit is below 30 s, so for evaluations far below 30 s the time rules do
 * not act, and a hanging client costs one wait of about 30 s; a lower ping interval shortens it. A
 * client that hangs inside an evaluation while its process still answers is noticed by the limit:
 *  - an item in flight longer than overdue_factor times the policy's basis of the recent return
 *    times is overdue (counted). It goes to a free client as a copy, the next copy only when
 *    that one is overdue as well, at most max_copies; the first result counts, a later duplicate is
 *    dropped and counted. Where an item is given up after its copies, a copy that no other client
 *    takes within one more limit (only the session that holds the item asks) is withdrawn and
 *    counts as used. When the copies are used up the consumer waits -- or, by the policy (OnCopiesUsedUp::GIVE_UP, or a time the user
 *    stated, overdue_after, which also replaces the estimate), gives the item up: the batch
 *    returns without it, its slot "given up".
 *  - a batch whose policy allows a min_evaluated_share below 1 closes when that share is evaluated
 *    (an item that reported an error does not count) and every item still open has been handed
 *    out and is overdue, each counted from its own hand-out;
 *    never on the share alone, and never while an item waits for its first client. Its open slots
 *    are left DO_PROCESS (outstanding) for the submitter; where the user stated a time
 *    (overdue_after), they are given up.
 * A waiting batch writes one line about its wait at a time (waitLine_locked()): once an open item
 * is overdue, or, without an estimate, after FIRST_LINE_WITHOUT_LIMIT; then at an interval that
 * doubles, so that a long wait writes few lines, each with what it waits for and since when. One of
 * them is a warning in plain words when evaluations probably hang and nothing will end the wait
 * (probablyHangs_locked()), and another one when items wait for a client while every connected
 * client holds an overdue item (allClientsOverdue_locked()): no time rule ends that wait, also not
 * overdue_after, which gives up only what has gone out.
 *
 * The wait sleeps on a condition variable of its own batch until the batch is done, a stop of the
 * server, a stop request of the process (Gem::Common::stopToken()), a result that lets the batch
 * close, a first estimate of the submitter's return times, or the next time a limit or a log line
 * is due; each wake-up makes one pass over the batch. A file cannot wake it, so it looks at least
 * every WaitEnd::POLL_INTERVAL whether the producer's wait end (a stop request, its deadline, its
 * termination file; GSubmissionPolicy::wait_end) is reached, the file through a GWaitEndSampler and
 * without the lock. Then it returns with the open slots outstanding.
 *
 * Where no further client can come (an MPI job keeps the ranks it was started with;
 * setClientLimit()), a batch that is open when the last client has ended, or is submitted later,
 * could only wait for ever. The consumer then logs an error and requests a stop of the process
 * (Gem::Common::requestStop()): every wait ends with its open slots outstanding, and the producer
 * ends its run in order, with what it has. A job whose last client ends when no batch is open goes
 * on: it may have nothing more to submit.
 *
 * @tparam processable_type The work-item type the consumer schedules to remote clients and reconciles
 */
template <typename processable_type>
class GNetworkedConsumerT : public GBaseConsumerT<processable_type> {
public:
    using item_ptr = GBaseConsumerT<processable_type>::item_ptr;
    using clock = std::chrono::steady_clock;

    GNetworkedConsumerT() = default;
    ~GNetworkedConsumerT() override = default;

    /***************************************************************************/
    /**
     * @brief Takes the settings every networked consumer has (typically read from the family's
     * configuration file): how many late returns are kept (getLateReturns()). The time limits are
     * the submitter's (GSubmissionPolicy), see the class comment.
     *
     * @param cfg The settings to apply
     * @throws GException if the capacity factor is negative (the exception names the key); the
     *         settings are then left as they were
     */
    void applyNetworkedConfig(const GNetworkedConsumerConfig &cfg) {
        cfg.check();
        std::scoped_lock const lk(mtx_);
        late_return_capacity_factor_ = cfg.late_return_capacity_factor;
    }

    /***************************************************************************/
    /**
     * @brief The figures of a submitter's recent return times (see GReturnTimesWindow), for its
     * log and monitors; the consumer needs no producer to read them. From any thread.
     * @param submitter The submitter (GSubmissionPolicy::submitter)
     * @return The figures, or nothing before the submitter's first result
     */
    [[nodiscard]] std::optional<Gem::Courtier::GReturnTimeFigures>
    returnTimes(const Gem::Courtier::SUBMISSION_UUID_TYPE &submitter) const override {
        std::scoped_lock const lk(mtx_);
        const auto it = return_times_.find(submitter);
        return it == return_times_.end() ? std::nullopt : it->second.figures();
    }

    /**
     * @brief GBaseConsumerT hook: forgets the return times and the late returns of a submitter
     * whose run has ended. The late returns it still held, and any that arrives for it later, are
     * dropped and counted (lateReturnDroppedCount()). From any thread.
     * @param submitter The submitter (GSubmissionPolicy::submitter)
     */
    void forgetSubmitter(const Gem::Courtier::SUBMISSION_UUID_TYPE &submitter) noexcept override {
        std::scoped_lock const lk(mtx_);
        return_times_.erase(submitter);
        if(const auto it = late_stores_.find(submitter); it != late_stores_.end()) {
            const std::size_t dropped = it->second.store.parkedSize();
            late_stores_.erase(it);
            try {
                recordLateDrop_locked(dropped);
            }
            // NOLINTNEXTLINE(bugprone-empty-catch): a warning that cannot be written is no reason to stop
            catch(...) {
            }
        }
    }

    /**
     * @brief The number of submitters the consumer keeps return times or late returns for now.
     * Mostly for tests and diagnostics.
     * @return The count
     */
    [[nodiscard]] std::size_t submitterCount() const {
        std::scoped_lock const lk(mtx_);
        std::size_t n = return_times_.size();
        for(const auto &[submitter, late] : late_stores_) {
            n += return_times_.contains(submitter) ? 0 : 1;
        }
        return n;
    }

    /***************************************************************************/
    /**
     * @brief Number of late returns held now for all submitters (a submitter takes its own with
     * getLateReturns()).
     * @return The count of late items held
     */
    [[nodiscard]] std::size_t lateReturnBufferSize() const {
        std::scoped_lock const lk(mtx_);
        std::size_t n = 0;
        for(const auto &[submitter, late] : late_stores_) {
            n += late.store.parkedSize();
        }
        return n;
    }
    /**
     * @brief Number of un-returned originals retained now for all submitters, so that a later
     * payload-only return can be applied to one. Mostly for tests and diagnostics.
     * @return The count of retained originals
     */
    [[nodiscard]] std::size_t retainedOriginalCount() const {
        std::scoped_lock const lk(mtx_);
        std::size_t n = 0;
        for(const auto &[submitter, late] : late_stores_) {
            n += late.store.retainedSize();
        }
        return n;
    }
    /**
     * @brief Total late returns lost since construction -- an observable, non-silent drop count.
     * A late duplicate of a result that came in time is counted apart (lateDuplicateCount()).
     * Counts evictions from a full store, late returns (carrying their item or payload-only) with no matching
     * retained original -- among them every late return of a submitter that keeps none -- and late
     * returns that could not be applied to their retained original.
     * @return The running total of dropped late returns
     */
    [[nodiscard]] std::uint64_t lateReturnDroppedCount() const {
        std::scoped_lock const lk(mtx_);
        return late_dropped_count_;
    }

    /**
     * @brief GBaseConsumerT hook: hands the late returns kept for @p submitter to it, in the order
     * they arrived, and forgets them. Every one is a complete work item: a full late return with
     * the retained state of its retained original grafted back, or a payload-only late return
     * applied to the retained original it named. Nobody takes another submitter's late returns.
     * @param submitter The submitter (GSubmissionPolicy::submitter)
     * @return Its late returns (ownership transferred)
     */
    std::vector<item_ptr>
    getLateReturns(const Gem::Courtier::SUBMISSION_UUID_TYPE &submitter) override {
        std::scoped_lock const lk(mtx_);
        return this->takeLateReturns_locked(submitter);
    }

    /**
     * @brief GBaseConsumerT hook: waits, up to one time limit of @p policy (none without an
     * estimate or a stated time), its wait end and the consumer's stop, until @p n late returns
     * of the policy's submitter are kept, then hands them over as getLateReturns() does
     * @param policy The submitter's policy @param n How many late returns it waits for
     * @return Its late returns (ownership transferred)
     */
    std::vector<item_ptr>
    awaitLateReturns(const Gem::Courtier::GSubmissionPolicy &policy, std::size_t n) override {
        const Gem::Common::GWaitEndSampler wait_end(policy.wait_end);
        std::unique_lock<std::mutex> lk(mtx_);
        if(const auto limit = overdueLimit_locked(policy)) {
            const auto deadline = clock::now() + *limit;
            const auto kept = [&] {
                const auto it = late_stores_.find(policy.submitter);
                return it == late_stores_.end() ? std::size_t{0} : it->second.store.parkedSize();
            };
            while(kept() < n && not stop_.load() && clock::now() < deadline) {
                lk.unlock();
                const bool ended = wait_end.reached(); // a file status call: not under the lock
                lk.lock();
                // A stop request asked for meanwhile is seen here, or its wake-up (stop_wake_)
                // comes after this thread waits: the request is marked before the wake-up runs
                if(ended || Gem::Common::stopRequested()) {
                    break;
                }
                late_returns_cv_.wait_until(
                    lk,
                    std::min(deadline, clock::now() + Gem::Common::WaitEnd::POLL_INTERVAL)
                );
            }
        }
        return this->takeLateReturns_locked(policy.submitter);
    }

    /**
     * @brief A networked consumer has clients, and one that does not count them cannot tell how
     * many are connected: std::nullopt, unless a derived consumer knows (GPeerConsumerT).
     * @return std::nullopt
     */
    [[nodiscard]] std::optional<std::size_t> connectedClients() const override {
        return std::nullopt;
    }

    /***************************************************************************/
    /**
     * @brief The largest batch a single dispatch round can hold: the range of the slot index in
     * the correlation id. A larger span is refused with a fatal error rather than routed wrongly.
     * @return The maximum number of items in one batch
     */
    [[nodiscard]] static constexpr std::size_t maxBatchSize() noexcept {
        return MAX_BATCH_SIZE;
    }

    /**
     * @brief Number of in-flight items put back to pending since construction by a session that
     * lost its client (a copy of an overdue item is counted by copyCount()).
     * @return The running total of re-queued items
     */
    [[nodiscard]] std::uint64_t requeuedCount() const {
        std::scoped_lock const lk(mtx_);
        return n_requeued_;
    }
    /**
     * @brief Number of copies of overdue items that went out since construction
     * @return The running total of copies
     */
    [[nodiscard]] std::uint64_t copyCount() const {
        std::scoped_lock const lk(mtx_);
        return n_copies_;
    }
    /**
     * @brief Number of items that became overdue since construction
     * @return The running total of overdue items
     */
    [[nodiscard]] std::uint64_t overdueCount() const {
        std::scoped_lock const lk(mtx_);
        return n_overdue_;
    }
    /**
     * @brief Number of late returns since construction that duplicated a result which came in
     * time (another hand-out of the item -- a copy, a put-back -- returned first); counted apart
     * from the lost late returns (lateReturnDroppedCount())
     * @return The running total of late duplicates
     */
    [[nodiscard]] std::uint64_t lateDuplicateCount() const {
        std::scoped_lock const lk(mtx_);
        return n_late_duplicates_;
    }
    /**
     * @brief Number of items given up after their copies since construction
     * (OnCopiesUsedUp::GIVE_UP, or a time the user stated)
     * @return The running total of items given up
     */
    [[nodiscard]] std::uint64_t givenUpCount() const {
        std::scoped_lock const lk(mtx_);
        return n_given_up_;
    }
    /**
     * @brief Number of lines written since construction about the wait of a batch (one batch
     * writes them at a growing interval, see the class comment)
     * @return The running total of such log lines
     */
    [[nodiscard]] std::uint64_t waitLogCount() const {
        std::scoped_lock const lk(mtx_);
        return n_wait_logs_;
    }
    /**
     * @brief Number of returns for an active batch that were not applied since construction: a
     * duplicate of a slot that is already done, or a slot that does not take part in its batch.
     * (A return for a batch that is no longer active is a late return -- see
     * lateReturnDroppedCount().)
     * @return The running total of dropped returns
     */
    [[nodiscard]] std::uint64_t droppedReturnCount() const {
        std::scoped_lock const lk(mtx_);
        return n_dropped_returns_;
    }
    /**
     * @brief Number of returns dropped since construction because their work item was handed out
     * by another server process (a client that outlived its server and connected to this one).
     * @return The running total of foreign returns
     */
    [[nodiscard]] std::uint64_t foreignReturnCount() const {
        std::scoped_lock const lk(mtx_);
        return n_foreign_returns_;
    }
    /**
     * @brief Number of checkouts that found nothing pending since construction. A transport
     * answers each of them with "no work".
     * @return The running total of empty checkouts
     */
    [[nodiscard]] std::uint64_t emptyCheckoutCount() const {
        std::scoped_lock const lk(mtx_);
        return n_empty_checkouts_;
    }
    /**
     * @brief The end-of-run figures (GBaseConsumerT::recordEndOfRun()): the connected clients, if
     * the consumer can tell (connectedClients()), and the counters above -- requeued items,
     * copies, overdue and given-up items, dropped and foreign returns, lost late returns and late duplicates, empty checkouts
     * @return The figures, by name
     */
    [[nodiscard]] GBaseConsumerT<processable_type>::figures_type endOfRunFigures() const override {
        typename GBaseConsumerT<processable_type>::figures_type figures;
        if(const std::optional<std::size_t> clients = this->connectedClients()) {
            figures.emplace_back("clients_connected", *clients);
        }
        std::scoped_lock const lk(mtx_);
        figures.emplace_back("requeued", n_requeued_);
        figures.emplace_back("copies", n_copies_);
        figures.emplace_back("overdue", n_overdue_);
        figures.emplace_back("given_up", n_given_up_);
        figures.emplace_back("dropped_returns", n_dropped_returns_);
        figures.emplace_back("foreign_returns", n_foreign_returns_);
        figures.emplace_back("late_returns_dropped", late_dropped_count_);
        figures.emplace_back("late_duplicates", n_late_duplicates_);
        figures.emplace_back("empty_checkouts", n_empty_checkouts_);
        return figures;
    }
    /**
     * @brief Number of callers that are parked right now, waiting to be told about work (see
     * checkoutOrPark()). A caller that has gone away while parked is counted until the next
     * announcement.
     * @return The current length of the list of parked callers
     */
    [[nodiscard]] std::size_t parkedCount() const {
        return parked_.size();
    }

protected:
    /***************************************************************************/
    /**
     * A RAII checkout lease for transports with persistent, per-client sessions (e.g. the websocket
     * consumer, whose client keeps an open connection while it evaluates). A session holds one of these
     * and records every item it currently has in flight (a prefetching client may hold several at once);
     * if the session is destroyed while still holding unreturned items -- the client disconnected
     * mid-evaluation -- the lease requeues all of them for other clients immediately, a liveness-driven
     * put-back that needs no time limit.
     *
     * Items are keyed by their (batch_id, slot) correlation id, so add()/remove() pair up regardless of
     * the order results come back in, and each remembers which checkout of its slot the session got
     * (GCheckoutResult::checkout). A put-back names that checkout: if the slot has been checked out
     * again since (a copy of the overdue item went to another session), the put-back does nothing,
     * so a lease gives back only its own checkout. The in-flight store is thread-safe: although a
     * single session drives its add()/remove() on one strand, the destructor may run on whichever io
     * thread releases the last reference, so the two must not race.
     */
    struct CheckoutLease {
        // Items travel by unique_ptr, so the lease cannot co-own them: it tracks only the in-flight
        // correlation ids (a borrow). The owning copy stays in the consumer's batch; on abandon the
        // lease asks the consumer to requeue those ids.
        Gem::Common::Concurrency::
            GThreadSafeKeyedStoreT<Gem::Courtier::CORRELATION_ID_TYPE, std::uint64_t>
                in_flight;
        /// Puts back one item: its correlation id and the checkout the session got
        Gem::Common::GMoveOnlyFunctionT<void(Gem::Courtier::CORRELATION_ID_TYPE, std::uint64_t)>
            on_abandon;

        CheckoutLease() = default;
        CheckoutLease(const CheckoutLease &) = delete;
        CheckoutLease &operator=(const CheckoutLease &) = delete;

        /**
         * @brief Records the item just handed to the session, and its checkout.
         * @param p The item handed to the session (null is ignored)
         * @param checkout Which checkout of its slot it is (GCheckoutResult::checkout)
         */
        void add(const item_ptr &p, std::uint64_t checkout) {
            if(not p) {
                return;
            }
            in_flight.set(p->correlationId(), checkout);
        }
        /**
         * @brief Drops an id the session is done with (nothing left for the lease to reclaim).
         * @param id The correlation id of the slot
         * @return The checkout the session got, if the id was held
         */
        std::optional<std::uint64_t> remove(Gem::Courtier::CORRELATION_ID_TYPE id) {
            return in_flight.take(id);
        }
        /** @brief Puts back everything the session still holds, at its end. */
        void abandonAll() {
            // Atomically take everything still in flight; requeue outside the set's lock.
            if(on_abandon) {
                for(auto [id, checkout] : in_flight.drain()) {
                    on_abandon(id, checkout);
                }
            }
            else {
                in_flight.clear();
            }
        }
        ~CheckoutLease() {
            abandonAll();
        }
    };

    /***************************************************************************/
    /**
     * @brief Hands the next pending slot's item to a calling session, or null if none is pending.
     * Round-robin across all active batches; the item's dispatch state flips PENDING -> IN_FLIGHT and
     * correlation rides its (batch_id, slot) id.
     * @return A clone of the next pending item to ship, or nullptr if no slot is pending
     */
    item_ptr checkout() {
        std::scoped_lock const lk(mtx_);
        return checkout_locked();
    }

    /***************************************************************************/
    /**
     * @brief Like checkout(), but a caller for whom nothing is pending is parked instead of sent
     * away empty-handed: @p wake is kept and called once, when work has become available (a
     * batch was registered, an item was put back) or the server stops. The woken caller asks
     * again; it may find that others were faster and be parked once more.
     *
     * For transports whose sessions can wait and can be reached later (the websocket consumer).
     * The check for pending work and the parking happen under one lock, and work is announced
     * only after it was made pending under that lock, so no wake-up is lost. As many callers are
     * woken as items became available, the one that has waited longest first. A woken caller
     * must therefore ask again even if it has no use for the item any more (its client is
     * gone), and put back what it gets: that wakes the next one.
     *
     * @param wake Called once when the caller should ask again (see GWakeFn for what it may do)
     * @param holder The lease of the asking session, if it has one: it gets no copy of an item it
     *        holds already (a prefetching client holds several)
     * @return An item; or `parked`, with @p wake kept; or neither once the server is stopping
     */
    Gem::Courtier::GCheckoutResult<processable_type>
    checkoutOrPark(Gem::Courtier::GWakeFn wake, const CheckoutLease *holder = nullptr) {
        std::scoped_lock const lk(mtx_);
        if(stop_.load()) {
            return {};
        }
        if(total_pending_ > 0) {
            std::uint64_t checkout = 0;
            if(auto item = checkout_locked(&checkout, holder)) {
                return {.item = std::move(item), .checkout = checkout};
            }
            // Every pending slot failed to clone and was completed as failed: nothing to hand
            // out after all, so the caller is parked like one that found nothing pending.
        }
        static_cast<void>(parked_.push(std::move(wake))); // unbounded queue: push never fails
        return {.parked = true};
    }

    /***************************************************************************/
    /**
     * @brief Accepts a returned RESULT frame and writes it into its slot. The frame's (batch_id, slot)
     * is decoded from the correlation id in its processing outcome. A return whose batch is no
     * longer active (timed out / finished) takes the late-return path (bufferLateReturn_locked():
     * parked, or dropped and counted -- also when it cannot be applied, so that it does not end
     * the caller either); a return for a slot that is already DONE (a duplicate) or does not take
     * part in its batch is dropped and counted. A return for a slot that was put back to PENDING
     * in the meantime is accepted: the evaluation is as good as the one that would otherwise be
     * repeated. A return that cannot be applied to its slot (the library's seam throws) ends the
     * slot as failed. So only a failed allocation makes this throw.
     *
     * The frame is split at exactly the layer boundary: courtier applies the GProcessingOutcome (status,
     * errors, timings, routing) itself, and hands the library tag + payload (or the returned work item)
     * to the GWireProtocolT seam, which knows what an evaluation RESULT means. Courtier never inspects
     * the latter.
     *
     * @param frame The deserialized RESULT frame (ownership transferred)
     * @param checkout Which hand-out of its slot returns (GCheckoutResult::checkout), for the return
     *        time; none: not known, the first one counts
     */
    void checkin(
        // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved) -- consumed in place
        GCommandContainerT<processable_type> &&frame,
        std::optional<std::uint64_t> checkout = std::nullopt
    ) {
        item_ptr returned = frame.releaseItem();
        std::scoped_lock const lk(mtx_);
        // A result whose item was handed out by another server process (a client that outlived
        // its server and found this one) must not reach a slot: batch and slot numbers start
        // again in every process.
        if(not handedOutHere(frame)) {
            recordForeignReturn_locked();
            return;
        }
        const Gem::Courtier::CORRELATION_ID_TYPE id = frame.outcome().correlation_id;
        const auto it = batches_.find(decodeBatch(id));
        if(it == batches_.end()) {
            // Batch no longer active: a late arrival from a closed batch. Instead of dropping it
            // silently, park it in its submitter's store for that submitter's getLateReturns().
            // When nothing was retained for it (the submitter keeps no late returns, or it is a
            // duplicate) or it cannot be applied to its retained original, this still counts the
            // drop rather than losing it without trace.
            bufferLateReturn_locked(frame, std::move(returned));
            return;
        }
        BatchState &b = it->second;
        const std::size_t slot = decodeSlot(id);
        const auto ds = slotState(b, slot);
        if(not isOpen(ds)) {
            ++n_dropped_returns_; // out of range, not in the batch, or a duplicate of a done slot
            return;
        }
        if(b.gave_up[slot]) {
            // Given up after its copies, it comes back while its batch still waits: it counts
            b.gave_up[slot] = false;
            --b.given_up;
        }
        if(ds == DispatchState::PENDING) {
            // The slot was put back (a copy of an overdue item, a session put-back) and its first
            // holder returns after all. Take the result: the slot leaves the pending set and is not
            // served again.
            --b.pending;
            --total_pending_;
            setPendingCopy_locked(b, slot, false);
        }
        b.took[slot] = clock::now() - handedOutAt(b, slot, checkout);

        // Reconcile the return into the live slot object in place, keeping its heap address (the
        // slot aliases the submitter's own item). Rather than swapping the returned object in --
        // which would free the original and relocate the submitter's item -- we keep the original
        // and write only what came back into it. The original already holds the submitted data
        // and the retained state (omitted on the wire), and address stability is what lets a
        // concurrent per-item prefetch of the submitter hold a snapshot of the batch's addresses
        // across the submission.
        //
        // A result that cannot be written into its slot leaves the slot in an unknown state, so
        // the slot is not handed out again as it is. It is flagged as failed, and the submission
        // policy decides what happens to it, as it does for an evaluation that failed.
        try {
            b.items[slot]->applyProcessingOutcome(frame.outcome());
            Gem::Courtier::GWireProtocolT<processable_type>::applyReturn(
                *b.items[slot],
                frame.tag(),
                frame.libraryPayload(),
                returned.get()
            );
        }
        catch(...) {
            failSlot_locked(
                b,
                slot,
                frame.outcome(),
                "The returned result could not be applied to its slot: " +
                    Gem::Common::describeException(std::current_exception()),
                "checkin()"
            );
            return;
        }
        // The return time counts from the hand-out that returned: an original slower than the limit
        // is learned with its whole time, so that copying stops, and a copy with its own, without
        // the wait for the hanging original (which would triple the limit with every hang)
        if(b.items[slot]->is_processed()) {
            ++b.evaluated;
            auto &window = return_times_[b.policy.submitter];
            const bool had_estimate = window.estimates();
            window.add(b.took[slot]);
            if(not had_estimate && window.estimates()) {
                // The submitter's batches waited without a limit until now
                for(auto &[key, batch] : batches_) {
                    if(batch.policy.submitter == b.policy.submitter) {
                        batch.cv->notify_one();
                    }
                }
            }
        }
        completeSlot_locked(b, slot);
    }

    /***************************************************************************/
    /**
     * @brief Whether the item of a returned frame was handed out by this server process. The
     * lineage id of the checkout clone names the process; a frame from another process (a client
     * that outlived its server) carries an id whose batch and slot mean nothing here.
     * @param frame A returned frame
     * @return true if this process handed its item out
     */
    [[nodiscard]] static bool handedOutHere(const GCommandContainerT<processable_type> &frame) {
        return Gem::Courtier::Detail::fromThisProcess(frame.outcome().submission_uuid);
    }

    /***************************************************************************/
    /**
     * @brief Convenience overload for callers that already hold a processed work item rather than a
     * wire frame (the local consumers and the test harnesses): wraps it in the RESULT frame its own
     * outcome describes and checks that in.
     * @param p The processed work item (ownership transferred); null is ignored
     * @param checkout Which hand-out of its slot returns, if known
     */
    void checkin(item_ptr p, std::optional<std::uint64_t> checkout = std::nullopt) {
        if(not p) {
            return;
        }
        GCommandContainerT<processable_type> frame{Gem::Courtier::GFrameKind::RESULT};
        frame.setOutcome(p->processingOutcome());
        frame.setItem(std::move(p));
        checkin(std::move(frame), checkout);
    }

    /***************************************************************************/
    /**
     * @brief Returns a slot's still-in-flight item to PENDING so another client picks it up
     * immediately (the RAII put-back on a client disconnect), also when a copy of it is pending
     * already: nobody evaluates the item any more, so it waits for a client as one that is no copy.
     * The batch+slot are located via the passed correlation id. A no-op if the batch moved on, the
     * slot is done or pending already, or -- with @p checkout -- the slot has been checked out again
     * since that checkout (another holder has it now; see CheckoutLease).
     * @param id The (batch_id, slot) correlation id of the item to put back
     * @param checkout The checkout that is given back (GCheckoutResult::checkout); none: whichever
     *        holds the slot
     */
    void requeue(
        Gem::Courtier::CORRELATION_ID_TYPE id,
        std::optional<std::uint64_t> checkout = std::nullopt
    ) {
        bool requeued = false;
        {
            std::scoped_lock const lk(mtx_);
            const auto it = batches_.find(decodeBatch(id));
            requeued =
                it != batches_.end() && requeueSlot_locked(it->second, decodeSlot(id), checkout);
        }
        if(requeued) {
            announceWork_(1);
        }
    }

    /***************************************************************************/
    /**
     * @brief Ends a slot that is in flight as failed (ERROR_FLAGGED, @p what added to its error
     * descriptions; see failSlot_locked()), for an item that a session checked out and could not
     * send: its encoding threw. The submission policy then treats it as any failed evaluation. A
     * no-op if the batch has moved on, the slot is no longer in flight, or it has been checked out
     * again since @p checkout.
     * @param id The (batch_id, slot) correlation id of the item
     * @param checkout The checkout that failed (GCheckoutResult::checkout)
     * @param what Why it failed
     */
    void failInFlight(
        Gem::Courtier::CORRELATION_ID_TYPE id,
        std::uint64_t checkout,
        const std::string &what
    ) {
        std::scoped_lock const lk(mtx_);
        const auto it = batches_.find(decodeBatch(id));
        if(it == batches_.end()) {
            return;
        }
        BatchState &b = it->second;
        const std::size_t slot = decodeSlot(id);
        if(slotState(b, slot) != DispatchState::IN_FLIGHT || b.hand_outs[slot].size() != checkout) {
            return;
        }
        failSlot_locked(b, slot, b.items[slot]->processingOutcome(), what, "failInFlight()");
    }

    /***************************************************************************/
    /**
     * @brief Sets the keep-alive interval of the transport: no time limit is below twice it, so that
     * a lost client is always found by its connection first
     * @param keep_alive The interval (0: none)
     */
    void setKeepAlive(std::chrono::milliseconds keep_alive) {
        std::scoped_lock const lk(mtx_);
        keep_alive_ = keep_alive;
    }

    /***************************************************************************/
    /**
     * @brief Sets how many clients there can be over the life of the consumer; before the first
     * client @param most Their number, or std::nullopt: further ones can always come
     */
    void setClientLimit(std::optional<std::size_t> most) {
        std::scoped_lock const lk(mtx_);
        clients_to_end_ = most;
    }

    /**
     * @brief Notes that a client has ended for good. If it was the last there can be
     * (setClientLimit()) and a batch is open, the process is asked to stop (see the class comment).
     * Called without a lock.
     */
    void noteClientEnded() {
        {
            std::scoped_lock const lk(mtx_);
            if(not clients_to_end_ || *clients_to_end_ == 0) {
                return;
            }
            --*clients_to_end_;
            const bool open = std::ranges::any_of(batches_, [](const auto &entry) {
                return entry.second.done + entry.second.given_up < entry.second.target;
            });
            if(*clients_to_end_ > 0 || stop_.load() || not open) {
                return;
            }
        }
        stopWithoutClients_();
    }

    /***************************************************************************/
    /**
     * @brief Whether the server is being torn down (sessions use this to stop accepting work).
     * @return true once teardown has been requested
     */
    [[nodiscard]] bool stopped() const noexcept {
        return stop_.load();
    }

    /**
     * @brief Requests teardown -- subclasses call this from their stop path. Wakes every waiter
     * and every parked caller. The flag is set under the lock, so a caller either sees it or is
     * parked (or waiting) by the time the wake-up goes out.
     */
    void requestStop() noexcept {
        {
            std::scoped_lock const lk(mtx_);
            stop_.store(true);
            this->wakeWaits_locked();
        }
        announceWork_(parked_.size()); // everyone: nobody is parked once the flag is set
    }

    /***************************************************************************/
    /**
     * Registers @p items as a fresh batch (state lives on the items themselves, the vector is merely
     * borrowed), waits for them to return (or time out), and -- because checkin() writes results
     * straight into their slots -- simply deregisters and returns. A batch whose wait end is reached
     * already is not registered, so that no client gets an item of it. Items that never reached DONE are
     * left DO_PROCESS (outstanding) for the round loop. Safe to call concurrently from many
     * threads: each call owns a distinct batch_id; the shared client pool is served round-robin.
     *
     * @param items The round's work items, borrowed (not owned) for the duration of the call; results are written back into their slots in place
     * @param reports Receives, per slot, the time from hand-out to result, or for a slot left
     *        outstanding the time since its first hand-out and its copies
     */
    // NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity) -- registration, the wait and the end of one batch share its state under one lock
    void dispatch_(
        std::span<item_ptr> items,
        const Gem::Courtier::GSubmissionPolicy &policy,
        std::span<Gem::Courtier::GSlotReport> reports
    ) override {
        const std::size_t n = items.size();
        if(n == 0 || policy.wait_end.reached()) {
            return;
        }
        if(n > MAX_BATCH_SIZE) {
            // The slot index would not fit the correlation id: two slots would share an id and a
            // result could be written into the wrong item. Refuse instead.
            this->fatal_(
                "GNetworkedConsumerT::dispatch_(): a batch of " + std::to_string(n) +
                " items exceeds the maximum of " + std::to_string(MAX_BATCH_SIZE) +
                " items per batch. Submit the items in several smaller batches."
            );
            return;
        }

        const auto start = clock::now();
        typename std::map<batch_key_t, BatchState>::iterator my_it;
        std::size_t n_announced = 0; // how many items this call has made pending
        bool no_client_left = false; // nobody is left to evaluate them
        {
            std::scoped_lock const lk(mtx_);
            const batch_key_t key = (next_batch_id_++ & BATCH_MASK);
            BatchState b;
            b.items = items;
            b.policy = policy;
            b.cursor = 0;
            b.hand_outs.resize(n); // indexed by slot (the span index)
            b.took.assign(n, clock::duration::zero());
            b.copies.assign(n, 0);
            b.overdue_logged.assign(n, false);
            b.gave_up.assign(n, false);
            b.pending_copy.assign(n, false);
            b.copy_free_at.assign(n, std::nullopt);
            b.started = start;
            b.last_out = start;
            b.next_wait_line = start;
            b.cv = std::make_unique<std::condition_variable>();
            // Select exactly the DO_PROCESS slots of the span for this batch: tag each with its
            // (batch_id, slot) correlation token (slot == span index) and mark it PENDING. Slots in any
            // other state -- already resolved, or null -- are set to DispatchState NONE and are
            // ignored by checkout()/checkin()/overdueSweep_locked(), so the span may carry non-participating
            // slots without affecting routing or the write-back position. The reset matters: an
            // item keeps the state an earlier round left on it (IN_FLIGHT for a slot that timed
            // out), and a stale IN_FLIGHT would be taken for one of this batch's hand-outs.
            std::size_t n_sel = 0;
            for(auto &&[k, item] : Gem::Common::enumerate(items)) {
                if(not item) {
                    continue;
                }
                if(item->processingStatus() == Gem::Courtier::ProcessingStatus::DO_PROCESS) {
                    item->setCorrelationId(encodeId(key, static_cast<std::size_t>(k)));
                    item->setDispatchState(Gem::Courtier::DispatchState::PENDING);
                    ++n_sel;
                }
                else {
                    item->setDispatchState(Gem::Courtier::DispatchState::NONE);
                }
            }
            b.target = n_sel;
            b.pending = n_sel;
            return_times_[policy.submitter].noteBatch(n_sel);
            my_it = batches_.emplace(key, std::move(b)).first;
            total_pending_ += n_sel;
            n_announced = n_sel;
            no_client_left = clients_to_end_ == std::size_t{0} && not stop_.load();
        }
        announceWork_(n_announced);
        if(no_client_left) {
            stopWithoutClients_(); // the wait below ends at once
        }

        // Wait until every slot of this batch is DONE, the consumer stops, the producer's wait end is
        // reached, or a batch that may close early closes (see the class comment). Without an
        // estimate of the return times there is no limit; with one it sleeps until the next limit or
        // log line is due, and at most WaitEnd::POLL_INTERVAL.
        const Gem::Common::GWaitEndSampler wait_end(policy.wait_end);
        {
            std::unique_lock<std::mutex> lk(mtx_);
            BatchState &b =
                my_it->second; // stable across waits: std::map refs survive other ins/erase
            // The batch leaves the active ones however this block is left: its borrowed span is
            // about to leave dispatch_'s scope, and a later check-in must not write through it.
            // Its still-PENDING slots leave the global counts with it. Runs with mtx_ held.
            const Gem::Common::GScopeExitT deregister([this, &b, my_it] {
                total_pending_ -= b.pending;
                total_pending_copies_ -= b.pending_copies;
                batches_.erase(my_it);
            });
            while(true) {
                lk.unlock();
                const bool wait_ended =
                    wait_end.reached(); // a file status call: not under the lock
                lk.lock();
                // A stop request asked for meanwhile is seen here, or its wake-up (stop_wake_)
                // comes after this thread waits: the request is marked before the wake-up runs
                if(b.done + b.given_up == b.target || stop_.load() || wait_ended ||
                   Gem::Common::stopRequested()) {
                    break; // the open slots of a batch whose wait has ended are outstanding
                }
                const auto now = clock::now();
                std::optional<clock::time_point> wake_at;
                std::optional<WaitCounts> counted;
                const auto limit = overdueLimit_locked(b.policy);
                if(limit) {
                    // Only a batch that may close early asks when its open items are all overdue
                    const auto all_overdue_at = b.policy.min_evaluated_share < 1.
                                                  ? allOpenOverdueAt_locked(b, *limit)
                                                  : std::nullopt;
                    if(closes_locked(b, now, all_overdue_at)) {
                        if(b.policy.overdue_after) {
                            // Every open item is overdue: a stated time gives them all up
                            n_given_up_ += b.target - b.done - b.given_up;
                            b.gave_up.assign(b.items.size(), true);
                        }
                        break;
                    }
                    const SweepResult sweep = overdueSweep_locked(b, now, *limit, all_overdue_at);
                    if(b.done + b.given_up == b.target) {
                        break; // the last open items were given up
                    }
                    if(sweep.n_copies > 0) {
                        // Copies were made pending: tell the callers, without the lock. Every
                        // parked caller is woken, not one per copy: the session that holds an
                        // item may not take its copy, and a wake-up spent on it would leave the
                        // copy waiting with another caller asleep (copies are rare). The batch's
                        // last check-in may arrive in that window, and its notification would find
                        // nobody waiting -- so look at the batch again instead of going to sleep.
                        lk.unlock();
                        announceWork_(std::max(sweep.n_copies, parked_.size()));
                        lk.lock();
                        continue;
                    }
                    wake_at = sweep.next_due;
                    counted = sweep.counts;
                }
                if(const auto line_due = waitLine_locked(b, now, limit, counted)) {
                    wake_at = wake_at ? std::min(*wake_at, *line_due) : *line_due;
                }
                // A file cannot wake the wait: it looks at intervals, and at the producer's deadline
                // (a stop request of the process wakes it: stop_wake_)
                auto look_at = now + Gem::Common::WaitEnd::POLL_INTERVAL;
                if(const auto &deadline = b.policy.wait_end.deadline) {
                    look_at = std::min(look_at, *deadline);
                }
                b.cv->wait_until(lk, wake_at ? std::min(*wake_at, look_at) : look_at);
            }
            // Slots are already updated in place by checkin(); slots never reached DONE keep their
            // original DO_PROCESS item (outstanding) for the round loop.
            //
            // Before the batch is deregistered, retain a CLONE of each un-returned (outstanding) original, keyed by
            // its correlation id, in the store of the batch's submitter, so a slow-but-alive worker's
            // later return still has something to be applied to, and can be taken by that submitter
            // via getLateReturns() instead of dropped. Only when the submitter's policy keeps late
            // returns; bounded by the store's cap (late_return_capacity_factor times the largest
            // batch of the submitter), which drops the oldest entry first. They do not age: a slow
            // evaluation is as good when it comes, and the submitter's run ending forgets them.
            LateStore *late = nullptr;
            if(b.policy.keep_late_returns) {
                late = &late_stores_[b.policy.submitter];
                late->cap = std::max(
                    late->cap,
                    static_cast<std::size_t>(
                        std::ceil(late_return_capacity_factor_ * static_cast<double>(b.target))
                    )
                );
                late->store.configure(late->cap, NO_AGE_LIMIT);
            }
            if(late != nullptr && late->store.buffering()) {
                for(std::size_t k = 0; k < b.items.size(); ++k) {
                    // Retain only this batch's still-unreturned slots (PENDING/IN_FLIGHT: outstanding):
                    // a DONE slot already returned, and a NONE slot never participated in this batch.
                    if(isOpen(slotState(b, k))) {
                        this->retainOriginal_locked(*late, b.items[k]);
                    }
                }
            }
            const auto end = clock::now();
            for(std::size_t k = 0; k < b.items.size(); ++k) {
                const auto ds = slotState(b, k);
                if(ds == DispatchState::DONE) {
                    reports[k].duration = b.took[k];
                    if(b.hand_outs[k].size() > 1) {
                        // Another hand-out of the item may still return: a duplicate, not a loss
                        rememberDuplicate_locked(b.items[k]->correlationId());
                    }
                }
                else if(isOpen(ds)) {
                    if(not b.hand_outs[k].empty()) {
                        reports[k].outstanding_for = end - b.hand_outs[k].front();
                    }
                    reports[k].copies = b.copies[k];
                    reports[k].given_up = b.gave_up[k];
                    if(late != nullptr && b.hand_outs[k].size() > 1) {
                        // Two hand-outs are out: the first late return takes the retained
                        // original, the second is a duplicate, not a loss
                        rememberDuplicate_locked(b.items[k]->correlationId());
                    }
                }
            }
            if(b.done == b.target) {
                // Complete: its return times are those of a whole batch, not its fastest -- if
                // enough of it was evaluated (errors give no return time)
                if(const auto it = return_times_.find(b.policy.submitter);
                   it != return_times_.end()) {
                    it->second.noteBatchCompleted(b.evaluated);
                }
            }
            // A batch of the submitter retires: the store's epoch advances, which bounds its
            // retained originals by the cap, the oldest first (nothing ages out: there is no age
            // limit). Parked entries evicted here are genuine drops -> record them.
            if(late != nullptr) {
                recordLateDrop_locked(late->store.advanceEpochAndEvict());
            }
        }
    }

    /// An evaluation out this many times as long as the longest finished one probably hangs
    static constexpr double HANG_FACTOR = 10.;

    /**
     * @brief The warning that evaluations may hang, for a user who knows neither how long an
     * evaluation takes nor that a limit can be set
     * @param n_running How many evaluations run @param n_items The items of the batch
     * @param longest_running How long the longest of them runs
     * @param longest_finished How long the finished ones took at most
     * @return The text
     */
    [[nodiscard]] static std::string describeProbableHang_(
        std::size_t n_running,
        std::size_t n_items,
        std::chrono::duration<double> longest_running,
        std::chrono::duration<double> longest_finished
    ) {
        return std::format(
            "{} of {} evaluations are still running, for up to {:.3g} s; the finished ones took at "
            "most {:.3g} s. They may hang.\n"
            "The run goes on waiting, since it cannot tell a hanging evaluation from a long one. "
            "To "
            "give such\nevaluations up after a fixed time, set overdue_after in the block "
            "\"submission\" of the algorithm's\nconfiguration file.",
            n_running,
            n_items,
            longest_running.count(),
            longest_finished.count()
        );
    }

    /**
     * @brief The warning that items wait while every connected client holds an overdue item
     * @param n_waiting How many items wait for a client @param n_items The items of the batch
     * @param n_clients The connected clients @param idle Since when no client has taken an item
     * @return The text
     */
    [[nodiscard]] static std::string describeClientsOverdue_(
        std::size_t n_waiting,
        std::size_t n_items,
        std::size_t n_clients,
        std::chrono::duration<double> idle
    ) {
        return std::format(
            "{} of {} items of a batch wait for a client, but each of the {} connected client(s) "
            "holds an\nitem that is overdue; none has taken an item of the batch for {:.3g} s. "
            "Their evaluations\nprobably hang, and a client takes no other item before its "
            "evaluation ends.\n"
            "The run goes on waiting: overdue_after does not give up an item that no client has "
            "taken.\nMore clients help now, or a stop request (SIGUSR1), which ends the run with "
            "what it has. For the\nnext run give the evaluation a limit of its own, an external "
            "program an evaluation_time_limit.",
            n_waiting,
            n_items,
            n_clients,
            idle.count()
        );
    }

private:
    /***************************************************************************/
    // The work item's correlation id (a uint64) carries the wire correlation token: the high 40
    // bits hold the batch_id (which submitter's batch), the low 24 the slot index within it. The
    // batch_id is drawn from a single monotonic process-wide counter (next_batch_id_) on the shared
    // consumer, so two concurrent submitters never collide; at 40 bits it does not wrap in any
    // realistic run (2^40 dispatch rounds -- more than thirty years at a thousand rounds per
    // second), which is what makes late-return routing safe -- a stale return can never alias a
    // freshly minted batch. The slot field bounds a single batch to 2^24 items; dispatch_() refuses
    // a larger span (see maxBatchSize()).
    using batch_key_t = Gem::Courtier::CORRELATION_ID_TYPE;
    static constexpr Gem::Courtier::CORRELATION_ID_TYPE SLOT_BITS = 24;
    static constexpr Gem::Courtier::CORRELATION_ID_TYPE SLOT_MASK = (1ull << SLOT_BITS) - 1ull;
    static constexpr Gem::Courtier::CORRELATION_ID_TYPE BATCH_MASK = (1ull << 40) - 1ull;
    static constexpr std::size_t MAX_BATCH_SIZE = std::size_t{1} << SLOT_BITS;
    /// The longest time limit (cappedLimit()): a longer one means "never" and counts as this
    static constexpr std::chrono::years LONGEST_LIMIT{1};
    /// The age at which a late return or a retained original is evicted: none, its store's cap bounds it
    static constexpr std::uint64_t NO_AGE_LIMIT = std::numeric_limits<std::uint64_t>::max();

    /**
     * @brief Packs a batch_id and slot into the on-wire correlation id (batch in the high 40 bits,
     * slot in the low 24).
     * @param batch The batch id (masked to 40 bits)
     * @param slot The slot index within the batch (masked to 24 bits)
     * @return The combined (batch_id, slot) correlation id
     */
    static Gem::Courtier::CORRELATION_ID_TYPE encodeId(batch_key_t batch, std::size_t slot) {
        return ((batch & BATCH_MASK) << SLOT_BITS) |
               (static_cast<Gem::Courtier::CORRELATION_ID_TYPE>(slot) & SLOT_MASK);
    }
    /**
     * @brief Extracts the batch id from a correlation id.
     * @param id The (batch_id, slot) correlation id
     * @return The batch id (high 40 bits)
     */
    static batch_key_t decodeBatch(Gem::Courtier::CORRELATION_ID_TYPE id) {
        return (id >> SLOT_BITS) & BATCH_MASK;
    }
    /**
     * @brief Extracts the slot index from a correlation id.
     * @param id The (batch_id, slot) correlation id
     * @return The slot index (low 24 bits)
     */
    static std::size_t decodeSlot(Gem::Courtier::CORRELATION_ID_TYPE id) {
        return static_cast<std::size_t>(id & SLOT_MASK);
    }

    /***************************************************************************/
    /**
     * @brief Parks a late arrival (a return for a batch that already finished/timed out) instead of
     * dropping it silently -- but only when an original was retained for its correlation id, i.e.
     * its slot had not returned when its batch ended and its submitter keeps late returns. Without
     * one (a duplicate of a slot completed in time, an original evicted from a full store, or a
     * submitter that keeps none) the drop is merely counted. A late return that cannot be applied to its retained original
     * (applyProcessingOutcome(), GWireProtocolT::applyReturn() or graftRetainedStateFrom() throws:
     * a payload that does not fit, a user type's own code) is dropped and counted as well, with a
     * warning that names its id and what was thrown; like a return arriving in time that cannot be
     * applied, it must not end the caller. A parked item is later taken by its submitter via
     * getLateReturns(). Caller holds mtx_.
     * @param frame The late-arriving RESULT frame (its outcome routes it; its payload is applied)
     * @param p The work item the frame carried, or null for a payload-only return
     */
    void bufferLateReturn_locked(const GCommandContainerT<processable_type> &frame, item_ptr p) {
        const Gem::Courtier::CORRELATION_ID_TYPE id = frame.outcome().correlation_id;
        // Without a retained original there is nothing to apply the return to: a payload-only
        // return names a work item it does not carry, and a return that carries its item belongs
        // to a slot that was completed in time (or whose original has outlived the buffer) -- the
        // frame is a duplicate, and parking it would hand the submitter a result it already has.
        // The original is in the store of the submitter whose batch it belonged to
        LateStore *late = nullptr;
        std::optional<item_ptr> orig;
        for(auto &[submitter, store] : late_stores_) {
            orig = store.store.takeRetained(id);
            if(orig) {
                late = &store;
                break;
            }
        }
        if(not orig || late == nullptr) {
            if(expected_duplicates_.contains(id) || frame.resent()) {
                // Another hand-out of its item returned in time (the item stays remembered, as
                // more than one copy of it may still come), or a client sent the result once more
                // on a new connection: its first sending was read
                ++n_late_duplicates_;
                return;
            }
            recordLateDrop_locked(1);
            return;
        }
        try {
            if(not p) {
                // A payload-ONLY return: its batch was deregistered, so checkin()'s usual slot is
                // gone, but dispatch_ retained a CLONE of the un-returned original (keyed by
                // correlation id) for exactly this case. Apply the return to that clone and park it.
                p = std::move(*orig);
                p->applyProcessingOutcome(frame.outcome());
                Gem::Courtier::GWireProtocolT<processable_type>::applyReturn(
                    *p,
                    frame.tag(),
                    frame.libraryPayload(),
                    nullptr
                );
            }
            else {
                // A late return that carries its own work item is complete except for the
                // retained state the wire strips; graft that back from the retained original.
                p->graftRetainedStateFrom(**orig);
            }
        }
        catch(...) {
            GEM_LOGGER << "The late result with the id " << id << '\n'
                       << "could not be applied to its retained original and is dropped: "
                       << Gem::Common::describeException(std::current_exception()) << '\n'
                       << GEM_WARNING;
            recordLateDrop_locked(1);
            return;
        }
        // Park it for its submitter; an eviction from a full store the park triggers is a drop. A
        // submitter may wait for it (awaitLateReturns())
        recordLateDrop_locked(late->store.park(std::move(p)));
        late_returns_cv_.notify_all();
    }

    /**
     * @brief Takes the late returns kept for @p submitter out of its store, each without the demand
     * of its submission (setContentMayChange()). Caller holds mtx_.
     * @param submitter The submitter
     * @return Its late returns, in the order they arrived
     */
    std::vector<item_ptr>
    takeLateReturns_locked(const Gem::Courtier::SUBMISSION_UUID_TYPE &submitter) {
        const auto it = late_stores_.find(submitter);
        if(it == late_stores_.end()) {
            return {};
        }
        std::vector<item_ptr> late = it->second.store.drainParked();
        for(const item_ptr &item : late) {
            setContentMayChange(*item, true);
        }
        return late;
    }

    /**
     * @brief Remembers the correlation id of an item that went out more than once and returned in
     * time, so that a later return of another hand-out counts as a duplicate, not as a lost late
     * return. The memory is bounded (EXPECTED_DUPLICATES_KEPT, the oldest goes first). Caller
     * holds mtx_.
     * @param id The correlation id
     */
    void rememberDuplicate_locked(Gem::Courtier::CORRELATION_ID_TYPE id) {
        if(expected_duplicates_.insert(id).second) {
            expected_duplicates_order_.push_back(id);
        }
        while(expected_duplicates_order_.size() > EXPECTED_DUPLICATES_KEPT) {
            expected_duplicates_.erase(expected_duplicates_order_.front());
            expected_duplicates_order_.pop_front();
        }
    }

    /**
     * @brief Records that @p n late returns were dropped (a submitter that keeps none, no retained
     * original, a return that could not be applied to it, or an eviction from a full store) and
     * warns once so the loss is observable without log spam.
     * Caller holds mtx_.
     * @param n The number of late returns just dropped, added to the running total
     */
    void recordLateDrop_locked(std::uint64_t n) {
        if(n == 0) {
            return; // nothing dropped (e.g. an eviction sweep that freed nothing) -> no count, no warning
        }
        late_dropped_count_ += n;
        if(not late_drop_warned_) {
            late_drop_warned_ = true;
            GEM_LOGGER << "A result that came after its batch had closed was lost: its submitter"
                       << '\n'
                       << "keeps no late returns (keep_late_returns), its run has ended, or its"
                       << '\n'
                       << "store of late returns was full (late_return_capacity_factor). The"
                       << '\n'
                       << "running total is available via lateReturnDroppedCount(); duplicates"
                       << '\n'
                       << "of results that came in time are counted apart." << '\n'
                       << GEM_WARNING;
        }
    }

    /**
     * @brief Records that a return was dropped because its work item was handed out by another
     * server process, and warns once. Caller holds mtx_.
     */
    void recordForeignReturn_locked() {
        ++n_foreign_returns_;
        if(not foreign_return_warned_) {
            foreign_return_warned_ = true;
            GEM_LOGGER << "A result arrived whose work item was" << '\n'
                       << "handed out by another server process; it is dropped. This happens"
                       << '\n'
                       << "when a client outlives its server and connects to a new one. The" << '\n'
                       << "total is available via foreignReturnCount()." << '\n'
                       << GEM_WARNING;
        }
    }

    /***************************************************************************/
    /**
     * @brief Per-batch scheduling state. `items` is a borrowed pointer to the caller's round vector
     * (valid only while that call's dispatch_ blocks); everything else is this batch's bookkeeping.
     */
    struct BatchState {
        std::span<item_ptr> items; ///< Borrowed batch span (not owned); empty by default
        std::size_t target = 0;    ///< Number of slots in this batch
        std::size_t done = 0;      ///< Slots that have reached DONE
        std::size_t evaluated = 0; ///< Slots that came back evaluated (not with an error)
        std::size_t given_up = 0;  ///< Slots given up after their copies, still out
        std::size_t pending = 0;   ///< Slots currently PENDING (awaiting a client)
        std::size_t cursor = 0;    ///< Next slot index to consider in checkout
        Gem::Courtier::GSubmissionPolicy policy; ///< The submitter's policy
        /**
         * Per-slot: when it was handed out, one time per checkout. The checkouts of a slot are
         * numbered from 1, so the size is the number of its current checkout
         */
        std::vector<std::vector<clock::time_point>> hand_outs;
        std::vector<clock::duration> took;  ///< Per-slot time from the hand-out that returned
        std::vector<std::size_t> copies;    ///< Per-slot: the copies of it that went out
        std::vector<bool> overdue_logged;   ///< Per-slot: whether its overdue line was written
        std::vector<bool> gave_up;          ///< Per-slot: whether it was given up
        std::vector<bool> pending_copy;     ///< Per-slot: pending as a copy, its original still out
        std::size_t pending_copies = 0;     ///< The slots pending as copies
        std::deque<std::size_t> copy_queue; ///< The slots pending as copies, oldest first
        /**
         * Per-slot: since when its pending copy could have gone to another client -- no item that
         * had not left yet was pending, as those go first (not set: not yet)
         */
        std::vector<std::optional<clock::time_point>> copy_free_at;
        clock::time_point started;        ///< When the batch was registered
        clock::time_point last_out;       ///< Its latest hand-out (its registration before one)
        clock::time_point next_wait_line; ///< When the next line about the wait may be written
        bool hang_warned = false; ///< Whether the warning of evaluations that may hang was written
        /// Whether the warning that every client holds an overdue item was written
        bool clients_warned = false;
        /// The intervals between the lines about the wait (not set: no line yet)
        std::optional<Gem::Common::Concurrency::GBackoff> wait_lines;
        /**
         * Signalled when the batch is done or may close, at the submitter's first estimate, and at
         * the stop; its own dispatch_ waits on it. Held by pointer, so that the state can be moved
         * into the map of batches
         */
        std::unique_ptr<std::condition_variable> cv;
    };

    /**
     * @brief The dispatch state of slot @p slot of batch @p b. Caller holds mtx_.
     * @param b The batch @param slot The slot
     * @return Its item's state; NONE for a slot out of range or without an item
     */
    [[nodiscard]] static DispatchState slotState(const BatchState &b, std::size_t slot) {
        return slot < b.items.size() && b.items[slot] ? b.items[slot]->dispatchState()
                                                      : DispatchState::NONE;
    }

    /** @brief Whether a batch still waits for a slot in this state. @param state The state */
    [[nodiscard]] static constexpr bool isOpen(DispatchState state) {
        return state == DispatchState::PENDING || state == DispatchState::IN_FLIGHT;
    }

    /**
     * @brief When the hand-out of a slot that returns now went out. Caller holds mtx_.
     * @param b The batch @param slot The slot
     * @param checkout The number of the hand-out; none: not known, the first one counts
     * @return The time; the batch's start for a slot that never went out
     */
    [[nodiscard]] static clock::time_point
    handedOutAt(const BatchState &b, std::size_t slot, std::optional<std::uint64_t> checkout) {
        const auto &times = b.hand_outs[slot];
        if(times.empty()) {
            return b.started;
        }
        const std::uint64_t number = checkout.value_or(1);
        return number >= 1 && number <= times.size() ? times[number - 1] : times.front();
    }

    /** @brief What a pass over the slots of a batch counted, for its wait line */
    struct WaitCounts {
        std::size_t open = 0;    ///< Slots pending or in flight
        std::size_t waiting = 0; ///< Of them, those that wait for a client (no pending copy)
        std::size_t overdue = 0; ///< In flight longer than the limit
        std::size_t used_up = 0; ///< Of them, those whose copies are used up
        std::chrono::duration<double> longest_out{0}; ///< The longest time an open item is out
    };

    /** @brief What overdueSweep_locked() did and found */
    struct SweepResult {
        std::size_t n_copies = 0; ///< Copies made pending (the caller announces that much work)
        std::optional<clock::time_point> next_due; ///< When the next limit is due (none: none)
        WaitCounts counts;                         ///< The batch's slots, after the sweep
    };

    /***************************************************************************/
    /**
     * @brief Serves the next PENDING slot, round-robin across active batches for fairness (so no
     * single submitter starves the others). Items that have not left yet (and items put back by a
     * session that ended) go first; a copy of an overdue item goes out only when none of them is
     * pending, and never to the session that holds the item already (@p holder). Caller holds mtx_.
     *
     * The slot's item is cloned before anything about the slot changes. A slot whose clone throws
     * cannot be shipped; it is completed as failed (see failSlot_locked()) and the scan goes on
     * with the next slot, so the exception neither leaves the slot in flight with nobody holding
     * it nor reaches the session that asked for work.
     * @param checkout Receives which checkout of its slot this is, if not null
     * @param holder The lease of the session that asks, if it has one: it gets no copy of an item it
     *        holds
     * @return A clone of the next pending item to ship, or nullptr if no slot is pending
     */
    item_ptr
    checkout_locked(std::uint64_t *checkout = nullptr, const CheckoutLease *holder = nullptr) {
        if(total_pending_ == 0 || batches_.empty()) {
            ++n_empty_checkouts_;
            return nullptr;
        }
        if(auto fresh = checkoutFresh_locked(checkout)) {
            return fresh;
        }
        if(auto copy = checkoutCopy_locked(checkout, holder)) {
            return copy;
        }
        ++n_empty_checkouts_;
        return nullptr;
    }

    /**
     * @brief Serves the next PENDING slot that is no copy (see checkout_locked()), round-robin
     * across the batches. Caller holds mtx_.
     * @param checkout Receives which checkout of its slot this is, if not null
     * @return A clone of the item, or nullptr if none is pending
     */
    item_ptr checkoutFresh_locked(std::uint64_t *checkout) {
        // Start just past the last-served batch and walk the (ordered) map once, wrapping around.
        auto it = batches_.upper_bound(last_served_batch_);
        for(std::size_t scanned = 0; scanned < batches_.size(); ++scanned) {
            if(it == batches_.end()) {
                it = batches_.begin();
            }
            BatchState &b = it->second;
            while(true) {
                // Skip non-participating slots (null entries, anything not PENDING: the span may
                // carry null / already-resolved slots) and pending copies, which go out last
                while(b.cursor < b.items.size() && (not b.items[b.cursor] ||
                                                    b.items[b.cursor]->dispatchState() !=
                                                        Gem::Courtier::DispatchState::PENDING ||
                                                    b.pending_copy[b.cursor])) {
                    ++b.cursor;
                }
                if(b.cursor >= b.items.size()) {
                    break; // nothing fresh pending in this batch
                }
                const std::size_t k = b.cursor++;
                if(auto clone = handOut_locked(b, k, checkout)) {
                    last_served_batch_ = it->first;
                    return clone;
                }
            }
            ++it;
        }
        return nullptr;
    }

    /**
     * @brief Serves a pending copy of an overdue item, the oldest first, round-robin across the
     * batches, but none to the session that holds the item (@p holder). Caller holds mtx_.
     * @param checkout Receives which checkout of its slot this is, if not null
     * @param holder The lease of the session that asks, or null
     * @return A clone of the item, or nullptr if no copy may go to this session
     */
    item_ptr checkoutCopy_locked(std::uint64_t *checkout, const CheckoutLease *holder) {
        auto it = batches_.upper_bound(last_served_batch_);
        for(std::size_t scanned = 0; scanned < batches_.size(); ++scanned) {
            if(it == batches_.end()) {
                it = batches_.begin();
            }
            BatchState &b = it->second;
            for(auto q = b.copy_queue.begin(); q != b.copy_queue.end();) {
                const std::size_t k = *q;
                if(not b.pending_copy[k] ||
                   b.items[k]->dispatchState() != Gem::Courtier::DispatchState::PENDING) {
                    q = b.copy_queue.erase(q); // its original came back meanwhile
                    continue;
                }
                if(holder != nullptr && holder->in_flight.contains(b.items[k]->correlationId())) {
                    ++q; // this session holds the original: a copy there would be no copy
                    continue;
                }
                b.copy_queue.erase(q);
                if(auto clone = handOut_locked(b, k, checkout)) {
                    last_served_batch_ = it->first;
                    return clone;
                }
                q = b.copy_queue.begin(); // the clone failed and the slot is done: look again
            }
            ++it;
        }
        return nullptr;
    }

    /**
     * @brief Hands slot @p k of batch @p b out: a clone of its item, the slot IN_FLIGHT. A slot
     * whose clone throws is completed as failed instead. Caller holds mtx_.
     * @param b The batch @param k The slot, PENDING
     * @param checkout Receives which checkout of its slot this is, if not null
     * @return The clone, or nullptr if it could not be made
     */
    item_ptr handOut_locked(BatchState &b, std::size_t k, std::uint64_t *checkout) {
        // Hand the session a clone to serialize and ship; the owning copy stays in the slot,
        // marked IN_FLIGHT. Its correlation id rides the clone, so checkin() finds the slot again.
        // A clone that throws fails the slot (failSlot_locked()), which is taken out of the
        // pending counts first.
        item_ptr clone;
        --b.pending;
        --total_pending_;
        setPendingCopy_locked(b, k, false);
        try {
            clone = this->clone_item_(b.items[k]);
            if(clone) {
                // A clone function of the user may build a fresh item, which knows no demand
                setContentMayChange(*clone, contentMayChange(*b.items[k]));
            }
        }
        catch(...) {
            failSlot_locked(
                b,
                k,
                b.items[k]->processingOutcome(),
                "The work item could not be cloned for dispatch: " +
                    Gem::Common::describeException(std::current_exception()),
                "checkout()"
            );
            return nullptr;
        }
        b.items[k]->setDispatchState(Gem::Courtier::DispatchState::IN_FLIGHT);
        b.last_out = clock::now();
        b.hand_outs[k].push_back(b.last_out);
        if(checkout != nullptr) {
            *checkout = b.hand_outs[k].size();
        }
        return clone;
    }

    /***************************************************************************/
    /**
     * @brief Marks slot @p slot of batch @p b DONE and counts it; wakes the waiting dispatch_
     * calls when that completes the batch. Caller holds mtx_.
     * @param b The batch owning the slot
     * @param slot The slot index that has been resolved
     */
    void completeSlot_locked(BatchState &b, std::size_t slot) {
        b.items[slot]->setDispatchState(Gem::Courtier::DispatchState::DONE);
        ++b.done;
        // The waiting dispatch_ calls re-check their batches: when one is complete (every slot done
        // or given up), or may close early now that its share is evaluated (before, a result
        // changes nothing for it)
        if(b.done + b.given_up == b.target ||
           (b.policy.min_evaluated_share < 1. &&
            (b.evaluated >= neededReturns(b) || shareOutOfReach(b)))) {
            b.cv->notify_one();
        }
    }

    /***************************************************************************/
    /**
     * @brief Ends slot @p slot of batch @p b as failed: the item gets @p outcome with status
     * ERROR_FLAGGED and @p what appended to its error descriptions, a warning is logged, and the
     * slot is completed (completeSlot_locked()). The submission policy then treats the item like
     * any evaluation that failed. Used where the item cannot go on: a return that cannot be
     * applied (checkin()), an item that cannot be cloned for dispatch (checkout) and one that a
     * session cannot encode (failInFlight()). The caller
     * holds mtx_ and has already taken the slot out of the pending counts if it was PENDING.
     * @param b The batch owning the slot
     * @param slot The slot index to fail
     * @param outcome The lifecycle record to write onto the item (status and text are added here)
     * @param what Why the item failed
     * @param where The function that failed it (for the log)
     */
    void failSlot_locked(
        BatchState &b,
        std::size_t slot,
        Gem::Courtier::GProcessingOutcome outcome,
        const std::string &what,
        const char *where
    ) {
        outcome.status = Gem::Courtier::ProcessingStatus::ERROR_FLAGGED;
        outcome.error_descriptions += what;
        b.items[slot]->applyProcessingOutcome(outcome);
        GEM_LOGGER << "In GNetworkedConsumerT::" << where << ": " << what << '\n'
                   << "The work item is flagged as failed." << '\n'
                   << GEM_WARNING;
        completeSlot_locked(b, slot);
    }

    /***************************************************************************/
    /**
     * @brief Marks slot @p k of batch @p b as pending as a copy, or no longer, and keeps the counts
     * of pending copies (of the batch and of all batches) with it. A copy that becomes pending has
     * not been free for another client yet. Caller holds mtx_.
     * @param b The batch @param k The slot @param pending Whether it is pending as a copy now
     */
    void setPendingCopy_locked(BatchState &b, std::size_t k, bool pending) {
        if(b.pending_copy[k] == pending) {
            return;
        }
        b.pending_copy[k] = pending;
        if(pending) {
            ++b.pending_copies;
            ++total_pending_copies_;
            b.copy_free_at[k].reset();
        }
        else {
            --b.pending_copies;
            --total_pending_copies_;
        }
    }

    /***************************************************************************/
    /**
     * @brief Flips a slot IN_FLIGHT -> PENDING (a put-back) within batch @p b and rewinds its cursor
     * so checkout re-finds it. A put-back of the current checkout whose slot is pending as a copy
     * makes the copy a plain pending item: its original is out no more, so it is neither withdrawn
     * nor counted as a copy. Caller holds mtx_.
     * @param b The batch owning the slot
     * @param slot The slot index to flip back to PENDING
     * @param checkout If set, the slot is flipped only while this is its current checkout
     * @param as_copy Whether the slot goes out once more as a copy of an overdue item (counted
     *        as a copy, not as a put-back); its holder keeps evaluating it
     * @return true if the slot was flipped; false if it was out of range, neither IN_FLIGHT nor
     *         pending as a copy, or checked out again since @p checkout
     */
    bool requeueSlot_locked(
        BatchState &b,
        std::size_t slot,
        std::optional<std::uint64_t> checkout = std::nullopt,
        bool as_copy = false
    ) {
        if(slot >= b.items.size() || not b.items[slot] ||
           (b.items[slot]->dispatchState() != Gem::Courtier::DispatchState::IN_FLIGHT &&
            not b.pending_copy[slot]) ||
           (checkout && *checkout != b.hand_outs[slot].size())) {
            return false;
        }
        if(b.pending_copy[slot]) {
            setPendingCopy_locked(b, slot, false);
            --b.copies[slot]; // it never went out
            --n_copies_;
        }
        else {
            b.items[slot]->setDispatchState(Gem::Courtier::DispatchState::PENDING);
            ++b.pending;
            ++total_pending_;
        }
        if(as_copy) {
            // Served after the items that have not left yet (checkout_locked())
            setPendingCopy_locked(b, slot, true);
            b.copy_queue.push_back(slot);
            return true;
        }
        ++n_requeued_;
        if(slot < b.cursor) {
            b.cursor = slot;
        }
        return true;
    }

    /***************************************************************************/
    /**
     * @brief The policy of the rounds after the first of a batch that may close early (see the base):
     * an item is given up after the time the user stated, or else after overdue_factor times the
     * basis of whatever return times of the submitter there are, also fewer than the limit of a first
     * round demands (GReturnTimesWindow::estimates()): when most of a first batch reported errors
     * there is no estimate, and the round could wait for ever.
     * @param policy The submitter's policy
     * @return It with the limit as overdue_after; nothing before the submitter's first return time
     */
    [[nodiscard]] std::optional<Gem::Courtier::GSubmissionPolicy>
    laterRoundPolicy_(const Gem::Courtier::GSubmissionPolicy &policy) const override {
        if(policy.overdue_after) {
            return policy;
        }
        std::scoped_lock const lk(mtx_);
        const auto it = return_times_.find(policy.submitter);
        const auto figures = it == return_times_.end() ? std::nullopt : it->second.figures();
        if(not figures) {
            return std::nullopt;
        }
        auto limited = policy;
        limited.overdue_after = Gem::Common::GHmsDuration{
            std::chrono::ceil<std::chrono::milliseconds>(limitFrom_locked(policy, *figures))
        };
        return limited;
    }

    /***************************************************************************/
    /**
     * @brief The time after which an item of a batch under @p policy is overdue: the time the user
     * stated (overdue_after; it may lie below two keep-alive intervals -- the user stated it), else
     * overdue_factor times the policy's basis of the submitter's recent return times, never below
     * two keep-alive intervals. Caller holds mtx_.
     * @param policy The submitter's policy
     * @return The limit, or nothing before the submitter's first result
     */
    [[nodiscard]] std::optional<clock::duration>
    overdueLimit_locked(const Gem::Courtier::GSubmissionPolicy &policy) const {
        if(policy.overdue_after) {
            return cappedLimit(policy.overdue_after->value);
        }
        const auto it = return_times_.find(policy.submitter);
        if(it == return_times_.end()) {
            return std::nullopt;
        }
        const auto figures = it->second.estimate();
        if(not figures) {
            return std::nullopt;
        }
        return limitFrom_locked(policy, *figures);
    }

    /**
     * @brief A time limit as the clock counts it, at most LONGEST_LIMIT. The clock's nanoseconds end
     * at 292 years, and a longer time, converted, would be any time, also one that has passed.
     * @param limit The limit @return It, or LONGEST_LIMIT
     */
    [[nodiscard]] static clock::duration cappedLimit(std::chrono::duration<double> limit) {
        // The limit is the second argument, so that one that is no number (an infinite factor times
        // a return time of 0) gives the cap as well
        return std::chrono::duration_cast<clock::duration>(
            std::min<std::chrono::duration<double>>(LONGEST_LIMIT, limit)
        );
    }

    /**
     * @brief overdue_factor times the policy's basis of some return times, never below two
     * keep-alive intervals. Caller holds mtx_.
     * @param policy The submitter's policy @param figures The figures of the return times
     * @return The limit
     */
    [[nodiscard]] clock::duration limitFrom_locked(
        const Gem::Courtier::GSubmissionPolicy &policy,
        const Gem::Courtier::GReturnTimeFigures &figures
    ) const {
        return std::max<clock::duration>(
            cappedLimit(policy.overdue_factor * figures.of(policy.overdue_basis)),
            2 * keep_alive_
        );
    }

    using GBaseConsumerT<processable_type>::FIRST_LINE_WITHOUT_LIMIT;
    using GBaseConsumerT<processable_type>::LONGEST_LINE_INTERVAL;

    /**
     * @brief The words of a wait line (waitLine_locked()). Caller holds mtx_.
     * @param b The batch @param now The current time @param limit Its limit, if it has one
     * @param counts What a pass over its slots counted
     * @return The line
     */
    [[nodiscard]] std::string describeWait_locked(
        const BatchState &b,
        clock::time_point now,
        std::optional<clock::duration> limit,
        const WaitCounts &counts
    ) const {
        std::ostringstream line;
        line << "A batch of " << b.target << " items still waits after "
             << std::chrono::duration<double>(now - b.started).count() << " s: " << b.evaluated
             << " evaluated, " << (b.done - b.evaluated) << " with an error, " << counts.open
             << " open (" << counts.waiting << " of them wait for a client, the longest out for "
             << counts.longest_out.count() << " s)";
        if(const std::optional<std::size_t> clients = this->connectedClients()) {
            line << ", " << *clients << " client(s) connected";
        }
        if(limit) {
            line << ", " << counts.overdue << " of them overdue (limit "
                 << std::chrono::duration<double>(*limit).count() << " s";
            if(const auto it = return_times_.find(b.policy.submitter); it != return_times_.end()) {
                if(const auto figures = it->second.figures()) {
                    line << " from " << figures->count << " return times: longest "
                         << figures->longest.count() << " s, median " << figures->median.count()
                         << " s";
                }
            }
            line << "), " << counts.used_up << " with their copies used up";
            if(b.policy.min_evaluated_share < 1.) {
                line << "; " << neededReturns(b) << " evaluated are needed to go on";
            }
        }
        else {
            line << "; no estimate of the return times yet, so no limit";
        }
        return line.str();
    }

    /**
     * @brief Counts slot @p k of batch @p b for its wait line, if it is open. Caller holds mtx_.
     * @param b The batch @param k The slot @param now The current time
     * @param limit The batch's limit, if it has one @param counts Where it is counted
     */
    static void countSlot_locked(
        const BatchState &b,
        std::size_t k,
        clock::time_point now,
        std::optional<clock::duration> limit,
        WaitCounts &counts
    ) {
        const auto ds = slotState(b, k);
        if(not isOpen(ds)) {
            return;
        }
        ++counts.open;
        counts.waiting +=
            ds == Gem::Courtier::DispatchState::PENDING && not b.pending_copy[k] ? 1 : 0;
        if(not b.hand_outs[k].empty()) {
            counts.longest_out = std::max<std::chrono::duration<double>>(
                counts.longest_out,
                now - b.hand_outs[k].front()
            );
        }
        if(limit && ds == Gem::Courtier::DispatchState::IN_FLIGHT &&
           now >= b.hand_outs[k].back() + *limit) {
            ++counts.overdue;
            counts.used_up += b.copies[k] >= b.policy.max_copies ? 1 : 0;
        }
    }

    /**
     * @brief Whether open evaluations of batch @p b probably hang while nothing will end the wait for
     * them: one has been out more than HANG_FACTOR times as long as the longest return time of the
     * submitter so far (and at least two keep-alive intervals, within which a lost client is found),
     * and the batch has no limit, or its policy waits for an overdue item whose copies are used up.
     * It decides about a warning only: a hanging evaluation cannot be told from a long one. Caller
     * holds mtx_.
     * @param b The batch @param limit Its limit, if it has one
     * @param counts What a pass over its slots counted
     * @return The longest return time so far if they probably hang, else nothing
     */
    [[nodiscard]] std::optional<std::chrono::duration<double>> probablyHangs_locked(
        const BatchState &b,
        std::optional<clock::duration> limit,
        const WaitCounts &counts
    ) const {
        const bool ends_by_limit =
            limit && (counts.used_up == 0 || b.policy.overdue_after ||
                      b.policy.on_copies_used_up == Gem::Courtier::OnCopiesUsedUp::GIVE_UP);
        const auto it = return_times_.find(b.policy.submitter);
        if(ends_by_limit || it == return_times_.end()) {
            return std::nullopt;
        }
        const auto figures = it->second.figures();
        if(not figures || counts.longest_out <= HANG_FACTOR * figures->longest ||
           counts.longest_out < 2 * keep_alive_) {
            return std::nullopt;
        }
        return figures->longest;
    }

    /**
     * @brief Whether items of batch @p b wait for a client while every connected client holds an
     * overdue item: a client that is free takes a waiting item at once, so all of them are busy with
     * what went out before the last hand-out, and that is overdue once nothing of any batch has gone
     * out for the limit of the batch. A batch without a limit says nothing about its items. Caller
     * holds mtx_.
     * @param b The batch @param now The current time @param limit Its limit, if it has one
     * @param counts What a pass over its slots counted
     * @return The number of connected clients if so, else 0 (also where it is not known)
     */
    [[nodiscard]] std::size_t allClientsOverdue_locked(
        const BatchState &b,
        clock::time_point now,
        std::optional<clock::duration> limit,
        const WaitCounts &counts
    ) const {
        if(not limit || counts.waiting == 0 || now < b.last_out + *limit) {
            return 0;
        }
        const bool one_in_time = std::ranges::any_of(batches_, [&](const auto &entry) {
            const BatchState &other = entry.second;
            const auto its_limit = overdueLimit_locked(other.policy);
            // A batch of which nothing has gone out keeps no client busy
            return other.last_out != other.started &&
                   (not its_limit || now < other.last_out + *its_limit);
        });
        return one_in_time ? 0 : this->connectedClients().value_or(0);
    }

    /**
     * @brief Writes the one line of batch @p b about its wait, when one is due: with a limit once
     * an open item is overdue, or once items wait for a client and none of the batch has gone out
     * for one limit (no client takes them: the clients are gone or all busy), without one once the
     * batch has waited FIRST_LINE_WITHOUT_LIMIT; then at an interval that doubles from the limit
     * (at least a second), or from FIRST_LINE_WITHOUT_LIMIT, up to LONGEST_LINE_INTERVAL, so that a
     * long wait writes few lines. Once per batch the line is a warning, if every client holds an
     * overdue item (allClientsOverdue_locked()), and once if evaluations probably hang
     * (probablyHangs_locked()), but not after the first, as its advice does not help then. Caller
     * holds mtx_.
     * @param b The batch @param now The current time @param limit The batch's limit, if it has one
     * @param counted What the pass of the sweep counted (with a limit); without, the slots are
     *        counted here, only when a line may be due
     * @return When the next line is due, or nothing while no line is due (a limit's next overdue
     *         time wakes the wait)
     */
    std::optional<clock::time_point> waitLine_locked(
        BatchState &b,
        clock::time_point now,
        std::optional<clock::duration> limit,
        const std::optional<WaitCounts> &counted
    ) {
        if(now < b.next_wait_line) {
            return b.next_wait_line;
        }
        if(not limit && now - b.started < FIRST_LINE_WITHOUT_LIMIT) {
            return b.started + FIRST_LINE_WITHOUT_LIMIT;
        }
        WaitCounts counts;
        if(counted) {
            counts = *counted;
        }
        else {
            for(std::size_t k = 0; k < b.items.size(); ++k) {
                countSlot_locked(b, k, now, limit, counts);
            }
        }
        if(limit && counts.overdue == 0) {
            // Items that wait for a client while nothing of the batch has gone out for one limit
            const auto idle_at = b.last_out + *limit;
            if(counts.waiting == 0) {
                return std::nullopt;
            }
            if(now < idle_at) {
                return idle_at;
            }
        }
        const std::size_t clients_overdue =
            b.clients_warned ? 0 : allClientsOverdue_locked(b, now, limit, counts);
        const auto longest_finished = b.hang_warned || clients_overdue > 0
                                        ? std::nullopt
                                        : probablyHangs_locked(b, limit, counts);
        if(clients_overdue > 0) {
            b.clients_warned = true;
            b.hang_warned = true;
            GEM_LOGGER << describeClientsOverdue_(
                              counts.waiting,
                              b.target,
                              clients_overdue,
                              now - b.last_out
                          )
                       << '\n'
                       << GEM_WARNING;
        }
        else if(longest_finished) {
            b.hang_warned = true;
            GEM_LOGGER << describeProbableHang_(
                              counts.open - counts.waiting,
                              b.target,
                              counts.longest_out,
                              *longest_finished
                          )
                       << '\n'
                       << GEM_WARNING;
        }
        else {
            GEM_LOGGER << describeWait_locked(b, now, limit, counts) << '\n' << GEM_LOGGING;
        }
        ++n_wait_logs_;
        if(not b.wait_lines) {
            const clock::duration first =
                limit ? std::max<clock::duration>(*limit, std::chrono::seconds(1))
                      : clock::duration(FIRST_LINE_WITHOUT_LIMIT);
            b.wait_lines.emplace(
                std::min<clock::duration>(first, LONGEST_LINE_INTERVAL),
                LONGEST_LINE_INTERVAL
            );
        }
        b.next_wait_line = now + std::chrono::duration_cast<clock::duration>(b.wait_lines->next());
        return b.next_wait_line;
    }

    /**
     * @brief The number of evaluated items a batch that may close early needs: min_evaluated_share
     * of it, rounded down, and at least one (an item that reported an error does not count). Rounded
     * down, so that any batch of two or more may close with one item missing.
     * @param b The batch
     * @return The number
     */
    [[nodiscard]] static std::size_t neededReturns(const BatchState &b) {
        return std::max<std::size_t>(
            1,
            static_cast<std::size_t>(
                std::floor(b.policy.min_evaluated_share * static_cast<double>(b.target))
            )
        );
    }

    /**
     * @brief Whether batch @p b can no longer reach the evaluated items it needs, since too many of
     * its items reported an error: evaluated + open < needed
     * @param b The batch
     * @return true if the share is out of reach
     */
    [[nodiscard]] static bool shareOutOfReach(const BatchState &b) {
        const std::size_t open = b.target - b.done - b.given_up;
        return b.evaluated + open < neededReturns(b);
    }

    /**
     * @brief When every item of batch @p b that is still open is overdue, each counted from its own
     * latest hand-out; nothing while an open item has not been handed out yet (a batch larger than
     * the client pool keeps its last items waiting for a client, which is no sign of trouble) or
     * waits to go out again after its session ended.
     * Caller holds mtx_.
     * @param b The batch @param limit The batch's time limit
     * @return The time from which every open item is overdue, or nothing
     */
    [[nodiscard]] static std::optional<clock::time_point>
    allOpenOverdueAt_locked(const BatchState &b, clock::duration limit) {
        std::optional<clock::time_point> at;
        for(std::size_t k = 0; k < b.items.size(); ++k) {
            const auto ds = slotState(b, k);
            if(not isOpen(ds) || b.gave_up[k]) {
                continue;
            }
            if(ds == Gem::Courtier::DispatchState::PENDING && not b.pending_copy[k]) {
                // Waiting for its first hand-out, or put back by a session that ended: it counts
                // as not handed out until it leaves again
                return std::nullopt;
            }
            const auto due = b.hand_outs[k].back() + limit;
            if(not at || due > *at) {
                at = due;
            }
        }
        return at;
    }

    /**
     * @brief Whether batch @p b closes now: its policy allows a share below 1, that share is
     * evaluated (or out of reach, shareOutOfReach()) and every item still open has been handed out
     * and is overdue, counted from its own hand-out. Caller holds mtx_.
     * @param b The batch @param now The current time
     * @param all_overdue_at When every open item is overdue (allOpenOverdueAt_locked()), or nothing
     * @return true if it closes
     */
    [[nodiscard]] static bool closes_locked(
        const BatchState &b,
        clock::time_point now,
        std::optional<clock::time_point> all_overdue_at
    ) {
        // A batch whose share is out of reach (errors) closes like one whose share is back: once
        // every open item is overdue. That takes a limit: before there is an estimate of the
        // return times this is not asked, and the batch waits for all its items.
        if(b.policy.min_evaluated_share >= 1. ||
           (b.evaluated < neededReturns(b) && not shareOutOfReach(b))) {
            return false;
        }
        return all_overdue_at.has_value() && now >= *all_overdue_at;
    }

    /**
     * @brief Acts on the overdue items of batch @p b in one pass over its slots: counts each once,
     * sends a copy of it to a free client (PENDING again) while its copies last and its latest
     * hand-out is overdue, withdraws a copy no other client has taken (sweepCopy_locked()), and
     * counts the slots for the wait line. Finds when the next limit is due. Caller holds mtx_; only
     * called with a limit.
     * @param b The batch @param now The current time @param limit The batch's time limit
     * @param all_overdue_at When every open item is overdue (a batch that may close), or nothing
     * @return The copies made pending, when the next limit is due, and the counts
     */
    [[nodiscard]] SweepResult overdueSweep_locked(
        BatchState &b,
        clock::time_point now,
        clock::duration limit,
        std::optional<clock::time_point> all_overdue_at
    ) {
        SweepResult result;
        const auto sooner = [&result](clock::time_point t) {
            if(not result.next_due || t < *result.next_due) {
                result.next_due = t;
            }
        };
        // A slot that is pending now is handed out later than now, so it is due no earlier than
        // now plus the limit: a hand-out needs no wake-up of the waiting dispatch_
        if(b.pending > 0) {
            sooner(now + limit);
        }
        // A batch that may close, whose open items are not all overdue yet, looks again then;
        // one whose open items are all overdue without the share evaluated waits for results
        if(all_overdue_at && *all_overdue_at > now) {
            sooner(*all_overdue_at);
        }
        for(std::size_t k = 0; k < b.items.size(); ++k) {
            if(this->sweepCopy_locked(b, k, now, limit, sooner) && not b.gave_up[k]) {
                const auto [copied, due] = overdueSlot_locked(b, k, now, limit);
                result.n_copies += copied ? 1 : 0;
                if(due) {
                    sooner(*due);
                }
            }
            countSlot_locked(b, k, now, limit, result.counts);
        }
        return result;
    }

    /**
     * @brief The part of the sweep for a pending copy (overdueSweep_locked()): where the item is to
     * be given up after its copies, a copy that no other client has taken within one more limit
     * after it could have (only the holder asks) is withdrawn -- the original is still out, and the
     * item is treated as one whose copy is used up. It could go out once no item that has not left
     * yet is pending, since those go first; until then the wait looks again within
     * WaitEnd::POLL_INTERVAL. Under WAIT the copy stays pending for a client that comes later.
     * Caller holds mtx_.
     * @param b The batch @param k The slot @param now The current time
     * @param limit The batch's time limit @param sooner Takes the time of the next withdrawal
     * @return Whether slot @p k is in flight now (the sweep acts on it if so)
     */
    template <typename sooner_type>
    bool sweepCopy_locked(
        BatchState &b,
        std::size_t k,
        clock::time_point now,
        clock::duration limit,
        const sooner_type &sooner
    ) {
        if(not b.items[k]) {
            return false;
        }
        if(b.pending_copy[k] &&
           (b.policy.on_copies_used_up == Gem::Courtier::OnCopiesUsedUp::GIVE_UP ||
            b.policy.overdue_after)) {
            if(not b.copy_free_at[k] && total_pending_ == total_pending_copies_) {
                b.copy_free_at[k] = now;
            }
            const std::optional<clock::time_point> free_at = b.copy_free_at[k];
            if(not free_at) {
                return false;
            }
            const auto withdraw_at = *free_at + limit;
            if(now < withdraw_at) {
                sooner(withdraw_at);
                return false;
            }
            setPendingCopy_locked(b, k, false);
            b.items[k]->setDispatchState(Gem::Courtier::DispatchState::IN_FLIGHT);
            --b.pending;
            --total_pending_;
        }
        return b.items[k]->dispatchState() == Gem::Courtier::DispatchState::IN_FLIGHT;
    }

    /**
     * @brief Acts on slot @p k of batch @p b, which is in flight: once its latest hand-out is
     * overdue, counts that once and sends a copy to a free client while the copies last; once they
     * are used up, gives it up if the policy says so, else the batch waits for it. Caller holds
     * mtx_.
     * @param b The batch @param k The slot @param now The current time
     * @param limit The batch's time limit
     * @return Whether a copy was made pending, and when the slot is due next (nothing once a copy
     *         went out: its hand-out is due later)
     */
    [[nodiscard]] std::pair<bool, std::optional<clock::time_point>>
    overdueSlot_locked(BatchState &b, std::size_t k, clock::time_point now, clock::duration limit) {
        const auto due = b.hand_outs[k].back() + limit;
        if(now < due) {
            return {false, due};
        }
        const auto out_for = std::chrono::duration<double>(now - b.hand_outs[k].front());
        if(not b.overdue_logged[k]) {
            b.overdue_logged[k] = true; // counted once; the batch's wait line names the overdue
            ++n_overdue_;
        }
        if(b.copies[k] < b.policy.max_copies) {
            // One copy at a time: the next only when this one is overdue as well
            if(requeueSlot_locked(b, k, std::nullopt, /*as_copy=*/true)) {
                ++b.copies[k];
                ++n_copies_;
                return {true, std::nullopt};
            }
            return {false, std::nullopt};
        }
        if(b.policy.on_copies_used_up == Gem::Courtier::OnCopiesUsedUp::GIVE_UP ||
           b.policy.overdue_after) {
            // Given up: the batch returns without it (a time the user stated gives up any item)
            b.gave_up[k] = true;
            ++b.given_up;
            ++n_given_up_;
            GEM_LOGGER << "Slot " << k << " of a batch of " << b.target << " is given up: out for "
                       << out_for.count() << " s, " << b.copies[k]
                       << " copies have gone out as well" << '\n'
                       << GEM_WARNING;
            return {false, std::nullopt};
        }
        // The copies are used up: the batch waits for it (or closes by its share), and its wait
        // line says so (waitLine_locked())
        return {false, std::nullopt};
    }

    /***************************************************************************/
    /**
     * @brief Tells those who wait for work that @p n_items have become available: up to
     * @p n_items parked callers. Called without mtx_, by
     * every place that made work pending (or set the stop flag) under it.
     *
     * One caller is woken per item, not everyone: with many small batches and many idle
     * clients, waking all costs several cores for wake-ups that find nothing. A parked caller
     * that is gone does not count (its wake function says so), and one that was reached but
     * cannot serve passes its item on by putting it back (see checkoutOrPark()). The length of
     * the list is read once, so that a caller that parks again while this loop runs is not
     * woken a second time in the same round.
     *
     * noexcept on purpose: it runs in destructors (a session that ends puts its items back),
     * and a wake-up that cannot be delivered for lack of memory has no sensible continuation.
     *
     * @param n_items How many items became available
     */
    void announceWork_(std::size_t n_items) noexcept {
        for(std::size_t in_list = parked_.size(); in_list > 0 && n_items > 0; --in_list) {
            auto wake = parked_.try_pop();
            if(not wake) {
                break; // another announcement was faster
            }
            if((*wake)()) {
                --n_items;
            }
        }
    }

    /**
     * @brief Logs that the last client of a job nobody can join has ended while work is open, and
     * requests a stop of the process. Without mtx_: the stop wakes the waits, which takes it.
     */
    static void stopWithoutClients_() {
        if(Gem::Common::stopRequested()) {
            return; // the run ends already, and its clients with it
        }
        GEM_LOGGER << "The last client of this job has ended, and no further one can come: an MPI "
                   << "job keeps the ranks" << '\n'
                   << "it was started with. The open work items cannot be evaluated any more, so "
                   << "the run is asked to stop" << '\n'
                   << "and ends with what it has. If the clients ended by a limit of their own "
                   << "(--max_client_duration)," << '\n'
                   << "give them a longer one than the run needs." << '\n'
                   << GEM_ERROR;
        Gem::Common::requestStop();
    }

    /**
     * @brief Wakes the wait of every batch and every wait for late returns, which then look at
     * their wait ends and at the stop; with mtx_ held
     */
    void wakeWaits_locked() noexcept {
        for(auto &[key, batch] : batches_) {
            batch.cv->notify_one();
        }
        late_returns_cv_.notify_all();
    }

    mutable std::mutex mtx_;
    /// Signalled when a late return is kept, and at the stop (awaitLateReturns() waits on it)
    std::condition_variable late_returns_cv_;

    std::map<batch_key_t, BatchState> batches_; ///< All currently-active batches, keyed by batch_id
    batch_key_t next_batch_id_ = 0;             ///< Monotonic batch_id source (masked to 40 bits)
    batch_key_t last_served_batch_ = 0;    ///< Round-robin cursor across batches (for fairness)
    std::size_t total_pending_ = 0;        ///< Slots PENDING across all batches (cv predicate)
    std::size_t total_pending_copies_ = 0; ///< Of those, the slots pending as copies
    /**
     * The callers parked by checkoutOrPark(), each as its wake function. Pushed under mtx_,
     * popped without it (see announceWork_()).
     */
    Gem::Common::Concurrency::GMPMCQueueT<Gem::Courtier::GWakeFn, 0> parked_;

    // --- late-return facility: a result that arrives after its batch closed is parked for its
    //     submitter's getLateReturns() instead of dropped, and a clone of each un-returned original
    //     is retained (keyed by correlation id) so a late payload-only return can still be applied.
    //     Each submitter whose policy keeps late returns has a store of its own (FIFO + keyed
    //     faces, bounded by a cap that evicts the oldest entry; no age limit), and only that
    //     submitter drains it. The apply-or-drop policy and the drop
    //     accounting below are the consumer's; the stores are used under mtx_, so their
    //     operations stay consistent with the batch bookkeeping. ---
    /** @brief The late returns of one submitter */
    struct LateStore {
        Gem::Common::Concurrency::GAgingStoreT<Gem::Courtier::CORRELATION_ID_TYPE, item_ptr>
            store;           ///< Its retained originals and parked late returns
        std::size_t cap = 0; ///< The capacity of the store, from the largest batch so far
    };
    /// The late returns of each submitter that keeps them
    std::map<Gem::Courtier::SUBMISSION_UUID_TYPE, LateStore> late_stores_;

    /**
     * @brief Retains a clone of the outstanding original @p item in @p late, keyed by its
     * correlation id, so that its late return can be applied to it. An original that cannot be
     * cloned (its clone() throws, or memory runs out) is not retained: its late return will be
     * dropped, so it is counted as one dropped now and logged; the batch ends normally. Caller
     * holds mtx_.
     * @param late The store of the batch's submitter @param item The outstanding original
     */
    void retainOriginal_locked(LateStore &late, const item_ptr &item) {
        item_ptr clone;
        try {
            clone = this->clone_item_(item);
        }
        catch(...) {
            GEM_LOGGER << "The outstanding work item with the id " << item->correlationId()
                       << " could not be cloned to keep for its late return: "
                       << Gem::Common::describeException(std::current_exception()) << '\n'
                       << "Its late return will be dropped." << '\n'
                       << GEM_WARNING;
            recordLateDrop_locked(1);
            return;
        }
        late.store.retain(item->correlationId(), std::move(clone));
    }

    std::uint64_t late_dropped_count_ =
        0; ///< Total late items dropped (see lateReturnDroppedCount()) -- observable

    // --- counters for diagnostics and tests (guarded by mtx_; see the getters) ---
    std::uint64_t n_requeued_ = 0;        ///< In-flight items put back to pending
    std::uint64_t n_dropped_returns_ = 0; ///< Returns for an active batch that were not applied
    std::uint64_t n_foreign_returns_ = 0; ///< Returns whose item another server process handed out
    std::uint64_t n_empty_checkouts_ = 0; ///< Checkouts that found nothing pending
    bool late_drop_warned_ = false;      ///< One-shot warning guard for the first dropped late item
    bool foreign_return_warned_ = false; ///< One-shot warning guard for the first foreign return

    std::atomic<bool> stop_{false};
    /// The clients that have not ended for good, where no further one can come (setClientLimit())
    std::optional<std::size_t> clients_to_end_;

    std::uint64_t n_copies_ = 0;          ///< Copies of overdue items that went out
    std::uint64_t n_overdue_ = 0;         ///< Items that became overdue
    std::uint64_t n_wait_logs_ = 0;       ///< Lines written while waiting for an item or a share
    std::uint64_t n_given_up_ = 0;        ///< Items given up after their copies
    std::uint64_t n_late_duplicates_ = 0; ///< Late returns of items that had returned in time
    /// How many items that went out more than once are remembered (rememberDuplicate_locked())
    static constexpr std::size_t EXPECTED_DUPLICATES_KEPT = 65536;
    /// The ids of items that went out more than once and returned in time
    std::set<Gem::Courtier::CORRELATION_ID_TYPE> expected_duplicates_;
    /// The same ids, oldest first, to bound their number
    std::deque<Gem::Courtier::CORRELATION_ID_TYPE> expected_duplicates_order_;

    /// The recent return times of each submitter (returnTimes())
    std::map<Gem::Courtier::SUBMISSION_UUID_TYPE, Gem::Courtier::GReturnTimesWindow> return_times_;
    /// The keep-alive interval of the transport (setKeepAlive()); no limit is below twice it
    std::chrono::milliseconds keep_alive_{0};

    // --- the user's settings (applyNetworkedConfig()) ---
    /// The late returns kept per member of the reaping population (late_return_capacity_factor)
    double late_return_capacity_factor_ = GNetworkedConsumerConfig{}.late_return_capacity_factor;

    /**
     * transient: wakes the waits at a stop request of the process, whose wait ends they ask, so
     * that they end at once instead of at their next look. It runs on the thread that requests the
     * stop. Declared last: it is removed, and a call under way waited for, before what it touches.
     */
    std::stop_callback<std::function<void()>> stop_wake_{Gem::Common::stopToken(), [this] {
                                                             std::scoped_lock const lk(mtx_);
                                                             this->wakeWaits_locked();
                                                         }};
};

/******************************************************************************/

} /* namespace Gem::Courtier */
