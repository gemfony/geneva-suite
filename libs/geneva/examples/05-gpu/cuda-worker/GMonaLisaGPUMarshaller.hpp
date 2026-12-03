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
#include <type_traits>
#include <utility>
#include <vector>

// Geneva headers
#include "GImageScalar.hpp"
#include "GMonaLisaProblem.hpp"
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

    /**
     * @brief One block of TILE_PARTS (256) threads per individual, one pixel of a tile each, so a
     * small population still fills the GPU.
     */
    [[nodiscard]] int parallelWorkPerItem() const override {
        return TILE_PARTS;
    }

    /**
     * @brief The kernel's shared memory (kernels/monalisa_eval_*.cu), for an individual of
     * @p dim scalars; see kernelSharedBytes(). The GPU consumer refuses more than a block gets.
     */
    [[nodiscard]] std::size_t sharedMemoryPerBlock(std::size_t dim) const override {
        return kernelSharedBytes<gimage_fp_t>((dim - 3) / 10, target().measure);
    }

    /**
     * @brief The shared memory the kernel of the scalar @p T needs for @p n_triangles triangles:
     * the eight warp sums (double), the tile's bit mask (one 32-bit word per 32 triangles, padded to
     * an even number of words), per triangle 9 scalars in the float kernel (its circumcircle and
     * corners) or 6 in the double kernel (its corners), and for the fitness measure
     * multi_resolution the lower halves of the tile's 4x4 block sums (3 scalars per block), for ssim
     * the colours of the tile's region (its window centres and their halo, 3 scalars per pixel) and
     * the moments of its rows (per row and window column three in the float kernel, which sums the
     * three moments of a channel at once, one in the double kernel, which sums them one by one: three
     * would not fit 500 triangles into 48 KB).
     * Sized for the triangles in use rather than the most the individual allows, more blocks fit
     * on a multiprocessor. The most triangles an individual may have (500) fit with every measure.
     */
    template <typename T>
    [[nodiscard]] static constexpr std::size_t
    kernelSharedBytes(std::size_t n_triangles, FitnessMeasure measure = FitnessMeasure::pixel) {
        constexpr std::size_t scalars_per_triangle = std::is_same_v<T, float> ? 9 : 6;
        constexpr std::size_t coarse_scalars = (TILE / LEVEL2_EDGE) * (TILE / LEVEL2_EDGE) * 3;
        constexpr std::size_t moments_per_row = std::is_same_v<T, float> ? 3 : 1;
        constexpr std::size_t region_scalars =
            (TILE + 2 * SSIM_RADIUS) * (TILE + 2 * SSIM_RADIUS) * 3 +
            (TILE + 2 * SSIM_RADIUS) * TILE * moments_per_row;
        const std::size_t words = (n_triangles + 31) / 32;
        return (TILE_PARTS / PART_GROUP) * sizeof(double) + (words + words % 2) * 4 +
               n_triangles * scalars_per_triangle * sizeof(T) +
               (measure == FitnessMeasure::multi_resolution ? coarse_scalars * sizeof(T) : 0) +
               (measure == FitnessMeasure::ssim ? region_scalars * sizeof(T) : 0);
    }
};

/******************************************************************************/

} /* namespace Gem::Geneva::MonaLisa */
