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
#include <string>

// Geneva headers
#include "courtier/gpu/GGPUKernelSpec.hpp"

namespace Gem::Courtier::GPU {

/******************************************************************************/
/**
 * The GPU consumer framework -- the device-programming-model abstraction.
 *
 * This is the "different technical content" layer: one interface, one implementation per device model
 * (GCUDABackend when its toolkit is present). The GPU consumer is device-only. The consumer
 * marshals a whole batch into flat host buffers (via GGPUEvaluableI) and hands them to a backend,
 * which uploads, launches the kernel ONCE over the whole batch (bulk submission), and downloads the
 * per-item results. All backends share this API; they differ only in how they acquire and run the
 * kernel.
 *
 * scalar_type (default double) is the parameter/result flat-buffer
 * element type and thus the device ABI element type: float for the FP32 device speedup, double for
 * parity.
 *
 * @tparam scalar_type The parameter/result flat-buffer element and device ABI type (default double)
 */
template <typename scalar_type = double>
class GGPUDeviceBackendI {
public:
    /** @brief The virtual destructor. */
    virtual ~GGPUDeviceBackendI() = default;

    /**
     * @brief Selects the device and acquires the kernel described by @p spec (runtime-compiles a
     * source file, or loads a prebuilt module). Called once before the first evaluate(). A source
     * kernel is compiled with every one of the spec's definitions; a backend that cannot pass them
     * on (a prebuilt module) refuses a spec that has any, since a kernel compiled without them may
     * silently compute a default.
     *
     * @param spec The kernel specification (device id, kernel path/entry, launch geometry)
     */
    virtual void initialize(const KernelSpec &spec) = 0;

    /**
     * @brief Evaluates a whole batch in one launch. @p params is n_items * dim row-major scalar_type;
     * @p pconst is an opaque problem-constant blob; writes n_items scalar_type into @p results_out.
     * @p threads_per_item is the launch geometry: 1 is one thread per item, in blocks of the
     * configured size; more launches one block of exactly @p threads_per_item threads per item
     * (GGPUEvaluableI::parallelWorkPerItem()).
     *
     * @param params Pointer to the flattened parameter buffer (n_items * dim, row-major)
     * @param n_items Number of work items in the batch
     * @param dim Number of parameters per item
     * @param pconst Pointer to the opaque problem-constant blob (may be ignored by a kernel)
     * @param pconst_size Size in bytes of the problem-constant blob
     * @param results_out Output buffer receiving n_items result values
     * @param threads_per_item Requested intra-item parallelism (1 == one thread per item)
     * @param shared_memory_per_block The dynamic shared memory of each block, in bytes (0 == none;
     *        GGPUEvaluableI::sharedMemoryPerBlock())
     * @param scratch_bytes_per_item The device memory of each item for the kernel's own use, in
     *        bytes (0 == none; GGPUEvaluableI::scratchBytesPerItem())
     */
    virtual void evaluate(
        const scalar_type *params,
        int n_items,
        int dim,
        const std::byte *pconst,
        std::size_t pconst_size,
        scalar_type *results_out,
        int threads_per_item,
        std::size_t shared_memory_per_block,
        std::size_t scratch_bytes_per_item
    ) = 0;

    /**
     * @brief The items the device evaluates at once (one "wave") with the kernel acquired by
     * initialize(), launched with @p threads_per_item threads per item and
     * @p shared_memory_per_block bytes of dynamic shared memory per block: the blocks resident on
     * all multiprocessors together (the kernel's occupancy) times the threads of a block, divided
     * by the threads of an item. A batch larger than that is evaluated in several waves. The
     * default, 0, stands for a backend that cannot tell.
     *
     * @param threads_per_item The intra-item parallelism of the launch (as in evaluate())
     * @param shared_memory_per_block The dynamic shared memory of each block, in bytes
     * @return The items of one wave; 0 if unknown
     */
    [[nodiscard]] virtual std::size_t itemsPerWave(
        [[maybe_unused]] int threads_per_item,
        [[maybe_unused]] std::size_t shared_memory_per_block
    ) const {
        return 0;
    }

    /**
     * @brief The most threads a block of a launch of the kernel acquired by initialize() may have
     * on this device, so the consumer can refuse more threads per item before the launch. The
     * default, 0, stands for a backend that cannot tell.
     *
     * @return The threads a block may hold; 0 if unknown
     */
    [[nodiscard]] virtual int maxThreadsPerBlock() const {
        return 0;
    }

    /**
     * @brief A short human-readable backend name (for logging).
     * @return The backend's name
     */
    [[nodiscard]] virtual std::string name() const = 0;
};

/******************************************************************************/

} /* namespace Gem::Courtier::GPU */
