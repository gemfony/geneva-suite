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
 * @brief The tests of GCommonMathHelperFunctionsT, one section per function: the sigmoid, the range
 * checks and clamps, the worst and best values of a sort order, the comparisons with NaN, and
 * evenlySpaced(). The algorithms rank and bound every parameter with them; a red means a value
 * leaves its range, an unevaluated individual ranks as good, or a NaN is sorted as a number.
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#include <string>
#include <tuple>
#include <vector>

#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "weft/testing/GAllocationHook.hpp"

using Catch::Approx;
using Gem::Weft::Testing::allocationControl;
using Gem::Weft::Testing::setAllocationCounting;

// --- rationalSigmoid ---------------------------------------------------

TEST_CASE(
    "rationalSigmoid<double>: zero input yields zero output",
    "[common][math][rationalSigmoid]"
) {
    REQUIRE(Gem::Common::rationalSigmoid(0., 10., 1.) == Approx(0.));
    REQUIRE(Gem::Common::rationalSigmoid(0., -5., 2.) == Approx(0.));
}

TEST_CASE(
    "rationalSigmoid<float>: zero input yields zero output",
    "[common][math][rationalSigmoid]"
) {
    REQUIRE(Gem::Common::rationalSigmoid(0.f, 10.f, 1.f) == Approx(0.f));
}

TEST_CASE(
    "rationalSigmoid<double>: output is bounded by ±barrier",
    "[common][math][rationalSigmoid]"
) {
    const double barrier = 10.;
    const double scale = 1.;
    double const large_pos = Gem::Common::rationalSigmoid(1e6, barrier, scale);
    REQUIRE(large_pos > 0.);
    REQUIRE(large_pos < barrier);
    REQUIRE(large_pos == Approx(barrier).epsilon(0.01));

    double const large_neg = Gem::Common::rationalSigmoid(-1e6, barrier, scale);
    REQUIRE(large_neg < 0.);
    REQUIRE(large_neg > -barrier);
    REQUIRE(large_neg == Approx(-barrier).epsilon(0.01));
}

TEST_CASE(
    "rationalSigmoid<float>: output is bounded by ±barrier",
    "[common][math][rationalSigmoid]"
) {
    const float barrier = 5.f;
    const float scale = 1.f;
    float const large_pos = Gem::Common::rationalSigmoid(1e5f, barrier, scale);
    REQUIRE(large_pos > 0.f);
    REQUIRE(large_pos < barrier);
    REQUIRE(large_pos == Approx(barrier).epsilon(0.01));

    float const large_neg = Gem::Common::rationalSigmoid(-1e5f, barrier, scale);
    REQUIRE(large_neg < 0.f);
    REQUIRE(large_neg > -barrier);
    REQUIRE(large_neg == Approx(-barrier).epsilon(0.01));
}

TEST_CASE(
    "rationalSigmoid: an infinite input maps to its limit",
    "[common][math][rationalSigmoid]"
) {
    // Guards against inf / inf: a NaN as the transformed fitness of an infinite raw result
    double const inf = std::numeric_limits<double>::infinity();
    CHECK(Gem::Common::rationalSigmoid(inf, 10., 1.) == 10.);
    CHECK(Gem::Common::rationalSigmoid(-inf, 10., 1.) == -10.);
    float const inf_f = std::numeric_limits<float>::infinity();
    CHECK(Gem::Common::rationalSigmoid(inf_f, 5.f, 2.f) == 5.f);
    CHECK(Gem::Common::rationalSigmoid(-inf_f, 5.f, 2.f) == -5.f);
}

TEST_CASE(
    "rationalSigmoid<double>: antisymmetry f(-x) == -f(x)",
    "[common][math][rationalSigmoid]"
) {
    const double barrier = 10.;
    const double scale = 1.;
    for(double const v : {0.1, 1.0, 5.0, 100.0}) {
        REQUIRE(
            Gem::Common::rationalSigmoid(-v, barrier, scale) ==
            Approx(-Gem::Common::rationalSigmoid(v, barrier, scale))
        );
    }
}

TEST_CASE(
    "rationalSigmoid<float>: antisymmetry f(-x) == -f(x)",
    "[common][math][rationalSigmoid]"
) {
    const float barrier = 3.f;
    const float scale = 2.f;
    for(float const v : {0.1f, 1.0f, 5.0f}) {
        REQUIRE(
            Gem::Common::rationalSigmoid(-v, barrier, scale) ==
            Approx(-Gem::Common::rationalSigmoid(v, barrier, scale))
        );
    }
}

TEST_CASE(
    "rationalSigmoid<double>: steeper curve converges faster",
    "[common][math][rationalSigmoid]"
) {
    const double barrier = 10.;
    const double v = 5.;
    double const slow = Gem::Common::rationalSigmoid(v, barrier, 10.);
    double const fast = Gem::Common::rationalSigmoid(v, barrier, 1.);
    REQUIRE(slow > 0.);
    REQUIRE(fast > 0.);
    REQUIRE(slow < barrier);
    REQUIRE(fast < barrier);
    REQUIRE(fast > slow);
}

TEST_CASE("rationalSigmoid<double>: known value at v==scale", "[common][math][rationalSigmoid]") {
    for(double const s : {1., 2., 5.}) {
        REQUIRE(Gem::Common::rationalSigmoid(s, 10., s) == Approx(5.));
    }
}

TEST_CASE("rationalSigmoid: zero scale throws", "[common][math][rationalSigmoid]") {
    REQUIRE_THROWS_AS(Gem::Common::rationalSigmoid(1., 10., 0.), Gem::Common::GException);
    REQUIRE_THROWS_AS(Gem::Common::rationalSigmoid(1., 10., -1.), Gem::Common::GException);
}

// --- enforceRangeConstraint ----------------------------------------------

TEST_CASE(
    "enforceRangeConstraint: value in range is unchanged",
    "[common][math][enforceRangeConstraint]"
) {
    double v = 5.;
    Gem::Common::enforceRangeConstraint(v, 0., 10.);
    REQUIRE(v == Approx(5.));
}

TEST_CASE(
    "enforceRangeConstraint: value below lower is clamped",
    "[common][math][enforceRangeConstraint]"
) {
    double v = -3.;
    Gem::Common::enforceRangeConstraint(v, 0., 10.);
    REQUIRE(v == Approx(0.));
}

TEST_CASE(
    "enforceRangeConstraint: value above upper is clamped",
    "[common][math][enforceRangeConstraint]"
) {
    double v = 15.;
    Gem::Common::enforceRangeConstraint(v, 0., 10.);
    REQUIRE(v == Approx(10.));
}

TEST_CASE(
    "enforceRangeConstraint: lower > upper throws",
    "[common][math][enforceRangeConstraint]"
) {
    double v = 5.;
    REQUIRE_THROWS_AS(Gem::Common::enforceRangeConstraint(v, 10., 0.), Gem::Common::GException);
}

TEST_CASE(
    "enforceRangeConstraint: boundary values are kept",
    "[common][math][enforceRangeConstraint]"
) {
    double lo = 0.;
    double hi = 10.;
    Gem::Common::enforceRangeConstraint(lo, 0., 10.);
    Gem::Common::enforceRangeConstraint(hi, 0., 10.);
    REQUIRE(lo == Approx(0.));
    REQUIRE(hi == Approx(10.));
}

// --- checkRangeCompliance ------------------------------------------------

TEST_CASE(
    "checkRangeCompliance<fp>: value in range returns true",
    "[common][math][checkRangeCompliance]"
) {
    REQUIRE(Gem::Common::checkRangeCompliance(5., 0., 10.));
    REQUIRE(Gem::Common::checkRangeCompliance(0., 0., 10.));
    REQUIRE(Gem::Common::checkRangeCompliance(10., 0., 10.));
}

TEST_CASE(
    "checkRangeCompliance<fp>: value out of range returns false",
    "[common][math][checkRangeCompliance]"
) {
    REQUIRE_FALSE(Gem::Common::checkRangeCompliance(-1., 0., 10.));
    REQUIRE_FALSE(Gem::Common::checkRangeCompliance(11., 0., 10.));
}

TEST_CASE(
    "checkRangeCompliance<fp>: lower > upper throws",
    "[common][math][checkRangeCompliance]"
) {
    REQUIRE_THROWS_AS(Gem::Common::checkRangeCompliance(5., 10., 0.), Gem::Common::GException);
}

TEST_CASE(
    "checkRangeCompliance<int>: value in range returns true",
    "[common][math][checkRangeCompliance]"
) {
    REQUIRE(Gem::Common::checkRangeCompliance(5, 0, 10));
    REQUIRE(Gem::Common::checkRangeCompliance(0, 0, 10));
    REQUIRE(Gem::Common::checkRangeCompliance(10, 0, 10));
}

TEST_CASE(
    "checkRangeCompliance<int>: value out of range returns false",
    "[common][math][checkRangeCompliance]"
) {
    REQUIRE_FALSE(Gem::Common::checkRangeCompliance(-1, 0, 10));
    REQUIRE_FALSE(Gem::Common::checkRangeCompliance(11, 0, 10));
}

TEST_CASE(
    "checkRangeCompliance<int>: lower > upper throws",
    "[common][math][checkRangeCompliance]"
) {
    REQUIRE_THROWS_AS(Gem::Common::checkRangeCompliance(5, 10, 0), Gem::Common::GException);
}

// --- getWorstCase / getBestCase ------------------------------------------

// The worst case is the extreme of the type: an unevaluated individual must rank below every real
// fitness, also below -5 when higher is better.
TEST_CASE("getWorstCase/getBestCase bool overloads", "[common][math][worstBestCase]") {
    using limits = std::numeric_limits<double>;
    CHECK(Gem::Common::getWorstCase<double>(true) == limits::lowest());
    CHECK(Gem::Common::getBestCase<double>(true) == limits::max());
    CHECK(Gem::Common::getWorstCase<double>(false) == limits::max());
    CHECK(Gem::Common::getBestCase<double>(false) == limits::lowest());
    CHECK(Gem::Common::getWorstCase<float>(true) == std::numeric_limits<float>::lowest());
}

TEST_CASE("getWorstCase/getBestCase SortOrder overloads", "[common][math][worstBestCase]") {
    using so = Gem::Common::SortOrder;
    using limits = std::numeric_limits<double>;
    CHECK(Gem::Common::getWorstCase<double>(so::HIGHER_IS_BETTER) == limits::lowest());
    CHECK(Gem::Common::getBestCase<double>(so::HIGHER_IS_BETTER) == limits::max());
    CHECK(Gem::Common::getWorstCase<double>(so::LOWER_IS_BETTER) == limits::max());
    CHECK(Gem::Common::getBestCase<double>(so::LOWER_IS_BETTER) == limits::lowest());
}

TEST_CASE(
    "ASCENDING_NAN_LAST sorts in ascending order with NaN last",
    "[common][math][comparisons]"
) {
    double const nan = std::numeric_limits<double>::quiet_NaN();
    double const inf = std::numeric_limits<double>::infinity();
    std::vector<double> values{3., nan, -inf, 1., nan, inf, 2.};
    std::ranges::sort(values, Gem::Common::ASCENDING_NAN_LAST);
    CHECK(
        std::vector<double>(values.begin(), values.begin() + 5) ==
        std::vector<double>{-inf, 1., 2., 3., inf}
    );
    CHECK(std::isnan(values[5]));
    CHECK(std::isnan(values[6]));
}

TEST_CASE(
    "The four comparisons of two values: strict and equal and NaN under both sort orders",
    "[common][math][comparisons]"
) {
    using so = Gem::Common::SortOrder;
    using Gem::Common::isBetterOrEqual;
    using Gem::Common::isStrictlyBetter;
    using Gem::Common::isStrictlyWorse;
    using Gem::Common::isWorseOrEqual;
    double const nan = std::numeric_limits<double>::quiet_NaN();
    double const inf = std::numeric_limits<double>::infinity();

    // x, y, sort order, then isStrictlyBetter, isStrictlyWorse, isBetterOrEqual, isWorseOrEqual of (x, y)
    struct Row {
        double x;
        double y;
        so order;
        bool strictly_better;
        bool strictly_worse;
        bool better_or_equal;
        bool worse_or_equal;
    };
    std::vector<Row> rows{
        {1., 2., so::LOWER_IS_BETTER, true, false, true, false},
        {2., 1., so::LOWER_IS_BETTER, false, true, false, true},
        {1., 2., so::HIGHER_IS_BETTER, false, true, false, true},
        {2., 1., so::HIGHER_IS_BETTER, true, false, true, false},
        {-inf, inf, so::LOWER_IS_BETTER, true, false, true, false},
        {-inf, inf, so::HIGHER_IS_BETTER, false, true, false, true},
    };
    for(auto const order : {so::LOWER_IS_BETTER, so::HIGHER_IS_BETTER}) {
        rows.push_back({3., 3., order, false, false, true, true});    // a tie
        rows.push_back({inf, inf, order, false, false, true, true});  // a tie at infinity
        rows.push_back({0., nan, order, true, false, true, false});   // NaN is worse than a number
        rows.push_back({-inf, nan, order, true, false, true, false}); // ... also than an infinity
        rows.push_back({inf, nan, order, true, false, true, false});
        rows.push_back({nan, 0., order, false, true, false, true});
        rows.push_back({nan, nan, order, false, false, true, true}); // two NaN are equal
    }

    for(auto const &r : rows) {
        INFO(
            "x = " << r.x << ", y = " << r.y
                   << ", higher is better: " << (r.order == so::HIGHER_IS_BETTER)
        );
        CHECK(isStrictlyBetter(r.x, r.y, r.order) == r.strictly_better);
        CHECK(isStrictlyWorse(r.x, r.y, r.order) == r.strictly_worse);
        CHECK(isBetterOrEqual(r.x, r.y, r.order) == r.better_or_equal);
        CHECK(isWorseOrEqual(r.x, r.y, r.order) == r.worse_or_equal);
    }
}

TEST_CASE(
    "isBetterOrEqual is the negation of isStrictlyBetter with swapped arguments also for NaN",
    "[common][math][comparisons]"
) {
    // A partition by "better or equal" splits a range exactly where a sort by "strictly better" puts
    // the boundary only if the two relations are each other's negation for every pair of values.
    using so = Gem::Common::SortOrder;
    double const nan = std::numeric_limits<double>::quiet_NaN();
    double const inf = std::numeric_limits<double>::infinity();
    std::vector<double> const values{nan, -inf, -1., 0., 0., 1., inf, nan};

    for(auto const order : {so::LOWER_IS_BETTER, so::HIGHER_IS_BETTER}) {
        for(double const x : values) {
            for(double const y : values) {
                INFO("x = " << x << ", y = " << y);
                bool const better = Gem::Common::isStrictlyBetter(x, y, order);
                bool const worse = Gem::Common::isStrictlyBetter(y, x, order);
                CHECK(Gem::Common::isBetterOrEqual(x, y, order) == not worse);
                CHECK(Gem::Common::isWorseOrEqual(x, y, order) == not better);
                CHECK(Gem::Common::isStrictlyWorse(x, y, order) == worse);
                CHECK_FALSE((better && worse)); // asymmetric
            }
        }
    }
}

// --- checkValueRange -----------------------------------------------------

TEST_CASE(
    "checkValueRange<fp>: value in closed range is returned",
    "[common][math][checkValueRange]"
) {
    REQUIRE(Gem::Common::checkValueRange(5., 0., 10.) == Approx(5.));
    REQUIRE(Gem::Common::checkValueRange(0., 0., 10.) == Approx(0.));
    REQUIRE(Gem::Common::checkValueRange(10., 0., 10.) == Approx(10.));
}

TEST_CASE(
    "checkValueRange<fp>: value out of range throws by default",
    "[common][math][checkValueRange]"
) {
    REQUIRE_THROWS_AS(Gem::Common::checkValueRange(-1., 0., 10.), Gem::Common::GException);
    REQUIRE_THROWS_AS(Gem::Common::checkValueRange(11., 0., 10.), Gem::Common::GException);
}

TEST_CASE(
    "checkValueRange<fp>: warnOnly does not throw and returns the value unchanged",
    "[common][math][checkValueRange]"
) {
    CHECK(Gem::Common::checkValueRange(-1., 0., 10., false, false, true) == -1.);
}

TEST_CASE(
    "checkValueRange<fp>: open boundaries exclude endpoints",
    "[common][math][checkValueRange]"
) {
    REQUIRE_THROWS_AS(
        Gem::Common::checkValueRange(
            0.,
            0.,
            10.,
            Gem::Common::FP_LOWER_OPEN,
            Gem::Common::FP_UPPER_CLOSED
        ),
        Gem::Common::GException
    );
    REQUIRE_THROWS_AS(
        Gem::Common::checkValueRange(
            10.,
            0.,
            10.,
            Gem::Common::FP_LOWER_CLOSED,
            Gem::Common::FP_UPPER_OPEN
        ),
        Gem::Common::GException
    );
}

TEST_CASE("checkValueRange<int>: value in range is returned", "[common][math][checkValueRange]") {
    REQUIRE(Gem::Common::checkValueRange(5, 0, 10) == 5);
    REQUIRE(Gem::Common::checkValueRange(0, 0, 10) == 0);
    REQUIRE(Gem::Common::checkValueRange(10, 0, 10) == 10);
}

TEST_CASE("checkValueRange<int>: value out of range throws", "[common][math][checkValueRange]") {
    REQUIRE_THROWS_AS(Gem::Common::checkValueRange(-1, 0, 10), Gem::Common::GException);
    REQUIRE_THROWS_AS(Gem::Common::checkValueRange(11, 0, 10), Gem::Common::GException);
}

TEST_CASE(
    "checkValueRange<int>: open boundaries exclude endpoints",
    "[common][math][checkValueRange]"
) {
    REQUIRE_THROWS_AS(
        Gem::Common::checkValueRange(0, 0, 10, true /*lowerOpen*/),
        Gem::Common::GException
    );
    REQUIRE_THROWS_AS(
        Gem::Common::checkValueRange(10, 0, 10, false, true /*upperOpen*/),
        Gem::Common::GException
    );
}

TEST_CASE(
    "checkValueRange: lower > upper throws also when only a warning is asked for",
    "[common][math][checkValueRange]"
) {
    CHECK_THROWS_AS(Gem::Common::checkValueRange(5., 10., 0.), Gem::Common::GException);
    CHECK_THROWS_AS(
        Gem::Common::checkValueRange(5., 10., 0., false, false, true),
        Gem::Common::GException
    );
    CHECK_THROWS_AS(
        Gem::Common::checkValueRange(5, 10, 0, false, false, true),
        Gem::Common::GException
    );
}

TEST_CASE(
    "checkValueRange: the named flags select the boundaries and the warning",
    "[common][math][checkValueRange]"
) {
    using namespace Gem::Common;
    CHECK(checkValueRange(0., 0., 1., FP_LOWER_CLOSED, FP_UPPER_OPEN, FP_NO_WARNING, "x") == 0.);
    CHECK_THROWS_AS(
        checkValueRange(1., 0., 1., FP_LOWER_CLOSED, FP_UPPER_OPEN, FP_NO_WARNING, "x"),
        GException
    );
    // A warning instead of an exception returns the value unchanged
    CHECK(checkValueRange(2, 0, 1, FP_LOWER_CLOSED, FP_UPPER_CLOSED, true, "n") == 2);
}

// --- NaN in the range checks ---------------------------------------------

TEST_CASE("Range checks: NaN lies in no range", "[common][math][rangeNaN]") {
    double const nan = std::numeric_limits<double>::quiet_NaN();
    float const nan_f = std::numeric_limits<float>::quiet_NaN();

    CHECK_FALSE(Gem::Common::checkRangeCompliance(nan, 0., 1.));
    CHECK_FALSE(Gem::Common::checkRangeCompliance(nan_f, 0.f, 1.f));

    // Every combination of open and closed boundaries, and also when only a warning is asked for
    for(bool const lower_open : {false, true}) {
        for(bool const upper_open : {false, true}) {
            CHECK_THROWS_AS(
                Gem::Common::checkValueRange(nan, 0., 1., lower_open, upper_open),
                Gem::Common::GException
            );
            CHECK_THROWS_AS(
                Gem::Common::checkValueRange(nan, 0., 1., lower_open, upper_open, true),
                Gem::Common::GException
            );
        }
    }

    double v = nan;
    CHECK_THROWS_AS(Gem::Common::enforceRangeConstraint(v, 0., 1.), Gem::Common::GException);
    CHECK_THROWS_AS(
        Gem::Common::enforceRangeConstraint(v, 0., 1., "caller", true),
        Gem::Common::GException
    );
}

TEST_CASE("Range checks: a NaN boundary is refused", "[common][math][rangeNaN]") {
    double const nan = std::numeric_limits<double>::quiet_NaN();

    CHECK_THROWS_AS(Gem::Common::checkRangeCompliance(0.5, nan, 1.), Gem::Common::GException);
    CHECK_THROWS_AS(Gem::Common::checkRangeCompliance(0.5, 0., nan), Gem::Common::GException);

    double v = 0.5;
    CHECK_THROWS_AS(Gem::Common::enforceRangeConstraint(v, nan, 1.), Gem::Common::GException);
    CHECK_THROWS_AS(Gem::Common::enforceRangeConstraint(v, 0., nan), Gem::Common::GException);

    CHECK_THROWS_AS(
        Gem::Common::checkValueRange(0.5, nan, 1., false, false, true),
        Gem::Common::GException
    );
    CHECK_THROWS_AS(
        Gem::Common::checkValueRange(0.5, 0., nan, false, false, true),
        Gem::Common::GException
    );
}

TEST_CASE("Range checks: infinities are ordinary values", "[common][math][rangeNaN]") {
    double const inf = std::numeric_limits<double>::infinity();

    CHECK(Gem::Common::checkRangeCompliance(inf, 0., inf));
    CHECK_FALSE(Gem::Common::checkRangeCompliance(inf, 0., 1.));
    CHECK(Gem::Common::checkValueRange(-inf, -inf, 0.) == -inf);
    CHECK_THROWS_AS(
        Gem::Common::checkValueRange(-inf, -inf, 0., true, false),
        Gem::Common::GException
    );

    double v = inf;
    CHECK(Gem::Common::enforceRangeConstraint(v, 0., 1.) == 1.);
    CHECK(v == 1.);
}

// --- the caller name of the range checks ---------------------------------------
// A range check runs per value on hot paths (the adaption of every individual) and passes almost
// always. The name of its caller is needed only for a message, so a check that passes builds no
// string from it: guards against a heap allocation per passing check for a caller name longer than
// the small-string buffer. The allocations are counted by replacing the global allocation functions
// in this executable.

TEST_CASE(
    "Range checks: a check that passes allocates nothing even with a long caller name",
    "[common][math][rangeCaller]"
) {
    constexpr const char *CALLER = "a caller name longer than the small-string buffer";
    double d = 0.5;
    float f = 0.5F;
    bool complies = false;

    const std::size_t before = allocationControl().counted;
    setAllocationCounting(true);
    Gem::Common::enforceRangeConstraint(d, 0., 1., CALLER);
    Gem::Common::enforceRangeConstraint(f, 0.F, 1.F, CALLER, true);
    complies = Gem::Common::checkRangeCompliance(0.5, 0., 1., CALLER);
    Gem::Common::checkValueRange(5, 0, 10, false, false, false, CALLER);
    // One allocation that must be counted: without it, a hook that counts nothing would pass. An
    // explicit call of the allocation function is never elided by the compiler.
    ::operator delete(::operator new(1));
    setAllocationCounting(false);

    CHECK(allocationControl().counted - before == 1);
    CHECK(complies);
    CHECK(d == 0.5);
    CHECK(f == 0.5F);
}

TEST_CASE(
    "Range checks: a failed check names its caller in brackets and has no brackets without one",
    "[common][math][rangeCaller]"
) {
    const auto message = [](auto &&check) -> std::string {
        try {
            check();
        }
        catch(Gem::Common::GException const &e) {
            return e.what();
        }
        return {};
    };

    double v = 0.5;
    const std::string named =
        message([&] { Gem::Common::enforceRangeConstraint(v, 1., 0., "the caller"); });
    CHECK(named.contains("[the caller] Lower boundary > upper boundary"));

    const std::string unnamed = message([&] { Gem::Common::enforceRangeConstraint(v, 1., 0.); });
    CHECK(unnamed.contains("Lower boundary > upper boundary"));
    CHECK(not unnamed.contains("] Lower boundary"));

    double nan = std::numeric_limits<double>::quiet_NaN();
    const std::string nan_named =
        message([&] { Gem::Common::enforceRangeConstraint(nan, 0., 1., "the caller"); });
    CHECK(nan_named.contains("[the caller] value NaN lies in no range"));

    const std::string variable = message([&] {
        Gem::Common::checkValueRange(
            11,
            0,
            10,
            false,
            false,
            false,
            "a long variable name, beyond SSO"
        );
    });
    CHECK(variable.contains("of variable a long variable name, beyond SSO"));
}

// --- getMinMax -----------------------------------------------------------

TEST_CASE("getMinMax 1D: returns correct min and max", "[common][math][getMinMax]") {
    std::vector<double> const v{3., 1., 4., 1., 5., 9., 2., 6.};
    auto [lo, hi] = Gem::Common::getMinMax(v);
    REQUIRE(lo == Approx(1.));
    REQUIRE(hi == Approx(9.));
}

TEST_CASE("getMinMax 1D: two-element vector", "[common][math][getMinMax]") {
    std::vector<int> const v{7, 3};
    auto [lo, hi] = Gem::Common::getMinMax(v);
    REQUIRE(lo == 3);
    REQUIRE(hi == 7);
}

TEST_CASE("getMinMax 1D: one element is both minimum and maximum", "[common][math][getMinMax]") {
    auto [lo, hi] = Gem::Common::getMinMax(std::vector<double>{1.5});
    REQUIRE(lo == 1.5);
    REQUIRE(hi == 1.5);
}

TEST_CASE("getMinMax 1D: an empty vector throws", "[common][math][getMinMax]") {
    REQUIRE_THROWS_AS(Gem::Common::getMinMax(std::vector<double>{}), Gem::Common::GException);
}

TEST_CASE(
    "getMinMax 2D: returns correct extremes for both dimensions",
    "[common][math][getMinMax]"
) {
    using T = std::tuple<double, double>;
    std::vector<T> const v{{1., 10.}, {3., 2.}, {2., 8.}};
    auto [min_x, max_x, min_y, max_y] = Gem::Common::getMinMax(v);
    REQUIRE(min_x == Approx(1.));
    REQUIRE(max_x == Approx(3.));
    REQUIRE(min_y == Approx(2.));
    REQUIRE(max_y == Approx(10.));
}

TEST_CASE("getMinMax 2D: one entry is both minimum and maximum", "[common][math][getMinMax]") {
    using T = std::tuple<double, double>;
    auto [min_x, max_x, min_y, max_y] = Gem::Common::getMinMax(std::vector<T>{{1., 2.}});
    REQUIRE(min_x == 1.);
    REQUIRE(max_x == 1.);
    REQUIRE(min_y == 2.);
    REQUIRE(max_y == 2.);
}

TEST_CASE("getMinMax 2D: an empty vector throws", "[common][math][getMinMax]") {
    using T = std::tuple<double, double>;
    REQUIRE_THROWS_AS(Gem::Common::getMinMax(std::vector<T>{}), Gem::Common::GException);
}

TEST_CASE(
    "getMinMax 3D: returns correct extremes for all three dimensions",
    "[common][math][getMinMax]"
) {
    using T = std::tuple<double, double, double>;
    std::vector<T> const v{{1., 10., 100.}, {3., 2., 50.}, {2., 8., 200.}};
    auto [min_x, max_x, min_y, max_y, min_z, max_z] = Gem::Common::getMinMax(v);
    REQUIRE(min_x == Approx(1.));
    REQUIRE(max_x == Approx(3.));
    REQUIRE(min_y == Approx(2.));
    REQUIRE(max_y == Approx(10.));
    REQUIRE(min_z == Approx(50.));
    REQUIRE(max_z == Approx(200.));
}

TEST_CASE(
    "getMinMax 4D: returns correct extremes for all four dimensions",
    "[common][math][getMinMax]"
) {
    using T = std::tuple<double, double, double, double>;
    std::vector<T> const v{{1., 10., 100., 1000.}, {3., 2., 50., 500.}, {2., 8., 200., 2000.}};
    auto [min_x, max_x, min_y, max_y, min_z, max_z, min_w, max_w] = Gem::Common::getMinMax(v);
    REQUIRE(min_x == Approx(1.));
    REQUIRE(max_x == Approx(3.));
    REQUIRE(min_y == Approx(2.));
    REQUIRE(max_y == Approx(10.));
    REQUIRE(min_z == Approx(50.));
    REQUIRE(max_z == Approx(200.));
    REQUIRE(min_w == Approx(500.));
    REQUIRE(max_w == Approx(2000.));
}

// --- GMean ---------------------------------------------------------------

TEST_CASE("GMean: single element returns that element", "[common][math][GMean]") {
    std::vector<double> const v{7.5};
    REQUIRE(Gem::Common::mean(v) == Approx(7.5));
}

TEST_CASE("GMean: known arithmetic mean", "[common][math][GMean]") {
    std::vector<double> const v{1., 2., 3., 4., 5.};
    REQUIRE(Gem::Common::mean(v) == Approx(3.));
}

TEST_CASE("GMean: constant vector returns the constant", "[common][math][GMean]") {
    std::vector<double> const v(10, 4.2);
    REQUIRE(Gem::Common::mean(v) == Approx(4.2));
}

TEST_CASE("GMean: empty vector throws", "[common][math][GMean]") {
    REQUIRE_THROWS_AS(Gem::Common::mean(std::vector<double>{}), Gem::Common::GException);
}

// --- standardDeviation --------------------------------------------------

TEST_CASE("standardDeviation: single element gives sigma=0", "[common][math][standardDeviation]") {
    std::vector<double> const v{3.7};
    auto [mean, sigma] = Gem::Common::standardDeviation(v);
    REQUIRE(mean == Approx(3.7));
    REQUIRE(sigma == Approx(0.));
}

TEST_CASE("standardDeviation: constant vector gives sigma=0", "[common][math][standardDeviation]") {
    std::vector<double> const v(5, 2.0);
    auto [mean, sigma] = Gem::Common::standardDeviation(v);
    REQUIRE(mean == Approx(2.0));
    REQUIRE(sigma == Approx(0.));
}

TEST_CASE("standardDeviation: known values 1 to 5", "[common][math][standardDeviation]") {
    std::vector<double> const v{1., 2., 3., 4., 5.};
    auto [mean, sigma] = Gem::Common::standardDeviation(v);
    REQUIRE(mean == Approx(3.));
    REQUIRE(sigma == Approx(std::sqrt(2.5)));
}

TEST_CASE(
    "standardDeviation: the small ones of many floats count",
    "[common][math][standardDeviation]"
) {
    // Beside 1e8 a float sum does not notice a 1 (its last digit is worth 8). Guards against a mean and
    // a deviation in which the small values are lost.
    std::vector<float> v(1001, 1.F);
    v.front() = 1e8F;
    CHECK(Gem::Common::mean(v) == static_cast<float>((1e8 + 1000.) / 1001.));
    std::vector<float> spread(100001, 1.F);
    spread.front() = 1e4F;
    for(std::size_t i = 1; i < spread.size(); ++i) {
        spread[i] = i % 2 == 0 ? 0.F : 2.F;
    }
    std::vector<double> const exact(spread.begin(), spread.end());
    auto const [mean, sigma] = Gem::Common::standardDeviation(spread);
    auto const [exact_mean, exact_sigma] = Gem::Common::standardDeviation(exact);
    CHECK(mean == Approx(exact_mean).epsilon(1e-6));
    CHECK(sigma == Approx(exact_sigma).epsilon(1e-6));
}

// --- powSmallPosInt ------------------------------------------------------

TEST_CASE("powSmallPosInt: compile-time integer powers", "[common][math][powSmallPosInt]") {
    static_assert(Gem::Common::powSmallPosInt<2, 0>() == 1);
    static_assert(Gem::Common::powSmallPosInt<5, 0>() == 1);
    static_assert(Gem::Common::powSmallPosInt<7, 1>() == 7);
    static_assert(Gem::Common::powSmallPosInt<2, 1>() == 2);
    static_assert(Gem::Common::powSmallPosInt<2, 2>() == 4);
    static_assert(Gem::Common::powSmallPosInt<2, 8>() == 256);
    static_assert(Gem::Common::powSmallPosInt<3, 3>() == 27);
    static_assert(Gem::Common::powSmallPosInt<3, 4>() == 81);
    static_assert(Gem::Common::powSmallPosInt<10, 3>() == 1000);
    SUCCEED();
}

// --- subtractVec / addVec ------------------------------------------------

TEST_CASE("subtractVec: element-wise subtraction", "[common][math][subtractVec]") {
    std::vector<double> a{5., 7., 9.};
    std::vector<double> const b{1., 2., 3.};
    Gem::Common::subtractVec(a, b);
    REQUIRE(a[0] == Approx(4.));
    REQUIRE(a[1] == Approx(5.));
    REQUIRE(a[2] == Approx(6.));
}

TEST_CASE("addVec: element-wise addition", "[common][math][addVec]") {
    std::vector<double> a{1., 2., 3.};
    std::vector<double> const b{4., 5., 6.};
    Gem::Common::addVec(a, b);
    REQUIRE(a[0] == Approx(5.));
    REQUIRE(a[1] == Approx(7.));
    REQUIRE(a[2] == Approx(9.));
}

TEST_CASE(
    "subtractVec/addVec: inverse operations cancel out",
    "[common][math][subtractVec][addVec]"
) {
    std::vector<double> original{3., 1., 4., 1., 5.};
    std::vector<double> a = original;
    std::vector<double> const b{2., 7., 1., 8., 2.};
    Gem::Common::addVec(a, b);
    Gem::Common::subtractVec(a, b);
    for(std::size_t i = 0; i < a.size(); ++i) {
        REQUIRE(a[i] == Approx(original[i]));
    }
}

TEST_CASE("subtractVec: size mismatch throws", "[common][math][subtractVec]") {
    std::vector<double> a{1., 2.};
    std::vector<double> const b{3., 4., 5.};
    REQUIRE_THROWS_AS(Gem::Common::subtractVec(a, b), Gem::Common::GException);
}

TEST_CASE("addVec: size mismatch throws", "[common][math][addVec]") {
    std::vector<double> a{1., 2.};
    std::vector<double> const b{3.};
    REQUIRE_THROWS_AS(Gem::Common::addVec(a, b), Gem::Common::GException);
}

// --- multVecConst -------------------------------------------------------

TEST_CASE(
    "multVecConst: each element is multiplied by the constant",
    "[common][math][multVecConst]"
) {
    std::vector<double> a{1., 2., 3.};
    Gem::Common::multVecConst(a, 3.);
    REQUIRE(a[0] == Approx(3.));
    REQUIRE(a[1] == Approx(6.));
    REQUIRE(a[2] == Approx(9.));
}

TEST_CASE("multVecConst: multiply by 0 gives zero vector", "[common][math][multVecConst]") {
    std::vector<double> a{1., 2., 3.};
    Gem::Common::multVecConst(a, 0.);
    for(auto const v : a) {
        REQUIRE(v == Approx(0.));
    }
}

// --- sumTupleVec / squareSumTupleVec / productSumTupleVec ---------------

TEST_CASE("sumTupleVec: sums x- and y-components independently", "[common][math][sumTupleVec]") {
    using T = std::tuple<double, double>;
    std::vector<T> const v{{1., 2.}, {3., 4.}, {5., 6.}};
    auto [sx, sy] = Gem::Common::sumTupleVec(v);
    REQUIRE(sx == Approx(9.));
    REQUIRE(sy == Approx(12.));
}

TEST_CASE(
    "squareSumTupleVec: sums squares of x- and y-components",
    "[common][math][squareSumTupleVec]"
) {
    using T = std::tuple<double, double>;
    std::vector<T> const v{{1., 2.}, {3., 4.}};
    auto [sqx, sqy] = Gem::Common::squareSumTupleVec(v);
    REQUIRE(sqx == Approx(10.));
    REQUIRE(sqy == Approx(20.));
}

TEST_CASE("productSumTupleVec: sums x*y products", "[common][math][productSumTupleVec]") {
    using T = std::tuple<double, double>;
    std::vector<T> const v{{1., 2.}, {3., 4.}};
    double const ps = Gem::Common::productSumTupleVec(v);
    REQUIRE(ps == Approx(14.));
}

// --- squareDeviation -----------------------------------------------------

TEST_CASE(
    "squareDeviation: points exactly on a line give zero deviation",
    "[common][math][squareDeviation]"
) {
    using T = std::tuple<double, double>;
    std::vector<T> const pts{{0., 1.}, {1., 3.}, {2., 5.}, {3., 7.}};
    REQUIRE(Gem::Common::squareDeviation(pts, 1., 2.) == Approx(0.).margin(1e-10));
}

TEST_CASE(
    "squareDeviation: offset points give positive deviation",
    "[common][math][squareDeviation]"
) {
    using T = std::tuple<double, double>;
    std::vector<T> const pts{{0., 1.}, {1., 2.}, {2., 3.}};
    REQUIRE(Gem::Common::squareDeviation(pts, 0., 1.) == Approx(3.));
}

// --- getRegressionParameters ---------------------------------------------

TEST_CASE(
    "getRegressionParameters: empty data returns zeros",
    "[common][math][getRegressionParameters]"
) {
    using T = std::tuple<double, double>;
    auto [a, sa, b, sb] = Gem::Common::getRegressionParameters(std::vector<T>{});
    REQUIRE(a == Approx(0.));
    REQUIRE(sa == Approx(0.));
    REQUIRE(b == Approx(0.));
    REQUIRE(sb == Approx(0.));
}

TEST_CASE(
    "getRegressionParameters: points on y=2x+1 recover a=1 and b=2",
    "[common][math][getRegressionParameters]"
) {
    using T = std::tuple<double, double>;
    std::vector<T> const pts{{0., 1.}, {1., 3.}, {2., 5.}, {3., 7.}};
    auto [a, sa, b, sb] = Gem::Common::getRegressionParameters(pts);
    REQUIRE(a == Approx(1.).margin(1e-10));
    REQUIRE(b == Approx(2.).margin(1e-10));
    REQUIRE(sa == Approx(0.).margin(1e-10));
    REQUIRE(sb == Approx(0.).margin(1e-10));
}

TEST_CASE(
    "getRegressionParameters: the line does not depend on how far from 0 the points lie",
    "[common][math][getRegressionParameters]"
) {
    // Slope 2 and the same scatter at every offset; 1.7e9 is a Unix time. Guards against differences of
    // sums of squares, in which the spread of such x values is lost: the slope came out as -0.1 there,
    // its error as NaN.
    auto const line_at = [](double offset) {
        std::vector<std::tuple<double, double>> pts;
        pts.reserve(20);
        for(int i = 0; i < 20; ++i) {
            pts.emplace_back(offset + i, (2. * i) + (i % 2 == 0 ? 0.25 : -0.25));
        }
        return Gem::Common::getRegressionParameters(pts);
    };
    auto const [a_0, sa_0, b_0, sb_0] = line_at(0.);
    CHECK(b_0 == Approx(2.).margin(0.01));
    // The errors of the textbook formulas at offset 0: sigma = sqrt(dev / 18), Sxx = 665
    CHECK(sb_0 == Approx(0.262531 / std::sqrt(665.)).epsilon(1e-3));
    CHECK(sa_0 == Approx(0.262531 * std::sqrt(2470. / (20. * 665.))).epsilon(1e-3));
    for(double const offset : {1e6, 1e8, 1.7e9, -1.7e9}) {
        CAPTURE(offset);
        auto const [a, sa, b, sb] = line_at(offset);
        CHECK(b == Approx(b_0).epsilon(1e-6));
        CHECK(sb == Approx(sb_0).epsilon(1e-6));
        CHECK(a + (b * offset) == Approx(a_0).margin(1e-4));
        CHECK(sa == Approx(sb_0 * std::abs(offset)).epsilon(1e-3));
    }
}

TEST_CASE(
    "getRegressionParameters: points that share one x are refused",
    "[common][math][getRegressionParameters]"
) {
    // Points at one x determine no slope; guards against a line made of rounding noise.
    using T = std::tuple<double, double>;
    std::vector<T> const pts{{0.01, 0.5}, {0.01, 0.6}, {0.01, 0.55}};
    REQUIRE_THROWS_AS(Gem::Common::getRegressionParameters(pts), Gem::Common::GException);
    REQUIRE_THROWS_AS(
        Gem::Common::getRegressionParameters(std::vector<T>{{1., 2.}}),
        Gem::Common::GException
    );
}

// --- ratioWithError ------------------------------------------------------

TEST_CASE("ratioWithError: known ratio and propagated error", "[common][math][ratioWithError]") {
    auto [ratio, err] = Gem::Common::ratioWithError(6., 0.3, 2., 0.1);
    REQUIRE(ratio == Approx(3.));
    REQUIRE(err == Approx(0.15 * std::sqrt(2.)));
}

TEST_CASE("ratioWithError: each error contributes on its own", "[common][math][ratioWithError]") {
    // Only the numerator is uncertain: the error is s_error / p
    auto [r1, e1] = Gem::Common::ratioWithError(6., 0.4, 2., 0.);
    CHECK(r1 == Approx(3.));
    CHECK(e1 == Approx(0.2));
    // Only the denominator is uncertain: the error is s * p_error / p^2
    auto [r2, e2] = Gem::Common::ratioWithError(6., 0., 2., 0.2);
    CHECK(r2 == Approx(3.));
    CHECK(e2 == Approx(0.3));
    // Exact quantities have an exact ratio
    auto [r3, e3] = Gem::Common::ratioWithError(1.f, 0.f, 4.f, 0.f);
    CHECK(r3 == Approx(0.25f));
    CHECK(e3 == 0.f);
}

TEST_CASE("ratioWithError: division by zero throws", "[common][math][ratioWithError]") {
    REQUIRE_THROWS_AS(Gem::Common::ratioWithError(4., 0.1, 0., 0.1), Gem::Common::GException);
}

// --- getRatioError / getRatioErrors --------------------------------------

TEST_CASE(
    "getRatioError: carries the position and takes the ratio of ratioWithError()",
    "[common][math][getRatioError]"
) {
    auto const s = std::tuple<double, double, double, double>{2., 0.5, 6., 0.3};
    auto const p = std::tuple<double, double, double, double>{2., 0.5, 2., 0.1};
    auto [x, xe, ratio, err] = Gem::Common::getRatioError(s, p);
    auto [expected_ratio, expected_err] = Gem::Common::ratioWithError(6., 0.3, 2., 0.1);
    REQUIRE(x == Approx(2.));
    REQUIRE(xe == Approx(0.));
    REQUIRE(ratio == Approx(expected_ratio));
    REQUIRE(err == Approx(expected_err));
}

TEST_CASE("getRatioError: division by zero throws", "[common][math][getRatioError]") {
    auto const s = std::tuple<double, double, double, double>{1., 0., 4., 0.1};
    auto const p = std::tuple<double, double, double, double>{1., 0., 0., 0.1};
    REQUIRE_THROWS_AS(Gem::Common::getRatioError(s, p), Gem::Common::GException);
}

TEST_CASE("getRatioError: different positions throw", "[common][math][getRatioError]") {
    auto const s = std::tuple<double, double, double, double>{1., 0., 4., 0.1};
    auto const p = std::tuple<double, double, double, double>{2., 0., 2., 0.1};
    REQUIRE_THROWS_AS(Gem::Common::getRatioError(s, p), Gem::Common::GException);
}

TEST_CASE("getRatioErrors: size mismatch throws", "[common][math][getRatioErrors]") {
    using T4 = std::tuple<double, double, double, double>;
    std::vector<T4> const sn{{1., 0., 2., 0.1}};
    std::vector<T4> const pn{{1., 0., 1., 0.1}, {2., 0., 1., 0.1}};
    REQUIRE_THROWS_AS(Gem::Common::getRatioErrors(sn, pn), Gem::Common::GException);
}

TEST_CASE("getRatioErrors: applies getRatioError element-wise", "[common][math][getRatioErrors]") {
    using T4 = std::tuple<double, double, double, double>;
    std::vector<T4> const sn{{1., 0., 4., 0.}, {1., 0., 4., 0.}};
    std::vector<T4> const pn{{1., 0., 2., 0.}, {1., 0., 2., 0.}};
    auto const result = Gem::Common::getRatioErrors(sn, pn);
    REQUIRE(result.size() == 2);
    for(const auto &r : result) {
        REQUIRE(std::get<2>(r) == Approx(2.));
    }
}

// --- isClose -------------------------------------------------------------

TEST_CASE("isClose: value within margin returns true", "[common][math][isClose]") {
    REQUIRE(Gem::Common::isClose(0.5, 0.5));
    REQUIRE(Gem::Common::isClose(0.50001, 0.5, 0.001));
    REQUIRE(Gem::Common::isClose(-1e-6, 0., 1e-5));
}

TEST_CASE("isClose: value outside margin returns false", "[common][math][isClose]") {
    REQUIRE_FALSE(Gem::Common::isClose(1.0, 0.0));
    REQUIRE_FALSE(Gem::Common::isClose(0.1, 0.0, 0.05));
}

TEST_CASE("isClose: exact zero target", "[common][math][isClose]") {
    REQUIRE(Gem::Common::isClose(0.));
    REQUIRE_FALSE(Gem::Common::isClose(1.0));
}

// --- evenlySpaced --------------------------------------------------------

TEST_CASE(
    "evenlySpaced: n values from lower to upper with both ends included",
    "[common][math][evenlySpaced]"
) {
    using Gem::Common::evenlySpaced;

    CHECK(evenlySpaced<double>(5, 0., 1.) == std::vector<double>{0., 0.25, 0.5, 0.75, 1.});
    CHECK(evenlySpaced<double>(2, -1., 1.) == std::vector<double>{-1., 1.});
    CHECK(evenlySpaced<float>(3, 1.F, 2.F) == std::vector<float>{1.F, 1.5F, 2.F});
    CHECK(evenlySpaced<double>(3, 1., -1.) == std::vector<double>{1., 0., -1.}); // downwards
    // Both ends exactly, also where lower + (upper - lower) * 1 would round away from upper
    CHECK(evenlySpaced<double>(7, -2., -1.3).front() == -2.);
    CHECK(evenlySpaced<double>(7, -2., -1.3).back() == -1.3);

    // Integers: rounded to the nearest one; a short interval with many steps repeats values
    CHECK(evenlySpaced<std::int32_t>(5, 0, 8) == std::vector<std::int32_t>{0, 2, 4, 6, 8});
    CHECK(evenlySpaced<std::int32_t>(4, 0, 1) == std::vector<std::int32_t>{0, 0, 1, 1});
    // The width of the whole range of the type does not overflow
    const auto full = evenlySpaced<std::int32_t>(
        3,
        std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()
    );
    REQUIRE(full.size() == 3);
    CHECK(full.front() == std::numeric_limits<std::int32_t>::min());
    CHECK((full[1] == 0 || full[1] == -1)); // an overflowed width shows in the middle
    CHECK(full.back() == std::numeric_limits<std::int32_t>::max());
}

TEST_CASE("evenlySpacedAt: one value of a grid too large to hold", "[common][math][evenlySpaced]") {
    using Gem::Common::evenlySpacedAt;
    // Every integer of the type, each at its place
    constexpr std::int32_t MIN = std::numeric_limits<std::int32_t>::min();
    constexpr std::int32_t MAX = std::numeric_limits<std::int32_t>::max();
    constexpr std::size_t N = std::size_t{1} << 32U;
    CHECK(evenlySpacedAt(N, MIN, MAX, 0) == MIN);
    CHECK(evenlySpacedAt(N, MIN, MAX, 1) == MIN + 1);
    CHECK(evenlySpacedAt(N, MIN, MAX, N / 2) == 0);
    CHECK(evenlySpacedAt(N, MIN, MAX, N - 1) == MAX);
    CHECK_THROWS_AS(evenlySpacedAt(3, 0., 1., 3), Gem::Common::GException);
    CHECK_THROWS_AS(evenlySpacedAt(1, 0., 1., 0), Gem::Common::GException);
}

TEST_CASE("evenlySpaced: fewer than two values are refused", "[common][math][evenlySpaced]") {
    CHECK_THROWS_AS(Gem::Common::evenlySpaced<double>(1, 0., 1.), Gem::Common::GException);
    CHECK_THROWS_AS(Gem::Common::evenlySpaced<double>(0, 0., 1.), Gem::Common::GException);
}

TEST_CASE("evenlySpaced: 64-bit integers keep both ends and the interval", "[common][math]") {
    using Gem::Common::evenlySpaced;
    using Gem::Common::evenlySpacedAt;
    using signed_limits = std::numeric_limits<std::int64_t>;
    constexpr auto U_MAX = std::numeric_limits<std::uint64_t>::max();
    auto const whole = evenlySpaced<std::int64_t>(5, signed_limits::min(), signed_limits::max());
    CHECK(whole.front() == signed_limits::min());
    CHECK(whole[2] == 0);
    CHECK(whole.back() == signed_limits::max());
    CHECK(std::ranges::is_sorted(whole));
    CHECK(
        evenlySpaced<std::uint64_t>(3, 0, U_MAX) ==
        std::vector<std::uint64_t>{0, std::uint64_t{1} << 63U, U_MAX}
    );
    CHECK(
        evenlySpaced<std::uint64_t>(3, U_MAX, 0) ==
        std::vector<std::uint64_t>{U_MAX, std::uint64_t{1} << 63U, 0}
    );

    // Beyond 2^53 a double cannot hold the ends: no value may lie outside of them
    constexpr std::int64_t LOWER = 9'007'199'254'740'993; // 2^53 + 1
    for(std::int64_t const value : evenlySpaced<std::int64_t>(9, LOWER, LOWER + 2)) {
        CHECK(value >= LOWER);
        CHECK(value <= LOWER + 2);
    }
    CHECK(evenlySpacedAt<std::int64_t>(9, LOWER, LOWER + 2, 0) == LOWER);
    CHECK(evenlySpacedAt<std::int64_t>(9, LOWER, LOWER + 2, 8) == LOWER + 2);
}
