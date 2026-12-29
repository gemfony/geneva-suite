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
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>
#include <version>

// Boost headers go here
#include <boost/json/array.hpp>
#include <boost/json/kind.hpp>
#include <boost/json/object.hpp>
#include <boost/json/parse.hpp>
#include <boost/json/parse_options.hpp>
#include <boost/json/serialize.hpp>
#include <boost/json/string.hpp>
#include <boost/json/value.hpp>
#include <boost/system/error_code.hpp>

// Geneva headers go here
#include "weft/GArchive.hpp"
#include "weft/GWeftError.hpp"

namespace Gem::Weft {

namespace Detail {
/** @brief The exact hexadecimal text of a long double, for a library without an exact std::to_chars */
[[nodiscard]] std::string longDoubleToHex(long double v);
/** @brief Reads a long double from its hexadecimal text, for a library without std::from_chars */
[[nodiscard]] bool longDoubleFromHex(std::string_view text, long double &v);
/** @brief The key of the object that holds a text that is no UTF-8, in the place of its string */
inline constexpr std::string_view NOT_UTF8_KEY = "not_utf8";
/** @brief A text that is no UTF-8 as one that is, its other bytes as "\\xfc"; none for one that is UTF-8 */
[[nodiscard]] std::optional<std::string> escapeNotUtf8(std::string_view text);
/** @brief Reads a text from what escapeNotUtf8() made of it; none if it is no such text */
[[nodiscard]] std::optional<std::string> unescapeNotUtf8(std::string_view escaped);
} // namespace Detail

/******************************************************************************/
/**
 * @file GJsonArchive.hpp
 * @brief The human-readable JSON codec of the @c GArchive family (the
 * inspectable checkpoint format), built on @c boost::json (already a
 * dependency).
 *
 * @par Format
 * A serializable class becomes a JSON object keyed by member name; a container
 * becomes a JSON array; @c pair and @c map entries become @c {"first","second"}
 * / @c {"key","value"} objects. Floating-point values are stored as exact,
 * re-parseable strings rather than JSON numbers: @c float / @c double as their
 * shortest round-trip-exact decimal, and @c long @c double as an exact hexadecimal
 * float (e.g. @c "a.aaaaaaaaaaaaaabp-5", without a @c 0x prefix). Both are written
 * with @c std::to_chars and read with @c std::from_chars, which do not follow the
 * C locale: an archive written after a program set a decimal-comma @c LC_NUMERIC
 * reads anywhere. A standard library without the complete @c std::to_chars /
 * @c std::from_chars (feature-test macro @c __cpp_lib_to_chars; libc++, whose
 * @c std::to_chars of a @c long @c double rounds it to a @c double and which has
 * no @c std::from_chars for it) writes and reads a @c long @c double through
 * Detail::longDoubleToHex() and Detail::longDoubleFromHex() instead. Strings are used because boost::json's number serializer is not
 * round-trip-exact for every double, and because a JSON number can hold neither a
 * @c long @c double nor a NaN/Inf; the decimal form stays human-readable.
 *
 * @par Text that is no UTF-8
 * A JSON document is UTF-8, a @c std::string or a path may hold any bytes. A text that is UTF-8 is a
 * JSON string. One that is not (a file name in Latin-1, a text cut in the middle of a character) is
 * an object in the place of the string, @c {"not_utf8":"M\\\\xfcller.dat"} in the document: the text with
 * each byte that belongs to no character as @c \\x and two hexadecimal digits, and each backslash
 * doubled. It is read back byte for byte, and as the mark is an object, no string is taken for it.
 *
 * @par Tree assembly (save)
 * Values are built bottom-up on an owned-node stack: @c begin_object /
 * @c begin_seq push an empty node, members/elements are attached into the top
 * node, and @c end_object / @c end_seq pop the completed node and move it into
 * its parent. Nothing holds a pointer into a @c boost::json container across an
 * insertion, so container reallocation cannot dangle. Each stack frame captures
 * the member key in force when it was opened, so a nested node is attached under
 * the right key even though inner @c member() calls overwrite the pending key.
 * The key is kept as a view of the name the caller passed to @c member(), so
 * keeping it allocates nothing; a floating-point value is formatted on the stack and
 * handed over as a view. A second value under a key the object already has throws
 * @c GWeftException naming the key: two values written without a name, or an
 * inline base (@ref Gem::Weft::baseObject) with a member of the same name as one of
 * the derived class, cannot share one JSON object (the binary format has no keys
 * and stores them all). A second value outside any object throws as well: a JSON
 * document is one value. Objects and arrays nested deeper than the reader follows
 * (Detail::MAX_ARCHIVE_DEPTH) are refused.
 *
 * @par Navigation (load)
 * The loader walks the parsed tree in the same fixed member order: object
 * members are looked up by name (order-tolerant), array elements by an advancing
 * per-level cursor. The document is one value, so a second read outside any object
 * throws @c GWeftException.
 *
 * @par A malformed archive
 * The loading codec reports every flaw of the document as @c GWeftException, with
 * the path of the value in the tree (e.g. @c /point/x, @c /values/3) and the reason:
 * text that is no JSON, a value of the wrong type, a missing key, an array of the
 * wrong length (a fixed-size array, a tuple or a raw range must have exactly its
 * elements), a number out of the range of its type, a floating-point string that is
 * no number, a malformed hex string. No exception of Boost.JSON or of the standard
 * library leaves the codec.
 */
/******************************************************************************/

/**
 * @brief The saving (output) JSON codec. Assembles a @c boost::json::value,
 * retrievable as a tree (@ref value) or serialized text (@ref str).
 */
class GJsonOArchive : public GOArchiveT<GJsonOArchive> {
public:
    GJsonOArchive() = default;

    /** @brief The assembled JSON tree. */
    [[nodiscard]] const boost::json::value &value() const {
        return root_;
    }
    /** @brief The assembled tree serialized to compact JSON text. */
    [[nodiscard]] std::string str() const {
        return boost::json::serialize(root_);
    }

    // --- primitive hooks --------------------------------------------------

    /** @brief Stores a boolean. @param b The value. */
    void put_bool(bool b) {
        place(boost::json::value(b));
    }

    /** @brief Stores an integer as a signed or unsigned JSON number by its signedness. @param v The value. */
    template <typename int_type>
    void put_scalar(int_type v) {
        static_assert(std::is_integral_v<int_type>);
        if constexpr(std::is_signed_v<int_type>) {
            place(boost::json::value(static_cast<std::int64_t>(v)));
        }
        else {
            place(boost::json::value(static_cast<std::uint64_t>(v)));
        }
    }

    /**
     * @brief Stores a floating-point value as an exact, re-parseable string.
     *
     * All three widths are stored as strings rather than JSON numbers: boost::json's
     * number serializer is not round-trip-exact for every @c double (it can emit a
     * shortest form that re-parses to an adjacent value, losing a ULP), and a JSON
     * number cannot hold a @c long @c double or a NaN/Inf at all. @c float / @c double
     * use the shortest round-trip-exact decimal, which stays human-readable;
     * @c long @c double uses an exact hexadecimal float. Both are locale-independent
     * (@c std::to_chars). @param v The value.
     */
    template <typename float_type>
    void put_fp(float_type v) {
        static_assert(std::is_floating_point_v<float_type>);
        fp_buffer_t buf{};
        place(boost::json::value(fp_to_chars(v, buf)));
    }

    /** @brief Stores a string; one that is no UTF-8 in a form of its own (see the file). @param s The string. */
    void put_string(std::string_view s) {
        if(const auto escaped = Detail::escapeNotUtf8(s); escaped.has_value()) {
            require_depth(stack_.size() + 1);
            boost::json::object marked;
            marked.emplace(Detail::NOT_UTF8_KEY, *escaped);
            place(boost::json::value(std::move(marked)));
        }
        else {
            place(boost::json::value(s));
        }
    }

    /**
     * @brief Stores a sequence of numbers as one array, built in one piece: each element as
     * put_scalar() or put_fp() stores it, so the text is the one the element by element walk writes.
     * @param values The elements
     */
    template <typename T>
    void put_array(std::span<const T> values) {
        boost::json::array a;
        a.reserve(values.size());
        for(const T v : values) {
            if constexpr(std::is_floating_point_v<T>) {
                fp_buffer_t buf{};
                a.emplace_back(fp_to_chars(v, buf));
            }
            else if constexpr(std::is_signed_v<T>) {
                a.emplace_back(static_cast<std::int64_t>(v));
            }
            else {
                a.emplace_back(static_cast<std::uint64_t>(v));
            }
        }
        require_depth(stack_.size() + 1);
        place(boost::json::value(std::move(a)));
    }

    // --- framing hooks ----------------------------------------------------

    void begin_object() {
        open(boost::json::value(boost::json::object{}));
    }
    void end_object() {
        close();
    }
    /**
     * @brief Records the key the next attached value/node uses inside an object. The archive keeps
     * a view of @p name, so the name outlives the write of its value.
     * @param name The member name
     */
    void member(const char *name) {
        pending_key_ = name;
    }
    void begin_seq(std::size_t /*n*/) {
        open(boost::json::value(boost::json::array{}));
    }
    void end_seq() {
        close();
    }
    void begin_elem() {
    }
    void end_elem() {
    }

    // Raw caller-managed range framing: an array of elements (makeArray) or a
    // hex string (makeBinary). The count is implicit in the JSON structure.
    void begin_raw(std::size_t /*n*/) {
        open(boost::json::value(boost::json::array{}));
    }
    void end_raw() {
        close();
    }
    /** @brief Stores @p n opaque bytes as a lowercase hex string. @param p The block. @param n The byte count. */
    void put_bytes(const void *p, std::size_t n) {
        place(boost::json::value(to_hex(p, n)));
    }

private:
    static std::string to_hex(const void *p, std::size_t n) {
        static constexpr char DIGITS[] = "0123456789abcdef";
        const auto *b = static_cast<const unsigned char *>(p);
        std::string out;
        out.resize(2 * n);
        for(std::size_t i = 0; i < n; ++i) {
            out[2 * i] = DIGITS[b[i] >> 4];
            out[2 * i + 1] = DIGITS[b[i] & 0x0F];
        }
        return out;
    }

    struct Frame {
        boost::json::value node;
        std::string_view
            key; // the key this node occupies in its parent (if the parent is an object)
    };

    void place(boost::json::value v) {
        if(stack_.empty()) {
            set_root(std::move(v));
        }
        else {
            attach(stack_.back().node, std::move(v), pending_key_);
        }
    }

    // A JSON document is one value: a second one would replace the first
    void set_root(boost::json::value v) {
        if(root_written_) {
            throw GWeftException(
                GWeftErrorStreamer()
                << "In GJsonOArchive: a second value outside any object: a JSON archive holds one "
                << "value, several are written as the members of a class\n"
            );
        }
        root_ = std::move(v);
        root_written_ = true;
    }

    static void require_depth(std::size_t depth) {
        if(depth > Detail::MAX_ARCHIVE_DEPTH) {
            throw GWeftException(
                GWeftErrorStreamer()
                << "In GJsonOArchive: the value is nested deeper than " << Detail::MAX_ARCHIVE_DEPTH
                << " objects and arrays, no archive could be read back\n"
            );
        }
    }

    void open(boost::json::value container) {
        require_depth(stack_.size() + 1);
        stack_.push_back(Frame{.node = std::move(container), .key = pending_key_});
    }

    void close() {
        Frame f = std::move(stack_.back());
        stack_.pop_back();
        if(stack_.empty()) {
            set_root(std::move(f.node));
        }
        else {
            attach(stack_.back().node, std::move(f.node), f.key);
        }
    }

    // A second value under a key of the same object would replace the first, and the load would read
    // the second into both members, so it is refused
    static void attach(boost::json::value &parent, boost::json::value v, std::string_view key) {
        if(parent.is_object()) {
            if(not parent.as_object().emplace(key, std::move(v)).second) {
                throw GWeftException(
                    GWeftErrorStreamer()
                    << "In GJsonOArchive: two values under the key \"" << key
                    << "\" of one object: a member without a name, or a name used twice\n"
                );
            }
        }
        else {
            parent.as_array().push_back(std::move(v));
        }
    }

    // 64 characters hold the text of every value of the three floating-point types
    using fp_buffer_t = std::array<char, 64>;

    // Formats a floating-point value as an exact, re-parseable decimal (float/double:
    // the shortest form that reads back to the same value) or hex-float (long double)
    // text, independent of the locale, into the caller's buffer @p buf, and returns it as
    // a view into @p buf: no string is built per value, the JSON tree copies the text
    template <typename float_type>
    static std::string_view fp_to_chars(float_type v, fp_buffer_t &buf) {
        if constexpr(std::is_same_v<float_type, long double>) {
#ifdef __cpp_lib_to_chars
            auto const r =
                std::to_chars(buf.data(), buf.data() + buf.size(), v, std::chars_format::hex);
            return {buf.data(), static_cast<std::size_t>(r.ptr - buf.data())};
#else
            std::string const text = Detail::longDoubleToHex(v);
            return {buf.data(), text.copy(buf.data(), buf.size())};
#endif
        }
        else {
            auto const r = std::to_chars(buf.data(), buf.data() + buf.size(), v);
            return {buf.data(), static_cast<std::size_t>(r.ptr - buf.data())};
        }
    }

    boost::json::value root_;
    bool root_written_ = false; // whether root_ holds the archive's one value
    std::string_view pending_key_;
    std::vector<Frame>
        stack_; // the open nodes; popping keeps the capacity, so no allocation per node
};

/******************************************************************************/
/**
 * @brief The loading (input) JSON codec. Reads from parsed JSON text or an
 * existing @c boost::json::value.
 */
class GJsonIArchive : public GIArchiveT<GJsonIArchive> {
public:
    /**
     * @brief This archive reports an array of the wrong length itself, with its path (slot() and
     * leave_array()), so GIArchiveT does not check the count of a tuple or std::array.
     */
    // NOLINTNEXTLINE(readability-identifier-naming): an archive trait named like is_saving: the archive concepts read it by this name
    static constexpr bool reports_sequence_length = true;

    /**
     * @brief Parses @p text as JSON to read from; text that is no JSON throws GWeftException.
     * @param text The JSON document.
     */
    explicit GJsonIArchive(std::string_view text)
      : root_(parse(text)) {
    }
    /** @brief Reads from an existing JSON tree. @param v The JSON tree (copied). */
    explicit GJsonIArchive(boost::json::value v)
      : root_(std::move(v)) {
    }

    // --- primitive hooks --------------------------------------------------

    /** @brief Reads a boolean. @param b The value to fill. */
    void get_bool(bool &b) {
        const boost::json::value &v = slot();
        if(not v.is_bool()) {
            fail(expected("a bool", v));
        }
        b = v.get_bool();
    }

    /** @brief Reads an integer with a checked numeric conversion. @param v The value to fill. */
    template <typename int_type>
    void get_scalar(int_type &v) {
        static_assert(std::is_integral_v<int_type>);
        const boost::json::value &n = slot();
        if(not n.is_number()) {
            fail(expected("a number", n));
        }
        boost::system::error_code ec;
        const auto value = n.to_number<int_type>(ec);
        if(ec) {
            fail(
                "the number " + boost::json::serialize(n) + " does not fit its type (" +
                ec.message() + ")"
            );
        }
        v = value;
    }

    /**
     * @brief Reads a floating-point value from its exact string form (see
     * GJsonOArchive::put_fp): @c std::from_chars reproduces the written value
     * bit-exactly, independent of the locale. @param v The value to fill.
     */
    template <typename float_type>
    void get_fp(float_type &v) {
        static_assert(std::is_floating_point_v<float_type>);
        const boost::json::string &s = text(slot(), "a floating-point number as a string");
        const char *const last = s.data() + s.size();
        std::from_chars_result r{};
        if constexpr(std::is_same_v<float_type, long double>) {
#ifdef __cpp_lib_to_chars
            r = std::from_chars(s.data(), last, v, std::chars_format::hex);
#else
            if(not Detail::longDoubleFromHex({s.data(), s.size()}, v)) {
                r.ec = std::errc::invalid_argument;
            }
            r.ptr = last;
#endif
        }
        else {
            r = std::from_chars(s.data(), last, v);
        }
        if(s.empty() || r.ec != std::errc{} || r.ptr != last) {
            fail("\"" + std::string(s.c_str()) + "\" is no floating-point number");
        }
    }

    /** @brief Reads a string as put_string() stored it. @param s The string to fill. */
    void get_string(std::string &s) {
        const boost::json::value &v = slot();
        if(v.is_object()) {
            const boost::json::value *const marked =
                v.get_object().if_contains(Detail::NOT_UTF8_KEY);
            if(marked == nullptr or v.get_object().size() != 1) {
                fail(expected("a string", v));
            }
            const boost::json::string &escaped = text(*marked, "an escaped text");
            auto bytes = Detail::unescapeNotUtf8({escaped.data(), escaped.size()});
            if(not bytes.has_value()) {
                fail("a backslash of the escaped text begins no escape");
            }
            s = std::move(*bytes);
            return;
        }
        const boost::json::string &js = text(v, "a string");
        s.assign(js.begin(), js.end());
    }

    // --- framing hooks ----------------------------------------------------

    void enter_object() {
        enter(false);
    }
    void leave_object() {
        stack_.pop_back();
    }
    /** @brief Reads a container's element count. @return The number of elements. */
    std::size_t begin_seq() {
        return enter(true).get_array().size();
    }
    /**
     * @brief Reads a sequence of numbers as put_array() stored it, replacing the content of
     * @p values. The count is that of an array already parsed, not a number taken from the text, so
     * the room for the elements is made at once. @param values The vector to fill
     */
    template <typename T, typename allocator_type>
    void get_array(std::vector<T, allocator_type> &values) {
        const std::size_t n = begin_seq();
        values.clear();
        values.reserve(n);
        for(std::size_t i = 0; i < n; ++i) {
            T e{};
            if constexpr(std::is_floating_point_v<T>) {
                get_fp(e);
            }
            else {
                get_scalar(e);
            }
            values.push_back(e);
        }
        end_seq();
    }
    void end_seq() {
        leave_array();
    }
    /**
     * @brief Selects the object member the next read targets. The archive keeps a view of @p name,
     * so the name outlives the read of its value.
     * @param name The member name
     */
    void member(const char *name) {
        pending_key_ = name;
    }
    void begin_elem() {
    }
    void end_elem() {
    }

    // Raw caller-managed range framing (makeArray / makeBinary).
    void begin_raw() {
        static_cast<void>(begin_seq());
    }
    void end_raw() {
        leave_array();
    }
    /** @brief Reads a hex string of @p n bytes into @p p. @param p The pre-sized destination. @param n The byte count. */
    void get_bytes(void *p, std::size_t n) {
        const boost::json::string &s = text(slot(), "a hex string");
        from_hex(std::string_view{s.data(), s.size()}, p, n);
    }

private:
    void from_hex(std::string_view hex, void *p, std::size_t n) const {
        if(hex.size() != 2 * n) {
            fail(
                "the hex string has " + std::to_string(hex.size()) + " digits, " +
                std::to_string(2 * n) + " were expected (for " + std::to_string(n) + " bytes)"
            );
        }
        auto *b = static_cast<unsigned char *>(p);
        for(std::size_t i = 0; i < n; ++i) {
            const char *const first = hex.data() + 2 * i;
            if(const auto r = std::from_chars(first, first + 2, b[i], 16); r.ptr != first + 2) {
                fail(std::string("'") + *r.ptr + "' is no hex digit");
            }
        }
    }

    // Takes the next value, which must be an array (@p array) or an object, and enters it
    const boost::json::value &enter(bool array) {
        const boost::json::value &s = slot();
        if(array ? not s.is_array() : not s.is_object()) {
            fail(expected(array ? "an array" : "an object", s));
        }
        stack_.push_back(Cursor{.node = &s});
        return s;
    }

    struct Cursor {
        const boost::json::value *node;
        std::size_t idx = 0;  // the next array index to read (unused for objects)
        std::string_view key; // the key last taken from an object
        bool taken = false;   // whether a value has been taken from this object or array
    };

    // Parses the document; text that is no JSON is a malformed archive
    static boost::json::value parse(std::string_view text) {
        boost::json::parse_options opts;
        opts.max_depth = Detail::MAX_ARCHIVE_DEPTH; // beyond the parser's default of 32
        boost::system::error_code ec;
        boost::json::value v = boost::json::parse(text, ec, {}, opts);
        if(ec) {
            throw GWeftException(
                GWeftErrorStreamer()
                << "In GJsonIArchive: the archive is no JSON: " << ec.message() << '\n'
            );
        }
        return v;
    }

    // Throws the GWeftException of a malformed archive, naming the path of the value last taken
    // from the first @p depth levels (all of them by default); the path is built only here, as only
    // a failure needs it
    [[noreturn]] void fail(const std::string &reason, std::size_t depth = SIZE_MAX) const {
        std::string where;
        for(const Cursor &c : std::span(stack_).first(std::min(depth, stack_.size()))) {
            if(c.taken) {
                where += '/';
                where += c.node->is_object() ? std::string(c.key) : std::to_string(c.idx - 1);
            }
        }
        throw GWeftException(
            GWeftErrorStreamer() << "In GJsonIArchive: the archive is malformed at "
                                 << (where.empty() ? std::string("/") : where) << ": " << reason
                                 << '\n'
        );
    }

    // "<what> was expected, found <kind of the value>"
    static std::string expected(std::string_view what, const boost::json::value &found) {
        return std::string(what) + " was expected, found " +
               std::string(boost::json::to_string(found.kind()));
    }

    // The string a value must be. What it must be is named as a view: the name is only turned
    // into a string when the value is not a string, since this runs once per value read
    [[nodiscard]] const boost::json::string &
    text(const boost::json::value &v, std::string_view what) const {
        if(not v.is_string()) {
            fail(expected(what, v));
        }
        return v.get_string();
    }

    // Leaves an array, which must have been read to its end: a fixed-size container (std::array,
    // tuple) or a raw range reads as many elements as it has, so a longer array is malformed
    void leave_array() {
        const Cursor &c = stack_.back();
        const std::size_t size = c.node->get_array().size();
        if(c.idx != size) {
            fail(
                "the array holds " + std::to_string(size) + " elements, " + std::to_string(c.idx) +
                    " were expected",
                stack_.size() - 1
            );
        }
        stack_.pop_back();
    }

    // The next value to read at the current level: an object member by key, an
    // array element by advancing cursor, or the whole tree at top level. The cursor
    // remembers what was taken, the path of a failure message is built from it.
    const boost::json::value &slot() {
        if(stack_.empty()) {
            if(root_read_) {
                fail("a second value was read outside any object, a JSON archive holds one value");
            }
            root_read_ = true;
            return root_;
        }
        Cursor &c = stack_.back();
        if(c.node->is_object()) {
            c.key = pending_key_;
            c.taken = true;
            const boost::json::value *v = c.node->get_object().if_contains(pending_key_);
            if(v == nullptr) {
                fail("the key \"" + std::string(pending_key_) + "\" is missing");
            }
            return *v;
        }
        const boost::json::array &a = c.node->get_array();
        if(c.idx >= a.size()) {
            fail(
                "the array holds " + std::to_string(a.size()) + " elements, more were expected",
                stack_.size() - 1
            );
        }
        c.taken = true;
        return a[c.idx++];
    }

    boost::json::value root_;
    bool root_read_ = false; // whether the archive's one value has been read
    std::string_view pending_key_;
    std::vector<Cursor> stack_;
};

/******************************************************************************/

} // namespace Gem::Weft
