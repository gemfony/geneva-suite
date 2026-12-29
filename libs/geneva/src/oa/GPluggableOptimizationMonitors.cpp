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
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/interface/GOptimizerIT.hpp"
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
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

/******************************************************************************/
// Exports of classes

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GStandardMonitor)        // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GFitnessMonitor)         // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GCollectiveMonitor)      // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GProgressPlotMonitor)    // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GAllSolutionsMonitor)    // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GNAdaptionsMonitor)      // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GAdaptorPropertyMonitor) // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GProcessingTimesMonitor) // NOLINT

namespace Gem::Geneva {

namespace {
/**
 * @brief The name of a value channel, for a label
 * @param channel The channel
 * @return Its name
 */
std::string_view channelName(Genome::ChannelTag channel) {
    switch(channel) {
    case Genome::ChannelTag::DOUBLE:
        return "double";
    case Genome::ChannelTag::FLOAT:
        return "float";
    case Genome::ChannelTag::INT32:
        return "int32";
    case Genome::ChannelTag::BOOL:
        return "bool";
    }
    return "unknown";
}

/**
 * @brief The range of a profiled variable on the landscape: the profiled range, narrowed to the one the
 * parameter itself may take (without bounds it stays as it is)
 * @param var The profiled variable @param bounds The bounds of its parameter, if it has any
 * @return The lower and the upper end; a profiled range outside the bounds leaves none (lower >= upper)
 */
std::pair<double, double> landscapeRange(
    Genome::ScanSpec<double> const &var,
    std::optional<Genome::Bounds<double>> const &bounds
) {
    auto const [lower, upper] = std::minmax(var.lower_boundary, var.upper_boundary);
    return bounds ? std::pair{std::max(lower, bounds->lower), std::min(upper, bounds->upper)}
                  : std::pair{lower, upper};
}
} // namespace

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
                << algorithm.algorithmName() << "\"" << '\n'
                << GEM_LOGGING;
    } break;

    case Gem::Geneva::InfoMode::ITERATION: {
        auto const [current_raw, current_transformed] = algorithm.bestIterationFitness();
        auto const [known_raw, known_transformed] = algorithm.bestGlobalFitness();
        GEM_LOGGER << std::format(
                          "{}: ({:g}, {:g}) // best past: ({:g}, {:g})",
                          algorithm.iteration(),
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
                << algorithm.algorithmName() << "\"" << '\n'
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
 * @brief A monitor of the best individual into the stream "best_fitness"
 */
GFitnessMonitor::GFitnessMonitor()
  : Gem::Common::GReflectiveInterfaceT<GFitnessMonitor, GRecordingMonitor>("best_fitness") {
}

/******************************************************************************/
/**
 * Sets the number of individuals in the population that should be monitored. A request of 0
 * selects the default (one). An algorithm with fewer bests records fewer.
 *
 * @brief Sets the number of individuals in the population that should be monitored
 * @param n_monitor_inds The number of individuals in the population that should be monitored (0 selects the built-in default)
 */
void GFitnessMonitor::setNMonitorIndividuals(std::size_t n_monitor_inds) {
    n_monitor_inds_ = n_monitor_inds == 0 ? DEFAULT_N_MONITOR_INDS : n_monitor_inds;
}

/******************************************************************************/
/**
 * @brief Retrieves the number of individuals that are being monitored
 *
 * @return The number of individuals in the population being monitored
 */
std::size_t GFitnessMonitor::nMonitorIndividuals() const {
    return n_monitor_inds_;
}

/******************************************************************************/
/**
 * @brief Records the fitness of the best individuals.
 *
 * INIT declares the stream, unless it is open (in a GOptimizer chain the first algorithm
 * declares it); ITERATION appends one row per rank of the globally best and the iteration's
 * best individuals, up to the monitored number. END does so for the last iteration, if it was not
 * a reported one, so that the last rows of an algorithm hold its result with every report_interval
 * but 0. The stream ends with the run.
 *
 * @param when The stage of the information cycle (INIT, ITERATION or END)
 * @param algorithm The optimization algorithm calling this function; queried for best individuals and the iteration
 */
//! [monitors:record-body]
void GFitnessMonitor::observe_(InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) {
    using Gem::Common::Record::ColumnType;

    switch(when) {
    case Gem::Geneva::InfoMode::INIT:
        if(not stream_.isOpen()) {
            std::vector<Gem::Common::Record::GColumn> columns;
            columns.push_back({.name = "rank", .type = ColumnType::UNSIGNED});
            columns.push_back({.name = "global_best", .type = ColumnType::FLOATING});
            columns.push_back({.name = "iteration_best", .type = ColumnType::FLOATING});
            stream_.declare(this->streamName(), std::move(columns), algorithm);
        }
        break;

    case Gem::Geneva::InfoMode::ITERATION:
        this->recordBests_(algorithm, stream_.row(algorithm));
        break;

    case Gem::Geneva::InfoMode::END: {
        // iteration() stands one past the last iteration that ran, if one ran in this job
        const std::uint32_t interval = algorithm.settings().report_interval;
        if(algorithm.iteration() > algorithm.startIteration() && interval != 0 &&
           (algorithm.iteration() - 1) % interval != 0) {
            this->recordBests_(algorithm, stream_.lastRow(algorithm));
        }
    } break;
    }
}

/******************************************************************************/
/**
 * @brief Appends one row per rank: the fitness of the best entries of both archives, read in place.
 *
 * @param algorithm The algorithm
 * @param start_of_row The values of the three first columns
 */
void GFitnessMonitor::recordBests_(
    OA::GOptimizationAlgorithmBase const &algorithm,
    Gem::Common::Record::GRow const &start_of_row
) {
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
        Gem::Common::Record::GRow row = start_of_row;
        row.emplace_back(static_cast<std::uint64_t>(rank));
        row.emplace_back(global_bests[rank]);
        row.emplace_back(iter_bests[rank]);
        stream_.append(std::move(row));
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
    Gem::Common::loadMembers(this->localMembers_(), cp.localMembers_()); // monitors deep-cloned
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
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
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
 * @brief A monitor with the default name of its stream and the default size of its canvas
 *
 * @param stream_name The default name of the stream
 * @param x The default canvas dimension in x-direction
 * @param y The default canvas dimension in y-direction
 */
GPlottingMonitor::GPlottingMonitor(std::string stream_name, std::uint32_t x, std::uint32_t y)
  : Gem::Common::GReflectiveInterfaceBaseT<GPlottingMonitor, GRecordingMonitor>(
        std::move(stream_name)
    )
  , canvas_dimensions_(x, y) {
}

/******************************************************************************/
/**
 * @brief Sets the canvas dimensions
 *
 * @param x The canvas dimension in x-direction
 * @param y The canvas dimension in y-direction
 */
void GPlottingMonitor::setCanvasDimensions(std::uint32_t x, std::uint32_t y) {
    canvas_dimensions_ = {x, y};
}

/******************************************************************************/
/**
 * @brief The canvas dimensions
 *
 * @return A tuple holding the canvas dimensions in x- and y-direction
 */
std::tuple<std::uint32_t, std::uint32_t> GPlottingMonitor::canvasDimensions() const {
    return canvas_dimensions_;
}

/******************************************************************************/
/**
 * @brief Sets whether the macro ends with a print command, so that picture files are created
 *
 * @param add_print_command If true, a print command is appended so that picture files are created
 */
void GPlottingMonitor::setAddPrintCommand(bool add_print_command) {
    add_print_command_ = add_print_command;
}

/******************************************************************************/
/**
 * @brief Whether the macro ends with a print command
 *
 * @return true if a print command will be appended to the macro, false otherwise
 */
bool GPlottingMonitor::addPrintCommand() const {
    return add_print_command_;
}

/******************************************************************************/
/**
 * @brief An empty plot with the canvas and the print command of this monitor
 *
 * @param canvas_label The label of the canvas
 * @param c_x_div The number of pads in x-direction
 * @param c_y_div The number of pads in y-direction
 * @return The plot, without series
 */
Gem::Dietrich::GDataLog GPlottingMonitor::plotLayout_(
    std::string canvas_label,
    std::size_t c_x_div,
    std::size_t c_y_div
) const {
    Gem::Dietrich::GDataLog layout(std::move(canvas_label), c_x_div, c_y_div);
    layout.setCanvasDimensions(std::get<0>(canvas_dimensions_), std::get<1>(canvas_dimensions_));
    layout.setAddPrintCommand(add_print_command_);
    return layout;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief A monitor of all individuals, valid or not, into the stream "progress"
 */
GProgressPlotMonitor::GProgressPlotMonitor()
  : Gem::Common::GReflectiveInterfaceT<GProgressPlotMonitor, GPlottingMonitor>(
        "progress",
        1024,
        768
    ) {
}

/******************************************************************************/
/**
 * @brief A monitor of the best or of all individuals, of the valid ones or of all
 *
 * @param monitor_best_only If true, only the best individual of the population is monitored
 * @param monitor_valid_only If true, only individuals with a valid parameter set are recorded
 */
GProgressPlotMonitor::GProgressPlotMonitor(bool monitor_best_only, bool monitor_valid_only)
  : GProgressPlotMonitor() {
    monitor_best_only_ = monitor_best_only;
    monitor_valid_only_ = monitor_valid_only;
}

/******************************************************************************/
/**
 * @brief The copy constructor: the configuration is copied through localMembers_(); the copy has
 * no stream (GMonitorStream) and no landscape sink of its own
 *
 * @param cp The monitor whose configuration is copied
 */
GProgressPlotMonitor::GProgressPlotMonitor(const GProgressPlotMonitor &cp)
  : Gem::Common::GReflectiveInterfaceT<GProgressPlotMonitor, GPlottingMonitor>(cp) {
    Gem::Common::loadMembers(this->localMembers_(), cp.localMembers_());
}

/******************************************************************************/
/**
 * @brief The copy assignment: the configuration is copied through localMembers_(); the target
 * keeps its own stream and the landscape sink that belongs to that stream. (Not copy-and-move:
 * that would replace the target's stream with the temporary's empty one.)
 *
 * @param cp The monitor whose configuration is copied
 * @return A reference to this object
 */
GProgressPlotMonitor &GProgressPlotMonitor::operator=(const GProgressPlotMonitor &cp) {
    if(this != &cp) {
        Gem::Common::GReflectiveInterfaceT<GProgressPlotMonitor, GPlottingMonitor>::operator=(cp);
        Gem::Common::loadMembers(this->localMembers_(), cp.localMembers_());
    }
    return *this;
}

/******************************************************************************/
/**
 * @brief Sets the specifications of the variables to be profiled. Only parameters of type double can be
 * profiled; a specification that names another type, or a simple scan, is refused as a whole.
 *
 * @param par_str A non-empty parameter-property specification of the double parameters to profile
 */
void GProgressPlotMonitor::setProfileSpec(std::string const &par_str) {
    Gem::Common::checkThat(not par_str.empty(), "The profile specification is empty");
    const Genome::ScanSpecs specs = Genome::parseScanSpecs(par_str);
    Gem::Common::checkThat(
        specs.of<float>().empty() and specs.of<std::int32_t>().empty() and
            specs.of<bool>().empty() and not specs.simple_scan_items,
        "The profile specification \"",
        par_str,
        "\" names something else than parameters of type double (d(...)); only these can be "
        "profiled"
    );
    fp_prof_var_vec_ = specs.of<double>();
}

/******************************************************************************/
/**
 * @brief Names the profiled variables in their columns and on the plot's axes, in the order of the
 * profile specification (e.g. {"x", "y"}). A variable without a name is called "var<index>".
 *
 * @param variable_names The names of the profiled variables, in profile order
 */
void GProgressPlotMonitor::setVariableNames(std::vector<std::string> variable_names) {
    variable_names_ = std::move(variable_names);
}

/******************************************************************************/
/**
 * @brief The names of the profiled variables
 *
 * @return The names set with setVariableNames(), in profile order
 */
std::vector<std::string> const &GProgressPlotMonitor::variableNames() const {
    return variable_names_;
}

/******************************************************************************/
/**
 * @brief For two profiled variables: draws the objective function itself as a heat map on the floor
 * of the plot, under the evaluated candidates, whose shadows lie on it as small grey points. The
 * function is sampled on a grid of @p points_per_axis x @p points_per_axis points over the
 * profiled ranges: the plotter evaluates a copy of the best candidate at every grid point, with the
 * profiled variables set to the grid values and all others left as they are -- so the map is the
 * slice through the best solution, and it costs points_per_axis^2 evaluations, made locally, at the
 * end of each algorithm (in a GOptimizer chain the last grid is drawn). A post-processor of the
 * candidate does not run on them, and a grid point whose evaluation fails is left out of the map. A
 * profiled range without a value the parameter may take is refused when the run starts. The grid is part of
 * the plot, not of the stream. 0 (the default) draws the candidates alone. With the map the pad has a
 * legend (the map and the candidates), and the canvas label (setCanvasLabel()) is the title of the
 * one pad rather than a label above it, so that no text is shown twice.
 *
 * @param points_per_axis The number of grid points along each of the two axes (0: no landscape)
 */
void GProgressPlotMonitor::setLandscapeResolution(std::size_t points_per_axis) {
    landscape_resolution_ = points_per_axis;
}

/******************************************************************************/
/**
 * @brief The number of landscape grid points per axis
 *
 * @return The landscape resolution (0: no landscape)
 */
std::size_t GProgressPlotMonitor::landscapeResolution() const {
    return landscape_resolution_;
}

/******************************************************************************/
/**
 * @brief Sets whether only the best individual is monitored
 *
 * @param monitor_best_only If true, only the best individual of the population is monitored
 */
void GProgressPlotMonitor::setMonitorBestOnly(bool monitor_best_only) {
    monitor_best_only_ = monitor_best_only;
}

/******************************************************************************/
/**
 * @brief Whether only the best individual is monitored
 *
 * @return true if only the best individual is monitored, false otherwise
 */
bool GProgressPlotMonitor::monitorBestOnly() const {
    return monitor_best_only_;
}

/******************************************************************************/
/**
 * @brief Sets whether only valid individuals are monitored
 *
 * @param monitor_valid_only If true, only individuals with a valid parameter set are recorded
 */
void GProgressPlotMonitor::setMonitorValidOnly(bool monitor_valid_only) {
    monitor_valid_only_ = monitor_valid_only;
}

/******************************************************************************/
/**
 * @brief Whether only valid individuals are monitored
 *
 * @return true if only valid individuals are monitored, false otherwise
 */
bool GProgressPlotMonitor::monitorValidOnly() const {
    return monitor_valid_only_;
}

/******************************************************************************/
/**
 * @brief Sets whether an individual with a profiled value outside its profiled range is left out
 *
 * @param observe_boundaries If true, such an individual is not recorded
 */
void GProgressPlotMonitor::setObserveBoundaries(bool observe_boundaries) {
    observe_boundaries_ = observe_boundaries;
}

/******************************************************************************/
/**
 * @brief Whether an individual with a profiled value outside its profiled range is left out
 *
 * @return true if such an individual is not recorded, false otherwise
 */
bool GProgressPlotMonitor::observeBoundaries() const {
    return observe_boundaries_;
}

/******************************************************************************/
/**
 * @brief Whether at least one variable is profiled
 *
 * @return true if at least one variable is profiled, false otherwise
 */
bool GProgressPlotMonitor::parameterProfileCreationRequested() const {
    return not fp_prof_var_vec_.empty();
}

/******************************************************************************/
/**
 * @brief The number of profiled variables
 *
 * @return The number of profiled variables
 */
std::size_t GProgressPlotMonitor::nProfileVars() const {
    return fp_prof_var_vec_.size();
}

/******************************************************************************/
/**
 * @brief Sets the canvas label, the title of the figure; the figure has one pad, and the label is
 * shown as that pad's title
 *
 * @param canvas_label The label of the canvas
 */
void GProgressPlotMonitor::setCanvasLabel(const std::string &canvas_label) {
    canvas_label_ = canvas_label;
}

/******************************************************************************/
/**
 * @brief The canvas label
 *
 * @return The label of the canvas
 */
std::string GProgressPlotMonitor::canvasLabel() const {
    return canvas_label_;
}

/******************************************************************************/
/**
 * @brief Declares the stream and its plot at the first INIT, records the profiled variables at
 * ITERATION and evaluates the landscape, if one is asked for, at END
 *
 * @param when The stage of the information cycle (INIT, ITERATION or END)
 * @param algorithm The optimization algorithm whose state is being monitored
 */
void GProgressPlotMonitor::observe_(
    InfoMode when,
    OA::GOptimizationAlgorithmBase const &algorithm
) {
    switch(when) {
    case Gem::Geneva::InfoMode::INIT:
        if(not stream_.isOpen()) {
            this->declareStream_(algorithm);
        }
        break;

    case Gem::Geneva::InfoMode::ITERATION:
        if(monitor_best_only_) {
            algorithm.visitBestGlobalIndividuals([&](Genome::GGenome const &best) {
                this->logIndividual_(algorithm, best);
                return false; // the best only
            });
        }
        else {
            for(const auto &ind_ptr : algorithm) {
                this->logIndividual_(algorithm, *ind_ptr);
            }
        }
        break;

    case Gem::Geneva::InfoMode::END:
        if(landscape_sink_) {
            landscape_sink_->setLandscape(this->scanLandscape_(algorithm));
        }
        break;
    };
}

/******************************************************************************/
/**
 * @brief The name of a profiled variable, in its column and on its axis: its name from
 * setVariableNames(), else "var<index>"
 *
 * @param position The position of the variable in the profile
 * @return The name of the variable
 */
std::string GProgressPlotMonitor::label_(std::size_t position) const {
    if(position < variable_names_.size() && not variable_names_[position].empty()) {
        return variable_names_[position];
    }
    return "var" + Gem::Common::to_string(fp_prof_var_vec_[position].index);
}

/******************************************************************************/
/**
 * @brief Declares the stream (a CSV file, and for one to three profiled variables a plot) and the
 * plot: fitness over one variable, over two (with the landscape under it, if asked for) or
 * colour-coded over three. A profile of a parameter the individuals do not have is refused, and with
 * a landscape a profiled range that lies outside the bounds of its parameter.
 *
 * @param algorithm The algorithm, for the resume of its run and for its individuals
 */
// NOLINTNEXTLINE(readability-function-size) -- one plot layout per number of profiled variables
void GProgressPlotMonitor::declareStream_(OA::GOptimizationAlgorithmBase const &algorithm) {
    using Gem::Common::Record::ColumnType;
    using Gem::Common::Record::GColumn;
    using Gem::Dietrich::GPlotSpec;
    using Gem::Dietrich::PlotKind;

    bool const with_landscape = this->nProfileVars() == 2 && landscape_resolution_ >= 2;
    auto const &first = algorithm.individualAs<Genome::GGenome>(0);
    auto const bounds = first.bounds<double>();
    for(auto const &var : fp_prof_var_vec_) {
        Gem::Common::checkThat(
            var.index < bounds.size(),
            "GProgressPlotMonitor: the profile d(",
            var.index,
            ", ",
            var.lower_boundary,
            ", ",
            var.upper_boundary,
            ") names double parameter ",
            var.index,
            ", but the individuals have ",
            bounds.size(),
            " double parameter(s), counted from 0"
        );
        if(with_landscape) {
            auto const [lower, upper] = landscapeRange(var, bounds[var.index]);
            Gem::Common::checkThat(
                lower < upper,
                "GProgressPlotMonitor: the profile d(",
                var.index,
                ", ",
                var.lower_boundary,
                ", ",
                var.upper_boundary,
                ") leaves no range to draw a landscape over: it lies outside the bounds of the "
                "parameter"
            );
        }
    }

    std::vector<GColumn> columns;
    std::vector<std::string> names;
    for(std::size_t i = 0; i < this->nProfileVars(); ++i) {
        names.push_back(this->label_(i));
        columns.push_back({.name = names.back(), .type = ColumnType::FLOATING});
    }
    columns.push_back({.name = "fitness", .type = ColumnType::FLOATING});

    Gem::Dietrich::GDataLog layout = this->plotLayout_(canvas_label_, 1, 1);
    // The figure has one pad and one title: the canvas label is the title of the pad
    layout.setShowCanvasLabel(false);
    landscape_sink_ = nullptr; // the stream declared below replaces the one that owns it
    Detail::GLandscapePlotSink *landscape = nullptr;
    std::unique_ptr<Gem::Common::Record::GSink> plot;
    switch(this->nProfileVars()) {
    case 1: {
        GPlotSpec spec(PlotKind::GRAPH_2D);
        spec.plot_mode = Gem::Dietrich::GraphPlotMode::CURVE;
        spec.name = "Fitness as a function of a parameter value";
        spec.pad_title = canvas_label_;
        spec.x_label = names[0];
        spec.y_label = "Fitness";
        spec.columns = {names[0], "fitness"};
        layout.setSortByFirstColumn(layout.declareSeries(spec), true);
        plot = std::make_unique<Gem::Dietrich::GPlotSink>(std::move(layout));
    } break;

    case 2: {
        GPlotSpec spec(PlotKind::GRAPH_3D);
        spec.name = "Fitness as a function of parameter values";
        spec.pad_title = canvas_label_;
        spec.x_label = names[0];
        spec.y_label = names[1];
        spec.z_label = "Fitness";
        spec.columns = {names[0], names[1], "fitness"};
        if(not with_landscape) {
            layout.declareSeries(spec);
            plot = std::make_unique<Gem::Dietrich::GPlotSink>(std::move(layout));
        }
        else {
            // The objective function as a heat map on the floor, without its surface; the
            // evaluated candidates above it, their shadows on the map. The pad has a legend,
            // so each text is shown once: the pad's title is the canvas label, the map's
            // legend entry says what the map is. The map is no column of the stream: the
            // landscape sink fills it at the end.
            GPlotSpec map = spec;
            map.name = "fitness landscape";
            map.projection = Gem::Dietrich::SurfaceProjection::FLOOR;
            map.surface = false;
            map.columns = {"landscape_x", "landscape_y", "landscape_fitness"};
            auto const map_id = layout.declareSeries(map);
            GPlotSpec points(PlotKind::GRAPH_3D);
            points.name = "evaluated candidates";
            points.columns = {names[0], names[1], "fitness"};
            points.floor_shadow = true;
            layout.overlaySeries(map_id, points);
            auto sink = std::make_unique<Detail::GLandscapePlotSink>(std::move(layout), map_id);
            landscape = sink.get();
            plot = std::move(sink);
        }
    } break;

    case 3: {
        GPlotSpec spec(PlotKind::GRAPH_4D);
        spec.name = "Fitness (color-coded) as a function of parameter values";
        spec.pad_title = canvas_label_;
        spec.x_label = names[0];
        spec.y_label = names[1];
        spec.z_label = names[2];
        spec.columns = {names[0], names[1], names[2], "fitness"};
        layout.declareSeries(spec);
        plot = std::make_unique<Gem::Dietrich::GPlotSink>(std::move(layout));
    } break;

    default:
        GEM_LOGGER << "NOTE: In GProgressPlotMonitor::observe_(InfoMode::INIT):" << '\n'
                   << this->nProfileVars() << " profiled variables can not be drawn; the stream \""
                   << this->streamName() << "\" records them without a plot." << '\n'
                   << GEM_LOGGING;
        break;
    }

    auto sinks = Gem::Common::Record::sinkList(std::make_unique<Gem::Common::Record::GCsvSink>());
    if(plot) {
        sinks.push_back(std::move(plot));
    }
    stream_.declare(this->streamName(), std::move(columns), algorithm, std::move(sinks));
    landscape_sink_ = landscape; // only now: a refused declaration destroys the sinks it was given
}

/******************************************************************************/
/**
 * @brief Samples the objective function on the landscape grid.
 *
 * A copy of the best candidate is evaluated at every grid point, with the two profiled variables
 * set to the grid values and all other parameters left as they are; the evaluation is made here,
 * locally, not through the consumer. A point without a value is left out: the picture must not end a
 * run that has its result.
 *
 * @param algorithm The optimization algorithm whose best candidate the landscape is a slice through
 * @return The grid points (x, y, fitness); none if there is no best candidate yet
 */
std::vector<std::array<double, 3>>
GProgressPlotMonitor::scanLandscape_(OA::GOptimizationAlgorithmBase const &algorithm) const {
    std::vector<std::array<double, 3>> grid;
    std::unique_ptr<Genome::GGenome> probe;
    algorithm.visitBestGlobalIndividuals([&probe](Genome::GGenome const &best) {
        probe = best.clone<Genome::GGenome>();
        return false; // the best only
    });
    if(not probe) {
        return grid;
    }
    probe->resetPersonality();   // the probe is evaluated here, outside the algorithm
    probe->clearPostProcessor(); // the map shows the function, not what a post-processor finds

    // declareStream_() has checked that both parameters exist and that their ranges are not empty. The
    // points sit at the centres of n x n cells, so none lies on the excluded upper boundary of a
    // half-open parameter range.
    auto values = probe->parameterValues<double>();
    const std::size_t ix = fp_prof_var_vec_[0].index;
    const std::size_t iy = fp_prof_var_vec_[1].index;
    const auto bounds = probe->bounds<double>();
    const auto [x_lo, x_hi] = landscapeRange(fp_prof_var_vec_[0], bounds.at(ix));
    const auto [y_lo, y_hi] = landscapeRange(fp_prof_var_vec_[1], bounds.at(iy));
    const auto n = static_cast<double>(landscape_resolution_);
    grid.reserve(landscape_resolution_ * landscape_resolution_);
    std::size_t n_without_value = 0;
    for(std::size_t i = 0; i < landscape_resolution_; ++i) {
        const double x = x_lo + (x_hi - x_lo) * (static_cast<double>(i) + 0.5) / n;
        for(std::size_t j = 0; j < landscape_resolution_; ++j) {
            const double y = y_lo + (y_hi - y_lo) * (static_cast<double>(j) + 0.5) / n;
            values[ix] = x;
            values[iy] = y;
            probe->setParameterValues<double>(values);
            try {
                probe->process();
            }
            catch(Gem::Courtier::GProcessingException const &) {
                ++n_without_value;
                continue;
            }
            const double f = OA::GMonitorBase::use_raw_evaluation_ ? probe->rawFitness(0)
                                                                   : probe->transformedFitness(0);
            grid.push_back({x, y, f});
        }
    }
    if(n_without_value > 0) {
        GEM_LOGGER << "The landscape of the stream \"" << this->streamName() << "\" leaves out "
                   << n_without_value << " of " << landscape_resolution_ * landscape_resolution_
                   << " grid points, whose evaluation failed" << '\n'
                   << GEM_WARNING;
    }
    return grid;
}

/******************************************************************************/
/**
 * @brief Records one individual's profiled variables and its primary fitness, applying the
 * validity and boundary filters. One without a value (a gap of a parameter scan) is not recorded.
 *
 * @param algorithm The algorithm, for the name and the iteration of the row
 * @param ind The individual whose profiled variables are recorded
 */
void GProgressPlotMonitor::logIndividual_(
    OA::GOptimizationAlgorithmBase const &algorithm,
    Genome::GGenome const &ind
) {
    if(not ind.is_processed() || (monitor_valid_only_ && not ind.isValid())) {
        return;
    }

    // Read the profiled values; with the boundary filter on, an individual outside any
    // observed window is not recorded at all.
    Gem::Common::Record::GRow row = stream_.row(algorithm);
    // Once per individual, and only for a profile: a genome need not have double parameters
    const auto values =
        fp_prof_var_vec_.empty() ? std::vector<double>{} : ind.GGenome::parameterValues<double>();
    for(auto const &spec : fp_prof_var_vec_) {
        const auto v = values.at(spec.index);
        if(observe_boundaries_ && (v < spec.lower_boundary || v > spec.upper_boundary)) {
            return;
        }
        row.emplace_back(v);
    }
    row.emplace_back(
        OA::GMonitorBase::use_raw_evaluation_ ? ind.rawFitness(0) : ind.transformedFitness(0)
    );
    stream_.append(std::move(row));
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

/**
 * @brief A monitor of every solution into the stream "all_solutions"
 */
GAllSolutionsMonitor::GAllSolutionsMonitor()
  : Gem::Common::GReflectiveInterfaceT<GAllSolutionsMonitor, GRecordingMonitor>("all_solutions") {
}

/******************************************************************************/
/**
 * @brief Initialization with fitness thresholds: only solutions at least as good are recorded
 *
 * @param fitness_thresholds One threshold per evaluation criterion (see setFitnessThresholds())
 */
GAllSolutionsMonitor::GAllSolutionsMonitor(std::vector<double> fitness_thresholds)
  : GAllSolutionsMonitor() {
    fitness_thresholds_ = std::move(fitness_thresholds);
}

/******************************************************************************/
/**
 * @brief Sets the fitness thresholds: with thresholds, only a solution at least as good as them in
 * every evaluation criterion is recorded (as the individual's maximization mode says), raw fitness;
 * an individual that was not evaluated is not, nor is it as part of the initial population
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
bool GAllSolutionsMonitor::showValidity() const {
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
bool GAllSolutionsMonitor::fitnessOnly() const {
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
    using Gem::Common::Record::ColumnType;
    std::vector<Gem::Common::Record::GColumn> columns;
    columns.push_back({.name = "individual", .type = ColumnType::UNSIGNED});
    auto const &first = algorithm.individualAs<Genome::GGenome>(0);
    std::size_t k = 0;
    // The values are read as recordPopulation_() reads them, so the columns are theirs
    auto const add = [&columns, &k, &first]<typename T>(std::type_identity<T>, ColumnType type) {
        if(first.template countParameters<T>() == 0) {
            return; // the genome has no parameters of this type
        }
        auto const values = first.template parameterValues<T>();
        for(std::size_t i = 0; i < values.size(); ++i, ++k) {
            columns.push_back({.name = "var" + Gem::Common::to_string(k), .type = type});
        }
    };
    if(not fitness_only_) {
        add(std::type_identity<double>{}, ColumnType::FLOATING);
        add(std::type_identity<float>{}, ColumnType::FLOATING);
        add(std::type_identity<std::int32_t>{}, ColumnType::INTEGER);
        add(std::type_identity<bool>{}, ColumnType::BOOLEAN);
    }
    for(std::size_t i = 0; i < first.numberOfResults(); ++i) {
        columns.push_back(
            {.name = "fitness_" + Gem::Common::to_string(i), .type = ColumnType::FLOATING}
        );
    }
    if(show_validity_ && not fitness_only_) {
        columns.push_back({.name = "valid", .type = ColumnType::BOOLEAN});
    }
    stream_.declare(this->streamName(), std::move(columns), algorithm);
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
        auto const &ind = algorithm.individualAs<Genome::GGenome>(pos);

        // An individual that was not evaluated has no fitness that could pass a threshold
        if(fitness_thresholds_ &&
           not(ind.is_processed() && ind.isGoodEnough(*fitness_thresholds_))) {
            continue;
        }

        Gem::Common::Record::GRow row = stream_.row(algorithm);
        row.emplace_back(static_cast<std::uint64_t>(pos));
        auto const add = [&row, &ind]<typename T>(std::type_identity<T>) {
            if(ind.template countParameters<T>() == 0) {
                return; // the genome has no parameters of this type
            }
            auto const values = ind.template parameterValues<T>();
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
        const bool processed = ind.is_processed();
        for(std::size_t i = 0; i < ind.numberOfResults(); ++i) {
            if(not processed) {
                row.emplace_back(std::numeric_limits<double>::quiet_NaN());
            }
            else {
                row.emplace_back(use_raw_fitness_ ? ind.rawFitness(i) : ind.transformedFitness(i));
            }
        }
        if(show_validity_ && not fitness_only_) {
            row.emplace_back(processed && ind.isValid());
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
 * @brief A monitor of all individuals into the stream "n_adaptions"
 */
GNAdaptionsMonitor::GNAdaptionsMonitor()
  : Gem::Common::GReflectiveInterfaceT<GNAdaptionsMonitor, GPlottingMonitor>(
        "n_adaptions",
        1200,
        1600
    ) {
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
bool GNAdaptionsMonitor::monitorBestOnly() const {
    return monitor_best_only_;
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
    using Gem::Common::Record::ColumnType;
    using Gem::Dietrich::GPlotSpec;
    using Gem::Dietrich::PlotKind;

    switch(when) {
    case Gem::Geneva::InfoMode::INIT:
        if(not stream_.isOpen()) {
            std::vector<Gem::Common::Record::GColumn> columns;
            columns.push_back({.name = "individual", .type = ColumnType::UNSIGNED});
            columns.push_back({.name = "n_adaptions", .type = ColumnType::UNSIGNED});
            columns.push_back({.name = "best_fitness", .type = ColumnType::FLOATING});

            Gem::Dietrich::GDataLog layout =
                this->plotLayout_("Number of adaptions per iteration", 1, 2);
            GPlotSpec spec(monitor_best_only_ ? PlotKind::GRAPH_2D : PlotKind::HIST_2D);
            spec.x_label = "Iteration";
            spec.y_label = "Number of parameter adaptions";
            spec.columns = {"chain_iteration", "n_adaptions"};
            if(monitor_best_only_) {
                spec.plot_mode = Gem::Dietrich::GraphPlotMode::CURVE;
            }
            else { // one bin per recorded iteration and per number of adaptions (GPlotSink)
                spec.drawing_args = "BOX";
            }
            layout.declareSeries(spec);
            GPlotSpec fitness_spec(PlotKind::GRAPH_2D);
            fitness_spec.plot_mode = Gem::Dietrich::GraphPlotMode::CURVE;
            fitness_spec.x_label = "Iteration";
            fitness_spec.y_label = "Fitness";
            fitness_spec.columns = {"chain_iteration", "best_fitness"};
            layout.declareSeries(fitness_spec);

            stream_.declare(
                this->streamName(),
                std::move(columns),
                algorithm,
                Gem::Common::Record::sinkList(
                    std::make_unique<Gem::Common::Record::GCsvSink>(),
                    std::make_unique<Gem::Dietrich::GPlotSink>(std::move(layout))
                )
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
        row.emplace_back(static_cast<std::uint64_t>(ind.nAdaptions()));
        row.emplace_back(best.rawFitness(0));
        stream_.append(std::move(row));
    };
    if(monitor_best_only_) {
        record(0, best);
    }
    else {
        for(std::size_t pos = 0; pos < algorithm.size(); pos++) {
            record(pos, algorithm.individualAs<Genome::GGenome>(pos));
        }
    }
}

// load_(), compare_(), name_() and clone_() for GNAdaptionsMonitor are generated by
// Gem::Common::GReflectiveInterfaceT.

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief A monitor of the double channel, into the stream "adaptor_properties"
 */
GAdaptorPropertyMonitor::GAdaptorPropertyMonitor()
  : Gem::Common::GReflectiveInterfaceT<GAdaptorPropertyMonitor, GPlottingMonitor>(
        "adaptor_properties",
        1200,
        1600
    ) {
}

/******************************************************************************/
/**
 * @brief A monitor of the given channel
 *
 * @param channel The value channel whose sigmas are recorded; the bool channel is refused
 */
GAdaptorPropertyMonitor::GAdaptorPropertyMonitor(Genome::ChannelTag channel)
  : GAdaptorPropertyMonitor() {
    this->setChannel(channel);
}

/******************************************************************************/
/**
 * @brief Sets the value channel whose sigmas are recorded
 *
 * @param channel The channel: double, float or int32 (the bool channel has no Gauss adaption, and
 * is refused)
 */
void GAdaptorPropertyMonitor::setChannel(Genome::ChannelTag channel) {
    Gem::Common::checkThat(
        channel != Genome::ChannelTag::BOOL,
        "GAdaptorPropertyMonitor: the bool channel has no Gauss adaption, and so no sigma"
    );
    channel_ = channel;
}

/******************************************************************************/
/**
 * @brief The value channel whose sigmas are recorded
 *
 * @return The channel
 */
Genome::ChannelTag GAdaptorPropertyMonitor::channel() const {
    return channel_;
}

/******************************************************************************/
/**
 * @brief Sets whether only the best individual is monitored
 *
 * @param monitor_best_only If true, only the best individual of the population is monitored
 */
void GAdaptorPropertyMonitor::setMonitorBestOnly(bool monitor_best_only) {
    monitor_best_only_ = monitor_best_only;
}

/******************************************************************************/
/**
 * @brief Whether only the best individual is monitored
 *
 * @return true if only the best individual is monitored, false otherwise
 */
bool GAdaptorPropertyMonitor::monitorBestOnly() const {
    return monitor_best_only_;
}

/******************************************************************************/
/**
 * @brief Declares the stream and its plot at the first INIT and records the sigmas at ITERATION
 *
 * @param when The stage of the information cycle (INIT, ITERATION or END)
 * @param algorithm The optimization algorithm whose state is being monitored
 */
void GAdaptorPropertyMonitor::observe_(
    InfoMode when,
    OA::GOptimizationAlgorithmBase const &algorithm
) {
    switch(when) {
    case Gem::Geneva::InfoMode::INIT:
        if(not stream_.isOpen()) {
            this->declareStream_(algorithm);
        }
        break;

    case Gem::Geneva::InfoMode::ITERATION:
        this->recordSigmas_(algorithm);
        break;

    case Gem::Geneva::InfoMode::END:
        break;
    };
}

/******************************************************************************/
/**
 * @brief Declares the stream: a CSV file and the plot (a histogram of sigma over the iterations
 * beside the best fitness)
 *
 * @param algorithm The algorithm, for the resume of its run
 */
void GAdaptorPropertyMonitor::declareStream_(OA::GOptimizationAlgorithmBase const &algorithm) {
    using Gem::Common::Record::ColumnType;
    using Gem::Dietrich::GPlotSpec;
    using Gem::Dietrich::PlotKind;

    std::vector<Gem::Common::Record::GColumn> columns;
    columns.push_back({.name = "sigma", .type = ColumnType::FLOATING});
    columns.push_back({.name = "best_fitness", .type = ColumnType::FLOATING});

    Gem::Dietrich::GDataLog layout = this->plotLayout_("Adaptor properties", 1, 2);
    GPlotSpec spec(PlotKind::HIST_2D);
    spec.x_label = "Iteration";
    spec.y_label = std::format("Sigma of the {} channel", channelName(channel_));
    spec.drawing_args = "BOX";
    spec.columns = {"chain_iteration", "sigma"};
    spec.n_bins_y = 100; // the x axis: one bin per recorded iteration (GPlotSink)
    layout.declareSeries(spec);
    GPlotSpec fitness_spec(PlotKind::GRAPH_2D);
    fitness_spec.plot_mode = Gem::Dietrich::GraphPlotMode::CURVE;
    fitness_spec.x_label = "Iteration";
    fitness_spec.y_label = "Fitness";
    fitness_spec.columns = {"chain_iteration", "best_fitness"};
    layout.declareSeries(fitness_spec);

    stream_.declare(
        this->streamName(),
        std::move(columns),
        algorithm,
        Gem::Common::Record::sinkList(
            std::make_unique<Gem::Common::Record::GCsvSink>(),
            std::make_unique<Gem::Dietrich::GPlotSink>(std::move(layout))
        )
    );
}

/******************************************************************************/
/**
 * @brief Records the sigmas of the best individual or of all individuals.
 *
 * The per-group adaption state is OA-owned scratch carried on each individual and read through
 * readAdaptionSigmas(). The "best only" path records the evolved sigmas of the globally best
 * individual, read from its entry in the algorithm's archive, which carries its scratch. The "all
 * individuals" path reads the evolved sigmas of every individual of the population. Both record
 * the best fitness beside them. A non-adapting algorithm has no adaption config, and nothing is
 * recorded.
 *
 * @param algorithm The algorithm
 */
void GAdaptorPropertyMonitor::recordSigmas_(OA::GOptimizationAlgorithmBase const &algorithm) {
    std::optional<double> best_fitness;
    algorithm.visitBestGlobalIndividuals([&best_fitness](Genome::GGenome const &best) {
        best_fitness = best.rawFitness(0);
        return false; // the best only
    });
    OA::GAdaptionConfig const *const cfg_ptr = algorithm.adaptionConfig();
    if(cfg_ptr == nullptr || not best_fitness) {
        return;
    }
    auto const record = [&](Genome::GGenome const &ind) {
        for(double const sigma : OA::readAdaptionSigmas(ind.scratch(), *cfg_ptr, channel_)) {
            Gem::Common::Record::GRow row = stream_.row(algorithm);
            row.emplace_back(sigma);
            row.emplace_back(*best_fitness);
            stream_.append(std::move(row));
        }
    };
    if(monitor_best_only_) {
        algorithm.visitBestGlobalIndividuals([&](Genome::GGenome const &best) {
            record(best);
            return false; // the best only
        });
    }
    else {
        for(const auto &slot : algorithm) {
            record(*slot);
        }
    }
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

/**
 * @brief A monitor into the stream "processing_times"
 */
GProcessingTimesMonitor::GProcessingTimesMonitor()
  : Gem::Common::GReflectiveInterfaceT<GProcessingTimesMonitor, GPlottingMonitor>(
        "processing_times",
        1600,
        1200
    ) {
}

/******************************************************************************/
/**
 * @brief Initialization with histogram bin counts
 *
 * @param n_bins_x The number of histogram bins in x-direction; 0 is refused (setNBinsX())
 * @param n_bins_y The number of histogram bins in y-direction (used for the 2D histograms); 0 is
 *        refused (setNBinsY())
 */
GProcessingTimesMonitor::GProcessingTimesMonitor(std::size_t n_bins_x, std::size_t n_bins_y)
  : GProcessingTimesMonitor() {
    this->setNBinsX(n_bins_x);
    this->setNBinsY(n_bins_y);
}

/******************************************************************************/
/**
 * @brief Sets the number of bins for the processing times histograms in x-direction
 *
 * @param n_bins_x The number of histogram bins in x-direction; 0 is refused (a GException)
 */
void GProcessingTimesMonitor::setNBinsX(std::size_t n_bins_x) {
    if(n_bins_x == 0) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer() << "n_bins_x is set to 0" << '\n'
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
std::size_t GProcessingTimesMonitor::nBinsX() const {
    return n_bins_x_;
}

/******************************************************************************/
/**
 * @brief Sets the number of bins for the processing times histograms in y-direction
 *
 * @param n_bins_y The number of histogram bins in y-direction; 0 is refused (a GException)
 */
void GProcessingTimesMonitor::setNBinsY(std::size_t n_bins_y) {
    if(n_bins_y == 0) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer() << "n_bins_y is set to 0" << '\n'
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
std::size_t GProcessingTimesMonitor::nBinsY() const {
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
    using Gem::Common::Record::ColumnType;
    using Gem::Dietrich::GPlotSpec;
    using Gem::Dietrich::PlotKind;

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
            columns.push_back({.name = "individual", .type = ColumnType::UNSIGNED});
            for(auto const &time : TIMES) {
                columns.push_back({.name = time.column, .type = ColumnType::FLOATING});
            }

            // The four histograms in the top row, each time over the iterations in the bottom row
            Gem::Dietrich::GDataLog layout =
                this->plotLayout_("Timings for the processing steps of individuals", 4, 2);
            for(auto const &time : TIMES) {
                GPlotSpec spec(PlotKind::HIST_1D);
                spec.x_label = time.label;
                spec.y_label = "Number of Entries";
                spec.drawing_args = "hist";
                spec.columns = {time.column};
                spec.n_bins_x = n_bins_x_;
                layout.declareSeries(spec);
            }
            for(auto const &time : TIMES) {
                GPlotSpec spec(PlotKind::HIST_2D);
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
                this->streamName(),
                std::move(columns),
                algorithm,
                Gem::Common::Record::sinkList(
                    std::make_unique<Gem::Common::Record::GCsvSink>(),
                    std::make_unique<Gem::Dietrich::GPlotSink>(std::move(layout))
                )
            );
        }
        break;

    case Gem::Geneva::InfoMode::ITERATION:
        for(std::size_t pos = 0; pos < algorithm.size(); pos++) {
            auto const [pre, main, post] =
                algorithm.individualAs<Genome::GGenome>(pos).processingTimes();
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
