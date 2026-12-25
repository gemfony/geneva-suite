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
#include "geneva/GNamespaceAliases.hpp" // Genome, for the authors of a problem who start here

// Standard header files go here
#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vector>

// Boost header files go here
#include <boost/json.hpp>

// Geneva headers go here
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GMoveOnlyFunctionT.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GSerializableFunctionObjectT.hpp"
#include "common/GSerializationHelperFunctionsT.hpp" // serialization of std::chrono time_point (GProcessable timing)
#include "courtier/GProcessable.hpp"              // the non-generic processing-lifecycle base
#include "courtier/GTypedProcessableT.hpp"        // the typed half: result store and processors
#include "courtier/GWireProtocolT.hpp"            // the wire-protocol seam (befriended below)
#include "courtier/GWireSerializationContext.hpp" // layout send-once: the wire (de)serialization context
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GAdaptionKernels.hpp"
#include "geneva/genome/GAuxiliaryStore.hpp" // the OA-owned scratch (personality + per-group adaption PODs)
#include "geneva/genome/GConstraint.hpp" // the constraints of the shared policy
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeLayout.hpp"
#include "geneva/genome/GGenomeLayoutSerialization.hpp"
#include "geneva/genome/GIndividualProcessingResult.hpp"
#include "geneva/genome/GProblemPolicy.hpp"
#include "geneva/interface/GRateableI.hpp"
#include "hap/GRandomT.hpp"
#include <random>
#include <ranges>
#include <utility>

namespace Gem::Geneva {
template <typename scalar_type>
class GGenomeMarshallerT; // befriended below
} // namespace Gem::Geneva

namespace Gem::Geneva::Genome {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * The flat-genome representation layer of the individual hierarchy and the non-template concrete cast /
 * signature target the optimization algorithms operate on.
 *
 * GGenome holds the parameter STORAGE: four contiguous, type-homogeneous value arrays (double / float /
 * int32 / bool) plus a handle to a shared, immutable GGenomeLayout that describes their bounds and
 * grouping. The layout is structure only: the adaption configuration lives on the OA-owned
 * GAdaptionConfig. The per-individual, per-group adaption state (Gauss sigma, ...) lives in the OA-owned slot scratch, not in
 * the genome. Because all genome state is generic, a concrete individual adds no extra members and only
 * supplies a constructor (building its genome with GGenomeBuilder + setGenome()) and evaluate();
 * the clone/load/compare/serialize machinery is provided here and reused unchanged via GGenomeT.
 *
 * Value access is genome-agnostic: the public per-type templates (parameterValues<T>() and its
 * siblings) choose the value channel of their type at compile time (if constexpr) and call the
 * templated channel helpers of this class, so the algorithms read and write parameter values
 * without knowing the storage layout. A floating-point parameter is stored in the NORMALIZED
 * INTERNAL coordinate (magnitude ~ 1, confined to [-0.5, 0.5) for a bounded parameter); the
 * user-facing EXTERNAL value is its affine image (normalized-genome architecture, §2). This
 * realizes the two-reader split: the OAs read/write the raw internal value
 * (internalFpValues()/setInternalFpValues() or the internal spans), while the objective function,
 * evaluation marshaller and user inspection read the scaled external value. The fold lives at WRITE
 * time, not read time. Integer parameters are not normalized (§2.7): they keep the closed-range
 * integer fold on read.
 *
 * Feasibility is a concrete operation on the base (GGenome::checkConstraints()), reading this
 * genome's values through the shared GProblemPolicy's constraints -- the genome adds no feasibility hook.
 *
 * As courtier's work item, GGenome derives courtier's GTypedProcessableT (the result store and the
 * pre-/post-processors), not GProcessingContainerT: it supplies its own process(), which adds the
 * steps of an optimization (feasibility, the evaluation policy, multi-criterion fitness).
 *
 * The content of this work item is its genome: every function that writes a value channel or the
 * layout calls beforeContentChange_() before it writes, and a new one does so as well. So a pre- or
 * post-processor that changes the individual is refused under an algorithm that cannot work with
 * changed points (GSubmissionPolicy::content_may_change); otherwise the change is recorded, and the
 * changed individual returns to the server. A derived class that adds data members and lets a
 * processor change them does the same; what no function can see is said at
 * GProcessable::beforeContentChange_().
 */
class GGenome // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Courtier::GTypedProcessableT<GGenome, GIndividualProcessingResult>
  , public Gem::Common::GReflectiveInterfaceBaseT<GGenome, Gem::Common::GCommonInterfaceT<GGenome>>
  , public Interface::GRateableI {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    /**
     * The wire-protocol seam (GGenomeWireProtocol.hpp) writes a returned evaluation onto a live
     * population element, which is exactly what the protected result/validity setters exist for.
     */
    friend struct Gem::Courtier::GWireProtocolT<GGenome>;
    /** Hands out the storage of a channel for writing (beside the class, see there) */
    template <typename par_type>
    friend auto writableInternalValues(GGenome &ind);
    /** The evaluation marshaller copies the containers of its pack plan (copyParameterRangeTo_) */
    template <typename>
    friend class Gem::Geneva::GGenomeMarshallerT;

    /** @brief The typed half this class derives (result store and pre-/post-processors) */
    using typed_base = Gem::Courtier::GTypedProcessableT<GGenome, GIndividualProcessingResult>;

    /**
     * @brief Single declaration of ALL this class's data, feeding the GReflectiveInterfaceBaseT-generated
     * name_()/load_()/compare_() as well as save()/load() below.
     *
     * - the typed base (GTypedProcessableT: the GProcessable lifecycle, the result store and the
     *   pre-/post-processors with their vetoes) rides makeBaseObjectMember<>: serialized and loaded
     *   as a whole, not compared;
     * - the two vetoes are object state and are compared: the base lists them as compare-only
     *   descriptors (vetoMembersForCompare_()), which it serializes and loads itself;
     * - the two plain feasibility members are ordinary makeMember (serialized + loaded + compared);
     * - the shared 1:N policy is state but not per-individual identity (serialized + loaded, not
     *   compared);
     * - the OA scratch is copy-loaded and not compared, and its wire form (serialized on a checkpoint,
     *   omitted on the wire) rides makeWireOmittedPtrMember;
     * - the four value channels are plain members;
     * - the shared structural layout_ is a load-only member (makeLoadOnlyMember): plain-assigned on
     *   load (it is SHARED, not value-copied) and excluded from compare_() (it is problem metadata, not
     *   per-individual identity) and from the folded serialize() -- save()/load() below emit it through
     *   the bespoke send-once wire protocol.
     * @tparam self_type The (const or non-const) deduced type of *this
     * @param self A reference to *this whose members are tied into the tuple
     * @return A tuple of named member references
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::tuple_cat(
            std::make_tuple(
                Gem::Common::makeBaseObjectMember<typed_base>("GTypedProcessableT", self)
            ),
            self.vetoMembersForCompare_(),
            std::make_tuple(
                Gem::Common::makeMember("assigned_iteration_", self.assigned_iteration_),
                Gem::Common::makeMember("validity_level_", self.validity_level_),
                Gem::Common::makeUncomparedMember("policy_", self.policy_),
                Gem::Courtier::makeWireOmittedPtrMember("scratch_", self.scratch_),
                Gem::Common::makeMember("dv_", self.dv_),
                Gem::Common::makeMember("fv_", self.fv_),
                Gem::Common::makeMember("iv_", self.iv_),
                Gem::Common::makeMember("bv_", self.bv_),
                Gem::Common::makeLoadOnlyMember("layout_", self.layout_)
            )
        );
    }

    /**
     * @brief Serialises the genome: every member plus the shared structural layout, the latter either by
     * value (self-contained form) or by content id (transport send-once form), as selected by the active
     * wire-serialisation scope. See the body for the two forms.
     * @tparam archive_type The GArchive codec type
     * @param ar The archive to write the genome into
     * @param version The (unused) serialization version number
     */
    template <typename archive_type>
    void save(archive_type &ar, [[maybe_unused]] const unsigned int version) const {
        using Gem::Common::archiveNamed;
        Gem::Common::serializeMembers(ar, localMembers_());

        const auto *ctx = Gem::Courtier::GWireSerializationScope::current();

        // The layout is shared & immutable in memory; sharing does not survive serialisation. Two wire
        // forms: SELF-CONTAINED (full layout by value, the only form
        // with no active scope -- checkpoint / file) and SEND-ONCE (referenced by content id, shipped to a
        // peer only the first time the id is seen). A leading `layout_interned` tag is self-describing.
        bool interned =
            (ctx != nullptr) && ctx->enabled && ctx->may_intern_blobs && (ctx->registry != nullptr);
        archiveNamed(ar, "layout_interned", interned);
        if(not interned) {
            archiveNamed(ar, "layout_", *layout_);
            return;
        }

        Gem::Courtier::GWireBlobId wid = layout_->layoutId();
        archiveNamed(ar, "blob_id_hi", wid.hi);
        archiveNamed(ar, "blob_id_lo", wid.lo);
        // Cached if new, the peer marked as holding it, and whether it is sent: one step
        bool layout_present =
            ctx->registry->internFor(ctx->peer, wid, [this] { return layoutToWireBlob(*layout_); });
        archiveNamed(ar, "layout_present", layout_present);
        if(layout_present) {
            archiveNamed(ar, "layout_", *layout_);
        }
    }

    /**
     * @brief Restores the genome from an archive: the value channels plus a freshly-owned layout, read
     * either by value or resolved from a content id against the wire registry, following the
     * self-describing tag written by save(). An id this endpoint does not hold makes the load throw.
     * @tparam archive_type The GArchive codec type
     * @param ar The archive to read the genome from
     * @param version The (unused) serialization version number
     */
    template <typename archive_type>
    // NOLINTNEXTLINE(readability-function-size) -- one coherent serialization sweep: the self-describing wire-format tag dispatch (by-value / interned-by-id) must stay in lockstep with save()'s tag order; splitting would scatter tightly coupled archive-decode branches
    void load(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        using Gem::Common::archiveNamed;
        Gem::Common::serializeMembers(ar, localMembers_());

        bool interned = false;
        archiveNamed(ar, "layout_interned", interned);
        if(not interned) {
            auto fresh = std::make_shared<GGenomeLayout>();
            archiveNamed(ar, "layout_", *fresh);
            this->setLayout(std::move(fresh));
            return;
        }

        Gem::Courtier::GWireBlobId wid{};
        archiveNamed(ar, "blob_id_hi", wid.hi);
        archiveNamed(ar, "blob_id_lo", wid.lo);
        bool layout_present = false;
        archiveNamed(ar, "layout_present", layout_present);

        const auto *ctx = Gem::Courtier::GWireSerializationScope::current();
        if(layout_present) {
            const auto fresh = std::make_shared<GGenomeLayout>();
            archiveNamed(ar, "layout_", *fresh);
            this->setLayout(fresh);
            if(ctx != nullptr && ctx->registry != nullptr && not ctx->registry->contains(wid)) {
                ctx->registry->set(wid, layoutToWireBlob(*fresh));
            }
            return;
        }

        // A layout this endpoint does not hold cannot be loaded: the load fails, and a client returns
        // the item as failed (the server then sends it every blob in full again).
        auto held = (ctx != nullptr && ctx->registry != nullptr)
                      ? Detail::heldWireLayout(wid, *ctx->registry)
                      : nullptr;
        Gem::Common::checkThat(
            held != nullptr,
            "An id-only layout reference could not be resolved: the layout is not held here."
        );
        this->setLayout(std::move(held));
    }

    /**
     * @brief The single (de)serialization entry point, split by direction on the GArchive codec's
     * compile-time direction, routing to save()/load().
     * @tparam archive_type The GArchive codec type
     * @param ar The archive to read from / write to
     * @param version The serialization format version, forwarded to the split
     */
    template <typename archive_type>
    void serialize(archive_type &ar, const unsigned int version) {
        if constexpr(archive_type::is_saving) {
            save(ar, version);
        }
        else {
            load(ar, version);
        }
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceBaseT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GGenome";

    GGenome();
    GGenome(GGenome const &cp);
    ~GGenome() override = default;

    /**
     * @brief Un-hide the inherited public load(const T &), which the
     * split-member load(archive_type&, unsigned) below would otherwise hide by name.
     */
    using Gem::Common::GCommonInterfaceT<GGenome>::load;

    /** @brief Installs the value arrays + shared layout produced by a GGenomeBuilder. */
    void setGenome(GGenomeData const &g);

    /**
     * @brief Direct, shared access to the structural layout (problem metadata).
     * @return A shared handle to the immutable layout describing bounds, grouping and adaption config
     */
    [[nodiscard]] std::shared_ptr<const GGenomeLayout> layout() const noexcept {
        return layout_;
    }

    /***************************************************************************/
    // Read access to the raw INTERNAL (normalized) value arrays, one accessor per channel. Who writes
    // them in place (the OA-owned adaption kernels) asks writableInternalValues(), beside the class.

    /** @brief @return A read-only span over the raw internal double channel */
    [[nodiscard]] std::span<const double> internalDoubleValues() const noexcept {
        return dv_;
    }
    /** @brief @return A read-only span over the raw internal float channel */
    [[nodiscard]] std::span<const float> internalFloatValues() const noexcept {
        return fv_;
    }
    /** @brief @return A read-only span over the raw internal int32 channel */
    [[nodiscard]] std::span<const std::int32_t> internalInt32Values() const noexcept {
        return iv_;
    }
    /** @brief @return A read-only span over the raw internal bool channel, bytes 1/0 */
    [[nodiscard]] std::span<const std::uint8_t> internalBoolValues() const noexcept {
        return bv_;
    }

    /***************************************************************************/
    // The copy into a caller's buffer without allocation (the evaluation marshallers' hot path).

    /**
     * @brief Writes the external values of the par_type channel into a caller buffer, without allocating.
     * @tparam par_type The parameter value type (double, float or std::int32_t)
     * @param dst The destination buffer, at least countParameters<par_type>(am) values long
     * @param am The activity mode selecting which parameters are written
     * @return The number of values written into dst
     * @throws GException if dst is shorter than the number of values (nothing is written)
     */
    // Not [[nodiscard]]: the write into dst is its purpose; the count is for callers that need it
    // NOLINTBEGIN(modernize-use-nodiscard)
    template <typename par_type>
    std::size_t
    copyParameterValuesTo(std::span<par_type> dst, ActivityMode am = ActivityMode::ALL) const {
        Gem::Common::checkThat(
            dst.size() >= countParameters<par_type>(am),
            "copyParameterValuesTo(): a buffer of ",
            dst.size(),
            " values for ",
            countParameters<par_type>(am),
            " ",
            CHANNEL_NAME<par_type>,
            " parameter(s)"
        );
        return copyParameterValuesToImpl<par_type>(
            dst.data(),
            channelLayout<par_type>(),
            channelStore<par_type>(),
            am
        );
    }
    // NOLINTEND(modernize-use-nodiscard)

    /** @brief Adaption-time write-fold (§2.2): folds every bounded value back into range (FP + int32). */
    void foldConstrainedValuesInPlace() {
        this->beforeContentChange_("foldConstrainedValuesInPlace()");
        foldChannelInPlace<double>(layout_->d, dv_);
        foldChannelInPlace<float>(layout_->f, fv_);
        foldChannelInPlace<std::int32_t>(layout_->i, iv_);
    }

    /***************************************************************************/
    // Algorithm-facing genome operations.

    /** @brief Transformation of the individual's parameters into a JSON object. */
    [[nodiscard]] virtual boost::json::object toJSON() const;

    /**
     * @brief Perform a cross-over operation between this genome and another (a GGenome): a copy of
     * this genome takes the tail of each value channel of the other (crossOverInPlace()).
     *
     * A channel in which the two genomes hold a different number of values is not crossed: the copy
     * keeps its own values there, without a message.
     */
    [[nodiscard]] std::unique_ptr<GGenome> crossOverWith(GGenome const &cp_base) const;

    /**
     * @brief Cross-over in place: this genome takes the tail of each value channel of another (the one
     * point at which cross-over is customized; crossOverWith() uses it too). An override calls
     * beforeContentChange_() before it writes.
     */
    virtual void crossOverInPlace(GGenome const &other);

    /**
     * @brief Takes over the parameters and the raw fitness of another GGenome, all or nothing. An
     * override calls beforeContentChange_() of this genome and of @p cp before it writes.
     */
    virtual void cannibalize(GGenome &cp);

    /**
     * @brief Absorbs the parameter values and the shared structural layout of @p src into this genome,
     * in place (no relocation), leaving this genome's results, lifecycle and OA scratch alone.
     *
     * The genome-half counterpart of absorbResultsFrom(): a worker that MODIFIED its copy returns the
     * whole individual, and the server writes those parameters into the population element it already
     * holds rather than swapping the element out (its address is load-bearing).
     * @param src The returned genome supplying the parameter values + layout
     */
    void absorbGenomeFrom(const GGenome &src) {
        this->beforeContentChange_("absorbGenomeFrom()");
        dv_ = src.dv_;
        fv_ = src.fv_;
        iv_ = src.iv_;
        bv_ = src.bv_;
        // The layout is shared by the population, and a returned copy of the same layout is not
        // installed: that would de-share it for this one element (costing both memory and the
        // send-once id sharing that the shared handle buys). A processor that gave the individual
        // another layout changed its structure, and the values belong to that one.
        if(src.layout_->layoutId() != layout_->layoutId()) {
            this->setLayout(src.layout_);
        }
    }

    /***************************************************************************/
    /**
     * @brief Changes this genome for the standard tests (common/testing/GStandardTests.hpp): its
     * parameter values and its assigned iteration. A genome that adds members calls this function
     * and changes its own.
     * @return Whether the genome was changed (always true)
     */
    bool modifyForTest();

protected:
    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceBaseT base from
    // localMembers_() (the value channels compare/load normally; layout_ is a load-only member: shared
    // on load, excluded from compare_()).
    // serialize() is NOT generated -- save()/load() above keep the bespoke send-once layout wire
    // protocol.

    /**
     * @brief Random initialization of the genome's parameter values. Called by randomInit(), which has
     * called beforeContentChange_(); another caller does so itself.
     */
    virtual bool randomInit_(ActivityMode am);

private:
    /**
     * @brief Writes the external values of the par_type channel's parameters [first, first +
     * dst.size()) into a caller buffer, without allocating: a part of what copyParameterValuesTo()
     * writes with ActivityMode::ALL. The evaluation marshaller copies a container of its pack plan
     * this way; a private member, so that a problem class does not see it on this->.
     * @tparam par_type The parameter value type (double, float or std::int32_t)
     * @param dst The destination buffer; its size is the number of values written
     * @param first The position in the channel of the first value
     * @throws GException if the range reaches beyond the channel (nothing is written)
     */
    template <typename par_type>
    void copyParameterRangeTo_(std::span<par_type> dst, std::size_t first) const {
        auto const &ch = channelLayout<par_type>();
        auto const &store = channelStore<par_type>();
        Gem::Common::checkThat(
            first <= store.size() && dst.size() <= store.size() - first,
            "copyParameterRangeTo_(): the values from ",
            first,
            " to ",
            first + dst.size(),
            " of a channel of ",
            store.size()
        );
        for(std::size_t j = 0; j < dst.size(); ++j) {
            dst[j] = externalValue<par_type>(ch, store[first + j], first + j);
        }
    }

    /**
     * The values setParameterValues<T>() takes: a span, for bool the std::vector<bool> that
     * parameterValues<bool>() returns (a vector of bools is no contiguous array of them).
     */
    template <typename T>
    using input_values_type =
        std::conditional_t<std::is_same_v<T, bool>, std::vector<bool> const &, std::span<const T>>;

    /**
     * @brief Installs a new shared layout (its callers have called beforeContentChange_())
     * @param layout The new shared, immutable layout
     */
    void setLayout(std::shared_ptr<const GGenomeLayout> layout) {
        layout_ = std::move(layout);
    }

    /** @brief Retrieval of a suitable position for cross over inside of a vector. */
    std::size_t getCrossOverPos(std::size_t lower, std::size_t upper);

    /***************************************************************************/
    // Activity / fold helpers (genome-agnostic value mapping).

    /**
     * @brief Whether a value with the given active flag matches the requested activity mode.
     * @param active The per-parameter active flag (non-zero == active)
     * @param am The requested activity mode
     * @return true if the parameter should be included under the given activity mode
     */
    static bool amMatch(std::uint8_t active, ActivityMode am) {
        switch(am) {
        case ActivityMode::ADAPTED:
            return active != 0;
        case ActivityMode::FIXED:
            return active == 0;
        case ActivityMode::ALL:
        default:
            return true;
        }
    }

    /**
     * @brief THE single source of truth for the per-element internal->external map (§2.1).
     * @tparam T The channel's value type (double / float / int32)
     * @param ch The channel layout. @param stored The internally stored value. @param k The index
     * @return The external (user-coordinate) representation of the stored value
     */
    template <typename T>
    static T externalValue(ChannelLayout<T> const &ch, T stored, std::size_t k) {
        if constexpr(std::is_floating_point_v<T>) {
            const T scale = ngScale<T>(ch, k);
            const T anchor = ngAnchor<T>(ch, k);
            if(not ch.fold[k]) {
                return ngInternalToExternal<T>(stored, scale, anchor);
            }
            // Read for every parameter of every evaluation, hence only without NDEBUG
            GEM_DEBUG_CHECK(
                scale <= T(0) || (stored >= T(-0.5) && stored < T(0.5)),
                "Internal coordinate ",
                stored,
                " of bounded parameter ",
                k,
                " is outside [-0.5, 0.5) -- a write path failed to fold."
            );
            return ngClampHalfOpen<T>(
                ngInternalToExternal<T>(stored, scale, anchor),
                ch.lower[k],
                ch.upper[k]
            );
        }
        else {
            if(not ch.fold[k]) {
                return stored;
            }
            return foldConstrainedInt<T>(stored, ch.lower[k], ch.upper[k]);
        }
    }

    /**
     * @brief Refuses an external value outside the bounds of its parameter; a parameter without bounds,
     * or with a range of one value, takes any. An integer's bounds are both included.
     * @tparam T The channel's value type (double, float or std::int32_t)
     * @param ch The channel layout. @param x The external value. @param k The index
     * @param allow_upper_bound Whether a floating-point value exactly on the upper bound is accepted
     */
    template <typename T>
    static void requireInBounds_(
        ChannelLayout<T> const &ch,
        T x,
        std::size_t k,
        bool allow_upper_bound = false
    ) {
        if constexpr(std::is_floating_point_v<T>) {
            if(not ch.fold[k] || ngScale<T>(ch, k) <= T(0)) {
                return;
            }
            const bool below = x < ch.lower[k];
            // Written so that NaN is outside
            const bool above = allow_upper_bound ? not(x <= ch.upper[k]) : not(x < ch.upper[k]);
            if(below || above) {
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "External value " << x << " is outside the "
                    << (allow_upper_bound ? "range [" : "half-open range [") << ch.lower[k] << ", "
                    << ch.upper[k] << (allow_upper_bound ? "]" : ")") << " of bounded parameter "
                    << k << '\n'
                );
            }
        }
        else {
            Gem::Common::checkThat(
                not ch.fold[k] || (x >= ch.lower[k] && x <= ch.upper[k]),
                "External value ",
                x,
                " is outside the range [",
                ch.lower[k],
                ", ",
                ch.upper[k],
                "] of bounded parameter ",
                k
            );
        }
    }

    /**
     * @brief The per-element EXTERNAL->INTERNAL map for a floating-point external write (§2.2), of a
     * value that was checked (requireInBounds_()).
     * @tparam T The floating-point channel's value type (double / float)
     * @param ch The channel layout. @param x The external value. @param k The index
     * @return The normalized internal coordinate to store
     */
    template <std::floating_point T>
    static T externalToInternal(ChannelLayout<T> const &ch, T x, std::size_t k) {
        const T scale = ngScale<T>(ch, k);
        const T anchor = ngAnchor<T>(ch, k);
        if(ch.fold[k]) {
            if(scale <= T(0)) {
                return T(0);
            }
            return ngClampHalfOpen<T>(ngExternalToInternal<T>(x, scale, anchor), T(-0.5), T(0.5));
        }
        return ngExternalToInternal<T>(x, scale, anchor);
    }

    /**
     * @brief The check of an external value and its map into the internal coordinate, for a single write.
     * @tparam T The floating-point channel's value type (double / float)
     * @param ch The channel layout. @param x The external value. @param k The index
     * @param allow_upper_bound Whether a value exactly on the (inclusive) upper bound is accepted
     * @return The normalized internal coordinate to store
     */
    template <std::floating_point T>
    static T externalToInternalChecked(
        ChannelLayout<T> const &ch,
        T x,
        std::size_t k,
        bool allow_upper_bound = false
    ) {
        requireInBounds_<T>(ch, x, k, allow_upper_bound);
        return externalToInternal<T>(ch, x, k);
    }

    /***************************************************************************/
    // Per-type channel helpers -- the templated bodies the public surface forwards to.

    /**
     * @brief Visits the values of a channel that an activity mode selects -- the one loop of the bulk
     * reads and writes of a channel. The activity mode is decided once per channel, not per value: for
     * all parameters (the common case) the loop has no test at all.
     * @tparam visitor_type A callable visit(k, pos) for value k, the pos-th selected value
     * @param n The number of values of the channel. @param active The per-value active flags
     * @param am The activity mode. @param visit The visitor
     * @return The number of values visited
     */
    template <typename visitor_type>
    static std::size_t forSelected(
        std::size_t n,
        std::vector<std::uint8_t> const &active,
        ActivityMode am,
        visitor_type const &visit
    ) {
        if(ActivityMode::ALL == am) {
            for(std::size_t k = 0; k < n; ++k) {
                visit(k, k);
            }
            return n;
        }
        std::size_t pos = 0;
        for(std::size_t k = 0; k < n; ++k) {
            if(amMatch(active[k], am)) {
                visit(k, pos++);
            }
        }
        return pos;
    }

    /**
     * @brief Writes the selected values of a channel, mapped to their external values, into a caller
     * buffer: the one bulk read of a channel. Each value goes through externalValue(), so the result is
     * that of the per-value map, bit for bit.
     * @tparam T The channel's value type. @param dst The destination buffer
     * @param ch The channel layout. @param store The internal value storage. @param am The activity mode
     * @return The number of values written into dst
     */
    template <typename T>
    static std::size_t copyParameterValuesToImpl(
        T *dst,
        ChannelLayout<T> const &ch,
        std::vector<T> const &store,
        ActivityMode am
    ) {
        return forSelected(store.size(), ch.active, am, [&](std::size_t k, std::size_t pos) {
            dst[pos] = externalValue<T>(ch, store[k], k);
        });
    }

    /**
     * @brief Adaption-time write-fold (§2.2): contains every bounded value in the store.
     * @tparam T The channel's value type. @param ch The channel layout. @param store The storage (folded)
     */
    template <typename T>
    static void foldChannelInPlace(ChannelLayout<T> const &ch, std::vector<T> &store) {
        for(std::size_t k = 0; k < store.size(); ++k) {
            if(not ch.fold[k]) {
                continue;
            }
            if constexpr(std::is_floating_point_v<T>) {
                store[k] = ngFoldInternal<T>(store[k]);
            }
            else {
                store[k] = foldConstrainedInt<T>(store[k], ch.lower[k], ch.upper[k]);
            }
        }
    }

    /**
     * @brief Refuses external values of a user that are not finite, NaN or an infinity, for a parameter
     * without bounds; one with bounds refuses them as outside its range. The whole vector is tested
     * first, in a loop without a branch, so that the write itself has no test per value.
     * @tparam T The channel's value type @param in The values, one per selected slot
     * @param ch The channel layout @param am The activity mode
     * @throws GException naming the first such parameter
     */
    template <std::floating_point T>
    static void requireFinite_(std::span<T const> in, ChannelLayout<T> const &ch, ActivityMode am) {
        bool finite = true;
        for(T const x : in) {
            finite &= std::abs(x) <= std::numeric_limits<T>::max();
        }
        if(finite) {
            return;
        }
        forSelected(ch.size(), ch.active, am, [&](std::size_t k, std::size_t pos) {
            Gem::Common::checkThat(
                ch.fold[k] != 0 || std::isfinite(in[pos]),
                "External value ",
                in[pos],
                " of parameter ",
                k,
                " is not a finite number"
            );
        });
    }

    /**
     * @brief Refuses a vector of EXTERNAL values of which one may not be written, before any is: a write is
     * all or nothing.
     * @tparam T The channel's value type. @param in The values, one per selected slot
     * @param ch The channel layout. @param am The activity mode
     * @throws GException naming the first such parameter
     */
    template <typename T>
    static void
    requireWritable_(std::span<T const> in, ChannelLayout<T> const &ch, ActivityMode am) {
        if constexpr(std::is_floating_point_v<T>) {
            requireFinite_<T>(in, ch, am);
        }
        forSelected(ch.size(), ch.active, am, [&](std::size_t k, std::size_t pos) {
            requireInBounds_<T>(ch, in[pos], k);
        });
    }

    /**
     * @brief Writes a vector of EXTERNAL values, checked by requireWritable_(), back into the active slots
     * of a channel (§2.2).
     * @tparam T The channel's value type. @param in The incoming external values, one per selected slot
     * @param ch The channel layout. @param store The storage to update. @param am The activity mode
     */
    template <typename T>
    void assignImpl(
        std::span<T const> in,
        ChannelLayout<T> const &ch,
        std::vector<T> &store,
        ActivityMode am
    ) {
        // The length of in was checked once for the whole channel by the caller (setParameterValues())
        forSelected(store.size(), ch.active, am, [&](std::size_t k, std::size_t pos) {
            if constexpr(std::is_floating_point_v<T>) {
                store[k] = externalToInternal<T>(ch, in[pos], k);
            }
            else {
                store[k] = in[pos];
            }
        });
    }

    /**
     * @brief Appends a channel's active values in their raw INTERNAL representation (§2.3).
     * @tparam T The channel's value type. @param out The vector the values are appended to (each widened
     * to double). @param ch The channel layout. @param store The internal value storage. @param am The
     * activity mode
     */
    template <typename T>
    static void appendInternalValues(
        std::vector<double> &out,
        ChannelLayout<T> const &ch,
        std::vector<T> const &store,
        ActivityMode am
    ) {
        forSelected(store.size(), ch.active, am, [&](std::size_t k, std::size_t) {
            out.push_back(store[k]);
        });
    }

    /**
     * @brief Writes a vector of raw INTERNAL values back into the active slots of an FP channel (§2.2).
     * An algorithm writes here in every iteration, so NaN or an infinity is not looked for: a bounded
     * parameter's fold refuses it, and one without bounds gets there only when the objective falls for ever.
     * @tparam T The FP channel's value type. @param in The incoming internal values
     * @param ch The channel layout. @param store The storage to update. @param am The activity mode
     */
    template <typename T>
    void assignInternalImpl(
        std::span<T const> in,
        ChannelLayout<T> const &ch,
        std::vector<T> &store,
        ActivityMode am
    ) {
        static_assert(std::is_floating_point_v<T>, "the internal write is FP-only");
        forSelected(store.size(), ch.active, am, [&](std::size_t k, std::size_t pos) {
            if(pos >= in.size()) {
                throw std::out_of_range("assignInternalImpl(): fewer values than parameters");
            }
            store[k] = ch.fold[k] ? ngFoldInternal<T>(in[pos]) : in[pos];
        });
    }

    /**
     * @brief Appends the bounds of a channel's selected parameters, an empty optional for a parameter
     * without bounds.
     * @tparam T The channel's value type. @tparam out_type The value type of the bounds appended
     * @param out The bounds, appended to. @param ch The channel layout. @param am The activity mode
     */
    template <typename T, typename out_type>
    static void appendBounds(
        std::vector<std::optional<Bounds<out_type>>> &out,
        ChannelLayout<T> const &ch,
        ActivityMode am
    ) {
        forSelected(ch.size(), ch.active, am, [&](std::size_t k, std::size_t) {
            if(ch.fold[k]) {
                out.push_back(Bounds<out_type>{.lower = ch.lower[k], .upper = ch.upper[k]});
            }
            else {
                out.emplace_back(std::nullopt);
            }
        });
    }

    /***************************************************************************/
    // The bool channel is stored as bytes; these adapt the byte storage to the bool-typed surface.

    /**
     * @brief Collects the active bool parameters from the byte storage.
     * @param am The activity mode. @return The values of the matching bool parameters
     */
    [[nodiscard]] std::vector<bool> boolParameterValues(ActivityMode am) const {
        std::vector<bool> out;
        forSelected(bv_.size(), layout_->b.active, am, [&](std::size_t k, std::size_t) {
            out.push_back(bv_[k] != 0);
        });
        return out;
    }
    /**
     * @brief Writes a bool vector back into the active slots of the byte storage.
     * @param in The incoming bool values. @param am The activity mode
     */
    void assignBool(std::vector<bool> const &in, ActivityMode am) {
        forSelected(bv_.size(), layout_->b.active, am, [&](std::size_t k, std::size_t pos) {
            bv_[k] = in.at(pos) ? static_cast<std::uint8_t>(1) : static_cast<std::uint8_t>(0);
        });
    }

    /***************************************************************************/
    // Random-init channel helpers (the per-channel ADAPTION kernels are OA-owned).

    /** @brief Warns, once per layout, about a start value that the genome holds too coarsely */
    template <typename T>
    void
    warnAboutLostStartValues_(std::vector<T> const &external, std::vector<T> const &internal) const;

    /** @brief Randomly initialises a floating-point channel's active parameters. */
    template <typename T>
    bool randomInitFP(
        std::vector<T> &store,
        ChannelLayout<T> const &ch,
        ActivityMode am,
        Gem::Hap::GRandomBase &gr
    );
    /** @brief Randomly initialises the int32 channel's active parameters. */
    bool randomInitInt(ActivityMode am, Gem::Hap::GRandomBase &gr);
    /** @brief Randomly initialises the bool channel's active parameters. */
    bool randomInitBool(ActivityMode am, Gem::Hap::GRandomBase &gr);

    /***************************************************************************/
    // The channel of a value type, chosen at compile time (normalized-genome architecture, §2). The bool
    // channel is stored as bytes, so the public templates treat it in a branch of its own.

    /**
     * @brief The values of the channel of type T, empty if the genome has none (the generic readers over
     * all channels use it; the public parameterValues() refuses an absent channel).
     * @tparam T The parameter value type. @param am The activity mode. @return The values
     */
    template <typename T>
    [[nodiscard]] std::vector<T> channelValues(ActivityMode am = ActivityMode::ALL) const {
        if constexpr(std::is_same_v<T, bool>) {
            return boolParameterValues(am);
        }
        else {
            // Sized once from the cached count, then filled by the bulk read
            std::vector<T> out(countParameters<T>(am));
            [[maybe_unused]] const std::size_t written =
                copyParameterValuesToImpl<T>(out.data(), channelLayout<T>(), channelStore<T>(), am);
            GEM_DEBUG_CHECK(
                written == out.size(),
                "channelValues(): ",
                written,
                " values for ",
                out.size()
            );
            return out;
        }
    }

    /**
     * @brief The external values of the parameters of type T in the groups a predicate selects, in
     * genome order (the reads by label and by container).
     * @tparam T The parameter value type
     * @param selects Called with a group's index in its channel and its GroupStructure; true selects it
     * @param am The activity mode controlling which parameters are included
     * @return The values
     */
    template <typename T, typename select_type>
    [[nodiscard]] std::vector<T> groupValues(const select_type &selects, ActivityMode am) const {
        std::vector<T> out;
        const auto append = [&](auto const &ch, auto const &value_of) {
            for(std::size_t gi = 0; gi < ch.groups.size(); ++gi) {
                auto const &g = ch.groups[gi];
                if(not selects(gi, g)) {
                    continue;
                }
                for(std::size_t k = g.start; k < g.start + g.len; ++k) {
                    if(amMatch(ch.active[k], am)) {
                        out.push_back(value_of(k));
                    }
                }
            }
        };
        if constexpr(std::is_same_v<T, bool>) {
            append(layout_->b, [&](std::size_t k) { return bv_[k] != 0; });
        }
        else {
            auto const &ch = channelLayout<T>();
            auto const &store = channelStore<T>();
            append(ch, [&](std::size_t k) { return externalValue<T>(ch, store[k], k); });
        }
        return out;
    }

    /**
     * @brief Refuses a container path the layout does not have, naming the paths it has.
     * @param path The path asked for
     */
    [[noreturn]] void throwUnknownContainer(std::string_view path) const;

    /** @brief @tparam T The parameter value type. @return The layout of the channel of type T */
    template <typename T>
    [[nodiscard]] ChannelLayout<T> const &channelLayout() const {
        return layout_->template channel<T>();
    }

    /**
     * @brief @tparam T double, float or std::int32_t. @return The internal storage of the channel of
     * type T (const iff *this is const)
     */
    template <typename T, typename self_type>
    // NOLINTNEXTLINE(cppcoreguidelines-missing-std-forward): self only selects the constness
    auto &channelStore(this self_type &&self) {
        using store_type = std::conditional_t<
            std::is_const_v<std::remove_reference_t<self_type>>,
            const std::vector<T>,
            std::vector<T>>;
        return std::get<store_type &>(std::tie(self.dv_, self.fv_, self.iv_));
    }

    /***************************************************************************/
    // Data: the four contiguous value channels + the shared structural layout.

    std::vector<double> dv_;       ///< the double channel values (internal representation)
    std::vector<float> fv_;        ///< the float channel values (internal representation)
    std::vector<std::int32_t> iv_; ///< the int32 channel values (internal representation)
    std::vector<std::uint8_t> bv_; ///< the bool channel values (1/0)

    /** @brief The shared, immutable structural descriptor (bounds, grouping, labels, containers) */
    std::shared_ptr<const GGenomeLayout> layout_ = std::make_shared<const GGenomeLayout>();

    /***************************************************************************/
    // ---- Processing, evaluation results, fitness and problem policy ----

public:
    /***************************************************************************/
    // Processing: the evaluation orchestration (the result store is the typed base's).

    /**
     * @brief Performs the evaluation of this candidate: drives the optional pre-processor, the
     * feasibility check and fitness calculation (or adopts pre-computed raw results from res_vec),
     * the evaluation-policy transform and the optional post-processor, measuring the time of each
     * step. On an exception the fitnesses are set to the worst case and a processing exception is
     * rethrown. Only an item with the DO_PROCESS status is accepted. Results in res_vec are
     * adopted after the pre-processor has run here, so they must not depend on its effect; an
     * environment that computes them from the pre-processed values begins the processing with
     * beginProcessing() and completes it with completeProcessing(), and process(res_vec) refuses
     * an item so begun (GException, the candidate is left untouched).
     */
    GIndividualProcessingResult process(
        const std::vector<GIndividualProcessingResult> &res_vec =
            std::vector<GIndividualProcessingResult>()
    );

    /**
     * @brief Completes the processing begun with GProcessable::beginProcessing(), with the raw
     * results computed for this candidate since: the part of process(res_vec) after the
     * pre-processor -- feasibility gate, adoption of the results, evaluation-policy transform,
     * PROCESSED, post-processor. The processing time is @p evaluation_time plus the time of the
     * adoption.
     * @throws GException if @p res_vec is empty or the processing was not begun (the
     *         candidate is left untouched)
     * @throws GProcessingException as process() does
     */
    GIndividualProcessingResult completeProcessing(
        const std::vector<GIndividualProcessingResult> &res_vec,
        double evaluation_time = 0.
    );

    /**
     * @brief An evaluation a caller supplies to process(): it gets the candidate, read-only,
     * and returns the raw results in the order evaluate() returns them (main criterion at
     * index 0, one entry per criterion).
     */
    using evaluation_function =
        Gem::Common::GMoveOnlyFunctionT<std::vector<double>(const GGenome &)>;

    /**
     * @brief Performs the evaluation of this candidate as process() does, with @p evaluation
     * called where process() would call evaluate(). Everything else is the lifecycle of
     * process(): only an item with the DO_PROCESS status is accepted; the pre-processor runs
     * before the evaluation; a candidate that violates its constraints is not evaluated unless
     * the evaluation policy says so (it then needs no call of @p evaluation); the processing time
     * covers the evaluation; an exception out of it sets the fitnesses to the worst case, leaves
     * the candidate with the EXCEPTION_CAUGHT status and is rethrown as a processing exception;
     * the post-processor runs afterwards. This is how an execution environment that evaluates
     * differently (a process group, a device) stays inside the lifecycle.
     * @throws GException if @p evaluation is empty (the candidate is left untouched)
     */
    GIndividualProcessingResult process(evaluation_function evaluation);

    /***************************************************************************/
    // Fitness accessors / multi-criterion support.

    /**
     * @brief Registers a (raw) result value of the fitness calculation at a given criterion position.
     */
    void setResult(std::size_t id, double value);
    // The number of results evaluate() returns (1 by default) is set and read with
    // setNumberOfResults() and numberOfResults() of the result store (courtier's
    // GTypedProcessableT); a problem with several results sets it in its constructor, or wherever it
    // learns the number (its configuration). A floating-point number does not compile.

    /** @brief @return true if more than one fitness criterion is present */
    [[nodiscard]] bool hasMultipleFitnessCriteria() const {
        return this->numberOfResults() > 1;
    }
    /**
     * @brief Checks whether this candidate is at least as good as a set of raw boundaries.
     */
    [[nodiscard]] bool isGoodEnough(std::vector<double> const &boundaries) const;

    /***************************************************************************/
    // Policy-derived accessors (forwarded to the shared GProblemPolicy).

    /**
     * @brief Installs a problem policy (the 1:N feasibility/ranking rules); before a run only, as a
     * change of settings(). To share the rules of another individual: sharePolicyOf()
     */
    void setPolicy(std::shared_ptr<GProblemPolicy> policy);
    /**
     * @brief Makes this individual share the problem policy of another one, as a clone does: a change
     * made through one of the two (settings(), addConstraint()) reaches the other. Before a run only
     * @param other The individual whose rules this one follows from now on
     */
    void sharePolicyOf(const GGenome &other) {
        policy_ = other.policy_;
    }
    /**
     * @brief The problem policy this individual shares with its clones, to look at; the rules are
     * changed through an individual, with settings(), addConstraint() and clearConstraints()
     * @return The policy
     */
    [[nodiscard]] std::shared_ptr<const GProblemPolicy> policy() const {
        return policy_;
    }

    /**
     * @brief The settings of this candidate (GGenomeSettings, which says where they live); a change
     * through this reference is checked when a run starts, or at once by checkSettings().
     *
     * Change them before a run only: the individual shares them with its clones, and during a run
     * other threads read them while they evaluate a clone, without a lock. This concerns a pre- or
     * post-processor above all, which gets an individual it may change.
     * @return The settings
     */
    [[nodiscard]] GGenomeSettings &settings() {
        return policy_->settings();
    }
    /** @brief The settings of this candidate (see the non-const settings()) @return The settings */
    [[nodiscard]] const GGenomeSettings &settings() const {
        return policy_->settings();
    }
    /** @brief Refuses settings that do not fit (GGenomeSettings::check()); it never corrects them */
    void checkSettings() const {
        policy_->settings().check();
    }
    /**
     * @brief The worst value for the current direction. evaluate() returns it for each result where the
     * objective has no value.
     * @return The largest double when minimizing, the lowest when maximizing
     */
    [[nodiscard]] virtual double worstCase() const {
        return policy_->worstCase();
    }
    /**
     * @brief The best value for the current direction; as a result of evaluate() it is an evaluation error
     * @return The lowest double when minimizing, the largest when maximizing
     */
    [[nodiscard]] virtual double bestCase() const {
        return policy_->bestCase();
    }

    /**
     * @brief @return The validity level stored by the last evaluation (<= 1 means feasible), as
     * checkConstraints() computed it then
     */
    [[nodiscard]] double validityLevel() const {
        return validity_level_;
    }
    /**
     * @brief @return Whether the validity level stored by the last evaluation is feasible (<= 1);
     * for a candidate whose values changed since, checkConstraints() says it anew
     */
    [[nodiscard]] bool isFeasible() const {
        return validity_level_ <= 1.;
    }
    /**
     * @brief @return Whether this candidate is processed and feasible: evaluated without error, not
     * changed since, and inside its constraints
     * @throws GException if the candidate is not processed or its evaluation failed
     */
    [[nodiscard]] bool isValid() const;

    /***************************************************************************/
    // Iteration bookkeeping (per individual). The stall count and best-known fitness are OA state and
    // live on GOptimizationAlgorithmBase; the adaption-retry limits are OA adaption policy and live on
    // the OA-owned GAdaptionConfig -- neither is carried on the individual.

    /** @brief Sets the parent algorithm's iteration. @param parent_alg_iteration The iteration */
    void setAssignedIteration(std::uint32_t const &parent_alg_iteration) {
        assigned_iteration_ = parent_alg_iteration;
    }
    /** @brief @return The parent algorithm's current iteration */
    [[nodiscard]] std::uint32_t assignedIteration() const {
        return assigned_iteration_;
    }

    /**
     * @brief @return The number of adaptions performed during the last adaption (read from the OA
     * scratch, where the adaption machinery records it)
     */
    [[nodiscard]] std::size_t nAdaptions() const {
        return scratch_->nAdaptions();
    }

    /**
     * @brief Computes the validity level of the current parameter values from the constraints of the
     * shared policy, combined by its settings, without storing it (the evaluation stores it, see
     * validityLevel()). The adaption retry loop of the algorithms uses it.
     * @return The validity level: 0 without constraints, <= 1 when every constraint holds
     */
    [[nodiscard]] double checkConstraints() const {
        return policy_->checkConstraints(*this);
    }

    /**
     * @brief Adds a constraint to the problem policy this individual shares with its population (the
     * 1:N feasibility rule); the constraint is cloned. Several constraints are combined by the setting
     * constraint_combiner_policy (settings()). Before a run only, as for a change of settings(): the
     * clones that other threads evaluate meanwhile check the same constraints.
     * @param constraint The constraint to add (copied)
     */
    void addConstraint(const GConstraint &constraint) {
        policy_->addConstraint(constraint);
    }

    /**
     * @brief Removes every constraint of the problem policy this individual shares with its
     * population; before a run only, as addConstraint()
     */
    void clearConstraints() {
        policy_->clearConstraints();
    }

    /***************************************************************************/
    // OA-owned scratch (the personality OBJECT + per-group adaption POD blocks). Held ON the work item so
    // it permutes coherently through every sort / select / swap; it is server-side state, dropped at the
    // algorithm boundary (resetPersonality / clearScratch), and never travels on the wire (see serialize()).

    /**
     * @brief The optimization-algorithm-owned scratch (personality + POD adaption state).
     * @return A reference to the scratch store
     */
    GAuxiliaryStore &scratch() noexcept {
        return *scratch_;
    }
    /** @brief The OA-owned scratch (const). @return A const reference to the scratch store */
    [[nodiscard]] const GAuxiliaryStore &scratch() const noexcept {
        return *scratch_;
    }

    /**
     * @brief The personality traits as the desired type. Only accessible when personality_type
     * derives from GPersonalityTraits.
     *
     * The traits live in this entity's scratch slot and are owned by it: the reference stays valid
     * until the personality is replaced or reset (setPersonality(), resetPersonality()) or the entity
     * is destroyed. A caller that needs the traits beyond that keeps the entity, not the reference.
     *
     * @tparam personality_type The concrete personality-traits type (must derive from GPersonalityTraits)
     * @return A reference to the personality traits as personality_type
     * @throw GException if no personality is set (and, without NDEBUG, if the traits are not a
     *        personality_type)
     */
    template <typename personality_type>
        requires std::derived_from<personality_type, GPersonalityTraits>
    personality_type &personalityTraits() {
        return *Gem::Common::ptrConversion<GPersonalityTraits, personality_type>(
            &personalityTraits()
        );
    }

    /**
     * @brief The personality traits as the desired type (const). See the non-const overload.
     * @tparam personality_type The concrete personality-traits type (must derive from GPersonalityTraits)
     * @return A const reference to the personality traits as personality_type
     * @throw GException if no personality is set (and, without NDEBUG, if the traits are not a
     *        personality_type)
     */
    template <typename personality_type>
        requires std::derived_from<personality_type, GPersonalityTraits>
    [[nodiscard]] const personality_type &personalityTraits() const {
        return *Gem::Common::ptrConversion<GPersonalityTraits, personality_type>(
            &personalityTraits()
        );
    }

    /**
     * @brief The personality traits through their base type. The reference stays valid as long as
     * the one of the typed overload does.
     * @return A reference to this entity's GPersonalityTraits
     * @throw GException if no personality is set
     */
    GPersonalityTraits &personalityTraits() {
        Gem::Common::checkThat(
            nullptr != scratch_->personalityRef(),
            "Empty personality pointer found"
        );
        return *scratch_->personalityRef();
    }

    /**
     * @brief The personality traits through their base type (const).
     * @return A const reference to this entity's GPersonalityTraits
     * @throw GException if no personality is set
     */
    [[nodiscard]] const GPersonalityTraits &personalityTraits() const {
        Gem::Common::checkThat(
            nullptr != scratch_->personalityRef(),
            "Empty personality pointer found"
        );
        return *scratch_->personalityRef();
    }

    /**
     * @brief Sets the personality of this entity, which owns it.
     * @param gpt The personality-traits object to install (must be non-null)
     * @throw GException if gpt is empty
     */
    void setPersonality(std::unique_ptr<GPersonalityTraits> gpt) {
        if(not gpt) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer() << "Empty personality pointer passed" << '\n'
            );
        }
        scratch_->personalityRef() = std::move(gpt);
    }

    /** @brief Resets the OA-owned scratch (personality + any POD blocks held on this entity) */
    void resetPersonality() {
        scratch_->clearScratch();
    }

    /**
     * @brief A string identifier for the current personality.
     * @return The personality's name(), or "PERSONALITY_NONE" if no personality is set
     */
    [[nodiscard]] std::string personality() const {
        if(scratch_->personalityRef()) {
            return scratch_->personalityRef()->name();
        }
        return {"PERSONALITY_NONE"};
    }

    /***************************************************************************/
    // Genome value channels (genome-agnostic). The public per-type templates are the ergonomic surface
    // users and the optimization algorithms use; each chooses the channel of its type at compile time.
    // The algorithms therefore read and write parameter values without knowing the storage layout.

    /**
     * @brief The external values (in their declared units) of all parameters of type par_type.
     * A genome without parameters of this type is refused: reading such a channel is a mistake of
     * the caller (e.g. float on a genome of doubles), which an empty vector would hide.
     *
     * The number of values is the genome's: an evaluation reads it from the values returned (or from
     * countParameters()), never from a constant of its own, so it stays right for every structure the
     * genome may have.
     * @tparam par_type The parameter value type (double, float, std::int32_t or bool)
     * @param am The activity mode controlling which parameters are included
     * @return The values, in the order of the parameters in the genome
     * @throws GException if the genome has no parameter of type par_type
     */
    template <typename par_type>
    [[nodiscard]] std::vector<par_type> parameterValues(ActivityMode am = ActivityMode::ALL) const {
        Gem::Common::checkThat(
            countParameters<par_type>(ActivityMode::ALL) > 0,
            "parameterValues<",
            CHANNEL_NAME<par_type>,
            ">(): the genome has no ",
            CHANNEL_NAME<par_type>,
            " parameters; it has ",
            countParameters<double>(ActivityMode::ALL),
            " double, ",
            countParameters<float>(ActivityMode::ALL),
            " float, ",
            countParameters<std::int32_t>(ActivityMode::ALL),
            " std::int32_t and ",
            countParameters<bool>(ActivityMode::ALL),
            " bool parameter(s)"
        );
        return channelValues<par_type>(am);
    }

    /**
     * @brief The external values of exactly N parameters of type par_type, for a genome of fixed size
     * (read into a structured binding, such as the two doubles x and y of a problem in the plane).
     * The size is checked on every call, so a genome of another size is refused, not misread.
     * @tparam par_type The parameter value type (double, float, std::int32_t or bool)
     * @tparam N The number of parameters of this type the caller expects
     * @param am The activity mode controlling which parameters are included
     * @return The values, in the order of the parameters in the genome
     * @throws GException if the genome has no parameter of type par_type, or not N of them (the
     *         message names N and the number the genome has)
     */
    template <typename par_type, std::size_t N>
    [[nodiscard]] std::array<par_type, N>
    parameterValues(ActivityMode am = ActivityMode::ALL) const {
        auto const values = parameterValues<par_type>(am);
        Gem::Common::checkThat(
            values.size() == N,
            "the genome has ",
            values.size(),
            " ",
            CHANNEL_NAME<par_type>,
            " parameter(s), ",
            N,
            " were asked for"
        );
        std::array<par_type, N> out{};
        std::ranges::copy_n(values.begin(), N, out.begin()); // N, as checked: no bound to deduce
        return out;
    }

    /**
     * @brief The external values of the parameters of type par_type whose group carries a label
     * (GParameterHandleT::label()), in the order of the parameters in the genome.
     * @tparam par_type The parameter value type (double, float, std::int32_t or bool)
     * @param label The label
     * @param am The activity mode controlling which parameters are included
     * @return The values; empty if no parameter of this type carries the label
     * @throws GException if no group of the genome carries the label
     */
    template <typename par_type>
    [[nodiscard]] std::vector<par_type>
    parameterValues(std::string_view label, ActivityMode am = ActivityMode::ALL) const {
        const std::int32_t id = layout_->labelId(label);
        Gem::Common::checkThat(
            id >= 0,
            "parameterValues<",
            CHANNEL_NAME<par_type>,
            ">(\"",
            label,
            "\"): the genome has no parameters of this label"
        );
        return groupValues<par_type>(
            [id](std::size_t, auto const &g) { return g.label_id == id; },
            am
        );
    }

    /**
     * @brief The external values of the parameters of type par_type in a container
     * (GGenomeBuilder::addContainer()) and in the containers it holds, in the order of the parameters in
     * the genome. The path is resolved against this genome's own layout.
     * @tparam par_type The parameter value type (double, float, std::int32_t or bool)
     * @param container The path of the container: the names from a child of the root down to it,
     * joined by '/' (`Genome::ContainerPath{"encoder/layer1"}`)
     * @param am The activity mode controlling which parameters are included
     * @return The values; empty if the container holds no parameter of this type
     * @throws GException if the genome has no container of this path (the message names those it
     *         has), or the path is empty (the root: parameterValues<par_type>() reads every parameter)
     */
    template <typename par_type>
    [[nodiscard]] std::vector<par_type>
    parameterValues(const ContainerPath &container, ActivityMode am = ActivityMode::ALL) const {
        Gem::Common::checkThat(
            not container.path.empty(),
            "parameterValues<",
            CHANNEL_NAME<par_type>,
            ">(ContainerPath{\"\"}): the root of the genome has no path; parameterValues<",
            CHANNEL_NAME<par_type>,
            ">() reads all its parameters"
        );
        const auto id = layout_->containerId(container.path);
        if(not id) {
            throwUnknownContainer(container.path);
        }
        const std::vector<std::uint8_t> inside =
            Detail::containerSubtreeIn(layout_->containers, *id);
        return groupValues<par_type>(
            [&](std::size_t, auto const &g) { return inside[g.container_id] != 0; },
            am
        );
    }

    /**
     * @brief Writes external values to the parameters of type par_type (marks the item for
     * reprocessing).
     * @tparam par_type The parameter value type (double, float, std::int32_t or bool)
     * @param values The values of the parameters am selects, one per parameter, in genome order: a
     * span (a std::vector converts to it), for bool the std::vector<bool> parameterValues<bool>()
     * returns
     * @param am The activity mode controlling which parameters are written
     * @throws GException if the number of values is not the number of parameters am selects, or a
     *         value lies outside the bounds of its parameter or is not finite; the individual then
     *         keeps all its values and its result
     */
    template <typename par_type>
    void
    setParameterValues(input_values_type<par_type> values, ActivityMode am = ActivityMode::ALL) {
        Gem::Common::checkThat(
            countParameters<par_type>(am) == values.size(),
            "Sizes don't match: ",
            countParameters<par_type>(am),
            " / ",
            values.size()
        );
        if constexpr(not std::is_same_v<par_type, bool>) {
            requireWritable_<par_type>(values, channelLayout<par_type>(), am);
        }
        this->beforeContentChange_("setParameterValues()");
        if constexpr(std::is_same_v<par_type, bool>) {
            assignBool(values, am);
        }
        else {
            assignImpl<par_type>(values, channelLayout<par_type>(), channelStore<par_type>(), am);
        }
        // As we have modified our internal data sets, make sure the item is reprocessed
        this->mark_as_due_for_processing();
    }

    /**
     * @brief The number of parameters of type par_type.
     * @tparam par_type The parameter value type (double, float, std::int32_t or bool)
     * @param am The activity mode controlling which parameters are counted
     * @return The number of parameters of the requested type
     */
    template <typename par_type>
    [[nodiscard]] std::size_t countParameters(ActivityMode am = ActivityMode::ALL) const {
        return layout_->template count<par_type>(am);
    }

    /**
     * @brief The bounds of the parameters of type par_type, in genome order: Bounds{lower, upper} for
     * a bounded parameter, an empty optional for one without bounds (it may take any value; its init
     * range is no bound). A bool has no bounds.
     * @tparam par_type The parameter value type (double, float or std::int32_t)
     * @param am The activity mode controlling which parameters are included
     * @return One entry per parameter am selects
     */
    template <RangedParameter par_type>
    [[nodiscard]] std::vector<std::optional<Bounds<par_type>>>
    bounds(ActivityMode am = ActivityMode::ALL) const {
        std::vector<std::optional<Bounds<par_type>>> out;
        appendBounds(out, channelLayout<par_type>(), am);
        return out;
    }

    /***************************************************************************/
    // The precision-agnostic floating point view (double + float widened to double). Implemented once
    // here on top of the per-type channels above, so every genome layout gets it for free.

    /** @brief @param am The activity mode. @return The combined count of double and float parameters */
    [[nodiscard]] std::size_t countFpParameters(ActivityMode am = ActivityMode::ALL) const {
        return countParameters<double>(am) + countParameters<float>(am);
    }

    /**
     * @brief The external values of all FP parameters in one double vector: the double-typed first, then
     * the float-typed widened to double. @param am The activity mode. @return The values
     */
    [[nodiscard]] std::vector<double> fpParameterValues(ActivityMode am = ActivityMode::ALL) const {
        std::vector<double> par_vec = this->channelValues<double>(am);
        // each float implicitly widened to double
        par_vec.append_range(this->channelValues<float>(am));
        return par_vec;
    }

    /**
     * @brief Writes external values, ordered as fpParameterValues() returns them, to the FP parameters.
     * @param values The values of the double and then the float parameters. @param am The activity mode
     * @throws GException as setParameterValues() does
     */
    void setFpParameterValues(std::span<const double> values, ActivityMode am = ActivityMode::ALL) {
        const std::size_t n_double = countParameters<double>(am);
        const std::size_t n_float = countParameters<float>(am);

        Gem::Common::checkThat(
            n_double + n_float == values.size(),
            "Sizes don't match: ",
            n_double + n_float,
            " / ",
            values.size()
        );
        // The double values are the head of values, whose length was checked above; both channels are
        // checked before either is written
        std::vector<float> float_vec;
        if(n_double > 0) {
            requireWritable_<double>(values.first(n_double), layout_->d, am);
        }
        if(n_float > 0) {
            float_vec.append_range(
                values | std::views::drop(n_double)
            ); // each double narrowed to float
            // A double just below an upper bound becomes the bound as a float, which the half-open
            // range excludes: the float below it takes its place
            const ChannelLayout<float> &ch = layout_->f;
            forSelected(ch.size(), ch.active, am, [&](std::size_t k, std::size_t pos) {
                if(ch.fold[k] && ch.lower[k] < ch.upper[k] && not(float_vec[pos] < ch.upper[k]) &&
                   values[n_double + pos] < static_cast<double>(ch.upper[k])) {
                    float_vec[pos] = std::nextafter(ch.upper[k], ch.lower[k]);
                }
            });
            requireWritable_<float>(float_vec, ch, am);
        }
        if(values.empty()) {
            return;
        }
        this->beforeContentChange_("setFpParameterValues()");
        assignImpl<double>(values.first(n_double), layout_->d, dv_, am);
        assignImpl<float>(float_vec, layout_->f, fv_, am);
        this->mark_as_due_for_processing();
    }

    /**
     * @brief The bounds of all FP parameters, ordered as fpParameterValues() returns the values (float
     * bounds widened to double); an empty optional for a parameter without bounds.
     * @param am The activity mode. @return One entry per parameter am selects
     */
    [[nodiscard]] std::vector<std::optional<Bounds<double>>>
    fpBounds(ActivityMode am = ActivityMode::ALL) const {
        std::vector<std::optional<Bounds<double>>> out;
        appendBounds(out, layout_->d, am);
        appendBounds(out, layout_->f, am);
        return out;
    }

    /***************************************************************************/
    // The INTERNAL (normalized) floating-point view (normalized-genome architecture §2.3): the OAs read
    // and write the raw normalized internal coordinate (the two-reader split). Ordering matches
    // fpParameterValues: double-typed first, then float-typed widened to double. Where neither activity
    // filtering nor the float channel matters, the spans internalDoubleValues() / internalFloatValues()
    // read the same storage without a copy.

    /**
     * @brief The raw INTERNAL values of all FP parameters in one double vector (double-typed first, then
     * float-typed widened to double). @param am The activity mode. @return The values
     */
    [[nodiscard]] std::vector<double> internalFpValues(ActivityMode am = ActivityMode::ALL) const {
        std::vector<double> par_vec;
        appendInternalValues<double>(par_vec, layout_->d, dv_, am);
        appendInternalValues<float>(par_vec, layout_->f, fv_, am);
        return par_vec;
    }

    /**
     * @brief Writes raw INTERNAL values, ordered as internalFpValues() returns them, to the FP
     * parameters (folds bounded values, never range-validates). @param values The internal values
     * @param am The activity mode
     */
    void setInternalFpValues(std::span<const double> values, ActivityMode am = ActivityMode::ALL) {
        const std::size_t n_double = countParameters<double>(am);
        const std::size_t n_float = countParameters<float>(am);

        Gem::Common::checkThat(
            n_double + n_float == values.size(),
            "Sizes don't match: ",
            n_double + n_float,
            " / ",
            values.size()
        );
        this->beforeContentChange_("setInternalFpValues()");
        // As with the external write, modifying the parameters marks the item for reprocessing. Before
        // the write: the fold refuses NaN, and what was written up to there has no result
        this->mark_as_due_for_processing();

        if(n_double > 0) {
            assignInternalImpl<double>(values.first(n_double), layout_->d, dv_, am);
        }
        if(n_float > 0) {
            std::vector<float> float_vec;
            float_vec.append_range(
                values | std::views::drop(n_double)
            ); // each double narrowed to float
            assignInternalImpl<float>(float_vec, layout_->f, fv_, am);
        }
    }

    /***************************************************************************/
    // Algorithm-facing genome operations (declared here so the algorithms reach them through the base;
    // the flat genome implements them over its value channels).

    /***************************************************************************/
    // Randomization.

    /**
     * @brief Draws new values for the parameters an activity mode selects, inside their init range;
     * by default the adapted ones, so that parameters fixed with fixed() keep their value (ALL draws
     * them as well).
     */
    bool randomInit(ActivityMode am = ActivityMode::ADAPTED);

protected:
    /***************************************************************************/
    // Result-store mutators (for the genome / process orchestration).

    /**
     * @brief Sets the fitness from a vector of externally-computed raw values, applying the feasibility
     * check and evaluation-policy transform, then marking the candidate PROCESSED. An internal helper (an
     * alternative to process(res_vec) used on the genome copy/move path); not a public API -- external
     * results are injected through completeProcessing() or process(res_vec).
     */
    void setFitness_(std::vector<double> const &f_cnt);

    /**
     * @brief Records the feasibility (validity) level -- normally filled by checkConstraints() during
     * evaluation; exposed here so a return reconciliation can carry the worker-computed value.
     * @param validity_level The validity level (<= 1 == feasible)
     */
    void setValidityLevel(double validity_level) {
        validity_level_ = validity_level;
    }

    /***************************************************************************/
    // GCommonInterfaceT / configuration contract.

    /** @brief Adds local configuration options (eval policy, sigmoid, max mode, adaption limits). */
    void addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) override;

    // load_(), compare_() and name_() are generated by the Gem::Common::GReflectiveInterfaceBaseT base from
    // class_name and the single localMembers_() declaration (which carries the GProcessable base slice, the
    // plain members and the serialized-but-uncompared processors / policy / result store / scratch).
    // clone_() stays pure here -- this is the abstract category root; each concrete candidate supplies it.

    /***************************************************************************/
    // A candidate carries NO random-number state of its own -- it is pure data. Every external
    // operation that needs randomness on it (adaption, random-init, cross-over position) leases a
    // proxy from the process-global Gem::Hap::randomLeasePool() for the duration of the operation, so
    // the number of live proxies is bounded by peak concurrency (O(worker threads)), not by the
    // population size.

    /***************************************************************************/
    // Pure-virtual hooks implemented by the genome layer.

    /**
     * @brief The evaluation hook a concrete individual implements: computes and RETURNS this individual's
     * raw result vector (size 1 for a single-criterion problem, one entry per criterion otherwise -- main
     * at index 0). It reads the individual through @c this (genome via parameterValues(), any per-run context via
     * the individual's own accessors) and RETURNS the results; the caller (@c runEvaluation_) writes them and
     * applies feasibility + policy + PROCESSED, so the hook itself sets no fitness. The hook is
     * @c const: the evaluation reads the individual and cannot change it, so the parameters that
     * produced a result are the parameters it is stored with. Only the pre- and post-processor
     * change an individual during its processing. A cache or bookkeeping that is no part of the
     * individual's identity may be declared @c mutable and written here. What an individual holds by
     * @c std::shared_ptr it shares with its clones, which are evaluated at the same time in other
     * threads: such an object is only read here, or guards itself. An evaluation that runs an
     * algorithm of its own creates that algorithm here, in each call. The single evaluation
     * call site dispatches here for a locally-evaluated individual; process(evaluation) calls the
     * supplied evaluation there instead, which likewise receives the individual read-only.
     * Implemented by every concrete individual (the value-bearing genome layer's problem
     * definition).
     *
     * Where the objective has no value, the hook returns worstCase() for each result. An exception, NaN,
     * and the best value possible (when minimizing -infinity and the lowest double, when maximizing
     * +infinity and the largest double), which no other candidate could ever replace, are evaluation
     * errors: the individual gets no result.
     * @return The raw result vector
     */
    [[nodiscard]] virtual std::vector<double> evaluate() const = 0;

private:
    /***************************************************************************/
    // GRateableI surface (read the stored results).

    /** @brief @param id The criterion index. @return The stored raw fitness for that criterion */
    [[nodiscard]] double rawFitness_(std::size_t id) const final {
        return this->storedResult(id).rawFitness();
    }
    /** @brief @param id The criterion index. @return The stored transformed fitness for that criterion */
    [[nodiscard]] double transformedFitness_(std::size_t id) const final {
        return this->storedResult(id).transformedFitness();
    }
    /** @brief @return A vector of all stored raw fitness results */
    [[nodiscard]] std::vector<double> rawFitnesses_() const final;
    /** @brief @return A vector of all stored transformed fitness results */
    [[nodiscard]] std::vector<double> transformedFitnesses_() const final;

    /***************************************************************************/
    /**
     * @brief Re-attaches the OA-owned scratch from @p original onto this individual (the wire omits the
     * scratch, so a networked return arrives without it; the consumer grafts it back from the retained
     * original -- see Gem::Courtier::GProcessable::graftRetainedStateFrom()).
     * @param original The originally-submitted item supplying the scratch (ignored if not a GGenome)
     */
    void graftRetainedStateFrom_(const Gem::Courtier::GProcessable &original) override {
        const auto *src = dynamic_cast<const GGenome *>(&original);
        if(src != nullptr) {
            // This deep-copy runs under the consumer's mutex (the original is reconciled in place). It is
            // deliberately a COPY, not a move: every call site discards the original immediately afterwards,
            // so a move WOULD be safe and O(1) -- but coupling correctness to that "source dies next"
            // invariant is a footgun a future reorder could trip silently. SIGNPOST: if profiling at high
            // client/return rates ever shows this mutex as hot, switch to an explicit consume -- take the
            // source by rvalue-ref (graftRetainedStateFrom_(GProcessable&&)) so call sites must std::move it and
            // the steal is visible -- rather than turning this into a silent move. Until then, keep the copy.
            scratch_ = std::make_unique<GAuxiliaryStore>(*src->scratch_);
        }
    }

    /**
     * @brief In-place return reconciliation (see Gem::Courtier::GProcessable::absorbResultsFrom): absorbs
     * the returned item's computed results + evaluation-derived local state + processing lifecycle, while
     * KEEPING this live population element's own genome value channels (an `evaluation` return leaves them
     * untouched; a full return grafts the genome separately, see GNetworkedConsumerT::checkin) and its
     * OA-owned scratch. Keeping the object in place (rather than swapping in the deserialized return) is
     * what preserves its heap address across a networked round-trip.
     */
    void absorbResultsFrom_(const Gem::Courtier::GProcessable &src) override;

    /**
     * @brief In-place full deep copy (see Gem::Courtier::GProcessable::loadContentFrom): replaces this
     * item's whole content (genome + results + scratch + lifecycle) with a copy of @p src without
     * relocating the object, so a concurrent snapshot of population addresses stays valid. Used by the
     * repair of a failed slot, which copies an evaluated individual into it.
     */
    bool loadContentFrom_(const Gem::Courtier::GProcessable &src) override;

    /***************************************************************************/
    // Evaluation internals.

    /** @brief The body of both process() overloads. */
    GIndividualProcessingResult processWith_(
        const std::vector<GIndividualProcessingResult> &res_vec,
        evaluation_function *evaluation
    );

    /**
     * @brief The core step of the processing lifecycle: the fault injector's hook around
     * runEvaluation_(). Shared by process() and completeProcessing().
     */
    void processingCore_(
        const std::vector<GIndividualProcessingResult> &res_vec,
        evaluation_function *evaluation
    );

    /**
     * @brief The evaluation body run inside process(): feasibility check + evaluate()/res_vec
     * adoption + the evaluation-policy transform.
     */
    void runEvaluation_(
        const std::vector<GIndividualProcessingResult> &res_vec,
        evaluation_function *evaluation
    );

    /**
     * @brief runEvaluation_() feasible branch: adopt the raw results and apply the evaluation-policy
     * transform.
     */
    void finalizeFeasibleEvaluation_(
        const std::vector<GIndividualProcessingResult> &res_vec,
        evaluation_function *evaluation
    );

    /**
     * @brief Adopts the raw results into the result store -- either from a non-empty res_vec
     * (external GPU/network path), from the evaluation supplied to process(), or from a local
     * evaluate(). Worst-cases the whole surface and rethrows on any failure.
     */
    void adoptRawResults_(
        const std::vector<GIndividualProcessingResult> &res_vec,
        evaluation_function *evaluation
    );

    /** @brief The transformed fitness of a raw value under the evaluation policy */
    [[nodiscard]] double transformed_(double raw) const;

    /**
     * @brief Applies the configured invalidity policy (worst-case, or the sigmoid barrier value)
     * to the whole quality surface of a constraint-violating candidate. Shared by
     * runEvaluation_() and setFitness_().
     */
    void applyInvalidityPolicy_();

    /** @brief What setFitness_() assigns, found before anything is assigned */
    struct PreparedFitness {
        double validity_level = 0.; ///< The validity level of the values
        /// The results of the raw values; empty for an infeasible candidate under a policy for it
        std::vector<GIndividualProcessingResult> results;
    };
    /** @brief The validity level and the results of raw values, changing nothing */
    [[nodiscard]] PreparedFitness prepareFitness_(std::vector<double> const &f_cnt) const;
    /** @brief Assigns what prepareFitness_() found */
    void commitFitness_(PreparedFitness const &prepared);

    /** @brief Sets every raw and transformed fitness to the same value. @param val The value */
    void setAllFitnessTo(double val) {
        this->setAllFitnessTo(val, val);
    }
    /** @brief Sets every raw fitness to raw_value and every transformed fitness to transformed_value. */
    void setAllFitnessTo(double raw_value, double transformed_value);

    /** @brief Creates a deep clone of this object (supplied by the concrete leaf). @return A heap copy */
    [[nodiscard]] GGenome *clone_() const override = 0;

    /***************************************************************************/
    // Data.

    /** @brief The shared, problem-uniform feasibility / ranking policy (referenced 1:N) */
    std::shared_ptr<GProblemPolicy> policy_ = std::make_shared<GProblemPolicy>();

    std::uint32_t assigned_iteration_ = 0; ///< The parent algorithm's optimization-cycle iteration
    double validity_level_ = 0.;           ///< How valid the current solution is (<= 1 == feasible)

    /**
     * @brief The OA-owned scratch (personality object + per-group adaption POD blocks). Always allocated
     * (so the accessors never null-check); deep-copied on clone/load; serialized only on a checkpoint
     * (omitted on the wire, see serialize()); excluded from the compared identity (not in localMembers_).
     */
    std::unique_ptr<GAuxiliaryStore> scratch_ = std::make_unique<GAuxiliaryStore>();
};

/******************************************************************************/
/**
 * @brief The storage of the channel of type par_type, to be written in place (the adaption kernels
 * of the algorithms do): the raw internal values, for bool the bytes 1/0. The caller keeps bounded
 * values in range (GGenome::foldConstrainedValuesInPlace()) and marks the individual due for
 * processing. In the individual's processing the call is refused or recorded as a change
 * (GProcessable::beforeContentChange_()); a span fetched before the processing and kept is not
 * covered, so it is asked for where it is written. A function beside the class rather than a member,
 * so that it is not offered on this-> in a user's individual.
 * @tparam par_type The parameter value type (double, float, std::int32_t or bool)
 * @param ind The individual
 * @return A span over the channel, valid until the genome gets other values or another layout
 */
template <typename par_type>
[[nodiscard]] auto writableInternalValues(GGenome &ind) {
    ind.beforeContentChange_("writableInternalValues()");
    if constexpr(std::is_same_v<par_type, bool>) {
        return std::span{ind.bv_};
    }
    else {
        return std::span{ind.template channelStore<par_type>()};
    }
}

/******************************************************************************/
/**
 * @brief Brings an individual into the form in which it leaves an optimization algorithm:
 * without the algorithm's scratch (personality, data blocks) and without the veto by which the
 * algorithm kept its post-processor from running. Parameters, results and processing status
 * stay. A function beside the class rather than a member, so that it is not offered on this->
 * in a user's individual.
 * @param ind The individual
 */
inline void prepareForHandOver(GGenome &ind) {
    ind.resetPersonality();
    ind.vetoPostProcessing(false);
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::Genome */

/******************************************************************************/
// The wire-protocol seam: what a courtier message MEANS to Geneva (the GenevaCommand vocabulary and
// the GWireProtocolT<GGenome> specialization). Included HERE, at the end of the type's own header, so
// that no translation unit can instantiate a courtier transport for a Geneva individual without the
// specialization being visible -- the primary template must never be picked up by accident.
#include "geneva/genome/GGenomeWireProtocol.hpp"

/******************************************************************************/
