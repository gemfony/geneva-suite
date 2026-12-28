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

#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard headers
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <vector>

/**
 * The image difference measure FLIP on the CPU, built from its publication alone:
 *
 *   P. Andersson, J. Nilsson, T. Akenine-Möller, M. Oskarsson, K. Åström, M. D. Fairchild:
 *   "FLIP: A Difference Evaluator for Alternating Images", Proc. ACM Comput. Graph. Interact. Tech.
 *   3(2), article 15, 2020, doi:10.1145/3406183, with its errata (research.nvidia.com/publication/flip).
 *
 * "Eq." and "section" below mean that paper. Per pixel, FLIP compares the colours of the two images
 * after a blur that removes what an eye cannot resolve (section 4.1) and raises the difference
 * where one image has an edge or a point the other lacks (section 4.2); the result lies in [0,1].
 * The viewing distance is the paper's default, 67 pixels per degree.
 *
 * The paper compares two filtered images. Here the DIFFERENCE of the two images is filtered, and
 * what the target contributes is computed once: the filters are linear, so filtered(image) =
 * filtered(target) + filtered(difference). Every later step is written as the change against the
 * target's value too (cielabChange(), magnitudeChange()), so from the filters on each rounding
 * error scales with the difference and vanishes with it. This matters because the measure takes roots of small
 * differences (the exponents 0.7 and 1/2), which would turn a rounding error of 1e-7 into 3e-4.
 *
 * What the paper leaves open, and what is done here:
 *  - The border: the filters reach 10 pixels beyond the image. The border pixel is repeated.
 *  - The digits of the sRGB matrix: computed from the chromaticities of ITU-R BT.709 and D65; the
 *    white point is the colour of RGB (1,1,1), so a grey has no chroma.
 *  - Eq. (10) for equal colours and a feature difference of 1 (0 to the power 0): 0, as the paper's
 *    text asks for identical filtered colours.
 */
namespace Gem::Geneva::MonaLisa {

/** @brief The pixels per degree of visual angle, the default of section 4.1.1 */
inline constexpr double FLIP_PPD = 67.;
/** @brief The radius of the contrast sensitivity filters in pixels: eq. (6), ceil(3 sigma_max p) */
inline constexpr int FLIP_RADIUS = 10;
/** @brief The pixels of a contrast sensitivity filter along an axis */
inline constexpr int FLIP_EDGE = 2 * FLIP_RADIUS + 1;
/** @brief The radius of the feature filters in pixels: section 4.2.1, ceil(3 w p / 2), w = 0.082 */
inline constexpr int FLIP_FEATURE_RADIUS = 9;
/** @brief The pixels of a feature filter along an axis */
inline constexpr int FLIP_FEATURE_EDGE = 2 * FLIP_FEATURE_RADIUS + 1;
/** @brief The sums of a pixel's row: four of the luminance, one of c_x, two of c_z (flipRowSums()) */
inline constexpr int FLIP_ROW_SUMS = 7;
/** @brief What a pixel needs of the target, in scalars (FlipStatistics) */
inline constexpr int FLIP_TARGET_SCALARS = 10;

/** @brief The product of the 3x3 matrix @p m (row by row) and the vector (@p a, @p b, @p c) */
template <typename T>
std::array<T, 3> times(const std::array<T, 9> &m, T a, T b, T c) {
    return {
        (m[0] * a + m[1] * b) + m[2] * c,
        (m[3] * a + m[4] * b) + m[5] * c,
        (m[6] * a + m[7] * b) + m[8] * c
    };
}

/** @brief The inverse of the 3x3 matrix @p m (row by row), by its cofactors */
inline std::array<double, 9> inverseOf(const std::array<double, 9> &m) {
    const auto minor = [&m](int a, int b, int c, int d) { return m[a] * m[d] - m[b] * m[c]; };
    const std::array<double, 9> cofactors{
        minor(4, 5, 7, 8),
        -minor(1, 2, 7, 8),
        minor(1, 2, 4, 5),
        -minor(3, 5, 6, 8),
        minor(0, 2, 6, 8),
        -minor(0, 2, 3, 5),
        minor(3, 4, 6, 7),
        -minor(0, 1, 6, 7),
        minor(0, 1, 3, 4)
    };
    const double det = m[0] * cofactors[0] + m[1] * cofactors[3] + m[2] * cofactors[6];
    std::array<double, 9> inverse{};
    std::ranges::transform(cofactors, inverse.begin(), [det](double c) { return c / det; });
    return inverse;
}

/**
 * @brief The matrix from linear sRGB to the tristimulus values X/Xn, Y/Yn, Z/Zn relative to the
 * white D65 (section 4.1.1: "with the D65 standard illuminant with luminance normalized to 1"),
 * from the chromaticities of the primaries (ITU-R BT.709) and of D65: the columns are the
 * primaries, scaled so that RGB (1,1,1) is the white; each row is then divided by the white.
 */
inline std::array<double, 9> xyzOfRgb() {
    const auto xyz = [](double x, double y) {
        return std::array<double, 3>{x / y, 1., (1. - x - y) / y};
    };
    const auto r = xyz(0.64, 0.33);
    const auto g = xyz(0.30, 0.60);
    const auto b = xyz(0.15, 0.06);
    const auto white = xyz(0.3127, 0.3290);
    std::array<double, 9> m{r[0], g[0], b[0], r[1], g[1], b[1], r[2], g[2], b[2]};
    const auto scale = times(inverseOf(m), white[0], white[1], white[2]);
    for(std::size_t i = 0; i < m.size(); ++i) {
        m[i] *= scale[i % 3] / white[i / 3];
    }
    return m;
}

/**
 * @brief The linear value of the sRGB value @p s in [0,1] (section 4.1.1, "standard linearization
 * formulae"; IEC 61966-2-1)
 */
template <typename T>
T linearOf(T s) {
    return s <= T(0.04045) ? s / T(12.92) : std::pow((s + T(0.055)) / T(1.055), T(2.4));
}

/**
 * @brief The opponent colour of the linear RGB value (@p r, @p g, @p b), without the scales and the
 * offset of the paper's space: (Y, X - Y, Y - Z), each relative to the white.
 *
 * The space Yy cx cz is Yy = 116 Y - 16, cx = 500 (X - Y), cz = 200 (Y - Z) (section 4.1.1; written
 * out in Monga, Geisler and Evans 2003, eq. (11)-(13)). The filters are linear and of unit sum, so
 * the constants cancel when the filtered colour is transformed back. The feature pipeline takes
 * (Yy + 16) / 116 (section 4.2.1 with the errata's 116), which is Y.
 */
template <typename T>
std::array<T, 3> opponentOf(const std::array<T, 9> &to_xyz, T r, T g, T b) {
    const auto xyz = times(to_xyz, r, g, b);
    return {xyz[1], xyz[0] - xyz[1], xyz[1] - xyz[2]};
}

/// The linear part of the CIELAB function ends here: (6/29)^3 (CIE 1978 in its exact form)
template <typename T>
inline constexpr T CIELAB_LIMIT = static_cast<T>(216. / 24389.);
/// The slope of the linear part of the CIELAB function: (29/6)^2 / 3
template <typename T>
inline constexpr T CIELAB_SLOPE = static_cast<T>(841. / 108.);

/** @brief The function f of CIELAB (L* = 116 f(Y) - 16, a* = 500 (f(X) - f(Y)), b* = 200 (f(Y) - f(Z))) */
template <typename T>
T cielabFunction(T t) {
    return t > CIELAB_LIMIT<T> ? std::cbrt(t) : CIELAB_SLOPE<T> * t + T(4. / 29.);
}

/**
 * @brief f(t + dt) - f(t) for f = cielabFunction(), given @p f = f(t): on the cubic root's side
 * dt / (g^2 + g f + f^2) with g = f(t + dt) (as g^3 - f^3 = dt), on the linear side the slope times
 * dt, so nothing cancels for a small dt; across the limit the difference itself.
 */
template <typename T>
T cielabChange(T t, T f, T dt) {
    const T moved = t + dt;
    if(t <= CIELAB_LIMIT<T> && moved <= CIELAB_LIMIT<T>) {
        return CIELAB_SLOPE<T> * dt;
    }
    const T g = cielabFunction(moved);
    if(t <= CIELAB_LIMIT<T> || moved <= CIELAB_LIMIT<T>) {
        return g - f;
    }
    return dt / ((g * g + g * f) + f * f);
}

/**
 * @brief The absolute change of the length of the vector (@p x, @p y) when (@p dx, @p dy) is
 * added: | |v + d| - |v| | = |d (2 v + d)| / (|v + d| + |v|), without cancellation
 */
template <typename T>
T magnitudeChange(T x, T y, T dx, T dy) {
    const T mx = x + dx;
    const T my = y + dy;
    const T sum = std::sqrt(x * x + y * y) + std::sqrt(mx * mx + my * my);
    return sum > T(0) ? std::abs(dx * (x + mx) + dy * (y + my)) / sum : T(0);
}

/**
 * @brief The constants of FLIP, computed once in double and rounded to T (flipConstants()).
 *
 * The filters are separable: a filter of the paper is the product of a weight along the row and one
 * along the column (a Gaussian of the distance is the product of two Gaussians; the normalization
 * of the feature filters depends on the sign of one coordinate only). c_z has two Gaussians, each
 * with a share of the filter's sum.
 */
template <typename T>
struct FlipConstants {
    std::array<T, FLIP_EDGE> luminance{};     ///< the filter of Yy along an axis
    std::array<T, FLIP_EDGE> red_green{};     ///< that of cx
    std::array<T, FLIP_EDGE> blue_yellow1{};  ///< the first Gaussian of cz
    std::array<T, FLIP_EDGE> blue_yellow2{};  ///< the second Gaussian of cz
    std::array<T, FLIP_FEATURE_EDGE> blur{};  ///< the Gaussian of the feature filters
    std::array<T, FLIP_FEATURE_EDGE> edge{};  ///< its first derivative
    std::array<T, FLIP_FEATURE_EDGE> point{}; ///< its second derivative
    std::array<T, 9> to_xyz{};                ///< linear RGB to X, Y, Z (xyzOfRgb())
    std::array<T, 9> to_rgb{};                ///< opponentOf() back to linear RGB
    T share1 = T(0);                          ///< the share of blue_yellow1 in the filter of cz
    T share2 = T(0);                          ///< the share of blue_yellow2
    T knee = T(0);  ///< p_c c_max of section 4.1.3, where the compression of large errors begins
    T steep = T(0); ///< the slope below the knee, p_t / (p_c c_max)
    T flat = T(0);  ///< the slope above it, (1 - p_t) / (c_max - p_c c_max)
};

/// The exponent q_c of the colour difference (section 4.1.3)
template <typename T>
inline constexpr T FLIP_QC = static_cast<T>(0.7);
/// p_t: the error the knee is mapped to (section 4.1.3)
template <typename T>
inline constexpr T FLIP_PT = static_cast<T>(0.95);

/** @brief A Hunt-adjusted colour, eq. (7): L*, then a* and b* times L* / 100, from f(X), f(Y), f(Z) */
template <typename T>
std::array<T, 3> huntAdjusted(T fx, T fy, T fz) {
    const T l = T(116) * fy - T(16);
    return {l, l * (T(5) * (fx - fy)), l * (T(2) * (fy - fz))};
}

/** @brief c_h,max of section 4.1.3: the HyAB distance (eq. (8)) of the adjusted green and blue */
inline double flipLargestDistance() {
    const auto m = xyzOfRgb();
    const auto primary = [&m](std::size_t c) {
        return huntAdjusted(
            cielabFunction(m[c]),
            cielabFunction(m[3 + c]),
            cielabFunction(m[6 + c])
        );
    };
    const auto green = primary(1);
    const auto blue = primary(2);
    return std::abs(green[0] - blue[0]) + std::hypot(green[1] - blue[1], green[2] - blue[2]);
}

/**
 * @brief A Gaussian exp(-pi^2 x^2 / b) of eq. (4) along an axis, x = -10..10 pixels at the spacing
 * 1/p (eq. (5)), normalized to unit sum; @p sum gets the sum before that
 */
inline std::array<double, FLIP_EDGE> flipGaussian(double b, double &sum) {
    std::array<double, FLIP_EDGE> g{};
    sum = 0.;
    for(int k = 0; k < FLIP_EDGE; ++k) {
        const double x = (k - FLIP_RADIUS) / FLIP_PPD;
        g[k] = std::exp(-std::numbers::pi * std::numbers::pi * x * x / b);
        sum += g[k];
    }
    std::ranges::for_each(g, [sum](double &v) { v /= sum; });
    return g;
}

/** @brief The weights @p k with the positive ones scaled to the sum 1, the negative ones to -1 */
inline std::array<double, FLIP_FEATURE_EDGE>
signNormalized(std::array<double, FLIP_FEATURE_EDGE> k) {
    double positive = 0.;
    double negative = 0.;
    for(const double v : k) {
        (v > 0. ? positive : negative) += std::abs(v);
    }
    for(double &v : k) {
        v /= v > 0. ? positive : negative;
    }
    return k;
}

/** @brief The FlipConstants, computed in double and rounded once to T */
template <typename T>
FlipConstants<T> flipConstants() {
    FlipConstants<T> c;
    const auto rounded = [](const auto &from, auto &to) {
        std::ranges::transform(from, to.begin(), [](double v) { return static_cast<T>(v); });
    };
    // The contrast sensitivity filters, eq. (4) with the constants below it
    double sum = 0.;
    rounded(flipGaussian(0.0047, sum), c.luminance);
    rounded(flipGaussian(0.0053, sum), c.red_green);
    rounded(flipGaussian(0.04, sum), c.blue_yellow1);
    const double first = 34.1 * std::sqrt(std::numbers::pi / 0.04) * sum * sum;
    rounded(flipGaussian(0.025, sum), c.blue_yellow2);
    const double second = 13.5 * std::sqrt(std::numbers::pi / 0.025) * sum * sum;
    c.share1 = static_cast<T>(first / (first + second));
    c.share2 = static_cast<T>(second / (first + second));
    // The feature filters, section 4.2.1: the derivatives of a Gaussian of sigma = w p / 2. The
    // positive weights sum to 1, the negative ones to -1; constant factors drop out with that
    const double sigma = 0.5 * 0.082 * FLIP_PPD;
    std::array<double, FLIP_FEATURE_EDGE> blur{};
    std::array<double, FLIP_FEATURE_EDGE> edge{};
    std::array<double, FLIP_FEATURE_EDGE> point{};
    sum = 0.;
    for(int k = 0; k < FLIP_FEATURE_EDGE; ++k) {
        const double x = k - FLIP_FEATURE_RADIUS;
        blur[k] = std::exp(-x * x / (2. * sigma * sigma));
        edge[k] = x * blur[k];
        point[k] = (x * x / (sigma * sigma) - 1.) * blur[k];
        sum += blur[k];
    }
    std::ranges::for_each(blur, [sum](double &v) { v /= sum; });
    rounded(blur, c.blur);
    rounded(signNormalized(edge), c.edge);
    rounded(signNormalized(point), c.point);
    // The colour spaces; X = Y + (X - Y) and Z = Y - (Y - Z) in the way back
    const auto to_xyz = xyzOfRgb();
    rounded(to_xyz, c.to_xyz);
    const auto back = inverseOf(to_xyz);
    std::array<double, 9> to_rgb{};
    for(std::size_t row = 0; row < 9; row += 3) {
        to_rgb[row] = back[row] + back[row + 1] + back[row + 2];
        to_rgb[row + 1] = back[row];
        to_rgb[row + 2] = -back[row + 2];
    }
    rounded(to_rgb, c.to_rgb);
    // The error redistribution, section 4.1.3: p_c = 0.4, p_t = 0.95
    const double c_max = std::pow(flipLargestDistance(), 0.7);
    c.knee = static_cast<T>(0.4 * c_max);
    c.steep = static_cast<T>(0.95 / (0.4 * c_max));
    c.flat = static_cast<T>(0.05 / (0.6 * c_max));
    return c;
}

/** @brief The filtered values of a pixel: the opponent colour and the two feature vectors */
template <typename T>
struct FlipFiltered {
    std::array<T, 3> opponent{}; ///< the filtered opponentOf() colour
    std::array<T, 2> edge{};     ///< the gradient of Y along the row and the column
    std::array<T, 2> point{};    ///< the same with the second derivatives
};

/**
 * @brief The seven sums along the row through the pixel (@p x, @p y) of the opponent image @p img
 * (@p w pixels per row, three channels), the border pixels repeated: of Y with the weights
 * luminance, blur, edge and point, of X - Y with red_green, of Y - Z with blue_yellow1 and
 * blue_yellow2; from left to right, each product and sum rounded on its own -- the kernel's order.
 * The weights edge and point sum to 0 and are applied to the difference from the pixel itself, so
 * a constant row gives exactly 0 and not the rounding of the weights.
 */
template <typename T>
std::array<T, FLIP_ROW_SUMS>
flipRowSums(const T *img, int w, int x, int y, const FlipConstants<T> &c) {
    std::array<T, FLIP_ROW_SUMS> s{};
    const T *const row = img + static_cast<std::size_t>(y) * w * 3;
    const T centre = row[static_cast<std::ptrdiff_t>(x) * 3];
    for(int t = 0; t < FLIP_EDGE; ++t) {
        const T *const v =
            row + static_cast<std::ptrdiff_t>(std::clamp(x + t - FLIP_RADIUS, 0, w - 1)) * 3;
        s[0] = s[0] + c.luminance[t] * v[0];
        s[4] = s[4] + c.red_green[t] * v[1];
        s[5] = s[5] + c.blue_yellow1[t] * v[2];
        s[6] = s[6] + c.blue_yellow2[t] * v[2];
        const int f = t - (FLIP_RADIUS - FLIP_FEATURE_RADIUS);
        if(f >= 0 && f < FLIP_FEATURE_EDGE) {
            s[1] = s[1] + c.blur[f] * v[0];
            s[2] = s[2] + c.edge[f] * (v[0] - centre);
            s[3] = s[3] + c.point[f] * (v[0] - centre);
        }
    }
    return s;
}

/**
 * @brief The filtered values of the pixel (@p x, @p y) from the row sums @p rows of the image
 * (@p w x @p h, flipRowSums() of every pixel): the sums down its column, from top to bottom, the
 * border rows repeated, edge and point applied to the difference from the pixel's own row.
 */
template <typename T>
FlipFiltered<T> flipColumnSums(
    const std::vector<std::array<T, FLIP_ROW_SUMS>> &rows,
    int w,
    int h,
    int x,
    int y,
    const FlipConstants<T> &c
) {
    FlipFiltered<T> out;
    const T centre = rows[static_cast<std::size_t>(y) * w + x][1];
    T blue1 = T(0);
    T blue2 = T(0);
    for(int t = 0; t < FLIP_EDGE; ++t) {
        const auto &s =
            rows[static_cast<std::size_t>(std::clamp(y + t - FLIP_RADIUS, 0, h - 1)) * w + x];
        out.opponent[0] = out.opponent[0] + c.luminance[t] * s[0];
        out.opponent[1] = out.opponent[1] + c.red_green[t] * s[4];
        blue1 = blue1 + c.blue_yellow1[t] * s[5];
        blue2 = blue2 + c.blue_yellow2[t] * s[6];
        const int f = t - (FLIP_RADIUS - FLIP_FEATURE_RADIUS);
        if(f >= 0 && f < FLIP_FEATURE_EDGE) {
            out.edge[0] = out.edge[0] + c.blur[f] * s[2];
            out.edge[1] = out.edge[1] + c.edge[f] * (s[1] - centre);
            out.point[0] = out.point[0] + c.blur[f] * s[3];
            out.point[1] = out.point[1] + c.point[f] * (s[1] - centre);
        }
    }
    out.opponent[2] = c.share1 * blue1 + c.share2 * blue2;
    return out;
}

/** @brief flipRowSums() of every pixel of the opponent image @p img (@p w x @p h) into @p rows */
template <typename T>
void flipRowSumsOf(
    int w,
    int h,
    const T *img,
    const FlipConstants<T> &c,
    std::vector<std::array<T, FLIP_ROW_SUMS>> &rows
) {
    rows.resize(static_cast<std::size_t>(w) * h);
    for(int y = 0; y < h; ++y) {
        for(int x = 0; x < w; ++x) {
            rows[static_cast<std::size_t>(y) * w + x] = flipRowSums(img, w, x, y, c);
        }
    }
}

/**
 * @brief What FLIP needs of the target, computed once (flipStatisticsOf()): the constants and per
 * pixel FLIP_TARGET_SCALARS values, in double and rounded once: the filtered linear RGB colour
 * before it is clamped (3), f(X), f(Y), f(Z) (cielabFunction()) of the clamped one (3), the edge
 * vector (2) and the point vector (2).
 */
template <typename T>
struct FlipStatistics {
    FlipConstants<T> constants;
    std::vector<T> target; ///< per pixel, row by row, FLIP_TARGET_SCALARS values
};

/** @brief The FlipStatistics of the sRGB image @p rgb (@p w x @p h, three channels in [0,1]) */
template <typename T>
FlipStatistics<T> flipStatisticsOf(int w, int h, const T *rgb) {
    const auto c = flipConstants<double>();
    std::vector<double> opponent(static_cast<std::size_t>(w) * h * 3);
    for(std::size_t i = 0; i < opponent.size(); i += 3) {
        const auto o = opponentOf(
            c.to_xyz,
            linearOf<double>(rgb[i]),
            linearOf<double>(rgb[i + 1]),
            linearOf<double>(rgb[i + 2])
        );
        std::ranges::copy(o, opponent.begin() + static_cast<std::ptrdiff_t>(i));
    }
    std::vector<std::array<double, FLIP_ROW_SUMS>> rows;
    flipRowSumsOf(w, h, opponent.data(), c, rows);

    FlipStatistics<T> s;
    s.constants = flipConstants<T>();
    s.target.reserve(static_cast<std::size_t>(w) * h * FLIP_TARGET_SCALARS);
    for(int y = 0; y < h; ++y) {
        for(int x = 0; x < w; ++x) {
            const auto v = flipColumnSums(rows, w, h, x, y, c);
            const auto u = times(c.to_rgb, v.opponent[0], v.opponent[1], v.opponent[2]);
            const auto xyz = times(
                c.to_xyz,
                std::clamp(u[0], 0., 1.),
                std::clamp(u[1], 0., 1.),
                std::clamp(u[2], 0., 1.)
            );
            for(const double value :
                {u[0],
                 u[1],
                 u[2],
                 cielabFunction(xyz[0]),
                 cielabFunction(xyz[1]),
                 cielabFunction(xyz[2]),
                 v.edge[0],
                 v.edge[1],
                 v.point[0],
                 v.point[1]}) {
                s.target.push_back(static_cast<T>(value));
            }
        }
    }
    return s;
}

/**
 * @brief The colour difference Delta E_c of a pixel in [0,1] (section 4.1): @p d the filtered
 * opponent difference, @p t the pixel's FlipStatistics.
 *
 * With u the target's filtered linear colour, v = clamp(u) and e = u - v, the change of the
 * clamped colour is clamp(u + du) - v = clamp(e + du, -v, 1 - v): du itself while both colours lie
 * in the cube. The changes of f(X), f(Y), f(Z) give those of L*, a*, b*, and
 * L1 a1 - L0 a0 = dL a0 + L1 da those of the Hunt-adjusted a* and b* (eq. (7)). The HyAB distance
 * (eq. (8)) to the power q_c is mapped to [0,1] in two linear pieces.
 */
template <typename T>
T flipColourDifference(const std::array<T, 3> &d, const T *t, const FlipConstants<T> &c) {
    const auto du = times(c.to_rgb, d[0], d[1], d[2]);
    std::array<T, 3> v{};
    std::array<T, 3> dv{};
    for(std::size_t k = 0; k < 3; ++k) {
        v[k] = std::clamp(t[k], T(0), T(1));
        dv[k] = std::clamp((t[k] - v[k]) + du[k], -v[k], T(1) - v[k]);
    }
    const auto xyz = times(c.to_xyz, v[0], v[1], v[2]);
    const auto dxyz = times(c.to_xyz, dv[0], dv[1], dv[2]);
    const T dfx = cielabChange(xyz[0], t[3], dxyz[0]);
    const T dfy = cielabChange(xyz[1], t[4], dxyz[1]);
    const T dfz = cielabChange(xyz[2], t[5], dxyz[2]);
    const T dl = T(116) * dfy;
    const T l = (T(116) * t[4] - T(16)) + dl;
    const T da = dl * (T(5) * (t[3] - t[4])) + l * (T(5) * (dfx - dfy));
    const T db = dl * (T(2) * (t[4] - t[5])) + l * (T(2) * (dfy - dfz));
    const T distance = std::abs(dl) + std::sqrt(da * da + db * db);
    const T e = std::pow(distance, FLIP_QC<T>);
    return e < c.knee ? c.steep * e : std::min(FLIP_PT<T> + c.flat * (e - c.knee), T(1));
}

/**
 * @brief The FLIP value of a pixel in [0,1]: @p d the filtered difference of the image and the
 * target, @p t the pixel's FlipStatistics. The feature difference Delta E_f is eq. (9), the result
 * Delta E_c ^ (1 - Delta E_f), eq. (10); 0 for equal filtered colours.
 */
template <typename T>
T flipValue(const FlipFiltered<T> &d, const T *t, const FlipConstants<T> &c) {
    const T colour = flipColourDifference(d.opponent, t, c);
    if(not(colour > T(0))) {
        return colour; // 0, or NaN: a pixel that is not a number is not a perfect one
    }
    const T edge = magnitudeChange(t[6], t[7], d.edge[0], d.edge[1]);
    const T point = magnitudeChange(t[8], t[9], d.point[0], d.point[1]);
    const T feature = std::min(std::sqrt(std::max(edge, point) / std::numbers::sqrt2_v<T>), T(1));
    return std::pow(colour, T(1) - feature);
}

} /* namespace Gem::Geneva::MonaLisa */
