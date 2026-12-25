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

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard headers go here
#include <algorithm>
#include <concepts>
#include <cstddef>
#include <memory>
#include <tuple>
#include <type_traits>
#include <vector>

// Boost headers go here
// Geneva headers go here
#include "common/GArchiveNamed.hpp" // archiveNamedBase (the named base emitter)
#include "common/GChecks.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GMemberReflectionT.hpp" // makeMember / loadMembers / serializeMembers
#include "common/GSerializableFunctionObjectT.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GProcessable.hpp" // the non-generic processing-lifecycle base

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The typed half of a courtier work item: GProcessable plus a typed result store and the
 * typed pre-/post-processors.
 *
 * GProcessable (the base) carries what is independent of what an item computes: the processing
 * status, the errors, the routing ids and the timing. This class adds what depends on the item's
 * type and its result type: the result store (one or more processing_result_type values), the
 * pre- and post-processors with their vetoes, and the GProcessable hooks bound to them (clearing
 * the results on a status reset, the pre-processing step, the results of an absorbed return).
 *
 * It has no process(). A class that derives it supplies the orchestration: courtier's
 * GProcessingContainerT does so for any item whose processing is the user's process_() hook; a
 * class with a processing of its own derives this class directly (a user such as Geneva's GGenome
 * does).
 *
 * @tparam processable_type The concrete type deriving GTypedProcessableT (CRTP)
 * @tparam processing_result_type The type of a stored result; should be copyable
 */
template <typename processable_type, typename processing_result_type>
    requires (!std::is_void_v<processing_result_type>)
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): no move assignment, on purpose
class GTypedProcessableT : public GProcessable {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;

    /**
     * @brief The single declaration of this class's members, from which serialize() and the copy
     * operations are derived (the pre-/post-processors are deep-cloned on copy).
     * @return A tuple of named member references
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("pre_processing_disabled_", self.pre_processing_disabled_),
            Gem::Common::makeMember("post_processing_disabled_", self.post_processing_disabled_),
            Gem::Common::makeCloneableMember("pre_processor_ptr_", self.pre_processor_ptr_),
            Gem::Common::makeCloneableMember("post_processor_ptr_", self.post_processor_ptr_),
            Gem::Common::makeMember("stored_results_cnt_", self.stored_results_cnt_)
        );
    }

    /**
     * @brief Serialises the lifecycle base, then the result store and the pre-/post-processors
     * with their vetoes.
     * @tparam archive_type The GArchive codec type
     * @param ar The archive to (de)serialise with
     * @param version The (unused) serialization version number
     */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        if constexpr(archive_type::is_loading) {
            this->beforeContentChange_("Loading an archive into a work item");
        }
        Gem::Common::archiveNamedBase<GProcessable>(ar, "GProcessable", *this);
        Gem::Common::serializeMembers(ar, this->localMembers_());
    }

    ///////////////////////////////////////////////////////////////////////

public:
    using payload_type = processable_type;
    using result_type = processing_result_type;

    /***************************************************************************/
    /**
     * @brief The copy constructor
     *
     * @param cp Another GTypedProcessableT object to be copied
     */
    GTypedProcessableT(GTypedProcessableT const &cp)
      : GProcessable(cp) { // the non-generic lifecycle state (status, errors, counters, timing)
        Gem::Common::loadMembers(this->localMembers_(), cp.localMembers_());
    }

    /***************************************************************************/
    /**
     * @brief Copy assignment: assigns the lifecycle base and copies the member list, as the copy
     * constructor does. It is the first step of loading a whole item into another one, so it is
     * where a load in processing is refused or recorded (beforeContentChange_()).
     *
     * @param cp Another GTypedProcessableT object whose data is copied into this one
     * @return A reference to this object
     * @throws GException if the item is in processing and may not change; nothing is changed then
     */
    GTypedProcessableT &operator=(GTypedProcessableT const &cp) {
        if(this != &cp) {
            this->beforeContentChange_("Loading another item into a work item");
            GProcessable::operator=(cp); // the non-generic lifecycle state
            Gem::Common::loadMembers(this->localMembers_(), cp.localMembers_());
        }
        return *this;
    }

    /***************************************************************************/
    // Move construction: a defaulted member-wise move is correct and noexcept here. The result store
    // and the pre-/post-processors have their ownership transferred rather than being deep-copied as
    // the copy operations do. There is no move assignment: an assignment from a temporary is the copy
    // assignment above, which may be refused. So an item type that defaults a move assignment of its
    // own does not declare it noexcept.
    GTypedProcessableT(GTypedProcessableT &&) noexcept = default;

    ~GTypedProcessableT() override = default;

    /***************************************************************************/
    /**
     * @brief Sets the vector of stored results to a given collection and marks the object as
     * processed
     *
     * @param result_cnt The new result vector (must match the configured number of stored results)
     * @return The first stored result after the assignment
     */
    processing_result_type
    markAsProcessedWith(std::vector<processing_result_type> const &result_cnt) {
        Gem::Common::checkThat(
            result_cnt.size() == stored_results_cnt_.size(),
            "Vector dimensions do not fit: ",
            result_cnt.size(),
            " / ",
            stored_results_cnt_.size()
        );

        stored_results_cnt_ = result_cnt;
        stored_error_descriptions_.clear();
        // Mark as processed; a begun processing is over
        this->assignStatus_(ProcessingStatus::PROCESSED);

        return this->stored_results_cnt_.at(0);
    }

    /***************************************************************************/
    /**
     * @brief Retrieval of a stored result. It does not allow modifications of its return value
     * and throws if the PROCESSED flag is not set.
     *
     * @param id The id of the stored result to be returned
     * @return The stored result at position id
     */
    [[nodiscard]] processing_result_type storedResult(std::size_t id = 0) const {
        if(not this->is_processed()) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "Tried to" << '\n'
                << "retrieve stored result while the PROCESSED flag was not set" << '\n'
            );
        }

        return stored_results_cnt_.at(id);
    }

    /***************************************************************************/
    /**
     * @brief Read-only retrieval of the whole result store (no PROCESSED-flag precondition, unlike
     * storedResult()), used to carry results across a return reconciliation.
     *
     * @return The result store
     */
    [[nodiscard]] const std::vector<processing_result_type> &storedResults() const noexcept {
        return stored_results_cnt_;
    }

    /***************************************************************************/
    /**
     * @brief Allows to retrieve the number of results: the number of result slots, and for a
     * work item that evaluates, the number of results its evaluation returns
     *
     * @return The number of result slots held by this object
     */
    [[nodiscard]] std::size_t numberOfResults() const noexcept {
        return stored_results_cnt_.size();
    }

    /***************************************************************************/
    /**
     * @brief Allows to check whether any user-defined pre-processing before the processing step
     * may occur. This may alter the item's data.
     *
     * @return true if pre-processing is currently allowed, false if it has been vetoed
     */
    [[nodiscard]] bool mayBePreProcessed() const noexcept {
        return not pre_processing_disabled_;
    }

    /***************************************************************************/
    /**
     * @brief Allow or prevent pre-processing (used by a pre-processor that processes the item
     * again itself, to prevent recursive pre-processing). Once a veto exists, no pre-processing
     * will occur until the veto is lifted.
     *
     * @param veto true to disable (veto) pre-processing, false to allow it
     */
    void vetoPreProcessing(bool veto) noexcept {
        pre_processing_disabled_ = veto;
    }

    /***************************************************************************/
    /**
     * @brief Allows to register a pre-processor object
     *
     * The item owns the object, as with registerPostProcessor().
     *
     * @param pre_processor_ptr The pre-processor function object to register (ignored if empty)
     */
    void registerPreProcessor(
        std::unique_ptr<Gem::Common::GSerializableFunctionObjectT<processable_type>>
            pre_processor_ptr
    ) {
        if(pre_processor_ptr) {
            pre_processor_ptr_ = std::move(pre_processor_ptr);
        }
    }

    /**
     * @brief Whether a pre-processor would run when @p item is processed: one is registered and not
     * vetoed. A consumer keeps a copy of such an item for a retry (GBaseConsumerT::processBatch()).
     * @param item The item @return true if so
     */
    [[nodiscard]] friend bool hasActivePreProcessor(const GTypedProcessableT &item) noexcept {
        return item.mayBePreProcessed() && item.pre_processor_ptr_;
    }

    /***************************************************************************/
    /**
     * @brief Allows to check whether any user-defined post-processing after the processing step
     * may occur. This may alter the item's data. It matters, e.g., when a post-processor submits
     * work of its own (a refinement of the item).
     *
     * A post-processor runs where the item is evaluated. In the client of a networked consumer it may
     * submit to the process consumer, which is then the client process's own. A consumer that evaluates
     * in the submitter's process (threads, batch) refuses such a submission with a GException, and the
     * item fails: the evaluation would wait for itself. There a post-processor needs another consumer,
     * or evaluates its items itself.
     *
     * @return true if post-processing is currently allowed, false if it has been vetoed
     */
    [[nodiscard]] bool mayBePostProcessed() const noexcept {
        return not post_processing_disabled_;
    }

    /***************************************************************************/
    /**
     * @brief Allow or prevent post-processing (used by a post-processor that processes the item
     * again itself, to prevent recursive post-processing). Once a veto exists, no post-processing
     * will occur until the veto is lifted.
     *
     * @param veto true to disable (veto) post-processing, false to allow it
     */
    void vetoPostProcessing(bool veto) noexcept {
        post_processing_disabled_ = veto;
    }

    /***************************************************************************/
    /**
     * @brief Allows to register a post-processor object
     *
     * The item owns the object: items are processed in parallel, and each calls its own. Several
     * items that need the same processor get a clone() of it each. A copy of an item has a processor
     * of its own.
     *
     * @param post_processor_ptr The post-processor function object to register (ignored if empty)
     */
    void registerPostProcessor(
        std::unique_ptr<Gem::Common::GSerializableFunctionObjectT<processable_type>>
            post_processor_ptr
    ) {
        if(post_processor_ptr) {
            post_processor_ptr_ = std::move(post_processor_ptr);
        }
    }

    /***************************************************************************/
    /**
     * @brief The registered post-processor, to look at. A submitter uses this to
     * decide whether to veto post-processing on this work item, so the work item needs no
     * knowledge of the submitter.
     *
     * @return The registered post-processor, owned by this item and valid until another one is
     * registered, it is cleared or the item is destroyed or assigned to; nullptr if none is registered
     */
    [[nodiscard]] const Gem::Common::GSerializableFunctionObjectT<processable_type> *
    postProcessor() const noexcept {
        return post_processor_ptr_.get();
    }

    /***************************************************************************/
    /**
     * @brief Removes any registered post-processor. Used by a post-processor on the copy it processes
     * further, so that the items it submits for that carry no post-processor and cannot recurse into
     * further post-processing.
     */
    void clearPostProcessor() noexcept {
        post_processor_ptr_.reset();
    }

protected:
    /***************************************************************************/
    /**
     * @brief The default constructor (one result slot). Protected: the class is a base only.
     */
    GTypedProcessableT() = default;

    /***************************************************************************/
    /**
     * @brief Initialization with the number of stored results
     *
     * @param n_stored_results The number of result slots to allocate (each default-initialized)
     */
    explicit GTypedProcessableT(std::size_t n_stored_results)
      : stored_results_cnt_(n_stored_results, processing_result_type()) { /* nothing */
    }

    /***************************************************************************/
    /**
     * @brief Retrieval of a stored result that allows modifications of its return value.
     *
     * @param id The id (position) of the stored result to be returned
     * @return A modifiable reference to the stored result at position id
     */
    processing_result_type &modifyStoredResult(std::size_t id = 0) {
        return stored_results_cnt_.at(id);
    }

    /***************************************************************************/
    /**
     * @brief Sets the number of results. This should happen prior to any operation with this
     * object (a problem with several results calls it in its constructor, or wherever it learns
     * the number); it may invalidate results already stored.
     *
     * @param n_results The number of results
     * @param new_val A value to be copied into new positions when the vector is increased
     */
    void setNumberOfResults(std::size_t n_results, processing_result_type const &new_val) {
        stored_results_cnt_.resize(n_results, new_val);
    }
    /** @brief The number of results is a count: a floating-point number does not compile */
    void setNumberOfResults(std::floating_point auto, processing_result_type const &) = delete;

    /***************************************************************************/
    /**
     * @brief Sets the number of results, default-initializing new positions. This should happen
     * prior to any operation with this object; it may invalidate results already stored.
     *
     * @param n_results The number of results
     */
    void setNumberOfResults(std::size_t n_results) {
        stored_results_cnt_.resize(n_results, processing_result_type());
    }
    /** @brief The number of results is a count: a floating-point number does not compile */
    void setNumberOfResults(std::floating_point auto) = delete;

    /***************************************************************************/
    /**
     * @brief Registers a result at its id (its position in the result store). It is called from
     * inside the processing.
     *
     * @param id The id (position) at which to store the result
     * @param r The result value to store at position id
     */
    void registerResult(std::size_t id, const processing_result_type &r) {
        stored_results_cnt_.at(id) = r;
    }

    /***************************************************************************/
    /**
     * @brief Replaces the whole result store without touching the processing status (unlike
     * markAsProcessedWith(), which sets PROCESSED). Used to carry results across a return
     * reconciliation, where the status is set separately from the returned lifecycle.
     *
     * @param results The result store to install
     */
    void setStoredResults(const std::vector<processing_result_type> &results) {
        stored_results_cnt_ = results;
    }

    /***************************************************************************/
    /**
     * @brief The two vetoes as compare-only member descriptors, for a derived class whose compared
     * identity includes them. They are serialized and loaded by this class; a derived class lists
     * these descriptors in its own member list only so that its compare() sees them.
     *
     * @return A tuple of two named member references (not serialized, compared)
     */
    template <typename self_type>
    auto vetoMembersForCompare_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeTransientMember(
                "pre_processing_disabled_",
                self.pre_processing_disabled_
            ),
            Gem::Common::makeTransientMember(
                "post_processing_disabled_",
                self.post_processing_disabled_
            )
        );
    }

    /***************************************************************************/
    /**
     * @brief Runs the registered post-processor, if post-processing is both permitted for this
     * object and configured. It resets nothing -- the permission flags are the caller's. The
     * orchestration of a derived class calls it as the lifecycle's post-processing step.
     */
    void postProcess_() {
        if(this->mayBePostProcessed() && post_processor_ptr_) {
            (*post_processor_ptr_)(dynamic_cast<processable_type &>(*this));
        }
    }

    /***************************************************************************/
    /**
     * @brief In-place return reconciliation (see GProcessable::absorbResultsFrom): copies the
     * processing lifecycle (via the base) plus the result store from @p src, keeping this item's own
     * lineage id. A derived class that computes more than the results overrides it and calls it.
     *
     * @param src The returned, evaluated item whose results + lifecycle are absorbed into this one
     */
    void absorbResultsFrom_(const GProcessable &src) override {
        GProcessable::absorbResultsFrom_(
            src
        ); // status / errors / timing / routing, keeping our lineage id
        if(const auto *p = dynamic_cast<const GTypedProcessableT *>(&src); p != nullptr) {
            stored_results_cnt_ = p->stored_results_cnt_;
        }
    }

private:
    /***************************************************************************/
    /**
     * @brief Bridges the GProcessable status machine to the result store: when a status reset
     * clears stored results, GProcessable calls this hook, which resets every stored result to a
     * default-constructed value.
     */
    void clearStoredResults_() override {
        std::ranges::fill(stored_results_cnt_, processing_result_type());
    }

    /***************************************************************************/
    /**
     * @brief Runs the registered pre-processor, if pre-processing is both permitted for this object
     * and configured. It resets nothing -- the permission flags are the caller's. (The GProcessable
     * hook of the lifecycle's pre-processing step. It is final: a member of that name in a derived
     * class would otherwise replace the registered pre-processor without a word.)
     */
    void preProcess_() final {
        if(this->mayBePreProcessed() && pre_processor_ptr_) {
            (*pre_processor_ptr_)(dynamic_cast<processable_type &>(*this));
        }
    }

    /***************************************************************************/
    // Data -- the result store and the (typed) pre-/post-processors. The non-generic lifecycle state
    // (status, errors, routing ids, dispatch-scheduling, timing) lives on the GProcessable base.

    bool pre_processing_disabled_ = false;  ///< Whether pre-processing was disabled entirely
    bool post_processing_disabled_ = false; ///< Whether post-processing was disabled entirely

    std::unique_ptr<Gem::Common::GSerializableFunctionObjectT<processable_type>>
        pre_processor_ptr_; ///< Actions to be performed before processing
    std::unique_ptr<Gem::Common::GSerializableFunctionObjectT<processable_type>>
        post_processor_ptr_; ///< Actions to be performed after processing

    std::vector<processing_result_type> stored_results_cnt_ = std::vector<processing_result_type>(
        1,
        processing_result_type()
    ); ///< The results stored by this object
};

/******************************************************************************/

} /* namespace Gem::Courtier */
