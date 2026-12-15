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
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

// Boost headers go here

// Geneva headers go here

namespace Gem::Common {

/******************************************************************************/
/**
 * A string stream for text that another program reads back: a plot script, a result file, a
 * configuration. A default std::ostringstream honours the global locale -- a locale with a decimal
 * comma writes 12.5 as "12,5", which a script or a parser reads as two values -- and writes only six
 * significant digits, which loses what a double holds. This stream writes in the classic ("C")
 * locale, and a double with all the digits it needs to be read back exactly
 * (std::numeric_limits<double>::max_digits10), from its construction on.
 *
 * @par Threads
 * A stream: one owner.
 */
class GClassicStream : public std::ostringstream {
public:
    /** @brief An empty stream in the classic locale with the full precision of a double */
    GClassicStream() {
        this->imbue(std::locale::classic());
        *this << std::setprecision(std::numeric_limits<double>::max_digits10);
    }
};

/******************************************************************************/

} /* namespace Gem::Common */
