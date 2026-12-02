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

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <new>
#include <string>
#include <string_view>

#include "GDemoProcessingContainers.hpp"
#include "common/GCommonEnums.hpp"
#include "courtier/GCommandContainerT.hpp"
#include "courtier/GCourtierEnums.hpp"

using namespace Gem::Courtier;

namespace {

using test_container_type = GCommandContainerT<GSimpleContainer>;

/** @brief The two GArchive codecs a frame must survive unchanged */
const auto ALL_MODES = {
    Gem::Common::serializationMode::GEM_BINARY, // GArchive flat-binary wire codec
    Gem::Common::serializationMode::GEM_JSON    // GArchive JSON wire codec
};

/** @brief Builds a WORK frame carrying a work item, so the archive has real content */
test_container_type makeWorkFrame() {
    test_container_type frame{GFrameKind::WORK, std::make_unique<GSimpleContainer>(42)};
    frame.setTag(7);
    return frame;
}

} // anonymous namespace

/******************************************************************************/
/**
 * container_to_string() must return a non-empty document in every (GArchive) mode.
 */
TEST_CASE(
    "container_to_string emits a non-empty document in every mode",
    "[courtier][serialization]"
) {
    const auto container = makeWorkFrame();

    REQUIRE_FALSE(
        container_to_string(container, Gem::Common::serializationMode::GEM_BINARY).empty()
    );
    REQUIRE_FALSE(container_to_string(container, Gem::Common::serializationMode::GEM_JSON).empty());
}

/******************************************************************************/
/**
 * The companion round-trip: every serialization mode must survive a write/read cycle with the frame
 * kind, the library tag, the work item and the item's stable lineage id intact.
 */
TEST_CASE(
    "A WORK frame survives a round-trip in every serialization mode",
    "[courtier][serialization]"
) {
    for(const auto mode : ALL_MODES) {
        INFO("serialization mode: " << Gem::Common::enumName(mode));

        const auto original = makeWorkFrame();
        REQUIRE(original.item() != nullptr);
        const auto original_uuid = original.item()->getSubmissionUuid();

        const std::string archive = container_to_string(original, mode);

        test_container_type restored{GFrameKind::NONE};
        REQUIRE_NOTHROW(container_from_string(archive, restored, mode));

        CHECK(restored.kind() == GFrameKind::WORK);
        CHECK(restored.tag() == 7);
        REQUIRE(restored.item() != nullptr);
        CHECK(restored.item()->getSubmissionUuid() == original_uuid);
    }
}

/******************************************************************************/
/**
 * The protocol contract this suite exists for (it replaces the old one-payload-shape round-trip):
 * EVERY frame kind, with EVERY payload alternative it may carry, round-trips in BOTH codecs -- and a
 * frame carries ONLY its own alternative, so nothing inert rides along.
 */
TEST_CASE(
    "Every frame kind round-trips with exactly its own payload",
    "[courtier][serialization]"
) {
    for(const auto mode : ALL_MODES) {
        INFO("serialization mode: " << Gem::Common::enumName(mode));

        // --- the payload-free PULL ----------------------------------------------------------------
        {
            const test_container_type sent{GFrameKind::PULL};
            test_container_type got{GFrameKind::NONE};
            REQUIRE_NOTHROW(container_from_string(container_to_string(sent, mode), got, mode));
            CHECK(got.kind() == GFrameKind::PULL);
            CHECK(got.payloadEmpty());
        }

        // --- the HELLO: a build, a program and the keep-alive interval in the head -----------
        {
            test_container_type sent{GFrameKind::NONE};
            sent.setHello("abc-test", "a program", std::chrono::milliseconds(2500), "1.2.3-test");
            test_container_type got{GFrameKind::NONE};
            REQUIRE_NOTHROW(container_from_string(container_to_string(sent, mode), got, mode));
            CHECK(got.kind() == GFrameKind::HELLO);
            CHECK(got.build() == "abc-test");
            CHECK(got.release() == "1.2.3-test");
            CHECK(got.program() == "a program");
            CHECK(got.keepAlive() == std::chrono::milliseconds(2500));
            CHECK(got.payloadEmpty());
        }

        // --- a RESULT frame: the processing outcome travels with it ----------------------------
        {
            test_container_type sent{GFrameKind::RESULT};
            GProcessingOutcome outcome;
            outcome.status = processingStatus::ERROR_FLAGGED;
            outcome.error_descriptions = "the worker complained";
            outcome.processing_time = 1.5;
            outcome.correlation_id = 0xABCDEF;
            sent.setOutcome(outcome);
            sent.setItem(std::make_unique<GSimpleContainer>(3));

            test_container_type got{GFrameKind::NONE};
            REQUIRE_NOTHROW(container_from_string(container_to_string(sent, mode), got, mode));
            CHECK(got.kind() == GFrameKind::RESULT);
            CHECK(got.outcome().status == processingStatus::ERROR_FLAGGED);
            CHECK(got.outcome().error_descriptions == "the worker complained");
            CHECK(got.outcome().processing_time == 1.5);
            CHECK(got.outcome().correlation_id == 0xABCDEF);
            CHECK(got.item() != nullptr);
        }

        // --- a RESULT's outcome carries the lineage id too: the server's check-in routes the result
        // by the correlation id and checks it by the lineage id ----------------------------------
        {
            test_container_type sent{GFrameKind::RESULT};
            GProcessingOutcome outcome;
            outcome.status = processingStatus::PROCESSED;
            outcome.processing_time = 0.25;
            outcome.correlation_id = 0x5150;
            outcome.submission_uuid = {0x1111'2222'3333'4444ULL, 77};
            sent.setOutcome(outcome);
            sent.setItem(std::make_unique<GSimpleContainer>(4));

            test_container_type got{GFrameKind::NONE};
            REQUIRE_NOTHROW(container_from_string(container_to_string(sent, mode), got, mode));
            CHECK(got.kind() == GFrameKind::RESULT);
            CHECK(got.outcome().status == processingStatus::PROCESSED);
            CHECK(got.outcome().processing_time == 0.25);
            CHECK(got.outcome().correlation_id == 0x5150);
            CHECK(got.outcome().submission_uuid == outcome.submission_uuid);
            CHECK(got.item() != nullptr);
        }
    }
}

/******************************************************************************/
/**
 * A message from the network may be anything. One whose kind is not a GFrameKind is not a frame,
 * and decoding it fails, however the rest of it would decode: a server refuses it as a message it
 * cannot read, instead of taking it for a frame of an unknown kind.
 */
TEST_CASE("A message whose kind is not a GFrameKind does not decode", "[courtier][serialization]") {
    for(const auto mode : ALL_MODES) {
        INFO("serialization mode: " << Gem::Common::enumName(mode));

        test_container_type sent{GFrameKind::PULL};
        sent.setKind(static_cast<GFrameKind>(42));
        const std::string message = container_to_string(sent, mode);

        test_container_type got{GFrameKind::NONE};
        CHECK_THROWS(container_from_string(message, got, mode));

        // A value below the highest kind that GFrameKind does not have is no frame either -- also
        // the kinds of earlier protocols, such as the former blob request (6) and reply (7)
        for(const auto gap : std::initializer_list<Gem::Common::ENUMBASETYPE>{2, 4, 5, 6, 7, 9}) {
            INFO("kind: " << gap);
            test_container_type unused{GFrameKind::PULL};
            unused.setKind(static_cast<GFrameKind>(gap));
            CHECK_THROWS(container_from_string(container_to_string(unused, mode), got, mode));
        }

        // The highest kind there is still decodes.
        test_container_type last{GFrameKind::NONE};
        last.setHello("build", "", std::chrono::milliseconds::zero(), "0.0.0");
        REQUIRE_NOTHROW(container_from_string(container_to_string(last, mode), got, mode));
        CHECK(got.kind() == GFrameKind::HELLO);
    }
}

/******************************************************************************/

/******************************************************************************/
/**
 * The head of a frame is read first and by itself: a WORK whose payload cannot be read still names
 * its item (correlation id and lineage id) and its kind, so that its reader can fail exactly that
 * item. A message whose head cannot be read is refused as a whole.
 */
TEST_CASE("The head of a frame is read by itself", "[courtier][serialization]") {
    for(const auto mode : ALL_MODES) {
        INFO("serialization mode: " << Gem::Common::enumName(mode));

        auto sent = makeWorkFrame();
        GProcessingOutcome named;
        named.correlation_id = 0x7777;
        named.submission_uuid = {5, 6};
        sent.setOutcome(named);
        const std::string message = container_to_string(sent, mode);

        test_container_type got{GFrameKind::NONE};
        const std::string cut = message.substr(0, message.size() - 8);
        std::string_view payload;
        REQUIRE_NOTHROW(payload = frameHeadFromString(std::string_view{cut}, got, mode));
        CHECK(got.kind() == GFrameKind::WORK);
        CHECK(got.tag() == 7);
        CHECK(got.outcome().correlation_id == 0x7777);
        CHECK(got.outcome().submission_uuid == named.submission_uuid);
        CHECK_THROWS(framePayloadFromString(payload, got, mode)); // the payload is cut

        CHECK_THROWS(frameHeadFromString(std::string_view{"xy"}, got, mode));
        CHECK_THROWS(frameHeadFromString(std::string_view{message.substr(0, 6)}, got, mode));
    }
}

/******************************************************************************/
/**
 * A serialization mode that is not one of the two is refused in both directions. Regression: a frame
 * took every mode other than JSON for the binary codec, so it wrote and read binary bytes for it.
 */
TEST_CASE(
    "A frame refuses a serialization mode that is not one of the two",
    "[courtier][serialization]"
) {
    const auto unknown = static_cast<Gem::Common::serializationMode>(99);
    const auto sent = makeWorkFrame();
    CHECK_THROWS_AS(container_to_string(sent, unknown), Gem::Common::gem_exception);

    const std::string message =
        container_to_string(sent, Gem::Common::serializationMode::GEM_BINARY);
    test_container_type got{GFrameKind::NONE};
    CHECK_THROWS_AS(container_from_string(message, got, unknown), Gem::Common::gem_exception);
    CHECK(got.kind() == GFrameKind::NONE);
}

/******************************************************************************/
/**
 * The HELLO is what a client of one release reads from a server of another, so its binary layout
 * is fixed: the length of the head (four bytes, least significant first), then in the head the kind
 * (two bytes) and the fields as they are listed here, a text as its length (eight bytes) and its
 * bytes, a number as eight bytes. A later release only appends fields to the head; the bytes below
 * stay the beginning of every HELLO (GFrameHead).
 */
TEST_CASE("The binary layout of a HELLO is fixed", "[courtier][serialization]") {
    constexpr auto BIN = Gem::Common::serializationMode::GEM_BINARY;
    test_container_type sent{GFrameKind::NONE};
    sent.setHello("B1", "P2", std::chrono::milliseconds(0x0102), "V3");
    const std::string message = container_to_string(sent, BIN);

    const std::string head_fields{
        "\x0a\x00" // kind: HELLO (10)
        "\x02\x00\x00\x00\x00\x00\x00\x00"
        "B1" // build
        "\x02\x00\x00\x00\x00\x00\x00\x00"
        "P2"                               // program
        "\x02\x01\x00\x00\x00\x00\x00\x00" // keepAlive (ms)
        "\x02\x00\x00\x00\x00\x00\x00\x00"
        "V3", // release
        40
    };
    REQUIRE(message.size() >= 4 + head_fields.size());
    CHECK(message.substr(4, head_fields.size()) == head_fields);

    // The length of the head is its four first bytes, least significant first
    const std::size_t head_size = sent.headToString(BIN).size();
    REQUIRE(head_size < 0x10000);
    const std::string length_bytes{
        static_cast<char>(head_size & 0xFFU),
        static_cast<char>((head_size >> 8) & 0xFFU),
        '\0',
        '\0'
    };
    CHECK(message.substr(0, 4) == length_bytes);
    CHECK(message.substr(4 + head_size) == sent.payloadToString(BIN));

    // A head to which a later release has appended a field is read by this one
    const std::string appended{
        "\x05\x00\x00\x00\x00\x00\x00\x00"
        "later",
        13
    };
    const std::size_t head_length =
        static_cast<unsigned char>(message[0]) +
        (static_cast<std::size_t>(static_cast<unsigned char>(message[1])) << 8);
    std::string later = message;
    later.insert(4 + head_length, appended);
    const std::size_t later_length = head_length + appended.size();
    later[0] = static_cast<char>(later_length & 0xFFU);
    later[1] = static_cast<char>((later_length >> 8) & 0xFFU);
    test_container_type got{GFrameKind::NONE};
    REQUIRE_NOTHROW(container_from_string(later, got, BIN));
    CHECK(got.kind() == GFrameKind::HELLO);
    CHECK(got.build() == "B1");
    CHECK(got.program() == "P2");
    CHECK(got.keepAlive() == std::chrono::milliseconds(0x0102));
    CHECK(got.release() == "V3");
}

/******************************************************************************/
// --- a message is built in one buffer ---------------------------------------------------------
// container_to_string() runs once per message a client or a server sends. The payload (the work
// item, as large as the individual) is written behind the head into the buffer of the message;
// before, it was copied out of its archive and then into the message. The allocations at least as
// large as the payload are counted by replacing the global allocation functions in this executable.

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

TEST_CASE("A binary message is built without copying its payload", "[courtier][serialization]") {
    using large_container_type = GCommandContainerT<GRandomNumberContainer>;
    constexpr auto BIN = Gem::Common::serializationMode::GEM_BINARY;
    const large_container_type sent{
        GFrameKind::WORK,
        std::make_unique<GRandomNumberContainer>(100000)
    };
    const std::size_t payload_size = sent.payloadToString(BIN).size();
    REQUIRE(payload_size > 100000 * sizeof(double));

    const std::size_t before = largeAllocationsCounted();
    largeAllocationSize() = payload_size;
    const std::string message = container_to_string(sent, BIN);
    largeAllocationSize() = 0;

    CHECK(largeAllocationsCounted() - before == 1);
    const std::size_t head_size = sent.headToString(BIN).size();
    REQUIRE(message.size() == 4 + head_size + payload_size);
    CHECK(message.substr(4 + head_size) == sent.payloadToString(BIN));

    large_container_type got{GFrameKind::NONE};
    REQUIRE_NOTHROW(container_from_string(message, got, BIN));
    CHECK(got.kind() == GFrameKind::WORK);
    REQUIRE(got.item() != nullptr);
    CHECK(got.item()->getSubmissionUuid() == sent.item()->getSubmissionUuid());
}
