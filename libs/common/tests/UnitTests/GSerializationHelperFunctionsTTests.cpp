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

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <memory>
#include <new>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "common/GArchiveNamed.hpp" // archive_named (archive-generic member emitter)
#include "common/GCommonEnums.hpp"
#include "common/GExceptions.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/testing/GStandardTests.hpp"

using namespace Gem::Common;

// ---------------------------------------------------------------------------
// Tiny GArchive-serializable payload type used to exercise the
// sharedPtrToString / sharedPtrFromString round-trip.

namespace {

class TestPayload {
public:
    TestPayload() = default;
    TestPayload(int i, double d, std::string s)
      : i_(i)
      , d_(d)
      , s_(std::move(s)) {
    }

    [[nodiscard]] int i() const {
        return i_;
    }
    [[nodiscard]] double d() const {
        return d_;
    }
    [[nodiscard]] std::string s() const {
        return s_;
    }

    bool operator==(TestPayload const &o) const = default;

private:
    friend struct Gem::Weft::access;
    template <class archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] unsigned int version) {
        Gem::Common::archive_named(ar, "i", i_);
        Gem::Common::archive_named(ar, "d", d_);
        Gem::Common::archive_named(ar, "s", s_);
    }

    int i_{0};
    double d_{0.0};
    std::string s_;
};

} // namespace

// ---------------------------------------------------------------------------
// sharedPtrToString / sharedPtrFromString round-trips through each archive
// family that the helpers support.

TEST_CASE(
    "GSerializationHelperFunctionsT: shared_ptr round-trip via GEM_BINARY mode",
    "[common][serialization-helpers]"
) {
    auto in = std::make_shared<TestPayload>(17, 3.5, "alpha");

    const std::string s = sharedPtrToString(in, serializationMode::GEM_BINARY);
    REQUIRE_FALSE(s.empty());

    auto out = sharedPtrFromString<TestPayload>(s, serializationMode::GEM_BINARY);
    REQUIRE(out);
    CHECK(*out == *in);
}

TEST_CASE(
    "GSerializationHelperFunctionsT: shared_ptr round-trip via GEM_JSON mode",
    "[common][serialization-helpers]"
) {
    auto in = std::make_shared<TestPayload>(-3, 1.25, "beta");

    const std::string s = sharedPtrToString(in, serializationMode::GEM_JSON);
    REQUIRE_FALSE(s.empty());

    auto out = sharedPtrFromString<TestPayload>(s, serializationMode::GEM_JSON);
    REQUIRE(out);
    CHECK(*out == *in);
}

TEST_CASE(
    "GSerializationHelperFunctionsT: sharedPtrFromString throws on garbage input",
    "[common][serialization-helpers]"
) {
    // A decode error reaches the caller, as with sharedPtrToString(); there is no empty pointer.
    CHECK_THROWS_AS(
        sharedPtrFromString<TestPayload>("not-a-valid-archive-blob", serializationMode::GEM_BINARY),
        Gem::Weft::weft_exception
    );
    CHECK_THROWS_AS(
        sharedPtrFromString<TestPayload>("not-a-valid-archive-blob", serializationMode::GEM_JSON),
        std::exception
    );
}

TEST_CASE(
    "GSerializationHelperFunctionsT: a serialization mode that is not one of the two is refused",
    "[common][serialization-helpers]"
) {
    // Both functions throw alike; sharedPtrFromString() does not return an empty pointer for it
    auto const unknown = static_cast<serializationMode>(99);
    CHECK_THROWS_AS(
        sharedPtrToString(std::make_shared<TestPayload>(1, 2.0, "x"), unknown),
        gem_exception
    );
    CHECK_THROWS_AS(sharedPtrFromString<TestPayload>("", unknown), gem_exception);
}

TEST_CASE(
    "GSerializationHelperFunctionsT: an empty shared_ptr round-trips as empty",
    "[common][serialization-helpers]"
) {
    for(auto const mode : {serializationMode::GEM_BINARY, serializationMode::GEM_JSON}) {
        std::string const s = sharedPtrToString(std::shared_ptr<TestPayload>{}, mode);
        CHECK_FALSE(sharedPtrFromString<TestPayload>(s, mode));
    }
}

// ---------------------------------------------------------------------------
// archiveToString / archiveFromString and the file pair: a named value of any
// archivable type, in the codec the mode names.

TEST_CASE(
    "GSerializationHelperFunctionsT: a named value round-trips through both modes",
    "[common][serialization-helpers]"
) {
    TestPayload const in(5, -0.75, "gamma");
    std::vector<int> const numbers{1, 2, 3};
    for(auto const mode : {serializationMode::GEM_BINARY, serializationMode::GEM_JSON}) {
        INFO("mode " << static_cast<int>(mode));
        TestPayload out;
        archiveFromString("payload", out, archiveToString("payload", in, mode), mode);
        CHECK(out == in);

        std::vector<int> read_numbers;
        archiveFromString("numbers", read_numbers, archiveToString("numbers", numbers, mode), mode);
        CHECK(read_numbers == numbers);
    }

    // The string of sharedPtrToString() is the archive of the pointer under the object name
    auto const ptr = std::make_shared<TestPayload>(in);
    CHECK(
        sharedPtrToString(ptr, serializationMode::GEM_JSON) ==
        archiveToString(Detail::OBJECT_STRING_TAG, ptr, serializationMode::GEM_JSON)
    );
}

TEST_CASE(
    "GSerializationHelperFunctionsT: a named value round-trips through a file",
    "[common][serialization-helpers]"
) {
    auto const path =
        Gem::Common::Testing::processScratchPath("GSerializationHelperFunctionsT-archive.txt");
    TestPayload const in(11, 2.5, "delta");
    for(auto const mode : {serializationMode::GEM_BINARY, serializationMode::GEM_JSON}) {
        INFO("mode " << static_cast<int>(mode));
        archiveToFile(path, "payload", in, mode);
        TestPayload out;
        archiveFromFile(path, "payload", out, mode);
        CHECK(out == in);
    }

    // A refused write leaves the file as it was
    auto const unknown = static_cast<serializationMode>(99);
    CHECK_THROWS_AS(archiveToFile(path, "payload", TestPayload{}, unknown), gem_exception);
    TestPayload out;
    archiveFromFile(path, "payload", out, serializationMode::GEM_JSON);
    CHECK(out == in);

    std::filesystem::remove(path);
    CHECK_THROWS_AS(
        archiveFromFile(path, "payload", out, serializationMode::GEM_JSON),
        gem_exception
    );
}

TEST_CASE(
    "GSerializationHelperFunctionsT: a named value refuses a mode that is not one of the two",
    "[common][serialization-helpers]"
) {
    auto const unknown = static_cast<serializationMode>(99);
    TestPayload value(1, 2.0, "x");
    CHECK_THROWS_AS(archiveToString("payload", value, unknown), gem_exception);
    std::string const text = archiveToString("payload", value, serializationMode::GEM_BINARY);
    CHECK_THROWS_AS(archiveFromString("payload", value, text, unknown), gem_exception);
}

// --- the text of a binary archive is moved out, not copied ---------------------------------
// archiveToString() encodes every message a client and a server exchange; a copy of the archive's
// buffer costs an allocation and a memcpy of the whole payload per message. The allocations at
// least as large as the result are counted by replacing the global allocation functions in this
// executable: the buffer the archive grows into is one, a copy of it would be a second.

namespace {
/// The allocations of this thread of at least largeAllocationSize() bytes (while counting)
std::size_t &largeAllocationsCounted() {
    thread_local std::size_t n = 0;
    return n;
}
/// The size from which this thread counts an allocation; 0 counts none
std::size_t &largeAllocationSize() {
    thread_local std::size_t size = 0;
    return size;
}
} // namespace

// Kept out of line (gnu::noinline), as in the thread-pool tests: inlined, gcc pairs the malloc of
// operator new with operator delete and warns of a mismatched pair.
[[gnu::noinline]] void *operator new(std::size_t size) {
    if(largeAllocationSize() != 0 && size >= largeAllocationSize()) {
        ++largeAllocationsCounted();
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

TEST_CASE(
    "GSerializationHelperFunctionsT: a binary archive's text is not copied out of the archive",
    "[common][serialization-helpers]"
) {
    const std::vector<double> large(100000, 0.25);
    const std::size_t size =
        archiveToString("payload", large, serializationMode::GEM_BINARY).size();
    REQUIRE(size > 100000 * sizeof(double));

    const std::size_t before = largeAllocationsCounted();
    largeAllocationSize() = size;
    const std::string text = archiveToString("payload", large, serializationMode::GEM_BINARY);
    largeAllocationSize() = 0;

    CHECK(text.size() == size);
    CHECK(largeAllocationsCounted() - before == 1);
}

TEST_CASE(
    "GSerializationHelperFunctionsT: a prefix is followed by the archive's unchanged text",
    "[common][serialization-helpers]"
) {
    const TestPayload value(3, 4.5, "a value");
    const std::string prefix{"a frame head\0with a zero", 24};
    for(auto const mode : {serializationMode::GEM_BINARY, serializationMode::GEM_JSON}) {
        INFO("mode " << static_cast<int>(mode));
        const std::string plain = archiveToString("payload", value, mode);
        const std::string framed = archiveToString("payload", value, mode, prefix);
        CHECK(framed == prefix + plain);

        TestPayload out;
        archiveFromString("payload", out, std::string_view{framed}.substr(prefix.size()), mode);
        CHECK(out == value);
    }
}
