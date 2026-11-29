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
#include <exception>
#include <string_view>
#include <utility>

// Boost header files go here
#include <boost/asio/execution.hpp>
#include <boost/asio/execution_context.hpp>

// Geneva header files go here
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/concurrency/GThreadBudget.hpp"
#include "common/concurrency/GThreadPool.hpp"

namespace Gem::Common::Concurrency {

/******************************************************************************/
/**
 * A GThreadPool that Boost.Asio can post to: an asio execution context that owns one budgeted
 * GThreadPool, with an executor that submits to it. It takes the place of boost::asio::thread_pool,
 * so that handlers -- and strands made with boost::asio::make_strand() -- run on common's pool and
 * its threads are counted in the thread budget.
 *
 * The executor is never-blocking: execute() enqueues on the pool and never runs the function
 * inline. It offers the properties asio needs for post() (require(blocking.never)), dispatch() and
 * make_strand() (query(context), query(blocking)); the others (outstanding work, relationship,
 * allocator) are left to asio's defaults. No work is counted: the pool's workers live until its
 * destructor, and the pool counts every queued and running task.
 *
 * An exception that escapes a handler ends the program (GEM_TERMINATION), as on
 * boost::asio::thread_pool: a handler written for asio expects that.
 *
 * Destruction: the pool is destroyed before the context's services (a base is destroyed after the
 * members), so its workers run what is queued and are joined before the strands' service shuts
 * down. A handler submitted after that is dropped (GThreadPool::post()), and strand handlers left
 * behind by such a drop are destroyed unrun at the shutdown. This object must not be destroyed on
 * one of its own workers, which cannot join themselves.
 *
 * Not final: asio's check of the older executor form (detail/is_executor.hpp) derives from the type.
 */
class GThreadPoolAsio : public boost::asio::execution_context {
public:
    /** @brief The executor: a non-owning handle on the pool (see the class comment) */
    // NOLINTNEXTLINE(readability-identifier-naming): the name Boost.Asio requires
    class executor_type {
    public:
        /** @brief Submits @p f to the pool; returns before it runs @param f The function */
        template <typename F>
        void execute(F &&f) const {
            context_->pool_.post([f = std::forward<F>(f)] mutable {
                try {
                    std::move(f)();
                }
                catch(...) {
                    GEM_LOGGER << "A handler on a GThreadPoolAsio ended with an error:" << '\n'
                               << Gem::Common::describeException(std::current_exception()) << '\n'
                               << GEM_TERMINATION;
                }
            });
        }

        /** @brief @return The execution context, for asio (make_strand() keeps its service there) */
        [[nodiscard]] GThreadPoolAsio &query(
            boost::asio::execution::context_t /*unused*/
        ) const noexcept {
            return *context_;
        }
        /** @brief @return never: execute() only enqueues */
        [[nodiscard]] static constexpr boost::asio::execution::blocking_t
        query(boost::asio::execution::blocking_t /*unused*/) noexcept {
            return boost::asio::execution::blocking_t::never;
        }
        /** @brief @return This executor, which never blocks already */
        [[nodiscard]] executor_type require(
            boost::asio::execution::blocking_t::never_t /*unused*/
        ) const noexcept {
            return *this;
        }

        /** @brief @return Whether both submit to the same pool */
        friend bool operator==(const executor_type &a, const executor_type &b) noexcept {
            return a.context_ == b.context_;
        }

    private:
        friend class GThreadPoolAsio;
        explicit executor_type(GThreadPoolAsio &context) noexcept
          : context_(&context) {
        }

        GThreadPoolAsio *context_; ///< The pool's context; not owned
    };

    /**
     * @brief Starts the pool, reserving its threads in the thread budget (GThreadPool's budgeted
     * constructor) @param source The pool's name in the budget @param n_threads The number of
     * workers (0: the hardware threads) @param elasticity Whether fewer workers would do
     */
    GThreadPoolAsio(std::string_view source, unsigned int n_threads, ThreadElasticity elasticity)
      : pool_(source, n_threads, elasticity) {
    }

    GThreadPoolAsio(const GThreadPoolAsio &) = delete;
    GThreadPoolAsio(GThreadPoolAsio &&) = delete;
    GThreadPoolAsio &operator=(const GThreadPoolAsio &) = delete;
    GThreadPoolAsio &operator=(GThreadPoolAsio &&) = delete;
    /** @brief Drains and joins the pool, then shuts the services down (see the class comment) */
    ~GThreadPoolAsio() = default;

    /** @brief @return An executor that submits to the pool */
    [[nodiscard]] executor_type get_executor() noexcept {
        return executor_type{*this};
    }

private:
    GThreadPool pool_; ///< The pool; destroyed before the base's services
};

/******************************************************************************/

} /* namespace Gem::Common::Concurrency */
