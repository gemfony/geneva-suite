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

// Standard headers go here
#include <cstddef>
#include <string_view>

// Boost headers go here
#include <boost/locale/utf.hpp>

/******************************************************************************/
/**
 * @file GUtf8.hpp
 * @brief Whether a text is valid UTF-8, and which of its bytes are not: a @c std::string may hold any
 * bytes (a file name in Latin-1, a text cut in the middle of a character), but JSON, a Python script and
 * other formats take UTF-8 only.
 */
/******************************************************************************/

namespace Gem::Weft {

/**
 * @brief Walks over a text in its order and hands each valid UTF-8 character, and each byte that
 * belongs to none, to @p f.
 * @param text The text
 * @param f Called as @c f(std::string_view piece, bool valid): one character, or one byte
 */
template <typename F>
void forEachUtf8(std::string_view text, F f) {
    const char *at = text.data();
    const char *const end = at + text.size();
    while(at != end) {
        const char *const start = at;
        const auto code = boost::locale::utf::utf_traits<char>::decode(at, end);
        const bool valid = boost::locale::utf::is_valid_codepoint(code);
        if(not valid) {
            at = start + 1;
        }
        f(std::string_view(start, static_cast<std::size_t>(at - start)), valid);
    }
}

/** @brief Whether a text is valid UTF-8 as a whole. @param text The text */
[[nodiscard]] inline bool isUtf8(std::string_view text) {
    bool all = true;
    forEachUtf8(text, [&all](std::string_view /*piece*/, bool valid) { all = all and valid; });
    return all;
}

/******************************************************************************/

} // namespace Gem::Weft
