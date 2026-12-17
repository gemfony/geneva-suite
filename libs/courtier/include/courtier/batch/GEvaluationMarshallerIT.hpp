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

// Standard headers
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Geneva headers
#include "common/GCommonHelperFunctions.hpp" // GProgramResult
#include "courtier/GCourtierEnums.hpp"       // ProcessingStatus
#include "courtier/GProcessable.hpp"

namespace Gem::Courtier::Batch {

/******************************************************************************/
/**
 * @brief How a call of an external program that failed as a whole ended: its exit status or the
 * signal that ended it, and the last lines of its output -- what an item that the call failed
 * carries into its slot's outcome (failProcessing())
 */
struct GFailedCall {
    Gem::Common::GProgramResult run; ///< How the program ended
    std::string output_tail;         ///< The last lines of its output
};

/******************************************************************************/
/**
 * @brief The buffers of one batch, in both directions: what the marshaller packed, and where the
 * evaluation backend writes. The consumer owns the buffers; a backend reads the parameters and the
 * constants and writes the results and the failures, and never sees an item.
 * @tparam scalar_type The element of the parameters and the results (float or double)
 */
template <typename scalar_type>
struct BatchView {
    /// n_items * dim values, row-major: parameter j of item i at i * dim + j
    std::span<const scalar_type> parameters;
    std::size_t n_items = 0;              ///< The items of the batch
    std::size_t dim = 0;                  ///< The values of one item
    std::span<const std::byte> constants; ///< The problem constants (may be empty)
    /// n_items * n_results values, row-major: result k of item i at i * n_results + k
    std::span<scalar_type> results;
    std::size_t n_results = 1; ///< The results of one item (its evaluation criteria)
    /**
     * One reason per item, all empty when the batch reaches the backend: the backend writes the
     * reason why it could not evaluate an item and leaves the others empty. Such an item fails
     * alone; the others are completed with their results.
     */
    std::span<std::string> failures;
    /**
     * Where a backend whose call of an external program failed as a whole records how it ended
     * (not owned; null: the consumer keeps no such record). The items the call failed carry it.
     */
    std::optional<GFailedCall> *failed_call = nullptr;

    /**
     * @brief The record of a failed call, if the backend wrote one
     * @return It, or null
     */
    [[nodiscard]] const GFailedCall *failedCall() const noexcept {
        return failed_call != nullptr && failed_call->has_value() ? &**failed_call : nullptr;
    }
};

/******************************************************************************/
/**
 * @brief The untyped base of every marshaller: what an evaluation backend sees of the problem in
 * GEvaluationBackendIT::initialize(). A backend that needs more of the problem than the packed
 * batch asks for its own interface there (a user such as the CUDA backend asks for
 * GCUDAKernelNeedsI), so this base names no backend's needs.
 */
class GMarshallerBase { // NOLINT(cppcoreguidelines-special-member-functions)
public:
    /** @brief The (defaulted) destructor */
    virtual ~GMarshallerBase() = default;
};

/******************************************************************************/
/**
 * @brief The problem's side of the evaluation of a whole batch at once: packs a batch of items into
 * one flat buffer for an evaluation backend and unpacks the backend's results into the items. The
 * batch consumer (GBatchConsumerT) moves the buffers between the two; the marshaller never
 * evaluates, and the backend never sees an item. It is generic in the item type, so the concrete
 * marshallers live with the item types they serve.
 *
 * The processing of an item on this path is the item's processing lifecycle split in two around
 * the evaluation of the batch, so it keeps the contract of a consumer that processes items one by
 * one:
 *  - pack() begins each item's processing (item->beginProcessing(): the DO_PROCESS check and the
 *    item's pre-processor) before it reads the item's values, so the backend evaluates the
 *    pre-processed values. A pre-processor must not change the item's dimension.
 *  - unpack() completes each item still due: with its failure, if the backend wrote one
 *    (failProcessing()), otherwise with its results (item->completeProcessing(results,
 *    evaluation_time): adoption of the results, PROCESSED, the post-processor). It does not write
 *    results back through process(results): that would run the pre-processor a second time, and
 *    process() refuses an item whose processing was begun.
 *  - An item whose processing fails (beginProcessing() or completeProcessing() throws
 *    GProcessingException, or the backend wrote a failure for it) keeps the failure recorded on it
 *    and fails alone; the others of the batch are completed, and the consumer's reconciliation
 *    applies the submission policy.
 * A base class for a family of item types may implement both for its derived marshallers to
 * delegate to (a user such as Geneva's GGenomeMarshallerT does).
 *
 * @tparam processable_type The work-item type a batch is composed of
 * @tparam scalar_type The element of the parameters and the results (float or double)
 */
template <typename processable_type, typename scalar_type>
class GEvaluationMarshallerIT : public GMarshallerBase {
public:
    using item_ptr = std::unique_ptr<processable_type>;
    using item_type = processable_type; ///< The item type, for a provider that builds the consumer
    using value_type = scalar_type;     ///< The scalar, for a provider that builds the consumer

    /**
     * @brief The number of scalar_type values one item packs to. The consumer evaluates a batch as
     * one row-major [n_items * dim] buffer, so every item of a batch must report the same
     * dimension; the consumer refuses a batch that does not.
     * @param item The item whose packed parameter count is queried
     * @return The number of scalar_type values this item packs to
     */
    [[nodiscard]] virtual std::size_t itemDimension(const item_ptr &item) const = 0;

    /**
     * @brief The number of results the evaluation of one item yields (its evaluation criteria).
     * Every item of a batch must report the same number; the consumer refuses a batch that does
     * not.
     * @param item The item whose number of results is queried
     * @return The number of results of the item
     */
    [[nodiscard]] virtual std::size_t resultsPerItem(const item_ptr &item) const = 0;

    /**
     * @brief Begins every item's processing and packs its (pre-processed) parameters into a
     * row-major buffer of n_items * dim scalar_type, where dim == itemDimension(item) is the same
     * for every item (the consumer has checked this before; see the class comment for the
     * processing rule).
     * @param items The batch to pack
     * @param parameters Filled row-major with n_items * dim values (parameter j of item i at
     *        i * dim + j)
     */
    virtual void
    pack(std::span<const item_ptr> items, std::vector<scalar_type> &parameters) const = 0;

    /**
     * @brief Completes every item's processing with its results, or with its failure, leaving it
     * PROCESSED -- or failed, with the failure recorded on it -- for the courtier reconciliation
     * (see the class comment for the processing rule).
     * @param items The batch the results belong to (in order)
     * @param batch The evaluated batch: batch.results holds n_results values per item, and a
     *        non-empty batch.failures[i] says why item i could not be evaluated
     * @param evaluation_time The time in seconds the backend took to evaluate the whole batch; each
     *        item reports it as its processing time (plus the time of its own completion)
     */
    virtual void unpack(
        std::span<const item_ptr> items,
        const BatchView<scalar_type> &batch,
        double evaluation_time
    ) const = 0;

    /**
     * @brief Optional opaque constants the backend needs besides the parameters (a function id, a
     * target image). Default: none.
     * @return The problem constants (empty by default)
     */
    [[nodiscard]] virtual std::vector<std::byte> problemConstants() const {
        return {};
    }

    /**
     * @brief Whether problemConstants() is the same on every call (e.g. a fixed target image).
     * When true (the default) the consumer builds the constants once, instead of for every batch,
     * and a backend may keep them where it evaluates. Override to false only if the constants
     * change between batches.
     * @return true if the problem constants are the same for every batch
     */
    [[nodiscard]] virtual bool problemConstantsStatic() const {
        return true;
    }
};

/******************************************************************************/
/**
 * @brief Ends the begun processing of an item that the backend could not evaluate, as an
 * exception out of its evaluation would end it: the item is left EXCEPTION_CAUGHT with @p reason
 * recorded among its error descriptions, without results, and fails alone. An item that is not
 * due any more (its processing failed before) is left as it is.
 * @param item The item, its processing begun with beginProcessing()
 * @param reason Why the backend could not evaluate it (not empty)
 * @param evaluation_time The time in seconds the evaluation of the whole batch took
 * @param call How a call of an external program that failed as a whole ended (BatchView::
 *        failedCall()), carried into the item's outcome as an external evaluation's is; null: none
 */
inline void failProcessing(
    GProcessable &item,
    const std::string &reason,
    double evaluation_time,
    const GFailedCall *call = nullptr
) {
    if(not item.is_due_for_processing()) {
        return;
    }
    GProcessingOutcome outcome = item.processingOutcome();
    if(call != nullptr) {
        using Gem::Common::ProgramEnd;
        if(call->run.end == ProgramEnd::EXITED) {
            outcome.program_exit_code = call->run.code;
        }
        else if(call->run.end == ProgramEnd::SIGNALLED) {
            outcome.program_signal = call->run.code;
        }
        outcome.program_output_tail = call->output_tail;
    }
    outcome.status = ProcessingStatus::EXCEPTION_CAUGHT;
    outcome.error_descriptions += "In the evaluation of a batch:\n" + reason + '\n';
    outcome.processing_time = evaluation_time;
    outcome.post_processing_time = 0.;
    item.applyProcessingOutcome(outcome);
}

/******************************************************************************/

} /* namespace Gem::Courtier::Batch */
