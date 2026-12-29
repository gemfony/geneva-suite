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

// Where an error is reported: once, at the place where it is finally handled -- not where it is
// thrown, and not again on each rethrow. An error that a caller catches and handles prints nothing;
// one that ends the program is written once to the standard error stream and once to
// GEM-EXCEPTION.log (the fatal report); one that ends a task is reported once by GEM_ERROR, by the
// handler that ends it (here the thread pool's bulk fork/join).

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <sys/resource.h>
#include <sys/wait.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GFatalReport.hpp"
#include "common/GLogger.hpp"
#include "common/concurrency/GThreadPool.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GCapturedStream.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "common/testing/GStandardTests.hpp"

#include "common/testing/GChildProcess.hpp"

using namespace Gem::Common;
using Gem::Common::Testing::GCapturedStream;
using Gem::Common::Testing::GScratchDirectory;

namespace {

/** @brief Captures what GEM_LOGGER hands to its targets while the object lives */
class GCapturedReport {
public:
    GCapturedReport() {
        GEM_LOGGER.addLogTarget(target_);
    }
    GCapturedReport(GCapturedReport const &) = delete;
    GCapturedReport(GCapturedReport &&) = delete;
    GCapturedReport &operator=(GCapturedReport const &) = delete;
    GCapturedReport &operator=(GCapturedReport &&) = delete;
    ~GCapturedReport() {
        GEM_LOGGER.resetLogTargets();
    }
    [[nodiscard]] std::vector<std::string> messages() const {
        return target_->messages();
    }

private:
    std::shared_ptr<Gem::Common::Testing::GCapturedLog> target_ =
        std::make_shared<Gem::Common::Testing::GCapturedLog>();
};

/** @brief How often @p what occurs in @p text */
std::size_t occurrences(std::string_view text, std::string_view what) {
    std::size_t n = 0;
    for(std::size_t pos = text.find(what); pos != std::string_view::npos;
        pos = text.find(what, pos + what.size())) {
        ++n;
    }
    return n;
}

constexpr std::string_view EXCEPTION_LOG = "GEM-EXCEPTION.log";

/** @brief Throws an error whose message is to name this function */
[[noreturn]] void throwingFunction() {
    throw GException(GErrorStreamer() << "the reason" << '\n');
}

} // namespace

TEST_CASE(
    "An error thrown and caught by a caller produces no error output",
    "[common][error-report]"
) {
    GScratchDirectory const directory("gem_error_report_caught");
    GCapturedReport const log;

    std::string err;
    bool handled = false;
    {
        GCapturedStream const captured(std::cerr);
        try {
            throw GException(GErrorStreamer() << "a caught and handled error" << '\n');
        }
        catch(GException const &e) {
            handled = std::string(e.what()).contains("a caught and handled error");
        }
        err = captured.text();
    }

    CHECK(handled);
    CHECK(err.empty());
    CHECK_FALSE(std::filesystem::exists(EXCEPTION_LOG));
    CHECK(log.messages().empty());
}

TEST_CASE(
    "The message of an error names the file and line and function of the throw",
    "[common][error-report]"
) {
    std::string what;
    try {
        throwingFunction();
    }
    catch(GException const &e) {
        what = e.what();
    }
    CHECK(what.contains("GErrorReportTests.cpp at line "));
    CHECK(what.contains("throwingFunction"));
    CHECK(what.contains("Recorded on "));
    CHECK(what.ends_with("the reason\n"));
}

TEST_CASE(
    "An error that ends the program is written once to stderr and once to GEM-EXCEPTION.log",
    "[common][error-report]"
) {
    GScratchDirectory const directory("gem_error_report_fatal");

    int const status = Gem::Common::Testing::inChild([] {
        // The child: its stderr to a file, the fatal report as its terminate handler, and an
        // error that is caught, wrapped and rethrown before nobody handles it. An exception that
        // leaves the function of a thread ends the program (std::terminate()).
        if(std::freopen("stderr.txt", "w", stderr) == nullptr) {
            std::_Exit(98);
        }
        installFatalReport();
        std::thread([] {
            try {
                throw GException(GErrorStreamer() << "the inner cause" << '\n');
            }
            catch(GException const &e) {
                throw GException(GErrorStreamer() << "the outer context" << '\n' << e.what());
            }
        }).join();
        return 99; // not reached
    });
    REQUIRE(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == EXIT_FAILURE);

    const std::string err = loadTextDataFromFile("stderr.txt");
    CHECK(occurrences(err, "the inner cause") == 1);
    CHECK(occurrences(err, "the outer context") == 1);

    const std::string recorded = loadTextDataFromFile(EXCEPTION_LOG);
    CHECK(occurrences(recorded, "the inner cause") == 1);
    CHECK(occurrences(recorded, "the outer context") == 1);
}

TEST_CASE(
    "GEM_ERROR reports an error once to the log and once to GEM-EXCEPTION.log without a throw",
    "[common][error-report]"
) {
    GScratchDirectory const directory("gem_error_report_gerror");
    GCapturedReport const log;

    CHECK_NOTHROW(GEM_LOGGER << "a task ended" << '\n' << GEM_ERROR);

    const auto messages = log.messages();
    REQUIRE(messages.size() == 1);
    CHECK(messages.front().contains("a task ended"));
    CHECK(messages.front().contains("ERROR"));
    CHECK(occurrences(loadTextDataFromFile(EXCEPTION_LOG), "a task ended") == 1);
}

TEST_CASE(
    "A task of the thread pool that ends with an error is reported once where it ends",
    "[common][error-report]"
) {
    GScratchDirectory const directory("gem_error_report_pool");
    GCapturedReport const log;

    Concurrency::GThreadPool pool(2);
    std::vector<int> items{0, 1, 2, 3};
    pool.blocking_for_each(std::span<int>(items), [](int &item) {
        if(item == 2) {
            throw GException(GErrorStreamer() << "item two failed" << '\n');
        }
        item += 10;
    });

    CHECK(items == std::vector<int>{10, 11, 2, 13});
    const auto messages = log.messages();
    REQUIRE(messages.size() == 1);
    CHECK(messages.front().contains("item two failed"));
    CHECK(occurrences(loadTextDataFromFile(EXCEPTION_LOG), "item two failed") == 1);
}

TEST_CASE(
    "recordError() appends the place and the error to GEM-EXCEPTION.log",
    "[common][error-report][record-error]"
) {
    GScratchDirectory const directory("gem_error_report_record");

    recordError("the place of the handler", "the first cause");
    recordError("", "the second cause");

    const std::string recorded = loadTextDataFromFile(EXCEPTION_LOG);
    CHECK(occurrences(recorded, "the place of the handler") == 1);
    CHECK(occurrences(recorded, "the first cause") == 1);
    CHECK(occurrences(recorded, "the second cause") == 1);
    CHECK(occurrences(recorded, "ERROR ( recorded on ") == 2);
}

TEST_CASE(
    "recordError() writes to std::cerr if GEM-EXCEPTION.log cannot be opened",
    "[common][error-report][record-error]"
) {
    GScratchDirectory const directory("gem_error_report_record_fallback");
    // A directory of that name: the file cannot be opened for appending
    std::filesystem::create_directory(std::filesystem::path(EXCEPTION_LOG));

    std::string err;
    {
        GCapturedStream const captured(std::cerr);
        CHECK_NOTHROW(recordError("the place", "a cause with nowhere to go"));
        err = captured.text();
    }

    CHECK(err.contains("could not open"));
    CHECK(occurrences(err, "a cause with nowhere to go") == 1);
}

TEST_CASE(
    "GEM_TERMINATION writes the error to GEM-TERMINATION.log and to stderr and aborts",
    "[common][error-report][termination]"
) {
    GScratchDirectory const directory("gem_error_report_termination");

    int const status = Gem::Common::Testing::inChild([] {
        // The deliberate abort: no core file, and not the test framework's handler of SIGABRT
        const rlimit no_core{0, 0};
        ::setrlimit(RLIMIT_CORE, &no_core);
        if(std::signal(SIGABRT, SIG_DFL) == SIG_ERR) {
            std::_Exit(97);
        }
        if(std::freopen("stderr.txt", "w", stderr) == nullptr) {
            std::_Exit(98);
        }
        GEM_LOGGER << "the reason to terminate" << '\n' << GEM_TERMINATION;
        return 99; // not reached
    });
    REQUIRE(WIFSIGNALED(status));
    CHECK(WTERMSIG(status) == SIGABRT);

    CHECK(occurrences(loadTextDataFromFile("GEM-TERMINATION.log"), "the reason to terminate") == 1);
    CHECK(occurrences(loadTextDataFromFile("stderr.txt"), "the reason to terminate") == 1);
    CHECK_FALSE(std::filesystem::exists(EXCEPTION_LOG));
}

TEST_CASE(
    "GLogger::terminateApplication() prints the error and aborts",
    "[common][error-report][termination]"
) {
    GScratchDirectory const directory("gem_error_report_terminate_application");

    int const status = Gem::Common::Testing::inChild([] {
        const rlimit no_core{0, 0};
        ::setrlimit(RLIMIT_CORE, &no_core);
        if(std::signal(SIGABRT, SIG_DFL) == SIG_ERR) {
            std::_Exit(97);
        }
        if(std::freopen("stderr.txt", "w", stderr) == nullptr) {
            std::_Exit(98);
        }
        GLogger logger;
        logger.terminateApplication("the last words\n");
        return 99; // not reached
    });
    REQUIRE(WIFSIGNALED(status));
    CHECK(WTERMSIG(status) == SIGABRT);
    // The error comes first, once. What the terminate handler prints after it is the standard
    // library's (libstdc++: "terminate called without an active exception"), and whether it reaches
    // the file depends on whether stderr is flushed before the abort, which differs between builds.
    CHECK(loadTextDataFromFile("stderr.txt").starts_with("the last words\n"));
    CHECK(occurrences(loadTextDataFromFile("stderr.txt"), "the last words") == 1);
}

namespace {

/** @brief A log target that appends each message with its severity to a file */
class GFileTarget : public GBaseLogTarget {
public:
    void
    log(std::string const &message, LogType severity, std::string const &source) const override {
        std::ofstream("targets.txt", std::ios_base::app)
            << Gem::Common::enumName(severity) << (source.empty() ? "" : " [" + source + "]")
            << ": " << message;
    }
};

/** @brief Marks that the handlers of std::exit() ran */
void markCleanExit() {
    std::ofstream("atexit.txt") << "ran";
}

} // namespace

TEST_CASE(
    "GEM_LOGEXIT logs the message with its severity and exits cleanly with the return code",
    "[common][error-report][exit]"
) {
    GScratchDirectory const directory("gem_error_report_logexit");

    int const status = Gem::Common::Testing::inChild([] {
        if(std::freopen("stderr.txt", "w", stderr) == nullptr) {
            std::_Exit(98);
        }
        GEM_LOGGER.addLogTarget(std::make_shared<GFileTarget>());
        if(std::atexit(markCleanExit) != 0) {
            std::_Exit(97);
        }
        GEM_LOGGER << "the reason to leave" << GEM_LOGEXIT(3);
        return 99; // not reached
    });
    REQUIRE(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 3);

    const std::string targets = loadTextDataFromFile("targets.txt");
    CHECK(targets.contains("EXIT: the reason to leave\n"));
    CHECK(occurrences(loadTextDataFromFile("stderr.txt"), "the reason to leave") == 1);
    CHECK(loadTextDataFromFile("atexit.txt") == "ran");
    CHECK_FALSE(std::filesystem::exists(EXCEPTION_LOG));
}

TEST_CASE("GEM_LOGEXIT prints the message once on the console", "[common][error-report][exit]") {
    GScratchDirectory const directory("gem_error_report_logexit_console");

    // Without a target (the default is the console), with the console as a target, and with a
    // default target that is not the console
    int const setup = GENERATE(0, 1, 2);
    CAPTURE(setup);
    int const status = Gem::Common::Testing::inChild([setup] {
        if(std::freopen("stderr.txt", "w", stderr) == nullptr) {
            std::_Exit(98);
        }
        if(setup == 1) {
            GEM_LOGGER.addLogTarget(std::make_shared<GConsoleLogger>());
        }
        if(setup == 2) {
            GEM_LOGGER.setDefaultLogTarget(std::make_shared<GFileTarget>());
        }
        GEM_LOGGER << "the reason to leave" << GEM_LOGEXIT(3);
        return 99; // not reached
    });
    REQUIRE(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 3);
    CHECK(occurrences(loadTextDataFromFile("stderr.txt"), "the reason to leave") == 1);
    CHECK(std::filesystem::exists("targets.txt") == (setup == 2));
}

TEST_CASE(
    "GLogger::exitApplication() prints the message and exits with the return code",
    "[common][error-report][exit]"
) {
    GScratchDirectory const directory("gem_error_report_exit_application");

    int const status = Gem::Common::Testing::inChild([] {
        if(std::freopen("stderr.txt", "w", stderr) == nullptr) {
            std::_Exit(98);
        }
        if(std::atexit(markCleanExit) != 0) {
            std::_Exit(97);
        }
        GLogger logger;
        logger.exitApplication("goodbye\n", 5);
        return 99; // not reached
    });
    REQUIRE(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 5);
    CHECK(loadTextDataFromFile("stderr.txt") == "goodbye\n");
    CHECK(loadTextDataFromFile("atexit.txt") == "ran");
}

TEST_CASE(
    "installFatalReport() installs once: a terminate handler set afterwards stays",
    "[common][error-report][fatal]"
) {
    int const status = Gem::Common::Testing::inChild([] {
        installFatalReport();
        const std::terminate_handler fatal_report = std::get_terminate();
        const std::terminate_handler own = [] { std::_Exit(7); };
        std::set_terminate(own);
        installFatalReport();
        const bool kept = std::get_terminate() == own && fatal_report != own;
        return kept ? Gem::Common::Testing::CHILD_PASSED : Gem::Common::Testing::CHILD_FAILED;
    });
    REQUIRE(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 0);
}
