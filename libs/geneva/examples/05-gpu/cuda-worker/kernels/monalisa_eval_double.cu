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

// CUDA Mona-Lisa fitness kernel for example cuda-worker -- FP64 version.
//
// Runtime-compiled by the GGPUConsumer's CUDA backend (NVRTC). The batch is evaluated in ONE launch:
// one block of 256 threads per item. The kernel takes the steps of the host renderer in
// GMonaLisaProblem.hpp in the same order (see there for the algorithm), so a CPU run and a GPU run
// stay comparable; the names of the device functions below are those of the host functions:
//
//  1. The block computes each triangle's corners once, into shared memory; its circumcircle
//     (centre, squared radius, in pixels: three products) is computed where it is needed, as
//     1000 triangles of 9 doubles would not fit into the 48 KB of shared memory a block gets. The corners use sin/cos, and their sums and products are
//     rounded one by one (__dadd_rn/__dmul_rn), as on the host.
//  2. The image is cut into tiles of 16 x 16 pixels, one pixel per thread, visited row by row. Per
//     tile each warp tests 32 triangles against the tile and records the result with a ballot: one
//     bit per triangle, in genome order.
//  3. Each thread colours its pixel: the triangles whose bit is set, in order -- the circumcircle
//     test, the exact edge test, the blend.
//  4. Each thread adds the deviation of its pixels to its own part. At the end the 256
//     parts are joined in double in a fixed tree: within each warp by shuffles at the distances 16
//     ... 1, then the eight warp sums at the distances 4, 2, 1. One write per item, no atomics: the
//     same item gives the same value at every launch.
//
// The fitness measure is a compile-time constant: the marshaller passes MONALISA_FITNESS_MEASURE
// (GMonaLisaProblem.hpp, FitnessMeasure: 0 pixel, 1 multi_resolution, 2 ssim) when the consumer
// compiles the kernel, so a measure costs nothing in another one. multi_resolution adds to step 4
// the deviations of the 2x2 and 4x4 block means (the steps of the host's scoreMultiResolution()):
// each block lies inside a tile; its sum is formed by shuffles inside a warp (two rows of the
// tile), the lower half of a 4x4 block through shared memory from the next warp, and its weighted
// deviation is added to the part of the thread of the block's top left pixel.
//
// ssim (2) replaces step 4 by the structural dissimilarity of the windows (the steps of the host's
// scoreSsim()): the tile's 16 x 16 pixels are the centres of 11 x 11 windows; the tile's pass
// renders the 26 x 26 region of the centres and their halo of 5 pixels (2.64 pixels per thread)
// into shared memory, its list holding the triangles that can touch the region; then each thread
// adds 1 - SSIM of its window, channel by channel, from that region and the target. A window counts
// only if it lies wholly inside the image; a tile without such a window is skipped.
//
// Only nvcc's contraction of a multiply and an add into one fused operation in the per-pixel steps,
// and the device sine and cosine, can make a pixel's value differ from the host's.
//
// problem-constant blob (doubles): [W, H, target(W*H*3)], for multi_resolution followed by
// [weight1, weight2, level1((W/2)*(H/2)*3), level2((W/4)*(H/4)*3)] (the target's block means), for
// ssim by [window weights(121), per window centre (W-10)*(H-10) and channel the target's mean and
// variance] (the host's SsimStatistics).
// per-item parameters (dim = 10*NT + 3): per triangle [cx cy radius a1 a2 a3 r g b alpha], then bg[3].
//
// Shared memory (dynamic, sized at launch by GMonaLisaGPUMarshaller::sharedMemoryPerBlock()):
// 8 doubles for the warp sums, the tile's bit mask (one 32-bit word per 32 triangles, padded to an
// even number of words), 6 doubles per triangle (x1, y1, x2, y2, x3, y3), then for
// multi_resolution the lower halves of the tile's 4x4 block sums (COARSE_SCALARS doubles), for
// ssim the colours of the tile's region (REGION_PIXELS * 3 doubles).
//
// The GPU consumer launches one block per item of the 256 threads the marshaller asks for
// (parallelWorkPerItem()) and refuses, before the launch, more shared memory than a block gets. A
// launch without them anyway, or with a problem-constant blob of another size than the layout of
// the compiled measure gives, scores nothing: every item gets NaN, which Geneva treats as an
// evaluation error.

#define TILE           16
#define TILE_PARTS     (TILE * TILE)
#define WARPS          (TILE_PARTS / 32)
#define COARSE_SCALARS ((TILE / 4) * (TILE / 4) * 3) // the lower halves of the 4x4 blocks
#define SSIM_RADIUS    5                             // the half edge of the window of ssim
#define SSIM_EDGE      (2 * SSIM_RADIUS + 1)
#define REGION         (TILE + 2 * SSIM_RADIUS) // a tile's window centres and their halo
#define REGION_PIXELS  (REGION * REGION)
#define TRI_SCALARS    6

#ifndef MONALISA_FITNESS_MEASURE
#error "MONALISA_FITNESS_MEASURE is not defined: the marshaller passes it (kernelDefinitions())"
#endif
#if MONALISA_FITNESS_MEASURE != 0 && MONALISA_FITNESS_MEASURE != 1 && MONALISA_FITNESS_MEASURE != 2
#error "This kernel computes the fitness measures pixel (0), multi_resolution (1) and ssim (2) only"
#endif
#define MULTI_RESOLUTION (MONALISA_FITNESS_MEASURE == 1)
#define SSIM             (MONALISA_FITNESS_MEASURE == 2)
#define HALO             (SSIM ? SSIM_RADIUS : 0) // the pixels around a tile its list covers

__device__ __forceinline__ void circleOf(const double *tri, int W, int H, double *out) {
    const double radius = __dmul_rn(tri[2], (double)(W < H ? W : H));
    out[0] = __dmul_rn(tri[0], (double)W);
    out[1] = __dmul_rn(tri[1], (double)H);
    out[2] = __dmul_rn(radius, radius);
}

__device__ __forceinline__ void cornersOf(const double *tri, int W, int H, double *out) {
    const double cx = __dmul_rn(tri[0], (double)W);
    const double cy = __dmul_rn(tri[1], (double)H);
    const double radius = __dmul_rn(tri[2], (double)(W < H ? W : H));
    const double twoPi = 2.0 * 3.14159265358979323846;
    for(int k = 0; k < 3; ++k) {
        const double ang = __dmul_rn(tri[3 + k], twoPi);
        double s, c;
        sincos(ang, &s, &c);
        out[k * 2 + 0] = __dadd_rn(cx, __dmul_rn(radius, c));
        out[k * 2 + 1] = __dadd_rn(cy, __dmul_rn(radius, s));
    }
}

// Whether the circle can touch a pixel centre of the tile or of the halo pixels around it; the
// host's TILE_MARGIN: 1 + 2^-16
__device__ __forceinline__ bool circleTouchesTile(int x0, int y0, int halo, const double *circle) {
    const double loX = (double)(x0 - halo) + 0.5, hiX = (double)(x0 + TILE + halo) - 0.5;
    const double loY = (double)(y0 - halo) + 0.5, hiY = (double)(y0 + TILE + halo) - 0.5;
    const double ex = fmax(0.0, fmax(loX - circle[0], circle[0] - hiX));
    const double ey = fmax(0.0, fmax(loY - circle[1], circle[1] - hiY));
    return ex * ex + ey * ey <= circle[2] * (1.0 + 1.0 / 65536.0);
}

__device__ __forceinline__ bool insideCircle(double px, double py, const double *circle) {
    const double dx = px - circle[0];
    const double dy = py - circle[1];
    return dx * dx + dy * dy <= circle[2];
}

__device__ __forceinline__ bool insideTriangle(double px, double py, const double *c) {
    const double x1 = c[0], y1 = c[1], x2 = c[2], y2 = c[3], x3 = c[4], y3 = c[5];
    const double d1 = (px - x2) * (y1 - y2) - (py - y2) * (x1 - x2);
    const double d2 = (px - x3) * (y2 - y3) - (py - y3) * (x2 - x3);
    const double d3 = (px - x1) * (y3 - y1) - (py - y1) * (x3 - x1);
    const bool hasNeg = (d1 < 0) || (d2 < 0) || (d3 < 0);
    const bool hasPos = (d1 > 0) || (d2 > 0) || (d3 > 0);
    return !(hasNeg && hasPos);
}

__device__ __forceinline__ void blend(double &r, double &g, double &b, const double *tri) {
    const double a = tri[9];
    r = (1.0 - a) * r + a * tri[6];
    g = (1.0 - a) * g + a * tri[7];
    b = (1.0 - a) * b + a * tri[8];
}

__device__ __forceinline__ double deviation(double target, double colour) {
    const double d = target - colour;
    return d * d / (d * d + 0.04);
}

// The colour of the pixel (x, y): the background, then the triangles of the tile's list (s_mask)
// that cover its centre, in genome order
__device__ __forceinline__ void colourOf(
    int x,
    int y,
    int W,
    int H,
    const double *p,
    int NT,
    int words,
    const unsigned int *s_mask,
    const double *s_tri,
    double &r,
    double &g,
    double &b
) {
    const double px = x + 0.5;
    const double py = y + 0.5;
    r = p[10 * NT + 0];
    g = p[10 * NT + 1];
    b = p[10 * NT + 2];
    for(int w = 0; w < words; ++w) {
        unsigned int bits = s_mask[w];
        while(bits != 0u) {
            const int t = w * 32 + __ffs(bits) - 1;
            bits &= bits - 1u;
            double circle[3];
            circleOf(p + t * 10, W, H, circle);
            if(insideCircle(px, py, circle) && insideTriangle(px, py, s_tri + t * TRI_SCALARS)) {
                blend(r, g, b, p + t * 10);
            }
        }
    }
}

#if SSIM
// The value of channel c of the pixel (x, y) of an image of three channels, stride pixels per row
__device__ __forceinline__ double channelAt(const double *img, int stride, int x, int y, int c) {
    return img[((long long)y * stride + x) * 3 + c];
}

// 1 - SSIM of one window and channel c (the host's windowDissimilarity(), its order of operations,
// each product and sum rounded on its own): the rendered window whose top left pixel img points to
// (stride pixels per row) against the target's (W pixels per row), whose mean my and variance vy
// are known; w the window weights. SSIM = (2 mx my + C1)(2 sxy + C2) /
// ((mx^2 + my^2 + C1)(vx + vy + C2)), C1 = 0.01^2, C2 = 0.03^2.
__device__ __forceinline__ double windowDissimilarity(
    const double *img,
    int stride,
    const double *target,
    int W,
    int c,
    const double *w,
    double my,
    double vy
) {
    const double C1 = (double)0.0001;
    const double C2 = (double)0.0009;
    double mx = 0.0;
    for(int j = 0; j < SSIM_EDGE; ++j) {
        for(int i = 0; i < SSIM_EDGE; ++i) {
            mx = __dadd_rn(mx, __dmul_rn(w[j * SSIM_EDGE + i], channelAt(img, stride, i, j, c)));
        }
    }
    double vx = 0.0;
    double sxy = 0.0;
    for(int j = 0; j < SSIM_EDGE; ++j) {
        for(int i = 0; i < SSIM_EDGE; ++i) {
            const double wij = w[j * SSIM_EDGE + i];
            const double dx = channelAt(img, stride, i, j, c) - mx;
            const double dy = channelAt(target, W, i, j, c) - my;
            vx = __dadd_rn(vx, __dmul_rn(wij, __dmul_rn(dx, dx)));
            sxy = __dadd_rn(sxy, __dmul_rn(wij, __dmul_rn(dx, dy)));
        }
    }
    const double num = __dmul_rn(
        __dadd_rn(__dmul_rn(__dmul_rn(2.0, mx), my), C1),
        __dadd_rn(__dmul_rn(2.0, sxy), C2)
    );
    const double den = __dmul_rn(
        __dadd_rn(__dadd_rn(__dmul_rn(mx, mx), __dmul_rn(my, my)), C1),
        __dadd_rn(__dadd_rn(vx, vy), C2)
    );
    return 1.0 - num / den;
}
#endif

// The deviation of the pixel (x, y) of the colour (r, g, b), added to the part, channel by channel
__device__ __forceinline__ void addDeviation(
    double &part,
    const double *target,
    int W,
    int x,
    int y,
    double r,
    double g,
    double b
) {
    const double *t = target + ((long long)y * W + x) * 3;
    part += deviation(t[0], r);
    part += deviation(t[1], g);
    part += deviation(t[2], b);
}

#if MULTI_RESOLUTION
// The deviation of a block whose colour sums (r, g, b) times scale are its means from the target's
// block means t, the three channels in order
__device__ __forceinline__ double
blockDeviation(const double *t, double scale, double r, double g, double b) {
    return deviation(t[0], __dmul_rn(r, scale)) + deviation(t[1], __dmul_rn(g, scale)) +
           deviation(t[2], __dmul_rn(b, scale));
}

// The coarse levels of multi_resolution for the pixel (x, y) of the thread tid with the colour
// (r, g, b) (0 outside the image). A warp holds two rows of the tile; a 2x2 sum is (top left + top
// right) + (bottom left + bottom right), formed in the lane of the top left pixel; a 4x4 sum is
// the same of its four 2x2 sums, its lower half taken from the next warp through s_coarse. A block
// wholly inside the image adds its weighted deviation to the part of its top left pixel's thread.
// Called by every thread of the block (it synchronizes).
__device__ __forceinline__ void addCoarseLevels(
    double &part,
    double *s_coarse,
    const double *coarse,
    int W,
    int H,
    int x,
    int y,
    int tid,
    double r,
    double g,
    double b
) {
    const double *level1 = coarse + 2;
    const double *level2 = level1 + (long long)(W / 2) * (H / 2) * 3;
    const int lane = tid % 32;
    const int warp = tid / 32;
    const int tx = tid % TILE;

    const double hr = r + __shfl_down_sync(0xffffffffu, r, 1);
    const double hg = g + __shfl_down_sync(0xffffffffu, g, 1);
    const double hb = b + __shfl_down_sync(0xffffffffu, b, 1);
    const double sr = hr + __shfl_down_sync(0xffffffffu, hr, 16);
    const double sg = hg + __shfl_down_sync(0xffffffffu, hg, 16);
    const double sb = hb + __shfl_down_sync(0xffffffffu, hb, 16);
    if(lane < TILE && tx % 2 == 0 && x + 1 < W && y + 1 < H) {
        const double *t = level1 + ((long long)(y / 2) * (W / 2) + x / 2) * 3;
        part += __dmul_rn(coarse[0], blockDeviation(t, 0.25, sr, sg, sb));
    }

    const double qr = sr + __shfl_down_sync(0xffffffffu, sr, 2);
    const double qg = sg + __shfl_down_sync(0xffffffffu, sg, 2);
    const double qb = sb + __shfl_down_sync(0xffffffffu, sb, 2);
    const bool holds4 = lane < TILE && tx % 4 == 0;
    const int slot = ((warp / 2) * (TILE / 4) + tx / 4) * 3;
    if(holds4 && warp % 2 == 1) {
        s_coarse[slot + 0] = qr;
        s_coarse[slot + 1] = qg;
        s_coarse[slot + 2] = qb;
    }
    __syncthreads();
    if(holds4 && warp % 2 == 0 && x + 3 < W && y + 3 < H) {
        const double *t = level2 + ((long long)(y / 4) * (W / 4) + x / 4) * 3;
        part += __dmul_rn(
            coarse[1],
            blockDeviation(
                t,
                0.0625,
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

// The bytes of the problem-constant blob of a W x H target in the layout of the compiled measure
__device__ __forceinline__ long long constantBytes(int W, int H) {
    const long long CW = W > 2 * SSIM_RADIUS ? W - 2 * SSIM_RADIUS : 0;
    const long long CH = H > 2 * SSIM_RADIUS ? H - 2 * SSIM_RADIUS : 0;
    return (2LL + 3LL * W * H +
            (MULTI_RESOLUTION ? 2LL + 3LL * (W / 2) * (H / 2) + 3LL * (W / 4) * (H / 4) : 0LL) +
            (SSIM ? SSIM_EDGE * SSIM_EDGE + 6LL * CW * CH : 0LL)) *
           (long long)sizeof(double);
}

// The number of bytes of shared memory the kernel needs for NT triangles
__device__ __forceinline__ long long sharedBytes(int NT) {
    const int words = (NT + 31) / 32;
    return 8LL * sizeof(double) + (long long)(words + words % 2) * 4 +
           (long long)NT * TRI_SCALARS * sizeof(double) +
           (MULTI_RESOLUTION ? COARSE_SCALARS * (long long)sizeof(double) : 0LL) +
           (SSIM ? REGION_PIXELS * 3 * (long long)sizeof(double) : 0LL);
}

extern "C" __global__ void evaluate(
    const double *params,
    int n_items,
    int dim,
    const unsigned char *pconst,
    int pconst_size,
    double *fitness,
    int threads_per_item
) {
    if(threads_per_item < 1) {
        threads_per_item = 1;
    }

    const double *pc = reinterpret_cast<const double *>(pconst);
    // A blob too short to hold the size, or of another size than its layout, is not read
    const bool sized = pconst_size >= 2 * (int)sizeof(double);
    const int W = sized ? (int)pc[0] : 0;
    const int H = sized ? (int)pc[1] : 0;
    const double *target = pc + 2;
    const int NT = (dim - 3) / 10;
#if MULTI_RESOLUTION
    const double *coarse = target + (long long)W * H * 3;
#endif
#if SSIM
    const double *weights = target + (long long)W * H * 3;
    const double *stats = weights + SSIM_EDGE * SSIM_EDGE;
#endif

    // The bytes of dynamic shared memory this launch gave each block (the PTX special register)
    unsigned int cache_bytes = 0;
    asm("mov.u32 %0, %%dynamic_smem_size;" : "=r"(cache_bytes));

    if(blockDim.x != TILE_PARTS || threads_per_item != TILE_PARTS ||
       sharedBytes(NT) > (long long)cache_bytes || W < 1 || H < 1 ||
       constantBytes(W, H) != pconst_size) {
        const long long gid = (long long)blockIdx.x * blockDim.x + threadIdx.x;
        if(gid % threads_per_item == 0 && gid / threads_per_item < n_items) {
            fitness[gid / threads_per_item] = __longlong_as_double(0x7ff8000000000000LL); // NaN
        }
        return;
    }
    const int item = blockIdx.x;
    if(item >= n_items) {
        return;
    }
    const double *p = params + (long long)item * dim;
    const int tid = threadIdx.x;
    const int lane = tid % 32;
    const int warp = tid / 32;
    const int words = (NT + 31) / 32;

    extern __shared__ double s_mem[];
    double *const s_warp = s_mem;
    unsigned int *const s_mask = reinterpret_cast<unsigned int *>(s_mem + WARPS);
    double *const s_tri = reinterpret_cast<double *>(s_mask + words + words % 2);
#if MULTI_RESOLUTION
    double *const s_coarse = s_tri + NT * TRI_SCALARS;
#endif
#if SSIM
    double *const s_img = s_tri + NT * TRI_SCALARS; // the colours of the tile's region
#endif

    for(int t = tid; t < NT; t += TILE_PARTS) {
        cornersOf(p + t * 10, W, H, s_tri + t * TRI_SCALARS);
    }
    __syncthreads();

    double part = 0.0;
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
                bool touches = false;
                if(t < NT) {
                    double circle[3];
                    circleOf(p + t * 10, W, H, circle);
                    touches = circleTouchesTile(x0, y0, HALO, circle);
                }
                const unsigned int bits = __ballot_sync(0xffffffffu, touches);
                if(lane == 0) {
                    s_mask[w] = bits;
                }
            }
            __syncthreads();

#if SSIM
            for(int k = tid; k < REGION_PIXELS; k += TILE_PARTS) {
                const int x = x0 - SSIM_RADIUS + k % REGION;
                const int y = y0 - SSIM_RADIUS + k / REGION;
                double r = 0.0, g = 0.0, b = 0.0; // outside the image: in no window
                if(x >= 0 && x < W && y >= 0 && y < H) {
                    colourOf(x, y, W, H, p, NT, words, s_mask, s_tri, r, g, b);
                }
                s_img[k * 3 + 0] = r;
                s_img[k * 3 + 1] = g;
                s_img[k * 3 + 2] = b;
            }
            __syncthreads();
            {
                const int x = x0 + tid % TILE - SSIM_RADIUS; // the window's top left pixel
                const int y = y0 + tid / TILE - SSIM_RADIUS;
                const int CW = W - 2 * SSIM_RADIUS; // the window centres along a row
                if(x >= 0 && y >= 0 && x < CW && y < H - 2 * SSIM_RADIUS) {
                    const double *s = stats + ((long long)y * CW + x) * 6;
                    for(int c = 0; c < 3; ++c) {
                        part += windowDissimilarity(
                            s_img + (tid / TILE * REGION + tid % TILE) * 3,
                            REGION,
                            target + ((long long)y * W + x) * 3,
                            W,
                            c,
                            weights,
                            s[2 * c],
                            s[2 * c + 1]
                        );
                    }
                }
            }
#else
            const int x = x0 + tid % TILE;
            const int y = y0 + tid / TILE;
            double r = 0.0, g = 0.0, b = 0.0; // outside the image: in no block
            if(x < W && y < H) {
                colourOf(x, y, W, H, p, NT, words, s_mask, s_tri, r, g, b);
                addDeviation(part, target, W, x, y, r, g, b);
            }
#if MULTI_RESOLUTION
            addCoarseLevels(part, s_coarse, coarse, W, H, x, y, tid, r, g, b);
#endif
#endif
            __syncthreads(); // the next tile's list overwrites the mask
        }
    }

    double sum = part;
    for(int s = 16; s > 0; s /= 2) {
        sum += __shfl_down_sync(0xffffffffu, sum, s);
    }
    if(lane == 0) {
        s_warp[warp] = sum;
    }
    __syncthreads();
    if(tid == 0) {
        fitness[item] = joinGroups(s_warp);
    }
}
