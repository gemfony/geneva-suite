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
#include <algorithm>
#include <atomic>
#include <chrono>
#include <concepts>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GMoveOnlyFunctionT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/concurrency/GBlockingMPMCQueueT.hpp"
#include "common/concurrency/GCompletionLatch.hpp"
#include "common/concurrency/GThreadGroup.hpp"

namespace Gem::Common::Concurrency {

/******************************************************************************/
/**
 * A thread pool built entirely from common's own primitives -- a GThreadGroup of
 * worker threads (std::jthread) draining a shared, blocking, multi-producer/
 * multi-consumer task queue (GBlockingMPMCQueueT). It carries no third-party
 * dependency (in particular no Boost.ASIO io_context / work guard) and uses the
 * queue's terminal close() for clean, deadlock-free shutdown -- workers block at
 * ~0 CPU on an empty queue and wake the instant work is submitted or the pool is
 * shut down.
 *
 * Submit work with async_schedule(), which returns a std::future carrying the
 * task's result and any exception it threw; one if-constexpr template body handles
 * both void and non-void return types. When the outcome need not be observed, the
 * fire-and-forget post() schedules a task without allocating a promise/future.
 * wait() blocks until the pool has run empty. Workers are started eagerly in the
 * constructor, so nThreads() always reports the live worker count.
 *
 * Note: tasks are type-erased through GMoveOnlyFunctionT, so the submitted
 * callable plus its bound arguments only need to be movable, not copyable. The single-owner task
 * type expresses that a queued task is never copied, only moved to the worker that
 * runs it.
 *
 * This class is neither copyable nor movable (it owns threads, a queue, mutexes
 * and condition variables). wait(), setNThreads(), blocking_for_each() and for_each_or_rethrow()
 * called from a task of the same pool are refused with GException: they wait for tasks only its workers can
 * run, and could deadlock (from a task of another pool they run). A task may submit further work
 * to its own pool at any time; a wait() or setNThreads() that is waiting then waits for that
 * work, too.
 */
class GThreadPool final {
public:
    /***************************************************************************/
    /** @brief Deleted default constructor -- a thread count must be supplied */
    GThreadPool() = delete;
    /**
     * @brief Initialisation with a number of threads (0: the hardware threads assigned to the
     * process, getNHardwareThreads())
     */
    explicit GThreadPool(unsigned int n_threads);
    /** @brief The destructor drains the queue and joins all workers */
    ~GThreadPool();

    // Neither copyable nor movable (owns threads, a queue, mutexes and CVs).
    GThreadPool(GThreadPool const &) = delete;
    GThreadPool &operator=(GThreadPool const &) = delete;
    GThreadPool(GThreadPool &&) = delete;
    GThreadPool &operator=(GThreadPool &&) = delete;

    /**
     * @brief Sets the number of worker threads (lets the pool run empty first)
     */
    void setNThreads(unsigned int n_threads);
    /**
     * @brief Retrieves the current number of worker threads
     */
    [[nodiscard]] unsigned int nThreads() const;

    /** @brief Blocks until all submitted tasks have been processed */
    void wait();

    /***************************************************************************/
    /**
     * @brief True iff the calling thread is a worker of SOME GThreadPool (of any pool, not only this one).
     *
     * Lets nested work avoid spawning a second pool on a thread that is already a pool worker (which
     * multiplies threads without adding parallelism -- the outer pool already parallelises across the
     * outer work items). The mark is thread-local, so it reflects only the current thread's state.
     */
    [[nodiscard]] static bool inWorkerThread() noexcept;

    /**
     * @brief Refuses the named call if it comes from a task of this pool (see the class comment): for a
     * function that submits a task here and waits for it, as the pool's own waiting calls do
     */
    void refuseFromOwnWorker(std::string_view caller) const;

    /***************************************************************************/
    /**
     * Submits a task to the pool and returns immediately, before the task runs.
     * One overload (selected via if constexpr) handles both void and non-void
     * return types. The returned std::future carries the task's result and any
     * exception it threw.
     *
     * @tparam F The callable type to be invoked on a worker thread
     * @tparam args_type The argument types forwarded to and bound into the task
     * @param f The callable to be executed by a worker thread
     * @param args Arguments forwarded to and bound into the task
     * @return A std::future holding the result (and/or exception) of f(args...)
     */
    template <typename F, typename... args_type>
        requires std::invocable<F, args_type...>
    auto async_schedule(F &&f, args_type &&...args)
        -> std::future<std::invoke_result_t<F, args_type...>> {
        using result_type = std::invoke_result_t<F, args_type...>;

        auto const promise_ptr = std::make_shared<std::promise<result_type>>();
        std::future<result_type> result = promise_ptr->get_future();

        // The task: bind f + its arguments by value, fulfil the promise on
        // completion (or store the exception). One body for both void and
        // non-void via if constexpr.
        auto task = [promise_ptr,
                     f = std::forward<F>(f),
                     ... args = std::forward<args_type>(args)] mutable {
            try {
                if constexpr(std::is_void_v<result_type>) {
                    f(std::move(args)...);
                    promise_ptr->set_value();
                }
                else {
                    promise_ptr->set_value(f(std::move(args)...));
                }
            }
            catch(...) {
                try {
                    promise_ptr->set_exception(std::current_exception());
                }
                catch(...) { // set_exception() itself may throw -- nothing safe remains
                    GEM_LOGGER << "promise.set_exception() threw." << '\n'
                               << "We cannot continue" << '\n'
                               << GEM_TERMINATION;
                }
            }
        };

        // Submitters take a SHARED lock (a task of this pool takes none); wait()/setNThreads()
        // take it exclusively, so submissions run concurrently except while the pool is drained.
        if(not enqueue(GMoveOnlyFunctionT<void()>(std::move(task)))) {
            // The queue is closed (pool shutting down): surface the failure through
            // the future rather than losing it silently.
            promise_ptr->set_exception(
                std::make_exception_ptr(
                    GException(GErrorStreamer() << "submission after the pool was closed" << '\n')
                )
            );
        }
        return result;
    }

    /***************************************************************************/
    /**
     * Fire-and-forget submission: schedules the task but returns no future and
     * allocates no promise. As there is no result channel, an exception thrown by
     * the task ends it here and is reported (GEM_ERROR: logged and recorded in
     * GEM-EXCEPTION.log) -- never propagated, which would terminate the worker thread. Use this for tasks whose result and success the caller does
     * not need to observe; it still participates in wait().
     *
     * @tparam F The callable type to be invoked on a worker thread
     * @tparam args_type The argument types forwarded to and bound into the task
     * @param f The callable to be executed by a worker thread
     * @param args Arguments forwarded to and bound into the task
     */
    template <typename F, typename... args_type>
        requires std::invocable<F, args_type...>
    void post(F &&f, args_type &&...args) {
        auto task = [f = std::forward<F>(f), ... args = std::forward<args_type>(args)] mutable {
            try {
                (void)f(std::move(args)...); // any return value is discarded
            }
            catch(...) {
                GEM_LOGGER << "A fire-and-forget task ended with an error:" << '\n'
                           << Gem::Common::describeException(std::current_exception()) << '\n'
                           << GEM_ERROR;
            }
        };
        if(not enqueue(GMoveOnlyFunctionT<void()>(std::move(task)))) {
            GEM_LOGGER << "submission after the pool was closed;"
                       << " task dropped." << '\n'
                       << GEM_WARNING;
        }
    }

    /***************************************************************************/
    /**
     * @brief Runs @p per_item over every element of @p items on the pool and blocks until all have
     * finished (a bulk fork/join).
     *
     * At most one task per worker thread is submitted (fire-and-forget); each takes the next element
     * from one index shared by the batch until none is left, so a batch costs one submission per
     * worker rather than one per element. A private @c GCompletionLatch over these tasks is used to
     * wait for exactly this batch -- not the whole pool -- so it is safe when the pool is shared (e.g.
     * several algorithms submitting concurrently). @p per_item is invoked CONCURRENTLY, once per
     * element, so it must be safe to run on distinct elements in parallel (evaluating distinct work
     * items is the intended use). An exception thrown by @p per_item ends the work on its element
     * there: it is reported (GEM_ERROR: logged and recorded in GEM-EXCEPTION.log) and not propagated
     * -- the element is expected to record its own failure state, as a work item's processing status
     * does -- and the task goes on with the next element, so the join never hangs. A single-thread
     * pool degenerates to sequential execution in the order of the elements.
     *
     * On a closing pool (its destructor runs) the tasks it no longer takes are not run; the elements
     * are run by the tasks it took. If it took none, the call throws GException. If a submission
     * throws, the tasks already queued take no further element and are waited for before the
     * exception leaves.
     *
     * @tparam T The element type of the span (e.g. a work-item unique_ptr)
     * @tparam fn_type A callable invoked as @c per_item(T&) for each element
     * @param items The batch to run; its backing storage must outlive the call (this blocks until done)
     * @param per_item The work to run on each element (invoked concurrently)
     */
    template <typename T, typename fn_type>
    void blocking_for_each(std::span<T> items, const fn_type &per_item) {
        this->blocking_for_each(items, per_item, [](std::size_t /* open */) {
            return std::chrono::milliseconds::max(); // no report: wait for all
        });
    }

    /***************************************************************************/
    /**
     * @brief As blocking_for_each(items, per_item), and while it waits it calls @p while_waiting on
     * the waiting thread itself, with the number of elements not finished yet: first right away,
     * then after each interval it returns, as long as elements are open (a long wait can say so
     * without a thread of its own). An interval of std::chrono::milliseconds::max() waits for all. If
     * @p while_waiting throws, no further element is begun, and those that run are waited for before
     * the exception leaves.
     *
     * @tparam T The element type of the span
     * @tparam fn_type A callable invoked as @c per_item(T&) for each element
     * @tparam wait_fn_type A callable invoked as @c while_waiting(std::size_t open) that returns the
     *         std::chrono::milliseconds until its next call
     * @param items The batch to run @param per_item The work to run on each element
     * @param while_waiting Called while the batch runs (see above)
     */
    template <typename T, typename fn_type, typename wait_fn_type>
    void blocking_for_each(
        std::span<T> items,
        const fn_type &per_item,
        const wait_fn_type &while_waiting
    ) {
        this->refuseFromOwnWorker("blocking_for_each()");
        if(items.empty()) {
            return;
        }
        // At most one task per worker; each takes the next element from one shared index until
        // none is left, so a batch costs one submission per worker, not one per element
        const std::size_t n_tasks = std::min<std::size_t>(items.size(), this->nThreads());
        auto const batch = std::make_shared<Batch>(items.size(), n_tasks);
        std::size_t t = 0;
        try {
            for(; t < n_tasks; ++t) {
                auto task = [items, &per_item, batch] { runBatchTask_(items, per_item, *batch); };
                if(not enqueue(GMoveOnlyFunctionT<void()>(std::move(task)))) {
                    batch->tasks.count_down(); // refused (the pool is closing): it never runs
                }
            }
            awaitBatch_(*batch, while_waiting);
        }
        // Out of memory, say, or an exception of while_waiting: the tasks hold items and per_item,
        // so they are waited for
        catch(...) {
            batch->next.store(items.size()); // the queued tasks take no further element
            for(; t < n_tasks; ++t) {
                batch->tasks.count_down();
            }
            batch->tasks.wait();
            throw;
        }
        // Elements no task took: every task of the batch was refused by a closing pool
        const std::size_t n_not_run = batch->open.load();
        checkThat(
            n_not_run == 0,
            "blocking_for_each(): ",
            n_not_run,
            " of ",
            items.size(),
            " elements were not run, as the pool was closed"
        );
    }

    /***************************************************************************/
    /**
     * @brief As blocking_for_each(items, per_item), for work whose elements do not record a failure
     * themselves: an exception of @p per_item is not reported but handed to the caller. All elements
     * run, whether or not one of them failed; then the exception of the first failed element, in the
     * order of the elements, is rethrown with its type. Those of further elements are dropped.
     *
     * @tparam T The element type of the span
     * @tparam fn_type A callable invoked as @c per_item(T&) for each element
     * @param items The batch to run @param per_item The work to run on each element (invoked
     *        concurrently)
     */
    template <typename T, typename fn_type>
    void for_each_or_rethrow(std::span<T> items, const fn_type &per_item) {
        this->refuseFromOwnWorker("for_each_or_rethrow()");
        std::vector<std::exception_ptr> failures(items.size()); // each task writes its element's
        this->blocking_for_each(items, [&per_item, &failures, first = items.data()](T &item) {
            try {
                per_item(item);
            }
            catch(...) {
                failures[static_cast<std::size_t>(&item - first)] = std::current_exception();
            }
        });
        for(const std::exception_ptr &failure : failures) {
            if(failure) {
                std::rethrow_exception(failure);
            }
        }
    }

private:
    /***************************************************************************/
    /**
     * @brief The shared state of one blocking_for_each() call: the index of the next element to
     * take, the number of elements not finished, and a latch over the batch's tasks. Held by a
     * shared_ptr in every task and in the waiting caller, so it outlives the last task.
     */
    struct Batch {
        /**
         * @brief Arms a batch of @p n_items elements, run by @p n_tasks tasks
         * @param n_items The number of elements @param n_tasks The number of tasks
         */
        Batch(std::size_t n_items, std::size_t n_tasks)
          : open(n_items)
          , tasks(n_tasks) { /* nothing */
        }

        std::atomic<std::size_t> next{0}; ///< The next element to take (beyond the end: none left)
        std::atomic<std::size_t> open;    ///< The elements not finished yet
        GCompletionLatch tasks;           ///< Counted down when a task of the batch ends
    };

    /***************************************************************************/
    /**
     * @brief The body of one task of a blocking_for_each() batch: takes the next element of the
     * batch and runs @p per_item on it, until no element is left. An exception of @p per_item is
     * reported and ends the work on its element only.
     * @tparam T The element type @tparam fn_type The callable invoked as @c per_item(T&)
     * @param items The batch @param per_item The work per element @param batch The batch's state
     */
    template <typename T, typename fn_type>
    static void runBatchTask_(std::span<T> items, const fn_type &per_item, Batch &batch) {
        // Counted down on every way out of the task -- also if a report below throws -- so that
        // the join never hangs
        const GScopeExitT arrival([&batch] { batch.tasks.count_down(); });
        for(std::size_t k = batch.next.fetch_add(1); k < items.size();
            k = batch.next.fetch_add(1)) {
            try {
                per_item(items[k]);
            }
            // Reported here, where the element ends; it records its own failure
            catch(...) {
                GEM_LOGGER << "A task of a bulk fork/join ended with an error:" << '\n'
                           << Gem::Common::describeException(std::current_exception()) << '\n'
                           << GEM_ERROR;
            }
            batch.open.fetch_sub(1);
        }
    }

    /***************************************************************************/
    /**
     * @brief Waits for the tasks of a blocking_for_each() batch and calls @p while_waiting with the
     * number of elements not finished: at once, then after each interval it returns.
     * @tparam wait_fn_type A callable invoked as @c while_waiting(std::size_t open) that returns the
     *         std::chrono::milliseconds until its next call (max(): none)
     * @param batch The batch's state @param while_waiting Called while the batch runs
     */
    template <typename wait_fn_type>
    static void awaitBatch_(Batch &batch, const wait_fn_type &while_waiting) {
        std::chrono::milliseconds next = while_waiting(batch.open.load());
        while(batch.tasks.remaining() > 0) {
            if(next == std::chrono::milliseconds::max()) {
                batch.tasks.wait();
                return;
            }
            if(batch.tasks.wait_for(next)) {
                return;
            }
            next = while_waiting(batch.open.load());
        }
    }

    /***************************************************************************/
    /**
     * @brief Common submission path for async_schedule()/post(). Increments the
     * in-flight counter and enqueues the (already type-erased) task under a shared
     * submission lock, which a task of this pool does without. Returns false if the
     * queue was closed (pool shutting down), having left the counter unchanged.
     */
    bool enqueue(GMoveOnlyFunctionT<void()> task);

    /***************************************************************************/
    /**
     * @brief Worker body: drains the queue until it is closed and empty. Observes the
     * jthread's stop_token: a stop request closes the task queue, so the worker still drains
     * the remaining tasks (their futures complete) and then exits -- request_stop() is thus a
     * graceful "drain and stop", never an abrupt abandon.
     */
    void worker_loop(const std::stop_token &st);
    /**
     * @brief Starts n worker threads draining the (current) queue
     */
    void start_workers(unsigned int n);
    /** @brief Blocks (under counter_mutex_) until no tasks are in flight */
    void drain();
    /***************************************************************************/
    // The task queue is held in an optional so setNThreads() can replace it (the
    // queue's close() is terminal). It is unbounded (capacity 0): submission never
    // blocks on fullness. Always engaged after construction.
    std::optional<GBlockingMPMCQueueT<GMoveOnlyFunctionT<void()>, 0>> task_queue_;

    GThreadGroup worker_group_; ///< Holds the worker threads (std::jthread)

    mutable std::mutex counter_mutex_; ///< Guards tasks_in_flight_
    std::condition_variable all_done_; ///< Signalled when tasks_in_flight_ hits 0
    std::size_t tasks_in_flight_ = 0;  ///< Submitted-but-not-yet-completed tasks

    /**
     * Submitters hold this shared, except the pool's own tasks, which hold nothing;
     * wait()/setNThreads() hold it exclusively, so the pool can be quiesced (no new submissions
     * from outside) while it drains.
     */
    mutable std::shared_mutex submission_mutex_;

    /**
     * The configured / live number of worker threads (atomic: read without the lock that
     * setNThreads() writes it under)
     */
    std::atomic<unsigned int> n_threads_;
};

/******************************************************************************/

} /* namespace Gem::Common::Concurrency */
