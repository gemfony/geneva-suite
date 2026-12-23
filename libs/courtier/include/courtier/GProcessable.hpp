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
#include <array>
#include <atomic>
#include <concepts>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

// Boost headers

// Geneva headers
#include "common/GArchiveNamed.hpp" // archiveNamed (named-member emitter)
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp" // GProgramFailure (a failed external program)
#include "common/GErrorStreamer.hpp"         // GErrorStreamer
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GMoveOnlyFunctionT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GStopwatch.hpp"           // GStopwatch, the times of the processing steps
#include "courtier/GCourtierEnums.hpp"     // ProcessingStatus, DispatchState, the id typedefs
#include "courtier/GProcessingOutcome.hpp" // the transportable lifecycle record

namespace Gem::Courtier {

/******************************************************************************/
namespace Detail {

/**
 * @brief The random salt of this process: the first half of every lineage id minted in it.
 * One instance per process (defined in the courtier library, not in the header, so that a
 * loaded module and its host agree on it).
 */
[[nodiscard]] std::uint64_t lineageSalt() noexcept;

/**
 * @brief Mints a process-unique 128-bit work-item lineage id: a per-process random salt combined with a
 * monotonic atomic counter. The salt makes ids minted in different runs (or after a checkpoint resume,
 * where the counter restarts at 0) non-colliding with serialized ids from an earlier run; the counter
 * makes them unique within the run. Minting is cheap (no per-call RNG) so it is affordable at every
 * work-item construction.
 * @return A fresh, process-unique 128-bit lineage id
 */
inline SUBMISSION_UUID_TYPE mintSubmissionUuid() {
    static std::atomic<std::uint64_t> counter{0};
    return SUBMISSION_UUID_TYPE{lineageSalt(), counter.fetch_add(1, std::memory_order_relaxed)};
}

/**
 * @brief A self-minting lineage id whose value-semantics encode the identity contract in one place, so
 * the enclosing GProcessable can keep its special members defaulted:
 *  - default construction / move  -> a fresh (or transferred) id, as usual;
 *  - copy construction            -> a fresh id (a copy of a work item is a new item, e.g. a refill);
 *  - copy assignment              -> keeps the target's own id (load(other) must not steal the source's lineage);
 *  - (de)serialization            -> the raw value is written/read, so a wire or checkpoint round-trip preserves
 *                                    the id (a deserialized object is default-constructed -> fresh -> then the
 *                                    archived value overwrites it).
 * The asymmetry is intentional and is pinned by the [proc][id] unit tests.
 */
struct LineageId {
    SUBMISSION_UUID_TYPE value = mintSubmissionUuid();

    LineageId() = default;
    LineageId(const LineageId & /* cp */)
      : value(mintSubmissionUuid()) { /* a copy is a new item */
    }
    LineageId(LineageId &&) noexcept = default;
    // NOLINTNEXTLINE(bugprone-unhandled-self-assignment) -- deliberate: assignment keeps our own lineage (see block comment above)
    LineageId &operator=(const LineageId & /* cp */) {
        return *this; /* keep our own lineage on load */
    }
    LineageId &operator=(LineageId &&) noexcept = default;
    ~LineageId() = default;
};

/**
 * @brief What a work item knows of its own processing: whether it is in processing now, whether its
 * content may change meanwhile (the demand of its submitter, GSubmissionPolicy::content_may_change),
 * and whether it did change. An item is in processing while a step of the lifecycle runs and between
 * beginProcessing() and completeProcessing(). The marks belong to the object they were set on, and
 * their value-semantics say so in one place, so the enclosing GProcessable can keep its special
 * members defaulted:
 *  - copy construction / assignment -> the target is not begun (a clone is a new item, a load
 *                                      replaces the content; neither may be completed without a
 *                                      beginning of its own). It takes the demand of a source outside
 *                                      of processing (the clone a client gets is protected there);
 *                                      the copy of an item in processing is free to change (a
 *                                      processor works on it). A target that is itself in
 *                                      processing keeps its demand and what was recorded;
 *  - move construction              -> a begun processing is transferred with its demand and record.
 *                                      There is no move assignment: it would replace the content of
 *                                      an item past the check of a load (beforeContentChange_()), so
 *                                      an assignment from a temporary is a copy assignment;
 *  - (de)serialization              -> the demand only, as a copy takes it.
 */
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): no move assignment, on purpose
struct ProcessingMarks {
    bool begun = false;             ///< Whether the processing was begun and not yet completed
    bool running = false;           ///< Whether a step of the processing lifecycle runs
    bool content_may_change = true; ///< Whether the content may change in processing
    bool content_changed = false;   ///< Whether it changed in processing since the submission

    ProcessingMarks() = default;
    ProcessingMarks(const ProcessingMarks &cp) noexcept
      : content_may_change(cp.copyMayChange()) { /* nothing */
    }
    ProcessingMarks(ProcessingMarks &&cp) noexcept
      : begun(cp.begun)
      , content_may_change(cp.content_may_change)
      , content_changed(cp.content_changed) { /* nothing */
    }
    ProcessingMarks &operator=(const ProcessingMarks &cp) noexcept {
        if(this != &cp) {
            this->load(cp.copyMayChange());
        }
        return *this;
    }
    ~ProcessingMarks() = default;

    /** @brief @return Whether the item is in processing */
    [[nodiscard]] bool inProcessing() const noexcept {
        return begun || running;
    }
    /** @brief @return Whether the content of a copy may change in the copy's processing */
    [[nodiscard]] bool copyMayChange() const noexcept {
        return content_may_change || this->inProcessing();
    }
    /**
     * @brief What an assignment or an archive read into the item does: it takes the demand, unless the
     * item is in processing (then its own demand and record stay), and is not begun any more
     * @param may_change The demand of the source
     */
    void load(bool may_change) noexcept {
        if(not this->inProcessing()) {
            content_may_change = may_change;
            content_changed = false;
        }
        begun = false;
    }
};

/**
 * @brief The two marks a work item carries for a failed evaluation (GBatchOutcome): that the
 * submitter put the item into its slot in place of one whose evaluation failed or went missing (a
 * substitute), and that the submitter forbids such a substitution for it. They belong to the object they were set
 * on -- to the slot of a batch, not to its content -- and their value-semantics say so in one place,
 * so the enclosing GProcessable can keep its special members defaulted:
 *  - copy construction -> the target carries neither mark (a clone is a new item);
 *  - copy assignment   -> the target keeps its own marks (a load or an absorbed return replaces the
 *                         content of a slot, not its part in the submission);
 *  - move              -> transferred, as usual;
 *  - (de)serialization -> not serialized (transient, like the dispatch state).
 */
struct SubmissionMarks {
    /// A consumer refilled the slot with a copy of an evaluated item
    bool substitute = false;
    /// The submitter forbids a substitute for this item
    bool not_substitutable = false;

    SubmissionMarks() = default;
    SubmissionMarks(const SubmissionMarks & /* cp */) noexcept { /* a copy carries no marks */
    }
    SubmissionMarks(SubmissionMarks &&) noexcept = default;
    // NOLINTNEXTLINE(bugprone-unhandled-self-assignment) -- deliberate: assignment keeps our own marks (see block comment above)
    SubmissionMarks &operator=(const SubmissionMarks & /* cp */) noexcept {
        return *this; /* keep the marks of this slot */
    }
    SubmissionMarks &operator=(SubmissionMarks &&) noexcept = default;
    ~SubmissionMarks() = default;
};

} // namespace Detail

template <typename processable_type>
class GBaseConsumerT;

/******************************************************************************/
// An exception to be thrown if an exception was thrown during a work item's processing. It lives on the
// non-generic lifecycle base so both the courtier transports (which catch it around a process() call) and
// any processable (a GProcessingContainerT or another class that derives GTypedProcessableT)
// throw and catch the same type.
class GProcessingException : public Gem::Common::GException {
    using Gem::Common::GException::GException;
};

/******************************************************************************/
/**
 * @brief The non-generic processing lifecycle of a courtier work item.
 *
 * GProcessable holds everything about a work item that is independent of what it computes: its
 * processing status (the UNPROCESSED / DO_PROCESS / PROCESSED / EXCEPTION_CAUGHT / ERROR_FLAGGED
 * state machine), its accumulated error descriptions, the transport routing ids (the per-dispatch
 * correlation id and the stable lineage id), the transient per-batch dispatch-scheduling state, and
 * the processing timing. It carries NO result store and is not
 * templated on a result type, so the courtier transport and consumer machinery can reason about a work
 * item's lifecycle without knowing what it evaluates to.
 *
 * The status is the item's "dirty" mark. A new item is due for processing (DO_PROCESS); its
 * producer marks it due again whenever it changes the item (mark_as_due_for_processing()). A
 * consumer processes only the items of a submission that are due and leaves processed ones as they
 * are (GBaseConsumerT::processBatch()), so an unchanged item is not processed twice.
 *
 * The result store and the (typed) pre-/post-processors live one layer down, on
 * GTypedProcessableT<processable_type, processing_result_type>; the actual process() orchestration
 * on whichever class derives that one and so turns a GProcessable into a submittable work item:
 * courtier's generic GProcessingContainerT (used by the work items of courtier's tests,
 * libs/courtier/tests/support), or a class with a processing of its own (a user such as Geneva's
 * GGenome). The coupling between the status machine and the typed half -- clearing stored results
 * when the status is reset, the pre-processing step, the results of an absorbed return -- is bridged
 * by the virtual hooks below, which GTypedProcessableT overrides.
 */
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): no move assignment, on purpose
class GProcessable {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;
    /**
     * @brief Serialises the non-generic lifecycle state (status, errors, routing ids, timing).
     * The transient dispatch-scheduling state (dispatch_state_), the transient marks of a failed
     * evaluation (submission_marks_) and, of the marks of the processing (processing_marks_),
     * everything but the submitter's demand are deliberately not serialised.
     *
     * @tparam archive_type The GArchive codec type
     * @param ar The archive to (de)serialise the lifecycle state with
     * @param version The (unused) serialization version number
     */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        using Gem::Common::archiveNamed;
        // The stable lineage id travels by value (its two 64-bit halves) so a wire / checkpoint round-trip
        // preserves it -- see Detail::LineageId for why this preserves while clone() mints fresh.
        archiveNamed(ar, "submission_uuid_hi", submission_uuid_.value[0]);
        archiveNamed(ar, "submission_uuid_lo", submission_uuid_.value[1]);
        archiveNamed(ar, "correlation_id_", correlation_id_);
        archiveNamed(ar, "pre_processing_time_", pre_processing_time_);
        archiveNamed(ar, "processing_time_", processing_time_);
        archiveNamed(ar, "post_processing_time_", post_processing_time_);
        archiveNamed(ar, "stored_error_descriptions_", stored_error_descriptions_);
        archiveNamed(ar, "program_exit_code_", program_exit_code_);
        archiveNamed(ar, "program_signal_", program_signal_);
        archiveNamed(ar, "program_output_tail_", program_output_tail_);
        archiveNamed(ar, "processing_status_", processing_status_);
        bool content_may_change = processing_marks_.copyMayChange();
        archiveNamed(ar, "content_may_change_", content_may_change);
        if constexpr(archive_type::is_loading) {
            processing_marks_.load(content_may_change);
        }
    }
    ///////////////////////////////////////////////////////////////////////

public:
    GProcessable() = default;
    GProcessable(const GProcessable &) = default;
    GProcessable(GProcessable &&) noexcept = default;
    GProcessable &operator=(const GProcessable &) = default; // no move: Detail::ProcessingMarks
    virtual ~GProcessable() = default;

    /***************************************************************************/
    // Processing status

    /** @brief @return The current processing status of this work item */
    [[nodiscard]] ProcessingStatus processingStatus() const noexcept {
        return processing_status_;
    }

    /** @brief @return A string representation of the current processing status (debugging) */
    [[nodiscard]] std::string processingStatusAsStr() const noexcept {
        return Gem::Common::enumName(processing_status_);
    }

    /** @brief @return true if the item carries the PROCESSED flag */
    [[nodiscard]] bool is_processed() const noexcept {
        return (ProcessingStatus::PROCESSED == this->processingStatus());
    }

    /** @brief @return true if the item is currently UNPROCESSED */
    [[nodiscard]] bool is_unprocessed() const noexcept {
        return (ProcessingStatus::UNPROCESSED == this->processingStatus());
    }

    /** @brief @return true if the item is due for processing (DO_PROCESS) */
    [[nodiscard]] bool is_due_for_processing() const noexcept {
        return (ProcessingStatus::DO_PROCESS == this->processingStatus());
    }

    /** @brief @return true if processing produced an error (caught exception or user-flagged) */
    [[nodiscard]] bool has_errors() const noexcept {
        return (ProcessingStatus::EXCEPTION_CAUGHT == processing_status_) ||
               (ProcessingStatus::ERROR_FLAGGED == processing_status_);
    }

    /** @brief @return true if an error was explicitly flagged by the user (ERROR_FLAGGED) */
    [[nodiscard]] bool error_flagged_by_user() const noexcept {
        return (ProcessingStatus::ERROR_FLAGGED == processing_status_);
    }

    /**
     * @brief Sets a given new processing state. Which new states are accepted depends on the current
     * state (see the body). Setting a new state of PROCESSED via this function is not allowed (it is
     * reached only by a successful process()/markAsProcessedWith()) and throws unless already set.
     * Every accepted transition erases existing information (past error messages, any stored
     * results -- the latter via the clearStoredResults_() hook -- and the mark of a begun
     * processing, so a re-submitted item is begun again before it is completed). Setting the state
     * the item has already changes nothing but that mark, which it erases as well.
     *
     * @param target_ps The desired new processing status
     */
    void set_processing_status(ProcessingStatus target_ps = ProcessingStatus::UNPROCESSED) {
        // The state it has already: nothing else changes, but a begun processing is forgotten all
        // the same (a re-submission with DO_PROCESS must be begun again before it is completed)
        if(target_ps == processing_status_) {
            this->assignStatus_(target_ps);
            return;
        }

        // We do not accept setting a target state of PROCESSED via this function
        if(target_ps == ProcessingStatus::PROCESSED) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "An attempt was made to set the processing state to PROCESSED" << '\n'
                << "which is not allowed through this function." << '\n'
            );
        }

        // The transition table, stated once: from UNPROCESSED only DO_PROCESS is reachable, from
        // DO_PROCESS only UNPROCESSED (an un-submit), and from any terminal state (PROCESSED /
        // EXCEPTION_CAUGHT / ERROR_FLAGGED) the item may be recycled to UNPROCESSED or DO_PROCESS.
        const bool allowed = [&] {
            using enum Gem::Courtier::ProcessingStatus;
            switch(processing_status_) {
            case UNPROCESSED:
                return target_ps == DO_PROCESS;
            case DO_PROCESS:
                return target_ps == UNPROCESSED;
            case PROCESSED:
            case EXCEPTION_CAUGHT:
            case ERROR_FLAGGED:
                return target_ps == UNPROCESSED || target_ps == DO_PROCESS;
            }
            return false;
        }();

        if(not allowed) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "Got invalid target processing status " << Gem::Common::enumName(target_ps)
                << '\n'
                << "for the current state of " << Gem::Common::enumName(processing_status_) << '\n'
            );
        }

        // Every accepted transition performs the same reset: adopt the state (which forgets a
        // begun processing), forget past errors with what was observed of a failed external
        // program, and drop any stored results (via the clearStoredResults_() hook of the
        // result-bearing class).
        this->assignStatus_(target_ps);
        stored_error_descriptions_.clear();
        this->clearProgramFailure_();
        this->clearStoredResults_();
    }

    /**
     * @brief Marks this item as being due for processing (DO_PROCESS; a begun processing is
     * forgotten, so the item is begun again before it is completed).
     */
    void mark_as_due_for_processing() {
        this->assignStatus_(ProcessingStatus::DO_PROCESS);
    }

    /**
     * @brief Sets the UNPROCESSED flag so the item will not be processed (a begun processing is
     * forgotten).
     */
    void mark_as_ignorable() {
        this->assignStatus_(ProcessingStatus::UNPROCESSED);
    }

    /***************************************************************************/
    // Processing in two halves (an execution environment that evaluates a whole batch at once)

    /**
     * @brief Begins the processing of this item for an execution environment that evaluates a
     * whole batch at once (a device): the part of the processing before the evaluation. Only an
     * item with the DO_PROCESS status is accepted; the item's pre-processor runs, so the batch is
     * built from the pre-processed values. The result-bearing class's completeProcessing()
     * finishes it with the results computed for the item (GProcessingContainerT, or another class
     * that derives GTypedProcessableT; the completion lives there because it takes that class's typed
     * results).
     * @throws GException if the item is not due for processing (the item is left untouched)
     * @throws GProcessingException if the pre-processing fails; the failure is recorded on the
     *         item (EXCEPTION_CAUGHT), as a full processing records it
     */
    void beginProcessing() {
        this->beginProcessingLifecycle_("GProcessable::beginProcessing()");
    }

    /***************************************************************************/
    // Transport routing

    /**
     * @brief Sets the transport correlation id -- the token used to route/match a work item through the
     * transport layer (a (batch_id, slot) token in the courtier networked consumers).
     * @param id The transport correlation id to store on this work item
     */
    void setCorrelationId(const CORRELATION_ID_TYPE &id) noexcept {
        correlation_id_ = id;
    }
    /** @brief @return The transport correlation id stored on this work item (see setCorrelationId()) */
    [[nodiscard]] CORRELATION_ID_TYPE correlationId() const noexcept {
        return correlation_id_;
    }

    /**
     * @brief The stable, per-item lineage id. Minted once at construction, preserved across
     * every (re-)dispatch and serialized round-trip, fresh only on clone(). Unlike the per-dispatch
     * correlation id (which routes a single return to its slot), this identifies the item, so a late
     * return can be reunited with -- and de-duplicated against -- the live item it belongs to even
     * after it has been resubmitted under a new correlation id.
     * @return This work item's 128-bit lineage id
     */
    [[nodiscard]] SUBMISSION_UUID_TYPE submissionUuid() const noexcept {
        return submission_uuid_.value;
    }
    /**
     * @brief Overwrites the lineage id. Used only to restore a source's identity onto a stand-in copy:
     * a plain clone mints a fresh id, but a copy that stands in for an existing item (a consumer's
     * retained original, a checkpoint restore) must keep the lineage of the item it represents. Not for
     * general use -- the id is otherwise immutable after construction. In particular, the clone a
     * consumer hands out must keep the id it got when it was made: its first half names the process
     * that handed it out, and check-in drops a result whose id names another process.
     * @param uuid The lineage id to stamp onto this work item
     */
    void setSubmissionUuid(const SUBMISSION_UUID_TYPE &uuid) noexcept {
        submission_uuid_.value = uuid;
    }

    /**
     * @brief Sets the courtier per-batch scheduling state. This is transient, server-side-only
     * bookkeeping (not serialized): it lets a networked consumer track, on the item itself, whether
     * the slot is awaiting a client / in flight / done within one dispatch round.
     * @param s The new per-batch dispatch/scheduling state for this work item
     */
    void setDispatchState(DispatchState s) noexcept {
        dispatch_state_ = s;
    }
    /** @brief @return The current per-batch dispatch/scheduling state (see setDispatchState()) */
    [[nodiscard]] DispatchState dispatchState() const noexcept {
        return dispatch_state_;
    }

    /***************************************************************************/
    // Substitutes for failed evaluations (see GBatchOutcome)

    /**
     * @brief Whether the submitter put this item into its slot in place of one whose evaluation
     * failed or went missing: a copy of a successfully evaluated item of the same submission. The
     * submitter sets it (markAsSubstitute()); the consumer clears it when the item is submitted
     * again.
     * A copy of the item does not carry it, and it is not serialized.
     * @return true if this item is a substitute from its last submission
     */
    [[nodiscard]] bool isSubstitute() const noexcept {
        return submission_marks_.substitute;
    }

    /**
     * @brief Marks or unmarks @p item as a substitute (see isSubstitute()). A function beside the
     * class rather than a member, so that it is not offered on this-> in a user's work item.
     * @param item The item
     * @param substitute Whether the item stands in for one whose evaluation failed or went missing
     */
    friend void markAsSubstitute(GProcessable &item, bool substitute) noexcept {
        item.submission_marks_.substitute = substitute;
    }

    /**
     * @brief Says whether the submitter may replace this item by a substitute when its evaluation
     * reports an error. Set by the submitter before the submission (a user such as Geneva's
     * evolutionary algorithm forbids it for its parents, whose slot then is no slot it may fill);
     * kept until it is set again. A copy of the item does not carry it, and it is not serialized.
     * An item that does not come back in time may be replaced all the same: its result can still
     * arrive later.
     * @param substitutable false if an evaluation of this item that reported an error may not be
     *        replaced by a substitute
     */
    void setSubstitutable(bool substitutable) noexcept {
        submission_marks_.not_substitutable = not substitutable;
    }

    /** @brief @return Whether the submitter may replace this item by a substitute (see setSubstitutable()) */
    [[nodiscard]] bool isSubstitutable() const noexcept {
        return not submission_marks_.not_substitutable;
    }

    /***************************************************************************/
    // Whether the content may change in processing (functions beside the class, see above)

    /**
     * @brief Says whether the content of @p item may change while it is processed, and forgets a
     * change recorded before. A consumer calls it for every item at every submission, with
     * GSubmissionPolicy::content_may_change, and sets it back to true when the item is back; it
     * travels with the item to where it is processed. See beforeContentChange_() for its effect.
     * @param item The item, in whatever state (one left begun, too). The call belongs to who submits
     *        the item, never to a processor of it
     * @param may_change false if a change is refused
     */
    friend void setContentMayChange(GProcessable &item, bool may_change) noexcept {
        item.processing_marks_.content_may_change = may_change;
        item.processing_marks_.content_changed = false;
    }
    /** @brief @param item An item @return Whether its content may change while it is processed */
    [[nodiscard]] friend bool contentMayChange(const GProcessable &item) noexcept {
        return item.processing_marks_.content_may_change;
    }
    /**
     * @brief Whether a processing of @p item changed its content since it was submitted (on a
     * client: since it arrived), as far as the functions that changed it say so
     * (beforeContentChange_()). A worker then returns the content, not only the results.
     * @param item An item
     * @return true if a change was recorded
     */
    [[nodiscard]] friend bool contentChanged(const GProcessable &item) noexcept {
        return item.processing_marks_.content_changed;
    }

    /**
     * @brief Marks @p item as in processing until the returned object ends: a step of the lifecycle, or
     * the call of a function that processes the item in place of its process() (GItemProcessorT), so
     * that what that function changes around process() is refused or recorded as well. Calls nest.
     * @param item The item; it outlives the returned object
     * @return The object that ends the mark
     */
    [[nodiscard]] friend auto markInProcessing(GProcessable &item) {
        return Gem::Common::GScopeExitT(
            [&marks = item.processing_marks_,
             outer = std::exchange(item.processing_marks_.running, true)] { marks.running = outer; }
        );
    }

    /***************************************************************************/
    // Timing

    /** @brief @return A tuple of (pre-processing, processing, post-processing) times in seconds */
    [[nodiscard]] std::tuple<double, double, double> processingTimes() const {
        return std::make_tuple(pre_processing_time_, processing_time_, post_processing_time_);
    }

    /***************************************************************************/
    // Error handling

    /**
     * @brief Retrieves and clears the stored exceptions, resetting the processing status.
     * @param ps The desired new processing status to set after extracting the stored exceptions
     * @return The stored error descriptions that were present before clearing
     */
    std::string get_and_clear_exceptions(ProcessingStatus ps = ProcessingStatus::UNPROCESSED) {
        std::string stored_exceptions = stored_error_descriptions_;
        this->set_processing_status(ps);
        return stored_exceptions;
    }

    /** @brief @return The accumulated error descriptions stored during processing */
    [[nodiscard]] std::string storedErrorDescriptions() const {
        return stored_error_descriptions_;
    }

    /***************************************************************************/
    // Retained-state transfer (server-side return reconciliation)

    /**
     * @brief Grafts the retained state of @p original back onto this work item.
     *
     * A work item may hold state that deliberately does not travel on the wire: it stays with the
     * submitter and is written only to a checkpoint or file (see SerWireOmittedPtr). A work item
     * that has made a networked round-trip therefore comes back without it. When a networked
     * consumer reconciles such a return against the originally-submitted item it still holds, it
     * calls this to take that state back from the original, so the submitter's item keeps it across
     * the round-trip. The base retains no such state, so this is a no-op unless a derived class
     * overrides graftRetainedStateFrom_() (a user such as Geneva's GGenome does, for its algorithm
     * scratch).
     * @param original The originally-submitted item supplying the retained state
     */
    void graftRetainedStateFrom(const GProcessable &original) {
        this->graftRetainedStateFrom_(original);
    }

    /***************************************************************************/
    // The processing lifecycle as a transportable record (see GProcessingOutcome).

    /**
     * @brief Snapshots this item's processing lifecycle into a transportable outcome record.
     *
     * Taken on the worker once an evaluation has finished, so the RESULT frame carries the status,
     * error text, timings and routing ids even when the frame ships a small library payload instead of
     * the whole work item.
     * @return The lifecycle snapshot of this work item
     */
    [[nodiscard]] GProcessingOutcome processingOutcome() const {
        return GProcessingOutcome{
            .status = processing_status_,
            .error_descriptions = stored_error_descriptions_,
            .pre_processing_time = pre_processing_time_,
            .processing_time = processing_time_,
            .post_processing_time = post_processing_time_,
            .program_exit_code = program_exit_code_,
            .program_signal = program_signal_,
            .program_output_tail = program_output_tail_,
            .correlation_id = correlation_id_,
            .submission_uuid = submission_uuid_.value
        };
    }

    /**
     * @brief Writes a returned outcome onto this (server-side) work item.
     *
     * The counterpart of processingOutcome(), applied by the consumer to the live slot the return belongs
     * to. The status is assigned directly rather than through set_processing_status(), because this is a
     * remote report of an already-completed evaluation, not a local state transition: the validating
     * setter would reject e.g. PROCESSED -> PROCESSED and would clear the very results the caller is about
     * to write. The item keeps its own lineage id (the consumer checks the outcome's uuid at
     * check-in, but a slot's identity is not redefined by a return); the transient dispatch state
     * is likewise untouched. A begun processing is forgotten: the outcome ends it.
     * @param outcome The lifecycle record reported by the worker
     */
    void applyProcessingOutcome(const GProcessingOutcome &outcome) {
        this->assignStatus_(outcome.status);
        stored_error_descriptions_ = outcome.error_descriptions;
        pre_processing_time_ = outcome.pre_processing_time;
        processing_time_ = outcome.processing_time;
        post_processing_time_ = outcome.post_processing_time;
        program_exit_code_ = outcome.program_exit_code;
        program_signal_ = outcome.program_signal;
        program_output_tail_ = outcome.program_output_tail;
        correlation_id_ = outcome.correlation_id;
    }

    /***************************************************************************/
    // In-place, pointer-preserving return reconciliation (server-side).

    /**
     * @brief Absorbs the computed results + processing lifecycle of a returned item @p src into this
     * work item, keeping this item's own heap address and lineage id.
     *
     * This is the pointer-preserving counterpart of "the returned object becomes the slot": rather
     * than overwriting a batch slot's owning pointer with the deserialized return (which would
     * free the original object and change its address), a networked consumer keeps the
     * originally-submitted object and absorbs only what the worker computed. Address stability lets
     * other parts of the system (e.g. a submitter's per-item prefetch overlapping the processing)
     * hold a snapshot of the batch's addresses across a submission. The lifecycle (status / errors /
     * timing / correlation id) is copied while this item keeps its own stable lineage id; a
     * result-bearing derived class additionally copies its result store, and deliberately keeps its
     * own input data and the state that does not travel on the wire (such a class documents what
     * it keeps).
     *
     * @param src The returned, evaluated item whose results + lifecycle are absorbed into this one
     */
    void absorbResultsFrom(const GProcessable &src) {
        this->absorbResultsFrom_(src);
    }

    /**
     * @brief Replaces this work item's content in place with a deep copy of @p src, keeping this item's
     * heap address (a fresh lineage id is the caller's responsibility -- a refill is a new item).
     *
     * Used by a submitter that fills a failed or outstanding slot with a copy of an evaluated sibling
     * without relocating it (so a concurrent address snapshot stays valid). The base has no content
     * and returns false ("not supported"); a result-bearing derived class overrides it to perform the
     * in-place copy and returns true. A caller that gets false falls back to clone-and-replace.
     *
     * @param src The source item to deep-copy into this one
     * @return true if the in-place content copy was performed; false if unsupported (caller should replace)
     */
    [[nodiscard]] bool loadContentFrom(const GProcessable &src) {
        return this->loadContentFrom_(src);
    }

protected:
    /***************************************************************************/
    /**
     * @brief A function of an item type that changes the content of the item (what its results are
     * computed from) calls this before it changes anything. Outside of processing it does
     * nothing. In processing -- from the start of the pre-processing step to the end of the
     * post-processing step, also between beginProcessing() and completeProcessing(), and on a client
     * during the whole call of its item processor (GItemProcessorT) -- it refuses the
     * change if the submitter demands that the content stays (GSubmissionPolicy::content_may_change
     * is false): the exception leaves the pre- or post-processor that asked for the change, and the
     * item fails as with any exception of its processing. Without that demand it records the change
     * (contentChanged()).
     *
     * Loading another item or an archive into the item calls it for every item type
     * (GTypedProcessableT). It cannot see a change that passes it by: through a const_cast, through a
     * reference or span to the content fetched before the processing and kept, or of a data member
     * whose class does not call it.
     * @param function What changes the content, for the message
     * @throws GException if the change is refused; nothing is changed then
     */
    void beforeContentChange_(std::string_view function) {
        if(not processing_marks_.inProcessing()) {
            return;
        }
        Gem::Common::checkThat(
            processing_marks_.content_may_change,
            function,
            ": the change of a work item in its processing is refused. Its submitter demands that "
            "the content stays as it was submitted (GSubmissionPolicy::content_may_change), since "
            "it takes the results for those of the content it submitted.\n"
            "Let the pre- or post-processor work on a copy (clone()) and leave the item as it is, "
            "or use the processor only with a submitter that allows the change."
        );
        processing_marks_.content_changed = true;
    }

    /***************************************************************************/
    /**
     * @brief The shared processing lifecycle, stated once for every processable item. This is the
     * template method the typed process() entry points (GProcessingContainerT::process, and the
     * process() of another class that derives GTypedProcessableT) wrap: DO_PROCESS precondition,
     * error/result reset, the timed pre -> core -> (guarded) post sequence, exception funneling
     * into EXCEPTION_CAUGHT, and the error epilogue that zeroes the timings, clears the results and
     * raises GProcessingException. The pre-processing step is the preProcess_() hook
     * (beginProcessing() on this class needs it); the other two class-specific steps arrive as
     * callables: @p core the actual evaluation/processing, @p post the post-processing step. The
     * item is marked PROCESSED before post-processing runs -- a post-processor refines an
     * already-EVALUATED item (e.g. by a short refinement) and rejects a dirty one -- and an
     * item that flagged an error (ERROR_FLAGGED) keeps its error status: PROCESSED is never
     * assigned and post-processing is skipped.
     *
     * The lifecycle is the two halves beginProcessingLifecycle_() and
     * completeProcessingLifecycle_() run back to back. An execution environment that evaluates a
     * whole batch at once (a device) runs them apart, through beginProcessing() and the
     * result-bearing class's completeProcessing(): the first half for every item before the batch
     * is built, so the batch holds the pre-processed values, and the second half for every item
     * once the batch's results are in. Results given to an item whose processing was begun so are
     * refused here: they were computed from the values after its pre-processor, which this
     * lifecycle would run again before adopting them.
     *
     * @param context The calling function's identity, used in the error texts
     *        (e.g. "GProcessingContainerT::process()")
     * @param results_given Whether the caller hands in results computed elsewhere (a non-empty
     *        result vector) rather than evaluating the item in @p core
     * @param core A callable running the class-specific evaluation/processing
     * @param post A callable running the class-specific post-processing step
     * @throws GException if @p results_given and the item's processing was begun with
     *         beginProcessing() (the item is left untouched)
     */
    template <typename core_fn_type, typename post_fn_type>
    void runProcessingLifecycle_(
        std::string_view context,
        bool results_given,
        core_fn_type &&core,
        post_fn_type &&post
    ) {
        if(results_given && processing_marks_.begun) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "In " << context << ": Results were given to an item whose processing was"
                << " begun with beginProcessing()." << '\n'
                << "Complete it with completeProcessing() instead; process() would run the"
                << " pre-processor again before adopting results computed after the first run."
                << '\n'
            );
        }
        this->beginProcessingLifecycle_(context);
        this->completeProcessingLifecycle_(
            context,
            0.,
            std::forward<core_fn_type>(core),
            std::forward<post_fn_type>(post)
        );
    }

    /***************************************************************************/
    /**
     * @brief The first half of the processing lifecycle: the DO_PROCESS precondition, the
     * error/result reset and the timed pre-processing step (the preProcess_() hook). On success
     * the item stays DO_PROCESS, is marked as begun and is ready for
     * completeProcessingLifecycle_(); on an error the epilogue of funnelProcessingStep_() applies.
     * A pre-processing step that changes the processing status (e.g. through mark_as_ignorable())
     * fails the processing like any other failing step: the item is not due any more, so neither
     * the evaluation nor PROCESSED may follow.
     *
     * @param context The calling function's identity, used in the error texts
     */
    void beginProcessingLifecycle_(std::string_view context) {
        // We only accept items that are due for processing
        if(ProcessingStatus::DO_PROCESS != processing_status_) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "In " << context << ": Function called while processing_status_ was set to "
                << processing_status_ << '\n'
                << "Expected " << ProcessingStatus::DO_PROCESS << '\n'
            );
        }

        // Clear the error descriptions and nullify the result list
        stored_error_descriptions_.clear();
        this->clearProgramFailure_();
        this->clearStoredResults_();
        processing_marks_.begun = false;

        this->funnelProcessingStep_(context, [this] {
            const Gem::Common::GStopwatch stopwatch;
            this->preProcess_();
            pre_processing_time_ = stopwatch.elapsedSeconds();

            // An error flagged during pre-processing is the funnel's to handle. Any other change
            // of the status means the pre-processing step took the item out of processing.
            if(ProcessingStatus::DO_PROCESS != processing_status_ && not this->has_errors()) {
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "The pre-processing step changed the processing status to "
                    << processing_status_ << "; expected " << ProcessingStatus::DO_PROCESS << '\n'
                );
            }
        });
        processing_marks_.begun = true;
    }

    /***************************************************************************/
    /**
     * @brief The second half of the processing lifecycle: the timed core step, the PROCESSED
     * status, the guarded post-processing step. Only an item whose first half has run (and that
     * is still DO_PROCESS) is accepted. The processing time is @p evaluation_time plus the time of
     * the core step: on a batch path the results were computed elsewhere, in one evaluation of the
     * whole batch, whose time each item of the batch reports.
     *
     * @param context The calling function's identity, used in the error texts
     * @param evaluation_time The time in seconds it took to compute the results elsewhere (0 if
     *        @p core computes them)
     * @param core A callable running the class-specific evaluation/processing
     * @param post A callable running the class-specific post-processing step
     */
    template <typename core_fn_type, typename post_fn_type>
    void completeProcessingLifecycle_(
        std::string_view context,
        double evaluation_time,
        core_fn_type &&core,
        post_fn_type &&post
    ) {
        if(ProcessingStatus::DO_PROCESS != processing_status_ || not processing_marks_.begun) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "In " << context << ": Processing was completed without having been begun"
                << " (processing_status_ is " << processing_status_ << ")" << '\n'
            );
        }
        processing_marks_.begun = false;

        this->funnelProcessingStep_(context, [this, &core, &post, evaluation_time] {
            Gem::Common::GStopwatch stopwatch;
            std::forward<core_fn_type>(core)();

            // The results have now been computed, so the work item is processed. Mark it PROCESSED
            // before post-processing: a post-processor refines an already-EVALUATED item and rejects
            // a dirty one. If processing flagged an error (ERROR_FLAGGED), the error status is left
            // intact and post-processing is skipped.
            const double core_time = stopwatch.elapsedSeconds();
            stopwatch.restart();
            if(not this->has_errors()) {
                processing_status_ = ProcessingStatus::PROCESSED;
                std::forward<post_fn_type>(post)();
            }

            // Make a note of the time needed for each step
            processing_time_ = evaluation_time + core_time;
            post_processing_time_ = stopwatch.elapsedSeconds();
        });
    }

    /***************************************************************************/
    /**
     * @brief The precondition of a result-bearing class's completeProcessing(): results were
     * given (a completion adopts results; it never evaluates the item itself).
     * @param context The calling function's identity, used in the error text
     * @param results_given Whether a non-empty result vector was given
     * @throws GException if @p results_given is false (the item is left untouched)
     */
    static void requireResults_(std::string_view context, bool results_given) {
        if(not results_given) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer() << "In " << context << ": "
                                              << "No results were given" << '\n'
            );
        }
    }

    /***************************************************************************/
    /**
     * @brief Runs one step of the processing lifecycle with its exception funneling and error
     * epilogue: an exception out of @p step sets EXCEPTION_CAUGHT; if the item then has an error
     * (a caught exception or one the user flagged), the timings are zeroed, the results cleared,
     * the error descriptions stored and GProcessingException raised.
     *
     * @param context The calling function's identity, used in the error texts
     * @param step The step to run
     */
    template <typename step_fn_type>
    void funnelProcessingStep_(std::string_view context, step_fn_type &&step) {
        std::string exception_description; // built only when the step throws

        try {
            // A processor may process its item again itself: the outer step goes on afterwards
            const auto in_processing = markInProcessing(*this);
            std::forward<step_fn_type>(step)();
        }
        catch(...) {
            // Let the audience know we had an error, and what is known of a failed program
            processing_status_ = ProcessingStatus::EXCEPTION_CAUGHT;
            this->recordProgramFailure_(std::current_exception());
            std::ostringstream error_description_stream;
            error_description_stream << "In " << context << ":" << '\n'
                                     << "Processing has thrown an exception: "
                                     << Gem::Common::describeException(std::current_exception())
                                     << '\n';
            exception_description = error_description_stream.str();
        }

        if(this->has_errors()) { // Either an exception was caught or the user flagged an error
            // Do some cleanup
            pre_processing_time_ = 0.;
            processing_time_ = 0.;
            post_processing_time_ = 0.;
            processing_marks_.begun = false;

            // Nullify the result list
            this->clearStoredResults_();

            // Store the exceptions for later reference
            if(ProcessingStatus::EXCEPTION_CAUGHT == processing_status_) {
                // Error information added by the user might already be stored in this variable; hence +=
                stored_error_descriptions_ += exception_description;
            }

            throw GProcessingException( // A specific exception type flagging errors during processing
                Gem::Common::GErrorStreamer() << stored_error_descriptions_
            );
        }
    }

    /***************************************************************************/
    /**
     * @brief Assigns a processing status set from outside the processing lifecycle, and with it
     * forgets a begun processing. This is the rule, stated once: an item begun with
     * beginProcessing() is completed with completeProcessing() only while nothing else has set its
     * status in between. Whoever sets it -- an un-submit or new submission, results adopted with
     * markAsProcessedWith(), a returned outcome, a flagged error -- ends the begun processing, so
     * the next completion needs a beginning of its own (it would otherwise skip the pre-processor
     * of the values it completes). The lifecycle's own steps assign the status directly.
     * @param ps The new processing status
     */
    void assignStatus_(ProcessingStatus ps) noexcept {
        processing_status_ = ps;
        processing_marks_.begun = false;
    }

    /**
     * @brief Hook: clears the (result-bearing derived class's) stored results when the processing
     * status is reset. The base has no result store, so the default is a no-op; GTypedProcessableT
     * overrides it to clear its result vector.
     */
    virtual void clearStoredResults_() { /* no result store in the base */
    }

    /**
     * @brief Hook: the pre-processing step of the processing lifecycle -- runs the item's
     * pre-processor, if it has one and pre-processing is allowed. The base has no pre-processor,
     * so the default is a no-op; GTypedProcessableT overrides it.
     */
    virtual void preProcess_() { /* no pre-processor in the base */
    }

    /**
     * @brief Hook: grafts the retained state of @p original back (see graftRetainedStateFrom()). The
     * base retains no such state, so the default is a no-op; a class that retains such state
     * overrides it (a user such as Geneva's GGenome, for its algorithm scratch).
     * @param original The originally-submitted item supplying the retained state
     */
    virtual void graftRetainedStateFrom_([[maybe_unused]] const GProcessable &original) {
        /* no retained state in the base */
    }

    /**
     * @brief Hook behind absorbResultsFrom(): copies the non-generic processing lifecycle (status,
     * errors, timing, correlation id) from @p src into this item while keeping this
     * item's own lineage id (LineageId's copy-assignment keeps the target's value). A result-bearing
     * derived class overrides this to additionally copy its result store (and to keep its input data
     * and the state that does not travel on the wire).
     * @param src The returned item whose lifecycle state is absorbed
     */
    virtual void absorbResultsFrom_(const GProcessable &src) {
        // The demand on the content belongs to this item's submission, not to the return
        const bool may_change = processing_marks_.content_may_change;
        GProcessable::operator=(src);
        processing_marks_.content_may_change = may_change;
    }

    /**
     * @brief Hook behind loadContentFrom(): performs an in-place deep copy of @p src into this item.
     * The base carries no content and cannot, so it returns false; a result-bearing derived class
     * overrides it to copy its full content and returns true.
     * @param src The source item to copy in place
     * @return true if the in-place copy was performed; false in the base (unsupported)
     */
    virtual bool loadContentFrom_([[maybe_unused]] const GProcessable &src) {
        return false;
    }

    /**
     * @brief Lets derived classes flag a custom error condition. Sets the ERROR_FLAGGED status and
     * appends the (non-empty) message to the stored error descriptions.
     * @param error_info An error description (must not be empty; appended to any existing descriptions)
     */
    void force_set_error(const std::string &error_info) {
        if(error_info.empty()) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer() << "Error info is empty" << '\n'
            );
        }
        // There may already be information stored in this variable. Hence we attach via +=
        stored_error_descriptions_ += error_info;
        this->assignStatus_(ProcessingStatus::ERROR_FLAGGED);
    }

    /***************************************************************************/
    // Data -- protected so the result-bearing derived class's process()/etc. can read/write it.

    /**
     * Stable, per-item lineage id. A self-minting value type whose copy/assign/serialize
     * semantics implement "fresh on clone, kept on load, preserved on the wire" -- see Detail::LineageId.
     */
    Detail::LineageId submission_uuid_;

    CORRELATION_ID_TYPE correlation_id_ = CORRELATION_ID_TYPE();

    /**
     * transient: server-side-only per-batch scheduling state of the networked consumers; the wire
     * and a clone never need it (see DispatchState).
     */
    DispatchState dispatch_state_ = DispatchState::NONE;

    double pre_processing_time_ = 0.;  ///< Time needed for pre-processing (seconds)
    double processing_time_ = 0.;      ///< Time needed for the actual processing step (seconds)
    double post_processing_time_ = 0.; ///< Time needed for post-processing (seconds)

    std::string
        stored_error_descriptions_; ///< Stores exceptions that may have occurred during processing
    ProcessingStatus processing_status_ =
        ProcessingStatus::DO_PROCESS; ///< A new item is due: it has no result for its content yet

private:
    /***************************************************************************/
    /**
     * @brief Records what is known of a failed external program, if @p failure is one
     * (Gem::Common::GProgramFailure): its exit status or signal and the end of its output
     * @param failure The exception that ended the processing
     */
    void recordProgramFailure_(const std::exception_ptr &failure) noexcept {
        try {
            std::rethrow_exception(failure);
        }
        catch(const Gem::Common::GProgramFailure &program) {
            using Gem::Common::ProgramEnd;
            if(program.run().end == ProgramEnd::EXITED) {
                program_exit_code_ = program.run().code;
            }
            else if(program.run().end == ProgramEnd::SIGNALLED) {
                program_signal_ = program.run().code;
            }
            program_output_tail_ = program.outputTail();
        }
        // NOLINTNEXTLINE(bugprone-empty-catch): any other failure has no program to record
        catch(...) {
        }
    }

    /** @brief Forgets what was recorded of a failed external program */
    void clearProgramFailure_() noexcept {
        program_exit_code_.reset();
        program_signal_.reset();
        program_output_tail_.clear();
    }

    /// A failed external program: its exit status, if it exited (not set: not known)
    std::optional<int> program_exit_code_;
    std::optional<int> program_signal_; ///< A failed external program: the signal that ended it
    std::string program_output_tail_;   ///< A failed external program: the end of its output

    /**
     * transient: the marks of a failed evaluation belong to the slot of one submission; never
     * copied to a clone (see Detail::SubmissionMarks).
     */
    Detail::SubmissionMarks submission_marks_;

    /**
     * Whether the item is in processing, may change there and did (see Detail::ProcessingMarks). Only
     * the submitter's demand is serialized; the rest belongs to one processing in this process. begun
     * is set when the first half of the processing lifecycle has run, until the second half starts or
     * the status is set from outside the lifecycle (assignStatus_()).
     */
    Detail::ProcessingMarks processing_marks_;
};

/**
 * @brief Marks or unmarks an item as a substitute (see GProcessable::isSubstitute()); declared here
 * so that a qualified call finds it
 */
void markAsSubstitute(GProcessable &item, bool substitute) noexcept;
/** @brief Says whether an item's content may change in processing (see the friend of GProcessable) */
void setContentMayChange(GProcessable &item, bool may_change) noexcept;
/** @brief Whether an item's content may change in processing (see the friend of GProcessable) */
[[nodiscard]] bool contentMayChange(const GProcessable &item) noexcept;
/** @brief Whether an item's content changed in processing (see the friend of GProcessable) */
[[nodiscard]] bool contentChanged(const GProcessable &item) noexcept;

/******************************************************************************/
/**
 * A function that processes one work item in place of the item's own process(). A client can be
 * given one (GBaseClientT::setItemProcessor()); processWorkFrame() calls it for an item that is
 * due. The function must leave the item processed or flagged, as process() does. The item is in
 * processing for the whole call: what the function changes before or after process() is refused or
 * recorded as a change by a pre- or post-processor is (GProcessable::beforeContentChange_()). It
 * takes results computed on a copy with absorbResultsFrom() or markAsProcessedWith(); loading the
 * copy into the item is a change of its content.
 *
 * @tparam processable_type The type of the work item
 */
template <typename processable_type>
using GItemProcessorT = Gem::Common::GMoveOnlyFunctionT<void(processable_type &) const>;

/******************************************************************************/
/**
 * @brief What a consumer requires of the items it distributes, and all it knows of them: an item
 * is a GProcessable (its status and lifecycle), processes itself (process()), and can be copied --
 * by a clone() that yields an owning pointer, or by its copy constructor (a refill, a copy shipped
 * to a client; see GBaseConsumerT::clone_item_()). That it travels over the wire is said by its
 * serialization and its registration with Weft (GEM_REGISTER_ARCHIVABLE), which a C++ concept
 * cannot see. The consumer providers and the launcher (courtier/GLauncherT.hpp) are constrained
 * by it.
 *
 * @tparam processable_type The item type
 */
template <typename processable_type>
concept ProcessableItem =
    std::derived_from<processable_type, GProcessable> && requires(processable_type &item) {
        item.process();
    } && (std::copy_constructible<processable_type> || requires(const processable_type &item) {
        { item.clone() } -> std::convertible_to<std::unique_ptr<processable_type>>;
    });

/******************************************************************************/

} /* namespace Gem::Courtier */
