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

#include "geneva/oa/GPluggableOptimizationMonitors.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/Interface/GOptimizerIT.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ios>
#include <limits>
#include <memory>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

/******************************************************************************/
// Exports of classes

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GStandardMonitor)                       // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GFitnessMonitor)                        // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GCollectiveMonitor)                     // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GProgressPlotMonitor)                   // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GAllSolutionsMonitor)                   // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GNAdaptionsMonitor)                     // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GAdaptorPropertyMonitorT<double>)       // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GAdaptorPropertyMonitorT<std::int32_t>) // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GAdaptorPropertyMonitorT<bool>)         // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GProcessingTimesMonitor)                // NOLINT

namespace Gem::Geneva {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief Emits standard textual progress information to the logger.
 *
 * Depending on the information mode it logs the start of a run, the per-iteration
 * best current and best known fitness, or the end of the run.
 *
 * @param when The stage of the information cycle (INIT, ITERATION or END)
 * @param algorithm The optimization algorithm calling this function; queried for name, iteration and fitness
 */
// clang-format off
//! [monitors:custom-body]
void GStandardMonitor::observe_(
    InfoMode when,
    OA::GOptimizationAlgorithmBase const &algorithm
) {
    switch(when) {
    case Gem::Geneva::InfoMode::INIT: {
        GEM_LOGGER << "Starting an optimization run with algorithm \""
                << algorithm.getAlgorithmName() << "\"" << '\n'
                << GEM_LOGGING;
    } break;

    case Gem::Geneva::InfoMode::ITERATION: {
        auto const [current_raw, current_transformed] = algorithm.getBestCurrentPrimaryFitness();
        auto const [known_raw, known_transformed] = algorithm.getBestKnownPrimaryFitness();
        GEM_LOGGER << std::format(
                          "{}: ({:g}, {:g}) // best past: ({:g}, {:g})",
                          algorithm.getIteration(),
                          current_raw,
                          current_transformed,
                          known_raw,
                          known_transformed
                      )
                   << '\n'
                   << GEM_LOGGING;
    } break;

    case Gem::Geneva::InfoMode::END: {
        GEM_LOGGER << "End of optimization reached in algorithm \""
                << algorithm.getAlgorithmName() << "\"" << '\n'
                << GEM_LOGGING;
    } break;
    }
}
//! [monitors:custom-body]
// clang-format on

// name_(), compare_(), load_() and clone_() for GStandardMonitor are generated by
// Gem::Common::GReflectiveInterfaceT from class_name and the empty localMembers_().

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

/**
 * @brief Sets the name of the stream, which also names its files
 *
 * @param stream_name The name of the stream
 */
void GFitnessMonitor::setStreamName(std::string stream_name) {
    stream_name_ = std::move(stream_name);
}

/******************************************************************************/
/**
 * @brief The name of the stream
 *
 * @return The name of the stream
 */
std::string GFitnessMonitor::getStreamName() const {
    return stream_name_;
}

/******************************************************************************/
/**
 * Sets the number of individuals in the population that should be monitored. A request of 0
 * selects the default (one). An algorithm with fewer bests records fewer.
 *
 * @brief Sets the number of individuals in the population that should be monitored
 * @param n_monitor_inds The number of individuals in the population that should be monitored (0 selects the built-in default)
 */
void GFitnessMonitor::setNMonitorIndividuals(const std::size_t &n_monitor_inds) {
    n_monitor_inds_ = n_monitor_inds == 0 ? DEFNMONITORINDS : n_monitor_inds;
}

/******************************************************************************/
/**
 * @brief Retrieves the number of individuals that are being monitored
 *
 * @return The number of individuals in the population being monitored
 */
std::size_t GFitnessMonitor::getNMonitorIndividuals() const {
    return n_monitor_inds_;
}

/******************************************************************************/
/**
 * @brief Records the fitness of the best individuals.
 *
 * INIT declares the stream, unless it is open (in a GOptimizer chain the first algorithm
 * declares it); ITERATION appends one row per rank of the globally best and the iteration's
 * best individuals, up to the monitored number; END does nothing (the stream ends with the
 * run).
 *
 * @param when The stage of the information cycle (INIT, ITERATION or END)
 * @param algorithm The optimization algorithm calling this function; queried for best individuals and the iteration
 */
//! [monitors:record-body]
void GFitnessMonitor::observe_(InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) {
    using Gem::Common::Record::columnType;

    switch(when) {
    case Gem::Geneva::InfoMode::INIT:
        if(not stream_.isOpen()) {
            std::vector<Gem::Common::Record::GColumn> columns;
            columns.push_back({.name = "rank", .type = columnType::UNSIGNED});
            columns.push_back({.name = "global_best", .type = columnType::FLOATING});
            columns.push_back({.name = "iteration_best", .type = columnType::FLOATING});
            stream_.declare(stream_name_, std::move(columns), algorithm);
        }
        break;

    case Gem::Geneva::InfoMode::ITERATION: {
        // The fitness of the best entries of both archives, read in place
        const auto collect = [this](std::vector<double> &fitnesses) {
            return [this, &fitnesses](Genome::GGenome const &ind) {
                fitnesses.push_back(ind.rawFitness(0));
                return fitnesses.size() < n_monitor_inds_;
            };
        };
        std::vector<double> global_bests;
        std::vector<double> iter_bests;
        algorithm.visitBestGlobalIndividuals(collect(global_bests));
        algorithm.visitBestIterationIndividuals(collect(iter_bests));
        const std::size_t n = std::min(global_bests.size(), iter_bests.size());
        for(std::size_t rank = 0; rank < n; ++rank) {
            Gem::Common::Record::GRow row = stream_.row(algorithm);
            row.emplace_back(static_cast<std::uint64_t>(rank));
            row.emplace_back(global_bests[rank]);
            row.emplace_back(iter_bests[rank]);
            stream_.append(std::move(row));
        }
    } break;

    case Gem::Geneva::InfoMode::END:
        break;
    }
}
//! [monitors:record-body]

// name_(), compare_(), load_() and clone_() for GFitnessMonitor are generated by
// Gem::Common::GReflectiveInterfaceT from class_name and localMembers_().

/******************************************************************************/

////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

/**
 * @brief The copy constructor
 *
 * @param cp A constant reference to another GCollectiveMonitor object to be copied
 */
GCollectiveMonitor::GCollectiveMonitor(const GCollectiveMonitor &cp)
  : Gem::Common::GReflectiveInterfaceT<GCollectiveMonitor, OA::GMonitorBase>(cp) {
    Gem::Common::g_load_members(this->localMembers_(), cp.localMembers_()); // monitors deep-cloned
}

/******************************************************************************/
/**
 * @brief The copy assignment. Copy-constructs and move-assigns the result, so it is as deep as the copy
 * constructor and states no member list of its own (the implicit assignment shared the monitors).
 *
 * @param cp The collective monitor to copy from
 * @return A reference to this object
 */
GCollectiveMonitor &GCollectiveMonitor::operator=(const GCollectiveMonitor &cp) {
    if(this != &cp) {
        *this = GCollectiveMonitor(cp);
    }
    return *this;
}

/******************************************************************************/
/**
 * @brief Aggregates the work of all registered pluggable monitors
 *
 * Forwards the information call to every pluggable monitor registered with this collective monitor.
 *
 * @param when The stage of the information cycle (INIT, ITERATION or END), passed on unchanged
 * @param algorithm The optimization algorithm calling this function, passed on unchanged
 */
void GCollectiveMonitor::observe_(InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) {
    for(auto const &pm_ptr : pluggable_monitors_) {
        pm_ptr->observe(when, algorithm);
    }
}

/******************************************************************************/
/**
 * @brief Allows to register a new pluggable monitor
 *
 * @param om_ptr A shared pointer to the pluggable monitor to be added; must not be empty (an empty pointer triggers an exception)
 */
void GCollectiveMonitor::registerMonitor(const std::shared_ptr<OA::GMonitorBase> &om_ptr) {
    if(om_ptr) {
        pluggable_monitors_.push_back(om_ptr);
    }
    else {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "Got empty pointer to pluggable optimization monitor." << '\n'
        );
    }
}

/******************************************************************************/
/**
 * @brief Checks if pluggable monitors have been registered in the collective monitor
 *
 * @return true if at least one pluggable monitor is registered, false otherwise
 */
bool GCollectiveMonitor::hasMonitors() const {
    return not pluggable_monitors_.empty();
}

/******************************************************************************/
/**
 * @brief Allows to clear all registered monitors
 */
void GCollectiveMonitor::resetMonitors() {
    pluggable_monitors_.clear();
}

// name_(), compare_(), load_() and clone_() for GCollectiveMonitor are generated by
// Gem::Common::GReflectiveInterfaceT from class_name and localMembers_() (serialize() kept in header).

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

/**
 * @brief Initialization with fitness thresholds: only solutions at least as good are recorded
 *
 * @param fitness_thresholds One threshold per evaluation criterion (see setFitnessThresholds())
 */
GAllSolutionsMonitor::GAllSolutionsMonitor(std::vector<double> fitness_thresholds)
  : fitness_thresholds_(std::move(fitness_thresholds)) { /* nothing */
}

/******************************************************************************/
/**
 * @brief Sets the name of the stream, which also names its files
 *
 * @param stream_name The name of the stream
 */
void GAllSolutionsMonitor::setStreamName(std::string stream_name) {
    stream_name_ = std::move(stream_name);
}

/******************************************************************************/
/**
 * @brief The name of the stream
 *
 * @return The name of the stream
 */
std::string GAllSolutionsMonitor::getStreamName() const {
    return stream_name_;
}

/******************************************************************************/
/**
 * @brief Sets the fitness thresholds: with thresholds, only a solution at least as good as them in
 * every evaluation criterion is recorded (as the individual's maximization mode says), raw fitness
 *
 * @param fitness_thresholds One threshold per evaluation criterion (not set: every solution is recorded)
 */
void GAllSolutionsMonitor::setFitnessThresholds(
    std::optional<std::vector<double>> fitness_thresholds
) {
    fitness_thresholds_ = std::move(fitness_thresholds);
}

/******************************************************************************/
/**
 * @brief The fitness thresholds
 *
 * @return One threshold per evaluation criterion (not set: every solution is recorded)
 */
std::optional<std::vector<double>> const &GAllSolutionsMonitor::fitnessThresholds() const {
    return fitness_thresholds_;
}

/******************************************************************************/
/**
 * @brief Sets whether the raw (instead of the transformed) fitness is recorded
 *
 * @param use_raw_fitness If true, the raw fitness is recorded; otherwise the transformed fitness
 */
void GAllSolutionsMonitor::setUseRawFitness(bool use_raw_fitness) {
    use_raw_fitness_ = use_raw_fitness;
}

/******************************************************************************/
/**
 * @brief Whether the raw (instead of the transformed) fitness is recorded
 *
 * @return true if the raw fitness is recorded, false if the transformed fitness is recorded
 */
bool GAllSolutionsMonitor::usesRawFitness() const {
    return use_raw_fitness_;
}

/******************************************************************************/
/**
 * @brief Allows to specify whether the validity of a solution should be recorded
 *
 * @param show_validity If true, the column "valid" is recorded
 */
void GAllSolutionsMonitor::setShowValidity(bool show_validity) {
    show_validity_ = show_validity;
}

/******************************************************************************/
/**
 * @brief Allows to check whether the validity of a solution will be recorded
 *
 * @return true if the validity of each solution is recorded, false otherwise
 */
bool GAllSolutionsMonitor::getShowValidity() const {
    return show_validity_;
}

/******************************************************************************/
/**
 * @brief Sets whether the initial population (before any optimization work) is recorded
 *
 * @param record_initial If true, the initial population is recorded at INIT
 */
void GAllSolutionsMonitor::setRecordInitial(bool record_initial) {
    record_initial_ = record_initial;
}

/******************************************************************************/
/**
 * @brief Whether the initial population is recorded
 *
 * @return true if the initial population is recorded, false otherwise
 */
bool GAllSolutionsMonitor::recordsInitial() const {
    return record_initial_;
}

/******************************************************************************/
/**
 * @brief Allows to record the individual and its fitness values only: the parameter columns and
 * "valid" are left out
 *
 * @param fitness_only If true, the stream holds the individual and its fitness values only
 */
void GAllSolutionsMonitor::setFitnessOnly(bool fitness_only) {
    fitness_only_ = fitness_only;
}

/******************************************************************************/
/**
 * @brief Allows to check whether only the individual and its fitness values are recorded
 *
 * @return true if the parameter columns and "valid" are left out, false otherwise
 */
bool GAllSolutionsMonitor::getFitnessOnly() const {
    return fitness_only_;
}

/******************************************************************************/
/**
 * @brief Declares the stream at the first INIT (and records the initial population, if asked
 * for) and records the population at ITERATION
 *
 * @param when The stage of the information cycle (INIT, ITERATION or END)
 * @param algorithm The optimization algorithm calling this function
 */
void GAllSolutionsMonitor::observe_(
    InfoMode when,
    OA::GOptimizationAlgorithmBase const &algorithm
) {
    switch(when) {
    case Gem::Geneva::InfoMode::INIT:
        if(not stream_.isOpen()) {
            this->declareStream_(algorithm);
        }
        if(record_initial_) {
            this->recordPopulation_(algorithm);
        }
        break;

    case Gem::Geneva::InfoMode::ITERATION:
        this->recordPopulation_(algorithm);
        break;

    case Gem::Geneva::InfoMode::END:
        break;
    };
}

/******************************************************************************/
/**
 * @brief Declares the stream. The parameter columns are those of the first individual: "var<k>",
 * numbered in the order double, float, int32, bool, typed as they are.
 *
 * @param algorithm The algorithm
 */
void GAllSolutionsMonitor::declareStream_(OA::GOptimizationAlgorithmBase const &algorithm) {
    using Gem::Common::Record::columnType;
    std::vector<Gem::Common::Record::GColumn> columns;
    columns.push_back({.name = "individual", .type = columnType::UNSIGNED});
    auto const first = algorithm.individual_cast<Genome::GGenome>(0);
    std::size_t k = 0;
    // The values are read as recordPopulation_() reads them, so the columns are theirs
    auto const add = [&columns, &k, &first]<typename T>(std::type_identity<T>, columnType type) {
        if(first->template countParameters<T>() == 0) {
            return; // the genome has no parameters of this type
        }
        auto const values = first->template parameterValues<T>();
        for(std::size_t i = 0; i < values.size(); ++i, ++k) {
            columns.push_back({.name = "var" + Gem::Common::to_string(k), .type = type});
        }
    };
    if(not fitness_only_) {
        add(std::type_identity<double>{}, columnType::FLOATING);
        add(std::type_identity<float>{}, columnType::FLOATING);
        add(std::type_identity<std::int32_t>{}, columnType::INTEGER);
        add(std::type_identity<bool>{}, columnType::BOOLEAN);
    }
    for(std::size_t i = 0; i < first->numberOfResults(); ++i) {
        columns.push_back(
            {.name = "fitness_" + Gem::Common::to_string(i), .type = columnType::FLOATING}
        );
    }
    if(show_validity_ && not fitness_only_) {
        columns.push_back({.name = "valid", .type = columnType::BOOLEAN});
    }
    stream_.declare(stream_name_, std::move(columns), algorithm);
}

/******************************************************************************/
/**
 * @brief Records the individuals of the algorithm that pass the fitness thresholds, if set:
 * one row each, with its parameter values, its fitness (not a number if it was not evaluated) and
 * its validity
 *
 * @param algorithm The algorithm
 */
void GAllSolutionsMonitor::recordPopulation_(OA::GOptimizationAlgorithmBase const &algorithm) {
    for(std::size_t pos = 0; pos < algorithm.size(); pos++) {
        std::shared_ptr<Genome::GGenome> const ind =
            algorithm.individual_cast<Genome::GGenome>(pos);

        // Note that isGoodEnough may throw if it acts on an individual that was not evaluated
        if(fitness_thresholds_ && not ind->isGoodEnough(*fitness_thresholds_)) {
            continue;
        }

        Gem::Common::Record::GRow row = stream_.row(algorithm);
        row.emplace_back(static_cast<std::uint64_t>(pos));
        auto const add = [&row, &ind]<typename T>(std::type_identity<T>) {
            if(ind->template countParameters<T>() == 0) {
                return; // the genome has no parameters of this type
            }
            auto const values = ind->template parameterValues<T>();
            for(T const value : values) {
                if constexpr(std::is_same_v<T, bool>) {
                    row.emplace_back(value);
                }
                else if constexpr(std::is_floating_point_v<T>) {
                    row.emplace_back(static_cast<double>(value));
                }
                else {
                    row.emplace_back(static_cast<std::int64_t>(value));
                }
            }
        };
        if(not fitness_only_) {
            add(std::type_identity<double>{});
            add(std::type_identity<float>{});
            add(std::type_identity<std::int32_t>{});
            add(std::type_identity<bool>{});
        }
        const bool processed = ind->is_processed();
        for(std::size_t i = 0; i < ind->numberOfResults(); ++i) {
            if(not processed) {
                row.emplace_back(std::numeric_limits<double>::quiet_NaN());
            }
            else {
                row.emplace_back(
                    use_raw_fitness_ ? ind->rawFitness(i) : ind->transformedFitness(i)
                );
            }
        }
        if(show_validity_ && not fitness_only_) {
            row.emplace_back(processed && ind->isValid());
        }
        stream_.append(std::move(row));
    }
}

// load_(), compare_(), name_() and clone_() for GAllSolutionsMonitor are generated by
// Gem::Common::GReflectiveInterfaceT.

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

/**
 * @brief Sets the name of the stream, which also names its files
 *
 * @param stream_name The name of the stream
 */
void GNAdaptionsMonitor::setStreamName(std::string stream_name) {
    stream_name_ = std::move(stream_name);
}

/******************************************************************************/
/**
 * @brief The name of the stream
 *
 * @return The name of the stream
 */
std::string GNAdaptionsMonitor::getStreamName() const {
    return stream_name_;
}

/******************************************************************************/
/**
 * @brief Allows to specify whether only the best individuals should be monitored
 *
 * @param monitor_best_only If true, only the best individual is monitored; otherwise all individuals
 */
void GNAdaptionsMonitor::setMonitorBestOnly(bool monitor_best_only) {
    monitor_best_only_ = monitor_best_only;
}

/******************************************************************************/
/**
 * @brief Allows to check whether only the best individuals should be monitored
 *
 * @return true if only the best individual is monitored, false otherwise
 */
bool GNAdaptionsMonitor::getMonitorBestOnly() const {
    return monitor_best_only_;
}

/******************************************************************************/
/**
 * @brief Sets the canvas dimensions
 *
 * @param x The canvas dimension in x-direction
 * @param y The canvas dimension in y-direction
 */
void GNAdaptionsMonitor::setCanvasDimensions(std::uint32_t x, std::uint32_t y) {
    canvas_dimensions_ = std::tuple<std::uint32_t, std::uint32_t>(x, y);
}

/******************************************************************************/
/**
 * @brief Gives access to the canvas dimensions
 *
 * @return A tuple holding the canvas dimensions in x- and y-direction
 */
std::tuple<std::uint32_t, std::uint32_t> GNAdaptionsMonitor::getCanvasDimensions() const {
    return canvas_dimensions_;
}

/******************************************************************************/
/**
 * @brief Allows to add a "Print" command to the end of the script so that picture files are created
 *
 * @param add_print_command If true, a print command is appended so that picture files are created
 */
void GNAdaptionsMonitor::setAddPrintCommand(bool add_print_command) {
    add_print_command_ = add_print_command;
}

/******************************************************************************/
/**
 * @brief Allows to retrieve the current value of the add_print_command_ variable
 *
 * @return true if a print command will be appended to the script, false otherwise
 */
bool GNAdaptionsMonitor::getAddPrintCommand() const {
    return add_print_command_;
}

/******************************************************************************/
/**
 * @brief Declares the stream and its plot at the first INIT (a curve of the best
 * individual's adaptions, or a 2-d histogram of all individuals' adaptions, over the iterations,
 * beside the best fitness) and records the numbers of adaptions at ITERATION
 *
 * @param when The stage of the information cycle (INIT, ITERATION or END)
 * @param algorithm The optimization algorithm calling this function
 */
void GNAdaptionsMonitor::observe_(InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) {
    using Gem::Common::Record::columnType;
    using Gem::Dietrich::GPlotSpec;
    using Gem::Dietrich::plotKind;

    switch(when) {
    case Gem::Geneva::InfoMode::INIT:
        if(not stream_.isOpen()) {
            std::vector<Gem::Common::Record::GColumn> columns;
            columns.push_back({.name = "individual", .type = columnType::UNSIGNED});
            columns.push_back({.name = "n_adaptions", .type = columnType::UNSIGNED});
            columns.push_back({.name = "best_fitness", .type = columnType::FLOATING});

            Gem::Dietrich::GDataLog layout("Number of adaptions per iteration", 1, 2);
            layout.setCanvasDimensions(
                std::get<0>(canvas_dimensions_),
                std::get<1>(canvas_dimensions_)
            );
            layout.setAddPrintCommand(add_print_command_);
            GPlotSpec spec(monitor_best_only_ ? plotKind::graph_2d : plotKind::hist_2d);
            spec.x_label = "Iteration";
            spec.y_label = "Number of parameter adaptions";
            spec.columns = {"chain_iteration", "n_adaptions"};
            if(monitor_best_only_) {
                spec.plot_mode = Gem::Dietrich::graphPlotMode::CURVE;
            }
            else { // one bin per recorded iteration and per number of adaptions (GPlotSink)
                spec.drawing_args = "BOX";
            }
            layout.declareSeries(spec);
            GPlotSpec fitness_spec(plotKind::graph_2d);
            fitness_spec.plot_mode = Gem::Dietrich::graphPlotMode::CURVE;
            fitness_spec.x_label = "Iteration";
            fitness_spec.y_label = "Fitness";
            fitness_spec.columns = {"chain_iteration", "best_fitness"};
            layout.declareSeries(fitness_spec);

            stream_.declare(
                stream_name_,
                std::move(columns),
                algorithm,
                {std::make_shared<Gem::Common::Record::GCsvSink>(),
                 std::make_shared<Gem::Dietrich::GPlotSink>(std::move(layout))}
            );
        }
        break;

    case Gem::Geneva::InfoMode::ITERATION:
        algorithm.visitBestGlobalIndividuals([this, &algorithm](Genome::GGenome const &best) {
            this->recordAdaptions_(algorithm, best);
            return false; // the best only
        });
        break;

    case Gem::Geneva::InfoMode::END:
        break;
    };
}

/******************************************************************************/
/**
 * @brief Records the numbers of adaptions of the best individual or of all individuals, each row
 * beside the best fitness
 *
 * @param algorithm The algorithm
 * @param best The best individual of the algorithm's archive
 */
void GNAdaptionsMonitor::recordAdaptions_(
    OA::GOptimizationAlgorithmBase const &algorithm,
    Genome::GGenome const &best
) {
    auto const record = [&](std::size_t individual, Genome::GGenome const &ind) {
        Gem::Common::Record::GRow row = stream_.row(algorithm);
        row.emplace_back(static_cast<std::uint64_t>(individual));
        row.emplace_back(static_cast<std::uint64_t>(ind.getNAdaptions()));
        row.emplace_back(best.rawFitness(0));
        stream_.append(std::move(row));
    };
    if(monitor_best_only_) {
        record(0, best);
    }
    else {
        for(std::size_t pos = 0; pos < algorithm.size(); pos++) {
            record(pos, *algorithm.individual_cast<Genome::GGenome>(pos));
        }
    }
}

// load_(), compare_(), name_() and clone_() for GNAdaptionsMonitor are generated by
// Gem::Common::GReflectiveInterfaceT.

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

/**
 * @brief Initialization with histogram bin counts. Note that some variables may be initialized in
 * the class body.
 *
 * @param n_bins_x The number of histogram bins in x-direction; 0 is refused (setNBinsX())
 * @param n_bins_y The number of histogram bins in y-direction (used for the 2D histograms); 0 is
 *        refused (setNBinsY())
 */
GProcessingTimesMonitor::GProcessingTimesMonitor(std::size_t n_bins_x, std::size_t n_bins_y) {
    this->setNBinsX(n_bins_x);
    this->setNBinsY(n_bins_y);
}

/******************************************************************************/
/**
 * @brief Sets the name of the stream, which also names its files
 *
 * @param stream_name The name of the stream
 */
void GProcessingTimesMonitor::setStreamName(std::string stream_name) {
    stream_name_ = std::move(stream_name);
}

/******************************************************************************/
/**
 * @brief The name of the stream
 *
 * @return The name of the stream
 */
std::string GProcessingTimesMonitor::getStreamName() const {
    return stream_name_;
}

/******************************************************************************/
/**
 * @brief Sets the canvas dimensions
 *
 * @param x The canvas dimension in x-direction
 * @param y The canvas dimension in y-direction
 */
void GProcessingTimesMonitor::setCanvasDimensions(std::uint32_t x, std::uint32_t y) {
    canvas_dimensions_ = std::tuple<std::uint32_t, std::uint32_t>(x, y);
}

/******************************************************************************/
/**
 * @brief Gives access to the canvas dimensions
 *
 * @return A tuple holding the canvas dimensions in x- and y-direction
 */
std::tuple<std::uint32_t, std::uint32_t> GProcessingTimesMonitor::getCanvasDimensions() const {
    return canvas_dimensions_;
}

/******************************************************************************/
/**
 * @brief Sets the number of bins for the processing times histograms in x-direction
 *
 * @param n_bins_x The number of histogram bins in x-direction; 0 is refused (a gem_exception)
 */
void GProcessingTimesMonitor::setNBinsX(std::size_t n_bins_x) {
    if(n_bins_x == 0) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer() << "n_bins_x is set to 0" << '\n'
        );
    }
    n_bins_x_ = n_bins_x;
}

/******************************************************************************/
/**
 * @brief Retrieves the current number of bins for the processing times histograms in x-direction
 *
 * @return The number of histogram bins in x-direction
 */
std::size_t GProcessingTimesMonitor::getNBinsX() const {
    return n_bins_x_;
}

/******************************************************************************/
/**
 * @brief Sets the number of bins for the processing times histograms in y-direction
 *
 * @param n_bins_y The number of histogram bins in y-direction; 0 is refused (a gem_exception)
 */
void GProcessingTimesMonitor::setNBinsY(std::size_t n_bins_y) {
    if(n_bins_y == 0) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer() << "n_bins_y is set to 0" << '\n'
        );
    }
    n_bins_y_ = n_bins_y;
}

/******************************************************************************/
/**
 * @brief Retrieves the current number of bins for the processing times histograms in y-direction
 *
 * @return The number of histogram bins in y-direction
 */
std::size_t GProcessingTimesMonitor::getNBinsY() const {
    return n_bins_y_;
}

/******************************************************************************/
/**
 * @brief Declares the stream and its plot at the first INIT (the histograms of the four
 * times, then each time over the iterations) and records every individual's times at
 * ITERATION
 *
 * @param when The stage of the information cycle (INIT, ITERATION or END)
 * @param algorithm The optimization algorithm calling this function
 */
// NOLINTNEXTLINE(readability-function-size) -- one switch over the stages; INIT declares the columns and the eight plots of the stream in one place
void GProcessingTimesMonitor::observe_(
    InfoMode when,
    OA::GOptimizationAlgorithmBase const &algorithm
) {
    using Gem::Common::Record::columnType;
    using Gem::Dietrich::GPlotSpec;
    using Gem::Dietrich::plotKind;

    switch(when) {
    case Gem::Geneva::InfoMode::INIT:
        if(not stream_.isOpen()) {
            struct Time {
                const char *column;
                const char *label;
            };
            static constexpr std::array<Time, 4> TIMES{
                {{.column = "pre", .label = "Pre-processing time [s]"},
                 {.column = "main", .label = "Main processing time [s]"},
                 {.column = "post", .label = "Post-processing time [s]"},
                 {.column = "total", .label = "Overall processing time [s]"}}
            };
            std::vector<Gem::Common::Record::GColumn> columns;
            columns.push_back({.name = "individual", .type = columnType::UNSIGNED});
            for(auto const &time : TIMES) {
                columns.push_back({.name = time.column, .type = columnType::FLOATING});
            }

            // The four histograms in the top row, each time over the iterations in the bottom row
            Gem::Dietrich::GDataLog layout("Timings for the processing steps of individuals", 4, 2);
            layout.setCanvasDimensions(
                std::get<0>(canvas_dimensions_),
                std::get<1>(canvas_dimensions_)
            );
            for(auto const &time : TIMES) {
                GPlotSpec spec(plotKind::hist_1d);
                spec.x_label = time.label;
                spec.y_label = "Number of Entries";
                spec.drawing_args = "hist";
                spec.columns = {time.column};
                spec.n_bins_x = n_bins_x_;
                layout.declareSeries(spec);
            }
            for(auto const &time : TIMES) {
                GPlotSpec spec(plotKind::hist_2d);
                spec.x_label = "Iteration";
                spec.y_label = time.label;
                spec.z_label = "Number of Entries";
                spec.drawing_args = "box";
                spec.columns = {"chain_iteration", time.column};
                spec.n_bins_x = n_bins_x_;
                spec.n_bins_y = n_bins_y_;
                layout.declareSeries(spec);
            }

            stream_.declare(
                stream_name_,
                std::move(columns),
                algorithm,
                {std::make_shared<Gem::Common::Record::GCsvSink>(),
                 std::make_shared<Gem::Dietrich::GPlotSink>(std::move(layout))}
            );
        }
        break;

    case Gem::Geneva::InfoMode::ITERATION:
        for(std::size_t pos = 0; pos < algorithm.size(); pos++) {
            auto const [pre, main, post] =
                algorithm.individual_cast<Genome::GGenome>(pos)->getProcessingTimes();
            Gem::Common::Record::GRow row = stream_.row(algorithm);
            row.emplace_back(static_cast<std::uint64_t>(pos));
            row.emplace_back(pre);
            row.emplace_back(main);
            row.emplace_back(post);
            row.emplace_back(pre + main + post);
            stream_.append(std::move(row));
        }
        break;

    case Gem::Geneva::InfoMode::END:
        break;
    };
}

// load_(), compare_(), name_() and clone_() for GProcessingTimesMonitor are generated by
// Gem::Common::GReflectiveInterfaceT from localMembers_().

/******************************************************************************/

////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva */
