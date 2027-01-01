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

/********************************************************************************
 *
 * Tests of the normalized genome: a bounded parameter is held internally in
 * normalized coordinates, [-0.5, 0.5), and mapped to its external range [lower, upper)
 * on access; an unbounded one takes its scale from its init range. The
 * cases cover:
 *
 *   - the reflecting fold contract;
 *   - faithful value round-trip across magnitudes, incl. offset/narrow boxes
 *     (the cancellation case the normalized model fixes);
 *   - bounded and unbounded parameters coexisting on one genome;
 *   - initialisation staying within a constrained parameter's range;
 *   - out-of-range EXTERNAL writes throw (incl. exactly the open upper); internal
 *     writes fold; the internal store stays in [-0.5, 0.5).
 *
 ********************************************************************************/

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "common/GExceptions.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeLayout.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"

using namespace Gem::Geneva;
using namespace Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace Gem::Tests {

/******************************************************************************/
/**
 * A flat individual: n constrained doubles in [lo, hi). Used to exercise the genome
 * read/write/round-trip contract under offset / narrow boxes.
 */
class GNgBoxIndividual : public GGenomeT<GNgBoxIndividual> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GNgBoxIndividual";

    GNgBoxIndividual() {
        build(3, -10., 10.);
    }
    GNgBoxIndividual(std::size_t n, double lo, double hi) {
        build(n, lo, hi);
    }

    [[nodiscard]] OA::GAdaptionConfig getAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        for(std::size_t i = 0; i < cfg.doubleGroups().size(); i++) {
            cfg.groupDouble(i).gauss(
                {.sigma = 0.1,
                 .sigma_sigma = 0.8,
                 .min_sigma = 1e-3,
                 .max_sigma = 0.5,
                 .adaption_probability = 1.}
            );
        }
        return cfg;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        double s = 0.;
        for(double const x : v) {
            s += x * x;
        }
        return {s};
    }

private:
    void build(std::size_t n, double lo, double hi) {
        GGenomeBuilder b;
        b.add<double>(n, Genome::Bounds{lo, hi});
        this->setGenome(b.build());
    }
};

/******************************************************************************/
/** A flat individual with one float in the given range, one without bounds. */
class GNgBoundsFloat : public GGenomeT<GNgBoundsFloat> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GNgBoundsFloat";

    explicit GNgBoundsFloat(float lower = 0.F, float upper = 1.F) {
        GGenomeBuilder b;
        b.add<float>(Genome::Bounds{lower, upper});
        b.add<float>(Genome::Unbounded{.init_range = {-1.F, 1.F}});
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/******************************************************************************/
/** A flat individual with n_double doubles and n_float floats, both in [-2, 6). */
class GNgFpIndividual : public GGenomeT<GNgFpIndividual> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GNgFpIndividual";

    GNgFpIndividual() {
        build(1, 0);
    }
    GNgFpIndividual(std::size_t n_double, std::size_t n_float) {
        build(n_double, n_float);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }

private:
    void build(std::size_t n_double, std::size_t n_float) {
        GGenomeBuilder b;
        b.add<double>(n_double, Genome::Bounds{-2., 6.});
        if(n_float > 0) {
            b.add<float>(n_float, Genome::Bounds{-2.F, 6.F});
        }
        this->setGenome(b.build());
    }
};

/******************************************************************************/
/**
 * A flat individual mixing a constrained group and an unbounded (plain) group on ONE
 * genome -- exercising bounded/unbounded coexistence.
 */
class GNgMixedIndividual : public GGenomeT<GNgMixedIndividual> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GNgMixedIndividual";

    GNgMixedIndividual() {
        build();
    }

    [[nodiscard]] OA::GAdaptionConfig getAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        for(std::size_t i = 0; i < cfg.doubleGroups().size(); i++) {
            cfg.groupDouble(i).gauss(
                {.sigma = 0.1,
                 .sigma_sigma = 0.8,
                 .min_sigma = 1e-3,
                 .max_sigma = 0.5,
                 .adaption_probability = 1.}
            );
        }
        return cfg;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        double s = 0.;
        for(double const x : v) {
            s += x * x;
        }
        return {s};
    }

private:
    void build() {
        GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-1., 1.}); // bounded
        b.add<double>(
            2,
            Genome::Unbounded{.init_range = {-10., 10.}}
        ); // unbounded (the [min,max] is only the init range)
        this->setGenome(b.build());
    }
};

/******************************************************************************/
/**
 * A flat individual fed an externally-built genome, for exercising the GGenomeBuilder ergonomics
 * (vector-of-starts groups, random-init helpers).
 */
class GNgErgoIndividual : public GGenomeT<GNgErgoIndividual> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GNgErgoIndividual";

    GNgErgoIndividual() = default;
    explicit GNgErgoIndividual(const GGenomeData &g) {
        this->setGenome(g);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        double s = 0.;
        for(double const x : v) {
            s += x * x;
        }
        return {s};
    }
};

} // namespace Gem::Tests

using Gem::Tests::GNgBoxIndividual;
using Gem::Tests::GNgErgoIndividual;
using Gem::Tests::GNgFpIndividual;
using Gem::Tests::GNgMixedIndividual;

namespace {

/**
 * Faithful round-trip: equal to within 8 ULP of the larger of 1 and the magnitudes -- correctly
 * rounded, not necessarily bit-identical, through the normalized internal store.
 */
bool faithful(double a, double b) {
    const double tol =
        8. * std::numeric_limits<double>::epsilon() * std::max({1.0, std::abs(a), std::abs(b)});
    return std::abs(a - b) <= tol;
}

} // namespace

/******************************************************************************/
TEST_CASE("normalized-genome: reflecting fold contract", "[normalized-genome]") {
    // In-range -> identity.
    CHECK(foldConstrainedFP<double>(5., -10., 10.) == 5.);
    CHECK(foldConstrainedFP<double>(25., -10., 10.) == -5.); // reflected

    // Every out-of-range value folds into the half-open range and is idempotent
    // (external-value-preserving: folding an already-folded value is a no-op).
    for(double const x : {-37.3, -11., 9.999, 100.25, 10.0, 25.0}) {
        const auto f = foldConstrainedFP<double>(x, -10., 10.);
        CHECK(f >= -10.);
        CHECK(f < 10.);
        CHECK(foldConstrainedFP<double>(f, -10., 10.) == f);
    }

    // Every finite value folds, also one more than 2^63 widths of the range away
    const auto folds_into_range = []<typename T>(T x) {
        for(const T value : {x, -x}) {
            const T f = foldConstrainedFP<T>(value, T(-0.5), T(0.5));
            CHECK(f >= T(-0.5));
            CHECK(f < T(0.5));
        }
    };
    for(double const x : {9.3e18, 1.e19, 1.e22, std::numeric_limits<double>::max()}) {
        folds_into_range(x);
    }
    folds_into_range(std::numeric_limits<float>::max());
    CHECK_THROWS_AS(
        foldConstrainedFP<double>(std::numeric_limits<double>::infinity(), -0.5, 0.5),
        Gem::Common::GException
    );

    // Closed integer range, also idempotent.
    for(std::int32_t const x : {-100, -11, 11, 250}) {
        const auto f = foldConstrainedInt<std::int32_t>(x, -10, 10);
        CHECK(f >= -10);
        CHECK(f <= 10);
        CHECK(foldConstrainedInt<std::int32_t>(f, -10, 10) == f);
    }

    // Frozen range (lo == hi): any value folds to the single point.
    CHECK(foldConstrainedFP<double>(100., 4., 4.) == 4.);
}

/******************************************************************************/
TEST_CASE(
    "normalized-genome: value round-trip is faithful across magnitudes incl. offset/narrow boxes",
    "[normalized-genome]"
) {
    struct Box {
        double lo;
        double hi;
        std::vector<double> vals;
    };
    const std::vector<Box> boxes = {
        {0., 1., {0.0, 0.5, 0.999}},
        {-5., 5., {-4.9, 0.0, 4.9}},
        {1e6,
         1e6 + 1.,
         {1e6 + 0.1, 1e6 + 0.5, 1e6 + 0.9}}, // offset + narrow: the cancellation case
        {-1., 1e4, {-0.9, 1234.5, 9999.0}},
    };
    for(const auto &bx : boxes) {
        GNgBoxIndividual ind(bx.vals.size(), bx.lo, bx.hi);
        ind.setParameterValues<double>(bx.vals);
        auto const out = ind.parameterValues<double>();
        REQUIRE(out.size() == bx.vals.size());
        // The round-trip is correctly-rounded w.r.t. the NORMALIZED store, whose resolution is
        // ULP(u)*scale -- i.e. SCALE-relative, not value-relative. So a small-magnitude value in a
        // wide box (e.g. -0.9 in [-1, 1e4)) round-trips to ~eps*scale, not ~eps*|value|. This is the
        // documented trade-off: a parameter's meaningful resolution is a fraction of its own range.
        const double scale = bx.hi - bx.lo;
        for(std::size_t i = 0; i < out.size(); ++i) {
            const double tol = 8. * std::numeric_limits<double>::epsilon() *
                               std::max({1.0, scale, std::abs(bx.vals[i])});
            CHECK(std::abs(out[i] - bx.vals[i]) <= tol);
        }
    }
}

/******************************************************************************/
TEST_CASE("normalized-genome: bounded and unbounded coexist on one genome", "[normalized-genome]") {
    GNgMixedIndividual ind;
    REQUIRE(ind.countParameters<double>() == 4);

    // First two are bounded [-1,1); next two unbounded -- an unbounded value beyond its
    // init range is legal (NN-weight reachability) and round-trips.
    const std::vector<double> vals{0.5, -0.5, 42.0, -100.0};
    ind.setParameterValues<double>(vals);
    auto const out = ind.parameterValues<double>();
    REQUIRE(out.size() == 4);
    for(std::size_t i = 0; i < 4; ++i) {
        CHECK(faithful(out[i], vals[i]));
    }
}

/******************************************************************************/
TEST_CASE(
    "normalized-genome: randomInit keeps constrained values in range",
    "[normalized-genome]"
) {
    GNgBoxIndividual ind(64, -3., 7.);
    auto const start = ind.parameterValues<double>();
    ind.randomInit(ActivityMode::ALL);
    auto const out = ind.parameterValues<double>();
    REQUIRE(out.size() == 64);
    for(double const x : out) {
        CHECK(x >= -3.);
        CHECK(x < 7.);
    }
    // ... and draws them: a randomInit() that left the start or set one value for all is not one
    CHECK(out != start);
    CHECK(std::ranges::adjacent_find(out, std::ranges::not_equal_to{}) != out.end());
}

/******************************************************************************/
// --- coordinate-model helpers --------------------------------------------------------------------

namespace {
struct Box {
    double lo;
    double hi;
};
const std::vector<Box> K_BOXES = {
    {0., 1.},
    {-5., 5.},
    {1e6, 1e6 + 1.},
    {-1., 1e4} // last two: offset / narrow (cancellation case)
};
} // namespace

/******************************************************************************/
TEST_CASE(
    "normalized-genome: affine internal<->external round-trip is faithful and centered",
    "[normalized-genome]"
) {
    for(const auto &bx : K_BOXES) {
        const double scale = bx.hi - bx.lo;
        const double anchor = (bx.lo + bx.hi) / 2.;
        for(double const frac : {-0.5, -0.25, 0.0, 0.25, 0.499}) {
            const double x = anchor + frac * scale; // an in-range external value
            const auto u = ngExternalToInternal<double>(x, scale, anchor);
            CHECK(u >= -0.5);
            CHECK(u < 0.5); // in-range external maps into the canonical interval
            const auto x2 = ngInternalToExternal<double>(u, scale, anchor);
            CHECK(faithful(x2, x)); // faithful round-trip, incl. offset/narrow boxes
        }
    }
    // A frozen parameter (scale <= 0) maps everything to the interval centre.
    CHECK(ngExternalToInternal<double>(4., 0., 4.) == 0.);
}

/******************************************************************************/
TEST_CASE(
    "normalized-genome: the normalized fold path reproduces the user-coordinate fold",
    "[normalized-genome]"
) {
    // For in- and out-of-range probes, folding in the centered internal interval and mapping back
    // must equal the user-coordinate fold. Probes span the REALISTIC regime: with fold-on-write the
    // internal value is folded every step, so the fold never sees more than ~1 step out of range.
    // (Folding a value many box-widths out is precision-meaningless -- the residual is a
    // catastrophic cancellation in either framing -- so for far-out inputs only range-membership is
    // meaningful; that is covered by the fold-contract test.)
    const std::vector<double> fracs = {-2.7, -1.5, -1.0, -0.5, 0.0, 0.25, 0.499, 0.9, 1.5, 2.7};
    for(const auto &bx : K_BOXES) {
        const double scale = bx.hi - bx.lo;
        const double anchor = (bx.lo + bx.hi) / 2.;
        for(double const frac : fracs) {
            const double x = anchor + frac * scale;
            const auto ext_old = foldConstrainedFP<double>(x, bx.lo, bx.hi);

            const auto u = ngExternalToInternal<double>(x, scale, anchor);
            const auto uf = ngFoldInternal<double>(u);
            // affine map back, then enforce the half-open contract in external coordinates
            const auto ext_new = ngClampHalfOpen<double>(
                ngInternalToExternal<double>(uf, scale, anchor),
                bx.lo,
                bx.hi
            );

            CHECK(faithful(ext_new, ext_old));
            CHECK(ext_new >= bx.lo);
            CHECK(ext_new < bx.hi);
        }
    }
}

/******************************************************************************/
// --- the split read/write contract ---------------------------------------------------------------

TEST_CASE(
    "normalized-genome: an out-of-range EXTERNAL write throws (incl. exactly the open upper)",
    "[normalized-genome]"
) {
    // Box [-1, 10000): 9999 is accepted, 10000 (exactly the open upper) and 10001 both throw; below the
    // lower bound throws too.
    //! [constraints:half-open]
    GNgBoxIndividual ind(1, -1., 10000.); // the half-open box [-1, 10000)
    CHECK_NOTHROW(ind.setParameterValues<double>(std::vector<double>{9999.0}));
    CHECK_NOTHROW(ind.setParameterValues<double>(std::vector<double>{-1.0}));   // lower: in
    CHECK_THROWS(ind.setParameterValues<double>(std::vector<double>{10000.0})); // upper: out
    CHECK_THROWS(ind.setParameterValues<double>(std::vector<double>{10001.0}));
    CHECK_THROWS(ind.setParameterValues<double>(std::vector<double>{-1.5}));
    //! [constraints:half-open]
}

/******************************************************************************/
TEST_CASE(
    "normalized-genome: an unbounded EXTERNAL write never throws (no wall to violate)",
    "[normalized-genome]"
) {
    GNgMixedIndividual ind; // params 0,1 bounded [-1,1); params 2,3 unbounded (init range [-10,10])
    // A value far outside the unbounded params' init range is legal; the bounded ones stay in range.
    CHECK_NOTHROW(ind.setParameterValues<double>(std::vector<double>{0.5, -0.5, 500.0, -500.0}));
    // But a bounded param out of range still throws, even mixed with legal unbounded values.
    CHECK_THROWS(ind.setParameterValues<double>(std::vector<double>{1.0, -0.5, 500.0, -500.0}));
}

/******************************************************************************/
TEST_CASE(
    "normalized-genome: the internal store of a bounded parameter stays in the half-open range "
    "from -0.5 to 0.5",
    "[normalized-genome]"
) {
    // After an external write of in-range values, the raw internal store must lie in the canonical
    // interval; after randomInit it must too. GGenome exposes the raw internal span directly.
    GNgBoxIndividual ind(32, -3., 7.);
    ind.setParameterValues<double>(std::vector<double>(32, 4.5)); // an interior value
    for(double const u : ind.internalDoubleValues()) {
        CHECK(u >= -0.5);
        CHECK(u < 0.5);
    }
    ind.randomInit(ActivityMode::ALL);
    for(double const u : ind.internalDoubleValues()) {
        CHECK(u >= -0.5);
        CHECK(u < 0.5);
    }
}

/******************************************************************************/
TEST_CASE(
    "normalized-genome: an internal (OA) write folds an overshoot without throwing and preserves "
    "the external value",
    "[normalized-genome]"
) {
    // The internal write is external-value-preserving: writing an internal coordinate that overshoots the
    // canonical interval folds it back in (never throws) and yields the SAME external value as folding by
    // hand. Box [-2, 6): scale = 8, anchor = 2.
    GNgBoxIndividual ind(1, -2., 6.);

    // Read the current internal value, push it past the wall (+0.2 beyond 0.4999...), write it back
    // internally -- it must fold, and the external read must equal the affine image of the folded value.
    auto const u = ind.internalFpValues();
    REQUIRE(u.size() == 1);
    const double overshoot = 0.45; // a deliberately out-of-[-0.5,0.5) internal coordinate
    CHECK_NOTHROW(ind.setInternalFpValues(std::vector<double>{0.5 + overshoot}));

    auto const u_after = ind.internalFpValues();
    REQUIRE(u_after.size() == 1);
    CHECK(u_after[0] >= -0.5);
    CHECK(u_after[0] < 0.5);
    CHECK(faithful(u_after[0], ngFoldInternal<double>(0.5 + overshoot))); // matches the hand fold

    // And the external value is the affine image of the folded internal value, in range.
    auto const x = ind.parameterValues<double>();
    REQUIRE(x.size() == 1);
    CHECK(x[0] >= -2.);
    CHECK(x[0] < 6.);
    CHECK(faithful(x[0], 2. + u_after[0] * 8.));
}

/******************************************************************************/
// --- Start values: a vector of starts, and parameters without a start that are drawn at random ------

TEST_CASE(
    "normalized-genome: vector-of-starts group seeds each element and round-trips",
    "[normalized-genome]"
) {
    GGenomeBuilder b;
    b.add<double>(3, Genome::Bounds{-1., 1.}).init(std::vector<double>{0.1, 0.4, -0.2}); // bounded
    b.add<double>(2, Genome::Unbounded{.init_range = {-2., 2.}})
        .init(std::vector<double>{5.0, -7.0}); // unbounded: starts beyond the init range
    GNgErgoIndividual const ind(b.build());
    auto const out = ind.parameterValues<double>();
    REQUIRE(out.size() == 5);
    const std::vector<double>
        expect{0.1, 0.4, -0.2, 5.0, -7.0}; // unbounded starts (5, -7) legally exceed [-2,2)
    for(std::size_t i = 0; i < expect.size(); ++i) {
        CHECK(faithful(out[i], expect[i]));
    }
}

/******************************************************************************/
TEST_CASE(
    "normalized-genome: an out-of-range start in a BOUNDED start-vector throws at setGenome",
    "[normalized-genome]"
) {
    GGenomeBuilder b;
    b.add<double>(2, Genome::Bounds{-1., 1.}).init(std::vector<double>{0.0, 1.5}); // 1.5 is outside
    CHECK_THROWS(GNgErgoIndividual(b.build()));
}

/******************************************************************************/
TEST_CASE(
    "normalized-genome: parameters without a start value are drawn within their range",
    "[normalized-genome]"
) {
    GGenomeBuilder b;
    b.add<double>(Genome::Bounds{-3., 7.}); // bounded single, no start value
    b.add<double>(
        Genome::Unbounded{.init_range = {-2., 2.}}
    ); // unbounded single, init range [-2, 2)
    GNgErgoIndividual ind(b.build());
    std::set<std::vector<double>> draws;
    for(int draw = 0; draw < 10; ++draw) {
        ind.randomInit(ActivityMode::ALL);
        auto const out = ind.parameterValues<double>();
        REQUIRE(out.size() == 2);
        CHECK(out[0] >= -3.);
        CHECK(out[0] < 7.); // a bounded parameter stays within its range
        CHECK(out[1] >= -2.);
        CHECK(out[1] < 2.); // an unbounded parameter random-inits within its init range
        draws.insert(out);
    }
    CHECK(draws.size() > 1); // the values are drawn, not left at their start
}

/******************************************************************************/
TEST_CASE(
    "normalized-genome: int32 ranges as wide as int32 fold and scale in 64 bits",
    "[normalized-genome]"
) {
    // hi - lo + 1 in the fold and upper - lower in ngScale are computed in 64 bits, so they do not
    // overflow for ranges wider than INT32_MAX; the values stay int32.
    constexpr std::int32_t MIN32 = std::numeric_limits<std::int32_t>::min();
    constexpr std::int32_t MAX32 = std::numeric_limits<std::int32_t>::max();
    for(auto const &[lo, hi] :
        {std::pair{0, MAX32},
         std::pair{-2'000'000'000, 2'000'000'000},
         std::pair{MIN32, 0},
         std::pair{MIN32 + 1, MAX32 - 1}}) {
        std::vector<std::int32_t> xs{MIN32, MIN32 + 1, -1, 0, 1, MAX32 - 1, MAX32};
        if(lo > MIN32) {
            xs.push_back(lo - 1);
        }
        if(hi < MAX32) {
            xs.push_back(hi + 1);
        }
        for(std::int32_t const x : xs) {
            const auto f = foldConstrainedInt<std::int32_t>(x, lo, hi);
            CHECK(f >= lo);
            CHECK(f <= hi);
        }
    }
    // The reflection at the bounds: one below the lower bound is the lower bound (closed range)
    CHECK(foldConstrainedInt<std::int32_t>(-1, 0, MAX32) == 0);
    CHECK(foldConstrainedInt<std::int32_t>(MIN32, -2'000'000'000, 2'000'000'000) == -1'852'516'353);

    GGenomeBuilder b;
    b.add<std::int32_t>(1, Genome::Bounds{-2'000'000'000, 2'000'000'000});
    auto const g = b.build();
    REQUIRE(g.layout());
    CHECK(ngScale(g.layout()->i, 0) == 4'000'000'000LL);
    CHECK(ngAnchor(g.layout()->i, 0) == 0);
}

/******************************************************************************/
TEST_CASE(
    "normalized-genome: ngScale/ngAnchor derive from bounds (constrained) and init range (plain)",
    "[normalized-genome]"
) {
    GGenomeBuilder b;
    b.add<double>(2, Genome::Bounds{-1., 3.}); // constrained: scale = 4, anchor = 1
    b.add<double>(
        2,
        Genome::Unbounded{.init_range = {-10., 10.}}
    ); // plain: scale = 20, anchor = 0 (from the init range)
    auto const g = b.build();
    REQUIRE(g.layout());
    const ChannelLayout<double> &ch = g.layout()->d;
    REQUIRE(ch.size() == 4);

    // The single `scale` concept is computed on demand from the bounds -- there is no stored `range`
    // field on the group.
    CHECK(ngScale(ch, 0) == 4.);
    CHECK(ngAnchor(ch, 0) == 1.);
    CHECK(ngScale(ch, 2) == 20.);
    CHECK(ngAnchor(ch, 2) == 0.);
}

/******************************************************************************/
TEST_CASE(
    "normalized-genome: a combined FP vector is written as its double and float parts are",
    "[normalized-genome]"
) {
    // setFpParameterValues() and setInternalFpValues() write the head of the vector to the doubles
    // and the rest to the floats; the doubles are written from the vector itself, not from a copy of it.
    for(const std::size_t n_float : {std::size_t{0}, std::size_t{2}}) {
        INFO("floats: " << n_float);
        const std::size_t n_double = 3;
        const std::vector<double> all{-1.5, 0.25, 5.5, 1.0, -0.75};
        const std::vector<double> x(
            all.begin(),
            all.begin() + static_cast<std::ptrdiff_t>(n_double + n_float)
        );

        GNgFpIndividual combined(n_double, n_float);
        GNgFpIndividual parts(combined);
        combined.setFpParameterValues(x);
        parts.setParameterValues<double>(
            std::vector<double>(x.begin(), x.begin() + static_cast<std::ptrdiff_t>(n_double))
        );
        if(n_float > 0) {
            std::vector<float> xf;
            for(std::size_t i = n_double; i < x.size(); ++i) {
                xf.push_back(static_cast<float>(x[i]));
            }
            parts.setParameterValues<float>(xf);
        }
        CHECK(std::ranges::equal(combined.internalDoubleValues(), parts.internalDoubleValues()));
        CHECK(std::ranges::equal(combined.internalFloatValues(), parts.internalFloatValues()));
        CHECK(combined.is_due_for_processing());

        // Internal coordinates inside the canonical interval, exact as floats: they are stored as given
        const std::vector<double> u_all{0.25, -0.375, 0.125, -0.25, 0.0625};
        const std::vector<double> u(
            u_all.begin(),
            u_all.begin() + static_cast<std::ptrdiff_t>(n_double + n_float)
        );
        combined.setInternalFpValues(u);
        CHECK(combined.internalFpValues() == u);

        // A vector of the wrong length is refused
        CHECK_THROWS(
            combined.setFpParameterValues(std::vector<double>(n_double + n_float + 1, 0.))
        );
        CHECK_THROWS(combined.setInternalFpValues(std::vector<double>(n_double + n_float - 1, 0.)));
    }
}

/******************************************************************************/

TEST_CASE(
    "normalized-genome: a double just below a float's upper bound is written as the float below it",
    "[normalized-genome]"
) {
    // The nearest float of such a double is the bound itself, which the range excludes. Guards against
    // a value from inside fpBounds() that is refused, once in many thousand random vectors.
    for(auto const &[lower, upper] : {std::pair{0.F, 1.F}, std::pair{-3.F, -1.F}, {0.3F, 0.7F}}) {
        CAPTURE(lower, upper);
        Gem::Tests::GNgBoundsFloat ind(lower, upper);
        double const below = std::nextafter(static_cast<double>(upper), -10.);
        CHECK_NOTHROW(ind.setFpParameterValues(std::vector<double>{below, 0.5}));
        CHECK(
            ind.parameterValues<float>() == std::vector<float>{std::nextafter(upper, -10.F), 0.5F}
        );
        // The bound itself stays refused
        CHECK_THROWS_AS(
            ind.setFpParameterValues(std::vector<double>{static_cast<double>(upper), 0.5}),
            Gem::Common::GException
        );
    }
}

/******************************************************************************/

TEMPLATE_TEST_CASE(
    "normalized-genome: a value a user writes is a finite number",
    "[normalized-genome]",
    double,
    float
) {
    // Guards against NaN or an infinity that a start value or a write brings into the genome: the fitness
    // is NaN then, and the error is looked for in the objective
    using T = TestType;
    using Catch::Matchers::ContainsSubstring;
    constexpr T QUIET_NAN = std::numeric_limits<T>::quiet_NaN();
    constexpr T INF = std::numeric_limits<T>::infinity();
    auto const genome = [](T bounded, T unbounded) {
        GGenomeBuilder b;
        b.add<T>(Genome::Bounds{T(-2), T(2)}).init(bounded);
        b.add<T>(Genome::Unbounded{.init_range = {T(-1), T(1)}}).init(unbounded);
        return b.build();
    };
    Gem::Tests::GNgFpIndividual ind;
    ind.setGenome(genome(T(1), T(100)));
    std::vector<T> const good = ind.parameterValues<T>();
    for(T const bad : {QUIET_NAN, INF, -INF}) {
        CAPTURE(bad);
        CHECK_THROWS_WITH(
            Gem::Tests::GNgFpIndividual().setGenome(genome(bad, T(0))),
            ContainsSubstring("is outside the range")
        );
        CHECK_THROWS_WITH(
            Gem::Tests::GNgFpIndividual().setGenome(genome(T(0), bad)),
            ContainsSubstring("of parameter 1 is not a finite number")
        );
        CHECK_THROWS_WITH(
            ind.setParameterValues<T>(std::vector<T>{bad, T(0)}),
            ContainsSubstring("is outside the half-open range")
        );
        CHECK_THROWS_WITH(
            ind.setParameterValues<T>(std::vector<T>{T(0), bad}),
            ContainsSubstring("of parameter 1 is not a finite number")
        );
        CHECK_THROWS_WITH(
            ind.setFpParameterValues(std::vector<double>{0., static_cast<double>(bad)}),
            ContainsSubstring("of parameter 1 is not a finite number")
        );
        CHECK(ind.parameterValues<T>() == good); // a refused write changed nothing

        GGenomeBuilder b;
        auto handle = b.add<T>(Genome::Bounds{T(-2), T(2)});
        CHECK_THROWS_WITH(
            handle.initRange(bad, bad),
            ContainsSubstring("is not inside the bounds")
        );
        CHECK_THROWS_AS(handle.initRange(T(0), bad), Gem::Common::GException);
    }
    CHECK_NOTHROW(
        ind.setParameterValues<T>(std::vector<T>{T(0), std::numeric_limits<T>::max() / T(4)})
    );
}
