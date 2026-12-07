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

// The registry of a polymorphic hierarchy, through which a pointer to its root is written with the
// tag of its dynamic type and read back as an object of that type: registering, creating by tag,
// the tag of an object, the messages for an unregistered type or tag, and registering and reading
// on several threads at once. A red means that a checkpoint or a message of such a hierarchy would
// be written or read as the wrong type, or not at all.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <typeindex>
#include <typeinfo>
#include <utility>
#include <vector>

#include "weft/GArchivePolymorphic.hpp"
#include "weft/GBinaryArchive.hpp"
#include "weft/GJsonArchive.hpp"
#include "weft/GPolymorphicRegistryT.hpp"
#include "weft/GWeftError.hpp"
#include "weft/testing/GAllocationHook.hpp"

using Gem::Weft::GPolymorphicRegistryT;
using Gem::Weft::GWeftException; // the registry throws Weft's own dependency-free exception type
using Gem::Weft::Testing::allocationControl;

// ---------------------------------------------------------------------------
// Toy hierarchies.
//
// The registry is a process-global singleton keyed on the Root type, so a
// TEST_CASE that inspects counts must own a Root nobody else touches. RootT<tag_type>
// gives each test its own hierarchy via a locally-defined, unique tag type.

namespace {

template <typename tag_type>
struct RootT {
    using gemfony_common_root_t = RootT; // lets GEM_REGISTER_TYPE route here
    virtual ~RootT() = default;
    [[nodiscard]] virtual int kind() const = 0;
};

template <typename tag_type>
struct DerA : RootT<tag_type> {
    [[nodiscard]] int kind() const override {
        return 1;
    }
};

template <typename tag_type>
struct DerB : RootT<tag_type> {
    [[nodiscard]] int kind() const override {
        return 2;
    }
};

} // namespace

// ---------------------------------------------------------------------------
// Basic round trip: register, create-by-tag, tag-of-object.

TEST_CASE("GPolymorphicRegistryT: register / create / tagOf round trip", "[weft][polyregistry]") {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;
    using B = DerB<Tag>;

    CHECK(GPolymorphicRegistryT<Root>::size() == 0);

    CHECK(GPolymorphicRegistryT<Root>::template reg<A>("A"));
    CHECK(GPolymorphicRegistryT<Root>::template reg<B>("B"));
    CHECK(GPolymorphicRegistryT<Root>::size() == 2);

    CHECK(GPolymorphicRegistryT<Root>::contains("A"));
    CHECK(GPolymorphicRegistryT<Root>::contains("B"));
    CHECK_FALSE(GPolymorphicRegistryT<Root>::contains("C"));
    CHECK(GPolymorphicRegistryT<Root>::registered(std::type_index(typeid(A))));

    std::unique_ptr<Root> a = GPolymorphicRegistryT<Root>::create("A");
    std::unique_ptr<Root> b = GPolymorphicRegistryT<Root>::create("B");
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->kind() == 1);
    CHECK(b->kind() == 2);

    CHECK(GPolymorphicRegistryT<Root>::tagOf(*a) == "A");
    CHECK(GPolymorphicRegistryT<Root>::tagOf(*b) == "B");
}

// ---------------------------------------------------------------------------
// tagOf resolves the DYNAMIC type (this is how a polymorphic pointer is written).

TEST_CASE(
    "GPolymorphicRegistryT: tagOf uses the dynamic type through a base reference",
    "[weft][polyregistry]"
) {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;

    GPolymorphicRegistryT<Root>::template reg<A>("A");

    const A concrete;
    const Root &as_base = concrete; // static type Root, dynamic type A
    CHECK(GPolymorphicRegistryT<Root>::tagOf(as_base) == "A");
}

// ---------------------------------------------------------------------------
// Idempotency and collision rules.

TEST_CASE(
    "GPolymorphicRegistryT: identical (type and tag) re-registration is idempotent",
    "[weft][polyregistry]"
) {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;

    CHECK(GPolymorphicRegistryT<Root>::template reg<A>("A"));       // first: true
    CHECK_FALSE(GPolymorphicRegistryT<Root>::template reg<A>("A")); // repeat: false, no throw
    CHECK(GPolymorphicRegistryT<Root>::size() == 1);
}

TEST_CASE("GPolymorphicRegistryT: a tag bound to a different type throws", "[weft][polyregistry]") {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;
    using B = DerB<Tag>;

    GPolymorphicRegistryT<Root>::template reg<A>("shared");
    CHECK_THROWS_AS(GPolymorphicRegistryT<Root>::template reg<B>("shared"), GWeftException);
}

TEST_CASE(
    "GPolymorphicRegistryT: a type re-registered under a different tag throws",
    "[weft][polyregistry]"
) {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;

    GPolymorphicRegistryT<Root>::template reg<A>("first");
    CHECK_THROWS_AS(GPolymorphicRegistryT<Root>::template reg<A>("second"), GWeftException);
}

// ---------------------------------------------------------------------------
// Failure modes on read.

TEST_CASE("GPolymorphicRegistryT: create() on an unknown tag throws", "[weft][polyregistry]") {
    struct Tag {};
    using Root = RootT<Tag>;
    CHECK_THROWS_AS(GPolymorphicRegistryT<Root>::create("nope"), GWeftException);
}

TEST_CASE(
    "GPolymorphicRegistryT: tagOf() on an unregistered dynamic type throws",
    "[weft][polyregistry]"
) {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;
    const A concrete; // never registered
    CHECK_THROWS_AS(GPolymorphicRegistryT<Root>::tagOf(concrete), GWeftException);
}

// The message names GEM_REGISTER_ARCHIVABLE, the macro for a class that is checkpointed or sent,
// and the demangled type; guards against a message that shows a mangled name.
TEST_CASE(
    "GPolymorphicRegistryT: tagOf() names the registration macro and the readable type",
    "[weft][polyregistry]"
) {
    struct Tag {};
    using Root = RootT<Tag>;
    const DerA<Tag> concrete; // never registered
    CHECK_THROWS_WITH(
        GPolymorphicRegistryT<Root>::tagOf(concrete),
        Catch::Matchers::ContainsSubstring("GEM_REGISTER_ARCHIVABLE") &&
            Catch::Matchers::ContainsSubstring("DerA<")
    );
    CHECK_THROWS_WITH(
        GPolymorphicRegistryT<Root>::create("nope"),
        Catch::Matchers::ContainsSubstring("GEM_REGISTER_ARCHIVABLE")
    );
}

// ---------------------------------------------------------------------------
// tags() is a sorted enumeration (basis for the boot-time completeness check).

TEST_CASE(
    "GPolymorphicRegistryT: tags() returns every tag in sorted order",
    "[weft][polyregistry]"
) {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;
    using B = DerB<Tag>;

    GPolymorphicRegistryT<Root>::template reg<B>("zeta");
    GPolymorphicRegistryT<Root>::template reg<A>("alpha");

    std::vector<std::string> tags = GPolymorphicRegistryT<Root>::tags();
    REQUIRE(tags.size() == 2);
    CHECK(tags[0] == "alpha");
    CHECK(tags[1] == "zeta");
}

// ---------------------------------------------------------------------------
// Distinct Roots have independent registries.

TEST_CASE(
    "GPolymorphicRegistryT: registries are isolated per hierarchy root",
    "[weft][polyregistry]"
) {
    struct TagX {};
    struct TagY {};
    using RootX = RootT<TagX>;
    using RootY = RootT<TagY>;

    GPolymorphicRegistryT<RootX>::template reg<DerA<TagX>>("A");

    // RootY's registry is untouched by RootX's registration.
    CHECK(GPolymorphicRegistryT<RootX>::size() == 1);
    CHECK(GPolymorphicRegistryT<RootY>::size() == 0);
    CHECK(GPolymorphicRegistryT<RootX>::contains("A"));
    CHECK_FALSE(GPolymorphicRegistryT<RootY>::contains("A"));
}

// ---------------------------------------------------------------------------
// Explicit-factory overload: the seam for a private-constructor type, whose
// ctor the registration site cannot reach directly.

namespace {

struct PrivRoot {
    using gemfony_common_root_t = PrivRoot;
    virtual ~PrivRoot() = default;
    [[nodiscard]] virtual int kind() const = 0;
};

class GPrivDer : public PrivRoot {
public:
    [[nodiscard]] int kind() const override {
        return 42;
    }
    // A public maker that reaches the private ctor from inside the class.
    static std::unique_ptr<PrivRoot> make() {
        // The test needs GPrivDer's constructor private, so make_unique cannot reach it.
        // NOLINTNEXTLINE(modernize-make-unique)
        return std::unique_ptr<PrivRoot>(new GPrivDer());
    }

private:
    GPrivDer() = default;
};

} // namespace

TEST_CASE(
    "GPolymorphicRegistryT: explicit-factory overload constructs a private-ctor type",
    "[weft][polyregistry]"
) {
    static_assert(
        not std::is_default_constructible_v<GPrivDer>,
        "PrivDer's default ctor must be inaccessible for this test to exercise the seam"
    );

    GPolymorphicRegistryT<PrivRoot>::reg(
        "PrivDer",
        std::type_index(typeid(GPrivDer)),
        +[] -> std::unique_ptr<PrivRoot> { return GPrivDer::make(); }
    );

    std::unique_ptr<PrivRoot> p = GPolymorphicRegistryT<PrivRoot>::create("PrivDer");
    REQUIRE(p);
    CHECK(p->kind() == 42);
    CHECK(GPolymorphicRegistryT<PrivRoot>::tagOf(*p) == "PrivDer");
}

// ---------------------------------------------------------------------------
// The GEM_REGISTER_TYPE macro registers at static-init time, routing to the
// hierarchy deduced from the type (gemfony_common_root_t) and keying on the
// stringized type name.

namespace {

struct MacroRoot {
    using gemfony_common_root_t = MacroRoot;
    virtual ~MacroRoot() = default;
    [[nodiscard]] virtual int kind() const = 0;
};

struct MacroA : MacroRoot {
    [[nodiscard]] int kind() const override {
        return 1;
    }
};

struct MacroB : MacroRoot {
    [[nodiscard]] int kind() const override {
        return 2;
    }
};

} // namespace

GEM_REGISTER_TYPE(MacroA)
GEM_REGISTER_TYPE(MacroB)

TEST_CASE(
    "GPolymorphicRegistryT: GEM_REGISTER_TYPE populated the registry at startup",
    "[weft][polyregistry]"
) {
    CHECK(GPolymorphicRegistryT<MacroRoot>::contains("MacroA"));
    CHECK(GPolymorphicRegistryT<MacroRoot>::contains("MacroB"));

    std::unique_ptr<MacroRoot> a = GPolymorphicRegistryT<MacroRoot>::create("MacroA");
    REQUIRE(a);
    CHECK(a->kind() == 1);
    CHECK(GPolymorphicRegistryT<MacroRoot>::tagOf(*a) == "MacroA");
}

// ---------------------------------------------------------------------------
// A polymorphic pointer is written and read without copying its tag: the registry hands the tag
// out as a view and both maps look a tag up as a view. Guards against a copy of the tag on writing
// (out of the registry, as the key of the dispatch look-up) and on reading (the tag read from the
// archive, the keys of create() and of the dispatch look-up). Tags are class
// names, mostly longer than a short string holds without the heap, as the tags below are. The
// allocations are counted by replacing the global allocation functions in this executable.

namespace {

struct ArchivedShapeRoot {
    using gemfony_common_root_t = ArchivedShapeRoot;
    virtual ~ArchivedShapeRoot() = default;
    [[nodiscard]] virtual int kind() const = 0;
    [[nodiscard]] virtual int size() const = 0;
};

struct ArchivedCircleWithALongTag : ArchivedShapeRoot {
    int radius = 0;
    [[nodiscard]] int kind() const override {
        return 1;
    }
    [[nodiscard]] int size() const override {
        return radius;
    }
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &Gem::Weft::makeNvp("radius", radius);
    }
};

struct ArchivedSquareWithALongTag : ArchivedShapeRoot {
    int side = 0;
    [[nodiscard]] int kind() const override {
        return 2;
    }
    [[nodiscard]] int size() const override {
        return side;
    }
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &Gem::Weft::makeNvp("side", side);
    }
};

using shapes_t = std::vector<std::unique_ptr<ArchivedShapeRoot>>;

/**
 * @brief @p n shapes, circles and squares by turns, of growing size @param n The number of shapes
 * @return The shapes
 */
shapes_t someShapes(std::size_t n) {
    shapes_t shapes;
    for(std::size_t i = 0; i < n; ++i) {
        if(i % 2 == 0) {
            auto c = std::make_unique<ArchivedCircleWithALongTag>();
            c->radius = static_cast<int>(i);
            shapes.push_back(std::move(c));
        }
        else {
            auto s = std::make_unique<ArchivedSquareWithALongTag>();
            s->side = static_cast<int>(i);
            shapes.push_back(std::move(s));
        }
    }
    return shapes;
}

/**
 * @brief Whether two lists of shapes hold the same shapes @param a, b The lists @return Whether
 * they are equal
 */
bool sameShapes(const shapes_t &a, const shapes_t &b) {
    if(a.size() != b.size()) {
        return false;
    }
    for(std::size_t i = 0; i < a.size(); ++i) {
        if(!a[i] || !b[i] || typeid(*a[i]) != typeid(*b[i]) || a[i]->size() != b[i]->size()) {
            return false;
        }
    }
    return true;
}

/// The allocations made while saving and while loading a list of shapes
struct ShapeAllocations {
    std::size_t save = 0; ///< While saving
    std::size_t load = 0; ///< While loading
};

/**
 * @brief The allocations made while saving and loading @p n polymorphic pointers through the
 * archive pair @p oarchive_type / @p iarchive_type; checks that the round trip gives the same
 * shapes @param n The number of pointers @return The allocations
 */
template <typename oarchive_type, typename iarchive_type>
ShapeAllocations allocationsForShapes(std::size_t n) {
    const shapes_t written = someShapes(n);
    ShapeAllocations made;

    oarchive_type oa;
    std::size_t before = allocationControl().counted;
    allocationControl().counting = true;
    oa & written;
    allocationControl().counting = false;
    made.save = allocationControl().counted - before;

    const std::string text = oa.str();
    iarchive_type ia(text);
    shapes_t read;
    before = allocationControl().counted;
    allocationControl().counting = true;
    ia & read;
    allocationControl().counting = false;
    made.load = allocationControl().counted - before;

    REQUIRE(sameShapes(read, written));
    return made;
}

} // namespace

GEM_REGISTER_ARCHIVABLE(ArchivedCircleWithALongTag)
GEM_REGISTER_ARCHIVABLE(ArchivedSquareWithALongTag)

TEST_CASE(
    "GArchivePolymorphic: a polymorphic pointer is written and read without copying its tag",
    "[weft][polyregistry][archive]"
) {
    using Gem::Weft::GBinaryIArchive;
    using Gem::Weft::GBinaryOArchive;
    using Gem::Weft::GJsonIArchive;
    using Gem::Weft::GJsonOArchive;

    // The tags need the heap in a std::string, so a copy of one would be counted
    REQUIRE(std::string("ArchivedCircleWithALongTag").size() > std::string().capacity());

    // A thousand more pointers. Binary: saving costs only the growth of the output buffer (it
    // doubles, so a few allocations); loading costs the object and the tag read from the archive
    // (2 per pointer), plus the growth of the vector that receives them
    const auto bin1000 = allocationsForShapes<GBinaryOArchive, GBinaryIArchive>(1000);
    const auto bin2000 = allocationsForShapes<GBinaryOArchive, GBinaryIArchive>(2000);
    CHECK(bin2000.save - bin1000.save <= 16);
    CHECK(bin2000.load - bin1000.load <= 2 * 1000 + 16);

    // JSON builds a tree with allocations of its own per value, so only its round trip is checked
    static_cast<void>(allocationsForShapes<GJsonOArchive, GJsonIArchive>(10));
}

// ---------------------------------------------------------------------------
// The registries are written while they are read: a loadable module registers its types on the
// thread that loads it, while other threads serialize. Several threads register here while
// others round-trip pointers and run the completeness check. Under ThreadSanitizer a missing lock
// is reported; in every build no registration may be lost.

namespace {

struct ConcurrentRoot {
    using gemfony_common_root_t = ConcurrentRoot;
    virtual ~ConcurrentRoot() = default;
    [[nodiscard]] virtual int kind() const = 0;
};

/// A second hierarchy, whose dispatch table is first touched while other threads read
struct ConcurrentLateRoot {
    using gemfony_common_root_t = ConcurrentLateRoot;
    virtual ~ConcurrentLateRoot() = default;
};

struct ConcurrentLateLeaf : ConcurrentLateRoot {
    int value = 0; ///< The one member
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &Gem::Weft::makeNvp("value", value);
    }
};

template <int KIND>
struct ConcurrentLeaf : ConcurrentRoot {
    int value = KIND; ///< The one member, set to the leaf's kind
    [[nodiscard]] int kind() const override {
        return value;
    }
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &Gem::Weft::makeNvp("value", value);
    }
};

/// The number of threads that register leaves, and of leaves each of them registers
constexpr int N_WRITERS = 4;
constexpr int LEAVES_PER_WRITER = 8;

/// The tag of the leaf of kind @p kind @param kind The kind @return The tag
std::string leafTag(int kind) {
    return "leaf-" + std::to_string(kind);
}

/**
 * @brief Registers the leaves of the kinds FIRST + OFFSETS, for identity and archive dispatch
 * @tparam FIRST The first kind @tparam OFFSETS The offsets of the kinds from FIRST
 */
template <int FIRST, int... OFFSETS>
void registerLeaves(std::integer_sequence<int, OFFSETS...> /*offsets*/) {
    (Gem::Weft::registerArchivable<ConcurrentLeaf<FIRST + OFFSETS>>(leafTag(FIRST + OFFSETS)), ...);
}

/// Registers the leaves of writer @p WRITER (kinds 1 + WRITER * LEAVES_PER_WRITER on)
template <int WRITER>
void registerWriterLeaves() {
    registerLeaves<1 + WRITER * LEAVES_PER_WRITER>(
        std::make_integer_sequence<int, LEAVES_PER_WRITER>{}
    );
}

/// Writes @p written to a binary archive, reads it back @param written The pointer @return The copy
std::shared_ptr<ConcurrentRoot> binaryRoundTrip(const std::shared_ptr<ConcurrentRoot> &written) {
    Gem::Weft::GBinaryOArchive oa;
    oa & written;
    const std::string bytes = oa.str();
    std::shared_ptr<ConcurrentRoot> loaded;
    Gem::Weft::GBinaryIArchive ia(bytes);
    ia & loaded;
    return loaded;
}

} // namespace

TEST_CASE(
    "GPolymorphicRegistryT: types register on several threads while others serialize",
    "[weft][polyregistry][concurrency]"
) {
    using Registry = GPolymorphicRegistryT<ConcurrentRoot>;
    Gem::Weft::registerArchivable<ConcurrentLeaf<0>>(leafTag(0));

    std::atomic<int> writers_running{N_WRITERS};
    std::atomic<bool> reader_failed{false};
    const auto read = [&] {
        // At least a few rounds, and on until every writer has ended
        for(int round = 0; round < 20 || writers_running.load() > 0; ++round) {
            const auto loaded = binaryRoundTrip(std::make_shared<ConcurrentLeaf<0>>());
            if(!loaded || loaded->kind() != 0 || Registry::tagOf(*loaded) != leafTag(0) ||
               !Registry::contains(leafTag(0)) || Registry::tags().empty()) {
                reader_failed = true;
            }
            static_cast<void>(Gem::Weft::archiveRegistrationGaps());
        }
    };
    const auto write = [&](auto register_leaves) {
        register_leaves();
        --writers_running;
    };

    std::vector<std::thread> threads;
    threads.emplace_back(read);
    threads.emplace_back(read);
    threads.emplace_back(write, [] { registerWriterLeaves<0>(); });
    threads.emplace_back(write, [] { registerWriterLeaves<1>(); });
    threads.emplace_back(write, [] {
        registerWriterLeaves<2>();
        Gem::Weft::registerArchivable<ConcurrentLateLeaf>("late-leaf");
    });
    threads.emplace_back(write, [] { registerWriterLeaves<3>(); });
    for(auto &t : threads) {
        t.join();
    }

    CHECK_FALSE(reader_failed.load());
    CHECK(Registry::size() == 1 + N_WRITERS * LEAVES_PER_WRITER);
    for(int kind = 0; kind <= N_WRITERS * LEAVES_PER_WRITER; ++kind) {
        INFO("kind " << kind);
        REQUIRE(Gem::Weft::GArchivePointerDispatchT<ConcurrentRoot>::contains(leafTag(kind)));
        const auto made = Registry::create(leafTag(kind));
        REQUIRE(made);
        CHECK(made->kind() == kind);
    }
    std::vector<std::string> gaps;
    Gem::Weft::GArchivePointerDispatchT<ConcurrentRoot>::collectGaps(gaps);
    Gem::Weft::GArchivePointerDispatchT<ConcurrentLateRoot>::collectGaps(gaps);
    CHECK(gaps.empty());
    CHECK(GPolymorphicRegistryT<ConcurrentLateRoot>::contains("late-leaf"));
}
