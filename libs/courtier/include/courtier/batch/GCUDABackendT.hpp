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
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>

// Geneva headers
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "courtier/GCourtierEnums.hpp" // CUDA_BACKEND_CONFIG_FILE, CUDA_BACKEND_NAME
#include "courtier/batch/GCUDABackendConfig.hpp"
#include "courtier/batch/GCUDAKernelNeedsI.hpp"
#include "courtier/batch/GEvaluationBackendIT.hpp"

namespace Gem::Courtier::Batch {

/******************************************************************************/
/// The dynamic shared memory a block of a CUDA launch gets at most (without an opt-in to more)
inline constexpr std::size_t CUDA_MAX_SHARED_MEMORY_PER_BLOCK = std::size_t{48} * 1024;

/******************************************************************************/
/**
 * @brief Refuses, before the launch, a launch geometry the device cannot run: more threads per
 * item (one block per item) than a block of the kernel may hold on the device, or more dynamic
 * shared memory per block than a launch gets. Needs no device: the CUDA backend calls it with the
 * numbers of its kernel.
 * @param threads_per_item The threads of an item (GCUDAKernelNeedsI::parallelWorkPerItem())
 * @param shared_memory_per_block The dynamic shared memory of each block, in bytes
 * @param max_threads_per_block The most threads a block of the kernel may hold (0: unknown)
 * @throws GException if the device cannot run the launch
 */
inline void checkCudaLaunch(
    int threads_per_item,
    std::size_t shared_memory_per_block,
    int max_threads_per_block
) {
    if(max_threads_per_block > 0 && threads_per_item > max_threads_per_block) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The marshaller asks for " << threads_per_item << " threads per item (one block),"
            << " but a block of this kernel holds at most " << max_threads_per_block << '\n'
        );
    }
    if(shared_memory_per_block > CUDA_MAX_SHARED_MEMORY_PER_BLOCK) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The marshaller asks for " << shared_memory_per_block << " bytes of shared memory"
            << " per block, more than the " << CUDA_MAX_SHARED_MEMORY_PER_BLOCK
            << " bytes a launch gets" << '\n'
        );
    }
}

/**
 * @brief The warning about a batch larger than the items the device evaluates at once with the
 * kernel: such a batch takes several waves, so a smaller batch would cost proportionally less
 * time. Needs no device: the CUDA backend calls it with the wave of its kernel, and warns once in
 * its life.
 * @param n_items The items of the batch
 * @param items_per_wave The items the device evaluates at once (0: unknown)
 * @param backend_name The name of the backend, for the text
 * @return The warning; empty if the batch fits one wave or the wave is unknown
 */
[[nodiscard]] inline std::string
cudaWaveWarning(std::size_t n_items, std::size_t items_per_wave, std::string_view backend_name) {
    if(items_per_wave == 0 || n_items <= items_per_wave) {
        return {};
    }
    return std::format(
        "GCUDABackendT: population {} needs {} waves of {} candidates\n(the candidates the '{}' "
        "device evaluates at once with this kernel); a population of at most {} is evaluated in "
        "one wave. Reported once.\n",
        n_items,
        (n_items + items_per_wave - 1) / items_per_wave,
        items_per_wave,
        backend_name,
        items_per_wave
    );
}

/******************************************************************************/
/**
 * @brief The CUDA evaluation backend. It acquires the kernel at run TIME: a `.cu` source file from
 * its configuration file (CUDA_BACKEND_CONFIG_FILE) is compiled with NVRTC to PTX and loaded
 * through the CUDA driver API; a prebuilt `.ptx`/`.cubin` is loaded directly. The whole batch is
 * uploaded and evaluated in one cuLaunchKernel, and the results of every item are read back. What
 * the kernel asks of the problem besides the batch (definitions, threads per item, shared memory,
 * device memory per item) comes from the marshaller's GCUDAKernelNeedsI, asked for once in
 * initialize(). All CUDA types are hidden behind a pimpl, so this header pulls in no CUDA headers.
 *
 * The kernel's arguments are `(const scalar_type *params, int n_items, int dim, const unsigned char
 * *pconst, int pconst_size, scalar_type *results, int threads_per_item, unsigned char *scratch,
 * unsigned long long scratch_bytes_per_item, int n_results)`; a kernel may end its list after any
 * of them. It writes result k of item i at results[i * n_results + k]. A kernel of one result per
 * item need not declare n_results; for several results per item a kernel that does not declare it
 * is refused (the driver tells the arguments a kernel declares). What it writes for an item without a
 * value is said at GEvaluationBackendIT::evaluate().
 *
 * Built only when a CUDA toolkit was found at configure time; it then joins the backend registry
 * under CUDA_BACKEND_NAME for both scalars when the library is loaded.
 *
 * @tparam scalar_type The element of the parameters and the results (double for full parity,
 *         float for FP32 device speed)
 */
template <typename scalar_type>
class GCUDABackendT final : public GEvaluationBackendIT<scalar_type> {
public:
    /** @brief A backend that reads its configuration from @p config_file in initialize() */
    explicit GCUDABackendT(
        std::filesystem::path config_file = std::filesystem::path(CUDA_BACKEND_CONFIG_FILE)
    );
    /** @brief Destructor; releases the CUDA context/module held by the pimpl. */
    ~GCUDABackendT() override;

    GCUDABackendT(const GCUDABackendT &) = delete;
    GCUDABackendT &operator=(const GCUDABackendT &) = delete;

    /**
     * @brief Reads the configuration file, asks the marshaller for its GCUDAKernelNeedsI (the
     * defaults if it has none) and acquires the kernel (acquireKernel()).
     */
    void initialize(const GMarshallerBase &marshaller) override;
    /**
     * @brief Acquires the kernel described by @p spec (NVRTC-compile a .cu source with the
     * definitions of @p needs, or load a prebuilt .ptx/.cubin) and prepares the CUDA context for
     * launches; @p needs is kept and asked for the geometry of each launch.
     */
    void acquireKernel(const KernelSpec &spec, const GCUDAKernelNeedsI &needs);
    /**
     * @brief Uploads the whole batch, launches the kernel once, and reads the per-item results back.
     */
    void evaluate(const BatchView<scalar_type> &batch) override;
    /**
     * @brief The items one wave of the device holds, from the kernel's occupancy at this launch
     * geometry (cuOccupancyMaxActiveBlocksPerMultiprocessor).
     */
    [[nodiscard]] std::size_t
    itemsPerWave(int threads_per_item, std::size_t shared_memory_per_block) const;
    /**
     * @brief The most threads a block of a launch of the kernel may have on the device
     * (CU_FUNC_ATTRIBUTE_MAX_THREADS_PER_BLOCK, which also counts the kernel's registers).
     */
    [[nodiscard]] int maxThreadsPerBlock() const;
    /** @brief The name the backend is registered under, CUDA_BACKEND_NAME */
    [[nodiscard]] std::string name() const override;

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

/******************************************************************************/

} /* namespace Gem::Courtier::Batch */
