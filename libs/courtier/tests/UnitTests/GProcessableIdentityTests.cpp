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
 * Tests of what a work item carries besides its payload (GProcessable, GTypedProcessableT): its
 * identity, its marks and its serialized state. A red means an item that loses or mixes up its
 * lineage, its marks, its results, its vetoes or its post-processor on its way through a codec.
 */

#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <boost/json.hpp>

#include "GDemoProcessingContainers.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GSerializableFunctionObjectT.hpp"
#include "courtier/GProcessingContainerT.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (the post-processor travels by pointer)
#include "weft/GBinaryArchive.hpp" // Gem::Weft::GBinary[IO]Archive
#include "weft/GJsonArchive.hpp"   // Gem::Weft::GJson[IO]Archive

using namespace Gem::Courtier;

namespace Gem::Tests {

/******************************************************************************/
/** @brief A work item with two results, set by its processing. */
// NOLINTNEXTLINE(bugprone-exception-escape): an assignment, also from a temporary, may be refused
class GTwoResultItem final : public GProcessingContainerT<GTwoResultItem, double> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;

    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamedBase<GProcessingContainerT<GTwoResultItem, double>>(
            ar,
            "GProcessingContainerT_TwoResultItem",
            *this
        );
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief Two result slots; due for processing */
    GTwoResultItem()
      : GProcessingContainerT<GTwoResultItem, double>(2) {
        this->mark_as_due_for_processing();
    }

private:
    void process_([[maybe_unused]] const std::vector<double> &res_vec) final {
        this->registerResult(0, 1.5);
        this->registerResult(1, -2.25);
    }
};

/******************************************************************************/
/** @brief A post-processor that does nothing; it exists to travel with the item. */
class GIdlePostProcessor final
  : public Gem::Common::GReflectiveInterfaceT<
        GIdlePostProcessor,
        Gem::Common::GSerializableFunctionObjectT<GTwoResultItem>> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

public:
    /** @brief The class name, consumed by the generated name_() and compare token. */
    static constexpr std::string_view class_name = "GIdlePostProcessor";
    GIdlePostProcessor() = default;

protected:
    /** @brief No members of its own @return An empty tuple */
    template <typename self_type>
    auto localMembers_(this self_type & /*self*/) {
        return std::make_tuple();
    }

    bool process_(GTwoResultItem & /*p*/) override {
        return true;
    }
};

} // namespace Gem::Tests

GEM_REGISTER_ARCHIVABLE(Gem::Tests::GIdlePostProcessor) // NOLINT

namespace {

/******************************************************************************/
/** @brief Finds the object stored under @p key anywhere in @p v, or nullptr. */
const boost::json::object *findObjectUnder(const boost::json::value &v, std::string_view key) {
    if(const auto *o = v.if_object(); o != nullptr) {
        for(const auto &[k, sub] : *o) {
            if(k == key && sub.is_object()) {
                return &sub.as_object();
            }
            if(const auto *found = findObjectUnder(sub, key); found != nullptr) {
                return found;
            }
        }
    }
    else if(const auto *a = v.if_array(); a != nullptr) {
        for(const auto &sub : *a) {
            if(const auto *found = findObjectUnder(sub, key); found != nullptr) {
                return found;
            }
        }
    }
    return nullptr;
}

} // namespace

/******************************************************************************/
/**
 * The stable lineage id (GProcessable::submission_uuid_). The id is a stable, per-individual
 * identity used by the networked consumer to reunite / de-duplicate late returns; the per-dispatch
 * correlation id keeps routing. The contract is the deliberate asymmetry across the three copy paths
 * (encoded once in Detail::LineageId): a copy is a NEW individual (fresh id), an assignment / load KEEPS the
 * target's own id, and a serialized round-trip PRESERVES the id. A demo container (a GProcessingContainerT,
 * hence a GProcessable) exercises the base contract without pulling in geneva.
 */
TEST_CASE(
    "GProcessable lineage id: fresh on copy but kept on assign and on serialize",
    "[proc][id]"
) {
    GSimpleContainer const a(42);
    GSimpleContainer b(43);

    // Every construction mints a distinct id.
    CHECK(a.submissionUuid() != b.submissionUuid());

    // COPY CONSTRUCTION == a new individual (offspring / refill) -> a FRESH id, not the source's.
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization): the copy construction is what is checked
    const GSimpleContainer copy(a);
    CHECK(copy.submissionUuid() != a.submissionUuid());

    // COPY ASSIGNMENT (the load(other) path) -> the target KEEPS its own lineage.
    const auto b_id_before = b.submissionUuid();
    b = a;
    CHECK(b.submissionUuid() == b_id_before);
    CHECK(b.submissionUuid() != a.submissionUuid());

    // SERIALIZED ROUND-TRIP (wire / checkpoint) -> the id is PRESERVED (a deserialized object is first
    // default-constructed with a fresh id, then the archived value overwrites it).
    std::string blob;
    {
        Gem::Weft::GBinaryOArchive oa;
        oa &Gem::Weft::makeNvp("item", a);
        blob = oa.str();
    }
    GSimpleContainer restored(0);
    REQUIRE(restored.submissionUuid() != a.submissionUuid()); // distinct before the load
    {
        Gem::Weft::GBinaryIArchive ia(blob);
        ia &Gem::Weft::makeNvp("item", restored);
    }
    CHECK(restored.submissionUuid() == a.submissionUuid());

    // setSubmissionUuid() restores a chosen identity onto a fresh clone -- the mechanism by which a copy
    // stands in for the item it represents.
    GSimpleContainer retention(copy); // a fresh id
    REQUIRE(retention.submissionUuid() != a.submissionUuid());
    retention.setSubmissionUuid(a.submissionUuid());
    CHECK(retention.submissionUuid() == a.submissionUuid());
}

/******************************************************************************/
/**
 * The marks of a failed evaluation (Detail::SubmissionMarks) belong to the object they were set on --
 * the slot of a batch -- like the lineage id: a copy is a new item and carries none, an assignment
 * (a load) and an absorbed return keep the target's own, and they are not serialized. A networked
 * consumer absorbs a deserialized return into the slot, so the submitter's mark must survive that.
 */
TEST_CASE(
    "GProcessable marks: none on a copy and kept on assign and absorb but not serialized",
    "[proc][id][substitute]"
) {
    GSimpleContainer a(42);
    REQUIRE(a.isSubstitutable());
    REQUIRE_FALSE(a.isSubstitute());
    a.setSubstitutable(false);
    REQUIRE_FALSE(a.isSubstitutable());

    // COPY CONSTRUCTION -> a new item without marks.
    GSimpleContainer const copy(a);
    CHECK(copy.isSubstitutable());

    // COPY ASSIGNMENT (load) -> the target keeps its own marks, in both directions.
    GSimpleContainer b(43);
    b = a;
    CHECK(b.isSubstitutable());
    GSimpleContainer c(44);
    c.setSubstitutable(false);
    c = copy;
    CHECK_FALSE(c.isSubstitutable());

    // An ABSORBED return (the networked consumer's check-in) keeps the slot's mark.
    c.absorbResultsFrom(GSimpleContainer(45));
    CHECK_FALSE(c.isSubstitutable());

    // SERIALIZED ROUND-TRIP -> the marks do not travel.
    std::string blob;
    {
        Gem::Weft::GBinaryOArchive oa;
        oa &Gem::Weft::makeNvp("item", a);
        blob = oa.str();
    }
    GSimpleContainer restored(0);
    {
        Gem::Weft::GBinaryIArchive ia(blob);
        ia &Gem::Weft::makeNvp("item", restored);
    }
    CHECK(restored.isSubstitutable());

    // The submitter sets the mark again.
    a.setSubstitutable(true);
    CHECK(a.isSubstitutable());
}

/******************************************************************************/
/**
 * The submitter's demand that the content of an item may not change (setContentMayChange()) goes with
 * every copy a consumer makes of the item, and with the item on the wire. It is not taken over from an
 * absorbed return, and an item in processing keeps its own: loading another item into it is
 * refused, and its copies are free.
 */
TEST_CASE(
    "GProcessable demand: on copies and on the wire but not on a copy made in processing",
    "[proc][id][content]"
) {
    using Gem::Tests::GTwoResultItem;
    GTwoResultItem a;
    CHECK(contentMayChange(a));
    setContentMayChange(a, false);

    GTwoResultItem const copy(a);
    CHECK_FALSE(contentMayChange(copy));
    GTwoResultItem assigned;
    assigned = a;
    CHECK_FALSE(contentMayChange(assigned));

    Gem::Weft::GBinaryOArchive oa;
    oa &Gem::Weft::makeNvp("item", a);
    GTwoResultItem restored;
    {
        Gem::Weft::GBinaryIArchive ia(oa.str());
        ia &Gem::Weft::makeNvp("item", restored);
    }
    CHECK_FALSE(contentMayChange(restored));

    // An absorbed return leaves the demand of the slot
    a.absorbResultsFrom(GTwoResultItem());
    CHECK_FALSE(contentMayChange(a));

    // In processing: between its two halves
    a.mark_as_due_for_processing();
    a.beginProcessing();
    GTwoResultItem const made_in_processing(a);
    CHECK(contentMayChange(made_in_processing));
    CHECK_THROWS_AS(a = restored, Gem::Common::GException);
    Gem::Weft::GBinaryIArchive again(oa.str());
    CHECK_THROWS_AS(again & Gem::Weft::makeNvp("item", a), Gem::Common::GException);
    CHECK_THROWS_AS(a = GTwoResultItem(), Gem::Common::GException); // from a temporary, too

    // A moved item stays begun, and under its demand
    GTwoResultItem moved(std::move(a));
    CHECK_THROWS_AS(moved = restored, Gem::Common::GException);
    CHECK_NOTHROW(moved.completeProcessing({1., 2.}));
    CHECK_NOTHROW(moved = restored);
    CHECK_FALSE(contentChanged(moved));

    // Reading an archive into a begun item ends its processing, as an assignment does: the values
    // it was begun with are gone
    GTwoResultItem reread;
    reread.beginProcessing();
    Gem::Weft::GBinaryIArchive once_more(oa.str());
    once_more &Gem::Weft::makeNvp("item", reread);
    CHECK_THROWS_AS(reread.completeProcessing({1., 2.}), Gem::Common::GException);
}

/******************************************************************************/
/**
 * The typed half of a work item (GTypedProcessableT) survives a serialized round trip in both codecs:
 * the results, the processing status, both vetoes and the registered post-processor. The JSON form
 * keeps the typed half as one nested object below the item's own base tag.
 */
TEST_CASE(
    "GTypedProcessableT: the results and vetoes and the post-processor survive both codecs",
    "[proc][serialize]"
) {
    using Gem::Tests::GIdlePostProcessor;
    using Gem::Tests::GTwoResultItem;

    GTwoResultItem a;
    a.registerPostProcessor(std::make_shared<GIdlePostProcessor>());
    a.vetoPreProcessing(true);
    a.vetoPostProcessing(true);
    (void)a.process();
    REQUIRE(a.is_processed());
    REQUIRE(a.storedResult(0) == 1.5);
    REQUIRE(a.storedResult(1) == -2.25);

    const auto check = [&a](const GTwoResultItem &restored) {
        CHECK(restored.is_processed());
        CHECK(restored.numberOfResults() == 2);
        CHECK(restored.storedResult(0) == a.storedResult(0));
        CHECK(restored.storedResult(1) == a.storedResult(1));
        CHECK_FALSE(restored.mayBePreProcessed());
        CHECK_FALSE(restored.mayBePostProcessed());
        REQUIRE(restored.postProcessor() != nullptr);
        CHECK(restored.postProcessor() != a.postProcessor()); // its own copy
        CHECK(dynamic_cast<const GIdlePostProcessor *>(restored.postProcessor().get()) != nullptr);
    };

    SECTION("binary") {
        Gem::Weft::GBinaryOArchive oa;
        oa &Gem::Weft::makeNvp("item", a);
        GTwoResultItem restored;
        Gem::Weft::GBinaryIArchive ia(oa.str());
        ia &Gem::Weft::makeNvp("item", restored);
        check(restored);
    }

    SECTION("JSON") {
        Gem::Weft::GJsonOArchive oa;
        oa &Gem::Weft::makeNvp("item", a);
        const std::string text = oa.str();
        GTwoResultItem restored;
        Gem::Weft::GJsonIArchive ia(text);
        ia &Gem::Weft::makeNvp("item", restored);
        check(restored);

        // The nesting: the item's base tag holds the typed half, which holds the lifecycle base and
        // the result store; nothing of the typed half sits beside it.
        const boost::json::value root = boost::json::parse(text);
        const auto *item_base = findObjectUnder(root, "GProcessingContainerT_TwoResultItem");
        REQUIRE(item_base != nullptr);
        CHECK_FALSE(item_base->contains("stored_results_cnt_"));
        REQUIRE(item_base->contains("GTypedProcessableT"));
        const auto &typed_half = item_base->at("GTypedProcessableT").as_object();
        CHECK(typed_half.contains("GProcessable"));
        CHECK(typed_half.contains("stored_results_cnt_"));
        CHECK(typed_half.contains("pre_processing_disabled_"));
        CHECK(typed_half.contains("post_processor_ptr_"));
    }
}
