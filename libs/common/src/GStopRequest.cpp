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

#include "common/GStopRequest.hpp"

// Standard header files go here
#include <atomic>
#include <csignal>
#include <mutex>

#include <pthread.h> // pthread_kill(), pthread_sigmask()

// Geneva header files go here
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/concurrency/GThreadGroup.hpp"

namespace Gem::Common {

/******************************************************************************/
namespace {

// What a signal handler can share with the program: lock-free atomics, set by the handler and read
// by other threads. The first notes that a stop signal has arrived (false until one has); the
// second names the thread that waits for the signals (set before any handler is installed).
std::atomic<bool> signal_arrived;     // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<pthread_t> signal_waiter; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static_assert(
    std::atomic<bool>::is_always_lock_free && std::atomic<pthread_t>::is_always_lock_free,
    "a signal handler may only use lock-free atomics"
);

/**
 * @brief The stop source of the process
 * @return The source, built once and never destroyed: the waiting thread may request a stop while
 *         the process ends
 */
std::stop_source &stopSource() {
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory,readability-identifier-naming)
    static auto *const source = new std::stop_source();
    return *source;
}

/** @brief The signals that request a stop @return SIGHUP and SIGUSR1 */
sigset_t stopSignals() {
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGHUP);
    sigaddset(&signals, SIGUSR1);
    return signals;
}

/**
 * @brief Notes the signal and hands it on to the waiting thread, which blocks it and takes it with
 * sigwait(); nothing else, so that it stays async-signal-safe
 * @param signum The signal
 */
void onStopSignal(int signum) {
    signal_arrived.store(true);
    ::pthread_kill(signal_waiter.load(), signum);
}

/**
 * @brief The body of the waiting thread: takes the stop signals, which it blocks from its start,
 * and requests the stop for each. Never returns; the thread ends with the process.
 */
[[noreturn]] void waitForStopSignals() {
    const sigset_t signals = stopSignals();
    for(;;) {
        int signum = 0;
        if(::sigwait(&signals, &signum) == 0) {
            stopSource().request_stop();
        }
    }
}

/**
 * @brief Starts the waiting thread with the stop signals blocked (it inherits the mask of the
 * calling thread, which is restored afterwards) and installs the handlers
 * @throws GException if the thread cannot be started or a handler cannot be installed
 */
void startStopSignalWaiter() {
    const sigset_t signals = stopSignals();
    sigset_t previous;
    if(::pthread_sigmask(SIG_BLOCK, &signals, &previous) != 0) {
        throw GException(
            GErrorStreamer() << "The signals of a stop request could not be blocked" << '\n'
        );
    }
    try {
        // The thread runs as long as the process; its group is never destroyed, so that nothing
        // waits for it at the end of the process
        // NOLINTNEXTLINE(cppcoreguidelines-owning-memory,readability-identifier-naming)
        static auto *const waiter = new Concurrency::GThreadGroup();
        signal_waiter.store(waiter->create_thread(waitForStopSignals)->native_handle());
    }
    catch(...) {
        ::pthread_sigmask(SIG_SETMASK, &previous, nullptr);
        throw;
    }
    ::pthread_sigmask(SIG_SETMASK, &previous, nullptr);

    struct sigaction action{};
    action.sa_handler = onStopSignal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART; // a system call the signal interrupts goes on
    bool installed = true;
    for(const int signum : {SIGHUP, SIGUSR1}) {
        installed = installed && sigaction(signum, &action, nullptr) == 0;
    }
    if(not installed) {
        throw GException(
            GErrorStreamer() << "A handler of a stop request could not be installed" << '\n'
        );
    }
}

} // namespace

/******************************************************************************/
/**
 * @brief Installs the handlers of a stop request and starts the thread that waits for its
 * signals, once (see the header)
 *
 * @throws GException if a handler cannot be installed or the thread cannot be started
 */
void installStopHandlers() {
    static std::once_flag once; // a call that throws leaves it unset: the next call tries again
    std::call_once(once, startStopSignalWaiter);
}

/******************************************************************************/
/**
 * Requests a stop from within the program (see the header).
 */
void requestStop() noexcept {
    stopSource().request_stop();
}

/******************************************************************************/
/**
 * @brief Whether a stop was requested (see the header): a signal counts from the moment its
 * handler has run, before the waiting thread has passed it on to the stop source
 *
 * @return true once a stop was requested
 */
bool stopRequested() {
    return signal_arrived.load() || stopSource().stop_requested();
}

/******************************************************************************/
/**
 * @brief The stop token of the process (see the header)
 * @return The token of the stop source
 */
std::stop_token stopToken() noexcept {
    return stopSource().get_token();
}

/******************************************************************************/

} /* namespace Gem::Common */
