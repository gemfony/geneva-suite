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

// CUDA Mona-Lisa fitness kernel for example cuda-worker (float).
//
// Runtime-compiled by the batch consumer's CUDA backend (NVRTC). The batch is evaluated in ONE launch:
// one block of 256 threads per item. The kernel takes the steps of the host renderer in
// GMonaLisaProblem.hpp in the same order (see there for the algorithm), so a CPU run and a GPU run
// stay comparable; the names of the device functions below are those of the host functions:
//
//  1. The block computes each triangle's circumcircle (centre, squared radius, in pixels) and its
//     corners once, into shared memory. The corners use the precise sinf/cosf, and their sums and
//     products are rounded one by one (__fadd_rn/__fmul_rn), as on the host.
//  2. The image is cut into tiles of 16 x 16 pixels, one pixel per thread, visited row by row. Per
//     tile each warp tests 32 triangles against the tile and records the result with a ballot: one
//     bit per triangle, in genome order.
//  3. Each thread colours its pixel: the triangles whose bit is set, in order -- the circumcircle
//     test, the exact edge test, the blend.
//  4. Each thread adds the deviation of its pixels to its own part (float). At the end the 256
//     parts are joined in double in a fixed tree: within each warp by shuffles at the distances 16
//     ... 1, then the eight warp sums at the distances 4, 2, 1. One write per item, no atomics: the
//     same item gives the same value at every launch.
//
// The fitness measure is a compile-time constant: the marshaller passes MONALISA_FITNESS_MEASURE
// (GMonaLisaProblem.hpp, FitnessMeasure: 0 pixel, 1 multi_resolution, 2 ssim, 3 ms_ssim, 4 flip) when
// the consumer compiles the kernel, so a measure costs nothing in another one. multi_resolution adds
// to step 4 the deviations of the 2x2 and 4x4 block means (the steps of the host's scoreMultiResolution()):
// each block lies inside a tile; its sum is formed by shuffles inside a warp (two rows of the
// tile), the lower half of a 4x4 block through shared memory from the next warp, and its weighted
// deviation is added to the part of the thread of the block's top left pixel.
//
// ssim (2) replaces step 4 by the structural dissimilarity of the windows (the steps of the host's
// scoreSsim()): the tile's 16 x 16 pixels are the centres of 11 x 11 windows. The tile's pass
// renders the 26 x 26 region of the centres and their halo of 5 pixels into shared memory, its list
// holding the triangles that can touch the region. The region's columns form a ring along a row of
// tiles: the first tile of a row renders all 26, every next tile only its 16 new ones, as the
// previous tile rendered the other 10 (a pixel's colour does not depend on the tile's list). The
// window is separable: per channel the tile's 26 x 16 sums along the rows of the three moments of
// the difference of the region and the target (rowMoments()) go into one shared buffer, and each thread sums its window's 11 of each down the
// column; then it adds 1 - SSIM of its window, channel by channel (windowDissimilarity()). A window counts only if
// it lies wholly inside the image; a tile without such a window is skipped.
//
// ms_ssim (3) takes the steps of ssim at five scales (the host's scoreMsSsim()), its parts one per
// channel. Pass 1 is ssim's tile loop over the image (scale 1), its windows adding 1 - c s; no tile is
// skipped, as each tile then halves its own 16 x 16 pixels four times (2x2 means, quadSum() * 1/4:
// 8 x 8, 4 x 4, 2 x 2 and 1 pixel of scales 2 to 5) into the item's own device memory (scratch).
// Pass 2 visits scales 2 to 5 as pass 1 visits scale 1, its regions loaded from that memory instead of
// rendered; scale 5 adds 1 - SSIM. After each scale the parts of each channel are joined; thread 0
// combines the 15 sums as the host does (msSsimDissimilarity()).
//
// flip (4) replaces step 4 by the FLIP value of each pixel (the steps of the host's scoreFlip(),
// GMonaLisaFlip.hpp). The tile's region is the tile with a halo of 10 pixels (36 x 36), kept in the
// ring as for ssim; a region pixel outside the image takes the colour of the nearest border pixel. It
// holds the opponent colour of the difference between the pixel and the target, both linear. The
// filters are separable: in two passes (the luminance with its four row filters, then the two
// chroma channels with three) the sums along the region's rows go into one shared buffer, and each
// thread sums its pixel's column; then it adds its FLIP value (flipValue()). Thread 0 divides the sum by
// the number of pixels.
//
// Only nvcc's contraction of a multiply and an add into one fused operation in the per-pixel steps,
// and the device's sine, cosine, power and cube root (the last two in flip only), can make a pixel's
// value differ from the host's.
//
// problem-constant blob (floats): the marshaller's container table [2, triangles offset, triangles
// length, background offset, background length] (GGenomeMarshallerT::containerTable()), then
// [W, H, target(W*H*3)], for multi_resolution followed by
// [weight1, weight2, level1((W/2)*(H/2)*3), level2((W/4)*(H/4)*3)] (the target's block means), for
// ssim by [window weights along one axis(11), per window centre (W-10)*(H-10) and channel the
// target's mean and variance] (the host's SsimStatistics), for ms_ssim by the same for scale 1 and
// then per scale 2..5 [the target at that scale(Wj*Hj*3), its window statistics] (MsSsimStatistics),
// for flip by [the filters and matrices(164), per pixel 10 values of the filtered target]
// (FlipStatistics).
// scratch (ms_ssim only): per item the rendered image at scales 2..5, one after the other.
// per-item parameters: the containers of the table, "triangles" with 10 per triangle [cx cy radius
// a1 a2 a3 r g b alpha] and "background" bg[3].
//
// Shared memory (dynamic, sized at launch by GMonaLisaGPUMarshaller::sharedMemoryPerBlock()):
// 8 doubles for the warp sums, the tile's bit mask (one 32-bit word per 32 triangles, padded to an
// even number of words), 9 floats per triangle (cx, cy, r^2, x1, y1, x2, y2, x3, y3), then for
// multi_resolution the lower halves of the tile's 4x4 block sums (COARSE_SCALARS floats), for
// ssim and ms_ssim the colours of the tile's region (REGION_PIXELS * 3 floats) and the three
// moments of its rows of one channel (ROW_MOMENTS * 3 floats), for flip the opponent differences of the
// tile's region (REGION_PIXELS * 3 floats) and four sums of its rows (ROW_MOMENTS * 4 floats).
//
// The CUDA backend launches one block per item of the 256 threads the marshaller asks for
// (parallelWorkPerItem()) and refuses, before the launch, more shared memory than a block gets. A
// launch without them anyway, or with a problem-constant blob of another size than the layout of
// the compiled measure gives, or for ms_ssim with less device memory per item than its scales take,
// scores nothing: every item gets NaN, which Geneva treats as an evaluation error.

#define TILE           16
#define TILE_PARTS     (TILE * TILE)
#define WARPS          (TILE_PARTS / 32)
#define COARSE_SCALARS ((TILE / 4) * (TILE / 4) * 3) // the lower halves of the 4x4 blocks
#define SSIM_RADIUS    5                             // the half edge of the window of ssim
#define SSIM_EDGE      (2 * SSIM_RADIUS + 1)
#define FLIP_RADIUS    10 // the radius of the largest filter of flip
#define FLIP_EDGE      (2 * FLIP_RADIUS + 1)
#define FEATURE_EDGE   19                // the edge of the feature filters of flip
#define FLIP_CONSTANTS 164               // the scalars of FlipConstants
#define FLIP_TARGET    10                // the scalars of the target per pixel for flip
#define REGION         (TILE + 2 * HALO) // a tile's pixels (window centres) and their halo
#define REGION_PIXELS  (REGION * REGION)
#define ROW_MOMENTS    (REGION * TILE) // the region's rows, per window column
#define TRI_SCALARS    9
#define MS_SCALES      5 // the scales of ms_ssim

#ifndef MONALISA_FITNESS_MEASURE
#error "MONALISA_FITNESS_MEASURE is not defined: the marshaller passes it (kernelDefinitions())"
#endif
#if MONALISA_FITNESS_MEASURE < 0 || MONALISA_FITNESS_MEASURE > 4
#error                                                                                             \
    "This kernel computes the fitness measures pixel (0), multi_resolution (1), ssim (2), ms_ssim (3) and flip (4) only"
#endif
#define MULTI_RESOLUTION (MONALISA_FITNESS_MEASURE == 1)
#define SSIM             (MONALISA_FITNESS_MEASURE == 2)
#define MS_SSIM          (MONALISA_FITNESS_MEASURE == 3)
#define FLIP             (MONALISA_FITNESS_MEASURE == 4)
#define WINDOWS          (SSIM || MS_SSIM) // a measure of windows
// The pixels around a tile its list covers
#define HALO (WINDOWS ? SSIM_RADIUS : FLIP ? FLIP_RADIUS : 0)

__device__ __forceinline__ void circleOf(const float *tri, int W, int H, float *out) {
    const float radius = __fmul_rn(tri[2], (float)(W < H ? W : H));
    out[0] = __fmul_rn(tri[0], (float)W);
    out[1] = __fmul_rn(tri[1], (float)H);
    out[2] = __fmul_rn(radius, radius);
}

__device__ __forceinline__ void cornersOf(const float *tri, int W, int H, float *out) {
    const float cx = __fmul_rn(tri[0], (float)W);
    const float cy = __fmul_rn(tri[1], (float)H);
    const float radius = __fmul_rn(tri[2], (float)(W < H ? W : H));
    const float twoPi = 2.0f * 3.14159265358979323846f;
    for(int k = 0; k < 3; ++k) {
        const float ang = __fmul_rn(tri[3 + k], twoPi);
        float s, c;
        sincosf(ang, &s, &c);
        out[k * 2 + 0] = __fadd_rn(cx, __fmul_rn(radius, c));
        out[k * 2 + 1] = __fadd_rn(cy, __fmul_rn(radius, s));
    }
}

// Whether the circle can touch a pixel centre of the tile or of the halo pixels around it; the
// host's TILE_MARGIN: 1 + 2^-16
__device__ __forceinline__ bool circleTouchesTile(int x0, int y0, int halo, const float *circle) {
    const float loX = (float)(x0 - halo) + 0.5f, hiX = (float)(x0 + TILE + halo) - 0.5f;
    const float loY = (float)(y0 - halo) + 0.5f, hiY = (float)(y0 + TILE + halo) - 0.5f;
    const float ex = fmaxf(0.0f, fmaxf(loX - circle[0], circle[0] - hiX));
    const float ey = fmaxf(0.0f, fmaxf(loY - circle[1], circle[1] - hiY));
    return ex * ex + ey * ey <= circle[2] * (1.0f + 1.0f / 65536.0f);
}

__device__ __forceinline__ bool insideCircle(float px, float py, const float *circle) {
    const float dx = px - circle[0];
    const float dy = py - circle[1];
    return dx * dx + dy * dy <= circle[2];
}

__device__ __forceinline__ bool insideTriangle(float px, float py, const float *c) {
    const float x1 = c[0], y1 = c[1], x2 = c[2], y2 = c[3], x3 = c[4], y3 = c[5];
    const float d1 = (px - x2) * (y1 - y2) - (py - y2) * (x1 - x2);
    const float d2 = (px - x3) * (y2 - y3) - (py - y3) * (x2 - x3);
    const float d3 = (px - x1) * (y3 - y1) - (py - y1) * (x3 - x1);
    const bool hasNeg = (d1 < 0) || (d2 < 0) || (d3 < 0);
    const bool hasPos = (d1 > 0) || (d2 > 0) || (d3 > 0);
    return !(hasNeg && hasPos);
}

__device__ __forceinline__ void blend(float &r, float &g, float &b, const float *tri) {
    const float a = tri[9];
    r = (1.0f - a) * r + a * tri[6];
    g = (1.0f - a) * g + a * tri[7];
    b = (1.0f - a) * b + a * tri[8];
}

__device__ __forceinline__ float deviation(float target, float colour) {
    const float d = target - colour;
    return d * d / (d * d + 0.04f);
}

//! [monalisa-colour-of]
// The colour of the pixel (x, y): the background, then the triangles of the tile's list (s_mask)
// that cover its centre, in genome order
__device__ __forceinline__ void colourOf(
    int x,
    int y,
    const float *tri_p,
    const float *bg,
    int words,
    const unsigned int *s_mask,
    const float *s_tri,
    float &r,
    float &g,
    float &b
) {
    const float px = x + 0.5f;
    const float py = y + 0.5f;
    r = bg[0];
    g = bg[1];
    b = bg[2];
    for(int w = 0; w < words; ++w) {
        unsigned int bits = s_mask[w];
        while(bits != 0u) {
            const int t = w * 32 + __ffs(bits) - 1;
            bits &= bits - 1u;
            const float *tri = s_tri + t * TRI_SCALARS;
            if(insideCircle(px, py, tri) && insideTriangle(px, py, tri + 3)) {
                blend(r, g, b, tri_p + t * 10);
            }
        }
    }
}
//! [monalisa-colour-of]

#if WINDOWS || FLIP
// The slot of the image column x in the ring of the region's columns
__device__ __forceinline__ int slotOf(int x) {
    return (x + REGION) % REGION;
}
#endif

#if WINDOWS
// The three moments of channel c along the SSIM_EDGE pixels of a row of the region (s_row, its
// columns in the ring) from the image column x on, with the target's row t_row, into m: with
// d = v - y, the sums of g d, of (g d) d and of (g d) y, from left to right, each difference,
// product and sum rounded on its own (the host's rowMoments())
__device__ __forceinline__ void
rowMoments(const float *s_row, const float *t_row, int x, int c, const float *g, float *m) {
    float sd = 0.0f, sdd = 0.0f, sdy = 0.0f;
#pragma unroll
    for(int t = 0; t < SSIM_EDGE; ++t) {
        const float y = t_row[(x + t) * 3 + c];
        const float d = __fsub_rn(s_row[slotOf(x + t) * 3 + c], y);
        const float gd = __fmul_rn(g[t], d);
        sd = __fadd_rn(sd, gd);
        sdd = __fadd_rn(sdd, __fmul_rn(gd, d));
        sdy = __fadd_rn(sdy, __fmul_rn(gd, y));
    }
    m[0] = sd;
    m[1] = sdd;
    m[2] = sdy;
}

// 1 - SSIM of one window and channel from the moments of the difference d = x - y (means md, edd
// of d d and edy of d y) and the target's mean my and variance vy, as the sum of non-negative
// terms (md^2 D + A var(d)) / (C D) (the host's windowDissimilarity(), see there; its order of
// operations, each difference, product and sum rounded on its own), C1 = 0.01^2, C2 = 0.03^2.
__device__ __forceinline__ float
windowDissimilarity(float md, float edd, float edy, float my, float vy) {
    const float C1 = (float)0.0001;
    const float C2 = (float)0.0009;
    const float vd = __fsub_rn(edd, __fmul_rn(md, md));
    const float cdy = __fsub_rn(edy, __fmul_rn(md, my));
    const float mx = __fadd_rn(my, md);
    const float sxy = __fadd_rn(vy, cdy);
    const float a_term = __fadd_rn(__fmul_rn(__fmul_rn(2.0f, mx), my), C1);
    const float c_term = __fadd_rn(__fadd_rn(__fmul_rn(mx, mx), __fmul_rn(my, my)), C1);
    const float b_term = __fadd_rn(__fmul_rn(2.0f, sxy), C2);
    const float d_term = __fadd_rn(b_term, vd);
    return __fadd_rn(__fmul_rn(__fmul_rn(md, md), d_term), __fmul_rn(a_term, vd)) /
           __fmul_rn(c_term, d_term);
}

// 1 - c s of one window and channel (contrast and structure without the luminance): var(d) / D, with
// D as in windowDissimilarity() (the host's windowContrastDissimilarity())
__device__ __forceinline__ float
windowContrastDissimilarity(float md, float edd, float edy, float my, float vy) {
    const float C2 = (float)0.0009;
    const float vd = __fsub_rn(edd, __fmul_rn(md, md));
    const float cdy = __fsub_rn(edy, __fmul_rn(md, my));
    const float sxy = __fadd_rn(vy, cdy);
    const float b_term = __fadd_rn(__fmul_rn(2.0f, sxy), C2);
    return vd / __fadd_rn(b_term, vd);
}

// The windows centred in the tile (x0, y0) of a W x H image whose region (s_img, columns in the ring)
// is in shared memory, against the target tgt with the window statistics stats: per channel the row
// moments into s_h, then each thread's window, its term added to parts[c * stride] (1 - SSIM, or 1 - c s
// if not luminance). Called by every thread of the block (it synchronizes).
__device__ __forceinline__ void addWindows(
    const float *s_img,
    float *s_h,
    const float *tgt,
    const float *stats,
    int W,
    int H,
    int x0,
    int y0,
    const float *gw,
    float *parts,
    int stride,
    bool luminance
) {
    const int tid = threadIdx.x;
    const int tx = tid % TILE;
    const int ty = tid / TILE;
    const int x = x0 + tx - SSIM_RADIUS; // the window's top left pixel
    const int y = y0 + ty - SSIM_RADIUS;
    const int CW = W - 2 * SSIM_RADIUS; // the window centres along a row
    const bool valid = x >= 0 && y >= 0 && x < CW && y < H - 2 * SSIM_RADIUS;
    for(int c = 0; c < 3; ++c) {
        // The three moments of the region's rows for each window column of the tile; a row segment
        // that leaves the image belongs to no window and is not summed
        for(int k = tid; k < ROW_MOMENTS; k += TILE_PARTS) {
            const int row = k / TILE;
            const int xs = x0 - SSIM_RADIUS + k % TILE;
            const int ys = y0 - SSIM_RADIUS + row;
            if(xs >= 0 && xs < CW && ys >= 0 && ys < H) {
                rowMoments(
                    s_img + row * REGION * 3,
                    tgt + (long long)ys * W * 3,
                    xs,
                    c,
                    gw,
                    s_h + k * 3
                );
            }
        }
        __syncthreads();
        if(valid) {
            float m[3] = {0.0f, 0.0f, 0.0f};
#pragma unroll
            for(int u = 0; u < SSIM_EDGE; ++u) {
                const float *h = s_h + ((ty + u) * TILE + tx) * 3;
#pragma unroll
                for(int q = 0; q < 3; ++q) {
                    m[q] = __fadd_rn(m[q], __fmul_rn(gw[u], h[q]));
                }
            }
            const float *s = stats + ((long long)y * CW + x) * 6;
            parts[c * stride] +=
                luminance ? windowDissimilarity(m[0], m[1], m[2], s[2 * c], s[2 * c + 1])
                          : windowContrastDissimilarity(m[0], m[1], m[2], s[2 * c], s[2 * c + 1]);
        }
        __syncthreads(); // the next channel overwrites s_h
    }
}
#endif

#if FLIP
// The host's FlipConstants, in the order of the blob
struct FlipConstants {
    float luminance[FLIP_EDGE], red_green[FLIP_EDGE], blue_yellow1[FLIP_EDGE],
        blue_yellow2[FLIP_EDGE];
    float blur[FEATURE_EDGE], edge[FEATURE_EDGE], point[FEATURE_EDGE];
    float to_xyz[9], to_rgb[9];
    float share1, share2, knee, steep, flat;
};
static_assert(sizeof(FlipConstants) == FLIP_CONSTANTS * sizeof(float), "the blob's layout");

// sum + w * v, the product and the sum rounded on their own
__device__ __forceinline__ float addProduct(float sum, float w, float v) {
    return __fadd_rn(sum, __fmul_rn(w, v));
}

// The product of the 3x3 matrix m and the vector v into out (the host's times())
__device__ __forceinline__ void times(const float *m, const float *v, float *out) {
#pragma unroll
    for(int k = 0; k < 3; ++k) {
        const float *row = m + 3 * k;
        out[k] = addProduct(addProduct(__fmul_rn(row[0], v[0]), row[1], v[1]), row[2], v[2]);
    }
}

// The linear value of the sRGB value s
__device__ __forceinline__ float linearOf(float s) {
    return s <= (float)0.04045 ? s / (float)12.92 : powf((s + (float)0.055) / (float)1.055, 2.4f);
}

__device__ __forceinline__ float cielabFunction(float t) {
    return t > (float)(216. / 24389.) ? cbrtf(t) : (float)(841. / 108.) * t + (float)(4. / 29.);
}

// f(t + dt) - f(t) of the CIELAB function, f = f(t), without cancellation (the host's cielabChange())
__device__ __forceinline__ float cielabChange(float t, float f, float dt) {
    const float limit = (float)(216. / 24389.);
    const float moved = t + dt;
    if(t <= limit && moved <= limit) {
        return (float)(841. / 108.) * dt;
    }
    const float g = cielabFunction(moved);
    if(t <= limit || moved <= limit) {
        return g - f;
    }
    return dt / ((g * g + g * f) + f * f);
}

// | |v + d| - |v| | without cancellation (the host's magnitudeChange())
__device__ __forceinline__ float magnitudeChange(const float *v, const float *d) {
    const float mx = v[0] + d[0];
    const float my = v[1] + d[1];
    const float sum = sqrtf(v[0] * v[0] + v[1] * v[1]) + sqrtf(mx * mx + my * my);
    return sum > 0.0f ? fabsf(d[0] * (v[0] + mx) + d[1] * (v[1] + my)) / sum : 0.0f;
}

// The colour difference Delta E_c from the filtered opponent difference d and the target's values t
// (the host's flipColourDifference(), see there). Comparisons, not fminf() and fmaxf(), limit the
// values: those two drop a NaN, which has to reach the fitness
__device__ __forceinline__ float
flipColourDifference(const float *d, const float *t, const FlipConstants &c) {
    float du[3], v[3], dv[3], xyz[3], dxyz[3];
    times(c.to_rgb, d, du);
#pragma unroll
    for(int k = 0; k < 3; ++k) {
        v[k] = fminf(fmaxf(t[k], 0.0f), 1.0f); // the target: always a number
        const float change = (t[k] - v[k]) + du[k];
        dv[k] = change < -v[k] ? -v[k] : (change > 1.0f - v[k] ? 1.0f - v[k] : change);
    }
    times(c.to_xyz, v, xyz);
    times(c.to_xyz, dv, dxyz);
    const float dfx = cielabChange(xyz[0], t[3], dxyz[0]);
    const float dfy = cielabChange(xyz[1], t[4], dxyz[1]);
    const float dfz = cielabChange(xyz[2], t[5], dxyz[2]);
    const float dl = 116.0f * dfy;
    const float l = (116.0f * t[4] - 16.0f) + dl;
    const float da = dl * (5.0f * (t[3] - t[4])) + l * (5.0f * (dfx - dfy));
    const float db = dl * (2.0f * (t[4] - t[5])) + l * (2.0f * (dfy - dfz));
    const float e = powf(fabsf(dl) + sqrtf(da * da + db * db), 0.7f);
    const float above = 0.95f + c.flat * (e - c.knee);
    return e < c.knee ? c.steep * e : (above > 1.0f ? 1.0f : above);
}

// The tile (x0, y0) of flip: the opponent differences of its region are in s_img (its columns in the
// ring), stats holds the target's FLIP_TARGET values per pixel. Pass 0 filters the luminance, pass 1
// the chroma: the sums along the region's rows into s_h (four per row and column of the tile), then
// each thread's column (the host's flipRowSums() and flipColumnSums()). Returns the thread's FLIP
// value (the host's flipValue()), 0 outside the image. Called by every thread of the block (it
// synchronizes).
__device__ __forceinline__ float flipOfTile(
    const float *s_img,
    float *s_h,
    const FlipConstants &c,
    const float *stats,
    int W,
    int H,
    int x0,
    int y0
) {
    const int tid = threadIdx.x;
    const int tx = tid % TILE;
    const int ty = tid / TILE;
    float opponent[3] = {0.0f, 0.0f, 0.0f};
    float edge[2] = {0.0f, 0.0f}, point[2] = {0.0f, 0.0f};
    for(int pass = 0; pass < 2; ++pass) {
        for(int k = tid; k < ROW_MOMENTS; k += TILE_PARTS) {
            const float *row = s_img + (k / TILE) * REGION * 3;
            const int first = x0 + k % TILE - FLIP_RADIUS; // the column of the filter's left end
            const float centre = row[slotOf(first + FLIP_RADIUS) * 3];
            float s[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for(int t = 0; t < FLIP_EDGE; ++t) {
                const float *v = row + slotOf(first + t) * 3;
                if(pass == 1) {
                    s[0] = addProduct(s[0], c.red_green[t], v[1]);
                    s[1] = addProduct(s[1], c.blue_yellow1[t], v[2]);
                    s[2] = addProduct(s[2], c.blue_yellow2[t], v[2]);
                    continue;
                }
                s[0] = addProduct(s[0], c.luminance[t], v[0]);
                if(t > 0 && t <= FEATURE_EDGE) { // the feature filters reach one pixel less
                    s[1] = addProduct(s[1], c.blur[t - 1], v[0]);
                    s[2] = addProduct(s[2], c.edge[t - 1], v[0] - centre);
                    s[3] = addProduct(s[3], c.point[t - 1], v[0] - centre);
                }
            }
            for(int q = 0; q < 4; ++q) {
                s_h[k * 4 + q] = s[q];
            }
        }
        __syncthreads();
        const float *column = s_h + (ty * TILE + tx) * 4;
        const float centre = column[FLIP_RADIUS * TILE * 4 + 1];
        float blue1 = 0.0f, blue2 = 0.0f;
        for(int t = 0; t < FLIP_EDGE; ++t) {
            const float *s = column + t * TILE * 4;
            if(pass == 1) {
                opponent[1] = addProduct(opponent[1], c.red_green[t], s[0]);
                blue1 = addProduct(blue1, c.blue_yellow1[t], s[1]);
                blue2 = addProduct(blue2, c.blue_yellow2[t], s[2]);
                continue;
            }
            opponent[0] = addProduct(opponent[0], c.luminance[t], s[0]);
            if(t > 0 && t <= FEATURE_EDGE) {
                edge[0] = addProduct(edge[0], c.blur[t - 1], s[2]);
                edge[1] = addProduct(edge[1], c.edge[t - 1], s[1] - centre);
                point[0] = addProduct(point[0], c.blur[t - 1], s[3]);
                point[1] = addProduct(point[1], c.point[t - 1], s[1] - centre);
            }
        }
        opponent[2] = addProduct(__fmul_rn(c.share1, blue1), c.share2, blue2);
        __syncthreads(); // the next pass overwrites s_h
    }
    const int x = x0 + tx, y = y0 + ty;
    if(x >= W || y >= H) {
        return 0.0f;
    }
    const float *t = stats + ((long long)y * W + x) * FLIP_TARGET;
    const float colour = flipColourDifference(opponent, t, c);
    if(!(colour > 0.0f)) {
        return colour; // 0 or NaN, as on the host
    }
    const float feature = fmaxf(magnitudeChange(t + 6, edge), magnitudeChange(t + 8, point));
    return powf(colour, 1.0f - fminf(sqrtf(feature / (float)1.41421356237309504880), 1.0f));
}
#endif

#if MS_SSIM
// The tile (x0, y0) of the image (W x H, its region in s_img) halved four times into the item's
// scales 2..5 (scale, one after the other): each pixel of a scale the mean of a 2x2 block of the
// scale before, wholly inside it, (top left + top right) + (bottom left + bottom right) times 1/4
// (the host's halved()). The blocks of the tile's pixels lie inside the tile. Called by every thread
// of the block (it synchronizes).
__device__ __forceinline__ void
halveTile(const float *s_img, float *scale, int W, int H, int x0, int y0) {
    const int tid = threadIdx.x;
    int w = W, h = H;      // the edges of the scale halved
    int e = TILE;          // the tile's pixels along an edge at that scale
    const float *from = 0; // the scale halved (0: the region in shared memory)
    for(int j = 1; j < MS_SCALES; ++j) {
        const int hw = w / 2, hh = h / 2;
        e /= 2;
        const int bx0 = x0 >> j, by0 = y0 >> j; // the tile's first pixel at scale j + 1
        if(tid < e * e * 3) {
            const int c = tid % 3;
            const int X = bx0 + (tid / 3) % e;
            const int Y = by0 + (tid / 3) / e;
            if(X < hw && Y < hh) {
                float a, b, cc, d;
                if(from == 0) {
                    const float *r0 = s_img + (2 * Y - (y0 - SSIM_RADIUS)) * REGION * 3;
                    const float *r1 = r0 + REGION * 3;
                    a = r0[slotOf(2 * X) * 3 + c];
                    b = r0[slotOf(2 * X + 1) * 3 + c];
                    cc = r1[slotOf(2 * X) * 3 + c];
                    d = r1[slotOf(2 * X + 1) * 3 + c];
                }
                else {
                    const float *r0 = from + ((long long)(2 * Y) * w + 2 * X) * 3 + c;
                    const float *r1 = r0 + (long long)w * 3;
                    a = r0[0];
                    b = r0[3];
                    cc = r1[0];
                    d = r1[3];
                }
                scale[((long long)Y * hw + X) * 3 + c] =
                    __fmul_rn(__fadd_rn(__fadd_rn(a, b), __fadd_rn(cc, d)), 0.25f);
            }
        }
        __syncthreads(); // the next scale reads this one
        from = scale;
        scale += (long long)hw * hh * 3;
        w = hw;
        h = hh;
    }
}

// The bytes of the item's scales 2..5 of a W x H image
__device__ __forceinline__ long long scaleBytes(int W, int H) {
    long long n = 0;
    for(int j = 1; j < MS_SCALES; ++j) {
        n += 3LL * (W >> j) * (H >> j);
    }
    return n * (long long)sizeof(float);
}
#endif

// The deviation of the pixel (x, y) of the colour (r, g, b), added to the part, channel by channel
__device__ __forceinline__ void
addDeviation(float &part, const float *target, int W, int x, int y, float r, float g, float b) {
    const float *t = target + ((long long)y * W + x) * 3;
    part += deviation(t[0], r);
    part += deviation(t[1], g);
    part += deviation(t[2], b);
}

#if MULTI_RESOLUTION
// The deviation of a block whose colour sums (r, g, b) times scale are its means from the target's
// block means t, the three channels in order
__device__ __forceinline__ float
blockDeviation(const float *t, float scale, float r, float g, float b) {
    return deviation(t[0], __fmul_rn(r, scale)) + deviation(t[1], __fmul_rn(g, scale)) +
           deviation(t[2], __fmul_rn(b, scale));
}

// The coarse levels of multi_resolution for the pixel (x, y) of the thread tid with the colour
// (r, g, b) (0 outside the image). A warp holds two rows of the tile; a 2x2 sum is (top left + top
// right) + (bottom left + bottom right), formed in the lane of the top left pixel; a 4x4 sum is
// the same of its four 2x2 sums, its lower half taken from the next warp through s_coarse. A block
// wholly inside the image adds its weighted deviation to the part of its top left pixel's thread.
// Called by every thread of the block (it synchronizes).
__device__ __forceinline__ void addCoarseLevels(
    float &part,
    float *s_coarse,
    const float *coarse,
    int W,
    int H,
    int x,
    int y,
    int tid,
    float r,
    float g,
    float b
) {
    const float *level1 = coarse + 2;
    const float *level2 = level1 + (long long)(W / 2) * (H / 2) * 3;
    const int lane = tid % 32;
    const int warp = tid / 32;
    const int tx = tid % TILE;

    const float hr = r + __shfl_down_sync(0xffffffffu, r, 1);
    const float hg = g + __shfl_down_sync(0xffffffffu, g, 1);
    const float hb = b + __shfl_down_sync(0xffffffffu, b, 1);
    const float sr = hr + __shfl_down_sync(0xffffffffu, hr, 16);
    const float sg = hg + __shfl_down_sync(0xffffffffu, hg, 16);
    const float sb = hb + __shfl_down_sync(0xffffffffu, hb, 16);
    if(lane < TILE && tx % 2 == 0 && x + 1 < W && y + 1 < H) {
        const float *t = level1 + ((long long)(y / 2) * (W / 2) + x / 2) * 3;
        part += __fmul_rn(coarse[0], blockDeviation(t, 0.25f, sr, sg, sb));
    }

    const float qr = sr + __shfl_down_sync(0xffffffffu, sr, 2);
    const float qg = sg + __shfl_down_sync(0xffffffffu, sg, 2);
    const float qb = sb + __shfl_down_sync(0xffffffffu, sb, 2);
    const bool holds4 = lane < TILE && tx % 4 == 0;
    const int slot = ((warp / 2) * (TILE / 4) + tx / 4) * 3;
    if(holds4 && warp % 2 == 1) {
        s_coarse[slot + 0] = qr;
        s_coarse[slot + 1] = qg;
        s_coarse[slot + 2] = qb;
    }
    __syncthreads();
    if(holds4 && warp % 2 == 0 && x + 3 < W && y + 3 < H) {
        const float *t = level2 + ((long long)(y / 4) * (W / 4) + x / 4) * 3;
        part += __fmul_rn(
            coarse[1],
            blockDeviation(
                t,
                0.0625f,
                qr + s_coarse[slot + 0],
                qg + s_coarse[slot + 1],
                qb + s_coarse[slot + 2]
            )
        );
    }
}
#endif

// The group sums of the parts at the distances 4, 2, 1 (the warp sums are in w[0..WARPS-1])
__device__ __forceinline__ double joinGroups(double *w) {
    for(int s = WARPS / 2; s > 0; s /= 2) {
        for(int i = 0; i < s; ++i) {
            w[i] += w[i + s];
        }
    }
    return w[0];
}

// The parts of the block joined in double in the fixed tree: within each warp by shuffles at the
// distances 16 ... 1, then the warp sums (s_warp) by joinGroups(); the sum in thread 0. Called by every
// thread of the block (it synchronizes).
__device__ __forceinline__ double joinBlock(float part, double *s_warp) {
    const int tid = threadIdx.x;
    double sum = part;
    for(int s = 16; s > 0; s /= 2) {
        sum += __shfl_down_sync(0xffffffffu, sum, s);
    }
    if(tid % 32 == 0) {
        s_warp[tid / 32] = sum;
    }
    __syncthreads();
    const double total = tid == 0 ? joinGroups(s_warp) : 0.0;
    __syncthreads(); // s_warp is free again
    return total;
}

// The bytes of the problem-constant blob of a W x H target in the layout of the compiled measure
__device__ __forceinline__ long long constantBytes(int W, int H) {
    long long windows = 0; // the window centres of the scales, times 6 (two statistics per channel)
    long long scales = 0;  // the target's scales 2.. of ms_ssim
    for(int j = 0; j < (MS_SSIM ? MS_SCALES : 1); ++j) {
        const long long w = W >> j, h = H >> j;
        windows += 6LL * (w > 2 * SSIM_RADIUS ? w - 2 * SSIM_RADIUS : 0) *
                   (h > 2 * SSIM_RADIUS ? h - 2 * SSIM_RADIUS : 0);
        scales += j > 0 ? 3LL * w * h : 0LL;
    }
    return (2LL + 3LL * W * H +
            (MULTI_RESOLUTION ? 2LL + 3LL * (W / 2) * (H / 2) + 3LL * (W / 4) * (H / 4) : 0LL) +
            (WINDOWS ? SSIM_EDGE + windows + scales : 0LL) +
            (FLIP ? FLIP_CONSTANTS + (long long)FLIP_TARGET * W * H : 0LL)) *
           (long long)sizeof(float);
}

// The number of bytes of shared memory the kernel needs for NT triangles
__device__ __forceinline__ long long sharedBytes(int NT) {
    const int words = (NT + 31) / 32;
    return 8LL * sizeof(double) + (long long)(words + words % 2) * 4 +
           (long long)NT * TRI_SCALARS * sizeof(float) +
           (MULTI_RESOLUTION ? COARSE_SCALARS * (long long)sizeof(float) : 0LL) +
           (WINDOWS ? (REGION_PIXELS + ROW_MOMENTS) * 3 * (long long)sizeof(float) : 0LL) +
           (FLIP ? (REGION_PIXELS * 3 + ROW_MOMENTS * 4) * (long long)sizeof(float) : 0LL);
}

extern "C" __global__ void evaluate(
    const float *params,
    int n_items,
    int dim,
    const unsigned char *pconst,
    int pconst_size,
    float *fitness,
    int threads_per_item,
    unsigned char *scratch,
    unsigned long long scratch_bytes_per_item
) {
    if(threads_per_item < 1) {
        threads_per_item = 1;
    }

    const float *pc = reinterpret_cast<const float *>(pconst);
    // A blob too short to hold the table and the size, or of another size than its layout, or a
    // table of other containers than a row of triangles and a background, is not read
    constexpr int TABLE = 5;
    const bool sized = pconst_size >= (TABLE + 2) * (int)sizeof(float);
    const int tri_offset = sized ? (int)pc[1] : 0;
    const int NT = sized ? (int)pc[2] / 10 : 0;
    const int bg_offset = sized ? (int)pc[3] : 0;
    const bool tabled = sized && pc[0] == 2.0f && pc[2] == 10.0f * NT && pc[4] == 3.0f &&
                        tri_offset >= 0 && tri_offset + 10 * NT <= dim && bg_offset >= 0 &&
                        bg_offset + 3 <= dim;
    const int W = sized ? (int)pc[TABLE] : 0;
    const int H = sized ? (int)pc[TABLE + 1] : 0;
    const float *target = pc + TABLE + 2;
#if MULTI_RESOLUTION
    const float *coarse = target + (long long)W * H * 3;
#endif
#if WINDOWS
    const float *weights = target + (long long)W * H * 3;
    const float *stats = weights + SSIM_EDGE;
#endif
#if FLIP
    const float *flip_blob = target + (long long)W * H * 3;
    const FlipConstants &flip = *reinterpret_cast<const FlipConstants *>(flip_blob);
#endif
#if MS_SSIM
    // A scale 5 without a window, or less device memory than the scales take, is not scored
    const bool scaled = (W >> (MS_SCALES - 1)) >= SSIM_EDGE &&
                        (H >> (MS_SCALES - 1)) >= SSIM_EDGE && scratch != 0 &&
                        (long long)scratch_bytes_per_item >= scaleBytes(W, H);
#else
    const bool scaled = true;
#endif

    // The bytes of dynamic shared memory this launch gave each block (the PTX special register)
    unsigned int cache_bytes = 0;
    asm("mov.u32 %0, %%dynamic_smem_size;" : "=r"(cache_bytes));

    if(blockDim.x != TILE_PARTS || threads_per_item != TILE_PARTS ||
       sharedBytes(NT) > (long long)cache_bytes || W < 1 || H < 1 ||
       constantBytes(W, H) + TABLE * (int)sizeof(float) != pconst_size || !scaled || !tabled) {
        const long long gid = (long long)blockIdx.x * blockDim.x + threadIdx.x;
        if(gid % threads_per_item == 0 && gid / threads_per_item < n_items) {
            fitness[gid / threads_per_item] = __int_as_float(0x7fc00000); // NaN
        }
        return;
    }
    const int item = blockIdx.x;
    if(item >= n_items) {
        return;
    }
    const float *tri_p = params + (long long)item * dim + tri_offset;
    const float *bg = params + (long long)item * dim + bg_offset;
    const int tid = threadIdx.x;
    const int lane = tid % 32;
    const int warp = tid / 32;
    const int words = (NT + 31) / 32;

    extern __shared__ double s_mem[];
    double *const s_warp = s_mem;
    unsigned int *const s_mask = reinterpret_cast<unsigned int *>(s_mem + WARPS);
    float *const s_tri = reinterpret_cast<float *>(s_mask + words + words % 2);
#if MULTI_RESOLUTION
    float *const s_coarse = s_tri + NT * TRI_SCALARS;
#endif
#if WINDOWS || FLIP
    float *const s_img = s_tri + NT * TRI_SCALARS; // the colours (flip: differences) of the region
    float *const s_h = s_img + REGION_PIXELS * 3;  // the sums of its rows
#endif
#if WINDOWS
    float gw[SSIM_EDGE]; // the window's weights along one axis
    for(int t = 0; t < SSIM_EDGE; ++t) {
        gw[t] = weights[t];
    }
#endif

    for(int t = tid; t < NT; t += TILE_PARTS) {
        circleOf(tri_p + t * 10, W, H, s_tri + t * TRI_SCALARS);
        cornersOf(tri_p + t * 10, W, H, s_tri + t * TRI_SCALARS + 3);
    }
    __syncthreads();

#if MS_SSIM
    float parts[3] = {0.0f, 0.0f, 0.0f}; // one part per channel
    float *const scales = reinterpret_cast<float *>(scratch + item * scratch_bytes_per_item);
#else
    float part = 0.0f;
#endif
    for(int y0 = 0; y0 < H; y0 += TILE) {
        for(int x0 = 0; x0 < W; x0 += TILE) {
#if SSIM
            if(x0 >= W - SSIM_RADIUS || y0 >= H - SSIM_RADIUS) {
                continue; // no window centred in the tile lies wholly inside the image
            }
#endif
            // The tile's list: bit t%32 of word t/32 is set if triangle t can touch the tile
            for(int w = warp; w < words; w += WARPS) {
                const int t = w * 32 + lane;
                const bool touches =
                    t < NT && circleTouchesTile(x0, y0, HALO, s_tri + t * TRI_SCALARS);
                const unsigned int bits = __ballot_sync(0xffffffffu, touches);
                if(lane == 0) {
                    s_mask[w] = bits;
                }
            }
            __syncthreads();

#if WINDOWS || FLIP
            // The region's columns this tile renders: all for the first tile of a row, else the 16
            // right ones; the 2 * HALO left ones are the previous tile's right ones
            const int first = x0 == 0 ? 0 : 2 * HALO;
            const int fresh = REGION - first;
            for(int k = tid; k < REGION * fresh; k += TILE_PARTS) {
                const int x = x0 - HALO + first + k % fresh;
                const int y = y0 - HALO + k / fresh;
                float r = 0.0f, g = 0.0f, b = 0.0f; // outside the image: in no window
#if FLIP
                // The border pixel is repeated outside the image; it lies in the region the tile's
                // list covers
                const int xi = min(max(x, 0), W - 1);
                const int yi = min(max(y, 0), H - 1);
                colourOf(xi, yi, tri_p, bg, words, s_mask, s_tri, r, g, b);
                const float *t = target + ((long long)yi * W + xi) * 3;
                const float d[3] = {
                    linearOf(r) - linearOf(t[0]),
                    linearOf(g) - linearOf(t[1]),
                    linearOf(b) - linearOf(t[2])
                };
                float xyz[3]; // the opponent colour of the difference (the host's opponentOf())
                times(flip.to_xyz, d, xyz);
                r = xyz[1];
                g = xyz[0] - xyz[1];
                b = xyz[1] - xyz[2];
#else
                if(x >= 0 && x < W && y >= 0 && y < H) {
                    colourOf(x, y, tri_p, bg, words, s_mask, s_tri, r, g, b);
                }
#endif
                float *const px = s_img + (k / fresh * REGION + slotOf(x)) * 3;
                px[0] = r;
                px[1] = g;
                px[2] = b;
            }
            __syncthreads();
#if SSIM
            addWindows(s_img, s_h, target, stats, W, H, x0, y0, gw, &part, 0, true);
#elif FLIP
            part += flipOfTile(s_img, s_h, flip, flip_blob + FLIP_CONSTANTS, W, H, x0, y0);
#else
            addWindows(s_img, s_h, target, stats, W, H, x0, y0, gw, parts, 1, false);
            halveTile(s_img, scales, W, H, x0, y0);
#endif
#else
            const int x = x0 + tid % TILE;
            const int y = y0 + tid / TILE;
            float r = 0.0f, g = 0.0f, b = 0.0f; // outside the image: in no block
            if(x < W && y < H) {
                colourOf(x, y, tri_p, bg, words, s_mask, s_tri, r, g, b);
                addDeviation(part, target, W, x, y, r, g, b);
            }
#if MULTI_RESOLUTION
            addCoarseLevels(part, s_coarse, coarse, W, H, x, y, tid, r, g, b);
#endif
#endif
            __syncthreads(); // the next tile's list overwrites the mask
        }
    }

#if MS_SSIM
    double sums[MS_SCALES][3]; // thread 0's sums per scale and channel
    for(int c = 0; c < 3; ++c) {
        sums[0][c] = joinBlock(parts[c], s_warp);
    }
    const float *level =
        stats + 6LL * (W - 2 * SSIM_RADIUS) * (H - 2 * SSIM_RADIUS); // the target at scale 2
    const float *img = scales;                                       // the image at scale 2
    for(int j = 1; j < MS_SCALES; ++j) {
        const int w = W >> j, h = H >> j;
        const float *level_stats = level + 3LL * w * h;
        for(int c = 0; c < 3; ++c) {
            parts[c] = 0.0f;
        }
        for(int y0 = 0; y0 < h - SSIM_RADIUS; y0 += TILE) {
            for(int x0 = 0; x0 < w - SSIM_RADIUS; x0 += TILE) {
                // The tile's region from the item's scale (0 outside it), in the ring's slots
                for(int k = tid; k < REGION_PIXELS; k += TILE_PARTS) {
                    const int x = x0 - SSIM_RADIUS + k % REGION;
                    const int y = y0 - SSIM_RADIUS + k / REGION;
                    const bool inside = x >= 0 && x < w && y >= 0 && y < h;
                    float *const px = s_img + (k / REGION * REGION + slotOf(x)) * 3;
                    for(int c = 0; c < 3; ++c) {
                        px[c] = inside ? img[((long long)y * w + x) * 3 + c] : 0.0f;
                    }
                }
                __syncthreads();
                addWindows(
                    s_img,
                    s_h,
                    level,
                    level_stats,
                    w,
                    h,
                    x0,
                    y0,
                    gw,
                    parts,
                    1,
                    j == MS_SCALES - 1
                );
            }
        }
        for(int c = 0; c < 3; ++c) {
            sums[j][c] = joinBlock(parts[c], s_warp);
        }
        level = level_stats + 6LL * (w - 2 * SSIM_RADIUS) * (h - 2 * SSIM_RADIUS);
        img += 3LL * w * h;
    }
    if(tid == 0) {
        // The host's msSsimDissimilarity(): per channel 1 - prod (1 - mean)^exponent, by logarithms
        const double exponents[MS_SCALES] = {0.0448, 0.2856, 0.3001, 0.2363, 0.1333};
        double total = 0.0;
        for(int c = 0; c < 3; ++c) {
            double log_ms = 0.0;
            bool none = false;
            for(int j = 0; j < MS_SCALES; ++j) {
                const double windows =
                    (double)((W >> j) - 2 * SSIM_RADIUS) * (double)((H >> j) - 2 * SSIM_RADIUS);
                const double mean = sums[j][c] / windows;
                none = none || mean >= 1.0;
                log_ms += none ? 0.0 : exponents[j] * log1p(-mean);
            }
            total += none ? 1.0 : -expm1(log_ms);
        }
        fitness[item] = (float)total;
    }
#else
    const double sum = joinBlock(part, s_warp);
    if(tid == 0) {
        fitness[item] = (float)(FLIP ? sum / ((double)W * H) : sum); // flip: the mean
    }
#endif
}
