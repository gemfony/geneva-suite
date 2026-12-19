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

/**
 * @file
 * @brief The tests of GFixedSizePriorityQueueT, the bounded queue of the best items (the best
 * individuals of a run). One templated body per behaviour runs for all three storage policies
 * (value, shared pointer, unique pointer); per-policy cases pin what may differ. A red means the
 * best items are lost, duplicated or ranked wrong.
 */

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <concepts>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include "common/GArchiveNamed.hpp"     // archiveNamed
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE

#include "common/GCommonEnums.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GFixedSizePriorityQueueT.hpp"
#include "common/GReflectiveInterfaceT.hpp"

using namespace Gem::Common;

// ===========================================================================
// The fixtures. One item type carrying the Gemfony common interface, and one
// concrete priority queue per storage policy: by value, by shared handle and
// solely owned. Every behavioural case below is then written ONCE per holder,
// so a semantic that silently differs between the three shows up as a red.
// ===========================================================================

namespace {

/** @brief A minimal Geneva-style work item: one double, which is also its priority. */
class GTestItem : public GCommonInterfaceT<GTestItem> {
public:
    GTestItem() = default;
    explicit GTestItem(double v)
      : value_(v) {
    }

    [[nodiscard]] double value() const {
        return value_;
    }
    void setValue(double v) {
        value_ = v;
    }

protected:
    void load_(GTestItem const *cp) override {
        if(cp != nullptr) {
            value_ = cp->value_;
            ++n_loads;
        }
    }

    void compare_(GTestItem const &cp, Expectation const &e, double const &limit) const override {
        GToken token("TestItem", e, limit);
        compareBase<GCommonInterfaceT<GTestItem>>(*this, cp, token);
        compareIdentity(Gem::Common::getIdentity(value_, cp.value_, "value_", "cp.value_"), token);
        token.evaluate();
    }

public:
    /** @brief The number of clones made of any GTestItem, so a test can count what an insertion cloned */
    inline static std::size_t n_clones =
        0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
    /** @brief The number of loads into a GTestItem, so a test can count what an insertion copied in place */
    inline static std::size_t n_loads =
        0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
    /** @brief The number of clones that succeed before every further one throws */
    inline static std::size_t
        clones_until_failure = // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
        std::numeric_limits<std::size_t>::max();

private:
    [[nodiscard]] GTestItem *clone_() const override {
        if(clones_until_failure == 0) {
            throw std::runtime_error("TestItem: the clone fails");
        }
        --clones_until_failure;
        ++n_clones;
        return new GTestItem(*this);
    }

    friend struct Gem::Weft::GAccess;
    template <class archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] unsigned int version) {
        Gem::Common::archiveNamed(ar, "value_", value_);
    }

    double value_{0.0};
};

/******************************************************************************/
/**
 * @brief The concrete queues under test.
 *
 * Each is spelled exactly the way a production subclass is (GReflectiveInterfaceT
 * over the corresponding queue alias), so the generated clone_/load_/compare_/
 * serialize path is what the tests exercise -- not a hand-written stand-in.
 *
 * NAME is the name of the class the macro declares; in parentheses it would no longer
 * name a class or a constructor, so the parentheses the check asks for cannot be written.
 */
// NOLINTBEGIN(bugprone-macro-parentheses)
#define GFSPQ_TEST_QUEUE(NAME, BASE, PARAM)                                                        \
    class NAME : public Gem::Common::GReflectiveInterfaceT<NAME, BASE> {                           \
        friend struct Gem::Common::GReflectiveInterfaceAccess;                                     \
        template <typename self_type>                                                              \
        auto localMembers_(this self_type &) {                                                     \
            return std::make_tuple();                                                              \
        }                                                                                          \
                                                                                                   \
    public:                                                                                        \
        static constexpr std::string_view class_name = #NAME;                                      \
        NAME() = default;                                                                          \
        explicit NAME(std::size_t max_size)                                                        \
          : Gem::Common::GReflectiveInterfaceT<NAME, BASE>(max_size) {                             \
        }                                                                                          \
        NAME(std::size_t max_size, SortOrder so)                                                   \
          : Gem::Common::GReflectiveInterfaceT<NAME, BASE>(max_size, so) {                         \
        }                                                                                          \
        NAME(NAME const &cp) = default;                                                            \
        NAME(NAME &&cp) noexcept = default;                                                        \
        NAME &operator=(NAME const &cp) = default;                                                 \
        NAME &operator=(NAME &&cp) noexcept = default;                                             \
        ~NAME() override = default;                                                                \
                                                                                                   \
    protected:                                                                                     \
        [[nodiscard]] double evaluation(PARAM item) const override {                               \
            return evaluationOf(item);                                                             \
        }                                                                                          \
    };
// NOLINTEND(bugprone-macro-parentheses)

/** @brief Priority of a value-held item: the value is its own priority. */
inline double evaluationOf(double v) {
    return v;
}
/** @brief Priority of a pointer-held item. */
inline double evaluationOf(std::shared_ptr<GTestItem> const &p) {
    return p->value();
}
/** @brief Priority of a solely-owned item. */
inline double evaluationOf(std::unique_ptr<GTestItem> const &p) {
    return p->value();
}

GFSPQ_TEST_QUEUE(GValuePQ, Gem::Common::GValueFixedSizePriorityQueueT<double>, double const &)
GFSPQ_TEST_QUEUE(
    GSharedPQ,
    Gem::Common::GPtrFixedSizePriorityQueueT<GTestItem>,
    std::shared_ptr<GTestItem> const &
)
GFSPQ_TEST_QUEUE(
    GUniquePQ,
    Gem::Common::GUniquePtrFixedSizePriorityQueueT<GTestItem>,
    std::unique_ptr<GTestItem> const &
)

#undef GFSPQ_TEST_QUEUE

/** @brief A solely-owning queue whose items are the same entry when their values are equal */
class GValueUniquePQ : public GUniquePQ {
public:
    using GUniquePQ::GUniquePQ;

protected:
    [[nodiscard]] bool isSameEntry(
        std::unique_ptr<GTestItem> const &kept,
        std::unique_ptr<GTestItem> const &item
    ) const override {
        return kept->value() == item->value();
    }
};

/******************************************************************************/
// Holder-generic helpers, so one case body can be written for all three queues.

/** @brief Builds a value-held item. */
inline double makeStored(double v, double /*tag*/) {
    return v;
}
/** @brief Builds a shared-handle item. */
inline std::shared_ptr<GTestItem> makeStored(double v, std::shared_ptr<GTestItem> const & /*tag*/) {
    return std::make_shared<GTestItem>(v);
}
/** @brief Builds a solely-owned item. */
inline std::unique_ptr<GTestItem> makeStored(double v, std::unique_ptr<GTestItem> const & /*tag*/) {
    return std::make_unique<GTestItem>(v);
}

/** @brief The value of an item, as best(), worst() and at() hand it out for the pointer holders. */
inline double valueOf(GTestItem const &item) {
    return item.value();
}

/** @brief The numeric value behind a stored handle, whatever the holder. */
template <typename stored_type>
double valueOf(stored_type const &s) {
    if constexpr(std::is_arithmetic_v<stored_type>) {
        return s;
    }
    else {
        return s->value();
    }
}

/** @brief Builds one item of the queue's own storage type. */
template <typename queue_type>
queue_type::StoredType item(double v) {
    typename queue_type::StoredType const tag{};
    return makeStored(v, tag);
}

} // namespace

GEM_REGISTER_ARCHIVABLE(GTestItem) // NOLINT
GEM_REGISTER_ARCHIVABLE(GValuePQ)  // NOLINT
GEM_REGISTER_ARCHIVABLE(GSharedPQ) // NOLINT
GEM_REGISTER_ARCHIVABLE(GUniquePQ) // NOLINT

// ===========================================================================
// Behaviour that must be identical for all three holders. Each TEMPLATE_TEST_CASE
// body runs three times, once per storage policy.
// ===========================================================================

#define GFSPQ_ALL_HOLDERS GValuePQ, GSharedPQ, GUniquePQ

// ---------------------------------------------------------------------------
// Degenerate case: the empty queue

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: an empty queue reports empty and throws on every accessor",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(5);
    CHECK(pq.empty());
    CHECK(pq.size() == 0);
    CHECK(pq.cloneToVector().empty());
    CHECK(pq.begin() == pq.end());
    CHECK_THROWS_AS(pq.best(), GException);
    CHECK_THROWS_AS(pq.worst(), GException);
    CHECK_THROWS_AS(pq.at(0), GException);
    CHECK_THROWS_AS(pq.pop(), GException);
}

// ---------------------------------------------------------------------------
// Rank-indexed access: the general form of best() / worst()

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: at() reads the ordered sequence by rank",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(10); // LOWER_IS_BETTER
    pq.add(item<TestType>(5.0));
    pq.add(item<TestType>(1.0));
    pq.add(item<TestType>(3.0));

    REQUIRE(pq.size() == 3);
    CHECK(valueOf(pq.at(0)) == 1.0);
    CHECK(valueOf(pq.at(1)) == 3.0);
    CHECK(valueOf(pq.at(2)) == 5.0);

    // The two ends agree with best() / worst(), and iteration hands out the very items at() does,
    // read-only for every holder.
    CHECK(&pq.at(0) == &pq.best());
    CHECK(&pq.at(pq.size() - 1) == &pq.worst());
    STATIC_REQUIRE(std::ranges::forward_range<TestType const>);
    STATIC_REQUIRE(
        std::same_as<
            std::ranges::range_reference_t<TestType const>,
            typename TestType::ValueType const &>
    );
    STATIC_REQUIRE(
        std::same_as<
            std::iter_reference_t<typename TestType::const_iterator>,
            typename TestType::ValueType const &>
    );
    std::size_t rank = 0;
    for(auto const &stored : pq) {
        CHECK(&stored == &pq.at(rank));
        ++rank;
    }
    CHECK(std::ranges::distance(pq.cbegin(), pq.cend()) == std::ranges::ssize(pq));
    CHECK(rank == pq.size());

    // The sort order decides what rank 0 means.
    pq.setSortOrder(SortOrder::HIGHER_IS_BETTER);
    pq.add(item<TestType>(4.0)); // re-sorts under the new order
    CHECK(valueOf(pq.at(0)) == 5.0);

    // Out of range throws rather than reading past the end.
    CHECK_THROWS_AS(pq.at(pq.size()), GException);
    CHECK_THROWS_AS(pq.at(1000), GException);
}

// ---------------------------------------------------------------------------
// Ordering / comparator

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: LOWER_IS_BETTER puts the smallest evaluation first",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(10); // LOWER_IS_BETTER is the default
    pq.add(item<TestType>(5.0));
    pq.add(item<TestType>(1.0));
    pq.add(item<TestType>(3.0));

    REQUIRE(pq.size() == 3);
    CHECK(valueOf(pq.best()) == 1.0);
    CHECK(valueOf(pq.worst()) == 5.0);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: HIGHER_IS_BETTER inverts best and worst",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(10, SortOrder::HIGHER_IS_BETTER);
    pq.add(item<TestType>(5.0));
    pq.add(item<TestType>(1.0));
    pq.add(item<TestType>(3.0));

    REQUIRE(pq.size() == 3);
    CHECK(valueOf(pq.best()) == 5.0);
    CHECK(valueOf(pq.worst()) == 1.0);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: setSortOrder round-trips",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(5);
    CHECK(pq.sortOrder() == SortOrder::LOWER_IS_BETTER);
    pq.setSortOrder(SortOrder::HIGHER_IS_BETTER);
    CHECK(pq.sortOrder() == SortOrder::HIGHER_IS_BETTER);
}

// ---------------------------------------------------------------------------
// Insertion and eviction at capacity

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: a full queue evicts the worst rather than growing",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(3); // LOWER_IS_BETTER
    pq.add(item<TestType>(1.0));
    pq.add(item<TestType>(2.0));
    pq.add(item<TestType>(3.0));
    REQUIRE(pq.size() == 3);

    pq.add(item<TestType>(5.0)); // worse than the worst -> not kept
    REQUIRE(pq.size() == 3);
    CHECK(valueOf(pq.worst()) == 3.0);

    pq.add(item<TestType>(0.5)); // better than the best -> kept, 3.0 is evicted
    REQUIRE(pq.size() == 3);
    CHECK(valueOf(pq.best()) == 0.5);
    CHECK(valueOf(pq.worst()) == 2.0);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: capacity 1 keeps exactly the single best item",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(1);
    pq.add(item<TestType>(4.0));
    CHECK(pq.size() == 1);

    pq.add(item<TestType>(9.0)); // worse -> ignored
    REQUIRE(pq.size() == 1);
    CHECK(valueOf(pq.best()) == 4.0);

    pq.add(item<TestType>(2.0)); // better -> replaces the incumbent
    REQUIRE(pq.size() == 1);
    CHECK(valueOf(pq.best()) == 2.0);
    CHECK(valueOf(pq.worst()) == 2.0);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: a maximum size of 0 means unlimited",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(0);
    for(int i = 0; i < 50; ++i) {
        pq.add(item<TestType>(static_cast<double>(i)));
    }
    CHECK(pq.size() == 50);
    CHECK(valueOf(pq.best()) == 0.0);
    CHECK(valueOf(pq.worst()) == 49.0);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: setMaxSize trims to the new bound and keeps the best",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(0);
    for(int i = 0; i < 10; ++i) {
        pq.add(item<TestType>(static_cast<double>(i)));
    }
    REQUIRE(pq.size() == 10);

    pq.setMaxSize(4);
    CHECK(pq.size() == 4);
    CHECK(pq.maxSize() == 4);
    CHECK(valueOf(pq.best()) == 0.0);
    CHECK(valueOf(pq.worst()) == 3.0);
}

// ---------------------------------------------------------------------------
// Degenerate case: several items of identical priority

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: items of equal priority are all distinct entries",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(4);
    for(int i = 0; i < 4; ++i) {
        pq.add(item<TestType>(7.0));
    }
    // Four separate items that happen to share a priority: none of them is a
    // duplicate of another (duplicate removal is about object identity, not value).
    CHECK(pq.size() == 4);
    CHECK(valueOf(pq.best()) == 7.0);
    CHECK(valueOf(pq.worst()) == 7.0);

    // An equal evaluation is not "better", so it cannot displace an incumbent.
    pq.add(item<TestType>(7.0));
    CHECK(pq.size() == 4);
}

// ---------------------------------------------------------------------------
// pop / cloneToVector / clear

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: pop hands out the best item and shrinks the queue",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(5);
    pq.add(item<TestType>(7.0));
    pq.add(item<TestType>(3.0));
    pq.add(item<TestType>(5.0));

    auto const top = pq.pop();
    CHECK(valueOf(top) == 3.0);
    CHECK(pq.size() == 2);
    CHECK(valueOf(pq.best()) == 5.0);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: cloneToVector yields independent copies in priority order",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(5);
    pq.add(item<TestType>(7.0));
    pq.add(item<TestType>(1.0));
    pq.add(item<TestType>(3.0));

    auto v = pq.cloneToVector();
    REQUIRE(v.size() == 3);
    CHECK(valueOf(v[0]) == 1.0);
    CHECK(valueOf(v[1]) == 3.0);
    CHECK(valueOf(v[2]) == 7.0);

    // Copies, not the archive's own entries: for the pointer holders the addresses differ.
    if constexpr(not TestType::HOLDS_VALUES) {
        CHECK(v[0].get() != &pq.best());
    }
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: clear drops every item",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(3);
    pq.add(item<TestType>(1.0));
    pq.add(item<TestType>(2.0));
    pq.clear();
    CHECK(pq.empty());
}

// ---------------------------------------------------------------------------
// Bulk insertion: replace vs merge

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: a bulk add with replace=true starts from an empty queue",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(5);
    pq.add(item<TestType>(99.0)); // pre-existing content

    typename TestType::ContainerType items;
    items.push_back(item<TestType>(4.0));
    items.push_back(item<TestType>(1.0));
    items.push_back(item<TestType>(7.0));
    pq.addClone(items, /*replace=*/true);

    REQUIRE(pq.size() == 3);
    CHECK(valueOf(pq.best()) == 1.0);
    CHECK(valueOf(pq.worst()) == 7.0);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: a bulk add with replace=false merges into the queue",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(5);
    pq.add(item<TestType>(10.0));

    typename TestType::ContainerType items;
    items.push_back(item<TestType>(4.0));
    items.push_back(item<TestType>(20.0));
    pq.addClone(items, /*replace=*/false);

    // 10, 4, 20 -> best 4, worst 20 under LOWER_IS_BETTER
    REQUIRE(pq.size() == 3);
    CHECK(valueOf(pq.best()) == 4.0);
    CHECK(valueOf(pq.worst()) == 20.0);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: a bulk add of a sub-range adds only that range",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(10);
    typename TestType::ContainerType items;
    for(int i = 0; i < 6; ++i) {
        items.push_back(item<TestType>(static_cast<double>(i)));
    }
    pq.addClone(items.begin(), items.begin() + 3, /*replace=*/false);

    REQUIRE(pq.size() == 3);
    CHECK(valueOf(pq.best()) == 0.0);
    CHECK(valueOf(pq.worst()) == 2.0);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: a bulk add respects the capacity bound",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(3);
    typename TestType::ContainerType items;
    for(int i = 9; i >= 0; --i) { // 9, 8, ..., 0 -- deliberately worst-first
        items.push_back(item<TestType>(static_cast<double>(i)));
    }
    pq.addClone(items, /*replace=*/true);

    REQUIRE(pq.size() == 3);
    CHECK(valueOf(pq.best()) == 0.0);
    CHECK(valueOf(pq.worst()) == 2.0);
}

// ---------------------------------------------------------------------------
// Copy semantics: a copy of a queue never shares its entries, whatever the holder

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: the copy constructor produces an independent queue",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType src(5);
    src.add(item<TestType>(2.0));
    src.add(item<TestType>(8.0));

    TestType cp(src);
    REQUIRE(cp.size() == 2);
    CHECK(valueOf(cp.best()) == 2.0);
    CHECK(valueOf(cp.worst()) == 8.0);
    if constexpr(not TestType::HOLDS_VALUES) {
        CHECK(&cp.best() != &src.best()); // deep-copied, not co-owned
    }

    cp.clear();
    CHECK(cp.empty());
    CHECK(src.size() == 2);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: the move constructor resets the source to defaults",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType src(7, SortOrder::HIGHER_IS_BETTER);
    src.add(item<TestType>(1.0));
    src.add(item<TestType>(9.0));

    TestType const dst(std::move(src));
    CHECK(dst.size() == 2);
    CHECK(dst.maxSize() == 7);
    CHECK(dst.sortOrder() == SortOrder::HIGHER_IS_BETTER);

    // The reset state of the moved-from queue is the contract
    // NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    CHECK(src.empty());
    CHECK(src.maxSize() == GFSPQ_DEF_MAX_SIZE);
    CHECK(src.sortOrder() == GFSPQ_DEF_SORT_ORDER);
    // NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
}

// ---------------------------------------------------------------------------
// Serialization round-trip, both codecs, every holder

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: round-trips through both GArchive codecs",
    "[common][priority-queue][serialize]",
    GFSPQ_ALL_HOLDERS
) {
    auto const mode = GENERATE(SerializationMode::BINARY, SerializationMode::JSON);

    TestType src(4, SortOrder::HIGHER_IS_BETTER);
    src.add(item<TestType>(3.0));
    src.add(item<TestType>(1.0));
    src.add(item<TestType>(9.0));

    std::string const s = src.toString(mode);
    REQUIRE_FALSE(s.empty());

    TestType dst(1); // deliberately different capacity and sort order
    dst.fromString(s, mode);

    CHECK(dst.maxSize() == 4);
    CHECK(dst.sortOrder() == SortOrder::HIGHER_IS_BETTER);
    REQUIRE(dst.size() == 3);
    CHECK(valueOf(dst.best()) == 9.0);
    CHECK(valueOf(dst.worst()) == 1.0);

    // The reconstructed queue is a peer of the original, not an alias of it.
    CHECK_NOTHROW(src.compare(dst, Expectation::EQUALITY, 0.));
    if constexpr(not TestType::HOLDS_VALUES) {
        CHECK(&dst.best() != &src.best());
    }
}

// ---------------------------------------------------------------------------
// The bar an item must beat in a full queue follows the queue's content, however that
// content arrived: a copy, a move, an assignment or a load does not leave a stale bar that the
// first single insertion compares with.

namespace {

/** @brief Fills a queue of capacity 3 with the evaluations 1, 2 and 3 */
template <typename queue_type>
queue_type filledQueue(SortOrder sort_order) {
    queue_type pq(3, sort_order);
    pq.add(item<queue_type>(1.0));
    pq.add(item<queue_type>(2.0));
    pq.add(item<queue_type>(3.0));
    return pq;
}

} // namespace

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: a full queue that was copied or moved admits a better item",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    auto const src = filledQueue<TestType>(SortOrder::HIGHER_IS_BETTER);

    TestType cp(src);
    cp.add(item<TestType>(10.0));
    CHECK(valueOf(cp.best()) == 10.0);
    CHECK(cp.size() == 3);

    TestType mv(std::move(cp));
    mv.add(item<TestType>(20.0));
    CHECK(valueOf(mv.best()) == 20.0);

    auto const cl = src.template clone<TestType>();
    cl->add(item<TestType>(30.0));
    CHECK(valueOf(cl->best()) == 30.0);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: a full queue that was assigned or loaded admits a better item",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    // The target held better items than the source: the bar must be the source's worst (7)
    TestType const worse_items = [] {
        TestType pq(3);
        pq.add(item<TestType>(5.0));
        pq.add(item<TestType>(6.0));
        pq.add(item<TestType>(7.0));
        return pq;
    }();

    auto assigned = filledQueue<TestType>(SortOrder::LOWER_IS_BETTER);
    assigned = worse_items;
    assigned.add(item<TestType>(4.0));
    CHECK(valueOf(assigned.best()) == 4.0);
    CHECK(valueOf(assigned.worst()) == 6.0);

    auto move_assigned = filledQueue<TestType>(SortOrder::LOWER_IS_BETTER);
    move_assigned = TestType(worse_items);
    move_assigned.add(item<TestType>(4.0));
    CHECK(valueOf(move_assigned.best()) == 4.0);

    auto loaded = filledQueue<TestType>(SortOrder::LOWER_IS_BETTER);
    loaded.load(worse_items);
    loaded.add(item<TestType>(4.0));
    CHECK(valueOf(loaded.best()) == 4.0);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: a full queue read from an archive admits a better item",
    "[common][priority-queue][serialize]",
    GFSPQ_ALL_HOLDERS
) {
    auto const mode = GENERATE(SerializationMode::BINARY, SerializationMode::JSON);

    auto const src = filledQueue<TestType>(SortOrder::HIGHER_IS_BETTER);
    TestType dst(1);
    dst.fromString(src.toString(mode), mode);
    dst.add(item<TestType>(10.0));
    CHECK(valueOf(dst.best()) == 10.0);
    CHECK(valueOf(dst.worst()) == 2.0);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: setSortOrder orders the items held at once",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    auto pq = filledQueue<TestType>(SortOrder::LOWER_IS_BETTER);
    pq.setSortOrder(SortOrder::HIGHER_IS_BETTER);
    CHECK(valueOf(pq.best()) == 3.0);
    CHECK(valueOf(pq.worst()) == 1.0);
    pq.add(item<TestType>(2.5)); // better than the worst (1) under the new order
    CHECK(valueOf(pq.worst()) == 2.0);
}

// ---------------------------------------------------------------------------
// A NaN evaluation is worse than every number and keeps the order. Guards against a comparison
// that is no strict weak order with NaN, which cuts real items, and a NaN at the end of a full
// queue that closes it to every further item.

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: a NaN evaluation sorts last and does not close a full queue",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    double const nan = std::numeric_limits<double>::quiet_NaN();
    auto const order = GENERATE(SortOrder::LOWER_IS_BETTER, SortOrder::HIGHER_IS_BETTER);
    bool const lower = (order == SortOrder::LOWER_IS_BETTER);

    TestType pq(2, order);
    pq.add(item<TestType>(nan));
    pq.add(item<TestType>(1.0));
    pq.add(item<TestType>(0.0));
    REQUIRE(pq.size() == 2);
    CHECK(valueOf(pq.best()) == (lower ? 0.0 : 1.0));
    CHECK(valueOf(pq.worst()) == (lower ? 1.0 : 0.0));

    // A full queue whose worst item is NaN admits a number
    TestType full(2, order);
    full.add(item<TestType>(1.0));
    full.add(item<TestType>(nan));
    REQUIRE(full.size() == 2);
    CHECK(std::isnan(valueOf(full.worst())));
    full.add(item<TestType>(5.0));
    CHECK(full.size() == 2);
    CHECK_FALSE(std::isnan(valueOf(full.worst())));

    // In a bulk insertion as well
    typename TestType::ContainerType items;
    items.push_back(item<TestType>(nan));
    items.push_back(item<TestType>(3.0));
    items.push_back(item<TestType>(nan));
    items.push_back(item<TestType>(2.0));
    pq.addClone(items, /*replace=*/true);
    REQUIRE(pq.size() == 2);
    CHECK(valueOf(pq.best()) == (lower ? 2.0 : 3.0));
    CHECK(valueOf(pq.worst()) == (lower ? 3.0 : 2.0));
}

// ===========================================================================
// Per-holder semantics: this is exactly where the three storage policies are
// allowed to differ, so each is pinned on its own.
// ===========================================================================

// ---------------------------------------------------------------------------
// Value storage

TEST_CASE(
    "GFixedSizePriorityQueueT by value: equal values are never deduplicated",
    "[common][priority-queue][value]"
) {
    GValuePQ pq(5);
    double const v = 4.0;
    pq.addClone(v);
    pq.addClone(v);
    // Two insertions of the same VALUE are two entries -- a value has no identity,
    // so there is nothing here that could be "the same object twice".
    CHECK(pq.size() == 2);
}

// ---------------------------------------------------------------------------
// Shared storage

TEST_CASE(
    "GFixedSizePriorityQueueT<shared_ptr>: addClone stores a copy while add co-owns the original",
    "[common][priority-queue][shared]"
) {
    GSharedPQ pq(5);

    SECTION("addClone leaves the caller's object untouched") {
        auto const src = std::make_shared<GTestItem>(2.5);
        pq.addClone(src);

        REQUIRE(pq.size() == 1);
        CHECK(&pq.best() != src.get()); // a distinct object
        CHECK(pq.best().value() == src->value());
        CHECK(src.use_count() == 1); // the queue did not become an owner

        src->setValue(42.0);
        CHECK(pq.best().value() == 2.5); // the stored copy is independent
    }

    SECTION("add(handle) makes the queue a second owner of the same object") {
        auto const src = std::make_shared<GTestItem>(2.5);
        pq.add(std::shared_ptr<GTestItem>{src}); // an explicit second owner

        REQUIRE(pq.size() == 1);
        CHECK(&pq.best() == src.get());
        CHECK(src.use_count() == 2);
    }
}

TEST_CASE(
    "GFixedSizePriorityQueueT: a derived class's identity rule keeps one of the same entries",
    "[common][priority-queue][unique]"
) {
    // A derived class widens "the same entry" as it narrows isValid(); the queue keeps the first
    // of them, whether they arrive one by one or in one batch.
    GValueUniquePQ pq(10);
    pq.add(std::make_unique<GTestItem>(2.0));
    pq.add(std::make_unique<GTestItem>(1.0));
    pq.add(std::make_unique<GTestItem>(2.0));
    std::vector<std::unique_ptr<GTestItem>> batch;
    batch.push_back(std::make_unique<GTestItem>(3.0));
    batch.push_back(std::make_unique<GTestItem>(1.0));
    batch.push_back(std::make_unique<GTestItem>(3.0));
    pq.add(std::move(batch), false);
    REQUIRE(pq.size() == 3);
    CHECK(valueOf(pq.at(0)) == 1.0);
    CHECK(valueOf(pq.at(1)) == 2.0);
    CHECK(valueOf(pq.at(2)) == 3.0);

    // The default rule is the same object: equal values of two objects are two entries
    GUniquePQ plain(10);
    plain.add(std::make_unique<GTestItem>(2.0));
    plain.add(std::make_unique<GTestItem>(2.0));
    CHECK(plain.size() == 2);
}

TEST_CASE(
    "GFixedSizePriorityQueueT<shared_ptr>: the same object with a NaN evaluation is one entry",
    "[common][priority-queue][shared]"
) {
    // The same object is one entry whatever its evaluation, NaN included (duplicates are looked for
    // among items of equal evaluation, and NaN equals nothing).
    GSharedPQ pq(5);
    auto const src = std::make_shared<GTestItem>(std::numeric_limits<double>::quiet_NaN());
    pq.add(std::shared_ptr<GTestItem>{src});
    pq.add(std::shared_ptr<GTestItem>{src});
    CHECK(pq.size() == 1);
}

TEST_CASE(
    "GFixedSizePriorityQueueT<shared_ptr>: the same object handed over twice is one entry",
    "[common][priority-queue][shared]"
) {
    GSharedPQ pq(5);
    auto const src = std::make_shared<GTestItem>(4.0);
    pq.add(std::shared_ptr<GTestItem>{src});
    pq.add(std::shared_ptr<GTestItem>{src});
    // Object identity, not value: the second insertion refers to the very same object.
    CHECK(pq.size() == 1);
}

TEST_CASE(
    "GFixedSizePriorityQueueT<shared_ptr>: an empty handle is never admitted",
    "[common][priority-queue][shared]"
) {
    GSharedPQ pq(5);

    // Single item: an empty handle is skipped without being dereferenced, also when the queue is
    // full and the admission gate compares evaluations.
    pq.addClone(std::shared_ptr<GTestItem>{});
    CHECK(pq.empty());

    pq.add(item<GSharedPQ>(1.0));
    pq.add(item<GSharedPQ>(2.0));
    REQUIRE(pq.size() == 2);
    pq.setMaxSize(2); // now full, so the admission gate is reached with a full queue
    CHECK_NOTHROW(pq.addClone(std::shared_ptr<GTestItem>{}));
    CHECK(pq.size() == 2);

    // Bulk: the empty handles are skipped, the rest are kept.
    std::vector<std::shared_ptr<GTestItem>> items;
    items.push_back(std::make_shared<GTestItem>(3.0));
    items.emplace_back();
    items.push_back(std::make_shared<GTestItem>(1.0));
    pq.addClone(items, /*replace=*/true);
    CHECK(pq.size() == 2);
}

// ---------------------------------------------------------------------------
// Unique storage

TEST_CASE(
    "GFixedSizePriorityQueueT<unique_ptr>: add takes ownership but addClone does not",
    "[common][priority-queue][unique]"
) {
    GUniquePQ pq(5);

    SECTION("add(std::move(handle)) transfers sole ownership into the queue") {
        auto src = std::make_unique<GTestItem>(2.5);
        auto const *raw = src.get();
        pq.add(std::move(src));

        REQUIRE(pq.size() == 1);
        CHECK(src == nullptr);    // NOLINT(bugprone-use-after-move)
        CHECK(&pq.best() == raw); // the very object, not a copy
    }

    SECTION("addClone leaves the caller owning its object") {
        auto src = std::make_unique<GTestItem>(2.5);
        pq.addClone(src);

        REQUIRE(pq.size() == 1);
        REQUIRE(src != nullptr);
        CHECK(&pq.best() != src.get());
        CHECK(pq.best().value() == 2.5);

        src->setValue(42.0);
        CHECK(pq.best().value() == 2.5);
    }
}

TEST_CASE(
    "GFixedSizePriorityQueueT<unique_ptr>: pop hands sole ownership back out",
    "[common][priority-queue][unique]"
) {
    GUniquePQ pq(5);
    auto src = std::make_unique<GTestItem>(1.0);
    auto const *raw = src.get();
    pq.add(std::move(src));

    std::unique_ptr<GTestItem> const out = pq.pop();
    REQUIRE(out != nullptr);
    CHECK(out.get() == raw);
    CHECK(pq.empty());
}

TEST_CASE(
    "GFixedSizePriorityQueueT<unique_ptr>: a bulk take-over empties the source handles",
    "[common][priority-queue][unique]"
) {
    GUniquePQ pq(10);
    std::vector<std::unique_ptr<GTestItem>> items;
    items.reserve(4);
    for(int i = 0; i < 4; ++i) {
        items.push_back(std::make_unique<GTestItem>(static_cast<double>(i)));
    }
    std::vector<GTestItem const *> const
        raws{items[0].get(), items[1].get(), items[2].get(), items[3].get()};

    pq.add(std::move(items), /*replace=*/false);
    REQUIRE(pq.size() == 4);

    // Every stored entry IS one of the handed-over objects -- nothing was cloned.
    for(auto const &stored : pq) {
        CHECK(std::ranges::find(raws, &stored) != raws.end());
    }
}

TEST_CASE(
    "GFixedSizePriorityQueueT<unique_ptr>: a bulk clone leaves the source population intact",
    "[common][priority-queue][unique]"
) {
    GUniquePQ pq(10);
    std::vector<std::unique_ptr<GTestItem>> items;
    items.reserve(4);
    for(int i = 0; i < 4; ++i) {
        items.push_back(std::make_unique<GTestItem>(static_cast<double>(i)));
    }

    pq.addClone(items, /*replace=*/false);
    REQUIRE(pq.size() == 4);

    for(auto const &src : items) {
        REQUIRE(src != nullptr); // the caller still owns its population
        for(auto const &stored : pq) {
            CHECK(&stored != src.get()); // and the archive holds copies of it
        }
    }
}

// ---------------------------------------------------------------------------
// The admission gate is a single, overridable rule

namespace {

/** @brief A queue that admits only items with a non-negative value. */
class GGatedPQ
  : public Gem::Common::
        GReflectiveInterfaceT<GGatedPQ, Gem::Common::GUniquePtrFixedSizePriorityQueueT<GTestItem>> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GatedPQ";
    GGatedPQ() = default;
    explicit GGatedPQ(std::size_t max_size)
      : Gem::Common::GReflectiveInterfaceT<
            GGatedPQ,
            Gem::Common::GUniquePtrFixedSizePriorityQueueT<GTestItem>>(max_size) {
    }
    GGatedPQ(GGatedPQ const &cp) = default;
    GGatedPQ(GGatedPQ &&cp) noexcept = default;
    GGatedPQ &operator=(GGatedPQ const &cp) = default;
    GGatedPQ &operator=(GGatedPQ &&cp) noexcept = default;
    ~GGatedPQ() override = default;

protected:
    [[nodiscard]] bool isValid(std::unique_ptr<GTestItem> const &item_ptr) const override {
        return Gem::Common::GUniquePtrFixedSizePriorityQueueT<GTestItem>::isValid(item_ptr) &&
               item_ptr->value() >= 0.0;
    }
    [[nodiscard]] double evaluation(std::unique_ptr<GTestItem> const &item_ptr) const override {
        return item_ptr->value();
    }
};

} // namespace

GEM_REGISTER_ARCHIVABLE(GGatedPQ) // NOLINT

TEST_CASE(
    "GFixedSizePriorityQueueT: a derived admission rule governs every insertion path",
    "[common][priority-queue]"
) {
    GGatedPQ pq(10);

    // single, clone
    auto const rejected = std::make_unique<GTestItem>(-1.0);
    pq.addClone(rejected);
    CHECK(pq.empty());

    // single, take-over
    pq.add(std::make_unique<GTestItem>(-2.0));
    CHECK(pq.empty());

    // bulk: only the admissible items enter
    std::vector<std::unique_ptr<GTestItem>> items;
    items.push_back(std::make_unique<GTestItem>(-3.0));
    items.push_back(std::make_unique<GTestItem>(5.0));
    items.push_back(std::make_unique<GTestItem>(-4.0));
    items.push_back(std::make_unique<GTestItem>(2.0));
    pq.addClone(items, /*replace=*/false);

    REQUIRE(pq.size() == 2);
    CHECK(pq.best().value() == 2.0);
    CHECK(pq.worst().value() == 5.0);
}

TEST_CASE(
    "GFixedSizePriorityQueueT: a bulk insertion that admits nothing of a non-empty range throws",
    "[common][priority-queue]"
) {
    GGatedPQ pq(10);

    std::vector<std::unique_ptr<GTestItem>> rejected;
    rejected.push_back(std::make_unique<GTestItem>(-3.0));
    rejected.push_back(std::make_unique<GTestItem>(-4.0));
    CHECK_THROWS_AS(pq.addClone(rejected, /*replace=*/false), GException);
    CHECK_THROWS_AS(pq.add(std::move(rejected), /*replace=*/false), GException);

    // An empty range admits nothing and is no error
    std::vector<std::unique_ptr<GTestItem>> const none;
    CHECK_NOTHROW(pq.addClone(none, /*replace=*/false));
    CHECK(pq.empty());
}

TEST_CASE(
    "GFixedSizePriorityQueueT: a replacing bulk insertion that admits nothing keeps the queue",
    "[common][priority-queue]"
) {
    // The queue is left as it was when the insertion finds nothing admissible, so a caller that
    // catches the exception keeps its archive.
    GGatedPQ pq(10);
    pq.add(std::make_unique<GTestItem>(1.0));
    pq.add(std::make_unique<GTestItem>(2.0));

    std::vector<std::unique_ptr<GTestItem>> rejected;
    rejected.push_back(std::make_unique<GTestItem>(-3.0));
    rejected.push_back(std::make_unique<GTestItem>(-4.0));
    CHECK_THROWS_AS(pq.addClone(rejected, /*replace=*/true), GException);
    CHECK(pq.size() == 2);
    CHECK_THROWS_AS(pq.add(std::move(rejected), /*replace=*/true), GException);
    REQUIRE(pq.size() == 2);
    CHECK(pq.best().value() == 1.0);
    CHECK(pq.worst().value() == 2.0);
}

// ---------------------------------------------------------------------------
// Admission is decided before an item is cloned: an archive clones only what it keeps

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: a bulk insertion copies only the items it keeps",
    "[common][priority-queue]",
    GSharedPQ,
    GUniquePQ
) {
    // A copy is a clone, or for sole ownership a load into an entry the queue dropped before
    auto const copies = [] { return GTestItem::n_clones + GTestItem::n_loads; };
    auto const reset = [] {
        GTestItem::n_clones = 0;
        GTestItem::n_loads = 0;
    };

    // 100 items, worst first, so that every item would beat the bar of the moment
    typename TestType::ContainerType items;
    for(int i = 100; i > 0; --i) {
        items.push_back(item<TestType>(static_cast<double>(i)));
    }

    TestType pq(10);
    reset();
    pq.addClone(items, /*replace=*/false);
    CHECK(copies() == 10);
    REQUIRE(pq.size() == 10);
    CHECK(pq.best().value() == 1.0);
    CHECK(pq.worst().value() == 10.0);

    // Merging into a full queue clones only what displaces an incumbent
    typename TestType::ContainerType worse;
    for(int i = 100; i > 10; --i) {
        worse.push_back(item<TestType>(static_cast<double>(i)));
    }
    reset();
    pq.addClone(worse, /*replace=*/false);
    CHECK(copies() == 0);
    typename TestType::ContainerType better;
    better.push_back(item<TestType>(0.5));
    better.push_back(item<TestType>(50.0));
    better.push_back(item<TestType>(0.25));
    reset();
    pq.addClone(better, /*replace=*/false);
    CHECK(copies() == 2);
    CHECK(pq.best().value() == 0.25);
    CHECK(pq.worst().value() == 8.0);

    // A replacing insertion clones at most the capacity
    reset();
    pq.addClone(items, /*replace=*/true);
    CHECK(copies() == 10);
    CHECK(pq.best().value() == 1.0);

    // A single item that does not beat the worst of a full queue is not cloned
    reset();
    pq.addClone(item<TestType>(11.0));
    CHECK(copies() == 0);
    pq.addClone(item<TestType>(0.0));
    CHECK(copies() == 1);
    CHECK(pq.best().value() == 0.0);
}

TEST_CASE(
    "GFixedSizePriorityQueueT: a solely owned queue replaced in every round copies into the "
    "entries "
    "it dropped",
    "[common][priority-queue][unique]"
) {
    // An archive replaced in every iteration allocates its entries in the first two rounds only:
    // from the third on, a round loads the new items into the entries the round before dropped
    // (the first round drops nothing). The entries are still independent copies: a change of the
    // caller's item does not reach the queue.
    GValueUniquePQ pq(3);
    for(int round = 0; round < 4; ++round) {
        std::vector<std::unique_ptr<GTestItem>> batch;
        for(double const v : {5.0, 1.0, 4.0, 2.0}) {
            batch.push_back(std::make_unique<GTestItem>(v + round));
        }
        GTestItem::n_clones = 0;
        GTestItem::n_loads = 0;
        pq.addClone(batch, /*replace=*/true);
        CHECK(GTestItem::n_clones == (round < 2 ? 3U : 0U));
        CHECK(GTestItem::n_loads == (round < 2 ? 0U : 3U));
        REQUIRE(pq.size() == 3);
        CHECK(pq.at(0).value() == 1.0 + round);
        CHECK(pq.at(1).value() == 2.0 + round);
        CHECK(pq.at(2).value() == 4.0 + round);
        batch[1]->setValue(-1.0);
        CHECK(pq.best().value() == 1.0 + round);
    }
}

TEST_CASE(
    "GFixedSizePriorityQueueT: same entries do not take the places of the best others",
    "[common][priority-queue][unique]"
) {
    // The queue keeps the best items of everything offered, one of each set of same entries:
    // repeated entries among the best must not push a distinct item out of a bounded queue.
    GValueUniquePQ pq(3);
    pq.add(std::make_unique<GTestItem>(1.0));
    std::vector<std::unique_ptr<GTestItem>> batch;
    for(double const v : {1.0, 0.0, 0.0, 1.0, 0.0, 2.0, 3.0}) {
        batch.push_back(std::make_unique<GTestItem>(v));
    }
    GTestItem::n_clones = 0;
    pq.addClone(batch, /*replace=*/false);
    CHECK(GTestItem::n_clones == 2); // one 0.0 and the 2.0; the same entries are not cloned
    REQUIRE(pq.size() == 3);
    CHECK(pq.at(0).value() == 0.0);
    CHECK(pq.at(1).value() == 1.0);
    CHECK(pq.at(2).value() == 2.0);
}

TEST_CASE(
    "GFixedSizePriorityQueueT: a same entry is neither cloned nor taken from the caller",
    "[common][priority-queue][unique]"
) {
    // A candidate that equals an entry already held is neither cloned (addClone) nor moved out of
    // the caller's handle (add).
    GValueUniquePQ pq(10);
    pq.add(std::make_unique<GTestItem>(1.0));
    pq.add(std::make_unique<GTestItem>(2.0));

    auto const duplicate = std::make_unique<GTestItem>(2.0);
    GTestItem::n_clones = 0;
    pq.addClone(duplicate);
    CHECK(GTestItem::n_clones == 0);
    CHECK(pq.size() == 2);

    auto handle = std::make_unique<GTestItem>(1.0);
    GTestItem const *const raw = handle.get();
    pq.add(std::move(handle));
    CHECK(pq.size() == 2);
    // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move): a same entry stays with the caller
    REQUIRE(handle != nullptr);
    CHECK(handle.get() == raw);

    // The same in bulk: the same entries stay with the caller, the new one is taken
    std::vector<std::unique_ptr<GTestItem>> batch;
    batch.push_back(std::make_unique<GTestItem>(1.0));
    batch.push_back(std::make_unique<GTestItem>(3.0));
    batch.push_back(std::make_unique<GTestItem>(2.0));
    pq.add(batch.begin(), batch.end(), /*replace=*/false);
    REQUIRE(pq.size() == 3);
    CHECK(batch[0] != nullptr);
    CHECK(batch[1] == nullptr);
    CHECK(batch[2] != nullptr);
    CHECK(pq.at(0).value() == 1.0);
    CHECK(pq.at(1).value() == 2.0);
    CHECK(pq.at(2).value() == 3.0);
}

// ---------------------------------------------------------------------------
// The queue's own items offered to it, and an insertion that fails half-way

namespace {

/** @brief The values of a queue's items, best first */
template <typename queue_type>
std::vector<double> valuesOf(queue_type const &pq) {
    std::vector<double> values;
    for(auto const &stored : pq) {
        values.push_back(valueOf(stored));
    }
    return values;
}

/** @brief Makes every clone of a GTestItem after the first n throw, for the life of the object */
struct CloneFailure {
    explicit CloneFailure(std::size_t n) {
        GTestItem::clones_until_failure = n;
    }
    CloneFailure(CloneFailure const &) = delete;
    CloneFailure &operator=(CloneFailure const &) = delete;
    ~CloneFailure() {
        GTestItem::clones_until_failure = std::numeric_limits<std::size_t>::max();
    }
};

} // namespace

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: the queue's own items can be offered to it",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    // Guards against reading the offered items after the queue dropped or moved them: the range
    // aliases the storage that the insertion replaces or grows.
    TestType pq(0);
    for(double const v : {1.0, 2.0, 3.0, 4.0}) {
        pq.add(item<TestType>(v));
    }

    SECTION("with replace the queue holds copies of the same items") {
        pq.addClone(pq.begin(), pq.end(), /*replace=*/true);
        CHECK(valuesOf(pq) == std::vector<double>{1.0, 2.0, 3.0, 4.0});
    }

    SECTION("without replace an item is the same entry as itself") {
        pq.addClone(pq.begin(), pq.end(), /*replace=*/false);
        if constexpr(TestType::HOLDS_VALUES) {
            // A value has no identity: every value is held twice
            CHECK(valuesOf(pq) == std::vector<double>{1.0, 1.0, 2.0, 2.0, 3.0, 3.0, 4.0, 4.0});
        }
        else {
            CHECK(valuesOf(pq) == std::vector<double>{1.0, 2.0, 3.0, 4.0});
        }
    }

    SECTION("a single item of the queue") {
        pq.addClone(pq.begin(), std::next(pq.begin()), /*replace=*/false);
        CHECK(pq.size() == (TestType::HOLDS_VALUES ? 5U : 4U));
        CHECK(valueOf(pq.at(0)) == 1.0);
    }

    SECTION("a single value of the queue, through the single-item form") {
        if constexpr(TestType::HOLDS_VALUES) {
            pq.addClone(*pq.begin());
            CHECK(pq.size() == 5U);
            CHECK(valueOf(pq.at(0)) == 1.0);
        }
    }

    SECTION("the items of another queue are copied") {
        TestType other(0);
        other.add(item<TestType>(0.5));
        other.addClone(pq.begin(), pq.end(), /*replace=*/false);
        CHECK(valuesOf(other) == std::vector<double>{0.5, 1.0, 2.0, 3.0, 4.0});
        CHECK(valuesOf(pq) == std::vector<double>{1.0, 2.0, 3.0, 4.0});
        if constexpr(not TestType::HOLDS_VALUES) {
            CHECK(&other.at(1) != &pq.at(0));
        }
    }
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: a clone that throws leaves the queue as it was",
    "[common][priority-queue]",
    GSharedPQ,
    GUniquePQ
) {
    // Guards against a queue left unsorted, over its capacity or emptied by an insertion that
    // threw after it had taken some of the items.
    TestType pq(3);
    for(double const v : {5.0, 6.0, 7.0}) {
        pq.add(item<TestType>(v));
    }
    auto const replace = GENERATE(false, true);
    typename TestType::ContainerType batch;
    batch.push_back(item<TestType>(2.0));
    batch.push_back(item<TestType>(1.0));
    batch.push_back(item<TestType>(9.0));
    {
        CloneFailure const failure(1); // the second clone throws
        CHECK_THROWS_AS(pq.addClone(batch, replace), std::runtime_error);
    }
    CHECK(pq.maxSize() == 3);
    CHECK(valuesOf(pq) == std::vector<double>{5.0, 6.0, 7.0});

    // The queue goes on working
    pq.addClone(batch, replace);
    CHECK(
        valuesOf(pq) ==
        (replace ? std::vector<double>{1.0, 2.0, 9.0} : std::vector<double>{1.0, 2.0, 5.0})
    );
}

TEST_CASE(
    "GFixedSizePriorityQueueT<shared_ptr>: the same object offered twice in one batch is one entry",
    "[common][priority-queue][shared]"
) {
    // Also when the queue clones: the second handle is the same entry as the first, not as its copy
    auto const src = std::make_shared<GTestItem>(4.0);
    std::vector<std::shared_ptr<GTestItem>> const batch{src, src};
    GSharedPQ pq(5);
    pq.addClone(batch, /*replace=*/false);
    CHECK(pq.size() == 1);
    pq.add(std::vector<std::shared_ptr<GTestItem>>{src, src}, /*replace=*/false);
    CHECK(pq.size() == 2); // the copy and the object itself
}

// ---------------------------------------------------------------------------
// Value storage of a type without a default constructor

namespace {

/** @brief A value type that has no default constructor */
struct NoDefault {
    explicit NoDefault(double v)
      : value(v) {
    }
    /** @brief Equality, which the queue's compare() needs @return Whether both values are equal */
    bool operator==(NoDefault const &) const = default;
    double value; ///< The value, which is also the evaluation
};

/** @brief A queue holding NoDefault by value */
class GNoDefaultPQ
  : public Gem::Common::
        GReflectiveInterfaceT<GNoDefaultPQ, Gem::Common::GValueFixedSizePriorityQueueT<NoDefault>> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "NoDefaultPQ";
    explicit GNoDefaultPQ(std::size_t max_size)
      : Gem::Common::GReflectiveInterfaceT<
            GNoDefaultPQ,
            Gem::Common::GValueFixedSizePriorityQueueT<NoDefault>>(max_size) {
    }

protected:
    [[nodiscard]] double evaluation(NoDefault const &item) const override {
        return item.value;
    }
};

} // namespace

TEST_CASE(
    "GFixedSizePriorityQueueT by value: a type without a default constructor can be held",
    "[common][priority-queue][value]"
) {
    // Guards against trimming the queue in a way that needs a default constructor (resize())
    GNoDefaultPQ pq(2);
    pq.add(NoDefault{3.0});
    pq.add(NoDefault{1.0});
    pq.add(NoDefault{2.0});
    REQUIRE(pq.size() == 2);
    CHECK(pq.best().value == 1.0);
    CHECK(pq.worst().value == 2.0);
    pq.setMaxSize(1);
    REQUIRE(pq.size() == 1);
    CHECK(pq.best().value == 1.0);
}

// ---------------------------------------------------------------------------
// Removal by a predicate

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: eraseIf removes the items a predicate names and keeps the order",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(4);
    for(double const v : {4.0, 1.0, 3.0, 2.0}) {
        pq.add(item<TestType>(v));
    }

    CHECK(pq.eraseIf([](auto const &x) { return valueOf(x) == 2.0 || valueOf(x) == 4.0; }) == 2);
    CHECK(valuesOf(pq) == std::vector<double>{1.0, 3.0});
    CHECK(pq.eraseIf([](auto const &) { return false; }) == 0);
    CHECK(valuesOf(pq) == std::vector<double>{1.0, 3.0});

    // A predicate that throws leaves the queue as it was
    CHECK_THROWS_AS(
        pq.eraseIf([](auto const &x) {
            if(valueOf(x) == 3.0) {
                throw std::runtime_error("the predicate fails");
            }
            return true;
        }),
        std::runtime_error
    );
    CHECK(valuesOf(pq) == std::vector<double>{1.0, 3.0});

    // The places that were freed are offered again, in order
    pq.add(item<TestType>(2.0));
    pq.add(item<TestType>(0.5));
    pq.add(item<TestType>(5.0));
    CHECK(valuesOf(pq) == std::vector<double>{0.5, 1.0, 2.0, 3.0});
}

// ---------------------------------------------------------------------------
// The remaining public functions

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: the assignments copy or move the whole state",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    auto const src = filledQueue<TestType>(SortOrder::HIGHER_IS_BETTER);

    TestType copied(10);
    copied = src;
    CHECK(copied.maxSize() == 3);
    CHECK(copied.sortOrder() == SortOrder::HIGHER_IS_BETTER);
    REQUIRE(copied.size() == 3);
    CHECK(valueOf(copied.best()) == 3.0);
    CHECK_NOTHROW(copied.compare(src, Expectation::EQUALITY, 0.));
    if constexpr(not TestType::HOLDS_VALUES) {
        CHECK(&copied.best() != &src.best()); // deep-copied, not co-owned
    }

    TestType moved_from(src);
    TestType moved(10);
    moved = std::move(moved_from);
    CHECK(moved.maxSize() == 3);
    CHECK(moved.sortOrder() == SortOrder::HIGHER_IS_BETTER);
    CHECK(moved.size() == 3);
    // The reset state of the moved-from queue is the contract
    // NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    CHECK(moved_from.empty());
    CHECK(moved_from.maxSize() == GFSPQ_DEF_MAX_SIZE);
    CHECK(moved_from.sortOrder() == GFSPQ_DEF_SORT_ORDER);
    // NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: cbegin and cend traverse the items best first",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    auto const pq = filledQueue<TestType>(SortOrder::LOWER_IS_BETTER);
    std::vector<double> values;
    for(auto it = pq.cbegin(); it != pq.cend(); ++it) {
        values.push_back(valueOf(*it));
    }
    CHECK(values == std::vector<double>{1.0, 2.0, 3.0});
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: printEvaluations prints the evaluations best first",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    auto const pq = filledQueue<TestType>(SortOrder::HIGHER_IS_BETTER);
    std::ostringstream const captured;
    auto *const old_buffer = std::cout.rdbuf(captured.rdbuf());
    pq.printEvaluations();
    std::cout.rdbuf(old_buffer);
    std::string const text = captured.str();
    auto const pos3 = text.find("\n3\n");
    auto const pos2 = text.find("\n2\n");
    auto const pos1 = text.find("\n1\n");
    REQUIRE(pos3 != std::string::npos);
    REQUIRE(pos2 != std::string::npos);
    REQUIRE(pos1 != std::string::npos);
    CHECK(pos3 < pos2);
    CHECK(pos2 < pos1);
}

TEMPLATE_TEST_CASE(
    "GFixedSizePriorityQueueT: add over an iterator range takes the items over",
    "[common][priority-queue]",
    GFSPQ_ALL_HOLDERS
) {
    TestType pq(2);
    pq.add(item<TestType>(9.0));
    typename TestType::ContainerType items;
    items.push_back(item<TestType>(4.0));
    items.push_back(item<TestType>(1.0));
    items.push_back(item<TestType>(7.0));
    pq.add(items.begin(), items.end(), /*replace=*/false);
    REQUIRE(pq.size() == 2);
    CHECK(valueOf(pq.best()) == 1.0);
    CHECK(valueOf(pq.worst()) == 4.0);
    if constexpr(std::same_as<TestType, GUniquePQ>) {
        // The handles of the items kept were taken over; the one not kept stays with the caller
        CHECK(items[0] == nullptr);
        CHECK(items[1] == nullptr);
        REQUIRE(items[2] != nullptr);
        CHECK(items[2]->value() == 7.0);
    }

    // An empty range is no error; with replace it leaves an empty queue
    pq.add(items.begin(), items.begin(), /*replace=*/false);
    CHECK(pq.size() == 2);
    pq.add(items.begin(), items.begin(), /*replace=*/true);
    CHECK(pq.empty());
}
