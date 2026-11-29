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

// Standard header files go here
#include <array>
#include <charconv>
#include <concepts>
#include <cstddef>
#include <string_view>
#include <type_traits>
#include <utility>

// Geneva header files go here
#include "common/GModuleManifest.hpp" // GFixedString

namespace Gem::Common {

namespace Detail {

/** @brief Room for the digits and the sign of any integer argument */
inline constexpr std::size_t MAX_INTEGER_CHARS = 48;

/**
 * @brief The number of characters of one template argument in a class name.
 * @param arg An integer, an enumerator (written as its number), or a pointer to a std::string_view
 *            with static storage duration
 * @return Its length when written
 */
template <typename T>
consteval std::size_t templateArgumentLength(T arg) {
    if constexpr(std::is_enum_v<T>) {
        return templateArgumentLength(std::to_underlying(arg));
    }
    else if constexpr(std::same_as<T, bool>) { // std::to_chars has no overload for bool
        return templateArgumentLength(static_cast<int>(arg));
    }
    else if constexpr(std::integral<T>) {
        std::array<char, MAX_INTEGER_CHARS> chars{};
        return static_cast<std::size_t>(
            std::to_chars(chars.data(), chars.data() + chars.size(), arg).ptr - chars.data()
        );
    }
    else {
        static_assert(
            std::is_same_v<T, std::string_view const *>,
            "templateClassName: an argument is an integer or the address of a class_name"
        );
        return arg->size();
    }
}

/**
 * @brief Writes one template argument of a class name.
 * @param arg An integer, an enumerator, or a pointer to a std::string_view with static storage
 *            duration
 * @param out Where to write
 * @return The position after the written characters
 */
template <typename T>
consteval char *writeTemplateArgument(T arg, char *out) {
    if constexpr(std::is_enum_v<T>) {
        return writeTemplateArgument(std::to_underlying(arg), out);
    }
    else if constexpr(std::same_as<T, bool>) {
        return writeTemplateArgument(static_cast<int>(arg), out);
    }
    else if constexpr(std::integral<T>) {
        return std::to_chars(out, out + templateArgumentLength(arg), arg).ptr;
    }
    else {
        for(char const c : *arg) {
            *out++ = c;
        }
        return out;
    }
}

/**
 * @brief Holds the characters of a class name built by templateClassName().
 * @tparam NAME The name of the template
 * @tparam ARGS Its arguments
 */
template <GFixedString NAME, auto... ARGS>
struct GTemplateClassNameStore {
    /** @brief The length of the name */
    static constexpr std::size_t SIZE = std::string_view(NAME.c_str()).size() + 2 +
                                        (templateArgumentLength(ARGS) + ... + 0) +
                                        (sizeof...(ARGS) > 0 ? 2 * (sizeof...(ARGS) - 1) : 0);

    /** @brief The characters of the name */
    static constexpr std::array<char, SIZE> CHARS = [] {
        std::array<char, SIZE> chars{};
        char *out = chars.data();
        for(char const c : std::string_view(NAME.c_str())) {
            *out++ = c;
        }
        *out++ = '<';
        bool first = true;
        auto const write = [&](auto arg) {
            if(!first) {
                *out++ = ',';
                *out++ = ' ';
            }
            first = false;
            out = writeTemplateArgument(arg, out);
        };
        (write(ARGS), ...);
        *out = '>';
        return chars;
    }();
};

} // namespace Detail

/******************************************************************************/
/**
 * @brief The class_name of an instantiation of a class template, built from its arguments at
 * compile time, so that every instantiation has a name of its own:
 * templateClassName<"HighDimSphere", N>() is "HighDimSphere<10>" for N = 10, and
 * templateClassName<"GWrapperT", &ind_type::class_name>() names the class_name of ind_type.
 *
 * @tparam NAME The name of the template
 * @tparam ARGS Its arguments: integers, enumerators, or the addresses of class_name members
 * @return The name, with static storage duration
 */
template <GFixedString NAME, auto... ARGS>
consteval std::string_view templateClassName() {
    using store = Detail::GTemplateClassNameStore<NAME, ARGS...>;
    return {store::CHARS.data(), store::SIZE};
}

} /* namespace Gem::Common */
