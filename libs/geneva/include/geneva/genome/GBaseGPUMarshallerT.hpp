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

// Standard header files go here
#include <algorithm>
#include <cstddef>
#include <exception>
#include <numeric>
#include <ranges>
#include <span>
#include <type_traits>
#include <vector>

// Geneva headers go here
#include "common/GCommonHelperFunctions.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/concurrency/GThreadPool.hpp" // the gather pool
#include "courtier/gpu/GGPUEvaluableI.hpp"
#include "courtier/gpu/GGPUMarshallerHandle.hpp" // GGPUMarshallerHandle, GPUScalarKind
#include "geneva/genome/GGenome.hpp"

namespace Gem::Geneva {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief Base scaffolding for a GPU marshaller of flat-genome individuals.
 *
 * The marshaller is the accelerator ADAPTER: it prepares a batch of individuals for the device (flatten)
 * and reconciles the device results back (scatter); it never runs the evaluation itself (the backend/kernel
 * does). This base supplies the parts of that adapter that are identical for every flat-genome problem, so a
 * concrete problem marshaller adds only the genuinely device-specific pieces:
 *
 *  - @c problemConstants() / @c problemConstantsStatic() -- the opaque blob the kernel also needs (default:
 *    none, inherited);
 *  - @c parallelWorkPerItem() -- intra-item device parallelism (default: 1, inherited).
 *
 * The GPU consumer is device-only: it never evaluates on the host. A CPU run uses the individual's own
 * @c evaluate() through a CPU consumer (e.g. --consumer stc), not this marshaller.
 *
 * The generic plumbing provided here implements the processing rule of the interface (stated on
 * @c GGPUEvaluableI: begin in flatten(), complete in scatter(), a failing item fails alone):
 *  - @c itemDimension() -- the flattened scalar count of one individual (its parameter count);
 *  - @c flatten() -- begins each individual's processing, then copies the EXTERNAL (range-folded)
 *    values of its @c scalar_type channel row-major straight into the device buffer: a @c float
 *    marshaller reads the genome's float parameters, a @c double marshaller its double parameters
 *    (GGenome::copyParameterValuesTo()), with no conversion and no per-item temporary; a large
 *    batch is split over the threads of a gather pool the marshaller owns;
 *  - @c scatter() -- completes each individual's processing with its device-computed fitness
 *    (@c GGenome::completeProcessing(): feasibility gate, policy transform, PROCESSED,
 *    post-processor).
 *
 * A derived marshaller that overrides @c flatten() or @c scatter() delegates to these.
 *
 * This sits in @c geneva (not @c courtier) because the generic flatten/scatter necessarily know the geneva
 * individual model (@c GGenome, @c individual_processing_result); it derives from courtier's
 * genome-agnostic @c GGPUEvaluableI, which stays free of the geneva layer.
 *
 * @tparam scalar_type The device ABI / flat-buffer element type (double for full parity, float for FP32 speed)
 */
template <typename scalar_type = double>
class GBaseGPUMarshallerT
  : public Gem::Courtier::GPU::GGPUEvaluableI<Gem::Geneva::Genome::GGenome, scalar_type>
  , public Gem::Courtier::GPU::GGPUMarshallerHandle {
    using base_type = Gem::Courtier::GPU::GGPUEvaluableI<Gem::Geneva::Genome::GGenome, scalar_type>;
    static_assert(
        std::is_same_v<scalar_type, float> || std::is_same_v<scalar_type, double>,
        "GBaseGPUMarshallerT supports only float or double device scalars."
    );

public:
    using item_ptr = base_type::item_ptr;

    /***************************************************************************/
    /**
     * @brief The device scalar this marshaller was instantiated for (its runtime witness).
     * @return @c GPUScalarKind::Float for a @c float marshaller, @c GPUScalarKind::Double for @c double
     */
    [[nodiscard]] Gem::Courtier::GPU::GPUScalarKind scalarKind() const override {
        if constexpr(std::is_same_v<scalar_type, float>) {
            return Gem::Courtier::GPU::GPUScalarKind::Float;
        }
        else {
            return Gem::Courtier::GPU::GPUScalarKind::Double;
        }
    }

    /***************************************************************************/
    /**
     * @brief The flattened scalar count of one individual (its parameter count in @c scalar_type).
     * @param item The individual whose flattened dimension is queried
     * @return The number of @c scalar_type values @c flatten() writes for this item
     */
    [[nodiscard]] std::size_t itemDimension(const item_ptr &item) const override {
        return item->template countParameters<scalar_type>();
    }

    /***************************************************************************/
    /**
     * @brief Begins every item's processing (its pre-processor runs), then copies its external
     * values row-major into @p params_out (@c scalar_type each). An item whose processing fails
     * here keeps its failure (EXCEPTION_CAUGHT) and is still flattened; scatter() leaves it alone.
     *
     * A large batch is gathered in parallel: it is split into contiguous parts of items, one per
     * thread of the marshaller's gather pool, each with a minimum number of scalars
     * (a smaller batch is gathered serially on the calling thread). Every item has its own row of
     * the buffer, so the parts write disjoint ranges, and the buffer is the same, bit for bit, as
     * a serial gather's. The pre-processors of distinct items may thus run concurrently, as they
     * do under a multi-threaded CPU consumer.
     *
     * @param items The batch to flatten (every item must be a due GGenome of uniform dimension)
     * @param params_out Filled with @c items.size() * itemDimension() scalars (parameter j of item i at i*dim + j)
     * @throws gem_exception if an item is not a GGenome, or if its pre-processor changed its
     *         dimension (its values would not fit its row of the buffer); in a parallel gather,
     *         the exception of the first failing part is thrown after all parts have finished
     */
    void
    flatten(std::span<const item_ptr> items, std::vector<scalar_type> &params_out) const override {
        if(items.empty()) {
            params_out.clear();
            return;
        }
        const std::size_t dim = this->itemDimension(items.front());
        params_out.resize(items.size() * dim);

        const std::size_t n_items = items.size();
        const auto n_parts = std::min<std::size_t>(
            {gather_pool_.getNThreads(), n_items, n_items * dim / MIN_SCALARS_PER_PART}
        );
        if(n_parts <= 1) {
            flattenItems_(items, 0, n_items, dim, params_out.data());
            return;
        }

        // Part k gathers the items [k * n_items / n_parts, (k + 1) * n_items / n_parts). Each part
        // records its exception in its own slot, so none is lost and the join never hangs.
        std::vector<std::size_t> parts(n_parts);
        std::ranges::iota(parts, std::size_t{0});
        std::vector<std::exception_ptr> failures(n_parts);
        gather_pool_.blocking_for_each(
            std::span<const std::size_t>(parts),
            [&](const std::size_t k) {
                try {
                    flattenItems_(
                        items,
                        k * n_items / n_parts,
                        (k + 1) * n_items / n_parts,
                        dim,
                        params_out.data()
                    );
                }
                catch(...) {
                    failures[k] = std::current_exception();
                }
            }
        );
        for(const std::exception_ptr &failure : failures) {
            if(failure) {
                std::rethrow_exception(failure);
            }
        }
    }

    /***************************************************************************/
    /**
     * @brief Completes each item's processing with its device-computed fitness (the item's
     * post-processor runs). An item whose processing failed in flatten() is left alone; one whose
     * completion fails keeps its failure, as on the CPU path, and the others are completed.
     * @param items The batch the fitness values belong to (in order)
     * @param fitness One fitness scalar per item, produced by the device/host evaluation
     * @param evaluation_time The time in seconds the evaluation of the whole batch took
     */
    void scatter(
        std::span<const item_ptr> items,
        const std::vector<scalar_type> &fitness,
        const double evaluation_time
    ) const override {
        for(auto const &[item, fit] : std::views::zip(items, fitness)) {
            if(not item->is_due_for_processing()) {
                continue; // its processing failed in flatten(); the failure is recorded on it
            }
            try {
                item->completeProcessing(
                    std::vector<Gem::Geneva::Genome::individual_processing_result>(
                        1,
                        Gem::Geneva::Genome::individual_processing_result(fit)
                    ),
                    evaluation_time
                );
            }
            catch(const Gem::Courtier::g_processing_exception &e) {
                // Recorded on the item (EXCEPTION_CAUGHT / ERROR_FLAGGED); its task ends here, so
                // it is reported here, as on the CPU path.
                GEM_LOGGER
                    << "The completion of a work item with its device-computed fitness failed:"
                    << '\n'
                    << e.what() << '\n'
                    << GEM_ERROR;
            }
        }
    }

private:
    /// The fewest scalars a part of a parallel gather has; a batch with fewer gathers serially
    static constexpr std::size_t MIN_SCALARS_PER_PART = std::size_t{1} << 15;
    /// The threads of the gather pool: the gather is bound by memory traffic, more do not help
    static constexpr unsigned int N_GATHER_THREADS = 8;

    /***************************************************************************/
    /**
     * @brief Begins the processing of the items [@p first, @p last) of @p items and copies their
     * external values into their rows of @p params_out (see flatten()).
     * @param items The whole batch
     * @param first The position of the first item to flatten
     * @param last The position after the last item to flatten
     * @param dim The dimension of every item of the batch
     * @param params_out The batch's buffer of @c items.size() * dim scalars
     * @throws gem_exception if an item is not a GGenome or its pre-processor changed its dimension
     */
    void flattenItems_(
        std::span<const item_ptr> items,
        const std::size_t first,
        const std::size_t last,
        const std::size_t dim,
        scalar_type *const params_out
    ) const {
        for(std::size_t i = first; i < last; ++i) {
            const auto *flat = dynamic_cast<const Gem::Geneva::Genome::GGenome *>(items[i].get());
            if(flat == nullptr) {
                throw Gem::Common::gem_exception(
                    Gem::Common::g_error_streamer()
                    << "A work item is not a GGenome; a GPU marshaller requires flat-genome"
                    << " individuals." << '\n'
                );
            }
            try {
                // The pre-processor runs before the device sees the values
                items[i]->beginProcessing();
            }
            catch(const Gem::Courtier::g_processing_exception &e) {
                // Recorded on the item (EXCEPTION_CAUGHT); it fails alone. Its task ends here, so
                // it is reported here, as on the CPU path.
                GEM_LOGGER << "The pre-processing of work item " << i << " failed:" << '\n'
                           << e.what() << '\n'
                           << GEM_ERROR;
            }
            // The consumer checked the uniform dimension before the pre-processors ran; a
            // pre-processor that changed it would make copyParameterValuesTo() write past the item's row.
            if(const std::size_t item_dim = this->itemDimension(items[i]); item_dim != dim) {
                throw Gem::Common::gem_exception(
                    Gem::Common::g_error_streamer()
                    << "Work item " << i << " has " << item_dim << " parameters after its"
                    << " pre-processing, the batch " << dim << "." << '\n'
                    << "A pre-processor must not change the number of parameters of an item"
                    << " evaluated on a device." << '\n'
                );
            }
            // copyParameterValuesTo() writes the external (range-folded) values of the scalar_type
            // channel straight into the item's row -- no per-item temporary.
            flat->copyParameterValuesTo(params_out + i * dim);
        }
    }

    /// Gathers the parts of a large batch in flatten(); its workers wait idle between batches
    mutable Gem::Common::Concurrency::GThreadPool gather_pool_{
        "marshaller:gather",
        N_GATHER_THREADS,
        Gem::Common::Concurrency::ThreadElasticity::Elastic
    };
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva */
