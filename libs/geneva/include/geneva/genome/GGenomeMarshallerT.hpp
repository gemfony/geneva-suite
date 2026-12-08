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
#include <cstdint>
#include <exception>
#include <limits>
#include <numeric>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// Geneva headers go here
#include "common/GCommonHelperFunctions.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/concurrency/GThreadPool.hpp" // the gather pool
#include "courtier/batch/GEvaluationMarshallerIT.hpp"
#include "geneva/genome/GGenome.hpp"

namespace Gem::Geneva {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief The marshaller of flat-genome individuals, for any evaluation backend of the batch
 * consumer (courtier's GBatchConsumerT).
 *
 * The marshaller is the evaluation backend's ADAPTER: it prepares a batch of individuals for the
 * backend (pack) and reconciles the backend's results back (unpack); it never runs the evaluation
 * itself. It reads a genome only through the genome's read calls, never by offsets of its own. A
 * problem whose backend needs nothing beyond the packed batch uses it as it is; a concrete problem
 * marshaller adds only what its backend needs besides:
 *
 *  - @c problemConstants() / @c problemConstantsStatic() -- the opaque constants the backend also
 *    needs (default: none, inherited);
 *  - a backend's own interface, implemented beside this one (a CUDA kernel's needs:
 *    courtier's GCUDAKernelNeedsI).
 *
 * The batch consumer never evaluates on the host by itself. A run on the CPU uses the individual's
 * own @c evaluate() through a CPU consumer (e.g. --consumer threads), not this marshaller.
 *
 * The generic plumbing provided here implements the processing rule of the interface (stated on
 * @c GEvaluationMarshallerIT: begin in pack(), complete in unpack(), a failing item fails alone):
 *  - @c itemDimension() -- the packed scalar count of one individual (its parameter count);
 *  - @c resultsPerItem() -- the individual's number of evaluation criteria;
 *  - @c pack() -- begins each individual's processing, then copies the EXTERNAL (range-folded)
 *    values of its @c scalar_type channel row-major straight into the batch's buffer: a @c float
 *    marshaller reads the genome's float parameters, a @c double marshaller its double parameters
 *    (GGenome::copyParameterValuesTo()), with no conversion and no per-item temporary; a large
 *    batch is split over the threads of a gather pool the marshaller owns;
 *  - @c packedContainers() -- the containers of the genome a row holds, each contiguous, in the
 *    given order (default: none, the channel in genome order); their offsets and lengths in a row
 *    are @c containerTable(), which a problem marshaller puts where its backend reads it (in front
 *    of its problem constants), so a kernel finds its parts by container, not by a length formula;
 *  - @c unpack() -- completes each individual's processing with its raw results
 *    (@c GGenome::completeProcessing(): feasibility gate, policy transform, PROCESSED,
 *    post-processor), or fails it with the reason the backend wrote.
 *
 * A derived marshaller that overrides @c pack() or @c unpack() delegates to these.
 *
 * A marshaller object is used by one thread at a time, as the batch consumer does (it packs, asks
 * for the constants and unpacks on its one evaluation thread): pack() records the plan of the
 * batch's layout, which the next pack() and containerTable() read. Two consumers use two
 * marshallers.
 *
 * This sits in @c geneva (not @c courtier) because the generic pack/unpack necessarily know the
 * geneva individual model (@c GGenome, @c GIndividualProcessingResult); it derives from courtier's
 * genome-agnostic @c GEvaluationMarshallerIT, which stays free of the geneva layer.
 *
 * @tparam scalar_type The element of the packed parameters and the results (double for full
 *         parity, float for FP32 device speed)
 */
template <typename scalar_type>
class GGenomeMarshallerT
  : public Gem::Courtier::Batch::
        GEvaluationMarshallerIT<Gem::Geneva::Genome::GGenome, scalar_type> {
    using base_type =
        Gem::Courtier::Batch::GEvaluationMarshallerIT<Gem::Geneva::Genome::GGenome, scalar_type>;
    static_assert(
        std::is_same_v<scalar_type, float> || std::is_same_v<scalar_type, double>,
        "GGenomeMarshallerT supports only float or double scalars."
    );

public:
    using item_ptr = base_type::item_ptr;

    /***************************************************************************/
    /**
     * @brief The packed scalar count of one individual (its parameter count in @c scalar_type).
     * @param item The individual whose packed dimension is queried
     * @return The number of @c scalar_type values @c pack() writes for this item
     */
    [[nodiscard]] std::size_t itemDimension(const item_ptr &item) const override {
        return item->template countParameters<scalar_type>();
    }

    /***************************************************************************/
    /**
     * @brief The individual's number of evaluation criteria
     * @param item The individual
     * @return The number of raw results its evaluation yields
     */
    [[nodiscard]] std::size_t resultsPerItem(const item_ptr &item) const override {
        return item->numberOfResults();
    }

    /***************************************************************************/
    /**
     * @brief The containers (GGenomeBuilder::addContainer()) whose values a row of the batch holds,
     * by path, each container's values contiguous and the containers in this order. Together they
     * must hold every parameter of @c scalar_type exactly once. Default: none, the row is the
     * channel in genome order.
     * @return The paths of the packed containers
     */
    [[nodiscard]] virtual std::vector<std::string> packedContainers() const {
        return {};
    }

    /**
     * @brief Where the packed containers lie in a row of the last batch packed: [n, offset_0,
     * length_0, ..., offset_n-1, length_n-1] in the order of packedContainers() (n = 0 without
     * packed containers). Computed with the pack plan, once per change of the layout. Not to be
     * called while a pack() of the same marshaller runs on another thread.
     * @return The table, in @c scalar_type
     * @throws GException if no batch with packed containers has been packed yet
     */
    [[nodiscard]] std::vector<scalar_type> containerTable() const {
        std::vector<scalar_type> table{static_cast<scalar_type>(plan_.containers.size())};
        Gem::Common::checkThat(
            plan_.packed or packedContainers().empty(),
            "containerTable(): no batch has been packed yet"
        );
        for(const Range &c : plan_.containers) {
            table.push_back(static_cast<scalar_type>(c.first));
            table.push_back(static_cast<scalar_type>(c.length));
        }
        return table;
    }

    /***************************************************************************/
    /**
     * @brief Begins every item's processing (its pre-processor runs), then copies its external
     * values row-major into @p parameters (@c scalar_type each). An item whose processing fails
     * here keeps its failure (EXCEPTION_CAUGHT) and is still packed; unpack() leaves it alone.
     *
     * A large batch is gathered in parallel: it is split into contiguous parts of items, one per
     * thread of the marshaller's gather pool, each with a minimum number of scalars
     * (a smaller batch is gathered serially on the calling thread). Every item has its own row of
     * the buffer, so the parts write disjoint ranges, and the buffer is the same, bit for bit, as
     * a serial gather's. The pre-processors of distinct items may thus run concurrently, as they
     * do under a multi-threaded CPU consumer.
     *
     * @param items The batch to pack (every item must be a due GGenome of uniform dimension)
     * @param parameters Filled with @c items.size() * itemDimension() scalars (parameter j of item
     *        i at i*dim + j)
     * @throws GException before any item's processing begins, if an item has parameters of
     *         another type than @c scalar_type or the items do not share one layout
     *         (checkPackable_()), or its packed containers do not hold each of these
     *         parameters once, or the layout changed under static problem constants
     *         (updatePlan_()); if an item is not a GGenome, or if its pre-processor changed its
     *         dimension (its values would not fit its row of the buffer); in a parallel gather, the
     *         exception of the first failing part is thrown after all parts have finished
     */
    void
    pack(std::span<const item_ptr> items, std::vector<scalar_type> &parameters) const override {
        if(items.empty()) {
            parameters.clear();
            return;
        }
        checkPackable_(items);
        updatePlan_(*items.front()->layout());
        const std::size_t dim = this->itemDimension(items.front());
        parameters.resize(items.size() * dim);

        const std::size_t n_items = items.size();
        // A part of a parallel gather has at least 2^15 scalars; a smaller batch gathers serially
        const auto n_parts = std::min<std::size_t>(
            {gather_pool_.nThreads(), n_items, n_items * dim / (std::size_t{1} << 15)}
        );
        if(n_parts <= 1) {
            packItems_(items, 0, n_items, dim, parameters.data());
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
                    packItems_(
                        items,
                        k * n_items / n_parts,
                        (k + 1) * n_items / n_parts,
                        dim,
                        parameters.data()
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
     * @brief Completes each item's processing with its raw results (the item's post-processor
     * runs), or fails it with the reason the backend wrote for it. An item whose processing failed
     * in pack() is left alone; one whose completion fails keeps its failure, as on the CPU path,
     * and the others are completed.
     * @param items The batch the results belong to (in order)
     * @param batch The evaluated batch: batch.n_results raw results per item, in the order
     *        evaluate() returns them, and a reason per item the backend could not evaluate
     * @param evaluation_time The time in seconds the evaluation of the whole batch took
     */
    void unpack(
        std::span<const item_ptr> items,
        const Gem::Courtier::Batch::BatchView<scalar_type> &batch,
        const double evaluation_time
    ) const override {
        std::vector<Gem::Geneva::Genome::GIndividualProcessingResult> results;
        for(std::size_t i = 0; i < items.size(); ++i) {
            const auto &item = items[i];
            if(not item->is_due_for_processing()) {
                continue; // its processing failed in pack(); the failure is recorded on it
            }
            if(not batch.failures[i].empty()) {
                // Its task ends here, so it is reported here, as on the CPU path
                GEM_LOGGER << "The backend could not evaluate work item " << i << ":" << '\n'
                           << batch.failures[i] << '\n'
                           << GEM_ERROR;
                Gem::Courtier::Batch::failProcessing(*item, batch.failures[i], evaluation_time);
                continue;
            }
            results.clear();
            for(const scalar_type value :
                batch.results.subspan(i * batch.n_results, batch.n_results)) {
                results.emplace_back(static_cast<double>(value));
            }
            try {
                item->completeProcessing(results, evaluation_time);
            }
            catch(const Gem::Courtier::GProcessingException &e) {
                // Recorded on the item (EXCEPTION_CAUGHT / ERROR_FLAGGED); its task ends here, so
                // it is reported here, as on the CPU path.
                GEM_LOGGER << "The completion of a work item with the results of its batch failed:"
                           << '\n'
                           << e.what() << '\n'
                           << GEM_ERROR;
            }
        }
    }

private:
    /***************************************************************************/
    /**
     * @brief Refuses, before any item's processing begins, a batch this marshaller cannot pack
     * whole: an item with parameters of another type than @c scalar_type (they would be left out
     * of its row, so the backend would evaluate an incomplete genome), and items whose layouts
     * differ (a backend that reads a row by positions would misread one of them, even at the same
     * length). Packing several types of parameters, and items of several layouts in one batch,
     * are not supported.
     * @param items The batch
     * @throws GException naming the first item that cannot be packed and why
     */
    void checkPackable_(std::span<const item_ptr> items) const {
        const auto first_layout = items.front()->layout();
        for(std::size_t i = 0; i < items.size(); ++i) {
            const auto &item = items[i];
            const std::size_t all = item->template countParameters<double>() +
                                    item->template countParameters<float>() +
                                    item->template countParameters<std::int32_t>() +
                                    item->template countParameters<bool>();
            const std::size_t packed = item->template countParameters<scalar_type>();
            if(all != packed) {
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "GGenomeMarshallerT<"
                    << (std::is_same_v<scalar_type, float> ? "float" : "double")
                    << "> packs the parameters of its scalar type only, but work item " << i
                    << " has " << all - packed << " parameters of other types (of " << all << ")."
                    << '\n'
                    << "Packing several types of parameters is not supported: give the genome"
                    << " parameters of the marshaller's scalar type only." << '\n'
                );
            }
            const auto layout = item->layout();
            if(layout != first_layout && layout->layoutId() != first_layout->layoutId()) {
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "Work item " << i << " has another layout than work item 0; the items of"
                    << " a batch evaluated by GGenomeMarshallerT share one layout." << '\n'
                    << "Items of several layouts in one batch are not supported." << '\n'
                );
            }
        }
    }

    /***************************************************************************/
    /**
     * @brief Begins the processing of the items [@p first, @p last) of @p items and copies their
     * external values into their rows of @p parameters (see pack()).
     * @param items The whole batch
     * @param first The position of the first item to pack
     * @param last The position after the last item to pack
     * @param dim The dimension of every item of the batch
     * @param parameters The batch's buffer of @c items.size() * dim scalars
     * @throws GException if an item is not a GGenome or its pre-processor changed its dimension
     */
    void packItems_(
        std::span<const item_ptr> items,
        const std::size_t first,
        const std::size_t last,
        const std::size_t dim,
        scalar_type *const parameters
    ) const {
        for(std::size_t i = first; i < last; ++i) {
            const auto *flat = dynamic_cast<const Gem::Geneva::Genome::GGenome *>(items[i].get());
            if(flat == nullptr) {
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "A work item is not a GGenome; GGenomeMarshallerT requires flat-genome"
                    << " individuals." << '\n'
                );
            }
            try {
                // The pre-processor runs before the backend sees the values
                items[i]->beginProcessing();
            }
            catch(const Gem::Courtier::GProcessingException &e) {
                // Recorded on the item (EXCEPTION_CAUGHT); it fails alone. Its task ends here, so
                // it is reported here, as on the CPU path.
                GEM_LOGGER << "The pre-processing of work item " << i << " failed:" << '\n'
                           << e.what() << '\n'
                           << GEM_ERROR;
            }
            // The consumer checked the uniform dimension before the pre-processors ran; a
            // pre-processor that changed it would not fit the item's row.
            if(const std::size_t item_dim = this->itemDimension(items[i]); item_dim != dim) {
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "Work item " << i << " has " << item_dim << " parameters after its"
                    << " pre-processing, the batch " << dim << "." << '\n'
                    << "A pre-processor must not change the number of parameters of an item"
                    << " evaluated in a batch." << '\n'
                );
            }
            // The external (range-folded) values of the scalar_type channel go straight into the
            // item's row -- no per-item temporary; with packed containers range by range of the
            // plan.
            scalar_type *const row = parameters + (i * dim);
            if(plan_.copies.empty()) {
                flat->copyParameterValuesTo(std::span<scalar_type>(row, dim));
            }
            for(std::size_t pos = 0; const Range &copy : plan_.copies) {
                flat->copyParameterRangeTo_(
                    std::span<scalar_type>(row + pos, copy.length),
                    copy.first
                );
                pos += copy.length;
            }
        }
    }

    /***************************************************************************/
    /** @brief A range of values: in a channel (a copy of the plan) or in a row (a container) */
    struct Range {
        std::size_t first = 0;
        std::size_t length = 0;
    };

    /** @brief What pack() copies for the items of one layout, computed when the layout changes */
    struct PackPlan {
        bool packed = false;                       ///< whether a layout has been planned
        Gem::Geneva::Genome::LayoutId layout_id{}; ///< the layout planned for
        std::vector<Range> copies;     ///< the channel ranges a row is copied from, in row order
        std::vector<Range> containers; ///< the packed containers in a row
    };

    /**
     * @brief Plans the rows of the layout @p layout, unless it was planned last: the channel
     * ranges of the groups of each packed container in turn, adjacent ranges merged, and where
     * each container lies in a row. Runs in pack(), on the one thread that packs (the batch
     * consumer's evaluation thread), before the gather.
     * @param layout The layout of the batch's items
     * @throws GException if a packed container does not exist, or the packed containers do not
     *         hold every parameter of @c scalar_type exactly once; if the layout changed since
     *         the last batch while the problem constants are static, as the consumer would keep
     *         constants that carry the container table of the old layout
     */
    void updatePlan_(const Gem::Geneva::Genome::GGenomeLayout &layout) const {
        if(plan_.packed and plan_.layout_id == layout.layoutId()) {
            return;
        }
        Gem::Common::checkThat(
            not plan_.packed or plan_.containers.empty() or not this->problemConstantsStatic(),
            "GGenomeMarshallerT: a batch has another layout than the batch before. The container"
            " table of the packed containers would change, but static problem constants (built"
            " once) keep the table of the old layout; a marshaller whose layout changes returns"
            " problemConstantsStatic() == false"
        );
        const std::vector<std::string> paths = packedContainers();
        constexpr auto TAG = std::is_same_v<scalar_type, float> ? Genome::ChannelTag::FLOAT
                                                                : Genome::ChannelTag::DOUBLE;
        const auto &channel = [&layout] -> const auto & {
            if constexpr(std::is_same_v<scalar_type, float>) {
                return layout.f;
            }
            else {
                return layout.d;
            }
        }();
        PackPlan plan{.packed = true, .layout_id = layout.layoutId()};
        std::vector<std::uint8_t> held(channel.size(), 0);
        std::size_t row = 0;
        for(const std::string &path : paths) {
            Gem::Common::checkThat(
                layout.containerId(path).has_value(),
                "GGenomeMarshallerT: the genome has no packed container \"",
                path,
                "\""
            );
            const std::size_t start = row;
            for(const Genome::GroupRef &g : layout.groupsInContainer(path)) {
                if(g.channel != TAG) {
                    continue;
                }
                const auto &group = channel.groups[g.index];
                std::fill_n(held.begin() + group.start, group.len, std::uint8_t{1});
                if(not plan.copies.empty() and
                   plan.copies.back().first + plan.copies.back().length == group.start) {
                    plan.copies.back().length += group.len;
                }
                else {
                    plan.copies.push_back(Range{.first = group.start, .length = group.len});
                }
                row += group.len;
            }
            plan.containers.push_back(Range{.first = start, .length = row - start});
        }
        // A container named twice (or inside another one named) holds a value twice
        Gem::Common::checkThat(
            paths.empty() or
                (row == channel.size() and std::cmp_equal(std::ranges::count(held, 1), row) and
                 row < (std::size_t{1}
                        << static_cast<std::size_t>(std::numeric_limits<scalar_type>::digits))),
            "GGenomeMarshallerT: the packed containers hold ",
            row,
            " values of the genome's ",
            channel.size(),
            " parameters of the marshaller's scalar type; they must hold each of them once"
        );
        plan_ = std::move(plan);
    }

    /// The plan of the layout packed last (one thread at a time per marshaller object)
    mutable PackPlan plan_;
    /// Gathers the parts of a large batch in pack(); its workers wait idle between batches
    mutable Gem::Common::Concurrency::GThreadPool gather_pool_{8};
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva */
