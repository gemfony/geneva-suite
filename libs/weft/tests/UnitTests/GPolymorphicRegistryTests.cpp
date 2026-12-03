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
#include "weft/GPolymorphicRegistry.hpp"
#include "weft/GWeftError.hpp"

using Gem::Weft::GPolymorphicRegistry;
using Gem::Weft::weft_exception; // the registry throws Weft's own dependency-free exception type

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

TEST_CASE("GPolymorphicRegistry: register / create / tagOf round trip", "[common][polyregistry]") {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;
    using B = DerB<Tag>;

    CHECK(GPolymorphicRegistry<Root>::size() == 0);

    CHECK(GPolymorphicRegistry<Root>::template reg<A>("A"));
    CHECK(GPolymorphicRegistry<Root>::template reg<B>("B"));
    CHECK(GPolymorphicRegistry<Root>::size() == 2);

    CHECK(GPolymorphicRegistry<Root>::contains("A"));
    CHECK(GPolymorphicRegistry<Root>::contains("B"));
    CHECK_FALSE(GPolymorphicRegistry<Root>::contains("C"));
    CHECK(GPolymorphicRegistry<Root>::registered(std::type_index(typeid(A))));

    std::unique_ptr<Root> a = GPolymorphicRegistry<Root>::create("A");
    std::unique_ptr<Root> b = GPolymorphicRegistry<Root>::create("B");
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->kind() == 1);
    CHECK(b->kind() == 2);

    CHECK(GPolymorphicRegistry<Root>::tagOf(*a) == "A");
    CHECK(GPolymorphicRegistry<Root>::tagOf(*b) == "B");
}

// ---------------------------------------------------------------------------
// tagOf resolves the DYNAMIC type (this is how a polymorphic pointer is written).

TEST_CASE(
    "GPolymorphicRegistry: tagOf uses the dynamic type through a base reference",
    "[common][polyregistry]"
) {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;

    GPolymorphicRegistry<Root>::template reg<A>("A");

    A concrete;
    Root &asBase = concrete; // static type Root, dynamic type A
    CHECK(GPolymorphicRegistry<Root>::tagOf(asBase) == "A");
}

// ---------------------------------------------------------------------------
// Idempotency and collision rules.

TEST_CASE(
    "GPolymorphicRegistry: identical (type and tag) re-registration is idempotent",
    "[common][polyregistry]"
) {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;

    CHECK(GPolymorphicRegistry<Root>::template reg<A>("A"));       // first: true
    CHECK_FALSE(GPolymorphicRegistry<Root>::template reg<A>("A")); // repeat: false, no throw
    CHECK(GPolymorphicRegistry<Root>::size() == 1);
}

TEST_CASE(
    "GPolymorphicRegistry: a tag bound to a different type throws",
    "[common][polyregistry]"
) {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;
    using B = DerB<Tag>;

    GPolymorphicRegistry<Root>::template reg<A>("shared");
    CHECK_THROWS_AS(GPolymorphicRegistry<Root>::template reg<B>("shared"), weft_exception);
}

TEST_CASE(
    "GPolymorphicRegistry: a type re-registered under a different tag throws",
    "[common][polyregistry]"
) {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;

    GPolymorphicRegistry<Root>::template reg<A>("first");
    CHECK_THROWS_AS(GPolymorphicRegistry<Root>::template reg<A>("second"), weft_exception);
}

// ---------------------------------------------------------------------------
// Failure modes on read.

TEST_CASE("GPolymorphicRegistry: create() on an unknown tag throws", "[common][polyregistry]") {
    struct Tag {};
    using Root = RootT<Tag>;
    CHECK_THROWS_AS(GPolymorphicRegistry<Root>::create("nope"), weft_exception);
}

TEST_CASE(
    "GPolymorphicRegistry: tagOf() on an unregistered dynamic type throws",
    "[common][polyregistry]"
) {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;
    A concrete; // never registered
    CHECK_THROWS_AS(GPolymorphicRegistry<Root>::tagOf(concrete), weft_exception);
}

// The message named the identity-only macro and the mangled type ("1P"): it names the macro a
// user writes for a class that is checkpointed or sent, and the type as it is written in C++.
TEST_CASE(
    "GPolymorphicRegistry: tagOf() names the registration macro and the readable type",
    "[common][polyregistry]"
) {
    struct Tag {};
    using Root = RootT<Tag>;
    DerA<Tag> concrete; // never registered
    CHECK_THROWS_WITH(
        GPolymorphicRegistry<Root>::tagOf(concrete),
        Catch::Matchers::ContainsSubstring("GEM_REGISTER_ARCHIVABLE") &&
            Catch::Matchers::ContainsSubstring("DerA<")
    );
    CHECK_THROWS_WITH(
        GPolymorphicRegistry<Root>::create("nope"),
        Catch::Matchers::ContainsSubstring("GEM_REGISTER_ARCHIVABLE")
    );
}

// ---------------------------------------------------------------------------
// tags() is a sorted enumeration (basis for the boot-time completeness check).

TEST_CASE(
    "GPolymorphicRegistry: tags() returns every tag in sorted order",
    "[common][polyregistry]"
) {
    struct Tag {};
    using Root = RootT<Tag>;
    using A = DerA<Tag>;
    using B = DerB<Tag>;

    GPolymorphicRegistry<Root>::template reg<B>("zeta");
    GPolymorphicRegistry<Root>::template reg<A>("alpha");

    std::vector<std::string> tags = GPolymorphicRegistry<Root>::tags();
    REQUIRE(tags.size() == 2);
    CHECK(tags[0] == "alpha");
    CHECK(tags[1] == "zeta");
}

// ---------------------------------------------------------------------------
// Distinct Roots have independent registries.

TEST_CASE(
    "GPolymorphicRegistry: registries are isolated per hierarchy root",
    "[common][polyregistry]"
) {
    struct TagX {};
    struct TagY {};
    using RootX = RootT<TagX>;
    using RootY = RootT<TagY>;

    GPolymorphicRegistry<RootX>::template reg<DerA<TagX>>("A");

    // RootY's registry is untouched by RootX's registration.
    CHECK(GPolymorphicRegistry<RootX>::size() == 1);
    CHECK(GPolymorphicRegistry<RootY>::size() == 0);
    CHECK(GPolymorphicRegistry<RootX>::contains("A"));
    CHECK_FALSE(GPolymorphicRegistry<RootY>::contains("A"));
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

class PrivDer : public PrivRoot {
public:
    [[nodiscard]] int kind() const override {
        return 42;
    }
    // A public maker that reaches the private ctor from inside the class.
    static std::unique_ptr<PrivRoot> make() {
        // The test needs PrivDer's constructor private, so make_unique cannot reach it.
        // NOLINTNEXTLINE(modernize-make-unique)
        return std::unique_ptr<PrivRoot>(new PrivDer());
    }

private:
    PrivDer() = default;
};

} // namespace

TEST_CASE(
    "GPolymorphicRegistry: explicit-factory overload constructs a private-ctor type",
    "[common][polyregistry]"
) {
    static_assert(
        not std::is_default_constructible_v<PrivDer>,
        "PrivDer's default ctor must be inaccessible for this test to exercise the seam"
    );

    GPolymorphicRegistry<PrivRoot>::reg(
        "PrivDer",
        std::type_index(typeid(PrivDer)),
        +[]() -> std::unique_ptr<PrivRoot> { return PrivDer::make(); }
    );

    std::unique_ptr<PrivRoot> p = GPolymorphicRegistry<PrivRoot>::create("PrivDer");
    REQUIRE(p);
    CHECK(p->kind() == 42);
    CHECK(GPolymorphicRegistry<PrivRoot>::tagOf(*p) == "PrivDer");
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
    "GPolymorphicRegistry: GEM_REGISTER_TYPE populated the registry at startup",
    "[common][polyregistry]"
) {
    CHECK(GPolymorphicRegistry<MacroRoot>::contains("MacroA"));
    CHECK(GPolymorphicRegistry<MacroRoot>::contains("MacroB"));

    std::unique_ptr<MacroRoot> a = GPolymorphicRegistry<MacroRoot>::create("MacroA");
    REQUIRE(a);
    CHECK(a->kind() == 1);
    CHECK(GPolymorphicRegistry<MacroRoot>::tagOf(*a) == "MacroA");
}

// ---------------------------------------------------------------------------
// A polymorphic pointer is written and read without copying its tag: the registry hands the tag
// out as a view and both maps look a tag up as a view. Guards against a copy of the tag on writing
// (out of the registry, as the key of the dispatch look-up) and on reading (the tag read from the
// archive, the keys of create() and of the dispatch look-up). Tags are class
// names, mostly longer than a short string holds without the heap, as the tags below are. The
// allocations are counted by replacing the global allocation functions in this executable.

namespace {
/// The allocations of this thread so far (counted while countingAllocations() is true)
std::size_t &allocationsCounted() {
    thread_local std::size_t n = 0;
    return n;
}
/// Whether this thread counts its allocations
bool &countingAllocations() {
    thread_local bool on = false;
    return on;
}
} // namespace

// Kept out of line (gnu::noinline), as in the thread-pool tests: inlined, gcc pairs the malloc of
// operator new with operator delete and warns of a mismatched pair.
[[gnu::noinline]] void *operator new(std::size_t size) {
    if(countingAllocations()) {
        ++allocationsCounted();
    }
    // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
    if(void *p = std::malloc(size == 0 ? 1 : size)) {
        return p;
    }
    throw std::bad_alloc();
}
[[gnu::noinline]] void operator delete(void *p) noexcept {
    std::free(p); // NOLINT(cppcoreguidelines-no-malloc)
}
[[gnu::noinline]] void operator delete(void *p, [[maybe_unused]] std::size_t size) noexcept {
    std::free(p); // NOLINT(cppcoreguidelines-no-malloc)
}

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
        ar &Gem::Weft::make_nvp("radius", radius);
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
        ar &Gem::Weft::make_nvp("side", side);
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
    std::size_t before = allocationsCounted();
    countingAllocations() = true;
    oa & written;
    countingAllocations() = false;
    made.save = allocationsCounted() - before;

    const std::string text = oa.str();
    iarchive_type ia(text);
    shapes_t read;
    before = allocationsCounted();
    countingAllocations() = true;
    ia & read;
    countingAllocations() = false;
    made.load = allocationsCounted() - before;

    REQUIRE(sameShapes(read, written));
    return made;
}

} // namespace

GEM_REGISTER_ARCHIVABLE(ArchivedCircleWithALongTag)
GEM_REGISTER_ARCHIVABLE(ArchivedSquareWithALongTag)

TEST_CASE(
    "GArchivePolymorphic: a polymorphic pointer is written and read without copying its tag",
    "[common][polyregistry][archive]"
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
        ar &Gem::Weft::make_nvp("value", value);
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
        ar &Gem::Weft::make_nvp("value", value);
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
    (Gem::Weft::register_archivable<ConcurrentLeaf<FIRST + OFFSETS>>(leafTag(FIRST + OFFSETS)),
     ...);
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
    "GPolymorphicRegistry: types register on several threads while others serialize",
    "[weft][polyregistry][concurrency]"
) {
    using Registry = GPolymorphicRegistry<ConcurrentRoot>;
    Gem::Weft::register_archivable<ConcurrentLeaf<0>>(leafTag(0));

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
        Gem::Weft::register_archivable<ConcurrentLateLeaf>("late-leaf");
    });
    threads.emplace_back(write, [] { registerWriterLeaves<3>(); });
    for(auto &t : threads) {
        t.join();
    }

    CHECK_FALSE(reader_failed.load());
    CHECK(Registry::size() == 1 + N_WRITERS * LEAVES_PER_WRITER);
    for(int kind = 0; kind <= N_WRITERS * LEAVES_PER_WRITER; ++kind) {
        INFO("kind " << kind);
        REQUIRE(Gem::Weft::GArchivePointerDispatch<ConcurrentRoot>::contains(leafTag(kind)));
        const auto made = Registry::create(leafTag(kind));
        REQUIRE(made);
        CHECK(made->kind() == kind);
    }
    std::vector<std::string> gaps;
    Gem::Weft::GArchivePointerDispatch<ConcurrentRoot>::collectGaps(gaps);
    Gem::Weft::GArchivePointerDispatch<ConcurrentLateRoot>::collectGaps(gaps);
    CHECK(gaps.empty());
    CHECK(GPolymorphicRegistry<ConcurrentLateRoot>::contains("late-leaf"));
}
