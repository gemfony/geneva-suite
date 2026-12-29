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
 * Reference tests of the parameter-error estimate (the algorithm GErrorEstimation, "errors"): fits
 * with a known answer, each run at the end of a chain after two different algorithms (an
 * evolutionary algorithm and a conjugate gradient descent), so that the result is shown not to depend
 * on how the minimum was found.
 *
 * The references are computed here, independently of Geneva's estimator: from closed forms, from an
 * analytic Hessian, and for the minimum of the non-linear fit from a Newton iteration with analytic
 * derivatives. No reference number is taken from another program. The data are drawn once with
 * std::mt19937 and a fixed seed (the standard library's engine, which is reproducible; the
 * distributions are not the same in every standard library, which does not matter, as every
 * reference is computed from the data drawn).
 *
 * Two kinds of check: the estimate at the point it was made (the best individual handed in) against
 * the analytic curvature at that point, tight; and that point and its errors against the exact
 * minimum and its errors, within a band that the minimum found by a search allows.
 *
 *   (a) linear least squares: a straight line, weighted (chi^2, UP 1), whose covariance is
 *       (X^T W X)^-1 at every point;
 *   (b) a chi^2 fit (UP 1) of an exponential decay A exp(-t / tau), and an unbinned Gaussian
 *       likelihood fit (-ln L, UP 0.5) of (mu, sigma);
 *   (c) MINOS on the unbinned likelihood of an exponential lifetime (UP 0.5), whose interval is
 *       asymmetric; its ends are found here by bisection of the likelihood itself.
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GHesseError.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace {

/// The seed of every data set of these tests
constexpr std::uint32_t SEED = 20261218;

using Matrix2 = std::array<std::array<double, 2>, 2>;

/** @brief The inverse of a 2x2 matrix @param m The matrix @return Its inverse */
Matrix2 inverse(const Matrix2 &m) {
    const double det = (m[0][0] * m[1][1]) - (m[0][1] * m[1][0]);
    return {{{m[1][1] / det, -m[0][1] / det}, {-m[1][0] / det, m[0][0] / det}}};
}

/** @brief The covariance 2 UP H^-1 of a Hessian @param h The Hessian @param up UP @return It */
Matrix2 covarianceOf(const Matrix2 &h, double up) {
    Matrix2 v = inverse(h);
    for(auto &row : v) {
        for(double &x : row) {
            x *= 2. * up;
        }
    }
    return v;
}

/**
 * @brief Checks an estimate of two parameters against a reference covariance: the errors and the
 * covariance relative to the scale of the errors, and the correlation
 * @param e The estimate. @param ref The reference. @param tolerance The relative tolerance
 */
void checkCovariance(const OA::GHesseErrorResult &e, const Matrix2 &ref, double tolerance) {
    REQUIRE(e.valid);
    REQUIRE(e.covariance_valid);
    REQUIRE(e.parameter_errors.size() == 2);
    for(std::size_t j = 0; j < 2; ++j) {
        CAPTURE(j, e.parameter_errors[j], std::sqrt(ref[j][j]));
        CHECK(std::abs(e.parameter_errors[j] / std::sqrt(ref[j][j]) - 1.) < tolerance);
    }
    const double rho = e.covariance[0][1] / (e.parameter_errors[0] * e.parameter_errors[1]);
    const double rho_ref = ref[0][1] / std::sqrt(ref[0][0] * ref[1][1]);
    CAPTURE(rho, rho_ref);
    CHECK(std::abs(rho - rho_ref) < tolerance);
    CHECK(std::abs(e.covariance[0][1] - e.covariance[1][0]) < 1e-12 * e.covariance[0][0]);
}

/**
 * @brief Checks that the point of an estimate lies within @p band errors of the exact minimum
 * @param e The estimate. @param minimum The exact minimum. @param errors Its errors. @param band The band
 */
void checkNearMinimum(
    const OA::GHesseErrorResult &e,
    const std::vector<double> &minimum,
    const std::vector<double> &errors,
    double band
) {
    REQUIRE(e.parameters.size() == minimum.size());
    for(std::size_t j = 0; j < minimum.size(); ++j) {
        CAPTURE(j, e.parameters[j], minimum[j], errors[j]);
        CHECK(std::abs(e.parameters[j] - minimum[j]) < band * errors[j]);
    }
}

/******************************************************************************/
// (a) A straight line y = a + b x through ten points with errors of their own

/** @brief Points with errors */
struct PointData {
    std::vector<double> x;     ///< The abscissae
    std::vector<double> y;     ///< The measured values
    std::vector<double> sigma; ///< Their errors
};

/**
 * @brief Ten points of the line a = 1.5, b = 0.8 at x = x0, x0 + 1, ..., with errors 0.5 + 0.1 i
 * @param seed The seed of their noise @param x0 The first abscissa @return The points
 */
PointData linePoints(std::uint32_t seed, double x0) {
    // The same data in every run: a fixed seed
    // NOLINTNEXTLINE(bugprone-random-generator-seed)
    std::mt19937 engine(seed);
    std::normal_distribution<double> noise(0., 1.);
    PointData d;
    for(std::size_t i = 0; i < 10; ++i) {
        const double x = x0 + static_cast<double>(i);
        const double sigma = 0.5 + (0.1 * static_cast<double>(i));
        d.x.push_back(x);
        d.sigma.push_back(sigma);
        d.y.push_back(1.5 + (0.8 * x) + (sigma * noise(engine)));
    }
    return d;
}

/** @brief The points of the line at x = 0..9 @return They */
const PointData &lineData() {
    static const PointData DATA = linePoints(SEED, 0.);
    return DATA;
}

/**
 * @brief The points of the line at x = 100..109: far from x = 0, a and b are correlated by about
 * -0.9995 @return They
 */
const PointData &farLineData() {
    static const PointData DATA = linePoints(SEED + 4, 100.);
    return DATA;
}

/** @brief chi^2 of the line (a, b) through points @param d The points @return chi^2 */
double lineChi2(const PointData &d, double a, double b) {
    double chi2 = 0.;
    for(std::size_t i = 0; i < d.x.size(); ++i) {
        const double r = (d.y[i] - a - (b * d.x[i])) / d.sigma[i];
        chi2 += r * r;
    }
    return chi2;
}

/** @brief chi^2 of a straight line through the points, in (a, b) on [-10, 10) x [-5, 5) */
class GReferenceLineFit final : public Genome::GGenomeT<GReferenceLineFit> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GReferenceLineFit";

    GReferenceLineFit() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-10., 10.}).init(0.);
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(0.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [a, b] = this->parameterValues<double, 2>();
        return {lineChi2(lineData(), a, b)};
    }
};

/** @brief chi^2 of the far line in (a, b) on [-100, 100) x [-5, 5) */
class GReferenceFarLineFit final : public Genome::GGenomeT<GReferenceFarLineFit> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GReferenceFarLineFit";

    GReferenceFarLineFit() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-100., 100.}).init(0.);
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(0.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [a, b] = this->parameterValues<double, 2>();
        return {lineChi2(farLineData(), a, b)};
    }
};

/**
 * @brief The weighted least-squares solution of a line
 * @param d The points @return (a, b) and the covariance
 */
std::pair<std::vector<double>, Matrix2> lineSolution(const PointData &d) {
    double s = 0.;
    double sx = 0.;
    double sxx = 0.;
    double sy = 0.;
    double sxy = 0.;
    for(std::size_t i = 0; i < d.x.size(); ++i) {
        const double w = 1. / (d.sigma[i] * d.sigma[i]);
        s += w;
        sx += w * d.x[i];
        sxx += w * d.x[i] * d.x[i];
        sy += w * d.y[i];
        sxy += w * d.x[i] * d.y[i];
    }
    const double delta = (s * sxx) - (sx * sx);
    return {
        {((sxx * sy) - (sx * sxy)) / delta, ((s * sxy) - (sx * sy)) / delta},
        {{{sxx / delta, -sx / delta}, {-sx / delta, s / delta}}}
    };
}

/******************************************************************************/
// (b) chi^2: an exponential decay A exp(-t / tau) at t = 0.5, 1, ..., 10, each point with error 0.3

/** @brief The points of the decay: A = 10, tau = 3 @return They */
const PointData &decayData() {
    static const PointData DATA = [] {
        // The same data in every run: a fixed seed
        // NOLINTNEXTLINE(bugprone-random-generator-seed)
        std::mt19937 engine(SEED + 1);
        std::normal_distribution<double> noise(0., 1.);
        PointData d;
        for(std::size_t i = 1; i <= 20; ++i) {
            const double t = 0.5 * static_cast<double>(i);
            d.x.push_back(t);
            d.sigma.push_back(0.3);
            d.y.push_back((10. * std::exp(-t / 3.)) + (0.3 * noise(engine)));
        }
        return d;
    }();
    return DATA;
}

/** @brief chi^2 of the decay and its analytic gradient and Hessian in (A, tau) */
struct DecayChi2 {
    double value = 0.;                ///< chi^2
    std::array<double, 2> gradient{}; ///< d chi^2 / d(A, tau)
    Matrix2 hessian{};                ///< d^2 chi^2 / d(A, tau)^2
};

/** @brief chi^2 of the decay at (A, tau), with derivatives @return It */
DecayChi2 decayChi2(double amplitude, double tau) {
    const PointData &d = decayData();
    DecayChi2 c;
    for(std::size_t i = 0; i < d.x.size(); ++i) {
        const double t = d.x[i];
        const double w = 1. / (d.sigma[i] * d.sigma[i]);
        const double e = std::exp(-t / tau);
        const double m = amplitude * e;
        const double r = d.y[i] - m;
        // The model's derivatives: first by A and tau, second by (A, tau) and (tau, tau)
        const double m_a = e;
        const double m_t = amplitude * e * t / (tau * tau);
        const double m_at = e * t / (tau * tau);
        const double m_tt =
            amplitude * e * ((t * t / std::pow(tau, 4)) - (2. * t / std::pow(tau, 3)));
        c.value += w * r * r;
        c.gradient[0] -= 2. * w * r * m_a;
        c.gradient[1] -= 2. * w * r * m_t;
        c.hessian[0][0] += 2. * w * m_a * m_a;
        c.hessian[0][1] += 2. * w * ((m_a * m_t) - (r * m_at));
        c.hessian[1][1] += 2. * w * ((m_t * m_t) - (r * m_tt));
    }
    c.hessian[1][0] = c.hessian[0][1];
    return c;
}

/** @brief The exact minimum of the decay's chi^2, by Newton's method from the true values */
std::vector<double> decayMinimum() {
    double amplitude = 10.;
    double tau = 3.;
    for(std::size_t it = 0; it < 50; ++it) {
        const DecayChi2 c = decayChi2(amplitude, tau);
        const Matrix2 h_inv = inverse(c.hessian);
        amplitude -= (h_inv[0][0] * c.gradient[0]) + (h_inv[0][1] * c.gradient[1]);
        tau -= (h_inv[1][0] * c.gradient[0]) + (h_inv[1][1] * c.gradient[1]);
    }
    return {amplitude, tau};
}

/** @brief chi^2 of the decay in (A, tau) on [0.5, 30) x [0.5, 10) */
class GReferenceDecayFit final : public Genome::GGenomeT<GReferenceDecayFit> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GReferenceDecayFit";

    GReferenceDecayFit() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{0.5, 30.}).init(5.);
        b.add<double>(1, Genome::Bounds{0.5, 10.}).init(1.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [amplitude, tau] = this->parameterValues<double, 2>();
        return {decayChi2(amplitude, tau).value};
    }
};

/******************************************************************************/
// (b) -ln L: 200 values of a Gaussian of mu = 2, sigma = 1.5, fitted unbinned in (mu, sigma)

/** @brief The values of the Gaussian sample @return They */
const std::vector<double> &gaussianSample() {
    static const std::vector<double> SAMPLE = [] {
        // The same data in every run: a fixed seed
        // NOLINTNEXTLINE(bugprone-random-generator-seed)
        std::mt19937 engine(SEED + 2);
        std::normal_distribution<double> gauss(2., 1.5);
        std::vector<double> v(200);
        for(double &x : v) {
            x = gauss(engine);
        }
        return v;
    }();
    return SAMPLE;
}

/** @brief -ln L of the sample, up to a constant: n ln sigma + sum (x - mu)^2 / (2 sigma^2) */
double gaussianNll(double mu, double sigma) {
    double q = 0.;
    for(double const x : gaussianSample()) {
        q += (x - mu) * (x - mu);
    }
    return (static_cast<double>(gaussianSample().size()) * std::log(sigma)) +
           (q / (2. * sigma * sigma));
}

/** @brief The analytic Hessian of gaussianNll() at (mu, sigma) @return It */
Matrix2 gaussianNllHessian(double mu, double sigma) {
    const auto n = static_cast<double>(gaussianSample().size());
    double s1 = 0.; // sum (x - mu)
    double q = 0.;  // sum (x - mu)^2
    for(double const x : gaussianSample()) {
        s1 += x - mu;
        q += (x - mu) * (x - mu);
    }
    const double cross = 2. * s1 / std::pow(sigma, 3);
    return {
        {{n / (sigma * sigma), cross},
         {cross, (-n / (sigma * sigma)) + (3. * q / std::pow(sigma, 4))}}
    };
}

/** @brief -ln L of the Gaussian sample in (mu, sigma) on [-10, 10) x [0.1, 10) */
class GReferenceGaussianLikelihood final : public Genome::GGenomeT<GReferenceGaussianLikelihood> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GReferenceGaussianLikelihood";

    GReferenceGaussianLikelihood() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-10., 10.}).init(0.);
        b.add<double>(1, Genome::Bounds{0.1, 10.}).init(1.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [mu, sigma] = this->parameterValues<double, 2>();
        return {gaussianNll(mu, sigma)};
    }
};

/******************************************************************************/
// (c) -ln L: 50 lifetimes of an exponential decay with tau = 2, fitted unbinned in tau

/** @brief The lifetimes @return They */
const std::vector<double> &lifetimes() {
    static const std::vector<double> SAMPLE = [] {
        // The same data in every run: a fixed seed
        // NOLINTNEXTLINE(bugprone-random-generator-seed)
        std::mt19937 engine(SEED + 3);
        std::exponential_distribution<double> decay(1. / 2.);
        std::vector<double> v(50);
        for(double &t : v) {
            t = decay(engine);
        }
        return v;
    }();
    return SAMPLE;
}

/** @brief -ln L of the lifetimes: n ln tau + sum t / tau */
double lifetimeNll(double tau) {
    double sum = 0.;
    for(double const t : lifetimes()) {
        sum += t;
    }
    return (static_cast<double>(lifetimes().size()) * std::log(tau)) + (sum / tau);
}

/**
 * @brief Where lifetimeNll() reaches @p level, by bisection between @p inside (below the level) and
 * @p outside (above it) @return The crossing
 */
double lifetimeCrossing(double level, double inside, double outside) {
    for(std::size_t it = 0; it < 200; ++it) {
        const double mid = 0.5 * (inside + outside);
        (lifetimeNll(mid) < level ? inside : outside) = mid;
    }
    return 0.5 * (inside + outside);
}

/** @brief -ln L of the lifetimes in tau on [0.1, 20) */
class GReferenceLifetimeLikelihood final : public Genome::GGenomeT<GReferenceLifetimeLikelihood> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GReferenceLifetimeLikelihood";

    GReferenceLifetimeLikelihood() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{0.1, 20.}).init(1.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {lifetimeNll(this->parameterValues<double>().at(0))};
    }
};

/******************************************************************************/
// (c) The line of (a) with the range of a ending half an error above its least-squares value

/** @brief The upper end of the range of a: the least-squares a plus half its error @return It */
double cutLineLimit() {
    const auto [solution, covariance] = lineSolution(lineData());
    return solution[0] + (0.5 * std::sqrt(covariance[0][0]));
}

/** @brief chi^2 of the line of (a) in (a, b) on [-10, cutLineLimit()) x [-5, 5) */
class GReferenceCutLineFit final : public Genome::GGenomeT<GReferenceCutLineFit> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GReferenceCutLineFit";

    GReferenceCutLineFit() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-10., cutLineLimit()}).init(0.);
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(0.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [a, b] = this->parameterValues<double, 2>();
        return {lineChi2(lineData(), a, b)};
    }
};

/******************************************************************************/
// (e) chi^2 of a decay on a background, A exp(-t / tau) + B, three parameters

/** @brief chi^2 of the decay of (b) on a background B: its data plus 1 @return chi^2 */
double backgroundChi2(double amplitude, double tau, double background) {
    const PointData &d = decayData();
    double chi2 = 0.;
    for(std::size_t i = 0; i < d.x.size(); ++i) {
        const double r =
            (d.y[i] + 1. - (amplitude * std::exp(-d.x[i] / tau)) - background) / d.sigma[i];
        chi2 += r * r;
    }
    return chi2;
}

/**
 * @brief The profile of backgroundChi2() in (A, B): its minimum over tau, by golden section on
 * [0.5, 10] (chi^2 is unimodal in tau there for the values of a contour)
 * @return The minimum
 */
double backgroundProfile(double amplitude, double background) {
    double lo = 0.5;
    double hi = 10.;
    const double ratio = (std::sqrt(5.) - 1.) / 2.;
    for(std::size_t it = 0; it < 200; ++it) {
        const double m1 = hi - (ratio * (hi - lo));
        const double m2 = lo + (ratio * (hi - lo));
        if(backgroundChi2(amplitude, m1, background) < backgroundChi2(amplitude, m2, background)) {
            hi = m2;
        }
        else {
            lo = m1;
        }
    }
    return backgroundChi2(amplitude, 0.5 * (lo + hi), background);
}

/** @brief chi^2 of the decay on a background in (A, tau, B) on [0.5, 30) x [0.5, 10) x [-5, 5) */
class GReferenceBackgroundFit final : public Genome::GGenomeT<GReferenceBackgroundFit> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GReferenceBackgroundFit";

    GReferenceBackgroundFit() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{0.5, 30.}).init(5.);
        b.add<double>(1, Genome::Bounds{0.5, 10.}).init(1.);
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(0.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        const auto [amplitude, tau, background] = this->parameterValues<double, 3>();
        return {backgroundChi2(amplitude, tau, background)};
    }
};

/******************************************************************************/
// The checks of the ellipse check and of the contours

/**
 * @brief Checks the ellipse check of an estimate of two parameters against the objective: each end of
 * an axis lies on the ellipse of the estimate's covariance (d^T V^-1 d = 1), and its rise is the
 * objective's there
 * @param e The estimate @param f The objective @param tolerance The tolerance of the rise
 */
void checkEllipseAgainst(
    const OA::GHesseErrorResult &e,
    const std::function<double(double, double)> &f,
    double tolerance
) {
    REQUIRE(e.ellipse_from_covariance);
    REQUIRE(e.ellipse_axes.size() == 2);
    const Matrix2 v_inv = inverse(
        {{{e.covariance[0][0], e.covariance[0][1]}, {e.covariance[1][0], e.covariance[1][1]}}}
    );
    double deviation = 0.;
    for(const auto &axis : e.ellipse_axes) {
        const auto &d = axis.displacement;
        const double q = (d[0] * v_inv[0][0] * d[0]) + (2. * d[0] * v_inv[0][1] * d[1]) +
                         (d[1] * v_inv[1][1] * d[1]);
        CHECK(std::abs(q - 1.) < 1e-9);
        for(const bool high : {false, true}) {
            const double sign = high ? 1. : -1.;
            REQUIRE((high ? axis.status_high : axis.status_low) == OA::EllipseEndStatus::MEASURED);
            const double rise = high ? axis.rise_high : axis.rise_low;
            const double expected =
                (f(e.parameters[0] + (sign * d[0]), e.parameters[1] + (sign * d[1])) - e.f_min) /
                e.up;
            CAPTURE(rise, expected);
            CHECK(std::abs(rise - expected) < tolerance);
            deviation = std::max(deviation, std::abs(rise - 1.));
        }
    }
    CHECK(std::abs(e.ellipse_max_deviation - deviation) < 1e-12);
}

/**
 * @brief Checks that the extremes of a contour of the parameters (0, 1) at level 1 are the MINOS
 * bounds: the profile of a parameter reaches UP where the contour is tangent to a line on which it is
 * constant
 * @param e The estimate @param c The contour @param tolerance In errors of each parameter
 */
void checkExtremesAreMinos(
    const OA::GHesseErrorResult &e,
    const OA::ParameterContour &c,
    double tolerance
) {
    REQUIRE(e.minos_valid);
    const auto [low0, high0] = std::ranges::minmax(c.first_values);
    const auto [low1, high1] = std::ranges::minmax(c.second_values);
    CAPTURE(low0, high0, low1, high1, e.minos_error_low, e.minos_error_high);
    CHECK(
        std::abs(high0 - (e.parameters[0] + e.minos_error_high[0])) <
        tolerance * e.parameter_errors[0]
    );
    CHECK(
        std::abs(low0 - (e.parameters[0] - e.minos_error_low[0])) <
        tolerance * e.parameter_errors[0]
    );
    CHECK(
        std::abs(high1 - (e.parameters[1] + e.minos_error_high[1])) <
        tolerance * e.parameter_errors[1]
    );
    CHECK(
        std::abs(low1 - (e.parameters[1] - e.minos_error_low[1])) <
        tolerance * e.parameter_errors[1]
    );
}

/******************************************************************************/
// The chain: an algorithm that finds the minimum, then the error estimate

/// The algorithms that find the minimum before the estimate
constexpr std::array<std::string_view, 2> FIRST_ALGORITHMS{"ea", "cgd"};

/**
 * @brief The first algorithm of a chain for the individual @p individual_type
 * @param mnemonic "ea" or "cgd" @return The algorithm
 */
template <typename individual_type>
std::shared_ptr<OA::GOptimizationAlgorithmBase> firstAlgorithm(std::string_view mnemonic) {
    if(mnemonic == "ea") {
        auto ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
        ea->settings().population_size = 40;
        ea->settings().n_parents = 5;
        ea->settings().max_iterations = 600;
        ea->settings().max_stall_iterations = 0;
        ea->settings().report_interval = 0;
        auto cfg = OA::makeAdaptionConfig(individual_type());
        for(std::size_t g = 0; g < cfg.doubleGroups().size(); ++g) {
            cfg.groupDouble(g).gauss(
                {.sigma = 0.1,
                 .sigma_sigma = 0.8,
                 .min_sigma = 1e-7,
                 .max_sigma = 0.5,
                 .adaption_probability = 1.}
            );
        }
        ea->setAdaptionConfig(cfg);
        return ea;
    }
    auto cgd = std::make_shared<OA::GConjugateGradientDescent>();
    cgd->settings().max_iterations = 2000;
    cgd->settings().report_interval = 0;
    return cgd;
}

/**
 * @brief Runs @p first, then the error estimate with @p mode and @p up, on @p individual_type
 * @param configure Sets further settings of the estimate (the ellipse check, the contours)
 * @return The estimate
 */
template <typename individual_type>
OA::GHesseErrorResult estimateAfter(
    std::string_view first,
    OA::ErrorEstimationMode mode,
    double up,
    const std::function<void(OA::GErrorEstimationSettings &)> &configure = {}
) {
    auto const errors = std::make_shared<OA::GErrorEstimation>();
    errors->settings().mode = mode;
    errors->settings().error_definition = up;
    errors->settings().report_interval = 0;
    errors->settings().result_file.reset(); // the result is read from the algorithm
    if(configure) {
        configure(errors->settings());
    }
    Gem::Geneva::GOptimizer go;
    go.push_back(std::make_unique<individual_type>());
    go.addAlgorithm(firstAlgorithm<individual_type>(first));
    go.addAlgorithm(errors);
    go.optimize();
    return errors->errorEstimate();
}

/// The band around the exact minimum, in errors, in which the minimum found by a search lies
constexpr double MINIMUM_BAND = 0.05;

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE(
    "Reference: linear least squares has the covariance of the normal equations",
    "[reference]"
) {
    // chi^2 of a line is a parabola: its curvature is the same everywhere, so the estimate equals
    // (X^T W X)^-1 wherever the search ended (tolerance 1e-6, the rounding of the second
    // differences), and the point lies near the least-squares solution. A red means wrong
    // errors, a wrong correlation, or a covariance that is not in the user's units.
    const auto [solution, covariance] = lineSolution(lineData());
    for(const auto first : FIRST_ALGORITHMS) {
        CAPTURE(std::string(first));
        const auto e = estimateAfter<GReferenceLineFit>(first, OA::ErrorEstimationMode::FULL, 1.);
        checkCovariance(e, covariance, 1e-6);
        checkNearMinimum(
            e,
            solution,
            {std::sqrt(covariance[0][0]), std::sqrt(covariance[1][1])},
            MINIMUM_BAND
        );
    }
}

/******************************************************************************/

TEST_CASE("Reference: a chi2 fit of an exponential decay with UP 1", "[reference]") {
    // At the point of the estimate its covariance is 2 H^-1 of the analytic Hessian there
    // (tolerance 1e-4: the second differences of a non-quadratic chi^2 over steps of about a tenth of
    // an error); the point lies near the
    // Newton minimum, and the errors there agree to 1 % with those of the minimum. A red means
    // that the curvature or the correlation of a non-linear fit is measured wrongly.
    const std::vector<double> minimum = decayMinimum();
    const Matrix2 at_minimum = covarianceOf(decayChi2(minimum[0], minimum[1]).hessian, 1.);
    for(const auto first : FIRST_ALGORITHMS) {
        CAPTURE(std::string(first));
        const auto e = estimateAfter<GReferenceDecayFit>(first, OA::ErrorEstimationMode::FULL, 1.);
        REQUIRE(e.parameters.size() == 2);
        checkCovariance(
            e,
            covarianceOf(decayChi2(e.parameters[0], e.parameters[1]).hessian, 1.),
            1e-4
        );
        checkNearMinimum(
            e,
            minimum,
            {std::sqrt(at_minimum[0][0]), std::sqrt(at_minimum[1][1])},
            MINIMUM_BAND
        );
        checkCovariance(e, at_minimum, 1e-2);
    }
}

/******************************************************************************/

TEST_CASE("Reference: an unbinned Gaussian likelihood fit with UP 0.5", "[reference]") {
    // -ln L with UP 0.5: at the point of the estimate its covariance is H^-1 of the analytic
    // Hessian there (tolerance 1e-4, as above); at the exact minimum (mu = mean, sigma^2 = the mean squared
    // deviation) the errors are sigma / sqrt(n) and sigma / sqrt(2 n), uncorrelated (1 %). A red
    // means that UP does not scale the errors of a likelihood as it must.
    const std::vector<double> &x = gaussianSample();
    const auto n = static_cast<double>(x.size());
    double mean = 0.;
    for(double const v : x) {
        mean += v / n;
    }
    double variance = 0.;
    for(double const v : x) {
        variance += (v - mean) * (v - mean) / n;
    }
    const double sigma = std::sqrt(variance);
    const Matrix2 at_minimum{{{variance / n, 0.}, {0., variance / (2. * n)}}};
    for(const auto first : FIRST_ALGORITHMS) {
        CAPTURE(std::string(first));
        const auto e =
            estimateAfter<GReferenceGaussianLikelihood>(first, OA::ErrorEstimationMode::FULL, 0.5);
        REQUIRE(e.parameters.size() == 2);
        checkCovariance(
            e,
            covarianceOf(gaussianNllHessian(e.parameters[0], e.parameters[1]), 0.5),
            1e-4
        );
        checkNearMinimum(
            e,
            {mean, sigma},
            {std::sqrt(at_minimum[0][0]), std::sqrt(at_minimum[1][1])},
            MINIMUM_BAND
        );
        for(std::size_t j = 0; j < 2; ++j) {
            CHECK(std::abs(e.parameter_errors[j] / std::sqrt(at_minimum[j][j]) - 1.) < 1e-2);
        }
        CHECK(
            std::abs(e.covariance[0][1]) / (e.parameter_errors[0] * e.parameter_errors[1]) < 1e-2
        );
    }
}

/******************************************************************************/

TEST_CASE(
    "Reference: MINOS gives the asymmetric interval of a lifetime likelihood",
    "[reference]"
) {
    // -ln L of 50 lifetimes with UP 0.5 is skewed: the interval reaches further above tau than
    // below it. MINOS finds, from the point of the estimate tau_c, where -ln L reaches
    // -ln L(tau_c) + UP on each side (here by bisection of the likelihood: tolerance 1e-6 relative),
    // and the interval of the exact minimum tau = mean agrees with it to 5 % of the error. The
    // symmetric error is tau / sqrt(n) at the minimum. A red means that MINOS misses the
    // asymmetry or the crossing.
    double mean = 0.;
    for(double const t : lifetimes()) {
        mean += t / static_cast<double>(lifetimes().size());
    }
    const double hesse = mean / std::sqrt(static_cast<double>(lifetimes().size()));
    const double level = lifetimeNll(mean) + 0.5;
    const double exact_low = mean - lifetimeCrossing(level, mean, 0.1);
    const double exact_high = lifetimeCrossing(level, mean, 20.) - mean;
    REQUIRE(exact_high > exact_low * 1.1); // the reference itself is clearly asymmetric

    for(const auto first : FIRST_ALGORITHMS) {
        CAPTURE(std::string(first));
        const auto e =
            estimateAfter<GReferenceLifetimeLikelihood>(first, OA::ErrorEstimationMode::MINOS, 0.5);
        REQUIRE(e.minos_valid);
        const double tau_c = e.parameters.at(0);
        const double level_c = e.f_min + 0.5;
        const double low = tau_c - lifetimeCrossing(level_c, tau_c, 0.1);
        const double high = lifetimeCrossing(level_c, tau_c, 20.) - tau_c;
        CAPTURE(
            tau_c,
            e.minos_error_low[0],
            low,
            e.minos_error_high[0],
            high,
            exact_low,
            exact_high
        );
        CHECK(std::abs(e.minos_error_low[0] / low - 1.) < 1e-6);
        CHECK(std::abs(e.minos_error_high[0] / high - 1.) < 1e-6);
        CHECK(std::abs(e.minos_error_low[0] - exact_low) < MINIMUM_BAND * hesse);
        CHECK(std::abs(e.minos_error_high[0] - exact_high) < MINIMUM_BAND * hesse);
        CHECK(e.minos_error_high[0] > e.minos_error_low[0] * 1.1);
        checkNearMinimum(e, {mean}, {hesse}, MINIMUM_BAND);
        CHECK(std::abs(e.parameter_errors[0] / hesse - 1.) < 1e-2);
    }
}

/******************************************************************************/

TEST_CASE(
    "Reference: MINOS on a line fit whose parameters are correlated by -0.9995",
    "[reference]"
) {
    // Ten points at x = 100..109: a and b are correlated by about -0.9995, so the profile of one
    // re-minimises the other along a narrow valley. chi^2 of a line is a parabola: its profile in a
    // reaches f(centre) + UP where (a - a_hat)^2 = V_aa (f(centre) - chi^2_min + UP) / UP, which gives
    // both MINOS bounds measured from the centre (tolerance 1e-6 of the error), and the covariance
    // is (X^T W X)^-1 (1e-6). A red means a profile that stops short in a correlated fit.
    const auto [solution, covariance] = lineSolution(farLineData());
    const double chi2_min = lineChi2(farLineData(), solution[0], solution[1]);
    const double rho = covariance[0][1] / std::sqrt(covariance[0][0] * covariance[1][1]);
    REQUIRE(rho < -0.999);
    for(const auto first : FIRST_ALGORITHMS) {
        CAPTURE(std::string(first));
        const auto e =
            estimateAfter<GReferenceFarLineFit>(first, OA::ErrorEstimationMode::MINOS, 1.);
        checkCovariance(e, covariance, 1e-6);
        REQUIRE(e.minos_valid);
        const double excess = lineChi2(farLineData(), e.parameters[0], e.parameters[1]) - chi2_min;
        for(std::size_t j = 0; j < 2; ++j) {
            CAPTURE(j, excess);
            const double reach = std::sqrt(covariance[j][j] * (excess + 1.));
            const double sigma = std::sqrt(covariance[j][j]);
            CHECK(
                std::abs(e.minos_error_high[j] - (solution[j] + reach - e.parameters[j])) <
                1e-6 * sigma
            );
            CHECK(
                std::abs(e.minos_error_low[j] - (e.parameters[j] - (solution[j] - reach))) <
                1e-6 * sigma
            );
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "Reference: on a quadratic chi2 the ellipse check rises by UP and the contour is the ellipse",
    "[reference][ellipse][contour]"
) {
    // chi^2 of a line is exactly quadratic: at the ends of the axes of the covariance ellipse it
    // rises by UP plus the slope of chi^2 at the centre times the step (the search ends beside the
    // minimum; both ends together rise by exactly 2 UP), and the profile contour at level k is the
    // ellipse (p - p_hat)^T V^-1 (p - p_hat) = k + (chi^2(centre) - chi^2_min) / UP of the covariance
    // of the normal equations around the least-squares solution (tolerance 1e-6). A red means a check
    // that misjudges a parabola, or a contour that is not one.
    const auto [solution, covariance] = lineSolution(lineData());
    const Matrix2 v_inv = inverse(covariance);
    const auto chi2 = [](double a, double b) { return lineChi2(lineData(), a, b); };
    const double chi2_min = chi2(solution[0], solution[1]);
    for(const auto first : FIRST_ALGORITHMS) {
        CAPTURE(std::string(first));
        const auto e = estimateAfter<GReferenceLineFit>(
            first,
            OA::ErrorEstimationMode::FULL,
            1.,
            [](OA::GErrorEstimationSettings &s) {
                s.ellipse_check = true;
                s.contour_pairs = {"0,1"};
                s.contour_levels = {1., 4.};
            }
        );
        checkCovariance(e, covariance, 1e-6);
        checkEllipseAgainst(e, chi2, 1e-6);
        for(const auto &axis : e.ellipse_axes) {
            CHECK(std::abs(((axis.rise_low + axis.rise_high) / 2.) - 1.) < 1e-6);
        }
        CHECK(e.ellipse_holds);
        REQUIRE(e.contours.size() == 2);
        const double excess = chi2(e.parameters[0], e.parameters[1]) - chi2_min;
        for(const auto &c : e.contours) {
            CAPTURE(c.level);
            REQUIRE(c.status.size() == 37);
            for(std::size_t m = 0; m < c.status.size(); ++m) {
                CHECK(c.status[m] == OA::MinosStatus::CROSSED);
                const double da = c.first_values[m] - solution[0];
                const double db = c.second_values[m] - solution[1];
                const double q = (da * v_inv[0][0] * da) + (2. * da * v_inv[0][1] * db) +
                                 (db * v_inv[1][1] * db);
                CHECK(std::abs(q - (c.level + excess)) < 1e-6 * c.level);
            }
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "Reference: on a non-parabolic chi2 the ellipse check measures the deviation and the contour "
    "touches the MINOS bounds",
    "[reference][ellipse][contour]"
) {
    // The decay fit of (b): each rise the ellipse check reports is chi^2 at the end of its axis, on
    // the covariance ellipse, and the largest deviation from UP is the largest of them (it is not 0:
    // chi^2 of the decay is not a parabola). The profile contour at UP reaches chi^2_min + UP at every
    // point, and its extremes along A and tau are the MINOS bounds (to a thousandth of an error: 720
    // points). A red means a check that reports another number than the objective's, or a contour
    // that is not the profile MINOS follows.
    const auto chi2 = [](double a, double tau) { return decayChi2(a, tau).value; };
    for(const auto first : FIRST_ALGORITHMS) {
        CAPTURE(std::string(first));
        const auto e = estimateAfter<GReferenceDecayFit>(
            first,
            OA::ErrorEstimationMode::MINOS,
            1.,
            [](OA::GErrorEstimationSettings &s) {
                s.ellipse_check = true;
                s.contour_pairs = {"0,1"};
                s.contour_points = 720;
            }
        );
        REQUIRE(e.covariance_valid);
        checkEllipseAgainst(e, chi2, 1e-9);
        CHECK(e.ellipse_max_deviation > 1e-3);
        CHECK(e.ellipse_holds == (e.ellipse_max_deviation <= 0.1));
        REQUIRE(e.contours.size() == 1);
        const auto &c = e.contours.front();
        for(std::size_t m = 0; m < c.status.size(); ++m) {
            CHECK(c.status[m] == OA::MinosStatus::CROSSED);
            CHECK(std::abs(chi2(c.first_values[m], c.second_values[m]) - (e.f_min + 1.)) < 1e-6);
        }
        checkExtremesAreMinos(e, c, 1e-3);
    }
}

/******************************************************************************/

TEST_CASE(
    "Reference: a contour that reaches the end of a range is cut there",
    "[reference][ellipse][contour]"
) {
    // The line of (a) with the range of a ending half an error above its least-squares value: the
    // ends of the long axis of the covariance ellipse on the side of the limit lie outside the range
    // and are not evaluated; the contours at 1 and 4 UP run into the limit and are cut there -- their
    // points beyond lie on the limit (AT_LIMIT), with chi^2 below the level; the other points reach
    // the level; no point lies outside the range. A red means a point outside a range, or a contour
    // continued along a range's end as if it were the contour.
    const double limit = cutLineLimit();
    const auto chi2 = [](double a, double b) { return lineChi2(lineData(), a, b); };
    for(const auto first : FIRST_ALGORITHMS) {
        CAPTURE(std::string(first));
        const auto e = estimateAfter<GReferenceCutLineFit>(
            first,
            OA::ErrorEstimationMode::FULL,
            1.,
            [](OA::GErrorEstimationSettings &s) {
                s.ellipse_check = true;
                s.contour_pairs = {"0,1"};
                s.contour_levels = {1., 4.};
            }
        );
        REQUIRE(e.covariance_valid);
        std::size_t outside = 0;
        for(const auto &axis : e.ellipse_axes) {
            for(const auto status : {axis.status_low, axis.status_high}) {
                outside += status == OA::EllipseEndStatus::OUT_OF_RANGE ? 1 : 0;
            }
        }
        CHECK(outside > 0);
        REQUIRE(e.contours.size() == 2);
        for(const auto &c : e.contours) {
            CAPTURE(c.level);
            std::size_t cut = 0;
            for(std::size_t m = 0; m < c.status.size(); ++m) {
                const double value = chi2(c.first_values[m], c.second_values[m]);
                CHECK(c.first_values[m] < limit);
                if(c.status[m] == OA::MinosStatus::AT_LIMIT) {
                    ++cut;
                    CHECK(std::abs(c.first_values[m] - limit) < 1e-9 * std::abs(limit));
                    CHECK(value <= e.f_min + c.level + 1e-9);
                }
                else {
                    CHECK(c.status[m] == OA::MinosStatus::CROSSED);
                    CHECK(std::abs(value - (e.f_min + c.level)) < 1e-6 * c.level);
                }
            }
            CHECK(cut > 0);
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "Reference: the contour of two parameters correlated by -0.9995 follows the narrow valley",
    "[reference][ellipse][contour]"
) {
    // The far line of the MINOS test: the covariance ellipse is a thin needle. Its axes still rise by
    // UP (both ends together by 2 UP: chi^2 is quadratic), the contour at UP reaches chi^2(centre) +
    // UP at every point, and its extremes are the MINOS bounds. A red means rays that miss the needle
    // or profiles that stop short in it.
    const auto chi2 = [](double a, double b) { return lineChi2(farLineData(), a, b); };
    for(const auto first : FIRST_ALGORITHMS) {
        CAPTURE(std::string(first));
        const auto e = estimateAfter<GReferenceFarLineFit>(
            first,
            OA::ErrorEstimationMode::MINOS,
            1.,
            [](OA::GErrorEstimationSettings &s) {
                s.ellipse_check = true;
                s.contour_pairs = {"0,1"};
                s.contour_points = 720;
            }
        );
        REQUIRE(e.covariance_valid);
        checkEllipseAgainst(e, chi2, 1e-6);
        for(const auto &axis : e.ellipse_axes) {
            CHECK(std::abs(((axis.rise_low + axis.rise_high) / 2.) - 1.) < 1e-6);
        }
        REQUIRE(e.contours.size() == 1);
        const auto &c = e.contours.front();
        for(std::size_t m = 0; m < c.status.size(); ++m) {
            CHECK(c.status[m] == OA::MinosStatus::CROSSED);
            CHECK(std::abs(chi2(c.first_values[m], c.second_values[m]) - (e.f_min + 1.)) < 1e-6);
        }
        checkExtremesAreMinos(e, c, 1e-3);
    }
}

/******************************************************************************/

TEST_CASE(
    "Reference: the contour of two of three parameters profiles the third",
    "[reference][contour]"
) {
    // A decay on a background, chi^2 in (A, tau, B): the contour of (A, B) at UP re-minimizes tau at
    // every point. Each point must lie where the profile -- here minimized over tau by golden section,
    // independently of the estimator -- reaches chi^2(centre) + UP (tolerance 1e-3 UP: the estimator's
    // profile stops within 1e-4 UP of its minimum), and the profile at the HESSE ellipse of (A, B) must
    // differ from it measurably (else the test would not see a missing profile). A red means a contour
    // that holds the third parameter at the centre instead of minimizing it.
    for(const auto first : FIRST_ALGORITHMS) {
        CAPTURE(std::string(first));
        const auto e = estimateAfter<GReferenceBackgroundFit>(
            first,
            OA::ErrorEstimationMode::FULL,
            1.,
            [](OA::GErrorEstimationSettings &s) {
                s.contour_pairs = {"0,2"};
                s.contour_points = 24;
            }
        );
        REQUIRE(e.covariance_valid);
        REQUIRE(e.contours.size() == 1);
        const auto &c = e.contours.front();
        CHECK(c.first == 0);
        CHECK(c.second == 2);
        double held = 0.; // the largest rise of chi^2 with tau held at the centre, above the level
        for(std::size_t m = 0; m < c.status.size(); ++m) {
            CHECK(c.status[m] == OA::MinosStatus::CROSSED);
            const double a = c.first_values[m];
            const double b = c.second_values[m];
            CAPTURE(m, a, b);
            CHECK(std::abs(backgroundProfile(a, b) - (e.f_min + 1.)) < 1e-3);
            held = std::max(held, backgroundChi2(a, e.parameters[1], b) - (e.f_min + 1.));
        }
        CHECK(held > 0.1);
    }
}
