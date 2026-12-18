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
 * @brief The tests of GCommonInterfaceT, the root of every class that is copied, cloned, compared
 * and serialized in the collection: clone() and clone<T>(), load(), compare(), name(), and the
 * round trips through strings, streams and files in both archive formats. A red means an object
 * loses state on a copy or a checkpoint, or a broken checkpoint file replaces a good one.
 */

#include <catch2/catch_test_macros.hpp>

#include <concepts>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <memory>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>

#include "common/GArchiveNamed.hpp"     // archiveNamed (named-member emitter)
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE

#include "common/GCommonEnums.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GConfigurableI.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/testing/GStandardTests.hpp"
#include "weft/testing/GAllocationHook.hpp"

using namespace Gem::Common;
using Gem::Weft::Testing::allocationControl;
using Gem::Weft::Testing::setAllocationCounting;

// ---------------------------------------------------------------------------
// Concrete Geneva-style class. Inherits from GCommonInterfaceT<Self> (CRTP)
// and implements every pure virtual the framework requires.

namespace {

class GTestObj : public GCommonInterfaceT<GTestObj> {
public:
    GTestObj() = default;
    explicit GTestObj(int v)
      : v_(v) {
    }

    [[nodiscard]] int v() const {
        return v_;
    }
    void v(int v) {
        v_ = v;
    }

    /** Makes the next writes throw after v_ was written (a write that fails midway). */
    static inline bool throw_while_saving = false;

protected:
    void load_(GTestObj const *cp) override {
        if(cp) {
            v_ = cp->v_;
        }
    }

    void compare_(GTestObj const &cp, Expectation const &e, double const &limit) const override {
        GToken token("TestObj", e, limit);
        compareBase<GCommonInterfaceT<GTestObj>>(*this, cp, token);
        compareIdentity(Gem::Common::getIdentity(v_, cp.v_, "v_", "cp.v_"), token);
        token.evaluate();
    }

private:
    [[nodiscard]] GTestObj *clone_() const override {
        return new GTestObj(*this);
    }

    friend struct Gem::Weft::GAccess;
    template <class archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] unsigned int version) {
        Gem::Common::archiveNamed(ar, "v_", v_);
        if constexpr(archive_type::is_saving) {
            if(throw_while_saving) {
                throw std::runtime_error("TestObj: a write that fails midway");
            }
        }
    }

    int v_{0};
};

} // namespace

GEM_REGISTER_ARCHIVABLE(GTestObj) // polymorphic-root dispatch for the BINARY / JSON toString path

// ---------------------------------------------------------------------------
// CommonInterfaceTag: the interface should be detectable.

TEST_CASE("GCommonInterfaceT: TestObj satisfies CommonInterface", "[common][interface]") {
    STATIC_REQUIRE(CommonInterface<GTestObj>);
}

TEST_CASE("GCommonInterfaceT: TestObj has the configuration facet", "[common][interface]") {
    // writeConfigFile(), readConfigFile() and the hook come from the one class that holds them
    STATIC_REQUIRE(std::derived_from<GTestObj, GConfigurableI>);
}

// ---------------------------------------------------------------------------
// clone() / clone<DerivedSelf>()

TEST_CASE(
    "GCommonInterfaceT::clone: returns a deep copy as shared_ptr<Self>",
    "[common][interface][clone]"
) {
    GTestObj src(42);
    auto cp = src.clone();
    REQUIRE(cp);
    CHECK(cp.get() != &src);
    CHECK(cp->v() == 42);

    // Mutating the clone must not affect the original.
    cp->v(7);
    CHECK(src.v() == 42);
}

TEST_CASE(
    "GCommonInterfaceT::clone<T>: returns unique_ptr<T> when T derives from Self",
    "[common][interface][clone]"
) {
    // clone<Self>() also works -- the clone is converted with a checked dynamic_cast.
    GTestObj const src(11);
    auto cp = src.clone<GTestObj>();
    REQUIRE(cp);
    CHECK(cp->v() == 11);
}

// A converting clone runs per individual and iteration (the swarm, crossover, the best
// individuals). The name of the target type is needed only for the message of a failed conversion,
// so a conversion that succeeds does not demangle it into a std::string. The allocations are
// counted by replacing the global allocation functions in this executable.

TEST_CASE(
    "GCommonInterfaceT::clone<T>: a conversion that succeeds allocates no more than the clone",
    "[common][interface][clone]"
) {
    GTestObj const src(5);

    std::size_t before = allocationControl().counted;
    setAllocationCounting(true);
    auto plain = src.clone();
    setAllocationCounting(false);
    const std::size_t of_clone = allocationControl().counted - before;

    before = allocationControl().counted;
    setAllocationCounting(true);
    auto converted = src.clone<GTestObj>();
    setAllocationCounting(false);
    const std::size_t of_converting_clone = allocationControl().counted - before;

    REQUIRE(plain);
    REQUIRE(converted);
    CHECK(converted->v() == 5);
    CHECK(of_clone > 0); // the hook counts: otherwise the next check would compare 0 with 0
    CHECK(of_converting_clone == of_clone);
}

// ---------------------------------------------------------------------------
// load(shared_ptr) / load(reference)

TEST_CASE("GCommonInterfaceT::load(shared_ptr): copies remote state", "[common][interface][load]") {
    GTestObj a(1);
    auto const b = std::make_shared<GTestObj>(99);
    a.load(b);
    CHECK(a.v() == 99);
}

TEST_CASE("GCommonInterfaceT::load(reference): copies remote state", "[common][interface][load]") {
    GTestObj a(1);
    GTestObj const b(77);
    a.load(b);
    CHECK(a.v() == 77);
}

// ---------------------------------------------------------------------------
// compare(): EQUALITY pass / INEQUALITY pass / EQUALITY violation

TEST_CASE(
    "GCommonInterfaceT::compare: EQUALITY on equal objects does not throw",
    "[common][interface][compare]"
) {
    GTestObj const a(5);
    GTestObj const b(5);
    CHECK_NOTHROW(a.compare(b, Expectation::EQUALITY, 0.));
}

TEST_CASE(
    "GCommonInterfaceT::compare: INEQUALITY on different objects does not throw",
    "[common][interface][compare]"
) {
    GTestObj const a(5);
    GTestObj const b(6);
    CHECK_NOTHROW(a.compare(b, Expectation::INEQUALITY, 0.));
}

TEST_CASE(
    "GCommonInterfaceT::compare: EQUALITY on different objects throws",
    "[common][interface][compare]"
) {
    GTestObj const a(5);
    GTestObj const b(6);
    CHECK_THROWS_AS(a.compare(b, Expectation::EQUALITY, 0.), GExpectationViolation);
}

// ---------------------------------------------------------------------------
// name()

TEST_CASE(
    "GCommonInterfaceT::name: defaults to the templated form when not overridden",
    "[common][interface][name]"
) {
    // GTestObj does not override name_(), so name() gives the base's fixed text
    GTestObj const a;
    CHECK(a.name() == "GCommonInterfaceT<g_class_type>");
}

// ---------------------------------------------------------------------------
// toString / fromString round-trip in each archive mode

// The GArchive (Weft) codec modes are the only serialization modes: the toString/fromString path is
// driven through the polymorphic root dispatch (GEM_REGISTER_ARCHIVABLE(GTestObj)). BINARY is the
// networked-wire default, JSON the checkpoint default.
TEST_CASE(
    "GCommonInterfaceT: toString/fromString round-trip in BINARY mode",
    "[common][interface][serialize]"
) {
    GTestObj const src(456);
    std::string const s = src.toString(SerializationMode::BINARY);
    REQUIRE_FALSE(s.empty());

    GTestObj dst(0);
    dst.fromString(s, SerializationMode::BINARY);
    CHECK(dst.v() == 456);
}

TEST_CASE(
    "GCommonInterfaceT: toString/fromString round-trip in JSON mode",
    "[common][interface][serialize]"
) {
    GTestObj const src(-789);
    std::string const s = src.toString(SerializationMode::JSON);
    REQUIRE_FALSE(s.empty());

    GTestObj dst(0);
    dst.fromString(s, SerializationMode::JSON);
    CHECK(dst.v() == -789);
}

// The object streams and the two free functions write one format: a string of toString() is
// read by sharedPtrFromString<>(), a string of sharedPtrToString() by fromString(), in both modes.
TEST_CASE(
    "GCommonInterfaceT: strings of toString() and sharedPtrToString() are interchangeable",
    "[common][interface][serialize]"
) {
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        GTestObj const src(123);
        auto const restored = sharedPtrFromString<GTestObj>(src.toString(mode), mode);
        REQUIRE(restored);
        CHECK(restored->v() == 123);

        GTestObj dst(0);
        dst.fromString(sharedPtrToString(std::make_shared<GTestObj>(321), mode), mode);
        CHECK(dst.v() == 321);

        CHECK(src.toString(mode) == sharedPtrToString(std::make_shared<GTestObj>(123), mode));
    }
}

// An archive whose root pointer is empty is a valid archive, but holds no object: fromStream()
// refuses it instead of handing the empty pointer on to load_(), which would dereference it.
TEST_CASE(
    "GCommonInterfaceT::fromString: an archive that holds no object is refused",
    "[common][interface][serialize]"
) {
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        std::string const empty = sharedPtrToString(std::shared_ptr<GTestObj>{}, mode);
        GTestObj dst(5);
        CHECK_THROWS_AS(dst.fromString(empty, mode), GException);
        CHECK(dst.v() == 5);
    }
}

// ---------------------------------------------------------------------------
// toStream / fromStream directly, in both modes

TEST_CASE(
    "GCommonInterfaceT: toStream/fromStream round-trip in both modes",
    "[common][interface][serialize]"
) {
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        GTestObj const src(271);
        std::stringstream stream;
        src.toStream(stream, mode);
        CHECK(stream.str() == src.toString(mode));

        GTestObj dst(0);
        dst.fromStream(stream, mode);
        CHECK(dst.v() == 271);
    }
}

// ---------------------------------------------------------------------------
// toFile / fromFile round-trip

TEST_CASE(
    "GCommonInterfaceT: toFile / fromFile round-trip in JSON mode",
    "[common][interface][serialize]"
) {
    auto const base = Gem::Common::Testing::processScratchPath("gem_interface_tests");
    std::filesystem::create_directories(base);
    auto const path = base / "obj.json";
    std::filesystem::remove(path);

    GTestObj const src(314);
    src.toFile(path, SerializationMode::JSON);
    REQUIRE(std::filesystem::exists(path));

    GTestObj dst(0);
    dst.fromFile(path, SerializationMode::JSON);
    CHECK(dst.v() == 314);
    std::filesystem::remove(path);
}

// A write that fails midway leaves the file that was there before, and no temporary file. Guards
// against writing into the target itself, where a failed write -- or a process killed while it
// writes a checkpoint -- leaves an empty or a truncated file in its place.
TEST_CASE(
    "GCommonInterfaceT::toFile: a write that fails midway leaves the previous file",
    "[common][interface][serialize]"
) {
    auto const base = Gem::Common::Testing::processScratchPath("gem_interface_tests_failed_write");
    std::filesystem::remove_all(base);
    std::filesystem::create_directories(base);
    auto const path = base / "obj.json";

    GTestObj const before(1);
    before.toFile(path, SerializationMode::JSON);

    GTestObj const after(2);
    GTestObj::throw_while_saving = true;
    CHECK_THROWS(after.toFile(path, SerializationMode::JSON));
    GTestObj::throw_while_saving = false;

    GTestObj dst(0);
    REQUIRE_NOTHROW(dst.fromFile(path, SerializationMode::JSON));
    CHECK(dst.v() == 1);
    // Only the file itself is left in the directory: the temporary file was removed
    CHECK(
        std::distance(
            std::filesystem::directory_iterator(base),
            std::filesystem::directory_iterator{}
        ) == 1
    );
    std::filesystem::remove_all(base);
}

TEST_CASE("GCommonInterfaceT::fromFile: missing file throws", "[common][interface][serialize]") {
    GTestObj dst(0);
    CHECK_THROWS_AS(
        dst.fromFile(std::filesystem::path("/no/such/file/gem_xyz"), SerializationMode::JSON),
        GException
    );
}

// ---------------------------------------------------------------------------
// report(): non-empty JSON.

TEST_CASE("GCommonInterfaceT::report: returns non-empty JSON", "[common][interface][report]") {
    GTestObj const a(5);
    auto const r = a.report();
    CHECK_FALSE(r.empty());
    CHECK(r.contains("v_"));
}
