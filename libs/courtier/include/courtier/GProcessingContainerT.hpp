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
#include <cstddef>
#include <string_view>
#include <type_traits>
#include <vector>

// Boost headers go here
// Geneva headers go here
#include "common/GArchiveNamed.hpp" // archiveNamedBase (the named base emitter)
#include "courtier/GProcessable.hpp"
#include "courtier/GTypedProcessableT.hpp" // the typed half: result store and pre-/post-processors

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The generic, self-contained base for a consumer-submittable work item: the typed half
 * (GTypedProcessableT) plus the process() orchestration around the user's process_() hook.
 *
 * GProcessable carries the non-generic processing lifecycle (status / routing / timing), and
 * GTypedProcessableT the typed result store and the pre-/post-processors; neither has a process(),
 * so neither is by itself a submittable work item. This class adds the missing piece: the process()
 * orchestration (timing, the configured pre-/post-processors, error/exception handling around the
 * user's process_() hook) -- i.e. the full contract the courtier consumers require of an item they
 * evaluate. Derive this (CRTP-style, passing yourself as processable_type) to make your own type
 * runnable on any courtier consumer; re-implement the pure virtual process_() and make the derived
 * class serializable so it travels on the networked transports. The transports archive an item
 * through a pointer to processable_type by value, so the derived class is declared final (weft
 * refuses such a pointer to a polymorphic class that is not final).
 *
 * This base depends on nothing above courtier, which keeps the courtier consumer/transport
 * machinery testable on its own: the work items of courtier's test support
 * (libs/courtier/tests/support: GDemoProcessingContainers) derive this and are what courtier's
 * tests submit. A work item that needs a processing of its own derives GTypedProcessableT instead
 * and supplies its own process() (a user such as Geneva's GGenome does).
 *
 * @tparam processable_type The concrete type deriving GProcessingContainerT (CRTP)
 * @tparam processing_result_type The result type of the process_ call; should be copyable
 */
template <typename processable_type, typename processing_result_type>
    requires (!std::is_void_v<processing_result_type>)
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): no move assignment, on purpose
class GProcessingContainerT : public GTypedProcessableT<processable_type, processing_result_type> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;

    /** @brief The typed half this class derives */
    using typed_base = GTypedProcessableT<processable_type, processing_result_type>;

    /**
     * @brief Serialises the typed half; this class adds no data of its own.
     * @tparam archive_type The GArchive codec type
     * @param ar The archive to (de)serialise with
     * @param version The (unused) serialization version number
     */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamedBase<typed_base>(ar, "GTypedProcessableT", *this);
    }

    ///////////////////////////////////////////////////////////////////////

public:
    /***************************************************************************/
    /**
     * @brief Initialization with the number of stored results
     *
     * @param n_stored_results The number of result slots to allocate (each default-initialized)
     */
    explicit GProcessingContainerT(std::size_t n_stored_results)
      : typed_base(n_stored_results) { /* nothing */
    }

    /***************************************************************************/
    // Copy and move: the typed half copies its member list (deep-cloning the processors) and
    // moves member-wise at construction (it has no move assignment); this class adds no data. The class is abstract (process_() is pure).
    GProcessingContainerT(GProcessingContainerT const &) = default;
    GProcessingContainerT(GProcessingContainerT &&) noexcept = default;
    GProcessingContainerT &operator=(GProcessingContainerT const &) = default;
    ~GProcessingContainerT() override = default;

    /***************************************************************************/
    /**
     * Perform the actual processing steps. Post-processing may refine the
     * processed item further (e.g. by a short refinement). The amount of time
     * needed for processing is measured for logging purposes. Where one of the
     * processing functions throws an exception, the function will store the
     * necessary exception information locally and rethrow the exception.
     * Note that user-defined processing- and post-processing functions need
     * to make sure to set the results (be it main- or secondary results) of the
     * process()-call. This function has no way to ensure that this is the case.
     *
     * @param res_vec Allows to inject an external evaluation, handed to process_(). Results
     *        computed after a beginProcessing() are refused here: they belong to
     *        completeProcessing().
     * @return The first result of the processing calls
     */
    processing_result_type process(
        const std::vector<processing_result_type> &res_vec = std::vector<processing_result_type>()
    ) {
        // The full lifecycle (precondition, reset, timed pre -> core -> guarded post, exception
        // funneling, error epilogue) is stated once, on GProcessable::runProcessingLifecycle_.
        this->runProcessingLifecycle_(
            "GProcessingContainerT<processable_type>::process()",
            not res_vec.empty(),
            [this, &res_vec] { this->process_(res_vec); },
            [this] { this->postProcess_(); }
        );

        // This part of the code is only reached on success (the lifecycle throws on any error)
        return this->storedResults().at(0);
    }

    /***************************************************************************/
    /**
     * @brief Completes the processing begun with GProcessable::beginProcessing(), with the
     * results computed for this item since (e.g. by a device, for a whole batch at once): the
     * part of process(res_vec) after the pre-processor -- process_(res_vec), PROCESSED, the
     * post-processor. The processing time is @p evaluation_time plus the time of process_().
     *
     * @param res_vec The results computed for this item, handed to process_(); must not be empty
     * @param evaluation_time The time in seconds it took to compute @p res_vec (on a batch path
     *        the evaluation of the whole batch)
     * @return The first result after processing
     * @throws GException if @p res_vec is empty or the processing was not begun (the item is
     *         left untouched)
     * @throws GProcessingException as process() does
     */
    processing_result_type completeProcessing(
        const std::vector<processing_result_type> &res_vec,
        double evaluation_time = 0.
    ) {
        static constexpr std::string_view CONTEXT =
            "GProcessingContainerT<processable_type>::completeProcessing()";
        GProcessable::requireResults_(CONTEXT, not res_vec.empty());
        this->completeProcessingLifecycle_(
            CONTEXT,
            evaluation_time,
            [this, &res_vec] { this->process_(res_vec); },
            [this] { this->postProcess_(); }
        );

        // This part of the code is only reached on success (the lifecycle throws on any error)
        return this->storedResults().at(0);
    }

protected:
    /***************************************************************************/
    /**
     * @brief The default constructor. It is only needed for (de-)serialization purposes.
     * We want to enforce the specification of the number of results
     * in derived classes. Protected, so that a derived class can have a defaulted
     * default constructor.
     */
    GProcessingContainerT() = default;

private:
    /***************************************************************************/
    /**
     * @brief Allows derived classes to specify the tasks to be performed for this object
     * @param res_vec An externally injected evaluation result vector, empty if none was injected
     */
    virtual void process_(const std::vector<processing_result_type> &res_vec) = 0;
};

/******************************************************************************/

} /* namespace Gem::Courtier */
