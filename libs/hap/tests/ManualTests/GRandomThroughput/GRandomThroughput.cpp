/**
 * @file GRandomThroughput.cpp
 *
 * A benchmark of one random source (--source): --threads threads, each with a proxy of its own,
 * draw --cycles times --package_size uniform values and drop them into a sink, and the program prints
 * the numbers per second of all threads together. Nothing but the draw is timed, so the figure tells
 * the sources apart, also under contention when several threads draw at once. It checks nothing;
 * registered as a test once per source with a few cycles, it is a smoke run of each source's draw
 * path.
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

// Standard header files go here
#include <barrier>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

// Geneva header files go here
#include "common/GCommandLineParser.hpp"
#include "common/GFatalReport.hpp"
#include "common/GParserBuilder.hpp"
#include "hap/GRandomT.hpp"

/******************************************************************************/
/**
 * @brief Times one source: n_threads threads draw n_cycles * package_size values each.
 *
 * Each thread builds its proxy before the clock starts (the first proxy starts the factory's
 * producers), then all threads start drawing together; the clock stops when the last one is done.
 * The values go into a sink, so that the draw is all that is measured.
 *
 * @tparam S The random source the proxies draw from
 * @param n_threads The number of threads that draw at the same time, each with its own proxy
 * @param package_size The number of values one cycle draws
 * @param n_cycles The number of cycles of each thread
 * @param lo The lower boundary of the values
 * @param hi The upper boundary of the values
 * @return The achieved throughput of all threads together, in double random numbers per second
 */
template <Gem::Hap::RandomSource S>
double runMeasurement(
    std::uint32_t n_threads,
    std::uint32_t package_size,
    std::uint32_t n_cycles,
    double lo,
    double hi
) {
    std::barrier start(static_cast<std::ptrdiff_t>(n_threads) + 1);
    std::vector<std::thread> threads;
    threads.reserve(n_threads);
    for(std::uint32_t t = 0; t < n_threads; ++t) {
        threads.emplace_back([&start, package_size, n_cycles, lo, hi] {
            Gem::Hap::GRandomT<S> gr;
            // Drawing with the proxy of the dependent type changes the distribution; the check
            // does not see that call as a change
            // NOLINTNEXTLINE(misc-const-correctness)
            std::uniform_real_distribution<double> uniform_real(lo, hi);
            volatile double sink = 0.;
            start.arrive_and_wait();
            for(std::uint32_t c = 0; c < n_cycles; c++) {
                for(std::uint32_t i = 0; i < package_size; i++) {
                    sink = sink + uniform_real(gr);
                }
            }
        });
    }

    start.arrive_and_wait();
    std::chrono::steady_clock::time_point const start_time = std::chrono::steady_clock::now();
    for(auto &t : threads) {
        t.join();
    }
    std::chrono::steady_clock::time_point const end_time = std::chrono::steady_clock::now();
    std::chrono::duration<double> const duration = end_time - start_time;

    return static_cast<double>(n_threads) * static_cast<double>(n_cycles) *
           static_cast<double>(package_size) / duration.count();
}

// NOLINTNEXTLINE(readability-function-size) -- main() of a manual test: CLI parsing, then a switch selecting which RandomSource to benchmark via runMeasurement()
int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    std::uint16_t n_producer_threads = 4;
    std::uint32_t n_threads = 1;
    std::uint32_t package_size = 10000;
    std::uint32_t n_cycles = 1000;
    double lower_boundary = 0.;
    double upper_boundary = 1.;
    std::string source = "queue";

    //----------------------------------------------------------------
    // Create the parser builder
    Gem::Common::GParserBuilder gpb;

    // Specify command line options
    gpb.registerCLParameter<std::uint16_t>(
        "n_random_number_threads,n",
        n_producer_threads // the variable to be filled
        ,
        n_producer_threads // the default
        ,
        "The number of threads for the production of random numbers"
    );

    gpb.registerCLParameter<std::uint32_t>(
        "threads,t",
        n_threads // the variable to be filled
        ,
        n_threads // the default
        ,
        "The number of threads that draw at the same time, each with a proxy of its own"
    );

    gpb.registerCLParameter<std::uint32_t>(
        "package_size,p",
        package_size // the variable to be filled
        ,
        package_size // the default
        ,
        "The number of random numbers one cycle draws"
    );

    gpb.registerCLParameter<std::uint32_t>(
        "cycles,c",
        n_cycles // the variable to be filled
        ,
        n_cycles // the default
        ,
        "The number of times each thread draws package_size random numbers"
    );

    gpb.registerCLParameter<double>(
        "lower_boundary,l",
        lower_boundary // the variable to be filled
        ,
        lower_boundary // the default
        ,
        "The lower boundary for the production of random numbers"
    );

    gpb.registerCLParameter<double>(
        "upper_boundary,u",
        upper_boundary // the variable to be filled
        ,
        upper_boundary // the default
        ,
        "The upper boundary for the production of random numbers"
    );

    gpb.registerCLParameter<std::string>(
        "source,s",
        source // the variable to be filled
        ,
        source // the default
        ,
        "The random source to benchmark: 'queue', 'local', 'staged' or 'quarantine'"
    );

    // Parse the command line and leave if the help flag was given
    if(Gem::Common::GCL_HELP_REQUESTED == gpb.parseCommandLine(argc, argv, true /*verbose*/)) {
        return 0;
    }
    if(n_threads == 0) {
        std::cerr << "Error: --threads must be at least 1" << '\n';
        return 1;
    }

    //----------------------------------------------------------------

    // Configure the random number factory
    Gem::Hap::randomFactory()->setNRandomNumberThreads(n_producer_threads);

    // Run the measurement loop for the requested source (the proxy is the only
    // thing that differs between sources; see runMeasurement()).
    double throughput = 0.;
    if(source == "queue") {
        throughput = runMeasurement<Gem::Hap::RandomSource::QUEUE>(
            n_threads,
            package_size,
            n_cycles,
            lower_boundary,
            upper_boundary
        );
    }
    else if(source == "local") {
        throughput = runMeasurement<Gem::Hap::RandomSource::LOCAL>(
            n_threads,
            package_size,
            n_cycles,
            lower_boundary,
            upper_boundary
        );
    }
    else if(source == "staged") {
        throughput = runMeasurement<Gem::Hap::RandomSource::STAGED>(
            n_threads,
            package_size,
            n_cycles,
            lower_boundary,
            upper_boundary
        );
    }
    else if(source == "quarantine") {
        throughput = runMeasurement<Gem::Hap::RandomSource::QUARANTINE>(
            n_threads,
            package_size,
            n_cycles,
            lower_boundary,
            upper_boundary
        );
    }
    else {
        std::cerr << "Error: unknown source '" << source
                  << "' (expected 'queue', 'local', 'staged' or 'quarantine')" << '\n';
        return 1;
    }

    // Let the audience know
    double const megabytes = 8. * throughput / (1024 * 1024);
    std::cout << "[" << source << ", " << n_threads << " threads] achieved a throughput of "
              << throughput << " double random numbers/s (equivalent to " << megabytes << " MB/s)"
              << '\n';
}
