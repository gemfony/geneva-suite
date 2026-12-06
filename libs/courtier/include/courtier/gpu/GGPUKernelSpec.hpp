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
#include <cstdint>
#include <string>
#include <vector>

// Geneva headers
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "courtier/GCourtierEnums.hpp" // GPU_CONSUMER_BLOCK_X

namespace Gem::Courtier::GPU {

/******************************************************************************/
/**
 * The GPU consumer framework -- common, device-agnostic descriptors.
 *
 * Which device-programming-model backend evaluates a batch. The GPU consumer is DEVICE-ONLY: the only
 * backend is CUDA, compiled in when its toolkit was found at configure time. There is no CPU backend
 * -- a CPU run uses the work item's own process() through a CPU consumer (e.g. --consumer threads).
 *
 * This enum is the extension point for new device backends: add a kind here, then teach
 * its name table (gem_enum_names() below, which the configuration key "backend" reads) about it and add a branch in the GGPUBackendFactory (guarded by
 * a matching GPUGEN_HAVE_<X> compile definition).
 */
enum class BackendKind {
    CUDA
};

/** @brief The names of the backends, as a configuration names them */
constexpr auto gem_enum_names(BackendKind) {
    return std::to_array<std::pair<BackendKind, std::string_view>>({{BackendKind::CUDA, "CUDA"}});
}

/******************************************************************************/
/**
 * The launch geometry for one bulk kernel launch. The framework computes a 1D grid over the batch
 * (one thread per batch item) from block_x; a marshaller with more than one thread per item
 * (GGPUEvaluableIT::parallelWorkPerItem()) gets one block of that many threads per item instead,
 * and block_x does not apply. The grid always follows from the item count and the block size.
 */
struct LaunchConfig {
    unsigned int block_x = Gem::Courtier::GPU_CONSUMER_BLOCK_X;
};

/******************************************************************************/
/**
 * Everything a backend needs to acquire and launch the user's kernel, sourced from the config file
 * except the definitions, which the marshaller supplies. `path` points at the device code: a source
 * file (.cu for CUDA / NVRTC) that is compiled at run time, or a prebuilt module (.ptx / .cubin for
 * CUDA) that is loaded directly. `entry` is the kernel's entry-point name (it must be declared so
 * its symbol is un-mangled, e.g. `extern "C"` for CUDA).
 */
struct KernelSpec {
    std::string path;               ///< path to the kernel source or prebuilt module
    std::string entry = "evaluate"; ///< kernel entry-point name
    int device_id = 0;              ///< which GPU/device to use
    LaunchConfig launch;            ///< launch geometry
    /**
     * The preprocessor definitions a source kernel is compiled with, one "NAME" or "NAME=VALUE"
     * each (NVRTC's -D); from the marshaller (GGPUEvaluableIT::kernelDefinitions()), not from the
     * config file. A prebuilt module cannot take them and is refused when there are any.
     */
    std::vector<std::string> definitions;
};

/******************************************************************************/

} /* namespace Gem::Courtier::GPU */
