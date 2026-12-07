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
#include <string>
#include <vector>

namespace Gem::Courtier::Batch {

/******************************************************************************/
/**
 * @brief What a CUDA kernel asks of the problem besides the packed batch. A marshaller whose
 * kernel needs any of it implements this interface beside GEvaluationMarshallerIT; the CUDA
 * backend asks for it once, when it is initialized, and uses the defaults below for a marshaller
 * that does not implement it. The marshaller interface itself names no backend's needs.
 */
class GCUDAKernelNeedsI { // NOLINT(cppcoreguidelines-special-member-functions)
public:
    /** @brief The (defaulted) destructor */
    virtual ~GCUDAKernelNeedsI() = default;

    /**
     * @brief The preprocessor definitions the kernel source is compiled with, one "NAME" or
     * "NAME=VALUE" each (NVRTC's -D), for a choice the problem makes once per run and the kernel
     * should know at compile time (e.g. which of several measures it computes), so that the other
     * choices cost the kernel nothing. Asked once, when the backend acquires the kernel. Default:
     * none. A prebuilt module (.ptx/.cubin) cannot take definitions; the backend refuses it when
     * there are any.
     * @return The definitions (empty by default)
     */
    [[nodiscard]] virtual std::vector<std::string> kernelDefinitions() const {
        return {};
    }

    /**
     * @brief How many GPU threads cooperate on ONE item (intra-item parallelism). The default 1
     * means one thread per item, launched in blocks of the configured size (block_x; good when the
     * batch is large -- thousands of items already saturate the GPU). A value > 1 adds parallelism
     * WITHIN each item, for a small batch of heavy items: the backend launches ONE BLOCK PER ITEM
     * of exactly this many threads (grid = n_items, the configured block_x does not apply). The
     * kernel finds its item in blockIdx.x, lets each thread compute a part of it, and joins the
     * parts inside the block in a fixed order (no atomics), so an item gets the same value at every
     * launch. The backend refuses, before the launch, more threads than a block of the kernel may
     * hold on the device.
     * @return The number of GPU threads to cooperate on a single item (>= 1)
     */
    [[nodiscard]] virtual int parallelWorkPerItem() const {
        return 1;
    }

    /**
     * @brief The dynamic shared memory each block of a launch gets, in bytes: the kernel declares
     * it as an `extern __shared__` array, sized for the batch's item dimension rather than for the
     * largest dimension the kernel could serve, so that more blocks fit on a multiprocessor. The
     * default 0 is a kernel without dynamic shared memory. A launch gets at most 48 KB per block;
     * the backend refuses more before the launch.
     * @param dim The number of values per item of the batch (itemDimension())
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
     * @param dim The number of values per item of the batch (itemDimension())
     * @return The bytes of device memory per item
     */
    [[nodiscard]] virtual std::size_t scratchBytesPerItem([[maybe_unused]] std::size_t dim) const {
        return 0;
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier::Batch */
