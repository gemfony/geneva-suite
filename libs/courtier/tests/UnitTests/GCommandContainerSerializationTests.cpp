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
#include <utility>

#include "GDemoProcessingContainers.hpp"
#include "common/GCommonEnums.hpp"
#include "courtier/GCommandContainerT.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "weft/testing/GAllocationHook.hpp"

using namespace Gem::Courtier;
using Gem::Weft::Testing::allocationControl;
using Gem::Weft::Testing::GAllocationControl;
using Gem::Weft::Testing::setAllocationControl;

namespace {

using test_container_type = GCommandContainerT<GSimpleContainer>;

/** @brief The two GArchive codecs a frame must survive unchanged */
const auto ALL_MODES = {
    Gem::Common::SerializationMode::BINARY, // GArchive flat-binary wire codec
    Gem::Common::SerializationMode::JSON    // GArchive JSON wire codec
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
 * Every serialization mode must survive a write/read cycle with the frame kind, the library tag, the
 * work item -- its own pay-load as well as its base's lineage id -- intact.
 */
TEST_CASE(
    "A WORK frame survives a round-trip in every serialization mode",
    "[courtier][serialization]"
) {
    for(const auto mode : ALL_MODES) {
        INFO("serialization mode: " << Gem::Common::enumName(mode));

        const auto original = makeWorkFrame();
        REQUIRE(original.item() != nullptr);
        const auto original_uuid = original.item()->submissionUuid();

        const std::string archive = containerToString(original, mode);

        test_container_type restored{GFrameKind::NONE};
        REQUIRE_NOTHROW(containerFromString(archive, restored, mode));

        CHECK(restored.kind() == GFrameKind::WORK);
        CHECK(restored.tag() == 7);
        REQUIRE(restored.item() != nullptr);
        CHECK(restored.item()->submissionUuid() == original_uuid);
        CHECK(restored.item()->get_stored_number() == 42);
    }
}

/******************************************************************************/
/**
 * A frame that is used again for the next message carries nothing of the last one: neither its head
 * (tag, outcome, the mark of a result sent once more) nor its payload.
 */
TEST_CASE("A frame that is reset holds the new message alone", "[courtier][serialization]") {
    auto frame = makeWorkFrame();
    frame.setOutcome(frame.item()->processingOutcome());
    frame.markResent();
    REQUIRE(frame.outcome().submission_uuid != GProcessingOutcome{}.submission_uuid);

    auto next = std::make_unique<GSimpleContainer>(43);
    const auto *const next_address = next.get();
    frame.reset(GFrameKind::RESULT, std::move(next));
    CHECK(frame.kind() == GFrameKind::RESULT);
    CHECK(frame.item() == next_address);
    CHECK(frame.tag() == test_container_type{}.tag());
    CHECK_FALSE(frame.resent());
    CHECK(frame.outcome().submission_uuid == GProcessingOutcome{}.submission_uuid);

    frame.reset(GFrameKind::PULL);
    CHECK(frame.kind() == GFrameKind::PULL);
    CHECK(frame.item() == nullptr);
    frame.reset();
    CHECK(frame.kind() == GFrameKind::NONE);
}

/******************************************************************************/
/**
 * The protocol contract this suite exists for:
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
            REQUIRE_NOTHROW(containerFromString(containerToString(sent, mode), got, mode));
            CHECK(got.kind() == GFrameKind::PULL);
            CHECK(got.payloadEmpty());
        }

        // --- the HELLO: a build, a program and the keep-alive interval in the head -----------
        {
            test_container_type sent{GFrameKind::NONE};
            sent.setHello("abc-test", "a program", std::chrono::milliseconds(2500), "1.2.3-test");
            test_container_type got{GFrameKind::NONE};
            REQUIRE_NOTHROW(containerFromString(containerToString(sent, mode), got, mode));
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
            outcome.status = ProcessingStatus::ERROR_FLAGGED;
            outcome.error_descriptions = "the worker complained";
            outcome.processing_time = 1.5;
            outcome.correlation_id = 0xABCDEF;
            sent.setOutcome(outcome);
            sent.setItem(std::make_unique<GSimpleContainer>(3));

            test_container_type got{GFrameKind::NONE};
            REQUIRE_NOTHROW(containerFromString(containerToString(sent, mode), got, mode));
            CHECK(got.kind() == GFrameKind::RESULT);
            CHECK(got.outcome().status == ProcessingStatus::ERROR_FLAGGED);
            CHECK(got.outcome().error_descriptions == "the worker complained");
            CHECK(got.outcome().processing_time == 1.5);
            CHECK(got.outcome().correlation_id == 0xABCDEF);
            REQUIRE(got.item() != nullptr);
            CHECK(got.item()->get_stored_number() == 3);
        }

        // --- a RESULT's outcome carries the lineage id too: the server's check-in routes the result
        // by the correlation id and checks it by the lineage id ----------------------------------
        {
            test_container_type sent{GFrameKind::RESULT};
            GProcessingOutcome outcome;
            outcome.status = ProcessingStatus::PROCESSED;
            outcome.processing_time = 0.25;
            outcome.correlation_id = 0x5150;
            outcome.submission_uuid = {0x1111'2222'3333'4444ULL, 77};
            sent.setOutcome(outcome);
            sent.setItem(std::make_unique<GSimpleContainer>(4));

            test_container_type got{GFrameKind::NONE};
            REQUIRE_NOTHROW(containerFromString(containerToString(sent, mode), got, mode));
            CHECK(got.kind() == GFrameKind::RESULT);
            CHECK(got.outcome().status == ProcessingStatus::PROCESSED);
            CHECK(got.outcome().processing_time == 0.25);
            CHECK(got.outcome().correlation_id == 0x5150);
            CHECK(got.outcome().submission_uuid == outcome.submission_uuid);
            REQUIRE(got.item() != nullptr);
            CHECK(got.item()->get_stored_number() == 4);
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
        const std::string message = containerToString(sent, mode);

        test_container_type got{GFrameKind::NONE};
        CHECK_THROWS(containerFromString(message, got, mode));

        // A value below the highest kind that GFrameKind does not have is no frame either
        for(const auto gap : std::initializer_list<Gem::Common::ENUMBASETYPE>{2, 4, 5, 6, 7, 9}) {
            INFO("kind: " << gap);
            test_container_type unused{GFrameKind::PULL};
            unused.setKind(static_cast<GFrameKind>(gap));
            CHECK_THROWS(containerFromString(containerToString(unused, mode), got, mode));
        }

        // The highest kind there is still decodes.
        test_container_type last{GFrameKind::NONE};
        last.setHello("build", "", std::chrono::milliseconds::zero(), "0.0.0");
        REQUIRE_NOTHROW(containerFromString(containerToString(last, mode), got, mode));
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
        const std::string message = containerToString(sent, mode);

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
 * A serialization mode that is not one of the two is refused in both directions: a frame does not
 * take every mode other than JSON for the binary codec.
 */
TEST_CASE(
    "A frame refuses a serialization mode that is not one of the two",
    "[courtier][serialization]"
) {
    const auto unknown = static_cast<Gem::Common::SerializationMode>(99);
    const auto sent = makeWorkFrame();
    CHECK_THROWS_AS(containerToString(sent, unknown), Gem::Common::GException);

    const std::string message = containerToString(sent, Gem::Common::SerializationMode::BINARY);
    test_container_type got{GFrameKind::NONE};
    CHECK_THROWS_AS(containerFromString(message, got, unknown), Gem::Common::GException);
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
    constexpr auto BIN = Gem::Common::SerializationMode::BINARY;
    test_container_type sent{GFrameKind::NONE};
    sent.setHello("B1", "P2", std::chrono::milliseconds(0x0102), "V3");
    const std::string message = containerToString(sent, BIN);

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
    REQUIRE_NOTHROW(containerFromString(later, got, BIN));
    CHECK(got.kind() == GFrameKind::HELLO);
    CHECK(got.build() == "B1");
    CHECK(got.program() == "P2");
    CHECK(got.keepAlive() == std::chrono::milliseconds(0x0102));
    CHECK(got.release() == "V3");
}

/******************************************************************************/
// --- a message is built in one buffer ---------------------------------------------------------
// containerToString() runs once per message a client or a server sends. The payload (the work
// item, as large as the individual) is written behind the head into the buffer of the message: the
// message is assembled with exactly one allocation of at least the payload's size. A red means the
// payload is copied once more on every send. The allocations at least as large as the payload are
// counted by replacing the global allocation functions in this executable.

TEST_CASE("A binary message is built without copying its payload", "[courtier][serialization]") {
    using large_container_type = GCommandContainerT<GRandomNumberContainer>;
    constexpr auto BIN = Gem::Common::SerializationMode::BINARY;
    const large_container_type sent{
        GFrameKind::WORK,
        std::make_unique<GRandomNumberContainer>(100000)
    };
    const std::size_t payload_size = sent.payloadToString(BIN).size();
    REQUIRE(payload_size > 100000 * sizeof(double));

    setAllocationControl(GAllocationControl{.counting = true, .min_size = payload_size});
    const std::string message = containerToString(sent, BIN);
    const std::size_t counted = allocationControl().counted;
    setAllocationControl(GAllocationControl{});

    CHECK(counted == 1);
    const std::size_t head_size = sent.headToString(BIN).size();
    REQUIRE(message.size() == 4 + head_size + payload_size);
    CHECK(message.substr(4 + head_size) == sent.payloadToString(BIN));

    large_container_type got{GFrameKind::NONE};
    REQUIRE_NOTHROW(containerFromString(message, got, BIN));
    CHECK(got.kind() == GFrameKind::WORK);
    REQUIRE(got.item() != nullptr);
    CHECK(got.item()->submissionUuid() == sent.item()->submissionUuid());
}
