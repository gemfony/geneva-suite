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

// Boost header files go here

#include <cstdint>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

// Geneva headers go here
#include "common/GMemberReflectionT.hpp" // Gem::Common::archiveNamed (named-member emitter)
#include "common/GSerializationHelperFunctionsT.hpp" // archiveToString() -- the wire blob
#include "courtier/GWireSerializationContext.hpp" // the content id and registry of a send-once blob
#include "geneva/genome/GAdaptionKernels.hpp"
#include "geneva/genome/GGenomeLayout.hpp"

/******************************************************************************/
/**
 * Non-intrusive serialization support for the (otherwise POD-clean) adaption-layout structs. The bodies
 * are exposed as free gem_archive_serialize() overloads in the structs' own namespace, so the GArchive
 * codec's class dispatch finds them by ADL (the analogue of a non-intrusive serialize()); each is written
 * once against Gem::Common::archiveNamed and works unchanged across the binary and JSON codecs.
 *
 * The layout is serialised by value as part of GGenome's transport encoding (it carries no pointers and no
 * evolving state, so a flat serialisation is sufficient and self-contained).
 */
namespace Gem::Geneva::Genome {

/**
 * @brief Serializes a GaussConfig (the static Gauss adaptor configuration) field by field.
 * @tparam archive_type The GArchive codec type.
 * @tparam T The Gauss config's floating-point type.
 * @param ar The archive to read from / write to.
 * @param g The GaussConfig to serialize.
 */
template <class archive_type, typename T>
void gem_archive_serialize(archive_type &ar, GaussConfig<T> &g) {
    using Gem::Common::archiveNamed;
    archiveNamed(ar, "sigma_sigma", g.sigma_sigma);
    archiveNamed(ar, "min_sigma", g.min_sigma);
    archiveNamed(ar, "max_sigma", g.max_sigma);
    archiveNamed(ar, "min_ad_prob", g.min_ad_prob);
    archiveNamed(ar, "max_ad_prob", g.max_ad_prob);
    archiveNamed(ar, "ad_prob_rate", g.ad_prob_rate);
    archiveNamed(ar, "adapt_sigma_prob", g.adapt_sigma_prob);
    archiveNamed(ar, "sigma_adaption_interval", g.sigma_adaption_interval);
    archiveNamed(ar, "mode", g.mode);
}

/**
 * @brief Serializes a BiGaussConfig (the static bi-gaussian adaptor configuration) field by field.
 * @tparam archive_type The GArchive codec type.
 * @tparam T The bi-gaussian config's floating-point type.
 * @param ar The archive to read from / write to.
 * @param g The BiGaussConfig to serialize.
 */
template <class archive_type, typename T>
void gem_archive_serialize(archive_type &ar, BiGaussConfig<T> &g) {
    using Gem::Common::archiveNamed;
    archiveNamed(ar, "sigma_sigma1", g.sigma_sigma1);
    archiveNamed(ar, "sigma_sigma2", g.sigma_sigma2);
    archiveNamed(ar, "sigma_delta", g.sigma_delta);
    archiveNamed(ar, "min_sigma1", g.min_sigma1);
    archiveNamed(ar, "max_sigma1", g.max_sigma1);
    archiveNamed(ar, "min_sigma2", g.min_sigma2);
    archiveNamed(ar, "max_sigma2", g.max_sigma2);
    archiveNamed(ar, "min_delta", g.min_delta);
    archiveNamed(ar, "max_delta", g.max_delta);
    archiveNamed(ar, "min_ad_prob", g.min_ad_prob);
    archiveNamed(ar, "max_ad_prob", g.max_ad_prob);
    archiveNamed(ar, "ad_prob_rate", g.ad_prob_rate);
    archiveNamed(ar, "adapt_sigma_prob", g.adapt_sigma_prob);
    archiveNamed(ar, "sigma_adaption_interval", g.sigma_adaption_interval);
    archiveNamed(ar, "use_symmetric_sigmas", g.use_symmetric_sigmas);
    archiveNamed(ar, "mode", g.mode);
}

/**
 * @brief Serializes a FlipConfig (the static flip adaptor configuration) field by field.
 * @tparam archive_type The GArchive codec type.
 * @param ar The archive to read from / write to.
 * @param g The FlipConfig to serialize.
 */
template <class archive_type>
void gem_archive_serialize(archive_type &ar, FlipConfig &g) {
    using Gem::Common::archiveNamed;
    archiveNamed(ar, "min_ad_prob", g.min_ad_prob);
    archiveNamed(ar, "max_ad_prob", g.max_ad_prob);
    archiveNamed(ar, "ad_prob_rate", g.ad_prob_rate);
    archiveNamed(ar, "mode", g.mode);
}

// The structs of the layout (GroupStructure, ContainerStructure, ChannelLayout) serialize themselves
// from their member lists (a private serialize() that Gem::Weft::GAccess reaches).

/**
 * @brief Serializes a whole GGenomeLayout: every member of its member list (the four value channels
 * d / f / i / b, the interned labels and the container tree).
 *
 * The archive form begins with its format number, which loading checks first. Loading refuses a
 * container tree the builder could not have made, and it replaces the structure
 * wholesale, so the target's cached content id is dropped afterwards: a
 * layout that had already answered layoutId() would otherwise keep reporting the id of the structure it
 * held before the load, and that id is exactly what the transport's send-once machinery keys on.
 *
 * @tparam archive_type The GArchive codec type.
 * @param ar The archive to read from / write to.
 * @param l The layout to serialize.
 */
//! [weft-layout-nonintrusive]
template <class archive_type>
void gem_archive_serialize(archive_type &ar, GGenomeLayout &l) {
    // The format of the archive form, written and checked first: a layout of another
    // format (a checkpoint or blob of another version) is refused before anything else of
    // it is read. A change of the form raises the number.
    constexpr std::uint32_t FORMAT = 2;
    std::uint32_t format = FORMAT;
    Gem::Common::archiveNamed(ar, "layout_format", format);
    if constexpr(not archive_type::is_saving) {
        Gem::Common::checkThat(
            format == FORMAT,
            "A genome layout in archive format ",
            format,
            " cannot be read; this Geneva reads archive format ",
            FORMAT,
            " (the layout was written by another version: a checkpoint of another version does "
            "not load)"
        );
    }
    Gem::Common::serializeMembers(ar, l.members_());

    if constexpr(not archive_type::is_saving) {
        l.checkContainers();
        l.invalidateId();
    }
}
//! [weft-layout-nonintrusive]

} /* namespace Gem::Geneva::Genome */

namespace Gem::Geneva::Genome {

/******************************************************************************/
/**
 * @brief Serializes a (structure-only) layout into a standalone binary blob (the transport "send-once"
 * wire form). The blob is always BINARY and self-contained, independent of the surrounding archive's
 * format: it is cached in the wire registry as it is, so it is decoded on its own by
 * layoutFromWireBlob(), never embedded in another archive.
 *
 * @param layout The layout to serialize.
 * @return The serialized layout as a binary blob.
 */
inline std::string layoutToWireBlob(const GGenomeLayout &layout) {
    // The layout tree is archive-generic (gem_archive_serialize overloads above)
    using enum Gem::Common::SerializationMode;
    return Gem::Common::archiveToString("layout", layout, BINARY);
}

/******************************************************************************/
/**
 * @brief Reconstructs a layout from a binary blob produced by layoutToWireBlob().
 *
 * @param blob The binary blob to decode.
 * @return A freshly-owned, immutable layout reconstructed from the blob.
 */
inline std::shared_ptr<const GGenomeLayout> layoutFromWireBlob(const std::string &blob) {
    auto layout = std::make_shared<GGenomeLayout>();
    using enum Gem::Common::SerializationMode;
    Gem::Common::archiveFromString("layout", *layout, blob, BINARY);
    return layout;
}

namespace Detail {
/**
 * @brief The layout of the blob that @p registry holds under a send-once content id, decoded once
 * per process for each blob (nullptr if @p registry does not hold the id)
 */
std::shared_ptr<const GGenomeLayout> heldWireLayout(
    const Gem::Courtier::GWireBlobId &id,
    const Gem::Courtier::GWireBlobRegistry &registry
);
} /* namespace Detail */

} /* namespace Gem::Geneva::Genome */
