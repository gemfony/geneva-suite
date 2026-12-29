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

#include "weft/GJsonArchive.hpp"
#include "weft/GUtf8.hpp"

// Standard headers go here
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ios>
#include <limits>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

namespace Gem::Weft {

/******************************************************************************/
/**
 * The archive's text of a long double where the standard library's std::to_chars of it is not
 * exact (GJsonArchive.hpp): a hexadecimal float written through a stream in the classic locale (the C
 * library's "%La"), which is exact, without its "0x" prefix. Infinities and NaNs are written as
 * std::to_chars writes them ("inf", "-inf", "nan", "-nan").
 *
 * @param v The value
 * @return Its text
 */
std::string Detail::longDoubleToHex(long double v) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::hexfloat << v;
    std::string text = out.str();
    std::size_t const sign = text.starts_with('-') ? 1 : 0;
    if(text.compare(sign, 2, "0x") == 0) {
        text.erase(sign, 2);
    }
    return text;
}

/******************************************************************************/

namespace {

/**
 * @brief The value of a hexadecimal digit as std::to_chars writes it (lower case)
 * @param c The character
 * @return Its value; -1 for a character that is no such digit
 */
int hexDigitValue(char c) {
    if(c >= '0' && c <= '9') {
        return c - '0';
    }
    if(c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

/** @brief The significand of a hexadecimal float, read by readHexSignificand() */
struct HexSignificand {
    std::uint64_t value = 0; ///< The significant digits as an integer
    int scale = 0;           ///< The binary exponent of the digits after the point
    std::size_t length = 0;  ///< The number of characters read
};

/**
 * @brief Reads the digits of a hexadecimal float, with their point, from the start of @p text
 * @param text The text
 * @return The significand; none if there is no digit, or more significant digits than 64 bits hold
 */
std::optional<HexSignificand> readHexSignificand(std::string_view text) {
    HexSignificand result;
    int significant = 0; // the digits in result.value, from the first that is not 0
    bool digits = false;
    bool point = false;
    for(; result.length < text.size(); ++result.length) {
        char const c = text[result.length];
        if(c == '.' && not point) {
            point = true;
            continue;
        }
        int const d = hexDigitValue(c);
        if(d < 0) {
            break;
        }
        digits = true;
        if(significant > 0 || d != 0) {
            if(significant == std::numeric_limits<std::uint64_t>::digits / 4) {
                return std::nullopt;
            }
            result.value = result.value * 16 + static_cast<std::uint64_t>(d);
            ++significant;
        }
        result.scale -= point ? 4 : 0;
    }
    if(not digits) {
        return std::nullopt;
    }
    return result;
}

/**
 * @brief Reads the binary exponent of a hexadecimal float, "p" and a decimal number with its sign,
 * also a "+", as std::to_chars writes it (std::from_chars refuses the "+")
 * @param text The text, the whole of it
 * @return The exponent, 0 for an empty text; none if @p text is no exponent
 */
std::optional<int> readBinaryExponent(std::string_view text) {
    if(text.empty()) {
        return 0;
    }
    if(not text.starts_with('p')) {
        return std::nullopt;
    }
    text.remove_prefix(1);
    if(text.starts_with('+') && text.size() > 1 && text[1] != '-') {
        text.remove_prefix(1);
    }
    int exponent = 0;
    auto const [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), exponent);
    if(ec != std::errc{} || ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return exponent;
}

} // namespace

/******************************************************************************/
/**
 * Reads the archive's text of a long double where the standard library has no std::from_chars of
 * it (GJsonArchive.hpp): a hexadecimal float without "0x" prefix, digit by digit: the significant
 * digits form an integer, which the exponent scales with std::ldexp. Both steps are exact for every
 * text std::to_chars or longDoubleToHex() writes on the same platform; a text with more significant
 * digits than 64 bits hold (a long double of a wider format) is refused rather than rounded. "inf",
 * "nan" and their negatives are read as std::from_chars reads them.
 *
 * @param text The text
 * @param v The value read; unchanged if @p text is no such value
 * @return Whether the whole of @p text is such a value
 */
bool Detail::longDoubleFromHex(std::string_view text, long double &v) {
    bool const negative = text.starts_with('-');
    std::string_view const rest = text.substr(negative ? 1 : 0);
    long double value{};
    if(rest == "inf" || rest == "nan") {
        value = rest == "inf" ? std::numeric_limits<long double>::infinity()
                              : std::numeric_limits<long double>::quiet_NaN();
    }
    else {
        auto const significand = readHexSignificand(rest);
        if(not significand) {
            return false;
        }
        auto const exponent = readBinaryExponent(rest.substr(significand->length));
        if(not exponent) {
            return false;
        }
        value = std::ldexp(
            static_cast<long double>(significand->value),
            *exponent + significand->scale
        );
    }
    v = negative ? -value : value;
    return true;
}

/******************************************************************************/
/**
 * A text that is no UTF-8 as a text that is, readable for a person (GJsonArchive.hpp): its characters
 * stay, each byte that belongs to none becomes "\\x" and two hexadecimal digits, each backslash two.
 *
 * @param text The text
 * @return The escaped text; none if @p text is UTF-8 and needs none of this
 */
std::optional<std::string> Detail::escapeNotUtf8(std::string_view text) {
    if(isUtf8(text)) {
        return std::nullopt;
    }
    std::string escaped;
    forEachUtf8(text, [&escaped](std::string_view piece, bool valid) {
        if(valid) {
            escaped.append(piece == "\\" ? "\\\\" : piece);
        }
        else {
            escaped += std::format("\\x{:02x}", static_cast<unsigned char>(piece.front()));
        }
    });
    return escaped;
}

/******************************************************************************/
/**
 * Reads a text back from what escapeNotUtf8() made of it.
 *
 * @param escaped The escaped text
 * @return The text; none if a backslash begins neither of the two forms
 */
std::optional<std::string> Detail::unescapeNotUtf8(std::string_view escaped) {
    std::string text;
    while(not escaped.empty()) {
        const std::size_t plain = std::min(escaped.find('\\'), escaped.size());
        text.append(escaped.substr(0, plain));
        escaped.remove_prefix(plain);
        if(escaped.starts_with("\\\\")) {
            text += '\\';
            escaped.remove_prefix(2);
        }
        else if(escaped.starts_with("\\x") && escaped.size() >= 4) {
            unsigned char byte = 0;
            const char *const end = escaped.data() + 4;
            if(const auto r = std::from_chars(escaped.data() + 2, end, byte, 16); r.ptr != end) {
                return std::nullopt;
            }
            text += static_cast<char>(byte);
            escaped.remove_prefix(4);
        }
        else if(not escaped.empty()) {
            return std::nullopt;
        }
    }
    return text;
}

/******************************************************************************/

} // namespace Gem::Weft
