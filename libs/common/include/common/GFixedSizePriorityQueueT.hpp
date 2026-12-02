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

// Standard headers go here
#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <memory>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GContainerT.hpp" // ValueStorage / SharedPtrStorage / UniquePtrStorage
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include <common/GExpectationChecksT.hpp>

namespace Gem::Common {
// Some default values
constexpr std::size_t GFSPQ_DEF_MAX_SIZE = 10;
constexpr auto GFSPQ_DEF_SORT_ORDER = Gem::Common::sortOrder::LOWERISBETTER;

/******************************************************************************/
/**
 * @brief A fixed-size priority queue holding the best items seen so far.
 *
 * The queue keeps at most `max_size_` items (0 means unlimited), ordered by the
 * priority the derived class assigns through evaluation(). Insertion, ordering
 * and eviction of the worst surplus item happen in one step: this is a bounded
 * "keep the N best" archive, not a FIFO. It is a plain container — it performs no
 * locking of its own, because the object that owns an archive is what defines the
 * span over which a read must be consistent (a `best()` plus the clone taken from
 * it is one such span, and no per-operation lock could make it atomic).
 *
 * @par Storage policies
 * What the queue physically stores is chosen by the @p storage_policy_type template
 * argument, reusing the very policies GContainerT is built on, so container and
 * archive can never drift apart in their notion of "deep copy":
 *
 *  - `ValueStorage<T, std::vector<T>>` — items are held **by value**.
 *  - `SharedPtrStorage<T, std::vector<std::shared_ptr<T>>>` — items are held by
 *    shared handle (the default, so `GFixedSizePriorityQueueT<T>` keeps its meaning).
 *  - `UniquePtrStorage<T, std::vector<std::unique_ptr<T>>>` — items are **solely
 *    owned** by the queue.
 *
 * The convenience aliases GValueFixedSizePriorityQueueT / GPtrFixedSizePriorityQueueT /
 * GUniquePtrFixedSizePriorityQueueT below name the three instantiations.
 *
 * @par Insertion: two semantics, spelled identically for every holder
 * There is deliberately no `do_clone` flag. A boolean cannot express what a
 * `unique_ptr` holder needs (there is no "share it" option), and a flag hides the
 * ownership decision at the call site. Instead:
 *
 *  - `add(StoredType &&)` — the queue **takes the handle over**. For unique storage
 *    that is a transfer of sole ownership; for shared storage the queue becomes a
 *    co-owner; for value storage the value is moved in.
 *  - `addClone(StoredType const &)` — the queue stores an **independent copy** and
 *    the caller keeps its handle untouched (clone() for the pointer policies, a
 *    value copy for value storage).
 *
 * A caller that wants to share the handle with shared storage, not clone it,
 * writes `q.add(StoredType{ptr})`, which says "here is a second owner" in
 * the code rather than in a flag.
 *
 * @par Reading
 * best(), worst(), at() and iteration hand out the items themselves, read-only, for every holder
 * (a `T const &`): the order rests on the items' evaluations, so the queue's items are not changed
 * behind its back. A co-owner that keeps a handle of its own (shared storage) or a caller that
 * changes an item anyway breaks the order until the queue is reordered, e.g. by setSortOrder().
 *
 * @par Validity and duplicates
 * Every candidate passes isValid() first; an item that fails is skipped. The
 * default rejects an empty handle (and accepts every value for value storage), and a
 * derived class narrows it further (e.g. "only already-evaluated items").
 * The queue keeps one item of each set of items that are the same entry
 * (isSameEntry()): for the pointer policies by default the *same object* inserted
 * twice; value storage has no object identity, so two equal values are two legitimate
 * entries there. A derived class may widen the rule, as it narrows isValid().
 *
 * @tparam T The logical type of the work items stored in the queue
 * @tparam storage_policy_type How an item is physically held (see above)
 */
template <
    typename T,
    typename storage_policy_type = SharedPtrStorage<T, std::vector<std::shared_ptr<T>>>>
class GFixedSizePriorityQueueT
  : public GReflectiveInterfaceBaseT<
        GFixedSizePriorityQueueT<T, storage_policy_type>,
        GCommonInterfaceT<GFixedSizePriorityQueueT<T, storage_policy_type>>> {
    ///////////////////////////////////////////////////////////////////////
    // GReflectiveInterfaceAccess lets the mixin reach localMembers_(); this abstract root is
    // never reconstructed on load.
    friend struct GReflectiveInterfaceAccess;

public:
    /** @brief The logical element type. */
    using ValueType = storage_policy_type::ValueType;
    /** @brief The type physically stored (a value, a shared_ptr or a unique_ptr). */
    using StoredType = storage_policy_type::StoredType;
    /** @brief The underlying sequence container. */
    using ContainerType = storage_policy_type::ContainerType;

    /** @brief True when items are held by value (ValueStorage), false for the pointer policies. */
    // NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
    static constexpr bool holds_values = std::same_as<StoredType, ValueType>;

    /**
     * @brief The iterator of the pointer policies: it walks the stored handles and hands out the
     * items behind them, read-only
     *
     * Hand-written because no standard view fits: the standard library has no view that
     * dereferences its elements, and the iterators of std::views::transform refer to their view
     * object, so they cannot outlive the temporary view that begin() would have to make. A
     * forward iterator; an item is reached by its rank through at().
     */
    class ItemIterator {
    public:
        using value_type = ValueType;
        using reference = ValueType const &;
        using difference_type = std::ptrdiff_t;
        using iterator_category = std::forward_iterator_tag;

        ItemIterator() = default;

        /** @brief The item at the current position, read-only @return A reference to the item */
        reference operator*() const {
            return itemOf_(*it_);
        }
        /** @brief Member access to the item, read-only @return The address of the item */
        ValueType const *operator->() const {
            return std::addressof(itemOf_(*it_));
        }
        /** @brief Moves to the next item @return This iterator */
        ItemIterator &operator++() {
            ++it_;
            return *this;
        }
        /** @brief Moves to the next item @return The iterator before the move */
        ItemIterator operator++(int) {
            ItemIterator const previous = *this;
            ++it_;
            return previous;
        }
        /** @brief Two iterators are equal at the same position */
        bool operator==(ItemIterator const &) const = default;

    private:
        friend class GFixedSizePriorityQueueT;

        explicit ItemIterator(ContainerType::const_iterator it) noexcept
          : it_(it) {
            /* nothing */
        }

        ContainerType::const_iterator it_{}; ///< The position among the stored handles
    };

    /**
     * @brief Read-only traversal of the items, best first: the container's own for value
     * storage, ItemIterator for the pointer policies
     */
    using const_iterator =
        std::conditional_t<holds_values, typename ContainerType::const_iterator, ItemIterator>;

private:
    /***************************************************************************/
    /**
     * @brief Single declaration of this class'es local data members
     *
     * The data container is described by the kind its storage policy calls for: a
     * pointer container is deep-cloned element-wise on load, a value container is
     * plain-assigned. Both are serialized and value-compared.
     *
     * @return A tuple of named member references driving the GReflectiveInterfaceBaseT-generated
     *         serialize(), load_() and compare_()
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        if constexpr(holds_values) {
            return std::make_tuple(
                Gem::Common::make_member("max_size_", self.max_size_),
                Gem::Common::make_member("sort_order_", self.sort_order_),
                Gem::Common::make_member("data_cnt_", self.data_cnt_)
            );
        }
        else {
            return std::make_tuple(
                Gem::Common::make_member("max_size_", self.max_size_),
                Gem::Common::make_member("sort_order_", self.sort_order_),
                Gem::Common::make_cloneable_container_member("data_cnt_", self.data_cnt_)
            );
        }
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceBaseT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GFixedSizePriorityQueueT<T>";

    /***************************************************************************/
    /**
     * @brief Initialization with the maximum number of entries
     *
     * @param max_size The maximum size of the queue (0 means unlimited)
     */
    explicit GFixedSizePriorityQueueT(const std::size_t &max_size)
      : max_size_(max_size) {
        /* nothing */
    }

    /***************************************************************************/
    /**
     * @brief Initialization with the maximum number of entries and the information,
     * whether higher or lower evaluations are better.
     *
     * @param max_size The maximum size of the queue (0 means unlimited)
     * @param sort_order Indicates whether the queue should minimize or maximize
     */
    GFixedSizePriorityQueueT(const std::size_t &max_size, const sortOrder &sort_order)
      : max_size_(max_size)
      , sort_order_(sort_order) {
        /* nothing */
    }

    /***************************************************************************/
    /**
     * @brief The copy constructor
     *
     * The members are copied through localMembers_(): the stored items are deep-copied, so the copy
     * shares nothing with @p cp -- also for the shared_ptr policy, whose entries are cloned rather
     * than co-owned.
     *
     * @param cp A constant reference to another object of the same type that is copied
     */
    GFixedSizePriorityQueueT(GFixedSizePriorityQueueT const &cp) {
        Gem::Common::g_load_members(this->localMembers_(), cp.localMembers_());
    }

    /***************************************************************************/
    /**
     * @brief The move constructor
     *
     * @param cp An rvalue reference to another object of the same type whose content is moved in
     *           (and which is reset to default values afterwards)
     */
    GFixedSizePriorityQueueT(GFixedSizePriorityQueueT &&cp) noexcept
      : max_size_(cp.max_size_)
      , sort_order_(cp.sort_order_)
      , data_cnt_(std::move(cp.data_cnt_)) {
        // Reset cp to default values
        cp.max_size_ = GFSPQ_DEF_MAX_SIZE;
        cp.sort_order_ = GFSPQ_DEF_SORT_ORDER;
        cp.data_cnt_.clear();
    }

    /***************************************************************************/
    // Defaulted functions

    GFixedSizePriorityQueueT() = default;
    ~GFixedSizePriorityQueueT() override = default;

    /***************************************************************************/
    /**
     * @brief Copy assignment operator: copies the member list, as the copy constructor does (the
     * class is abstract, so it cannot copy-construct a temporary)
     *
     * @param cp A constant reference to another object of the same type that is copied
     * @return A reference to this object
     */
    GFixedSizePriorityQueueT &operator=(GFixedSizePriorityQueueT const &cp) {
        if(this != &cp) {
            Gem::Common::g_load_members(this->localMembers_(), cp.localMembers_());
        }
        return *this;
    }

    /***************************************************************************/
    /**
     * @brief Move assignment operator
     *
     * @param cp An rvalue reference to another object of the same type whose content is moved in
     *           (and which is reset to default values afterwards)
     * @return A reference to this object
     */
    GFixedSizePriorityQueueT &operator=(GFixedSizePriorityQueueT &&cp) noexcept {
        // Move data over, then set remote object to default values
        max_size_ = cp.max_size_;
        cp.max_size_ = GFSPQ_DEF_MAX_SIZE;

        sort_order_ = cp.sort_order_;
        cp.sort_order_ = GFSPQ_DEF_SORT_ORDER;

        data_cnt_ = std::move(cp.data_cnt_);
        cp.data_cnt_.clear();

        return *this;
    }

    /***************************************************************************/
    // Insertion. Two semantics -- take the handle over, or store an independent
    // copy -- available in a single-item and a bulk form, identical for all three
    // storage policies. Every form decides first which items get a place, and takes
    // over or copies only those. The queue is changed only when all of them were taken:
    // an exception from taking an item (a clone that throws, an allocation) leaves the
    // queue as it was, and the items offered may be the queue's own
    // (q.addClone(q.begin(), q.end(), false), which copies them).

    /**
     * @brief Adds an item to the queue, taking the handle over.
     *
     * For unique storage this transfers sole ownership; for shared storage the queue
     * becomes a co-owner of the pointee; for value storage the value is moved in. The
     * item is dropped -- and the handle left with the caller -- when isValid() rejects it,
     * or when the queue is full and it is not strictly better than the current worst entry.
     *
     * @param item The item whose handle the queue takes over
     */
    // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): moved from by take_ only if kept
    void add(StoredType &&item) {
        merge_(candidates_(std::span<StoredType>(&item, 1)), false, take_);
    }

    /**
     * @brief Adds an independent copy of an item to the queue.
     *
     * The caller keeps its own handle. Pointer policies deep-clone the pointee via
     * clone(); value storage copies the value. An item that is not kept is not copied.
     *
     * @param item The item to be copied into the queue
     */
    void addClone(StoredType const &item) {
        merge_(candidates_(std::span<StoredType const>(&item, 1)), false, cloneStored_);
    }

    /**
     * @brief Adds the items of a range to the queue, taking over the handles of those it keeps.
     *
     * The range is read twice (a forward range): once to decide which items get a place, once
     * to take them. The handles of the items not kept stay with the caller.
     *
     * @param begin An iterator to the first item of the range to be moved in
     * @param end An iterator one past the last item of the range to be moved in
     * @param replace If true, the queue holds only the new items afterwards
     * @throw gem_exception if not one item of a non-empty range is admissible (typically a
     * population handed over before it was evaluated); the queue is then left as it was, as it
     * is after any other exception
     */
    template <std::forward_iterator it_type>
        requires std::same_as<std::iter_value_t<it_type>, StoredType>
    void add(it_type begin, it_type end, bool replace) {
        merge_(bulkCandidates_(begin, end), replace, take_);
    }

    /**
     * @brief Adds the items of a container to the queue, taking over the handles of those it keeps.
     *
     * @param items_cnt The container whose items are moved into the queue
     * @param replace If true, the queue holds only the new items afterwards
     */
    // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): the items kept are moved from one by one
    void add(ContainerType &&items_cnt, bool replace) {
        this->add(items_cnt.begin(), items_cnt.end(), replace);
    }

    /**
     * @brief Adds independent copies of the items of a range to the queue.
     *
     * Only the items that get a place are copied (see the take-over form for the two
     * readings of the range).
     *
     * @param begin An iterator to the first item of the range to be copied in
     * @param end An iterator one past the last item of the range to be copied in
     * @param replace If true, the queue holds only the new items afterwards
     * @throw gem_exception if not one item of a non-empty range is admissible (typically a
     * population handed over before it was evaluated); the queue is then left as it was, as it
     * is after any other exception (a clone that throws)
     */
    template <std::forward_iterator it_type>
        requires std::same_as<std::iter_value_t<it_type>, StoredType>
    void addClone(it_type begin, it_type end, bool replace) {
        merge_(bulkCandidates_(begin, end), replace, cloneStored_);
    }

    /**
     * @brief Adds independent copies of a range of items of a queue of this type (also this one).
     *
     * The form for the iteration of the pointer policies, which hands out items rather than
     * handles; it behaves as the form for a range of handles.
     *
     * @param begin An iterator to the first item of the range to be copied in
     * @param end An iterator one past the last item of the range to be copied in
     * @param replace If true, the queue holds only the new items afterwards
     * @throw gem_exception if not one item of a non-empty range is admissible
     */
    void addClone(const_iterator begin, const_iterator end, bool replace)
        requires (not holds_values)
    {
        merge_(bulkCandidates_(begin.it_, end.it_), replace, cloneStored_);
    }

    /**
     * @brief Adds independent copies of the items of a container to the queue.
     *
     * @param items_cnt The container whose items are copied into the queue
     * @param replace If true, the queue holds only the new items afterwards
     */
    void addClone(ContainerType const &items_cnt, bool replace) {
        this->addClone(items_cnt.begin(), items_cnt.end(), replace);
    }

    /***************************************************************************/
    /**
     * @brief Gives read-only access to the best item (the front of the queue)
     *
     * The reference stays valid until the queue is next modified. A caller that wants to keep
     * or change the item copies it (clone() for the pointer policies).
     *
     * @return A constant reference to the best item
     * @throw gem_exception if the queue is empty
     */
    [[nodiscard]] ValueType const &best() const {
        checkThat(not data_cnt_.empty(), "Priority queue is empty.");
        return itemOf_(data_cnt_.front());
    }

    /***************************************************************************/
    /**
     * @brief Gives read-only access to the worst item (the back of the queue)
     *
     * @return A constant reference to the worst item
     * @throw gem_exception if the queue is empty
     */
    [[nodiscard]] ValueType const &worst() const {
        checkThat(not data_cnt_.empty(), "Priority queue is empty.");
        return itemOf_(data_cnt_.back());
    }

    /***************************************************************************/
    /**
     * @brief Gives read-only access to the item at a given RANK in the ordered sequence
     *
     * Rank 0 is the best item and rank size()-1 the worst, so this is the general form of which
     * best() and worst() are the two ends. It exists because a ranked archive is read by rank --
     * a rank-weighted roulette selection over the elite set names a rank and then needs the
     * item behind it -- and iterating to it by hand at every such site would state the queue's
     * "best first" ordering once per caller.
     *
     * Read-only, as best() and worst(), also for the pointer policies: a mutable item would let a
     * caller change the evaluation the ordering rests on and silently break the queue's order.
     *
     * @param rank The zero-based position in the ordered sequence (0 == best)
     * @return A constant reference to the item at that rank
     * @throw gem_exception if rank is out of range
     */
    [[nodiscard]] ValueType const &at(std::size_t rank) const {
        checkThat(
            rank < data_cnt_.size(),
            "Requested rank ",
            rank,
            " but the queue holds ",
            data_cnt_.size(),
            " items."
        );
        return itemOf_(data_cnt_[rank]);
    }

    /***************************************************************************/
    /**
     * @brief Allows to set the priority mode. A value of "HIGHERISBETTER" means that higher
     * values are considered better, "LOWERISBETTER" means that lower values are
     * considered to be better.
     *
     * The items held are ordered anew at once; items of equal evaluation keep their order.
     *
     * @param sort_order The new sort order to be used for prioritizing items
     */
    void setSortOrder(const sortOrder &sort_order) {
        sort_order_ = sort_order;
        std::ranges::stable_sort(data_cnt_, [this](StoredType const &x, StoredType const &y) {
            return this->precedes_(x, y);
        });
    }

    /***************************************************************************/
    /**
     * @brief Allows to retrieve the current value of sort_order_
     *
     * @return The currently configured sort order
     */
    [[nodiscard]] sortOrder getSortOrder() const {
        return sort_order_;
    }

    /***************************************************************************/
    /**
     * @brief Removes the best item from the queue and hands it out
     *
     * The queue gives up its hold on the item: unique storage transfers sole
     * ownership to the caller, shared storage hands over its co-ownership, value
     * storage moves the value out.
     *
     * @return The stored handle of the (now removed) best item
     * @throw gem_exception if the queue is empty
     */
    StoredType pop() {
        checkThat(not data_cnt_.empty(), "Priority queue is empty.");
        // NOLINTNEXTLINE(misc-const-correctness): returned, so it must be movable
        StoredType item = std::move(data_cnt_.front());
        data_cnt_.erase(data_cnt_.begin());
        return item;
    }

    /***************************************************************************/
    /**
     * @brief Returns independent copies of the stored items, best first
     *
     * Copies rather than handles, so the result is usable for every storage policy
     * (a container of uniquely-owned items cannot be copied out any other way) and so
     * the caller can never accidentally alias the archive's own entries.
     *
     * @return A std::vector of deep copies of the stored items, in priority order
     */
    [[nodiscard]] std::vector<StoredType> cloneToVector() const {
        std::vector<StoredType> result;
        result.reserve(data_cnt_.size());
        for(auto const &item : data_cnt_) {
            result.push_back(cloneStored_(item));
        }
        return result;
    }

    /***************************************************************************/
    // Iteration hands out the items read-only, as best() and at() do: a caller tells two items
    // apart by their addresses.

    /** @brief Read-only iteration over the items, best first. @return An iterator to the best item */
    [[nodiscard]] const_iterator begin() const noexcept {
        return const_iterator(data_cnt_.cbegin());
    }
    /** @brief Read-only iteration over the items. @return An iterator one past the worst item */
    [[nodiscard]] const_iterator end() const noexcept {
        return const_iterator(data_cnt_.cend());
    }
    /** @brief Read-only iteration over the items, best first. @return An iterator to the best item */
    [[nodiscard]] const_iterator cbegin() const noexcept {
        return begin();
    }
    /** @brief Read-only iteration over the items. @return An iterator one past the worst item */
    [[nodiscard]] const_iterator cend() const noexcept {
        return end();
    }

    /***************************************************************************/
    /**
     * @brief Returns the current size of the queue
     *
     * @return The number of items currently held in the queue
     */
    [[nodiscard]] std::size_t size() const {
        return data_cnt_.size();
    }

    /***************************************************************************/
    /**
     * @brief Checks whether the data is empty
     *
     * @return A boolean indicating whether the queue holds no items
     */
    [[nodiscard]] bool empty() const {
        return data_cnt_.empty();
    }

    /***************************************************************************/
    /**
     * @brief Allows to clear the queue, removing all stored items
     */
    void clear() {
        data_cnt_.clear();
    }

    /***************************************************************************/
    /**
     * @brief Removes every item for which a predicate holds
     *
     * The order of the items that stay is kept, so the queue stays sorted. A caller that judges
     * the items by more than their evaluation (a user such as an archive of non-dominated items)
     * decides which ones go; the queue decides only where new ones stand.
     *
     * The predicate is asked about every item before the queue changes, so an exception from it
     * (or from the allocation) leaves the queue as it was.
     *
     * @param pred Called with each item, read-only; true removes the item
     * @return The number of items removed
     */
    template <std::predicate<ValueType const &> pred_type>
    std::size_t eraseIf(pred_type pred) {
        std::vector<bool> remove;
        remove.reserve(data_cnt_.size());
        for(auto const &item : data_cnt_) {
            remove.push_back(pred(itemOf_(item)));
        }
        ContainerType kept;
        kept.reserve(data_cnt_.size());
        for(auto &&[item, removed] : std::views::zip(data_cnt_, remove)) {
            if(not removed) {
                kept.push_back(std::move_if_noexcept(item));
            }
        }
        std::size_t const n_removed = data_cnt_.size() - kept.size();
        data_cnt_.swap(kept);
        return n_removed;
    }

    /***************************************************************************/
    /**
     * @brief Sets the maximum size of the priority queue
     *
     * If the queue currently holds more items than max_size, surplus
     * (worst) items are dropped.
     *
     * @param max_size The new maximum number of items the queue may hold (0 means unlimited)
     */
    void setMaxSize(std::size_t max_size) {
        // Make sure the current size of data_cnt_ complies with max_size
        // erase() rather than resize(): it needs no default constructor of a value type
        if(max_size && data_cnt_.size() > max_size) {
            data_cnt_.erase(
                data_cnt_.begin() + static_cast<std::ptrdiff_t>(max_size),
                data_cnt_.end()
            );
        }

        max_size_ = max_size;
    }

    /***************************************************************************/
    /**
     * @brief Retrieves the maximum size of the priority queue
     *
     * @return The maximum number of items the queue may hold (0 means unlimited)
     */
    [[nodiscard]] std::size_t getMaxSize() const {
        return max_size_;
    }

    /***************************************************************************/
    /**
     * @brief Prints the evaluations of all stored items to std::cout. This is for debugging purposes.
     */
    void printEvaluations() const {
        std::cout << "==================== printEvaluations =====================" << '\n';
        for(auto const &item : data_cnt_) {
            std::cout << this->evaluation(item) << '\n';
        }
    }

protected:
    // load_(), compare_(), name_() and clone_() are generated by the GReflectiveInterfaceBaseT
    // base (clone_ stays pure -- this is the abstract root) from class_name and localMembers_().

    /***************************************************************************/
    /**
     * @brief Checks whether the evaluation of new_item is better than that of old_item
     *
     * @param new_item The candidate item whose evaluation is being judged
     * @param old_item The reference item to compare against
     * @return A boolean indicating whether new_item is strictly better than old_item
     * @note Only present for the pointer policies; with value storage a stored item IS its own
     *       evaluation type, so this overload would collide with the plain-value one below.
     */
    [[nodiscard]] bool isBetter(StoredType const &new_item, StoredType const &old_item) const
        requires (not holds_values)
    {
        return this->isBetter(this->evaluation(new_item), this->evaluation(old_item));
    }

    /***************************************************************************/
    /**
     * @brief Checks whether the evaluation of new_item is better than the value old_item_val
     *
     * @param new_item The candidate item whose evaluation is being judged
     * @param old_item_val The reference evaluation value to compare against
     * @return A boolean indicating whether new_item is strictly better than old_item_val
     * @note Pointer policies only -- see the note above.
     */
    [[nodiscard]] bool isBetter(StoredType const &new_item, double old_item_val) const
        requires (not holds_values)
    {
        return this->isBetter(this->evaluation(new_item), old_item_val);
    }

    /***************************************************************************/
    /**
     * @brief Checks whether the value new_item_val is better than the evaluation of old_item
     *
     * @param new_item_val The candidate evaluation value being judged
     * @param old_item The reference item to compare against
     * @return A boolean indicating whether new_item_val is strictly better than old_item
     * @note Pointer policies only -- see the note above.
     */
    [[nodiscard]] bool isBetter(double new_item_val, StoredType const &old_item) const
        requires (not holds_values)
    {
        return this->isBetter(new_item_val, this->evaluation(old_item));
    }

    /***************************************************************************/
    /**
     * @brief Checks whether value new_item_val is *strictly* better than value old_item_val
     * under the queue's sort order (Gem::Common::isBetter(): equal values are never better,
     * and NaN is worse than every number)
     *
     * @param new_item_val The candidate evaluation value being judged
     * @param old_item_val The reference evaluation value to compare against
     * @return A boolean that is true if new_item_val is strictly better than old_item_val
     *         under the current sort order
     */
    [[nodiscard]] bool isBetter(double new_item_val, double old_item_val) const {
        return Gem::Common::isBetter(new_item_val, old_item_val, sort_order_);
    }

    /***************************************************************************/
    /**
     * @brief Decides whether an item may enter the queue at all
     *
     * This is the queue's single admission gate: every insertion path consults it, so
     * a derived class states its admission rule exactly once. The default accepts any
     * value (value storage) and any non-empty handle (pointer storage); a derived class
     * narrows it further and chains to this implementation for the emptiness check.
     *
     * @param item The stored handle to be checked
     * @return A boolean indicating whether the item may be added
     */
    [[nodiscard]] virtual bool isValid(StoredType const &item) const {
        if constexpr(holds_values) {
            return true;
        }
        else {
            return static_cast<bool>(item);
        }
    }

    /***************************************************************************/
    /**
     * @brief Decides whether two items are the same entry, of which the queue keeps one
     *
     * The default is the same object (pointer storage); for value storage no two items are
     * the same entry. A derived class may widen the rule (e.g. "equal content"). Only items
     * of equal evaluation (two NaN count as equal) are compared: the rule must not hold for
     * items that differ in it.
     *
     * @param kept The handle of an item the queue keeps: a stored one, or the caller's handle of an
     * item kept from the same insertion, before it is taken
     * @param item The handle offered for a later item of the same evaluation, before it is taken
     * (the caller's handle, also for addClone())
     * @return A boolean indicating whether item is the same entry as kept and is dropped
     */
    [[nodiscard]] virtual bool isSameEntry(StoredType const &kept, StoredType const &item) const {
        if constexpr(holds_values) {
            return false;
        }
        else {
            return kept.get() == item.get();
        }
    }

    /***************************************************************************/
    /**
     * @brief Evaluates a single work item, so that it can be sorted
     *
     * @param item The stored handle of the work item to be evaluated
     * @return The evaluation (priority) value associated with the item
     */
    [[nodiscard]] virtual double evaluation(StoredType const &item) const = 0;

    /***************************************************************************/

    std::size_t max_size_{GFSPQ_DEF_MAX_SIZE}; ///< The maximum number of work-items
    sortOrder sort_order_{sortOrder::LOWERISBETTER};
    ///< Indicates whether higher evaluations of items indicate a higher priority

    ContainerType data_cnt_{}; ///< Holds the actual data. Empty at the beginning.

private:
    /***************************************************************************/
    /**
     * @brief The item behind a stored handle, read-only
     *
     * @param item The stored handle
     * @return The value itself (value storage) or the pointee (the pointer policies)
     */
    static ValueType const &itemOf_(StoredType const &item) {
        if constexpr(holds_values) {
            return item;
        }
        else {
            return *item;
        }
    }

    /***************************************************************************/
    /**
     * @brief Produces an independent copy of a stored handle
     *
     * @param item The handle whose item is to be copied
     * @return A fresh handle owning a deep copy (a plain value copy for value storage)
     */
    static StoredType cloneStored_(StoredType const &item) {
        if constexpr(holds_values) {
            return item;
        }
        else {
            return item->template clone<ValueType>();
        }
    }

    /***************************************************************************/
    /**
     * @brief Takes a handle over: moves it out of the caller's range
     *
     * @param item The handle to be moved
     * @return The moved handle
     */
    static StoredType take_(StoredType &item) {
        return std::move(item);
    }

    /***************************************************************************/
    /**
     * @brief The order of the queue: true if x stands before y (x is strictly better)
     *
     * @param x The stored handle of the first item
     * @param y The stored handle of the second item
     * @return A boolean indicating whether x is strictly better than y
     */
    [[nodiscard]] bool precedes_(StoredType const &x, StoredType const &y) const {
        return this->isBetter(this->evaluation(x), this->evaluation(y));
    }

    /***************************************************************************/
    /**
     * @brief An admissible item of a range offered to the queue, with its evaluation
     *
     * @tparam it_type The iterator type of the range
     */
    template <typename it_type>
    struct Candidate {
        double evaluation; ///< The evaluation of the item
        it_type it;        ///< The position of the item in the range
    };

    /***************************************************************************/
    /**
     * @brief Collects the admissible items (isValid()) of a range, in the order offered
     *
     * @param range The range of handles offered to the queue
     * @return The admissible items with their evaluations
     */
    template <std::ranges::forward_range range_type>
    // NOLINTNEXTLINE(cppcoreguidelines-missing-std-forward): the range is only iterated; it may be a temporary span
    [[nodiscard]] auto candidates_(range_type &&range) const {
        std::vector<Candidate<std::ranges::iterator_t<range_type>>> result;
        for(auto it = std::ranges::begin(range); it != std::ranges::end(range); ++it) {
            if(isValid(*it)) {
                result.push_back({this->evaluation(*it), it});
            }
        }
        return result;
    }

    /***************************************************************************/
    /**
     * @brief Collects the admissible items of a range offered in bulk; refuses a range of
     * which nothing is admissible, before anything is changed
     *
     * @param begin An iterator to the first item of the range
     * @param end An iterator one past the last item of the range
     * @return The admissible items with their evaluations
     * @throw gem_exception if not one item of a non-empty range is admissible
     */
    template <std::forward_iterator it_type>
    [[nodiscard]] auto bulkCandidates_(it_type begin, it_type end) const {
        auto result = candidates_(std::ranges::subrange(begin, end));
        checkThat(
            begin == end || not result.empty(),
            "none of the ",
            std::ranges::distance(begin, end),
            " supplied items was admissible"
        );
        return result;
    }

    /***************************************************************************/
    /**
     * @brief Merges admissible items into the queue and takes over only those that get a place
     *
     * The queue holds the best max_size_ items of all it was offered, best first. Among items of
     * equal evaluation the one offered first stands first, so the items held stand before every
     * new one; of a set of same entries (isSameEntry()) only the first is kept. A candidate is
     * taken -- moved or copied by @p take -- only when it gets a place: an archive copies only
     * what it keeps. The place is decided from the evaluations of the items held, read at this
     * moment, so it is right after any copy, assignment or load of the queue.
     *
     * The queue is changed only after every kept candidate was taken, and then by moves that do
     * not throw: a take that throws (a failing clone, an allocation) leaves the queue as it was,
     * and the candidates may be the queue's own items.
     *
     * @param candidates The admissible items, in the order offered
     * @param replace If true, the items held are dropped and the queue holds only new ones
     * @param take Produces the handle to be stored from the caller's handle
     */
    template <typename it_type, typename take_type>
    void merge_(std::vector<Candidate<it_type>> candidates, bool replace, take_type take) {
        // The candidates best first; the sort is stable, so equal ones stay in the order offered
        std::ranges::stable_sort(candidates, [this](auto const &x, auto const &y) {
            return this->isBetter(x.evaluation, y.evaluation);
        });

        // The evaluations of the items held that stay candidates for a place (best first)
        std::size_t const n_held = replace ? 0 : data_cnt_.size();
        std::vector<double> held;
        held.reserve(n_held);
        for(auto const &held_item : std::span(data_cnt_).first(n_held)) {
            held.push_back(this->evaluation(held_item));
        }

        // The candidates that get a place, best first; nothing is taken yet
        std::vector<Candidate<it_type>> kept;
        for(auto const &candidate : candidates) {
            auto const better = [this, &candidate](double x) {
                return this->isBetter(x, candidate.evaluation);
            };
            auto const not_worse = [this, &candidate](double x) {
                return not this->isBetter(candidate.evaluation, x);
            };

            // The items held that are not worse stand before the candidate, as do all kept ones
            auto const held_before = static_cast<std::size_t>(
                std::ranges::partition_point(held, not_worse) - held.begin()
            );
            if(0 != max_size_ && held_before + kept.size() >= max_size_) {
                break; // no place for it, nor for any later (not better) candidate
            }

            // A same entry is dropped before it is taken: it is neither copied nor moved out
            auto const held_equal =
                static_cast<std::size_t>(std::ranges::partition_point(held, better) - held.begin());
            auto const kept_equal =
                std::ranges::partition_point(kept, better, &Candidate<it_type>::evaluation);
            auto const same = [this, &candidate](StoredType const &other) {
                return this->isSameEntry(other, *candidate.it);
            };
            if(std::ranges::any_of(
                   std::span(data_cnt_).subspan(held_equal, held_before - held_equal),
                   same
               ) ||
               std::ranges::any_of(kept_equal, kept.end(), same, [](auto const &k) -> auto const & {
                   return *k.it;
               })) {
                continue;
            }
            kept.push_back(candidate);
        }

        // Take the kept candidates; the queue is not changed yet
        ContainerType taken;
        taken.reserve(kept.size());
        for(auto const &candidate : kept) {
            taken.push_back(take(*candidate.it));
        }

        // Both runs are sorted: the taken items go behind the held ones of equal evaluation
        std::size_t const n_total = n_held + taken.size();
        std::size_t const n_new = 0 == max_size_ ? n_total : std::min(max_size_, n_total);
        ContainerType merged;
        merged.reserve(n_new);
        for(std::size_t h = 0, t = 0; merged.size() < n_new;) {
            if(t == taken.size() ||
               (h < n_held && not this->isBetter(kept[t].evaluation, held[h]))) {
                merged.push_back(std::move_if_noexcept(data_cnt_[h++]));
            }
            else {
                merged.push_back(std::move_if_noexcept(taken[t++]));
            }
        }
        data_cnt_.swap(merged);
    }
};

/******************************************************************************/
/**
 * @brief Convenience alias: a fixed-size priority queue holding items by value.
 *
 * @tparam T The item type, held by value (std::copyable)
 * @tparam container_type The underlying sequence container
 */
template <typename T, typename container_type = std::vector<T>>
using GValueFixedSizePriorityQueueT = GFixedSizePriorityQueueT<T, ValueStorage<T, container_type>>;

/**
 * @brief Convenience alias: a fixed-size priority queue holding items by shared handle.
 *
 * @tparam T The item type (must expose the Gemfony common interface)
 * @tparam container_type The underlying sequence container
 */
template <typename T, typename container_type = std::vector<std::shared_ptr<T>>>
using GPtrFixedSizePriorityQueueT =
    GFixedSizePriorityQueueT<T, SharedPtrStorage<T, container_type>>;

/**
 * @brief Convenience alias: a fixed-size priority queue that solely owns its items.
 *
 * @tparam T The item type (must expose the Gemfony common interface)
 * @tparam container_type The underlying sequence container
 */
template <typename T, typename container_type = std::vector<std::unique_ptr<T>>>
using GUniquePtrFixedSizePriorityQueueT =
    GFixedSizePriorityQueueT<T, UniquePtrStorage<T, container_type>>;

/******************************************************************************/
} /* namespace Gem::Common */
