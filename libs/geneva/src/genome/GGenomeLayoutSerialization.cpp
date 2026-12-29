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

#include "geneva/genome/GGenomeLayoutSerialization.hpp"

#include <memory>
#include <string>

#include "common/concurrency/GThreadSafeKeyedStoreT.hpp"

namespace Gem::Geneva::Genome::Detail {

namespace {
/** @brief A layout decoded from a wire blob, kept with the blob it was decoded from */
struct DecodedLayout {
    std::string blob;                            ///< The blob as the registry held it
    std::shared_ptr<const GGenomeLayout> layout; ///< The layout decoded from it
};
} // namespace

/******************************************************************************/
/**
 * @brief The layout of a send-once content id that @p registry holds, decoded from its blob once per
 * process and shared by every later load of the same blob.
 *
 * A client receives the layout of a population once and then one id per work item; decoding the blob
 * for each item costs as much as the item's values, and much more for a layout with many groups.
 * The decoded layouts are kept by content id, each with the blob it was decoded from, for the life of
 * the process, as the client's registry keeps the blobs: one entry per distinct layout. A decoded
 * layout is used only when @p registry holds the very same blob under the id (a copy into a buffer
 * of the thread that keeps its capacity, and a comparison: a small part of a decode), so a load
 * behaves exactly as a decode of what the registry holds -- an id it does not hold fails, a blob
 * that does not decode is refused. The store is never destroyed, so that a load on another thread
 * during the end of the process finds it.
 *
 * @param id The content id of the layout
 * @param registry The wire registry of the loading endpoint
 * @return The layout, or nullptr if @p registry does not hold the id
 */
std::shared_ptr<const GGenomeLayout> heldWireLayout(
    const Gem::Courtier::GWireBlobId &id,
    const Gem::Courtier::GWireBlobRegistry &registry
) {
    using store_type = Gem::Common::Concurrency::
        GThreadSafeKeyedStoreT<Gem::Courtier::GWireBlobId, std::shared_ptr<const DecodedLayout>>;
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory,readability-identifier-naming): never destroyed, see above
    static auto *const decoded = new store_type();
    // Keeps its capacity: the next copy of a blob into it allocates nothing
    thread_local std::string t_blob;

    if(not registry.get(id, t_blob) || t_blob.empty()) {
        return nullptr;
    }
    std::shared_ptr<const DecodedLayout> hit;
    if(decoded->get(id, hit) && hit->blob == t_blob) {
        return hit->layout;
    }
    auto layout = layoutFromWireBlob(t_blob);
    decoded->set(
        id,
        std::make_shared<const DecodedLayout>(DecodedLayout{.blob = t_blob, .layout = layout})
    );
    return layout;
}

/******************************************************************************/

} /* namespace Gem::Geneva::Genome::Detail */
