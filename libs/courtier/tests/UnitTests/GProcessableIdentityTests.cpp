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
class TwoResultItem final : public GProcessingContainerT<TwoResultItem, double> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::access;

    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archive_named_base<GProcessingContainerT<TwoResultItem, double>>(
            ar,
            "GProcessingContainerT_TwoResultItem",
            *this
        );
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief Two result slots; due for processing */
    TwoResultItem()
      : GProcessingContainerT<TwoResultItem, double>(2) {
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
class IdlePostProcessor final
  : public Gem::Common::GReflectiveInterfaceT<
        IdlePostProcessor,
        Gem::Common::GSerializableFunctionObjectT<TwoResultItem>> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

public:
    /** @brief The class name, consumed by the generated name_() and compare token. */
    static constexpr std::string_view class_name = "IdlePostProcessor";
    IdlePostProcessor() = default;

protected:
    /** @brief No members of its own @return An empty tuple */
    template <typename self_type>
    auto localMembers_(this self_type & /*self*/) {
        return std::make_tuple();
    }

    bool process_(TwoResultItem & /*p*/) override {
        return true;
    }
};

} // namespace Gem::Tests

GEM_REGISTER_ARCHIVABLE(Gem::Tests::IdlePostProcessor) // NOLINT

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
    CHECK(a.getSubmissionUuid() != b.getSubmissionUuid());

    // COPY CONSTRUCTION == a new individual (offspring / refill) -> a FRESH id, not the source's.
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization): the copy construction is what is checked
    const GSimpleContainer copy(a);
    CHECK(copy.getSubmissionUuid() != a.getSubmissionUuid());

    // COPY ASSIGNMENT (the load(other) path) -> the target KEEPS its own lineage.
    const auto b_id_before = b.getSubmissionUuid();
    b = a;
    CHECK(b.getSubmissionUuid() == b_id_before);
    CHECK(b.getSubmissionUuid() != a.getSubmissionUuid());

    // SERIALIZED ROUND-TRIP (wire / checkpoint) -> the id is PRESERVED (a deserialized object is first
    // default-constructed with a fresh id, then the archived value overwrites it).
    std::string blob;
    {
        Gem::Weft::GBinaryOArchive oa;
        oa &Gem::Weft::make_nvp("item", a);
        blob = oa.str();
    }
    GSimpleContainer restored(0);
    REQUIRE(restored.getSubmissionUuid() != a.getSubmissionUuid()); // distinct before the load
    {
        Gem::Weft::GBinaryIArchive ia(blob);
        ia &Gem::Weft::make_nvp("item", restored);
    }
    CHECK(restored.getSubmissionUuid() == a.getSubmissionUuid());

    // setSubmissionUuid() restores a chosen identity onto a fresh clone -- the mechanism by which a copy
    // stands in for the item it represents.
    GSimpleContainer retention(copy); // a fresh id
    REQUIRE(retention.getSubmissionUuid() != a.getSubmissionUuid());
    retention.setSubmissionUuid(a.getSubmissionUuid());
    CHECK(retention.getSubmissionUuid() == a.getSubmissionUuid());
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
        oa &Gem::Weft::make_nvp("item", a);
        blob = oa.str();
    }
    GSimpleContainer restored(0);
    {
        Gem::Weft::GBinaryIArchive ia(blob);
        ia &Gem::Weft::make_nvp("item", restored);
    }
    CHECK(restored.isSubstitutable());

    // The submitter sets the mark again.
    a.setSubstitutable(true);
    CHECK(a.isSubstitutable());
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
    using Gem::Tests::IdlePostProcessor;
    using Gem::Tests::TwoResultItem;

    TwoResultItem a;
    a.registerPostProcessor(std::make_shared<IdlePostProcessor>());
    a.vetoPostProcessing(true);
    (void)a.process();
    REQUIRE(a.is_processed());
    REQUIRE(a.getStoredResult(0) == 1.5);
    REQUIRE(a.getStoredResult(1) == -2.25);

    const auto check = [&a](const TwoResultItem &restored) {
        CHECK(restored.is_processed());
        CHECK(restored.numberOfResults() == 2);
        CHECK(restored.getStoredResult(0) == a.getStoredResult(0));
        CHECK(restored.getStoredResult(1) == a.getStoredResult(1));
        CHECK(restored.mayBePreProcessed());
        CHECK_FALSE(restored.mayBePostProcessed());
        REQUIRE(restored.postProcessor() != nullptr);
        CHECK(restored.postProcessor() != a.postProcessor()); // its own copy
    };

    SECTION("binary") {
        Gem::Weft::GBinaryOArchive oa;
        oa &Gem::Weft::make_nvp("item", a);
        TwoResultItem restored;
        Gem::Weft::GBinaryIArchive ia(oa.str());
        ia &Gem::Weft::make_nvp("item", restored);
        check(restored);
    }

    SECTION("JSON") {
        Gem::Weft::GJsonOArchive oa;
        oa &Gem::Weft::make_nvp("item", a);
        const std::string text = oa.str();
        TwoResultItem restored;
        Gem::Weft::GJsonIArchive ia(text);
        ia &Gem::Weft::make_nvp("item", restored);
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
