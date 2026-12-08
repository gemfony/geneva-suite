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
 * @file markers.cpp
 * @brief A marker with a label: a curve with its minimum marked.
 *
 * A marker is part of a series' description (GPlotSpec::markers): a point with a shape, a colour,
 * a size and an optional text beside it. It is drawn in the series' pad, after the data, and has
 * no legend entry. The same log is written to every backend.
 */

#include <iostream>

#include "dietrich/GPlotDesigner.hpp"

using namespace Gem::Dietrich;

int main() {
    // clang-format off
    //! [markers]
    GDataLog log("A curve and its minimum", 1, 1);

    GPlotSpec spec(PlotKind::GRAPH_2D);
    spec.plot_mode = GraphPlotMode::CURVE;
    spec.name = "f(x) = (x - 1)^2 + 0.5";
    spec.x_label = "x";
    spec.y_label = "f(x)";
    spec.columns = {"x", "y"};

    // The minimum, marked with a red star and labelled.
    spec.markers.push_back(PlotMarker{
        .x = 1., .y = 0.5, .shape = Marker::CLOSED_STAR, .colour = Color::RED, .size = 2.,
        .label = "minimum"
    });
    const auto id = log.declareSeries(spec);

    for(int i = 0; i <= 100; ++i) {
        const double x = -1. + 4. * static_cast<double>(i) / 100.;
        log.append(id, x, (x - 1.) * (x - 1.) + 0.5);
    }

    log.writeToFile("markers.C",   PlotBackend::ROOT);
    log.writeToFile("markers.gp",  PlotBackend::GNUPLOT);
    log.writeToFile("markers.py",  PlotBackend::MATPLOTLIB);
    log.writeToFile("markers.m",   PlotBackend::OCTAVE);
    log.writeToFile("markers.csv", PlotBackend::DATA);
    //! [markers]
    // clang-format on

    std::cout << "markers: wrote markers.{C,gp,py,m,csv}\n";
    return 0;
}
