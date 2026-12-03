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
#include "common/GCommonEnums.hpp"

/**
 * Shared CPU math for the Mona-Lisa problem of the example cuda-worker. The fitness of a candidate
 * is the deviation of the alpha-blended triangle superimposition from a TARGET image, summed per
 * pixel and channel through a rational saturation function.
 *
 * These pure host functions back the individual's evaluate() (CPU); the runtime CUDA kernels
 * (kernels/monalisa_eval_*.cu) take the SAME steps in the same order, so a CPU run (via a CPU
 * consumer such as --consumer stc) and a GPU run stay comparable and the GPU can be cross-checked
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
 * (scoreMultiResolution(), Pyramid). The kernels are compiled for the measure of the run.
 *
 * What remains different between the two sides is the rounding of single operations: nvcc
 * contracts a multiply and an add into one fused operation, and the device sine and cosine may
 * differ from the host's in the last bit. The parity test in GImageIndividualTests.cpp states the
 * largest deviation measured.
 *
 * The functions are templates over the scalar, so that the tests can check both kernels; the
 * example itself uses gimage_fp_t (GImageScalar.hpp), FLOAT by default (the CMake option
 * GIMAGE_USE_FLOAT is ON), or DOUBLE when that option is OFF.
 *
 * Genome layout (flat, == the GGenome::parameterValues() order; alpha-sort disabled so order is canonical):
 *   per triangle (10 scalars): cx, cy, radius, angle1, angle2, angle3, r, g, b, alpha   (all in [0,1])
 *   then the background colour (3 scalars): bgR, bgG, bgB.   dim = 10*nTriangles + 3.
 */
namespace Gem::Geneva::MonaLisa {

/** @brief The edge of a square tile, in pixels. */
constexpr int TILE = 16;
/** @brief The pixels of a tile = the parts of the sum = the threads of a block on the GPU. */
constexpr int TILE_PARTS = TILE * TILE;
/** @brief The parts that are joined first, one group each (a warp on the GPU). */
constexpr int PART_GROUP = 32;

/** @brief The factor of the rational saturation function. */
template <typename T>
constexpr T RSF_FACTOR = T(0.04);

/**
 * @brief The relative margin of the tile test: a squared distance computed in T is within a few
 * units of rounding of the exact value, far less than 2^-16, so with this margin the tile test
 * never misses a triangle the per-pixel circle test accepts.
 */
template <typename T>
constexpr T TILE_MARGIN = T(1) + T(1) / T(65536);

/**
 * @brief What the fitness measures: the deviation of the pixels from the target (`pixel`), or in
 * addition that of the 2x2 and 4x4 block means (`multi_resolution`). `ssim` and `ms_ssim` are
 * named but not built yet; they are refused when the target is loaded.
 */
enum class FitnessMeasure {
    pixel = 0,
    multi_resolution = 1,
    ssim = 2,
    ms_ssim = 3
};

} /* namespace Gem::Geneva::MonaLisa */

namespace Gem::Common {
/** @brief The names of the fitness measures, as the configuration names them (see enum_names_v) */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::MonaLisa::FitnessMeasure> =
    std::to_array<std::pair<Gem::Geneva::MonaLisa::FitnessMeasure, std::string_view>>(
        {{Gem::Geneva::MonaLisa::FitnessMeasure::pixel, "pixel"},
         {Gem::Geneva::MonaLisa::FitnessMeasure::multi_resolution, "multi_resolution"},
         {Gem::Geneva::MonaLisa::FitnessMeasure::ssim, "ssim"},
         {Gem::Geneva::MonaLisa::FitnessMeasure::ms_ssim, "ms_ssim"}}
    );
} /* namespace Gem::Common */

namespace Gem::Geneva::MonaLisa {

/** @brief The edge of the blocks of the coarse levels of multi_resolution, in pixels */
constexpr int LEVEL1_EDGE = 2;
constexpr int LEVEL2_EDGE = 4;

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

/** @brief The Pyramid of the image @p rgb (@p W x @p H, three channels). */
template <typename T>
Pyramid<T> pyramidOf(int W, int H, const T *rgb) {
    const int W1 = W / LEVEL1_EDGE, H1 = H / LEVEL1_EDGE;
    const int W2 = W / LEVEL2_EDGE, H2 = H / LEVEL2_EDGE;
    std::vector<T> sums1(static_cast<std::size_t>(W1) * H1 * 3);
    for(int by = 0; by < H1; ++by) {
        for(int bx = 0; bx < W1; ++bx) {
            for(int c = 0; c < 3; ++c) {
                sums1[(static_cast<std::size_t>(by) * W1 + bx) * 3 + c] =
                    quadSum(rgb, W, 2 * bx, 2 * by, c);
            }
        }
    }
    Pyramid<T> p;
    p.level1.resize(sums1.size());
    for(std::size_t i = 0; i < sums1.size(); ++i) {
        p.level1[i] = sums1[i] * T(0.25);
    }
    p.level2.resize(static_cast<std::size_t>(W2) * H2 * 3);
    for(int by = 0; by < H2; ++by) {
        for(int bx = 0; bx < W2; ++bx) {
            for(int c = 0; c < 3; ++c) {
                p.level2[(static_cast<std::size_t>(by) * W2 + bx) * 3 + c] =
                    quadSum(sums1.data(), W1, 2 * bx, 2 * by, c) * T(0.0625);
            }
        }
    }
    const T pixels = static_cast<T>(static_cast<double>(W) * H);
    p.weight1 = W1 * H1 > 0 ? pixels / static_cast<T>(W1 * H1) : T(0);
    p.weight2 = W2 * H2 > 0 ? pixels / static_cast<T>(W2 * H2) : T(0);
    return p;
}

/** @brief The target image, loaded once from a PNG: width/height and W*H*3 RGB scalars in [0,1],
 *  the fitness measure of the run and, for multi_resolution, the target's block means. */
struct Target {
    int width = 0;
    int height = 0;
    std::vector<gimage_fp_t> rgb; ///< size width*height*3
    FitnessMeasure measure = FitnessMeasure::pixel;
    Pyramid<gimage_fp_t> pyramid; ///< filled for multi_resolution only
};

/** @brief The process-wide target (set once before any evaluation). */
inline Target &mutableTarget() {
    static Target t;
    return t;
}
inline const Target &target() {
    return mutableTarget();
}

/** @brief Refuses a fitness measure that is named but not built yet (ssim, ms_ssim). */
inline void refuseUnbuiltMeasure(FitnessMeasure measure) {
    if(measure == FitnessMeasure::ssim || measure == FitnessMeasure::ms_ssim) {
        throw std::runtime_error(
            "GMonaLisaProblem: the fitness measure '" + Gem::Common::enumName(measure) +
            "' is not built yet; the measures built are pixel and multi_resolution"
        );
    }
}

/** @brief Loads @p path (PNG) into the process-wide target, with the fitness measure @p measure
 *  of the run (for multi_resolution with the target's block means). Throws on failure and for a
 *  measure not built yet. */
inline void loadTarget(const std::string &path, FitnessMeasure measure = FitnessMeasure::pixel) {
    refuseUnbuiltMeasure(measure);
    std::vector<float> rgbf;
    int w = 0;
    int h = 0;
    if(not Gem::Common::loadImageToFloat(path, rgbf, w, h)) {
        throw std::runtime_error("GMonaLisaProblem: could not load target image '" + path + "'");
    }
    Target &t = mutableTarget();
    t.width = w;
    t.height = h;
    // loadImageToFloat always yields float; assign into the (possibly double) target buffer.
    t.rgb.assign(rgbf.begin(), rgbf.end());
    t.measure = measure;
    t.pyramid = measure == FitnessMeasure::multi_resolution ? pyramidOf(w, h, t.rgb.data())
                                                            : Pyramid<gimage_fp_t>{};
}

/** @brief The circumcircle of a triangle, in pixels: centre and squared radius. */
template <typename T>
struct Circle {
    T cx;
    T cy;
    T r2;
};

/** @brief The circumcircle of the triangle @p tri (10 genome scalars) on a @p W x @p H canvas. */
template <typename T>
Circle<T> circleOf(const T *tri, int W, int H) {
    const T radius = tri[2] * static_cast<T>(W < H ? W : H);
    return {tri[0] * static_cast<T>(W), tri[1] * static_cast<T>(H), radius * radius};
}

/** @brief The three corners (x1, y1, x2, y2, x3, y3) of the triangle @p tri, in pixels. */
template <typename T>
std::array<T, 6> cornersOf(const T *tri, int W, int H) {
    const T cx = tri[0] * static_cast<T>(W);
    const T cy = tri[1] * static_cast<T>(H);
    const T radius = tri[2] * static_cast<T>(W < H ? W : H);
    const T twoPi = T(2) * std::numbers::pi_v<T>;
    std::array<T, 6> c{};
    for(int k = 0; k < 3; ++k) {
        const T ang = tri[3 + k] * twoPi;
        c[k * 2 + 0] = cx + radius * std::cos(ang);
        c[k * 2 + 1] = cy + radius * std::sin(ang);
    }
    return c;
}

/** @brief Whether the circle @p c can touch a pixel centre of the tile whose top left pixel is
 *  (@p x0, @p y0): its squared distance from the rectangle of the tile's pixel centres, with the
 *  margin TILE_MARGIN (conservative, see there). */
template <typename T>
bool circleTouchesTile(int x0, int y0, const Circle<T> &c) {
    const T loX = static_cast<T>(x0) + T(0.5);
    const T hiX = static_cast<T>(x0 + TILE) - T(0.5);
    const T loY = static_cast<T>(y0) + T(0.5);
    const T hiY = static_cast<T>(y0 + TILE) - T(0.5);
    const T ex = std::max(T(0), std::max(loX - c.cx, c.cx - hiX));
    const T ey = std::max(T(0), std::max(loY - c.cy, c.cy - hiY));
    return ex * ex + ey * ey <= c.r2 * TILE_MARGIN<T>;
}

/** @brief The circumcircle test of the pixel centre (@p px, @p py). */
template <typename T>
bool insideCircle(T px, T py, const Circle<T> &c) {
    const T dx = px - c.cx;
    const T dy = py - c.cy;
    return dx * dx + dy * dy <= c.r2;
}

/** @brief The exact test of the pixel centre (@p px, @p py) against the triangle with the corners
 *  @p c: the three edge signs (a point on an edge is inside). */
template <typename T>
bool insideTriangle(T px, T py, const T *c) {
    const T x1 = c[0], y1 = c[1], x2 = c[2], y2 = c[3], x3 = c[4], y3 = c[5];
    const T d1 = (px - x2) * (y1 - y2) - (py - y2) * (x1 - x2);
    const T d2 = (px - x3) * (y2 - y3) - (py - y3) * (x2 - x3);
    const T d3 = (px - x1) * (y3 - y1) - (py - y1) * (x3 - x1);
    const bool hasNeg = (d1 < 0) || (d2 < 0) || (d3 < 0);
    const bool hasPos = (d1 > 0) || (d2 > 0) || (d3 > 0);
    return not(hasNeg && hasPos);
}

/** @brief Blends the colour of the triangle @p tri over the colour (@p r, @p g, @p b). */
template <typename T>
void blend(T &r, T &g, T &b, const T *tri) {
    const T a = tri[9];
    r = (T(1) - a) * r + a * tri[6];
    g = (T(1) - a) * g + a * tri[7];
    b = (T(1) - a) * b + a * tri[8];
}

/** @brief The deviation of one channel: the rational saturation of the difference. */
template <typename T>
T deviation(T target, T colour) {
    const T d = target - colour;
    return d * d / (d * d + RSF_FACTOR<T>);
}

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
        double *const w = v.data() + g * PART_GROUP;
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
    std::vector<int> tileList; ///< the triangles of the current tile, in genome order
};

/**
 * @brief Renders the flat genome @p params (dim = 10*NT+3) over a @p W x @p H canvas, tile by tile,
 * and hands every pixel to @p pixel as (x, y, index inside the tile, r, g, b); after the pixels of
 * a tile, @p tileDone gets its top left pixel (x0, y0).
 */
template <typename T, typename PixelFunction, typename TileFunction>
void renderTiles(
    const T *params,
    int dim,
    int W,
    int H,
    RenderScratch<T> &scratch,
    PixelFunction &&pixel,
    TileFunction &&tileDone
) {
    const int NT = (dim - 3) / 10;
    const T *const bg = params + 10 * NT;
    scratch.circles.resize(static_cast<std::size_t>(NT));
    scratch.corners.resize(static_cast<std::size_t>(NT));
    for(int t = 0; t < NT; ++t) {
        scratch.circles[t] = circleOf(params + t * 10, W, H);
        scratch.corners[t] = cornersOf(params + t * 10, W, H);
    }
    for(int y0 = 0; y0 < H; y0 += TILE) {
        for(int x0 = 0; x0 < W; x0 += TILE) {
            scratch.tileList.clear();
            for(int t = 0; t < NT; ++t) {
                if(circleTouchesTile(x0, y0, scratch.circles[t])) {
                    scratch.tileList.push_back(t);
                }
            }
            for(int k = 0; k < TILE_PARTS; ++k) {
                const int x = x0 + k % TILE;
                const int y = y0 + k / TILE;
                if(x >= W || y >= H) {
                    continue;
                }
                const T px = static_cast<T>(x) + T(0.5);
                const T py = static_cast<T>(y) + T(0.5);
                T r = bg[0], g = bg[1], b = bg[2];
                for(const int t : scratch.tileList) {
                    if(insideCircle(px, py, scratch.circles[t]) &&
                       insideTriangle(px, py, scratch.corners[t].data())) {
                        blend(r, g, b, params + t * 10);
                    }
                }
                pixel(x, y, k, r, g, b);
            }
            tileDone(x0, y0);
        }
    }
}

/** @brief renderTiles() without a step after each tile. */
template <typename T, typename PixelFunction>
void renderTiles(
    const T *params,
    int dim,
    int W,
    int H,
    RenderScratch<T> &scratch,
    PixelFunction &&pixel
) {
    renderTiles(params, dim, W, H, scratch, pixel, [](int, int) {});
}

/**
 * @brief Renders the flat genome @p params (dim = 10*NT+3) over a @p W x @p H canvas and returns the
 * rational-saturation deviation from @p targetRGB (W*H*3), summed as described above.
 */
template <typename T>
T score(const T *params, int dim, int W, int H, const T *targetRGB, RenderScratch<T> &scratch) {
    std::array<T, TILE_PARTS> parts{};
    renderTiles(params, dim, W, H, scratch, [&](int x, int y, int k, T r, T g, T b) {
        const std::size_t idx = (static_cast<std::size_t>(y) * W + x) * 3;
        parts[k] += deviation(targetRGB[idx], r);
        parts[k] += deviation(targetRGB[idx + 1], g);
        parts[k] += deviation(targetRGB[idx + 2], b);
    });
    return static_cast<T>(joinParts(parts));
}

/** @brief The deviation of a block whose colour sums (@p r, @p g, @p b) times @p scale are its
 *  means from the target's block means @p t, the three channels in order. */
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
T scoreMultiResolution(
    const T *params,
    int dim,
    int W,
    int H,
    const T *targetRGB,
    const Pyramid<T> &pyramid,
    RenderScratch<T> &scratch
) {
    constexpr int E1 = TILE / LEVEL1_EDGE; // the 2x2 blocks along a tile's edge
    constexpr int E2 = TILE / LEVEL2_EDGE;
    std::array<T, TILE_PARTS> parts{};
    std::array<T, TILE_PARTS * 3> tile{}; // the tile's colours (0 outside the image)
    std::array<T, E1 * E1 * 3> sums1{};   // the tile's 2x2 sums
    const auto pixel = [&](int x, int y, int k, T r, T g, T b) {
        const std::size_t idx = (static_cast<std::size_t>(y) * W + x) * 3;
        parts[k] += deviation(targetRGB[idx], r);
        parts[k] += deviation(targetRGB[idx + 1], g);
        parts[k] += deviation(targetRGB[idx + 2], b);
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
                if(x + 1 < W && y + 1 < H) {
                    const T *t = pyramid.level1.data() +
                                 (static_cast<std::size_t>(y / 2) * (W / 2) + x / 2) * 3;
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
                if(x + 3 < W && y + 3 < H) {
                    std::array<T, 3> s{};
                    for(int c = 0; c < 3; ++c) {
                        s[c] = quadSum(sums1.data(), E1, 2 * bx, 2 * by, c);
                    }
                    const T *t = pyramid.level2.data() +
                                 (static_cast<std::size_t>(y / 4) * (W / 4) + x / 4) * 3;
                    const T weighted =
                        pyramid.weight2 * blockDeviation(t, T(0.0625), s[0], s[1], s[2]);
                    parts[(4 * by) * TILE + 4 * bx] += weighted;
                }
            }
        }
        tile.fill(T(0));
    };
    renderTiles(params, dim, W, H, scratch, pixel, coarse);
    return static_cast<T>(joinParts(parts));
}

/**
 * @brief Renders the flat genome @p params (dim = 10*NT+3) into an 8-bit RGB buffer (W*H*3 bytes,
 * row-major, 3 bytes per pixel) using the SAME rasterisation as score(). This is what the
 * image-output monitor saves to disk so the evolving candidate can be watched as a picture.
 */
template <typename T>
void renderToRGB(const T *params, int dim, int W, int H, std::vector<unsigned char> &rgb_out) {
    rgb_out.resize(static_cast<std::size_t>(W) * H * 3);
    auto toByte = [](T v) -> unsigned char {
        return static_cast<unsigned char>(std::clamp(v, T(0), T(1)) * T(255) + T(0.5));
    };
    RenderScratch<T> scratch;
    renderTiles(params, dim, W, H, scratch, [&](int x, int y, int, T r, T g, T b) {
        const std::size_t idx = (static_cast<std::size_t>(y) * W + x) * 3;
        rgb_out[idx + 0] = toByte(r);
        rgb_out[idx + 1] = toByte(g);
        rgb_out[idx + 2] = toByte(b);
    });
}

/** @brief Convenience: score a genome against the process-wide target with the run's fitness
 *  measure. Throws a std::runtime_error
 *  if no target has been loaded in this process, so that an evaluation without a target fails
 *  instead of scoring nothing. */
inline gimage_fp_t scoreAgainstTarget(const gimage_fp_t *params, int dim) {
    const Target &t = target();
    if(t.width <= 0 || t.height <= 0 || t.rgb.empty()) {
        throw std::runtime_error(
            "GMonaLisaProblem: no target image is loaded in this process; load it with loadTarget()"
            " before any evaluation (in a networked run also in every client)"
        );
    }
    static thread_local RenderScratch<gimage_fp_t> scratch;
    if(t.measure == FitnessMeasure::multi_resolution) {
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

} /* namespace Gem::Geneva::MonaLisa */
