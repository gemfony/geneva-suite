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

// Step-3b integration test: a GArchive (de)serializes a smart pointer to a
// hierarchy root and reconstructs the exact DYNAMIC type on load, through the
// registry-thunk dispatch. Exercises both codecs, both smart-pointer flavours,
// the null pointer, containers of polymorphic pointers, and the parent slice of
// a reconstructed derived.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include "common/GCommonInterfaceT.hpp"
#include "common/GMemberReflectionT.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "weft/GArchivePolymorphic.hpp"

using namespace Gem::Common;
using Gem::Weft::GBinaryIArchive;
using Gem::Weft::GBinaryOArchive;
using Gem::Weft::GJsonIArchive;
using Gem::Weft::GJsonOArchive;

namespace {

// A small polymorphic hierarchy rooted at GPolyBase.
class GPolyBase : public GReflectiveInterfaceT<GPolyBase, GCommonInterfaceT<GPolyBase>> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(makeMember("base_id_", self.base_id));
    }

public:
    static constexpr std::string_view class_name = "PolyBase";
    GPolyBase() = default;

    int base_id = 0;
    [[nodiscard]] virtual int kind() const {
        return 0;
    }

protected:
};

class GPolyA : public GReflectiveInterfaceT<GPolyA, GPolyBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(makeMember("a_val_", self.a_val));
    }

public:
    static constexpr std::string_view class_name = "PolyA";
    GPolyA() = default;

    double a_val = 0.0;
    [[nodiscard]] int kind() const override {
        return 1;
    }

protected:
};

class GPolyB : public GReflectiveInterfaceT<GPolyB, GPolyBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(makeMember("b_str_", self.b_str));
    }

public:
    static constexpr std::string_view class_name = "PolyB";
    GPolyB() = default;

    std::string b_str;
    [[nodiscard]] int kind() const override {
        return 2;
    }

protected:
};

// A derived type whose default constructor is PRIVATE (only de-serialization needs it), befriending
// GReflectiveInterfaceAccess exactly as a real mixin-managed geneva class does. This exercises the
// private-ctor factory path in registerArchivable: the registry factory cannot std::make_unique it,
// so it must reconstruct through GReflectiveInterfaceAccess::construct (regression for that seam).
class GPolyC : public GReflectiveInterfaceT<GPolyC, GPolyBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(makeMember("c_val_", self.c_val));
    }

public:
    static constexpr std::string_view class_name = "PolyC";
    explicit GPolyC(int c)
      : c_val(c) { /* public value ctor */
    }

    int c_val = 0;
    [[nodiscard]] int kind() const override {
        return 3;
    }

protected:
private:
    GPolyC() =
        default; ///< Private: only reachable through the befriended access shim (de-serialization).
};

// A type registered IDENTITY-ONLY (GEM_REGISTER_TYPE) rather than archivable: it lands in the
// GPolymorphicRegistryT but has no dispatch thunk, so the boot-time completeness self-check must
// flag it. This is the exact mistake (identity-only where GEM_REGISTER_ARCHIVABLE was needed) the
// check exists to catch at startup instead of at the first deserialization.
class GPolyIdentityOnly : public GReflectiveInterfaceT<GPolyIdentityOnly, GPolyBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(makeMember("io_val_", self.io_val));
    }

public:
    static constexpr std::string_view class_name = "GPolyIdentityOnly";
    GPolyIdentityOnly() = default;

    int io_val = 0;
    [[nodiscard]] int kind() const override {
        return 4;
    }

protected:
};

} // namespace

GEM_REGISTER_ARCHIVABLE(GPolyBase)
GEM_REGISTER_ARCHIVABLE(GPolyA)
GEM_REGISTER_ARCHIVABLE(GPolyB)
GEM_REGISTER_ARCHIVABLE(GPolyC)
GEM_REGISTER_TYPE(GPolyIdentityOnly) // identity only -- deliberately NOT archive-dispatchable

namespace {

template <typename oarchive_type, typename iarchive_type, typename smart_ptr_type>
smart_ptr_type ptrRoundtrip(const smart_ptr_type &in) {
    oarchive_type oa;
    oa & in;
    std::string const encoded = oa.str();

    iarchive_type ia(encoded);
    smart_ptr_type out;
    ia & out;
    return out;
}

} // namespace

// ---------------------------------------------------------------------------
// constructs<T>() is evaluated at compile time only: the access shim reaches a public default
// constructor and a private one it is a friend of, and no other.
static_assert(Gem::Common::GReflectiveInterfaceAccess::constructs<GPolyA>());
static_assert(Gem::Common::GReflectiveInterfaceAccess::constructs<GPolyC>());
static_assert(not Gem::Common::GReflectiveInterfaceAccess::constructs<std::tuple<int &>>());

// ---------------------------------------------------------------------------

TEST_CASE(
    "GArchive polymorphic: a shared_ptr reconstructs the dynamic type",
    "[common][archive][poly]"
) {
    auto const a = std::make_shared<GPolyA>();
    a->base_id = 7; // in the PolyBase slice (travels via gemfonyParent)
    a->a_val = 3.5;
    std::shared_ptr<GPolyBase> const p = a;

    SECTION("binary") {
        std::shared_ptr<GPolyBase> q = ptrRoundtrip<GBinaryOArchive, GBinaryIArchive>(p);
        REQUIRE(q);
        CHECK(q->kind() == 1); // dynamic type is PolyA
        CHECK(q->base_id == 7);
        auto qa = std::dynamic_pointer_cast<GPolyA>(q);
        REQUIRE(qa);
        CHECK(qa->a_val == 3.5);
    }
    SECTION("json") {
        std::shared_ptr<GPolyBase> q = ptrRoundtrip<GJsonOArchive, GJsonIArchive>(p);
        REQUIRE(q);
        CHECK(q->kind() == 1);
        CHECK(q->base_id == 7);
        auto qa = std::dynamic_pointer_cast<GPolyA>(q);
        REQUIRE(qa);
        CHECK(qa->a_val == 3.5);
    }
}

TEST_CASE(
    "GArchive polymorphic: a unique_ptr reconstructs the dynamic type",
    "[common][archive][poly]"
) {
    auto b = std::make_unique<GPolyB>();
    b->base_id = 4;
    b->b_str = "hello";
    std::unique_ptr<GPolyBase> const p = std::move(b);

    SECTION("binary") {
        std::unique_ptr<GPolyBase> q = ptrRoundtrip<GBinaryOArchive, GBinaryIArchive>(p);
        REQUIRE(q);
        CHECK(q->kind() == 2);
        CHECK(q->base_id == 4);
        CHECK(dynamic_cast<GPolyB *>(q.get())->b_str == "hello");
    }
    SECTION("json") {
        std::unique_ptr<GPolyBase> q = ptrRoundtrip<GJsonOArchive, GJsonIArchive>(p);
        REQUIRE(q);
        CHECK(q->kind() == 2);
        CHECK(dynamic_cast<GPolyB *>(q.get())->b_str == "hello");
    }
}

TEST_CASE("GArchive polymorphic: a null pointer round-trips as null", "[common][archive][poly]") {
    std::shared_ptr<GPolyBase> const p; // null

    CHECK_FALSE(ptrRoundtrip<GBinaryOArchive, GBinaryIArchive>(p));
    CHECK_FALSE(ptrRoundtrip<GJsonOArchive, GJsonIArchive>(p));
}

TEST_CASE(
    "GArchive polymorphic: a container of mixed dynamic types round-trips",
    "[common][archive][poly]"
) {
    std::vector<std::shared_ptr<GPolyBase>> v;
    auto const a = std::make_shared<GPolyA>();
    a->a_val = 1.25;
    auto const b = std::make_shared<GPolyB>();
    b->b_str = "x";
    v.push_back(a);
    v.push_back(b);
    v.push_back(nullptr);
    v.push_back(std::make_shared<GPolyBase>());

    auto const check = [](const std::vector<std::shared_ptr<GPolyBase>> &w) {
        REQUIRE(w.size() == 4);
        CHECK(w[0]->kind() == 1);
        CHECK(std::dynamic_pointer_cast<GPolyA>(w[0])->a_val == 1.25);
        CHECK(w[1]->kind() == 2);
        CHECK(std::dynamic_pointer_cast<GPolyB>(w[1])->b_str == "x");
        CHECK_FALSE(w[2]); // null preserved
        REQUIRE(w[3]);
        CHECK(w[3]->kind() == 0); // exactly PolyBase
    };

    check(ptrRoundtrip<GBinaryOArchive, GBinaryIArchive>(v));
    check(ptrRoundtrip<GJsonOArchive, GJsonIArchive>(v));
}

TEST_CASE(
    "GArchive polymorphic: a private-default-ctor type reconstructs through the friend shim",
    "[common][archive][poly]"
) {
    // GPolyC has NO public default constructor; the registry factory reconstructs it via
    // GReflectiveInterfaceAccess::construct. A round-trip proves the dynamic type is rebuilt.
    auto const c = std::make_shared<GPolyC>(42);
    c->base_id = 5;
    std::shared_ptr<GPolyBase> const p = c;

    SECTION("binary") {
        std::shared_ptr<GPolyBase> q = ptrRoundtrip<GBinaryOArchive, GBinaryIArchive>(p);
        REQUIRE(q);
        CHECK(q->kind() == 3); // dynamic type is PolyC, rebuilt through the private ctor
        CHECK(q->base_id == 5);
        auto qc = std::dynamic_pointer_cast<GPolyC>(q);
        REQUIRE(qc);
        CHECK(qc->c_val == 42);
    }
    SECTION("json") {
        std::shared_ptr<GPolyBase> q = ptrRoundtrip<GJsonOArchive, GJsonIArchive>(p);
        REQUIRE(q);
        CHECK(q->kind() == 3);
        CHECK(q->base_id == 5);
        auto qc = std::dynamic_pointer_cast<GPolyC>(q);
        REQUIRE(qc);
        CHECK(qc->c_val == 42);
    }
}

TEST_CASE("GArchive polymorphic: JSON output records the dynamic tag", "[common][archive][poly]") {
    auto const a = std::make_shared<GPolyA>();
    a->a_val = 9.0;
    std::shared_ptr<GPolyBase> const p = a;

    GJsonOArchive oa;
    oa & p;
    std::string const text = oa.str();
    CHECK(text.contains("\"tag\":\"GPolyA\""));
    CHECK(text.contains("\"present\":true"));
}

TEST_CASE(
    "GArchive polymorphic: the completeness self-check flags an identity-only registration",
    "[common][archive][poly]"
) {
    // The archivable GPolyBase/GPolyA/GPolyB/GPolyC are fully dispatchable; GPolyIdentityOnly was
    // registered identity-only (GEM_REGISTER_TYPE), so it must surface as a gap.
    const auto gaps = Gem::Weft::archiveRegistrationGaps();

    // At least one hierarchy (GPolyBase) has archivable types, so a checker is registered.
    CHECK(Gem::Weft::archiveRegisteredHierarchyCount() >= 1);

    // The identity-only type is reported ...
    const bool flags_identity_only = std::ranges::any_of(gaps, [](const std::string &g) {
        return g.contains("GPolyIdentityOnly");
    });
    CHECK(flags_identity_only);

    // ... and the fully-archivable types are NOT.
    for(const char *ok : {"\"PolyA\"", "\"PolyB\"", "\"PolyC\""}) {
        const bool flagged =
            std::ranges::any_of(gaps, [&](const std::string &g) { return g.contains(ok); });
        CHECK_FALSE(flagged);
    }

    // The hard assertion form throws while the gap stands.
    CHECK_THROWS(Gem::Weft::verifyArchiveRegistrations());
}

TEST_CASE(
    "GArchive polymorphic: a tag of another type than the pointer holds is refused",
    "[common][archive][poly]"
) {
    // The object built from the archive's tag is checked against the pointer's type. Guards against
    // undefined behaviour from an archive that names a sibling type (a checkpoint of another
    // program, a damaged file), where an error is due.
    auto const b = std::make_shared<GPolyB>();
    b->b_str = "not a PolyA";
    const std::shared_ptr<GPolyBase> p = b;

    SECTION("binary") {
        GBinaryOArchive oa;
        oa & p;
        const std::string encoded = oa.str();
        GBinaryIArchive ia(encoded);
        std::shared_ptr<GPolyA> q;
        CHECK_THROWS_AS(ia & q, Gem::Weft::GWeftException);
        CHECK_FALSE(q);
    }
    SECTION("json") {
        GJsonOArchive oa;
        oa & p;
        const std::string encoded = oa.str();
        GJsonIArchive ia(encoded);
        std::unique_ptr<GPolyA> q;
        CHECK_THROWS_AS(ia & q, Gem::Weft::GWeftException);
        CHECK_FALSE(q);
    }
}
