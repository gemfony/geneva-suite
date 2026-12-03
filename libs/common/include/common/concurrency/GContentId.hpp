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

// Standard headers go here
#include <bit>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <type_traits>

// Boost headers go here

// Geneva headers go here

namespace Gem::Common::Concurrency {

/******************************************************************************/
/**
 * A 128-bit content id: a hash of a blob's bytes, as two 64-bit words. It keys a
 * GContentAddressedStoreT (through the std::hash below) and orders an ordered map. Being derived
 * from the content -- not from a pointer or a counter -- it is the same in every process that hashes
 * the same bytes, so two ends of a link can name a blob by its id.
 */
struct GContentId128 {
    std::uint64_t hi = 0; ///< The high 64 bits of the hash
    std::uint64_t lo = 0; ///< The low 64 bits of the hash

    /** @brief Ids are equal when both words are; they are ordered by hi, then by lo */
    auto operator<=>(const GContentId128 &) const = default;
};

/******************************************************************************/
/**
 * Computes a GContentId128 incrementally over the bytes it is given: a two-lane 64-bit FNV-1a. The
 * lanes start from different bases, and the second is rotated after each byte, so that together
 * they give 128 bits. It is fast and not cryptographic; a user for whom a collision would do harm
 * compares the content as well (geneva's genome layout does).
 *
 * The id depends on the bytes only, so it stays the same from run to run and from process to
 * process on machines of the same byte order. value() hashes the object representation of a value,
 * so the id of a multi-byte value differs between byte orders.
 */
class GContentHasher128 {
public:
    /** @brief Folds one byte into both lanes. @param byte The byte to absorb */
    void absorb(std::uint8_t byte) noexcept {
        hi_ = (hi_ ^ byte) * PRIME;
        lo_ = (lo_ ^ byte) * PRIME;
        lo_ = std::rotl(lo_, 13); // the rotation makes the two lanes diverge
    }

    /**
     * @brief Folds the object representation of a trivially copyable value into the hash.
     * @tparam T The type of the value
     * @param v The value whose bytes are absorbed
     */
    template <typename T>
    void value(T v) noexcept {
        static_assert(std::is_trivially_copyable_v<T>, "value() hashes the object representation");
        const auto *bytes = reinterpret_cast<const unsigned char *>(&v);
        for(std::size_t k = 0; k < sizeof(T); ++k) {
            absorb(bytes[k]);
        }
    }

    /**
     * @brief Folds a string, preceded by its length, so that "ab" + "c" and "a" + "bc" differ.
     * @param s The string to absorb
     */
    void string(const std::string &s) noexcept {
        value<std::uint64_t>(s.size());
        for(char const c : s) {
            absorb(static_cast<std::uint8_t>(c));
        }
    }

    /** @brief The id of everything absorbed so far. @return The two lanes as a GContentId128 */
    [[nodiscard]] GContentId128 id() const noexcept {
        return GContentId128{.hi = hi_, .lo = lo_};
    }

private:
    static constexpr std::uint64_t BASIS = 14695981039346656037ULL; ///< The FNV-1a offset basis
    static constexpr std::uint64_t PRIME = 1099511628211ULL;        ///< The 64-bit FNV prime

    std::uint64_t hi_ = BASIS;                         ///< Lane 1, the high word of the id
    std::uint64_t lo_ = BASIS ^ 0x9E3779B97F4A7C15ULL; ///< Lane 2, from a base of its own
};

/******************************************************************************/

} /* namespace Gem::Common::Concurrency */

/******************************************************************************/
/** @brief Hashes a GContentId128 into a std::size_t, so that the id can key an unordered map */
template <>
struct std::hash<Gem::Common::Concurrency::GContentId128> {
    /**
     * @brief The id is a strong hash already; the two words are mixed into one.
     * @param id The id to hash @return A std::size_t hash of the id
     */
    std::size_t operator()(const Gem::Common::Concurrency::GContentId128 &id) const noexcept {
        return static_cast<std::size_t>(
            id.hi ^ (id.lo + 0x9E3779B97F4A7C15ULL + (id.hi << 6) + (id.hi >> 2))
        );
    }
};

/******************************************************************************/
