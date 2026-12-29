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
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// Geneva headers
#include "GImageHelperFunctions.hpp"
#include "GImageScalar.hpp"
#include "GMonaLisaFlip.hpp"
#include "common/GCommonEnums.hpp"

/**
 * Shared CPU math for the Mona-Lisa problem of the example cuda-worker. The fitness of a candidate
 * is the deviation of the alpha-blended triangle superimposition from a TARGET image, summed per
 * pixel and channel through a rational saturation function.
 *
 * These pure host functions back the individual's evaluate() (CPU); the runtime CUDA kernel
 * (kernels/monalisa_eval.cu) takes the SAME steps in the same order, so a CPU run (via a CPU
 * consumer such as --consumer threads) and a GPU run stay comparable and the GPU can be cross-checked
 * against the CPU:
 *
 *  1. Per triangle once: its circumcircle in pixels (centre, squared radius) and its three corners
 *     (circleOf(), cornersOf()).
 *  2. The image is cut into tiles of TILE x TILE pixels, visited row by row. Per tile, the list of
 *     the triangles whose circumcircle can touch the tile (circleTouchesTile()), in genome order.
 *     The test is conservative: every triangle the per-pixel circle test of a pixel of the tile
 *     accepts is in the list, so the list changes no pixel's colour.
 *  3. Per pixel of the tile, the triangles of the list in their order: the circumcircle test
 *     (insideCircle()), then the exact edge test (insideTriangle()), then the blend (blend()).
 *  4. The sum: the deviation of a pixel (deviation(), three channels) is added to the part of its
 *     index inside the tile (TILE_PARTS parts -- on the GPU one thread each); the parts are joined
 *     in double in a fixed tree (joinParts()). The value is a function of the genome alone.
 *
 * The fitness measure (FitnessMeasure, one per run) decides what step 4 adds: `pixel` the
 * deviations of the pixels (score()), `multi_resolution` also those of the 2x2 and 4x4 block means
 * (scoreMultiResolution(), Pyramid), `ssim` the structural dissimilarity of the windows around the
 * pixels instead (scoreSsim(), SsimStatistics), `ms_ssim` that at five scales (scoreMsSsim(),
 * MsSsimStatistics), `flip` the perceived difference of each pixel (scoreFlip(),
 * GMonaLisaFlip.hpp). The kernel is compiled for the measure of the run.
 *
 * What remains different between the two sides is the rounding of single operations: nvcc
 * contracts a multiply and an add into one fused operation, and the device's sine, cosine, power and
 * cube root (the last two in flip only) may differ from the host's in the last bits. The parity test in GImageIndividualTests.cpp states the
 * largest deviation measured.
 *
 * The example and its kernel use gimage_fp_t (float, GImageScalar.hpp). The functions stay
 * templates over the scalar because some are also needed in double: the target's ssim statistics
 * use the window weights in double (ssimStatisticsOf()), and the tests judge in double how close a
 * pixel centre lies to a triangle's circle and edges (circleOf(), cornersOf()).
 *
 * Genome layout (flat, == the GGenome::parameterValues() order; alpha-sort disabled so order is canonical):
 *   per triangle (10 scalars): cx, cy, radius, angle1, angle2, angle3, r, g, b, alpha   (all in [0,1])
 *   then the background colour (3 scalars): bgR, bgG, bgB.   dim = 10*nTriangles + 3.
 */
namespace Gem::Geneva::MonaLisa {

/** @brief The edge of a square tile, in pixels. */
inline constexpr int TILE = 16;
/** @brief The pixels of a tile = the parts of the sum = the threads of a block on the GPU. */
inline constexpr int TILE_PARTS = TILE * TILE;
/** @brief The parts that are joined first, one group each (a warp on the GPU). */
inline constexpr int PART_GROUP = 32;

/** @brief The factor of the rational saturation function. */
template <typename T>
constexpr T RSF_FACTOR = static_cast<T>(0.04);

/**
 * @brief The relative margin of the tile test: a squared distance computed in T is within a few
 * units of rounding of the exact value, far less than 2^-16, so with this margin the tile test
 * never misses a triangle the per-pixel circle test accepts.
 */
template <typename T>
constexpr T TILE_MARGIN = static_cast<T>(1) + static_cast<T>(1) / static_cast<T>(65536);

/**
 * @brief What the fitness measures: the deviation of the pixels from the target (`pixel`), in
 * addition that of the 2x2 and 4x4 block means (`multi_resolution`), or the structural similarity
 * index of Wang et al. (2004) in the 11 x 11 windows wholly inside the image, i.e. around each
 * pixel but those of the border of 5 pixels (`ssim`, see SsimStatistics), or the multi-scale
 * structural similarity of Wang, Simoncelli and Bovik (2003) at the image and four halvings of it
 * (`ms_ssim`, see MsSsimStatistics), or the mean over the pixels of the difference an eye sees when
 * the image and the target alternate, FLIP of Andersson et al. (2020) (`flip`, see GMonaLisaFlip.hpp).
 */
enum class FitnessMeasure {
    PIXEL = 0,
    MULTI_RESOLUTION = 1,
    SSIM = 2,
    MS_SSIM = 3,
    FLIP = 4
};

/** @brief The names of the fitness measures, as the configuration names them */
constexpr auto gem_enum_names(FitnessMeasure) {
    return std::to_array<std::pair<FitnessMeasure, std::string_view>>(
        {{FitnessMeasure::PIXEL, "PIXEL"},
         {FitnessMeasure::MULTI_RESOLUTION, "MULTI_RESOLUTION"},
         {FitnessMeasure::SSIM, "SSIM"},
         {FitnessMeasure::MS_SSIM, "MS_SSIM"},
         {FitnessMeasure::FLIP, "FLIP"}}
    );
}

/** @brief The edge of the blocks of the coarse levels of multi_resolution, in pixels */
inline constexpr int LEVEL1_EDGE = 2;
inline constexpr int LEVEL2_EDGE = 4;

/**
 * @brief The sum of the 2x2 block whose top left element is (@p x, @p y) in the image @p img of
 * three channels and @p stride elements per row, channel @p c: (top left + top right) + (bottom
 * left + bottom right), the order of the kernel's shuffles.
 */
template <typename T>
T quadSum(const T *img, int stride, int x, int y, int c) {
    const auto at = [&](int xx, int yy) {
        return img[(static_cast<std::size_t>(yy) * stride + xx) * 3 + c];
    };
    return (at(x, y) + at(x + 1, y)) + (at(x, y + 1) + at(x + 1, y + 1));
}

/**
 * @brief The target's block means at the coarse levels of multi_resolution and the weights of the
 * levels, computed once from the target (pyramidOf()).
 *
 * Level 1 holds the means of the 2x2 blocks, level 2 those of the 4x4 blocks; a block counts only
 * if it lies wholly inside the image, so a level has (W/s) x (H/s) blocks (s = 2, 4, rounded
 * down). A 2x2 sum is quadSum() of the pixels, a 4x4 sum quadSum() of the 2x2 sums; a mean is the
 * sum times 1/4 or 1/16 (exact). The weight of a level is the pixel count over its block count,
 * so each level weighs as much as the full resolution (0 for a level without blocks).
 */
template <typename T>
struct Pyramid {
    std::vector<T> level1; ///< (W/2) * (H/2) * 3 block means
    std::vector<T> level2; ///< (W/4) * (H/4) * 3 block means
    T weight1 = T(0);      ///< the weight of level 1
    T weight2 = T(0);      ///< the weight of level 2
};

/** @brief The Pyramid of the image @p rgb (@p w x @p h, three channels). */
template <typename T>
Pyramid<T> pyramidOf(int w, int h, const T *rgb) {
    const int w1 = w / LEVEL1_EDGE;
    const int h1 = h / LEVEL1_EDGE;
    const int w2 = w / LEVEL2_EDGE;
    const int h2 = h / LEVEL2_EDGE;
    std::vector<T> sums1(static_cast<std::size_t>(w1) * h1 * 3);
    for(int by = 0; by < h1; ++by) {
        for(int bx = 0; bx < w1; ++bx) {
            for(int c = 0; c < 3; ++c) {
                sums1[(static_cast<std::size_t>(by) * w1 + bx) * 3 + c] =
                    quadSum(rgb, w, 2 * bx, 2 * by, c);
            }
        }
    }
    Pyramid<T> p;
    p.level1.resize(sums1.size());
    for(std::size_t i = 0; i < sums1.size(); ++i) {
        p.level1[i] = sums1[i] * T(0.25);
    }
    p.level2.resize(static_cast<std::size_t>(w2) * h2 * 3);
    for(int by = 0; by < h2; ++by) {
        for(int bx = 0; bx < w2; ++bx) {
            for(int c = 0; c < 3; ++c) {
                p.level2[(static_cast<std::size_t>(by) * w2 + bx) * 3 + c] =
                    quadSum(sums1.data(), w1, 2 * bx, 2 * by, c) * T(0.0625);
            }
        }
    }
    const T pixels = static_cast<T>(static_cast<double>(w) * h);
    p.weight1 = w1 * h1 > 0 ? pixels / static_cast<T>(w1 * h1) : T(0);
    p.weight2 = w2 * h2 > 0 ? pixels / static_cast<T>(w2 * h2) : T(0);
    return p;
}

/** @brief The half edge of the window of ssim: 11 x 11 pixels around its centre */
inline constexpr int SSIM_RADIUS = 5;
/** @brief The edge of the window of ssim, in pixels */
inline constexpr int SSIM_EDGE = 2 * SSIM_RADIUS + 1;
/** @brief The constants of ssim for values in [0,1]: C1 = (0.01 * 1)^2, C2 = (0.03 * 1)^2 */
template <typename T>
inline constexpr T SSIM_C1 = static_cast<T>(0.0001);
template <typename T>
inline constexpr T SSIM_C2 = static_cast<T>(0.0009);

/**
 * @brief The weights of the window of ssim along one axis: the one-dimensional Gaussian of standard
 * deviation 1.5 over -5..5, normalized to unit sum, computed in double and rounded once to T. The
 * window's weight of its pixel (i, j) is the product of the weights of i and j: the window is
 * separable, its sums are taken along the rows first (rowMoments()), then down the columns
 * (windowMoments()).
 */
template <typename T>
std::array<T, SSIM_EDGE> ssimWeights() {
    std::array<double, SSIM_EDGE> g{};
    double sum = 0.;
    for(int k = 0; k < SSIM_EDGE; ++k) {
        const double d = k - SSIM_RADIUS;
        g[k] = std::exp(-d * d / (2. * 1.5 * 1.5));
        sum += g[k];
    }
    std::array<T, SSIM_EDGE> w{};
    for(int k = 0; k < SSIM_EDGE; ++k) {
        w[k] = static_cast<T>(g[k] / sum);
    }
    return w;
}

/**
 * @brief The three moments of ssim, of the difference d = x - y of the image x and the target y:
 * the means of d, of d d and of d y. Every rounding error of their sums scales with d, so it
 * vanishes where the image approaches the target (moments of x itself would carry the rounding of
 * E[x x], about 1e-7 in float, into variances that are smaller than that near the optimum).
 */
inline constexpr int SSIM_MOMENTS = 3;

/**
 * @brief The weighted moments of channel @p c along the SSIM_EDGE pixels of a row from @p a on,
 * with the pixels of the target @p b at the same places (three channels per pixel): with
 * d = x - y, the sums of g d, of (g d) d and of (g d) y, each running over the pixels from left to
 * right, each difference, product and sum rounded on its own -- the kernel's order. @p g the
 * weights (ssimWeights()).
 */
template <typename T>
std::array<T, SSIM_MOMENTS> rowMoments(const T *a, const T *b, int c, const T *g) {
    std::array<T, SSIM_MOMENTS> m{};
    for(int t = 0; t < SSIM_EDGE; ++t) {
        const T y = b[t * 3 + c];
        const T d = a[t * 3 + c] - y;
        const T gd = g[t] * d;
        m[0] = m[0] + gd;
        m[1] = m[1] + gd * d;
        m[2] = m[2] + gd * y;
    }
    return m;
}

/**
 * @brief The rowMoments() of the image @p a with the target @p b (both @p w x @p h, three
 * channels) for every row, window column x (0 <= x < W - 10) and channel, into @p rows: the moment
 * q of row y, column x, channel c at ((y * (W - 10) + x) * 3 + c) * SSIM_MOMENTS + q.
 */
template <typename T>
void rowMomentsOf(int w, int h, const T *a, const T *b, const T *g, std::vector<T> &rows) {
    const int cw = std::max(w - 2 * SSIM_RADIUS, 0);
    rows.resize(static_cast<std::size_t>(cw) * h * 3 * SSIM_MOMENTS);
    for(int y = 0; y < h; ++y) {
        for(int x = 0; x < cw; ++x) {
            const std::size_t at = (static_cast<std::size_t>(y) * w + x) * 3;
            for(int c = 0; c < 3; ++c) {
                const auto m = rowMoments(a + at, b + at, c, g);
                std::copy(
                    m.begin(),
                    m.end(),
                    rows.begin() +
                        static_cast<std::ptrdiff_t>(
                            ((static_cast<std::size_t>(y) * cw + x) * 3 + c) * SSIM_MOMENTS
                        )
                );
            }
        }
    }
}

/**
 * @brief The weighted moments of channel @p c in the window whose top left pixel is (@p x, @p y),
 * from the row moments @p rows (rowMomentsOf(), @p cw window columns): per moment the sum of g
 * times the row's moment, running over the window's rows from top to bottom -- the kernel's order.
 */
template <typename T>
std::array<T, SSIM_MOMENTS> windowMoments(const T *rows, int cw, int x, int y, int c, const T *g) {
    std::array<T, SSIM_MOMENTS> m{};
    for(int u = 0; u < SSIM_EDGE; ++u) {
        const T *const r =
            rows + ((static_cast<std::size_t>(y + u) * cw + x) * 3 + c) * SSIM_MOMENTS;
        for(int q = 0; q < SSIM_MOMENTS; ++q) {
            m[q] = m[q] + g[u] * r[q];
        }
    }
    return m;
}

/**
 * @brief 1 - SSIM of a window and channel whose difference d = x - y has the moments @p m
 * (windowMoments()) and whose target has the mean @p my and variance @p vy.
 *
 * SSIM = A B / (C D) with A = 2 mx my + C1, B = 2 sxy + C2, C = mx^2 + my^2 + C1 and
 * D = vx + vy + C2. As x = y + d: mx = my + md, sxy = vy + cov(d, y), and C = A + md^2,
 * D = B + var(d) (as vx + vy - 2 sxy = var(d)), so
 *   1 - SSIM = (md^2 D + A var(d)) / (C D),
 * the same measure as a sum of non-negative terms: nothing cancels, and the rounding errors of the
 * moments scale with d. The error is a few dozen units of rounding of the result -- more only where
 * var(d) itself cancels, a difference nearly constant over the window, by at most the factor A / D.
 * A window and itself give d = 0, so exactly 0.
 */
template <typename T>
T windowDissimilarity(const std::array<T, SSIM_MOMENTS> &m, T my, T vy) {
    const T md = m[0];
    const T vd = m[1] - md * md;  // var(d)
    const T cdy = m[2] - md * my; // cov(d, y)
    const T mx = my + md;
    const T sxy = vy + cdy;
    const T a_term = T(2) * mx * my + SSIM_C1<T>;
    const T c_term = (mx * mx + my * my) + SSIM_C1<T>;
    const T b_term = T(2) * sxy + SSIM_C2<T>;
    const T d_term = b_term + vd;
    return (md * md * d_term + a_term * vd) / (c_term * d_term);
}

/**
 * @brief 1 - c s of a window and channel, its contrast and structure without the luminance
 * (windowDissimilarity() without A and C): c s = B / D, so 1 - c s = var(d) / D, a non-negative
 * term whose rounding errors scale with d; 0 for a window and itself.
 */
template <typename T>
T windowContrastDissimilarity(const std::array<T, SSIM_MOMENTS> &m, T my, T vy) {
    const T md = m[0];
    const T vd = m[1] - md * md;
    const T cdy = m[2] - md * my;
    const T sxy = vy + cdy;
    const T b_term = T(2) * sxy + SSIM_C2<T>;
    return vd / (b_term + vd);
}

/**
 * @brief What ssim needs of the target, computed once (ssimStatisticsOf()): the window weights
 * and, per window, the target's mean and variance of each channel (in double, rounded once).
 *
 * A window counts only if it lies wholly inside the image: its centre (x, y) has
 * SSIM_RADIUS <= x < W - SSIM_RADIUS and the same for y, so there are (W - 10) x (H - 10) windows.
 */
template <typename T>
struct SsimStatistics {
    std::array<T, SSIM_EDGE> weights{}; ///< ssimWeights()
    /** per window centre, row by row, and channel: the target's mean, then its variance */
    std::vector<T> target;
};

/**
 * @brief The SsimStatistics of the image @p rgb (@p w x @p h, three channels): per window and
 * channel its mean my and its variance, the sum of g_i g_j (y - my)^2 -- by the definition, in
 * double with the weights in double, and rounded once to T
 */
template <typename T>
// NOLINTNEXTLINE(readability-function-size) -- the window sums of the definition (windows, channels, window rows and columns), once per target
SsimStatistics<T> ssimStatisticsOf(int w, int h, const T *rgb) {
    SsimStatistics<T> s;
    s.weights = ssimWeights<T>();
    const auto g = ssimWeights<double>();
    const int cw = std::max(w - 2 * SSIM_RADIUS, 0);
    const int ch = std::max(h - 2 * SSIM_RADIUS, 0);
    s.target.resize(static_cast<std::size_t>(cw) * ch * 6);
    for(int y = 0; y < ch; ++y) {
        for(int x = 0; x < cw; ++x) {
            T *const out = s.target.data() + (static_cast<std::size_t>(y) * cw + x) * 6;
            for(int c = 0; c < 3; ++c) {
                const auto at = [&](int i, int j) -> double {
                    return rgb[(static_cast<std::size_t>(y + j) * w + x + i) * 3 + c];
                };
                double my = 0.;
                for(int j = 0; j < SSIM_EDGE; ++j) {
                    for(int i = 0; i < SSIM_EDGE; ++i) {
                        my += g[j] * g[i] * at(i, j);
                    }
                }
                double vy = 0.;
                for(int j = 0; j < SSIM_EDGE; ++j) {
                    for(int i = 0; i < SSIM_EDGE; ++i) {
                        vy += g[j] * g[i] * (at(i, j) - my) * (at(i, j) - my);
                    }
                }
                const auto at_c = 2 * static_cast<std::size_t>(c);
                out[at_c] = static_cast<T>(my);
                out[at_c + 1] = static_cast<T>(vy);
            }
        }
    }
    return s;
}

/** @brief The scales of ms_ssim: the image and four halvings of it */
inline constexpr int MS_SSIM_SCALES = 5;
/**
 * @brief The exponents of the scales of ms_ssim (Wang, Simoncelli and Bovik 2003, section 3.2):
 * those of contrast and structure at scales 1 to 5; at scale 5 that of the luminance is the same
 */
constexpr std::array<double, MS_SSIM_SCALES>
    MS_SSIM_EXPONENTS{0.0448, 0.2856, 0.3001, 0.2363, 0.1333};
/**
 * @brief The edge @p edge (>= 0) of an image at scale @p j + 1 of ms_ssim: halved @p j times,
 * rounded down each time (the same as once by 2^j)
 */
constexpr int scaleEdge(int edge, int j) {
    return static_cast<int>(static_cast<unsigned>(edge) >> static_cast<unsigned>(j));
}

/**
 * @brief The image @p rgb (@p w x @p h, three channels) halved, the low-pass filter and the
 * downsampling of ms_ssim: each pixel the mean of a 2x2 block wholly inside the image, quadSum()
 * times 1/4, so (w/2) x (h/2) pixels, rounded down
 */
template <typename T>
std::vector<T> halved(int w, int h, const T *rgb) {
    const int hw = w / 2;
    const int hh = h / 2;
    std::vector<T> out(static_cast<std::size_t>(hw) * hh * 3);
    for(int by = 0; by < hh; ++by) {
        for(int bx = 0; bx < hw; ++bx) {
            for(int c = 0; c < 3; ++c) {
                out[(static_cast<std::size_t>(by) * hw + bx) * 3 + c] =
                    quadSum(rgb, w, 2 * bx, 2 * by, c) * T(0.25);
            }
        }
    }
    return out;
}

/**
 * @brief What ms_ssim needs of the target, computed once (msSsimStatisticsOf()): the target at
 * scales 2 to 5 (scale 1 is the target) and the SsimStatistics of every scale. Scale j + 1 is
 * scale j halved(); the rendered image is halved by the same steps, so an image and itself agree
 * at every scale.
 */
template <typename T>
struct MsSsimStatistics {
    std::array<std::vector<T>, MS_SSIM_SCALES - 1> scales; ///< the target at scales 2..5
    std::array<SsimStatistics<T>, MS_SSIM_SCALES> windows; ///< per scale 1..5
};

/** @brief The MsSsimStatistics of the image @p rgb (@p w x @p h, three channels) */
template <typename T>
MsSsimStatistics<T> msSsimStatisticsOf(int w, int h, const T *rgb) {
    MsSsimStatistics<T> s;
    s.windows[0] = ssimStatisticsOf(w, h, rgb);
    const T *from = rgb;
    for(int j = 1; j < MS_SSIM_SCALES; ++j) {
        s.scales[j - 1] = halved(scaleEdge(w, j - 1), scaleEdge(h, j - 1), from);
        from = s.scales[j - 1].data();
        s.windows[j] = ssimStatisticsOf(scaleEdge(w, j), scaleEdge(h, j), from);
    }
    return s;
}

/**
 * @brief The target image, loaded once from a PNG: width/height and W*H*3 RGB scalars in [0,1],
 * the fitness measure of the run and what the measure needs of the target beyond its pixels.
 */
struct Target {
    int width = 0;
    int height = 0;
    std::vector<gimage_fp_t> rgb; ///< size width*height*3
    FitnessMeasure measure = FitnessMeasure::PIXEL;
    Pyramid<gimage_fp_t> pyramid;          ///< filled for multi_resolution only
    SsimStatistics<gimage_fp_t> ssim;      ///< filled for ssim only
    MsSsimStatistics<gimage_fp_t> ms_ssim; ///< filled for ms_ssim only
    FlipStatistics<gimage_fp_t> flip;      ///< filled for flip only
};

/** @brief The process-wide target (set once before any evaluation). */
inline Target &mutableTarget() {
    static Target t;
    return t;
}
inline const Target &target() {
    return mutableTarget();
}

/**
 * @brief The shortest edge of a target the fitness measure @p measure has a window in: 11 for
 * ssim, 176 for ms_ssim (its coarsest scale, halved four times, holds an 11 x 11 window), 1 else
 */
constexpr int minimumEdge(FitnessMeasure measure) {
    if(measure == FitnessMeasure::MS_SSIM) {
        return (static_cast<int>(static_cast<unsigned>(SSIM_EDGE) << (MS_SSIM_SCALES - 1U)));
    }
    return measure == FitnessMeasure::SSIM ? SSIM_EDGE : 1;
}

/**
 * @brief The target of the image @p rgb (@p width x @p height, three channels) for the fitness
 * measure @p measure, with what the measure needs of it (for multi_resolution the block means, for
 * ssim the SsimStatistics, for ms_ssim the MsSsimStatistics, for flip the FlipStatistics). Throws
 * for an image the measure has no window in: smaller than 11 x 11 pixels for ssim, than 176 x 176
 * for ms_ssim (its coarsest scale, halved four times, holds no 11 x 11 window then); @p name names
 * the image in the message.
 */
inline Target targetOf(
    int width,
    int height,
    std::vector<gimage_fp_t> rgb,
    FitnessMeasure measure,
    const std::string &name = "the target"
) {
    const int edge = minimumEdge(measure);
    if(width < edge || height < edge) {
        throw std::runtime_error(
            "GMonaLisaProblem: the fitness measure '" + Gem::Common::enumName(measure) +
            "' needs a target of at least " + std::to_string(edge) + " x " + std::to_string(edge) +
            " pixels; '" + name + "' has " + std::to_string(width) + " x " + std::to_string(height)
        );
    }
    Target t;
    t.width = width;
    t.height = height;
    t.rgb = std::move(rgb);
    t.measure = measure;
    if(measure == FitnessMeasure::MULTI_RESOLUTION) {
        t.pyramid = pyramidOf(width, height, t.rgb.data());
    }
    if(measure == FitnessMeasure::SSIM) {
        t.ssim = ssimStatisticsOf(width, height, t.rgb.data());
    }
    if(measure == FitnessMeasure::MS_SSIM) {
        t.ms_ssim = msSsimStatisticsOf(width, height, t.rgb.data());
    }
    if(measure == FitnessMeasure::FLIP) {
        t.flip = flipStatisticsOf(width, height, t.rgb.data());
    }
    return t;
}

/**
 * @brief Loads @p path (PNG) into the process-wide target, with the fitness measure @p measure
 * of the run (targetOf()). Throws on failure and for an image the measure has no window in; a
 * refused load leaves the target as it was.
 */
inline void loadTarget(const std::string &path, FitnessMeasure measure = FitnessMeasure::PIXEL) {
    std::vector<float> rgbf;
    int width = 0;
    int height = 0;
    if(not loadImageToFloat(path, rgbf, width, height)) {
        throw std::runtime_error("GMonaLisaProblem: could not load target image '" + path + "'");
    }
    // loadImageToFloat yields float, the target's scalar
    mutableTarget() =
        targetOf(width, height, std::vector<gimage_fp_t>(rgbf.begin(), rgbf.end()), measure, path);
}

/** @brief The circumcircle of a triangle, in pixels: centre and squared radius. */
template <typename T>
struct Circle {
    T cx;
    T cy;
    T r2;
};

/** @brief The circumcircle of the triangle @p tri (10 genome scalars) on a @p w x @p h canvas. */
template <typename T>
Circle<T> circleOf(const T *tri, int w, int h) {
    const T radius = tri[2] * static_cast<T>(w < h ? w : h);
    return {tri[0] * static_cast<T>(w), tri[1] * static_cast<T>(h), radius * radius};
}

/** @brief The three corners (x1, y1, x2, y2, x3, y3) of the triangle @p tri, in pixels. */
template <typename T>
std::array<T, 6> cornersOf(const T *tri, int w, int h) {
    const T cx = tri[0] * static_cast<T>(w);
    const T cy = tri[1] * static_cast<T>(h);
    const T radius = tri[2] * static_cast<T>(w < h ? w : h);
    const T two_pi = T(2) * std::numbers::pi_v<T>;
    std::array<T, 6> c{};
    for(int k = 0; k < 3; ++k) {
        const T ang = tri[3 + k] * two_pi;
        c[k * 2 + 0] = cx + radius * std::cos(ang);
        c[k * 2 + 1] = cy + radius * std::sin(ang);
    }
    return c;
}

/**
 * @brief Whether the circle @p c can touch a pixel centre of the tile whose top left pixel is
 * (@p x0, @p y0): its squared distance from the rectangle of the tile's pixel centres, with the
 * margin TILE_MARGIN (conservative, see there).
 */
template <typename T>
bool circleTouchesTile(int x0, int y0, const Circle<T> &c) {
    const T lo_x = static_cast<T>(x0) + T(0.5);
    const T hi_x = static_cast<T>(x0 + TILE) - T(0.5);
    const T lo_y = static_cast<T>(y0) + T(0.5);
    const T hi_y = static_cast<T>(y0 + TILE) - T(0.5);
    const T ex = std::max(T(0), std::max(lo_x - c.cx, c.cx - hi_x));
    const T ey = std::max(T(0), std::max(lo_y - c.cy, c.cy - hi_y));
    return ex * ex + ey * ey <= c.r2 * TILE_MARGIN<T>;
}

/** @brief The circumcircle test of the pixel centre (@p px, @p py). */
template <typename T>
bool insideCircle(T px, T py, const Circle<T> &c) {
    const T dx = px - c.cx;
    const T dy = py - c.cy;
    return dx * dx + dy * dy <= c.r2;
}

/**
 * @brief The exact test of the pixel centre (@p px, @p py) against the triangle with the corners
 * @p c: the three edge signs (a point on an edge is inside).
 */
template <typename T>
bool insideTriangle(T px, T py, const T *c) {
    const T x1 = c[0];
    const T y1 = c[1];
    const T x2 = c[2];
    const T y2 = c[3];
    const T x3 = c[4];
    const T y3 = c[5];
    const T d1 = (px - x2) * (y1 - y2) - (py - y2) * (x1 - x2);
    const T d2 = (px - x3) * (y2 - y3) - (py - y3) * (x2 - x3);
    const T d3 = (px - x1) * (y3 - y1) - (py - y1) * (x3 - x1);
    const bool has_neg = (d1 < 0) || (d2 < 0) || (d3 < 0);
    const bool has_pos = (d1 > 0) || (d2 > 0) || (d3 > 0);
    return not(has_neg && has_pos);
}

/** @brief Blends the colour of the triangle @p tri over the colour (@p r, @p g, @p b). */
template <typename T>
void blend(T &r, T &g, T &b, const T *tri) {
    const T a = tri[9];
    r = (T(1) - a) * r + a * tri[6];
    g = (T(1) - a) * g + a * tri[7];
    b = (T(1) - a) * b + a * tri[8];
}

//! [monalisa-score#1]
/** @brief The deviation of one channel: the rational saturation of the difference. */
template <typename T>
T deviation(T target, T colour) {
    const T d = target - colour;
    return d * d / (d * d + RSF_FACTOR<T>);
}
//! [monalisa-score#1]

/**
 * @brief Joins the parts of the sum in double, in a fixed tree: inside each group of PART_GROUP
 * parts pairwise at the distances 16, 8, 4, 2, 1 (on the GPU a warp's shuffle), then the group
 * sums at the distances 4, 2, 1.
 */
template <typename T>
double joinParts(const std::array<T, TILE_PARTS> &parts) {
    std::array<double, TILE_PARTS> v{};
    std::copy(parts.begin(), parts.end(), v.begin());
    constexpr int N_GROUPS = TILE_PARTS / PART_GROUP;
    std::array<double, N_GROUPS> groups{};
    for(int g = 0; g < N_GROUPS; ++g) {
        double *const w = v.data() + static_cast<std::ptrdiff_t>(g) * PART_GROUP;
        for(int s = PART_GROUP / 2; s > 0; s /= 2) {
            for(int i = 0; i < s; ++i) {
                w[i] += w[i + s];
            }
        }
        groups[g] = w[0];
    }
    for(int s = N_GROUPS / 2; s > 0; s /= 2) {
        for(int i = 0; i < s; ++i) {
            groups[i] += groups[i + s];
        }
    }
    return groups[0];
}

/** @brief The per-call storage of the renderer, kept between calls to save allocations. */
template <typename T>
struct RenderScratch {
    std::vector<Circle<T>> circles;
    std::vector<std::array<T, 6>> corners;
    std::vector<int> tile_list; ///< the triangles of the current tile, in genome order
    std::vector<T> image;       ///< the rendered image, for ssim, ms_ssim and flip
    std::vector<T> rows;        ///< its row moments (rowMomentsOf()), for ssim and ms_ssim
    std::vector<std::array<T, FLIP_ROW_SUMS>> flip_rows; ///< its row sums (flipRowSums()), for flip
};

/**
 * @brief Renders the flat genome @p params (dim = 10*NT+3) over a @p w x @p h canvas, tile by tile,
 * and hands every pixel to @p pixel as (x, y, index inside the tile, r, g, b); after the pixels of
 * a tile, @p tile_done gets its top left pixel (x0, y0).
 */
template <typename T, typename pixel_function_type, typename tile_function_type>
// NOLINTNEXTLINE(readability-function-size) -- the steps of the kernel in its order (tile, pixel, triangle), so the CPU and the GPU sum alike
void renderTiles(
    const T *params,
    int dim,
    int w,
    int h,
    RenderScratch<T> &scratch,
    const pixel_function_type &pixel,
    const tile_function_type &tile_done
) {
    const int n_triangles = (dim - 3) / 10;
    const T *const bg = params + 10 * n_triangles;
    scratch.circles.resize(static_cast<std::size_t>(n_triangles));
    scratch.corners.resize(static_cast<std::size_t>(n_triangles));
    for(int t = 0; t < n_triangles; ++t) {
        scratch.circles[t] = circleOf(params + t * 10, w, h);
        scratch.corners[t] = cornersOf(params + t * 10, w, h);
    }
    for(int y0 = 0; y0 < h; y0 += TILE) {
        for(int x0 = 0; x0 < w; x0 += TILE) {
            scratch.tile_list.clear();
            for(int t = 0; t < n_triangles; ++t) {
                if(circleTouchesTile(x0, y0, scratch.circles[t])) {
                    scratch.tile_list.push_back(t);
                }
            }
            for(int k = 0; k < TILE_PARTS; ++k) {
                const int x = x0 + k % TILE;
                const int y = y0 + k / TILE;
                if(x >= w || y >= h) {
                    continue;
                }
                const T px = static_cast<T>(x) + T(0.5);
                const T py = static_cast<T>(y) + T(0.5);
                T r = bg[0];
                T g = bg[1];
                T b = bg[2];
                for(const int t : scratch.tile_list) {
                    if(insideCircle(px, py, scratch.circles[t]) &&
                       insideTriangle(px, py, scratch.corners[t].data())) {
                        blend(r, g, b, params + t * 10);
                    }
                }
                pixel(x, y, k, r, g, b);
            }
            tile_done(x0, y0);
        }
    }
}

/** @brief renderTiles() without a step after each tile. */
template <typename T, typename pixel_function_type>
void renderTiles(
    const T *params,
    int dim,
    int w,
    int h,
    RenderScratch<T> &scratch,
    const pixel_function_type &pixel
) {
    renderTiles(params, dim, w, h, scratch, pixel, [](int, int) {});
}

//! [monalisa-score#2]
/**
 * @brief Renders the flat genome @p params (dim = 10*NT+3) over a @p w x @p h canvas and returns
 * the rational-saturation deviation from @p target_rgb (W*H*3), summed as described above.
 */
template <typename T>
T score(const T *params, int dim, int w, int h, const T *target_rgb, RenderScratch<T> &scratch) {
    std::array<T, TILE_PARTS> parts{};
    renderTiles(params, dim, w, h, scratch, [&](int x, int y, int k, T r, T g, T b) {
        const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 3;
        parts[k] += deviation(target_rgb[idx], r);
        parts[k] += deviation(target_rgb[idx + 1], g);
        parts[k] += deviation(target_rgb[idx + 2], b);
    });
    return static_cast<T>(joinParts(parts));
}
//! [monalisa-score#2]

/**
 * @brief The deviation of a block whose colour sums (@p r, @p g, @p b) times @p scale are its
 * means from the target's block means @p t, the three channels in order.
 */
template <typename T>
T blockDeviation(const T *t, T scale, T r, T g, T b) {
    return deviation(t[0], r * scale) + deviation(t[1], g * scale) + deviation(t[2], b * scale);
}

/**
 * @brief The measure multi_resolution: score() plus, per tile, the weighted deviations of the 2x2
 * and 4x4 block means from those of the target (@p pyramid, see Pyramid). A block's weighted
 * deviation is added to the part of its top left pixel, after that pixel's own deviation, as in
 * the kernel.
 */
template <typename T>
// NOLINTNEXTLINE(readability-function-size) -- the steps of the kernel in its order (tile, block, channel), so the CPU and the GPU sum alike
T scoreMultiResolution(
    const T *params,
    int dim,
    int w,
    int h,
    const T *target_rgb,
    const Pyramid<T> &pyramid,
    RenderScratch<T> &scratch
) {
    constexpr int E1 = TILE / LEVEL1_EDGE; // the 2x2 blocks along a tile's edge
    constexpr int E2 = TILE / LEVEL2_EDGE;
    std::array<T, TILE_PARTS> parts{};
    std::array<T, std::size_t{TILE_PARTS} * 3> tile{}; // the tile's colours (0 outside the image)
    std::array<T, std::size_t{E1} * E1 * 3> sums1{};   // the tile's 2x2 sums
    const auto pixel = [&](int x, int y, int k, T r, T g, T b) {
        const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 3;
        parts[k] += deviation(target_rgb[idx], r);
        parts[k] += deviation(target_rgb[idx + 1], g);
        parts[k] += deviation(target_rgb[idx + 2], b);
        tile[k * 3 + 0] = r;
        tile[k * 3 + 1] = g;
        tile[k * 3 + 2] = b;
    };
    const auto coarse = [&](int x0, int y0) {
        for(int by = 0; by < E1; ++by) {
            for(int bx = 0; bx < E1; ++bx) {
                T *const s = sums1.data() + (by * E1 + bx) * 3;
                for(int c = 0; c < 3; ++c) {
                    s[c] = quadSum(tile.data(), TILE, 2 * bx, 2 * by, c);
                }
                const int x = x0 + 2 * bx;
                const int y = y0 + 2 * by;
                if(x + 1 < w && y + 1 < h) {
                    const T *t = pyramid.level1.data() +
                                 (static_cast<std::size_t>(y / 2) * (w / 2) + x / 2) * 3;
                    const T weighted =
                        pyramid.weight1 * blockDeviation(t, T(0.25), s[0], s[1], s[2]);
                    parts[(2 * by) * TILE + 2 * bx] += weighted;
                }
            }
        }
        for(int by = 0; by < E2; ++by) {
            for(int bx = 0; bx < E2; ++bx) {
                const int x = x0 + 4 * bx;
                const int y = y0 + 4 * by;
                if(x + 3 < w && y + 3 < h) {
                    std::array<T, 3> s{};
                    for(int c = 0; c < 3; ++c) {
                        s[c] = quadSum(sums1.data(), E1, 2 * bx, 2 * by, c);
                    }
                    const T *t = pyramid.level2.data() +
                                 (static_cast<std::size_t>(y / 4) * (w / 4) + x / 4) * 3;
                    const T weighted =
                        pyramid.weight2 * blockDeviation(t, T(0.0625), s[0], s[1], s[2]);
                    parts[(4 * by) * TILE + 4 * bx] += weighted;
                }
            }
        }
        tile.fill(T(0));
    };
    renderTiles(params, dim, w, h, scratch, pixel, coarse);
    return static_cast<T>(joinParts(parts));
}

/**
 * @brief Visits the windows wholly inside the image @p rendered with the target @p target_rgb
 * (both @p w x @p h) and the target's statistics @p stats as the kernel visits them: tile by tile,
 * row by row, in a tile by the index k of their centre, and per window the channels R, G, B; hands
 * each to @p window as (k, channel, windowMoments(), the target's mean and variance). @p rows holds
 * the row moments between calls.
 */
template <typename T, typename window_function_type>
void visitWindows(
    int w,
    int h,
    const T *rendered,
    const T *target_rgb,
    const SsimStatistics<T> &stats,
    std::vector<T> &rows,
    const window_function_type &window
) {
    const int cw = w - 2 * SSIM_RADIUS; // the window centres along a row
    const int ch = h - 2 * SSIM_RADIUS; // and along a column
    rowMomentsOf(w, h, rendered, target_rgb, stats.weights.data(), rows);
    for(int y0 = 0; y0 < h; y0 += TILE) {
        for(int x0 = 0; x0 < w; x0 += TILE) {
            for(int k = 0; k < TILE_PARTS; ++k) {
                const int x = x0 + k % TILE - SSIM_RADIUS; // the window's top left pixel
                const int y = y0 + k / TILE - SSIM_RADIUS;
                if(x < 0 || y < 0 || x >= cw || y >= ch) {
                    continue;
                }
                const T *const s = stats.target.data() + (static_cast<std::size_t>(y) * cw + x) * 6;
                for(int c = 0; c < 3; ++c) {
                    window(
                        k,
                        c,
                        windowMoments(rows.data(), cw, x, y, c, stats.weights.data()),
                        s[2 * static_cast<std::ptrdiff_t>(c)],
                        s[2 * static_cast<std::ptrdiff_t>(c) + 1]
                    );
                }
            }
        }
    }
}

/**
 * @brief The sum of 1 - SSIM over the windows wholly inside the image and the three channels, of
 * the image @p rendered against the target @p target_rgb (both @p w x @p h) with the target's
 * statistics @p stats: a linear function of 1 - the mean SSIM, 0 for identical images. @p rows
 * holds the row moments between calls. Window k adds its channels' terms to part k (visitWindows()).
 */
template <typename T>
T dissimilarityOf(
    int w,
    int h,
    const T *rendered,
    const T *target_rgb,
    const SsimStatistics<T> &stats,
    std::vector<T> &rows
) {
    std::array<T, TILE_PARTS> parts{};
    visitWindows(
        w,
        h,
        rendered,
        target_rgb,
        stats,
        rows,
        [&](int k, int, const auto &m, T my, T vy) { parts[k] += windowDissimilarity(m, my, vy); }
    );
    return static_cast<T>(joinParts(parts));
}

/** @brief Per scale of ms_ssim and channel, the sum of the terms of its windows */
using MsSsimSums = std::array<std::array<double, 3>, MS_SSIM_SCALES>;

/**
 * @brief 1 - MS-SSIM, summed over the channels, from the sums @p sums of the windows' terms of an
 * image of @p w x @p h pixels: per scale j the mean term m_j (the sum over the (W_j - 10)(H_j - 10)
 * windows), the scale's mean c s (or SSIM at scale 5) 1 - m_j, and per channel
 *   MS-SSIM = prod_j (1 - m_j)^e_j,   1 - MS-SSIM = -expm1(sum_j e_j log1p(-m_j))
 * (e_j MS_SSIM_EXPONENTS; nothing cancels, so a value near 0 keeps its digits). A mean c s of 0 or
 * less has no real power: MS-SSIM is 0 then. 0 for an image and itself (all sums 0).
 */
inline double msSsimDissimilarity(const MsSsimSums &sums, int w, int h) {
    double total = 0.;
    for(int c = 0; c < 3; ++c) {
        double log_ms = 0.;
        bool none = false;
        for(int j = 0; j < MS_SSIM_SCALES; ++j) {
            const double windows = static_cast<double>(scaleEdge(w, j) - 2 * SSIM_RADIUS) *
                                   static_cast<double>(scaleEdge(h, j) - 2 * SSIM_RADIUS);
            const double mean = sums[j][c] / windows;
            none = none || mean >= 1.;
            log_ms += none ? 0. : MS_SSIM_EXPONENTS[j] * std::log1p(-mean);
        }
        total += none ? 1. : -std::expm1(log_ms);
    }
    return total;
}

/**
 * @brief The measure ms_ssim of the image @p rendered against the target @p target_rgb (both
 * @p w x @p h, at least minimumEdge(FitnessMeasure::MS_SSIM) on each side) with the target's statistics @p stats: per
 * channel 1 - MS-SSIM (msSsimDissimilarity()), summed, so in [0, 3]. Scale 1 is the image, each
 * further one the one before halved(); at scales 1 to 4 a window adds 1 - c s
 * (windowContrastDissimilarity()), at scale 5 1 - SSIM (windowDissimilarity()), each to the part of
 * its index and channel (visitWindows()); the parts of a scale and channel are joined
 * (joinParts()). @p rows holds the row moments between calls.
 */
template <typename T>
T msSsimOf(
    int w,
    int h,
    const T *rendered,
    const T *target_rgb,
    const MsSsimStatistics<T> &stats,
    std::vector<T> &rows
) {
    MsSsimSums sums{};
    std::vector<T> image;
    const T *x = rendered;
    const T *y = target_rgb;
    for(int j = 0; j < MS_SSIM_SCALES; ++j) {
        if(j > 0) {
            image = halved(scaleEdge(w, j - 1), scaleEdge(h, j - 1), x);
            x = image.data();
            y = stats.scales[j - 1].data();
        }
        const bool luminance = j == MS_SSIM_SCALES - 1;
        std::array<std::array<T, TILE_PARTS>, 3> parts{};
        visitWindows(
            scaleEdge(w, j),
            scaleEdge(h, j),
            x,
            y,
            stats.windows[j],
            rows,
            [&](int k, int c, const auto &m, T my, T vy) {
                parts[c][k] += luminance ? windowDissimilarity(m, my, vy)
                                         : windowContrastDissimilarity(m, my, vy);
            }
        );
        for(int c = 0; c < 3; ++c) {
            sums[j][c] = joinParts(parts[c]);
        }
    }
    return static_cast<T>(msSsimDissimilarity(sums, w, h));
}

/** @brief Renders the flat genome @p params (dim = 10*NT+3) over a @p w x @p h canvas into scratch.image */
template <typename T>
void renderImage(const T *params, int dim, int w, int h, RenderScratch<T> &scratch) {
    scratch.image.resize(static_cast<std::size_t>(w) * h * 3);
    renderTiles(params, dim, w, h, scratch, [&](int x, int y, int, T r, T g, T b) {
        T *const px = scratch.image.data() + (static_cast<std::size_t>(y) * w + x) * 3;
        px[0] = r;
        px[1] = g;
        px[2] = b;
    });
}

/**
 * @brief The measure ssim: renders the flat genome @p params (dim = 10*NT+3) over a @p w x @p h
 * canvas and returns dissimilarityOf() the rendered image and the target @p target_rgb.
 */
template <typename T>
T scoreSsim(
    const T *params,
    int dim,
    int w,
    int h,
    const T *target_rgb,
    const SsimStatistics<T> &stats,
    RenderScratch<T> &scratch
) {
    renderImage(params, dim, w, h, scratch);
    return dissimilarityOf(w, h, scratch.image.data(), target_rgb, stats, scratch.rows);
}

/**
 * @brief The measure ms_ssim: renders the flat genome @p params (dim = 10*NT+3) over a @p w x @p h
 * canvas and returns msSsimOf() the rendered image and the target @p target_rgb.
 */
template <typename T>
T scoreMsSsim(
    const T *params,
    int dim,
    int w,
    int h,
    const T *target_rgb,
    const MsSsimStatistics<T> &stats,
    RenderScratch<T> &scratch
) {
    renderImage(params, dim, w, h, scratch);
    return msSsimOf(w, h, scratch.image.data(), target_rgb, stats, scratch.rows);
}

/**
 * @brief The mean FLIP value (flipValue()) over the pixels of the image @p rendered against the
 * target @p target_rgb (both @p w x @p h, sRGB in [0,1]) with the target's statistics @p stats: in
 * [0,1], 0 for identical images. (The mean is the single number the errata of the paper recommend.)
 * The difference of the linear colours is filtered; pixel k of a tile adds its value to part k, tile
 * by tile, as in the kernel. @p rendered is overwritten; @p rows holds the row sums between calls.
 */
template <typename T>
T flipOf(
    int w,
    int h,
    std::vector<T> &rendered,
    const T *target_rgb,
    const FlipStatistics<T> &stats,
    std::vector<std::array<T, FLIP_ROW_SUMS>> &rows
) {
    for(std::size_t i = 0; i < rendered.size(); i += 3) {
        const auto o = opponentOf(
            stats.constants.to_xyz,
            linearOf(rendered[i]) - linearOf(target_rgb[i]),
            linearOf(rendered[i + 1]) - linearOf(target_rgb[i + 1]),
            linearOf(rendered[i + 2]) - linearOf(target_rgb[i + 2])
        );
        std::ranges::copy(o, rendered.begin() + static_cast<std::ptrdiff_t>(i));
    }
    flipRowSumsOf(w, h, rendered.data(), stats.constants, rows);
    std::array<T, TILE_PARTS> parts{};
    for(int y0 = 0; y0 < h; y0 += TILE) {
        for(int x0 = 0; x0 < w; x0 += TILE) {
            for(int k = 0; k < TILE_PARTS; ++k) {
                const int x = x0 + k % TILE;
                const int y = y0 + k / TILE;
                if(x < w && y < h) {
                    parts[k] += flipValue(
                        flipColumnSums(rows, w, h, x, y, stats.constants),
                        stats.target.data() +
                            (static_cast<std::size_t>(y) * w + x) * FLIP_TARGET_SCALARS,
                        stats.constants
                    );
                }
            }
        }
    }
    return static_cast<T>(joinParts(parts) / (static_cast<double>(w) * h));
}

/**
 * @brief The measure flip: renders the flat genome @p params (dim = 10*NT+3) over a @p w x @p h
 * canvas and returns flipOf() the rendered image and the target @p target_rgb.
 */
template <typename T>
T scoreFlip(
    const T *params,
    int dim,
    int w,
    int h,
    const T *target_rgb,
    const FlipStatistics<T> &stats,
    RenderScratch<T> &scratch
) {
    renderImage(params, dim, w, h, scratch);
    return flipOf(w, h, scratch.image, target_rgb, stats, scratch.flip_rows);
}

/**
 * @brief Renders the flat genome @p params (dim = 10*NT+3) into an 8-bit RGB buffer (W*H*3 bytes,
 * row-major, 3 bytes per pixel) using the SAME rasterisation as score(). This is what the
 * image-output monitor saves to disk so the evolving candidate can be watched as a picture.
 */
template <typename T>
void renderToRGB(const T *params, int dim, int w, int h, std::vector<unsigned char> &rgb_out) {
    rgb_out.resize(static_cast<std::size_t>(w) * h * 3);
    auto to_byte = [](T v) -> unsigned char {
        return static_cast<unsigned char>(std::clamp(v, T(0), T(1)) * T(255) + T(0.5));
    };
    RenderScratch<T> scratch;
    renderTiles(params, dim, w, h, scratch, [&](int x, int y, int, T r, T g, T b) {
        const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 3;
        rgb_out[idx + 0] = to_byte(r);
        rgb_out[idx + 1] = to_byte(g);
        rgb_out[idx + 2] = to_byte(b);
    });
}

/** @brief The score of the genome @p params (dim scalars) against @p t with its fitness measure */
inline gimage_fp_t
scoreOf(const Target &t, const gimage_fp_t *params, int dim, RenderScratch<gimage_fp_t> &scratch) {
    if(t.measure == FitnessMeasure::FLIP) {
        return scoreFlip(params, dim, t.width, t.height, t.rgb.data(), t.flip, scratch);
    }
    if(t.measure == FitnessMeasure::MS_SSIM) {
        return scoreMsSsim(params, dim, t.width, t.height, t.rgb.data(), t.ms_ssim, scratch);
    }
    if(t.measure == FitnessMeasure::SSIM) {
        return scoreSsim(params, dim, t.width, t.height, t.rgb.data(), t.ssim, scratch);
    }
    if(t.measure == FitnessMeasure::MULTI_RESOLUTION) {
        return scoreMultiResolution(
            params,
            dim,
            t.width,
            t.height,
            t.rgb.data(),
            t.pyramid,
            scratch
        );
    }
    return score(params, dim, t.width, t.height, t.rgb.data(), scratch);
}

/**
 * @brief Convenience: score a genome against the process-wide target with the run's fitness
 * measure (scoreOf()). Throws a std::runtime_error if no target has been loaded in this process, so
 * that an evaluation without a target fails instead of scoring nothing.
 */
inline gimage_fp_t scoreAgainstTarget(const gimage_fp_t *params, int dim) {
    const Target &t = target();
    if(t.width <= 0 || t.height <= 0 || t.rgb.empty()) {
        throw std::runtime_error(
            "GMonaLisaProblem: no target image is loaded in this process; load it with loadTarget()"
            " before any evaluation (in a networked run also in every client)"
        );
    }
    static thread_local RenderScratch<gimage_fp_t> scratch;
    return scoreOf(t, params, dim, scratch);
}

} /* namespace Gem::Geneva::MonaLisa */
