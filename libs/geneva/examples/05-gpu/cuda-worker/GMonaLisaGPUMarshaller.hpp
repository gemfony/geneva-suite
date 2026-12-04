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
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

// Geneva headers
#include "GImageScalar.hpp"
#include "GMonaLisaProblem.hpp"
#include "geneva/genome/GBaseGPUMarshallerT.hpp" // generic flatten/scatter/itemDimension scaffolding

namespace Genome = Gem::Geneva::Genome;

namespace Gem::Geneva::MonaLisa {

/**
 * @brief The GPU consumer's configuration of the example (backend, kernel, launch sizes): read by
 * the marshaller the module registers and named by the program's default gpu_config, so that both
 * read the same file
 */
inline constexpr const char *GPU_CONSUMER_CONFIG = "./config/GGPUConsumer.json";

/******************************************************************************/
/**
 * GPU marshaller for the Mona-Lisa problem of the example cuda-worker.
 *
 * The generic prepare/reconcile plumbing (itemDimension / flatten / scatter) is inherited from
 * GBaseGPUMarshallerT; this class supplies only the problem-specific device pieces:
 *
 * problemConstants()  packs, as scalars, [W, H, target(W*H*3)] -- the loaded target image; for
 *                     multi_resolution followed by [weight1, weight2, level1, level2] (Pyramid),
 *                     for ssim by [window weights, the target's window statistics]
 *                     (SsimStatistics).
 *                     Built and uploaded once. NT and the background come from the per-item
 *                     parameters.
 * kernelDefinitions() MONALISA_FITNESS_MEASURE, the run's fitness measure (FitnessMeasure), so the
 *                     kernel is compiled for that measure only.
 * parallelWorkPerItem() 256 cooperating threads per individual, one pixel of a tile each.
 * sharedMemoryPerBlock() the kernel's cache of the individual's triangles and the list of the
 *                     current tile, sized for the triangles of the batch.
 *
 * The GPU consumer is device-only; a CPU run uses the individual's own evaluate() through a CPU
 * consumer (e.g. --consumer stc), whose score() takes the same steps as the device kernel.
 *
 * One kernel launch per batch: minimal kernels, full bulk.
 *
 * The scalar is float (gimage_fp_t, see GImageScalar.hpp) end-to-end:
 * GBaseGPUMarshallerT<gimage_fp_t>, so the genome and fitness flat buffers, the device ABI and the
 * CUDA kernel (kernels/monalisa_eval.cu, named in config/GGPUConsumer.json) all use it -- no
 * widening/narrowing.
 */
class GMonaLisaGPUMarshaller final : public Gem::Geneva::GBaseGPUMarshallerT<gimage_fp_t> {
public:
    //! [monalisa-marshaller]
    [[nodiscard]] std::vector<std::byte> problemConstants() const override {
        const Target &t = target();
        std::vector<gimage_fp_t> blob;
        blob.reserve(2 + t.rgb.size());
        blob.push_back(static_cast<gimage_fp_t>(t.width));
        blob.push_back(static_cast<gimage_fp_t>(t.height));
        // The target image already uses the selected scalar -- pack it natively.
        blob.insert(blob.end(), t.rgb.begin(), t.rgb.end());
        if(t.measure == FitnessMeasure::multi_resolution) {
            blob.push_back(t.pyramid.weight1);
            blob.push_back(t.pyramid.weight2);
            blob.insert(blob.end(), t.pyramid.level1.begin(), t.pyramid.level1.end());
            blob.insert(blob.end(), t.pyramid.level2.begin(), t.pyramid.level2.end());
        }
        if(t.measure == FitnessMeasure::ssim) {
            blob.insert(blob.end(), t.ssim.weights.begin(), t.ssim.weights.end());
            blob.insert(blob.end(), t.ssim.target.begin(), t.ssim.target.end());
        }

        const auto bytes = std::as_bytes(std::span(blob));
        return {bytes.begin(), bytes.end()};
    }

    /** @brief The run's fitness measure as the kernel's MONALISA_FITNESS_MEASURE (its number) */
    [[nodiscard]] std::vector<std::string> kernelDefinitions() const override {
        return {"MONALISA_FITNESS_MEASURE=" + std::to_string(std::to_underlying(target().measure))};
    }
    //! [monalisa-marshaller]

    /**
     * @brief One block of TILE_PARTS (256) threads per individual, one pixel of a tile each, so a
     * small population still fills the GPU.
     */
    [[nodiscard]] int parallelWorkPerItem() const override {
        return TILE_PARTS;
    }

    /**
     * @brief The kernel's shared memory (kernels/monalisa_eval.cu), for an individual of
     * @p dim scalars; see kernelSharedBytes(). The GPU consumer refuses more than a block gets.
     */
    [[nodiscard]] std::size_t sharedMemoryPerBlock(std::size_t dim) const override {
        return kernelSharedBytes((dim - 3) / 10, target().measure);
    }

    /**
     * @brief The shared memory the kernel needs for @p n_triangles triangles: the eight warp sums
     * (double), the tile's bit mask (one 32-bit word per 32 triangles, padded to an even number of
     * words), per triangle 9 scalars (its circumcircle and corners), and for the fitness measure
     * multi_resolution the lower halves of the tile's 4x4 block sums (3 scalars per block), for ssim
     * the colours of the tile's region (its window centres and their halo, 3 scalars per pixel) and
     * the three moments of its rows of one channel (3 scalars per row and window column).
     * Sized for the triangles in use rather than the most the individual allows, more blocks fit
     * on a multiprocessor. The most triangles an individual may have (500) fit with every measure.
     */
    [[nodiscard]] static constexpr std::size_t
    kernelSharedBytes(std::size_t n_triangles, FitnessMeasure measure = FitnessMeasure::pixel) {
        using T = gimage_fp_t;
        constexpr std::size_t scalars_per_triangle = 9;
        constexpr std::size_t coarse_scalars = (TILE / LEVEL2_EDGE) * (TILE / LEVEL2_EDGE) * 3;
        constexpr std::size_t region_scalars =
            (TILE + 2 * SSIM_RADIUS) * (TILE + 2 * SSIM_RADIUS) * 3 +
            (TILE + 2 * SSIM_RADIUS) * TILE * 3;
        const std::size_t words = (n_triangles + 31) / 32;
        return (TILE_PARTS / PART_GROUP) * sizeof(double) + (words + words % 2) * 4 +
               n_triangles * scalars_per_triangle * sizeof(T) +
               (measure == FitnessMeasure::multi_resolution ? coarse_scalars * sizeof(T) : 0) +
               (measure == FitnessMeasure::ssim ? region_scalars * sizeof(T) : 0);
    }
};

/******************************************************************************/

} /* namespace Gem::Geneva::MonaLisa */
