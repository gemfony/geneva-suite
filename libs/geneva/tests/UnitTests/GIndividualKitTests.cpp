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
 * @brief The kit of geneva/testing/GIndividualTests.hpp refuses a problem class that keeps state
 * outside its localMembers_(): such a class passes the standard tests, and checkIndividual() fails.
 * The cases that must fail carry the tag [!shouldfail], so that Catch2 counts them as passed exactly
 * when one of their checks fails; a control case runs the same checks on the class without its
 * hidden state and must pass.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <memory>
#include <string_view>
#include <vector>

#include "common/testing/GStandardTests.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/testing/GIndividualTests.hpp"

namespace Gem::Tests::IndividualKit {

using Gem::Geneva::Genome::GGenomeBuilder;
using Gem::Geneva::Genome::GGenomeT;
namespace Genome = Gem::Geneva::Genome;

/******************************************************************************/
/**
 * @brief A problem whose offset is set at its construction and missing from its member list: a copy
 * keeps it, an object loaded from an archive -- what a client evaluates -- has the default 0.
 */
class GHiddenOffsetProblem final : public GGenomeT<GHiddenOffsetProblem> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GHiddenOffsetProblem";

    /** @brief Two doubles in [-5, 5], both starting at 1 @param offset Added to the result */
    explicit GHiddenOffsetProblem(double offset = 0.)
      : offset_(offset) {
        GGenomeBuilder builder;
        builder.add<double>(2, Genome::Bounds{-5., 5.}).init(1.);
        this->setGenome(builder.build());
    }

protected:
    /** @brief x^2 + y^2 + offset @return The single criterion */
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const [x, y] = this->parameterValues<double, 2>();
        return {x * x + y * y + offset_};
    }

private:
    double offset_; ///< Kept outside localMembers_()
};

/******************************************************************************/
/**
 * @brief A problem that counts its evaluations in a member outside its member list and lets the
 * count enter its result, as a cache that is read before it is filled would.
 */
class GCountingProblem final : public GGenomeT<GCountingProblem> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GCountingProblem";

    /** @brief Two doubles in [-5, 5], both starting at 1 */
    GCountingProblem() {
        GGenomeBuilder builder;
        builder.add<double>(2, Genome::Bounds{-5., 5.}).init(1.);
        this->setGenome(builder.build());
    }

protected:
    /** @brief x^2 + y^2 + the number of earlier evaluations @return The single criterion */
    std::vector<double> evaluate() const override {
        auto const [x, y] = this->parameterValues<double, 2>();
        return {x * x + y * y + static_cast<double>(n_evaluations_++)};
    }

private:
    /**
     * Kept outside localMembers_(); mutable: bookkeeping that evaluate() writes, no part of the
     * problem
     */
    mutable std::size_t n_evaluations_ = 0;
};

/******************************************************************************/
/** @brief A problem with an offset of 1, which an archive loses */
std::shared_ptr<GHiddenOffsetProblem> offsetOne() {
    return std::make_shared<GHiddenOffsetProblem>(1.);
}

} /* namespace Gem::Tests::IndividualKit */

using Gem::Tests::IndividualKit::GCountingProblem;
using Gem::Tests::IndividualKit::GHiddenOffsetProblem;
using Gem::Tests::IndividualKit::offsetOne;

/******************************************************************************/
// What the standard tests and the parts of the kit that need no second evaluation see: nothing wrong.
TEST_CASE("A class with a hidden offset passes the standard tests", "[geneva][individual-kit]") {
    Gem::Common::Testing::checkRoundTrips<GHiddenOffsetProblem>();
    Gem::Geneva::Testing::GIndividualCheckSettings<GHiddenOffsetProblem> const settings{
        .make_individual = offsetOne
    };
    Gem::Geneva::Testing::testRegisteredForArchives<GHiddenOffsetProblem>();
    Gem::Geneva::Testing::testEvaluation<GHiddenOffsetProblem>(settings);
    Gem::Geneva::Testing::testRandomInitInsideBounds<GHiddenOffsetProblem>(settings);
}

/******************************************************************************/
// The control of the [!shouldfail] cases below: the same class, with an offset of 0 that an archive
// keeps, passes every check of the kit. A kit that failed for a reason of its own would fail here too,
// so the cases below fail because of the hidden offset, not because the kit is broken.
TEST_CASE("A class without a hidden offset passes the kit", "[geneva][individual-kit]") {
    Gem::Geneva::Testing::testCopiesEvaluateAlike<GHiddenOffsetProblem>({});
    Gem::Geneva::Testing::testEvaluation<GHiddenOffsetProblem>({});
    Gem::Geneva::Testing::checkIndividual<GHiddenOffsetProblem>();
}

/******************************************************************************/
// Guards against a kit that compares a copy with itself, or only clones, and so never sees state that
// an archive loses.
TEST_CASE(
    "A class with a hidden offset fails the check of its copies",
    "[geneva][individual-kit][!shouldfail]"
) {
    Gem::Geneva::Testing::testCopiesEvaluateAlike<GHiddenOffsetProblem>(
        {.make_individual = offsetOne}
    );
}

TEST_CASE(
    "A class with a hidden offset fails checkIndividual",
    "[geneva][individual-kit][!shouldfail]"
) {
    Gem::Geneva::Testing::checkIndividual<GHiddenOffsetProblem>({.make_individual = offsetOne});
}

/******************************************************************************/
// What the standard tests cannot see: state that changes with each evaluation round-trips like any
// other, so only a second evaluation tells (the case below).
TEST_CASE(
    "A class that counts its evaluations passes the standard tests",
    "[geneva][individual-kit]"
) {
    Gem::Common::Testing::checkRoundTrips<GCountingProblem>();
}

// Guards against a kit that evaluates each object once and so never sees a result that depends on
// how often the object was evaluated.
TEST_CASE(
    "A class that counts its evaluations fails the check of repeated evaluations",
    "[geneva][individual-kit][!shouldfail]"
) {
    Gem::Geneva::Testing::testEvaluation<GCountingProblem>({});
}

TEST_CASE(
    "A class that counts its evaluations fails checkIndividual",
    "[geneva][individual-kit][!shouldfail]"
) {
    Gem::Geneva::Testing::checkIndividual<GCountingProblem>();
}

/******************************************************************************/
