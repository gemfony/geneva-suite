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

// Standard headers
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

// CUDA driver API + NVRTC (runtime kernel compilation). No CUDA runtime (cudart) is needed: the
// whole flow -- context, memory, module load and launch -- uses the driver API in one context. The
// driver API is reached through GCUDADriver, which loads the driver library at run time.
#include <cuda.h>
#include <nvrtc.h>

// Geneva headers
#include "GCUDADriver.hpp"
#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GSettings.hpp"
#include "courtier/batch/GCUDABackendT.hpp"

namespace Gem::Courtier::Batch {

namespace {

/// The position of the kernel's argument n_results in its list (see GCUDABackendT)
constexpr std::size_t N_RESULTS_ARGUMENT = 9;

/**
 * @brief Throws a GException if a CUDA driver call failed.
 * @param r The result code returned by the CUDA driver call
 * @param what A short label describing the operation, included in the error message
 */
void cuCheck(CUresult r, const char *what) {
    if(r != CUDA_SUCCESS) {
        const char *name = nullptr;
        const char *desc = nullptr;
        cudaDriver().getErrorName(r, &name);
        cudaDriver().getErrorString(r, &desc);
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "GCUDABackendT: CUDA driver error in " << what << ": " << (name ? name : "?")
            << " -- " << (desc ? desc : "?") << '\n'
        );
    }
}

/**
 * @brief Throws a GException if an NVRTC call failed (optionally appending the build log).
 * @param r The result code returned by the NVRTC call
 * @param what A short label describing the operation, included in the error message
 * @param log Optional NVRTC build log to append to the error message
 */
void nvrtcCheck(nvrtcResult r, const char *what, const std::string &log = {}) {
    if(r != NVRTC_SUCCESS) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "GCUDABackendT: NVRTC error in " << what << ": " << nvrtcGetErrorString(r) << '\n'
            << (log.empty() ? std::string{} : ("NVRTC build log:\n" + log + "\n"))
        );
    }
}

/**
 * @brief Holds a context current on the calling thread for a scope: pushes it when constructed and
 * pops it when destroyed, on every exit path, so that a driver call that fails in between leaves
 * the thread's context stack as it was. No test sees the stack: the driver table carries no call
 * that reports its depth.
 */
class GCurrentContext {
public:
    /**
     * @brief Pushes @p context
     * @param context The context to make current
     * @param what The label of the push in an error message
     */
    GCurrentContext(CUcontext context, const char *what) {
        cuCheck(cudaDriver().ctxPushCurrent(context), what);
    }
    /** @brief Pops the context (a failed pop cannot be reported from a destructor) */
    ~GCurrentContext() {
        CUcontext popped = nullptr;
        cudaDriver().ctxPopCurrent(&popped);
    }

    GCurrentContext(const GCurrentContext &) = delete;
    GCurrentContext(GCurrentContext &&) = delete;
    GCurrentContext &operator=(const GCurrentContext &) = delete;
    GCurrentContext &operator=(GCurrentContext &&) = delete;
};

/** @brief Destroys an NVRTC program: the deleter of the program's owner */
struct NvrtcProgramDeleter {
    /** @brief Destroys @p program @param program The program */
    void operator()(nvrtcProgram program) const {
        nvrtcDestroyProgram(&program);
    }
};

/**
 * @brief Compiles a .cu source with NVRTC for the compute capability of a device.
 * @param drv The CUDA driver
 * @param device The device
 * @param path The path of the source
 * @param definitions The preprocessor definitions ("NAME" or "NAME=VALUE"), each passed as -D
 * @return The PTX
 */
std::string compiledPtx(
    const GCUDADriver &drv,
    CUdevice device,
    const std::string &path,
    const std::vector<std::string> &definitions
) {
    const std::string src = Gem::Common::loadTextDataFromFile(path);

    int major = 0;
    int minor = 0;
    cuCheck(
        drv.deviceGetAttribute(&major, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, device),
        "cuDeviceGetAttribute(major)"
    );
    cuCheck(
        drv.deviceGetAttribute(&minor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, device),
        "cuDeviceGetAttribute(minor)"
    );
    const std::string arch =
        "--gpu-architecture=compute_" + std::to_string(major) + std::to_string(minor);

    nvrtcProgram prog = nullptr;
    nvrtcCheck(
        nvrtcCreateProgram(&prog, src.c_str(), path.c_str(), 0, nullptr, nullptr),
        "nvrtcCreateProgram"
    );
    // Owns the program: it is destroyed on every way out, an NVRTC call that fails after the
    // compilation included
    const std::unique_ptr<std::remove_pointer_t<nvrtcProgram>, NvrtcProgramDeleter> program_owner(
        prog
    );
    std::vector<std::string> options{arch, "--std=c++17"};
    for(const std::string &definition : definitions) {
        options.push_back("-D" + definition);
    }
    std::vector<const char *> opts;
    opts.reserve(options.size());
    for(const std::string &option : options) {
        opts.push_back(option.c_str());
    }
    const nvrtcResult cr = nvrtcCompileProgram(prog, static_cast<int>(opts.size()), opts.data());
    std::size_t log_size = 0;
    nvrtcGetProgramLogSize(prog, &log_size);
    std::string log(log_size, '\0');
    if(log_size > 1) {
        nvrtcGetProgramLog(prog, log.data());
    }
    nvrtcCheck(cr, "nvrtcCompileProgram", log);
    std::size_t ptx_size = 0;
    nvrtcCheck(nvrtcGetPTXSize(prog, &ptx_size), "nvrtcGetPTXSize");
    std::string ptx(ptx_size, '\0');
    nvrtcCheck(nvrtcGetPTX(prog, ptx.data()), "nvrtcGetPTX");
    return ptx;
}

} // namespace

/******************************************************************************/

template <typename scalar_type>
struct GCUDABackendT<scalar_type>::Impl {
    std::filesystem::path config_file; ///< The configuration file, read in initialize()
    KernelSpec spec;                   ///< The kernel and its launch block size
    /**
     * What the kernel asks of the problem: the marshaller's, or the defaults. Observed, not owned:
     * the marshaller outlives the backend's use of it.
     */
    const GCUDAKernelNeedsI *needs = nullptr;
    bool several_waves_reported = false; ///< Whether the wave warning was given
    CUdevice device = 0;
    CUcontext context = nullptr;
    CUmodule module = nullptr;
    CUfunction kernel = nullptr;
    int n_multiprocessors = 0;       ///< The device's multiprocessors, for the size of a wave
    int max_threads_per_block = 0;   ///< The most threads a block of the kernel may have
    bool declares_n_results = false; ///< Whether the kernel declares its argument n_results

    /**
     * @brief The threads of a block of a launch: @p threads_per_item when an item has more than
     * one (one block per item), otherwise the configured block size (256 when it is 0).
     * @param threads_per_item The threads of an item (at least 1)
     * @return The threads of a block
     */
    [[nodiscard]] unsigned int blockThreads(int threads_per_item) const {
        if(threads_per_item > 1) {
            return static_cast<unsigned int>(threads_per_item);
        }
        return spec.block_x > 0 ? spec.block_x : CUDA_BACKEND_BLOCK_X;
    }

    // Device buffers, grown lazily to fit the largest batch seen.
    //
    // The "device pointer + host-side capacity, grown on demand" pair is written a second time in
    // hap (GCUDARng's d_buf_ / d_words_). That duplication is deliberate: courtier and hap share no
    // CUDA layer, and a common facility for it would carry a driver-API dependency across a library
    // boundary that otherwise has none -- for six lines of bookkeeping each. If a third site ever
    // appears, or the two libraries grow a shared CUDA layer for other reasons, revisit it there.
    CUdeviceptr d_params = 0;
    CUdeviceptr d_pconst = 0;
    CUdeviceptr d_results = 0;
    CUdeviceptr d_scratch = 0; // the items' memory for the kernel's own use
    std::size_t cap_params = 0;
    std::size_t cap_pconst = 0;
    std::size_t cap_results = 0;
    std::size_t cap_scratch = 0;

    // The problem-constant blob on the device, as the host last sent it: an unchanged blob (e.g. a
    // fixed target image) is not sent again. Compared by content, not by its address: a caller's
    // new blob may come to lie where an earlier one was freed.
    std::vector<std::byte> last_pconst;

    Impl() = default;
    // The device resources are released once, by the one owner
    Impl(const Impl &) = delete;
    Impl(Impl &&) = delete;
    Impl &operator=(const Impl &) = delete;
    Impl &operator=(Impl &&) = delete;

    ~Impl() {
        if(context) {
            const GCUDADriver &drv = cudaDriver(); // loaded already, or there would be no context
            drv.ctxPushCurrent(context);
            if(d_params) {
                drv.memFree(d_params);
            }
            if(d_pconst) {
                drv.memFree(d_pconst);
            }
            if(d_results) {
                drv.memFree(d_results);
            }
            if(d_scratch) {
                drv.memFree(d_scratch);
            }
            if(module) {
                drv.moduleUnload(module);
            }
            CUcontext popped = nullptr;
            drv.ctxPopCurrent(&popped);
            drv.devicePrimaryCtxRelease(device);
        }
    }

    /**
     * @brief Ensures a device buffer is at least @p need bytes, reallocating (growing) if too small.
     * @param buf The device pointer to the buffer; freed and re-allocated in place if grown
     * @param cap The current capacity (in bytes) of @p buf; updated to the new capacity on growth
     * @param need The required minimum size in bytes
     */
    void ensure(CUdeviceptr &buf, std::size_t &cap, std::size_t need) {
        if(need <= cap) {
            return;
        }
        const GCUDADriver &drv = cudaDriver();
        if(buf) {
            cuCheck(drv.memFree(buf), "cuMemFree(grow)");
            buf = 0;
            cap = 0; // a failed allocation below must not leave the old capacity on no buffer
        }
        cuCheck(drv.memAlloc(&buf, need), "cuMemAlloc");
        cap = need;
    }

    /**
     * @brief Uploads a batch: grows the device buffers to fit it, copies the parameters and, when
     * they changed, the problem constants, and zeroes the results, so that an item the kernel
     * leaves unwritten reads 0, not the value of an earlier batch. The context is current.
     * @param batch The batch (n_results results per item)
     * @param scratch_bytes_per_item The device memory of each item for the kernel's own use
     */
    void upload(const BatchView<scalar_type> &batch, std::size_t scratch_bytes_per_item) {
        const GCUDADriver &drv = cudaDriver();
        const std::size_t param_bytes = batch.n_items * batch.dim * sizeof(scalar_type);
        const std::size_t result_bytes = batch.n_items * batch.n_results * sizeof(scalar_type);
        const std::span<const std::byte> pconst = batch.constants;
        const std::size_t pconst_bytes =
            pconst.empty() ? 1 : pconst.size(); // avoid a 0-byte allocation

        ensure(d_params, cap_params, param_bytes);
        ensure(d_results, cap_results, result_bytes);
        ensure(d_pconst, cap_pconst, pconst_bytes);
        if(scratch_bytes_per_item > 0) {
            ensure(d_scratch, cap_scratch, batch.n_items * scratch_bytes_per_item);
        }

        cuCheck(
            drv.memcpyHtoD(d_params, batch.parameters.data(), param_bytes),
            "cuMemcpyHtoD(params)"
        );
        // Upload the problem constants only when they changed: comparing them on the host costs
        // far less than re-sending e.g. a multi-MB target image for every batch.
        if(not pconst.empty() && not std::ranges::equal(pconst, last_pconst)) {
            last_pconst.clear(); // a failed upload leaves no blob that counts as sent
            cuCheck(drv.memcpyHtoD(d_pconst, pconst.data(), pconst.size()), "cuMemcpyHtoD(pconst)");
            last_pconst.assign(pconst.begin(), pconst.end());
        }
        cuCheck(drv.memsetD8(d_results, 0, result_bytes), "cuMemsetD8(results)");
    }
};

/******************************************************************************/

/**
 * @brief Allocates the private (pimpl) implementation; no device work yet.
 * @tparam scalar_type The host-side scalar element type (double or float) of the parameter/result
 * buffers
 * @param config_file The configuration file, read in initialize()
 */
template <typename scalar_type>
GCUDABackendT<scalar_type>::GCUDABackendT(std::filesystem::path config_file)
  : p_(std::make_unique<Impl>()) {
    p_->config_file = std::move(config_file);
}

/**
 * @brief Destructor. Releases the pimpl, which frees device buffers, the module and the CUDA context.
 * @tparam scalar_type The host-side scalar element type of the parameter/result buffers
 */
template <typename scalar_type>
GCUDABackendT<scalar_type>::~GCUDABackendT() = default;

/**
 * @brief Returns the backend's name.
 * @tparam scalar_type The host-side scalar element type of the parameter/result buffers
 * @return CUDA_BACKEND_NAME, as the batch consumer's configuration names the backend
 */
template <typename scalar_type>
// NOLINTNEXTLINE(modernize-use-string-view): an override of a virtual; another backend may build its name, which a view would leave dangling
std::string GCUDABackendT<scalar_type>::name() const {
    return std::string(CUDA_BACKEND_NAME);
}

/**
 * @brief Reads the configuration file and acquires the kernel it names, with the definitions and
 * the launch geometry of the marshaller's GCUDAKernelNeedsI, or the defaults when the marshaller
 * does not implement it.
 *
 * @tparam scalar_type The host-side scalar element type of the parameter/result buffers
 * @param marshaller The problem's marshaller; it outlives the backend's use of it
 */
template <typename scalar_type>
void GCUDABackendT<scalar_type>::initialize(const GMarshallerBase &marshaller) {
    static const GCUDAKernelNeedsI NO_NEEDS;
    const auto *needs = dynamic_cast<const GCUDAKernelNeedsI *>(&marshaller);
    const GCUDAKernelNeedsI &kernel_needs = needs != nullptr ? *needs : NO_NEEDS;
    KernelSpec spec = Gem::Common::readSettings<GCUDABackendConfig>(p_->config_file).kernelSpec();
    spec.definitions = kernel_needs.kernelDefinitions();
    this->acquireKernel(spec, kernel_needs);
}

/**
 * @brief Initializes the CUDA context and acquires the kernel for the given spec.
 *
 * Selects the device, retains its primary context, and obtains the kernel module either by loading a
 * prebuilt PTX/cubin or by NVRTC-compiling a .cu source for the device's compute capability. Throws a
 * GException if no device is found, the device id is out of range, or compilation/loading fails.
 *
 * @tparam scalar_type The host-side scalar element type of the parameter/result buffers
 * @param spec The kernel specification (device id, kernel path, entry-point name, block size,
 *        definitions)
 * @param needs What the kernel asks of the problem; kept, and asked for the geometry of each
 *        launch, so it outlives the backend's use of it
 */
template <typename scalar_type>
void GCUDABackendT<scalar_type>::acquireKernel(
    const KernelSpec &spec,
    const GCUDAKernelNeedsI &needs
) {
    p_->spec = spec;
    p_->needs = &needs;

    // Loads the driver library on first use; throws with the reason if this machine has no driver.
    const GCUDADriver &drv = cudaDriver();
    cuCheck(drv.init(0), "cuInit");
    int n_devices = 0;
    cuCheck(drv.deviceGetCount(&n_devices), "cuDeviceGetCount");
    if(n_devices <= 0) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer() << "GCUDABackendT: no CUDA devices found" << '\n'
        );
    }
    if(spec.device_id < 0 || spec.device_id >= n_devices) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer() << "GCUDABackendT: device_id " << spec.device_id
                                          << " out of range [0," << n_devices << ")" << '\n'
        );
    }
    cuCheck(drv.deviceGet(&p_->device, spec.device_id), "cuDeviceGet");
    cuCheck(
        drv.deviceGetAttribute(
            &p_->n_multiprocessors,
            CU_DEVICE_ATTRIBUTE_MULTIPROCESSOR_COUNT,
            p_->device
        ),
        "cuDeviceGetAttribute(multiprocessors)"
    );
    // Use the primary context so behaviour matches the usual CUDA runtime model.
    cuCheck(drv.devicePrimaryCtxRetain(&p_->context, p_->device), "cuDevicePrimaryCtxRetain");
    const GCurrentContext current(p_->context, "cuCtxPushCurrent");

    // Acquire the module: either load a prebuilt PTX/cubin, or NVRTC-compile a .cu source.
    std::string ptx;
    const std::string &path = spec.path;
    if(path.ends_with(".ptx") || path.ends_with(".cubin")) {
        if(not spec.definitions.empty()) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "GCUDABackendT: the prebuilt module " << path << " cannot take the "
                << spec.definitions.size()
                << " preprocessor definition(s) the marshaller asks for; give the kernel source"
                << " (.cu) instead" << '\n'
            );
        }
        ptx = Gem::Common::loadTextDataFromFile(path);
        cuCheck(drv.moduleLoadData(&p_->module, ptx.c_str()), "cuModuleLoadData(prebuilt)");
    }
    else {
        ptx = compiledPtx(drv, p_->device, path, spec.definitions);
        cuCheck(drv.moduleLoadData(&p_->module, ptx.c_str()), "cuModuleLoadData(nvrtc)");
    }

    cuCheck(
        drv.moduleGetFunction(&p_->kernel, p_->module, spec.entry.c_str()),
        "cuModuleGetFunction (is the entry 'extern \"C\"' and named correctly?)"
    );
    cuCheck(
        drv.funcGetAttribute(
            &p_->max_threads_per_block,
            CU_FUNC_ATTRIBUTE_MAX_THREADS_PER_BLOCK,
            p_->kernel
        ),
        "cuFuncGetAttribute(max threads per block)"
    );
    // The tenth argument, n_results, an int: a kernel that does not declare it writes one result
    // per item (the driver refuses to describe an argument the kernel does not have)
    std::size_t offset = 0;
    std::size_t size = 0;
    p_->declares_n_results =
        drv.funcGetParamInfo(p_->kernel, N_RESULTS_ARGUMENT, &offset, &size) == CUDA_SUCCESS and
        size == sizeof(int);
}

/**
 * @brief The most threads a block of a launch of the kernel may have on the device.
 * @tparam scalar_type The host-side scalar element type of the parameter/result buffers
 * @return CU_FUNC_ATTRIBUTE_MAX_THREADS_PER_BLOCK of the kernel; 0 before initialize()
 */
template <typename scalar_type>
int GCUDABackendT<scalar_type>::maxThreadsPerBlock() const {
    return p_->max_threads_per_block;
}

/**
 * @brief The items the device evaluates at once with the kernel: the blocks of the launch geometry
 * that are resident on one multiprocessor at a time (the kernel's occupancy, which its registers,
 * its static and the given dynamic shared memory and the block size limit), times the
 * multiprocessors, times the threads of a block (the block evaluate() launches), divided by the
 * threads of an item.
 *
 * @tparam scalar_type The host-side scalar element type of the parameter/result buffers
 * @param threads_per_item GPU threads cooperating on one item (at least 1, as in evaluate())
 * @param shared_memory_per_block The dynamic shared memory of each block, in bytes
 * @return The items of one wave (at least 1); 0 before initialize()
 */
template <typename scalar_type>
std::size_t GCUDABackendT<scalar_type>::itemsPerWave(
    int threads_per_item,
    std::size_t shared_memory_per_block
) const {
    if(p_->kernel == nullptr) {
        return 0;
    }
    const GCUDADriver &drv = cudaDriver();
    const unsigned int bx = p_->blockThreads(threads_per_item);
    int blocks_per_multiprocessor = 0;
    {
        const GCurrentContext current(p_->context, "cuCtxPushCurrent(itemsPerWave)");
        cuCheck(
            drv.occupancyMaxActiveBlocksPerMultiprocessor(
                &blocks_per_multiprocessor,
                p_->kernel,
                static_cast<int>(bx),
                shared_memory_per_block
            ),
            "cuOccupancyMaxActiveBlocksPerMultiprocessor"
        );
    }

    const auto threads = static_cast<std::size_t>(blocks_per_multiprocessor) *
                         static_cast<std::size_t>(p_->n_multiprocessors) * bx;
    return std::max<std::size_t>(
        threads / static_cast<std::size_t>(std::max(threads_per_item, 1)),
        1
    );
}

/**
 * @brief Evaluates a batch of work items on the GPU and writes n_results result values per item.
 *
 * Asks the kernel's needs for the launch geometry of the batch's dimension, refuses a geometry the
 * device cannot run (checkCudaLaunch()) and warns once about a batch larger than one wave
 * (cudaWaveWarning()). Then uploads the parameters (and, when changed, the problem constants),
 * zeroes the result buffer, launches the kernel, and copies the results back to the host. With one
 * thread per item the launch has blocks of the configured size (block_x) and one thread per item;
 * with more, it has one block of exactly threads_per_item threads per item (grid = n_items), so
 * the kernel finds its item in blockIdx.x and joins the item's parts inside the block. Device
 * buffers grow lazily to fit the largest batch seen. The kernel writes n_results results per
 * item, row-major (result k of item i at i * n_results + k), and no failures.
 *
 * @tparam scalar_type The host-side scalar element type of the parameter/result buffers
 * @param batch The packed batch (parameters row-major, n_items * dim) and its result buffer
 * @throws GException before the launch for a geometry the device cannot run, or for several
 *         results per item with a kernel that does not declare n_results; if a driver call fails
 */
template <typename scalar_type>
void GCUDABackendT<scalar_type>::evaluate(const BatchView<scalar_type> &batch) {
    if(batch.n_items == 0) {
        return;
    }
    Gem::Common::checkThat(
        p_->needs != nullptr,
        "GCUDABackendT::evaluate(): the backend was not initialized"
    );
    if(batch.n_results > 1 and not p_->declares_n_results) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "GCUDABackendT: the marshaller asks for " << batch.n_results
            << " results per item, but the kernel '" << p_->spec.entry
            << "' does not declare its argument int n_results (the tenth), so it writes one result"
            << " per item." << '\n'
            << "Declare n_results in the kernel and write result k of item i at"
            << " results[i * n_results + k]." << '\n'
        );
    }
    int n_items = static_cast<int>(batch.n_items);
    int dim = static_cast<int>(batch.dim);
    int threads_per_item = std::max(p_->needs->parallelWorkPerItem(), 1);
    const std::size_t shared_memory_per_block = p_->needs->sharedMemoryPerBlock(batch.dim);
    const std::size_t scratch_bytes_per_item = p_->needs->scratchBytesPerItem(batch.dim);
    checkCudaLaunch(threads_per_item, shared_memory_per_block, this->maxThreadsPerBlock());
    if(not p_->several_waves_reported) {
        const std::string warning = cudaWaveWarning(
            batch.n_items,
            this->itemsPerWave(threads_per_item, shared_memory_per_block),
            this->name()
        );
        if(not warning.empty()) {
            p_->several_waves_reported = true;
            GEM_LOGGER << warning << GEM_WARNING;
        }
    }

    const GCUDADriver &drv = cudaDriver();
    const GCurrentContext current(p_->context, "cuCtxPushCurrent(evaluate)");

    p_->upload(batch, scratch_bytes_per_item);

    // Kernel ABI: evaluate(const scalar_type* params, int n_items, int dim,
    //                      const unsigned char* pconst, int pconst_size, scalar_type* results,
    //                      int threads_per_item, unsigned char* scratch,
    //                      unsigned long long scratch_bytes_per_item, int n_results)
    // The driver reads only the arguments a kernel declares, so a kernel without scratch memory may
    // end after threads_per_item, and a kernel of one result per item after scratch_bytes_per_item.
    int pconst_size_arg = static_cast<int>(batch.constants.size());
    CUdeviceptr scratch = scratch_bytes_per_item > 0 ? p_->d_scratch : 0;
    auto scratch_bytes_arg = static_cast<unsigned long long>(scratch_bytes_per_item);
    int n_results = static_cast<int>(batch.n_results);
    void *args[] = {
        &p_->d_params,
        &n_items,
        &dim,
        &p_->d_pconst,
        &pconst_size_arg,
        &p_->d_results,
        &threads_per_item,
        &scratch,
        &scratch_bytes_arg,
        &n_results
    };

    // One block per item with more than one thread per item, otherwise one thread per item.
    // (with one block per item, total_threads / bx is n_items)
    const unsigned int bx = p_->blockThreads(threads_per_item);
    const unsigned long long total_threads = static_cast<unsigned long long>(n_items) *
                                             static_cast<unsigned long long>(threads_per_item);
    const auto gx = static_cast<unsigned int>((total_threads + bx - 1) / bx);

    cuCheck(
        drv.launchKernel(
            p_->kernel,
            gx,
            1,
            1,
            bx,
            1,
            1,
            static_cast<unsigned int>(shared_memory_per_block),
            nullptr,
            args,
            nullptr
        ),
        "cuLaunchKernel"
    );
    cuCheck(drv.ctxSynchronize(), "cuCtxSynchronize");

    cuCheck(
        drv.memcpyDtoH(
            batch.results.data(),
            p_->d_results,
            batch.n_items * batch.n_results * sizeof(scalar_type)
        ),
        "cuMemcpyDtoH(results)"
    );
}

/******************************************************************************/
// Explicit instantiations. CUDA confined to this .cpp: the driver passes raw pointers, so the
// runtime-compiled kernel interprets the buffer as its own scalar type; only the host-side byte
// sizing (sizeof(scalar_type)) differs between the two.
template class GCUDABackendT<double>;
template class GCUDABackendT<float>;

/******************************************************************************/

namespace {

/**
 * @brief Registers the CUDA backend for both scalars under CUDA_BACKEND_NAME when the library is
 * loaded, as the backend registry's shipped backends do. Built only with CUDA, so a build without
 * it has no backend of that name, and the batch consumer says so.
 */
class GCUDABackendRegistrant {
public:
    /** @brief Registers the two forms of the backend */
    GCUDABackendRegistrant() {
        registerBackend<GCUDABackendT<double>>(std::string(CUDA_BACKEND_NAME));
        registerBackend<GCUDABackendT<float>>(std::string(CUDA_BACKEND_NAME));
    }
};

/// Registers the CUDA backend when the library is loaded
const GCUDABackendRegistrant g_cuda_backend_registrant;

} // namespace

/******************************************************************************/

} /* namespace Gem::Courtier::Batch */
