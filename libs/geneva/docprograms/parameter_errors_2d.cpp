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
 * The parameter errors of a fit, drawn by dietrich around the best solution.
 *
 * A decay A exp(-t / tau) is fitted to eight measurements drawn once with a fixed seed: its chi^2 is
 * the objective, its two parameters are correlated, and with so few points chi^2 is not quite a
 * parabola. A conjugate gradient descent finds the minimum, and the error estimation ("errors", in
 * the mode MINOS) measures the errors there. One figure shows, in the plane of the two parameters:
 *
 *   - the landscape by its contours chi^2 = chi^2_min + k UP, k = 4 and 9,
 *   - the best fit as a black star,
 *   - the HESSE error ellipse: where the parabola of the measured covariance rises by UP,
 *   - the true contour chi^2 = chi^2_min + UP; every contour is found from values of chi^2 by
 *     bisection along rays from the best fit,
 *   - the MINOS intervals of A and of tau as lines through the best fit.
 *
 * The ellipse and the contour differ where chi^2 is not a parabola; the MINOS bounds are the extremes
 * of the contour along each axis, which the program checks for A.
 *
 * The programme writes a ROOT macro, parameter-errors-2d.C; the manual's `make figures` target
 * renders it. It is registered as a test.
 *
 * NOTE on reproducibility: the data are drawn with a fixed seed of the standard library's engine and
 * the descent starts from a fixed point, so a rerun draws the same figure up to the last digits of
 * the minimum.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <numbers>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/GGlobalDefines.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "dietrich/plotting/GDataLog.hpp"
#include "geneva/GGenevaInitializer.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp"

using namespace Gem::Geneva;
using namespace Gem::Dietrich;

namespace {

/// The error definition: chi^2 rises by 1 at one standard deviation
constexpr double UP = 1.;
/// The points of the ellipse and the rays of the contours
constexpr std::size_t N_ANGLES = 1440;

/**
 * @brief Eight measurements of A exp(-t / tau) with A = 10, tau = 2 at t = 0.5, 1, ..., 4, each with
 * the error 0.6, drawn once with a fixed seed @return The times and the values
 */
const std::vector<std::pair<double, double>> &measurements() {
    static const std::vector<std::pair<double, double>> POINTS = [] {
        // The same data in every run: a fixed seed
        // NOLINTNEXTLINE(bugprone-random-generator-seed)
        std::mt19937 engine(7);
        std::normal_distribution<double> noise(0., 0.6);
        std::vector<std::pair<double, double>> v;
        for(std::size_t i = 1; i <= 8; ++i) {
            const double t = 0.5 * static_cast<double>(i);
            v.emplace_back(t, (10. * std::exp(-t / 2.)) + noise(engine));
        }
        return v;
    }();
    return POINTS;
}

/**
 * @brief chi^2 of the decay at (A, tau)
 * @param amplitude A @param tau tau @return chi^2
 */
double chi2(double amplitude, double tau) {
    double sum = 0.;
    for(const auto &[t, y] : measurements()) {
        const double r = (y - (amplitude * std::exp(-t / tau))) / 0.6;
        sum += r * r;
    }
    return sum;
}

/** The fit of the decay: chi^2 of A in [1, 20) and tau in [0.5, 6), started at (5, 1) */
class GDecayFit2D final : public Genome::GGenomeT<GDecayFit2D> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GDecayFit2D";

    GDecayFit2D() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{.lower = 1., .upper = 20.}).init(5.);
        b.add<double>(1, Genome::Bounds{.lower = 0.5, .upper = 6.}).init(1.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [amplitude, tau] = this->parameterValues<double, 2>();
        return {chi2(amplitude, tau)};
    }
};

/**
 * @brief The point along a direction from the best fit at which chi^2 reaches chi^2_min + rise, by
 * bisection of chi^2 itself
 * @param e The estimate @param dir The direction (unit length in units of the errors)
 * @param rise The rise of chi^2 above its minimum
 * @return The point of the contour
 */
std::array<double, 2>
contourPoint(const OA::GHesseErrorResult &e, const std::array<double, 2> &dir, double rise) {
    const double target = e.f_min + rise;
    const auto at = [&](double r) {
        return std::array<double, 2>{
            e.parameters[0] + (r * dir[0] * e.parameter_errors[0]),
            e.parameters[1] + (r * dir[1] * e.parameter_errors[1])
        };
    };
    double inside = 0.;
    double outside = 1.;
    while(chi2(at(outside)[0], at(outside)[1]) < target) {
        inside = outside;
        outside *= 2.;
    }
    for(std::size_t it = 0; it < 60; ++it) {
        const double mid = 0.5 * (inside + outside);
        (chi2(at(mid)[0], at(mid)[1]) < target ? inside : outside) = mid;
    }
    return at(0.5 * (inside + outside));
}

} // anonymous namespace

/******************************************************************************/

// NOLINTNEXTLINE(readability-function-size) -- documentation program's main: a linear script of the fit and the figure it draws
int main() {
    GGenevaInitializer const gi;

    // One consumer per process (Invariant 5); a single thread is plenty for this fit.
    Gem::Courtier::buildConsumer<Genome::GGenome>(
        Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 1},
        consumerModules()
    );

    //! [errors-2d-chain]
    // The chain: a conjugate gradient descent finds the minimum of chi^2, the error estimation
    // measures the errors there -- MINOS, so that it gives the asymmetric intervals as well.
    auto const cgd = std::make_shared<OA::GConjugateGradientDescent>();
    cgd->settings().max_iterations = 2000;
    cgd->settings().report_interval = 0;
    auto const errors = std::make_shared<OA::GErrorEstimation>();
    errors->settings().mode = OA::ErrorEstimationMode::MINOS;
    errors->settings().error_definition = UP;
    errors->settings().report_interval = 0;
    errors->settings().result_file.reset(); // the figure is the output here

    GOptimizer go;
    go.push_back(std::make_shared<GDecayFit2D>());
    go.addAlgorithm(cgd);
    go.addAlgorithm(errors);
    go.optimize();
    const OA::GHesseErrorResult &e = errors->errorEstimate();
    //! [errors-2d-chain]
    if(not e.covariance_valid || not e.minos_valid || e.minimum_not_reached) {
        std::cerr << "parameter_errors_2d: the estimate is not valid: " << e.problem << '\n';
        return 1;
    }
    const double a = e.parameters[0];
    const double tau = e.parameters[1];
    const double sa = e.parameter_errors[0];
    const double st = e.parameter_errors[1];

    // ---------------------------------------------------------------------------------------
    // The figure: one pad in the plane of the two parameters. The landscape is drawn by its
    // contours chi^2 = chi^2_min + k UP for k = 1, 4 and 9 (one, two and three errors of a single
    // parameter), the outermost framing the pad; onto them go the HESSE ellipse, the MINOS intervals
    // and the best fit.
    const std::string title = "Errors of a fit: HESSE ellipse, contours, MINOS intervals";
    GDataLog log(title, 1, 1);
    log.setShowCanvasLabel(false);

    //! [errors-2d-figure]
    // A pad gives its graphs the colours of their places (blue, red, green, magenta, cyan, dark
    // blue): the places are chosen so that the two MINOS lines and the contour of the errors stand
    // apart from the contours of the landscape.
    const auto curve = [](std::string name, LineStyle style, std::uint32_t width) {
        GPlotSpec spec(PlotKind::GRAPH_2D);
        spec.name = std::move(name);
        spec.columns = {"x", "y"};
        spec.plot_mode = GraphPlotMode::CURVE;
        spec.line_style = style;
        spec.line_width = width;
        return spec;
    };
    GPlotSpec outer = curve("#Delta#chi^{2} = 9", LineStyle::STRAIGHT, 1);
    outer.pad_title = title;
    outer.x_label = "A";
    outer.y_label = "#tau";
    // The contours run from the top left to the bottom right and leave no corner free: the legend
    // gets a band of its own above them
    outer.legend = LegendPosition::TOP_RIGHT;
    outer.legend_room = true;
    // The best fit: a black star on the pad
    outer.markers.push_back(
        PlotMarker{
            .x = a,
            .y = tau,
            .shape = Marker::CLOSED_STAR,
            .colour = Color::BLACK,
            .size = 2.5
        }
    );
    const auto outer_id = log.declareSeries(outer);
    const auto overlay = [&log, outer_id](GPlotSpec spec) {
        spec.drawing_args = "L,same";
        return log.overlaySeries(outer_id, std::move(spec));
    };
    const auto minos_a_id = overlay(curve("MINOS interval of A", LineStyle::STRAIGHT, 4));
    const auto contour_id =
        overlay(curve("#Delta#chi^{2} = UP: the true contour", LineStyle::STRAIGHT, 3));
    const auto minos_tau_id = overlay(curve("MINOS interval of #tau", LineStyle::STRAIGHT, 4));
    const auto ellipse_id =
        overlay(curve("HESSE: the covariance ellipse", LineStyle::SHORT_DASHED, 3));
    const auto middle_id = overlay(curve("#Delta#chi^{2} = 4", LineStyle::STRAIGHT, 1));
    //! [errors-2d-figure]

    for(std::size_t k = 0; k <= N_ANGLES; ++k) {
        const double phi =
            2. * std::numbers::pi * static_cast<double>(k) / static_cast<double>(N_ANGLES);
        const std::array<double, 2> dir{std::cos(phi), std::sin(phi)};
        const auto p9 = contourPoint(e, dir, 9. * UP);
        const auto p4 = contourPoint(e, dir, 4. * UP);
        log.append(outer_id, p9[0], p9[1]);
        log.append(middle_id, p4[0], p4[1]);
    }

    //! [errors-2d-ellipse]
    // The HESSE ellipse: the points x with (x - x_min)^T V^-1 (x - x_min) = 1, i.e. x_min + L c
    // for the unit circle c and the Cholesky factor L of the covariance V (V = L L^T) -- where the
    // parabola of the measured curvature rises by UP.
    const double v00 = e.covariance[0][0];
    const double v01 = e.covariance[0][1];
    const double v11 = e.covariance[1][1];
    const double l00 = std::sqrt(v00);
    const double l10 = v01 / l00;
    const double l11 = std::sqrt(v11 - (l10 * l10));
    for(std::size_t k = 0; k <= N_ANGLES; ++k) {
        const double phi =
            2. * std::numbers::pi * static_cast<double>(k) / static_cast<double>(N_ANGLES);
        const double c0 = std::cos(phi);
        const double c1 = std::sin(phi);
        log.append(ellipse_id, a + (l00 * c0), tau + (l10 * c0) + (l11 * c1));
    }
    //! [errors-2d-ellipse]

    //! [errors-2d-contour]
    // The true contour: along each ray from the best fit, where chi^2 itself reaches chi^2_min + UP
    double contour_max_a = a;
    double contour_min_a = a;
    for(std::size_t k = 0; k <= N_ANGLES; ++k) {
        const double phi =
            2. * std::numbers::pi * static_cast<double>(k) / static_cast<double>(N_ANGLES);
        const auto p = contourPoint(e, {std::cos(phi), std::sin(phi)}, UP);
        log.append(contour_id, p[0], p[1]);
        contour_max_a = std::max(contour_max_a, p[0]);
        contour_min_a = std::min(contour_min_a, p[0]);
    }
    //! [errors-2d-contour]

    //! [errors-2d-minos]
    // The MINOS intervals: from the best fit down by minos_low and up by minos_high, along an axis
    log.append(minos_a_id, a - e.minos_low[0], tau);
    log.append(minos_a_id, a + e.minos_high[0], tau);
    log.append(minos_tau_id, a, tau - e.minos_low[1]);
    log.append(minos_tau_id, a, tau + e.minos_high[1]);
    //! [errors-2d-minos]

    log.writeToFile("parameter-errors-2d.C", PlotBackend::ROOT);

    std::cout << "parameter_errors_2d: A = " << a << " -" << e.minos_low[0] << " +"
              << e.minos_high[0] << " (HESSE " << sa << "), tau = " << tau << " -" << e.minos_low[1]
              << " +" << e.minos_high[1] << " (HESSE " << st << "), correlation " << v01 / (sa * st)
              << '\n'
              << "parameter_errors_2d: wrote parameter-errors-2d.C\n";

    // The MINOS bounds of A are the extremes of the contour along A (the profile of A reaches UP
    // where the contour is tangent to a line of constant A); the rays sample the contour every quarter degree,
    // so they find its extremes to a small part of an error.
    const bool high_ok = std::abs(contour_max_a - (a + e.minos_high[0])) < 0.01 * sa;
    const bool low_ok = std::abs(contour_min_a - (a - e.minos_low[0])) < 0.01 * sa;
    if(not high_ok || not low_ok) {
        std::cerr
            << "parameter_errors_2d: the MINOS bounds of A are not the extremes of the contour ("
            << contour_min_a << ", " << contour_max_a << ")\n";
        return 1;
    }
    return 0;
}
