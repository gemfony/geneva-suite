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
#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>

// Boost headers go here

// Geneva headers go here
#include "weft/GWeftError.hpp"

/******************************************************************************/
/**
 * @file GByteOrder.hpp
 * @brief Numbers in little-endian byte order: appended to a byte buffer and read back from one,
 * the same on every host. The binary archive (GBinaryArchive.hpp) writes its numbers with them; so
 * does any other binary format with a fixed byte order -- a frame length on the wire, the fields of
 * a ZIP container, the data of a numpy array.
 */
/******************************************************************************/

namespace Gem::Weft {

/** @brief A number these functions write: an integer (signed ones as their two's-complement bits)
 *  or an IEEE-754 @c float / @c double. @c bool and @c long @c double are not among them. */
template <typename T>
concept LittleEndianValue = (std::integral<T> && not std::same_as<T, bool>) ||
                            std::same_as<T, float> || std::same_as<T, double>;

namespace detail {

/** @brief Byte-swaps @p u to little-endian storage order on a big-endian host; identity on
 *  little-endian. Its own inverse. */
template <typename uint_type>
constexpr uint_type to_le(uint_type u) noexcept {
    static_assert(std::is_unsigned_v<uint_type>);
    if constexpr(std::endian::native == std::endian::big) {
        return std::byteswap(u);
    }
    else {
        return u;
    }
}

/** @brief The unsigned integer of the same width as @p T, which carries its bits (binary32 and
 *  binary64 for @c float and @c double) */
template <LittleEndianValue T>
using le_bits_type = typename std::conditional_t<
    std::is_floating_point_v<T>,
    std::conditional<sizeof(T) == 4, std::uint32_t, std::uint64_t>,
    std::make_unsigned<T>>::type;

} // namespace detail

/******************************************************************************/
/**
 * @brief Appends @p value to @p buffer in little-endian byte order, at its natural width.
 *
 * @param buffer The byte buffer to append to
 * @param value The number
 */
template <LittleEndianValue value_type>
void appendLittleEndian(std::string &buffer, value_type value) {
    using bits_type = detail::le_bits_type<value_type>;
    const auto bytes = std::bit_cast<std::array<char, sizeof(bits_type)>>(
        detail::to_le(std::bit_cast<bits_type>(value))
    );
    buffer.append(bytes.data(), bytes.size());
}

/**
 * @brief Reads a number written by appendLittleEndian() from the first bytes of @p bytes.
 *
 * @tparam value_type The type of the number
 * @param bytes The bytes; those after the number are not looked at
 * @return The number
 * @throws weft_exception if @p bytes is shorter than the number
 */
template <LittleEndianValue value_type>
[[nodiscard]] value_type readLittleEndian(std::string_view bytes) {
    using bits_type = detail::le_bits_type<value_type>;
    std::array<char, sizeof(bits_type)> raw{};
    if(bytes.size() < raw.size()) {
        throw weft_exception(
            weft_error_streamer() << "In readLittleEndian(): a number of " << raw.size()
                                  << " bytes cannot be read from " << bytes.size() << " bytes\n"
        );
    }
    std::copy_n(bytes.begin(), raw.size(), raw.begin());
    return std::bit_cast<value_type>(detail::to_le(std::bit_cast<bits_type>(raw)));
}

/******************************************************************************/

} // namespace Gem::Weft
