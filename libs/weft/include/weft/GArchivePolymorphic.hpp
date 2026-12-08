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

// Standard headers go here
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <typeinfo>

// Boost headers go here

// Geneva headers go here
#include "weft/GArchive.hpp"
#include "weft/GBinaryArchive.hpp"
#include "weft/GJsonArchive.hpp"
#include "weft/GPolymorphicRegistryT.hpp"
#include "weft/GWeftError.hpp"

namespace Gem::Weft {

/******************************************************************************/
/**
 * @file GArchivePolymorphic.hpp
 * @brief Archiving a @c std::shared_ptr / @c std::unique_ptr to the root of a registered hierarchy:
 * the object is written with the tag of its dynamic type and read back as an object of that type.
 *
 * @par Layering
 * The value codecs (@c GArchive.hpp) do not depend on the registry or the codecs, or the headers
 * would include each other. They reach this header through @c gem_serialize_pointer, found by ADL
 * when a pointer of a hierarchy is archived, so a translation unit that archives such a pointer
 * includes this header (where a type is registered, it is included anyway).
 *
 * @par Registration
 * @ref GEM_REGISTER_ARCHIVABLE (or @ref Gem::Weft::registerArchivable) enters a type in the
 * @ref Gem::Weft::GPolymorphicRegistryT of its hierarchy with its tag, a factory and one
 * serialize thunk per codec, which calls the type's @c serialize through @c GAccess.
 */
/******************************************************************************/

namespace Detail {

/**
 * @brief Serializes @p r, an object of the hierarchy, as a @p derived_type
 * @tparam derived_type The registered concrete type @param r The object @param ar The archive
 */
template <typename derived_type, typename root_type, typename archive_type>
void serializeAs(root_type &r, archive_type &ar) {
    GAccess::serialize(ar, static_cast<derived_type &>(r));
}

} // namespace Detail

/******************************************************************************/
/**
 * @brief The archiving of a @c shared_ptr / @c unique_ptr to a hierarchy, which the value codecs
 * call by ADL.
 *
 * Saving writes one object {present[, tag, data]}: a present flag and, for a pointer that is not
 * null, the tag of the dynamic type and the object's members. Loading reads the flag, builds an
 * object of the type registered under the tag, reads its members and hands it to @p p. Objects are
 * not tracked: an object two pointers share is written, and read, twice.
 *
 * @tparam archive_type The concrete archive type (its @c is_saving fixes the direction)
 * @tparam smart_ptr_type A @c shared_ptr or @c unique_ptr whose element type names
 * @c gemfony_common_root_t
 * @param ar The archive
 * @param p The pointer to save or fill
 */
template <typename archive_type, typename smart_ptr_type>
void gem_serialize_pointer(archive_type &ar, smart_ptr_type &p) {
    using T = smart_ptr_type::element_type;
    using Root = T::gemfony_common_root_t;
    using registry_type = GPolymorphicRegistryT<Root>;
    using thunk_type = registry_type::template thunk_t<archive_type>;

    // One object, so that in JSON the fields share the one key of the pointer; in the binary
    // archive the framing writes nothing
    if constexpr(archive_type::is_saving) {
        ar.begin_object();
        const bool present = static_cast<bool>(p);
        ar.member("present");
        ar & present;
        if(present) {
            const auto &[tag, entry] = registry_type::of(static_cast<const Root &>(*p));
            ar.member("tag");
            ar.put_string(tag); // the hook that `ar & std::string` calls, without a copy of the tag
            ar.member("data");
            ar.begin_object();
            std::get<thunk_type>(entry.thunks)(static_cast<Root &>(*p), ar);
            ar.end_object();
        }
        ar.end_object();
    }
    else {
        ar.enter_object();
        bool present = false;
        ar.member("present");
        ar & present;
        if(!present) {
            p.reset();
            ar.leave_object();
            return;
        }
        std::string tag;
        ar.member("tag");
        ar & tag;
        const auto &entry = registry_type::find(tag).second;
        std::unique_ptr<Root> obj = entry.factory();
        ar.member("data");
        ar.enter_object();
        std::get<thunk_type>(entry.thunks)(*obj, ar);
        ar.leave_object();
        ar.leave_object();
        // The tag comes from the archive and may name any type of the hierarchy: check that the
        // constructed object is a T before it is adopted into the requested smart-pointer flavour.
        T *raw = dynamic_cast<T *>(obj.get());
        if(raw == nullptr) {
            throw GWeftException(
                GWeftErrorStreamer()
                << "In gem_serialize_pointer(): the archive holds an object with the tag \"" << tag
                << "\" where a pointer to another type of its hierarchy is loaded. "
                << "Archive of another program, or malformed archive." << '\n'
            );
        }
        static_cast<void>(obj.release()); // p owns the object from here
        p = smart_ptr_type(raw);
    }
}

/******************************************************************************/
/**
 * @brief Registers the concrete type @p T in the registry of its hierarchy
 * (@c T::gemfony_common_root_t) under @p tag, so that a pointer of the hierarchy that holds a @p T
 * is archived as one: the one way a type is registered (@ref GEM_REGISTER_ARCHIVABLE calls it).
 * Registering the same type under the same tag again changes nothing.
 * @tparam T The concrete type. A load builds the object before it reads its members, so @p T needs
 * a default constructor: public, or private in a class that befriends @c Gem::Weft::GAccess, or
 * reached through the construction seam @ref gem_registry_construct_reflective
 * (@ref GReflectiveConstructible); without one the registration does not compile.
 * @param tag The wire tag
 * @return Whether the type was registered now (false: it already was, under this tag)
 * @throws GWeftException if @p tag belongs to another type, or @p T has another tag
 */
template <typename T>
bool registerArchivable(std::string_view tag) {
    using Root = T::gemfony_common_root_t;
    using registry_type = GPolymorphicRegistryT<Root>;
    typename registry_type::factory_t factory = nullptr;
    if constexpr(GAccess::CONSTRUCTIBLE<T>) {
        factory = +[] { return std::unique_ptr<Root>(GAccess::construct_raw<T>()); };
    }
    else if constexpr(GReflectiveConstructible<T>::value) {
        factory = +[] -> std::unique_ptr<Root> { return gem_registry_construct_reflective<T>(); };
    }
    else {
        static_assert(
            GReflectiveConstructible<T>::value,
            "registerArchivable<T> (GEM_REGISTER_ARCHIVABLE): a class registered for archives "
            "needs a default constructor, as a load constructs the object before it reads its "
            "members; it may be private if the class befriends Gem::Weft::GAccess or "
            "Gem::Common::GReflectiveInterfaceAccess"
        );
    }
    return registry_type::add(
        tag,
        {.factory = factory,
         .type = std::type_index(typeid(T)),
         .thunks = {
             &Detail::serializeAs<T, Root, GBinaryOArchive>,
             &Detail::serializeAs<T, Root, GBinaryIArchive>,
             &Detail::serializeAs<T, Root, GJsonOArchive>,
             &Detail::serializeAs<T, Root, GJsonIArchive>
         }}
    );
}

} // namespace Gem::Weft

namespace Gem::Weft::Detail {

/**
 * @brief The tag @ref GEM_REGISTER_ARCHIVABLE registers a type under: the type's own tag if it
 * names one (a static @c archiveTag() that returns a non-empty string; such a type registers
 * itself, and the line is then harmless), else the type as the macro's argument spells it.
 * @tparam T The concrete type
 * @param spelled The macro's argument, stringized
 * @return The tag
 */
template <typename T>
constexpr std::string_view macroTag(std::string_view spelled) {
    if constexpr(requires { T::archiveTag(); }) {
        if(!T::archiveTag().empty()) {
            return T::archiveTag();
        }
    }
    return spelled;
}

} // namespace Gem::Weft::Detail

// Token pasting for the unique name of the variable GEM_REGISTER_ARCHIVABLE defines
#define GEM_REGISTRY_CAT_INNER(a, b) a##b
#define GEM_REGISTRY_CAT(a, b)       GEM_REGISTRY_CAT_INNER(a, b)

/**
 * @brief Registers a concrete polymorphic type for archives
 * (see @ref Gem::Weft::registerArchivable).
 * Place exactly one at namespace scope in a single translation unit per type. Variadic so a
 * template instantiation with comma-separated arguments passes through intact.
 * The tag is the type as spelled here, unless the type names its own tag
 * (@ref Gem::Weft::Detail::macroTag). A type that names its own tag registers
 * itself (as the problem classes of a user such as Geneva do, through their
 * base class); for such a type the line is meant for a loadable module only,
 * where it registers the same tag and changes nothing.
 * @param ... The fully-qualified concrete type.
 */
#define GEM_REGISTER_ARCHIVABLE(...)                                                               \
    namespace {                                                                                    \
    const bool GEM_REGISTRY_CAT(gem_archivable_tag_, __COUNTER__) =                                \
        ::Gem::Weft::registerArchivable<__VA_ARGS__>(                                              \
            ::Gem::Weft::Detail::macroTag<__VA_ARGS__>(#__VA_ARGS__)                               \
        );                                                                                         \
    }
