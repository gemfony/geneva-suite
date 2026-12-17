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

namespace Gem::Common {

/******************************************************************************/
/**
 * @brief Installs the handlers of a stop request, SIGHUP and SIGUSR1. They ask for a clean stop after the current iteration, as
 * a batch system warns a job before it ends it (Slurm: --signal=USR1@<s>). A handler only notes the
 * request; whoever can end the work cleanly asks stopRequested() -- a user such as Geneva's
 * optimization algorithms after each iteration. A process that does not ask goes on with its work.
 *
 * SIGTERM and SIGINT (Ctrl-C) are not caught: they end a process at once. Under a batch system the
 * hard end reaches every task together, and a clean stop could not finish a distributed iteration
 * whose clients end at the same moment.
 *
 * A program calls it once in every process, before the work begins. Calling it again changes
 * nothing.
 *
 * @throws GException if a handler cannot be installed
 */
void installStopHandlers();

/******************************************************************************/
/**
 * @brief Requests a stop from within the program, as one of the signals of installStopHandlers()
 * does: a client of a run that is over asks the external programs it still runs to end (those
 * started with GProgramLimits::end_on_stop_request). Thread-safe; a request is not taken back.
 */
void requestStop() noexcept;

/******************************************************************************/
/**
 * @brief Whether a stop was requested since installStopHandlers(), or by requestStop()
 * @return true once one of its signals has arrived
 */
[[nodiscard]] bool stopRequested();

/******************************************************************************/

} /* namespace Gem::Common */
