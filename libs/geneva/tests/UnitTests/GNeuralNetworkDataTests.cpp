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
 * @brief Regression tests for the neural-network training-data containers (trainingSet /
 * networkData) after their conversion from hand-managed raw owning arrays to std::vector
 * (Inv 21). Guards exactly the failure modes of the retired implementation: unsafe
 * self-assignment, a copy path that silently dropped state (init_range_), shallow-vs-deep
 * copy semantics, and the on-disk archive round-trip whose layout the conversion must
 * preserve.
 */

#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "GNeuralNetworkTestData.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "geneva/individuals/GNeuralNetworkIndividual.hpp"
#include "weft/GBinaryArchive.hpp"
#include "weft/GJsonArchive.hpp"

using Catch::Approx;
using Gem::Geneva::Individuals::GNeuralNetworkIndividual;
using Gem::Geneva::Individuals::networkData;
using Gem::Geneva::Individuals::trainingSet;

namespace {

/** @brief Builds a small, fully populated training-data object for the tests. */
networkData makeSampleData() {
    networkData n_d(3); // three training-set slots
    n_d.push_back(2);   // network geometry: 2 input nodes ...
    n_d.push_back(1);   // ... and 1 output node
    for(std::size_t pos = 0; pos < 3; pos++) {
        auto t_s = std::make_shared<trainingSet>(2, 1);
        t_s->Input[0] = 0.25 + static_cast<double>(pos);
        t_s->Input[1] = 0.50 + static_cast<double>(pos);
        t_s->Output[0] = (pos % 2 == 0) ? 0.99 : 0.01;
        n_d.addTrainingSet(t_s, pos);
    }
    n_d.setInitRange({{-1., 1.}, {-2., 2.}});
    return n_d;
}

} // namespace

TEST_CASE("trainingSet: copy is deep and self-assignment is safe", "[individuals][nn]") {
    trainingSet t_s(2, 1);
    t_s.Input[0] = 1.;
    t_s.Input[1] = 2.;
    t_s.Output[0] = 3.;

    trainingSet copy(t_s);
    copy.Input[0] = 42.; // must not write through to the original
    CHECK(t_s.Input[0] == 1.);
    CHECK(copy.nInputNodes == 2);
    CHECK(copy.Output[0] == 3.);

    // The retired hand-written operator= was not self-assignment-safe
    trainingSet const &self = t_s;
    t_s = self;
    CHECK(t_s.Input[0] == 1.);
    CHECK(t_s.Input[1] == 2.);
    CHECK(t_s.Output[0] == 3.);
}

TEST_CASE("networkData: copy and assignment are deep and complete", "[individuals][nn]") {
    const networkData n_d = makeSampleData();

    // Copy construction: deep training sets, geometry and init range all travel
    networkData const copy(n_d);
    CHECK(copy.getNInputNodes() == 2);
    CHECK(copy.getNOutputNodes() == 1);
    REQUIRE(copy.initRangeSet()); // the retired copy path silently dropped init_range_
    CHECK(copy.getInitRange() == n_d.getInitRange());
    auto orig_set = n_d.getTrainingSet(0);
    auto copied_set = copy.getTrainingSet(0);
    REQUIRE(orig_set.has_value());
    REQUIRE(copied_set.has_value());
    CHECK(copied_set.value() != orig_set.value()); // distinct objects ...
    CHECK(copied_set.value()->Input[0] == Approx(orig_set.value()->Input[0])); // ... same values

    // Assignment: same guarantees, plus self-assignment safety
    networkData assigned(1);
    assigned = n_d;
    REQUIRE(assigned.initRangeSet());
    CHECK(assigned.getTrainingSet(2).has_value());
    networkData const &self = assigned;
    assigned = self;
    CHECK(assigned.getTrainingSet(2).has_value());
    CHECK(assigned.getInitRange() == n_d.getInitRange());
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent disk round-trip test: save/load/remove plus the per-training-set verification loop over the SAME loaded object
TEST_CASE("networkData: disk round-trip preserves all data", "[individuals][nn]") {
    const networkData n_d = makeSampleData();

    const std::string file =
        (std::filesystem::temp_directory_path() / "geneva-nn-data-roundtrip.json").string();
    n_d.saveToDisk(file);
    networkData const loaded(file);
    std::remove(file.c_str());

    CHECK(loaded.getNInputNodes() == 2);
    CHECK(loaded.getNOutputNodes() == 1);
    REQUIRE(loaded.initRangeSet());
    CHECK(loaded.getInitRange() == n_d.getInitRange());
    for(std::size_t pos = 0; pos < 3; pos++) {
        auto t_s = loaded.getTrainingSet(pos);
        REQUIRE(t_s.has_value());
        REQUIRE(t_s.value());
        CHECK(t_s.value()->Input[0] == Approx(0.25 + static_cast<double>(pos)));
        CHECK(t_s.value()->Input[1] == Approx(0.50 + static_cast<double>(pos)));
    }
    CHECK(not loaded.getTrainingSet(3).has_value());
}

// The GArchive codecs (binary + JSON) round-trip the same training data as the disk path. This covers
// the archive-generic serialize that a Boost-free saveToDisk will use: the value vectors via
// archive_named, the GValueContainerT<size_t> geometry base slice, and the std::vector<shared_ptr<
// trainingSet>> whose concrete (non-polymorphic) elements reconstruct element-wise through the
// concrete-pointer path -- the std::vectors serialized directly, with no make_array, explicit count or
// bounds limit. (The training data never crosses the wire -- it is rebuilt from nnTrainingDataStore()
// on individual load -- so this exercises the disk-persistence port specifically.)
TEST_CASE(
    "networkData: GArchive binary + JSON codecs round-trip all data",
    "[individuals][nn][garchive]"
) {
    const networkData n_d = makeSampleData();

    auto verify = [&](const networkData &loaded) {
        CHECK(loaded.getNInputNodes() == 2);
        CHECK(loaded.getNOutputNodes() == 1);
        REQUIRE(loaded.initRangeSet());
        CHECK(loaded.getInitRange() == n_d.getInitRange());
        for(std::size_t pos = 0; pos < 3; pos++) {
            auto t_s = loaded.getTrainingSet(pos);
            REQUIRE(t_s.has_value());
            REQUIRE(t_s.value());
            CHECK(t_s.value()->Input[0] == Approx(0.25 + static_cast<double>(pos)));
            CHECK(t_s.value()->Input[1] == Approx(0.50 + static_cast<double>(pos)));
            CHECK(t_s.value()->Output[0] == Approx((pos % 2 == 0) ? 0.99 : 0.01));
        }
        CHECK(not loaded.getTrainingSet(3).has_value());
    };

    // Binary codec.
    {
        Gem::Weft::GBinaryOArchive oa;
        oa &Gem::Weft::make_nvp("nd", n_d);
        networkData loaded(0);
        Gem::Weft::GBinaryIArchive ia(oa.str());
        ia &Gem::Weft::make_nvp("nd", loaded);
        verify(loaded);
    }
    // JSON codec.
    {
        Gem::Weft::GJsonOArchive oa;
        oa &Gem::Weft::make_nvp("nd", n_d);
        networkData loaded(0);
        Gem::Weft::GJsonIArchive ia(oa.str());
        ia &Gem::Weft::make_nvp("nd", loaded);
        verify(loaded);
    }
}

// compare() checked the geometry and the number of training-set slots only: two networkData with
// different initialization ranges compared equal, although the range is serialized. compare() and
// serialize() now take their members from one list, localMembers_().
TEST_CASE("networkData: compare covers what is serialized", "[individuals][nn]") {
    using Gem::Common::expectation;
    const networkData n_d = makeSampleData();
    const networkData copy(n_d);
    CHECK_NOTHROW(n_d.compare(copy, expectation::EQUALITY, 0.));
    CHECK_THROWS_AS(
        n_d.compare(copy, expectation::INEQUALITY, 0.),
        Gem::Common::g_expectation_violation
    );

    networkData other_range(n_d);
    other_range.setInitRange({{-1., 1.}, {-3., 3.}});
    CHECK_THROWS_AS(
        n_d.compare(other_range, expectation::EQUALITY, 0.),
        Gem::Common::g_expectation_violation
    );
    CHECK_NOTHROW(n_d.compare(other_range, expectation::INEQUALITY, 0.));

    networkData other_geometry(n_d);
    other_geometry.push_back(1);
    CHECK_THROWS_AS(
        n_d.compare(other_geometry, expectation::EQUALITY, 0.),
        Gem::Common::g_expectation_violation
    );
}

// compare() checked the training sets by their number only: two networkData with the same number
// of different training sets compared equal. The training sets are now in the compared members,
// and a pointer to a trainingSet is compared through trainingSet::compare().
TEST_CASE("networkData: compare checks the contents of the training sets", "[individuals][nn]") {
    using Gem::Common::expectation;
    const networkData n_d = makeSampleData();

    networkData other_sets(n_d);
    auto t_s = std::make_shared<trainingSet>(2, 1);
    t_s->Input[0] = 7.;
    t_s->Input[1] = 8.;
    t_s->Output[0] = 0.5;
    other_sets.addTrainingSet(t_s, 1); // same number of sets, one with other contents
    CHECK_THROWS_AS(
        n_d.compare(other_sets, expectation::EQUALITY, 0.),
        Gem::Common::g_expectation_violation
    );
    CHECK_NOTHROW(n_d.compare(other_sets, expectation::INEQUALITY, 0.));

    // A deep copy holds other trainingSet objects with the same contents: equal
    const networkData copy(n_d);
    CHECK_NOTHROW(n_d.compare(copy, expectation::EQUALITY, 0.));
}

// Training sets of different sizes differ (the element loops of trainingSet::compare() read past the
// end of the shorter one)
TEST_CASE("trainingSet: compare refuses sets of different sizes", "[individuals][nn]") {
    using Gem::Common::expectation;
    trainingSet const small(1, 1);
    trainingSet const large(3, 2);
    CHECK_THROWS_AS(
        small.compare(large, expectation::EQUALITY, 0.),
        Gem::Common::g_expectation_violation
    );
    CHECK_THROWS_AS(
        large.compare(small, expectation::EQUALITY, 0.),
        Gem::Common::g_expectation_violation
    );
    CHECK_NOTHROW(large.compare(small, expectation::INEQUALITY, 0.));
}

// The archive of networkData is that of the hand-written serialize() it replaced: the same tags in
// the same order (the binary archive is byte-identical as well), so training-data files written
// before still load.
TEST_CASE("networkData: the archive keeps its tags and order", "[individuals][nn][garchive]") {
    networkData n_d(1);
    n_d.push_back(1);
    n_d.push_back(1);
    auto t_s = std::make_shared<trainingSet>(1, 1);
    t_s->Input[0] = 0.5;
    t_s->Output[0] = 1.;
    n_d.addTrainingSet(t_s, 0);
    n_d.setInitRange({{0., 1.}});

    Gem::Weft::GJsonOArchive oa;
    oa &Gem::Weft::make_nvp("nd", n_d);
    CHECK(
        oa.str() ==
        R"({"GStdSimpleVectorInterfaceT_size_t":{"data_cnt_":[1,1]},"init_range_":[["0","1"]],)"
        R"("data_":[{"present":true,"value":{"nInputNodes":1,"nOutputNodes":1,"Input":["0.5"],)"
        R"("Output":["1"]}}]})"
    );

    // Both codecs bring back what compare() checks
    networkData from_json(0);
    Gem::Weft::GJsonIArchive ia(oa.str());
    ia &Gem::Weft::make_nvp("nd", from_json);
    CHECK_NOTHROW(n_d.compare(from_json, Gem::Common::expectation::EQUALITY, 0.));

    Gem::Weft::GBinaryOArchive boa;
    boa &Gem::Weft::make_nvp("nd", n_d);
    networkData from_binary(0);
    Gem::Weft::GBinaryIArchive bia(boa.str());
    bia &Gem::Weft::make_nvp("nd", from_binary);
    CHECK_NOTHROW(n_d.compare(from_binary, Gem::Common::expectation::EQUALITY, 0.));
}

// The 2-d hyper-sphere generator set the range of its data point by point, to +-(the radius of the
// point just drawn): the range kept was the last point's, a random fraction of the data's, and the
// figure of writeVisualizationFile() showed only a small window of the input space.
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
        const auto t_s = n_d->getTrainingSet(pos);
        REQUIRE(t_s.has_value());
        for(std::size_t dim = 0; dim < 2; dim++) {
            CHECK(t_s.value()->Input[dim] >= std::get<0>(range[dim]));
            CHECK(t_s.value()->Input[dim] <= std::get<1>(range[dim]));
        }
    }
}

// toROOT() wrote its ROOT macro by hand, within an axis range its caller passed: for the hyper-sphere
// data +-1 while the data reach +-1.5, so part of them lay outside the frame. The figure is now drawn
// through dietrich: its data description holds every training set, one series per side of 0.5 of
// the desired output, and the frame of a 2-d graph is set by the data.
TEST_CASE("The figure of the training data holds every training set", "[individuals][nn]") {
    const auto series =
        Gem::Geneva::Individuals::Testing::seriesOf(makeSampleData().trainingDataPlot());

    // makeSampleData(): set 1 has the desired output 0.01, sets 0 and 2 have 0.99
    REQUIRE(series.size() == 2);
    CHECK(series[0].header.contains("plotkind=graph_2d"));
    CHECK(series[0].header.contains("desired output < 0.5"));
    CHECK(series[1].header.contains("desired output >= 0.5"));
    REQUIRE(series[0].rows.size() == 1);
    CHECK(series[0].rows[0] == std::vector<double>{1.25, 1.50});
    REQUIRE(series[1].rows.size() == 2);
    CHECK(series[1].rows[0] == std::vector<double>{0.25, 0.50});
    CHECK(series[1].rows[1] == std::vector<double>{2.25, 2.50});

    // A side without training sets is left out instead of drawn empty
    networkData one_sided(1);
    one_sided.push_back(2);
    one_sided.push_back(1);
    auto t_s = std::make_shared<trainingSet>(2, 1);
    t_s->Output[0] = 0.99;
    one_sided.addTrainingSet(t_s, 0);
    CHECK(Gem::Geneva::Individuals::Testing::seriesOf(one_sided.trainingDataPlot()).size() == 1);

    // Training data of another geometry have no such figure
    networkData three_inputs(0);
    three_inputs.push_back(3);
    three_inputs.push_back(1);
    CHECK_THROWS_AS(three_inputs.trainingDataPlot(), Gem::Common::gem_exception);
}
