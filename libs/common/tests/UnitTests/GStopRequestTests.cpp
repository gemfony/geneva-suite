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

// The stop request (common/GStopRequest.hpp): what lets a long run end cleanly when a batch system
// sends its warning. The flag cannot be cleared, so every case runs in a child process of its own,
// which reports through its exit code.

#include <catch2/catch_test_macros.hpp>

#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <csignal>
#include <functional>
#include <mutex>
#include <thread>
#include <tuple>

#include "common/GStopRequest.hpp"

#include "common/testing/GChildProcess.hpp"

using namespace Gem::Common;
using namespace Gem::Common::Testing;

namespace {

/** @brief The handler of @p signum in this process */
void (*handlerOf(int signum))(int) {
    struct sigaction current{};
    ::sigaction(signum, nullptr, &current);
    return current.sa_handler;
}

/** @brief Installs the handlers, raises @p signum and says whether the flag is set */
int raiseAfterInstall(int signum) {
    if(stopRequested()) {
        return CHILD_FAILED; // set before any signal
    }
    installStopHandlers();
    if(stopRequested()) {
        return CHILD_FAILED; // set by the installation alone
    }
    if(std::raise(signum) != 0) {
        return CHILD_FAILED;
    }
    return stopRequested() ? CHILD_PASSED : CHILD_FAILED;
}

/**
 * @brief Whether a thread that waits on stopToken() ends its wait soon after @p ask_for_stop:
 * within a second, where the wait without a stop would last ten
 */
bool tokenWaitEndsAfter(std::function<void()> const &ask_for_stop) {
    std::mutex mutex;
    std::condition_variable_any wake;
    std::chrono::steady_clock::duration waited{};
    bool woken_by_stop = false;
    std::jthread waiter([&] {
        std::unique_lock lock(mutex);
        const auto start = std::chrono::steady_clock::now();
        std::ignore = wake.wait_until(lock, stopToken(), start + std::chrono::seconds(10), [] {
            return false;
        });
        waited = std::chrono::steady_clock::now() - start;
        woken_by_stop = stopToken().stop_requested();
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50)); // the waiter is waiting
    ask_for_stop();
    waiter.join();
    return woken_by_stop && waited < std::chrono::seconds(1);
}

} // namespace

TEST_CASE("installStopHandlers(): SIGUSR1 requests a stop", "[common][stop-request]") {
    CHECK(passed(inChild([] { return raiseAfterInstall(SIGUSR1); })));
}

TEST_CASE("installStopHandlers(): SIGHUP requests a stop", "[common][stop-request]") {
    CHECK(passed(inChild([] { return raiseAfterInstall(SIGHUP); })));
}

TEST_CASE(
    "installStopHandlers(): a second installation changes nothing",
    "[common][stop-request]"
) {
    CHECK(passed(inChild([] {
        installStopHandlers();
        auto *const usr1 = handlerOf(SIGUSR1);
        auto *const hup = handlerOf(SIGHUP);
        installStopHandlers();
        if(handlerOf(SIGUSR1) != usr1 || handlerOf(SIGHUP) != hup || stopRequested()) {
            return CHILD_FAILED;
        }
        if(std::raise(SIGUSR1) != 0) {
            return CHILD_FAILED;
        }
        return stopRequested() ? CHILD_PASSED : CHILD_FAILED;
    })));
}

TEST_CASE(
    "installStopHandlers(): SIGTERM keeps its default and ends the process",
    "[common][stop-request]"
) {
    const int status = inChild([] {
        // The default to start from: a process started in the background may inherit an ignored
        // signal, which installStopHandlers() is not to change either
        if(std::signal(SIGTERM, SIG_DFL) == SIG_ERR) {
            return CHILD_FAILED;
        }
        auto *const interrupt = handlerOf(SIGINT);
        installStopHandlers();
        if(handlerOf(SIGTERM) != SIG_DFL || handlerOf(SIGINT) != interrupt) {
            return CHILD_FAILED;
        }
        std::ignore = std::raise(SIGTERM); // a failed raise() reaches the failure below
        return CHILD_FAILED;               // not reached: SIGTERM ends the process
    });
    REQUIRE(WIFSIGNALED(status));
    CHECK(WTERMSIG(status) == SIGTERM);
}

TEST_CASE("stopRequested(): no stop is requested without a signal", "[common][stop-request]") {
    CHECK(passed(inChild([] {
        installStopHandlers();
        return stopRequested() ? CHILD_FAILED : CHILD_PASSED;
    })));
}

TEST_CASE("stopToken(): a stop signal ends a wait on the token at once", "[common][stop-request]") {
    CHECK(passed(inChild([] {
        installStopHandlers();
        const bool ended = tokenWaitEndsAfter([] { std::ignore = ::kill(::getpid(), SIGUSR1); });
        return ended && stopRequested() ? CHILD_PASSED : CHILD_FAILED;
    })));
}

TEST_CASE(
    "stopToken(): a signal raised on a thread ends a wait on the token",
    "[common][stop-request]"
) {
    CHECK(passed(inChild([] {
        installStopHandlers();
        return tokenWaitEndsAfter([] { std::ignore = std::raise(SIGHUP); }) ? CHILD_PASSED
                                                                            : CHILD_FAILED;
    })));
}

TEST_CASE("stopToken(): requestStop() ends a wait on the token at once", "[common][stop-request]") {
    CHECK(passed(inChild([] {
        return tokenWaitEndsAfter([] { requestStop(); }) && stopRequested() ? CHILD_PASSED
                                                                            : CHILD_FAILED;
    })));
}

TEST_CASE(
    "installStopHandlers(): the signals stay unblocked in the calling thread",
    "[common][stop-request]"
) {
    // An external program inherits the mask of the thread that starts it: it must still receive a
    // batch system's warning
    CHECK(passed(inChild([] {
        installStopHandlers();
        sigset_t mask;
        ::pthread_sigmask(SIG_BLOCK, nullptr, &mask);
        return sigismember(&mask, SIGUSR1) == 0 && sigismember(&mask, SIGHUP) == 0 ? CHILD_PASSED
                                                                                   : CHILD_FAILED;
    })));
}
