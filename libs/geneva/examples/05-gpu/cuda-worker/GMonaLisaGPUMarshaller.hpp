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
#include <type_traits>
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
        return kernelSharedBytes<gimage_fp_t>((dim - 3) / 10);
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
};

/******************************************************************************/

} /* namespace Gem::Geneva::MonaLisa */
