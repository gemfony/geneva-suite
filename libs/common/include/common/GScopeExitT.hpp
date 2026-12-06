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
#include <concepts>
#include <exception>
#include <type_traits>
#include <utility>

// Boost headers go here

// Geneva headers go here
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"

namespace Gem::Common {

/******************************************************************************/
/**
 * Runs a callable when the scope it lives in is left -- normally, by return, or by an exception --
 * unless release() was called before (Invariant 21: the clean-up of a scope is held by an object,
 * never open-coded on the happy path alone):
 *
 * @code
 * const Gem::Common::GScopeExitT close_records([] { recorder().closeAll(); });
 * @endcode
 *
 * The callable runs in the destructor, so an exception it throws cannot leave: it is logged as a
 * warning (with describeException()) and the scope is left as it would have been. A clean-up that
 * must report its failure to the caller does so before the scope ends, not in a GScopeExitT.
 *
 * Move-only: a move hands the duty to run the callable to the new object, and the moved-from one
 * runs nothing.
 *
 * @tparam callable_type The callable; invocable without arguments
 *
 * @par Threads
 * One owner, like any local object.
 */
template <typename callable_type>
    requires std::invocable<callable_type &>
class GScopeExitT {
public:
    /**
     * @brief Holds @p callable to run it when this object ends
     * @param callable What to run
     */
    explicit GScopeExitT(
        callable_type callable
    ) noexcept(std::is_nothrow_move_constructible_v<callable_type>)
      : callable_(std::move(callable)) { /* nothing */
    }

    /**
     * @brief Takes over the duty of @p cp, which then runs nothing
     * @param cp The object whose callable this one runs
     */
    GScopeExitT(GScopeExitT &&cp) noexcept(std::is_nothrow_move_constructible_v<callable_type>)
      : callable_(std::move(cp.callable_))
      , armed_(std::exchange(cp.armed_, false)) { /* nothing */
    }

    GScopeExitT(const GScopeExitT &) = delete;
    GScopeExitT &operator=(const GScopeExitT &) = delete;
    GScopeExitT &operator=(GScopeExitT &&) = delete;

    /** @brief Runs the callable, unless it was released; logs what it throws */
    ~GScopeExitT() {
        if(armed_) {
            run_();
        }
    }

    /** @brief The callable is not run */
    void release() noexcept {
        armed_ = false;
    }

private:
    /** @brief Runs the callable; what it throws is logged, not passed on */
    void run_() noexcept {
        try {
            callable_();
        }
        catch(...) {
            try {
                GEM_LOGGER << "The exit action of a scope (GScopeExitT) failed:" << '\n'
                           << describeException(std::current_exception()) << '\n'
                           << GEM_WARNING;
            }
            // NOLINTNEXTLINE(bugprone-empty-catch): the log failed as well; nothing is left to tell
            catch(...) {
            }
        }
    }

    callable_type callable_; ///< What is run when the scope ends
    bool armed_ = true;      ///< false after release(), and in a moved-from object
};

/******************************************************************************/

} /* namespace Gem::Common */
