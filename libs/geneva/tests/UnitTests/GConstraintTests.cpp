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

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GConstraint.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"

namespace Genome = Gem::Geneva::Genome;
using Gem::Geneva::validityCheckCombinerPolicy;
using Gem::Geneva::Individuals::GDoubleSumConstraint;
using Gem::Geneva::Individuals::GSphereConstraint;

namespace {
/** Two double parameters at (3, 4): their norm is 5, their sum 7 */
class ConstraintPoint : public Genome::GGenomeT<ConstraintPoint> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "ConstraintTestsPoint";

    ConstraintPoint() {
        Genome::GGenomeBuilder b;
        b.addDoubles(2, Genome::Bounds{-10., 10.});
        this->setGenome(b.build());
        this->setParameterValues<double>(std::vector<double>{3., 4.});
    }

protected:
    std::vector<double> evaluate() override {
        return {0.};
    }
};

/** The combined validity level of the point's constraints @return The level */
double levelOf(ConstraintPoint const &point) {
    double level = -1.;
    point.fulfillsConstraints(level);
    return level;
}
} // namespace

/******************************************************************************/

TEST_CASE(
    "an individual's constraints are all checked and combined by its setting",
    "[constraint]"
) {
    // Guards against a second constraint replacing the first: a candidate that violates only the
    // first must stay invalid
    ConstraintPoint point;
    double level = 0.;
    CHECK(point.fulfillsConstraints(level)); // no constraint: valid
    CHECK(level == 0.);

    point.addConstraint(std::make_shared<GSphereConstraint>(2.5)); // (5 / 2.5)^2 = 4
    point.addConstraint(std::make_shared<GSphereConstraint>(10.)); // holds
    CHECK_FALSE(point.fulfillsConstraints(level));
    CHECK(level == 4.);

    point.addConstraint(std::make_shared<GDoubleSumConstraint>(3.5)); // 7 / 3.5 = 2
    CHECK(levelOf(point) == 8.); // MULTIPLYINVALID, the default
    point.settings().constraint_combiner_policy = validityCheckCombinerPolicy::ADDINVALID;
    CHECK(levelOf(point) == 6.);

    point.clearConstraints();
    CHECK(point.fulfillsConstraints(level));
    CHECK(level == 0.);
}

TEST_CASE("a constraint combiner combines its group by a policy of its own", "[constraint]") {
    ConstraintPoint point;
    auto const combiner = std::make_shared<Genome::GConstraintCombiner>();
    combiner->addConstraint(std::make_shared<GSphereConstraint>(2.5));
    combiner->addConstraint(std::make_shared<GDoubleSumConstraint>(3.5));
    combiner->setCombinerPolicy(validityCheckCombinerPolicy::ADDINVALID);
    point.addConstraint(combiner); // the individual's own policy stays MULTIPLYINVALID
    CHECK(levelOf(point) == 6.);
    CHECK_THROWS(combiner->addConstraint(nullptr));
    CHECK_THROWS(point.addConstraint(nullptr));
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
    original.setCombinerPolicy(validityCheckCombinerPolicy::ADDINVALID); // non-default
    original.addConstraint(std::make_shared<GSphereConstraint>(2.5));
    original.addConstraint(std::make_shared<GDoubleSumConstraint>(1.25));

    for(auto const mode :
        {Gem::Common::serializationMode::GEM_BINARY, Gem::Common::serializationMode::GEM_JSON}) {
        const std::string archived = original.toString(mode);

        Genome::GConstraintCombiner restored;
        restored.fromString(archived, mode);

        CHECK_NOTHROW(restored.compare(
            original,
            Gem::Common::expectation::EQUALITY,
            Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
        ));
    }
}
