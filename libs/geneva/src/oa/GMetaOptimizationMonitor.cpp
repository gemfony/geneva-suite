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

#include "geneva/oa/GMetaOptimizationMonitor.hpp"

// Standard header files go here
#include <algorithm>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/record/GCsvSink.hpp"
#include "dietrich/plotting/GDataLog.hpp"
#include "dietrich/plotting/GPlotSink.hpp"
#include "geneva/Interface/GOptimizerIT.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GMetaOptimizationMonitor) // NOLINT

namespace Gem::Geneva {

/******************************************************************************/
namespace {
/** @brief The size of the canvas of the plot, in pixels */
constexpr std::uint32_t CANVAS_X = 1200;
constexpr std::uint32_t CANVAS_Y = 1400; ///< See CANVAS_X

/**
 * @brief The umbrella interface of a candidate, refused loudly if it has none
 * @param ind The candidate @return Its interface
 */
OA::GMetaUmbrellaI const &umbrellaOf(Genome::GGenome const &ind) {
    auto const *umbrella = dynamic_cast<OA::GMetaUmbrellaI const *>(&ind);
    Gem::Common::checkThat(
        umbrella != nullptr,
        "GMetaOptimizationMonitor follows umbrella-individuals of the meta-optimizer only (",
        ind.name(),
        " is none)"
    );
    return *umbrella;
}
} // namespace

/******************************************************************************/
/**
 * Sets the name of the stream, which also names its files ("<name>.csv", "<name>.C").
 *
 * @param stream_name The name of the stream
 */
void GMetaOptimizationMonitor::setStreamName(std::string stream_name) {
    stream_name_ = std::move(stream_name);
}

/******************************************************************************/
/**
 * The name of the stream.
 *
 * @return The name of the stream
 */
std::string GMetaOptimizationMonitor::getStreamName() const {
    return stream_name_;
}

/******************************************************************************/
/**
 * Sets how many of the best candidates of an iteration are recorded.
 *
 * @param n_best Their number (at least 1)
 */
void GMetaOptimizationMonitor::setNBest(std::size_t n_best) {
    Gem::Common::checkThat(n_best > 0, "GMetaOptimizationMonitor::setNBest(): 0 candidates");
    n_best_ = n_best;
}

/******************************************************************************/
/**
 * How many of the best candidates of an iteration are recorded.
 *
 * @return Their number
 */
std::size_t GMetaOptimizationMonitor::getNBest() const {
    return n_best_;
}

/******************************************************************************/
/**
 * INIT declares the stream, unless it is open: the columns rank, fitness and one per knob of the
 * first candidate, and a plot of each over the iterations. ITERATION appends one row per best
 * candidate of the iteration, best first.
 *
 * @param when The stage of the information cycle
 * @param algorithm The algorithm, queried for the best candidates of the iteration
 */
void GMetaOptimizationMonitor::observe_(
    InfoMode when,
    OA::GOptimizationAlgorithmBase const &algorithm
) {
    using Gem::Common::Record::columnType;
    using Gem::Common::Record::GColumn;

    switch(when) {
    case Gem::Geneva::InfoMode::INIT: {
        if(stream_.isOpen() or algorithm.empty()) {
            break;
        }
        std::vector<GColumn> columns{
            {.name = "rank", .type = columnType::UNSIGNED},
            {.name = "fitness", .type = columnType::FLOATING}
        };
        for(auto const &[name, value] :
            umbrellaOf(*algorithm.individual_cast<Genome::GGenome>(0)).knobs()) {
            columns.push_back({.name = name, .type = columnType::FLOATING});
        }

        // One graph per column after the rank, two per row of the canvas
        std::size_t const n_graphs = columns.size() - 1;
        Gem::Dietrich::GDataLog layout("Progress information", 2, (n_graphs + 1) / 2);
        layout.setCanvasDimensions(CANVAS_X, CANVAS_Y);
        for(std::size_t i = 1; i < columns.size(); ++i) {
            Gem::Dietrich::GPlotSpec spec(Gem::Dietrich::plotKind::graph_2d);
            spec.plot_mode = n_best_ > 1 ? Gem::Dietrich::graphPlotMode::SCATTER
                                         : Gem::Dietrich::graphPlotMode::CURVE;
            spec.name = i == 1 ? std::string("Best result as a function of the iteration")
                               : columns[i].name + " as a function of the iteration";
            spec.x_label = "Iteration";
            spec.y_label = i == 1 ? std::string("Result (lower is better)") : columns[i].name;
            spec.columns = {"chain_iteration", columns[i].name};
            layout.declareSeries(spec);
        }
        stream_.declare(
            stream_name_,
            std::move(columns),
            algorithm,
            {std::make_shared<Gem::Common::Record::GCsvSink>(),
             std::make_shared<Gem::Dietrich::GPlotSink>(std::move(layout))}
        );
    } break;

    case Gem::Geneva::InfoMode::ITERATION: {
        // A meta-iteration that was dropped before anything was evaluated has no best candidates
        if(algorithm.empty() or not algorithm.individual_cast<Genome::GGenome>(0)->is_processed()) {
            break;
        }
        std::size_t rank = 0;
        algorithm.visitBestIterationIndividuals([&](Genome::GGenome const &best) {
            if(rank >= n_best_) {
                return false;
            }
            Gem::Common::Record::GRow row = stream_.row(algorithm);
            row.emplace_back(static_cast<std::uint64_t>(rank));
            row.emplace_back(best.rawFitness(0));
            for(auto const &[name, value] : umbrellaOf(best).knobs()) {
                row.emplace_back(value);
            }
            stream_.append(std::move(row));
            return ++rank < n_best_;
        });
    } break;

    case Gem::Geneva::InfoMode::END:
        break;
    }
}

/******************************************************************************/

} /* namespace Gem::Geneva */
