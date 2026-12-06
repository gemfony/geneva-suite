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

#include "courtier/GCourtierEnums.hpp"
#include "common/GCommonEnums.hpp"
#include <istream>
#include <ostream>
#include <utility>

namespace Gem::Courtier {

/******************************************************************************/
// The numeric enum stream operators are supplied by the shared machinery in GCommonEnums.hpp.
// Only ProcessingStatus has an insertion operator of its own (it prints the value's name, for
// diagnostics).

/******************************************************************************/
/**
 * Puts a Gem::Courtier::ProcessingStatus item into a stream, as "ProcessingStatus::" and its name
 *
 * @param o The ostream the item should be added to
 * @param srm the item to be added to the stream
 * @return The std::ostream object used to add the item to
 */
std::ostream &operator<<(std::ostream &o, const Gem::Courtier::ProcessingStatus &srm) {
    o << "ProcessingStatus::" << Gem::Common::enumName(srm);
    return o;
}

/******************************************************************************/
/******************************************************************************/

} /* namespace Gem::Courtier */
