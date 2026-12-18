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
 * @brief The tests of the serialization helpers (sharedPtrToString(), sharedPtrFromString() and the
 * named value forms) in both archive formats: round trips, empty pointers, files, and the refusal
 * of garbage and of an unknown mode. A red means a checkpoint or a work item does not restore what
 * was saved.
 */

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

#include "common/GArchiveNamed.hpp" // archiveNamed (archive-generic member emitter)
#include "common/GCommonEnums.hpp"
#include "common/GExceptions.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/testing/GStandardTests.hpp"
#include "weft/testing/GAllocationHook.hpp"

using namespace Gem::Common;
using Gem::Weft::Testing::allocationControl;
using Gem::Weft::Testing::GAllocationControl;
using Gem::Weft::Testing::setAllocationControl;

// ---------------------------------------------------------------------------
// Tiny GArchive-serializable payload type used to exercise the
// sharedPtrToString / sharedPtrFromString round-trip.

namespace {

class GTestPayload {
public:
    GTestPayload() = default;
    GTestPayload(int i, double d, std::string s)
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

    bool operator==(GTestPayload const &o) const = default;

private:
    friend struct Gem::Weft::GAccess;
    template <class archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] unsigned int version) {
        Gem::Common::archiveNamed(ar, "i", i_);
        Gem::Common::archiveNamed(ar, "d", d_);
        Gem::Common::archiveNamed(ar, "s", s_);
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
    "GSerializationHelperFunctionsT: shared_ptr round-trip via BINARY mode",
    "[common][serialization-helpers]"
) {
    auto const in = std::make_shared<GTestPayload>(17, 3.5, "alpha");

    const std::string s = sharedPtrToString(in, SerializationMode::BINARY);
    REQUIRE_FALSE(s.empty());

    auto out = sharedPtrFromString<GTestPayload>(s, SerializationMode::BINARY);
    REQUIRE(out);
    CHECK(*out == *in);
}

TEST_CASE(
    "GSerializationHelperFunctionsT: shared_ptr round-trip via JSON mode",
    "[common][serialization-helpers]"
) {
    auto const in = std::make_shared<GTestPayload>(-3, 1.25, "beta");

    const std::string s = sharedPtrToString(in, SerializationMode::JSON);
    REQUIRE_FALSE(s.empty());

    auto out = sharedPtrFromString<GTestPayload>(s, SerializationMode::JSON);
    REQUIRE(out);
    CHECK(*out == *in);
}

TEST_CASE(
    "GSerializationHelperFunctionsT: sharedPtrFromString throws on garbage input",
    "[common][serialization-helpers]"
) {
    // A decode error reaches the caller, as with sharedPtrToString(); there is no empty pointer.
    CHECK_THROWS_AS(
        sharedPtrFromString<GTestPayload>("not-a-valid-archive-blob", SerializationMode::BINARY),
        Gem::Weft::GWeftException
    );
    CHECK_THROWS_AS(
        sharedPtrFromString<GTestPayload>("not-a-valid-archive-blob", SerializationMode::JSON),
        std::exception
    );
}

TEST_CASE(
    "GSerializationHelperFunctionsT: a serialization mode that is not one of the two is refused",
    "[common][serialization-helpers]"
) {
    // Both functions throw alike; sharedPtrFromString() does not return an empty pointer for it
    auto const unknown = static_cast<SerializationMode>(99);
    CHECK_THROWS_AS(
        sharedPtrToString(std::make_shared<GTestPayload>(1, 2.0, "x"), unknown),
        GException
    );
    CHECK_THROWS_AS(sharedPtrFromString<GTestPayload>("", unknown), GException);
}

TEST_CASE(
    "GSerializationHelperFunctionsT: an empty shared_ptr round-trips as empty",
    "[common][serialization-helpers]"
) {
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        std::string const s = sharedPtrToString(std::shared_ptr<GTestPayload>{}, mode);
        CHECK_FALSE(sharedPtrFromString<GTestPayload>(s, mode));
    }
}

// ---------------------------------------------------------------------------
// archiveToString / archiveFromString and the file pair: a named value of any
// archivable type, in the codec the mode names.

TEST_CASE(
    "GSerializationHelperFunctionsT: a named value round-trips through both modes",
    "[common][serialization-helpers]"
) {
    GTestPayload const in(5, -0.75, "gamma");
    std::vector<int> const numbers{1, 2, 3};
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        INFO("mode " << static_cast<int>(mode));
        GTestPayload out;
        archiveFromString("payload", out, archiveToString("payload", in, mode), mode);
        CHECK(out == in);

        std::vector<int> read_numbers;
        archiveFromString("numbers", read_numbers, archiveToString("numbers", numbers, mode), mode);
        CHECK(read_numbers == numbers);
    }

    // The string of sharedPtrToString() is the archive of the pointer under the object name
    auto const ptr = std::make_shared<GTestPayload>(in);
    CHECK(
        sharedPtrToString(ptr, SerializationMode::JSON) ==
        archiveToString(Detail::OBJECT_STRING_TAG, ptr, SerializationMode::JSON)
    );
}

TEST_CASE(
    "GSerializationHelperFunctionsT: a named value round-trips through a file",
    "[common][serialization-helpers]"
) {
    auto const path =
        Gem::Common::Testing::processScratchPath("GSerializationHelperFunctionsT-archive.txt");
    GTestPayload const in(11, 2.5, "delta");
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        INFO("mode " << static_cast<int>(mode));
        archiveToFile(path, "payload", in, mode);
        GTestPayload out;
        archiveFromFile(path, "payload", out, mode);
        CHECK(out == in);
    }

    // A refused write leaves the file as it was
    auto const unknown = static_cast<SerializationMode>(99);
    CHECK_THROWS_AS(archiveToFile(path, "payload", GTestPayload{}, unknown), GException);
    GTestPayload out;
    archiveFromFile(path, "payload", out, SerializationMode::JSON);
    CHECK(out == in);

    std::filesystem::remove(path);
    CHECK_THROWS_AS(archiveFromFile(path, "payload", out, SerializationMode::JSON), GException);
}

TEST_CASE(
    "GSerializationHelperFunctionsT: a named value refuses a mode that is not one of the two",
    "[common][serialization-helpers]"
) {
    auto const unknown = static_cast<SerializationMode>(99);
    GTestPayload value(1, 2.0, "x");
    CHECK_THROWS_AS(archiveToString("payload", value, unknown), GException);
    std::string const text = archiveToString("payload", value, SerializationMode::BINARY);
    CHECK_THROWS_AS(archiveFromString("payload", value, text, unknown), GException);
}

// --- the text of a binary archive is moved out, not copied ---------------------------------
// archiveToString() encodes every message a client and a server exchange; a copy of the archive's
// buffer costs an allocation and a memcpy of the whole payload per message. The allocations at
// least as large as the result are counted by replacing the global allocation functions in this
// executable: the buffer the archive grows into is one, a copy of it would be a second.

TEST_CASE(
    "GSerializationHelperFunctionsT: a binary archive's text is not copied out of the archive",
    "[common][serialization-helpers]"
) {
    const std::vector<double> large(100000, 0.25);
    const std::size_t size = archiveToString("payload", large, SerializationMode::BINARY).size();
    REQUIRE(size > 100000 * sizeof(double));

    setAllocationControl(GAllocationControl{.counting = true, .min_size = size});
    const std::string text = archiveToString("payload", large, SerializationMode::BINARY);
    const std::size_t counted = allocationControl().counted;
    setAllocationControl(GAllocationControl{});

    CHECK(text.size() == size);
    CHECK(counted == 1);
}

TEST_CASE(
    "GSerializationHelperFunctionsT: a prefix is followed by the archive's unchanged text",
    "[common][serialization-helpers]"
) {
    const GTestPayload value(3, 4.5, "a value");
    const std::string prefix{"a frame head\0with a zero", 24};
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        INFO("mode " << static_cast<int>(mode));
        const std::string plain = archiveToString("payload", value, mode);
        const std::string framed = archiveToString("payload", value, mode, prefix);
        CHECK(framed == prefix + plain);

        GTestPayload out;
        archiveFromString("payload", out, std::string_view{framed}.substr(prefix.size()), mode);
        CHECK(out == value);
    }
}
