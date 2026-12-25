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
 ********************************************************************************/

/**
 * @file
 * @brief Tests of the neural-network training data (trainingSet / GNetworkData): safe
 * self-assignment, copies that are deep and keep all state (init_range_), the on-disk and archive
 * round trips, compare(), the figure of the data, and the generators of training data (hyper-cube,
 * hyper-sphere, axis-centric, sine) with what each promises of its points and the architectures it
 * refuses. A red names the part of the training data that a network would be trained on wrongly.
 */

#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "GNeuralNetworkTestData.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/individuals/GNeuralNetworkIndividual.hpp"
#include "weft/GBinaryArchive.hpp"
#include "weft/GJsonArchive.hpp"

using Catch::Approx;
using Gem::Geneva::Individuals::GNetworkData;
using Gem::Geneva::Individuals::GNeuralNetworkIndividual;
using Gem::Geneva::Individuals::TrainingSet;

namespace {

/** @brief Builds a small, fully populated training-data object for the tests. */
GNetworkData makeSampleData() {
    GNetworkData n_d(3); // three training-set slots
    n_d.push_back(2);    // network geometry: 2 input nodes ...
    n_d.push_back(1);    // ... and 1 output node
    for(std::size_t pos = 0; pos < 3; pos++) {
        auto t_s = std::make_unique<TrainingSet>(2, 1);
        t_s->input[0] = 0.25 + static_cast<double>(pos);
        t_s->input[1] = 0.50 + static_cast<double>(pos);
        t_s->output[0] = (pos % 2 == 0) ? 0.99 : 0.01;
        n_d.addTrainingSet(std::move(t_s), pos);
    }
    n_d.setInitRange({{-1., 1.}, {-2., 2.}});
    return n_d;
}

} // namespace

TEST_CASE("trainingSet: copy is deep and self-assignment is safe", "[individuals][nn]") {
    TrainingSet t_s(2, 1);
    t_s.input[0] = 1.;
    t_s.input[1] = 2.;
    t_s.output[0] = 3.;

    TrainingSet copy(t_s);
    copy.input[0] = 42.; // must not write through to the original
    CHECK(t_s.input[0] == 1.);
    CHECK(copy.n_input_nodes == 2);
    CHECK(copy.output[0] == 3.);

    // Self-assignment is safe
    TrainingSet const &self = t_s;
    t_s = self;
    CHECK(t_s.input[0] == 1.);
    CHECK(t_s.input[1] == 2.);
    CHECK(t_s.output[0] == 3.);
}

TEST_CASE("networkData: copy and assignment are deep and complete", "[individuals][nn]") {
    const GNetworkData n_d = makeSampleData();

    // Copy construction: deep training sets, geometry and init range all travel
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization): the copy constructor is under test
    GNetworkData const copy(n_d);
    CHECK(copy.nInputNodes() == 2);
    CHECK(copy.nOutputNodes() == 1);
    REQUIRE(copy.initRangeSet()); // a copy keeps init_range_
    CHECK(copy.getInitRange() == n_d.getInitRange());
    const auto *const orig_set = n_d.trainingSet(0);
    const auto *const copied_set = copy.trainingSet(0);
    REQUIRE(orig_set != nullptr);
    REQUIRE(copied_set != nullptr);
    CHECK(copied_set != orig_set);                             // distinct objects ...
    CHECK(copied_set->input[0] == Approx(orig_set->input[0])); // ... same values

    // Assignment: same guarantees, plus self-assignment safety
    GNetworkData assigned(1);
    assigned = n_d;
    REQUIRE(assigned.initRangeSet());
    CHECK(assigned.trainingSet(2) != nullptr);
    GNetworkData const &self = assigned;
    assigned = self;
    CHECK(assigned.trainingSet(2) != nullptr);
    CHECK(assigned.getInitRange() == n_d.getInitRange());
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent disk round-trip test: save/load/remove plus the per-training-set verification loop over the SAME loaded object
TEST_CASE("networkData: disk round-trip preserves all data", "[individuals][nn]") {
    const GNetworkData n_d = makeSampleData();

    const std::string file =
        (Gem::Common::Testing::processScratchPath("geneva-nn-data-roundtrip.json")).string();
    n_d.saveToDisk(file);
    GNetworkData const loaded(file);
    std::filesystem::remove(file);

    CHECK(loaded.nInputNodes() == 2);
    CHECK(loaded.nOutputNodes() == 1);
    REQUIRE(loaded.initRangeSet());
    CHECK(loaded.getInitRange() == n_d.getInitRange());
    for(std::size_t pos = 0; pos < 3; pos++) {
        const auto *const t_s = loaded.trainingSet(pos);
        REQUIRE(t_s != nullptr);
        CHECK(t_s->input[0] == Approx(0.25 + static_cast<double>(pos)));
        CHECK(t_s->input[1] == Approx(0.50 + static_cast<double>(pos)));
    }
    CHECK(loaded.nTrainingSets() == 3);
    CHECK_THROWS_AS(loaded.trainingSet(3), Gem::Common::GException);
}

// The GArchive codecs (binary + JSON) round-trip the same training data as the disk path. This covers
// the archive-generic serialize: the value vectors via
// archiveNamed, the GValueContainerT<size_t> geometry base slice, and the std::vector<unique_ptr<
// trainingSet>> whose concrete (non-polymorphic) elements reconstruct element-wise through the
// concrete-pointer path -- the std::vectors serialized directly, with no makeArray, explicit count or
// bounds limit. (The training data never crosses the wire -- it is rebuilt from nnTrainingDataStore()
// on individual load -- so this exercises the disk-persistence port specifically.)
TEST_CASE(
    "networkData: GArchive binary + JSON codecs round-trip all data",
    "[individuals][nn][garchive]"
) {
    const GNetworkData n_d = makeSampleData();

    auto const verify = [&](const GNetworkData &loaded) {
        CHECK(loaded.nInputNodes() == 2);
        CHECK(loaded.nOutputNodes() == 1);
        REQUIRE(loaded.initRangeSet());
        CHECK(loaded.getInitRange() == n_d.getInitRange());
        for(std::size_t pos = 0; pos < 3; pos++) {
            const auto *const t_s = loaded.trainingSet(pos);
            REQUIRE(t_s != nullptr);
            CHECK(t_s->input[0] == Approx(0.25 + static_cast<double>(pos)));
            CHECK(t_s->input[1] == Approx(0.50 + static_cast<double>(pos)));
            CHECK(t_s->output[0] == Approx((pos % 2 == 0) ? 0.99 : 0.01));
        }
        CHECK(loaded.nTrainingSets() == 3);
        CHECK_THROWS_AS(loaded.trainingSet(3), Gem::Common::GException);
    };

    // Binary codec.
    {
        Gem::Weft::GBinaryOArchive oa;
        oa &Gem::Weft::makeNvp("nd", n_d);
        GNetworkData loaded(0);
        Gem::Weft::GBinaryIArchive ia(oa.str());
        ia &Gem::Weft::makeNvp("nd", loaded);
        verify(loaded);
    }
    // JSON codec.
    {
        Gem::Weft::GJsonOArchive oa;
        oa &Gem::Weft::makeNvp("nd", n_d);
        GNetworkData loaded(0);
        Gem::Weft::GJsonIArchive ia(oa.str());
        ia &Gem::Weft::makeNvp("nd", loaded);
        verify(loaded);
    }
}

// compare() covers what is serialized, not only the geometry and the number of training-set slots:
// two GNetworkData with different initialization ranges differ. compare() and serialize() take
// their members from one list, localMembers_().
TEST_CASE("networkData: compare covers what is serialized", "[individuals][nn]") {
    using Gem::Common::Expectation;
    const GNetworkData n_d = makeSampleData();
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization): the copy constructor is under test
    const GNetworkData copy(n_d);
    CHECK_NOTHROW(n_d.compare(copy, Expectation::EQUALITY, 0.));
    CHECK_THROWS_AS(
        n_d.compare(copy, Expectation::INEQUALITY, 0.),
        Gem::Common::GExpectationViolation
    );

    GNetworkData other_range(n_d);
    other_range.setInitRange({{-1., 1.}, {-3., 3.}});
    CHECK_THROWS_AS(
        n_d.compare(other_range, Expectation::EQUALITY, 0.),
        Gem::Common::GExpectationViolation
    );
    CHECK_NOTHROW(n_d.compare(other_range, Expectation::INEQUALITY, 0.));

    GNetworkData other_geometry(n_d);
    other_geometry.push_back(1);
    CHECK_THROWS_AS(
        n_d.compare(other_geometry, Expectation::EQUALITY, 0.),
        Gem::Common::GExpectationViolation
    );
}

// compare() checks the contents of the training sets, not only their number: the training sets are
// in the compared members, and a pointer to a trainingSet is compared through
// trainingSet::compare().
TEST_CASE("networkData: compare checks the contents of the training sets", "[individuals][nn]") {
    using Gem::Common::Expectation;
    const GNetworkData n_d = makeSampleData();

    GNetworkData other_sets(n_d);
    auto t_s = std::make_unique<TrainingSet>(2, 1);
    t_s->input[0] = 7.;
    t_s->input[1] = 8.;
    t_s->output[0] = 0.5;
    other_sets.addTrainingSet(std::move(t_s), 1); // same number of sets, one with other contents
    CHECK_THROWS_AS(
        n_d.compare(other_sets, Expectation::EQUALITY, 0.),
        Gem::Common::GExpectationViolation
    );
    CHECK_NOTHROW(n_d.compare(other_sets, Expectation::INEQUALITY, 0.));

    // A deep copy holds other trainingSet objects with the same contents: equal
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization): the copy constructor is under test
    const GNetworkData copy(n_d);
    CHECK_NOTHROW(n_d.compare(copy, Expectation::EQUALITY, 0.));
}

// Training sets of different sizes differ (the element loops of trainingSet::compare() read past the
// end of the shorter one)
TEST_CASE("trainingSet: compare refuses sets of different sizes", "[individuals][nn]") {
    using Gem::Common::Expectation;
    TrainingSet const small(1, 1);
    TrainingSet const large(3, 2);
    CHECK_THROWS_AS(
        small.compare(large, Expectation::EQUALITY, 0.),
        Gem::Common::GExpectationViolation
    );
    CHECK_THROWS_AS(
        large.compare(small, Expectation::EQUALITY, 0.),
        Gem::Common::GExpectationViolation
    );
    CHECK_NOTHROW(large.compare(small, Expectation::INEQUALITY, 0.));
}

// The generator reports the range of all its inputs (+-3 radius), not that of one point: the figure
// of the network's output (GNeuralNetworkIndividual::outputPlot()) shows the whole input space of
// the data.
TEST_CASE("Hyper-sphere data report the range of their inputs", "[individuals][nn]") {
    const double radius = 0.5;
    const std::size_t n_sets = 200;
    const auto n_d =
        GNeuralNetworkIndividual::createHyperSphereNetworkData({2, 4, 1}, n_sets, radius);

    REQUIRE(n_d->initRangeSet());
    const auto range = n_d->getInitRange();
    REQUIRE(range.size() == 2);
    for(const auto &[lower, upper] : range) {
        CHECK(lower == Approx(-3. * radius));
        CHECK(upper == Approx(3. * radius));
    }
    for(std::size_t pos = 0; pos < n_sets; pos++) {
        const auto *const t_s = n_d->trainingSet(pos);
        REQUIRE(t_s != nullptr);
        for(std::size_t dim = 0; dim < 2; dim++) {
            CHECK(t_s->input[dim] >= std::get<0>(range[dim]));
            CHECK(t_s->input[dim] <= std::get<1>(range[dim]));
        }
    }
}

// The figure of the training data is drawn through dietrich, so its frame holds every point (the
// hyper-sphere data reach +-1.5, beyond a fixed axis range of +-1): its data description holds
// every training set, one series per side of 0.5 of
// the desired output, and the frame of a 2-d graph is set by the data.
TEST_CASE("The figure of the training data holds every training set", "[individuals][nn]") {
    const auto series =
        Gem::Geneva::Individuals::Testing::seriesOf(makeSampleData().trainingDataPlot());

    // makeSampleData(): set 1 has the desired output 0.01, sets 0 and 2 have 0.99
    REQUIRE(series.size() == 2);
    CHECK(series[0].kind == "GRAPH_2D");
    CHECK(series[0].name.contains("desired output < 0.5"));
    CHECK(series[1].name.contains("desired output >= 0.5"));
    REQUIRE(series[0].rows.size() == 1);
    CHECK(series[0].rows[0] == std::vector<double>{1.25, 1.50});
    REQUIRE(series[1].rows.size() == 2);
    CHECK(series[1].rows[0] == std::vector<double>{0.25, 0.50});
    CHECK(series[1].rows[1] == std::vector<double>{2.25, 2.50});

    // A side without training sets is left out instead of drawn empty
    GNetworkData one_sided(1);
    one_sided.push_back(2);
    one_sided.push_back(1);
    auto t_s = std::make_unique<TrainingSet>(2, 1);
    t_s->output[0] = 0.99;
    one_sided.addTrainingSet(std::move(t_s), 0);
    CHECK(Gem::Geneva::Individuals::Testing::seriesOf(one_sided.trainingDataPlot()).size() == 1);

    // Training data of another geometry have no such figure
    GNetworkData three_inputs(0);
    three_inputs.push_back(3);
    three_inputs.push_back(1);
    CHECK_THROWS_AS(three_inputs.trainingDataPlot(), Gem::Common::GException);
}

// The hyper-sphere generator in three and four input dimensions (its general branch): every point lies
// within three radii of the centre, and the desired output says on which side of the radius it lies
TEST_CASE(
    "Hyper-sphere data of three and more inputs lie on the side their output says",
    "[individuals][nn]"
) {
    const double radius = 0.5;
    const std::size_t n_sets = 200;
    for(const std::size_t n_inputs : {3UZ, 4UZ}) {
        CAPTURE(n_inputs);
        const auto n_d = GNeuralNetworkIndividual::createHyperSphereNetworkData(
            {n_inputs, 4, 1},
            n_sets,
            radius
        );
        REQUIRE(n_d->nInputNodes() == n_inputs);
        std::size_t inside = 0;
        for(std::size_t pos = 0; pos < n_sets; pos++) {
            const auto *const t_s = n_d->trainingSet(pos);
            REQUIRE(t_s != nullptr);
            REQUIRE(t_s->input.size() == n_inputs);
            double r2 = 0.;
            for(const double x : t_s->input) {
                r2 += x * x;
            }
            const double r = std::sqrt(r2);
            CHECK(r <= 3. * radius * (1. + 1e-12));
            if(std::abs(r - radius) > 1e-12) { // a radius at the boundary may round either way
                CHECK(t_s->output[0] == (r > radius ? 0.99 : 0.01));
            }
            inside += r < radius ? 1 : 0;
        }
        // A third of the radii are drawn below the radius: both sides occur (each misses with a
        // probability of about (2/3)^200 and (1/3)^200)
        CHECK(inside > 0);
        CHECK(inside < n_sets);
    }
}

// The axis-centric generator alternates an even distribution over [0, 1) (output 0.01) and a cloud
// along the axes (output 0.99)
TEST_CASE(
    "Axis-centric data alternate the even distribution and the axis cloud",
    "[individuals][nn]"
) {
    const std::size_t n_sets = 40;
    const auto n_d = GNeuralNetworkIndividual::createAxisCentricNetworkData({3, 2, 1}, n_sets);
    for(std::size_t pos = 0; pos < n_sets; pos++) {
        const auto *const t_s = n_d->trainingSet(pos);
        REQUIRE(t_s != nullptr);
        CHECK(t_s->output[0] == (pos % 2 == 0 ? 0.01 : 0.99));
        for(const double x : t_s->input) {
            CHECK(x >= 0.);
            CHECK(x < 1.);
        }
    }
}

// The generators refuse an architecture they cannot fill, naming what is wrong
TEST_CASE(
    "The generators of training data refuse an architecture they cannot fill",
    "[individuals][nn]"
) {
    using Catch::Matchers::ContainsSubstring;
    CHECK_THROWS_WITH(
        GNeuralNetworkIndividual::createHyperCubeNetworkData({2}, 10, 0.5),
        ContainsSubstring("Got invalid number of layers: 1")
    );
    CHECK_THROWS_WITH(
        GNeuralNetworkIndividual::createHyperCubeNetworkData({2, 3, 2}, 10, 0.5),
        ContainsSubstring("The output layer must have exactly one node") &&
            ContainsSubstring("Got 2 instead.")
    );
    CHECK_THROWS_WITH(
        GNeuralNetworkIndividual::createSinNetworkData({3, 1}, 10),
        ContainsSubstring("The input layer must have exactly 2 node(s)") &&
            ContainsSubstring("Got 3 instead.")
    );
}

// createNetworkData() reads the architecture from its string ("3-4-1"), writes the data of the
// chosen type, and their figure where the data have two inputs; it refuses a type that is no
// generator
TEST_CASE("Training data are written from an architecture string", "[individuals][nn]") {
    using Gem::Geneva::Individuals::TrainingDataType;
    for(std::string const architecture : {"3-4-1", "2-4-1"}) {
        CAPTURE(architecture);
        auto const file = Gem::Common::Testing::scratchPath("axis_centric.dat");
        auto const figure = std::filesystem::path(file.string() + ".C");
        std::filesystem::remove(figure);
        GNeuralNetworkIndividual::createNetworkData(
            TrainingDataType::AXIS_CENTRIC,
            file.string(),
            architecture,
            6
        );
        GNetworkData read_back(0);
        read_back.loadFromDisk(file.string());
        CHECK(read_back.getNetworkGeometryString() == architecture);
        CHECK(read_back.nOutputNodes() == 1);
        // The figure shows the plane of two inputs only
        CHECK(std::filesystem::exists(figure) == (architecture == "2-4-1"));
        std::filesystem::remove(file);
        std::filesystem::remove(figure);
    }

    // The figure goes through the backend the caller names, beside the data
    {
        auto const file = Gem::Common::Testing::scratchPath("axis_centric_py.dat");
        auto const figure = std::filesystem::path(file.string() + ".py");
        GNeuralNetworkIndividual::createNetworkData(
            TrainingDataType::AXIS_CENTRIC,
            file.string(),
            "2-4-1",
            6,
            Gem::Dietrich::PlotBackend::MATPLOTLIB
        );
        CHECK(std::filesystem::exists(figure));
        CHECK_FALSE(std::filesystem::exists(file.string() + ".C"));
        std::filesystem::remove(file);
        std::filesystem::remove(figure);
    }

    auto const file = Gem::Common::Testing::scratchPath("no_generator.dat");
    CHECK_THROWS_WITH(
        GNeuralNetworkIndividual::createNetworkData(
            TrainingDataType::NONE,
            file.string(),
            "3-4-1",
            6
        ),
        Catch::Matchers::ContainsSubstring("Received invalid data type")
    );
}
