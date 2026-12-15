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
 * Properties of the genome that hold for every input, checked on inputs drawn at random: genomes
 * of random structure (groups of the four value types, bounded and unbounded, of random sizes,
 * bounds and labels) and random values. The inputs come from a standard-library engine with a seed
 * of its own per test case; the seed is printed with a failure, so that the case can be repeated
 * (G_PROPERTY_SEED=<seed> in the environment draws the same inputs). The number of cases is fixed
 * and small, so that a test case stays short.
 *
 *   - an individual written to an archive and read back, binary and JSON, is the same individual:
 *     the same structure, the same layout id and bit for bit the same values;
 *   - the layout id is equal for layouts built alike and differs for layouts that differ in one
 *     element of their structure;
 *   - a value of a bounded parameter written and read back is the value (to the resolution of its
 *     range) and lies within its bounds; its internal value lies in [-0.5, 0.5);
 *   - the reflecting fold maps every value into its range, leaves a value in the range alone and
 *     moves neighbouring values by no more than their distance;
 *   - the adaption keeps every value of a bounded parameter within its bounds, whatever the
 *     adaption settings, and a self-adapting step width within its own bounds.
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GExpectationChecksT.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GAdaptionKernels.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeLayout.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "hap/GRandomT.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Geneva::ActivityMode;
using Gem::Geneva::AdaptionMode;

namespace {

/******************************************************************************/
/** An individual that holds the genome it is given; its fitness does not matter here */
class GPropertyGenome final : public Genome::GGenomeT<GPropertyGenome> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GPropertyGenome";

    GPropertyGenome() = default;
    explicit GPropertyGenome(const Genome::GGenomeData &genome) {
        this->setGenome(genome);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/******************************************************************************/
/**
 * The engine of a test case: seeded from G_PROPERTY_SEED if it is set, else from the system's
 * random device. The caller prints the seed with every failure (INFO).
 */
std::uint64_t propertySeed() {
    if(const auto given = Gem::Common::environmentVariableAs<std::uint64_t>("G_PROPERTY_SEED")) {
        return *given;
    }
    std::random_device device;
    return (std::uint64_t{device()} << 32U) ^ std::uint64_t{device()};
}

using engine_type = std::mt19937_64;

/** @brief A uniform number in [lo, hi) @return It */
double uniform(engine_type &engine, double lo, double hi) {
    return std::uniform_real_distribution<double>(lo, hi)(engine);
}

/** @brief A uniform integer in [lo, hi] @return It */
template <typename T>
T uniformInt(engine_type &engine, T lo, T hi) {
    return std::uniform_int_distribution<T>(lo, hi)(engine);
}

/** @brief Whether an event of probability @p p happens @return It */
bool chance(engine_type &engine, double p) {
    return std::bernoulli_distribution(p)(engine);
}

/**
 * @brief Floating-point bounds over many magnitudes: an offset of up to 1e6 and a width from 1e-3
 * to 1e6 (narrow boxes far from 0 are the hard case of the normalized coordinate)
 * @return lower and upper, lower < upper in T
 */
template <typename T>
std::pair<T, T> randomFpBounds(engine_type &engine) {
    const double offset = uniform(engine, -1., 1.) * std::pow(10., uniform(engine, -3., 6.));
    const double width = std::pow(10., uniform(engine, -3., 6.));
    const auto lo = static_cast<T>(offset);
    auto hi = static_cast<T>(offset + width);
    if(not(hi > lo)) {
        hi = std::nextafter(lo, std::numeric_limits<T>::max());
    }
    return {lo, hi};
}

/** @brief int32 bounds of widths from 1 to the whole range of int32 @return lower and upper */
std::pair<std::int32_t, std::int32_t> randomIntBounds(engine_type &engine) {
    constexpr std::int64_t MIN = std::numeric_limits<std::int32_t>::min();
    constexpr std::int64_t MAX = std::numeric_limits<std::int32_t>::max();
    if(chance(engine, 0.1)) {
        return {static_cast<std::int32_t>(MIN), static_cast<std::int32_t>(MAX)};
    }
    const auto lo = uniformInt<std::int64_t>(engine, -1'000'000'000, 1'000'000'000);
    const auto width = static_cast<std::int64_t>(std::pow(10., uniform(engine, 0., 9.3)));
    return {static_cast<std::int32_t>(lo), static_cast<std::int32_t>(std::min(lo + width, MAX))};
}

/******************************************************************************/
/** One group of a random genome */
struct GroupRecipe {
    int channel = 0;       ///< 0 double, 1 float, 2 int32, 3 bool
    std::size_t n = 1;     ///< the number of parameters
    bool bounded = true;   ///< bounds or (for double and float) an init range only
    double lo = 0.;        ///< the lower bound (or init range)
    double hi = 1.;        ///< the upper bound (or init range)
    std::string label;     ///< the label, or none
    bool separate = false; ///< one group per parameter
    bool fixed = false;    ///< not adapted
};

/**
 * @brief The groups of a random genome
 * @param engine The engine
 * @param bounded_only Whether every floating-point group is bounded
 * @return One to six groups of one to eight parameters
 */
std::vector<GroupRecipe> randomRecipe(engine_type &engine, bool bounded_only = false) {
    std::vector<GroupRecipe> groups(uniformInt<std::size_t>(engine, 1, 6));
    for(auto &g : groups) {
        g.channel = uniformInt(engine, 0, 3);
        g.n = uniformInt<std::size_t>(engine, 1, 8);
        g.bounded = bounded_only or g.channel >= 2 or chance(engine, 0.7);
        if(g.channel == 0) {
            std::tie(g.lo, g.hi) = randomFpBounds<double>(engine);
        }
        else if(g.channel == 1) {
            std::tie(g.lo, g.hi) = randomFpBounds<float>(engine);
        }
        else if(g.channel == 2) {
            std::tie(g.lo, g.hi) = randomIntBounds(engine);
        }
        g.label = chance(engine, 0.3)
                    ? std::string(1, static_cast<char>('a' + uniformInt(engine, 0, 2)))
                    : std::string();
        g.separate = chance(engine, 0.2);
        g.fixed = chance(engine, 0.1);
    }
    return groups;
}

/** @brief Adds one group of type T to @p builder as @p g says */
template <typename T>
void addGroup(Genome::GGenomeBuilder &builder, const GroupRecipe &g) {
    auto handle = [&] {
        if constexpr(std::is_same_v<T, bool>) {
            return builder.add<bool>(g.n);
        }
        else if constexpr(std::is_same_v<T, std::int32_t>) {
            return builder.add<std::int32_t>(
                g.n,
                Genome::Bounds{static_cast<std::int32_t>(g.lo), static_cast<std::int32_t>(g.hi)}
            );
        }
        else if(g.bounded) {
            return builder.add<T>(g.n, Genome::Bounds{static_cast<T>(g.lo), static_cast<T>(g.hi)});
        }
        else {
            return builder.add<T>(
                g.n,
                Genome::Unbounded{.init_range = {static_cast<T>(g.lo), static_cast<T>(g.hi)}}
            );
        }
    }();
    if(not g.label.empty()) {
        handle.label(g.label);
    }
    if(g.separate) {
        handle.separateGroups();
    }
    if(g.fixed) {
        handle.fixed();
    }
}

/** @brief The genome of @p groups @return It */
Genome::GGenomeData build(const std::vector<GroupRecipe> &groups) {
    Genome::GGenomeBuilder builder;
    for(const auto &g : groups) {
        switch(g.channel) {
        case 0:
            addGroup<double>(builder, g);
            break;
        case 1:
            addGroup<float>(builder, g);
            break;
        case 2:
            addGroup<std::int32_t>(builder, g);
            break;
        default:
            addGroup<bool>(builder, g);
            break;
        }
    }
    return builder.build();
}

/** @brief Whether two spans hold bit for bit the same floating-point values @return It */
template <typename T>
bool sameBits(std::span<const T> a, std::span<const T> b) {
    return std::ranges::equal(a, b, [](T x, T y) {
        return std::bit_cast<std::conditional_t<sizeof(T) == 8, std::uint64_t, std::uint32_t>>(x) ==
               std::bit_cast<std::conditional_t<sizeof(T) == 8, std::uint64_t, std::uint32_t>>(y);
    });
}

/**
 * @brief Checks that every value of a bounded parameter of channel @p ch of @p values lies within its
 * bounds: [lower, upper) for floating point, [lower, upper] for int32
 */
template <typename T>
void checkWithinBounds(const Genome::ChannelLayout<T> &ch, const std::vector<T> &values) {
    REQUIRE(values.size() == ch.size());
    for(std::size_t k = 0; k < values.size(); ++k) {
        if(0 == ch.fold[k]) {
            continue;
        }
        INFO(
            "value " << k << " = " << values[k] << " in [" << ch.lower[k] << ", " << ch.upper[k]
                     << (std::is_floating_point_v<T> ? ")" : "]")
        );
        CHECK(values[k] >= ch.lower[k]);
        if constexpr(std::is_floating_point_v<T>) {
            CHECK(values[k] < ch.upper[k]);
        }
        else {
            CHECK(values[k] <= ch.upper[k]);
        }
    }
}

/** @brief The values of type T of @p ind, none if it has no parameter of that type @return They */
template <typename T>
std::vector<T> valuesOf(const GPropertyGenome &ind) {
    return ind.countParameters<T>() > 0 ? ind.parameterValues<T>() : std::vector<T>{};
}

constexpr std::size_t N_CASES = 200; ///< random inputs per test case

} // namespace

/******************************************************************************/
TEST_CASE(
    "an individual of random structure and values reads back from an archive as itself",
    "[property][garchive]"
) {
    const std::uint64_t seed = propertySeed();
    INFO("seed " << seed);
    engine_type engine(seed);

    for(std::size_t c = 0; c < N_CASES; ++c) {
        GPropertyGenome ind(build(randomRecipe(engine)));
        ind.randomInit(ActivityMode::ALL);
        for(const auto mode :
            {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
            INFO("case " << c << ", " << Gem::Common::enumName(mode));
            GPropertyGenome restored;
            restored.fromString(ind.toString(mode), mode);

            CHECK(restored.layout()->sameStructure(*ind.layout()));
            CHECK(restored.layout()->layoutId() == ind.layout()->layoutId());
            CHECK(sameBits<double>(restored.internalDoubleValues(), ind.internalDoubleValues()));
            CHECK(sameBits<float>(restored.internalFloatValues(), ind.internalFloatValues()));
            CHECK(valuesOf<std::int32_t>(restored) == valuesOf<std::int32_t>(ind));
            CHECK(valuesOf<bool>(restored) == valuesOf<bool>(ind));
            CHECK_NOTHROW(restored.compare(
                ind,
                Gem::Common::Expectation::EQUALITY,
                Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
            ));
        }
    }
}

/******************************************************************************/
TEST_CASE(
    "the layout id is equal for equal structure and differs for a structure changed in one place",
    "[property][layoutid]"
) {
    const std::uint64_t seed = propertySeed();
    INFO("seed " << seed);
    engine_type engine(seed);

    for(std::size_t c = 0; c < N_CASES; ++c) {
        INFO("case " << c);
        const auto groups = randomRecipe(engine);
        const auto first = build(groups).layout();
        const auto second = build(groups).layout();
        CHECK(first->sameStructure(*second));
        CHECK(first->layoutId() == second->layoutId());

        // One change: a group one parameter longer, a bound moved, another label, a group fixed
        auto changed = groups;
        auto &g = changed.at(uniformInt<std::size_t>(engine, 0, changed.size() - 1));
        // A bool group has no bounds to move
        const int what = g.channel == 3
                           ? std::array{0, 2, 3}.at(uniformInt<std::size_t>(engine, 0, 2))
                           : uniformInt(engine, 0, 3);
        switch(what) {
        case 0:
            ++g.n;
            break;
        case 1:
            if(g.channel == 2) {
                g.hi = g.hi > g.lo + 1. ? g.hi - 1.
                                        : g.hi + 1.; // a width of 1 is never the whole int32
            }
            else if(g.channel == 1) {
                g.hi = std::nextafter(static_cast<float>(g.hi), std::numeric_limits<float>::max());
            }
            else {
                g.hi = std::nextafter(g.hi, std::numeric_limits<double>::max());
            }
            break;
        case 2:
            g.label = g.label == "z" ? "y" : "z";
            break;
        default:
            g.fixed = not g.fixed;
            break;
        }
        const auto other = build(changed).layout();
        CHECK_FALSE(first->sameStructure(*other));
        CHECK(first->layoutId() != other->layoutId());
    }
}

/******************************************************************************/
TEST_CASE(
    "a value of a bounded parameter reads back as itself within its bounds",
    "[property][normalized-genome]"
) {
    const std::uint64_t seed = propertySeed();
    INFO("seed " << seed);
    engine_type engine(seed);

    const auto check_channel = [&engine]<typename T>(std::type_identity<T>) {
        const auto [lo, hi] = randomFpBounds<T>(engine);
        constexpr std::size_t N = 16;
        Genome::GGenomeBuilder builder;
        builder.add<T>(N, Genome::Bounds{lo, hi});
        GPropertyGenome ind(builder.build());

        std::vector<T> values(N);
        for(T &x : values) {
            x = static_cast<T>(uniform(engine, static_cast<double>(lo), static_cast<double>(hi)));
            x = std::clamp(x, lo, std::nextafter(hi, lo));
        }
        values.front() = lo;
        values.back() = std::nextafter(hi, lo);
        ind.setParameterValues<T>(values);

        const auto read = ind.parameterValues<T>();
        const T scale = hi - lo;
        const T tol = T(8) * std::numeric_limits<T>::epsilon() *
                      std::max({scale, std::abs(lo), std::abs(hi)});
        INFO("bounds [" << lo << ", " << hi << ")");
        for(std::size_t k = 0; k < N; ++k) {
            INFO("value " << values[k] << " read as " << read[k]);
            CHECK(read[k] >= lo);
            CHECK(read[k] < hi);
            CHECK(std::abs(read[k] - values[k]) <= tol);
        }
        const auto internal = [&ind] {
            if constexpr(std::is_same_v<T, double>) {
                return ind.internalDoubleValues();
            }
            else {
                return ind.internalFloatValues();
            }
        }();
        for(const T u : internal) {
            CHECK(u >= T(-0.5));
            CHECK(u < T(0.5));
        }
    };

    for(std::size_t c = 0; c < N_CASES; ++c) {
        INFO("case " << c);
        check_channel(std::type_identity<double>{});
        check_channel(std::type_identity<float>{});
    }
}

/******************************************************************************/
TEST_CASE(
    "the reflecting fold maps every value into its range and leaves one in the range alone",
    "[property][normalized-genome]"
) {
    const std::uint64_t seed = propertySeed();
    INFO("seed " << seed);
    engine_type engine(seed);

    for(std::size_t c = 0; c < 20 * N_CASES; ++c) {
        INFO("case " << c);
        // Floating point: a value up to a million widths away on either side
        const auto [lo, hi] = randomFpBounds<double>(engine);
        const double x = lo + (hi - lo) * uniform(engine, -1e6, 1e6);
        const auto folded = Genome::foldConstrainedFP<double>(x, lo, hi);
        INFO(x << " folded into [" << lo << ", " << hi << ") as " << folded);
        CHECK(folded >= lo);
        CHECK(folded < hi);
        CHECK(Genome::foldConstrainedFP<double>(folded, lo, hi) == folded);

        // int32: any value of int32, any range up to the whole of int32
        const auto [ilo, ihi] = randomIntBounds(engine);
        const auto ix = uniformInt<std::int32_t>(
            engine,
            std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()
        );
        const auto ifolded = Genome::foldConstrainedInt<std::int32_t>(ix, ilo, ihi);
        INFO(ix << " folded into [" << ilo << ", " << ihi << "] as " << ifolded);
        CHECK(ifolded >= ilo);
        CHECK(ifolded <= ihi);
        CHECK(Genome::foldConstrainedInt<std::int32_t>(ifolded, ilo, ihi) == ifolded);
        if(ix >= ilo and ix <= ihi) {
            CHECK(ifolded == ix);
        }

        // The fold reflects: a value one beyond a bound folds onto the bound, and neighbouring
        // values fold onto neighbouring values (no jump inside the range)
        if(ihi < std::numeric_limits<std::int32_t>::max()) {
            CHECK(Genome::foldConstrainedInt<std::int32_t>(ihi + 1, ilo, ihi) == ihi);
        }
        if(ilo > std::numeric_limits<std::int32_t>::min()) {
            CHECK(Genome::foldConstrainedInt<std::int32_t>(ilo - 1, ilo, ihi) == ilo);
        }
        if(ix < std::numeric_limits<std::int32_t>::max()) {
            const auto next = Genome::foldConstrainedInt<std::int32_t>(ix + 1, ilo, ihi);
            CHECK(std::abs(std::int64_t{next} - std::int64_t{ifolded}) <= 1);
        }
        const double near = lo + (hi - lo) * uniform(engine, -10., 10.);
        const double step = (hi - lo) * uniform(engine, 1e-3, 1e-1);
        const double moved = Genome::foldConstrainedFP<double>(near + step, lo, hi) -
                             Genome::foldConstrainedFP<double>(near, lo, hi);
        CHECK(
            std::abs(moved) <= step + 16. * std::numeric_limits<double>::epsilon() *
                                          (std::abs(near) + std::abs(lo) + std::abs(hi))
        );
    }
}

/******************************************************************************/
TEST_CASE(
    "the adaption keeps every value of a bounded parameter within its bounds",
    "[property][adaption]"
) {
    const std::uint64_t seed = propertySeed();
    INFO("seed " << seed);
    engine_type engine(seed);

    // Random settings that the configuration accepts: a step width between its bounds, which lie
    // between 1e-4 and 3 (a fraction of the range), probabilities in (0, 1]
    const auto random_gauss = [&engine] {
        OA::GaussSettings s;
        s.min_sigma = std::pow(10., uniform(engine, -4., -1.));
        s.max_sigma = s.min_sigma * std::pow(10., uniform(engine, 0.3, 2.5));
        s.sigma = std::exp(uniform(engine, std::log(s.min_sigma), std::log(s.max_sigma)));
        s.adaption_probability = uniform(engine, 0.05, 1.);
        s.adapt_adaption_probability = chance(engine, 0.5) ? uniform(engine, 0., 0.5) : 0.;
        s.adaption_threshold = uniformInt<std::uint32_t>(engine, 1, 3);
        s.mode = chance(engine, 0.5) ? AdaptionMode::ALWAYS : AdaptionMode::WITH_PROBABILITY;
        return s;
    };

    for(std::size_t c = 0; c < N_CASES / 2; ++c) {
        INFO("case " << c);
        auto groups = randomRecipe(engine, true);
        for(auto &g : groups) {
            g.fixed = false; // every group has an adaptor
        }
        GPropertyGenome ind(build(groups));
        ind.randomInit(ActivityMode::ALL);

        auto cfg = OA::makeAdaptionConfig(ind);
        for(std::size_t k = 0; k < cfg.doubleGroups().size(); ++k) {
            cfg.groupDouble(k).gauss(random_gauss());
        }
        for(std::size_t k = 0; k < cfg.floatGroups().size(); ++k) {
            cfg.groupFloat(k).gauss(random_gauss());
        }
        for(std::size_t k = 0; k < cfg.int32Groups().size(); ++k) {
            cfg.groupInt32(k).int32Gauss(random_gauss());
        }
        for(std::size_t k = 0; k < cfg.boolGroups().size(); ++k) {
            cfg.groupBool(k).flip({.adaption_probability = uniform(engine, 0.05, 1.)});
        }
        OA::GStandaloneAdaptor adaptor(ind, cfg);

        const Genome::GGenomeLayout &layout = *ind.layout();
        for(std::size_t step = 0; step < 40; ++step) {
            INFO("adaption " << step);
            adaptor.adapt(ind);
            checkWithinBounds(layout.d, valuesOf<double>(ind));
            checkWithinBounds(layout.f, valuesOf<float>(ind));
            checkWithinBounds(layout.i, valuesOf<std::int32_t>(ind));
        }
    }
}

/******************************************************************************/
TEST_CASE(
    "a self-adapting step width and adaption probability stay within their bounds",
    "[property][adaption][kernel]"
) {
    const std::uint64_t seed = propertySeed();
    INFO("seed " << seed);
    engine_type engine(seed);
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;

    for(std::size_t c = 0; c < N_CASES; ++c) {
        INFO("case " << c);
        Genome::GaussConfig<double> cfg;
        cfg.min_sigma = std::pow(10., uniform(engine, -6., 0.));
        cfg.max_sigma = cfg.min_sigma * std::pow(10., uniform(engine, 0., 4.));
        cfg.sigma_sigma = uniform(engine, 0.01, 3.);
        cfg.min_ad_prob = uniform(engine, 0., 0.5);
        cfg.max_ad_prob = uniform(engine, cfg.min_ad_prob, 1.);
        cfg.adapt_ad_prob = uniform(engine, 0., 2.);
        cfg.adaption_threshold = uniformInt<std::uint32_t>(engine, 1, 3);
        cfg.mode = chance(engine, 0.5) ? AdaptionMode::ALWAYS : AdaptionMode::WITH_PROBABILITY;
        Genome::GaussState<double> st;
        st.sigma = std::exp(uniform(engine, std::log(cfg.min_sigma), std::log(cfg.max_sigma)));
        st.ad_prob = uniform(engine, cfg.min_ad_prob, cfg.max_ad_prob);
        std::vector<double> values(uniformInt<std::size_t>(engine, 1, 8), 0.);

        for(std::size_t step = 0; step < 50; ++step) {
            Genome::adaptGaussGroup<double>(cfg, st, std::span<double>(values), gr);
            INFO(
                "step " << step << ": sigma " << st.sigma << " in [" << cfg.min_sigma << ", "
                        << cfg.max_sigma << "], ad_prob " << st.ad_prob << " in ["
                        << cfg.min_ad_prob << ", " << cfg.max_ad_prob << "]"
            );
            CHECK(st.sigma >= cfg.min_sigma);
            CHECK(st.sigma <= cfg.max_sigma);
            CHECK(st.ad_prob >= cfg.min_ad_prob);
            CHECK(st.ad_prob <= cfg.max_ad_prob);
        }
    }
}
