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
// Only nvcc's contraction of a multiply and an add into one fused operation in the per-pixel steps,
// and the device sine and cosine, can make a pixel's value differ from the host's.
//
// problem-constant blob (doubles): [W, H, target(W*H*3)].
// per-item parameters (dim = 10*NT + 3): per triangle [cx cy radius a1 a2 a3 r g b alpha], then bg[3].
//
// Shared memory (dynamic, sized at launch by GMonaLisaGPUMarshaller::sharedMemoryPerBlock()):
// 8 doubles for the warp sums, the tile's bit mask (one 32-bit word per 32 triangles, padded to an
// even number of words), then 6 doubles per triangle (x1, y1, x2, y2, x3, y3).
//
// The GPU consumer launches one block per item of the 256 threads the marshaller asks for
// (parallelWorkPerItem()) and refuses, before the launch, more shared memory than a block gets. A
// launch without them anyway scores nothing: every item gets NaN, which Geneva treats as an
// evaluation error.

#define TILE        16
#define TILE_PARTS  (TILE * TILE)
#define WARPS       (TILE_PARTS / 32)
#define TRI_SCALARS 6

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

// The host's TILE_MARGIN: 1 + 2^-16
__device__ __forceinline__ bool circleTouchesTile(int x0, int y0, const double *circle) {
    const double loX = (double)x0 + 0.5, hiX = (double)(x0 + TILE) - 0.5;
    const double loY = (double)y0 + 0.5, hiY = (double)(y0 + TILE) - 0.5;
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

// The group sums of the parts at the distances 4, 2, 1 (the warp sums are in w[0..WARPS-1])
__device__ __forceinline__ double joinGroups(double *w) {
    for(int s = WARPS / 2; s > 0; s /= 2) {
        for(int i = 0; i < s; ++i) {
            w[i] += w[i + s];
        }
    }
    return w[0];
}

// The number of bytes of shared memory the kernel needs for NT triangles
__device__ __forceinline__ long long sharedBytes(int NT) {
    const int words = (NT + 31) / 32;
    return 8LL * sizeof(double) + (long long)(words + words % 2) * 4 +
           (long long)NT * TRI_SCALARS * sizeof(double);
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
    const int W = (int)pc[0];
    const int H = (int)pc[1];
    const double *target = pc + 2;
    const int NT = (dim - 3) / 10;

    // The bytes of dynamic shared memory this launch gave each block (the PTX special register)
    unsigned int cache_bytes = 0;
    asm("mov.u32 %0, %%dynamic_smem_size;" : "=r"(cache_bytes));

    if(blockDim.x != TILE_PARTS || threads_per_item != TILE_PARTS ||
       sharedBytes(NT) > (long long)cache_bytes) {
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

    for(int t = tid; t < NT; t += TILE_PARTS) {
        cornersOf(p + t * 10, W, H, s_tri + t * TRI_SCALARS);
    }
    __syncthreads();

    double part = 0.0;
    for(int y0 = 0; y0 < H; y0 += TILE) {
        for(int x0 = 0; x0 < W; x0 += TILE) {
            // The tile's list: bit t%32 of word t/32 is set if triangle t can touch the tile
            for(int w = warp; w < words; w += WARPS) {
                const int t = w * 32 + lane;
                bool touches = false;
                if(t < NT) {
                    double circle[3];
                    circleOf(p + t * 10, W, H, circle);
                    touches = circleTouchesTile(x0, y0, circle);
                }
                const unsigned int bits = __ballot_sync(0xffffffffu, touches);
                if(lane == 0) {
                    s_mask[w] = bits;
                }
            }
            __syncthreads();

            const int x = x0 + tid % TILE;
            const int y = y0 + tid / TILE;
            if(x < W && y < H) {
                const double px = x + 0.5;
                const double py = y + 0.5;
                double r = p[10 * NT + 0], g = p[10 * NT + 1], b = p[10 * NT + 2];
                for(int w = 0; w < words; ++w) {
                    unsigned int bits = s_mask[w];
                    while(bits != 0u) {
                        const int t = w * 32 + __ffs(bits) - 1;
                        bits &= bits - 1u;
                        double circle[3];
                        circleOf(p + t * 10, W, H, circle);
                        if(insideCircle(px, py, circle) &&
                           insideTriangle(px, py, s_tri + t * TRI_SCALARS)) {
                            blend(r, g, b, p + t * 10);
                        }
                    }
                }
                addDeviation(part, target, W, x, y, r, g, b);
            }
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
