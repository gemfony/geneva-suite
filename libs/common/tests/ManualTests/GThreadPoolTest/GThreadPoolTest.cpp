/**
 * @file GThreadPoolTest.cpp
 */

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

// Standard headers go here
#include <chrono>
#include <cmath>
#include <future>
#include <iostream>
#include <random>
#include <thread>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GCommandLineParser.hpp"
#include "common/GFatalReport.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/concurrency/GThreadPool.hpp"

using namespace Gem::Common;
using namespace Gem::Common::Concurrency;

const std::size_t N_RESIZE_EVENTS = 0;
const std::size_t NJOBS = 100;
const std::size_t N_ITERATIONS = 5;

/************************************************************************/
/**
 * A simple test task that sets a flag when process() has been called
 */
class GTestTask {
public:
    /********************************************************************/
    /**
	 * The default constructor
	 */
    GTestTask() = default;

    /********************************************************************/
    /**
	 * Returns the current counter value (net result of increment/decrement calls)
	 */
    [[nodiscard]] std::int32_t counterValue() const {
        return counter_value_;
    }

    /********************************************************************/
    /**
	 * Retrieves the number of process() calls
	 */
    [[nodiscard]] std::uint32_t processCalledValue() const {
        return process_called_;
    }

    /********************************************************************/
    /**
	 * Performs work on this object. This is the function to be executed
	 * inside of the threads
	 */
    void process(bool simulate_crash) {
        if(uniform_bool_(gr_)) {
            this->increment();
        }
        else {
            this->decrement();
        }

        std::this_thread::sleep_for(
            std::chrono::milliseconds(
                this->uniform_int_(gr_, std::uniform_int_distribution<long>::param_type(10, 20))
            )
        );

        if(simulate_crash) {
            throw GException(
                GErrorStreamer() << "SHF-Exception (Some Horrible Failure)" << '\n'
                                 << "occurred, as requested ..." << '\n'
            );
        }
    }

private:
    /********************************************************************/
    /**
	 * Increments the local counter
	 */
    void increment() {
        counter_value_++;
        process_called_++;
    }

    /********************************************************************/
    /**
	 * Decrements the local counter
	 */
    void decrement() {
        counter_value_--;
        process_called_++;
    }

    /********************************************************************/
    std::int32_t counter_value_ = 0; ///< The internal value to be decremented or incremented
    std::uint32_t process_called_ =
        0; ///< This counter will be incremented whenever process() is called

    // A standard engine of the task's own: a task is processed by one thread at a time (the pool
    // is waited for between the submissions), and common's programs do not depend on hap
    std::mt19937_64 gr_{std::random_device{}()};
    std::uniform_int_distribution<long> uniform_int_;
    std::bernoulli_distribution uniform_bool_; // probability of 0.5 is the default
};

/************************************************************************/
/**
 * A load test of GThreadPool, run by hand. It submits a number of tasks to the pool, waits for
 * them and submits them again, a number of times, optionally resizing the pool while tasks run. It
 * exits with 1 when a task was run a wrong number of times or threw without being asked to (with
 * --simulate_thread_crash, the last task of the last round throws, and that exception must arrive
 * through its future). The same behaviour is asserted in the unit tests (GThreadPoolTests.cpp).
 */
// NOLINTNEXTLINE(readability-function-size) -- manual-test main: CLI setup, task submission loop, and result verification form one linear test scenario
int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    std::mt19937_64 gr{
        std::random_device{}()
    }; // A standard engine: common's programs do not use hap
    std::uniform_int_distribution<unsigned int> uniform_int;

    //----------------------------------------------------------------
    // Local variables
    bool simulate_thread_crash = false;
    std::size_t n_resize_events = N_RESIZE_EVENTS;
    std::size_t n_jobs = NJOBS;              // The number of tasks in each iteration
    std::size_t n_iterations = N_ITERATIONS; // The default number of iterations
    bool show_cl_options = false; // When set to true, will show a summary of command line options

    //----------------------------------------------------------------
    // Create the parser builder -- needed for command line parsing
    Gem::Common::GParserBuilder gpb;

    // Register some command line options
    gpb.registerCLParameter<std::size_t>("n_jobs,j", n_jobs, NJOBS)
        << "The number of TestTask objects on which work is performed";

    gpb.registerCLParameter<std::size_t>("n_iterations,i", n_iterations, N_ITERATIONS)
        << "The number of test iteration";

    gpb.registerCLParameter<std::size_t>("n_resize_events,r", n_resize_events, N_RESIZE_EVENTS)
        << "Tests random resizing of the thread pool \"n_resize_events\" times";

    gpb.registerCLParameter<bool>(
        "simulate_thread_crash,s",
        simulate_thread_crash,
        false // the default value
        ,
        "When set to true, simulates the crash of a single thread",
        true // implicit allowed (i.e. "-s" without argument)
        ,
        true // the implicit value
    );

    gpb.registerCLParameter<bool>(
        "show_cl_options,o",
        show_cl_options,
        false // the default value
        ,
        "When set to true, shows a summary of command line options",
        true // implicit allowed (i.e. "-o" without argument)
        ,
        true // the implicit value
    );

    // Parse the command line and leave if the help flag was given
    if(Gem::Common::GCL_HELP_REQUESTED == gpb.parseCommandLine(argc, argv, show_cl_options)) {
        return 0;
    }

    //----------------------------------------------------------------
    // Start measurements

    // Create a number of test tasks
    std::vector<std::shared_ptr<GTestTask>> tasks(n_jobs);
    for(std::size_t i = 0; i < n_jobs; i++) {
        tasks.at(i) = std::make_shared<GTestTask>();
    }

    // Submit each task to the pool a number of times
    Gem::Common::Concurrency::GThreadPool gtp{4};
    double const resize_likelihood =
        (std::min)(static_cast<double>(n_resize_events) / static_cast<double>(n_iterations), 1.);
    std::bernoulli_distribution weighted_bool(resize_likelihood);

    std::size_t n_failures = 0;
    std::size_t n_exceptions = 0;
    for(std::size_t n = 0; n < n_iterations; n++) {
        // Submission number n
        std::vector<std::future<void>> futures;
        futures.reserve(n_jobs);
        for(std::size_t i = 0; i < n_jobs; i++) {
            bool stc = false;
            if(i == n_jobs - 1 && n == n_iterations - 1 && simulate_thread_crash) {
                stc = true;
            }

            futures.push_back(gtp.async_schedule([&tasks, i, stc] { tasks.at(i)->process(stc); }));
        }

        if(n_resize_events > 0 && weighted_bool(gr)) {
            unsigned int const nt =
                uniform_int(gr, std::uniform_int_distribution<unsigned int>::param_type(1, 20));
            gtp.setNThreads(nt);

            GEM_LOGGER << "Resized thread pool to size " << nt << '\n' << GEM_LOGGING;
        }

        // Wait for all tasks to complete and collect their exceptions
        gtp.wait();
        for(auto &f : futures) {
            try {
                f.get();
            }
            catch(GException const &) {
                ++n_exceptions;
            }
        }
    }

    // Check that each task has been called exactly n_iterations times
    for(std::size_t i = 0; i < n_jobs; i++) {
        if(n_iterations != tasks.at(i)->processCalledValue()) {
            ++n_failures;
            GEM_LOGGER << "In task " << i << ":" << '\n'
                       << "Got wrong number of calls: " << tasks.at(i)->processCalledValue() << "."
                       << '\n'
                       << GEM_LOGGING;
        }
    }
    std::size_t const expected_exceptions = simulate_thread_crash ? 1 : 0;
    if(n_exceptions != expected_exceptions) {
        ++n_failures;
        GEM_LOGGER << n_exceptions << " tasks threw, expected " << expected_exceptions << '\n'
                   << GEM_LOGGING;
    }
    return n_failures == 0 ? 0 : 1;
}
