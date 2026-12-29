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

// Standard header files go here
#include <array>
#include <cstddef>

/**
 * @file GTemplateInstance.hpp
 * @brief Asks whether a type is a specialization of a class template of the standard library, for code
 * that treats a value by the shape of its type: the archives, and the settings of a library above.
 */

namespace Gem::Weft {

/******************************************************************************/
namespace Detail {

/// Whether T is a specialization of @p template_type: no, unless the specialization below matches
template <typename T, template <typename...> typename template_type>
inline constexpr bool is_instance_of_v = false;
/// Whether T is a specialization of @p template_type: it is
template <template <typename...> typename template_type, typename... Ts>
inline constexpr bool is_instance_of_v<template_type<Ts...>, template_type> = true;

} // namespace Detail

/******************************************************************************/
/**
 * @brief A specialization of one of the class templates given, as InstanceOf<T, std::set, std::map>;
 * neither a class derived from one nor a const type. The templates take types only: a template with a
 * number among its parameters (std::array, std::bitset) needs a trait of its own.
 * @tparam T The type checked
 * @tparam template_type The class templates
 */
template <typename T, template <typename...> typename... template_type>
concept InstanceOf = (Detail::is_instance_of_v<T, template_type> || ...);

/// Whether T is a std::array
template <typename T>
inline constexpr bool is_std_array_v = false;
/// Whether T is a std::array: it is
template <typename T, std::size_t N>
inline constexpr bool is_std_array_v<std::array<T, N>> = true;

/******************************************************************************/

} /* namespace Gem::Weft */
