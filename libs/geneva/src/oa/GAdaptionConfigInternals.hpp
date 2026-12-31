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

#pragma once

// A library-private header: what an adapting algorithm does with the adaption configuration it
// adopts -- refuse a group without an adaptor, choose the automatic self-adaption rates, take over
// the step width, seed the per-group adaption state of an individual. The user authors and reads a
// GAdaptionConfig; these calls change it or act on it for a run, so they are not part of the class.
// Only the sources of the library and its unit tests include this header; it is not installed.

// Standard headers go here
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// Geneva headers go here
#include "common/GExceptions.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GAdaptionAuxKeys.hpp"
#include "geneva/genome/GAuxiliaryStore.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief The groups whose self-adaption rates resolveAutomaticRates() saw, by kind, and what it
 * chose for their adaption probabilities: the algorithm's start states the automatic numbers, and a
 * global step control the given rates it does not use
 */
struct AdaptionRateCounts {
    std::size_t automatic_single = 0; ///< FP groups of one value with an automatic rate
    std::size_t automatic_shared = 0; ///< longer FP groups with an automatic rate
    std::size_t automatic_by_step =
        0;                         ///< FP groups with an automatic rate that learn from the steps
    std::size_t automatic_int = 0; ///< int32 groups with an automatic rate
    std::size_t given_fp = 0;      ///< FP groups with a given rate
    std::size_t bigauss = 0;       ///< active FP groups with a bi-Gauss adaptor
    std::size_t automatic_probability_ints = 0;  ///< int32 values with an automatic probability
    std::size_t automatic_probability_bools = 0; ///< bool values with an automatic probability
    std::size_t bounded_probability_groups = 0;  ///< their groups whose bounds do not allow 1/n

    /** @brief The automatic lower bound of the self-adapting probabilities of one kind of values */
    struct ProbabilityBound {
        std::size_t n = 0;      ///< the values that count
        std::size_t groups = 0; ///< the groups that got the bound
        /** @brief The bound (without values that count it has no meaning) @return It */
        [[nodiscard]] double value() const {
            return LEAST_SHARE_OF_PROBABILITY / static_cast<double>(n);
        }
    };
    ProbabilityBound discrete_bound; ///< that of the int32 and bool groups
    ProbabilityBound floating_bound; ///< that of the double and float groups
    std::size_t zero_bound_groups =
        0; ///< groups with a self-adapting probability and a given bound of 0

    /**
     * @brief The automatic adaption probability @return 1/n (without such values it has no meaning)
     */
    [[nodiscard]] double automaticProbability() const {
        return 1. / static_cast<double>(automatic_probability_ints + automatic_probability_bools);
    }
};

/******************************************************************************/
/**
 * @brief What the functions of this header need of a configuration beyond its public calls: write
 * access to the groups (to change the self-adaption rates of an adopted configuration) and the
 * dimension that the self-adaption rates are scaled with
 */
struct GAdaptionConfigAccess {
    /** @brief The double groups, to write @param cfg The configuration @return Its double groups */
    static std::vector<GroupSpec<double>> &doubleGroups(GAdaptionConfig &cfg) {
        return cfg.d_;
    }
    /** @brief The float groups, to write @param cfg The configuration @return Its float groups */
    static std::vector<GroupSpec<float>> &floatGroups(GAdaptionConfig &cfg) {
        return cfg.f_;
    }
    /** @brief The int32 groups, to write @param cfg The configuration @return Its int32 groups */
    static std::vector<GroupSpec<std::int32_t>> &int32Groups(GAdaptionConfig &cfg) {
        return cfg.i_;
    }
    /** @brief The bool groups, to write @param cfg The configuration @return Its bool groups */
    static std::vector<GroupSpec<bool>> &boolGroups(GAdaptionConfig &cfg) {
        return cfg.b_;
    }
    /** @brief GAdaptionConfig::adaptedDimension() @param cfg The configuration @return The dimension */
    static std::size_t adaptedDimension(const GAdaptionConfig &cfg) {
        return cfg.adaptedDimension();
    }
    /**
     * @brief GAdaptionConfig::scaledSelfAdaptionRate()
     * @param cfg The configuration
     * @param c The constant
     * @param len The number of values of the group
     * @return The rate
     */
    static double scaledSelfAdaptionRate(const GAdaptionConfig &cfg, double c, std::uint32_t len) {
        return cfg.scaledSelfAdaptionRate(c, len);
    }
};

/******************************************************************************/
/**
 * @brief Throws unless every active group has an adaptor: a Gauss or bi-Gauss adaptor on a
 * floating-point group, an integer Gauss or flip adaptor on an int32 group, a flip adaptor on a
 * bool group. A group left without one would never change while the run reports success, so an
 * adapting algorithm refuses such a configuration at the start of its run. The message names the
 * first such group and both ways out: an adaptor, or AdaptionMode::NEVER for a group that is
 * meant to stay fixed.
 *
 * @param cfg The configuration
 * @param user Who refuses the configuration, for the message: an algorithm's mnemonic, or
 *        "GStandaloneAdaptor"
 */
inline void checkActiveGroupsHaveAdaptors(const GAdaptionConfig &cfg, std::string_view user) {
    const auto check = [&](const auto &groups,
                           const auto &has_adaptor,
                           const char *channel,
                           const char *accessor,
                           const char *adaptor) {
        const auto bare = std::ranges::find_if(groups, [&](const auto &g) {
            return g.active and not has_adaptor(g);
        });
        if(bare == groups.end()) {
            return;
        }
        const auto gi = std::distance(groups.begin(), bare);
        const auto &labels = cfg.labels();
        std::string label;
        if(bare->label_id >= 0 and static_cast<std::size_t>(bare->label_id) < labels.size()) {
            label = " (label \"" + labels[static_cast<std::size_t>(bare->label_id)] + "\")";
        }
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The adaption configuration given to \"" << user << "\" leaves the " << channel
            << " group " << gi << label << " without an adaptor, so it would never change." << '\n'
            << "Either give it one, e.g. cfg->" << accessor << "(" << gi << ")." << adaptor
            << "(...), or mark it as fixed: .fixed() in the genome builder, or "
               ".adaptionMode(AdaptionMode::NEVER) on the configuration."
            << '\n'
        );
    };

    const auto fp_adaptor = [](const auto &g) { return g.has_gauss or g.has_bigauss; };
    const auto int_adaptor = [](const auto &g) { return g.has_gauss or g.has_flip; };
    const auto bool_adaptor = [](const auto &g) { return g.has_flip; };

    check(cfg.doubleGroups(), fp_adaptor, "double", "groupDouble", "gauss");
    check(cfg.floatGroups(), fp_adaptor, "float", "groupFloat", "gauss");
    check(cfg.int32Groups(), int_adaptor, "int32", "groupInt32", "int32Gauss");
    check(cfg.boolGroups(), bool_adaptor, "bool", "groupBool", "flip");
}

/******************************************************************************/
/**
 * @brief The number of floating-point parameters adapted by a Gauss / bi-Gauss adaptor: the dimension
 * n that the dimension-scaled step controllers reason about
 * @param cfg The configuration @return The number
 */
[[nodiscard]] inline std::size_t adaptedDimension(const GAdaptionConfig &cfg) {
    return GAdaptionConfigAccess::adaptedDimension(cfg);
}

/**
 * @brief The dimension-scaled self-adaption rate of a floating-point group of @p len values (see
 * GAdaptionConfig::applyScaledSelfAdaptionRate())
 * @param cfg The configuration
 * @param c The constant
 * @param len The number of values of the group
 * @return The rate
 */
[[nodiscard]] inline double
scaledSelfAdaptionRate(const GAdaptionConfig &cfg, double c, std::uint32_t len) {
    return GAdaptionConfigAccess::scaledSelfAdaptionRate(cfg, c, len);
}

/**
 * @brief The automatic self-adaption rate of a Gauss group whose sigma learns from the steps taken
 * (Genome::adaptGaussGroupByStep()): c/n, n the adapted dimension
 * @param cfg The configuration
 * @param c The constant
 * @return The rate
 */
[[nodiscard]] inline double stepLearningRate(const GAdaptionConfig &cfg, double c) {
    return c / static_cast<double>(std::max<std::size_t>(adaptedDimension(cfg), 1));
}

namespace Detail {
/**
 * @brief Whether the sigma of a floating-point group can learn from the steps taken: the group is
 * active and has a Gauss adaptor with an automatic rate
 * @param g The group @return It
 */
template <typename T>
[[nodiscard]] bool hasAutomaticGauss(const GroupSpec<T> &g) {
    return g.active and g.sigma_sigma_automatic and adapts(g.has_gauss, g.gauss);
}

/**
 * @brief Gives the groups of one floating-point channel that have an automatic Gauss rate the rates
 * of Genome::adaptGaussGroupByStep(), and counts them as such
 *
 * @tparam T The channel's parameter type
 * @param cfg The configuration (for the dimension)
 * @param groups The channel's group spec vector, after resolveAutomaticRatesOf()
 * @param c The constant of the rates
 * @param counts The groups by kind, changed accordingly
 */
template <typename T>
void letLearnFromSteps(
    const GAdaptionConfig &cfg,
    std::vector<GroupSpec<T>> &groups,
    double c,
    AdaptionRateCounts &counts
) {
    const auto n = static_cast<double>(std::max<std::size_t>(adaptedDimension(cfg), 1));
    const auto rate = static_cast<T>(stepLearningRate(cfg, c));
    const auto common_rate = static_cast<T>(c / std::sqrt(n));
    for(GroupSpec<T> &g : groups | std::views::filter(hasAutomaticGauss<T>)) {
        g.gauss.sigma_sigma = rate;
        g.gauss.common_rate = common_rate;
        --(g.len == 1 ? counts.automatic_single : counts.automatic_shared);
        ++counts.automatic_by_step;
    }
}

/**
 * @brief Refuses a start sigma or a max_sigma below an automatic min_sigma, now that the step control has
 * given it its number (GaussSettings::check() could not know it)
 * @param g The group, active and with a Gauss adaptor
 */
template <typename T>
void checkAutomaticMinSigma(const GroupSpec<T> &g) {
    Gem::Common::checkThat(
        not g.min_sigma_automatic or
            (g.gauss.min_sigma <= g.start_sigma and g.gauss.min_sigma <= g.gauss.max_sigma),
        "gauss(): sigma is ",
        g.start_sigma,
        " and max_sigma ",
        g.gauss.max_sigma,
        ", but min_sigma, which is automatic, is ",
        g.gauss.min_sigma,
        " here. Give min_sigma a number, or choose the step_control ONE_FIFTH or CSA of the EA, "
        "under which it is ",
        GLOBAL_MIN_SIGMA
    );
}

/**
 * @brief resolveAutomaticRates() for the groups of one channel
 *
 * @tparam T The channel's parameter type
 * @param cfg The configuration (for the scaled rate)
 * @param groups The channel's group spec vector
 * @param scaled_c The constant c of the dimension-scaled rate, or nothing for the unscaled one
 * @param counts Receives the groups by kind
 */
template <typename T>
void resolveAutomaticRatesOf(
    const GAdaptionConfig &cfg,
    std::vector<GroupSpec<T>> &groups,
    std::optional<double> scaled_c,
    AdaptionRateCounts &counts
) {
    for(GroupSpec<T> &g : groups) {
        const double rate = scaled_c and std::is_floating_point_v<T>
                              ? scaledSelfAdaptionRate(cfg, *scaled_c, g.len)
                              : DEFAULT_SIGMA_SIGMA;
        const auto set = [&](adaption_fp_t<T> &field, bool is_automatic) {
            if(is_automatic) {
                field = static_cast<adaption_fp_t<T>>(rate);
            }
        };
        set(g.gauss.sigma_sigma, g.has_gauss and g.sigma_sigma_automatic);
        g.gauss.common_rate = adaption_fp_t<T>(0); // letLearnFromSteps() sets it
        set(g.bigauss.sigma_sigma1, g.has_bigauss and g.sigma_sigma1_automatic);
        set(g.bigauss.sigma_sigma2, g.has_bigauss and g.sigma_sigma2_automatic);
        set(g.bigauss.sigma_delta, g.has_bigauss and g.sigma_delta_automatic);
        if(not g.active or
           not(Detail::adapts(g.has_gauss, g.gauss) or Detail::adapts(g.has_bigauss, g.bigauss))) {
            continue;
        }
        if(g.has_gauss) {
            checkAutomaticMinSigma(g);
        }
        const bool any_automatic =
            (g.has_gauss and g.sigma_sigma_automatic) or
            (g.has_bigauss and
             (g.sigma_sigma1_automatic or g.sigma_sigma2_automatic or g.sigma_delta_automatic));
        if constexpr(std::is_floating_point_v<T>) {
            counts.bigauss += g.has_bigauss ? 1 : 0;
            counts.given_fp += (g.has_gauss and not g.sigma_sigma_automatic) ? 1 : 0;
            if(any_automatic) {
                ++(g.len == 1 ? counts.automatic_single : counts.automatic_shared);
            }
        }
        else {
            counts.automatic_int += any_automatic ? 1 : 0;
        }
    }
}

/**
 * @brief Calls @p f with the configuration of every adaptor of a group that asks the adaption
 * probability: the group is active and the adaptor's mode WITH_PROBABILITY
 * @param g The group @param f The function
 */
template <typename group_type, typename function_type>
void forEachProbabilityAdaptor(group_type &g, const function_type &f) {
    const auto call = [&g, &f](bool has, auto &adaptor) {
        if(g.active and has and adaptor.mode == AdaptionMode::WITH_PROBABILITY) {
            f(adaptor);
        }
    };
    call(g.has_gauss, g.gauss);
    call(g.has_bigauss, g.bigauss);
    call(g.has_flip, g.flip);
}

/**
 * @brief The number of adapted values of the groups that satisfy @p counts_in, a function of a
 * group and the configuration of an adaptor that asks the adaption probability
 */
template <typename T, typename function_type>
[[nodiscard]] std::size_t
countValues(const std::vector<GroupSpec<T>> &groups, const function_type &counts_in) {
    std::size_t n = 0;
    for(const auto &g : groups) {
        bool counted = false;
        forEachProbabilityAdaptor(g, [&](const auto &a) { counted = counted or counts_in(g, a); });
        n += counted ? g.len : 0;
    }
    return n;
}

/**
 * @brief Writes the automatic adaption probability of the int32 and bool groups: 1/n, n the number
 * of adapted values of both kinds whose probability is automatic, so that one of them changes per
 * child on average. Where the bounds of a group do not allow 1/n, the nearer bound is written
 *
 * @param ints The int32 groups
 * @param bools The bool groups
 * @param counts Receives the numbers of values and of groups whose bounds do not allow 1/n
 */
inline void resolveAutomaticProbability(
    std::vector<GroupSpec<std::int32_t>> &ints,
    std::vector<GroupSpec<bool>> &bools,
    AdaptionRateCounts &counts
) {
    const auto automatic = [](const auto &g, const auto &) { return g.ad_prob_automatic; };
    counts.automatic_probability_ints = countValues(ints, automatic);
    counts.automatic_probability_bools = countValues(bools, automatic);
    const auto write = [&counts](auto &g) {
        const double wanted = counts.automaticProbability();
        bool changed = false;
        forEachProbabilityAdaptor(g, [&](const auto &a) {
            if(g.ad_prob_automatic) {
                const double lower = g.min_ad_prob_automatic ? 0. : a.min_ad_prob;
                g.start_ad_prob =
                    std::clamp(changed ? g.start_ad_prob : wanted, lower, a.max_ad_prob);
                changed = true;
            }
        });
        counts.bounded_probability_groups += changed and g.start_ad_prob != wanted ? 1 : 0;
    };
    std::ranges::for_each(ints, write);
    std::ranges::for_each(bools, write);
}

/**
 * @brief Writes the automatic lower bound of the adaption probabilities that adapt themselves, for
 * the groups of one kind (int32 and bool, or double and float): LEAST_SHARE_OF_PROBABILITY / n, n
 * the number of adapted values of the kind whose probability is automatic or adapts itself. It is
 * not above the start value or the upper bound of a group. Called after the start values are known
 *
 * @param first The groups of the one type of the kind
 * @param second The groups of the other
 * @param bound Receives n and the number of groups with the automatic bound
 * @param counts Receives the number of groups with a given bound of 0
 */
template <typename first_type, typename second_type>
void resolveAutomaticMinProbability(
    std::vector<GroupSpec<first_type>> &first,
    std::vector<GroupSpec<second_type>> &second,
    AdaptionRateCounts::ProbabilityBound &bound,
    AdaptionRateCounts &counts
) {
    const auto in = [](const auto &g, const auto &a) {
        return g.ad_prob_automatic or a.ad_prob_rate > 0;
    };
    bound.n = countValues(first, in) + countValues(second, in);
    const auto write = [&](auto &g) {
        forEachProbabilityAdaptor(g, [&](auto &a) {
            using number_type = decltype(a.min_ad_prob);
            if(not(a.ad_prob_rate > 0)) {
                return;
            }
            if(g.min_ad_prob_automatic) {
                a.min_ad_prob = std::min(
                    {static_cast<number_type>(bound.value()),
                     static_cast<number_type>(g.start_ad_prob),
                     a.max_ad_prob}
                );
                ++bound.groups;
            }
            else if(a.min_ad_prob == 0) {
                ++counts.zero_bound_groups;
            }
        });
    };
    std::ranges::for_each(first, write);
    std::ranges::for_each(second, write);
}

/**
 * @brief Seeds the state records of the groups [first, last) of one channel from the start values
 * of their adaptors; the records of the other groups are left as they are
 *
 * @tparam state_type GaussState, BiGaussState or FlipState
 * @tparam T The channel's parameter type
 * @param states The state block of the channel, one record per group
 * @param groups The channel's group specs
 * @param first The first group to seed
 * @param last One past the last group to seed
 */
template <typename state_type, typename T>
void seedRecords(
    std::span<state_type> states,
    const std::vector<GroupSpec<T>> &groups,
    std::size_t first,
    std::size_t last
) {
    for(std::size_t gi = first; gi < last; ++gi) {
        state_type &state = states[gi];
        const GroupSpec<T> &group = groups[gi];
        if constexpr(std::same_as<state_type, Genome::FlipState>) {
            state.ad_prob = group.start_ad_prob;
        }
        else if constexpr(std::same_as<state_type, Genome::GaussState<adaption_fp_t<T>>>) {
            state.sigma = group.start_sigma;
            state.ad_prob = group.start_ad_prob;
            state.counter = 0;
        }
        else {
            state.sigma1 = group.start_sigma1;
            state.sigma2 = group.start_sigma2;
            state.delta = group.start_delta;
            state.ad_prob = group.start_ad_prob;
            state.counter = 0;
        }
    }
}

/**
 * @brief Installs the state block of one adaptor kind of one channel in the scratch store, one
 * record per group, and seeds every record; nothing when no group of the channel uses the adaptor
 *
 * @tparam state_type GaussState, BiGaussState or FlipState
 * @tparam T The channel's parameter type
 * @param scratch The auxiliary store of the individual
 * @param groups The channel's group specs
 * @param key The key of the block
 * @param uses Whether a group uses the adaptor
 */
template <typename state_type, typename T, typename uses_type>
void seedBlock(
    Genome::GAuxiliaryStore &scratch,
    const std::vector<GroupSpec<T>> &groups,
    Genome::AuxKey key,
    uses_type uses
) {
    if(std::ranges::none_of(groups, uses)) {
        return;
    }
    scratch.installAuxBlock<state_type>(key, groups.size(), Genome::AuxScope::PER_INDIVIDUAL);
    seedRecords(scratch.metaRecords<state_type>(key), groups, 0, groups.size());
}
} /* namespace Detail */

/******************************************************************************/
/**
 * @brief Writes the number of every automatic self-adaption rate (one left OA::AUTOMATIC, or
 * "auto" in a file) into its group; a given rate stays as written. An automatic rate of a
 * floating-point group is the dimension-scaled rate (scaledSelfAdaptionRate()) when
 * @p scaled_c is given (the EA's SELF_ADAPT_SCALED), DEFAULT_SIGMA_SIGMA otherwise. With
 * @p scaled_c and at least two active Gauss groups with an automatic rate, the sigmas of these groups
 * learn from the steps taken (Genome::adaptGaussGroupByStep()), with the rate stepLearningRate(). An
 * automatic rate of an int32 group is always DEFAULT_SIGMA_SIGMA. The automatic adaption
 * probabilities and their lower bounds are written as well (Detail::resolveAutomaticProbability(),
 * Detail::resolveAutomaticMinProbability()). Each adapting algorithm calls it when it adopts the
 * configuration; the mark stays, so a later call with another constant is correct. A start sigma
 * below an automatic min_sigma is refused; an algorithm with one global sigma has lowered it before
 * (lowerAutomaticMinSigma()).
 *
 * @param cfg The configuration the algorithm adopted
 * @param scaled_c The constant c of the dimension-scaled rate, or nothing for the unscaled one
 * @return The groups by kind, active groups with an adaptor only
 */
inline AdaptionRateCounts
resolveAutomaticRates(GAdaptionConfig &cfg, std::optional<double> scaled_c = std::nullopt) {
    AdaptionRateCounts counts;
    auto &doubles = GAdaptionConfigAccess::doubleGroups(cfg);
    auto &floats = GAdaptionConfigAccess::floatGroups(cfg);
    Detail::resolveAutomaticRatesOf(cfg, doubles, scaled_c, counts);
    Detail::resolveAutomaticRatesOf(cfg, floats, scaled_c, counts);
    auto &integers = GAdaptionConfigAccess::int32Groups(cfg);
    Detail::resolveAutomaticRatesOf(cfg, integers, scaled_c, counts);
    auto &bools = GAdaptionConfigAccess::boolGroups(cfg);
    Detail::resolveAutomaticProbability(integers, bools, counts);
    Detail::resolveAutomaticMinProbability(integers, bools, counts.discrete_bound, counts);
    Detail::resolveAutomaticMinProbability(doubles, floats, counts.floating_bound, counts);
    if(scaled_c and std::ranges::count_if(doubles, Detail::hasAutomaticGauss<double>) +
                            std::ranges::count_if(floats, Detail::hasAutomaticGauss<float>) >
                        1) {
        Detail::letLearnFromSteps(cfg, doubles, *scaled_c, counts);
        Detail::letLearnFromSteps(cfg, floats, *scaled_c, counts);
    }
    return counts;
}

/******************************************************************************/
/**
 * @brief Lowers the automatic min_sigma of every floating-point Gauss group to GLOBAL_MIN_SIGMA, for an
 * algorithm whose one global sigma steers them (ONE_FIFTH / CSA); a given min_sigma stays
 *
 * @param cfg The configuration the algorithm adopted
 */
inline void lowerAutomaticMinSigma(GAdaptionConfig &cfg) {
    const auto lower = []<typename T>(std::vector<GroupSpec<T>> &groups) {
        for(GroupSpec<T> &g : groups) {
            if(g.has_gauss and g.min_sigma_automatic) {
                g.gauss.min_sigma = static_cast<adaption_fp_t<T>>(GLOBAL_MIN_SIGMA);
            }
        }
    };
    lower(GAdaptionConfigAccess::doubleGroups(cfg));
    lower(GAdaptionConfigAccess::floatGroups(cfg));
}

/**
 * @brief The lower limit of the global sigma: the largest min_sigma of the floating-point Gauss groups it
 * steers, at least GLOBAL_MIN_SIGMA. With it no group lifts the global sigma, so that all use the same
 *
 * @param cfg The configuration, after lowerAutomaticMinSigma()
 * @return The limit
 */
[[nodiscard]] inline double globalMinSigma(const GAdaptionConfig &cfg) {
    double limit = GLOBAL_MIN_SIGMA;
    const auto raise = [&limit]<typename T>(const std::vector<GroupSpec<T>> &groups) {
        for(const GroupSpec<T> &g : groups) {
            if(g.has_gauss and g.active) {
                limit = std::max(limit, static_cast<double>(g.gauss.min_sigma));
            }
        }
    };
    raise(cfg.doubleGroups());
    raise(cfg.floatGroups());
    return limit;
}

/******************************************************************************/
/**
 * @brief Suppresses the per-group log-normal σ self-adaption on every Gauss / bi-Gauss group, so
 * an external controller (ONE_FIFTH / CSA) owns σ alone. Implemented by setting sigma_sigma to 0
 * (a zero-rate log-normal step is the identity) — the group still applies its `N(0, σ)` value step
 * (in the normalized internal coordinate) with whatever σ the OA wrote into its state, but never
 * self-adapts σ on its own.
 *
 * @param cfg The configuration the algorithm adopted
 */
inline void suppressPerGroupSigmaSelfAdaption(GAdaptionConfig &cfg) {
    const auto zero = [&]<typename T>(std::vector<GroupSpec<T>> &groups) {
        for(GroupSpec<T> &g : groups) {
            g.gauss.sigma_sigma = adaption_fp_t<T>(0);
            g.bigauss.sigma_sigma1 = adaption_fp_t<T>(0);
            g.bigauss.sigma_sigma2 = adaption_fp_t<T>(0);
            g.bigauss.sigma_delta = adaption_fp_t<T>(0);
        }
    };
    zero(GAdaptionConfigAccess::doubleGroups(cfg));
    zero(GAdaptionConfigAccess::floatGroups(cfg));
}

/******************************************************************************/
/**
 * @brief Seeds the adaption state of the int32 and bool groups alone (see seedAdaptionState()): they
 * adapt themselves under every step control, also where one global step width steers the
 * floating-point groups.
 *
 * @param scratch The auxiliary store of the individual
 * @param cfg The configuration
 */
inline void
seedDiscreteAdaptionState(Genome::GAuxiliaryStore &scratch, const GAdaptionConfig &cfg) {
    using namespace Gem::Geneva::Genome;
    const auto gauss = [](const auto &g) { return g.has_gauss; };
    const auto flip = [](const auto &g) { return g.has_flip; };
    // An int32 group adapts with a double sigma: GaussState<adaption_fp_t<int32>> is GaussState<double>
    Detail::seedBlock<GaussState<double>>(scratch, cfg.int32Groups(), AUX_KEY_GAUSS_INT, gauss);
    Detail::seedBlock<FlipState>(scratch, cfg.int32Groups(), AUX_KEY_FLIP_INT, flip);
    Detail::seedBlock<FlipState>(scratch, cfg.boolGroups(), AUX_KEY_FLIP_BOOL, flip);
}

/******************************************************************************/
/**
 * @brief Seeds the per-group adaption state of an individual from a configuration: one state block
 * per adaptor kind and channel that a group uses, in the individual's scratch (an OA-owned
 * auxiliary store), each record set to the start values of its group's adaptor. The same start
 * values are what resetAdaptionState() returns the records to.
 *
 * @param scratch The auxiliary store of the individual
 * @param cfg The configuration
 */
inline void seedAdaptionState(Genome::GAuxiliaryStore &scratch, const GAdaptionConfig &cfg) {
    using namespace Gem::Geneva::Genome;
    const auto gauss = [](const auto &g) { return g.has_gauss; };
    const auto bigauss = [](const auto &g) { return g.has_bigauss; };
    Detail::seedBlock<GaussState<double>>(scratch, cfg.doubleGroups(), AUX_KEY_GAUSS_DOUBLE, gauss);
    Detail::seedBlock<GaussState<float>>(scratch, cfg.floatGroups(), AUX_KEY_GAUSS_FLOAT, gauss);
    Detail::seedBlock<BiGaussState<double>>(
        scratch,
        cfg.doubleGroups(),
        AUX_KEY_BI_GAUSS_DOUBLE,
        bigauss
    );
    Detail::seedBlock<BiGaussState<float>>(
        scratch,
        cfg.floatGroups(),
        AUX_KEY_BI_GAUSS_FLOAT,
        bigauss
    );
    seedDiscreteAdaptionState(scratch, cfg);
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
