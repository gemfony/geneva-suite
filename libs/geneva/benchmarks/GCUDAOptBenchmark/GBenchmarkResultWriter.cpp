/**
 * @file GBenchmarkResultWriter.cpp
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

#include "GBenchmarkResultWriter.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <format>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace Gem::Geneva::Benchmarks {

/******************************************************************************/

std::string GBenchmarkResultWriter::datestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_r(&t, &tm);
    std::ostringstream oss;
    oss << std::put_time(&tm, "%Y%m%d_%H%M%S");
    return oss.str();
}

std::string GBenchmarkResultWriter::sanitize(const std::string &s) {
    std::string out = s;
    std::ranges::replace_if(
        out,

        [](char c) { return c == '/' || c == '\\' || c == ' '; },
        '_'
    );
    return out;
}

/******************************************************************************/

void GBenchmarkResultWriter::writeRawCSV(
    const GAlgorithmBenchmarkResult &result,
    const std::string &output_dir
) {
    const std::string filename = output_dir + "/raw_" + sanitize(result.algorithm_tag) + "_" +
                                 sanitize(result.function_name) + "_" + datestamp() + ".csv";

    std::ofstream ofs(filename);
    if(!ofs) {
        throw std::runtime_error("GBenchmarkResultWriter: cannot open '" + filename + "'");
    }

    ofs << "run_index,algorithm_tag,function,nDims,final_fitness,"
           "iterations,wall_time_s,termination_reason,target_reached\n";

    for(const auto &r : result.raw_runs) {
        ofs << std::format(
            "{},{},{},{},{:.12e},{},{:.6f},{},{}\n",
            r.run_index,
            r.algorithm_tag,
            r.function_name,
            r.n_dimensions,
            r.final_fitness,
            r.iterations_consumed,
            r.wall_time_seconds,
            Gem::Common::enumName(r.termination_reason),
            r.target_reached ? "1" : "0"
        );
    }

    std::cout << "Wrote raw CSV: " << filename << '\n';
}

/******************************************************************************/

void GBenchmarkResultWriter::writeSummaryCSV(
    const std::vector<GAlgorithmBenchmarkResult> &results,
    const std::string &output_dir
) {
    const std::string filename = output_dir + "/summary_" + datestamp() + ".csv";

    std::ofstream ofs(filename);
    if(!ofs) {
        throw std::runtime_error("GBenchmarkResultWriter: cannot open '" + filename + "'");
    }

    ofs << "algorithm_tag,function,nDims,nRuns,"
           "mean_fitness,sigma_fitness,"
           "mean_iterations,sigma_iterations,"
           "mean_wall_time_s,sigma_wall_time_s,"
           "success_rate\n";

    for(const auto &r : results) {
        ofs << std::format(
            "{},{},{},{},{:.12e},{:.12e},{:.3f},{:.3f},{:.6f},{:.6f},{:.4f}\n",
            r.algorithm_tag,
            r.function_name,
            r.n_dimensions,
            r.n_runs,
            r.mean_final_fitness,
            r.sigma_final_fitness,
            r.mean_iterations,
            r.sigma_iterations,
            r.mean_wall_time,
            r.sigma_wall_time,
            r.success_rate
        );
    }

    std::cout << "Wrote summary CSV: " << filename << '\n';
}

/******************************************************************************/

void GBenchmarkResultWriter::printSummary(const std::vector<GAlgorithmBenchmarkResult> &results) {
    std::cout << "\n========== Benchmark Summary ==========\n"
              << std::left << std::setw(20) << "Tag" << std::setw(14) << "Function" << std::setw(7)
              << "Dims" << std::setw(7) << "Runs" << std::setw(18) << "Fitness (mean±σ)"
              << std::setw(18) << "Iter (mean±σ)" << std::setw(18) << "Time s (mean±σ)"
              << "Success%" << '\n'
              << std::string(110, '-') << '\n';

    for(const auto &r : results) {
        // Build the "mean±σ" cells with std::format (no cross-line iomanip state); the outer column
        // padding stays on std::setw, which counts bytes -- matching the previous layout even though
        // these cells contain the multi-byte '±'.
        const std::string fitness =
            std::format("{:.3e}±{:.3e}", r.mean_final_fitness, r.sigma_final_fitness);
        const std::string iter =
            std::format("{:.1f}±{:.1f}", r.mean_iterations, r.sigma_iterations);
        const std::string wall = std::format("{:.2f}±{:.2f}", r.mean_wall_time, r.sigma_wall_time);

        std::cout << std::left << std::setw(20) << r.algorithm_tag << std::setw(14)
                  << r.function_name << std::setw(7) << r.n_dimensions << std::setw(7) << r.n_runs
                  << std::setw(18) << fitness << std::setw(18) << iter << std::setw(18) << wall
                  << std::format("{:.1f}", r.success_rate * 100.0) << "%" << '\n';
    }
    std::cout << std::string(110, '=') << '\n';
}

/******************************************************************************/

} /* namespace Gem::Geneva::Benchmarks */
