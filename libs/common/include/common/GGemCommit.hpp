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
#include <string>
#include <string_view>

namespace Gem::Common {

/******************************************************************************/
/**
 * @brief The commit of the Geneva sources this library was built from: the 40 hexadecimal digits
 * of the git commit id, followed by "-dirty" when tracked files differed from that commit.
 *
 * A program can compare it with the commit of a peer, so that parts of a distributed run built from
 * different commits do not work together. The build takes it at configure
 * time and again at every build, from git or from the file GEM_COMMIT at the top of the sources
 * (CMakeModules/GemCommit.cmake says how; a tree without either does not configure). The
 * definition is a source the build writes into the build directory.
 *
 * @return The commit id; the text lives as long as the program
 */
[[nodiscard]] std::string_view gemCommit() noexcept;

/******************************************************************************/
/**
 * @brief Sets the identity of the user's program: a text that names its build, by default the
 * commit of the program's own sources.
 *
 * The commit does not see the options a program is built with. An option that changes what the
 * program sends over the network (float or double parameters, say) belongs in the identity, so
 * that two builds of one commit with different options do not take each other for the same build
 * (GEM_STAMP_PROGRAM(<target> IDENTITY <text>), CMakeModules/GemProgramStamp.cmake).
 *
 * A program can compare it with the identity of a peer, beside gemCommit(); where one side has
 * none, there is nothing to compare. A program is stamped by the collection's CMake support
 * (GEM_STAMP_PROGRAM, CMakeModules/GemProgramStamp.cmake), which calls this function from a static
 * object before main(); a program may also call it itself.
 *
 * The identity is one string per process and holds no lock: it is set before a consumer is made,
 * and read only afterwards (by the consumer's threads). Setting it while a consumer runs is outside
 * this contract.
 *
 * @param identity_text The identity; setting the same text again is accepted
 * @throws gem_exception if another identity has been set before (the text names both)
 */
void setProgramIdentity(std::string identity_text);

/**
 * @brief The identity of the user's program (setProgramIdentity())
 * @return The identity; empty if none was set
 */
[[nodiscard]] std::string_view programIdentity() noexcept;

/******************************************************************************/

} /* namespace Gem::Common */
