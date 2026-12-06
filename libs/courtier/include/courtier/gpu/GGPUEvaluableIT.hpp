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

// Standard headers
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace Gem::Courtier::GPU {

/******************************************************************************/
/**
 * The problem-specific marshalling interface, generic in the processable type. Logically a
 * Gem::Courtier consumer helper (the GPU consumer derives from GBaseConsumerT), so it lives in
 * Gem::Courtier::GPU with NO dependency on a library above courtier. The concrete marshallers live
 * with the item types they serve, not here.
 *
 * The GPU consumer owns the device plumbing; the problem owns how a batch of items becomes flat device
 * buffers and how device results are written back. The GPU consumer is DEVICE-ONLY: it never evaluates
 * on the host -- a CPU run uses the work item's own process() through a CPU consumer (e.g.
 * --consumer threads), not this marshaller.
 *
 * ABI: parameters are row-major, one row of `dim` scalar_type per item (params[i*dim + j] = parameter
 * j of item i); the kernel writes one result scalar_type per item. problemConstants() is an opaque
 * byte blob the kernel also receives (function id, target image, ...), uploaded once per launch.
 *
 * scalar_type defaults to double, so GGPUEvaluableIT<MyProblem> is unchanged from before; pass float as
 * the second argument (GGPUEvaluableIT<MyProblem, float>) for an FP32 device path.
 *
 * The processing of an item on this path is the item's processing lifecycle split in two around the
 * device evaluation, so the device path keeps the contract of a CPU consumer's process():
 *  - flatten() BEGINS each item's processing (item->beginProcessing(): the DO_PROCESS check and the
 *    item's pre-processor) before it reads the item's values, so the device evaluates the
 *    pre-processed values. A pre-processor must not change the item's dimension.
 *  - scatter() COMPLETES each item still due with the results computed for it
 *    (item->completeProcessing(results, evaluation_time): adoption of the results, PROCESSED, the
 *    post-processor). It does not write results back through process(results): that would run the
 *    pre-processor a second time, and process() refuses an item whose processing was begun.
 *  - An item whose processing fails (beginProcessing() or completeProcessing() throws
 *    GProcessingException) keeps the failure recorded on it and fails alone; the others of the
 *    batch are completed, and the consumer's reconciliation applies the submission policy.
 * A base class for a family of item types may implement both for its derived marshallers to
 * delegate to (a user such as Geneva's GBaseGPUMarshallerT does).
 *
 * @tparam processable_type The work-item type a batch is composed of
 * @tparam scalar_type The flat-buffer element type for parameters and results (double for parity, float for FP32); defaults to double
 */
template <typename processable_type, typename scalar_type = double>
class GGPUEvaluableIT {
public:
    using item_ptr = std::unique_ptr<processable_type>;

    /** @brief The virtual destructor. */
    virtual ~GGPUEvaluableIT() = default;

    /**
     * @brief The number of scalar_type values one item flattens to -- i.e. its geometry. The GPU
     * consumer evaluates a batch as a uniform row-major [n_items * dim] grid, so every item in a batch
     * MUST report the same dimension; the consumer validates this before flatten() and rejects a
     * non-uniform batch. (The GPU consumer keeps its bulk-batch capability and simply enforces a uniform
     * geometry rather than coping with mixed geometries in one launch.)
     * @param item The item whose flattened parameter count is queried
     * @return The number of scalar_type values this item flattens to
     */
    [[nodiscard]] virtual std::size_t itemDimension(const item_ptr &item) const = 0;

    /**
     * @brief Begins every item's processing and flattens its (pre-processed) parameters into a
     * row-major buffer of n_items * dim scalar_type, where dim == itemDimension(item) is the same
     * for every item (the consumer has validated this before; see the class comment for the
     * processing rule).
     * @param items The batch span of items to flatten
     * @param params_out Output buffer filled row-major with n_items * dim scalar_type (parameter j of item i at index i*dim + j)
     */
    virtual void
    flatten(std::span<const item_ptr> items, std::vector<scalar_type> &params_out) const = 0;

    /**
     * @brief Optional opaque constants the kernel needs. Default: none.
     * @return The problem-constant byte blob handed to the kernel (empty by default)
     */
    [[nodiscard]] virtual std::vector<std::byte> problemConstants() const {
        return {};
    }

    /**
     * @brief The preprocessor definitions the kernel source is compiled with, one "NAME" or
     * "NAME=VALUE" each (NVRTC's -D), for a choice the problem makes once per run and the kernel
     * should know at compile time (e.g. which of several measures it computes), so that the other
     * choices cost the kernel nothing. Asked once, when the consumer acquires the kernel on its
     * first dispatch; a consumer built around a backend its caller supplies does not ask, and the
     * caller passes them in the KernelSpec it initializes that backend with. Default: none. A
     * prebuilt module (.ptx/.cubin) cannot take definitions; the backend refuses it when there are
     * any.
     * @return The definitions (empty by default)
     */
    [[nodiscard]] virtual std::vector<std::string> kernelDefinitions() const {
        return {};
    }

    /**
     * @brief Whether problemConstants() is the same on every call (e.g. a fixed target image). When
     * true (the default) the consumer builds the blob ONCE and the backend uploads it to the device
     * ONCE, instead of rebuilding/re-uploading it for every batch. Override to false only if the
     * constants genuinely change between batches.
     * @return true if the problem constants are invariant across batches; false to rebuild/re-upload each batch
     */
    [[nodiscard]] virtual bool problemConstantsStatic() const {
        return true;
    }

    /**
     * @brief Completes every item's processing with its result, leaving it PROCESSED -- or
     * failed, with the failure recorded on it -- for the courtier reconciliation (see the class
     * comment for the processing rule).
     * @param items The batch span of items to write results into
     * @param results The per-item result values produced by the device evaluation (one per item, in batch order)
     * @param evaluation_time The time in seconds the device took to evaluate the whole batch; each
     *        item reports it as its processing time (plus the time of its own completion)
     */
    virtual void scatter(
        std::span<const item_ptr> items,
        const std::vector<scalar_type> &results,
        double evaluation_time
    ) const = 0;

    /**
     * @brief How many GPU threads cooperate on ONE item (intra-item / pixel-level parallelism).
     * The default 1 means one thread per item, launched in blocks of the configured size
     * (block_x; good when the batch is large -- thousands of items already saturate the GPU). A
     * value > 1 adds parallelism WITHIN each item, for a small batch of heavy items: the backend
     * launches ONE BLOCK PER ITEM of exactly this many threads (grid = n_items, the configured
     * block_x does not apply). The kernel finds its item in blockIdx.x, lets each thread compute
     * a part of it, and joins the parts inside the block in a fixed order (no atomics), so an item
     * gets the same value at every launch; see the Mona Lisa kernels of the example cuda-worker.
     * The consumer refuses, before the launch, more threads than a block of the kernel may hold
     * on the device.
     * @return The number of GPU threads to cooperate on a single item (>= 1)
     */
    [[nodiscard]] virtual int parallelWorkPerItem() const {
        return 1;
    }

    /**
     * @brief The dynamic shared memory each block of a launch gets, in bytes: the kernel declares
     * it as an `extern __shared__` array, sized for the batch's item geometry rather than for the
     * largest geometry the kernel could serve, so that more blocks fit on a multiprocessor. The
     * default 0 is a kernel without dynamic shared memory. A launch gets at most 48 KB per block;
     * the consumer refuses more before the launch.
     * @param dim The number of scalar_type values per item of the batch (itemDimension())
     * @return The bytes of dynamic shared memory per block
     */
    [[nodiscard]] virtual std::size_t sharedMemoryPerBlock([[maybe_unused]] std::size_t dim) const {
        return 0;
    }

    /**
     * @brief The device memory each item of a launch gets for its own use, in bytes: for a kernel
     * whose result needs intermediate data of an item that is larger than the shared memory of a
     * block (e.g. an image at several resolutions). The backend hands the kernel one buffer of
     * n_items times this many bytes and the bytes per item (the two kernel arguments after
     * threads_per_item); item i owns the bytes from i times the bytes per item on. The contents
     * are undefined at the start of a launch. The default 0 is a kernel without such memory; a
     * kernel need not declare the two arguments then.
     * @param dim The number of scalar_type values per item of the batch (itemDimension())
     * @return The bytes of device memory per item
     */
    [[nodiscard]] virtual std::size_t scratchBytesPerItem([[maybe_unused]] std::size_t dim) const {
        return 0;
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier::GPU */
