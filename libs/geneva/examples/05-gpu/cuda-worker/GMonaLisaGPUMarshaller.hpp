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
#include <filesystem>
#include <ranges>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

// Geneva headers
#include "GImageScalar.hpp"
#include "GMonaLisaProblem.hpp"
#include "common/GExceptions.hpp"
#include "common/GSettings.hpp"
#include "courtier/gpu/GGPUConsumerConfig.hpp"
#include "geneva/genome/GBaseGPUMarshallerT.hpp" // generic flatten/scatter/itemDimension scaffolding

namespace Genome = Gem::Geneva::Genome;

namespace Gem::Geneva::MonaLisa {

/******************************************************************************/
/**
 * GPU marshaller for the Mona-Lisa problem of the example cuda-worker.
 *
 * The generic prepare/reconcile plumbing (itemDimension / flatten / scatter) is inherited from
 * GBaseGPUMarshallerT; this class supplies only the problem-specific device pieces:
 *
 * problemConstants()  packs, as scalars, [W, H, target(W*H*3)] -- the loaded target image; uploaded
 *                     once per launch. NT and the background come from the per-item parameters.
 * parallelWorkPerItem() 256 cooperating threads per individual, one pixel of a tile each.
 * sharedMemoryPerBlock() the kernel's cache of the individual's triangles and the list of the
 *                     current tile, sized for the triangles of the batch.
 *
 * The GPU consumer is device-only; a CPU run uses the individual's own evaluate() through a CPU
 * consumer (e.g. --consumer stc), whose score() takes the same steps as the device kernel.
 *
 * One kernel launch per batch: minimal kernels, full bulk.
 *
 * The scalar type (gimage_fp_t, see GImageScalar.hpp) is selected at COMPILE TIME: FLOAT by default
 * (the CMake option GIMAGE_USE_FLOAT is ON), or DOUBLE when that option is OFF. The marshaller is
 * that scalar end-to-end: GBaseGPUMarshallerT<gimage_fp_t>, so the genome and fitness flat buffers,
 * the device ABI and the CUDA kernel all use it -- no widening/narrowing. The matching device kernel
 * is selected through the default GPU-consumer config.
 */
class GMonaLisaGPUMarshaller final : public Gem::Geneva::GBaseGPUMarshallerT<gimage_fp_t> {
public:
    [[nodiscard]] std::vector<std::byte> problemConstants() const override {
        const Target &t = target();
        std::vector<gimage_fp_t> blob;
        blob.reserve(2 + t.rgb.size());
        blob.push_back(static_cast<gimage_fp_t>(t.width));
        blob.push_back(static_cast<gimage_fp_t>(t.height));
        // The target image already uses the selected scalar -- pack it natively.
        blob.insert(blob.end(), t.rgb.begin(), t.rgb.end());

        const auto bytes = std::as_bytes(std::span(blob));
        return {bytes.begin(), bytes.end()};
    }

    /** @brief One block of TILE_PARTS (256) threads per individual, one pixel of a tile each, so a
     *  small population still fills the GPU. The kernel needs exactly this number (checkLaunch()). */
    [[nodiscard]] int parallelWorkPerItem() const override {
        return TILE_PARTS;
    }

    /** @brief The kernel's shared memory (kernels/monalisa_eval_*.cu), for an individual of
     *  @p dim scalars; see kernelSharedBytes(). Called before every launch, it refuses a size a
     *  block cannot get (checkSharedMemory()). */
    [[nodiscard]] std::size_t sharedMemoryPerBlock(std::size_t dim) const override {
        return checkSharedMemory<gimage_fp_t>((dim - 3) / 10);
    }

    /**
     * @brief The shared memory the kernel of the scalar @p T needs for @p n_triangles triangles:
     * the eight warp sums (double), the tile's bit mask (one 32-bit word per 32 triangles, padded to
     * an even number of words), and per triangle 9 scalars in the float kernel (its circumcircle and
     * corners) or 6 in the double kernel (its corners). Sized for the triangles in use rather than
     * the most the individual allows, more blocks fit on a multiprocessor.
     */
    template <typename T>
    [[nodiscard]] static constexpr std::size_t kernelSharedBytes(std::size_t n_triangles) {
        constexpr std::size_t scalars_per_triangle = std::is_same_v<T, float> ? 9 : 6;
        const std::size_t words = (n_triangles + 31) / 32;
        return (TILE_PARTS / PART_GROUP) * sizeof(double) + (words + words % 2) * 4 +
               n_triangles * scalars_per_triangle * sizeof(T);
    }

    /** @brief The shared memory a block of a launch gets at most, in bytes. */
    static constexpr std::size_t MAX_SHARED_BYTES = 48 * 1024;

    /**
     * @brief Refuses a launch of the kernel of the scalar @p T the kernel cannot serve, before it
     * starts: blocks of other than TILE_PARTS threads (one per pixel of a tile), or more shared
     * memory for @p n_triangles triangles than a block gets. A launch without them would score
     * every individual NaN (an evaluation error).
     * @param block_x The threads of a block, as the GPU consumer's configuration sets them
     * @param n_triangles The triangles of an individual
     * @param origin Where @p block_x comes from, for the message
     */
    template <typename T>
    static void
    checkLaunch(unsigned int block_x, std::size_t n_triangles, std::string const &origin) {
        if(block_x != static_cast<unsigned int>(TILE_PARTS)) {
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer()
                << "The Mona Lisa kernel needs blocks of " << TILE_PARTS
                << " threads, one per pixel of a " << TILE << " x " << TILE << " tile, but "
                << origin << " sets block_x = " << block_x << "." << '\n'
                << "Set block_x to " << TILE_PARTS << "." << '\n'
            );
        }
        checkSharedMemory<T>(n_triangles);
    }

    /**
     * @brief checkLaunch() for the GPU consumer's configuration file @p gpu_config_file (the
     * block size it sets). A file that does not exist yet is left to the consumer, which writes
     * it with the default block size.
     * @param gpu_config_file The GPU consumer's configuration file
     * @param n_triangles The triangles of an individual
     */
    static void
    checkLaunchConfig(std::filesystem::path const &gpu_config_file, std::size_t n_triangles) {
        unsigned int block_x = Gem::Courtier::GGPUCONSUMERBLOCKX;
        if(std::filesystem::exists(gpu_config_file)) {
            block_x =
                Gem::Common::readSettings<Gem::Courtier::GPU::GGPUConsumerConfig>(gpu_config_file)
                    .block_x;
        }
        checkLaunch<gimage_fp_t>(block_x, n_triangles, gpu_config_file.string());
    }

    /**
     * @brief Refuses @p n_triangles triangles whose shared memory (kernelSharedBytes()) a block
     * cannot get.
     * @return The shared memory the kernel of @p T needs for them
     */
    template <typename T>
    static std::size_t checkSharedMemory(std::size_t n_triangles) {
        const std::size_t bytes = kernelSharedBytes<T>(n_triangles);
        if(bytes > MAX_SHARED_BYTES) {
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer()
                << "The Mona Lisa kernel needs " << bytes
                << " bytes of shared memory per block for " << n_triangles
                << " triangles, more than the " << MAX_SHARED_BYTES << " bytes a block gets."
                << '\n'
                << "Use fewer triangles." << '\n'
            );
        }
        return bytes;
    }
};

/******************************************************************************/

} /* namespace Gem::Geneva::MonaLisa */
