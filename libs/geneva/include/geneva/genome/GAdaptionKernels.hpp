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

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard header files go here
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>
#include <string_view>

// Geneva headers go here
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "hap/GRandomDistributionsT.hpp"
#include "hap/GRandomT.hpp"

namespace Gem::Geneva::Genome {

/******************************************************************************/
/**
 * Data-oriented adaption kernels: the parameter-mutation mathematics expressed as stateless free
 * functions over a (config, state, values) triple. The config is the static, shared part
 * (sigma-adaption rate, bounds, mode, …); the state is the per-individual, per-group evolving part
 * (the current sigma / adaption probability / counter); both are plain POD so they live happily in
 * the shared adaption layout and the per-individual auxiliary store respectively, and the kernel has
 * no dependency on any parameter-object hierarchy.
 *
 * The Gauss kernel applies a gated `N(0, sigma)` value step (in the normalized internal coordinate,
 * whose interval has width 1, so sigma is a dimensionless fraction of the parameter's range) plus
 * log-normal self-adaption of the adaption probability and sigma, with a one-ULP "an adaption that
 * fires always changes the value/sigma" guarantee. The integer kernel, whose values are NOT normalized,
 * keeps an explicit range multiplier.
 *
 * Templated on the adaption floating-point type T (double for double parameters, float for float).
 */

/** @brief Static, shared Gauss-adaption configuration for one group of parameters. */
template <typename T>
struct GaussConfig {
    T sigma_sigma = T(0.8); ///< the self-adaption rate of sigma (0: sigma stays fixed)
    /**
     * the share of the step factor common to all groups that sigma keeps (adaptGaussGroupByStep());
     * 0: sigma adapts itself log-normally (adaptGaussGroup())
     */
    T common_rate = T(0.);
    T min_sigma = T(0.001); ///< the lower bound of sigma
    T max_sigma = T(2.);    ///< the upper bound of sigma
    T min_ad_prob = T(0.);  ///< the lower bound of the adaption probability
    T max_ad_prob = T(1.);  ///< the upper bound of the adaption probability
    T ad_prob_rate = T(0.); ///< the self-adaption rate of the adaption probability (0 disables)
    T adapt_sigma_prob =
        T(0.); ///< probability of a sigma self-adaption when sigma_adaption_interval == 0
    std::uint32_t sigma_adaption_interval =
        1; ///< sigma self-adapts every Nth adaption (0 ⇒ use adapt_sigma_prob)
    AdaptionMode mode = AdaptionMode::WITH_PROBABILITY; ///< always / with-probability / never

    /** @brief Field-wise equality @return Whether both configurations are equal */
    bool operator==(const GaussConfig &) const = default;
};

/** @brief Per-individual, per-group evolving Gauss state. POD: standard-layout, trivially copyable. */
template <typename T>
struct GaussState {
    T sigma = T(1.);           ///< the current mutation width
    T ad_prob = T(1.);         ///< the current adaption probability
    std::uint32_t counter = 0; ///< adaptions since the last sigma self-adaption
};

/******************************************************************************/
/**
 * The frame the kernels share: the adaption probability adapts itself once per group, the mode
 * selects the values that adapt, widths adapt themselves on a trigger, and a step lost in a value's
 * precision still moves the value by one ULP. Each kernel supplies only its value step.
 */
namespace Detail {

/**
 * @brief The value after a change, or one ULP away from the value before it when the change was
 * lost in the value's precision, so that an adaption that fires always changes the value
 *
 * @param before The value before the change
 * @param after The value after the change
 * @param downwards Whether the change goes downwards
 * @return The changed value
 */
template <typename T>
T changedByAtLeastOneUlp(T before, T after, bool downwards) {
    if(after != before) {
        return after;
    }
    return std::nextafter(
        before,
        downwards ? std::numeric_limits<T>::lowest() : std::numeric_limits<T>::max()
    );
}

/**
 * @brief The adaption probability adapts itself log-normally once per group, within its bounds
 * (nothing happens with a self-adaption rate of 0)
 *
 * @param cfg A configuration with the rate ad_prob_rate and the bounds min_ad_prob / max_ad_prob
 * @param ad_prob The adaption probability; updated in place
 * @param gr The random engine the step draws from
 * @param caller The kernel's name, for the message of a NaN
 */
template <typename config_type, typename T>
void selfAdaptAdProb(
    const config_type &cfg,
    T &ad_prob,
    Gem::Hap::GRandomBase &gr,
    std::string_view caller
) {
    if(cfg.ad_prob_rate > T(0.)) {
        Gem::Hap::GNormalDistributionT<T> normal;
        using n_param = Gem::Hap::GNormalDistributionT<T>::param_type;
        ad_prob *= std::exp(normal(gr, n_param(T(0.), cfg.ad_prob_rate)));
        Gem::Common::enforceRangeConstraint<T>(ad_prob, cfg.min_ad_prob, cfg.max_ad_prob, caller);
    }
}

/**
 * @brief Multiplies a width by a log-normal factor and keeps it within its bounds
 *
 * @param width The width; updated in place
 * @param rate The self-adaption rate (its magnitude is the standard deviation of the exponent; 0: the
 * width stays as it is)
 * @param lower The lower bound of the width
 * @param upper The upper bound of the width
 * @param at_least_one_ulp Whether a factor lost in the width's precision still moves it by one ULP
 * @param normal The normal distribution the factor draws from
 * @param gr The random engine
 * @param caller The kernel's name, for the message of a NaN
 */
template <typename T>
void selfAdaptWidth(
    T &width,
    T rate,
    T lower,
    T upper,
    bool at_least_one_ulp,
    Gem::Hap::GNormalDistributionT<T> &normal,
    Gem::Hap::GRandomBase &gr,
    std::string_view caller
) {
    using n_param = Gem::Hap::GNormalDistributionT<T>::param_type;
    const T factor = std::exp(normal(gr, n_param(T(0.), std::abs(rate))));
    width = at_least_one_ulp and rate != T(0.)
              ? changedByAtLeastOneUlp(width, width * factor, factor < T(1.))
              : width * factor;
    Gem::Common::enforceRangeConstraint<T>(width, lower, upper, caller);
}

/**
 * @brief Whether the widths are due to adapt themselves: every sigma_adaption_interval-th call, or,
 * with an interval of 0, with the probability adapt_sigma_prob
 *
 * @param cfg A configuration with sigma_adaption_interval and adapt_sigma_prob
 * @param counter The adaptions since the widths last adapted; updated in place
 * @param bernoulli The bernoulli distribution of the probability's draw
 * @param gr The random engine
 * @return Whether the widths adapt now
 */
template <typename config_type>
bool widthsDue(
    const config_type &cfg,
    std::uint32_t &counter,
    Gem::Hap::GBernoulliDistributionT &bernoulli,
    Gem::Hap::GRandomBase &gr
) {
    using b_param = Gem::Hap::GBernoulliDistributionT::param_type;
    if(cfg.sigma_adaption_interval > 0) {
        if(++counter < cfg.sigma_adaption_interval) {
            return false;
        }
        counter = 0;
        return true;
    }
    return cfg.adapt_sigma_prob != 0. && bernoulli(gr, b_param(std::abs(cfg.adapt_sigma_prob)));
}

/**
 * @brief Calls a step for each value the mode selects: every value (ALWAYS), each with the adaption
 * probability (WITH_PROBABILITY), or none (NEVER)
 *
 * @param mode The adaption mode
 * @param ad_prob The adaption probability (its magnitude is used)
 * @param values The values
 * @param bernoulli The bernoulli distribution of the per-value gate
 * @param gr The random engine
 * @param step The step, called as step(value)
 * @return The number of values the step was called for
 */
template <typename value_type, typename step_type>
std::size_t adaptSelected(
    AdaptionMode mode,
    double ad_prob,
    std::span<value_type> values,
    Gem::Hap::GBernoulliDistributionT &bernoulli,
    Gem::Hap::GRandomBase &gr,
    const step_type &step
) {
    if(AdaptionMode::NEVER == mode) {
        return 0;
    }
    using b_param = Gem::Hap::GBernoulliDistributionT::param_type;
    std::size_t n_adapted = 0;
    for(value_type &v : values) {
        if(AdaptionMode::ALWAYS == mode || bernoulli(gr, b_param(std::abs(ad_prob)))) {
            step(v);
            ++n_adapted;
        }
    }
    return n_adapted;
}

/**
 * @brief The frame of the two Gauss kernels: the adaption probability and sigma adapt themselves,
 * and each selected value takes the kernel's step
 *
 * @param cfg The static, shared Gauss configuration of the group
 * @param st The per-individual evolving Gauss state; updated in place
 * @param values The group's values
 * @param gr The random engine
 * @param caller The kernel's name, for the message of a NaN
 * @param step The value step, called as step(value, sigma, normal, bernoulli)
 * @return The number of values that were adapted
 */
template <typename T, typename value_type, typename step_type>
std::size_t adaptGauss(
    const GaussConfig<T> &cfg,
    GaussState<T> &st,
    std::span<value_type> values,
    Gem::Hap::GRandomBase &gr,
    std::string_view caller,
    const step_type &step
) {
    // Distribution objects are made once per group, not per value (a construction per value is
    // measurably slower).
    Gem::Hap::GNormalDistributionT<T> normal;
    Gem::Hap::GBernoulliDistributionT bernoulli;
    selfAdaptAdProb(cfg, st.ad_prob, gr, caller);
    return adaptSelected(cfg.mode, st.ad_prob, values, bernoulli, gr, [&](value_type &v) {
        if(widthsDue(cfg, st.counter, bernoulli, gr)) {
            selfAdaptWidth(
                st.sigma,
                cfg.sigma_sigma,
                cfg.min_sigma,
                cfg.max_sigma,
                true,
                normal,
                gr,
                caller
            );
        }
        step(v, st.sigma, normal, bernoulli);
    });
}

} /* namespace Detail */

/******************************************************************************/
/**
 * @brief Adapts one group of values sharing a single GaussState.
 *
 * For each value the per-group adaption probability gates whether it mutates; a mutating value receives a
 * `N(0, sigma)` step in the normalized internal coordinate (with a one-ULP guarantee that a firing
 * adaption always changes the value), and sigma self-adapts log-normally on the threshold / probability
 * trigger. The adaption probability itself self-adapts once for the whole group up front. @p st is
 * updated in place.
 *
 * @tparam T The adaption floating-point type (double for double parameters, float for float).
 * @param cfg The static, shared Gauss configuration for this group (sigma bounds, self-adaption rates, mode).
 * @param st The per-individual evolving Gauss state (current sigma / adaption probability / counter); updated in place.
 * @param values The group's parameter values to adapt, in their normalized internal representation.
 * @param gr The per-individual random engine the mutation draws from.
 * @return The number of values that were actually adapted.
 */
template <typename T>
std::size_t adaptGaussGroup(
    const GaussConfig<T> &cfg,
    GaussState<T> &st,
    std::span<T> values,
    Gem::Hap::GRandomBase &gr
) {
    using n_param = Gem::Hap::GNormalDistributionT<T>::param_type;
    return Detail::adaptGauss(
        cfg,
        st,
        values,
        gr,
        "adaptGaussGroup()",
        [&gr](T &v, T sigma, Gem::Hap::GNormalDistributionT<T> &normal, auto &) {
            const T delta = normal(gr, n_param(T(0.), sigma));
            v = Detail::changedByAtLeastOneUlp(v, v + delta, delta < T(0.));
        }
    );
}

/******************************************************************************/
/**
 * The spread of the logarithm of the step factor that all groups of an individual have in common
 * (adaptGaussGroupByStep()), as published (Hansen, Arnold and Auger 2015, Algorithm 3)
 */
inline constexpr double COMMON_STEP_SPREAD = 1. / 3.;

/**
 * @brief Adapts one group of values sharing a single GaussState, whose sigma learns from the steps
 * taken instead of from a change of its own (derandomized self-adaption, Ostermeier, Gawelczyk and
 * Hansen 1994, in the form of Hansen, Arnold and Auger 2015, Algorithm 3).
 *
 * With N the deviate @p common, which all groups of the individual share, and z the standard normal
 * deviate of a value, each value the adaption probability selects moves by sigma * exp(N/3) * z
 * (COMMON_STEP_SPREAD). Then sigma is multiplied by exp(common_rate * N/3), and by
 * exp(min(1, m * sigma_sigma) * (mean(|z|) / E|z| - 1)) for the m values moved: a step longer than
 * expected widens it, a shorter one narrows it. Both exponents have the mean 0, so without selection the
 * logarithm of sigma does not drift from one call to the next. (An average over the sigmas of several
 * individuals between the calls can add a drift.) A call that moves no value multiplies sigma by the
 * common factor all the same. Of the values moved only those count for which sigma is due to adapt
 * (sigma_adaption_interval); the common factor acts in every call, whatever the interval. The bounds
 * of sigma hold for sigma, not for the width sigma * exp(N/3) of a step: that varies also where
 * min_sigma and max_sigma are equal. The adaption probability self-adapts as in adaptGaussGroup().
 *
 * The publication has one sigma per value. The mean over the values of a group, with the sum of their
 * rates up to 1, is Geneva's extension to a sigma that several values share; for one value it is the
 * published rule.
 *
 * @tparam T The adaption floating-point type (double for double parameters, float for float).
 * @param cfg The static, shared Gauss configuration of the group, with a common_rate
 * @param st The per-individual evolving Gauss state; updated in place
 * @param values The group's parameter values, in their normalized internal representation
 * @param common The standard normal deviate all groups of the individual share in this adaption
 * @param gr The per-individual random engine
 * @return The number of values that were adapted
 */
template <typename T>
std::size_t adaptGaussGroupByStep(
    const GaussConfig<T> &cfg,
    GaussState<T> &st,
    std::span<T> values,
    T common,
    Gem::Hap::GRandomBase &gr
) {
    constexpr std::string_view CALLER = "adaptGaussGroupByStep()";
    // E|z| = sqrt(2/pi) of a standard normal deviate z
    constexpr T EXPECTED_LENGTH = std::numbers::sqrt2_v<T> * std::numbers::inv_sqrtpi_v<T>;
    Gem::Hap::GNormalDistributionT<T> normal;
    Gem::Hap::GBernoulliDistributionT bernoulli;
    Detail::selfAdaptAdProb(cfg, st.ad_prob, gr, CALLER);

    const T common_step = T(COMMON_STEP_SPREAD) * common;
    const T width = st.sigma * std::exp(common_step);
    T excess(0.); // the sum of |z| / E|z| - 1
    T n_counted(0.);
    const std::size_t n_adapted =
        Detail::adaptSelected(cfg.mode, st.ad_prob, values, bernoulli, gr, [&](T &v) {
            const T z = normal(gr);
            v = Detail::changedByAtLeastOneUlp(v, v + (width * z), z < T(0.));
            if(Detail::widthsDue(cfg, st.counter, bernoulli, gr)) {
                excess += (std::abs(z) / EXPECTED_LENGTH) - T(1.);
                n_counted += T(1.);
            }
        });

    // min(1, m * rate) * excess / m, without a division by 0
    const T weight = std::min(cfg.sigma_sigma, T(1.) / std::max(n_counted, T(1.)));
    st.sigma *= std::exp((cfg.common_rate * common_step) + (weight * excess));
    Gem::Common::enforceRangeConstraint<T>(st.sigma, cfg.min_sigma, cfg.max_sigma, CALLER);
    return n_adapted;
}

/******************************************************************************/
/**
 * @brief Adds a step, computed in 64 bits, to an int32 parameter value. The sum saturates at the
 * limits of int32: the parameter stays int32, and a constrained one folds into its range afterwards.
 *
 * @param v The value
 * @param step The step
 * @return The value moved by the step, within the limits of int32
 */
inline std::int32_t addStepSaturated(std::int32_t v, std::int64_t step) {
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        std::int64_t{v} + step,
        std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()
    ));
}

/******************************************************************************/
/**
 * The integer Gauss kernel: the frame of the floating-point Gauss kernel (the adaption probability
 * and sigma, a double, adapt themselves the same way), with an integer value step: the truncated
 * gaussian step range * N(0, sigma), or +/-1 with equal probability when the truncated step is
 * zero. The kernel does not fold: its caller (OptimizationAlgorithms::runAdaptionKernels()) folds the
 * constrained integers into their ranges right after it (GGenome::foldConstrainedValuesInPlace()).
 * The step and the sum are computed in 64 bits (a range as wide as int32
 * gives steps beyond int32); the sum saturates at the limits of int32 (addStepSaturated()).
 *
 * @param cfg The static, shared Gauss configuration for this group (sigma is a double; bounds, rates, mode).
 * @param st The per-individual evolving Gauss state (current sigma / adaption probability / counter); updated in place.
 * @param values The group's int32 parameter values to adapt (the caller folds them into their bounds).
 * @param range The integer value range scaling the truncated gaussian step.
 * @param gr The per-individual random engine the mutation draws from.
 * @return The number of values that were actually adapted.
 */
inline std::size_t adaptGaussIntGroup(
    const GaussConfig<double> &cfg,
    GaussState<double> &st,
    std::span<std::int32_t> values,
    std::int64_t range,
    Gem::Hap::GRandomBase &gr
) {
    using n_param = Gem::Hap::GNormalDistributionT<double>::param_type;
    using b_param = Gem::Hap::GBernoulliDistributionT::param_type;
    return Detail::adaptGauss(
        cfg,
        st,
        values,
        gr,
        "adaptGaussIntGroup()",
        [range, &gr](
            std::int32_t &v,
            double sigma,
            Gem::Hap::GNormalDistributionT<double> &normal,
            Gem::Hap::GBernoulliDistributionT &bernoulli
        ) {
            // The step is bounded before its conversion (defined for any sigma); a larger one
            // saturates anyway.
            constexpr double STEP_LIMIT = 4294967296.; // 2^32, the width of int32
            auto addition = static_cast<std::int64_t>(std::clamp(
                static_cast<double>(range) * normal(gr, n_param(0., sigma)),
                -STEP_LIMIT,
                STEP_LIMIT
            ));
            if(addition == 0) { // Enforce a minimal change of 1.
                addition = bernoulli(gr, b_param(0.5)) ? 1 : -1;
            }
            v = addStepSaturated(v, addition);
        }
    );
}

/******************************************************************************/
/**
 * The flip kernels, for integer and boolean parameters. A flip adaption has no sigma: its only
 * evolving state is the adaption probability, which adapts itself log-normally as in the Gauss
 * kernel. The value step is +/-1 with equal probability (integers) or a toggle (booleans); a
 * constrained integer is folded into its range right after the kernel, as for the Gauss kernel.
 *
 * The adaption-fp type for the integer and boolean channels is double (their adaption_fp_type), so the
 * flip config / state are plain double POD.
 */

/** @brief Static, shared flip-adaption configuration for one group of int32 / bool parameters. */
struct FlipConfig {
    double min_ad_prob = 0.;  ///< the lower bound of the adaption probability
    double max_ad_prob = 1.;  ///< the upper bound of the adaption probability
    double ad_prob_rate = 0.; ///< the self-adaption rate of the adaption probability (0 disables)
    AdaptionMode mode = AdaptionMode::WITH_PROBABILITY; ///< always / with-probability / never

    /** @brief Field-wise equality @return Whether both configurations are equal */
    bool operator==(const FlipConfig &) const = default;
};

/** @brief Per-individual, per-group evolving flip state. POD: standard-layout, trivially copyable. */
struct FlipState {
    double ad_prob = 1.; ///< the current adaption probability
};

/**
 * @brief Adapts one group of int32 values sharing a FlipState by moving each by +1 or -1 with equal
 * probability.
 *
 * @param cfg The static, shared flip configuration (adaption-probability bounds, self-adaption rate, mode).
 * @param st The per-individual evolving flip state (current adaption probability); updated in place.
 * @param values The group's int32 parameter values to adapt (the caller folds them into their bounds).
 * @param gr The per-individual random engine the gating and ±1 choice draw from.
 * @return The number of values that were actually flipped.
 */
inline std::size_t adaptFlipIntGroup(
    const FlipConfig &cfg,
    FlipState &st,
    std::span<std::int32_t> values,
    Gem::Hap::GRandomBase &gr
) {
    Gem::Hap::GBernoulliDistributionT bernoulli;
    using b_param = Gem::Hap::GBernoulliDistributionT::param_type;
    Detail::selfAdaptAdProb(cfg, st.ad_prob, gr, "adaptFlipIntGroup()");
    return Detail::adaptSelected(cfg.mode, st.ad_prob, values, bernoulli, gr, [&](std::int32_t &v) {
        v = addStepSaturated(v, bernoulli(gr, b_param(0.5)) ? 1 : -1);
    });
}

/**
 * @brief Adapts one group of boolean values (stored as bytes) sharing a FlipState by toggling each.
 *
 * @param cfg The static, shared flip configuration (adaption-probability bounds, self-adaption rate, mode).
 * @param st The per-individual evolving flip state (current adaption probability); updated in place.
 * @param values The group's boolean parameter values to adapt, stored one per byte (0 / 1).
 * @param gr The per-individual random engine the per-value gating draws from (the toggle itself is deterministic).
 * @return The number of values that were actually toggled.
 */
inline std::size_t adaptFlipBoolGroup(
    const FlipConfig &cfg,
    FlipState &st,
    std::span<std::uint8_t> values,
    Gem::Hap::GRandomBase &gr
) {
    Gem::Hap::GBernoulliDistributionT bernoulli;
    Detail::selfAdaptAdProb(cfg, st.ad_prob, gr, "adaptFlipBoolGroup()");
    return Detail::adaptSelected(cfg.mode, st.ad_prob, values, bernoulli, gr, [](std::uint8_t &v) {
        v = v ? static_cast<std::uint8_t>(0) : static_cast<std::uint8_t>(1);
    });
}

/******************************************************************************/
/**
 * The bi-gaussian kernel, in the same (config, state, values) style as the Gauss kernel. Instead of a
 * single gaussian it samples from a bi-modal distribution of two gaussians separated by a distance
 * "delta"; sigma1, sigma2 and delta each self-adapt log-normally (sigma2 == sigma1 in the symmetric
 * case for the value step, but all three still self-adapt). The value step adds
 * bi_normal(0, sigma1, sigma2, delta) in the normalized internal coordinate, with the same one-ULP "an
 * adaption that fires always changes the value" guarantee as the Gauss kernel.
 */

/** @brief Static, shared bi-gaussian configuration for one group of FP parameters. */
template <typename T>
struct BiGaussConfig {
    T sigma_sigma1 = T(0.8); ///< the log-normal self-adaption rate of sigma1
    T sigma_sigma2 = T(0.8); ///< the log-normal self-adaption rate of sigma2
    T sigma_delta = T(0.8);  ///< the log-normal self-adaption rate of delta
    T min_sigma1 = T(0.001); ///< the lower bound of sigma1
    T max_sigma1 = T(2.);    ///< the upper bound of sigma1
    T min_sigma2 = T(0.001); ///< the lower bound of sigma2
    T max_sigma2 = T(2.);    ///< the upper bound of sigma2
    T min_delta = T(0.);     ///< the lower bound of delta
    T max_delta = T(2.);     ///< the upper bound of delta
    T min_ad_prob = T(0.);   ///< the lower bound of the adaption probability
    T max_ad_prob = T(1.);   ///< the upper bound of the adaption probability
    T ad_prob_rate = T(0.);  ///< the self-adaption rate of the adaption probability (0 disables)
    T adapt_sigma_prob =
        T(0.); ///< probability of a sigma self-adaption when sigma_adaption_interval == 0
    std::uint32_t sigma_adaption_interval =
        1; ///< sigmas/delta self-adapt every Nth adaption (0 ⇒ use adapt_sigma_prob)
    bool use_symmetric_sigmas = true; ///< whether the value step uses sigma1 for both gaussians
    AdaptionMode mode = AdaptionMode::WITH_PROBABILITY; ///< always / with-probability / never

    /** @brief Field-wise equality @return Whether both configurations are equal */
    bool operator==(const BiGaussConfig &) const = default;
};

/** @brief Per-individual, per-group evolving bi-gaussian state. POD: trivially copyable. */
template <typename T>
struct BiGaussState {
    T sigma1 = T(1.);          ///< the current width of the first gaussian
    T sigma2 = T(1.);          ///< the current width of the second gaussian
    T delta = T(0.5);          ///< the current distance between the two gaussians
    T ad_prob = T(1.);         ///< the current adaption probability
    std::uint32_t counter = 0; ///< adaptions since the last sigma self-adaption
};

/**
 * @brief Adapts one group of values sharing a single BiGaussState.
 *
 * Like adaptGaussGroup(), but the value step samples from a bi-modal distribution of two gaussians
 * separated by @c delta; sigma1, sigma2 and delta each self-adapt log-normally on the trigger
 * (without the one-ULP guarantee of sigma in the Gauss kernel). @p st is updated in place.
 *
 * @tparam T The adaption floating-point type (double for double parameters, float for float).
 * @param cfg The static, shared bi-gaussian configuration (the three sigma/delta families, bounds, mode).
 * @param st The per-individual evolving bi-gaussian state (sigma1 / sigma2 / delta / adaption probability / counter); updated in place.
 * @param values The group's parameter values to adapt, in their normalized internal representation.
 * @param gr The per-individual random engine the mutation draws from.
 * @return The number of values that were actually adapted.
 */
template <typename T>
std::size_t adaptBiGaussGroup(
    const BiGaussConfig<T> &cfg,
    BiGaussState<T> &st,
    std::span<T> values,
    Gem::Hap::GRandomBase &gr
) {
    Gem::Hap::GNormalDistributionT<T> normal;
    Gem::Hap::GBernoulliDistributionT bernoulli;
    Gem::Hap::GBiNormalDistributionT<T> bi_normal;
    using bn_param = Gem::Hap::GBiNormalDistributionT<T>::param_type;
    constexpr std::string_view CALLER = "adaptBiGaussGroup()";

    Detail::selfAdaptAdProb(cfg, st.ad_prob, gr, CALLER);
    return Detail::adaptSelected(cfg.mode, st.ad_prob, values, bernoulli, gr, [&](T &v) {
        if(Detail::widthsDue(cfg, st.counter, bernoulli, gr)) {
            Detail::selfAdaptWidth(
                st.sigma1,
                cfg.sigma_sigma1,
                cfg.min_sigma1,
                cfg.max_sigma1,
                false,
                normal,
                gr,
                CALLER
            );
            Detail::selfAdaptWidth(
                st.sigma2,
                cfg.sigma_sigma2,
                cfg.min_sigma2,
                cfg.max_sigma2,
                false,
                normal,
                gr,
                CALLER
            );
            Detail::selfAdaptWidth(
                st.delta,
                cfg.sigma_delta,
                cfg.min_delta,
                cfg.max_delta,
                false,
                normal,
                gr,
                CALLER
            );
        }
        const T s2 = cfg.use_symmetric_sigmas ? st.sigma1 : st.sigma2;
        const T step = bi_normal(gr, bn_param(T(0.), st.sigma1, s2, st.delta));
        v = Detail::changedByAtLeastOneUlp(v, v + step, step < T(0.));
    });
}

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
