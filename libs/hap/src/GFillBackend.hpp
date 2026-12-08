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

// NOTE: library-private header. It is only included by gemfony-hap translation
// units (it pulls in the SIMD/CUDA engine headers behind PRIVATE compile
// definitions) and is deliberately NOT installed -- no consumer ever sees it.

// Geneva headers go here
#include "common/GLogger.hpp"
#include "hap/GRandomDefines.hpp"
#include "hap/GRandomFactory.hpp" // usesGpuRandomNumbers()

// Standard headers go here
#include <cstddef>
#include <cstdint>

#ifdef HAP_PORTABLE_BACKEND
#include "GXoshiro256ppLanes.hpp" // bulk-refill engine of standard C++
#elif defined(HAP_AVX2_BACKEND) || defined(HAP_NEON_BACKEND)
#include "hap/GXoshiro256ppSIMD.hpp" // SIMD bulk-refill engine
#endif
#ifdef HAP_USE_CUDA
#include "hap/GCUDARng.hpp" // GPU bulk-refill backend (cuRAND host API)
#include <mutex>
#include <optional>
#endif

namespace Gem::Hap::Detail {

// Defined in GRandomFactory.cpp next to the process-wide GPU switch.
void countGpuRandomSource(
    bool engaged
) noexcept; ///< +1 when a source starts using the GPU, -1 when it stops
void gpuRandomSourceStartStage(GpuSourceStartStage stage); ///< the start seam for tests
[[nodiscard]] bool gpuRandomFailureSimulated() noexcept;   ///< the failure seam for tests

/******************************************************************************/
/**
 * @brief The library-private bulk random-number source shared by every source strategy.
 *
 * GFillBackend concentrates the "where do the raw words come from" decision in one place. Its
 * @c generate(dst,n) fills the factory's packages (GRandomContainer) on the producer threads of the
 * QUEUE source and the staging ring of STAGED / QUARANTINE (GRotatingPoolT) -- the engine-selection
 * and fall-back policy lives here and nowhere else. The LOCAL source does not use it: each LOCAL proxy draws from a scalar engine of
 * its own.
 *
 * @par Algorithm
 * At construction it selects the engine, then every @c generate() call dispatches to that choice --
 * there is no per-call device probe. GPU use is off unless the process allows it
 * (setUseGpuRandomNumbers()). The selection priority is:
 * @f[
 *   \text{engine} =
 *   \begin{cases}
 *     \text{GPU (cuRAND)} & \text{if built with CUDA } \wedge\; \text{GPU use allowed } \wedge\; \text{a device is present at run time},\\[2pt]
 *     \text{bulk xoshiro256++} & \text{else if a bulk engine (AVX2 / NEON / standard C++) was compiled in},\\[2pt]
 *     \text{scalar xoshiro256++} & \text{otherwise.}
 *   \end{cases}
 * @f]
 *
 * @par Selection diagram
 * @verbatim
   GFillBackend(seed)            built with CUDA?
        |                       /              \
        |                    yes                no
        |                     |                  \
        |      allowed + device present? -no-+      \
        |                     |              |      \
        |                    yes             v       v
        |                     |     SIMD backend compiled in (HAP_AVX2/NEON)?
        |                     |          /                       \
        |                     |        yes                        no
        v                     v         v                          v
   generate(dst,n) ----> [ cuRAND GPU ] [ SIMD xoshiro256++ ]  [ scalar xoshiro256++ ]
                              (1)              (2)                     (3)
   @endverbatim
 *
 * @par Never a silent fall-back
 * The CUDA decision is logged exactly ONCE for the whole process (a static std::once_flag, not
 * once per backend): when the GPU is used that is noted, and so is a process that has not chosen GPU
 * random numbers; when it has chosen them but @e no device is available, a WARNING is emitted so the
 * SIMD/CPU fall-back never comes as a surprise. The runtime device probe means a CUDA-enabled binary
 * still runs correctly (just on the CPU engine) on a machine without a GPU.
 *
 * @par Counting GPU sources
 * A backend counts itself in nGpuRandomSources() as soon as it has chosen the GPU, before it creates
 * its CUDA resources (which can take long on a busy device), and reads the switch
 * setUseGpuRandomNumbers() once more after counting. A caller that has switched GPU use off and
 * then sees the count at 0 therefore knows that no backend uses the GPU and that none will begin to:
 * a backend that counted itself before the count was read is still waited for, and one that counts
 * itself afterwards finds the switch off and stays on the CPU.
 *
 * @par Leaving the GPU
 * A GPU backend moves to its CPU engine for good, and stops counting in nGpuRandomSources(), when
 * a CUDA or cuRAND call fails (one warning per process) or when GPU use has been switched off
 * through setUseGpuRandomNumbers(false). The switch is read at every refill, so it also reaches
 * producer threads that started before it was set. The buffer of the call that failed is filled by
 * the CPU engine as well.
 */
class GFillBackend {
public:
    using result_type = std::uint64_t;

    /**
     * @brief Builds the backend, picking the active engine and logging the CUDA decision once.
     *
     * @param seed The seed for this backend's CPU/GPU engine
     */
    explicit GFillBackend(std::uint64_t seed)
      : cpu_(seed) {
#ifdef HAP_USE_CUDA
        bool allowed = usesGpuRandomNumbers();
        const bool device = allowed && GCudaRNG::deviceAvailable();
        if(device) {
            gpuRandomSourceStartStage(GpuSourceStartStage::GPU_CHOSEN);
            // Count first, then look at the switch again: whoever switches GPU use off and then sees
            // the count at 0 knows that no source uses the GPU or is about to (see the class notes).
            countGpuRandomSource(true);
            allowed = usesGpuRandomNumbers();
            if(not allowed) {
                countGpuRandomSource(false);
            }
            else {
                // Counted, the source must take the count back on every way out: the destructor of
                // a backend whose constructor leaves by an exception does not run.
                try {
                    gpuRandomSourceStartStage(GpuSourceStartStage::CONTEXT_CREATION);
                    cuda_.emplace(seed);
                }
                catch(...) {
                    cuda_.reset();
                    countGpuRandomSource(false);
                    throw;
                }
                if(cuda_->failed()) { // e.g. no memory left on the device for another context
                    releaseGpu_();
                    logGpuFailure_();
                }
            }
        }

        // Log the CUDA decision exactly ONCE for the whole process (not once per
        // backend). When built with the CUDA backend but no device is present,
        // emit a clear warning so the SIMD/CPU fall-back never comes as a surprise.
        static std::once_flag cuda_decision_logged;
        std::call_once(cuda_decision_logged, [this, allowed, device] {
            if(cuda_.has_value()) {
                GEM_LOGGER << "In GFillBackend: a CUDA device is present;"
                           << " random-number containers are refilled on the GPU via cuRAND."
                           << '\n'
                           << GEM_LOGGING;
            }
            else if(not allowed) {
                GEM_LOGGER << "In GFillBackend: this process has not chosen GPU random numbers"
                           << " (setUseGpuRandomNumbers(); the default is the CPU);"
                           << " random-number containers are refilled on the CPU." << '\n'
                           << GEM_LOGGING;
            }
            else if(not device) {
                GEM_LOGGER
                    << "This binary was built with the CUDA"
                    << " random-number backend, but no CUDA-capable device is available." << '\n'
                    << "Falling back to the SIMD/CPU bulk-refill engine -- the GPU is NOT being"
                    << " used for random-number generation." << '\n'
                    << GEM_WARNING;
            }
        });
#endif
    }

    GFillBackend(GFillBackend const &) = delete;
    GFillBackend &operator=(GFillBackend const &) = delete;

    /** @brief Releases the GPU engine, if this backend still holds one. */
    ~GFillBackend() {
#ifdef HAP_USE_CUDA
        if(cuda_) {
            countGpuRandomSource(false);
        }
#endif
    }

    /******************************************************************************/
    /**
     * @brief Bulk-fills [dst, dst+n) with uniformly distributed 64-bit words from the active engine.
     *
     * @param dst Start of the destination buffer
     * @param n   Number of 64-bit words to write
     */
    void generate(result_type *dst, std::size_t n) {
#ifdef HAP_USE_CUDA
        if(cuda_) {
            if(usesGpuRandomNumbers() && cuda_->generate(dst, n)) {
                return;
            }
            // GPU use was switched off, or a CUDA call failed and left dst unfilled: this call and
            // every later one draw from this backend's CPU engine
            const bool failed = cuda_->failed();
            releaseGpu_();
            if(failed) {
                logGpuFailure_();
            }
        }
#endif
#if defined(HAP_PORTABLE_BACKEND) || defined(HAP_AVX2_BACKEND) || defined(HAP_NEON_BACKEND)
        cpu_.generate(dst, n);
#else
        for(std::size_t i = 0; i < n; ++i) {
            dst[i] = cpu_();
        }
#endif
    }

private:
#ifdef HAP_PORTABLE_BACKEND
    GXoshiro256ppLanes cpu_; ///< bulk-refill engine of standard C++ (HAP_BULK_ENGINE portable)
#elif defined(HAP_AVX2_BACKEND) || defined(HAP_NEON_BACKEND)
    GXoshiro256ppSimd cpu_; ///< SIMD bulk-refill engine (universal GPU fall-back)
#else
    G_CPU_BASE_GENERATOR cpu_; ///< scalar xoshiro256++ (no SIMD backend compiled in)
#endif
#ifdef HAP_USE_CUDA
    /** @brief Drops the GPU engine; this backend uses its CPU engine from now on. */
    void releaseGpu_() {
        cuda_.reset();
        countGpuRandomSource(false);
    }

    /** @brief Warns, once per process, that a GPU source failed and continues on the CPU. */
    static void logGpuFailure_() {
        static std::once_flag gpu_failure_logged;
        std::call_once(gpu_failure_logged, [] {
            GEM_LOGGER << "A CUDA call for random-number generation failed." << '\n'
                       << "The affected random-number sources continue on the SIMD/CPU engine."
                       << '\n'
                       << GEM_WARNING;
        });
    }

    std::optional<GCudaRNG> cuda_; ///< the cuRAND GPU backend (engaged while the GPU is in use)
#endif
};

/******************************************************************************/

} /* namespace Gem::Hap::Detail */
