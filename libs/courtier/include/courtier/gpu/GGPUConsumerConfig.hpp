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
#include <string>
#include <tuple>

// Geneva headers
#include "common/GSettings.hpp"
#include "courtier/gpu/GGPUKernelSpec.hpp"

namespace Gem::Courtier::GPU {

/******************************************************************************/
/**
 * The GPU consumer's configuration, read from a Geneva-style JSON config file (GParserBuilder). One
 * file selects the backend AND points at the kernel, so the same program can switch device model and
 * kernel without recompiling.
 */
struct GGPUConsumerConfig {
    BackendKind backend = BackendKind::CUDA; ///< The GPU consumer is device-only: the file names
                                             ///< "cuda", any other name ("cpu" among them) is
                                             ///< refused when it is read. To run on the CPU, use
                                             ///< a CPU consumer instead (e.g. --consumer stc)
    std::string kernel_path;                 ///< path to the kernel source / prebuilt module
    std::string kernel_entry = "evaluate";   ///< kernel entry-point name
    int device_id = 0;                       ///< which device
    unsigned int block_x = Gem::Courtier::GGPUCONSUMERBLOCKX; ///< launch block size (x)
    unsigned int block_y = 1;
    unsigned int block_z = 1;
    unsigned int grid_x = 0; ///< launch grid (0 == auto)
    unsigned int grid_y = 0;
    unsigned int grid_z = 0;

    /**
     * @brief The keys of the configuration file, read with Gem::Common::readSettings() (which
     * writes the file with the current values as its defaults if it is absent)
     * @return The description (common/GSettings.hpp)
     */
    static auto settings() {
        using Gem::Common::setting;
        return std::make_tuple(
            setting(
                "backend",
                &GGPUConsumerConfig::backend,
                "GPU backend: cuda (device-only; use a CPU consumer such as --consumer stc for CPU "
                "runs)"
            ),
            setting(
                "kernel_path",
                &GGPUConsumerConfig::kernel_path,
                "Path to the kernel source (.cu, runtime-compiled) or prebuilt module (.ptx/.cubin)"
            ),
            setting(
                "kernel_entry",
                &GGPUConsumerConfig::kernel_entry,
                "Kernel entry-point name (must be un-mangled, e.g. extern \"C\")"
            ),
            setting("device_id", &GGPUConsumerConfig::device_id, "Which GPU/device to use"),
            setting("block_x", &GGPUConsumerConfig::block_x, "Block size, one thread per item"),
            setting("block_y", &GGPUConsumerConfig::block_y, "Launch block size (y)"),
            setting("block_z", &GGPUConsumerConfig::block_z, "Launch block size (z)"),
            setting("grid_x", &GGPUConsumerConfig::grid_x, "Launch grid size (x; 0 == auto)"),
            setting("grid_y", &GGPUConsumerConfig::grid_y, "Launch grid size (y; 0 == auto)"),
            setting("grid_z", &GGPUConsumerConfig::grid_z, "Launch grid size (z; 0 == auto)")
        );
    }

    /**
     * @brief The kernel spec described by this config.
     * @return A KernelSpec populated from the kernel path, entry point, device id and launch sizes
     */
    [[nodiscard]] KernelSpec kernelSpec() const {
        KernelSpec s;
        s.path = kernel_path;
        s.entry = kernel_entry;
        s.device_id = device_id;
        s.launch = LaunchConfig{
            .block_x = block_x,
            .block_y = block_y,
            .block_z = block_z,
            .grid_x = grid_x,
            .grid_y = grid_y,
            .grid_z = grid_z
        };
        return s;
    }

    /**
     * @brief The selected backend kind.
     * @return The backend the key "backend" names
     */
    [[nodiscard]] BackendKind backendKind() const {
        return backend;
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier::GPU */
