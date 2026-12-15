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
#include <functional>
#include <version>

// Boost headers go here

// Geneva headers go here
#ifndef __cpp_lib_move_only_function
#include "common/GMoveOnlyFunctionFallbackT.hpp"
#endif

namespace Gem::Common {

/******************************************************************************/
/**
 * The move-only function type of the collection: a type-erased callable with the call signature
 * @p signature_type (e.g. `void(int)` or `void(int) const`) that may hold a move-only callable,
 * such as a lambda that captures a std::unique_ptr.
 *
 * Where the standard library provides std::move_only_function (feature-test macro
 * `__cpp_lib_move_only_function`), this alias is that type, with no wrapper and no cost. Where it
 * does not -- libc++ has none --, it is GMoveOnlyFunctionFallbackT, which offers the part of the
 * standard type's interface the collection uses. Code of the collection names this alias, never
 * std::move_only_function, so that it builds with either library.
 *
 * @tparam signature_type The call signature, `R(args...)` or `R(args...) const`
 */
#ifdef __cpp_lib_move_only_function
template <typename signature_type>
using GMoveOnlyFunctionT = std::move_only_function<signature_type>;
#else
template <typename signature_type>
using GMoveOnlyFunctionT = GMoveOnlyFunctionFallbackT<signature_type>;
#endif

/******************************************************************************/

} // namespace Gem::Common
