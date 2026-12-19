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
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <forward_list>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "weft/GWeftError.hpp"

namespace Gem::Weft {

/******************************************************************************/
/**
 * @file GArchive.hpp
 * @brief The structural core of the @c GArchive serialization family: the
 * @c nvp / @c baseObject wrappers, the container/scalar type traits, and the
 * two CRTP dispatch bases (@ref Gem::Weft::GOArchiveT saving, @ref Gem::Weft::GIArchiveT loading)
 * that walk an object's members and hand primitives to a concrete codec.
 *
 * @par Design
 * A concrete codec (e.g. @c GBinaryOArchive, @c GJsonOArchive) derives from
 * @ref Gem::Weft::GOArchiveT / @ref Gem::Weft::GIArchiveT and implements a small, fixed set of
 * primitive and framing hooks (scalars, strings, object/sequence/element
 * delimiters, member keys). The CRTP base owns @b all type analysis -- it is
 * the single place that knows how a @c std::vector differs from a @c std::map
 * differs from a nested serializable class -- and expresses each as calls to
 * those hooks. This keeps the two codecs free of structural logic: the binary
 * codec makes the framing hooks no-ops and writes a flat byte stream; the JSON
 * codec makes them build a @c boost::json tree keyed by member name.
 *
 * @par The spellings in a serialize body
 * A member is written @c "ar & makeNvp(name, member)" (@ref Gem::Weft::makeNvp); a base class
 * @c "ar & namedBase<Base>(name, *this)" as a nested object (@ref Gem::Weft::namedBase) or
 * @c "ar & baseObject<Base>(*this)" inline (@ref Gem::Weft::baseObject).
 *
 * @par Trees, not graphs
 * Weft serializes trees without shared-object tracking: a cloneable member is
 * deep-cloned on load, not reconstructed as a shared node. This family therefore
 * carries @b no object-identity / de-duplication machinery. Polymorphic-pointer
 * dispatch is @b not part of this value-codec layer: a pointer into a hierarchy is
 * handed to @c gem_serialize_pointer, found by ADL, which @c GArchivePolymorphic.hpp
 * provides on top of @c GPolymorphicRegistryT.
 */
/******************************************************************************/

/**
 * @brief A name/value pair: binds a member reference to the name a self-describing
 * codec (JSON) uses as its key; a nameless codec (binary) ignores the name.
 * @tparam T The (possibly const) referent type.
 */
template <typename T>
struct Nvp {
    const char *name;
    T &value;
};

/** @brief Builds an @ref Nvp. @param name The member name. @param value The member reference. */
template <typename T>
Nvp<T> makeNvp(const char *name, T &value) {
    return Nvp<T>{name, value};
}

/**
 * @brief Wraps a derived object so that only its @p base_type slice is serialized in
 * place.
 * @tparam base_type The base slice to serialize.
 * @tparam derived_type The concrete object providing that slice.
 */
template <typename base_type, typename derived_type>
struct BaseObject {
    derived_type &ref;
};

/** @brief Builds a @ref BaseObject. @param derived The derived object whose base_type slice to serialize. */
template <typename base_type, typename derived_type>
BaseObject<base_type, derived_type> baseObject(derived_type &derived) {
    static_assert(
        std::is_base_of_v<base_type, derived_type>,
        "baseObject<base_type>(d): base_type must be a base of decltype(d)"
    );
    return BaseObject<base_type, derived_type>{derived};
}

/**
 * @brief Like @ref BaseObject but serializes the @p base_type slice as a @b named,
 * @b nested member (a sub-object under @c name) rather than inline, so that base and
 * derived members cannot collide on a shared name in the self-describing (JSON) codec.
 * @tparam base_type The base slice to serialize.
 * @tparam derived_type The concrete object providing that slice.
 */
template <typename base_type, typename derived_type>
struct NamedBaseObject {
    const char *name;
    derived_type &ref;
};

/** @brief Builds a @ref NamedBaseObject. @param name The member name for the nested base slice. @param derived The derived object. */
template <typename base_type, typename derived_type>
NamedBaseObject<base_type, derived_type> namedBase(const char *name, derived_type &derived) {
    static_assert(
        std::is_base_of_v<base_type, derived_type>,
        "namedBase<base_type>(name, d): base_type must be a base of decltype(d)"
    );
    return NamedBaseObject<base_type, derived_type>{name, derived};
}

/**
 * @brief Empty marker base of every @c GArchive codec, so generic serialization
 * code can branch on "is this a GArchive?" (vs any other archive type) at compile time
 * via @ref is_gem_archive_v.
 */
struct ArchiveTag {};

/** @brief Whether @p archive_type is a @c GArchive codec (derives from @ref ArchiveTag). */
template <typename archive_type>
inline constexpr bool is_gem_archive_v =
    std::is_base_of_v<ArchiveTag, std::remove_cvref_t<archive_type>>;

/******************************************************************************/
/**
 * @brief A caller-managed raw range of @p count contiguous @c T elements. The count is
 * @b not stored -- the caller serializes/recovers it separately and the buffer
 * is pre-sized on load -- so the same value count must be supplied both ways.
 * @tparam T The element type (possibly const on save).
 */
template <typename T>
struct ArrayWrapper {
    T *data;
    std::size_t count;
};

/** @brief Builds an @ref ArrayWrapper. @param data Pointer to the first element. @param count The element count. */
template <typename T>
ArrayWrapper<T> makeArray(T *data, std::size_t count) {
    return ArrayWrapper<T>{data, count};
}

/**
 * @brief A caller-managed raw block of @p bytes opaque bytes. Like @ref makeArray
 * the length is caller-managed; the block is stored verbatim (binary) or as a
 * hex string (JSON).
 */
struct BinaryWrapper {
    void *data;
    std::size_t bytes;
};

/** @brief Builds a @ref BinaryWrapper. @param data The block address. @param bytes The block length. */
inline BinaryWrapper makeBinary(void *data, std::size_t bytes) {
    return BinaryWrapper{.data = data, .bytes = bytes};
}

/******************************************************************************/
/**
 * @par The types the archives handle
 *  Supported (value dispatch in @ref GOArchiveT / @ref GIArchiveT), besides classes with a
 *  @c serialize member or a free @c gem_archive_serialize:
 *    - all arithmetic types, @c bool, @c enum, @c float / @c double / @c long double
 *    - @c std::string, @c std::filesystem::path
 *    - @c std::atomic<T>, @c std::chrono::duration (by its count)
 *    - @c std::pair, @c std::tuple, @c std::array, @c std::optional, @c std::variant,
 *      @c std::complex<T>, @c std::bitset<N>
 *    - @c std::vector, @c std::deque, @c std::list, @c std::forward_list
 *    - @c std::set / @c std::multiset, @c std::unordered_set / @c std::unordered_multiset
 *    - @c std::map / @c std::multimap, @c std::unordered_map / @c std::unordered_multimap
 *    - @c std::unique_ptr / @c std::shared_ptr: to a registered hierarchy (polymorphic;
 *      see GArchivePolymorphic.hpp) or to a type that is not polymorphic or is final
 *      (inline by value); a pointer to a polymorphic type that is not final and outside a
 *      registered hierarchy does not compile
 *    - @c makeArray / @c makeBinary (caller-managed raw ranges; the two above)
 *
 *  Deliberately NOT pre-built (add on demand -- each is a trait + a process()
 *  arm of a few lines -- rather than ship untested code no consumer exercises):
 *    - @c std::wstring / @c std::u16string / @c std::u32string -- no serialized
 *      consumer; needs a fixed code-unit wire encoding first.
 *    - @c std::valarray -- semantically a @c std::vector; use that.
 *    - C-style arrays @c T[N] -- use @c std::array or @ref makeArray.
 *
 *  Unsupported by design:
 *    - @c std::weak_ptr and objects shared between pointers -- these express a
 *      shared object graph. Weft serializes @b trees (deep-clone on load, no
 *      object tracking); a weak_ptr has no owning tree edge to reconstruct.
 */
/******************************************************************************/

/**
 * @brief Access shim invoking a class's (often private) @c serialize member.
 * A serializable class grants access with
 * @c "friend struct Gem::Weft::GAccess;".
 */
struct GAccess {
    /** @brief Invokes @c obj.serialize(ar, 0). @param ar The archive. @param obj The object to (de)serialize. */
    template <typename archive_type, typename T>
    static void serialize(archive_type &ar, T &obj) {
        obj.serialize(ar, 0u);
    }

    /**
     * @brief Whether @p T has a @c serialize member for @p archive_type that this shim reaches: a
     * public one, or a private one of a class that befriends the shim. Checked here, in a member
     * of the shim, because only here does the friendship count.
     */
    template <typename archive_type, typename T>
    static constexpr bool HAS_SERIALIZE =
        requires(T &obj, archive_type &ar) { obj.serialize(ar, 0u); };

    /**
     * @brief Default-constructs a @p T on the heap through this friend shim, which
     * reaches a public default constructor and a private one alike. A concrete pointee
     * kept default-constructible only for de-serialization grants access with
     * @c "friend struct Gem::Weft::GAccess;"; the load of an owning pointer outside a
     * hierarchy builds its pointee here.
     * @tparam T The concrete pointee to construct.
     * @return A raw owning pointer, adopted by the caller's smart pointer.
     */
    template <typename T>
    static T *construct_raw() {
        return new T();
    }

    /**
     * @brief Whether @ref construct_raw can build a @p T: it has a default constructor that is
     * public, or private in a class that befriends this shim
     */
    template <typename T>
    static constexpr bool CONSTRUCTIBLE = requires { new T(); };
};

/******************************************************************************/
/**
 * @brief Construction seam for the registry's factory of a type whose default constructor is
 * private and reached through an access shim of a library above weft.
 *
 * @b Declared here, without a definition: the library that owns the shim defines it (a user such
 * as Geneva's common library, for its reflection-managed classes), so the archive headers need not
 * include that library. It is only instantiated where a type is registered
 * (@c GEM_REGISTER_ARCHIVABLE), which includes the type's header and hence the definition.
 *
 * @tparam T The concrete reflection-managed type to reconstruct.
 * @return An owning pointer to a freshly default-constructed @p T, as its hierarchy root.
 */
template <typename T>
std::unique_ptr<typename T::gemfony_common_root_t> gem_registry_construct_reflective();

/**
 * @brief Whether @ref gem_registry_construct_reflective can default-construct @p T. False here,
 * as weft knows no such shim; the library that defines the seam specializes it to whether its
 * shim reaches @p T's default constructor (which may be private).
 * @c registerArchivable asks it so that a class without any default constructor is refused at
 * compile time with a message of its own, instead of at link time or with the compiler's own
 * "no matching constructor".
 * @tparam T The concrete type registered for archives
 */
template <typename T>
struct GReflectiveConstructible : std::false_type {};

/******************************************************************************/
// Type traits identifying the finite set of value shapes the codecs handle.

namespace Detail {

template <typename T>
struct is_pair : std::false_type {};
template <typename A, typename B>
struct is_pair<std::pair<A, B>> : std::true_type {};

template <typename T>
struct is_tuple : std::false_type {};
template <typename... Ts>
struct is_tuple<std::tuple<Ts...>> : std::true_type {};

template <typename T>
struct is_std_array : std::false_type {};
template <typename T, std::size_t N>
struct is_std_array<std::array<T, N>> : std::true_type {};

// Key/value associative containers, including the multi-key flavours (whose
// emplace always inserts, so duplicate keys survive a round trip).
template <typename T>
struct is_map : std::false_type {};
template <typename K, typename V, typename... R>
struct is_map<std::map<K, V, R...>> : std::true_type {};
template <typename K, typename V, typename... R>
struct is_map<std::multimap<K, V, R...>> : std::true_type {};
template <typename K, typename V, typename... R>
struct is_map<std::unordered_map<K, V, R...>> : std::true_type {};
template <typename K, typename V, typename... R>
struct is_map<std::unordered_multimap<K, V, R...>> : std::true_type {};

// Sequence and set-like containers: a size, a value_type, iterable, and
// (for load) clearable + able to grow at the end one element at a time. std::forward_list
// is not one: it has no size() and grows only after a position.
template <typename T>
struct is_sequence : std::false_type {};
template <typename T, typename... R>
struct is_sequence<std::vector<T, R...>> : std::true_type {};
template <typename T, typename... R>
struct is_sequence<std::deque<T, R...>> : std::true_type {};
template <typename T, typename... R>
struct is_sequence<std::list<T, R...>> : std::true_type {};
template <typename T, typename... R>
struct is_sequence<std::set<T, R...>> : std::true_type {};
template <typename T, typename... R>
struct is_sequence<std::multiset<T, R...>> : std::true_type {};
template <typename T, typename... R>
struct is_sequence<std::unordered_set<T, R...>> : std::true_type {};
template <typename T, typename... R>
struct is_sequence<std::unordered_multiset<T, R...>> : std::true_type {};

// std::vector<bool> is a proxy-reference specialization: its elements are not
// real bool lvalues, so the generic is_sequence arm of the saving archive (which
// binds each element by reference) cannot handle it. It gets its own arm there,
// serializing bit by bit; the loading archive's generic arm builds each element as
// a value and serves it unchanged.
template <typename T>
inline constexpr bool is_vector_bool_v = std::is_same_v<T, std::vector<bool>>;

// A std::vector of numbers -- of an arithmetic element type other than bool -- is handed to the
// codec whole, through put_array() / get_array(), so that a codec can write and read it in one step.
template <typename T>
struct is_number_vector : std::false_type {};
template <typename T, typename allocator_type>
struct is_number_vector<std::vector<T, allocator_type>>
  : std::bool_constant<std::is_arithmetic_v<T> && not std::is_same_v<T, bool>> {};

template <typename T>
struct is_optional : std::false_type {};
template <typename T>
struct is_optional<std::optional<T>> : std::true_type {};

template <typename T>
struct is_variant : std::false_type {};
template <typename... Ts>
struct is_variant<std::variant<Ts...>> : std::true_type {};

template <typename T>
struct is_complex : std::false_type {};
template <typename T>
struct is_complex<std::complex<T>> : std::true_type {};

template <typename T>
struct is_bitset : std::false_type {};
template <std::size_t N>
struct is_bitset<std::bitset<N>> : std::true_type {};

template <typename T>
struct is_forward_list : std::false_type {};
template <typename T, typename... R>
struct is_forward_list<std::forward_list<T, R...>> : std::true_type {};

/**
 * The deepest nesting of objects a loading archive follows. An archive nests as deep as the object
 * graph that wrote it (a swarm's checkpoint about 43 levels); a deeper one is refused, as the reader
 * would otherwise follow a forged archive of nested pointers until the stack ends.
 */
inline constexpr std::size_t MAX_ARCHIVE_DEPTH = 1024;

template <typename T>
inline constexpr bool is_string_v = std::is_same_v<T, std::string>;

template <typename T>
inline constexpr bool is_path_v = std::is_same_v<T, std::filesystem::path>;

template <typename T>
struct is_atomic : std::false_type {};
template <typename T>
struct is_atomic<std::atomic<T>> : std::true_type {};

// A std::chrono::duration is serialized by its raw count (its Rep). A free
// gem_archive_serialize for a type of namespace std would not be found by ADL, so this is a
// built-in codec arm.
template <typename T>
struct is_chrono_duration : std::false_type {};
template <typename rep_type, typename period_type>
struct is_chrono_duration<std::chrono::duration<rep_type, period_type>> : std::true_type {};

// Owning smart pointers. Only the shapes Weft serializes are matched.
template <typename T>
struct is_smart_ptr : std::false_type {};
template <typename T, typename D>
struct is_smart_ptr<std::unique_ptr<T, D>> : std::true_type {};
template <typename T>
struct is_smart_ptr<std::shared_ptr<T>> : std::true_type {};

// Whether a pointee type belongs to a registered hierarchy (names its root as
// gemfony_common_root_t). Such a pointer is archived with the tag of the object's dynamic type
// through the registry (GArchivePolymorphic.hpp); a pointer outside a hierarchy is serialized
// inline by value (present flag + pointee), needing no registry.
template <typename pointee_type>
concept HasCommonRoot = requires { typename pointee_type::gemfony_common_root_t; };

// Whether a pointer outside a hierarchy may be serialized inline: only when no object of a
// derived type can stand behind it, i.e. the pointee is not polymorphic or is final. A
// pointer to a polymorphic type that is not final does not compile.
template <typename pointee_type>
concept ArchivableInline = not std::is_polymorphic_v<pointee_type> or std::is_final_v<pointee_type>;

// A "value class" is anything not covered above that is (de)serializable in one
// of two ways:
//   - INTRUSIVE: a serialize member reachable via the access shim (checked
//     structurally, so a private serialize + friend access still qualifies);
//   - NON-INTRUSIVE: a free gem_archive_serialize(archive_type&, T&) found by ADL in
//     the type's own namespace, for a type kept free of a serialize member.
// The class dispatch below prefers the member form and otherwise takes the free
// form; a type offering neither trips the static_assert.
template <typename archive_type, typename T>
concept HasMemberSerialize = GAccess::HAS_SERIALIZE<archive_type, T>;

template <typename archive_type, typename T>
concept HasFreeSerialize = requires(archive_type &ar, T &t) { gem_archive_serialize(ar, t); };

template <typename archive_type, typename T>
concept SerializableClass =
    HasMemberSerialize<archive_type, T> || HasFreeSerialize<archive_type, T>;

} // namespace Detail

/******************************************************************************/
/**
 * @brief CRTP dispatch base for a @b saving (output) archive.
 *
 * Implements @c operator& for @ref Nvp, @ref BaseObject, and arbitrary
 * values, decomposing each value into calls on the concrete codec @p derived_type.
 * @p derived_type must provide the saving hooks:
 *   - @c put_bool(bool) / @c put_scalar(Integral) / @c put_fp(FloatingPoint)
 *   - @c put_string(std::string_view)
 *   - @c begin_object() / @c end_object() / @c member(const char*)
 *   - @c begin_seq(std::size_t) / @c end_seq() / @c begin_elem() / @c end_elem()
 *
 * It may provide @c put_array(std::span<const T>) for a std::vector of numbers; without it the
 * default below writes the vector as any other sequence (see @ref put_array).
 *
 * @tparam derived_type The concrete saving codec (CRTP).
 */
template <typename derived_type>
class GOArchiveT : public ArchiveTag {
public:
    static constexpr bool is_saving = true;
    static constexpr bool is_loading = false;

    /** @brief Serializes a named member. @param n The name/value pair. */
    template <typename T>
    derived_type &operator&(const Nvp<T> &n) {
        d().member(n.name);
        return process(n.value);
    }

    /** @brief Serializes only the @p base_type slice of a derived object, inline. @param b The base-object wrapper. */
    template <typename base_type, typename der_type>
    derived_type &operator&(const BaseObject<base_type, der_type> &b) {
        GAccess::serialize(d(), base_slice<base_type>(b.ref));
        return d();
    }

    /** @brief Serializes the @p base_type slice as a named, nested sub-object. @param b The named base-object wrapper. */
    template <typename base_type, typename der_type>
    derived_type &operator&(const NamedBaseObject<base_type, der_type> &b) {
        d().member(b.name);
        d().begin_object();
        GAccess::serialize(d(), base_slice<base_type>(b.ref));
        d().end_object();
        return d();
    }

    /** @brief Serializes a caller-managed raw element range (no stored count). @param a The array wrapper. */
    template <typename T>
    derived_type &operator&(const ArrayWrapper<T> &a) {
        d().begin_raw(a.count);
        for(std::size_t i = 0; i < a.count; ++i) {
            d().begin_elem();
            process(a.data[i]);
            d().end_elem();
        }
        d().end_raw();
        return d();
    }

    /** @brief Serializes a caller-managed raw byte block. @param b The binary wrapper. */
    derived_type &operator&(const BinaryWrapper &b) {
        d().put_bytes(b.data, b.bytes);
        return d();
    }

    /** @brief Serializes an unnamed value. @param v The value to save. */
    template <typename T>
    derived_type &operator&(const T &v) {
        return process(v);
    }

    /** @brief Saves @p v, as @c operator& does. @param v The value to save. */
    template <typename T>
    derived_type &operator<<(const T &v) {
        return *this & v;
    }

    /**
     * @brief The hook for a sequence of numbers: writes the elements of a std::vector whose element
     * type is arithmetic and not bool.
     *
     * This default writes them as any other sequence, one element at a time: @c begin_seq(n), then
     * for each element @c begin_elem(), @c put_scalar() or @c put_fp() and @c end_elem(), then
     * @c end_seq(). So a codec that does not offer the hook writes such a vector as it writes every
     * sequence. A codec may offer its own @c put_array() with this signature, which hides this one,
     * to write the same stream faster (the binary codec appends all elements in one step); it then
     * offers the loading counterpart, @ref GIArchiveT::get_array, as well. Its own version may call
     * this one (@c GOArchiveT<derived_type>::put_array) for the element types it does not handle.
     *
     * @tparam T The element type (arithmetic, not bool)
     * @param values The elements, in order
     */
    template <typename T>
    void put_array(std::span<const T> values) {
        d().begin_seq(values.size());
        for(const T &e : values) {
            d().begin_elem();
            process(e);
            d().end_elem();
        }
        d().end_seq();
    }

private:
    derived_type &d() {
        return static_cast<derived_type &>(*this);
    }

    // Yields the @p base_type slice as a non-const reference regardless of the derived
    // object's constness. A saving archive never mutates what it visits, but a
    // genuinely const derived (e.g. one reached from a const save() member)
    // must still route its base slice through the one serialize() that serves both
    // directions -- so const is cast away here on the save side only.
    template <typename base_type, typename der_type>
    static base_type &base_slice(der_type &derived) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): the save side only, see above
        return const_cast<base_type &>(static_cast<const base_type &>(derived));
    }

    // An optional or an owning pointer outside a hierarchy: an object {present[, value]}
    template <typename T>
    void put_present(T &v) {
        d().begin_object();
        bool present = static_cast<bool>(v);
        d().member("present");
        process(present);
        if(present) {
            d().member("value");
            process(*v);
        }
        d().end_object();
    }

    template <typename T>
    // One if-constexpr arm per value shape; a type instantiates only its own arm.
    // NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity)
    derived_type &process(T &v_in) {
        using U = std::remove_cv_t<T>;
        // A saving archive never mutates what it visits; normalize away any const
        // on the referent so every arm (and the free/member serializers it calls)
        // sees one non-const U&, whether the value arrived through a const
        // container/member (e.g. a by-value save of a const layout) or not.
        // NOLINTNEXTLINE(misc-const-correctness): other arms pass v on to a non-const process()
        U &v = const_cast<U &>(v_in);
        if constexpr(std::is_same_v<U, bool>) {
            d().put_bool(v);
        }
        else if constexpr(std::is_enum_v<U>) {
            const auto raw = std::to_underlying(v);
            d().put_scalar(raw);
        }
        else if constexpr(std::is_integral_v<U>) {
            d().put_scalar(v);
        }
        else if constexpr(std::is_floating_point_v<U>) {
            d().put_fp(v);
        }
        else if constexpr(Detail::is_string_v<U>) {
            d().put_string(std::string_view{v});
        }
        else if constexpr(Detail::is_path_v<U>) {
            d().put_string(v.string());
        }
        else if constexpr(Detail::is_atomic<U>::value) {
            typename U::value_type held = v.load();
            process(held);
        }
        else if constexpr(Detail::is_chrono_duration<U>::value) {
            typename U::rep count = v.count();
            process(count);
        }
        else if constexpr(Detail::is_optional<U>::value) {
            put_present(v);
        }
        else if constexpr(Detail::is_complex<U>::value) {
            typename U::value_type re = v.real();
            typename U::value_type im = v.imag();
            d().begin_object();
            d().member("re");
            process(re);
            d().member("im");
            process(im);
            d().end_object();
        }
        else if constexpr(Detail::is_bitset<U>::value) {
            std::string bits = v.to_string();
            process(bits);
        }
        else if constexpr(std::is_same_v<U, std::monostate>) {
            // The canonical EMPTY variant alternative. It carries no state, but the codecs are
            // structural (the JSON driver needs a value for every member it opened), so it is written
            // as an empty object -- the same shape a stateless serializable class produces.
            d().begin_object();
            d().end_object();
        }
        else if constexpr(Detail::is_variant<U>::value) {
            std::size_t idx = v.index();
            d().begin_object();
            d().member("index");
            process(idx);
            d().member("value");
            std::visit([this](auto &alt) { process(alt); }, v);
            d().end_object();
        }
        else if constexpr(Detail::is_pair<U>::value) {
            d().begin_object();
            d().member("first");
            process(v.first);
            d().member("second");
            process(v.second);
            d().end_object();
        }
        else if constexpr(Detail::is_tuple<U>::value) {
            d().begin_seq(std::tuple_size_v<U>);
            std::apply(
                [&](auto &...elems) { ((d().begin_elem(), process(elems), d().end_elem()), ...); },
                v
            );
            d().end_seq();
        }
        else if constexpr(Detail::is_map<U>::value) {
            d().begin_seq(v.size());
            for(auto &kv : v) {
                d().begin_elem();
                d().begin_object();
                d().member("key");
                process(kv.first);
                d().member("value");
                process(kv.second);
                d().end_object();
                d().end_elem();
            }
            d().end_seq();
        }
        else if constexpr(Detail::is_vector_bool_v<U>) {
            d().begin_seq(v.size());
            for(bool bit : v) {
                d().begin_elem();
                process(bit);
                d().end_elem();
            }
            d().end_seq();
        }
        else if constexpr(Detail::is_number_vector<U>::value) {
            d().put_array(std::span<const typename U::value_type>(v));
        }
        else if constexpr(
            Detail::is_sequence<U>::value || Detail::is_std_array<U>::value ||
            Detail::is_forward_list<U>::value
        ) {
            // std::ranges::distance is size() for a sized container and the walk for forward_list
            d().begin_seq(static_cast<std::size_t>(std::ranges::distance(v)));
            for(auto &e : v) {
                d().begin_elem();
                process(e);
                d().end_elem();
            }
            d().end_seq();
        }
        else if constexpr(Detail::is_smart_ptr<U>::value) {
            if constexpr(Detail::HasCommonRoot<typename U::element_type>) {
                // A pointer of a registered hierarchy: archived by gem_serialize_pointer, found
                // by ADL in GArchivePolymorphic.hpp, which a translation unit archiving such a
                // pointer includes; this base does not depend on the registry or the codecs.
                gem_serialize_pointer(d(), v);
            }
            else {
                // Owning pointer to a type outside a hierarchy: no tag/registry -- just
                // a present flag plus the pointee serialized inline. Reconstructed on
                // load with the pointee's accessible default constructor. Only a type
                // that cannot have a derived object behind the pointer is accepted
                // (Detail::ArchivableInline); serialized inline, a derived object would
                // lose its derived part on every save and load.
                static_assert(
                    Detail::ArchivableInline<typename U::element_type>,
                    "GOArchiveT: a smart pointer to a polymorphic type that is not final is "
                    "archived "
                    "only inside a registered hierarchy: name the root as gemfony_common_root_t "
                    "and register the derived classes (GEM_REGISTER_ARCHIVABLE), or declare the "
                    "type final"
                );
                put_present(v);
            }
        }
        else {
            static_assert(
                Detail::SerializableClass<derived_type, U>,
                "GOArchiveT: type is neither a supported primitive/container/pointer nor a "
                "serializable "
                "class (needs a serialize member reachable via Weft::GAccess, or a non-intrusive "
                "free "
                "gem_archive_serialize(archive_type&, T&) in the type's namespace)"
            );
            d().begin_object();
            if constexpr(Detail::HasMemberSerialize<derived_type, U>) {
                GAccess::serialize(d(), v);
            }
            else {
                gem_archive_serialize(
                    d(),
                    v
                ); // ADL: non-intrusive free serializer in U's namespace
            }
            d().end_object();
        }
        return d();
    }
};

/******************************************************************************/
/**
 * @brief CRTP dispatch base for a @b loading (input) archive.
 *
 * The mirror of @ref GOArchiveT. @p derived_type must provide the loading hooks:
 *   - @c get_bool(bool&) / @c get_scalar(Integral&) / @c get_fp(FloatingPoint&)
 *   - @c get_string(std::string&)
 *   - @c enter_object() / @c leave_object() / @c member(const char*)
 *   - @c begin_seq() -> std::size_t / @c end_seq() / @c begin_elem() / @c end_elem()
 *
 * It may provide @c get_array(std::vector<T, allocator_type>&) for a std::vector of numbers; without
 * it the default below reads the vector as any other sequence (see @ref get_array).
 *
 * @tparam derived_type The concrete loading codec (CRTP).
 */
template <typename derived_type>
class GIArchiveT : public ArchiveTag {
public:
    static constexpr bool is_saving = false;
    static constexpr bool is_loading = true;

    /** @brief Loads a named member. @param n The name/value pair to fill. */
    template <typename T>
    derived_type &operator&(const Nvp<T> &n) {
        d().member(n.name);
        return process(n.value);
    }

    /** @brief Loads only the @p base_type slice of a derived object, inline. @param b The base-object wrapper. */
    template <typename base_type, typename der_type>
    derived_type &operator&(const BaseObject<base_type, der_type> &b) {
        GAccess::serialize(d(), static_cast<base_type &>(b.ref));
        return d();
    }

    /** @brief Loads the @p base_type slice from a named, nested sub-object. @param b The named base-object wrapper. */
    template <typename base_type, typename der_type>
    derived_type &operator&(const NamedBaseObject<base_type, der_type> &b) {
        d().member(b.name);
        d().enter_object();
        GAccess::serialize(d(), static_cast<base_type &>(b.ref));
        d().leave_object();
        return d();
    }

    /** @brief Loads a caller-managed raw element range into a pre-sized buffer. @param a The array wrapper. */
    template <typename T>
    derived_type &operator&(const ArrayWrapper<T> &a) {
        d().begin_raw();
        for(std::size_t i = 0; i < a.count; ++i) {
            d().begin_elem();
            process(a.data[i]);
            d().end_elem();
        }
        d().end_raw();
        return d();
    }

    /** @brief Loads a caller-managed raw byte block into a pre-sized buffer. @param b The binary wrapper. */
    derived_type &operator&(const BinaryWrapper &b) {
        d().get_bytes(b.data, b.bytes);
        return d();
    }

    /** @brief Loads an unnamed value. @param v The value to fill. */
    template <typename T>
    derived_type &operator&(T &v) {
        return process(v);
    }

    /** @brief Loads @p v, as @c operator& does. @param v The value to fill. */
    template <typename T>
    derived_type &operator>>(T &v) {
        return *this & v;
    }

    /**
     * @brief The hook for a sequence of numbers: reads the elements of a std::vector whose element
     * type is arithmetic and not bool, replacing its content.
     *
     * This default reads them as any other sequence, one element at a time: @c begin_seq() for the
     * count, then for each element @c begin_elem(), @c get_scalar() or @c get_fp() and
     * @c end_elem(), then @c end_seq(). The vector grows only by elements actually read, so a count
     * larger than the input ends in the codec's own exception, not in a huge allocation. A codec
     * that writes such a vector with its own @ref GOArchiveT::put_array reads it with its own
     * @c get_array() of this signature, which hides this one; it must check that the input holds
     * the elements before it allocates room for them.
     *
     * @tparam T The element type (arithmetic, not bool)
     * @tparam allocator_type The allocator of the vector
     * @param values The vector to fill
     */
    template <typename T, typename allocator_type>
    void get_array(std::vector<T, allocator_type> &values) {
        const std::size_t n = d().begin_seq();
        values.clear();
        for(std::size_t i = 0; i < n; ++i) {
            d().begin_elem();
            T elem{};
            process(elem);
            d().end_elem();
            values.push_back(elem);
        }
        d().end_seq();
    }

private:
    derived_type &d() {
        return static_cast<derived_type &>(*this);
    }

    /**
     * @brief A type of fixed size (std::tuple, std::array) takes exactly its number of elements:
     * another count in the archive would leave everything after it to be read from the wrong
     * place. An archive that reports a wrong length itself, with the place in its document (the
     * JSON archive), declares reports_sequence_length and is left to do so.
     * @param found The element count the archive holds
     * @param expected The number of elements of the type that is loaded
     */
    static void require_count(std::size_t found, std::size_t expected) {
        if constexpr(requires { requires derived_type::reports_sequence_length; }) {
            return;
        }
        if(found != expected) {
            throw GWeftException(
                GWeftErrorStreamer()
                << "In GIArchiveT: the archive holds a sequence of " << found
                << " element(s) where a tuple or array of " << expected
                << " is loaded. Malformed archive, or an archive of another type." << '\n'
            );
        }
    }

    template <typename T>
    // One if-constexpr arm per value shape; a type instantiates only its own arm.
    // NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity)
    derived_type &process(T &v) {
        using U = std::remove_cv_t<T>;
        if constexpr(std::is_same_v<U, bool>) {
            d().get_bool(v);
        }
        else if constexpr(std::is_enum_v<U>) {
            std::underlying_type_t<U> raw{};
            d().get_scalar(raw);
            v = static_cast<U>(raw);
        }
        else if constexpr(std::is_integral_v<U>) {
            d().get_scalar(v);
        }
        else if constexpr(std::is_floating_point_v<U>) {
            d().get_fp(v);
        }
        else if constexpr(Detail::is_string_v<U>) {
            d().get_string(v);
        }
        else if constexpr(Detail::is_path_v<U>) {
            std::string s;
            d().get_string(s);
            v = std::filesystem::path{std::move(s)};
        }
        else if constexpr(Detail::is_atomic<U>::value) {
            typename U::value_type held{};
            process(held);
            v.store(held);
        }
        else if constexpr(Detail::is_chrono_duration<U>::value) {
            typename U::rep count{};
            process(count);
            v = U(count);
        }
        else if constexpr(Detail::is_optional<U>::value) {
            d().enter_object();
            bool present = false;
            d().member("present");
            process(present);
            if(present) {
                typename U::value_type tmp{};
                d().member("value");
                process(tmp);
                v = std::move(tmp);
            }
            else {
                v.reset();
            }
            d().leave_object();
        }
        else if constexpr(Detail::is_complex<U>::value) {
            typename U::value_type re{};
            typename U::value_type im{};
            d().enter_object();
            d().member("re");
            process(re);
            d().member("im");
            process(im);
            d().leave_object();
            v = U{re, im};
        }
        else if constexpr(Detail::is_bitset<U>::value) {
            std::string bits;
            process(bits);
            // The characters come from the archive. std::bitset would fill or drop bits for a string
            // of another length and throw its own exception for a character that is no bit.
            if(bits.size() != v.size()) {
                throw GWeftException(
                    GWeftErrorStreamer()
                    << "In GIArchiveT: the archive holds a bitset of " << bits.size()
                    << " characters where a bitset of " << v.size()
                    << " bits is loaded. Malformed archive." << '\n'
                );
            }
            if(const auto at = bits.find_first_not_of("01"); at != std::string::npos) {
                throw GWeftException(
                    GWeftErrorStreamer() << "In GIArchiveT: the character '" << bits[at]
                                         << "' of a bitset in the archive is no bit. "
                                         << "Malformed archive." << '\n'
                );
            }
            v = U{bits};
        }
        else if constexpr(std::is_same_v<U, std::monostate>) {
            // The canonical EMPTY variant alternative -- written as an empty object (see the saving
            // side); consume that object so the stream position stays in step.
            d().enter_object();
            d().leave_object();
        }
        else if constexpr(Detail::is_variant<U>::value) {
            d().enter_object();
            std::size_t idx = 0;
            d().member("index");
            process(idx);
            // The index comes from the stream. One past the last alternative would match none
            // below and leave the variant unchanged with its value unread.
            if(idx >= std::variant_size_v<U>) {
                throw GWeftException(
                    GWeftErrorStreamer()
                    << "In GIArchiveT: variant index " << idx
                    << " is out of range (the variant has "
                    << std::variant_size_v<U> << " alternatives). Malformed archive." << '\n'
                );
            }
            d().member("value");
            // Runtime index -> compile-time alternative: read the alternative that
            // matches the stored index and assign it into the variant.
            [&]<std::size_t... INDICES>(std::index_sequence<INDICES...>) {
                (((INDICES == idx) ? (void)[&] {
                     std::variant_alternative_t<INDICES, U> alt{};
                     process(alt);
                     v = std::move(alt);
                 }()
                                   : (void)0),
                 ...);
            }(std::make_index_sequence<std::variant_size_v<U>>{});
            d().leave_object();
        }
        else if constexpr(Detail::is_forward_list<U>::value) {
            const std::size_t n = d().begin_seq();
            v.clear();
            auto it = v.before_begin();
            for(std::size_t i = 0; i < n; ++i) {
                d().begin_elem();
                typename U::value_type e{};
                process(e);
                d().end_elem();
                it = v.insert_after(it, std::move(e));
            }
            d().end_seq();
        }
        else if constexpr(Detail::is_pair<U>::value) {
            d().enter_object();
            d().member("first");
            process(const_cast<std::remove_const_t<typename U::first_type> &>(v.first));
            d().member("second");
            process(v.second);
            d().leave_object();
        }
        else if constexpr(Detail::is_tuple<U>::value) {
            require_count(d().begin_seq(), std::tuple_size_v<U>);
            std::apply(
                [&](auto &...elems) { ((d().begin_elem(), process(elems), d().end_elem()), ...); },
                v
            );
            d().end_seq();
        }
        else if constexpr(Detail::is_std_array<U>::value) {
            require_count(d().begin_seq(), v.size());
            for(auto &e : v) {
                d().begin_elem();
                process(e);
                d().end_elem();
            }
            d().end_seq();
        }
        else if constexpr(Detail::is_map<U>::value) {
            const std::size_t n = d().begin_seq();
            v.clear();
            for(std::size_t i = 0; i < n; ++i) {
                d().begin_elem();
                d().enter_object();
                typename U::key_type key{};
                typename U::mapped_type mapped{};
                d().member("key");
                process(key);
                d().member("value");
                process(mapped);
                d().leave_object();
                d().end_elem();
                v.emplace(std::move(key), std::move(mapped));
            }
            d().end_seq();
        }
        else if constexpr(Detail::is_number_vector<U>::value) {
            d().get_array(v);
        }
        else if constexpr(Detail::is_sequence<U>::value) {
            // Serves std::vector<bool> as well: each element is built as a value, never bound to a
            // proxy reference. No reserve(n): n is read from the stream, and a forged count would
            // become a huge allocation. The container grows only by elements actually read, so a
            // count larger than the input ends in the codec's underflow exception.
            const std::size_t n = d().begin_seq();
            v.clear();
            for(std::size_t i = 0; i < n; ++i) {
                d().begin_elem();
                typename U::value_type elem{};
                process(elem);
                d().end_elem();
                // At the end of a sequence; for a set the hint of input written in order
                v.insert(v.end(), std::move(elem));
            }
            d().end_seq();
        }
        else if constexpr(Detail::is_smart_ptr<U>::value) {
            if constexpr(Detail::HasCommonRoot<typename U::element_type>) {
                // A pointer of a registered hierarchy -- see GOArchiveT.
                gem_serialize_pointer(d(), v);
            }
            else {
                // Owning pointer to a type outside a hierarchy -- see GOArchiveT.
                static_assert(
                    Detail::ArchivableInline<typename U::element_type>,
                    "GIArchiveT: a smart pointer to a polymorphic type that is not final is "
                    "archived "
                    "only inside a registered hierarchy: name the root as gemfony_common_root_t "
                    "and register the derived classes (GEM_REGISTER_ARCHIVABLE), or declare the "
                    "type final"
                );
                d().enter_object();
                bool present = false;
                d().member("present");
                process(present);
                if(present) {
                    // reset(ptr) serves shared_ptr and a unique_ptr with any deleter alike
                    // (make_unique cannot build a unique_ptr<T, D>). The access shim reaches a
                    // public default constructor and a private one of a pointee that befriends it.
                    v.reset(GAccess::construct_raw<typename U::element_type>());
                    d().member("value");
                    process(*v);
                }
                else {
                    v.reset();
                }
                d().leave_object();
            }
        }
        else {
            static_assert(
                Detail::SerializableClass<derived_type, U>,
                "GIArchiveT: type is neither a supported primitive/container/pointer nor a "
                "serializable "
                "class (needs a serialize member reachable via Weft::GAccess, or a non-intrusive "
                "free "
                "gem_archive_serialize(archive_type&, T&) in the type's namespace)"
            );
            d().enter_object();
            if constexpr(Detail::HasMemberSerialize<derived_type, U>) {
                GAccess::serialize(d(), v);
            }
            else {
                gem_archive_serialize(
                    d(),
                    v
                ); // ADL: non-intrusive free serializer in U's namespace
            }
            d().leave_object();
        }
        return d();
    }
};

/******************************************************************************/

} // namespace Gem::Weft

/**
 * @brief Serializes a named member, deducing the name from the identifier:
 * @c "ar & GEM_NVP(x)" is @c "ar & makeNvp(\"x\", x)".
 */
#define GEM_NVP(member) ::Gem::Weft::makeNvp(#member, member)
