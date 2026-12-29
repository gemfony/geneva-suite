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
 * The adaption kernels of GAdaptionKernels.hpp: the stateless per-group functions (Gauss, integer
 * Gauss, bi-Gauss, int32 and boolean flip) that the algorithm-owned adaption calls for each group
 * of an individual's parameters. They are tested apart from the algorithms, on hand-made states,
 * for their contract: the count of adapted values they return, the modes NEVER / ALWAYS /
 * WITH_PROBABILITY, a change of every adapted value (at least one ULP, or +-1 for integers), the
 * self-adaption of sigma and of the adaption probability within their bounds, and the trigger of
 * the sigma self-adaption. A red means that the mutation of every adapting algorithm is affected.
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <numbers>
#include <span>
#include <utility>
#include <vector>

#include "geneva/genome/GAdaptionKernels.hpp"
#include "hap/GRandomT.hpp"

using namespace Gem::Geneva;
using namespace Gem::Geneva::Genome;

/******************************************************************************/
TEST_CASE(
    "adaptGaussGroup: mode NEVER leaves the values sigma and the counter untouched",
    "[kernel]"
) {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    GaussConfig<double> cfg;
    cfg.mode = AdaptionMode::NEVER;
    GaussState<double> st;
    st.sigma = 0.5;
    st.counter = 0;
    std::vector<double> v{1., 2., 3.};
    const auto before = v;

    const auto n = adaptGaussGroup<double>(cfg, st, std::span<double>(v), gr);
    CHECK(n == 0);
    CHECK(v == before);
    CHECK(st.sigma == 0.5);
    CHECK(st.counter == 0);
    CHECK(st.ad_prob == 1.); // its default
}

/******************************************************************************/
TEST_CASE("adaptGaussGroup: mode ALWAYS adapts every value (ULP-guaranteed change)", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    GaussConfig<double> cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    cfg.min_sigma = 1e-6;
    cfg.max_sigma = 10.;
    GaussState<double> st;
    st.sigma = 0.5;

    std::vector<double> v(50, 0.);
    const auto before = v;
    const auto n = adaptGaussGroup<double>(cfg, st, std::span<double>(v), gr);
    CHECK(n == v.size());
    for(std::size_t i = 0; i < v.size(); ++i) {
        CHECK(v[i] != before[i]);
    }
}

/******************************************************************************/
TEST_CASE("adaptGaussGroup: WITH_PROBABILITY honours the ad_prob extremes", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    GaussConfig<double> cfg;
    cfg.mode = AdaptionMode::WITH_PROBABILITY;

    // ad_prob == 1 => every value is adapted
    {
        GaussState<double> st;
        st.ad_prob = 1.;
        std::vector<double> v(40, 0.);
        CHECK(adaptGaussGroup<double>(cfg, st, std::span<double>(v), gr) == v.size());
    }
    // ad_prob == 0 => no value is adapted
    {
        GaussState<double> st;
        st.ad_prob = 0.;
        std::vector<double> v(40, 0.);
        const auto before = v;
        CHECK(adaptGaussGroup<double>(cfg, st, std::span<double>(v), gr) == 0);
        CHECK(v == before);
    }
}

/******************************************************************************/
TEST_CASE("adaptGaussGroup: sigma self-adapts and stays within its min and max", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    GaussConfig<double> cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    cfg.sigma_adaption_interval = 1;
    cfg.min_sigma = 0.01;
    cfg.max_sigma = 2.0;
    cfg.sigma_sigma = 0.8;
    GaussState<double> st;
    st.sigma = 0.5;
    const double first = st.sigma;
    bool changed = false;

    std::vector<double> v(1, 0.);
    for(int i = 0; i < 200; ++i) {
        adaptGaussGroup<double>(cfg, st, std::span<double>(v), gr);
        CHECK(st.sigma >= cfg.min_sigma);
        CHECK(st.sigma <= cfg.max_sigma);
        if(st.sigma != first) {
            changed = true;
        }
    }
    CHECK(changed);
}

/******************************************************************************/
TEMPLATE_TEST_CASE("A sigma_sigma of 0 keeps sigma fixed", "[kernel]", float, double) {
    // Guards against sigma moving by one ULP with each value that changes, upwards every time: a long
    // run with float parameters then makes a width grow that is meant to stay.
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    auto const fixed = []<typename T>(T sigma) {
        GaussConfig<T> cfg;
        cfg.mode = AdaptionMode::ALWAYS;
        cfg.sigma_sigma = T(0.);
        GaussState<T> st;
        st.sigma = sigma;
        return std::pair{cfg, st};
    };

    auto [cfg, st] = fixed(TestType(0.1));
    std::vector<TestType> v(1000, TestType(0.));
    CHECK(adaptGaussGroup(cfg, st, std::span<TestType>(v), gr) == v.size());
    CHECK(st.sigma == TestType(0.1));

    auto [cfg_int, st_int] = fixed(0.1);
    std::vector<std::int32_t> n(1000, 0);
    CHECK(adaptGaussIntGroup(cfg_int, st_int, std::span<std::int32_t>(n), 100, gr) == n.size());
    CHECK(st_int.sigma == 0.1);
}

/******************************************************************************/
TEST_CASE("adaptGaussGroupByStep: sigma follows the steps the values took", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    GaussConfig<double> cfg;
    cfg.sigma_sigma = 0.1;
    cfg.common_rate = 0.5;
    cfg.min_sigma = 1e-3;
    cfg.max_sigma = 10.;
    cfg.mode = AdaptionMode::ALWAYS;

    // The width after an adaption is the one the steps and the common deviate give
    for(double const common : {-1., 0., 2.}) {
        GaussState<double> st;
        st.sigma = 0.1;
        std::vector<double> v(4, 0.);
        REQUIRE(adaptGaussGroupByStep(cfg, st, std::span<double>(v), common, gr) == 4);
        double const width = 0.1 * std::exp(COMMON_STEP_SPREAD * common);
        double mean_length = 0.; // in units of its expectation, sqrt(2/pi)
        for(double const x : v) {
            CHECK(x != 0.);
            mean_length += std::abs(x) / width / std::sqrt(2. / std::numbers::pi) / 4.;
        }
        CHECK(
            std::log(st.sigma / 0.1) ==
            Catch::Approx((0.5 * COMMON_STEP_SPREAD * common) + (4. * 0.1 * (mean_length - 1.)))
        );
    }

    // A group whose values do not move follows the common factor alone, within the bounds of sigma
    cfg.mode = AdaptionMode::WITH_PROBABILITY;
    GaussState<double> still;
    still.sigma = 0.1;
    still.ad_prob = 0.;
    std::vector<double> v(4, 0.);
    CHECK(adaptGaussGroupByStep(cfg, still, std::span<double>(v), 1., gr) == 0);
    CHECK(still.sigma == Catch::Approx(0.1 * std::exp(0.5 * COMMON_STEP_SPREAD)));
    CHECK(adaptGaussGroupByStep(cfg, still, std::span<double>(v), 1e3, gr) == 0);
    CHECK(still.sigma == cfg.max_sigma);
}

/******************************************************************************/
TEST_CASE(
    "adaptGaussGroupByStep: the common factor waits for no interval and no bound of sigma",
    "[kernel]"
) {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    GaussConfig<double> cfg;
    cfg.sigma_sigma = 0.1;
    cfg.common_rate = 0.5;
    cfg.min_sigma = 1e-3;
    cfg.max_sigma = 10.;
    cfg.mode = AdaptionMode::ALWAYS;
    GaussState<double> st;
    st.sigma = 0.1;
    std::vector<double> v(20000, 0.);

    // An interval of 0, and one that no run reaches: the lengths of the steps never count
    double expected = st.sigma;
    for(std::uint32_t const interval : {0U, std::numeric_limits<std::uint32_t>::max()}) {
        cfg.sigma_adaption_interval = interval;
        adaptGaussGroupByStep(cfg, st, std::span<double>(v), 1.5, gr);
        expected *= std::exp(0.5 * COMMON_STEP_SPREAD * 1.5);
        CHECK(st.sigma == Catch::Approx(expected));
    }

    // Between equal bounds sigma stays, and the steps still have the width sigma * exp(2/3)
    cfg.min_sigma = 0.1;
    cfg.max_sigma = 0.1;
    st.sigma = 0.1;
    std::ranges::fill(v, 0.);
    adaptGaussGroupByStep(cfg, st, std::span<double>(v), 2., gr);
    CHECK(st.sigma == 0.1);
    double mean_square = 0.;
    for(double const x : v) {
        mean_square += x * x / static_cast<double>(v.size());
    }
    // The mean of 20000 squares scatters by 1 % of it
    CHECK(
        mean_square == Catch::Approx(0.01 * std::exp(2. * COMMON_STEP_SPREAD * 2.)).epsilon(0.08)
    );
}

/******************************************************************************/

TEST_CASE("adaptGaussGroup: ad_prob self-adapts and stays within its min and max", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    GaussConfig<double> cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    cfg.sigma_adaption_interval = 1;
    cfg.ad_prob_rate = 0.1;
    cfg.min_ad_prob = 0.05;
    cfg.max_ad_prob = 1.0;
    GaussState<double> st;
    st.ad_prob = 0.5;
    bool changed = false;

    std::vector<double> v(1, 0.);
    for(int i = 0; i < 200; ++i) {
        adaptGaussGroup<double>(cfg, st, std::span<double>(v), gr);
        CHECK(st.ad_prob >= cfg.min_ad_prob);
        CHECK(st.ad_prob <= cfg.max_ad_prob);
        changed = changed || st.ad_prob != 0.5;
    }
    CHECK(changed); // 200 log-normal steps of rate 0.1 are never all exactly 0
}

/******************************************************************************/
TEST_CASE("adaptGaussGroup: works in float precision", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    GaussConfig<float> cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    cfg.min_sigma = 1e-4f;
    cfg.max_sigma = 5.f;
    GaussState<float> st;
    st.sigma = 0.5f;

    std::vector<float> v(20, 0.f);
    const auto before = v;
    CHECK(adaptGaussGroup<float>(cfg, st, std::span<float>(v), gr) == v.size());
    for(std::size_t i = 0; i < v.size(); ++i) {
        CHECK(v[i] != before[i]);
    }
}

/******************************************************************************/
// Flip kernels (int32 / bool)
/******************************************************************************/

TEST_CASE("adaptFlipIntGroup: mode NEVER leaves values untouched", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    FlipConfig cfg;
    cfg.mode = AdaptionMode::NEVER;
    FlipState st;
    std::vector<std::int32_t> v{1, 2, 3};
    const auto before = v;

    CHECK(adaptFlipIntGroup(cfg, st, std::span<std::int32_t>(v), gr) == 0);
    CHECK(v == before);
}

/******************************************************************************/
TEST_CASE("adaptFlipIntGroup: mode ALWAYS flips every value by exactly +/-1", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    FlipConfig cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    FlipState st;

    std::vector<std::int32_t> v(64, 100);
    const auto before = v;
    CHECK(adaptFlipIntGroup(cfg, st, std::span<std::int32_t>(v), gr) == v.size());
    for(std::size_t i = 0; i < v.size(); ++i) {
        CHECK((v[i] == before[i] + 1 || v[i] == before[i] - 1));
    }
}

/******************************************************************************/
TEST_CASE("adaptFlipIntGroup: WITH_PROBABILITY honours the ad_prob extremes", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    FlipConfig cfg;
    cfg.mode = AdaptionMode::WITH_PROBABILITY;

    { // ad_prob == 1 => every value flips
        FlipState st;
        st.ad_prob = 1.;
        std::vector<std::int32_t> v(40, 0);
        CHECK(adaptFlipIntGroup(cfg, st, std::span<std::int32_t>(v), gr) == v.size());
    }
    { // ad_prob == 0 => nothing flips
        FlipState st;
        st.ad_prob = 0.;
        std::vector<std::int32_t> v(40, 0);
        const auto before = v;
        CHECK(adaptFlipIntGroup(cfg, st, std::span<std::int32_t>(v), gr) == 0);
        CHECK(v == before);
    }
}

/******************************************************************************/
TEST_CASE("adaptFlipBoolGroup: mode ALWAYS toggles every value", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    FlipConfig cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    FlipState st;

    std::vector<std::uint8_t> v{0, 1, 0, 1, 1, 0};
    const auto before = v;
    CHECK(adaptFlipBoolGroup(cfg, st, std::span<std::uint8_t>(v), gr) == v.size());
    for(std::size_t i = 0; i < v.size(); ++i) {
        CHECK(v[i] == (before[i] ? std::uint8_t(0) : std::uint8_t(1)));
    }
}

/******************************************************************************/
TEST_CASE("adaptFlipBoolGroup: WITH_PROBABILITY ad_prob == 0 toggles nothing", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    FlipConfig cfg;
    cfg.mode = AdaptionMode::WITH_PROBABILITY;
    FlipState st;
    st.ad_prob = 0.;

    std::vector<std::uint8_t> v{0, 1, 0, 1};
    const auto before = v;
    CHECK(adaptFlipBoolGroup(cfg, st, std::span<std::uint8_t>(v), gr) == 0);
    CHECK(v == before);
}

/******************************************************************************/
TEST_CASE("adaptFlip*Group: ad_prob self-adapts and stays within its min and max", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    FlipConfig cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    cfg.ad_prob_rate = 0.1;
    cfg.min_ad_prob = 0.05;
    cfg.max_ad_prob = 1.0;

    // Both flip kernels: ad_prob moves (200 log-normal steps of rate 0.1 are never all exactly 0)
    // and stays within its bounds
    auto const check_kernel = [&](auto const &adapt) {
        FlipState st;
        st.ad_prob = 0.5;
        bool changed = false;
        for(int i = 0; i < 200; ++i) {
            adapt(st);
            CHECK(st.ad_prob >= cfg.min_ad_prob);
            CHECK(st.ad_prob <= cfg.max_ad_prob);
            changed = changed || st.ad_prob != 0.5;
        }
        CHECK(changed);
    };

    std::vector<std::int32_t> iv(1, 0);
    check_kernel([&](FlipState &st) {
        adaptFlipIntGroup(cfg, st, std::span<std::int32_t>(iv), gr);
    });
    std::vector<std::uint8_t> bv(1, 0);
    check_kernel([&](FlipState &st) {
        adaptFlipBoolGroup(cfg, st, std::span<std::uint8_t>(bv), gr);
    });
}

/******************************************************************************/
// Bi-gaussian kernel
/******************************************************************************/

TEST_CASE("adaptBiGaussGroup: mode NEVER leaves values untouched", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    BiGaussConfig<double> cfg;
    cfg.mode = AdaptionMode::NEVER;
    BiGaussState<double> st;
    std::vector<double> v{1., 2., 3.};
    const auto before = v;

    CHECK(adaptBiGaussGroup<double>(cfg, st, std::span<double>(v), gr) == 0);
    CHECK(v == before);
}

/******************************************************************************/
TEST_CASE("adaptBiGaussGroup: mode ALWAYS adapts every value (ULP-guaranteed change)", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    BiGaussConfig<double> cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    cfg.min_sigma1 = 1e-6;
    cfg.max_sigma1 = 10.;
    cfg.min_sigma2 = 1e-6;
    cfg.max_sigma2 = 10.;
    BiGaussState<double> st;
    st.sigma1 = 0.5;
    st.sigma2 = 0.5;
    st.delta = 0.5;

    std::vector<double> v(50, 0.);
    const auto before = v;
    CHECK(adaptBiGaussGroup<double>(cfg, st, std::span<double>(v), gr) == v.size());
    for(std::size_t i = 0; i < v.size(); ++i) {
        CHECK(v[i] != before[i]);
    }
}

/******************************************************************************/
TEST_CASE(
    "adaptBiGaussGroup: a step too small to change a value nudges it in its own direction",
    "[kernel]"
) {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    // When a step is lost in the value's precision, both the bi-gaussian and the Gauss kernel move
    // the value one ULP in the direction of the step (not always upwards).
    BiGaussConfig<double> cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    cfg.sigma_adaption_interval = 0; // the widths stay fixed: no self-adaption
    BiGaussState<double> st;
    st.sigma1 = 0.1;
    st.delta = 0.5;

    std::vector<double> v(400, 1e20); // a step of about 0.25 is far below one ULP of 1e20
    adaptBiGaussGroup<double>(cfg, st, std::span<double>(v), gr);
    const auto n_down = std::ranges::count_if(v, [](double x) { return x < 1e20; });
    const auto n_up = std::ranges::count_if(v, [](double x) { return x > 1e20; });
    CHECK(n_up + n_down == static_cast<std::ptrdiff_t>(v.size()));
    CHECK(std::cmp_greater(n_down, v.size() / 4));
    CHECK(std::cmp_greater(n_up, v.size() / 4));
}

/******************************************************************************/
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent kernel test: the 200-rep self-adaption loop checks sigma1/sigma2/delta bounds together against the SAME evolving state
TEST_CASE("adaptBiGaussGroup: sigma1/sigma2/delta self-adapt within their bounds", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    BiGaussConfig<double> cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    cfg.sigma_adaption_interval = 1;
    cfg.min_sigma1 = 0.01;
    cfg.max_sigma1 = 2.0;
    cfg.min_sigma2 = 0.01;
    cfg.max_sigma2 = 2.0;
    cfg.min_delta = 0.0;
    cfg.max_delta = 2.0;
    cfg.use_symmetric_sigmas = false;
    BiGaussState<double> st;
    st.sigma1 = 0.5;
    st.sigma2 = 0.5;
    st.delta = 0.5;
    const double first_sigma1 = st.sigma1;
    bool changed = false;

    std::vector<double> v(1, 0.);
    for(int i = 0; i < 200; ++i) {
        adaptBiGaussGroup<double>(cfg, st, std::span<double>(v), gr);
        CHECK(st.sigma1 >= cfg.min_sigma1);
        CHECK(st.sigma1 <= cfg.max_sigma1);
        CHECK(st.sigma2 >= cfg.min_sigma2);
        CHECK(st.sigma2 <= cfg.max_sigma2);
        CHECK(st.delta >= cfg.min_delta);
        CHECK(st.delta <= cfg.max_delta);
        if(st.sigma1 != first_sigma1) {
            changed = true;
        }
    }
    CHECK(changed);
}

/******************************************************************************/
TEST_CASE("adaptBiGaussGroup: works in float precision", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    BiGaussConfig<float> cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    cfg.min_sigma1 = 1e-4f;
    cfg.max_sigma1 = 5.f;
    cfg.min_sigma2 = 1e-4f;
    cfg.max_sigma2 = 5.f;
    BiGaussState<float> st;
    st.sigma1 = 0.5f;
    st.sigma2 = 0.5f;
    st.delta = 0.5f;

    std::vector<float> v(20, 0.f);
    const auto before = v;
    CHECK(adaptBiGaussGroup<float>(cfg, st, std::span<float>(v), gr) == v.size());
    for(std::size_t i = 0; i < v.size(); ++i) {
        CHECK(v[i] != before[i]);
    }
}

/******************************************************************************/
// Integer Gauss kernel
/******************************************************************************/

TEST_CASE(
    "adaptGaussIntGroup: mode NEVER leaves the values sigma and the counter untouched",
    "[kernel]"
) {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    GaussConfig<double> cfg;
    cfg.mode = AdaptionMode::NEVER;
    GaussState<double> st;
    st.sigma = 0.5;
    std::vector<std::int32_t> v{1, 2, 3};
    const auto before = v;

    const auto n = adaptGaussIntGroup(cfg, st, std::span<std::int32_t>(v), 100, gr);
    CHECK(n == 0);
    CHECK(v == before);
    CHECK(st.sigma == 0.5);
    CHECK(st.counter == 0);
    CHECK(st.ad_prob == 1.); // its default
}

/******************************************************************************/
TEST_CASE(
    "adaptGaussIntGroup: mode ALWAYS changes every value (minimal +/-1 guarantee)",
    "[kernel]"
) {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    GaussConfig<double> cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    GaussState<double> st;
    st.sigma = 0.5;

    std::vector<std::int32_t> v(64, 1000);
    const auto before = v;
    const auto n = adaptGaussIntGroup(cfg, st, std::span<std::int32_t>(v), 100, gr);
    CHECK(n == v.size());
    for(std::size_t i = 0; i < v.size(); ++i) {
        CHECK(v[i] != before[i]); // the zero-addition case is nudged to +/-1
    }
}

/******************************************************************************/
TEST_CASE("adaptGaussIntGroup: WITH_PROBABILITY honours the ad_prob extremes", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    GaussConfig<double> cfg;
    cfg.mode = AdaptionMode::WITH_PROBABILITY;

    { // ad_prob == 1 => every value adapts
        GaussState<double> st;
        st.ad_prob = 1.;
        st.sigma = 0.5;
        std::vector<std::int32_t> v(40, 0);
        CHECK(adaptGaussIntGroup(cfg, st, std::span<std::int32_t>(v), 100, gr) == v.size());
    }
    { // ad_prob == 0 => nothing adapts
        GaussState<double> st;
        st.ad_prob = 0.;
        std::vector<std::int32_t> v(40, 0);
        const auto before = v;
        CHECK(adaptGaussIntGroup(cfg, st, std::span<std::int32_t>(v), 100, gr) == 0);
        CHECK(v == before);
    }
}

/******************************************************************************/
TEST_CASE(
    "adaptGaussIntGroup: a range as wide as int32 gives a symmetric step and an int32 value",
    "[kernel]"
) {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    // The step range * N(0, sigma) is computed in 64 bits and the sum saturates at the limits of
    // int32. Converted to int32 and added in int32, about a third of the steps for a range near
    // INT32_MAX would not fit (an undefined conversion) and the addition would overflow.
    GaussConfig<double> cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    cfg.sigma_adaption_interval = 0; // sigma stays fixed: no self-adaption
    cfg.adapt_sigma_prob = 0.;
    GaussState<double> st;
    st.sigma = 1.;

    std::vector<std::int32_t> v(2000, 0);
    adaptGaussIntGroup(
        cfg,
        st,
        std::span<std::int32_t>(v),
        std::numeric_limits<std::int32_t>::max(),
        gr
    );
    const auto n_up = std::ranges::count_if(v, [](std::int32_t x) { return x > 0; });
    const auto n_down = std::ranges::count_if(v, [](std::int32_t x) { return x < 0; });
    CHECK(n_up + n_down == static_cast<std::ptrdiff_t>(v.size()));
    CHECK(std::abs(n_up - n_down) < static_cast<std::ptrdiff_t>(v.size() / 10));
    // About a third of the steps (|N(0, 1)| > 1) end at a limit of int32 instead of wrapping around
    const auto n_at_limits = std::ranges::count_if(v, [](std::int32_t x) {
        return x == std::numeric_limits<std::int32_t>::max() ||
               x == std::numeric_limits<std::int32_t>::min();
    });
    CHECK(std::cmp_greater(n_at_limits, v.size() / 5));

    // Next to the upper limit, a step upwards ends at INT32_MAX instead of wrapping around
    std::vector<std::int32_t> w(200, std::numeric_limits<std::int32_t>::max() - 1);
    adaptGaussIntGroup(cfg, st, std::span<std::int32_t>(w), 1000, gr);
    CHECK(std::ranges::all_of(w, [](std::int32_t x) { return x > 0; }));
}

/******************************************************************************/
TEST_CASE("adaptGaussIntGroup: sigma self-adapts and stays within its min and max", "[kernel]") {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;
    GaussConfig<double> cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    cfg.sigma_sigma = 0.3;
    cfg.min_sigma = 0.01;
    cfg.max_sigma = 3.0;
    cfg.sigma_adaption_interval = 1;
    GaussState<double> st;
    st.sigma = 0.5;
    bool changed = false;

    std::vector<std::int32_t> v(1, 0);
    for(int i = 0; i < 200; ++i) {
        adaptGaussIntGroup(cfg, st, std::span<std::int32_t>(v), 100, gr);
        CHECK(st.sigma >= cfg.min_sigma);
        CHECK(st.sigma <= cfg.max_sigma);
        changed = changed || st.sigma != 0.5;
    }
    CHECK(changed); // a self-adaption changes sigma by one ULP at least
}

/******************************************************************************/
// The sigma self-adaption trigger, shared by the Gauss, integer Gauss and bi-Gauss kernels
/******************************************************************************/

TEST_CASE(
    "Every Gauss kernel self-adapts its widths on exactly every sigma_adaption_interval-th "
    "adaption",
    "[kernel]"
) {
    // With sigma_adaption_interval N the widths stay unchanged for N - 1 adaptions, change on the
    // N-th and the counter starts again. A red means that the widths adapt one adaption too early
    // or too late (an off-by-one in the trigger) or that the counter is not restarted. The Gauss
    // kernels change sigma by at least one ULP when it self-adapts, so "changed" is certain; the
    // bi-Gauss kernel multiplies by exp(N(0, 0.1)), and the one that learns from the steps by
    // exp(0.1 * (|z| / E|z| - 1)), which is exactly 1 with a probability of about 1e-15.
    constexpr std::uint32_t THRESHOLD = 3;
    constexpr int CYCLES = 4;
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;

    // adapt() adapts one value; widths() returns the self-adapting widths of the state
    auto const check_trigger = [&](auto &st, auto const &adapt, auto const &widths) {
        for(int cycle = 0; cycle < CYCLES; ++cycle) {
            CAPTURE(cycle);
            for(std::uint32_t k = 1; k < THRESHOLD; ++k) {
                CAPTURE(k);
                auto const before = widths(st);
                adapt(st);
                CHECK(widths(st) == before);
                CHECK(st.counter == k);
            }
            auto const before = widths(st);
            adapt(st);
            auto const after = widths(st);
            for(std::size_t i = 0; i < before.size(); ++i) {
                CHECK(after[i] != before[i]);
            }
            CHECK(st.counter == 0);
        }
    };

    SECTION("adaptGaussGroup") {
        GaussConfig<double> cfg;
        cfg.mode = AdaptionMode::ALWAYS;
        cfg.sigma_adaption_interval = THRESHOLD;
        cfg.sigma_sigma = 0.1;
        cfg.min_sigma = 1e-6;
        cfg.max_sigma = 1e6;
        GaussState<double> st;
        st.sigma = 0.5;
        std::vector<double> v(1, 0.);
        check_trigger(
            st,
            [&](GaussState<double> &s) {
                CHECK(adaptGaussGroup<double>(cfg, s, std::span<double>(v), gr) == 1);
            },
            [](GaussState<double> const &s) { return std::vector<double>{s.sigma}; }
        );
    }

    SECTION("adaptGaussGroupByStep: the part that follows the steps") {
        GaussConfig<double> cfg;
        cfg.mode = AdaptionMode::ALWAYS;
        cfg.sigma_adaption_interval = THRESHOLD;
        cfg.sigma_sigma = 0.1;
        cfg.common_rate = 0.5;
        cfg.min_sigma = 1e-6;
        cfg.max_sigma = 1e6;
        GaussState<double> st;
        st.sigma = 0.5;
        std::vector<double> v(1, 0.);
        // With a common deviate of 0 the factor common to all groups is 1
        check_trigger(
            st,
            [&](GaussState<double> &s) {
                CHECK(adaptGaussGroupByStep(cfg, s, std::span<double>(v), 0., gr) == 1);
            },
            [](GaussState<double> const &s) { return std::vector<double>{s.sigma}; }
        );
    }

    SECTION("adaptGaussIntGroup") {
        GaussConfig<double> cfg;
        cfg.mode = AdaptionMode::ALWAYS;
        cfg.sigma_adaption_interval = THRESHOLD;
        cfg.sigma_sigma = 0.1;
        cfg.min_sigma = 1e-6;
        cfg.max_sigma = 1e6;
        GaussState<double> st;
        st.sigma = 0.5;
        std::vector<std::int32_t> v(1, 0);
        check_trigger(
            st,
            [&](GaussState<double> &s) {
                CHECK(adaptGaussIntGroup(cfg, s, std::span<std::int32_t>(v), 100, gr) == 1);
            },
            [](GaussState<double> const &s) { return std::vector<double>{s.sigma}; }
        );
    }

    SECTION("adaptBiGaussGroup") {
        BiGaussConfig<double> cfg;
        cfg.mode = AdaptionMode::ALWAYS;
        cfg.sigma_adaption_interval = THRESHOLD;
        cfg.sigma_sigma1 = 0.1;
        cfg.sigma_sigma2 = 0.1;
        cfg.sigma_delta = 0.1;
        cfg.min_sigma1 = 1e-6;
        cfg.max_sigma1 = 1e6;
        cfg.min_sigma2 = 1e-6;
        cfg.max_sigma2 = 1e6;
        cfg.min_delta = 1e-6;
        cfg.max_delta = 1e6;
        BiGaussState<double> st;
        st.sigma1 = 0.5;
        st.sigma2 = 0.4;
        st.delta = 0.5;
        std::vector<double> v(1, 0.);
        check_trigger(
            st,
            [&](BiGaussState<double> &s) {
                CHECK(adaptBiGaussGroup<double>(cfg, s, std::span<double>(v), gr) == 1);
            },
            [](BiGaussState<double> const &s) {
                return std::vector<double>{s.sigma1, s.sigma2, s.delta};
            }
        );
    }
}
