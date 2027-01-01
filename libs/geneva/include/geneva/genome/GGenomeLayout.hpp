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
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vector>

// Geneva headers go here
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GMemberReflectionT.hpp"     // makeMember: the layout's member list
#include "common/concurrency/GContentId.hpp" // LayoutId, GContentHasher128
#include "common/concurrency/GLoadOnceCellT.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GAdaptionKernels.hpp"

namespace Gem::Weft {
struct GAccess; // reaches the private serialize() of the layout's structs
} // namespace Gem::Weft

namespace Gem::Geneva::Genome {

class GGenomeLayout;

/******************************************************************************/
/**
 * The adaption floating-point type for a parameter type: double parameters adapt in double, float
 * parameters in float, everything else (int / bool) carries a double-typed Gauss config that simply
 * stays unused (those channels are mutated by flip adaptors). The trait is defined locally so the
 * layout (in geneva/genome/) stays self-contained.
 *
 * @tparam T The parameter type whose adaption floating-point type is being selected.
 */
template <typename T>
using adaption_fp_t = std::conditional_t<std::is_same_v<T, float>, float, double>;

/******************************************************************************/
/**
 * The reflecting fold, a free function over (val, lo, hi). It maps an unbounded internal value into the
 * half-open external range [lo, hi). Computed in long double to keep the double behaviour bit-for-bit.
 * NaN / infinity are rejected unconditionally (they would silently corrupt the range comparison and
 * every value derived from them).
 *
 * @tparam T The floating-point value type (double or float).
 * @param val The unbounded internal value to fold into range.
 * @param lo The lower (inclusive) boundary of the external range.
 * @param hi The upper (exclusive) boundary of the external range.
 * @return The folded value in the half-open range [lo, hi); lo if the range is collapsed (hi <= lo).
 * @throw GException if val is NaN or infinite.
 */
template <typename T>
T foldConstrainedFP(const T &val, const T &lo, const T &hi) {
    if(std::isnan(val) || std::isinf(val)) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "val is " << (std::isnan(val) ? "NaN" : "infinite") << '\n'
        );
    }

    // A FROZEN parameter has lo == hi (a user may fix a parameter by setting equal bounds). The fold
    // interval [lo, hi) is then empty and the region computation below would divide by (upper - lower) == 0.
    // The only meaningful value of a collapsed range is that single point, so return it directly.
    if(hi <= lo) {
        return lo;
    }

    const auto local_val = Gem::Common::narrow<long double>(val);
    const auto lower = Gem::Common::narrow<long double>(lo);
    const auto upper = Gem::Common::narrow<long double>(hi);

    if(local_val >= lower && local_val < upper) {
        return val;
    }

    // Determine which fold region the value lies in (compare transferFunction.pdf shipped with the
    // tree implementation). floor() is required for correctness with negative values. The number of the
    // region stays a floating-point number: a value far away has one beyond every integer type.
    const long double region = std::floor((local_val - lower) / (upper - lower));

    long double mapping = 0.L;
    if(std::fmod(region, 2.L) == 0.L) {
        // even region (0, 2, ... or a negative even range): ascending
        mapping = local_val - (region * (upper - lower));
    }
    else { // odd region: descending
        mapping = -local_val + ((region - 1.L) * (upper - lower) + 2 * upper);
    }

    T result = Gem::Common::narrow<T>(mapping);

    // The long-double fold lands strictly inside [lo, hi); a narrowing cast can, at low precision,
    // round onto a boundary. Enforce the half-open contract (a no-op for double in practice).
    if(result < lo) {
        result = lo;
    }
    else if(result >= hi) {
        result = std::nextafter(hi, lo);
    }
    return result;
}

/******************************************************************************/
/**
 * The reflecting fold of an integer, a free function over (val, lo, hi). Integer ranges are CLOSED [lo, hi] (both boundaries included), unlike the half-open FP range.
 * A type narrower than 64 bits is folded in std::int64_t: the width of its range (hi - lo + 1) and
 * the shifted values need one bit more than the type has. The result lies in [lo, hi].
 *
 * @tparam T The integer value type.
 * @param val The unbounded internal value to fold into range.
 * @param lo The lower (inclusive) boundary of the closed external range.
 * @param hi The upper (inclusive) boundary of the closed external range.
 * @return The folded value in the closed range [lo, hi].
 */
template <typename T>
T foldConstrainedInt(const T &val, const T &lo, const T &hi) {
    if(val >= lo && val <= hi) {
        return val;
    }

    using wide_type = std::conditional_t<(sizeof(T) < sizeof(std::int64_t)), std::int64_t, T>;
    const wide_type v = val;
    const wide_type l = lo;
    const wide_type h = hi;
    const wide_type value_range = h - l + 1; // both boundaries are included
    wide_type mapping = 0;

    if(v < l) {
        const wide_type n_below = (l - (v + 1)) / value_range;
        mapping = v + (value_range * (n_below + 1));
        if(n_below % 2 == 0) {
            mapping = l + h - mapping; // revert (descending range)
        }
    }
    else { // val > hi
        const wide_type n_above = (v - h - 1) / value_range;
        mapping = v - (value_range * (n_above + 1));
        if(n_above % 2 == 0) {
            mapping = l + h - mapping; // revert (descending range)
        }
    }
    return static_cast<T>(mapping);
}

/******************************************************************************/
// --- Normalized internal coordinate (normalized-genome architecture, §2.1) ---------------------------
// The OA-facing INTERNAL value lives in the centered, width-1 interval [-0.5, 0.5); the user-facing
// EXTERNAL value is an affine image of it (plus, for a bounded parameter, the reflecting fold above).
// With a width-1 interval, scale == (upper - lower) and anchor == (upper + lower) / 2, so internal
// -0.5 maps to `lower` and +0.5 to `upper`. `scale` is the single scale concept of the model, computed
// here from the bounds (ngScale) -- there is no separately stored copy. These helpers are the single
// source of truth for the coordinate transform and back the live read/write path (GGenome). All maps
// compose in long double for a faithful, well-conditioned round-trip even for offset / narrow boxes.

/** @brief external = anchor + u * scale, composed in long double and narrowed back to T. */
template <typename T>
T ngInternalToExternal(const T &u, const T &scale, const T &anchor) {
    const long double x =
        Gem::Common::narrow<long double>(anchor) +
        Gem::Common::narrow<long double>(u) * Gem::Common::narrow<long double>(scale);
    return Gem::Common::narrow<T>(x);
}

/**
 * @brief u = (external - anchor) / scale, composed in long double and narrowed back to T. A collapsed
 * scale (frozen parameter, scale <= 0) maps everything to the interval centre 0.
 */
template <typename T>
T ngExternalToInternal(const T &x, const T &scale, const T &anchor) {
    if(not(scale > T(0))) {
        return T(0);
    }
    const long double u =
        (Gem::Common::narrow<long double>(x) - Gem::Common::narrow<long double>(anchor)) /
        Gem::Common::narrow<long double>(scale);
    return Gem::Common::narrow<T>(u);
}

/**
 * @brief Reflecting fold of an internal value into the canonical interval [-0.5, 0.5). Reuses the
 * single reflection implementation (foldConstrainedFP) -- the centered fold is just a parameterisation.
 */
template <typename T>
T ngFoldInternal(const T &u) {
    return foldConstrainedFP<T>(u, T(-0.5), T(0.5));
}

/**
 * @brief Enforce the half-open [lo, hi) contract on an external value. Necessary because the affine
 * map + narrowing can round a correctly half-open internal value (uf < 0.5) onto the EXCLUSIVE upper
 * bound (e.g. 0.5 + (0.5-eps)*scale -> hi). This is the external-coordinate analogue of the boundary
 * enforcement inside foldConstrainedFP, applied AFTER the affine map so the conditioning benefit of
 * folding in the centered interval is preserved (no re-fold in user coordinates).
 */
template <typename T>
T ngClampHalfOpen(T x, const T &lo, const T &hi) {
    if(hi <= lo) {
        return lo; // frozen / collapsed range
    }
    if(x < lo) {
        return lo;
    }
    if(x >= hi) {
        return std::nextafter(hi, lo);
    }
    return x;
}

/******************************************************************************/
/**
 * The STRUCTURE of one adaption group, as held by the shared genome layout: a contiguous run of values
 * within a single channel that form one group (a group of length 1 mirrors a standalone parameter object;
 * a longer group a collection). This is structure ONLY -- the adaptor configuration (Gauss / bi-Gauss /
 * flip rates and seeds) is NOT here; it lives on the OA-owned GAdaptionConfig (a GroupSpec, below). The
 * layout therefore carries no adaption intent at all, staying a pure, shared, immutable structural
 * descriptor. `active` is structural (whether the group is mutable at all -- false for GParameterHandleT::fixed()), so it
 * stays here and is copied into the config when one is built from the genome. A parameter's natural scale
 * is NOT stored: it is the single `scale` concept of the normalized model, computed on demand from the
 * channel's bounds (ngScale) wherever it is needed -- there is no redundant `range` field.
 */
template <typename T>
struct GroupStructure {
    std::uint32_t start = 0; ///< index of the first value of this group within the channel
    std::uint32_t len = 1;   ///< number of values in this group
    std::int32_t label_id =
        -1; ///< interned label index into GGenomeLayout::labels (-1 = unlabeled)
    bool active =
        true; ///< false ⇔ GParameterHandleT::fixed() (the group is never adapted / mutated)
    std::uint32_t container_id =
        0; ///< the index of the group's container in GGenomeLayout::containers (0: the root)

    /** @brief Field-wise structural equality (part of GGenomeLayout::sameStructure()). */
    bool operator==(const GroupStructure &) const = default;

private:
    // The archive and the layout's content id read the member list
    friend struct Gem::Weft::GAccess;
    friend class GGenomeLayout;

    /**
     * @brief The one list of the group's fields, with their names in an archive: the serializer and
     * the layout's content id read it; equality is the compiler's, over the same fields.
     * @tparam self_type The (const or non-const) deduced type of *this @param self *this
     * @return A tuple of named member references
     */
    template <typename self_type>
    auto members_(this self_type &self) {
        using Gem::Common::makeMember;
        return std::make_tuple(
            makeMember("start", self.start),
            makeMember("len", self.len),
            makeMember("label_id", self.label_id),
            makeMember("active", self.active),
            makeMember("container_id", self.container_id)
        );
    }

    /**
     * @brief (De)serializes every field of the member list.
     * @tparam archive_type The GArchive codec type @param ar The archive
     * @param version The (unused) serialization version number
     */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] unsigned int version) {
        Gem::Common::serializeMembers(ar, members_());
    }
};

/******************************************************************************/
/**
 * One adaption group's full configuration, owned by the OA's GAdaptionConfig (NOT by the genome layout).
 * It carries the group's STRUCTURE (mirrored from the layout's GroupStructure: start / len / label_id /
 * active / container_id) plus the *static* adaption config (rates / bounds / mode) and the *seed* values for the
 * per-individual adaption state (which the OA installs into a slot's auxiliary store). The evolving state
 * itself lives in the store, not here. A GAdaptionConfig is built from a genome (snapshotting the
 * structure) and then authored via its fluent API; the adaptor settings never touch the shared layout.
 */
template <typename T>
struct GroupSpec {
    std::uint32_t start = 0; ///< index of the first value of this group within the channel
    std::uint32_t len = 1;   ///< number of values in this group
    std::int32_t label_id =
        -1;             ///< interned label index into GGenomeLayout::labels (-1 = unlabeled)
    bool active = true; ///< false ⇔ fixed in the builder or AdaptionMode::NEVER (never adapted)
    std::uint32_t container_id = 0; ///< index into GGenomeLayout::containers (0: the root)
    bool has_gauss = false;         ///< whether a Gauss adaptor is configured (FP groups only)
    GaussConfig<adaption_fp_t<T>> gauss{}; ///< the static Gauss configuration (valid iff has_gauss)
    adaption_fp_t<T> start_sigma =
        adaption_fp_t<T>(1); ///< GaussState sigma seed + updateOnStall reset target
    adaption_fp_t<T> start_ad_prob =
        adaption_fp_t<T>(1); ///< Gauss/BiGauss/Flip ad_prob seed + reset target

    // Bi-gaussian alternative (FP groups only): mutually exclusive with has_gauss for the same group.
    bool has_bigauss = false; ///< whether a bi-gaussian adaptor is configured (FP groups only)
    BiGaussConfig<adaption_fp_t<T>>
        bigauss{}; ///< the static bi-gaussian configuration (valid iff has_bigauss)
    adaption_fp_t<T> start_sigma1 =
        adaption_fp_t<T>(1); ///< BiGaussState sigma1 seed + reset target
    adaption_fp_t<T> start_sigma2 =
        adaption_fp_t<T>(1); ///< BiGaussState sigma2 seed + reset target
    adaption_fp_t<T> start_delta =
        adaption_fp_t<T>(0.5); ///< BiGaussState delta seed + reset target

    // Flip adaptor (int32 / bool groups only).
    bool has_flip = false; ///< whether a flip adaptor is configured (int / bool groups only)
    FlipConfig flip{};     ///< the static flip configuration (valid iff has_flip)

    // The self-adaption rates left automatic when the adaptor was authored: the adapting algorithm
    // writes their numbers into gauss / bigauss when it adopts the configuration; a given rate is
    // used as written.
    bool sigma_sigma_automatic =
        false; ///< gauss.sigma_sigma (Gauss and integer Gauss) is automatic
    bool sigma_sigma1_automatic = false; ///< bigauss.sigma_sigma1 is automatic
    bool sigma_sigma2_automatic = false; ///< bigauss.sigma_sigma2 is automatic
    bool sigma_delta_automatic = false;  ///< bigauss.sigma_delta is automatic
    /// gauss.min_sigma is automatic: an algorithm with one step width for all groups lowers it
    bool min_sigma_automatic = false;
    /// start_ad_prob is automatic: the adapting algorithm writes the one of an int32 or bool group
    bool ad_prob_automatic = false;
    /**
     * min_ad_prob is automatic: the adapting algorithm raises the one of a self-adapting
     * probability
     */
    bool min_ad_prob_automatic = false;

    /** @brief Field-wise equality @return Whether both group configurations are equal */
    bool operator==(const GroupSpec &) const = default;
};

/******************************************************************************/
/**
 * The structural description of one value channel (all parameters of a single type). Per-value: the
 * hard bound [lower, upper], the init range [init_lower, init_upper], a `fold` bit and an active
 * flag; plus the list of adaption groups tiling the channel. Held by the shared GGenomeLayout; the
 * per-individual GGenome only stores the value array and a handle to this.
 *
 * The `fold` bit is the single bounded/unbounded distinction (§2.5):
 *   - fold == true  (bounded): the value folds into the half-open [lower, upper) (FP) / closed [lower,
 *                              upper] (int); an external write out of range throws. The mutation scale
 *                              is the bound width (upper - lower).
 *   - fold == false (unbounded): there is NO hard bound (lower/upper are unused as a constraint); the
 *                              value may roam ℝ. The mutation scale is the init-range width.
 * The init range [init_lower, init_upper] is the random-init region; for a bounded parameter it may
 * be narrower than the bound (a tight start within a wide box) and is the scale only for unbounded
 * parameters (where there is no bound to scale by).
 */
template <typename T>
struct ChannelLayout {
    std::vector<T>
        lower; ///< per value: lower bound (fold floor if folding; unused as a constraint otherwise)
    std::vector<T>
        upper; ///< per value: upper bound (fold ceiling if folding; unused as a constraint otherwise)
    std::vector<T>
        init_lower; ///< per value: lower end of the init range (and the mutation scale for unbounded)
    std::vector<T>
        init_upper; ///< per value: upper end of the init range (and the mutation scale for unbounded)
    std::vector<std::uint8_t>
        fold; ///< per value: 1 ⇔ the value folds into [lower,upper) (bounded); 0 ⇔ unbounded
    std::vector<std::uint8_t> active; ///< per value: mirrors the owning group's active flag (1/0)
    std::vector<GroupStructure<T>>
        groups; ///< contiguous groups tiling [0, size()) -- STRUCTURE only

    /** @brief The number of values in this channel. @return The per-value array length. */
    [[nodiscard]] std::size_t size() const {
        return lower.size();
    }

    /** @brief Exact structural equality: every per-value array and the group vector. */
    bool operator==(const ChannelLayout &) const = default;

private:
    // The archive and the layout's content id read the member list
    friend struct Gem::Weft::GAccess;
    friend class GGenomeLayout;

    /**
     * @brief The one list of the channel's members, with their names in an archive: the serializer
     * and the layout's content id read it; equality is the compiler's, over the same members. The
     * groups come first, since loading the per-value arrays in their compact form needs them.
     * @tparam self_type The (const or non-const) deduced type of *this @param self *this
     * @return A tuple of named member references
     */
    template <typename self_type>
    auto members_(this self_type &self) {
        using Gem::Common::makeMember;
        return std::make_tuple(
            makeMember("groups", self.groups),
            makeMember("lower", self.lower),
            makeMember("upper", self.upper),
            makeMember("init_lower", self.init_lower),
            makeMember("init_upper", self.init_upper),
            makeMember("fold", self.fold),
            makeMember("active", self.active)
        );
    }

    /** @brief Whether a member of the list holds one value per parameter (every one but the groups) */
    template <typename member_type>
    static constexpr bool PER_VALUE =
        not std::is_same_v<std::remove_cvref_t<member_type>, std::vector<GroupStructure<T>>>;

    /**
     * @brief Whether every per-value array is constant within each group (as the builder makes it), so
     * that one value per group describes it.
     * @return true if every group is uniform
     */
    [[nodiscard]] bool groupsUniform() const {
        return std::apply(
            [this](auto const &...m) { return (uniformIn(m.ref) and ...); },
            members_()
        );
    }

    /**
     * @brief Whether one member of the list is constant within each group (the groups themselves are).
     * @param v The member @return true if it is, or if it is the groups
     */
    template <typename member_type>
    [[nodiscard]] bool uniformIn(const member_type &v) const {
        if constexpr(PER_VALUE<member_type>) {
            for(const GroupStructure<T> &g : groups) {
                const std::size_t end = g.start + std::size_t{g.len};
                if(v.size() < end) {
                    return false; // an array too short is written as it is
                }
                for(std::size_t k = g.start + std::size_t{1}; k < end; ++k) {
                    if(not(v[k] == v[g.start])) {
                        return false;
                    }
                }
            }
        }
        return true;
    }

    /**
     * @brief The number of values the groups describe, refusing groups that do not tile [0, n) one
     * after the other (a channel loaded from outside).
     * @return The number of values
     */
    [[nodiscard]] std::size_t tiledSize() const {
        std::size_t end = 0;
        for(std::size_t gi = 0; gi < groups.size(); ++gi) {
            Gem::Common::checkThat(
                groups[gi].start == end and groups[gi].len > 0,
                "The groups of a genome layout's channel do not tile its values: group ",
                gi,
                " starts at ",
                groups[gi].start,
                " with ",
                groups[gi].len,
                " value(s), where value ",
                end,
                " is due"
            );
            end += groups[gi].len;
        }
        return end;
    }

    /**
     * @brief (De)serializes the channel from its member list. When every group is uniform (the normal
     * case) a per-value array is written with one value per group, else in full; the flag `compact`
     * says which. Loading refuses arrays whose sizes do not fit the groups.
     * @tparam archive_type The GArchive codec type @param ar The archive
     * @param version The (unused) serialization version number
     */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] unsigned int version) {
        using Gem::Common::archiveNamed;
        bool compact = false;
        if constexpr(archive_type::is_saving) {
            compact = groupsUniform();
        }
        archiveNamed(ar, "compact", compact);
        const auto one = [&](auto &m) {
            using value_vector = std::remove_cvref_t<decltype(m.ref)>;
            if constexpr(not PER_VALUE<value_vector>) {
                archiveNamed(ar, m.name, m.ref);
            }
            else if constexpr(archive_type::is_saving) {
                if(not compact) {
                    archiveNamed(ar, m.name, m.ref);
                    return;
                }
                value_vector per_group;
                for(const GroupStructure<T> &g : groups) {
                    per_group.push_back(m.ref[g.start]);
                }
                archiveNamed(ar, m.name, per_group);
            }
            else {
                const std::size_t n = tiledSize();
                value_vector stored;
                archiveNamed(ar, m.name, stored);
                Gem::Common::checkThat(
                    stored.size() == (compact ? groups.size() : n),
                    "The array \"",
                    m.name,
                    "\" of a genome layout's channel holds ",
                    stored.size(),
                    " value(s) for ",
                    groups.size(),
                    " group(s) of ",
                    n,
                    " value(s)",
                    compact ? " (one per group)" : ""
                );
                if(not compact) {
                    m.ref = std::move(stored);
                    return;
                }
                m.ref.assign(n, typename value_vector::value_type{});
                for(std::size_t gi = 0; gi < groups.size(); ++gi) {
                    for(std::size_t k = groups[gi].start;
                        k < groups[gi].start + std::size_t{groups[gi].len};
                        ++k) {
                        m.ref[k] = stored[gi];
                    }
                }
            }
        };
        auto members = members_();
        std::apply([&](auto &...m) { (one(m), ...); }, members);
    }
};

/******************************************************************************/
// Per-value scale / anchor for the normalized internal coordinate (§2.1). A bounded parameter is scaled
// by its hard bound [lower, upper); an unbounded one (no hard bound) by its init range
// [init_lower, init_upper). No separate state is stored -- these are computed from the arrays present.

/**
 * @brief The type ngScale() / ngAnchor() compute in: T itself for floating point, std::int64_t for
 * integers (the width of an int32 range and the sum of its bounds need 33 bits).
 */
template <typename T>
using ng_scale_type = std::conditional_t<std::is_integral_v<T>, std::int64_t, T>;

/** @brief The mutation scale of value k: the bound width (folding) or the init-range width (unbounded). */
template <typename T>
ng_scale_type<T> ngScale(ChannelLayout<T> const &ch, std::size_t k) {
    using S = ng_scale_type<T>;
    return ch.fold[k] ? (S(ch.upper[k]) - S(ch.lower[k]))
                      : (S(ch.init_upper[k]) - S(ch.init_lower[k]));
}

/** @brief The anchor (interval centre) of value k, matching ngScale's interval choice. */
template <typename T>
ng_scale_type<T> ngAnchor(ChannelLayout<T> const &ch, std::size_t k) {
    using S = ng_scale_type<T>;
    return ch.fold[k] ? ((S(ch.lower[k]) + S(ch.upper[k])) / S(2))
                      : ((S(ch.init_lower[k]) + S(ch.init_upper[k])) / S(2));
}

/******************************************************************************/
// NOLINTBEGIN(readability-avoid-nested-conditional-operator): a type-selection table, read top down
/** @brief The position of the channel of a type: 0 double, 1 float, 2 int32, 3 bool (4: none) */
template <typename T>
inline constexpr std::size_t CHANNEL_INDEX = std::is_same_v<T, double>       ? 0
                                           : std::is_same_v<T, float>        ? 1
                                           : std::is_same_v<T, std::int32_t> ? 2
                                           : std::is_same_v<T, bool>         ? 3
                                                                             : 4;
// NOLINTEND(readability-avoid-nested-conditional-operator)

/** @brief The name of the value type of a channel, for messages */
template <typename T>
inline constexpr std::string_view CHANNEL_NAME =
    std::array<std::string_view, 4>{"double", "float", "std::int32_t", "bool"}[CHANNEL_INDEX<T>];

/******************************************************************************/
/** @brief Identifies one of the four value channels (used to address a group across channels). */
enum class ChannelTag : std::uint8_t {
    DOUBLE,
    FLOAT,
    INT32,
    BOOL
};

/******************************************************************************/
/** @brief A reference to one adaption group: which channel it lives in + its index within that channel. */
struct GroupRef {
    ChannelTag channel; ///< the value channel the group belongs to
    std::size_t index;  ///< the group's index within that channel's `groups`
};

/******************************************************************************/
/**
 * One named container of a layout's tree: its name and the container that holds it. Containers give
 * the groups of a genome a structure -- the layers of a neural network, say -- that evaluate() reads by
 * path and the adaption file addresses; the algorithms never see it. The table of them is
 * GGenomeLayout::containers, the root at index 0; every other container comes after its parent (so the
 * tree has no cycle), and the children of one container are ordered by their index.
 */
struct ContainerStructure {
    std::string name;         ///< unique among the children of one parent; "" for the root
    std::uint32_t parent = 0; ///< the index of the container that holds it (the root: 0, itself)

    /** @brief Equal names and parents are equal containers. */
    bool operator==(const ContainerStructure &) const = default;

private:
    // The archive and the layout's content id read the member list
    friend struct Gem::Weft::GAccess;
    friend class GGenomeLayout;

    /**
     * @brief The one list of the container's fields, with their names in an archive: the serializer
     * and the layout's content id read it; equality is the compiler's, over the same fields.
     * @tparam self_type The (const or non-const) deduced type of *this @param self *this
     * @return A tuple of named member references
     */
    template <typename self_type>
    auto members_(this self_type &self) {
        using Gem::Common::makeMember;
        return std::make_tuple(makeMember("name", self.name), makeMember("parent", self.parent));
    }

    /**
     * @brief (De)serializes every field of the member list.
     * @tparam archive_type The GArchive codec type @param ar The archive
     * @param version The (unused) serialization version number
     */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] unsigned int version) {
        Gem::Common::serializeMembers(ar, members_());
    }
};

/** @brief The separator of the names in a container's path ("encoder/layer1"). */
inline constexpr char CONTAINER_PATH_SEPARATOR = '/';

/**
 * The path of a container, as the argument of GGenome::parameterValues(): the names from a child of the
 * root down to the container, joined by '/'.
 *
 *     auto const weights = this->parameterValues<double>(Genome::ContainerPath{"hidden"});
 */
struct ContainerPath {
    std::string path; ///< the path, e.g. "encoder/layer1"
};

namespace Detail {

/******************************************************************************/
// The container tree's paths, over the table itself, so that the layout and an adaption configuration
// that copies the table resolve a path the same way. They are the machinery under
// GGenomeLayout::containerId() / containerPath() / groupsInContainer(), which users call. A path names a container by the names on the way
// down from the root, joined by '/' ("encoder/layer1"); the root itself has no path.

/**
 * @brief The index of the container a path names.
 * @param tree The containers, the root at index 0 and every other one after its parent.
 * @param path The names from a child of the root down to the container, joined by '/'.
 * @return The index into @p tree, or nothing if no container has this path (the empty path, which would
 * be the root, included).
 */
[[nodiscard]] inline std::optional<std::uint32_t>
containerIdIn(const std::vector<ContainerStructure> &tree, std::string_view path) {
    if(path.empty()) {
        return std::nullopt;
    }
    std::uint32_t current = 0;
    for(const auto part : std::views::split(path, CONTAINER_PATH_SEPARATOR)) {
        const std::string_view name(part.begin(), part.end());
        std::optional<std::uint32_t> child;
        for(std::size_t k = current + 1; k < tree.size(); ++k) {
            if(tree[k].parent == current and tree[k].name == name) {
                child = static_cast<std::uint32_t>(k);
                break;
            }
        }
        if(not child) {
            return std::nullopt;
        }
        current = *child;
    }
    return current;
}

/**
 * @brief The path of a container.
 * @param tree The containers.
 * @param id The index into @p tree; the root (0) and an index out of range give "".
 * @return The names from a child of the root down to the container, joined by '/'.
 */
[[nodiscard]] inline std::string
containerPathIn(const std::vector<ContainerStructure> &tree, std::uint32_t id) {
    std::vector<std::string_view> names; // the innermost first
    while(id != 0 and id < tree.size()) {
        names.emplace_back(tree[id].name);
        id = tree[id].parent;
    }
    std::string path;
    for(const auto name : names | std::views::reverse) {
        if(not path.empty()) {
            path += CONTAINER_PATH_SEPARATOR;
        }
        path += name;
    }
    return path;
}

/**
 * @brief Per container, whether it lies in the subtree of a container (that container included). One
 * pass suffices, because every container comes after its parent.
 * @param tree The containers.
 * @param id The index of the container whose subtree is asked for.
 * @return One entry per container: 1 inside the subtree, 0 outside (all 0 for an index out of range).
 */
[[nodiscard]] inline std::vector<std::uint8_t>
containerSubtreeIn(const std::vector<ContainerStructure> &tree, std::uint32_t id) {
    std::vector<std::uint8_t> inside(tree.size(), 0);
    if(id >= tree.size()) {
        return inside;
    }
    inside[id] = 1;
    for(std::size_t k = id + 1; k < tree.size(); ++k) {
        inside[k] = inside[tree[k].parent];
    }
    return inside;
}

} // namespace Detail

/******************************************************************************/
/**
 * The 128-bit content id of a genome layout (common's GContentId128): a strong structural hash of the
 * (structure-only) layout.
 * It is the key the transport layer uses to send a layout once and reference it by id thereafter
 * (the layout send-once wire transport). Being a hash of the CONTENT -- not a process-local pointer or counter --
 * it is stable across processes and safe for evolving structure: a layout whose structure changes
 * (e.g. a NEAT-style architecture amendment) hashes to a different id, so it is treated as a new layout
 * automatically, with no "layout changed" signalling. The id is trusted: a peer that already holds a
 * layout of the same id is sent the id alone, and no side compares the two layouts (the receiver has
 * only the id), so a collision of the 128-bit hash would go unnoticed; every structural member enters
 * the hash, so that only such a collision could make two different layouts share an id.
 * GGenomeLayout::sameStructure() is the exact comparison for a caller that holds both layouts.
 */
using LayoutId = Gem::Common::Concurrency::GContentId128;

/******************************************************************************/
namespace Detail {
/**
 * @brief The id of a label: its position in the list of a genome's labels
 * @param labels The labels
 * @param name The label looked for
 * @return Its id, or -1 if the list does not hold it
 */
inline std::int32_t labelIdIn(const std::vector<std::string> &labels, std::string_view name) {
    const auto it = std::ranges::find(labels, name);
    return it == labels.end() ? -1 : static_cast<std::int32_t>(it - labels.begin());
}
} /* namespace Detail */

/******************************************************************************/
/**
 * The shared, immutable per-type structural descriptor of a flat genome (DM §2 metadata). It holds
 * one ChannelLayout per supported value type. A single layout is built once (by GGenomeBuilder, and
 * in turn by a factory) and shared by every individual of a problem via std::shared_ptr<const ...>,
 * so per-individual state is just the value arrays. The layout carries no evolving state; the
 * per-individual, per-group adaption state (sigma, ...) lives in the individual's scratch (GAuxiliaryStore).
 *
 * Optionally, groups carry an interned LABEL: `labels` holds each distinct label string once, and a
 * GroupStructure stores a small integer index into it (GroupStructure::label_id, -1 = unlabeled). Labels are
 * per-GROUP (never per-value) and one-to-many -- a single label can tag many groups (e.g. "position"
 * tags every cx/cy group in an image problem), so a per-label adaption setting applies to all of them
 * while each group keeps its own evolving state. Labels let a (later, OA-owned) adaption config address
 * groups by name; structureless problems carry no labels and address by index.
 *
 * Every group also belongs to exactly one container of a tree (`containers`, ContainerStructure): the root,
 * unless the builder put it into a named container (GGenomeBuilder::addContainer()). The tree is
 * structure only -- evaluate() reads a container's values by its path and the adaption file addresses its
 * groups; the algorithms ignore it.
 */
class GGenomeLayout {
public:
    ChannelLayout<double> d;       ///< the double channel
    ChannelLayout<float> f;        ///< the float channel
    ChannelLayout<std::int32_t> i; ///< the int32 channel
    ChannelLayout<bool> b;         ///< the bool channel

    std::vector<std::string>
        labels; ///< the interned, distinct group-label strings (label_id indexes this)
    std::vector<ContainerStructure> containers{
        ContainerStructure{}
    }; ///< the tree of named containers, the root at index 0 (GroupStructure::container_id indexes it)

private:
    // The non-intrusive serializer reads the member list
    template <class archive_type>
    friend void gem_archive_serialize(archive_type &ar, GGenomeLayout &l);

    /**
     * @brief The one list of the layout's structural members, each with its name in an archive: the
     * serializer, sameStructure() and the content id are derived from it, so none can miss a member.
     * @tparam self_type The (const or non-const) deduced type of *this
     * @param self *this
     * @return A tuple of named member references
     */
    template <typename self_type>
    auto members_(this self_type &self) {
        using Gem::Common::makeMember;
        return std::make_tuple(
            makeMember("d", self.d),
            makeMember("f", self.f),
            makeMember("i", self.i),
            makeMember("b", self.b),
            makeMember("labels", self.labels),
            makeMember("containers", self.containers)
        );
    }

public:
    /***************************************************************************/
    // The special members are the compiler's: every structural member is copied or moved, and the
    // cached content id is not (Cache, below) -- a new or assigned-to layout recomputes it on first
    // use.

    /***************************************************************************/
    /**
     * @brief The layout's 128-bit content id: a strong structural hash, computed once and cached.
     *
     * Two layouts with identical structure (channels, per-value bounds/kind/active, groups, labels and
     * containers)
     * produce the same id; any structural difference produces (with overwhelming probability) a
     * different id. The id is used by the transport layer to send a layout once and reference it by id.
     * Computed lazily and thread-safely on this (immutable) layout, so concurrent first calls are safe.
     *
     * @return A const reference to the cached content id.
     */
    const LayoutId &layoutId() const {
        return cache_.id.getOrCompute([this] { return computeLayoutId(); });
    }

    /**
     * @brief Drops the cached content id and parameter counts (count()), so that the next call
     * recomputes them from the current structure.
     *
     * The structural members (`d`, `f`, `i`, `b`, `labels`, `containers`) are public and therefore mutable from outside;
     * a caller that changes them after layoutId() has already been read must say so with this call, or the
     * layout keeps reporting the id of the structure it used to have. Copy and move assignment and the
     * non-intrusive deserializer do it for their own wholesale replacements. This matters beyond tidiness:
     * the transport's send-once machinery keys a cached layout blob on this id, so a stale id references
     * the wrong layout on the wire.
     *
     * @note Like the underlying cell's reset(), this is a single-threaded lifecycle operation: it must not
     *       race a concurrent layoutId() reader.
     */
    void invalidateId() {
        cache_.id.reset();
        cache_.counts.reset();
    }

    /**
     * @brief The channel of a value type
     * @tparam T double, float, std::int32_t or bool (another type does not compile)
     * @return The channel (const iff *this is const)
     */
    template <typename T, typename self_type>
    [[nodiscard]] auto &channel(this self_type &self) {
        using channel_type = std::
            conditional_t<std::is_const_v<self_type>, const ChannelLayout<T>, ChannelLayout<T>>;
        return std::get<channel_type &>(std::tie(self.d, self.f, self.i, self.b));
    }

    /**
     * @brief The number of parameters of a type that an activity mode selects, computed once for
     * all types and modes and cached beside the content id (invalidateId() drops both)
     * @tparam T double, float, std::int32_t or bool
     * @param am The activity mode
     * @return The number of parameters
     */
    template <typename T>
    [[nodiscard]] std::size_t count(ActivityMode am) const {
        static_assert(CHANNEL_INDEX<T> < 4, "GGenomeLayout::count(): unsupported parameter type");
        auto const &counts = cache_.counts.getOrCompute([this] { return computeCounts(); });
        return counts[CHANNEL_INDEX<T>][static_cast<std::size_t>(am)];
    }

    /**
     * @brief Exact structural equality, for a caller that holds both layouts (where only one is at
     * hand, the content id stands in for it).
     *
     * Compares every structural member (members_()): the per-value arrays and groups of each channel
     * the interned label table and the container tree. Two layouts compare equal iff they are structurally identical.
     *
     * @param o The other layout to compare against.
     * @return true iff the two layouts have identical structure.
     */
    bool sameStructure(const GGenomeLayout &o) const {
        return std::apply(
            [&o](auto const &...mine) {
                return std::apply(
                    [&](auto const &...theirs) { return ((mine.ref == theirs.ref) && ...); },
                    o.members_()
                );
            },
            members_()
        );
    }

    /**
     * @brief Interns a label string, returning its id; an already-present string returns its existing id.
     * @param name The label string to intern.
     * @return The id (index into `labels`) of the interned or pre-existing string.
     */
    std::int32_t internLabel(const std::string &name) {
        const std::int32_t existing = labelId(name);
        if(existing >= 0) {
            return existing;
        }
        labels.push_back(name);
        return static_cast<std::int32_t>(labels.size() - 1);
    }

    /**
     * @brief Resolves a label string to its id, or -1 if it is not interned.
     * @param name The label string to look up.
     * @return The id (index into `labels`) of the string, or -1 if it is not present.
     */
    std::int32_t labelId(std::string_view name) const {
        return Detail::labelIdIn(labels, name);
    }

    /**
     * @brief Resolves a label id to its string; returns "" for -1 / out-of-range.
     * @param id The label id to resolve (index into `labels`).
     * @return A reference to the label string, or a reference to an empty string for -1 / out-of-range.
     */
    const std::string &labelName(std::int32_t id) const {
        static const std::string EMPTY;
        if(id < 0 || static_cast<std::size_t>(id) >= labels.size()) {
            return EMPTY;
        }
        return labels[static_cast<std::size_t>(id)];
    }

    /**
     * @brief Resolves a label string to every group it tags, across all channels (one-to-many).
     * @param name The label string to look up.
     * @return A vector of GroupRef for every group tagged with this label; empty if the label is not interned.
     */
    std::vector<GroupRef> groupsForLabel(const std::string &name) const {
        const std::int32_t id = labelId(name);
        if(id < 0) {
            return {};
        }
        return collectGroups([id](auto const &g) { return g.label_id == id; });
    }

    /***************************************************************************/
    // The container tree (ContainerStructure); a path as for Detail::containerIdIn().

    /**
     * @brief The index of the container a path names.
     * @param path The names from a child of the root down to the container, joined by '/'.
     * @return The index into `containers`, or nothing if no container has this path (the empty path,
     * which would be the root, included).
     */
    [[nodiscard]] std::optional<std::uint32_t> containerId(std::string_view path) const {
        return Detail::containerIdIn(containers, path);
    }

    /**
     * @brief The path of a container.
     * @param id The index into `containers`; the root (0) and an index out of range give "".
     * @return The names from a child of the root down to the container, joined by '/'.
     */
    [[nodiscard]] std::string containerPath(std::uint32_t id) const {
        return Detail::containerPathIn(containers, id);
    }

    /**
     * @brief Every group in the subtree of a container (the container and those it holds, at any
     * depth), across all channels, in channel order and in the order of the groups within a channel.
     * @param path The path of the container.
     * @return The groups; empty if no container has this path.
     */
    [[nodiscard]] std::vector<GroupRef> groupsInContainer(std::string_view path) const {
        const auto id = containerId(path);
        if(not id) {
            return {};
        }
        const std::vector<std::uint8_t> inside = Detail::containerSubtreeIn(containers, *id);
        return collectGroups([&inside](auto const &g) { return inside.at(g.container_id) != 0; });
    }

private:
    /**
     * @brief Every group a predicate selects, across all channels, in channel order and in the
     * order of the groups within a channel
     * @param selects Called with a group's GroupStructure; true selects it
     * @return The groups
     */
    template <typename select_type>
    [[nodiscard]] std::vector<GroupRef> collectGroups(const select_type &selects) const {
        std::vector<GroupRef> out;
        const auto collect = [&](auto const &ch, ChannelTag tag) {
            for(std::size_t gi = 0; gi < ch.groups.size(); ++gi) {
                if(selects(ch.groups[gi])) {
                    out.push_back(GroupRef{.channel = tag, .index = gi});
                }
            }
        };
        collect(d, ChannelTag::DOUBLE);
        collect(f, ChannelTag::FLOAT);
        collect(i, ChannelTag::INT32);
        collect(b, ChannelTag::BOOL);
        return out;
    }

    /**
     * @brief Refuses a container tree the builder could not have made (a layout loaded from the wire or
     * a file): a root with a name or a parent, a parent that does not come before its child, an empty
     * name or one with '/', two children of one container with the same name, a group in a container
     * the layout does not have.
     */
    void checkContainers() const {
        using Gem::Common::checkThat;
        checkThat(not containers.empty(), "The genome layout has no root container");
        checkThat(
            containers[0].name.empty() and containers[0].parent == 0,
            "The root container of the genome layout has a name or a parent"
        );
        std::set<std::pair<std::uint32_t, std::string_view>> siblings; // (parent, name), seen once
        for(std::size_t k = 1; k < containers.size(); ++k) {
            const ContainerStructure &c = containers[k];
            checkThat(
                c.parent < k,
                "Container ",
                k,
                " of the genome layout names the parent ",
                c.parent,
                ", which does not come before it"
            );
            checkThat(
                not c.name.empty(),
                "Container ",
                k,
                " of the genome layout has an empty name"
            );
            checkThat(
                not c.name.contains(CONTAINER_PATH_SEPARATOR),
                "The name \"",
                c.name,
                "\" of container ",
                k,
                " of the genome layout contains '/'"
            );
            checkThat(
                siblings.emplace(c.parent, c.name).second,
                "The name \"",
                c.name,
                "\" appears twice among the children of container ",
                c.parent,
                " of the genome layout"
            );
        }
        const auto check_groups = [this](const auto &ch, const char *type) {
            for(const auto &g : ch.groups) {
                Gem::Common::checkThat(
                    g.container_id < containers.size(),
                    "A ",
                    type,
                    " group of the genome layout belongs to container ",
                    g.container_id,
                    ", which the layout does not have"
                );
            }
        };
        check_groups(d, "double");
        check_groups(f, "float");
        check_groups(i, "int32");
        check_groups(b, "bool");
    }

    /***************************************************************************/
    // Content-id hashing with common's GContentHasher128, over the member lists. Every sequence is
    // length-prefixed, so its boundaries are unambiguous.

    /** @brief The hasher of the content id */
    using content_hasher = Gem::Common::Concurrency::GContentHasher128;

    /**
     * @brief Folds a value into the hasher, by its kind: a number, a string, a sequence (its length,
     * then its elements; an element of std::vector<bool> is read into a plain bool), or a struct of
     * the layout (its member list). So the hash reads the same member lists as the serializers.
     * @tparam V The type of the value @param h The hasher @param v The value
     */
    template <typename V>
    static void hashValue(content_hasher &h, const V &v) {
        if constexpr(std::is_arithmetic_v<V>) {
            h.value<V>(v);
        }
        else if constexpr(std::is_same_v<V, std::string>) {
            h.string(v);
        }
        else if constexpr(requires {
                              typename V::value_type;
                              v.size();
                          }) {
            h.value<std::uint64_t>(v.size());
            for(typename V::value_type const &x : v) {
                hashValue(h, x);
            }
        }
        else {
            std::apply([&h](auto const &...m) { (hashValue(h, m.ref), ...); }, v.members_());
        }
    }

    /**
     * @brief Computes the 128-bit content id over every structural member.
     * @return The freshly computed content id.
     */
    LayoutId computeLayoutId() const {
        content_hasher h;
        hashValue(h, *this);
        return h.id();
    }

    /** @brief The parameter counts [channel: d/f/i/b][activity mode: ALL/ADAPTED/FIXED] */
    using parameter_counts = std::array<std::array<std::size_t, 3>, 4>;

    /**
     * @brief Counts the parameters of every channel by activity mode
     * @return The counts
     */
    parameter_counts computeCounts() const {
        parameter_counts counts{};
        std::apply(
            [&counts](auto const &...ch) {
                std::size_t c = 0;
                ((counts[c++] = {ch.size(), adaptedOf(ch), ch.size() - adaptedOf(ch)}), ...);
            },
            std::tie(d, f, i, b)
        );
        return counts;
    }

    /**
     * @brief The number of active parameters of a channel
     * @param ch The channel @return The number
     */
    template <typename T>
    static std::size_t adaptedOf(ChannelLayout<T> const &ch) {
        return static_cast<std::size_t>(std::ranges::count_if(ch.active, [](std::uint8_t a) {
            return a != 0;
        }));
    }

    /***************************************************************************/
    /**
     * The lazily computed content id and parameter counts. A copy or a move does not carry them
     * (each cell owns a mutex and describes the structure of the object it sits in): a new layout
     * starts with cold cells, and an assigned-to one drops its old values, as it may already have
     * answered for the structure it held before. So the layout's own special members can stay the
     * compiler's.
     */
    struct Cache {
        /** @brief Cold cells. */
        Cache() = default;
        /** @brief A copy starts cold. */
        Cache(const Cache &) noexcept {
        }
        /** @brief A move starts cold. */
        Cache(Cache &&) noexcept {
        }
        /** @brief An assignment drops the cached values. @return *this */
        Cache &operator=(const Cache &) noexcept {
            id.reset();
            counts.reset();
            return *this;
        }
        /** @brief A move assignment drops the cached values. @return *this */
        Cache &operator=(Cache &&) noexcept {
            id.reset();
            counts.reset();
            return *this;
        }
        ~Cache() = default;

        // Mutable because the layout is immutable once shared and its readers are const. Each cell
        // makes the first concurrent computation thread-safe and every later read lock-free.
        mutable Gem::Common::Concurrency::GLoadOnceCellT<LayoutId> id; ///< the content id
        mutable Gem::Common::Concurrency::GLoadOnceCellT<parameter_counts> counts; ///< count()
    };
    Cache cache_; ///< the cached content id and parameter counts
};

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */

/******************************************************************************/
