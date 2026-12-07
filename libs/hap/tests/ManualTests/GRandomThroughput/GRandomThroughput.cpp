/**
 * @file GRandomThroughput.cpp
 *
 * A benchmark of one random source (--source): it fills a vector with uniform values through a proxy
 * and sorts it, --cycles times, and prints the numbers per second. The sort dominates, so the
 * figure hardly tells the sources apart. It checks nothing; registered as a test once per source
 * with a few cycles, it is a smoke run of each source's draw path.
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
#include <algorithm>
#include <chrono>
#include <iostream>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

// Geneva header files go here
#include "common/GCommandLineParser.hpp"
#include "common/GFatalReport.hpp"
#include "common/GParserBuilder.hpp"
#include "hap/GRandomDistributionsT.hpp"
#include "hap/GRandomT.hpp"

/******************************************************************************/
/**
 * @brief Times one source: fill+sort a payload n_cycles times and report numbers/s.
 *
 * Templated on the random source so the same loop measures QUEUE, LOCAL, STAGED
 * and QUARANTINE identically (the proxy is the only thing that differs).
 *
 * @tparam S The random source the proxy draws from
 * @return The achieved throughput in double random numbers per second
 */
template <Gem::Hap::RandomSource S>
double runMeasurement(std::uint32_t package_size, std::uint32_t n_cycles, double lo, double hi) {
    Gem::Hap::GRandomT<S> gr;
    std::vector<double> payload(package_size);
    // Drawing with the proxy of the dependent type changes the distribution; the check does not see
    // that call as a change
    // NOLINTNEXTLINE(misc-const-correctness)
    std::uniform_real_distribution<double> uniform_real(lo, hi);

    std::chrono::steady_clock::time_point const start_time = std::chrono::steady_clock::now();
    for(std::uint32_t c = 0; c < n_cycles; c++) {
        for(auto &p : payload) {
            p = uniform_real(gr);
        }
        std::ranges::sort(payload);
    }
    std::chrono::steady_clock::time_point const end_time = std::chrono::steady_clock::now();
    std::chrono::duration<double> const duration = end_time - start_time;

    return static_cast<double>(n_cycles * package_size) / duration.count();
}

// NOLINTNEXTLINE(readability-function-size) -- main() of a manual test: CLI parsing, then a switch selecting which RandomSource to benchmark via runMeasurement()
int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    std::uint16_t n_producer_threads = 4;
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
        "package_size,p",
        package_size // the variable to be filled
        ,
        package_size // the default
        ,
        "The amount of random numbers to be read in one go"
    );

    gpb.registerCLParameter<std::uint32_t>(
        "cycles,c",
        n_cycles // the variable to be filled
        ,
        n_cycles // the default
        ,
        "The number of times that a vector should be filled with random numbers"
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

    //----------------------------------------------------------------

    // Configure the random number factory
    Gem::Hap::randomFactory()->setNRandomNumberThreads(n_producer_threads);

    // Run the measurement loop for the requested source (the proxy is the only
    // thing that differs between sources; see runMeasurement()).
    double throughput = 0.;
    if(source == "queue") {
        throughput = runMeasurement<Gem::Hap::RandomSource::QUEUE>(
            package_size,
            n_cycles,
            lower_boundary,
            upper_boundary
        );
    }
    else if(source == "local") {
        throughput = runMeasurement<Gem::Hap::RandomSource::LOCAL>(
            package_size,
            n_cycles,
            lower_boundary,
            upper_boundary
        );
    }
    else if(source == "staged") {
        throughput = runMeasurement<Gem::Hap::RandomSource::STAGED>(
            package_size,
            n_cycles,
            lower_boundary,
            upper_boundary
        );
    }
    else if(source == "quarantine") {
        throughput = runMeasurement<Gem::Hap::RandomSource::QUARANTINE>(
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
    std::cout << "[" << source << "] achieved a throughput of " << throughput
              << " double random numbers/s (equivalent to " << megabytes << " MB/s)" << '\n';
}
