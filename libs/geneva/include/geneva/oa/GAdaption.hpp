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
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

// Geneva headers go here
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "geneva/genome/GAdaptionAuxKeys.hpp"
#include "geneva/genome/GAdaptionKernels.hpp"
#include "geneva/genome/GAuxiliaryStore.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeLayout.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "hap/GRandomBase.hpp"
#include "hap/GRandomDistributionsT.hpp"
#include "hap/GRandomLeasePool.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * The OA-side adaption logic, expressed as stateless free functions over (individual, scratch, config,
 * RNG). The adaption is driven by an OA-OWNED GAdaptionConfig rather than by the structure-only genome
 * layout. The config supplies each group's adaptor kind + parameters; the genome supplies the mutable
 * internal value spans; the per-group evolving state lives in an OA-owned GAuxiliaryStore (the
 * individual's scratch_) passed in explicitly — the individual itself is pure data. The RNG is a
 * proxy leased from the process-global Gem::Hap::randomLeasePool() for the duration of one adaption
 * call (the candidate holds no RNG of its own). Each call touches only this individual's values +
 * its slot's scratch + its leased RNG and reads the shared config read-only, so the functions
 * compose with the EA's parallel adaptChildren_.
 */

namespace Detail {

using Gem::Geneva::Genome::AuxKey;
using Gem::Geneva::Genome::BiGaussState;
using Gem::Geneva::Genome::FlipState;
using Gem::Geneva::Genome::GaussState;
using Gem::Geneva::Genome::GAuxiliaryStore;
using Gem::Geneva::Genome::GGenome;
using Gem::Geneva::Genome::GroupSpec;

/**
 * @brief Runs one adaptor's kernel over the groups of one channel that use it, each group with its
 * own state record from the block under @p key. A no-op (returns 0) if no such block was installed.
 *
 * @tparam state_type The record type of the block (GaussState, BiGaussState or FlipState)
 * @tparam T The channel's parameter type
 * @param scratch The per-individual auxiliary store holding the block under @p key (updated in place)
 * @param groups The channel's group specifications from the shared config
 * @param values The channel's full value array in internal representation (each group adapts its
 *        [start, start+len) sub-span)
 * @param key The auxiliary-store key of the block
 * @param uses Whether a group uses the adaptor: an active group whose mode is not NEVER
 * @param kernel Adapts one group: (group, state, values of the group) -> the number of values adapted
 * @return The number of values adapted across the channel
 */
template <
    typename state_type,
    typename T,
    typename value_type,
    typename uses_type,
    typename kernel_type>
std::size_t adaptChannel(
    GAuxiliaryStore &scratch,
    const std::vector<GroupSpec<T>> &groups,
    std::span<value_type> values,
    AuxKey key,
    uses_type uses,
    kernel_type kernel
) {
    if(not scratch.hasAux(key)) {
        return 0;
    }
    std::span<state_type> const states = scratch.metaRecords<state_type>(key);
    std::size_t n = 0;
    for(std::size_t gi = 0; gi < groups.size(); ++gi) {
        const GroupSpec<T> &g = groups[gi];
        if(g.active and uses(g)) {
            n += kernel(g, states[gi], values.subspan(g.start, g.len));
        }
    }
    return n;
}

/**
 * @brief Whether an adaptor can change a value, now or in a later sweep. With the mode
 * WITH_PROBABILITY the kernel uses the probability of the individual's state, not the start value of
 * the configuration. Its self-adaption multiplies it, so a probability of 0 stays 0, unless a lower bound
 * above 0 lifts it.
 * @param adaptor The adaptor's configuration @param state The state of its group
 * @return false if no sweep will ever change a value
 */
template <typename adaptor_type, typename state_type>
bool canChange(const adaptor_type &adaptor, const state_type &state) {
    if(adaptor.mode != AdaptionMode::WITH_PROBABILITY) {
        return adaptor.mode == AdaptionMode::ALWAYS;
    }
    return state.ad_prob != 0 or (adaptor.ad_prob_rate > 0 and adaptor.min_ad_prob > 0);
}

/**
 * @brief Whether an adaption can change an individual: some active group has an adaptor that can change
 * a value (canChange())
 * @param scratch The auxiliary store of the individual, with the state of its groups
 * @param cfg The configuration
 * @return true if at least one group can be adapted
 */
inline bool anyGroupAdapts(const GAuxiliaryStore &scratch, const GAdaptionConfig &cfg) {
    using namespace Gem::Geneva::Genome;
    const auto any = [&scratch]<typename state_type>(
                         std::type_identity<state_type>,
                         const auto &groups,
                         AuxKey key,
                         const auto &adaptor_of
                     ) {
        if(not scratch.hasAux(key)) {
            return false; // no kernel runs without the states (adaptChannel())
        }
        auto const states = scratch.template metaRecords<state_type>(key);
        for(std::size_t gi = 0; gi < groups.size(); ++gi) {
            auto const *const adaptor = adaptor_of(groups[gi]);
            if(groups[gi].active and adaptor != nullptr and canChange(*adaptor, states[gi])) {
                return true;
            }
        }
        return false;
    };
    const auto gauss = [](const auto &g) { return g.has_gauss ? &g.gauss : nullptr; };
    const auto bigauss = [](const auto &g) { return g.has_bigauss ? &g.bigauss : nullptr; };
    const auto flip = [](const auto &g) { return g.has_flip ? &g.flip : nullptr; };
    constexpr std::type_identity<GaussState<double>> GAUSS_D;
    constexpr std::type_identity<GaussState<float>> GAUSS_F;
    constexpr std::type_identity<BiGaussState<double>> BIGAUSS_D;
    constexpr std::type_identity<BiGaussState<float>> BIGAUSS_F;
    constexpr std::type_identity<FlipState> FLIP;
    return any(GAUSS_D, cfg.doubleGroups(), AUX_KEY_GAUSS_DOUBLE, gauss) or
           any(GAUSS_F, cfg.floatGroups(), AUX_KEY_GAUSS_FLOAT, gauss) or
           any(BIGAUSS_D, cfg.doubleGroups(), AUX_KEY_BI_GAUSS_DOUBLE, bigauss) or
           any(BIGAUSS_F, cfg.floatGroups(), AUX_KEY_BI_GAUSS_FLOAT, bigauss) or
           any(GAUSS_D, cfg.int32Groups(), AUX_KEY_GAUSS_INT, gauss) or
           any(FLIP, cfg.int32Groups(), AUX_KEY_FLIP_INT, flip) or
           any(FLIP, cfg.boolGroups(), AUX_KEY_FLIP_BOOL, flip);
}

/******************************************************************************/
/**
 * @brief The part of runAdaptionKernels() for the int32 values, the fold into their ranges included
 * @param ind The individual @param scratch Its adaption state @param cfg The configuration
 * @param gr The source of random numbers
 * @return The number of values that differ afterwards: a step beyond a bound may be folded back to where
 * it came from, and is then no change
 */
inline std::size_t adaptIntegers(
    Genome::GGenome &ind,
    Genome::GAuxiliaryStore &scratch,
    const GAdaptionConfig &cfg,
    Gem::Hap::GRandomBase &gr
) {
    using namespace Gem::Geneva::Genome;
    const auto values = writableInternalValues<std::int32_t>(ind);
    const std::vector<std::int32_t> before(std::from_range, values);
    // Integers are NOT normalized (normalized-genome architecture §2.7), so the step is still scaled by
    // the parameter's integer range, taken from the genome's int channel layout (upper-lower
    // constrained, init span plain)
    const ChannelLayout<std::int32_t> &layout = ind.layout()->i;
    std::size_t n = adaptChannel<GaussState<double>>(
        scratch,
        cfg.int32Groups(),
        values,
        AUX_KEY_GAUSS_INT,
        [](const auto &g) { return adapts(g.has_gauss, g.gauss); },
        [&gr, &layout](const auto &g, auto &state, auto vals) {
            return adaptGaussIntGroup(g.gauss, state, vals, ngScale(layout, g.start), gr);
        }
    );
    n += adaptChannel<FlipState>(
        scratch,
        cfg.int32Groups(),
        values,
        AUX_KEY_FLIP_INT,
        [](const auto &g) { return adapts(g.has_flip, g.flip); },
        [&gr](const auto &g, auto &state, auto vals) {
            return adaptFlipIntGroup(g.flip, state, vals, gr);
        }
    );
    if(n == 0) {
        return 0;
    }
    ind.foldConstrainedValuesInPlace();
    return static_cast<std::size_t>(
        std::ranges::count_if(std::views::zip(before, values), [](auto const &pair) {
            return std::get<0>(pair) != std::get<1>(pair);
        })
    );
}

} /* namespace Detail */

/******************************************************************************/
/**
 * @brief Runs the data-oriented adaption kernels over an individual once, driven by the config (the
 * "customAdaptions" half of adapt(), config-injected): Gauss and bi-Gauss for double and float, flip for
 * bool, then Gauss and flip for int32 (Detail::adaptIntegers()). Constrained values are folded back into
 * range.
 *
 * @param ind The individual whose internal value channels are mutated in place.
 * @param scratch The individual's auxiliary store holding the per-channel adaption-state blocks (updated in place).
 * @param cfg The shared, read-only adaption config supplying each channel's group specifications.
 * @param gr The per-individual random engine all kernels draw from.
 * @return The total number of values actually adapted across all channels.
 */
inline std::size_t runAdaptionKernels(
    Genome::GGenome &ind,
    Genome::GAuxiliaryStore &scratch,
    const GAdaptionConfig &cfg,
    Gem::Hap::GRandomBase &gr
) {
    using namespace Gem::Geneva::Genome;
    using Detail::adaptChannel;

    const auto gauss = [](const auto &g) { return Detail::adapts(g.has_gauss, g.gauss); };
    const auto bigauss = [](const auto &g) { return Detail::adapts(g.has_bigauss, g.bigauss); };
    const auto flip = [](const auto &g) { return Detail::adapts(g.has_flip, g.flip); };
    // A floating-point step is taken in the NORMALIZED internal coordinate (interval width 1), so it
    // is dimensionless (sigma is a fraction of the parameter's range); the physical scale is
    // reapplied by the external transform when the objective reads the value (§2.4)
    // The groups whose sigma learns from the steps share one deviate per individual
    const double common = Gem::Hap::GNormalDistributionT<double>()(gr);
    const auto fp_gauss = [&gr, common](const auto &g, auto &state, auto values) {
        using fp_type = decltype(state.sigma);
        return g.gauss.common_rate > 0
                 ? adaptGaussGroupByStep(g.gauss, state, values, static_cast<fp_type>(common), gr)
                 : adaptGaussGroup(g.gauss, state, values, gr);
    };
    const auto fp_bigauss = [&gr](const auto &g, auto &state, auto values) {
        return adaptBiGaussGroup(g.bigauss, state, values, gr);
    };
    const auto bool_flip = [&gr](const auto &g, auto &state, auto values) {
        return adaptFlipBoolGroup(g.flip, state, values, gr);
    };

    const auto d = writableInternalValues<double>(ind);
    const auto f = writableInternalValues<float>(ind);
    std::size_t n = 0;
    n += adaptChannel<GaussState<double>>(
        scratch,
        cfg.doubleGroups(),
        d,
        AUX_KEY_GAUSS_DOUBLE,
        gauss,
        fp_gauss
    );
    n += adaptChannel<GaussState<float>>(
        scratch,
        cfg.floatGroups(),
        f,
        AUX_KEY_GAUSS_FLOAT,
        gauss,
        fp_gauss
    );
    n += adaptChannel<BiGaussState<double>>(
        scratch,
        cfg.doubleGroups(),
        d,
        AUX_KEY_BI_GAUSS_DOUBLE,
        bigauss,
        fp_bigauss
    );
    n += adaptChannel<BiGaussState<float>>(
        scratch,
        cfg.floatGroups(),
        f,
        AUX_KEY_BI_GAUSS_FLOAT,
        bigauss,
        fp_bigauss
    );
    n += adaptChannel<FlipState>(
        scratch,
        cfg.boolGroups(),
        writableInternalValues<bool>(ind),
        AUX_KEY_FLIP_BOOL,
        flip,
        bool_flip
    );

    // Adaption-time write-fold (normalized-genome architecture §2.2): the gauss / bi-gauss / int-gauss
    // kernels add their step to the raw internal value, so a bounded value can overshoot its canonical
    // interval. Fold each bounded value back into range now -- a bounded FP value into the internal
    // [-0.5, 0.5), a bounded int into its closed [lo, hi] -- rather than letting the internal magnitude
    // grow unbounded. The fold is external-value-preserving, so the next step simply starts from the
    // folded (reflected) internal position; unbounded parameters are left to roam.
    if(n > 0) {
        ind.foldConstrainedValuesInPlace();
    }

    return n + Detail::adaptIntegers(ind, scratch, cfg, gr);
}

/******************************************************************************/
namespace Detail {
/** @brief The values and the adaption state of an individual before its adaption, to start from again */
class GBeforeAdaption {
public:
    /** @brief Keeps a copy of both @param ind The individual @param scratch Its adaption state */
    GBeforeAdaption(Genome::GGenome &ind, const Genome::GAuxiliaryStore &scratch)
      : d_(std::from_range, Genome::writableInternalValues<double>(ind))
      , f_(std::from_range, Genome::writableInternalValues<float>(ind))
      , i_(std::from_range, Genome::writableInternalValues<std::int32_t>(ind))
      , b_(std::from_range, Genome::writableInternalValues<bool>(ind)) {
        scratch_.copyPodsFrom(scratch);
    }

    /** @brief Puts both back @param ind The individual @param scratch Its adaption state */
    void restore(Genome::GGenome &ind, Genome::GAuxiliaryStore &scratch) const {
        std::ranges::copy(d_, Genome::writableInternalValues<double>(ind).begin());
        std::ranges::copy(f_, Genome::writableInternalValues<float>(ind).begin());
        std::ranges::copy(i_, Genome::writableInternalValues<std::int32_t>(ind).begin());
        std::ranges::copy(b_, Genome::writableInternalValues<bool>(ind).begin());
        scratch.copyPodsFrom(scratch_);
    }

private:
    std::vector<double> d_;
    std::vector<float> f_;
    std::vector<std::int32_t> i_;
    std::vector<std::uint8_t> b_;
    Genome::GAuxiliaryStore scratch_; ///< Its data blocks alone
};
} /* namespace Detail */

/******************************************************************************/
/**
 * @brief The OA-side replacement for GGenome::adapt(): runs the data-oriented adaption
 * kernels over an individual inside the same "guarantee a change, then a valid solution" retry loop the
 * individual's adapt() used, but driven by the OA-owned config and an RNG proxy leased from the
 * process-global Gem::Hap::randomLeasePool() (the candidate holds no RNG of its own).
 *
 * Mirrors GGenome::adapt() exactly: the inner loop retries customAdaptions (here:
 * runAdaptionKernels) until at least one value changed or max_unsuccessful_adaptions is exceeded; the
 * outer loop retries until the individual fulfils its constraints or max_retries_until_valid is
 * exceeded. Each retry starts again from the values and the adaption state the individual came with, so
 * that a child lies as far from its parent as the step widths say (resampling: N. Hansen, "The CMA
 * Evolution Strategy: A Tutorial", arXiv:1604.00772, section B.5). Marks the individual due for
 * processing iff the last retry changed it, records the count of its adaptions on the individual, and
 * returns it. An individual none of whose groups can be adapted (all fixed, or every adaptor with the
 * mode NEVER or the probability 0) is left as it is, with the count 0. Touches only this individual's
 * values + aux state + its thread-scoped RNG lease, so it composes with the EA's parallel adaptChildren_.
 */
inline std::size_t adaptIndividual(
    Genome::GGenome &ind,
    Genome::GAuxiliaryStore &scratch,
    const GAdaptionConfig &cfg
) {
    // Without a group to adapt every sweep is empty: the retries would repeat it up to their limit,
    // without end when the number of unsuccessful adaptions is unlimited
    if(not Detail::anyGroupAdapts(scratch, cfg)) {
        scratch.setNAdaptions(0);
        return 0;
    }

    //! [hap-lease-idiom]
    // The candidate holds no RNG of its own -- lease a proxy for the duration of this
    // adaption. The lease is thread-scoped, so this composes with the EA's parallel
    // adaptChildren_.
    const auto lease = Gem::Hap::randomLeasePool().acquire();
    Gem::Hap::GRandomBase &gr = *lease;
    //! [hap-lease-idiom]

    const std::size_t max_unsuccessful = cfg.maxUnsuccessfulAdaptions();
    const std::size_t max_retries = cfg.maxRetriesUntilValid();

    std::size_t n_adaption_attempts = 0;
    std::size_t n_adaptions = 0; // since the last start from the values the individual came with
    std::size_t n_invalid_adaptions = 0;

    // Without a constraint the first adaption is valid, and nothing has to be kept
    std::optional<Detail::GBeforeAdaption> before;
    if(ind.policy()->hasConstraint() && max_retries > 0) {
        before.emplace(ind, scratch);
    }

    do {
        if(before && n_invalid_adaptions > 0) {
            before->restore(ind, scratch);
            n_adaptions = 0;
        }
        // Make sure at least one modification is performed (max_unsuccessful 0: without a limit).
        // A self-adapted probability may become 0 meanwhile, which ends every chance of a change
        std::size_t n_of_sweep = 0;
        do {
            n_of_sweep = runAdaptionKernels(ind, scratch, cfg, gr);
            n_adaptions += n_of_sweep;
        }
        while(n_of_sweep == 0 &&
              (max_unsuccessful == 0 || ++n_adaption_attempts <= max_unsuccessful) &&
              Detail::anyGroupAdapts(scratch, cfg));
    }
    while(not(ind.checkConstraints() <= 1.) && ++n_invalid_adaptions <= max_retries);

    if(n_adaptions > 0) {
        ind.mark_as_due_for_processing();
    }
    scratch.setNAdaptions(n_adaptions);
    return n_adaptions;
}

/******************************************************************************/
/**
 * @brief Resets an individual's per-group adaption state to the config's seed values (the stall-reset):
 * every record of every adaptor kind and channel the config uses gets the start values of its group
 * @param scratch The auxiliary store of the individual
 * @param cfg The configuration
 */
void resetAdaptionState(Genome::GAuxiliaryStore &scratch, const GAdaptionConfig &cfg);

/******************************************************************************/
/**
 * @brief Reads the current sigma of every Gauss group of one value channel (double, float or int32)
 * from an OA-owned adaption-state store (the slot's scratch), for the pluggable monitors. The sigmas
 * are returned as double, in the order of the channel's Gauss groups. An individual detached from its
 * slot (a transport copy or a standalone individual) carries no adaption state, and nothing is read
 * for it. The bool channel has no Gauss adaption and is refused.
 *
 * @param scratch The auxiliary store of the individual
 * @param cfg The configuration, for the channel's groups
 * @param channel The value channel
 * @return The sigmas of the channel's Gauss groups
 */
inline std::vector<double> readAdaptionSigmas(
    const Genome::GAuxiliaryStore &scratch,
    const GAdaptionConfig &cfg,
    Genome::ChannelTag channel
) {
    using namespace Gem::Geneva::Genome;
    std::vector<double> out;
    const auto read = [&]<typename T>(const std::vector<GroupSpec<T>> &groups, AuxKey key) {
        using state_type = GaussState<adaption_fp_t<T>>;
        if(not scratch.hasAux(key)) {
            return;
        }
        std::span<const state_type> const states = scratch.metaRecords<state_type>(key);
        for(std::size_t gi = 0; gi < groups.size(); ++gi) {
            if(groups[gi].has_gauss) {
                out.push_back(static_cast<double>(states[gi].sigma));
            }
        }
    };
    switch(channel) {
    case ChannelTag::DOUBLE:
        read(cfg.doubleGroups(), AUX_KEY_GAUSS_DOUBLE);
        break;
    case ChannelTag::FLOAT:
        read(cfg.floatGroups(), AUX_KEY_GAUSS_FLOAT);
        break;
    case ChannelTag::INT32:
        read(cfg.int32Groups(), AUX_KEY_GAUSS_INT);
        break;
    case ChannelTag::BOOL:
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "readAdaptionSigmas(): the bool channel has no Gauss adaption, and so no sigma"
            << '\n'
        );
    }
    return out;
}

/******************************************************************************/
/**
 * @brief The convenience factory for an OA-owned adaption config, built from a representative genome so it
 * describes exactly the groups that exist. The genome (structure-only) supplies the group SKELETON, and the
 * caller authors the adaptors onto the returned config via its fluent API (cfg.groupDouble(i).gauss(...) /
 * cfg.forLabel(...).gauss(...)). It is an oa-side factory because GAdaptionConfig lives in geneva/oa/ while
 * GGenomeBuilder lives in geneva/genome/ (oa depends on ind, not the reverse).
 */
[[nodiscard]] inline GAdaptionConfig makeAdaptionConfig(const Genome::GGenome &genome) {
    return GAdaptionConfig(genome);
}

/******************************************************************************/
/**
 * @brief The adaption configuration an adapting algorithm derives from a genome when it was given
 * none: a Gauss adaptor on every floating-point group, an integer Gauss adaptor on every int32 group
 * and a flip adaptor on every bool group, with the given numbers (the library defaults unless
 * given; a caller with a recipe of its own, the post-optimizer, passes others). A group the genome
 * marks AdaptionMode::NEVER keeps its mark and is not adapted. An adaption probability left automatic
 * follows the type of the group (GaussSettings, FlipSettings). This is the one recipe of a
 * configuration derived from the genome alone.
 *
 * @param genome The genome whose groups the configuration describes
 * @param gauss The numbers of the Gauss adaptors (floating-point and int32 groups)
 * @param flip The numbers of the flip adaptors (bool groups)
 * @return A configuration with an adaptor on every group
 */
[[nodiscard]] inline GAdaptionConfig defaultAdaptionConfig(
    const Genome::GGenome &genome,
    const GaussSettings &gauss = {},
    const FlipSettings &flip = {}
) {
    auto cfg = makeAdaptionConfig(genome);
    for(std::size_t i = 0; i < cfg.doubleGroups().size(); ++i) {
        cfg.groupDouble(i).gauss(gauss);
    }
    for(std::size_t i = 0; i < cfg.floatGroups().size(); ++i) {
        cfg.groupFloat(i).gauss(gauss);
    }
    for(std::size_t i = 0; i < cfg.int32Groups().size(); ++i) {
        cfg.groupInt32(i).int32Gauss(gauss);
    }
    for(std::size_t i = 0; i < cfg.boolGroups().size(); ++i) {
        cfg.groupBool(i).flip(flip);
    }
    return cfg;
}

/******************************************************************************/
/**
 * @brief Overwrites the current per-group sigma of EVERY Gauss group (double + float channels) in one
 * scratch store with a single global value. Used by the global-σ step controllers (ONE_FIFTH / CSA),
 * which own a single search-distribution sigma and push it into every group's state each generation so
 * the next adaption uses it. A no-op for channels with no installed Gauss block. The bi-Gauss sigmas are
 * intentionally left alone (the global-σ controllers operate on the single-Gauss path).
 *
 * @param scratch The per-individual auxiliary store whose Gauss state blocks are overwritten.
 * @param cfg The shared adaption config supplying the per-channel group specs.
 * @param global_sigma The global sigma to write into every Gauss group's state.
 */
inline void writeGlobalSigma(
    Genome::GAuxiliaryStore &scratch,
    const GAdaptionConfig &cfg,
    double global_sigma
) {
    using namespace Gem::Geneva::Genome;
    const auto write = [&]<typename T>(const std::vector<GroupSpec<T>> &groups, AuxKey key) {
        if(not scratch.hasAux(key)) {
            return;
        }
        std::span<GaussState<T>> const st = scratch.metaRecords<GaussState<T>>(key);
        for(std::size_t gi = 0; gi < groups.size(); ++gi) {
            if(groups[gi].has_gauss) {
                st[gi].sigma = static_cast<T>(global_sigma);
            }
        }
    };
    write(cfg.doubleGroups(), AUX_KEY_GAUSS_DOUBLE);
    write(cfg.floatGroups(), AUX_KEY_GAUSS_FLOAT);
}

/******************************************************************************/

/**
 * @brief The intermediate recombination of sigma, group by group: each child's sigma in Gauss group
 * i (double + float channels) becomes the mean of the parents' sigmas in group i, clamped to group
 * i's [min_sigma, max_sigma]. Groups with different bands (e.g. coordinates and radii) thus keep
 * their own sigmas. A parent or child without a channel's Gauss block is left out; the int Gauss
 * and the bi-Gauss sigmas are left alone.
 *
 * @param parents The individuals whose sigmas are averaged.
 * @param children The individuals whose sigmas are overwritten.
 * @param cfg The shared adaption config supplying the per-channel group specs.
 */
inline void recombineSigmaPerGroup(
    std::span<const std::unique_ptr<Genome::GGenome>> parents,
    std::span<const std::unique_ptr<Genome::GGenome>> children,
    const GAdaptionConfig &cfg
) {
    using namespace Gem::Geneva::Genome;

    const auto recombine_channel =
        [&]<typename T>(const std::vector<GroupSpec<T>> &groups, AuxKey key) {
            using state_type = GaussState<adaption_fp_t<T>>;
            std::vector<double> sum(groups.size(), 0.);
            std::size_t n_parents = 0;
            for(const auto &parent : parents) {
                if(not parent->scratch().hasAux(key)) {
                    continue;
                }
                std::span<const state_type> const st =
                    parent->scratch().metaRecords<state_type>(key);
                for(std::size_t gi = 0; gi < groups.size(); ++gi) {
                    sum[gi] += groups[gi].has_gauss ? static_cast<double>(st[gi].sigma) : 0.;
                }
                ++n_parents;
            }
            for(const auto &child : children) {
                if(n_parents == 0 || not child->scratch().hasAux(key)) {
                    continue;
                }
                std::span<state_type> const st = child->scratch().metaRecords<state_type>(key);
                for(std::size_t gi = 0; gi < groups.size(); ++gi) {
                    if(groups[gi].has_gauss) {
                        st[gi].sigma =
                            static_cast<adaption_fp_t<T>>(sum[gi] / static_cast<double>(n_parents));
                        Gem::Common::enforceRangeConstraint(
                            st[gi].sigma,
                            groups[gi].gauss.min_sigma,
                            groups[gi].gauss.max_sigma,
                            "recombineSigmaPerGroup()"
                        );
                    }
                }
            }
        };

    recombine_channel(cfg.doubleGroups(), AUX_KEY_GAUSS_DOUBLE);
    recombine_channel(cfg.floatGroups(), AUX_KEY_GAUSS_FLOAT);
}

/******************************************************************************/
/**
 * @brief Reads back one representative per-group sigma from a scratch store (the first installed Gauss
 * group, double channel preferred, else float). Used by the global-σ controllers to recover the seed
 * sigma at setup. Returns the fallback when no Gauss state is present.
 *
 * @param scratch The per-individual auxiliary store to read from.
 * @param cfg The shared adaption config supplying the per-channel group specs.
 * @param fallback The value returned when no Gauss state is installed.
 * @return The first installed Gauss group's current sigma, or @p fallback.
 */
inline double readRepresentativeSigma(
    const Genome::GAuxiliaryStore &scratch,
    const GAdaptionConfig &cfg,
    double fallback
) {
    using namespace Gem::Geneva::Genome;
    // The sigma of the first Gauss group of a channel, if the channel has an installed block
    const auto first = [&]<typename T>(const std::vector<GroupSpec<T>> &groups, AuxKey key)
        -> std::optional<double> {
        const auto g = std::ranges::find_if(groups, &GroupSpec<T>::has_gauss);
        if(not scratch.hasAux(key) or g == groups.end()) {
            return std::nullopt;
        }
        const auto gi = static_cast<std::size_t>(std::distance(groups.begin(), g));
        return static_cast<double>(scratch.metaRecords<GaussState<T>>(key)[gi].sigma);
    };
    return first(cfg.doubleGroups(), AUX_KEY_GAUSS_DOUBLE)
        .or_else([&] { return first(cfg.floatGroups(), AUX_KEY_GAUSS_FLOAT); })
        .value_or(fallback);
}

/******************************************************************************/
/**
 * @brief Reads back one representative per-group MAXIMUM sigma from the adaption config (the first
 * installed Gauss group, double channel preferred, else float). Used by the global-σ step controllers
 * (ONE_FIFTH / CSA) to clamp the single global sigma to the authored per-group band rather than to a
 * hard-coded constant: in the normalized coordinate model sigma is a fraction of the parameter range,
 * so max_sigma is the meaningful ceiling. Returns the fallback when no Gauss group is installed.
 *
 * @param cfg The shared adaption config supplying the per-channel group specs.
 * @param fallback The value returned when no Gauss group is installed.
 * @return The first installed Gauss group's authored max_sigma, or @p fallback.
 */
inline double readRepresentativeMaxSigma(const GAdaptionConfig &cfg, double fallback) {
    using namespace Gem::Geneva::Genome;
    // The max_sigma of the first Gauss group of a channel
    const auto first =
        []<typename T>(const std::vector<GroupSpec<T>> &groups) -> std::optional<double> {
        const auto g = std::ranges::find_if(groups, &GroupSpec<T>::has_gauss);
        return g == groups.end() ? std::nullopt
                                 : std::optional<double>(static_cast<double>(g->gauss.max_sigma));
    };
    return first(cfg.doubleGroups())
        .or_else([&] { return first(cfg.floatGroups()); })
        .value_or(fallback);
}

/******************************************************************************/
/**
 * @brief A small RAII helper that gives a single, slot-less individual its own adaption scratch + config
 * so the data-oriented adaption can be driven outside an optimization algorithm (test individuals'
 * modify hooks, standalone perturbation loops, serialization benchmarks). Construct once with the
 * individual's authored OA-owned config and call adapt() repeatedly to preserve sigma self-adaptation
 * across iterations. The config is validated against the genome's structure, must give every active
 * group an adaptor (as an adapting algorithm demands) and is copied (its base data is all the
 * data-oriented adaption needs). An automatic self-adaption rate is DEFAULT_SIGMA_SIGMA here.
 */
// clang-format off
//! [adaptors-standalone]
class GStandaloneAdaptor {
public:
    GStandaloneAdaptor(const Genome::GGenome &ind, GAdaptionConfig cfg);

    std::size_t adapt(Genome::GGenome &ind) {
        return adaptIndividual(ind, scratch_, cfg_);
    }

private:
    Genome::GAuxiliaryStore scratch_;
    GAdaptionConfig cfg_;
};
//! [adaptors-standalone]
// clang-format on

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
