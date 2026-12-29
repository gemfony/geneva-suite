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

/**
 * @file
 * Throughput comparison of the two GMPMCQueueT backends -- the std::deque-backed queue
 * (QueueBackend::DEQUE) and the experimental preallocated ring (QueueBackend::PREALLOCATED) -- under
 * three kinds of load:
 *
 *  1. N producers and N consumers move small items (a 64-bit word) through a queue of 1024
 *     places, N from 1 to 16: the queue's own cost, with nothing else to do.
 *  2. One producer and N consumers, and N producers and one consumer, N = 2, 4, 8 and 16, with the
 *     same small items: the shapes in which a library hands work to many workers or collects it
 *     from them. Courtier's queues have these shapes but are unbounded, which only the deque
 *     queue offers; the rows show what a bound of 1024 places would give.
 *  3. Packages of random numbers as hap's random factory moves them: a queue of 64 places holds
 *     packages of 10000 words by std::unique_ptr, 2 or 8 producers fill each package before they
 *     push it, and 1, 8 or 32 consumers read every word of a package after they pop it.
 *
 * Every row reports the aggregate throughput (Mitems/s; for the packages kpackages/s) of each
 * backend side by side, with the ratio. Item conservation is verified in every run, so it doubles
 * as a correctness soak.
 *
 * It is a benchmark, not a unit test: its short form (--quick) is registered with CTest, and the
 * measurement is made by hand:
 *
 *   ./GMPMCQueueBackendBenchmark             # all three loads
 *   ./GMPMCQueueBackendBenchmark --quick     # the same rows with less work per row
 *   ./GMPMCQueueBackendBenchmark --items 20000000   # set the fixed total of small items
 *   ./GMPMCQueueBackendBenchmark --max 8     # cap the thread sweep of the first load at N=8
 */

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <print>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "common/GCommonHelperFunctionsT.hpp" // from_string()
#include "common/concurrency/GMPMCQueueT.hpp"

using Gem::Common::Concurrency::GMPMCQueueT;
using Gem::Common::Concurrency::QueueBackend;
using clk = std::chrono::steady_clock;

namespace {

// Bounded capacity of the small-item loads, used for BOTH backends, so the comparison is
// apples-to-apples (the preallocated ring is bounded by construction; the deque queue is given the
// same bound).
constexpr std::size_t CAP = 1024;

// The places and the package size of hap's random factory (DEFAULT_FACTORY_BUFFER_SIZE and
// DEFAULT_ARRAY_SIZE in hap/GHapEnums.hpp)
constexpr std::size_t PACKAGE_CAP = 64;
constexpr std::size_t PACKAGE_WORDS = 10000;

using Package = std::array<std::uint64_t, PACKAGE_WORDS>;

struct RunResult {
    double seconds = 0.0;
    long long consumed = 0;
    long long checksum = 0;
    long long expected = 0;
    bool conserved = false;
    bool measured = true; ///< false for a backend this build does not run (see preallocWords())
};

/**
 * @brief The items of one producer: its share of the total, as evenly as possible
 * @param total The total @param producers The producers @param p The producer @return Its count
 */
long long shareOf(long long total, int producers, int p) {
    return total / producers + (p < total % producers ? 1 : 0);
}

/**
 * @brief One run: @p producers producers and @p consumers consumers move @p total_items items
 * through a queue of CAPACITY places. A producer makes an item from its number with @p make, a
 * consumer turns a popped item back into a number with @p use; the numbers 0 .. count-1 of every
 * producer must arrive, each once.
 */
template <
    QueueBackend BACKEND,
    std::size_t CAPACITY,
    typename item_type,
    typename make_type,
    typename use_type>
// NOLINTNEXTLINE(readability-function-size) -- one coherent thread-orchestration-and-measurement kernel for a single MPMC run; producer/consumer lambdas share atomics and the queue by reference, so splitting would only add parameter-heavy helpers around the same shared mutable state
RunResult run(int producers, int consumers, long long total_items, make_type make, use_type use) {
    GMPMCQueueT<item_type, CAPACITY, BACKEND> q;

    std::atomic<long long> consumed{0};
    std::atomic<long long> checksum{0};

    std::vector<std::thread> cons;
    cons.reserve(static_cast<std::size_t>(consumers));
    for(int c = 0; c < consumers; ++c) {
        cons.emplace_back([&] {
            long long local_n = 0;
            long long local_sum = 0;
            while(auto item = q.pop()) {
                local_sum += static_cast<long long>(use(*item));
                ++local_n;
            }
            consumed.fetch_add(local_n);
            checksum.fetch_add(local_sum);
        });
    }

    const auto t0 = clk::now();
    std::vector<std::thread> prod;
    prod.reserve(static_cast<std::size_t>(producers));
    long long expected_sum = 0;
    for(int p = 0; p < producers; ++p) {
        const long long count = shareOf(total_items, producers, p);
        expected_sum += count * (count - 1) / 2; // each producer pushes 0..count-1
        prod.emplace_back([&q, &make, count] {
            for(long long i = 0; i < count; ++i) {
                (void)q.push(make(static_cast<std::uint64_t>(i)));
            }
        });
    }
    for(auto &t : prod) {
        t.join();
    }
    q.close();
    for(auto &t : cons) {
        t.join();
    }
    const auto t1 = clk::now();

    RunResult r;
    r.seconds = std::chrono::duration<double>(t1 - t0).count();
    r.consumed = consumed.load();
    r.checksum = checksum.load();
    r.expected = expected_sum;
    r.conserved = (r.consumed == total_items) && (r.checksum == r.expected);
    return r;
}

/** @brief One run with small items: a 64-bit word that is its own number */
template <QueueBackend BACKEND>
RunResult runWords(int producers, int consumers, long long total_items) {
    return run<BACKEND, CAP, std::uint64_t>(
        producers,
        consumers,
        total_items,
        [](std::uint64_t i) { return i; },
        [](std::uint64_t item) { return item; }
    );
}

/**
 * @brief One run with packages of random numbers: the producer fills every word of a package
 * (xorshift, seeded with the package's number, which it also writes into the first word) and the
 * consumer reads every word of it
 */
template <QueueBackend BACKEND>
RunResult runPackages(int producers, int consumers, long long total_packages) {
    return run<BACKEND, PACKAGE_CAP, std::unique_ptr<Package>>(
        producers,
        consumers,
        total_packages,
        [](std::uint64_t i) {
            auto package = std::make_unique<Package>();
            std::uint64_t x = i + 0x9E3779B97F4A7C15ULL;
            for(auto &word : *package) {
                x ^= x << 13;
                x ^= x >> 7;
                x ^= x << 17;
                word = x;
            }
            (*package)[0] = i;
            return package;
        },
        [](std::unique_ptr<Package> const &package) {
            std::uint64_t mixed = 0;
            for(std::size_t w = 1; w < PACKAGE_WORDS; ++w) {
                mixed ^= (*package)[w];
            }
            // The number in the first word, unchanged unless the words were never read
            return (*package)[0] + (mixed == 0 ? 1 : 0);
        }
    );
}

double perSecond(const RunResult &r, double unit) {
    return (r.seconds > 0.0) ? (static_cast<double>(r.consumed) / r.seconds / unit) : 0.0;
}

/**
 * @brief One run of the preallocated backend with small items, as runWords(). Where the standard
 * library's semaphore can lose a wake-up (GEM_PREALLOCATED_QUEUE_LOSES_WAKEUPS, GCC PR
 * libstdc++/104928) a run of it can hang, so it is not made there and the row says "n/a".
 * @param producers The producers @param consumers The consumers @param total_items The items
 * @return The result, or one with measured == false
 */
RunResult preallocWords(
    [[maybe_unused]] int producers,
    [[maybe_unused]] int consumers,
    [[maybe_unused]] long long total_items
) {
#ifdef GEM_PREALLOCATED_QUEUE_LOSES_WAKEUPS
    RunResult none;
    none.measured = false;
    return none;
#else
    return runWords<QueueBackend::PREALLOCATED>(producers, consumers, total_items);
#endif
}

/**
 * @brief One run of the preallocated backend with packages, as runPackages(); not made where
 * preallocWords() makes none
 * @param producers The producers @param consumers The consumers @param total_packages The packages
 * @return The result, or one with measured == false
 */
RunResult preallocPackages(
    [[maybe_unused]] int producers,
    [[maybe_unused]] int consumers,
    [[maybe_unused]] long long total_packages
) {
#ifdef GEM_PREALLOCATED_QUEUE_LOSES_WAKEUPS
    RunResult none;
    none.measured = false;
    return none;
#else
    return runPackages<QueueBackend::PREALLOCATED>(producers, consumers, total_packages);
#endif
}

/** @brief Prints one row: the throughput of both backends and their ratio */
void printRow(std::string const &label, RunResult const &d, RunResult const &p, double unit) {
    const double dm = perSecond(d, unit);
    if(not p.measured) {
        std::println(
            "{:<10} | {:14.2f} | {:>14} | {:>8} | {}",
            label,
            dm,
            "n/a",
            "n/a",
            d.conserved ? "OK" : "*** FAIL ***"
        );
        return;
    }
    const double pm = perSecond(p, unit);
    std::println(
        "{:<10} | {:14.2f} | {:14.2f} | {:8.2f} | {}",
        label,
        dm,
        pm,
        (dm > 0.0) ? (pm / dm) : 0.0,
        (d.conserved && p.conserved) ? "OK" : "*** FAIL ***"
    );
}

/** @brief Prints the header of a table @param title What it measures @param unit The unit */
void printHeader(std::string const &title, std::string const &unit) {
    std::println("\n{}", title);
    std::println(
        "{:<10} | {:>14} | {:>14} | {:>8} | {}",
        "P x C",
        "Deque " + unit,
        "Prealloc " + unit,
        "P/D",
        "conserve"
    );
    std::println("-----------+----------------+----------------+----------+---------");
}

} // namespace

int main(int argc, char *const *argv) {
    // Unbuffered output only shows each line sooner; if it cannot be set, the default buffering stays
    std::ignore = std::setvbuf(stdout, nullptr, _IONBF, 0);

    bool quick = false;
    long long total_items = 0;
    int max_n = 16;
    for(int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if(a == "--quick") {
            quick = true;
        }
        else if(a == "--items" && i + 1 < argc) {
            total_items = Gem::Common::from_string<long long>(argv[++i]);
        }
        else if(a == "--max" && i + 1 < argc) {
            max_n = Gem::Common::from_string<int>(argv[++i]);
        }
    }
    max_n = std::max(max_n, 1);
    max_n = std::min(max_n, 64);

    // Fixed total work per configuration, so the wall-clock stays bounded as N grows.
    const long long default_items = quick ? 200'000 : 8'000'000;
    const long long items = (total_items > 0) ? total_items : default_items;
    const long long packages = quick ? 2'000 : 100'000;

    std::println(
        "GMPMCQueueT backend throughput (small items: capacity {}, {} items per row; packages: "
        "capacity {}, {} packages of {} words per row){}",
        CAP,
        items,
        PACKAGE_CAP,
        packages,
        PACKAGE_WORDS,
        quick ? " (quick)" : ""
    );

#ifdef GEM_PREALLOCATED_QUEUE_LOSES_WAKEUPS
    std::println(
        "The preallocated backend is not measured: with this standard library a thread blocked in "
        "it "
        "can hang (GCC PR libstdc++/104928, fixed in GCC 16)."
    );
#endif

    printHeader("1. N producers and N consumers, small items", "Mit/s");
    for(int n = 1; n <= max_n; ++n) {
        printRow(
            std::format("{} x {}", n, n),
            runWords<QueueBackend::DEQUE>(n, n, items),
            preallocWords(n, n, items),
            1e6
        );
    }

    printHeader(
        "2. One producer and N consumers, N producers and one consumer, small items",
        "Mit/s"
    );
    for(int const n : {2, 4, 8, 16}) {
        printRow(
            std::format("1 x {}", n),
            runWords<QueueBackend::DEQUE>(1, n, items),
            preallocWords(1, n, items),
            1e6
        );
        printRow(
            std::format("{} x 1", n),
            runWords<QueueBackend::DEQUE>(n, 1, items),
            preallocWords(n, 1, items),
            1e6
        );
    }

    printHeader("3. Packages of random numbers, as hap's random factory moves them", "kp/s");
    for(int const p : {2, 8}) {
        for(int const c : {1, 8, 32}) {
            printRow(
                std::format("{} x {}", p, c),
                runPackages<QueueBackend::DEQUE>(p, c, packages),
                preallocPackages(p, c, packages),
                1e3
            );
        }
    }

    std::println(
        "\nP/D > 1.0 means the preallocated ring was faster than the deque queue in that row."
    );
    return 0;
}
