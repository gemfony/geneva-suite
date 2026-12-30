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
#include <vector>

namespace Gem::Common {

/******************************************************************************/
/** @brief The eigenvalues of a symmetric matrix and its eigenvectors */
struct EigenSystem {
    std::vector<double> values; ///< The eigenvalues, ascending
    /// vectors[a] is the eigenvector of values[a]; they have length 1 and are orthogonal to each other
    std::vector<std::vector<double>> vectors;
};

/**
 * @brief The eigenvalues and eigenvectors of a symmetric matrix by the cyclic Jacobi method. The work
 * grows with the third power of the number of rows; the method suits matrices of up to a few hundred.
 */
[[nodiscard]] EigenSystem eigenSystem(std::vector<std::vector<double>> m);

/******************************************************************************/

} /* namespace Gem::Common */
