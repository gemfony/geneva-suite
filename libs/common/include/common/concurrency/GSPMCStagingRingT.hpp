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

#include "common/GMoveOnlyFunctionT.hpp"
#include "common/concurrency/GThreadBudget.hpp"

// Standard headers go here
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

// The only shared-memory hazard in this design is between the background
// producer's bulk refill of a pool and a (stale) reader still touching that
// pool. Both accesses are aligned 64-bit, so on the two architectures Geneva
// supports (x86-64 / AArch64) every access is a single hardware-atomic
// instruction: a reader observes a clean old-or-new value, never a torn half,
// and both values are valid words. The lock-free design (no producer ever
// waits on a reader) makes it deadlock-free. The overlap does occur (the class
// comment says when, and that a word can then be handed out twice); the user
// it was lifted for -- a bulk RNG staging buffer -- accepts that. It is *formally* still a
// data race (a scheduling delay creates no happens-before edge), so under
// ThreadSanitizer we annotate the pool STORAGE as a benign race. We annotate the
// memory (not the writer) because the actual write happens inside the injected
// fill callback, which may be shared with other code paths and must not be
// blanket-suppressed. AnnotateBenignRaceSized covers every access (producer
// write, in-place reader, atomic_ref copy-out) to the named range, which is
// exactly the pool buffer.
//
// Why the race stays: the producer's fill and
// the in-place reader use plain accesses, chosen for speed (the copy-out's
// relaxed atomic_ref loads compile to the same plain loads). The accesses are
// aligned 64-bit words, which the hardware does not tear. By the C++ memory
// model a data race is nevertheless undefined behaviour; it is accepted here
// deliberately, and that is why ThreadSanitizer is annotated for the pool
// storage instead of every access being made atomic.
#if defined(__SANITIZE_THREAD__) || (defined(__has_feature) && __has_feature(thread_sanitizer))
extern "C" void AnnotateBenignRaceSized(
    const char *file,
    int line,
    const volatile void *mem,
    unsigned long size,
    const char *description
);
#define GEM_ANNOTATE_BENIGN_RACE(addr, size, desc)                                                 \
    AnnotateBenignRaceSized(__FILE__, __LINE__, (addr), (size), (desc))
#else
#define GEM_ANNOTATE_BENIGN_RACE(addr, size, desc) ((void)0)
#endif

namespace Gem::Common::Concurrency {

/******************************************************************************/
/**
 * @brief A lock-free ring of @f$N@f$ bulk-filled pools of 64-bit words, kept ahead of an atomic claim
 * cursor by a single background producer.
 *
 * This is a single-producer / multi-consumer staging ring: one background thread bulk-refills @f$N@f$
 * rotating pools ahead of a monotonic claim cursor, and any number of readers claim fixed-size chunks
 * lock-free. Where the words come from is injected as a @ref fill_function (called only from the
 * producer thread and the constructor), so the ring itself is domain-agnostic; it was lifted from the
 * Hap RNG prefetch substrate (the STAGED / QUARANTINE random sources), where a pool is bulk-filled by a
 * SIMD/cuRAND backend. Reads (@ref claimSpan / @ref copyChunkInto) carry no indirection -- the injected
 * callback runs once per pool refill, never on the per-chunk read path.
 *
 * Let @f$W=@f$ @c CHUNK_WORDS (words per chunk), @f$C=@f$ @c CHUNKS_PER_POOL (chunks per pool) and
 * @f$N=@f$ @c N_POOLS. Each pool holds @f$C\cdot W@f$ 64-bit words; the @f$N@f$ pools form a ring.
 *
 * @par Data structure
 * @verbatim
   claim cursor s : atomic<uint64_t>, only ever fetch_add(1)   (chunk index)
                 |
                 |  maps to  pool k = floor(s/C) mod N ,  offset o = (s mod C)*W
                 v
   +===========+===========+===========+===========+
   |  pool 0   |  pool 1   |  pool 2   |  pool 3   |   N rotating pools (here N=4),
   | gen g     | gen g+1   | gen g+2   | gen g-1   |   each = C chunks of W words
   +===========+===========+===========+===========+
        ^  reader is here              ^  producer refills here
        |  (the "lead" pool the        |  (N-1 generations AHEAD of the lead:
        |   cursor currently claims     |   the pool the cursor has just left,
        |   chunks from)                |   reached again after a full rotation)
        |                               |
        +------- the gap (N-1 pools) between the lead and the refill -------+
   @endverbatim
 *
 * @par Algorithm
 * A claim advances the cursor and decodes it (no lock):
 * @f[
 *   s \;\leftarrow\; \texttt{cursor.fetch\_add}(1), \qquad
 *   g = \left\lfloor s/C \right\rfloor, \quad
 *   k = g \bmod N, \quad
 *   o = (s \bmod C)\,W ,
 * @f]
 * yielding the span @f$\texttt{pools}[k]\,[\,o,\,o+W\,)@f$, which holds pool generation @f$g@f$.
 * The background producer keeps the ring filled ahead of the cursor, maintaining the invariant
 * @f[
 *   \texttt{filled\_seq} \;\ge\; \texttt{lead} + (N-1), \qquad
 *   \texttt{lead} = \left\lfloor \texttt{cursor}/C \right\rfloor ,
 * @f]
 * by bulk-filling one pool at a time (pool @f$ (f\!+\!1)\bmod N @f$ for generation @f$f\!+\!1@f$).
 * It @e never inspects or waits on reader state, so a dormant or dead reader can stall nothing --
 * and a reader never waits for the producer either (see "A word can be handed out twice").
 *
 * @par Two read modes (same claim)
 * @li claimSpan() returns a pointer for reading the chunk @e in @e place;
 * @li copyChunkInto() copies the chunk out word-by-word into the caller's private buffer. The copy
 *     uses per-word @c atomic_ref relaxed loads: on x86-64 / AArch64 each lowers to the same plain
 *     aligned move (zero cost), but it keeps the copy strictly per-word -- no wide SIMD load may
 *     straddle the 64-bit granularity the old-or-new guarantee relies on -- and the compiler may not
 *     assume the memory is immutable.
 *
 * @par Benign race condition -- when, and why, it does no harm
 * The single shared-memory hazard is the producer bulk-refilling a pool while a reader still touches
 * it. It is reachable, but harmless, under exactly these conditions:
 * @li @b Atomicity. Every shared cell is an aligned 64-bit word. On the supported architectures
 *     (x86-64, AArch64) an aligned 64-bit load/store is a @e single hardware-atomic instruction, so a
 *     reader observes a clean @b old-or-new value, never a torn half. This is enforced portably by
 *     @c static_assert(@c atomic_ref<uint64_t>::is_always_lock_free) below.
 * @li @b Valid @b words. When the overlap occurs, by the atomicity condition every individual word is
 *     still a valid value; the effect is that a chunk mixes two generations of words.
 * @li @b No @b deadlock. There are no locks and the producer never blocks on reader state.
 *
 * @par A word can be handed out twice
 * The ring does @e not guarantee that every word reaches exactly one reader. Two cases repeat words:
 * @li A reader that reads a span @e in @e place (claimSpan()) while the cursor has moved into the next
 *     pool: the producer refills the pool the cursor has just left, so the reader reads words of a
 *     later generation, which a later claim of the same chunk hands out again.
 * @li Readers that claim faster than the producer fills: they reach a pool before it is refilled and
 *     read the words it held @f$N@f$ generations earlier once more.
 *
 * Measured (@f$W=4096@f$, @f$C=64@f$, @f$N=4@f$, a 32-core host, each reader doing work
 * per word to reach about 33 million words per second, 3 s): no chunk was handed out twice with 1, 8
 * or 16 readers; with 30 readers about a third of all chunks were; readers that do no work per word
 * repeated 52 to 98 % of the chunks. This is accepted for the use the ring was built for, random
 * numbers for optimization: a repeated word falls into another region of the search, not directly
 * after its first use, and is spread over all readers. A use
 * that needs every word exactly once does not use this ring.
 *
 * It is @e formally still a data race, so the pool storage is marked with @c AnnotateBenignRaceSized
 * (see the file-top note); a ThreadSanitizer build then reports zero races while all assertions pass.
 *
 * @tparam CHUNK_WORDS     Words per claimed chunk (@f$W@f$)
 * @tparam CHUNKS_PER_POOL  Chunks per pool (@f$C@f$; pool size @f$=W\cdot C@f$ words)
 * @tparam N_POOLS         Number of rotating pools (@f$N@f$; must be @f$\ge 3@f$ for the quarantine)
 */
template <std::size_t CHUNK_WORDS, std::size_t CHUNKS_PER_POOL = 64, int N_POOLS = 4>
class GSPMCStagingRingT {
    static constexpr std::size_t POOL_WORDS = CHUNK_WORDS * CHUNKS_PER_POOL;
    static_assert(
        N_POOLS >= 3,
        "GSPMCStagingRingT needs >= 3 pools for the quarantine separation."
    );

    // Aligned 64-bit access must be tear-free for the benign old-or-new read to hold.
    static_assert(
        std::atomic_ref<std::uint64_t>::is_always_lock_free,
        "GSPMCStagingRingT requires lock-free aligned 64-bit access (its benign race relies "
        "on tear-free old-or-new reads); this platform does not provide it."
    );

public:
    /** @brief The word type stored in the ring. */
    using word_type = std::uint64_t;

    /**
     * @brief Bulk-fills @p n_words words at @p dst. Invoked only from the constructor and the single
     * producer thread, so it need not be thread-safe with respect to itself.
     */
    using fill_function = GMoveOnlyFunctionT<void(word_type *dst, std::size_t n_words)>;

    /**
     * @brief Builds the ring, fills the initial @c N_POOLS generations and starts the producer thread.
     * @param fill The bulk-fill callback that populates one pool's worth of words.
     */
    explicit GSPMCStagingRingT(fill_function fill)
      : fill_(std::move(fill))
      , pools_(static_cast<std::size_t>(N_POOLS)) {
        for(auto &pool : pools_) {
            pool.resize(POOL_WORDS);
            // Mark the pool storage as an intentional benign race (no-op unless built
            // under ThreadSanitizer); see the note at the top of this file.
            GEM_ANNOTATE_BENIGN_RACE(
                pool.data(),
                POOL_WORDS * sizeof(word_type),
                "GSPMCStagingRingT: benign refill-vs-stale-reader race (aligned 64-bit)"
            );
        }
        // Fill the initial N_POOLS generations (pool k holds generation k).
        for(int k = 0; k < N_POOLS; ++k) {
            fillPool(k);
        }
        filled_seq_.store(static_cast<std::uint64_t>(N_POOLS - 1), std::memory_order_relaxed);
        producer_ = std::jthread([this](const std::stop_token &stop) { this->produce(stop); });
    }

    /** @brief Stops the producer thread and waits for it (std::jthread does both) */
    ~GSPMCStagingRingT() = default;

    GSPMCStagingRingT(const GSPMCStagingRingT &) = delete;
    GSPMCStagingRingT(GSPMCStagingRingT &&) = delete;
    GSPMCStagingRingT &operator=(const GSPMCStagingRingT &) = delete;
    GSPMCStagingRingT &operator=(GSPMCStagingRingT &&) = delete;

    /**
     * @brief Claims the next chunk and returns a pointer to its span for in-place reading.
     * @return Pointer to CHUNK_WORDS words inside one of the pools
     */
    const word_type *claimSpan() {
        const std::uint64_t s = chunk_seq_.fetch_add(1, std::memory_order_relaxed);
        const auto k = static_cast<std::size_t>((s / CHUNKS_PER_POOL) % N_POOLS);
        const std::size_t off = (s % CHUNKS_PER_POOL) * CHUNK_WORDS;
        return pools_[k].data() + off;
    }

    /**
     * @brief Claims the next chunk and copies it out word-by-word into dst.
     *
     * Each word is read with an aligned 64-bit atomic load (old-or-new, never torn), so the resulting
     * private copy is a clean snapshot the caller can serve from without any further pool access.
     *
     * @param dst Destination buffer (at least CHUNK_WORDS words)
     */
    void copyChunkInto(word_type *dst) {
        const std::uint64_t s = chunk_seq_.fetch_add(1, std::memory_order_relaxed);
        const auto k = static_cast<std::size_t>((s / CHUNKS_PER_POOL) % N_POOLS);
        const std::size_t off = (s % CHUNKS_PER_POOL) * CHUNK_WORDS;
        word_type *src = pools_[k].data() + off;
        for(std::size_t i = 0; i < CHUNK_WORDS; ++i) {
            dst[i] = std::atomic_ref<word_type>(src[i]).load(std::memory_order_relaxed);
        }
    }

private:
    /**
     * @brief Bulk-fills pool k from the injected fill callback. The pool storage is annotated as a
     *        benign race, so a concurrent stale reader is not flagged.
     */
    void fillPool(int k) {
        fill_(pools_[static_cast<std::size_t>(k)].data(), POOL_WORDS);
    }

    /**
     * @brief Producer loop: keep pools filled up to (lead + NPools-1) generations ahead.
     * @param stop Asked for a stop when the ring is destroyed
     */
    void produce(const std::stop_token &stop) {
        while(not stop.stop_requested()) {
            const std::uint64_t lead = chunk_seq_.load(std::memory_order_relaxed) / CHUNKS_PER_POOL;
            const std::uint64_t target = lead + static_cast<std::uint64_t>(N_POOLS - 1);
            const std::uint64_t fs = filled_seq_.load(std::memory_order_relaxed);
            if(fs < target) {
                const std::uint64_t next = fs + 1;
                fillPool(static_cast<int>(next % N_POOLS));
                filled_seq_.store(next, std::memory_order_relaxed);
            }
            else {
                std::this_thread::sleep_for(std::chrono::microseconds(50));
            }
        }
    }

    fill_function fill_;                        ///< injected bulk-fill source (chosen once)
    std::vector<std::vector<word_type>> pools_; ///< N_POOLS rotating pools
    std::atomic<std::uint64_t> chunk_seq_{0};   ///< monotonic claim cursor (chunk index)
    std::atomic<std::uint64_t> filled_seq_{0};  ///< highest pool generation filled
    /**
     * This ring's one background refill producer, accounted in the process-wide thread
     * budget for the ring's lifetime (Fixed: the design needs exactly one producer).
     */
    GThreadBudget::GReservation producer_budget_{
        threadBudget().reserve("staging-ring", 1, ThreadElasticity::FIXED)
    };
    /**
     * The single refill thread (never waits on readers). The last member, so that it is stopped
     * and joined before the pools it fills are destroyed.
     */
    std::jthread producer_;
};

/******************************************************************************/

} /* namespace Gem::Common::Concurrency */
