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
 * Tests of the installed standard-test harness (common/testing/GStandardTests.hpp): its object factory,
 * how it finds modifyForTest(), and the standard tests themselves on small reflective types with and
 * without such a function.
 */

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "common/GArchiveNamed.hpp" // archiveNamed (named-member emitter)
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GMemberReflectionT.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/testing/GStandardTests.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE

using namespace Gem::Common;
using namespace Gem::Common::Testing;

namespace {

/******************************************************************************/
// A category root that can be changed for the tests, and a derivative that adds a member: it calls the
// root's function and changes its own.

class GRoot : public GCommonInterfaceT<GRoot> {
public:
    GRoot() = default;
    GRoot(const GRoot &) = default;
    ~GRoot() override = default;
    GRoot &operator=(const GRoot &) = default;

    [[nodiscard]] int value() const {
        return v_;
    }

    /** @brief Changes this object for the standard tests @return true */
    bool modifyForTest() {
        ++v_;
        return true;
    }

protected:
    void load_(const GRoot *cp) override {
        ptrDifferenceCheck(cp, this); // loading from itself throws, as in generated load_()s
        v_ = cp->v_;
    }

    void compare_(const GRoot &cp, const Expectation &e, const double &limit) const override {
        GToken token("Root", e, limit);
        compareBase<GCommonInterfaceT<GRoot>>(*this, cp, token);
        compareIdentity(getIdentity(v_, cp.v_, "v_", "cp.v_"), token);
        token.evaluate();
    }

private:
    [[nodiscard]] GRoot *clone_() const override {
        return new GRoot(*this);
    }

    friend struct Gem::Weft::GAccess;
    template <class archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] unsigned int version) {
        Gem::Common::archiveNamed(ar, "v_", v_);
    }

    int v_ = 0;
};

class GDerived : public GRoot {
public:
    [[nodiscard]] std::string label() const {
        return label_;
    }

    /** @brief Changes the root's member and this class's own @return true */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): it calls the base's
    bool modifyForTest() {
        GRoot::modifyForTest();
        label_ += "_m";
        return true;
    }

protected:
    void load_(const GRoot *cp) override {
        GRoot::load_(cp);
        label_ = dynamic_cast<const GDerived &>(*cp).label_;
    }

    void compare_(const GRoot &cp, const Expectation &e, const double &limit) const override {
        GRoot::compare_(cp, e, limit);
        GToken token("Derived", e, limit);
        compareIdentity(
            getIdentity(label_, dynamic_cast<const GDerived &>(cp).label_, "label_", "cp.label_"),
            token
        );
        token.evaluate();
    }

private:
    [[nodiscard]] GRoot *clone_() const override {
        return new GDerived(*this);
    }

    friend struct Gem::Weft::GAccess;
    template <class archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] unsigned int version) {
        Gem::Common::archiveNamedBase<GRoot>(ar, "Root", *this);
        Gem::Common::archiveNamed(ar, "label_", label_);
    }

    std::string label_ = "derived";
};

/******************************************************************************/
// A reflective type without modifyForTest(), and one that hides it: a protected function is not part
// of the public interface the harness looks for.

class GUnchangeable : public GCommonInterfaceT<GUnchangeable> {
protected:
    void load_(const GUnchangeable *cp) override {
        ptrDifferenceCheck(cp, this);
    }
    void
    compare_(const GUnchangeable &cp, const Expectation &e, const double &limit) const override {
        GToken token("Unchangeable", e, limit);
        compareBase<GCommonInterfaceT<GUnchangeable>>(*this, cp, token);
        token.evaluate();
    }

private:
    [[nodiscard]] GUnchangeable *clone_() const override {
        return new GUnchangeable(*this);
    }

    friend struct Gem::Weft::GAccess;
    template <class archive_type>
    void serialize([[maybe_unused]] archive_type &ar, [[maybe_unused]] unsigned int version) {
    }
};

// One whose function changes nothing and says so, as after a member it changed was removed
class GReportsNoChange : public GUnchangeable {
public:
    bool modifyForTest() { // NOLINT(readability-convert-member-functions-to-static)
        return false;
    }
};

class GHiddenModify {
protected:
    bool modifyForTest() {
        return true;
    }
};

/******************************************************************************/
// Types with a cache outside their compared members, used by useForTest(): Cached renews it whenever
// its members are replaced; StaleCache forgets to in load_().

template <bool RENEWS_CACHE>
class GCacheHolderT : public GCommonInterfaceT<GCacheHolderT<RENEWS_CACHE>> {
public:
    /** @brief Changes this object for the standard tests @return true */
    bool modifyForTest() {
        ++v_;
        cache_.reset();
        return true;
    }

    /** @brief Reads the cache, which is filled from v_ on first use @return The cached value */
    int useForTest() {
        if(not cache_) {
            cache_ = 10 * v_;
        }
        return *cache_;
    }

protected:
    void load_(const GCacheHolderT *cp) override {
        ptrDifferenceCheck(cp, this);
        v_ = cp->v_;
        if constexpr(RENEWS_CACHE) {
            cache_.reset();
        }
    }

    void
    compare_(const GCacheHolderT &cp, const Expectation &e, const double &limit) const override {
        GToken token("CacheHolder", e, limit);
        compareBase<GCommonInterfaceT<GCacheHolderT>>(*this, cp, token);
        compareIdentity(getIdentity(v_, cp.v_, "v_", "cp.v_"), token);
        token.evaluate();
    }

private:
    [[nodiscard]] GCacheHolderT *clone_() const override {
        return new GCacheHolderT(*this);
    }

    friend struct Gem::Weft::GAccess;
    template <class archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] unsigned int version) {
        Gem::Common::archiveNamed(ar, "v_", v_);
    }

    int v_ = 0;
    std::optional<int> cache_; ///< transient: derived from v_ on first use
};

using Cached = GCacheHolderT<true>;
using StaleCache = GCacheHolderT<false>;

/******************************************************************************/
// A reflective type with a floating point member, for the limit of GEqualityPrinter

class GWithDouble : public GReflectiveInterfaceT<GWithDouble, GCommonInterfaceT<GWithDouble>> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(makeMember("d_", self.d));
    }

public:
    static constexpr std::string_view class_name = "WithDouble";

    double d = 1.0;
};

/******************************************************************************/
// Types broken in exactly one of the ways the standard tests exist to catch. Each fault loses the
// member v_ in one operation; everything else of the type is correct.

enum class Fault {
    COPY_CONSTRUCTION,
    COPY_ASSIGNMENT,
    LOAD,
    SERIALIZATION,
    LOAD_FROM_ITSELF
};

template <Fault FAULT>
class GFaultyT : public GCommonInterfaceT<GFaultyT<FAULT>> {
    using base_type = GCommonInterfaceT<GFaultyT<FAULT>>;

public:
    GFaultyT() = default;
    GFaultyT(const GFaultyT &cp)
      : base_type(cp)
      , v_(FAULT == Fault::COPY_CONSTRUCTION ? 0 : cp.v_) {
    }
    ~GFaultyT() override = default;
    GFaultyT &operator=(const GFaultyT &cp) {
        base_type::operator=(cp);
        if(FAULT != Fault::COPY_ASSIGNMENT) {
            v_ = cp.v_;
        }
        return *this;
    }

    /** @brief Changes this object for the standard tests @return true */
    bool modifyForTest() {
        ++v_;
        return true;
    }

protected:
    void load_(const GFaultyT *cp) override {
        if(FAULT != Fault::LOAD_FROM_ITSELF) {
            ptrDifferenceCheck(cp, this);
        }
        if(FAULT != Fault::LOAD) {
            v_ = cp->v_;
        }
    }

    void compare_(const GFaultyT &cp, const Expectation &e, const double &limit) const override {
        GToken token("Faulty", e, limit);
        compareBase<base_type>(*this, cp, token);
        compareIdentity(getIdentity(v_, cp.v_, "v_", "cp.v_"), token);
        token.evaluate();
    }

private:
    [[nodiscard]] GFaultyT *clone_() const override {
        return new GFaultyT(*this);
    }

    friend struct Gem::Weft::GAccess;
    template <class archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] unsigned int version) {
        if(FAULT != Fault::SERIALIZATION) {
            Gem::Common::archiveNamed(ar, "v_", v_);
        }
    }

    int v_ = 0;
};

using GForgetsOnCopy = GFaultyT<Fault::COPY_CONSTRUCTION>;
using GForgetsOnAssignment = GFaultyT<Fault::COPY_ASSIGNMENT>;
using GForgetsOnLoad = GFaultyT<Fault::LOAD>;
using GForgetsOnSerialization = GFaultyT<Fault::SERIALIZATION>;
using GLoadsFromItself = GFaultyT<Fault::LOAD_FROM_ITSELF>;

// A derivative that adds a member but no clone_() of its own: its clone is a GRoot.
class GSlicedByClone : public GRoot {
public:
    /** @brief Changes the root's member and this class's own @return true */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): it calls the base's
    bool modifyForTest() {
        GRoot::modifyForTest();
        ++w_;
        return true;
    }

protected:
    void load_(const GRoot *cp) override {
        GRoot::load_(cp);
        w_ = dynamic_cast<const GSlicedByClone &>(*cp).w_;
    }

    void compare_(const GRoot &cp, const Expectation &e, const double &limit) const override {
        GRoot::compare_(cp, e, limit);
        GToken token("SlicedByClone", e, limit);
        compareIdentity(
            getIdentity(w_, dynamic_cast<const GSlicedByClone &>(cp).w_, "w_", "cp.w_"),
            token
        );
        token.evaluate();
    }

private:
    int w_ = 0;
};

/******************************************************************************/
// Types for the factory

struct Plain {
    int v{99};
};

struct ThrowsGem {
    ThrowsGem() {
        throw GException("intentional from ThrowsGem");
    }
};

struct ThrowsOther {
    ThrowsOther() {
        throw std::logic_error("not a gem exception");
    }
};

} // namespace

template <>
inline constexpr std::string_view Gem::Common::Testing::unchangeable_for_test_v<GUnchangeable> =
    "has no members";

GEM_REGISTER_ARCHIVABLE(GRoot)                   // NOLINT
GEM_REGISTER_ARCHIVABLE(GDerived)                // NOLINT
GEM_REGISTER_ARCHIVABLE(GUnchangeable)           // NOLINT
GEM_REGISTER_ARCHIVABLE(Cached)                  // NOLINT
GEM_REGISTER_ARCHIVABLE(GForgetsOnSerialization) // NOLINT
GEM_REGISTER_ARCHIVABLE(GForgetsOnAssignment)    // NOLINT

/******************************************************************************/

TEST_CASE(
    "GStandardTests: modifyForTest() is found when it is public",
    "[common][standard-tests]"
) {
    STATIC_REQUIRE(ModifiableForTest<GRoot>);
    STATIC_REQUIRE(ModifiableForTest<GDerived>);
    STATIC_REQUIRE_FALSE(ModifiableForTest<GUnchangeable>);
    STATIC_REQUIRE_FALSE(ModifiableForTest<GHiddenModify>);
}

TEST_CASE(
    "GStandardTests: modifyForTestIfAvailable calls the type's own function",
    "[common][standard-tests]"
) {
    GDerived d;
    CHECK(modifyForTestIfAvailable(d));
    CHECK(d.value() == 1);
    CHECK(d.label() == "derived_m");

    GUnchangeable u;
    CHECK_FALSE(modifyForTestIfAvailable(u));
}

TEST_CASE(
    "GStandardTests: the standard tests pass for types with and without modifyForTest()",
    "[common][standard-tests]"
) {
    checkRoundTrips<GRoot>();
    checkRoundTrips<GDerived>();
    checkRoundTrips<GUnchangeable>();
    checkMisuse<GRoot>();
    checkMisuse<GDerived>();
    checkMisuse<GUnchangeable>();
}

/******************************************************************************/

TEST_CASE(
    "makeTestObject: a default-constructible T gives a populated pointer",
    "[common][standard-tests]"
) {
    auto p = makeTestObject<Plain>();
    REQUIRE(p);
    CHECK(p->v == 99);
}

TEST_CASE(
    "makeTestObject: a GException from the constructor propagates unchanged",
    "[common][standard-tests]"
) {
    CHECK_THROWS_AS(makeTestObject<ThrowsGem>(), GException);
}

TEST_CASE(
    "makeTestObject: another exception is wrapped in a GException that keeps its message",
    "[common][standard-tests]"
) {
    try {
        makeTestObject<ThrowsOther>();
        FAIL("expected GException to be thrown");
    }
    catch(GException const &g) {
        std::string const what = g.what();
        CHECK(what.contains("not a gem exception"));
    }
    catch(...) {
        FAIL("threw a non-gem exception type");
    }
}

/******************************************************************************/

TEST_CASE(
    "GEqualityPrinter: isSimilar() applies the limit it was made with",
    "[common][standard-tests][limit]"
) {
    GWithDouble const x;
    GWithDouble y;
    y.d += 1e-3;
    GEqualityPrinter const wide("wide", 1e-2, not CE_WITH_MESSAGES);
    GEqualityPrinter const narrow_printer("narrow", 1e-6, not CE_WITH_MESSAGES);
    CHECK(wide.isSimilar(x, y));
    CHECK_FALSE(narrow_printer.isSimilar(x, y));
    CHECK_FALSE(wide.isEqual(x, y));
}

/******************************************************************************/

TEST_CASE(
    "GStandardTests: useForTest() is found and a copy is used after each step",
    "[common][standard-tests][use]"
) {
    STATIC_REQUIRE(UsableForTest<Cached>);
    STATIC_REQUIRE_FALSE(UsableForTest<GRoot>);
    checkRoundTrips<Cached>();

    GRoot r;
    useForTestIfAvailable(r); // a type without useForTest() is left alone
    CHECK(r.value() == 0);
    GRoot r_copy(r);
    CHECK(usesAgree(r_copy, r));
}

TEST_CASE(
    "GStandardTests: a cache that a load forgot to renew is found by its use",
    "[common][standard-tests][use]"
) {
    StaleCache original;
    original.modifyForTest();
    StaleCache stale;
    useForTestIfAvailable(stale); // fills the cache from the old value
    stale.load(original);
    CHECK(GEqualityPrinter("stale", CE_DEF_SIMILARITY_DIFFERENCE, not CE_WITH_MESSAGES)
              .isEqual(stale, original));
    CHECK_FALSE(usesAgree(stale, original));
}

/******************************************************************************/
// The public parts of the standard tests, one by one

namespace {

class GHeldValues : public GValueContainerT<double> {
public:
    explicit GHeldValues(std::vector<double> const &values) {
        for(double const v : values) {
            this->push_back(v);
        }
    }
    ~GHeldValues() override = default;
};

} // namespace

TEST_CASE(
    "GEqualityPrinter: a container is compared with a vector of its values",
    "[common][standard-tests]"
) {
    GHeldValues const values({1.0, 2.0});
    GEqualityPrinter const gep("value", 1e-2, not CE_WITH_MESSAGES);
    CHECK(gep.isEqual(values, std::vector<double>{1.0, 2.0}));
    CHECK_FALSE(gep.isEqual(values, std::vector<double>{1.0, 2.0 + 1e-3}));
    CHECK_FALSE(gep.isEqual(values, std::vector<double>{1.0}));
    CHECK(gep.isSimilar(values, std::vector<double>{1.0, 2.0 + 1e-3}));
    CHECK_FALSE(gep.isSimilar(values, std::vector<double>{1.0, 2.1}));
}

TEST_CASE(
    "GStandardTests: the steps of the standard tests run one by one",
    "[common][standard-tests]"
) {
    STATIC_REQUIRE(std::same_as<category_root_t<GDerived>, GRoot>);
    STATIC_REQUIRE(std::same_as<category_root_t<GRoot>, GRoot>);

    std::unique_ptr<GDerived> const changed = makeChangedForTest<GDerived>();
    CHECK(changed->value() == 1);
    CHECK(changed->label() == "derived_m");
    std::unique_ptr<Cached> const used = makeUsedTarget<Cached>();
    CHECK(used->useForTest() == 0);

    GEqualityPrinter const gep("steps", CE_DEF_SIMILARITY_DIFFERENCE, CE_WITH_MESSAGES);
    std::unique_ptr<GRoot> const copy = changed->clone();
    checkCopyOf<GRoot>(gep, *copy, *changed);

    testCopyConstruction<GDerived>(gep);
    testCloneToCategoryRoot<GDerived>(gep);
    testCloneToTarget<GDerived>(gep);
    testLoad<GDerived>(gep);
    testCopyAssignment<GRoot>(gep);
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        testOwnRoundTrip<GDerived>(gep, mode);
        testHelperRoundTrip<GDerived>(gep, mode);
        testOwnRoundTrip<GUnchangeable>(gep, mode); // skipped, with a notice
    }
    reportSkippedRoundTrip<GUnchangeable>("Internal", SerializationMode::JSON);
}

/******************************************************************************/
// The standard tests turn red on a type broken in the way each of them exists to catch. Every class's
// serialization, load and clone tests rely on them; a step that compared an object with itself would
// keep all of them green. The cases carry the tag [!shouldfail]: Catch2 counts them as passed exactly
// when one of their checks fails.

namespace {

GEqualityPrinter const QUIET_PRINTER("faulty", CE_DEF_SIMILARITY_DIFFERENCE, not CE_WITH_MESSAGES);

} // namespace

TEST_CASE(
    "A type whose modifyForTest() reports no change fails the standard tests",
    "[common][standard-tests][!shouldfail]"
) {
    checkChangeForTest<GReportsNoChange>();
}

TEST_CASE(
    "A type without modifyForTest() and without a reason fails the standard tests",
    "[common][standard-tests][!shouldfail]"
) {
    checkChangeForTest<GHiddenModify>();
}

TEST_CASE(
    "A copy constructor that forgets a member fails the copy construction test",
    "[common][standard-tests][!shouldfail]"
) {
    testCopyConstruction<GForgetsOnCopy>(QUIET_PRINTER);
}

TEST_CASE(
    "A copy assignment that forgets a member fails the copy assignment test",
    "[common][standard-tests][!shouldfail]"
) {
    testCopyAssignment<GForgetsOnAssignment>(QUIET_PRINTER);
}

TEST_CASE(
    "A derivative without its own clone_() fails the clone test through the category root",
    "[common][standard-tests][!shouldfail]"
) {
    testCloneToCategoryRoot<GSlicedByClone>(QUIET_PRINTER);
}

TEST_CASE(
    "A derivative without its own clone_() fails the clone test to its own type",
    "[common][standard-tests][!shouldfail]"
) {
    testCloneToTarget<GSlicedByClone>(QUIET_PRINTER);
}

TEST_CASE(
    "A load_() that forgets a member fails the load test",
    "[common][standard-tests][!shouldfail]"
) {
    testLoad<GForgetsOnLoad>(QUIET_PRINTER);
}

TEST_CASE(
    "A serialize() that drops a member fails the binary round trip through the object",
    "[common][standard-tests][!shouldfail]"
) {
    testOwnRoundTrip<GForgetsOnSerialization>(QUIET_PRINTER, SerializationMode::BINARY);
}

TEST_CASE(
    "A serialize() that drops a member fails the JSON round trip through the object",
    "[common][standard-tests][!shouldfail]"
) {
    testOwnRoundTrip<GForgetsOnSerialization>(QUIET_PRINTER, SerializationMode::JSON);
}

TEST_CASE(
    "A serialize() that drops a member fails the binary round trip through the helpers",
    "[common][standard-tests][!shouldfail]"
) {
    testHelperRoundTrip<GForgetsOnSerialization>(QUIET_PRINTER, SerializationMode::BINARY);
}

TEST_CASE(
    "A serialize() that drops a member fails the JSON round trip through the helpers",
    "[common][standard-tests][!shouldfail]"
) {
    testHelperRoundTrip<GForgetsOnSerialization>(QUIET_PRINTER, SerializationMode::JSON);
}

TEST_CASE(
    "A serialize() that drops a member fails checkRoundTrips",
    "[common][standard-tests][!shouldfail]"
) {
    checkRoundTrips<GForgetsOnSerialization>();
}

TEST_CASE(
    "A load_() that accepts its own object fails checkMisuse",
    "[common][standard-tests][!shouldfail]"
) {
    checkMisuse<GLoadsFromItself>();
}

TEST_CASE(
    "The faulty types pass every step that does not touch their fault",
    "[common][standard-tests]"
) {
    // A deserialization loads through load_(), so only the type whose load_() is whole round-trips
    testCopyConstruction<GForgetsOnAssignment>(QUIET_PRINTER);
    testOwnRoundTrip<GForgetsOnAssignment>(QUIET_PRINTER, SerializationMode::JSON);
    testCopyAssignment<GForgetsOnCopy>(QUIET_PRINTER);
    testCloneToTarget<GForgetsOnLoad>(QUIET_PRINTER);
    testLoad<GForgetsOnSerialization>(QUIET_PRINTER);
    checkMisuse<GForgetsOnLoad>();
}
