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
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "weft/GArchive.hpp"
#include "weft/GByteOrder.hpp"
#include "weft/GWeftError.hpp"

namespace Gem::Weft {

/******************************************************************************/
/**
 * @file GBinaryArchive.hpp
 * @brief The compact binary codec of the @c GArchive family (the default wire
 * format): a flat, self-contained little-endian byte stream with no field names.
 *
 * @par Format
 * Scalars are stored at their natural width, little-endian (byte-swapped on a
 * big-endian host so the stream is canonical LE). @c bool is one byte;
 * @c float / @c double are the little-endian IEEE-754 binary32 / binary64 bit
 * patterns; @c long @c double is a little-endian IEEE-754 binary128 (16 bytes,
 * see the portability note). A string and every container are length-prefixed by
 * a 64-bit count. Object/element framing carries no bytes -- structure is implicit
 * in the fixed member walk, which is identical on save and load.
 *
 * @par Portability
 * All floating-point and integer encodings are endian-canonical (LE) and
 * architecture-portable. @c long @c double is widened to and stored as IEEE-754
 * binary128, so x86-64's 80-bit extended format and AArch64's native binary128
 * encode identically on the wire (the 80->128 widening is lossless), and the
 * encoding carries none of the indeterminate padding an 80-bit @c long @c double
 * holds in its 16-byte slot. On a toolchain with no 128-bit float type
 * (@c __SIZEOF_FLOAT128__ undefined) the codec falls back to raw platform bytes,
 * which round-trip bit-exactly only within one architecture.
 */
/******************************************************************************/

namespace Detail {

#ifdef __SIZEOF_FLOAT128__
static_assert(sizeof(__float128) == 16, "binary128 must be 16 bytes");

/**
 * @brief Encodes a @c long @c double as a little-endian IEEE-754 binary128 (16 bytes), widened
 * through @c __float128 (see the file's portability note). The widening is lossless: binary128's
 * 113-bit significand holds the 64 bits of the 80-bit format.
 */
inline std::array<std::byte, 16> longDoubleToLe128(long double v) noexcept {
    auto raw = std::bit_cast<std::array<std::byte, 16>>(static_cast<__float128>(v));
    if constexpr(std::endian::native == std::endian::big) {
        std::ranges::reverse(raw);
    }
    return raw;
}

/** @brief The inverse of @ref longDoubleToLe128: decodes a LE binary128 to @c long @c double. */
inline long double le128ToLongDouble(std::array<std::byte, 16> raw) noexcept {
    if constexpr(std::endian::native == std::endian::big) {
        std::ranges::reverse(raw);
    }
    return static_cast<long double>(std::bit_cast<__float128>(raw));
}
#endif

/**
 * @brief Whether a number of type @p T is stored as its own bytes: an integer, a float or a double on
 * a little-endian host, where the canonical little-endian encoding is the value's representation.
 * Then a whole array of them is stored as one block of bytes.
 */
template <typename T>
inline constexpr bool STORED_AS_IS =
    std::endian::native == std::endian::little &&
    (std::is_integral_v<T> || std::is_same_v<T, float> || std::is_same_v<T, double>) &&
    not std::is_same_v<T, bool>;

} // namespace Detail

/******************************************************************************/
/**
 * @brief The saving (output) binary codec. Accumulates the encoded stream in a
 * @c std::string, retrievable via @ref str().
 */
class GBinaryOArchive : public GOArchiveT<GBinaryOArchive> {
public:
    GBinaryOArchive() = default;
    /**
     * @brief Starts with @p prefix: what is written is appended to it, so that a frame head
     * written before the archive and the archive end up in one buffer without a copy.
     * @param prefix The bytes the encoded stream follows
     */
    explicit GBinaryOArchive(std::string prefix)
      : buffer_(std::move(prefix)) {
    }

    /** @brief The accumulated encoded byte stream. */
    [[nodiscard]] const std::string &str() const {
        return buffer_;
    }
    /** @brief Moves the accumulated byte stream out (leaving this archive empty). */
    [[nodiscard]] std::string take() {
        return std::move(buffer_);
    }

    // --- primitive hooks (called by GOArchiveT) ---------------------------

    /** @brief Writes a boolean as a single 0/1 byte. @param b The value. */
    void put_bool(bool b) {
        buffer_.push_back(b ? char{1} : char{0});
    }

    /** @brief Writes an integer at its natural width, little-endian. @param v The value. */
    template <typename int_type>
    void put_scalar(int_type v) {
        static_assert(std::is_integral_v<int_type>);
        appendLittleEndian(buffer_, v);
    }

    /**
     * @brief Writes a floating-point value as a canonical LE IEEE-754 bit pattern (binary32/64, or
     * binary128 for long double). @param v The value.
     */
    template <typename float_type>
    void put_fp(float_type v) {
        static_assert(std::is_floating_point_v<float_type>);
        if constexpr(std::is_same_v<float_type, float> || std::is_same_v<float_type, double>) {
            appendLittleEndian(buffer_, v);
        }
        else {
#ifdef __SIZEOF_FLOAT128__
            auto raw = Detail::longDoubleToLe128(v);
            put_bytes(raw.data(), raw.size());
#else
            // No 128-bit float type on this toolchain: fall back to raw platform bytes. Round-trips
            // bit-exactly within one binary on one architecture, but is not cross-arch portable.
            put_bytes(&v, sizeof(v));
#endif
        }
    }

    /** @brief Writes a string as a 64-bit length prefix followed by its bytes. @param s The string. */
    void put_string(std::string_view s) {
        put_scalar(static_cast<std::uint64_t>(s.size()));
        buffer_.append(s.data(), s.size());
    }

    /**
     * @brief Writes a sequence of numbers: the 64-bit count, then the elements. Where the numbers
     * are stored as their own bytes (Detail::STORED_AS_IS) all elements are appended in one step;
     * otherwise (a long double, a big-endian host) they are written one by one. The bytes are the
     * same either way. @param values The elements
     */
    template <typename T>
    void put_array(std::span<const T> values) {
        if constexpr(Detail::STORED_AS_IS<T>) {
            begin_seq(values.size());
            put_bytes(values.data(), values.size_bytes());
        }
        else {
            GOArchiveT<GBinaryOArchive>::put_array(values);
        }
    }

    // --- framing hooks (structure is implicit in binary -> mostly no-ops) --

    /** @brief The number of bytes written so far. */
    [[nodiscard]] std::size_t position() const {
        return buffer_.size();
    }
    /** @brief Opens a nested object; one nested deeper than Detail::MAX_ARCHIVE_DEPTH throws. */
    void begin_object() {
        if(++depth_ > Detail::MAX_ARCHIVE_DEPTH) {
            throw GWeftException(
                GWeftErrorStreamer()
                << "In GBinaryOArchive: the value is nested deeper than "
                << Detail::MAX_ARCHIVE_DEPTH << " objects, no archive could be read back." << '\n'
            );
        }
    }
    void end_object() {
        --depth_;
    }
    void member(const char * /*name*/) {
    }
    /** @brief Writes a container's element count as a 64-bit prefix. @param n The element count. */
    void begin_seq(std::size_t n) {
        put_scalar(static_cast<std::uint64_t>(n));
    }
    void end_seq() {
    }
    void begin_elem() {
    }
    void end_elem() {
    }

    // Raw caller-managed range framing (makeArray / makeBinary): the count is
    // caller-managed and NOT written, so these carry no bytes in binary.
    void begin_raw(std::size_t /*n*/) {
    }
    void end_raw() {
    }
    /** @brief Writes @p n opaque bytes verbatim. @param p The block address. @param n The byte count. */
    void put_bytes(const void *p, std::size_t n) {
        buffer_.append(static_cast<const char *>(p), n);
    }

private:
    std::string buffer_;
    std::size_t depth_ = 0; // the number of objects opened and not yet closed
};

/******************************************************************************/
/**
 * @brief The loading (input) binary codec. Reads from a caller-owned byte view
 * with a monotonically advancing cursor; underflow throws.
 */
class GBinaryIArchive : public GIArchiveT<GBinaryIArchive> {
public:
    /** @brief Constructs a reader over @p data (which must outlive this archive). @param data The encoded stream. */
    explicit GBinaryIArchive(std::string_view data)
      : data_(data) {
    }

    /** @brief Whether every byte has been consumed (a well-formed full read ends here). */
    [[nodiscard]] bool exhausted() const {
        return pos_ == data_.size();
    }

    /**
     * @brief Refuses a stream that goes on behind what was read: for a reader whose value is all the
     * stream may hold (the JSON codec refuses such a text when it parses it).
     */
    void requireExhausted() const {
        if(not exhausted()) {
            throw GWeftException(
                GWeftErrorStreamer()
                << "In GBinaryIArchive: " << data_.size() - pos_
                << " byte(s) follow the value in a " << data_.size() << "-byte stream (cursor at "
                << pos_ << "). Malformed archive, or an archive of another type." << '\n'
            );
        }
    }

    // --- primitive hooks (called by GIArchiveT) ---------------------------

    /** @brief Reads a single 0/1 byte into @p b. @param b The value to fill. */
    void get_bool(bool &b) {
        char c = 0;
        get_bytes(&c, 1);
        b = (c != 0);
    }

    /** @brief Reads a natural-width little-endian integer into @p v. @param v The value to fill. */
    template <typename int_type>
    void get_scalar(int_type &v) {
        static_assert(std::is_integral_v<int_type>);
        v = readLittleEndian<int_type>(take(sizeof(int_type)));
    }

    /** @brief Reads a floating-point value into @p v (as put_fp() wrote it). */
    template <typename float_type>
    void get_fp(float_type &v) {
        static_assert(std::is_floating_point_v<float_type>);
        if constexpr(std::is_same_v<float_type, float> || std::is_same_v<float_type, double>) {
            v = readLittleEndian<float_type>(take(sizeof(float_type)));
        }
        else {
#ifdef __SIZEOF_FLOAT128__
            // long double: decode the little-endian binary128 written by put_fp (see
            // Detail::le128ToLongDouble). The 128->native narrowing is exact for the value ranges
            // an 80-bit or binary128 long double can represent.
            std::array<std::byte, 16> raw{};
            get_bytes(raw.data(), raw.size());
            v = Detail::le128ToLongDouble(raw);
#else
            get_bytes(&v, sizeof(v));
#endif
        }
    }

    /**
     * @brief Reads a sequence of numbers as put_array() wrote it, replacing the content of
     * @p values. The count comes from the stream, so the elements must be there before room is
     * made for them: a count beyond the input throws before anything is allocated.
     * @param values The vector to fill
     */
    template <typename T, typename allocator_type>
    void get_array(std::vector<T, allocator_type> &values) {
        if constexpr(Detail::STORED_AS_IS<T>) {
            const std::size_t n = begin_seq();
            const std::size_t remaining = data_.size() - pos_;
            if(n > remaining / sizeof(T)) {
                throw GWeftException(
                    GWeftErrorStreamer()
                    << "In GBinaryIArchive: attempt to read " << n << " element(s) of " << sizeof(T)
                    << " byte(s) with only " << remaining << " byte(s) left in a " << data_.size()
                    << "-byte stream (cursor at " << pos_ << "). Truncated or malformed archive."
                    << '\n'
                );
            }
            values.resize(n);
            if(n > 0) {
                get_bytes(values.data(), n * sizeof(T));
            }
        }
        else {
            GIArchiveT<GBinaryIArchive>::get_array(values);
        }
    }

    /** @brief Reads a length-prefixed string into @p s. @param s The string to fill. */
    void get_string(std::string &s) {
        std::uint64_t n = 0;
        get_scalar(n);
        require(n); // before the narrowing to std::size_t, which could wrap a forged length
        s.assign(take(static_cast<std::size_t>(n)));
    }

    // --- framing hooks ----------------------------------------------------

    /** @brief The number of bytes read so far. */
    [[nodiscard]] std::size_t position() const {
        return pos_;
    }
    /** @brief Enters a nested object; one nested deeper than Detail::MAX_ARCHIVE_DEPTH throws. */
    void enter_object() {
        if(++depth_ > Detail::MAX_ARCHIVE_DEPTH) {
            throw GWeftException(
                GWeftErrorStreamer() << "In GBinaryIArchive: the archive is nested deeper than "
                                     << Detail::MAX_ARCHIVE_DEPTH << " objects (cursor at " << pos_
                                     << "). Malformed archive." << '\n'
            );
        }
    }
    void leave_object() {
        --depth_;
    }
    void member(const char * /*name*/) {
    }
    /** @brief Reads a container's 64-bit element count. @return The element count. */
    std::size_t begin_seq() {
        std::uint64_t n = 0;
        get_scalar(n);
        return static_cast<std::size_t>(n);
    }
    void end_seq() {
    }
    void begin_elem() {
    }
    void end_elem() {
    }

    // Raw caller-managed range framing (makeArray / makeBinary): no count read.
    void begin_raw() {
    }
    void end_raw() {
    }
    /** @brief Reads @p n opaque bytes verbatim into @p p. @param p The pre-sized destination. @param n The byte count. */
    void get_bytes(void *p, std::size_t n) {
        std::memcpy(p, take(n).data(), n);
    }

private:
    // n may be a length taken from the stream. The check subtracts instead of adding: pos_ never
    // exceeds data_.size(), so the remaining count cannot wrap, while pos_ + n would wrap for a
    // forged length near 2^64 and let the read pass the end of the buffer.
    void require(std::uint64_t n) const {
        const std::size_t remaining = data_.size() - pos_;
        if(n > remaining) {
            throw GWeftException(
                GWeftErrorStreamer()
                << "In GBinaryIArchive: attempt to read " << n << " byte(s) with only " << remaining
                << " left in a " << data_.size() << "-byte stream (cursor at " << pos_
                << "). Truncated or malformed archive." << '\n'
            );
        }
    }
    // The next n bytes of the stream (checked by require()); the cursor moves past them.
    std::string_view take(std::size_t n) {
        require(n);
        const std::string_view bytes = data_.substr(pos_, n);
        pos_ += n;
        return bytes;
    }

    std::string_view data_;
    std::size_t pos_ = 0;
    std::size_t depth_ = 0; // the number of objects entered and not yet left
};

/******************************************************************************/

} // namespace Gem::Weft
