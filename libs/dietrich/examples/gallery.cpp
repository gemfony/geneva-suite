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
 * @file gallery.cpp
 * @brief A 3x2 canvas exercising the data-driven plot kinds in one figure: a 2-d
 * curve, a 3-d helix, a 1-d histogram, a fixed-range 2-d histogram and its two
 * projections (GDataLog::declareProjection()). The
 * histogram data is drawn from the standard library's RNG. Rendered through the
 * three histogram-capable backends (ROOT, matplotlib, Octave). (Formula-driven
 * functions are shown separately in functions.cpp.)
 */

#include <cmath>
#include <iostream>
#include <random>
#include <span>

#include "dietrich/plotting/GDataLog.hpp"

using namespace Gem::Dietrich;

// NOLINTNEXTLINE(readability-function-size) -- single demo main assembling the six gallery pads (curve, helix, 1-d and 2-d histograms, two projections) and writing all three backend scripts
int main() {
    // A standard engine with a fixed seed: the figures are the same in every run
    std::mt19937 rng(20260623); // NOLINT(bugprone-random-generator-seed)
    std::normal_distribution<double> nd(0., 1.);

    GDataLog log("Dietrich gallery", 3, 2); // six pads, three per row

    // Pad 1: a 2-d curve (a damped sine).
    GPlotSpec curve(PlotKind::GRAPH_2D);
    curve.plot_mode = GraphPlotMode::CURVE;
    curve.name = "damped sine";
    curve.x_label = "x";
    curve.y_label = "exp(-x/5) sin(x)";
    curve.columns = {"x", "y"};
    const auto cid = log.declareSeries(curve);
    for(int i = 0; i <= 300; ++i) {
        const double x = 0.1 * static_cast<double>(i);
        log.append(cid, x, std::exp(-x / 5.) * std::sin(x));
    }

    // Pad 2: a 3-d helix.
    GPlotSpec helix(PlotKind::GRAPH_3D);
    helix.name = "helix";
    helix.x_label = "x";
    helix.y_label = "y";
    helix.z_label = "z";
    helix.columns = {"x", "y", "z"};
    const auto hid = log.declareSeries(helix);
    for(int i = 0; i <= 400; ++i) {
        const double t = 0.05 * static_cast<double>(i);
        log.append(hid, std::cos(t), std::sin(t), t);
    }

    // Pad 3: a 1-d histogram of N(0,1) samples (one value per row).
    GPlotSpec h1(PlotKind::HIST_1D);
    h1.name = "N(0,1) samples";
    h1.x_label = "value";
    h1.y_label = "count";
    h1.columns = {"value"};
    h1.n_bins_x = 40;
    h1.range_x = std::make_tuple(-4., 4.);
    const auto h1id = log.declareSeries(h1);
    for(int i = 0; i < 20000; ++i) {
        const double v = nd(rng);
        log.append(h1id, std::span<const double>(&v, 1));
    }

    // Pad 4: a fixed-range 2-d histogram of a 2-d Gaussian (drawn as boxes).
    GPlotSpec h2(PlotKind::HIST_2D);
    h2.name = "2-d Gaussian";
    h2.x_label = "x";
    h2.y_label = "y";
    h2.drawing_args = "BOX";
    h2.columns = {"x", "y"};
    h2.n_bins_x = 30;
    h2.n_bins_y = 30;
    h2.range_x = std::make_tuple(-4., 4.);
    h2.range_y = std::make_tuple(-4., 4.);
    const auto h2id = log.declareSeries(h2);
    for(int i = 0; i < 30000; ++i) {
        // Drawn one after the other: in which order the arguments of a call are evaluated is up to the compiler
        const double x = nd(rng);
        const double y = nd(rng);
        log.append(h2id, x, y);
    }

    // Pads 5 and 6: the 2-d Gaussian's columns counted one at a time, its two marginals.
    log.declareProjection(h2id, 0, 40);
    log.declareProjection(h2id, 1, 40);

    log.writeToFile("gallery.C", PlotBackend::ROOT);
    log.writeToFile("gallery.py", PlotBackend::MATPLOTLIB);
    log.writeToFile("gallery.m", PlotBackend::OCTAVE);

    std::cout << "gallery: wrote gallery.{C,py,m}\n";
    return 0;
}
