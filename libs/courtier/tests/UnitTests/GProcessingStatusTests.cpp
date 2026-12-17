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
 * @brief Regression tests for the GProcessingContainerT<>::process() status contract.
 *
 * Pins the error-status lifecycle: an error flagged from inside the user's process_()
 * implementation (via GProcessable::force_set_error) must survive as ERROR_FLAGGED and
 * cause process() to raise a GProcessingException -- it must NOT be clobbered by the
 * terminal PROCESSED assignment: an unconditional `processing_status_ = PROCESSED` would
 * silently convert error-flagged items into successfully processed ones. Post-processing must be
 * skipped for an error-flagged item (a post-processor refines an already-evaluated,
 * CLEAN item).
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <sstream>
#include <string>
#include <vector>

#include "common/GSerializableFunctionObjectT.hpp"
#include "common/testing/GStandardTests.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GProcessingContainerT.hpp"
#include "courtier/mpi/GMPICascadeConfig.hpp"
#include "courtier/transport/GPeerI.hpp"

using namespace Gem::Courtier;

namespace {

/******************************************************************************/
/**
 * A minimal processing container whose process_() behaviour is selectable:
 * succeed with a fixed result, flag a user error, or throw.
 */
class GStatusProbeContainer : public GProcessingContainerT<GStatusProbeContainer, double> {
    ///////////////////////////////////////////////////////////////////////

    friend struct Gem::Weft::GAccess;
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamedBase<GProcessingContainerT<GStatusProbeContainer, double>>(
            ar,
            "GProcessingContainerT_StatusProbeContainer",
            *this
        );
    }
    ///////////////////////////////////////////////////////////////////////

public:
    enum class Mode {
        SUCCEED,
        FLAG_ERROR,
        THROW
    };

    explicit GStatusProbeContainer(Mode mode)
      : mode_(mode) {
        this->mark_as_due_for_processing();
    }
    GStatusProbeContainer() = default; // deserialization only

private:
    void process_([[maybe_unused]] const std::vector<double> &res_vec) final {
        switch(mode_) {
        case Mode::SUCCEED:
            this->registerResult(0, 42.);
            break;
        case Mode::FLAG_ERROR:
            this->force_set_error("GStatusProbeContainer: user-flagged error\n");
            break;
        case Mode::THROW:
            throw std::runtime_error("GStatusProbeContainer: thrown from process_()");
        }
    }

    Mode mode_ = Mode::SUCCEED;
};

/******************************************************************************/
/** A post-processor that records whether it was invoked (observation only, not serialized). */
class GRecordingPostProcessor
  : public Gem::Common::GSerializableFunctionObjectT<GStatusProbeContainer> {
public:
    explicit GRecordingPostProcessor(bool *hit)
      : hit_(hit) {
    }
    GRecordingPostProcessor() = default;

protected:
    bool process_([[maybe_unused]] GStatusProbeContainer &p) override {
        if(hit_ != nullptr) {
            *hit_ = true;
        }
        return true;
    }

private:
    [[nodiscard]] GRecordingPostProcessor *clone_() const override {
        return new GRecordingPostProcessor(*this);
    }

    bool *hit_ = nullptr;
};

} // namespace

/******************************************************************************/
TEST_CASE("GProcessingContainerT::process(): clean run ends PROCESSED", "[proc][status]") {
    GStatusProbeContainer c(GStatusProbeContainer::Mode::SUCCEED);
    REQUIRE(c.is_due_for_processing());

    CHECK_NOTHROW(c.process());
    CHECK(c.is_processed());
    CHECK_FALSE(c.has_errors());
    CHECK(c.storedResult() == 42.);
}

/******************************************************************************/
TEST_CASE(
    "GProcessingContainerT::process(): an error flagged inside process_ survives as ERROR_FLAGGED",
    "[proc][status]"
) {
    GStatusProbeContainer c(GStatusProbeContainer::Mode::FLAG_ERROR);
    REQUIRE(c.is_due_for_processing());

    // The user-flagged error must abort processing with a processing exception ...
    CHECK_THROWS_AS(c.process(), GProcessingException);

    // ... and must NOT have been clobbered into PROCESSED by the terminal status assignment
    CHECK(c.has_errors());
    CHECK(c.processingStatus() == ProcessingStatus::ERROR_FLAGGED);
    CHECK_FALSE(c.is_processed());

    // An error-flagged item exposes no results
    CHECK_THROWS(c.storedResult());
}

/******************************************************************************/
TEST_CASE(
    "GProcessingContainerT::process(): an exception from process_ surfaces as EXCEPTION_CAUGHT",
    "[proc][status]"
) {
    GStatusProbeContainer c(GStatusProbeContainer::Mode::THROW);
    REQUIRE(c.is_due_for_processing());

    CHECK_THROWS_AS(c.process(), GProcessingException);
    CHECK(c.has_errors());
    CHECK(c.processingStatus() == ProcessingStatus::EXCEPTION_CAUGHT);
}

/******************************************************************************/
TEST_CASE(
    "GProcessingContainerT::process(): post-processing runs on clean items only",
    "[proc][status]"
) {
    // Clean item: the registered post-processor is invoked
    bool hit_on_success = false;
    GStatusProbeContainer ok(GStatusProbeContainer::Mode::SUCCEED);
    ok.registerPostProcessor(std::make_shared<GRecordingPostProcessor>(&hit_on_success));
    CHECK_NOTHROW(ok.process());
    CHECK(hit_on_success);

    // Error-flagged item: post-processing is skipped (it refines an already-evaluated, clean item)
    bool hit_on_error = false;
    GStatusProbeContainer bad(GStatusProbeContainer::Mode::FLAG_ERROR);
    bad.registerPostProcessor(std::make_shared<GRecordingPostProcessor>(&hit_on_error));
    CHECK_THROWS_AS(bad.process(), GProcessingException);
    CHECK_FALSE(hit_on_error);
    CHECK(bad.processingStatus() == ProcessingStatus::ERROR_FLAGGED);
}

/******************************************************************************/
// The size check of markAsProcessedWith() runs in every build, not only in Debug builds, so a
// result vector of the wrong size cannot be stored unnoticed.
TEST_CASE(
    "GProcessingContainerT::markAsProcessedWith(): a result vector of the wrong size throws",
    "[proc][status]"
) {
    GStatusProbeContainer c(GStatusProbeContainer::Mode::SUCCEED);
    CHECK_THROWS_AS(c.markAsProcessedWith({1., 2.}), Gem::Common::GException);
    CHECK(c.is_due_for_processing());
    CHECK_NOTHROW(c.markAsProcessedWith({3.}));
    CHECK(c.is_processed());
}

/******************************************************************************/
// An item that is set due again (a retry of a failed evaluation) forgets what was observed of the
// failed external program of its earlier attempt, as it forgets that attempt's error text. Guards
// against a retry whose own report carries the exit code and signal of the attempt before it.
TEST_CASE(
    "GProcessable::set_processing_status(): a retry forgets the earlier program failure",
    "[proc][status]"
) {
    GStatusProbeContainer c(GStatusProbeContainer::Mode::FLAG_ERROR);
    CHECK_THROWS_AS(c.process(), GProcessingException);
    GProcessingOutcome failed = c.processingOutcome();
    failed.program_exit_code = 3;
    failed.program_signal = 9;
    failed.program_output_tail = "the end of its output";
    c.applyProcessingOutcome(failed);
    REQUIRE(c.processingOutcome().program_exit_code == 3);

    c.set_processing_status(ProcessingStatus::DO_PROCESS);
    const GProcessingOutcome retried = c.processingOutcome();
    CHECK(retried.error_descriptions.empty());
    CHECK_FALSE(retried.program_exit_code.has_value());
    CHECK_FALSE(retried.program_signal.has_value());
    CHECK(retried.program_output_tail.empty());
}

/******************************************************************************/
// The names of courtier's enums (gem_enum_names()): every name is pinned, as logs and messages quote
// them, and each name leads back to its value.
TEST_CASE("courtier's enums: every value has its name", "[proc][status][names]") {
    using Gem::Common::Testing::checkEnumNames;
    using Gem::Courtier::Consumers::GPeerClose;
    using Gem::Courtier::Consumers::GPeerEnd;
    checkEnumNames<ProcessingStatus>(
        {{ProcessingStatus::UNPROCESSED, "UNPROCESSED"},
         {ProcessingStatus::DO_PROCESS, "DO_PROCESS"},
         {ProcessingStatus::PROCESSED, "PROCESSED"},
         {ProcessingStatus::EXCEPTION_CAUGHT, "EXCEPTION_CAUGHT"},
         {ProcessingStatus::ERROR_FLAGGED, "ERROR_FLAGGED"}}
    );
    checkEnumNames<GFrameKind>(
        {{GFrameKind::NONE, "NONE"},
         {GFrameKind::PULL, "PULL"},
         {GFrameKind::WORK, "WORK"},
         {GFrameKind::RESULT, "RESULT"},
         {GFrameKind::HELLO, "HELLO"}}
    );
    checkEnumNames<RunState>(
        {{RunState::INIT, "INIT"}, {RunState::RUN, "RUN"}, {RunState::FINALLY, "FINALLY"}}
    );
    checkEnumNames<ProcessRole>(
        {{ProcessRole::SUBMITTER, "SUBMITTER"},
         {ProcessRole::CLIENT, "CLIENT"},
         {ProcessRole::BYSTANDER, "BYSTANDER"}}
    );
    checkEnumNames<GMPICascadeLayout>(
        {{GMPICascadeLayout::SUBMITTER_AND_GROUPS, "SUBMITTER_AND_GROUPS"},
         {GMPICascadeLayout::GROUPS_ONLY, "GROUPS_ONLY"}}
    );
    checkEnumNames<GPeerEnd>(
        {{GPeerEnd::CLOSED_HERE, "CLOSED_HERE"},
         {GPeerEnd::CLOSED_THERE, "CLOSED_THERE"},
         {GPeerEnd::SILENT, "SILENT"},
         {GPeerEnd::FAILED, "FAILED"}}
    );
    checkEnumNames<GPeerClose>(
        {{GPeerClose::NORMAL, "NORMAL"},
         {GPeerClose::ERROR, "ERROR"},
         {GPeerClose::RUN_ENDED, "RUN_ENDED"}}
    );

    std::ostringstream status;
    status << ProcessingStatus::EXCEPTION_CAUGHT;
    CHECK(status.str() == "ProcessingStatus::EXCEPTION_CAUGHT");
    // A status is read as its number; a number that is no status fails the stream (guards against
    // a number outside the table becoming a status that does not exist)
    std::istringstream known("2");
    auto read = ProcessingStatus::UNPROCESSED;
    CHECK(static_cast<bool>(known >> read));
    CHECK(read == ProcessingStatus::PROCESSED);
    std::istringstream unknown("9");
    CHECK_FALSE(static_cast<bool>(unknown >> read));
    CHECK(read == ProcessingStatus::PROCESSED);
    const GStatusProbeContainer c(GStatusProbeContainer::Mode::SUCCEED);
    CHECK(c.processingStatusAsStr() == "DO_PROCESS");
}
