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
#include <array>
#include <cstddef>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

// Geneva headers
#include "GImageScalar.hpp"
#include "GMonaLisaProblem.hpp"
#include "courtier/batch/GCUDAKernelNeedsI.hpp" // what the CUDA kernel asks of the problem
#include "geneva/genome/GGenomeMarshallerT.hpp" // generic pack/unpack/itemDimension scaffolding

namespace Gem::Geneva::MonaLisa {

/******************************************************************************/
/**
 * The evaluation marshaller of the Mona-Lisa problem of the example cuda-worker.
 *
 * The generic prepare/reconcile plumbing (itemDimension / pack / unpack) is inherited from
 * GGenomeMarshallerT; this class supplies only the problem-specific device pieces, the last four
 * as courtier's GCUDAKernelNeedsI, which the CUDA backend asks for:
 *
 * packedContainers()  "triangles" (10 scalars per triangle), then "background" (3 scalars).
 * problemConstants()  packs, as scalars, the container table of the two (GGenomeMarshallerT::
 *                     containerTable(): [2, offset, length, offset, length]), then
 *                     [W, H, target(W*H*3)] -- the loaded target image; for
 *                     multi_resolution followed by [weight1, weight2, level1, level2] (Pyramid),
 *                     for ssim by [window weights, the target's window statistics]
 *                     (SsimStatistics), for ms_ssim by the same for scale 1 and then per scale
 *                     2..5 [the target at that scale, its window statistics] (MsSsimStatistics),
 *                     for flip by [the constants, the target's filtered values] (FlipStatistics).
 *                     Built and uploaded once, after the first batch is packed.
 * kernelDefinitions() MONALISA_FITNESS_MEASURE, the run's fitness measure (FitnessMeasure), so the
 *                     kernel is compiled for that measure only.
 * parallelWorkPerItem() 256 cooperating threads per individual, one pixel of a tile each.
 * sharedMemoryPerBlock() the kernel's cache of the individual's triangles and the list of the
 *                     current tile, sized for the triangles of the batch.
 * scratchBytesPerItem() for ms_ssim the device memory of the individual's image at scales 2..5.
 *
 * A CPU run uses the individual's own evaluate() through a CPU consumer (e.g. --consumer threads),
 * whose score() takes the same steps as the device kernel.
 *
 * One kernel launch per batch: minimal kernels, full bulk.
 *
 * The scalar is float (gimage_fp_t, see GImageScalar.hpp) end-to-end:
 * GGenomeMarshallerT<gimage_fp_t>, so the genome and fitness flat buffers, the device ABI and the
 * CUDA kernel (kernels/monalisa_eval.cu, named in config/GCUDABackend.json) all use it -- no
 * widening/narrowing.
 */
class GMonaLisaGPUMarshaller final
  : public Gem::Geneva::GGenomeMarshallerT<gimage_fp_t>
  , public Gem::Courtier::Batch::GCUDAKernelNeedsI {
public:
    //! [monalisa-marshaller]
    [[nodiscard]] std::vector<std::string> packedContainers() const override {
        return {"triangles", "background"};
    }

    [[nodiscard]] std::vector<std::byte> problemConstants() const override {
        return problemConstantsOf(target(), containerTable());
    }

    /**
     * @brief The problem constants of the target @p t in the layout of its fitness measure, behind
     * the container table @p table of the packed rows
     */
    [[nodiscard]] static std::vector<std::byte>
    problemConstantsOf(const Target &t, const std::vector<gimage_fp_t> &table) {
        std::vector<gimage_fp_t> blob(table);
        blob.reserve(table.size() + 2 + t.rgb.size());
        blob.push_back(static_cast<gimage_fp_t>(t.width));
        blob.push_back(static_cast<gimage_fp_t>(t.height));
        // The target image already uses the selected scalar -- pack it natively.
        blob.insert(blob.end(), t.rgb.begin(), t.rgb.end());
        if(t.measure == FitnessMeasure::MULTI_RESOLUTION) {
            blob.push_back(t.pyramid.weight1);
            blob.push_back(t.pyramid.weight2);
            blob.insert(blob.end(), t.pyramid.level1.begin(), t.pyramid.level1.end());
            blob.insert(blob.end(), t.pyramid.level2.begin(), t.pyramid.level2.end());
        }
        if(t.measure == FitnessMeasure::SSIM) {
            blob.insert(blob.end(), t.ssim.weights.begin(), t.ssim.weights.end());
            blob.insert(blob.end(), t.ssim.target.begin(), t.ssim.target.end());
        }
        if(t.measure == FitnessMeasure::MS_SSIM) {
            const auto &w = t.ms_ssim.windows;
            blob.insert(blob.end(), w[0].weights.begin(), w[0].weights.end());
            blob.insert(blob.end(), w[0].target.begin(), w[0].target.end());
            for(int j = 1; j < MS_SSIM_SCALES; ++j) {
                const auto &scale = t.ms_ssim.scales[static_cast<std::size_t>(j - 1)];
                blob.insert(blob.end(), scale.begin(), scale.end());
                const auto &stats = w[static_cast<std::size_t>(j)].target;
                blob.insert(blob.end(), stats.begin(), stats.end());
            }
        }
        if(t.measure == FitnessMeasure::FLIP) {
            // The constants in the order of FlipConstants, which the kernel's struct repeats
            const auto &c = t.flip.constants;
            const auto append = [&blob](const auto &v) {
                blob.insert(blob.end(), v.begin(), v.end());
            };
            append(c.luminance);
            append(c.red_green);
            append(c.blue_yellow1);
            append(c.blue_yellow2);
            append(c.blur);
            append(c.edge);
            append(c.point);
            append(c.to_xyz);
            append(c.to_rgb);
            append(std::array{c.share1, c.share2, c.knee, c.steep, c.flat});
            append(t.flip.target);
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
     * @brief The kernel's shared memory (kernels/monalisa_eval.cu), for the triangles of the
     * container "triangles" of the batch; see kernelSharedBytes(). The CUDA backend refuses more
     * than a block gets.
     */
    [[nodiscard]] std::size_t sharedMemoryPerBlock(std::size_t /*dim*/) const override {
        // The table is [2, triangles offset, triangles length, background offset, length]
        return kernelSharedBytes(
            static_cast<std::size_t>(containerTable()[2]) / 10,
            target().measure
        );
    }

    /** @brief The device memory of an individual the kernel needs; see kernelScratchBytes(). */
    [[nodiscard]] std::size_t scratchBytesPerItem(std::size_t /*dim*/) const override {
        const Target &t = target();
        return kernelScratchBytes(t.width, t.height, t.measure);
    }

    /**
     * @brief The device memory per individual the kernel needs for a @p width x @p height target
     * and the fitness measure @p measure: for ms_ssim the rendered image at scales 2 to 5 (each
     * halved, 3 scalars per pixel), none for the other measures.
     */
    [[nodiscard]] static constexpr std::size_t
    kernelScratchBytes(int width, int height, FitnessMeasure measure) {
        if(measure != FitnessMeasure::MS_SSIM) {
            return 0;
        }
        std::size_t scalars = 0;
        for(int j = 1; j < MS_SSIM_SCALES; ++j) {
            scalars += static_cast<std::size_t>(scaleEdge(width, j)) *
                       static_cast<std::size_t>(scaleEdge(height, j)) * 3;
        }
        return scalars * sizeof(gimage_fp_t);
    }

    /**
     * @brief The shared memory the kernel needs for @p n_triangles triangles: the eight warp sums
     * (double), the tile's bit mask (one 32-bit word per 32 triangles, padded to an even number of
     * words), per triangle 9 scalars (its circumcircle and corners), and for the fitness measure
     * multi_resolution the lower halves of the tile's 4x4 block sums (3 scalars per block), for ssim
     * and ms_ssim the colours of the tile's region (its window centres and their halo, 3 scalars per pixel) and
     * the three moments of its rows of one channel (3 scalars per row and window column), for flip
     * the differences of the tile's region (the tile and a halo of 10 pixels, 3 scalars per pixel)
     * and four sums of its rows per column of the tile.
     * Sized for the triangles in use rather than the most the individual allows, more blocks fit
     * on a multiprocessor. The most triangles an individual may have (500) fit with every measure.
     */
    [[nodiscard]] static constexpr std::size_t
    kernelSharedBytes(std::size_t n_triangles, FitnessMeasure measure = FitnessMeasure::PIXEL) {
        using T = gimage_fp_t;
        constexpr std::size_t SCALARS_PER_TRIANGLE = 9;
        constexpr std::size_t COARSE_SCALARS =
            std::size_t{TILE / LEVEL2_EDGE} * (TILE / LEVEL2_EDGE) * 3;
        constexpr std::size_t REGION_SCALARS =
            (TILE + 2 * SSIM_RADIUS) * (TILE + 2 * SSIM_RADIUS) * 3 +
            (TILE + 2 * SSIM_RADIUS) * TILE * 3;
        constexpr std::size_t FLIP_REGION = TILE + 2 * FLIP_RADIUS;
        constexpr std::size_t FLIP_SCALARS = FLIP_REGION * FLIP_REGION * 3 + FLIP_REGION * TILE * 4;
        const std::size_t words = (n_triangles + 31) / 32;
        return (TILE_PARTS / PART_GROUP) * sizeof(double) + (words + words % 2) * 4 +
               n_triangles * SCALARS_PER_TRIANGLE * sizeof(T) +
               (measure == FitnessMeasure::MULTI_RESOLUTION ? COARSE_SCALARS * sizeof(T) : 0) +
               (measure == FitnessMeasure::SSIM || measure == FitnessMeasure::MS_SSIM
                    ? REGION_SCALARS * sizeof(T)
                    : 0) +
               (measure == FitnessMeasure::FLIP ? FLIP_SCALARS * sizeof(T) : 0);
    }
};

/******************************************************************************/

} /* namespace Gem::Geneva::MonaLisa */
