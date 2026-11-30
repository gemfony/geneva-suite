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

// CUDA Mona-Lisa fitness kernel for example cuda-worker -- PIXEL-PARALLEL, FP32 version.
//
// Runtime-compiled by the GGPUConsumer's CUDA backend (NVRTC). The batch is evaluated in ONE launch
// of n_items * threads_per_item threads: each item is handled by `threads_per_item` cooperating
// threads, each rendering a STRIPE of the image's pixels and atomic-accumulating its partial deviation
// into the item's fitness. The backend zeroes the fitness buffer before launch. This gives strong GPU
// utilisation even for SMALL populations on a large canvas (where one-thread-per-individual would
// leave the GPU mostly idle); for large populations threads_per_item can be 1 and per-individual
// parallelism already saturates the device.
//
// This is the FP32 path: params/fitness/target are all float (the genome and the target image are
// float on the host too), so the whole device pipeline runs in single precision -- the actual FP32
// speedup. The math mirrors the host float score() in GMonaLisaProblem.hpp, so a CPU run and a GPU run
// agree closely (not bit-identical: the parallel-stripe atomic sum reassociates the per-pixel terms).
//
// problem-constant blob (floats): [W, H, target(W*H*3)].
// per-item parameters (dim = 10*NT + 3): per triangle [cx cy radius a1 a2 a3 r g b alpha], then bg[3].
//
// Triangle-corner caching: in the default launch geometry the backend maps ONE CUDA BLOCK to ONE item
// (blockDim.x == threads_per_item, see GCUDABackend.cpp). In that fast path the item's triangle corners
// are computed ONCE into SHARED memory cooperatively by the block's threads, so all pixel-threads of the
// item read them -- this is what lets each item carry ~1000 triangles (a per-thread corner array of that
// size would be infeasible). A general (any-geometry) fallback computes each triangle's corners inline
// per pixel with no cache.
//
// The cache is DYNAMIC shared memory (extern __shared__), sized at launch for the item's triangles
// (9 floats per triangle, GMonaLisaGPUMarshaller::sharedMemoryPerBlock()) rather than for the most
// triangles an individual may have, so that more blocks fit on a multiprocessor. A launch whose
// cache is too small for the item's triangles takes the fallback, so no triangle is ever dropped.

extern "C" __global__ void evaluate(
    const float *params,
    int n_items,
    int dim,
    const unsigned char *pconst,
    int pconst_size,
    float *fitness,
    int threads_per_item
) {
    if(threads_per_item < 1) {
        threads_per_item = 1;
    }

    const float *pc = reinterpret_cast<const float *>(pconst);
    const int W = (int)pc[0];
    const int H = (int)pc[1];
    const float *target = pc + 2;

    const float scale = (float)(W < H ? W : H);
    const float twoPi = 2.0f * 3.14159265358979323846f;
    const long long nPixels = (long long)W * H;
    const int NT_full = (dim - 3) / 10;

    // The bytes of dynamic shared memory this launch gave each block (the PTX special register)
    unsigned int cache_bytes = 0;
    asm("mov.u32 %0, %%dynamic_smem_size;" : "=r"(cache_bytes));
    const bool cache_fits = (long long)NT_full * 9 * sizeof(float) <= (long long)cache_bytes;

    // Fast path: one block == one item (blockDim.x == threads_per_item), and the cache holds the
    // item's triangles. Cache this item's triangle corners once into shared memory, then every
    // pixel-thread of the block reads them.
    if(blockDim.x == (unsigned)threads_per_item && cache_fits) {
        const int item = blockIdx.x;
        if(item >= n_items) {
            return;
        }
        const int stripe = threadIdx.x;
        const float *p = params + (long long)item * dim;
        const int NT = NT_full;
        const float bgR = p[10 * NT + 0];
        const float bgG = p[10 * NT + 1];
        const float bgB = p[10 * NT + 2];

        extern __shared__ float s_cache[];
        float *const s_corners = s_cache; // 6 per triangle
        // The triangle is inscribed in a circle (its three vertices lie on it), so a pixel can be inside
        // the triangle only if it is inside that circumcircle. Cache the circle (centre + radius^2, in
        // pixels) alongside the corners and use it as the per-pixel reject: it is cheaper than the
        // axis-aligned bounding box (no fminf/fmaxf, just one squared-distance test) and measured ~1.29x
        // faster than the bbox cull at 1000 triangles. The DOUBLE kernel cannot afford this extra cache
        // (1000 triangles of 9 doubles would not fit the 48 KB of shared memory a block gets), so it
        // keeps the bbox cull.
        float *const s_circle = s_cache + 6 * NT; // cx, cy, radius^2 (pixels), 3 per triangle
        // Cooperatively compute the corners and the bounding circle of every triangle once. The FLOAT
        // kernel uses the fast __cosf/__sinf intrinsics (the double kernel has no such intrinsic): corners
        // are computed only once per item, not per pixel, so the reduced precision barely shifts edge
        // pixels while giving the best GPU time for this FP32 personality.
        for(int t = threadIdx.x; t < NT; t += blockDim.x) {
            const float *tri = p + t * 10;
            const float cx = tri[0] * W;
            const float cy = tri[1] * H;
            const float radius = tri[2];
            const float radius_px = radius * scale;
            s_circle[t * 3 + 0] = cx;
            s_circle[t * 3 + 1] = cy;
            s_circle[t * 3 + 2] = radius_px * radius_px;
            for(int k = 0; k < 3; ++k) {
                const float ang = tri[3 + k] * twoPi;
                s_corners[t * 6 + k * 2 + 0] = cx + radius * __cosf(ang) * scale;
                s_corners[t * 6 + k * 2 + 1] = cy + radius * __sinf(ang) * scale;
            }
        }
        __syncthreads();

        // This thread renders the pixels pix where (pix % threads_per_item == stripe).
        float partial = 0.0f;
        for(long long pix = stripe; pix < nPixels; pix += threads_per_item) {
            const int x = (int)(pix % W);
            const int y = (int)(pix / W);
            const float px = x + 0.5f;
            const float py = y + 0.5f;
            float r = bgR, g = bgG, b = bgB;
            for(int t = 0; t < NT; ++t) {
                // Circumcircle reject: skip this triangle unless the pixel lies inside its bounding circle.
                const float ccx = s_circle[t * 3 + 0];
                const float ccy = s_circle[t * 3 + 1];
                const float cr2 = s_circle[t * 3 + 2];
                const float ddx = px - ccx, ddy = py - ccy;
                if(ddx * ddx + ddy * ddy > cr2) {
                    continue;
                }
                const float *c = s_corners + t * 6;
                const float x1 = c[0], y1 = c[1], x2 = c[2], y2 = c[3], x3 = c[4], y3 = c[5];
                const float d1 = (px - x2) * (y1 - y2) - (py - y2) * (x1 - x2);
                const float d2 = (px - x3) * (y2 - y3) - (py - y3) * (x2 - x3);
                const float d3 = (px - x1) * (y3 - y1) - (py - y1) * (x3 - x1);
                const bool hasNeg = (d1 < 0) || (d2 < 0) || (d3 < 0);
                const bool hasPos = (d1 > 0) || (d2 > 0) || (d3 > 0);
                if(!(hasNeg && hasPos)) {
                    const float *tri = p + t * 10;
                    const float a = tri[9];
                    r = (1.0f - a) * r + a * tri[6];
                    g = (1.0f - a) * g + a * tri[7];
                    b = (1.0f - a) * b + a * tri[8];
                }
            }
            const long long idx = pix * 3;
            const float dr = target[idx] - r;
            const float dg = target[idx + 1] - g;
            const float db = target[idx + 2] - b;
            const float f = 0.04f;
            partial += dr * dr / (dr * dr + f);
            partial += dg * dg / (dg * dg + f);
            partial += db * db / (db * db + f);
        }
        atomicAdd(&fitness[item], partial);
        return;
    }

    // Fallback path: arbitrary launch geometry (a block may span multiple items), or a cache too small
    // for the item's triangles. No corner cache -- corners are recomputed inline per pixel. Slower, but
    // correct for any geometry. Not used by the default config.
    const long long gid = (long long)blockIdx.x * blockDim.x + threadIdx.x;
    const int item = (int)(gid / threads_per_item);
    const int stripe = (int)(gid % threads_per_item);
    if(item >= n_items) {
        return;
    }
    const float *p = params + (long long)item * dim;
    const int NT = NT_full;
    const float bgR = p[10 * NT + 0];
    const float bgG = p[10 * NT + 1];
    const float bgB = p[10 * NT + 2];

    float partial = 0.0f;
    for(long long pix = stripe; pix < nPixels; pix += threads_per_item) {
        const int x = (int)(pix % W);
        const int y = (int)(pix / W);
        const float px = x + 0.5f;
        const float py = y + 0.5f;
        float r = bgR, g = bgG, b = bgB;
        for(int t = 0; t < NT; ++t) {
            const float *tri = p + t * 10;
            const float cx = tri[0] * W;
            const float cy = tri[1] * H;
            const float radius = tri[2];
            const float a0 = tri[3] * twoPi, a1 = tri[4] * twoPi, a2 = tri[5] * twoPi;
            const float x1 = cx + radius * __cosf(a0) * scale,
                        y1 = cy + radius * __sinf(a0) * scale;
            const float x2 = cx + radius * __cosf(a1) * scale,
                        y2 = cy + radius * __sinf(a1) * scale;
            const float x3 = cx + radius * __cosf(a2) * scale,
                        y3 = cy + radius * __sinf(a2) * scale;
            const float minx = fminf(x1, fminf(x2, x3));
            const float maxx = fmaxf(x1, fmaxf(x2, x3));
            const float miny = fminf(y1, fminf(y2, y3));
            const float maxy = fmaxf(y1, fmaxf(y2, y3));
            if(px < minx || px > maxx || py < miny || py > maxy) {
                continue;
            }
            const float d1 = (px - x2) * (y1 - y2) - (py - y2) * (x1 - x2);
            const float d2 = (px - x3) * (y2 - y3) - (py - y3) * (x2 - x3);
            const float d3 = (px - x1) * (y3 - y1) - (py - y1) * (x3 - x1);
            const bool hasNeg = (d1 < 0) || (d2 < 0) || (d3 < 0);
            const bool hasPos = (d1 > 0) || (d2 > 0) || (d3 > 0);
            if(!(hasNeg && hasPos)) {
                const float a = tri[9];
                r = (1.0f - a) * r + a * tri[6];
                g = (1.0f - a) * g + a * tri[7];
                b = (1.0f - a) * b + a * tri[8];
            }
        }
        const long long idx = pix * 3;
        const float dr = target[idx] - r;
        const float dg = target[idx + 1] - g;
        const float db = target[idx + 2] - b;
        const float f = 0.04f;
        partial += dr * dr / (dr * dr + f);
        partial += dg * dg / (dg * dg + f);
        partial += db * db / (db * db + f);
    }
    atomicAdd(&fitness[item], partial);
}
