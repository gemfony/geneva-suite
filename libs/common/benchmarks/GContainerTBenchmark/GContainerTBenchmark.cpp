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
 * @file GContainerTBenchmark.cpp
 *
 * @brief Micro-benchmark comparing GContainerT (GValueContainerT / GPtrContainerT)
 *        against raw std::vector and std::deque for push_back, random access,
 *        sort, erase, and clone-based operations.
 *
 * Usage:
 *   GContainerTBenchmark [--mode pod|ptr|fuzz|all]
 *                        [--container vector|deque|all]
 *                        [--size <n>]
 *                        [--duration <secs>]
 *                        [--seed <n>]
 *                        [--quick]
 *
 * The mode pod benchmarks the containers whose elements are held by value (GValueContainerT).
 */

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <iomanip>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "common/GCommonHelperFunctionsT.hpp" // from_string()
#include "common/GContainerT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"

/******************************************************************************/
// Anonymous-namespace helpers

namespace {

/******************************************************************************/
// Minimal cloneable type for SharedPtrStorage benchmarks

struct BenchObj : Gem::Common::gemfony_common_interface_indicator {
    double data = 0.0;

    BenchObj() = default;
    explicit BenchObj(double v)
      : data(v) {
    }
    virtual ~BenchObj() = default;

    template <typename target_type = BenchObj>
    [[nodiscard]] std::shared_ptr<target_type> clone() const {
        return std::make_shared<target_type>(*this);
    }

    void load(const std::shared_ptr<BenchObj> &cp) {
        data = cp->data;
    }

    bool operator==(const BenchObj &o) const {
        return data == o.data;
    }

    // Required by Gem::Common::compare_base when SharedPtrStorage is used
    void compare(const BenchObj &cp, Gem::Common::Expectation e, double limit) const {
        using namespace Gem::Common;
        if(e == Expectation::EQUALITY || e == Expectation::FP_SIMILARITY) {
            double const diff = (data > cp.data) ? (data - cp.data) : (cp.data - data);
            if(diff > limit) {
                throw g_expectation_violation("BenchObj::compare: values differ");
            }
        }
        else if(e == Expectation::INEQUALITY) {
            double const diff = (data > cp.data) ? (data - cp.data) : (cp.data - data);
            if(diff <= limit) {
                throw g_expectation_violation("BenchObj::compare: values are equal");
            }
        }
    }
};

/******************************************************************************/
// Concrete GContainerT subclasses

class ValueVecBench : public Gem::Common::GValueContainerT<double> {
public:
    ValueVecBench() = default;
    ~ValueVecBench() override = default;
};

class ValueDeqBench
  : public Gem::Common::GContainerT<double, Gem::Common::ValueStorage<double, std::deque<double>>> {
public:
    ValueDeqBench() = default;
    ~ValueDeqBench() override = default;
};

class PtrVecBench : public Gem::Common::GPtrContainerT<BenchObj> {
public:
    PtrVecBench() = default;
    ~PtrVecBench() override = default;
};

/******************************************************************************/
// Timing helpers

using Clock = std::chrono::high_resolution_clock;
using Ns = std::chrono::nanoseconds;

struct BenchResult {
    std::string mode;
    std::string container_label;
    std::string backend_label;
    double ops_per_sec = 0.0;
    double ns_per_op = 0.0;
};

/******************************************************************************/
// Table printer

void printHeader() {
    std::cout << std::left << std::setw(6) << "Mode" << " | " << std::setw(16) << "Container"
              << " | " << std::setw(12) << "Backend" << " | " << std::right << std::setw(12)
              << "Ops/s" << " | " << std::setw(9) << "ns/Op" << '\n';
    std::cout << std::string(70, '-') << '\n';
}

void printRow(const BenchResult &r) {
    std::cout << std::left << std::setw(6) << r.mode << " | " << std::setw(16) << r.container_label
              << " | " << std::setw(12) << r.backend_label << " | " << std::right << std::setw(12)
              << static_cast<long long>(r.ops_per_sec) << " | " << std::setw(9)
              << static_cast<long long>(r.ns_per_op) << '\n';
}

/******************************************************************************/
// By-value benchmark — vector backend

BenchResult benchValueVector(std::size_t n) {
    // Warm up
    ValueVecBench warm;
    warm.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        warm.push_back(static_cast<double>(i));
    }

    auto const t0 = Clock::now();
    std::size_t iterations = 0;

    ValueVecBench c;
    c.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        c.push_back(static_cast<double>(i));
    }
    iterations += n;

    // Random access sum
    volatile double sum = 0.0;
    for(std::size_t i = 0; i < n; ++i) {
        sum += c[i];
    }
    iterations += n;

    // Erase half, push again
    if(!c.empty()) {
        c.erase(c.begin() + static_cast<std::ptrdiff_t>(n / 2), c.end());
    }
    iterations += n / 2;
    for(std::size_t i = 0; i < n / 2; ++i) {
        c.push_back(static_cast<double>(i));
    }
    iterations += n / 2;

    auto const t1 = Clock::now();
    double const total_ns = static_cast<double>(std::chrono::duration_cast<Ns>(t1 - t0).count());
    double const ns_per_op = total_ns / static_cast<double>(iterations);

    BenchResult r;
    r.mode = "pod";
    r.container_label = "GContainerT";
    r.backend_label = "std::vector";
    r.ns_per_op = ns_per_op;
    r.ops_per_sec = (ns_per_op > 0.0) ? (1.0e9 / ns_per_op) : 0.0;
    return r;
}

/******************************************************************************/
// By-value benchmark — raw std::vector (baseline)

BenchResult benchValueVectorBaseline(std::size_t n) {
    auto const t0 = Clock::now();
    std::size_t iterations = 0;

    std::vector<double> c;
    c.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        c.push_back(static_cast<double>(i));
    }
    iterations += n;

    volatile double sum = 0.0;
    for(std::size_t i = 0; i < n; ++i) {
        sum += c[i];
    }
    iterations += n;

    if(!c.empty()) {
        c.erase(c.begin() + static_cast<std::ptrdiff_t>(n / 2), c.end());
    }
    iterations += n / 2;
    for(std::size_t i = 0; i < n / 2; ++i) {
        c.push_back(static_cast<double>(i));
    }
    iterations += n / 2;

    auto const t1 = Clock::now();
    double const total_ns = static_cast<double>(std::chrono::duration_cast<Ns>(t1 - t0).count());
    double const ns_per_op = total_ns / static_cast<double>(iterations);

    BenchResult r;
    r.mode = "pod";
    r.container_label = "std::vector";
    r.backend_label = "std::vector";
    r.ns_per_op = ns_per_op;
    r.ops_per_sec = (ns_per_op > 0.0) ? (1.0e9 / ns_per_op) : 0.0;
    return r;
}

/******************************************************************************/
// By-value benchmark — deque backend

BenchResult benchValueDeque(std::size_t n) {
    auto const t0 = Clock::now();
    std::size_t iterations = 0;

    ValueDeqBench c;
    for(std::size_t i = 0; i < n; ++i) {
        c.push_back(static_cast<double>(i));
    }
    iterations += n;

    // push_front (available for deque)
    for(std::size_t i = 0; i < n / 10; ++i) {
        c.push_front(static_cast<double>(i));
    }
    iterations += n / 10;

    volatile double sum = 0.0;
    // NOLINTNEXTLINE(modernize-loop-convert) -- benchmark deliberately measures operator[] indexed access
    for(std::size_t i = 0; i < c.size(); ++i) {
        sum += c[i];
    }
    iterations += c.size();

    auto const t1 = Clock::now();
    double const total_ns = static_cast<double>(std::chrono::duration_cast<Ns>(t1 - t0).count());
    double const ns_per_op = total_ns / static_cast<double>(iterations);

    BenchResult r;
    r.mode = "pod";
    r.container_label = "GContainerT";
    r.backend_label = "std::deque";
    r.ns_per_op = ns_per_op;
    r.ops_per_sec = (ns_per_op > 0.0) ? (1.0e9 / ns_per_op) : 0.0;
    return r;
}

/******************************************************************************/
// By-value benchmark — raw std::deque (baseline)

BenchResult benchValueDequeBaseline(std::size_t n) {
    auto const t0 = Clock::now();
    std::size_t iterations = 0;

    std::deque<double> c;
    for(std::size_t i = 0; i < n; ++i) {
        c.push_back(static_cast<double>(i));
    }
    iterations += n;

    for(std::size_t i = 0; i < n / 10; ++i) {
        c.push_front(static_cast<double>(i));
    }
    iterations += n / 10;

    volatile double sum = 0.0;
    // NOLINTNEXTLINE(modernize-loop-convert) -- benchmark deliberately measures operator[] indexed access
    for(std::size_t i = 0; i < c.size(); ++i) {
        sum += c[i];
    }
    iterations += c.size();

    auto const t1 = Clock::now();
    double const total_ns = static_cast<double>(std::chrono::duration_cast<Ns>(t1 - t0).count());
    double const ns_per_op = total_ns / static_cast<double>(iterations);

    BenchResult r;
    r.mode = "pod";
    r.container_label = "std::deque";
    r.backend_label = "std::deque";
    r.ns_per_op = ns_per_op;
    r.ops_per_sec = (ns_per_op > 0.0) ? (1.0e9 / ns_per_op) : 0.0;
    return r;
}

/******************************************************************************/
// Smart-pointer benchmark — vector backend

BenchResult benchPtrVector(std::size_t n) {
    auto const t0 = Clock::now();
    std::size_t iterations = 0;

    PtrVecBench c;
    c.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        c.push_back_clone(std::make_shared<BenchObj>(static_cast<double>(i)));
    }
    iterations += n;

    // sum via access
    volatile double sum = 0.0;
    // NOLINTNEXTLINE(modernize-loop-convert) -- benchmark deliberately measures operator[] indexed access
    for(std::size_t i = 0; i < c.size(); ++i) {
        sum += c[i]->data;
    }
    iterations += n;

    // crossOver at midpoint
    PtrVecBench c2;
    c2.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        c2.push_back_clone(std::make_shared<BenchObj>(static_cast<double>(n - i)));
    }
    c.crossOver(c2, n / 2);
    iterations += n;

    auto const t1 = Clock::now();
    double const total_ns = static_cast<double>(std::chrono::duration_cast<Ns>(t1 - t0).count());
    double const ns_per_op = total_ns / static_cast<double>(iterations);

    BenchResult r;
    r.mode = "ptr";
    r.container_label = "GContainerT";
    r.backend_label = "std::vector";
    r.ns_per_op = ns_per_op;
    r.ops_per_sec = (ns_per_op > 0.0) ? (1.0e9 / ns_per_op) : 0.0;
    return r;
}

/******************************************************************************/
// Smart-pointer benchmark — raw std::vector baseline

BenchResult benchPtrVectorBaseline(std::size_t n) {
    auto const t0 = Clock::now();
    std::size_t iterations = 0;

    std::vector<std::shared_ptr<BenchObj>> c;
    c.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        auto const src = std::make_shared<BenchObj>(static_cast<double>(i));
        c.push_back(std::make_shared<BenchObj>(*src)); // explicit clone
    }
    iterations += n;

    volatile double sum = 0.0;
    // NOLINTNEXTLINE(modernize-loop-convert) -- benchmark deliberately measures operator[] indexed access
    for(std::size_t i = 0; i < c.size(); ++i) {
        sum += c[i]->data;
    }
    iterations += n;

    // simulate crossover
    std::vector<std::shared_ptr<BenchObj>> c2;
    c2.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        c2.push_back(std::make_shared<BenchObj>(static_cast<double>(n - i)));
    }
    std::size_t const mid = n / 2;
    for(std::size_t i = mid; i < n; ++i) {
        std::swap(c[i], c2[i]);
    }
    iterations += n;

    auto const t1 = Clock::now();
    double const total_ns = static_cast<double>(std::chrono::duration_cast<Ns>(t1 - t0).count());
    double const ns_per_op = total_ns / static_cast<double>(iterations);

    BenchResult r;
    r.mode = "ptr";
    r.container_label = "std::vector";
    r.backend_label = "std::vector";
    r.ns_per_op = ns_per_op;
    r.ops_per_sec = (ns_per_op > 0.0) ? (1.0e9 / ns_per_op) : 0.0;
    return r;
}

/******************************************************************************/
// Fuzz / stress-test mode

// NOLINTNEXTLINE(readability-function-size) -- one switch-driven random-operation dispatcher (push/pop/access/erase on both containers) driving the fuzz loop; splitting would scatter the tightly-coupled op-selection logic
void runFuzz(std::size_t n, int duration_secs, std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<int> op_dist(0, 5);
    std::uniform_real_distribution<double> val_dist(0.0, 1.0);

    ValueVecBench by_value;
    by_value.reserve(n);
    PtrVecBench ptr;
    ptr.reserve(n / 10);

    // Seed with initial data
    for(std::size_t i = 0; i < n; ++i) {
        by_value.push_back(val_dist(rng));
    }
    for(std::size_t i = 0; i < n / 100; ++i) {
        ptr.push_back_clone(std::make_shared<BenchObj>(val_dist(rng)));
    }

    auto const deadline = Clock::now() + std::chrono::seconds(duration_secs);
    std::size_t op_count = 0;
    double dummy = 0.0; // Prevent optimiser from eliding accesses

    while(Clock::now() < deadline) {
        int const op = op_dist(rng);
        switch(op) {
        case 0: // push_back
            by_value.push_back(val_dist(rng));
            ++op_count;
            break;
        case 1: // pop_back
            if(!by_value.empty()) {
                by_value.pop_back();
            }
            ++op_count;
            break;
        case 2: // random access
            if(!by_value.empty()) {
                std::uniform_int_distribution<std::size_t> idx_dist(0, by_value.size() - 1);
                dummy += by_value[idx_dist(rng)];
            }
            ++op_count;
            break;
        case 3: // erase middle
            if(by_value.size() > 2) {
                auto const mid =
                    by_value.begin() + static_cast<std::ptrdiff_t>(by_value.size() / 2);
                by_value.erase(mid);
            }
            ++op_count;
            break;
        case 4: // ptr push_back_clone
            ptr.push_back_clone(std::make_shared<BenchObj>(val_dist(rng)));
            ++op_count;
            break;
        default: // 5: ptr pop (op_dist draws 0 to 5)
            if(!ptr.empty()) {
                ptr.pop_back();
            }
            ++op_count;
            break;
        }
    }

    (void)dummy;
    std::cout << "Fuzz: completed " << op_count << " random operations over " << duration_secs
              << "s.\n";
}

/******************************************************************************/
// CLI parsing

struct Config {
    std::string mode = "all";
    std::string container = "all";
    std::size_t size = 100000;
    int duration = 60;
    std::uint64_t seed = std::random_device{}();
    bool quick = false;
    bool help = false;
};

Config parseArgs(int argc, char *argv[]) {
    Config cfg;
    for(int i = 1; i < argc; ++i) {
        std::string const arg = argv[i];
        if(arg == "--mode" && i + 1 < argc) {
            cfg.mode = argv[++i];
        }
        else if(arg == "--container" && i + 1 < argc) {
            cfg.container = argv[++i];
        }
        else if(arg == "--size" && i + 1 < argc) {
            cfg.size = Gem::Common::from_string<std::size_t>(argv[++i]);
        }
        else if(arg == "--duration" && i + 1 < argc) {
            cfg.duration = Gem::Common::from_string<int>(argv[++i]);
        }
        else if(arg == "--seed" && i + 1 < argc) {
            cfg.seed = Gem::Common::from_string<std::uint64_t>(argv[++i]);
        }
        else if(arg == "--quick") {
            cfg.quick = true;
        }
        else if(arg == "--help" || arg == "-h") {
            std::cout << "Usage: GContainerTBenchmark [options]\n"
                      << "  --mode pod|ptr|fuzz|all   What to benchmark\n"
                      << "  --container vector|deque|all  Backend container\n"
                      << "  --size <n>                Element count (default 100000)\n"
                      << "  --duration <s>            Fuzz duration in seconds (default 60)\n"
                      << "  --seed <n>                RNG seed for fuzz mode\n"
                      << "  --quick                   Set size=1000, duration=5\n";
            cfg.help = true;
            return cfg;
        }
    }
    if(cfg.quick) {
        cfg.size = 1000;
        cfg.duration = 5;
    }
    return cfg;
}

/******************************************************************************/

} // namespace

/******************************************************************************/
// main

int main(int argc, char *argv[]) {
    Config const cfg = parseArgs(argc, argv);
    if(cfg.help) {
        return 0;
    }

    std::cout << "GContainerT Benchmark\n";
    std::cout << "  mode=" << cfg.mode << "  container=" << cfg.container << "  size=" << cfg.size
              << "  duration=" << cfg.duration << "s"
              << "  seed=" << cfg.seed << "\n\n";

    bool const do_value = (cfg.mode == "pod" || cfg.mode == "all");
    bool const do_ptr = (cfg.mode == "ptr" || cfg.mode == "all");
    bool const do_fuzz = (cfg.mode == "fuzz" || cfg.mode == "all");

    bool const do_vec = (cfg.container == "vector" || cfg.container == "all");
    bool const do_deq = (cfg.container == "deque" || cfg.container == "all");

    if(do_value || do_ptr) {
        printHeader();

        if(do_value && do_vec) {
            printRow(benchValueVector(cfg.size));
            printRow(benchValueVectorBaseline(cfg.size));
        }
        if(do_value && do_deq) {
            printRow(benchValueDeque(cfg.size));
            printRow(benchValueDequeBaseline(cfg.size));
        }
        if(do_ptr && do_vec) {
            printRow(benchPtrVector(cfg.size));
            printRow(benchPtrVectorBaseline(cfg.size));
        }
    }

    if(do_fuzz) {
        std::cout << "\n--- Fuzz mode ---\n";
        runFuzz(cfg.size, cfg.duration, cfg.seed);
    }

    return 0;
}
