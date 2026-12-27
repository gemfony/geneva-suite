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

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GConstraint.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GProblemPolicy.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"

namespace Genome = Gem::Geneva::Genome;
using Gem::Geneva::ConstraintCombinerPolicy;
using Gem::Geneva::Individuals::GDoubleSumConstraint;
using Gem::Geneva::Individuals::GDoubleSumGapConstraint;
using Gem::Geneva::Individuals::GSphereConstraint;

namespace {
/** Two double parameters at (3, 4): their norm is 5, their sum 7 */
class GConstraintPoint : public Genome::GGenomeT<GConstraintPoint> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ConstraintTestsPoint";

    GConstraintPoint() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-10., 10.});
        this->setGenome(b.build());
        this->setParameterValues<double>(std::vector<double>{3., 4.});
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/** A constraint violated by the least amount a double can express: its raw level is -min() */
class GBarelyViolated final
  : public Gem::Common::GReflectiveInterfaceT<GBarelyViolated, Genome::GConstraint> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "ConstraintTestsBarelyViolated";

protected:
    double check_(const Genome::GGenome *) const override {
        return -std::numeric_limits<double>::min();
    }
};

/** The distance of one double in [-5, 5) from 1, started at -3 */
class GDistanceFromOne : public Genome::GGenomeT<GDistanceFromOne> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ConstraintTestsDistanceFromOne";

    GDistanceFromOne() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(-3.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double const d = this->parameterValues<double>().front() - 1.;
        return {d * d};
    }
};

/** Holds where the first parameter is not negative; the raw level of a negative one is NaN */
class GRootExists final
  : public Gem::Common::GReflectiveInterfaceT<GRootExists, Genome::GConstraint> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "ConstraintTestsRootExists";

protected:
    double check_(const Genome::GGenome *cp) const override {
        return std::sqrt(cp->parameterValues<double>().front()) / 10.;
    }
};

} // namespace

/******************************************************************************/

TEST_CASE(
    "an individual's constraints are all checked and combined by its setting",
    "[constraint]"
) {
    // Guards against a second constraint replacing the first: a candidate that violates only the
    // first must stay invalid
    GConstraintPoint point;
    CHECK(point.checkConstraints() == 0.); // no constraint: valid

    point.addConstraint(GSphereConstraint(2.5)); // (5 / 2.5)^2 = 4
    point.addConstraint(GSphereConstraint(10.)); // holds
    CHECK(point.checkConstraints() == 4.);

    point.addConstraint(GDoubleSumConstraint(3.5)); // 7 / 3.5 = 2
    CHECK(point.checkConstraints() == 8.);          // MULTIPLY_INVALID, the default
    point.settings().constraint_combiner_policy = ConstraintCombinerPolicy::ADD_INVALID;
    CHECK(point.checkConstraints() == 6.);

    point.clearConstraints();
    CHECK(point.checkConstraints() == 0.);
}

// Guards against a combiner that takes the individual's policy instead of its own, and against an
// individual that refers to the combiner it was given instead of holding a copy of it.
TEST_CASE("a constraint combiner combines its group by a policy of its own", "[constraint]") {
    GConstraintPoint point;
    Genome::GConstraintCombiner combiner;
    combiner.addConstraint(GSphereConstraint(2.5));
    combiner.addConstraint(GDoubleSumConstraint(3.5));
    combiner.setCombinerPolicy(ConstraintCombinerPolicy::ADD_INVALID);
    point.addConstraint(combiner); // the individual's own policy stays MULTIPLY_INVALID
    CHECK(point.checkConstraints() == 6.);

    // The individual holds a copy: a later change of the given combiner does not reach it
    combiner.addConstraint(GSphereConstraint(1.));
    combiner.setCombinerPolicy(ConstraintCombinerPolicy::MULTIPLY_INVALID);
    CHECK(point.checkConstraints() == 6.);
}

// The level a constraint reports decides how an individual's violation is ranked; a constraint has no
// configuration options of its own.
TEST_CASE("a constraint tells whether it is violated and reports its policy", "[constraint]") {
    const GConstraintPoint point;
    double level = 0.;
    const GSphereConstraint violated(2.5); // (5 / 2.5)^2 = 4
    CHECK(violated.isInvalid(&point, level));
    CHECK(level == 4.);
    const GSphereConstraint holds(10.);
    CHECK_FALSE(holds.isInvalid(&point, level));
    CHECK(level < 1.);

    // A constraint has no configuration options of its own: its description adds none
    Gem::Common::GParserBuilder gpb;
    GSphereConstraint described(2.5);
    CHECK_NOTHROW(described.addConfigurationOptions(gpb));
    CHECK(gpb.numberOfFileOptions() == 0);
    CHECK(gpb.numberOfCLOptions() == 0);

    Genome::GConstraintCombiner combiner;
    CHECK(combiner.combinerPolicy() == ConstraintCombinerPolicy::MULTIPLY_INVALID);
    combiner.setCombinerPolicy(ConstraintCombinerPolicy::ADD_INVALID);
    CHECK(combiner.combinerPolicy() == ConstraintCombinerPolicy::ADD_INVALID);
}

// The sum constraints rank a violation by how far the sum lies beyond their constant. Guards against a
// negative constant turning a violation into a level below 1, which counts as valid, and against a
// constant of 0 dividing by zero.
TEST_CASE(
    "the sum constraints report a violation for every sign of their constant",
    "[constraint]"
) {
    const GConstraintPoint point; // the sum of its parameters is 7
    double level = 0.;

    // A positive constant: the level is sum / c, as it always was
    CHECK(GDoubleSumConstraint(3.5).check(&point) == 2.);
    CHECK(GDoubleSumConstraint(10.).check(&point) == 0.);
    CHECK(GDoubleSumGapConstraint(5., 1.).check(&point) == Catch::Approx(1.4));
    CHECK(GDoubleSumGapConstraint(7., 1.).check(&point) == 0.);

    // A negative constant: 7 is not below -1, so the constraint is violated
    CHECK(GDoubleSumConstraint(-1.).isInvalid(&point, level));
    CHECK(level == 9.); // 1 + (7 - (-1)) / 1
    CHECK(GDoubleSumGapConstraint(-10., 1.).isInvalid(&point, level));
    CHECK(level == Catch::Approx(2.7)); // 1 + 17 / 10

    // A negative sum beyond a negative constant: -0.5 is not below -1
    GConstraintPoint negative;
    negative.setParameterValues<double>(std::vector<double>{-0.25, -0.25});
    CHECK(GDoubleSumConstraint(-1.).isInvalid(&negative, level));
    CHECK(level == 1.5); // 1 + (-0.5 - (-1)) / 1

    // A constant of 0: a finite level, scaled by 1
    CHECK(GDoubleSumConstraint(0.).isInvalid(&point, level));
    CHECK(level == 8.);
    CHECK(GDoubleSumGapConstraint(0., 1.).isInvalid(&point, level));
    CHECK(level == 8.);

    // The boundary sum == c belongs to the valid region, for every sign of c
    CHECK(GDoubleSumConstraint(7.).isValid(&point, level));
    CHECK(GDoubleSumConstraint(-0.5).isValid(&negative, level));
    GConstraintPoint zero;
    zero.setParameterValues<double>(std::vector<double>{0.25, -0.25});
    CHECK(GDoubleSumConstraint(0.).isValid(&zero, level));
}

/******************************************************************************/
/**
 * Round-trips a GConstraintCombiner through serialization: its constraints and its policy survive
 * (else a combiner comes back without constraints, silently dropped on the wire and in checkpoints,
 * and the comparison below throws).
 */
TEST_CASE(
    "GConstraintCombiner: serialization preserves the contained constraints",
    "[constraint]"
) {
    Genome::GConstraintCombiner original;
    original.setCombinerPolicy(ConstraintCombinerPolicy::ADD_INVALID); // non-default
    original.addConstraint(GSphereConstraint(2.5));
    original.addConstraint(GDoubleSumConstraint(1.25));

    for(auto const mode :
        {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
        const std::string archived = original.toString(mode);

        Genome::GConstraintCombiner restored;
        restored.fromString(archived, mode);

        CHECK_NOTHROW(restored.compare(
            original,
            Gem::Common::Expectation::EQUALITY,
            Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
        ));
    }
}

/******************************************************************************/
// isFeasible() and invalidity() read what the last evaluation stored; checkConstraints() computes
// the level of the current values without storing it; isValid() is "processed and feasible".
TEST_CASE(
    "feasibility: the stored level against the computed level and a processed valid candidate",
    "[constraint]"
) {
    GConstraintPoint point;
    point.settings().eval_policy = Gem::Geneva::EvaluationPolicy::SIMPLE;
    point.addConstraint(GSphereConstraint(2.5)); // (5 / 2.5)^2 = 4
    point.process();
    CHECK(point.invalidity() == 4.);
    CHECK_FALSE(point.isFeasible());
    CHECK_FALSE(point.isValid());

    point.setParameterValues<double>(std::vector<double>{0.3, 0.4}); // norm 0.5: feasible
    CHECK(point.checkConstraints() < 1.);                            // (0.5 / 2.5)^2
    CHECK_FALSE(point.isFeasible()); // still the level of the last evaluation
    CHECK_THROWS_AS(point.isValid(), Gem::Common::GException); // not processed since

    point.process();
    CHECK(point.isFeasible());
    CHECK(point.isValid());
}

/******************************************************************************/
// Guards against a violation below the precision of 1 counting as valid: 1 + |level| rounds to 1,
// the largest valid level.
TEST_CASE("a constraint violated by a tiny negative level stays violated", "[constraint]") {
    const GBarelyViolated barely;
    const GConstraintPoint point;
    double level = 0.;
    CHECK(barely.isInvalid(&point, level));
    CHECK(level > 1.);

    GConstraintPoint constrained;
    constrained.addConstraint(barely);
    CHECK(constrained.checkConstraints() > 1.);

    // A constraint that allows negative levels takes it as valid
    GBarelyViolated allowed;
    allowed.setAllowNegative(true);
    CHECK_FALSE(allowed.isInvalid(&point, level));
}

/******************************************************************************/

TEST_CASE("a constraint level of NaN is the worst invalid level", "[constraint]") {
    // Guards against a NaN level counting as valid or staying a NaN, and against it becoming the fitness
    // of a candidate under SIGMOID, with which every comparison is false
    constexpr double WORST = std::numeric_limits<double>::max();
    const GDistanceFromOne start;
    double level = 0.;

    SECTION("alone, with negative values allowed or not, and in a combination") {
        GRootExists constraint;
        CHECK_FALSE(constraint.isValid(&start, level));
        CHECK(level == WORST);
        constraint.setAllowNegative(true);
        CHECK(constraint.check(&start) == WORST);

        for(auto const policy :
            {ConstraintCombinerPolicy::MULTIPLY_INVALID, ConstraintCombinerPolicy::ADD_INVALID}) {
            GDistanceFromOne combined;
            combined.settings().constraint_combiner_policy = policy;
            combined.addConstraint(GSphereConstraint(1.)); // 9: violated as well
            combined.addConstraint(GRootExists());
            CHECK(combined.checkConstraints() == WORST);
        }
    }

    SECTION("the fitness under SIGMOID is the worst one, for both directions") {
        for(auto const mode : {Gem::Geneva::MaxMode::MINIMIZE, Gem::Geneva::MaxMode::MAXIMIZE}) {
            GDistanceFromOne ind;
            ind.settings().eval_policy = Gem::Geneva::EvaluationPolicy::SIGMOID;
            ind.settings().max_mode = mode;
            ind.addConstraint(GRootExists());
            ind.process();
            CHECK(ind.transformedFitness() == ind.worstCase());
        }
    }
}

/******************************************************************************/
// A copied policy has constraints of its own: two genomes that shared one would check each other's
TEST_CASE("a problem policy is copied with its settings and its constraints", "[constraint]") {
    GConstraintPoint const point; // norm 5
    Genome::GProblemPolicy original;
    original.settings().sigmoid_scale = 12.;
    original.settings().max_mode = Gem::Geneva::MaxMode::MAXIMIZE;
    original.addConstraint(GSphereConstraint(2.5));
    double const invalidity = original.checkConstraints(point);
    REQUIRE(invalidity == 4.);

    Genome::GProblemPolicy const copy(original);
    Genome::GProblemPolicy assigned;
    assigned.addConstraint(GDoubleSumConstraint(1.)); // replaced
    assigned = original;
    auto const &itself = assigned;
    assigned = itself;
    for(auto const *const policy : {&copy, &std::as_const(assigned)}) {
        CHECK(policy->settings() == original.settings());
        CHECK(policy->checkConstraints(point) == invalidity);
    }

    // The original changes, the copies do not
    original.clearConstraints();
    original.settings().sigmoid_scale = 13.;
    CHECK(original.checkConstraints(point) == 0.);
    for(auto const *const policy : {&copy, &std::as_const(assigned)}) {
        CHECK(policy->hasConstraint());
        CHECK(policy->checkConstraints(point) == invalidity);
        CHECK(policy->settings().sigmoid_scale == 12.);
    }
}

/******************************************************************************/
TEST_CASE("the worst and the best case follow the direction of the problem", "[constraint]") {
    using Gem::Geneva::MaxMode;
    constexpr double LOWEST = std::numeric_limits<double>::lowest();
    constexpr double HIGHEST = std::numeric_limits<double>::max();
    for(auto const &[mode, worst, best] :
        {std::tuple{MaxMode::MINIMIZE, HIGHEST, LOWEST},
         std::tuple{MaxMode::MAXIMIZE, LOWEST, HIGHEST}}) {
        Genome::GProblemPolicy policy;
        policy.settings().max_mode = mode;
        CHECK(policy.worstCase() == worst);
        CHECK(policy.bestCase() == best);
        GConstraintPoint point;
        point.settings().max_mode = mode;
        CHECK(point.worstCase() == worst);
        CHECK(point.bestCase() == best);
    }
}
