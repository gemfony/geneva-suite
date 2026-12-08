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
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <tuple>
#include <typeindex>
#include <typeinfo>
#include <unordered_map>
#include <vector>

// Boost headers go here
#include <boost/core/demangle.hpp>

// Geneva headers go here
#include "weft/GWeftError.hpp"

namespace Gem::Weft {

// The four codecs, named here only as the archive types of the serialize thunks; defined in their
// own headers, which this one does not need
class GBinaryOArchive;
class GBinaryIArchive;
class GJsonOArchive;
class GJsonIArchive;

// The two functions that reach the entries (GArchivePolymorphic.hpp)
template <typename T>
bool registerArchivable(std::string_view tag);
template <typename archive_type, typename smart_ptr_type>
void gem_serialize_pointer(archive_type &ar, smart_ptr_type &p);

/******************************************************************************/
/**
 * @brief The registry of the polymorphic types of one hierarchy: for each registered concrete type
 * its wire tag, a factory that builds a default object of it, and one serialize thunk per codec.
 *
 * Writing a pointer to the hierarchy's root writes the tag of the object's dynamic type and then
 * the object through that type's thunk; reading looks the tag up, builds the object with the
 * factory and reads it through the thunk. An unknown tag, or an object of a type that was never
 * registered, throws a @c GWeftException that names the registration macro.
 *
 * @par One registry per hierarchy
 * @p root_type is the root of the hierarchy (the type a class names as @c gemfony_common_root_t).
 * Each root has a registry of its own, so a tag need only be unique within its hierarchy, and the
 * factory hands back a @c std::unique_ptr<root_type>. A type is registered by
 * @ref GEM_REGISTER_ARCHIVABLE or @ref Gem::Weft::registerArchivable, the one way in.
 *
 * @par The tag
 * The registration chooses the tag; the registry never derives one from the type. A tag is only a
 * key of the registry, never a file name, so it may be the fully qualified type with its template
 * arguments (@c "Gem::Some::GWrapperT<Gem::Some::GPayload>"), unique per instantiation.
 *
 * @par Lifetime
 * Types register while the program starts, from many translation units, and later from a loadable
 * module on the thread that loads it. The registry is therefore built on the heap at first use and
 * never destroyed: a static object would be destroyed at exit in an order unrelated to the
 * registering units, and a late registration or serialization would touch freed memory. Its maps
 * are guarded by a mutex. An entry is never erased or changed once registered, and keeps its
 * address (a node of a @c std::map), so a tag or an entry handed out stays valid for the life of
 * the process.
 *
 * @par One registry per process, also across shared objects
 * A loadable module registers its types from its own shared object, and the program that serializes
 * them must see the same registry. That holds when the module is loaded with @c RTLD_GLOBAL and the
 * libraries are built with default symbol visibility: the module's references to the registry,
 * a template with vague linkage, then bind to the definition already loaded. A build with hidden
 * visibility would have to mark the registry visible, or a module's types would land in a registry
 * of their own and be read as an unknown tag.
 *
 * @tparam root_type The root of the hierarchy this registry serves
 */
template <typename root_type>
class GPolymorphicRegistryT {
public:
    /** @brief A factory that builds a default object of a registered type on the heap */
    using factory_t = std::unique_ptr<root_type> (*)();

    /**
     * @brief Builds a default object of the type registered under @p tag
     * @param tag The wire tag read from an archive
     * @return The new object
     * @throws GWeftException if no type is registered under @p tag
     */
    static std::unique_ptr<root_type> create(std::string_view tag) {
        return find(tag).second.factory();
    }

    /**
     * @brief The wire tag of the dynamic type of @p obj, a view into the registry that stays valid
     * for the life of the process
     * @param obj An object of the hierarchy
     * @return The tag
     * @throws GWeftException if the dynamic type of @p obj was never registered
     */
    static std::string_view tagOf(const root_type &obj) {
        return of(obj).first;
    }

    /** @brief Whether a type is registered under @p tag @param tag The wire tag */
    static bool contains(std::string_view tag) {
        const std::scoped_lock lock{instance().mutex_};
        return instance().tag_to_entry_.contains(tag);
    }

    /** @brief Whether the concrete type @p ti is registered @param ti The type */
    static bool registered(std::type_index ti) {
        const std::scoped_lock lock{instance().mutex_};
        return instance().type_to_entry_.contains(ti);
    }

    /** @brief The number of registered types */
    static std::size_t size() {
        const std::scoped_lock lock{instance().mutex_};
        return instance().tag_to_entry_.size();
    }

    /** @brief All registered tags, sorted @return A copy of the tags */
    static std::vector<std::string> tags() {
        const std::scoped_lock lock{instance().mutex_};
        std::vector<std::string> out;
        out.reserve(instance().tag_to_entry_.size());
        for(const auto &kv : instance().tag_to_entry_) {
            out.push_back(kv.first);
        }
        return out;
    }

private:
    template <typename T>
    friend bool registerArchivable(std::string_view tag);
    template <typename archive_type, typename smart_ptr_type>
    friend void gem_serialize_pointer(archive_type &ar, smart_ptr_type &p);

    /** @brief Serializes an object of the hierarchy as the type it was registered for */
    template <typename archive_type>
    using thunk_t = void (*)(root_type &, archive_type &);

    /** @brief What is registered for a tag: the factory, the type it builds and its thunks */
    // std::type_index has no default state: an Entry is only built with all fields given.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
    struct Entry {
        factory_t factory;
        std::type_index type;
        std::tuple<
            thunk_t<GBinaryOArchive>,
            thunk_t<GBinaryIArchive>,
            thunk_t<GJsonOArchive>,
            thunk_t<GJsonIArchive>>
            thunks;
    };

    /** @brief A map from a tag to its entry that finds a tag given as a @c std::string_view */
    using tag_map_t = std::map<std::string, Entry, std::less<>>;
    /** @brief A tag and its entry */
    using value_type = tag_map_t::value_type;

    GPolymorphicRegistryT() = default;

    /**
     * @brief Registers @p entry under @p tag. Registering the same type under the same tag again
     * changes nothing, so a registration that runs twice (a module that registers a type of the
     * program again) is harmless.
     * @param tag The wire tag
     * @param entry The factory, type and thunks of the type
     * @return Whether the type was registered now (false: it already was, under this tag)
     * @throws GWeftException if @p tag belongs to another type, or the type has another tag
     */
    static bool add(std::string_view tag, const Entry &entry) {
        const std::scoped_lock lock{instance().mutex_};
        auto &tag_to_entry = instance().tag_to_entry_;
        auto &type_to_entry = instance().type_to_entry_;

        if(const auto it = tag_to_entry.find(tag); it != tag_to_entry.end()) {
            if(it->second.type == entry.type) {
                return false;
            }
            throw GWeftException(
                GWeftErrorStreamer() << "In GPolymorphicRegistryT: the classes "
                                     << boost::core::demangle(it->second.type.name()) << " and "
                                     << boost::core::demangle(entry.type.name())
                                     << " are both registered under the tag \"" << tag
                                     << "\". Two classes of one hierarchy need two tags." << '\n'
            );
        }
        if(const auto it = type_to_entry.find(entry.type); it != type_to_entry.end()) {
            throw GWeftException(
                GWeftErrorStreamer()
                << "In GPolymorphicRegistryT: the type being registered under tag \"" << tag
                << "\" is already registered under a different tag \"" << it->second->first
                << "\". A type must have exactly one stable wire tag." << '\n'
            );
        }
        const auto it = tag_to_entry.emplace(std::string{tag}, entry).first;
        type_to_entry.emplace(entry.type, &*it);
        return true;
    }

    /**
     * @brief The tag and entry of the type registered under @p tag
     * @param tag The wire tag
     * @return The tag and entry, valid for the life of the process
     * @throws GWeftException if no type is registered under @p tag
     */
    static const value_type &find(std::string_view tag) {
        const std::scoped_lock lock{instance().mutex_};
        const auto it = instance().tag_to_entry_.find(tag);
        if(it == instance().tag_to_entry_.end()) {
            throw GWeftException(
                GWeftErrorStreamer()
                << "In GPolymorphicRegistryT: no type is registered under tag \"" << tag << "\". "
                << "The archive references a type that was never registered (missing "
                   "GEM_REGISTER_ARCHIVABLE(<the class>) in the program that reads it?)."
                << '\n'
            );
        }
        return *it;
    }

    /**
     * @brief The tag and entry of the dynamic type of @p obj
     * @param obj An object of the hierarchy
     * @return The tag and entry, valid for the life of the process
     * @throws GWeftException if the dynamic type of @p obj was never registered
     */
    static const value_type &of(const root_type &obj) {
        const std::type_index ti{typeid(obj)};
        const std::scoped_lock lock{instance().mutex_};
        const auto it = instance().type_to_entry_.find(ti);
        if(it == instance().type_to_entry_.end()) {
            throw GWeftException(
                GWeftErrorStreamer()
                << "In GPolymorphicRegistryT: the class " << boost::core::demangle(ti.name())
                << " was never registered. A class that is checkpointed or sent to another "
                   "process needs one line at namespace scope in one of its source files: "
                << "GEM_REGISTER_ARCHIVABLE(" << boost::core::demangle(ti.name()) << ")" << '\n'
            );
        }
        return *it->second;
    }

    /** @brief The registry of this hierarchy, built at first use and never destroyed */
    static GPolymorphicRegistryT &instance() {
        // NOLINTNEXTLINE(readability-identifier-naming) -- changed behind a const pointer: a variable
        static auto *const inst = new GPolymorphicRegistryT();
        return *inst;
    }

    /**
     * @brief Guards the two maps: a plain mutex, a member of the registry, which needs no static
     * object of its own that could be destroyed before the registry is last used
     */
    std::mutex mutex_;
    tag_map_t tag_to_entry_;
    std::unordered_map<std::type_index, const value_type *> type_to_entry_;
};

/******************************************************************************/

} // namespace Gem::Weft
