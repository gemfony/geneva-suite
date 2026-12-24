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
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeLayout.hpp"
#include "geneva/genome/GGenomeT.hpp"

using namespace Gem::Geneva;
using namespace Gem::Geneva::Genome;

namespace Gem::Tests {

/******************************************************************************/
/**
 * An individual that takes the genome a test has built, to see what the builder's start values and
 * ranges become once they are set.
 */
class GBuilderFormsIndividual : public GGenomeT<GBuilderFormsIndividual> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GBuilderFormsIndividual";

    GBuilderFormsIndividual() = default;
    explicit GBuilderFormsIndividual(const GGenomeData &g) {
        this->setGenome(g);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

} /* namespace Gem::Tests */

using Gem::Tests::GBuilderFormsIndividual;

namespace {

/******************************************************************************/
/**
 * Whether two builders describe the same genome: start values, every per-value array, the groups
 * and the content id of the layout
 */
void checkSameGenome(const GGenomeBuilder &one, const GGenomeBuilder &other) {
    const GGenomeData was = one.build();
    const GGenomeData is = other.build();
    CHECK(is.doubles() == was.doubles());
    CHECK(is.floats() == was.floats());
    CHECK(is.int32s() == was.int32s());
    CHECK(is.bools() == was.bools());
    CHECK(is.layout()->d.groups == was.layout()->d.groups);
    CHECK(is.layout()->f.groups == was.layout()->f.groups);
    CHECK(is.layout()->i.groups == was.layout()->i.groups);
    CHECK(is.layout()->b.groups == was.layout()->b.groups);
    CHECK(is.layout()->sameStructure(*was.layout()));
    CHECK(is.layout()->layoutId() == was.layout()->layoutId());
}

/******************************************************************************/
// What does not compile, asked through concepts: an expression that is refused makes the concept false

template <typename lower_type, typename upper_type>
concept MakesBounds =
    requires(lower_type lower, upper_type upper) { Genome::Bounds{lower, upper}; };

template <typename T>
concept MakesUnbounded = requires(T lo, T hi) { Genome::Unbounded{.init_range = {lo, hi}}; };

template <typename... args_type>
concept CallsAddDoubles = requires(GGenomeBuilder b, args_type... args) { b.add<double>(args...); };

template <typename... args_type>
concept CallsAddFloats = requires(GGenomeBuilder b, args_type... args) { b.add<float>(args...); };

template <typename... args_type>
concept CallsAddInt32s =
    requires(GGenomeBuilder b, args_type... args) { b.add<std::int32_t>(args...); };

template <typename... args_type>
concept CallsAddBools = requires(GGenomeBuilder b, args_type... args) { b.add<bool>(args...); };

template <typename... args_type>
concept CallsAddDouble = requires(GGenomeBuilder b, args_type... args) { b.add<double>(args...); };

template <typename... args_type>
concept CallsAddInt32 =
    requires(GGenomeBuilder b, args_type... args) { b.add<std::int32_t>(args...); };

template <typename... args_type>
concept CallsAddBool = requires(GGenomeBuilder b, args_type... args) { b.add<bool>(args...); };

template <typename builder_type>
concept TakesNumbersWithoutName =
    requires(builder_type b) { b.template add<double>(2, {-5., 5.}); };

} /* namespace */

/******************************************************************************/
TEST_CASE("GGenomeBuilder: every type has every form", "[flat][builder]") {
    GGenomeBuilder b;
    // The forms for every type, not only double: unbounded groups, and a start value each
    b.add<float>(2, Genome::Unbounded{.init_range = {-1.f, 1.f}}).separateGroups();
    b.add<std::int32_t>(3, Genome::Unbounded{.init_range = {-4, 4}})
        .init(std::vector<std::int32_t>{1, 2, 3});
    b.add<std::int32_t>(2, Genome::Bounds{0, 9}).init(std::vector<std::int32_t>{8, 9});
    b.add<bool>(3).init(std::vector<bool>{true, false, true});
    b.add<double>(Genome::Bounds{4., 4.}); // equal bounds: a parameter fixed at 4
    const GGenomeData g = b.build();

    const ChannelLayout<float> &f = g.layout()->f;
    REQUIRE(f.size() == 2);
    CHECK(f.groups.size() == 2);
    CHECK(f.fold == std::vector<std::uint8_t>{0, 0});
    CHECK(f.init_lower == std::vector<float>{-1.f, -1.f});
    CHECK(f.init_upper == std::vector<float>{1.f, 1.f});
    CHECK(
        g.floats() == std::vector<float>{0.f, 0.f}
    ); // without init(): the middle of the init range

    const ChannelLayout<std::int32_t> &i = g.layout()->i;
    REQUIRE(i.size() == 5);
    REQUIRE(i.groups.size() == 2);
    CHECK(i.groups[0].len == 3);
    CHECK(i.groups[1].len == 2);
    CHECK(i.fold == std::vector<std::uint8_t>{0, 0, 0, 1, 1});
    CHECK(i.lower == std::vector<std::int32_t>{-4, -4, -4, 0, 0});
    CHECK(i.upper == std::vector<std::int32_t>{4, 4, 4, 9, 9});
    CHECK(
        g.int32s() == std::vector<std::int32_t>{1, 2, 3, 8, 9}
    ); // 9: the upper bound of an int is a value

    CHECK(g.layout()->b.groups.size() == 1);
    CHECK(g.bools() == std::vector<bool>{true, false, true});

    // What the genome makes of it
    GBuilderFormsIndividual ind(g);
    CHECK(ind.parameterValues<std::int32_t>() == std::vector<std::int32_t>{1, 2, 3, 8, 9});
    CHECK(ind.parameterValues<double>() == std::vector<double>{4.});
    ind.randomInit(ActivityMode::ALL);
    for(const float x : ind.parameterValues<float>()) {
        CHECK(x >= -1.f);
        CHECK(x < 1.f);
    }
    const std::vector<std::int32_t> ints = ind.parameterValues<std::int32_t>();
    for(std::size_t k = 0; k < ints.size(); ++k) {
        CHECK(ints[k] >= (k < 3 ? -4 : 0));
        CHECK(ints[k] <= (k < 3 ? 4 : 9));
    }
    CHECK(ind.parameterValues<double>() == std::vector<double>{4.});
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: the forms for one parameter add one parameter", "[flat][builder]") {
    GGenomeBuilder b;
    b.add<double>(Genome::Bounds{-1., 1.});
    b.add<double>(Genome::Unbounded{.init_range = {-2., 2.}});
    b.add<float>(Genome::Bounds{-1.f, 1.f});
    b.add<float>(Genome::Unbounded{.init_range = {-2.f, 2.f}});
    b.add<std::int32_t>(Genome::Bounds{0, 9});
    b.add<std::int32_t>(Genome::Unbounded{.init_range = {0, 9}});
    b.add<bool>();
    const GGenomeData g = b.build();

    CHECK(g.doubles() == std::vector<double>{0., 0.});
    CHECK(g.floats() == std::vector<float>{0.f, 0.f});
    CHECK(g.int32s() == std::vector<std::int32_t>{4, 4}); // the middle of [0, 9], rounded down
    CHECK(g.bools() == std::vector<bool>{false});
    CHECK(g.layout()->d.groups.size() == 2);
    CHECK(g.layout()->f.groups.size() == 2);
    CHECK(g.layout()->i.groups.size() == 2);
    CHECK(g.layout()->b.groups.size() == 1);
    CHECK(g.layout()->d.fold == std::vector<std::uint8_t>{1, 0});
    CHECK(g.layout()->f.fold == std::vector<std::uint8_t>{1, 0});
    CHECK(g.layout()->i.fold == std::vector<std::uint8_t>{1, 0});
    CHECK(g.layout()->b.fold == std::vector<std::uint8_t>{0});
}

/******************************************************************************/
TEST_CASE(
    "GGenomeBuilder: a parameter without a start value starts in the middle of its init range",
    "[flat][builder]"
) {
    GGenomeBuilder b;
    b.add<double>(2, Genome::Bounds{-5., 5.});
    b.add<double>(2, Genome::Unbounded{.init_range = {-1., 3.}});
    b.add<double>(2, Genome::Bounds{-5., 5.}).init(4.);
    b.add<double>(2, Genome::Bounds{-5., 5.}).init(std::vector<double>{-2., 3.});
    b.add<double>(2, Genome::Bounds{-5., 5.}).initRange(1., 3.); // the middle of the init range
    b.add<double>(2, Genome::Bounds{-5., 5.})
        .init(-4.)
        .initRange(1., 3.);                        // init() wins in any order
    b.add<std::int32_t>(2, Genome::Bounds{-3, 8}); // an int32 rounds down
    b.add<bool>(2);                                // a bool starts as false
    GBuilderFormsIndividual ind(b.build());
    CHECK(ind.parameterValues<std::int32_t>() == std::vector<std::int32_t>{2, 2});
    CHECK(ind.parameterValues<bool>() == std::vector<bool>{false, false});
    const std::vector<double> expected{0., 0., 1., 1., 4., 4., -2., 3., 2., 2., -4., -4.};
    const std::vector<double> values = ind.parameterValues<double>();
    REQUIRE(values.size() == expected.size());
    for(std::size_t k = 0; k < expected.size(); ++k) {
        CHECK(std::abs(values[k] - expected[k]) < 1e-12);
    }

    // randomInit() draws every parameter inside its bounds or its init range
    ind.randomInit(ActivityMode::ALL);
    const std::vector<double> drawn = ind.parameterValues<double>();
    for(std::size_t k = 0; k < drawn.size(); ++k) {
        auto [lower, upper] = std::pair{-5., 5.};
        if(k == 2 || k == 3) {
            std::tie(lower, upper) = std::pair{-1., 3.};
        }
        else if(k >= 8) {
            std::tie(lower, upper) = std::pair{1., 3.};
        }
        CHECK(drawn[k] >= lower);
        CHECK(drawn[k] < upper);
    }
}

/******************************************************************************/
TEST_CASE(
    "GGenomeBuilder: randomInit() never draws the excluded upper end of a range",
    "[flat][builder]"
) {
    // std::uniform_real_distribution may return its upper end (lower + (upper - lower) * u rounds
    // up); randomInit() must not refuse that value as outside the half-open range ("External value
    // 0.6 is outside the half-open range [0.3, 0.6)"). A range one unit of the last place wide
    // rounds up for about half of the draws, so 200 draws of each type find it with certainty.
    const float f_lower = 1.F;
    const float f_upper = std::nextafter(f_lower, 2.F);
    const double d_lower = 1.;
    const double d_upper = std::nextafter(d_lower, 2.);
    GGenomeBuilder b;
    b.add<float>(200, Genome::Bounds{f_lower, f_upper});
    b.add<double>(200, Genome::Bounds{d_lower, d_upper});
    GBuilderFormsIndividual ind(b.build());

    REQUIRE_NOTHROW(ind.randomInit(ActivityMode::ALL));
    for(const float x : ind.parameterValues<float>()) {
        CHECK(x == f_lower);
    }
    for(const double x : ind.parameterValues<double>()) {
        CHECK(x == d_lower);
    }
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: the calls of a handle may come in any order", "[flat][builder]") {
    const std::vector<double> starts{0.1, 0.2, 0.3};

    GGenomeBuilder one;
    one.add<double>(3, Genome::Bounds{-1., 1.}).label("x").fixed().init(starts).separateGroups();

    GGenomeBuilder other;
    other.add<double>(3, Genome::Bounds{-1., 1.})
        .separateGroups()
        .separateGroups() // a second call changes nothing
        .init(starts)
        .fixed()
        .label("x");

    checkSameGenome(one, other);

    const GGenomeData g = one.build();
    CHECK(g.doubles() == starts);
    REQUIRE(g.layout()->d.groups.size() == 3);
    for(std::uint32_t k = 0; k < 3; ++k) {
        const GroupStructure<double> &group = g.layout()->d.groups[k];
        CHECK(group.start == k);
        CHECK(group.len == 1);
        CHECK(g.layout()->labelName(group.label_id) == "x");
        CHECK_FALSE(group.active);
    }
    CHECK(g.layout()->d.active == std::vector<std::uint8_t>{0, 0, 0});
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: a handle stays usable after further add calls", "[flat][builder]") {
    GGenomeBuilder b;
    auto first = b.add<double>(2, Genome::Bounds{-1., 1.});
    auto ints = b.add<std::int32_t>(2, Genome::Bounds{0, 9});
    b.add<double>(3, Genome::Bounds{-2., 2.});

    first.init(0.5).label("first").fixed();
    ints.separateGroups(); // no further int32 parameters were added: allowed

    const GGenomeData g = b.build();
    CHECK(g.doubles() == std::vector<double>{0.5, 0.5, 0., 0., 0.});
    REQUIRE(g.layout()->d.groups.size() == 2);
    CHECK(g.layout()->labelName(g.layout()->d.groups[0].label_id) == "first");
    CHECK(g.layout()->d.groups[1].label_id == -1);
    CHECK(g.layout()->d.active == std::vector<std::uint8_t>{0, 0, 1, 1, 1});
    CHECK(g.layout()->i.groups.size() == 2);

    // separateGroups() would change the indices of the groups added after it
    CHECK_THROWS_WITH(
        first.separateGroups(),
        Catch::Matchers::ContainsSubstring("before the next one")
    );
    CHECK(b.build().layout()->sameStructure(*g.layout())); // the refused call changed nothing
}

/******************************************************************************/
TEST_CASE(
    "GGenomeBuilder: initRange() narrows the random start of bounded parameters",
    "[flat][builder]"
) {
    GGenomeBuilder b;
    b.add<double>(20, Genome::Bounds{-10., 10.}).initRange(-1., 1.);
    b.add<float>(20, Genome::Bounds{0.f, 100.f}).initRange(40.f, 50.f).separateGroups();
    const GGenomeData g = b.build();

    // The bounds stay; the region of the random start is the init range
    CHECK(g.layout()->d.lower == std::vector<double>(20, -10.));
    CHECK(g.layout()->d.upper == std::vector<double>(20, 10.));
    CHECK(g.layout()->d.init_lower == std::vector<double>(20, -1.));
    CHECK(g.layout()->d.init_upper == std::vector<double>(20, 1.));
    CHECK(g.layout()->f.init_lower == std::vector<float>(20, 40.f));
    CHECK(g.layout()->f.init_upper == std::vector<float>(20, 50.f));
    CHECK(g.doubles() == std::vector<double>(20, 0.)); // the start: the middle of the init range

    GBuilderFormsIndividual ind(g);
    ind.randomInit(ActivityMode::ALL);
    for(const double x : ind.parameterValues<double>()) {
        CHECK(x >= -1.);
        CHECK(x < 1.);
    }
    for(const float x : ind.parameterValues<float>()) {
        CHECK(x >= 40.f);
        CHECK(x < 50.f);
    }
}

/******************************************************************************/
/**
 * The random start of a bounded int32 parameter is drawn from its init range, as for double and
 * float parameters, not from its bounds.
 */
TEST_CASE(
    "GGenomeBuilder: initRange() narrows the random start of bounded int32 parameters",
    "[flat][builder]"
) {
    constexpr std::size_t N = 50;
    GGenomeBuilder b;
    b.add<std::int32_t>(N, Genome::Bounds{0, 1000}).initRange(400, 410);
    b.add<std::int32_t>(N, Genome::Bounds{0, 1000}); // no initRange(): the whole range
    b.add<std::int32_t>(N, Genome::Unbounded{.init_range = {-5, 5}});
    GBuilderFormsIndividual ind(b.build());
    ind.randomInit(ActivityMode::ALL);
    const std::vector<std::int32_t> drawn = ind.parameterValues<std::int32_t>();
    REQUIRE(drawn.size() == 3 * N);

    std::size_t outside_init_range = 0;
    for(std::size_t k = 0; k < N; ++k) {
        CHECK(drawn[k] >= 400);
        CHECK(drawn[k] <= 410); // an int32 range includes both ends
        CHECK(drawn[N + k] >= 0);
        CHECK(drawn[N + k] <= 1000);
        if(drawn[N + k] < 400 || drawn[N + k] > 410) {
            ++outside_init_range;
        }
        CHECK(drawn[2 * N + k] >= -5);
        CHECK(drawn[2 * N + k] <= 5);
    }
    // Without initRange() the start is drawn from all of [0, 1000]: 50 draws that all fall into the
    // 11 values of [400, 410] do not happen
    CHECK(outside_init_range > 0);
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: initRange() refuses what it cannot mean", "[flat][builder]") {
    using Catch::Matchers::ContainsSubstring;
    GGenomeBuilder b;
    auto bounded = b.add<double>(2, Genome::Bounds{-10., 10.});
    auto unbounded = b.add<double>(2, Genome::Unbounded{.init_range = {-1., 1.}});
    auto switches = b.add<bool>(2);
    const GGenomeData before = b.build();

    // A parameter without bounds says the range of its random start in one place, its init_range
    CHECK_THROWS_WITH(unbounded.initRange(-0.5, 0.5), ContainsSubstring("Unbounded{.init_range"));
    CHECK_THROWS_AS(switches.initRange(false, true), Gem::Common::GException);
    // The region lies inside the bounds, lower end first
    CHECK_THROWS_WITH(bounded.initRange(1., -1.), ContainsSubstring("inverted"));
    CHECK_THROWS_WITH(bounded.initRange(-11., 1.), ContainsSubstring("not inside the bounds"));
    CHECK_THROWS_WITH(bounded.initRange(-1., 10.5), ContainsSubstring("not inside the bounds"));
    CHECK(b.build().layout()->sameStructure(*before.layout())); // the refused calls changed nothing

    CHECK_NOTHROW(bounded.initRange(-10., 10.)); // the whole range is inside the bounds
    CHECK_NOTHROW(bounded.initRange(2., 2.));    // a single point: every random start is 2
    CHECK(b.build().layout()->d.init_lower == std::vector<double>{2., 2., -1., -1.});
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: misuse of the named forms is refused when it runs", "[flat][builder]") {
    using Catch::Matchers::ContainsSubstring;
    GGenomeBuilder b;

    SECTION("a count of zero or below") {
        CHECK_THROWS_WITH(
            b.add<double>(0, Genome::Bounds{-5., 5.}),
            ContainsSubstring("asked for 0 parameter(s)")
        );
        CHECK_THROWS_WITH(
            b.add<std::int32_t>(-2, Genome::Bounds{0, 9}),
            ContainsSubstring("asked for -2")
        );
        CHECK_THROWS_AS(b.add<bool>(std::size_t{0}), Gem::Common::GException);
        CHECK(b.build().layout()->d.groups.empty()); // nothing was added
    }

    SECTION("an inverted range") {
        CHECK_THROWS_WITH(b.add<double>(2, Genome::Bounds{5., -5.}), ContainsSubstring("inverted"));
        CHECK_THROWS_WITH(b.add<std::int32_t>(Genome::Bounds{9, 0}), ContainsSubstring("inverted"));
        CHECK_THROWS_WITH(
            b.add<float>(2, Genome::Unbounded{.init_range = {1.f, -1.f}}),
            ContainsSubstring("inverted")
        );
        CHECK_NOTHROW(b.add<double>(Genome::Bounds{4., 4.})); // equal: a fixed parameter
    }

    SECTION("a range of the random start of width 0 for parameters without bounds") {
        // The step of an adaptor is a fraction of the width: the parameters would never move
        CHECK_THROWS_WITH(
            b.add<double>(2, Genome::Unbounded{.init_range = {3., 3.}}),
            ContainsSubstring("width 0")
        );
        CHECK_THROWS_WITH(
            b.add<std::int32_t>(Genome::Unbounded{.init_range = {5, 5}}),
            ContainsSubstring("width 0")
        );
        CHECK(b.build().layout()->d.groups.empty()); // nothing was added
        CHECK(b.build().layout()->i.groups.empty());
    }

    SECTION("a floating-point range that is not finite, or whose width is not") {
        // The widest bounds of a user who means "any value": upper - lower overflows, which would make
        // the parameters NaN. The message names the way to say "no bounds".
        constexpr double MAX = std::numeric_limits<double>::max();
        constexpr double INF = std::numeric_limits<double>::infinity();
        constexpr float FLOAT_NAN = std::numeric_limits<float>::quiet_NaN();
        auto const names_unbounded = ContainsSubstring("Genome::Unbounded{.init_range = {lo, hi}}");
        CHECK_THROWS_WITH(b.add<double>(2, Genome::Bounds{-MAX, MAX}), names_unbounded);
        CHECK_THROWS_WITH(b.add<double>(Genome::Bounds{-INF, INF}), names_unbounded);
        CHECK_THROWS_WITH(b.add<double>(Genome::Bounds{0., INF}), names_unbounded);
        CHECK_THROWS_WITH(b.add<float>(2, Genome::Bounds{FLOAT_NAN, 1.f}), names_unbounded);
        CHECK_THROWS_WITH(b.add<float>(Genome::Bounds{-1.f, FLOAT_NAN}), names_unbounded);
        CHECK_THROWS_WITH(
            b.add<double>(Genome::Unbounded{.init_range = {-INF, 0.}}),
            names_unbounded
        );
        CHECK(b.build().layout()->d.groups.empty()); // nothing was added
        CHECK(b.build().layout()->f.groups.empty());
        CHECK_NOTHROW(b.add<double>(Genome::Bounds{-MAX / 2., MAX / 2.})); // wide, but finite
    }

    SECTION("a floating-point range whose ends have no finite sum") {
        // The centre of the range is half that sum. Guards against a centre at infinity, with which
        // every value of the parameter reads as the largest one in the range.
        constexpr double MAX = std::numeric_limits<double>::max();
        constexpr float FLOAT_MAX = std::numeric_limits<float>::max();
        auto const names_sum = ContainsSubstring("the sum of the ends of the range");
        CHECK_THROWS_WITH(b.add<double>(2, Genome::Bounds{1e308, 1.7e308}), names_sum);
        CHECK_THROWS_WITH(b.add<double>(Genome::Bounds{-MAX, -MAX / 2.}), names_sum);
        CHECK_THROWS_WITH(b.add<float>(Genome::Bounds{FLOAT_MAX / 2.F, FLOAT_MAX}), names_sum);
        CHECK_THROWS_WITH(
            b.add<double>(Genome::Unbounded{.init_range = {1e308, 1.7e308}}),
            names_sum
        );
        CHECK(b.build().layout()->d.groups.empty()); // nothing was added
        CHECK(b.build().layout()->f.groups.empty());

        // A range just below that limit keeps its values
        b.add<double>(1, Genome::Bounds{0., 1.7e308}).init(1.2e308);
        GBuilderFormsIndividual const ind(b.build());
        CHECK(ind.parameterValues<double>().front() == Catch::Approx(1.2e308));
    }

    SECTION("a parameter without bounds that starts next to the largest number") {
        // No bound folds a step back. Guards against algorithms that evaluate infinity or NaN.
        constexpr double MAX = std::numeric_limits<double>::max();
        constexpr float FLOAT_MAX = std::numeric_limits<float>::max();
        auto const refused = ContainsSubstring("passes the largest number of the type");
        auto const from = [](auto lo, auto hi, auto start) {
            GGenomeBuilder one;
            one.add<decltype(start)>(Genome::Unbounded{.init_range = {lo, hi}}).init(start);
            return one.build();
        };
        CHECK_THROWS_WITH(from(-1., 1., MAX), refused);
        CHECK_THROWS_WITH(from(-1., 1., -MAX), refused);
        CHECK_THROWS_WITH(from(-1.F, 1.F, FLOAT_MAX), refused);
        CHECK_THROWS_WITH(from(-MAX / 2., MAX / 2., 0.), refused); // the width beside an end
        // In units of the width: another reason and another way out
        auto const too_narrow = ContainsSubstring("in units of that width");
        CHECK_THROWS_WITH(from(0., 1e-300, 1e10), too_narrow);
        CHECK_THROWS_WITH(from(0., 1e-300, 1e10), ContainsSubstring("a wider init range"));
        CHECK_THROWS_WITH(from(0.F, 1e-34F, 1e5F), too_narrow);
        CHECK_NOTHROW(from(-1., 1., MAX / 2.));
        CHECK_NOTHROW(from(-1.F, 1.F, -FLOAT_MAX / 2.F));
        CHECK_NOTHROW(from(-MAX / 8., MAX / 8., 0.));

        // One that no algorithm moves, and one whose steps are folded back
        b.add<double>(Genome::Unbounded{.init_range = {-1., 1.}}).init(MAX).fixed();
        b.add<double>(Genome::Bounds{0., MAX}).init(MAX / 1.5);
        CHECK_NOTHROW(b.build());
    }

    SECTION("a start vector of another size") {
        auto handle = b.add<double>(3, Genome::Bounds{-5., 5.});
        CHECK_THROWS_WITH(
            handle.init(std::vector<double>{1., 2.}),
            ContainsSubstring("2 start value(s) were given for 3 parameter(s)")
        );
        CHECK_THROWS_AS(
            handle.separateGroups().init(std::vector<double>{1., 2., 3., 4.}),
            Gem::Common::GException
        );
        CHECK(
            b.build().doubles() == std::vector<double>{0., 0., 0.}
        ); // the refused calls set nothing
    }

    SECTION("a start value outside the bounds, when the genome is set") {
        b.add<double>(2, Genome::Bounds{-1., 1.}).init(std::vector<double>{0., 1.5});
        CHECK_THROWS_AS(GBuilderFormsIndividual(b.build()), Gem::Common::GException);
    }

    SECTION("a bounded int32 start value outside the bounds, when the genome is set") {
        // Refused as a double is; guards against 20 being folded silently into [0, 9] (and read as 0)
        b.add<std::int32_t>(2, Genome::Bounds{0, 9}).init(std::vector<std::int32_t>{3, 20});
        CHECK_THROWS_WITH(
            GBuilderFormsIndividual(b.build()),
            ContainsSubstring(
                "External value 20 is outside the range [0, 9] of bounded parameter 1"
            )
        );
    }

    SECTION("the bounds of an int32 parameter are values it may start at") {
        b.add<std::int32_t>(2, Genome::Bounds{0, 9}).init(std::vector<std::int32_t>{0, 9});
        b.add<std::int32_t>(Genome::Unbounded{.init_range = {0, 9}})
            .init(20); // no bounds: any start
        const GBuilderFormsIndividual ind(b.build());
        CHECK(ind.parameterValues<std::int32_t>() == std::vector<std::int32_t>{0, 9, 20});
    }
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: misuse of the named forms does not compile", "[flat][builder]") {
    // The numbers of a range have one type, and it is double, float or int32 -- never bool
    STATIC_REQUIRE(MakesBounds<double, double>);
    STATIC_REQUIRE(MakesBounds<float, float>);
    STATIC_REQUIRE(MakesBounds<std::int32_t, std::int32_t>);
    STATIC_REQUIRE_FALSE(MakesBounds<int, double>);
    STATIC_REQUIRE_FALSE(MakesBounds<bool, bool>);
    STATIC_REQUIRE_FALSE(MakesBounds<unsigned int, unsigned int>);
    STATIC_REQUIRE_FALSE(MakesBounds<std::int64_t, std::int64_t>);
    STATIC_REQUIRE(MakesUnbounded<double>);
    STATIC_REQUIRE(MakesUnbounded<float>);
    STATIC_REQUIRE(MakesUnbounded<std::int32_t>);
    STATIC_REQUIRE_FALSE(MakesUnbounded<bool>);

    // An add call takes the range with numbers of its own type
    STATIC_REQUIRE(CallsAddDoubles<int, Genome::Bounds<double>>);
    STATIC_REQUIRE(CallsAddDoubles<std::size_t, Genome::Unbounded<double>>);
    STATIC_REQUIRE_FALSE(CallsAddDoubles<int, Genome::Bounds<std::int32_t>>);
    STATIC_REQUIRE_FALSE(CallsAddDoubles<int, Genome::Bounds<float>>);
    STATIC_REQUIRE(CallsAddFloats<int, Genome::Bounds<float>>);
    STATIC_REQUIRE_FALSE(CallsAddFloats<int, Genome::Bounds<double>>);
    STATIC_REQUIRE_FALSE(CallsAddFloats<int, Genome::Unbounded<double>>);
    STATIC_REQUIRE(CallsAddInt32s<int, Genome::Unbounded<std::int32_t>>);
    STATIC_REQUIRE_FALSE(CallsAddInt32s<int, Genome::Bounds<double>>);

    // A bool parameter has no range
    STATIC_REQUIRE(CallsAddBools<int>);
    STATIC_REQUIRE_FALSE(CallsAddBools<int, Genome::Bounds<std::int32_t>>);
    STATIC_REQUIRE_FALSE(CallsAddBools<int, Genome::Unbounded<double>>);

    // A count is an integer: a start value written in its place is not taken for one
    STATIC_REQUIRE_FALSE(CallsAddDoubles<double, Genome::Bounds<double>>);
    STATIC_REQUIRE_FALSE(CallsAddInt32s<float, Genome::Bounds<std::int32_t>>);
    STATIC_REQUIRE_FALSE(CallsAddBools<double>);

    // A bool or a character is no count: add<double>(true, ...) would add one parameter, 'a' 97
    STATIC_REQUIRE(CallsAddDoubles<std::size_t, Genome::Bounds<double>>);
    STATIC_REQUIRE(CallsAddDoubles<long, Genome::Bounds<double>>);
    STATIC_REQUIRE_FALSE(CallsAddDoubles<bool, Genome::Bounds<double>>);
    STATIC_REQUIRE_FALSE(CallsAddDoubles<char, Genome::Bounds<double>>);
    STATIC_REQUIRE_FALSE(CallsAddFloats<unsigned char, Genome::Bounds<float>>);
    STATIC_REQUIRE_FALSE(CallsAddInt32s<char8_t, Genome::Bounds<std::int32_t>>);
    STATIC_REQUIRE_FALSE(CallsAddBools<bool>);
    STATIC_REQUIRE_FALSE(CallsAddBools<wchar_t>);
    STATIC_REQUIRE_FALSE(CallsAddBools<char32_t>);

    // Numbers without the name that says what they are: the shape that could be misread
    STATIC_REQUIRE_FALSE(CallsAddDoubles<int, double, double>);
    STATIC_REQUIRE_FALSE(CallsAddInt32s<int, int, int>);
    STATIC_REQUIRE_FALSE(TakesNumbersWithoutName<GGenomeBuilder>);

    // The same for a single parameter: a count, a start value and two bounds told apart by their
    // position only would make add<double>(2, -5., 5.) one parameter with the value 2
    STATIC_REQUIRE(CallsAddDouble<Genome::Bounds<double>>);
    STATIC_REQUIRE(CallsAddInt32<Genome::Unbounded<std::int32_t>>);
    STATIC_REQUIRE(CallsAddBool<>);
    STATIC_REQUIRE_FALSE(CallsAddDouble<int, double, double>);
    STATIC_REQUIRE_FALSE(CallsAddDouble<double, double, double>);
    STATIC_REQUIRE_FALSE(CallsAddDouble<double>);
    STATIC_REQUIRE_FALSE(CallsAddDouble<Genome::Bounds<float>>);
    STATIC_REQUIRE_FALSE(CallsAddInt32<int, int, int>);
    STATIC_REQUIRE_FALSE(CallsAddInt32<int>);
    STATIC_REQUIRE_FALSE(CallsAddBool<bool>);
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: only the builder makes a handle", "[flat][builder]") {
    // A handle refers to a channel and the layout of a builder; a handle made by hand over other
    // storage could not intern its labels, so its constructor is the builder's alone
    STATIC_REQUIRE_FALSE(
        std::is_constructible_v<
            GParameterHandleT<double>,
            ChannelLayout<double> *,
            std::vector<double> *,
            std::size_t,
            GGenomeLayout *>
    );
    STATIC_REQUIRE_FALSE(
        std::is_constructible_v<
            GParameterHandleT<double>,
            ChannelLayout<double> *,
            std::vector<double> *,
            std::size_t>
    );
    STATIC_REQUIRE(std::is_copy_constructible_v<GParameterHandleT<double>>);
}

/******************************************************************************/

TEST_CASE("a start value that the genome cannot hold is warned about once", "[genome][builder]") {
    using Catch::Matchers::ContainsSubstring;
    // Guards against a start value that changes without a word: a float in [0, 1e6) moves in steps of
    // 0.03 near 0
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const no_targets([] { GEM_LOGGER.resetLogTargets(); });
    auto const warnings = [&log] { return log->messagesWith({"The start value", "reads back"}); };

    // Values a genome holds well, a start of 0 and a fixed parameter among them
    GGenomeBuilder fine;
    fine.add<double>(2, Genome::Bounds{0., 1e6}).init(std::vector<double>{0.01, 123.456});
    fine.add<double>(Genome::Bounds{-0.1, 0.3}).init(0.);
    fine.add<double>(Genome::Bounds{7., 7.}).init(7.);
    // Floats in everyday ranges, which read back changed by up to some 1e-5 of themselves
    fine.add<float>(4, Genome::Bounds{0.F, 1.F}).init(std::vector<float>{0.F, 0.1F, 0.01F, 1e-3F});
    fine.add<float>(Genome::Bounds{-10.F, 10.F}).init(0.5F);
    fine.add<float>(Genome::Unbounded{.init_range = {-1.F, 1.F}}).init(1e6F);
    GBuilderFormsIndividual const good(fine.build());
    CHECK(warnings().empty());

    // The same structure many times, and clones: one warning, which names the value and what it became
    auto const build = [] {
        GGenomeBuilder b;
        b.add<float>(3, Genome::Bounds{0.F, 1e6F}).init(std::vector<float>{5e5F, 0.01F, 1e3F});
        return b.build();
    };
    for(int i = 0; i < 3; ++i) {
        GBuilderFormsIndividual const ind(build());
        auto const copy = ind.clone();
        CHECK(ind.parameterValues<float>()[1] != 0.01F);
    }
    auto const once = warnings();
    REQUIRE(once.size() == 1);
    CHECK_THAT(once.front(), ContainsSubstring("0.01") && ContainsSubstring("parameter 1"));
    CHECK_THAT(once.front(), ContainsSubstring("logarithm"));

    // Another structure is warned about on its own: a value that changes by a percent, and a double
    GGenomeBuilder percent;
    percent.add<float>(Genome::Bounds{0.F, 1e6F}).init(1.F); // reads 1.0133
    GBuilderFormsIndividual const slightly(percent.build());
    CHECK(warnings().size() == 2);
    GGenomeBuilder wide;
    wide.add<double>(Genome::Bounds{0., 1e12}).init(1e-5);
    GBuilderFormsIndividual const other(wide.build());
    CHECK(warnings().size() == 3);
}
