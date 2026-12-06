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
#include <string>

// Geneva headers
#include "courtier/gpu/GGPUDeviceBackendIT.hpp"

namespace Gem::Courtier::GPU {

/******************************************************************************/
/**
 * CUDA device backend. It acquires the kernel at RUN TIME: a `.cu` source file from the config is
 * compiled with NVRTC to PTX and loaded through the CUDA driver API; a prebuilt `.ptx`/`.cubin` is
 * loaded directly. The whole batch is uploaded and evaluated in one cuLaunchKernel (bulk). All CUDA
 * types are hidden behind a pimpl so this header pulls in no CUDA headers.
 *
 * Compiled only when a CUDA toolkit was found at configure time (see the courtier GPU CMakeLists).
 *
 * @tparam scalar_type The flat-buffer element type for parameters and results (double for full parity, float for FP32 device speed); defaults to double
 */
template <typename scalar_type = double>
class GCUDABackendT final : public GGPUDeviceBackendIT<scalar_type> {
public:
    /** @brief Default constructor; creates the pimpl. The CUDA context/module are built in initialize(). */
    GCUDABackendT();
    /** @brief Destructor; releases the CUDA context/module held by the pimpl. */
    ~GCUDABackendT() override;

    GCUDABackendT(const GCUDABackendT &) = delete;
    GCUDABackendT &operator=(const GCUDABackendT &) = delete;

    /**
     * @brief Acquires the kernel described by @p spec (NVRTC-compile a .cu source, or load a prebuilt .ptx/.cubin) and prepares the CUDA context for launches.
     */
    void initialize(const KernelSpec &spec) override;
    /**
     * @brief Uploads the whole batch, launches the kernel once, and reads the per-item results back.
     */
    void evaluate(
        const scalar_type *params,
        int n_items,
        int dim,
        std::span<const std::byte> pconst,
        scalar_type *results_out,
        int threads_per_item,
        std::size_t shared_memory_per_block,
        std::size_t scratch_bytes_per_item
    ) override;
    /**
     * @brief The items one wave of the device holds, from the kernel's occupancy at this launch
     * geometry (cuOccupancyMaxActiveBlocksPerMultiprocessor).
     */
    [[nodiscard]] std::size_t
    itemsPerWave(int threads_per_item, std::size_t shared_memory_per_block) const override;
    /**
     * @brief The most threads a block of a launch of the kernel may have on the device
     * (CU_FUNC_ATTRIBUTE_MAX_THREADS_PER_BLOCK, which also counts the kernel's registers).
     */
    [[nodiscard]] int maxThreadsPerBlock() const override;
    /** @brief A short backend identifier (the name of BackendKind::CUDA, "CUDA"), used for logging and selection. */
    [[nodiscard]] std::string name() const override;

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

/******************************************************************************/

} /* namespace Gem::Courtier::GPU */
