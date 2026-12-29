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
 * the mode MINOS) measures the errors there, checks its quadratic model along the axes of the error
 * ellipse and computes the profile contours of the two parameters. One figure shows, in the plane of
 * the two parameters:
 *
 *   - the landscape by its contours chi^2 = chi^2_min + k UP, k = 4 and 9,
 *   - the best fit as a black star,
 *   - the true contour chi^2 = chi^2_min + UP,
 *   - the HESSE error ellipse: where the parabola of the measured covariance rises by UP,
 *   - the MINOS intervals of A and of tau as lines through the best fit.
 *
 * All three contours are the algorithm's (contour_pairs, levels 1, 4 and 9). The ellipse and the true
 * contour differ where chi^2 is not a parabola; the MINOS bounds are the extremes of the true contour
 * along each axis, and the ellipse check passes or fails as chi^2 at the ends of its axes says: the
 * program checks both.
 *
 * The programme writes a ROOT macro, parameter-errors-2d.C; the manual's `make figures` target
 * renders it. It is registered as a test.
 *
 * NOTE on reproducibility: the data are drawn with a fixed seed of the standard library's engine and
 * the descent starts from a fixed point, so a rerun draws the same figure up to the last digits of
 * the minimum.
 */

#include <algorithm>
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
/**
 * The points of each contour of the algorithm and of the drawn HESSE ellipse: every five degrees of the
 * ellipse. Not more: ROOT's PNG output starts the pattern of a dashed line anew on every segment, so a
 * dashed curve of many short segments looks solid there (its PDF output keeps the pattern)
 */
constexpr std::size_t N_ANGLES = 72;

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
    // The quadratic model is checked; the profile contours of (A, tau) at 1, 4 and 9 UP computed
    errors->settings().ellipse_check = true;
    errors->settings().contour_pairs = {"0,1"};
    errors->settings().contour_levels = {1., 4., 9.};
    errors->settings().contour_points = N_ANGLES;
    errors->settings().report_interval = 0;
    errors->settings().result_file.reset(); // the figure is the output here

    GOptimizer go;
    go.push_back(std::make_unique<GDecayFit2D>());
    go.addAlgorithm(cgd);
    go.addAlgorithm(errors);
    go.optimize();
    const OA::GHesseErrorResult &e = errors->errorEstimate();
    //! [errors-2d-chain]
    if(not e.covariance_valid || not e.minos_valid || e.minimum_not_reached ||
       e.contours.size() != 3) {
        std::cerr << "parameter_errors_2d: the estimate is not valid: " << e.problem << '\n';
        return 1;
    }
    for(const auto &c : e.contours) {
        for(const auto status : c.status) {
            if(status != OA::MinosStatus::CROSSED && status != OA::MinosStatus::AT_LIMIT) {
                std::cerr << "parameter_errors_2d: a point of the contour at " << c.level
                          << " UP was not found\n";
                return 1;
            }
        }
    }
    const double a = e.parameters[0];
    const double tau = e.parameters[1];
    const double sa = e.parameter_errors[0];
    const double st = e.parameter_errors[1];

    // ---------------------------------------------------------------------------------------
    // The figure: one pad in the plane of the two parameters. The landscape is drawn by the
    // algorithm's contours chi^2 = chi^2_min + k UP for k = 4 and 9 (two and three errors of a single
    // parameter), the outermost framing the pad; onto them go the true contour at UP, the HESSE
    // ellipse, the MINOS intervals and the best fit.
    const std::string title = "Errors of a fit: HESSE ellipse, contours, MINOS intervals";
    GDataLog log(title, 1, 1);
    log.setShowCanvasLabel(false);

    //! [errors-2d-figure]
    // Each curve has a colour of its own; the series are declared in the order of the legend
    const auto curve = [](std::string name, Color colour, LineStyle style, std::uint32_t width) {
        GPlotSpec spec(PlotKind::GRAPH_2D);
        spec.name = std::move(name);
        spec.columns = {"x", "y"};
        spec.plot_mode = GraphPlotMode::CURVE;
        spec.line_colour = colour;
        spec.line_style = style;
        spec.line_width = width;
        return spec;
    };
    GPlotSpec outer = curve("#Delta#chi^{2} = 9", Color::GREY, LineStyle::LONG_DASHED, 2);
    outer.drawing_args = "AL"; // a line without markers, as the overlays
    outer.pad_title = title;
    outer.x_label = "A";
    outer.y_label = "#tau";
    // The contours leave no corner of the frame free: the legend lies beside it
    outer.legend = LegendPosition::OUTSIDE_RIGHT;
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
    const auto middle_id =
        overlay(curve("#Delta#chi^{2} = 4", Color::GREY, LineStyle::STRAIGHT, 2));
    const auto contour_id = overlay(
        curve("#Delta#chi^{2} = UP: the true contour", Color::DARK_GREEN, LineStyle::STRAIGHT, 3)
    );
    const auto ellipse_id =
        overlay(curve("HESSE: the covariance ellipse", Color::ORANGE, LineStyle::SHORT_DASHED, 3));
    const auto minos_a_id =
        overlay(curve("MINOS interval of A", Color::RED, LineStyle::STRAIGHT, 4));
    const auto minos_tau_id =
        overlay(curve("MINOS interval of #tau", Color::BLUE, LineStyle::STRAIGHT, 4));
    //! [errors-2d-figure]

    //! [errors-2d-contour]
    // The contours of the algorithm, in the order of their levels (1, 4, 9 UP), each closed: at
    // every point the other parameters are minimized again (with two parameters, there are none)
    const auto draw = [&log](const OA::ParameterContour &c, auto id) {
        for(std::size_t k = 0; k < c.first_values.size(); ++k) {
            log.append(id, c.first_values[k], c.second_values[k]);
        }
    };
    const OA::ParameterContour &contour = e.contours[0];
    draw(contour, contour_id);
    draw(e.contours[1], middle_id);
    draw(e.contours[2], outer_id);
    //! [errors-2d-contour]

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

    //! [errors-2d-minos]
    // The MINOS intervals: from the best fit down by minos_error_low and up by minos_error_high,
    // along an axis
    log.append(minos_a_id, a - e.minos_error_low[0], tau);
    log.append(minos_a_id, a + e.minos_error_high[0], tau);
    log.append(minos_tau_id, a, tau - e.minos_error_low[1]);
    log.append(minos_tau_id, a, tau + e.minos_error_high[1]);
    //! [errors-2d-minos]

    log.writeToFile("parameter-errors-2d.C", PlotBackend::ROOT);

    std::cout << "parameter_errors_2d: A = " << a << " -" << e.minos_error_low[0] << " +"
              << e.minos_error_high[0] << " (HESSE " << sa << "), tau = " << tau << " -"
              << e.minos_error_low[1] << " +" << e.minos_error_high[1] << " (HESSE " << st
              << "), correlation " << v01 / (sa * st) << '\n'
              << "parameter_errors_2d: wrote parameter-errors-2d.C\n";

    // The MINOS bounds of A are the extremes of the true contour along A (the profile of A reaches
    // UP where the contour is tangent to a line of constant A); its points lie every five degrees of
    // the ellipse, so they find its extremes to about a thousandth of an error.
    const auto [contour_min_a, contour_max_a] = std::ranges::minmax(contour.first_values);
    const bool high_ok = std::abs(contour_max_a - (a + e.minos_error_high[0])) < 0.01 * sa;
    const bool low_ok = std::abs(contour_min_a - (a - e.minos_error_low[0])) < 0.01 * sa;
    if(not high_ok || not low_ok) {
        std::cerr
            << "parameter_errors_2d: the MINOS bounds of A are not the extremes of the contour ("
            << contour_min_a << ", " << contour_max_a << ")\n";
        return 1;
    }

    // The ellipse check passes exactly when chi^2 itself, at the ends of the axes it reports, rises
    // by UP within its tolerance
    double deviation = 0.;
    for(const auto &axis : e.ellipse_axes) {
        const auto &d = axis.displacement;
        for(const double sign : {-1., 1.}) {
            const double rise = (chi2(a + (sign * d[0]), tau + (sign * d[1])) - e.f_min) / UP;
            deviation = std::max(deviation, std::abs(rise - 1.));
        }
    }
    std::cout << "parameter_errors_2d: the ellipse check "
              << (e.ellipse_holds ? "holds" : "does not hold") << ", largest deviation "
              << e.ellipse_max_deviation << " of UP\n";
    if(e.ellipse_axes.size() != 2 || std::abs(deviation - e.ellipse_max_deviation) > 1e-9 ||
       e.ellipse_holds != (deviation <= errors->settings().ellipse_tolerance)) {
        std::cerr << "parameter_errors_2d: the ellipse check (" << e.ellipse_max_deviation
                  << ") disagrees with chi^2 at the ends of its axes (" << deviation << ")\n";
        return 1;
    }
    return 0;
}
