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

/**
 * @file GImageScalar.hpp
 *
 * The scalar of example cuda-worker (the Mona-Lisa problem): genome parameters, host rasteriser,
 * evaluation marshaller, device ABI and the runtime CUDA kernel all use float. A consumer GPU runs
 * FP64 at a fraction of its FP32 rate, and an 8-bit image needs no more than float.
 */

namespace Gem::Geneva {
/** @brief The scalar type used everywhere in the example */
using gimage_fp_t = float;
} // namespace Gem::Geneva
