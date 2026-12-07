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
#include <string>
#include <tuple>
#include <vector>

// Geneva headers
#include "common/GSettings.hpp"
#include "courtier/GCourtierEnums.hpp" // CUDA_BACKEND_BLOCK_X

namespace Gem::Courtier::Batch {

/******************************************************************************/
/**
 * @brief Everything the CUDA backend needs to acquire and launch a kernel: what its configuration
 * file gives, and the preprocessor definitions the marshaller asks for
 * (GCUDAKernelNeedsI::kernelDefinitions()). `path` points at the device code: a source file (.cu)
 * that is compiled at run time with NVRTC, or a prebuilt module (.ptx / .cubin) that is loaded
 * directly. `entry` is the kernel's entry-point name (it must be declared so its symbol is
 * un-mangled, `extern "C"`).
 */
struct KernelSpec {
    std::string path;               ///< path to the kernel source or prebuilt module
    std::string entry = "evaluate"; ///< kernel entry-point name
    int device_id = 0;              ///< which GPU to use
    /**
     * The threads of a block of a launch with one thread per item (a marshaller with more threads
     * per item gets one block of that many threads per item instead); 0 is the default size
     */
    unsigned int block_x = Gem::Courtier::CUDA_BACKEND_BLOCK_X;
    /**
     * The preprocessor definitions a source kernel is compiled with, one "NAME" or "NAME=VALUE"
     * each (NVRTC's -D). A prebuilt module cannot take them and is refused when there are any.
     */
    std::vector<std::string> definitions;
};

/******************************************************************************/
/**
 * @brief The CUDA backend's configuration (CUDA_BACKEND_CONFIG_FILE): the kernel, the device and
 * the launch block size.
 */
struct GCUDABackendConfig {
    std::string kernel_path;               ///< path to the kernel source / prebuilt module
    std::string kernel_entry = "evaluate"; ///< kernel entry-point name
    int device_id = 0;                     ///< which device
    unsigned int block_x = Gem::Courtier::CUDA_BACKEND_BLOCK_X; ///< launch block size (x)

    /**
     * @brief The keys of the configuration file, read with Gem::Common::readSettings() (which
     * writes the file with the current values as its defaults if it is absent)
     * @return The description (common/GSettings.hpp)
     */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(
            setting(
                "kernel_path",
                &GCUDABackendConfig::kernel_path,
                "Path to the kernel source (.cu, runtime-compiled) or prebuilt module (.ptx/.cubin)"
            ),
            setting(
                "kernel_entry",
                &GCUDABackendConfig::kernel_entry,
                "Kernel entry-point name (must be un-mangled, e.g. extern \"C\")"
            ),
            setting("device_id", &GCUDABackendConfig::device_id, "Which GPU/device to use"),
            setting("block_x", &GCUDABackendConfig::block_x, "Block size, one thread per item")
        );
    }

    /**
     * @brief The kernel spec described by this configuration, without definitions
     * @return A KernelSpec with the kernel path, entry point, device id and block size
     */
    [[nodiscard]] KernelSpec kernelSpec() const {
        return KernelSpec{
            .path = kernel_path,
            .entry = kernel_entry,
            .device_id = device_id,
            .block_x = block_x,
            .definitions = {}
        };
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier::Batch */
