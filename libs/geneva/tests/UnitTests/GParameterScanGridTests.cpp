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
 * The grid of the parameter scan, whose values are computed from the position: they are those of the
 * list evenlySpaced() makes, a resumed scan goes on where the checkpoint was written, and a scan with
 * more points than 64 bits can count runs until another limit ends it. Points without a value are gaps
 * of the scan, however many of them follow each other.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "common/testing/GRecordScratch.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GPluggableOptimizationMonitors.hpp"
#include "hap/GRandomT.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace {

/** @brief The values a grid visits before it wraps @param axis The scanned parameter @return They */
template <typename T>
std::vector<T> visited(OA::ScanAxis<T> axis) {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    std::vector<T> values;
    do {
        values.push_back(axis.current(gr));
    }
    while(not axis.advance());
    return values;
}

/** @brief Checks that a grid visits what evenlySpaced() lists, bit for bit */
template <typename T>
void checkGrid(std::size_t n, T lower, T upper) {
    CAPTURE(n, lower, upper);
    auto const listed = Gem::Common::evenlySpaced(n, lower, upper);
    auto const computed = visited<T>(
        {.spec = {.index = 0, .lower_boundary = lower, .upper_boundary = upper, .n_steps = n},
         .mode = OA::ScanMode::GRID}
    );
    CHECK(std::ranges::equal(listed, computed, [](T a, T b) {
        using bits_type = std::conditional_t<sizeof(T) == 8, std::uint64_t, std::uint32_t>;
        return std::bit_cast<bits_type>(a) == std::bit_cast<bits_type>(b);
    }));
    CHECK(computed.front() == lower);
    CHECK(computed.back() == upper);
}

/** Integers over the whole int32 range and doubles in [0, 1); records the points it is evaluated at */
class GGridPoint final : public Genome::GGenomeT<GGridPoint> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ParameterScanGridTestsPoint";

    /** @brief A point @param n_integers The number of integers @param n_doubles The number of doubles */
    explicit GGridPoint(std::size_t n_integers = 1, std::size_t n_doubles = 0) {
        Genome::GGenomeBuilder b;
        if(n_integers > 0) {
            b.add<std::int32_t>(
                n_integers,
                Genome::Bounds<std::int32_t>{.lower = MIN, .upper = MAX}
            );
        }
        if(n_doubles > 0) {
            b.add<double>(n_doubles, Genome::Bounds<double>{.lower = 0., .upper = 1.});
        }
        this->setGenome(b.build());
    }

    static constexpr std::int32_t MIN = std::numeric_limits<std::int32_t>::min();
    static constexpr std::int32_t MAX = std::numeric_limits<std::int32_t>::max();

    /** @brief The points evaluated since the last call, sorted @return They, doubles before integers */
    static std::vector<std::vector<double>> takePoints() {
        std::scoped_lock const lock(mutex_);
        std::vector<std::vector<double>> points;
        points.swap(points_);
        std::ranges::sort(points);
        return points;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto x = this->fpParameterValues();
        if(this->countParameters<std::int32_t>() > 0) {
            x.append_range(this->parameterValues<std::int32_t>());
        }
        std::scoped_lock const lock(mutex_);
        points_.push_back(x);
        return {x.front()};
    }

private:
    inline static std::mutex mutex_; ///< Guards points_
    inline static std::vector<std::vector<double>> points_;
};

/**
 * @brief The first points of a grid of integers: the first one counts up from its lowest value
 * @param first The number of points to skip @param n The number of points
 * @param n_integers The number of integers
 * @return The points
 */
std::vector<std::vector<double>>
integerPoints(std::size_t first, std::size_t n, std::size_t n_integers) {
    std::vector<std::vector<double>> points(n, std::vector<double>(n_integers, GGridPoint::MIN));
    for(std::size_t i = 0; i < n; ++i) {
        points[i][0] += static_cast<double>(first + i);
    }
    return points;
}

/** @brief Sets a quiet grid scan of five points per iteration @param scan It @param n The iterations */
void setGridScan(OA::GParameterScan &scan, std::uint32_t n) {
    scan.settings().scan_mode = OA::ScanMode::GRID;
    scan.settings().population_size = 5;
    scan.settings().max_iterations = n;
    scan.settings().report_interval = 0;
}

} // namespace

/******************************************************************************/
TEST_CASE("a grid visits the values evenlySpaced() lists", "[oa][ps][grid]") {
    for(std::size_t const n : {2UZ, 3UZ, 7UZ, 100UZ, 1001UZ}) {
        checkGrid<double>(n, 0., 1.);
        checkGrid<double>(n, -10., 10.);
        checkGrid<double>(n, -2., -1.3); // lower + (upper - lower) * 1 rounds away from upper
        checkGrid<double>(n, -1e300, 1e300);
        checkGrid<float>(n, -5.F, 5.F);
        checkGrid<float>(n, 0.1F, 0.3F);
        checkGrid<std::int32_t>(n, -5, 5);
        checkGrid<std::int32_t>(n, 0, 1);
        checkGrid<std::int32_t>(
            n,
            std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()
        );
    }
    // A boolean has two values whatever its number of steps
    CHECK(
        visited<bool>({.spec = {.index = 0, .n_steps = 7}, .mode = OA::ScanMode::GRID}) ==
        std::vector<bool>{false, true}
    );
}

/******************************************************************************/
TEST_CASE("a resumed grid scan goes on at its place", "[oa][ps][grid]") {
    // The grid of all 2^32 integers, which no list could hold here: 4 iterations of 5 points, then 4 more
    namespace Fs = std::filesystem;
    auto const directory = Gem::Common::Testing::scratchPath("geneva-grid-resume");
    GGridPoint::takePoints();
    {
        OA::GParameterScan scan;
        setGridScan(scan, 4);
        scan.settings().checkpoint_interval = 1;
        scan.settings().checkpoint_directory = directory;
        scan.push_back(std::make_unique<GGridPoint>());
        scan.optimize();
    }
    CHECK(GGridPoint::takePoints() == integerPoints(0, 20, 1));

    Fs::path checkpoint;
    for(auto const &entry : Fs::directory_iterator(directory)) {
        if(entry.path().filename().string().contains("-final-")) {
            checkpoint = entry.path();
        }
    }
    REQUIRE_FALSE(checkpoint.empty());
    OA::GParameterScan resumed;
    setGridScan(resumed, 8);
    resumed.loadCheckpoint(checkpoint);
    resumed.optimize(resumed.iteration() + 1);
    CHECK(GGridPoint::takePoints() == integerPoints(20, 20, 1));
}

/******************************************************************************/
TEST_CASE("a scan with more points than 64 bits can count runs to its limits", "[oa][ps][grid]") {
    // The number of points is asked for only under a limit on evaluations; each scan runs with and
    // without one. 2^64 points once counted as none.
    std::uint64_t const max_evaluations = GENERATE(std::uint64_t{0}, std::uint64_t{20});
    CAPTURE(max_evaluations);
    OA::GParameterScan scan;
    setGridScan(scan, 4);
    scan.settings().max_evaluations = max_evaluations;
    GGridPoint::takePoints();
    SECTION("two integers over their whole range, 2^64 points") {
        scan.push_back(std::make_unique<GGridPoint>(2, 0));
        scan.optimize();
        CHECK(GGridPoint::takePoints() == integerPoints(0, 20, 2));
    }
    SECTION("ten doubles of 100 values, 10^20 points") {
        scan.push_back(std::make_unique<GGridPoint>(0, 10));
        scan.optimize();
        auto const points = GGridPoint::takePoints();
        auto const values = Gem::Common::evenlySpaced(100, 0., 1.);
        REQUIRE(points.size() == 20);
        for(std::size_t i = 0; i < points.size(); ++i) {
            CAPTURE(i);
            REQUIRE(points[i].size() == 10);
            CHECK(
                std::abs(points[i][0] - values[i]) < 1e-15
            ); // the genome holds the position in its range
            CHECK(std::ranges::all_of(points[i] | std::views::drop(1), [](double x) {
                return x == 0.;
            }));
        }
    }
    SECTION("random points of two parameters with 10^10 steps each") {
        scan.settings().scan_mode = OA::ScanMode::RANDOM;
        scan.settings().parameter_options =
            "d(0, 0., 0.5, 10000000000), d(1, 0., 0.5, 10000000000)";
        scan.push_back(std::make_unique<GGridPoint>(0, 2));
        scan.optimize();
        CHECK(GGridPoint::takePoints().size() == 20);
    }
}

/******************************************************************************/
TEST_CASE("a limit on evaluations counts the points left of a scan", "[oa][ps][grid]") {
    // 3 x 4 points in iterations of five: 5, 5 and the last 2, for which a limit of 12 has just room
    OA::GParameterScan scan;
    setGridScan(scan, 100);
    scan.settings().parameter_options = "d(0, 0., 0.5, 3), d(1, 0., 0.5, 4)";
    scan.settings().max_evaluations = 12;
    scan.push_back(std::make_unique<GGridPoint>(0, 2));
    GGridPoint::takePoints();
    scan.optimize();
    auto const points = GGridPoint::takePoints();
    CHECK(points.size() == 12);
    CHECK(std::ranges::adjacent_find(points) == points.end()); // each once
}

/******************************************************************************/
namespace {
/** (x-1)^2 + (y-1)^2 over [-5, 5)^2, without a value in a region; records the points asked for */
class GPointWithRegion final : public Genome::GGenomeT<GPointWithRegion> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "ParameterScanGridTestsPointWithRegion";
    using region_type = std::function<bool(double, double)>;

    GPointWithRegion() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(3.);
        this->setGenome(b.build());
    }

    /** @brief Forgets the points @param no_value Where evaluate() has no value */
    static void reset(region_type no_value) {
        std::scoped_lock const lock(mutex_);
        points_.clear();
        no_value_ = std::move(no_value);
    }
    /** @brief The number of different points asked for @return It */
    static std::size_t nPoints() {
        std::scoped_lock const lock(mutex_);
        return points_.size();
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        std::scoped_lock const lock(mutex_);
        points_.insert({std::round(x[0]), std::round(x[1])}); // the genome holds normalized values
        if(no_value_(std::round(x[0]), std::round(x[1]))) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer() << "no value in this region" << '\n'
            );
        }
        return {((x[0] - 1.) * (x[0] - 1.)) + ((x[1] - 1.) * (x[1] - 1.))};
    }

private:
    inline static std::mutex mutex_;
    inline static std::set<std::pair<double, double>> points_;
    inline static region_type no_value_;
};

/** @brief A grid of 9 x 9 points over [-4, 4]^2, x the fastest, nine points per iteration */
void setRegionScan(OA::GParameterScan &scan) {
    scan.settings().parameter_options = "d(0, -4., 4., 9), d(1, -4., 4., 9)";
    scan.settings().scan_mode = OA::ScanMode::GRID;
    scan.settings().population_size = 9;
    scan.settings().report_interval = 0;
    scan.settings().emit_termination_reason = false;
}
} // namespace

/******************************************************************************/
TEST_CASE("a scan goes on after an iteration none of whose points has a value", "[oa][ps][grid]") {
    // A region without a value easily fills whole batches of neighbouring points. Guards against a
    // scan that ends at the first such batch and leaves the rest of the grid out.
    using region_type = GPointWithRegion::region_type;
    auto const &[where, no_value] = GENERATE(
        table<std::string, region_type>(
            {{"one point of every iteration", [](double x, double) { return x == -4.; }},
             {"an iteration in the middle", [](double, double y) { return y == 0.; }},
             {"the first iteration", [](double, double y) { return y == -4.; }},
             {"the last iteration", [](double, double y) { return y == 4.; }},
             {"all but one iteration", [](double, double y) { return y != 1.; }}}
        )
    );
    CAPTURE(where);
    GPointWithRegion::reset(no_value);

    // The monitors see every iteration, also one without a value
    Gem::Common::Testing::GRecordScratch const dir("geneva_scan_tests", "regions");
    auto const scan = std::make_shared<OA::GParameterScan>();
    setRegionScan(*scan);
    scan->settings().report_interval = 1;
    scan->registerMonitor(std::make_shared<Gem::Geneva::GFitnessMonitor>());
    scan->registerMonitor(std::make_shared<Gem::Geneva::GAllSolutionsMonitor>());
    Gem::Geneva::GOptimizer go;
    go.push_back(std::make_unique<GPointWithRegion>());
    go.addAlgorithm(scan);
    go.optimize();

    CHECK(GPointWithRegion::nPoints() == 81);
    CHECK(scan->iteration() == 9);
    CHECK(go.earlyEnds().empty());
    CHECK(go.getBestGlobalIndividual<GPointWithRegion>()->rawFitness(0) < 1e-20);
}

/******************************************************************************/
TEST_CASE("a scan of which no point has a value ends without a result", "[oa][ps][grid]") {
    using Catch::Matchers::ContainsSubstring;
    GPointWithRegion::reset([](double, double) { return true; });
    auto const scan = std::make_shared<OA::GParameterScan>();
    setRegionScan(*scan);
    SECTION("the early end says why, after the last point") {
        Gem::Geneva::GOptimizer go;
        go.push_back(std::make_unique<GPointWithRegion>());
        go.addAlgorithm(scan);
        go.optimize();
        CHECK(GPointWithRegion::nPoints() == 81);
        REQUIRE(go.earlyEnds().size() == 1);
        CHECK_THAT(
            go.earlyEnds().front().reason,
            ContainsSubstring("No point of the parameter scan could be evaluated") &&
                ContainsSubstring("no value in this region")
        );
        CHECK_THROWS(go.getBestGlobalIndividual<GPointWithRegion>());
    }
    SECTION("with on_unresolved END_RUN the run ends") {
        scan->settings().on_unresolved = OA::OnUnresolved::END_RUN;
        scan->push_back(std::make_unique<GPointWithRegion>());
        CHECK_THROWS_WITH(scan->optimize(), ContainsSubstring("No point of the parameter scan"));
        CHECK(GPointWithRegion::nPoints() == 81);
    }
}

/******************************************************************************/
TEST_CASE("a scan resumed among points without a value goes on", "[oa][ps][grid]") {
    // Values at y = -4 only: the checkpoint is written after an iteration without one, and the resumed
    // job evaluates none itself; that is no scan without a result
    namespace Fs = std::filesystem;
    auto const directory = Gem::Common::Testing::scratchPath("geneva-scan-region-resume");
    GPointWithRegion::reset([](double, double y) { return y != -4.; });
    {
        OA::GParameterScan scan;
        setRegionScan(scan);
        scan.settings().max_iterations = 4;
        scan.settings().checkpoint_interval = 1;
        scan.settings().checkpoint_directory = directory;
        scan.push_back(std::make_unique<GPointWithRegion>());
        scan.optimize();
    }
    CHECK(GPointWithRegion::nPoints() == 36);
    Fs::path checkpoint;
    for(auto const &entry : Fs::directory_iterator(directory)) {
        if(entry.path().filename().string().contains("-final-")) {
            checkpoint = entry.path();
        }
    }
    REQUIRE_FALSE(checkpoint.empty());
    OA::GParameterScan resumed;
    setRegionScan(resumed);
    resumed.loadCheckpoint(checkpoint);
    resumed.optimize(resumed.iteration() + 1);
    CHECK(GPointWithRegion::nPoints() == 81);
    CHECK_FALSE(resumed.earlyEnd().has_value());
    CHECK(resumed.getBestGlobalIndividual<GPointWithRegion>()->rawFitness(0) > 24.);
    Fs::remove_all(directory);
}

/******************************************************************************/
TEST_CASE("a scan refuses a specification that names a parameter twice", "[oa][ps][grid]") {
    // Guards against 81 evaluations of 9 points: only the last range of a parameter took effect
    using Catch::Matchers::ContainsSubstring;
    OA::GParameterScan scan;
    for(std::string const twice :
        {"d(0, -4, 4, 9), d(0, -1, 1, 9)",
         "i(2, 0, 3), d(0, 0, 1), i(2, 0, 3)",
         "b(1), b(1)",
         "f(3, 0, 1), f(3, 0, 1)"}) {
        CAPTURE(twice);
        scan.settings().parameter_options = twice;
        CHECK_THROWS_WITH(scan.checkSettings(), ContainsSubstring("twice"));
    }
    scan.settings().parameter_options = "d(0, -4, 4, 9), d(1, -4, 4, 9), f(0, 0, 1), b(0)";
    CHECK_NOTHROW(scan.checkSettings()); // each type counts its parameters by itself
}
