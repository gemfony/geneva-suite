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
#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

// Boost header files go here

// Geneva header files go here
#include "common/GFixedSizePriorityQueueT.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"

namespace Gem::Geneva::Genome {

/******************************************************************************/
/**
 * @brief The archive of best individuals an optimization algorithm keeps.
 *
 * A fixed-size priority queue over GGenome objects, ordered by the min-only
 * transformed fitness (optimization algorithms only understand minimization, so
 * "lower is better" is this queue's only mode of operation).
 *
 * The archive **solely owns** its individuals: it is a
 * Gem::Common::GUniquePtrFixedSizePriorityQueueT, matching the unique_ptr-owned
 * population it is fed from, so no handle ever crosses an ownership boundary. An
 * algorithm that wants its population recorded calls addClone() — the archive then
 * holds independent copies that later generations cannot mutate underneath it — and
 * an algorithm that genuinely hands an individual over calls add() with an rvalue.
 *
 * Only individuals that have actually been processed are admitted; that rule lives
 * in the isValid() override, which is the base class's single admission gate. Two
 * individuals with equal parameter values and equal fitness count as one entry, of which
 * the archive keeps one (isSameEntry()): a parent that survives several iterations, or an
 * individual that went on from one algorithm of a chain to the next, is recorded once. A point
 * that was evaluated again with another result, as with a noisy objective, is another entry.
 */
class GGenomeFixedSizePriorityQueue // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GReflectiveInterfaceT<
        GGenomeFixedSizePriorityQueue,
        Gem::Common::GUniquePtrFixedSizePriorityQueueT<GGenome>> {
    ///////////////////////////////////////////////////////////////////////
    // Gem::Weft::GAccess default-constructs this concrete type on load;
    // GReflectiveInterfaceAccess lets the mixin reach the (empty) localMembers_().
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief This class adds no own members; the explicit empty declaration is required
     * (the mixin's deleted fallback rejects a missing one).
     */
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GGenomeFixedSizePriorityQueue";

    GGenomeFixedSizePriorityQueue() = default;

    /**
     * @brief Initialization with the maximum size
     */
    explicit GGenomeFixedSizePriorityQueue(const std::size_t &max_size);
    /**
     * @brief The copy constructor
     *
     * @param cp A constant reference to another GGenomeFixedSizePriorityQueue object to be copied
     */
    GGenomeFixedSizePriorityQueue(const GGenomeFixedSizePriorityQueue &cp) = default;
    ~GGenomeFixedSizePriorityQueue() override = default;

    /**
     * @brief Whether two individuals have equal parameter values, and so are one point
     */
    [[nodiscard]] static bool samePoint(const GGenome &a, const GGenome &b);

    /**
     * @brief The position of the first item with the dirty flag set, if there is one
     */
    [[nodiscard]] std::optional<std::size_t> firstDirtyPosition() const;
    /**
     * @brief Emits information about the "dirty flag" of all items
     */
    [[nodiscard]] std::string getCleanStatus() const;

protected:
    // load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base from class_name and the empty localMembers_().

    /***************************************************************************/
    /**
     * @brief The archive's admission rule: only individuals that carry a result belong in it
     */
    [[nodiscard]] bool isValid(const std::unique_ptr<GGenome> &item_ptr) const override;
    /**
     * @brief The archive's identity rule: equal parameter values are the same entry; the queue asks
     * it for individuals of equal fitness only
     */
    [[nodiscard]] bool isSameEntry(
        const std::unique_ptr<GGenome> &kept,
        const std::unique_ptr<GGenome> &item
    ) const override;
    /**
     * @brief Evaluates a single work item, so that it can be sorted
     */
    [[nodiscard]] double evaluation(const std::unique_ptr<GGenome> &item_ptr) const override;
};

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
