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
#include <stop_token>

namespace Gem::Common {

/******************************************************************************/
/**
 * @brief Installs the handlers of a stop request, SIGHUP and SIGUSR1. They ask for a clean stop after the current iteration, as
 * a batch system warns a job before it ends it (Slurm: --signal=USR1@<s>). The stop is one
 * std::stop_source of the process: whoever can end the work cleanly asks stopRequested() -- a user
 * such as Geneva's optimization algorithms after each iteration --, and a thread that waits ends
 * its wait at once on stopToken() (std::condition_variable_any::wait() with the token, or a
 * std::stop_callback that wakes it). A process that does not ask goes on with its work.
 *
 * A signal handler may not request the stop itself (std::stop_source::request_stop() is not
 * async-signal-safe). So the first call starts one thread that waits for the two signals with
 * sigwait() and requests the stop; only that thread blocks them. The handler notes the signal --
 * stopRequested() is true from then on -- and hands it on to that thread (pthread_kill()), so a
 * signal that any thread receives, also one sent with raise(), reaches the stop source a moment
 * later; the callbacks of stopToken() run on that thread. The signal masks of the other threads,
 * and with them those of the programs they start, stay as they are: an external program still
 * receives SIGUSR1 and SIGHUP.
 *
 * A program that installs its own handler for SIGHUP or SIGUSR1 after this call replaces the one
 * installed here: such a signal then no longer requests the stop, and stopRequested() stays false
 * for it. A handler installed before this call is replaced by this one. A program that wants both
 * calls requestStop() from its own code, outside its handler.
 *
 * SIGTERM and SIGINT (Ctrl-C) are not caught: they end a process at once. Under a batch system the
 * hard end reaches every task together, and a clean stop could not finish a distributed iteration
 * whose clients end at the same moment.
 *
 * A program calls it once in every process, before the work begins. Calling it again changes
 * nothing.
 *
 * @throws GException if a handler cannot be installed or the waiting thread cannot be started
 */
void installStopHandlers();

/******************************************************************************/
/**
 * @brief Requests a stop from within the program, as one of the signals of installStopHandlers()
 * does: a client of a run that is over asks the external programs it still runs to end (those
 * started with GProgramLimits::end_on_stop_request). Thread-safe; a request is not taken back. The
 * callbacks registered on stopToken() run on the calling thread, before it returns: it must not
 * hold a lock that one of them takes.
 */
void requestStop() noexcept;

/******************************************************************************/
/**
 * @brief Whether a stop was requested: by requestStop(), or by one of the signals of
 * installStopHandlers() (from the moment its handler has run)
 * @return true once a stop was requested
 */
[[nodiscard]] bool stopRequested();

/******************************************************************************/
/**
 * @brief The stop token of the process: a wait that is to end at a stop request waits on it. It
 * reports a stop that requestStop() asked for at once, and one that a signal asked for as soon as
 * the waiting thread of installStopHandlers() has taken the signal.
 * @return The token of the process's stop source
 */
[[nodiscard]] std::stop_token stopToken() noexcept;

/******************************************************************************/

} /* namespace Gem::Common */
