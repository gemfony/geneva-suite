/**
 * @file GSpeedupMeasurement.hpp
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

// The speed-up measurement of the benchmarks whose individuals sleep instead of calculating
// (GParallelisationOverhead, GSubClientOverhead): a serial reference, the parallel run times
// through the consumer of the process, and the result table and plot script. The benchmarks
// differ only in the individual they measure, which they hand in as a factory.

#pragma once

// Standard header files go here
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

// Geneva header files go here
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GStopwatch.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "dietrich/plotting/GDataLog.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"

namespace Gem::Geneva::SpeedupMeasurement {

/******************************************************************************/

/**
 * The serial reference fits a line with errors through its measurements; that takes at least
 * three of them.
 */
inline constexpr std::size_t MIN_REFERENCE_POINTS = 3;

/// A line f(x) = a + b*x: a, the error of a, b, the error of b
using Line = std::tuple<double, double, double, double>;

/// Per evaluation time: the evaluation time, its error (0), a run time and its error
using Timings = std::vector<std::tuple<double, double, double, double>>;

/// Builds the individual that is measured, for one evaluation time
using IndividualFactory =
    std::function<std::unique_ptr<Genome::GGenome>(const std::chrono::duration<double> &)>;

/******************************************************************************/
/**
 * A pre-processor that notes the thread each evaluation of an individual runs on. It runs on the
 * evaluating thread at the start of every evaluation; the copies a clone of the individual takes
 * share one record, so it counts the threads of all evaluations of all clones.
 */
class GEvaluatingThreads final : public Gem::Common::GSerializableFunctionObjectT<Genome::GGenome> {
public:
    /// @return The number of different threads that have evaluated so far
    [[nodiscard]] std::size_t count() const {
        const std::scoped_lock lock(record_->mutex);
        return record_->threads.size();
    }

protected:
    bool process_(Genome::GGenome & /*individual*/) override {
        const std::scoped_lock lock(record_->mutex);
        record_->threads.insert(std::this_thread::get_id());
        return true;
    }

private:
    struct Record {
        std::mutex mutex;
        std::set<std::thread::id> threads;
    };

    [[nodiscard]] Gem::Common::GSerializableFunctionObjectT<Genome::GGenome> *
    clone_() const override {
        return new GEvaluatingThreads(*this); // The raw return is the clone_() contract.
    }

    std::shared_ptr<Record> record_ = std::make_shared<Record>();
};

/******************************************************************************/
/** What is measured: the evaluation times, and how often and with which pause */
struct Schedule {
    std::vector<std::chrono::duration<double>> delays; ///< The evaluation times, one after another
    std::uint32_t n_measurements = 1;                  ///< Measurements per evaluation time
    std::chrono::milliseconds inter_measurement_delay{1000}; ///< The wait after an evaluation time
};

/******************************************************************************/
/**
 * Refuses a run that made another number of iterations than the first run of its measurement.
 * Run times are comparable, between the runs of one evaluation time and between evaluation times,
 * only for runs of one fixed number of iterations. A run that a criterion ends by chance (no
 * improvement for a while, a time limit, a quality reached) makes as many iterations as it happens
 * to, and the line through the run times then measures that criterion, not the evaluation time.
 *
 * @param budget The iterations of the first run; empty before it, set by the first call
 * @param iterations The iterations of the run that has just ended
 */
inline void requireFixedBudget(std::optional<std::uint32_t> &budget, std::uint32_t iterations) {
    if(not budget) {
        budget = iterations;
    }
    if(iterations != *budget) {
        throw std::runtime_error(
            "a run of the measurement made " + std::to_string(iterations) +
            " iterations, the first one " + std::to_string(*budget) +
            "; run times are comparable only at a fixed number of iterations. Give the "
            "algorithm a fixed budget (max_iterations) and switch off every criterion that ends "
            "a run by chance (max_stall_iterations 0, no max_duration, max_evaluations or "
            "quality_threshold)."
        );
    }
}

/******************************************************************************/
/**
 * Stores the line of the serial reference in a file for the run that measures the parallel times.
 *
 * @param file_name The file to write
 * @param ab The parameters a, error of a, b, error of b
 */
inline void writeReferenceLine(const std::string &file_name, const Line &ab) {
    std::ofstream out(file_name);
    out << std::setprecision(std::numeric_limits<double>::max_digits10) << std::get<0>(ab) << ' '
        << std::get<1>(ab) << ' ' << std::get<2>(ab) << ' ' << std::get<3>(ab) << '\n';
    if(not out) {
        throw std::runtime_error("could not write " + file_name);
    }
}

/**
 * Reads the line of the serial reference that an earlier run with --reference has stored.
 *
 * @param file_name The file to read
 * @return The parameters a, error of a, b, error of b
 */
inline Line readReferenceLine(const std::string &file_name) {
    const auto line =
        std::filesystem::exists(file_name)
            ? Gem::Common::parseNumbers<double>(Gem::Common::loadTextDataFromFile(file_name))
            : std::nullopt;
    if(not line or line->size() != 4) {
        throw std::runtime_error(
            "no serial reference in \"" + file_name +
            "\". Run the program once with --reference first; it measures the reference on one "
            "local worker and stores it there."
        );
    }
    return {(*line)[0], (*line)[1], (*line)[2], (*line)[3]};
}

/******************************************************************************/
/**
 * Measures the line of the serial reference through the consumer of the process. Before it
 * measures, it refuses a schedule that cannot give a line with errors: fewer measurements than that
 * needs, or fewer than two different evaluation times (measurements at one evaluation time give the
 * line no slope). It refuses a run of another number of iterations than the first one
 * (requireFixedBudget()). At the end it refuses a measurement whose evaluations did not all run on
 * one thread: only evaluations on one worker are sure to have run one after another.
 *
 * @param schedule The evaluation times and measurements
 * @param make_individual Builds the individual for one evaluation time
 * @return The line through the run times over the evaluation time
 */
inline Line measureSerialLine(const Schedule &schedule, const IndividualFactory &make_individual) {
    // A line through two points has no error estimate (the errors come out infinite or
    // undefined), and a reference without errors would make every speed-up error meaningless.
    const std::size_t n_points = schedule.delays.size() * schedule.n_measurements;
    if(n_points < MIN_REFERENCE_POINTS) {
        throw std::runtime_error(
            "the serial reference has " + std::to_string(n_points) +
            " measurements; it needs at least " + std::to_string(MIN_REFERENCE_POINTS) +
            " (delays times n_measurements in the reference configuration) to give its line an "
            "error."
        );
    }
    // Measurements at a single evaluation time give the line no slope.
    if(std::ranges::adjacent_find(schedule.delays, std::ranges::not_equal_to{}) ==
       schedule.delays.end()) {
        throw std::runtime_error(
            "the serial reference measures at one delay only; it needs at least 2 different "
            "delays in the reference configuration to give its line a slope."
        );
    }

    std::cout << "Starting reference measurement" << '\n';

    std::vector<std::tuple<double, double>> reference_times;
    OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm> ea_serial_factory;
    auto ea_alg_master = ea_serial_factory.get<OA::GEvolutionaryAlgorithm>();
    const GEvaluatingThreads evaluating_threads; // its clones write into its record
    std::optional<std::uint32_t> budget;

    std::size_t iter = 0;
    for(const auto &delay : schedule.delays) {
        const auto individual = make_individual(delay);
        individual->registerPreProcessor(evaluating_threads.clone());
        for(std::uint32_t i = 0; i < schedule.n_measurements; i++) {
            std::cout << "Serial measurement " << i << " in iteration " << iter << '\n';
            auto ea_alg = ea_alg_master->clone<OA::GEvolutionaryAlgorithm>();
            ea_alg->push_back(individual->clone());

            const Gem::Common::GStopwatch stopwatch;
            ea_alg->optimize();
            const double seconds = stopwatch.elapsedSeconds();
            reference_times.emplace_back(delay.count(), seconds);
            std::cout << "The run took " << seconds << " s" << '\n';
            requireFixedBudget(budget, ea_alg->iteration());
        }
        // Wait for late arrivals
        std::this_thread::sleep_for(schedule.inter_measurement_delay);
        iter++;
    }

    const Line ab = Gem::Common::getRegressionParameters(reference_times);
    std::cout << "Reference: " << std::get<2>(ab) << " s of run time per second of delay" << '\n';
    if(evaluating_threads.count() != 1) {
        throw std::runtime_error(
            "the evaluations of the reference measurement ran on " +
            std::to_string(evaluating_threads.count()) +
            " threads, not on one; only evaluations on one thread are sure not to have "
            "overlapped, so it cannot serve as a serial reference."
        );
    }

    std::cout << "End of reference measurement" << '\n';
    return ab;
}

/**
 * Measures the serial reference. An algorithm submits through the one consumer of its process,
 * so this registers the local thread consumer with a single worker as that consumer; it therefore
 * runs in a process of its own. Otherwise as measureSerialLine().
 *
 * @param schedule The evaluation times and measurements
 * @param make_individual Builds the individual for one evaluation time
 * @return The line through the run times over the evaluation time
 */
inline Line measureReference(const Schedule &schedule, const IndividualFactory &make_individual) {
    // The algorithm submits through the process-wide consumer. Make that the serial one, whatever
    // was asked for on the command line: the reference is the time one worker needs.
    Gem::Courtier::buildConsumer<Genome::GGenome>(
        Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 1},
        Gem::Geneva::consumerModules()
    );
    return measureSerialLine(schedule, make_individual);
}

/******************************************************************************/
/**
 * Measures the (usually parallel) run times through the consumer of the process. The clients of
 * the launcher's --wait_for_clients are connected before the program's producing function is
 * called (the launcher's client gate), so the measurement does not wait for them. A measured run
 * of another number of iterations than the first one is refused (requireFixedBudget()).
 *
 * @param go The optimization wrapper whose consumer is measured
 * @param schedule The evaluation times and measurements
 * @param make_individual Builds the individual for one evaluation time
 * @return Per evaluation time: the evaluation time, 0, the mean run time and its standard deviation
 */
inline Timings measureParallel(
    GOptimizer &go,
    const Schedule &schedule,
    const IndividualFactory &make_individual
) {
    std::cout << "Starting parallel measurement" << '\n';

    Timings parallel_times;
    std::optional<std::uint32_t> budget;
    std::size_t iter = 0;
    for(const auto &delay : schedule.delays) {
        const auto individual = make_individual(delay);

        // One run that is not measured, before the first delay: the clients (connected, if the
        // launcher waited for them) receive the genome's layout, so that the first measurement
        // does not carry that start-up time.
        if(iter == 0) {
            std::cout << "Warm-up run" << '\n';
            go.push_back(individual->clone());
            go.optimize();
            go.clear();
        }

        std::vector<double> durations;
        for(std::uint32_t i = 0; i < schedule.n_measurements; i++) {
            std::cout << "Parallel measurement " << i << " in iteration " << iter << '\n';
            go.push_back(individual->clone());

            // Every run starts at iteration 0: the iteration limit is absolute, so a run that
            // started at the iterations accumulated so far would end after a single iteration.
            const Gem::Common::GStopwatch stopwatch;
            go.optimize();
            durations.push_back(stopwatch.elapsedSeconds());
            requireFixedBudget(budget, go.iteration());
            go.clear();
        }

        const auto [mean, sigma] = Gem::Common::standardDeviation<double>(durations);
        parallel_times.emplace_back(delay.count(), 0., mean, sigma);

        // Wait for late arrivals
        std::this_thread::sleep_for(schedule.inter_measurement_delay);
        iter++;
    }

    std::cout << "End of parallel measurement" << '\n';
    return parallel_times;
}

/******************************************************************************/
/**
 * Writes the results: the plot script (the speed-up over the evaluation time, with a linear and
 * with a logarithmic speed-up axis) and the table behind it, one line per evaluation time.
 *
 * @param ab The line of the serial reference
 * @param parallel_times What measureParallel() returned
 * @param result_file The plot script
 * @param short_result_file The table
 */
inline void writeResults(
    const Line &ab,
    const Timings &parallel_times,
    const std::string &result_file,
    const std::string &short_result_file
) {
    // The serial run time at every measured evaluation time, from the reference line
    Timings reference_times = parallel_times;
    for(auto &row : reference_times) {
        const double sleep_time = std::get<0>(row);
        std::get<1>(row) = 0.;
        std::get<2>(row) = std::get<0>(ab) + (std::get<2>(ab) * sleep_time);
        std::get<3>(row) = std::hypot(std::get<1>(ab), sleep_time * std::get<3>(ab));
    }
    const Timings ratio = Gem::Common::getRatioErrors(reference_times, parallel_times);

    // The plot shows the speed-up only, over the evaluation time: once with a linear and once
    // with a logarithmic speed-up axis. The serial and the parallel run times are straight lines
    // of little interest; they go to the text file.
    Gem::Dietrich::GDataLog log("Speed-up as a function of the evaluation time", 1, 2);
    log.setCanvasDimensions(800, 1000);
    Gem::Dietrich::GPlotSpec linear(Gem::Dietrich::PlotKind::GRAPH_2D_ERR);
    linear.name = "Speed-up over serial execution";
    linear.x_label = "Evaluation time [s]";
    linear.y_label = "Speed-up";
    Gem::Dietrich::GPlotSpec logarithmic = linear;
    logarithmic.name = "Speed-up over serial execution, logarithmic speed-up axis";
    logarithmic.y_log = true;
    for(const auto &spec : {linear, logarithmic}) {
        const auto id = log.declareSeries(spec);
        for(const auto &row : ratio) {
            log.append(id, row);
        }
    }
    log.writeToFile(result_file);

    std::ofstream table(short_result_file);
    table << "# evaluation time [s]; serial run time [s] (fitted) and its error; parallel run time "
             "[s] and its error; speed-up and its error"
          << '\n';
    for(std::size_t i = 0; i < parallel_times.size(); i++) {
        table << std::get<0>(parallel_times[i]) << '\t' << std::get<2>(reference_times[i]) << '\t'
              << std::get<3>(reference_times[i]) << '\t' << std::get<2>(parallel_times[i]) << '\t'
              << std::get<3>(parallel_times[i]) << '\t' << std::get<2>(ratio[i]) << '\t'
              << std::get<3>(ratio[i]) << '\n';
    }
}

/******************************************************************************/
/**
 * The two runs of a speed-up benchmark: with @p reference_run the serial reference, stored in
 * @p reference_file; otherwise the parallel measurement against that reference and its results.
 *
 * @param go The optimization wrapper whose consumer is measured
 * @param reference_run Whether this is the reference run
 * @param reference_file The file that holds the reference line
 * @param reference The schedule of the reference
 * @param parallel The schedule of the parallel measurement
 * @param make_individual Builds the individual for one evaluation time
 * @param result_file The plot script
 * @param short_result_file The table
 */
inline void
run(GOptimizer &go,
    bool reference_run,
    const std::string &reference_file,
    const Schedule &reference,
    const Schedule &parallel,
    const IndividualFactory &make_individual,
    const std::string &result_file,
    const std::string &short_result_file) {
    if(reference_run) {
        writeReferenceLine(reference_file, measureReference(reference, make_individual));
        std::cout << "The serial reference is in " << reference_file << '\n';
        return;
    }
    const Line ab = readReferenceLine(reference_file);
    writeResults(
        ab,
        measureParallel(go, parallel, make_individual),
        result_file,
        short_result_file
    );
}

} /* namespace Gem::Geneva::SpeedupMeasurement */
