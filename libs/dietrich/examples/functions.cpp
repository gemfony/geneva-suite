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
 * @file functions.cpp
 * @brief Formula-driven function plots: a GDataLog whose series are functions.
 *
 * A series of kind FUNCTION_1D or FUNCTION_2D carries no sampled data -- its spec holds a formula
 * string and the range it is drawn over, and ROOT draws it as a TF1 / TF2. This demo also
 * illustrates a deliberate backend-capability boundary: functions are a ROOT-only feature; the
 * gnuplot / matplotlib / Octave backends render sampled data and reject a function with a clear
 * exception that points you to ROOT.
 */

#include <iostream>
#include <numbers>
#include <tuple>

#include "dietrich/plotting/GDataLog.hpp"

using namespace Gem::Dietrich;

int main() {
    //! [dietrich-functions]
    const std::tuple<double, double> rx(-std::numbers::pi, std::numbers::pi);
    const std::tuple<double, double> ry(-std::numbers::pi, std::numbers::pi);

    // A 1-d function (drawn as a ROOT TF1) ...
    GPlotSpec sinc(PlotKind::FUNCTION_1D);
    sinc.function = "sin(x)/x";
    sinc.range_x = rx;
    sinc.name = "sinc";
    sinc.x_label = "x";
    sinc.y_label = "sin(x)/x";

    // ... and a 2-d surface (a ROOT TF2, drawn with the "surf1" style).
    GPlotSpec surface(PlotKind::FUNCTION_2D);
    surface.function = "cos(x)*sin(y)";
    surface.range_x = rx;
    surface.range_y = ry;
    surface.name = "cos(x) sin(y)";
    surface.x_label = "x";
    surface.y_label = "y";
    surface.z_label = "z";
    surface.drawing_args = "surf1";

    // One pad per function; a function has no rows to append.
    GDataLog log("Analytic functions", 1, 2);
    log.declareSeries(sinc);
    log.declareSeries(surface);
    log.writeToFile("functions.C"); // the default (ROOT) backend
    //! [dietrich-functions]

    std::cout << "functions: wrote functions.C (functions are a ROOT-only capability;\n"
              << "           the gnuplot / matplotlib / Octave backends would reject them)\n";
    return 0;
}
