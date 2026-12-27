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
 * @brief The tests of GContainerT and its storage policies: values, shared pointers and unique
 * pointers, over vector, deque and list. One catalogue per backend pins every member it offers,
 * compile-time checks pin the members it must not offer, and the cases after them pin the deep
 * copies, the comparisons and the archive round trips. The populations of the algorithms are such
 * containers; a red means a copy shares or loses items, or a checkpoint does not restore them.
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <concepts>
#include <deque>
#include <list>
#include <memory>
#include <numbers>
#include <ranges>
#include <sstream>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/GArchiveNamed.hpp" // archiveNamed
#include "common/GContainerT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "weft/GBinaryArchive.hpp"
#include "weft/GJsonArchive.hpp"

/******************************************************************************/
// File-scope serializable element type for GPtrContainerT serialization tests.
// Must be at file scope (not anonymous namespace): the GArchive smart-pointer arm
// tracking uses external linkage. SerBase is non-polymorphic (no virtual
// destructor), so shared_ptr<SerBase> needs no polymorphic-type registration.

struct SerBase : Gem::Common::CommonInterfaceTag {
    int v = 0;
    SerBase() = default;
    explicit SerBase(int x)
      : v(x) {
    }
    ~SerBase() = default;

    template <typename target_type = SerBase>
    std::shared_ptr<target_type> clone() const {
        return std::make_shared<target_type>(*static_cast<const target_type *>(this));
    }

    void load(const std::shared_ptr<SerBase> &cp) {
        v = cp->v;
    }

    bool operator==(const SerBase &o) const {
        return v == o.v;
    }

    void
    compare(const SerBase &cp, Gem::Common::Expectation e, [[maybe_unused]] double limit) const {
        if((e == Gem::Common::Expectation::EQUALITY ||
            e == Gem::Common::Expectation::FP_SIMILARITY) &&
           v != cp.v) {
            throw Gem::Common::GExpectationViolation("SerBase: values differ");
        }
        if(e == Gem::Common::Expectation::INEQUALITY && v == cp.v) {
            throw Gem::Common::GExpectationViolation("SerBase: values equal");
        }
    }

    template <class archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamed(ar, "v", v);
    }
};

/******************************************************************************/
// Anonymous-namespace helpers

namespace {

/******************************************************************************/
// Minimal test class hierarchy for SharedPtrStorage tests

struct TestBase : Gem::Common::CommonInterfaceTag {
    int val = 0;

    TestBase() = default;
    explicit TestBase(int v)
      : val(v) {
    }
    virtual ~TestBase() = default;

    // clone(), as a real GCommonInterfaceT type provides; virtual so it clones the dynamic type
    // (used by the UniquePtrStorage deep-copy path).
    [[nodiscard]] virtual std::unique_ptr<TestBase> clone() const {
        return std::make_unique<TestBase>(val);
    }

    // Typed counterpart, mirroring GCommonInterfaceT::clone<clone_type>(): clones the dynamic
    // type (via the virtual overload above) and hands back a unique_ptr to the requested static type.
    template <typename target_type>
    [[nodiscard]] std::unique_ptr<target_type> clone() const {
        std::unique_ptr<TestBase> base = this->clone();
        if(dynamic_cast<target_type *>(base.get()) == nullptr) {
            throw std::runtime_error("TestBase::clone<target_type>(): dynamic_cast failed");
        }
        return std::unique_ptr<target_type>(dynamic_cast<target_type *>(base.release()));
    }

    void load(const std::shared_ptr<TestBase> &cp) {
        val = cp->val;
    }

    // load-in-place from a borrow, as GCommonInterfaceT::load(const load_type&) provides.
    void load(const TestBase &cp) {
        val = cp.val;
    }

    virtual bool operator==(const TestBase &o) const {
        return val == o.val;
    }

    // Required by Gem::Common::compareIdentity for shared_ptr containers
    void
    compare(const TestBase &cp, Gem::Common::Expectation e, [[maybe_unused]] double limit) const {
        if(e == Gem::Common::Expectation::EQUALITY ||
           e == Gem::Common::Expectation::FP_SIMILARITY) {
            if(val != cp.val) {
                throw Gem::Common::GExpectationViolation("TestBase::compare: values differ");
            }
        }
        else if((e == Gem::Common::Expectation::INEQUALITY) && (val == cp.val)) {
            throw Gem::Common::GExpectationViolation("TestBase::compare: values are equal");
        }
    }
};

struct TestDerived : TestBase {
    int derived_val = 0;

    TestDerived() = default;
    explicit TestDerived(int v, int dv)
      : TestBase(v)
      , derived_val(dv) {
    }

    bool operator==(const TestBase &o) const override {
        const auto *od = dynamic_cast<const TestDerived *>(&o);
        return (od != nullptr) && TestBase::operator==(o) && derived_val == od->derived_val;
    }

    [[nodiscard]] std::unique_ptr<TestBase> clone() const override {
        return std::make_unique<TestDerived>(val, derived_val);
    }
};

/******************************************************************************/
// Concrete GValueContainerT subclass for tests (GContainerT is abstract)

// The test containers that are moved declare all special members: declaring the destructor alone
// would suppress the implicit move operations, and std::move() would copy.
class GConcreteValueVec : public Gem::Common::GValueContainerT<int> {
public:
    GConcreteValueVec() = default;
    explicit GConcreteValueVec(std::size_t n, int v = 0)
      : Gem::Common::GValueContainerT<int>(n, v) {
    }
    GConcreteValueVec(const GConcreteValueVec &) = default;
    GConcreteValueVec(GConcreteValueVec &&) noexcept = default;
    GConcreteValueVec &operator=(const GConcreteValueVec &) = default;
    GConcreteValueVec &operator=(GConcreteValueVec &&) noexcept = default;
    ~GConcreteValueVec() override = default;
};

class GConcreteValueVecDouble : public Gem::Common::GValueContainerT<double> {
public:
    GConcreteValueVecDouble() = default;
    explicit GConcreteValueVecDouble(std::size_t n, double v = 0.0)
      : Gem::Common::GValueContainerT<double>(n, v) {
    }
    ~GConcreteValueVecDouble() override = default;
};

class GConcreteValueDeque
  : public Gem::Common::GContainerT<int, Gem::Common::ValueStorage<int, std::deque<int>>> {
public:
    using Base = Gem::Common::GContainerT<int, Gem::Common::ValueStorage<int, std::deque<int>>>;
    GConcreteValueDeque() = default;
    ~GConcreteValueDeque() override = default;
};

class GConcretePtrVec : public Gem::Common::GPtrContainerT<TestBase> {
public:
    GConcretePtrVec() = default;
    GConcretePtrVec(const GConcretePtrVec &) = default;
    GConcretePtrVec(GConcretePtrVec &&) noexcept = default;
    GConcretePtrVec &operator=(const GConcretePtrVec &) = default;
    GConcretePtrVec &operator=(GConcretePtrVec &&) noexcept = default;
    ~GConcretePtrVec() override = default;
};

class GConcretePtrDeque
  : public Gem::Common::GPtrContainerT<TestBase, std::deque<std::shared_ptr<TestBase>>> {
public:
    GConcretePtrDeque() = default;
    ~GConcretePtrDeque() override = default;
};

// Concrete GUniquePtrContainerT subclass for the unique-container tests. The explicit
// (defaulted) special members keep the container movable -- declaring the destructor would
// otherwise suppress the implicit move operations.
class GConcreteUniquePtrVec : public Gem::Common::GUniquePtrContainerT<TestBase> {
public:
    GConcreteUniquePtrVec() = default;
    GConcreteUniquePtrVec(const GConcreteUniquePtrVec &) = default;
    GConcreteUniquePtrVec(GConcreteUniquePtrVec &&) noexcept = default;
    GConcreteUniquePtrVec &operator=(const GConcreteUniquePtrVec &) = default;
    GConcreteUniquePtrVec &operator=(GConcreteUniquePtrVec &&) noexcept = default;
    ~GConcreteUniquePtrVec() override = default;
};

// std::list-backed by-value container
class GConcreteValueList
  : public Gem::Common::GContainerT<int, Gem::Common::ValueStorage<int, std::list<int>>> {
public:
    GConcreteValueList() = default;
    GConcreteValueList(const GConcreteValueList &) = default;
    GConcreteValueList(GConcreteValueList &&) noexcept = default;
    GConcreteValueList &operator=(const GConcreteValueList &) = default;
    GConcreteValueList &operator=(GConcreteValueList &&) noexcept = default;
    ~GConcreteValueList() override = default;
};

// GPtrContainerT backed by the serializable SerBase type
class GConcretePtrSerializable : public Gem::Common::GPtrContainerT<SerBase> {
public:
    GConcretePtrSerializable() = default;
    ~GConcretePtrSerializable() override = default;
};

// GUniquePtrContainerT backed by the serializable SerBase type
class GConcreteUniquePtrSerializable : public Gem::Common::GUniquePtrContainerT<SerBase> {
public:
    GConcreteUniquePtrSerializable() = default;
    ~GConcreteUniquePtrSerializable() override = default;
};

/******************************************************************************/
// Whether a container offers a member function: the members that only some storage policies support
// must not be callable on the others.

template <typename C>
concept OffersFrontInsertion =
    requires(C &c) { c.push_front(typename C::value_type{}); } || requires(C &c) { c.pop_front(); };
template <typename C>
concept OffersData = requires(C &c) { c.data(); };
template <typename C>
concept OffersAnyCapacityControl = requires(C &c) { c.capacity(); } || requires(C &c) {
    c.reserve(1);
} || requires(C &c) { c.shrink_to_fit(); };
template <typename C>
concept OffersEmplaceBack = requires(C &c) { c.emplace_back(); };

/******************************************************************************/

} // namespace

/******************************************************************************/
// ─────────────────────────── [value][vector] ────────────────────────────────

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- a flat catalogue of independent, self-contained per-operation micro-checks (each SECTION builds its own fixture); the length is coverage breadth over one backend's contract, not branching complexity, and splitting into standalone TEST_CASEs would only multiply the count with no shared setup to consolidate
TEST_CASE(
    "GContainerT: GValueContainerT<int> with std::vector backend",
    "[GContainerT][value][vector]"
) {
    SECTION("Default construction") {
        GConcreteValueVec const c;
        CHECK(c.empty());
        CHECK(c.size() == 0u); // NOLINT(readability-container-size-empty): size() itself is checked
    }

    SECTION("Construction with count and value") {
        GConcreteValueVec c(5, 42);
        REQUIRE(c.size() == 5u);
        for(std::size_t i = 0; i < 5; ++i) {
            CHECK(c[i] == 42);
        }
    }

    SECTION("Copy construction — values are equal, independent storage") {
        GConcreteValueVec src(3, 7);
        GConcreteValueVec dst(src);
        REQUIRE(dst.size() == 3u);
        // Independence check
        src[0] = 99;
        CHECK(dst[0] == 7);
    }

    SECTION("Move construction") {
        GConcreteValueVec src(4, 1);
        const int *const data = src.data();
        GConcreteValueVec dst(std::move(src));
        CHECK(dst.size() == 4u);
        CHECK(dst[0] == 1);
        CHECK(dst.data() == data); // the elements were moved, not copied
    }

    SECTION("Copy assignment") {
        GConcreteValueVec const src(3, 5);
        GConcreteValueVec dst(2, 0);
        dst = src;
        REQUIRE(dst.size() == 3u);
        CHECK(dst[0] == 5);
    }

    SECTION("Move assignment") {
        GConcreteValueVec src(3, 5);
        const int *const data = src.data();
        GConcreteValueVec dst;
        dst = std::move(src);
        CHECK(dst.size() == 3u);
        CHECK(dst.data() == data); // the elements were moved, not copied
    }

    SECTION("assign() — count + value") {
        GConcreteValueVec c;
        c.assign(4u, 99);
        REQUIRE(c.size() == 4u);
        CHECK(c.front() == 99);
        CHECK(c.back() == 99);
    }

    SECTION("assign() — iterator range") {
        std::vector<int> src = {1, 2, 3, 4};
        GConcreteValueVec c;
        c.assign(src.begin(), src.end());
        REQUIRE(c.size() == 4u);
        CHECK(c[2] == 3);
    }

    SECTION("assign() — initializer_list") {
        GConcreteValueVec c;
        c.assign({10, 20, 30});
        REQUIRE(c.size() == 3u);
        CHECK(c[1] == 20);
    }

    SECTION("push_back / pop_back") {
        GConcreteValueVec c;
        c.push_back(1);
        c.push_back(2);
        REQUIRE(c.size() == 2u);
        c.pop_back();
        REQUIRE(c.size() == 1u);
        CHECK(c.back() == 1);
    }

    SECTION("emplaceBack") {
        GConcreteValueVec c;
        c.emplace_back(7);
        c.emplace_back(8);
        REQUIRE(c.size() == 2u);
        CHECK(c[0] == 7);
        CHECK(c[1] == 8);
    }

    SECTION("insert — single") {
        GConcreteValueVec c;
        c.assign({1, 3});
        auto const it = c.insert(c.begin() + 1, 2);
        REQUIRE(c.size() == 3u);
        CHECK(*it == 2);
        CHECK(c[1] == 2);
    }

    SECTION("insert — count") {
        GConcreteValueVec c;
        c.assign({1, 5});
        c.insert(c.begin() + 1, 2u, 99);
        REQUIRE(c.size() == 4u);
        CHECK(c[1] == 99);
        CHECK(c[2] == 99);
    }

    SECTION("insert — range") {
        GConcreteValueVec c;
        c.assign({0, 4});
        std::vector<int> extra = {1, 2, 3};
        c.insert(c.begin() + 1, extra.begin(), extra.end());
        REQUIRE(c.size() == 5u);
        CHECK(c[1] == 1);
        CHECK(c[3] == 3);
    }

    SECTION("insert — initializer_list") {
        GConcreteValueVec c;
        c.assign({0, 4});
        c.insert(c.begin() + 1, {1, 2, 3});
        REQUIRE(c.size() == 5u);
        CHECK(c[2] == 2);
    }

    SECTION("emplace") {
        GConcreteValueVec c;
        c.assign({1, 3});
        auto const it = c.emplace(c.begin() + 1, 2);
        REQUIRE(c.size() == 3u);
        CHECK(*it == 2);
    }

    SECTION("erase — single element") {
        GConcreteValueVec c;
        c.assign({1, 2, 3});
        auto const it = c.erase(c.begin() + 1);
        REQUIRE(c.size() == 2u);
        CHECK(*it == 3);
        CHECK(c[0] == 1);
    }

    SECTION("erase — range") {
        GConcreteValueVec c;
        c.assign({1, 2, 3, 4});
        c.erase(c.begin() + 1, c.begin() + 3);
        REQUIRE(c.size() == 2u);
        CHECK(c[1] == 4);
    }

    SECTION("at() throws on out-of-bounds") {
        GConcreteValueVec c(2, 0);
        CHECK_THROWS_AS(c.at(5), std::out_of_range);
        CHECK_THROWS_AS(std::as_const(c).at(5), std::out_of_range);
    }

    SECTION("operator[] and front/back") {
        GConcreteValueVec c;
        c.assign({10, 20, 30});
        CHECK(c[0] == 10);
        CHECK(c.front() == 10);
        CHECK(c.back() == 30);
    }

    SECTION("const operator[] and front/back") {
        const GConcreteValueVec c(3, 5);
        CHECK(c[0] == 5);
        CHECK(c.front() == 5);
        CHECK(c.back() == 5);
    }

    SECTION("data() — available and correct type") {
        GConcreteValueVec c(3, 7);
        int const *ptr = c.data();
        REQUIRE(ptr != nullptr);
        CHECK(ptr[0] == 7);
        CHECK(ptr[2] == 7);
        // const version
        const auto &cc = c;
        const int *cptr = cc.data();
        CHECK(cptr[0] == 7);
    }

    SECTION("Iterators: begin/end/cbegin/cend/rbegin/rend/crbegin/crend") {
        GConcreteValueVec c;
        c.assign({1, 2, 3});

        // forward
        int val = 1;
        for(auto it = c.begin(); it != c.end(); ++it, ++val) {
            CHECK(*it == val);
        }
        // const forward
        val = 1;
        for(auto it = c.cbegin(); it != c.cend(); ++it, ++val) {
            CHECK(*it == val);
        }
        // reverse
        val = 3;
        for(auto it = c.rbegin(); it != c.rend(); ++it, --val) {
            CHECK(*it == val);
        }
        // const reverse
        val = 3;
        for(auto it = c.crbegin(); it != c.crend(); ++it, --val) {
            CHECK(*it == val);
        }
    }

    SECTION("size / empty / maxSize / clear") {
        GConcreteValueVec c(3, 1);
        CHECK(c.size() == 3u);
        CHECK_FALSE(c.empty());
        CHECK(c.max_size() > 0u);
        c.clear();
        CHECK(c.empty());
        CHECK(c.size() == 0u); // NOLINT(readability-container-size-empty): size() itself is checked
    }

    SECTION("capacity / reserve / shrinkToFit keeps the elements") {
        GConcreteValueVec c;
        c.reserve(100u);
        CHECK(c.capacity() >= 100u);
        c.assign(5u, 7);
        c.shrink_to_fit(); // how much capacity it frees is not specified
        CHECK(c.size() == 5u);
        CHECK(c.front() == 7);
    }

    SECTION("resize (no value)") {
        GConcreteValueVec c(3, 5);
        c.resize(5u);
        REQUIRE(c.size() == 5u);
        CHECK(c[3] == 0); // zero-initialised
        c.resize(2u);
        REQUIRE(c.size() == 2u);
    }

    SECTION("resize with value") {
        GConcreteValueVec c(2, 1);
        c.resize(4u, 9);
        REQUIRE(c.size() == 4u);
        CHECK(c[2] == 9);
        CHECK(c[3] == 9);
    }

    SECTION("count") {
        GConcreteValueVec c;
        c.assign({1, 2, 2, 3});
        CHECK(c.count(2) == 2u);
        CHECK(c.count(5) == 0u);
    }

    SECTION("find") {
        GConcreteValueVec c;
        c.assign({1, 2, 3});
        auto it = c.find(2);
        REQUIRE(it != c.end());
        CHECK(*it == 2);
        CHECK(c.find(99) == c.end());
    }

    SECTION("crossOver — equal length") {
        GConcreteValueVec a;
        a.assign({1, 2, 3, 4});
        GConcreteValueVec b;
        b.assign({5, 6, 7, 8});
        a.crossOver(b, 2);
        // a[0..1] unchanged, a[2..3] swapped with b[2..3]
        CHECK(a[0] == 1);
        CHECK(a[1] == 2);
        CHECK(a[2] == 7);
        CHECK(a[3] == 8);
        CHECK(b[2] == 3);
        CHECK(b[3] == 4);
    }

    SECTION("crossOver — different length") {
        GConcreteValueVec a;
        a.assign({1, 2, 3, 4, 5});
        GConcreteValueVec b;
        b.assign({6, 7});
        // minSize = 2, swap at pos 1: a[1]<->b[1]; a[2..4] move to b
        a.crossOver(b, 1);
        CHECK(a.size() == 2u);
        CHECK(b.size() == 5u);
        CHECK(a[1] == 7);
        CHECK(b[1] == 2);
        CHECK(b[2] == 3);
    }

    SECTION("compare_base — equality") {
        GConcreteValueVec a;
        a.assign({1, 2, 3});
        GConcreteValueVec b;
        b.assign({1, 2, 3});
        CHECK_NOTHROW(a.compare_base(b, Gem::Common::Expectation::EQUALITY, 0.0));
    }

    SECTION("compare_base — inequality expectation met") {
        GConcreteValueVec a;
        a.assign({1, 2});
        GConcreteValueVec b;
        b.assign({3, 4});
        CHECK_NOTHROW(a.compare_base(b, Gem::Common::Expectation::INEQUALITY, 0.0));
    }

    SECTION("compare_base — equality expectation violated throws") {
        GConcreteValueVec a;
        a.assign({1, 2});
        GConcreteValueVec b;
        b.assign({3, 4});
        CHECK_THROWS(a.compare_base(b, Gem::Common::Expectation::EQUALITY, 0.0));
    }

    SECTION("getDataCopy") {
        GConcreteValueVec c;
        c.assign({1, 2, 3});
        std::vector<int> copy;
        c.getDataCopy(copy);
        REQUIRE(copy.size() == 3u);
        CHECK(copy[0] == 1);
        CHECK(copy[2] == 3);
        // Independence
        copy[0] = 99;
        CHECK(c[0] == 1);
    }

    SECTION("operator<=> — less") {
        GConcreteValueVec a;
        a.assign({1, 2});
        GConcreteValueVec b;
        b.assign({1, 3});
        CHECK((a <=> b) < 0);
    }

    SECTION("operator<=> — equal") {
        GConcreteValueVec a;
        a.assign({1, 2});
        GConcreteValueVec b;
        b.assign({1, 2});
        CHECK((a <=> b) == 0);
    }

    SECTION("operator<=> — greater") {
        GConcreteValueVec a;
        a.assign({2, 2});
        GConcreteValueVec b;
        b.assign({1, 2});
        CHECK((a <=> b) > 0);
    }

    SECTION("std::ranges compatibility") {
        GConcreteValueVec c;
        c.assign({1, 2, 3});
        // std::ranges::range satisfied
        auto const rb = std::ranges::begin(c);
        auto const re = std::ranges::end(c);
        CHECK(std::ranges::distance(rb, re) == 3);
        CHECK(std::ranges::size(c) == 3u);
    }

    SECTION("push_front/popFront NOT available — compile-time check") {
        STATIC_CHECK_FALSE(OffersFrontInsertion<GConcreteValueVec>);
        STATIC_CHECK(OffersFrontInsertion<GConcreteValueDeque>); // the concept can hold
    }

    SECTION("copy self-assignment is safe") {
        GConcreteValueVec c;
        c.assign({1, 2, 3});
        // The copy-assignment operator guards against self-assignment (if-branch)
        auto const *self = &c;
        c = *self;
        REQUIRE(c.size() == 3u);
        CHECK(c[0] == 1);
        CHECK(c[2] == 3);
    }

    SECTION("crossOver — cp longer than this") {
        GConcreteValueVec a;
        a.assign({1, 2});
        GConcreteValueVec b;
        b.assign({6, 7, 8, 9, 10});
        // minSize=2, swap at pos 1: a[1]<->b[1]; b[2..4] move to a
        a.crossOver(b, 1);
        CHECK(a.size() == 5u);
        CHECK(b.size() == 2u);
        CHECK(a[1] == 7);
        CHECK(b[1] == 2);
        CHECK(a[2] == 8);
        CHECK(a[4] == 10);
    }
}

/******************************************************************************/
// ─────────────────────────── [value][deque] ────────────────────────────────

TEST_CASE(
    "GContainerT: GValueContainerT<int> with std::deque backend",
    "[GContainerT][value][deque]"
) {
    SECTION("Default construction") {
        GConcreteValueDeque const c;
        CHECK(c.empty());
    }

    SECTION("push_back and pop_back") {
        GConcreteValueDeque c;
        c.push_back(1);
        c.push_back(2);
        CHECK(c.size() == 2u);
        c.pop_back();
        CHECK(c.size() == 1u);
        CHECK(c.back() == 1);
    }

    SECTION("push_front / emplaceFront / popFront — available") {
        GConcreteValueDeque c;
        c.push_back(2);
        c.push_front(1);
        CHECK(c.front() == 1);
        CHECK(c.back() == 2);
        c.emplace_front(0);
        CHECK(c.front() == 0);
        CHECK(c.size() == 3u);
        c.pop_front();
        CHECK(c.front() == 1);
    }

    SECTION("data() NOT available — compile-time check") {
        STATIC_CHECK_FALSE(OffersData<GConcreteValueDeque>);
        STATIC_CHECK(OffersData<GConcreteValueVec>); // the concept can hold
    }

    SECTION("capacity / reserve / shrinkToFit NOT available — compile-time check") {
        STATIC_CHECK_FALSE(OffersAnyCapacityControl<GConcreteValueDeque>);
        STATIC_CHECK(OffersAnyCapacityControl<GConcreteValueVec>); // the concept can hold
    }

    SECTION("crossOver — available (deque has random access)") {
        GConcreteValueDeque a;
        a.assign({1, 2, 3, 4});
        GConcreteValueDeque b;
        b.assign({5, 6, 7, 8});
        a.crossOver(b, 2);
        CHECK(a[2] == 7);
        CHECK(b[2] == 3);
    }

    SECTION("assign range") {
        GConcreteValueDeque c;
        std::deque<int> src = {10, 20, 30};
        c.assign(src.begin(), src.end());
        REQUIRE(c.size() == 3u);
        CHECK(c[1] == 20);
    }

    SECTION("compare_base — equality") {
        GConcreteValueDeque a;
        a.assign({1, 2, 3});
        GConcreteValueDeque b;
        b.assign({1, 2, 3});
        CHECK_NOTHROW(a.compare_base(b, Gem::Common::Expectation::EQUALITY, 0.0));
    }

    SECTION("compare_base — equality expectation violated throws") {
        GConcreteValueDeque a;
        a.assign({1, 2});
        GConcreteValueDeque b;
        b.assign({3, 4});
        CHECK_THROWS(a.compare_base(b, Gem::Common::Expectation::EQUALITY, 0.0));
    }

    SECTION("crossOver — invalid position throws") {
        GConcreteValueDeque a;
        a.assign({1, 2, 3});
        GConcreteValueDeque b;
        b.assign({4, 5, 6});
        CHECK_THROWS_AS(a.crossOver(b, 3), Gem::Common::GException);
        CHECK_NOTHROW(a.crossOver(b, 2));
    }

    SECTION("crossOver — this longer than cp") {
        GConcreteValueDeque a;
        a.assign({1, 2, 3, 4, 5});
        GConcreteValueDeque b;
        b.assign({6, 7});
        a.crossOver(b, 1);
        CHECK(a.size() == 2u);
        CHECK(b.size() == 5u);
        CHECK(a[1] == 7);
        CHECK(b[1] == 2);
        CHECK(b[2] == 3);
    }

    SECTION("crossOver — cp longer than this") {
        GConcreteValueDeque a;
        a.assign({1, 2});
        GConcreteValueDeque b;
        b.assign({6, 7, 8, 9});
        a.crossOver(b, 1);
        CHECK(a.size() == 4u);
        CHECK(b.size() == 2u);
        CHECK(a[1] == 7);
        CHECK(b[1] == 2);
        CHECK(a[2] == 8);
    }

    SECTION("GArchive round-trip via GContainerT::serialize()") {
        GConcreteValueDeque src;
        src.assign({4, 5, 6});
        src[1] = 99;

        std::string blob;
        {
            Gem::Weft::GBinaryOArchive oa;
            oa &Gem::Weft::makeNvp("c", src);
            blob = oa.str();
        }
        GConcreteValueDeque loaded;
        {
            Gem::Weft::GBinaryIArchive ia(blob);
            ia &Gem::Weft::makeNvp("c", loaded);
        }
        REQUIRE(loaded.size() == 3u);
        CHECK(loaded[0] == 4);
        CHECK(loaded[1] == 99);
        CHECK(loaded[2] == 6);
    }
}

/******************************************************************************/
// ─────────────────────────── [ptr][vector] ────────────────────────────────

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- a flat catalogue of independent, self-contained per-operation micro-checks (each SECTION builds its own fixture); the length is coverage breadth over one backend's contract, not branching complexity, and splitting into standalone TEST_CASEs would only multiply the count with no shared setup to consolidate
TEST_CASE(
    "GContainerT: GPtrContainerT<TestBase> with std::vector backend",
    "[GContainerT][ptr][vector]"
) {
    SECTION("Default construction") {
        GConcretePtrVec const c;
        CHECK(c.empty());
        CHECK(c.size() == 0u); // NOLINT(readability-container-size-empty): size() itself is checked
    }

    SECTION("Copy construction — deep clone") {
        GConcretePtrVec src;
        auto const item = std::make_shared<TestBase>(42);
        src.push_back_noclone(item);
        GConcretePtrVec dst(src);
        REQUIRE(dst.size() == 1u);
        CHECK(dst[0]->val == 42);
        // Addresses must differ (deep copy)
        CHECK(dst[0].get() != item.get());
        // Modifying original does not affect dst
        item->val = 99;
        CHECK(dst[0]->val == 42);
    }

    SECTION("Move construction") {
        GConcretePtrVec src;
        auto const item = std::make_shared<TestBase>(1);
        src.push_back_noclone(item);
        GConcretePtrVec const dst(std::move(src));
        CHECK(dst.size() == 1u);
        CHECK(dst[0].get() == item.get()); // moved, not deep-copied
    }

    SECTION("push_backClone — independence") {
        GConcretePtrVec c;
        auto const item = std::make_shared<TestBase>(10);
        c.push_back_clone(item);
        item->val = 99;         // Change after push
        CHECK(c[0]->val == 10); // Clone is unaffected
    }

    SECTION("push_backNoclone — shared ownership") {
        GConcretePtrVec c;
        auto const item = std::make_shared<TestBase>(10);
        c.push_back_noclone(item);
        item->val = 99;         // Change after push
        CHECK(c[0]->val == 99); // Reflects change (shared)
    }

    SECTION("push_backClone — null pointer throws") {
        GConcretePtrVec c;
        std::shared_ptr<TestBase> const null;
        CHECK_THROWS_AS(c.push_back_clone(null), Gem::Common::GException);
    }

    SECTION("push_backNoclone — null pointer throws") {
        GConcretePtrVec c;
        std::shared_ptr<TestBase> const null;
        CHECK_THROWS_AS(c.push_back_noclone(null), Gem::Common::GException);
    }

    SECTION("insertClone — single") {
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(1));
        c.push_back_noclone(std::make_shared<TestBase>(3));
        auto const item = std::make_shared<TestBase>(2);
        c.insert_clone(c.begin() + 1, item);
        REQUIRE(c.size() == 3u);
        CHECK(c[1]->val == 2);
        // Clone independence
        item->val = 99;
        CHECK(c[1]->val == 2);
    }

    SECTION("insertClone — count") {
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(0));
        auto const item = std::make_shared<TestBase>(5);
        c.insert_clone(c.begin() + 1, 3u, item);
        REQUIRE(c.size() == 4u);
        CHECK(c[1]->val == 5);
        CHECK(c[2]->val == 5);
        CHECK(c[3]->val == 5);
    }

    SECTION("insertClone — null pointer throws") {
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(0));
        std::shared_ptr<TestBase> const null;
        CHECK_THROWS_AS(c.insert_clone(c.begin(), null), Gem::Common::GException);
        CHECK_THROWS_AS(c.insert_clone(c.begin(), 2u, null), Gem::Common::GException);
    }

    SECTION("insertNoclone — single") {
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(1));
        auto const item = std::make_shared<TestBase>(2);
        c.insert_noclone(c.begin(), item);
        REQUIRE(c.size() == 2u);
        CHECK(c[0]->val == 2);
    }

    SECTION("insertNoclone single — null pointer throws") {
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(1));
        std::shared_ptr<TestBase> const null;
        CHECK_THROWS_AS(c.insert_noclone(c.begin(), null), Gem::Common::GException);
    }

    SECTION("insertClone — count, mid-position contiguity") {
        // Verifies that the count-overload pre-builds the inserted range and
        // produces `count` independent clones contiguously at the insertion
        // position. Would fail if the implementation re-used a stale offset
        // and ended up shifting later clones outside the target window.
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(0));
        c.push_back_noclone(std::make_shared<TestBase>(9));
        auto const item = std::make_shared<TestBase>(5);

        c.insert_clone(c.begin() + 1, 3u, item);

        REQUIRE(c.size() == 5u);
        CHECK(c[0]->val == 0);
        CHECK(c[1]->val == 5);
        CHECK(c[2]->val == 5);
        CHECK(c[3]->val == 5);
        CHECK(c[4]->val == 9);

        // No clone aliases the prototype; mutating the prototype must not
        // bleed into the container.
        for(std::size_t i = 1; i <= 3; ++i) {
            CHECK(c[i].get() != item.get());
        }
        item->val = 42;
        CHECK(c[1]->val == 5);
        CHECK(c[2]->val == 5);
        CHECK(c[3]->val == 5);
    }

    SECTION("insertClone — count == 0 is a no-op") {
        // Regression guard: a count of 0 must leave the container unchanged.
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(1));
        c.push_back_noclone(std::make_shared<TestBase>(2));
        auto const item = std::make_shared<TestBase>(99);
        const std::size_t before = c.size();

        CHECK_NOTHROW(c.insert_clone(c.begin() + 1, std::size_t(0), item));

        CHECK(c.size() == before);
        CHECK(c[0]->val == 1);
        CHECK(c[1]->val == 2);
    }

    SECTION("insertNoclone — count, original at pos, clones after") {
        // Pins down the contract: the user-supplied `item` ends up at exactly
        // `pos`, followed by (count - 1) independent clones, with the prior
        // element shifted right by `count`.
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(0));
        c.push_back_noclone(std::make_shared<TestBase>(9));
        auto const item = std::make_shared<TestBase>(7);

        c.insert_noclone(c.begin() + 1, 3u, item);

        REQUIRE(c.size() == 5u);
        // Same address as `item` appears exactly once, and at the insertion position.
        CHECK(c[1].get() == item.get());
        std::size_t same_addr = 0;
        for(auto const &i : c) {
            if(i.get() == item.get()) {
                ++same_addr;
            }
        }
        CHECK(same_addr == 1u);
        // All inserted slots compare equal by value; the trailing original is preserved.
        CHECK(c[0]->val == 0);
        CHECK(c[1]->val == 7);
        CHECK(c[2]->val == 7);
        CHECK(c[3]->val == 7);
        CHECK(c[4]->val == 9);
    }

    SECTION("insertNoclone — count == 0 is a no-op") {
        // A count of 0 must not underflow `count - 1`, which would loop indefinitely / exhaust
        // memory.
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(1));
        c.push_back_noclone(std::make_shared<TestBase>(2));
        auto const item = std::make_shared<TestBase>(99);
        const std::size_t before = c.size();

        CHECK_NOTHROW(c.insert_noclone(c.begin() + 1, std::size_t(0), item));

        CHECK(c.size() == before);
        CHECK(c[0]->val == 1);
        CHECK(c[1]->val == 2);
        // `item` must NOT have been inserted into the container.
        for(auto const &i : c) {
            CHECK(i.get() != item.get());
        }
    }

    SECTION("insertNoclone count — null pointer throws") {
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(1));
        std::shared_ptr<TestBase> const null;
        CHECK_THROWS_AS(c.insert_noclone(c.begin(), 2u, null), Gem::Common::GException);
    }

    SECTION("resizeClone") {
        GConcretePtrVec c;
        auto const item = std::make_shared<TestBase>(7);
        c.resize_clone(3u, item);
        REQUIRE(c.size() == 3u);
        CHECK(c[0]->val == 7);
        CHECK(c[0].get() != item.get()); // Cloned
        c.resize_clone(1u, item);
        CHECK(c.size() == 1u);
    }

    SECTION("resizeClone — null pointer throws on grow") {
        GConcretePtrVec c;
        std::shared_ptr<TestBase> const null;
        CHECK_THROWS_AS(c.resize_clone(3u, null), Gem::Common::GException);
    }

    SECTION("resizeNoclone") {
        GConcretePtrVec c;
        auto const item = std::make_shared<TestBase>(8);
        c.resize_noclone(3u, item);
        REQUIRE(c.size() == 3u);
        CHECK(c[0]->val == 8);
    }

    SECTION("resizeNoclone — shrink path") {
        GConcretePtrVec c;
        auto const item = std::make_shared<TestBase>(8);
        c.resize_noclone(4u, item);
        REQUIRE(c.size() == 4u);
        // Now shrink: the dataCnt_.resize(amount) branch
        c.resize_noclone(2u, item);
        CHECK(c.size() == 2u);
        CHECK(c[0]->val == 8);
    }

    SECTION("resizeNoclone — null pointer throws on grow") {
        GConcretePtrVec c;
        std::shared_ptr<TestBase> const null;
        CHECK_THROWS_AS(c.resize_noclone(3u, null), Gem::Common::GException);
    }

    SECTION("resizeEmpty") {
        GConcretePtrVec c;
        c.resize_empty(4u);
        REQUIRE(c.size() == 4u);
        for(auto &p : c) {
            CHECK_FALSE(p); // All null
        }
        c.resize_empty(2u);
        CHECK(c.size() == 2u);
    }

    SECTION("cloneAt — returns independent clone") {
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(42));
        auto cloned = c.clone_at<TestBase>(0);
        REQUIRE(cloned);
        CHECK(cloned->val == 42);
        CHECK(cloned.get() != c[0].get()); // Different pointer
    }

    SECTION("count — value comparison") {
        GConcretePtrVec c;
        auto const a = std::make_shared<TestBase>(5);
        auto const b = std::make_shared<TestBase>(5);
        auto const d = std::make_shared<TestBase>(9);
        c.push_back_noclone(a);
        c.push_back_noclone(b);
        c.push_back_noclone(d);
        CHECK(c.count(TestBase(5)) == 2u);
    }

    SECTION("find — value comparison") {
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(1));
        c.push_back_noclone(std::make_shared<TestBase>(2));
        auto it = c.find(TestBase(2));
        REQUIRE(it != c.end());
        CHECK((*it)->val == 2);
    }

    SECTION("crossOver — equal length") {
        GConcretePtrVec a;
        a.push_back_noclone(std::make_shared<TestBase>(1));
        a.push_back_noclone(std::make_shared<TestBase>(2));
        a.push_back_noclone(std::make_shared<TestBase>(3));
        GConcretePtrVec b;
        b.push_back_noclone(std::make_shared<TestBase>(4));
        b.push_back_noclone(std::make_shared<TestBase>(5));
        b.push_back_noclone(std::make_shared<TestBase>(6));
        a.crossOver(b, 1);
        CHECK(a[0]->val == 1);
        CHECK(a[1]->val == 5);
        CHECK(b[1]->val == 2);
    }

    SECTION("crossOver — this longer than cp") {
        GConcretePtrVec a;
        a.push_back_noclone(std::make_shared<TestBase>(1));
        a.push_back_noclone(std::make_shared<TestBase>(2));
        a.push_back_noclone(std::make_shared<TestBase>(3));
        GConcretePtrVec b;
        b.push_back_noclone(std::make_shared<TestBase>(4));
        b.push_back_noclone(std::make_shared<TestBase>(5));
        a.crossOver(b, 1);
        // a[0] stays, a[1] swaps with b[1]; a[2] moves to b
        CHECK(a.size() == 2u);
        CHECK(b.size() == 3u);
        CHECK(a[1]->val == 5);
        CHECK(b[1]->val == 2);
        CHECK(b[2]->val == 3);
    }

    SECTION("crossOver — an invalid position throws") {
        GConcretePtrVec a;
        a.push_back_noclone(std::make_shared<TestBase>(1));
        a.push_back_noclone(std::make_shared<TestBase>(2));
        GConcretePtrVec b;
        b.push_back_noclone(std::make_shared<TestBase>(4));
        b.push_back_noclone(std::make_shared<TestBase>(5));
        CHECK_THROWS_AS(a.crossOver(b, 2), Gem::Common::GException);
        CHECK_NOTHROW(a.crossOver(b, 1));
    }

    SECTION("crossOver — cp longer than this") {
        GConcretePtrVec a;
        a.push_back_noclone(std::make_shared<TestBase>(1));
        a.push_back_noclone(std::make_shared<TestBase>(2));
        GConcretePtrVec b;
        b.push_back_noclone(std::make_shared<TestBase>(4));
        b.push_back_noclone(std::make_shared<TestBase>(5));
        b.push_back_noclone(std::make_shared<TestBase>(6));
        a.crossOver(b, 1);
        // a[0] stays, a[1] swaps with b[1]; b[2] moves to a
        CHECK(a.size() == 3u);
        CHECK(b.size() == 2u);
        CHECK(a[1]->val == 5);
        CHECK(b[1]->val == 2);
        CHECK(a[2]->val == 6);
    }

    SECTION("compare_base — equality") {
        GConcretePtrVec a;
        a.push_back_noclone(std::make_shared<TestBase>(1));
        GConcretePtrVec const b(a); // deep copy
        CHECK_NOTHROW(a.compare_base(b, Gem::Common::Expectation::EQUALITY, 0.0));
    }

    SECTION("getDataCopy — independent clones") {
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(7));
        c.push_back_noclone(std::make_shared<TestBase>(8));
        std::vector<std::shared_ptr<TestBase>> copy;
        c.getDataCopy(copy);
        REQUIRE(copy.size() == 2u);
        CHECK(copy[0]->val == 7);
        CHECK(copy[0].get() != c[0].get()); // Independent clone
    }

    SECTION("attachViewTo — filters by DerivedType") {
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(1));
        auto const d = std::make_shared<TestDerived>();
        d->val = 2;
        d->derived_val = 10;
        c.push_back_noclone(d);
        c.push_back_noclone(std::make_shared<TestBase>(3));

        std::vector<TestDerived *> view;
        c.attachViewTo<TestDerived>(view);
        REQUIRE(view.size() == 1u);
        CHECK(view[0] == d.get());
        CHECK(d.use_count() == 2); // d and the container: a view does not co-own
        CHECK(view[0]->derived_val == 10);
    }

    SECTION("filteredView — range over derived type only") {
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestBase>(1));
        auto const d1 = std::make_shared<TestDerived>();
        d1->derived_val = 42;
        c.push_back_noclone(d1);
        c.push_back_noclone(std::make_shared<TestBase>(3));
        auto const d2 = std::make_shared<TestDerived>();
        d2->derived_val = 99;
        c.push_back_noclone(d2);

        auto view = c.filteredView<TestDerived>();
        std::vector<int> derived_vals;
        for(auto const *const ptr : view) {
            derived_vals.push_back(ptr->derived_val);
        }
        REQUIRE(derived_vals.size() == 2u);
        CHECK(derived_vals[0] == 42);
        CHECK(derived_vals[1] == 99);
    }
}

/******************************************************************************/
// ─────────────────────────── [value][list] ─────────────────────────────────────

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- a flat catalogue of independent, self-contained per-operation micro-checks (each SECTION builds its own fixture); the length is coverage breadth over one backend's contract, not branching complexity, and splitting into standalone TEST_CASEs would only multiply the count with no shared setup to consolidate
TEST_CASE(
    "GContainerT: GValueContainerT<int> with std::list backend",
    "[GContainerT][value][list]"
) {
    // std::list satisfies HasFrontInsertion but not HasRandomAccess,
    // HasContiguousStorage, or HasCapacity. crossOver and operator<=>
    // are therefore not available. Element access uses front()/back()
    // and std::next(begin(), n) rather than operator[].

    SECTION("Default construction") {
        GConcreteValueList const c;
        CHECK(c.empty());
        CHECK(c.size() == 0u); // NOLINT(readability-container-size-empty): size() itself is checked
    }

    SECTION("push_back and pop_back") {
        GConcreteValueList c;
        c.push_back(10);
        c.push_back(20);
        c.push_back(30);
        REQUIRE(c.size() == 3u);
        CHECK(c.back() == 30);
        c.pop_back();
        CHECK(c.size() == 2u);
        CHECK(c.back() == 20);
    }

    SECTION("push_front and pop_front — HasFrontInsertion satisfied") {
        GConcreteValueList c;
        c.push_back(2);
        c.push_front(1);
        CHECK(c.front() == 1);
        CHECK(c.back() == 2);
        CHECK(c.size() == 2u);
        c.pop_front();
        CHECK(c.front() == 2);
        CHECK(c.size() == 1u);
    }

    SECTION("emplace_back") {
        GConcreteValueList c;
        c.emplace_back(42);
        REQUIRE(c.size() == 1u);
        CHECK(c.front() == 42);
    }

    SECTION("emplace_front — HasFrontInsertion + ValueStorage") {
        GConcreteValueList c;
        c.push_back(2);
        c.emplace_front(1);
        CHECK(c.front() == 1);
        CHECK(c.size() == 2u);
    }

    SECTION("assign from initializer_list") {
        GConcreteValueList c;
        c.assign({5, 6, 7, 8});
        REQUIRE(c.size() == 4u);
        CHECK(c.front() == 5);
        CHECK(c.back() == 8);
    }

    SECTION("assign from iterator range") {
        std::list<int> src = {10, 20, 30};
        GConcreteValueList c;
        c.assign(src.begin(), src.end());
        REQUIRE(c.size() == 3u);
        CHECK(*std::next(c.begin(), 1) == 20);
    }

    SECTION("assign from count + value") {
        GConcreteValueList c;
        c.assign(4u, 99);
        REQUIRE(c.size() == 4u);
        for(auto const v : c) {
            CHECK(v == 99);
        }
    }

    SECTION("insert single and erase") {
        GConcreteValueList c;
        c.assign({1, 3});
        auto const it = std::next(c.begin(), 1); // points to 3
        c.insert(it, 2);                         // now {1, 2, 3}
        REQUIRE(c.size() == 3u);
        CHECK(*std::next(c.begin(), 1) == 2);
        // erase the inserted element
        c.erase(std::next(c.begin(), 1));
        REQUIRE(c.size() == 2u);
        CHECK(*std::next(c.begin(), 1) == 3);
    }

    SECTION("erase range") {
        GConcreteValueList c;
        c.assign({1, 2, 3, 4, 5});
        auto const first = std::next(c.begin(), 1);
        auto const last = std::next(c.begin(), 4);
        c.erase(first, last); // removes {2, 3, 4}
        REQUIRE(c.size() == 2u);
        CHECK(c.front() == 1);
        CHECK(c.back() == 5);
    }

    SECTION("insert count copies") {
        GConcreteValueList c;
        c.push_back(0);
        c.push_back(0);
        c.insert(c.begin(), 3u, 7); // insert 3 copies of 7 at front
        REQUIRE(c.size() == 5u);
        CHECK(c.front() == 7);
        CHECK(*std::next(c.begin(), 2) == 7);
        CHECK(*std::next(c.begin(), 3) == 0);
    }

    SECTION("iterators: begin/end/cbegin/cend/rbegin/rend") {
        GConcreteValueList c;
        c.assign({1, 2, 3});
        CHECK(*c.begin() == 1);
        CHECK(*c.cbegin() == 1);
        CHECK(*c.rbegin() == 3);
        CHECK(*c.crbegin() == 3);
        int sum = 0;
        for(int const &it : c) {
            sum += it;
        }
        CHECK(sum == 6);
    }

    SECTION("size / empty / clear") {
        GConcreteValueList c;
        CHECK(c.empty());
        c.assign({1, 2, 3});
        CHECK(c.size() == 3u);
        CHECK_FALSE(c.empty());
        c.clear();
        CHECK(c.empty());
    }

    SECTION("resize (no value)") {
        GConcreteValueList c;
        c.assign({1, 2, 3});
        c.resize(5u);
        CHECK(c.size() == 5u);
        c.resize(2u);
        CHECK(c.size() == 2u);
    }

    SECTION("resize with value") {
        GConcreteValueList c;
        c.push_back(1);
        c.resize(4u, 9);
        REQUIRE(c.size() == 4u);
        CHECK(*std::next(c.begin(), 1) == 9);
        CHECK(c.back() == 9);
    }

    SECTION("max_size") {
        GConcreteValueList const c;
        CHECK(c.max_size() > 0u);
    }

    SECTION("count") {
        GConcreteValueList c;
        c.assign({1, 2, 2, 3});
        CHECK(c.count(2) == 2u);
        CHECK(c.count(9) == 0u);
    }

    SECTION("find") {
        GConcreteValueList c;
        c.assign({10, 20, 30});
        auto it = c.find(20);
        REQUIRE(it != c.end());
        CHECK(*it == 20);
        CHECK(c.find(99) == c.end());
    }

    SECTION("compare_base — equality") {
        GConcreteValueList a;
        a.assign({1, 2, 3});
        GConcreteValueList b;
        b.assign({1, 2, 3});
        CHECK_NOTHROW(a.compare_base(b, Gem::Common::Expectation::EQUALITY, 0.0));
    }

    SECTION("compare_base — inequality expectation met") {
        GConcreteValueList a;
        a.assign({1, 2, 3});
        GConcreteValueList b;
        b.assign({4, 5, 6});
        CHECK_NOTHROW(a.compare_base(b, Gem::Common::Expectation::INEQUALITY, 0.0));
    }

    SECTION("compare_base — equality expectation violated throws") {
        GConcreteValueList a;
        a.assign({1, 2});
        GConcreteValueList b;
        b.assign({3, 4});
        CHECK_THROWS(a.compare_base(b, Gem::Common::Expectation::EQUALITY, 0.0));
    }

    SECTION("copy construction — independent storage") {
        GConcreteValueList src;
        src.assign({7, 8, 9});
        GConcreteValueList dst(src);
        REQUIRE(dst.size() == 3u);
        src.front() = 99;
        CHECK(dst.front() == 7); // independent
    }

    SECTION("move construction") {
        GConcreteValueList src;
        src.assign({1, 2, 3});
        const int *const first = &src.front();
        GConcreteValueList const dst(std::move(src));
        CHECK(dst.size() == 3u);
        CHECK(&dst.front() == first); // the nodes were moved, not copied
    }

    SECTION("copy assignment") {
        GConcreteValueList a;
        a.assign({1, 2, 3});
        GConcreteValueList b;
        b = a;
        REQUIRE(b.size() == 3u);
        CHECK(b.front() == 1);
    }

    SECTION("move assignment") {
        GConcreteValueList a;
        a.assign({1, 2, 3});
        const int *const first = &a.front();
        GConcreteValueList b;
        b = std::move(a);
        CHECK(b.size() == 3u);
        CHECK(&b.front() == first); // the nodes were moved, not copied
    }

    SECTION("GArchive round-trip via GContainerT::serialize()") {
        GConcreteValueList src;
        src.assign({11, 22, 33, 44});
        *std::next(src.begin(), 2) = 99;

        std::string blob;
        {
            Gem::Weft::GBinaryOArchive oa;
            oa &Gem::Weft::makeNvp("c", src);
            blob = oa.str();
        }
        GConcreteValueList loaded;
        {
            Gem::Weft::GBinaryIArchive ia(blob);
            ia &Gem::Weft::makeNvp("c", loaded);
        }
        REQUIRE(loaded.size() == 4u);
        CHECK(loaded.front() == 11);
        CHECK(*std::next(loaded.begin(), 2) == 99);
        CHECK(loaded.back() == 44);
    }
}

/******************************************************************************/
// ─────────────────────────── [edge] ────────────────────────────────────────

TEST_CASE("GContainerT: edge cases", "[GContainerT][edge]") {
    SECTION("Empty container queries") {
        GConcreteValueVec const c;
        CHECK(c.empty());
        CHECK(c.size() == 0u); // NOLINT(readability-container-size-empty): size() itself is checked
        CHECK(c.cbegin() == c.cend());
        CHECK(c.crbegin() == c.crend());
    }

    SECTION("resize(0) on empty container") {
        GConcreteValueVec c;
        CHECK_NOTHROW(c.resize(0u));
        CHECK(c.empty());
    }

    SECTION("clear() on empty container") {
        GConcreteValueVec c;
        CHECK_NOTHROW(c.clear());
        CHECK(c.empty());
    }

    SECTION("crossOver at pos == 0") {
        GConcreteValueVec a;
        a.assign({1, 2, 3});
        GConcreteValueVec b;
        b.assign({4, 5, 6});
        // All elements from pos 0 onward are swapped
        a.crossOver(b, 0);
        CHECK(a[0] == 4);
        CHECK(b[0] == 1);
    }

    SECTION("crossOver at pos == size-1 (equal-length)") {
        GConcreteValueVec a;
        a.assign({1, 2, 3});
        GConcreteValueVec b;
        b.assign({4, 5, 6});
        a.crossOver(b, 2);
        CHECK(a[2] == 6);
        CHECK(b[2] == 3);
        // First two elements unchanged
        CHECK(a[0] == 1);
        CHECK(b[0] == 4);
    }

    SECTION("HasContiguousStorage is false for std::deque") {
        CHECK_FALSE(Gem::Common::HasContiguousStorage<std::deque<int>>);
    }

    SECTION("HasCapacity is false for std::deque") {
        CHECK_FALSE(Gem::Common::HasCapacity<std::deque<int>>);
    }

    SECTION("HasContiguousStorage is true for std::vector") {
        CHECK(Gem::Common::HasContiguousStorage<std::vector<int>>);
    }

    SECTION("HasCapacity is true for std::vector") {
        CHECK(Gem::Common::HasCapacity<std::vector<int>>);
    }

    SECTION("HasFrontInsertion is true for std::deque") {
        CHECK(Gem::Common::HasFrontInsertion<std::deque<int>>);
    }

    SECTION("HasFrontInsertion is false for std::vector") {
        CHECK_FALSE(Gem::Common::HasFrontInsertion<std::vector<int>>);
    }

    SECTION("crossOver — invalid position throws") {
        GConcreteValueVec a;
        a.assign({1, 2, 3});
        GConcreteValueVec b;
        b.assign({4, 5, 6});
        // pos >= minSize(3) must throw
        CHECK_THROWS_AS(a.crossOver(b, 3), Gem::Common::GException);
        CHECK_THROWS_AS(a.crossOver(b, 99), Gem::Common::GException);
        CHECK_NOTHROW(a.crossOver(b, 2));
    }

    SECTION("SharedPtrStorage emplace_back not available — compile-time check") {
        STATIC_CHECK_FALSE(OffersEmplaceBack<GConcretePtrVec>);
        STATIC_CHECK(OffersEmplaceBack<GConcreteValueVec>); // the concept can hold
    }

    SECTION("const compare_base — double instantiation") {
        const GConcreteValueVecDouble a(3, 1.5);
        const GConcreteValueVecDouble b(3, 1.5);
        CHECK_NOTHROW(a.compare_base(b, Gem::Common::Expectation::EQUALITY, 0.0));
    }

    SECTION("HasFrontInsertion is true for std::list") {
        CHECK(Gem::Common::HasFrontInsertion<std::list<int>>);
    }

    SECTION("HasContiguousStorage is false for std::list") {
        CHECK_FALSE(Gem::Common::HasContiguousStorage<std::list<int>>);
    }

    SECTION("HasCapacity is false for std::list") {
        CHECK_FALSE(Gem::Common::HasCapacity<std::list<int>>);
    }

    SECTION("HasRandomAccess is false for std::list") {
        CHECK_FALSE(Gem::Common::HasRandomAccess<std::list<int>>);
    }
}

/******************************************************************************/
// ─────────────────────────── [serialization] ──────────────────────────────

TEST_CASE("GContainerT: GArchive round-trips", "[GContainerT][serialization]") {
    // The value, shared-pointer and unique-pointer containers (GValueContainerT, GPtrContainerT,
    // GUniquePtrContainerT) each round-trip through the binary and the JSON archive.

    SECTION("GValueContainerT<int> — binary archive round-trip of a filled container") {
        GConcreteValueVec src(5, 42);
        src[2] = 99;
        src[4] = -1;

        std::string blob;
        {
            Gem::Weft::GBinaryOArchive oa;
            oa &Gem::Weft::makeNvp("c", src);
            blob = oa.str();
        }
        GConcreteValueVec loaded;
        {
            Gem::Weft::GBinaryIArchive ia(blob);
            ia &Gem::Weft::makeNvp("c", loaded);
        }
        REQUIRE(loaded.size() == 5u);
        CHECK(loaded[0] == 42);
        CHECK(loaded[1] == 42);
        CHECK(loaded[2] == 99);
        CHECK(loaded[3] == 42);
        CHECK(loaded[4] == -1);
    }

    SECTION("GValueContainerT<int> — JSON archive round-trip") {
        GConcreteValueVec src;
        src.assign({10, 20, 30, 40});

        std::string blob;
        {
            Gem::Weft::GJsonOArchive oa;
            oa &Gem::Weft::makeNvp("container", src);
            blob = oa.str();
        }
        GConcreteValueVec loaded;
        {
            Gem::Weft::GJsonIArchive ia(blob);
            ia &Gem::Weft::makeNvp("container", loaded);
        }
        REQUIRE(loaded.size() == 4u);
        CHECK(loaded[0] == 10);
        CHECK(loaded[3] == 40);
    }

    SECTION("GValueContainerT<int> — binary archive round-trip") {
        GConcreteValueVec src;
        src.assign({-5, 0, 5, 100, -100});

        std::string blob;
        {
            Gem::Weft::GBinaryOArchive oa;
            oa &Gem::Weft::makeNvp("c", src);
            blob = oa.str();
        }
        GConcreteValueVec loaded;
        {
            Gem::Weft::GBinaryIArchive ia(blob);
            ia &Gem::Weft::makeNvp("c", loaded);
        }
        REQUIRE(loaded.size() == 5u);
        CHECK(loaded[0] == -5);
        CHECK(loaded[2] == 5);
        CHECK(loaded[4] == -100);
    }

    SECTION("GValueContainerT<double> — binary archive round-trip") {
        GConcreteValueVecDouble src(3, 3.14);
        src[1] = std::numbers::e;

        std::string blob;
        {
            Gem::Weft::GBinaryOArchive oa;
            oa &Gem::Weft::makeNvp("c", src);
            blob = oa.str();
        }
        GConcreteValueVecDouble loaded;
        {
            Gem::Weft::GBinaryIArchive ia(blob);
            ia &Gem::Weft::makeNvp("c", loaded);
        }
        REQUIRE(loaded.size() == 3u);
        CHECK(loaded[0] == Catch::Approx(3.14));
        CHECK(loaded[1] == Catch::Approx(std::numbers::e));
        CHECK(loaded[2] == Catch::Approx(3.14));
    }

    SECTION("Empty container round-trip preserves zero size") {
        GConcreteValueVec const src;
        std::string blob;
        {
            Gem::Weft::GBinaryOArchive oa;
            oa &Gem::Weft::makeNvp("c", src);
            blob = oa.str();
        }
        GConcreteValueVec loaded;
        loaded.assign({1, 2, 3}); // pre-populate to ensure deserialization clears
        {
            Gem::Weft::GBinaryIArchive ia(blob);
            ia &Gem::Weft::makeNvp("c", loaded);
        }
        CHECK(loaded.empty());
    }

    // GPtrContainerT<SerBase> round-trips.
    // SerBase is non-polymorphic (no virtual destructor), so the GArchive codec
    // handles shared_ptr<SerBase> directly (no polymorphic registration needed).

    SECTION("GPtrContainerT<SerBase> — binary archive round-trip of three elements") {
        GConcretePtrSerializable src;
        src.push_back_noclone(std::make_shared<SerBase>(10));
        src.push_back_noclone(std::make_shared<SerBase>(20));
        src.push_back_noclone(std::make_shared<SerBase>(30));

        std::string blob;
        {
            Gem::Weft::GBinaryOArchive oa;
            oa &Gem::Weft::makeNvp("c", src);
            blob = oa.str();
        }
        GConcretePtrSerializable loaded;
        {
            Gem::Weft::GBinaryIArchive ia(blob);
            ia &Gem::Weft::makeNvp("c", loaded);
        }
        REQUIRE(loaded.size() == 3u);
        CHECK(loaded[0]->v == 10);
        CHECK(loaded[1]->v == 20);
        CHECK(loaded[2]->v == 30);
        CHECK(loaded[0].get() != src[0].get()); // independent objects after round-trip
    }

    SECTION("GPtrContainerT<SerBase> — JSON archive round-trip") {
        GConcretePtrSerializable src;
        src.push_back_noclone(std::make_shared<SerBase>(5));
        src.push_back_noclone(std::make_shared<SerBase>(-5));

        std::string blob;
        {
            Gem::Weft::GJsonOArchive oa;
            oa &Gem::Weft::makeNvp("container", src);
            blob = oa.str();
        }
        GConcretePtrSerializable loaded;
        {
            Gem::Weft::GJsonIArchive ia(blob);
            ia &Gem::Weft::makeNvp("container", loaded);
        }
        REQUIRE(loaded.size() == 2u);
        CHECK(loaded[0]->v == 5);
        CHECK(loaded[1]->v == -5);
    }

    SECTION("GPtrContainerT<SerBase> — binary archive round-trip") {
        GConcretePtrSerializable src;
        src.push_back_noclone(std::make_shared<SerBase>(100));
        src.push_back_noclone(std::make_shared<SerBase>(200));

        std::string blob;
        {
            Gem::Weft::GBinaryOArchive oa;
            oa &Gem::Weft::makeNvp("c", src);
            blob = oa.str();
        }
        GConcretePtrSerializable loaded;
        {
            Gem::Weft::GBinaryIArchive ia(blob);
            ia &Gem::Weft::makeNvp("c", loaded);
        }
        REQUIRE(loaded.size() == 2u);
        CHECK(loaded[0]->v == 100);
        CHECK(loaded[1]->v == 200);
    }

    SECTION("GUniquePtrContainerT<SerBase> — binary and JSON archive round-trips") {
        GConcreteUniquePtrSerializable src;
        src.push_back_noclone(std::make_unique<SerBase>(7));
        src.push_back_noclone(std::make_unique<SerBase>(-7));

        std::string binary;
        std::string json;
        {
            Gem::Weft::GBinaryOArchive oa;
            oa &Gem::Weft::makeNvp("c", src);
            binary = oa.str();
        }
        {
            Gem::Weft::GJsonOArchive oa;
            oa &Gem::Weft::makeNvp("c", src);
            json = oa.str();
        }
        GConcreteUniquePtrSerializable from_binary;
        GConcreteUniquePtrSerializable from_json;
        from_json.push_back_noclone(std::make_unique<SerBase>(99)); // replaced by the load
        {
            Gem::Weft::GBinaryIArchive ia(binary);
            ia &Gem::Weft::makeNvp("c", from_binary);
        }
        {
            Gem::Weft::GJsonIArchive ia(json);
            ia &Gem::Weft::makeNvp("c", from_json);
        }
        for(auto const *loaded : {&from_binary, &from_json}) {
            REQUIRE(loaded->size() == 2u);
            CHECK((*loaded)[0]->v == 7);
            CHECK((*loaded)[1]->v == -7);
        }
    }

    SECTION("GPtrContainerT<SerBase> — empty container round-trip") {
        GConcretePtrSerializable const src;
        std::string blob;
        {
            Gem::Weft::GBinaryOArchive oa;
            oa &Gem::Weft::makeNvp("c", src);
            blob = oa.str();
        }
        GConcretePtrSerializable loaded;
        loaded.push_back_noclone(std::make_shared<SerBase>(99));
        {
            Gem::Weft::GBinaryIArchive ia(blob);
            ia &Gem::Weft::makeNvp("c", loaded);
        }
        CHECK(loaded.empty());
    }
}

/******************************************************************************/
// The UniquePtrStorage policy and the unique_ptr overloads of the deep-copy helpers, exercised in
// isolation.

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- a flat catalogue of independent, self-contained per-operation micro-checks (each SECTION builds its own fixture); the length is coverage breadth, not branching complexity, and splitting into standalone TEST_CASEs would only multiply the count with no shared setup to consolidate
TEST_CASE(
    "GContainerT: UniquePtrStorage + unique_ptr deep-copy helpers",
    "[GContainerT][ptr][unique]"
) {
    using Vec = std::vector<std::unique_ptr<TestBase>>;

    SECTION("clone clones the dynamic type into a unique_ptr") {
        std::unique_ptr<TestBase> b = std::make_unique<TestBase>(7);
        std::unique_ptr<TestBase> d = std::make_unique<TestDerived>(3, 9);
        auto bc = b->clone();
        auto dc = d->clone();
        REQUIRE(bc);
        REQUIRE(dc);
        CHECK(bc->val == 7);
        auto *dcd = dynamic_cast<TestDerived *>(dc.get());
        REQUIRE(dcd != nullptr); // polymorphic clone, not sliced
        CHECK(dcd->val == 3);
        CHECK(dcd->derived_val == 9);
        CHECK(dc.get() != d.get()); // independent object
    }

    SECTION("copyCloneableSmartPointer loads in place on a type match, clones otherwise") {
        std::unique_ptr<TestBase> const from = std::make_unique<TestBase>(5);
        std::unique_ptr<TestBase> to = std::make_unique<TestBase>(0);
        TestBase const *to_raw = to.get();
        Gem::Common::copyCloneableSmartPointer(from, to);
        CHECK(to->val == 5);
        CHECK(to.get() == to_raw); // loaded in place, no reallocation

        std::unique_ptr<TestBase> const empty;
        Gem::Common::copyCloneableSmartPointer(empty, to);
        CHECK(!to); // null source resets the target

        std::unique_ptr<TestBase> const der = std::make_unique<TestDerived>(1, 2);
        Gem::Common::copyCloneableSmartPointer(der, to);
        REQUIRE(to);
        CHECK(dynamic_cast<TestDerived *>(to.get()) != nullptr); // type mismatch -> clone
    }

    SECTION("copyCloneableSmartPointer does not write to an object that others hold") {
        // Guards against a copy that shows up in another owner of the target. Two individuals with one
        // post-processor were filled by two threads, which both wrote to it.
        auto const from = std::make_shared<TestBase>(5);
        auto to = std::make_shared<TestBase>(1);
        auto const other = to;
        Gem::Common::copyCloneableSmartPointer(from, to);
        CHECK(to->val == 5);
        CHECK(other->val == 1);
        CHECK(to != from);

        TestBase const *to_raw = to.get();
        Gem::Common::copyCloneableSmartPointer(std::make_shared<TestBase>(6), to);
        CHECK(to->val == 6);
        CHECK(to.get() == to_raw); // held alone: loaded in place
    }

    SECTION("copyCloneableSmartPointerContainer: equal size loads in place") {
        Vec from;
        from.push_back(std::make_unique<TestBase>(1));
        from.push_back(std::make_unique<TestBase>(2));
        Vec to;
        to.push_back(std::make_unique<TestBase>(0));
        to.push_back(std::make_unique<TestBase>(0));
        TestBase const *slot0 = to[0].get();
        Gem::Common::copyCloneableSmartPointerContainer(from, to);
        REQUIRE(to.size() == 2);
        CHECK(to[0]->val == 1);
        CHECK(to[1]->val == 2);
        CHECK(to[0].get() == slot0);         // reused slot
        CHECK(to[0].get() != from[0].get()); // but a deep, independent copy
    }

    SECTION("copyCloneableSmartPointerContainer: growth clones the extra elements") {
        Vec from;
        for(int i = 0; i < 3; ++i) {
            from.push_back(std::make_unique<TestBase>(i + 1));
        }
        Vec to;
        to.push_back(std::make_unique<TestBase>(0));
        Gem::Common::copyCloneableSmartPointerContainer(from, to);
        REQUIRE(to.size() == 3);
        CHECK(to[0]->val == 1);
        CHECK(to[2]->val == 3);
        for(std::size_t i = 0; i < 3; ++i) {
            CHECK(to[i].get() != from[i].get());
        }
    }

    SECTION("copyCloneableSmartPointerContainer: shrink drops the extra elements") {
        Vec from;
        from.push_back(std::make_unique<TestBase>(9));
        Vec to;
        for(int i = 0; i < 4; ++i) {
            to.push_back(std::make_unique<TestBase>(0));
        }
        Gem::Common::copyCloneableSmartPointerContainer(from, to);
        REQUIRE(to.size() == 1);
        CHECK(to[0]->val == 9);
    }

    SECTION("UniquePtrStorage::deepCopy is deep and independent") {
        using Policy = Gem::Common::UniquePtrStorage<TestBase>;
        Policy::ContainerType src;
        src.push_back(std::make_unique<TestDerived>(4, 8));
        Policy::ContainerType dst;
        Policy::deepCopy(src, dst);
        REQUIRE(dst.size() == 1);
        auto *d = dynamic_cast<TestDerived *>(dst[0].get());
        REQUIRE(d != nullptr);
        CHECK(d->val == 4);
        CHECK(d->derived_val == 8);
        dst[0]->val = 100; // mutating the copy must not touch the source
        CHECK(src[0]->val == 4);
    }
}

/******************************************************************************/
// A populated GUniquePtrContainerT: the pointer API works for unique_ptr
// storage -- clone-based ops clone via clone(), move-based ops move the sole-owned handle.

TEST_CASE("GContainerT: GUniquePtrContainerT populated container", "[GContainerT][ptr][unique]") {
    SECTION("push (move-in and clone-in), size, element access") {
        GConcreteUniquePtrVec v;
        v.push_back_noclone(std::make_unique<TestBase>(1)); // move-in (sole ownership)
        auto proto = std::make_unique<TestBase>(2);
        v.push_back_clone(proto);                   // clone-in via clone()
        v.push_back(std::make_unique<TestBase>(3)); // push_back(StoredType&&)
        REQUIRE(v.size() == 3);
        CHECK(v[0]->val == 1);
        CHECK(v.at(1)->val == 2);
        CHECK(v[2]->val == 3);
        CHECK(proto->val == 2);           // clone-in did not consume the prototype
        CHECK(v[1].get() != proto.get()); // it is an independent clone
    }

    SECTION("clone-in keeps the dynamic type (no slicing)") {
        GConcreteUniquePtrVec v;
        std::unique_ptr<TestBase> const base_handle = std::make_unique<TestDerived>(5, 6);
        v.push_back_clone(base_handle);
        REQUIRE(v.size() == 1);
        auto *dv = dynamic_cast<TestDerived *>(v[0].get());
        REQUIRE(dv != nullptr);
        CHECK(dv->val == 5);
        CHECK(dv->derived_val == 6);
    }

    SECTION("deep copy construction is independent") {
        GConcreteUniquePtrVec a;
        a.push_back_noclone(std::make_unique<TestBase>(10));
        a.push_back_noclone(std::make_unique<TestBase>(20));
        GConcreteUniquePtrVec b = a; // copy-ctor -> StoragePolicy::deepCopy
        REQUIRE(b.size() == 2);
        CHECK(b[0]->val == 10);
        CHECK(b[0].get() != a[0].get()); // distinct objects
        b[0]->val = 99;                  // mutating the copy ...
        CHECK(a[0]->val == 10);          // ... does not touch the original
    }

    SECTION("deep copy assignment resizes and stays independent") {
        GConcreteUniquePtrVec a;
        a.push_back_noclone(std::make_unique<TestBase>(7));
        GConcreteUniquePtrVec b;
        b.push_back_noclone(std::make_unique<TestBase>(0));
        b.push_back_noclone(std::make_unique<TestBase>(0));
        b = a; // operator= -> deepCopy (shrinks 2 -> 1)
        REQUIRE(b.size() == 1);
        CHECK(b[0]->val == 7);
        CHECK(b[0].get() != a[0].get());
    }

    SECTION("move construction transfers ownership without cloning") {
        GConcreteUniquePtrVec a;
        a.push_back_noclone(std::make_unique<TestBase>(42));
        TestBase const *raw = a[0].get();
        GConcreteUniquePtrVec b = std::move(a);
        REQUIRE(b.size() == 1);
        CHECK(b[0].get() == raw); // the very same object, moved, not cloned
    }

    SECTION("getDataCopy produces a deep, independent copy") {
        GConcreteUniquePtrVec a;
        a.push_back_noclone(std::make_unique<TestDerived>(1, 2));
        std::vector<std::unique_ptr<TestBase>> out;
        a.getDataCopy(out);
        REQUIRE(out.size() == 1);
        CHECK(dynamic_cast<TestDerived *>(out[0].get()) != nullptr);
        CHECK(out[0].get() != a[0].get());
    }

    SECTION("clear / empty") {
        GConcreteUniquePtrVec v;
        v.push_back_noclone(std::make_unique<TestBase>(1));
        CHECK(!v.empty());
        v.clear();
        CHECK(v.empty());
        CHECK(v.size() == 0u); // NOLINT(readability-container-size-empty): size() itself is checked
    }
}

/******************************************************************************/
// When the target is shorter than the source, the container deep copy copies an empty source slot
// as empty: an empty slot (a swarm's neighborhood best before its first iteration) is not
// dereferenced.
TEST_CASE(
    "copyCloneableSmartPointerContainer copies empty slots as empty when it grows the target",
    "[GContainerT][ptr]"
) {
    std::vector<std::shared_ptr<TestBase>> const shared_from{
        std::make_shared<TestBase>(1),
        nullptr
    };
    std::vector<std::shared_ptr<TestBase>> shared_to;
    Gem::Common::copyCloneableSmartPointerContainer(shared_from, shared_to);
    REQUIRE(shared_to.size() == 2);
    REQUIRE(shared_to[0]);
    CHECK(shared_to[0]->val == 1);
    CHECK(shared_to[0] != shared_from[0]); // deep, not shared
    CHECK_FALSE(shared_to[1]);

    std::vector<std::unique_ptr<TestBase>> unique_from;
    unique_from.push_back(std::make_unique<TestBase>(2));
    unique_from.push_back(nullptr);
    std::vector<std::unique_ptr<TestBase>> unique_to;
    Gem::Common::copyCloneableSmartPointerContainer(unique_from, unique_to);
    REQUIRE(unique_to.size() == 2);
    REQUIRE(unique_to[0]);
    CHECK(unique_to[0]->val == 2);
    CHECK_FALSE(unique_to[1]);
}

/******************************************************************************/
// The three storage policies side by side. Each case names its concrete container, how an element
// is appended and how a search value is made: a value for ValueStorage, a reference object for the two
// pointer policies.

namespace {

struct ValuePolicyCase {
    using container_type = GConcreteValueVec;
    static int item(int v) {
        return v;
    }
    static void add(container_type &c, int v) {
        c.push_back(v);
    }
};

struct SharedPolicyCase {
    using container_type = GConcretePtrVec;
    static TestBase item(int v) {
        return TestBase(v);
    }
    static void add(container_type &c, int v) {
        c.push_back(std::make_shared<TestBase>(v));
    }
};

struct UniquePolicyCase {
    using container_type = GConcreteUniquePtrVec;
    static TestBase item(int v) {
        return TestBase(v);
    }
    static void add(container_type &c, int v) {
        c.push_back(std::make_unique<TestBase>(v));
    }
};

} // namespace

// count() and find() take the object to look for and compile for every storage policy,
// UniquePtrStorage included.
TEMPLATE_TEST_CASE(
    "GContainerT: count() and find() by value for the three storage policies",
    "[GContainerT][search]",
    ValuePolicyCase,
    SharedPolicyCase,
    UniquePolicyCase
) {
    typename TestType::container_type c;
    for(int const v : {1, 2, 2, 3}) {
        TestType::add(c, v);
    }

    CHECK(c.count(TestType::item(2)) == 2);
    CHECK(c.count(TestType::item(4)) == 0);

    auto const it = std::as_const(c).find(TestType::item(3));
    REQUIRE(it != c.cend());
    CHECK(std::distance(c.cbegin(), it) == 3);
    CHECK(std::as_const(c).find(TestType::item(4)) == c.cend());

    if constexpr(not std::same_as<TestType, ValuePolicyCase>) {
        // An empty slot matches nothing and is passed over
        c.resize_empty(c.size() + 1);
        CHECK(c.count(TestType::item(2)) == 2);
        CHECK(c.find(TestType::item(4)) == c.cend());
        // A search value of a derived type matches only elements of that type
        CHECK(c.count(TestDerived(2, 0)) == 0);
    }
}

/******************************************************************************/
// The deep copy of a smart-pointer container compiles for a container without random access
// (std::list): it does not advance the source iterator with `+` when it grows the target.
TEST_CASE(
    "copyCloneableSmartPointerContainer copies containers without random access",
    "[GContainerT][ptr]"
) {
    std::list<std::shared_ptr<TestBase>> const shared_from{
        std::make_shared<TestBase>(1),
        std::make_shared<TestBase>(2)
    };
    std::list<std::shared_ptr<TestBase>> shared_to{std::make_shared<TestBase>(0)};
    Gem::Common::copyCloneableSmartPointerContainer(shared_from, shared_to);
    REQUIRE(shared_to.size() == 2);
    CHECK(shared_to.front()->val == 1);
    CHECK(shared_to.back()->val == 2);
    CHECK(shared_to.back() != shared_from.back()); // deep, not shared

    std::list<std::unique_ptr<TestBase>> unique_from;
    unique_from.push_back(std::make_unique<TestBase>(3));
    std::list<std::unique_ptr<TestBase>> unique_to;
    unique_to.push_back(std::make_unique<TestBase>(0));
    unique_to.push_back(std::make_unique<TestBase>(0));
    Gem::Common::copyCloneableSmartPointerContainer(unique_from, unique_to);
    REQUIRE(unique_to.size() == 1);
    CHECK(unique_to.front()->val == 3);

    Gem::Common::copyCloneableSmartPointerContainer(
        std::list<std::unique_ptr<TestBase>>{},
        unique_to
    );
    CHECK(unique_to.empty());
}

/******************************************************************************/
// The public functions the catalogues above do not call.
TEST_CASE("GContainerT: the remaining public functions", "[GContainerT]") {
    SECTION("ValueStorage: assignment from the underlying container, by copy and by move") {
        GConcreteValueVec c;
        // A derived class's own operator= hides these two; they are reached through the base
        Gem::Common::GValueContainerT<int> &base = c;
        std::vector<int> const values{1, 2, 3};
        base = values;
        REQUIRE(c.size() == 3);
        CHECK(c[2] == 3);

        std::vector<int> moved{7, 8};
        base = std::move(moved);
        REQUIRE(c.size() == 2);
        CHECK(c[0] == 7);
    }

    SECTION("deque: push_front of a moved value") {
        GConcreteValueDeque c;
        c.push_back(2);
        c.push_front(1); // an rvalue
        REQUIRE(c.size() == 2);
        CHECK(c.front() == 1);
    }

    SECTION("pointer storage: resize() shrinks and refuses to grow") {
        GConcretePtrVec s;
        GConcreteUniquePtrVec u;
        for(int i = 0; i < 3; ++i) {
            s.push_back(std::make_shared<TestBase>(i));
            u.push_back(std::make_unique<TestBase>(i));
        }
        s.resize(1);
        u.resize(1);
        CHECK(s.size() == 1);
        CHECK(u.size() == 1);
        CHECK_THROWS_AS(s.resize(2), Gem::Common::GException);
        CHECK_THROWS_AS(u.resize(2), Gem::Common::GException);
        CHECK(s.size() == 1);
        CHECK(u.size() == 1);
    }

    SECTION("clone_into_stored() clones the dynamic type for both pointer storages") {
        std::shared_ptr<TestBase> const s = std::make_shared<TestDerived>(1, 2);
        auto const s_clone = GConcretePtrVec::clone_into_stored(s);
        REQUIRE(dynamic_cast<TestDerived *>(s_clone.get()) != nullptr);
        CHECK(s_clone.get() != s.get());

        std::unique_ptr<TestBase> const u = std::make_unique<TestDerived>(3, 4);
        auto const u_clone = GConcreteUniquePtrVec::clone_into_stored(u);
        REQUIRE(dynamic_cast<TestDerived *>(u_clone.get()) != nullptr);
        CHECK(u_clone->val == 3);
        CHECK(u_clone.get() != u.get());
    }

    SECTION("unique storage: attachViewTo() and filteredView() see the derived elements") {
        GConcreteUniquePtrVec u;
        u.push_back(std::make_unique<TestBase>(1));
        u.push_back(std::make_unique<TestDerived>(2, 3));
        std::vector<TestDerived *> target;
        u.attachViewTo(target);
        REQUIRE(target.size() == 1);
        CHECK(target[0]->derived_val == 3);
        CHECK(target[0] == u[1].get());

        // Through a const container the elements are only looked at
        std::vector<const TestDerived *> looked_at;
        std::as_const(u).attachViewTo(looked_at);
        CHECK(looked_at == std::vector<const TestDerived *>{target[0]});

        std::size_t n = 0;
        for(auto const *const d : std::as_const(u).filteredView<TestDerived>()) {
            CHECK(d->val == 2);
            ++n;
        }
        CHECK(n == 1);
    }

    SECTION(
        "the views look the same for both kinds of storage, and neither gives a smart pointer"
    ) {
        // A smart pointer to an element of a unique storage would look like an owner and dangle
        // once the container is gone
        using Shared = GConcretePtrVec;
        using Unique = GConcreteUniquePtrVec;
        STATIC_CHECK(
            std::same_as<
                decltype(*std::declval<Shared &>().filteredView<TestDerived>().begin()),
                TestDerived *>
        );
        STATIC_CHECK(
            std::same_as<
                decltype(*std::declval<Unique &>().filteredView<TestDerived>().begin()),
                TestDerived *>
        );
        STATIC_CHECK(
            std::same_as<
                decltype(*std::declval<const Shared &>().filteredView<TestDerived>().begin()),
                const TestDerived *>
        );
        STATIC_CHECK(
            std::same_as<
                decltype(*std::declval<const Unique &>().filteredView<TestDerived>().begin()),
                const TestDerived *>
        );
    }
}

/******************************************************************************/
// Empty slots, as resize_empty() makes them, and the comparison of handles

TEST_CASE("GContainerT: empty slots are copied as empty slots", "[GContainerT][empty-slot]") {
    SECTION("shared pointers") {
        GConcretePtrVec c;
        c.push_back_noclone(std::make_shared<TestDerived>(1, 2));
        c.resize_empty(3);
        std::vector<std::shared_ptr<TestBase>> copy{std::make_shared<TestBase>(9)};
        c.getDataCopy(copy);
        REQUIRE(copy.size() == 3);
        REQUIRE(copy[0] != nullptr);
        CHECK(copy[0] != c[0]);
        CHECK(*copy[0] == *c[0]);
        CHECK(copy[1] == nullptr);
        CHECK(copy[2] == nullptr);
        CHECK(c.clone_at(0)->val == 1);
        CHECK_THROWS_AS(c.clone_at(1), Gem::Common::GException);
    }
    SECTION("unique pointers") {
        GConcreteUniquePtrVec c;
        c.resize_empty(1);
        std::vector<std::unique_ptr<TestBase>> copy;
        c.getDataCopy(copy);
        REQUIRE(copy.size() == 1);
        CHECK(copy[0] == nullptr);
        CHECK_THROWS_AS(c.clone_at(0), Gem::Common::GException);
    }
}

namespace {
/** Whether two objects of a type are ordered by <=> */
template <typename T>
concept Ordered = requires(const T &a) { a <=> a; };
} // namespace

// Ordered by addresses, a copy of a container would not be equal to it
TEST_CASE("GContainerT: only containers of values are ordered", "[GContainerT][compare]") {
    STATIC_REQUIRE(Ordered<GConcreteValueVec>);
    STATIC_REQUIRE_FALSE(Ordered<GConcretePtrVec>);
    STATIC_REQUIRE_FALSE(Ordered<GConcreteUniquePtrVec>);
}

/******************************************************************************/
// The calls of the std containers' interface that take an item by reference and leave the
// caller's as it is, and the reverse iteration of a constant container.
TEST_CASE("GContainerT: items given by reference and reverse iteration", "[GContainerT]") {
    SECTION("values") {
        GConcreteValueDeque values;
        const int one = 1;
        const int two = 2;
        const int three = 3;
        values.push_front(three);
        values.push_front(one);
        const auto at = values.insert(values.cbegin() + 1, two);
        CHECK(*at == 2);
        const auto &constant = values;
        CHECK(std::vector<int>(constant.begin(), constant.end()) == std::vector<int>{1, 2, 3});
        CHECK(std::vector<int>(constant.rbegin(), constant.rend()) == std::vector<int>{3, 2, 1});
    }
    SECTION("shared pointers: the container holds the caller's object") {
        GConcretePtrDeque items;
        const auto one = std::make_shared<TestBase>(1);
        const auto two = std::make_shared<TestBase>(2);
        const auto three = std::make_shared<TestBase>(3);
        items.push_front(three);
        items.push_front(one);
        const auto at = items.insert(items.cbegin() + 1, two);
        CHECK(*at == two);
        using Pointers = std::vector<std::shared_ptr<TestBase>>;
        const auto &constant = items;
        CHECK(Pointers(constant.begin(), constant.end()) == Pointers{one, two, three});
        CHECK(Pointers(constant.rbegin(), constant.rend()) == Pointers{three, two, one});
    }
}
