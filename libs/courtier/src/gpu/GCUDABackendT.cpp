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
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "courtier/gpu/GCUDABackendT.hpp"

namespace Gem::Courtier::GPU {

namespace {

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
    KernelSpec spec;
    CUdevice device = 0;
    CUcontext context = nullptr;
    CUmodule module = nullptr;
    CUfunction kernel = nullptr;
    int n_multiprocessors = 0;     ///< The device's multiprocessors, for the size of a wave
    int max_threads_per_block = 0; ///< The most threads a block of the kernel may have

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
        return spec.launch.block_x > 0 ? spec.launch.block_x : 256;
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
        }
        cuCheck(drv.memAlloc(&buf, need), "cuMemAlloc");
        cap = need;
    }
};

/******************************************************************************/

/**
 * @brief Default constructor. Allocates the private (pimpl) implementation; no device work yet.
 * @tparam scalar_type The host-side scalar element type (double or float) of the parameter/result
 * buffers
 */
template <typename scalar_type>
GCUDABackendT<scalar_type>::GCUDABackendT()
  : p_(std::make_unique<Impl>()) { /* nothing */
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
 * @return The name of BackendKind::CUDA, as a configuration spells it
 */
template <typename scalar_type>
// NOLINTNEXTLINE(modernize-use-string-view): an override of a virtual; another backend may build its name, which a view would leave dangling
std::string GCUDABackendT<scalar_type>::name() const {
    return Gem::Common::enumName(BackendKind::CUDA);
}

/**
 * @brief Initializes the CUDA context and acquires the kernel for the given spec.
 *
 * Selects the device, retains its primary context, and obtains the kernel module either by loading a
 * prebuilt PTX/cubin or by NVRTC-compiling a .cu source for the device's compute capability. Throws a
 * GException if no device is found, the device id is out of range, or compilation/loading fails.
 *
 * @tparam scalar_type The host-side scalar element type of the parameter/result buffers
 * @param spec The kernel specification (device id, kernel path, entry-point name, launch config)
 */
template <typename scalar_type>
void GCUDABackendT<scalar_type>::initialize(const KernelSpec &spec) {
    p_->spec = spec;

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
 * @brief Evaluates a batch of work items on the GPU and writes one result value per item.
 *
 * Uploads the flattened parameters (and, when changed, the cached problem-constant blob), zeroes the
 * result buffer, launches the kernel, and copies the results back to the host. With one thread per
 * item the launch has blocks of the configured size (block_x) and one thread per item; with more,
 * it has one block of exactly threads_per_item threads per item (grid = n_items), so the kernel
 * finds its item in blockIdx.x and joins the item's parts inside the block. Device buffers grow
 * lazily to fit the largest batch seen.
 *
 * @tparam scalar_type The host-side scalar element type of the parameter/result buffers
 * @param params Host pointer to the row-major parameter buffer of n_items * dim scalar_type
 *   (params[i*dim + j] = parameter j of item i)
 * @param n_items Number of work items in this batch (no-op if <= 0)
 * @param dim Number of parameters per work item
 * @param pconst Opaque problem-constant blob the kernel also receives (e.g. function id, target
 *   image); may be unchanged across calls, and empty (no problem constants)
 * @param results_out Host output buffer receiving one result value per item (size n_items)
 * @param threads_per_item GPU threads cooperating on one item (clamped to a minimum of 1); >1
 *   launches one block of this many threads per item
 * @param shared_memory_per_block The dynamic shared memory of each block of the launch, in bytes
 *   (0 for a kernel without `extern __shared__` memory)
 * @param scratch_bytes_per_item The device memory of each item for the kernel's own use, in bytes
 *   (0 for none): one buffer of n_items times this, grown lazily like the others
 */
template <typename scalar_type>
void GCUDABackendT<scalar_type>::evaluate(
    const scalar_type *params,
    int n_items,
    int dim,
    std::span<const std::byte> pconst,
    scalar_type *results_out,
    int threads_per_item,
    std::size_t shared_memory_per_block,
    std::size_t scratch_bytes_per_item
) {
    if(n_items <= 0) {
        return;
    }
    threads_per_item = std::max(threads_per_item, 1);
    const GCUDADriver &drv = cudaDriver();
    const GCurrentContext current(p_->context, "cuCtxPushCurrent(evaluate)");

    const std::size_t param_bytes =
        static_cast<std::size_t>(n_items) * static_cast<std::size_t>(dim) * sizeof(scalar_type);
    const std::size_t result_bytes = static_cast<std::size_t>(n_items) * sizeof(scalar_type);
    const std::size_t pconst_bytes =
        pconst.empty() ? 1 : pconst.size(); // avoid a 0-byte allocation

    p_->ensure(p_->d_params, p_->cap_params, param_bytes);
    p_->ensure(p_->d_results, p_->cap_results, result_bytes);
    p_->ensure(p_->d_pconst, p_->cap_pconst, pconst_bytes);
    if(scratch_bytes_per_item > 0) {
        p_->ensure(
            p_->d_scratch,
            p_->cap_scratch,
            static_cast<std::size_t>(n_items) * scratch_bytes_per_item
        );
    }

    cuCheck(drv.memcpyHtoD(p_->d_params, params, param_bytes), "cuMemcpyHtoD(params)");
    // Upload the problem constants only when they changed: comparing them on the host costs far
    // less than re-sending e.g. a multi-MB target image for every batch.
    if(not pconst.empty() && not std::ranges::equal(pconst, p_->last_pconst)) {
        p_->last_pconst.clear(); // a failed upload leaves no blob that counts as sent
        cuCheck(drv.memcpyHtoD(p_->d_pconst, pconst.data(), pconst.size()), "cuMemcpyHtoD(pconst)");
        p_->last_pconst.assign(pconst.begin(), pconst.end());
    }
    // Zero the result buffer, so that an item the kernel leaves unwritten reads 0, not the value
    // of an earlier batch.
    cuCheck(drv.memsetD8(p_->d_results, 0, result_bytes), "cuMemsetD8(results)");

    // Kernel ABI: evaluate(const scalar_type* params, int n_items, int dim,
    //                      const unsigned char* pconst, int pconst_size, scalar_type* results,
    //                      int threads_per_item, unsigned char* scratch,
    //                      unsigned long long scratch_bytes_per_item)
    // The driver reads only the arguments a kernel declares, so a kernel without scratch memory may
    // end after threads_per_item.
    int pconst_size_arg = static_cast<int>(pconst.size());
    CUdeviceptr scratch = scratch_bytes_per_item > 0 ? p_->d_scratch : 0;
    auto scratch_bytes_arg = static_cast<unsigned long long>(scratch_bytes_per_item);
    void *args[] = {
        &p_->d_params,
        &n_items,
        &dim,
        &p_->d_pconst,
        &pconst_size_arg,
        &p_->d_results,
        &threads_per_item,
        &scratch,
        &scratch_bytes_arg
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

    cuCheck(drv.memcpyDtoH(results_out, p_->d_results, result_bytes), "cuMemcpyDtoH(results)");
}

/******************************************************************************/
// Explicit instantiations. CUDA confined to this .cpp: the driver passes raw pointers, so the
// runtime-compiled kernel interprets the buffer as its own scalar type; only the host-side byte
// sizing (sizeof(scalar_type)) differs between the two.
template class GCUDABackendT<double>;
template class GCUDABackendT<float>;

/******************************************************************************/

} /* namespace Gem::Courtier::GPU */
