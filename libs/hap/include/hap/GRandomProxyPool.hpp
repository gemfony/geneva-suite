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

// Standard headers go here
#include <memory>
#include <utility>

// Geneva headers go here
#include "common/concurrency/GMPMCQueueT.hpp"
#include "hap/GRandomBase.hpp"
#include "hap/GRandomT.hpp"

namespace Gem::Hap {

/******************************************************************************/
/**
 * @brief A process-wide pool of ordinary random-number proxies (GRandom), leased for one unit of work at a time.
 *
 * It is no further source of random numbers: a leased proxy draws from the source every GRandom of the build draws
 * from, by default the packages of the central factory (GRandomT). The pool only decides who holds a proxy.
 *
 * A data object owns no random engine and no RNG state; whenever an
 * @e external operation needs randomness on it (in a user such as Geneva: the adaption of an
 * individual) it leases a proxy from this pool for the
 * duration of the operation and returns it automatically (RAII). Consequently the number of live
 * proxies is bounded by the @b peak concurrency (O(worker threads)), not by the number of objects.
 * Under the @c QUEUE source a proxy
 * holds an 80&nbsp;KB package, so this is also the difference between a handful of packages and one
 * per object.
 *
 * @c acquire() hands out a free proxy, or constructs a fresh one if none is free -- so it never waits
 * for another thread to return one. A fresh @c QUEUE proxy takes a package from the factory and may
 * wait for that, as any draw. The returned @c Lease returns the proxy to the pool on destruction. A returned proxy keeps
 * its (partially consumed) state, so a burst of adaptions amortizes package usage across the O(threads)
 * proxies rather than pulling a new package per candidate.
 *
 * Thread-safety: the free list is a shared MPMC queue, so @c acquire()/release are safe to call from
 * many worker threads at once. Each leased proxy is used by
 * exactly one thread for the lifetime of its lease, which is what a @c GRandomT proxy requires.
 *
 * Lifetime: the process-global instance (@c randomProxyPool()) is a function-local static, first
 * constructed when a run first needs randomness -- i.e. after the shared random factory is already
 * online -- and therefore destroyed @e before the factory's process-lifetime guard at shutdown, so a
 * proxy returning its package during pool teardown always finds the factory alive.
 */
class GRandomProxyPool {
public:
    /**
     * @brief An RAII handle to a leased proxy; returns it to the pool on destruction.
     */
    class GLease {
    public:
        GLease(GRandomProxyPool &pool, std::unique_ptr<GRandom> proxy) noexcept
          : pool_(pool)
          , proxy_(std::move(proxy)) { /* nothing */
        }

        GLease(GLease &&) noexcept = default;

        GLease(const GLease &) = delete;
        GLease &operator=(const GLease &) = delete;
        GLease &operator=(GLease &&) = delete;

        ~GLease() {
            if(proxy_) { // a lease moved from holds no proxy
                pool_.release(std::move(proxy_));
            }
        }

        /** @brief Access the leased proxy through the uniform GRandomBase seam. */
        [[nodiscard]] GRandomBase &operator*() const noexcept {
            return *proxy_;
        }
        [[nodiscard]] GRandomBase *operator->() const noexcept {
            return proxy_.get();
        }

    private:
        GRandomProxyPool &pool_;         ///< the owning pool
        std::unique_ptr<GRandom> proxy_; ///< the leased proxy
    };

    GRandomProxyPool() = default;
    GRandomProxyPool(const GRandomProxyPool &) = delete;
    GRandomProxyPool &operator=(const GRandomProxyPool &) = delete;
    GRandomProxyPool(GRandomProxyPool &&) = delete;
    GRandomProxyPool &operator=(GRandomProxyPool &&) = delete;
    ~GRandomProxyPool() = default;

    /**
     * @brief Leases a proxy: a recycled one if free, otherwise a freshly constructed one. Does not
     * wait for a proxy to be returned.
     * @return A Lease that returns the proxy to the pool when it goes out of scope
     */
    [[nodiscard]] GLease acquire() {
        if(auto recycled = free_.try_pop()) {
            return {*this, std::move(*recycled)};
        }
        return {*this, std::make_unique<GRandom>()};
    }

private:
    /** @brief Returns a proxy to the free list for reuse (called by ~Lease). */
    void release(std::unique_ptr<GRandom> proxy) {
        static_cast<void>(free_.push(std::move(proxy))); // unbounded queue: push never fails
    }

    /// The free list of recyclable proxies (unbounded -> release never drops a proxy).
    Gem::Common::Concurrency::GMPMCQueueT<std::unique_ptr<GRandom>, 0> free_;
};

/******************************************************************************/
/**
 * @brief The process-global pool of random-number proxies (see GRandomProxyPool).
 * @return A reference to the single process-wide pool
 */
inline GRandomProxyPool &randomProxyPool() {
    static GRandomProxyPool pool;
    return pool;
}

/******************************************************************************/

} /* namespace Gem::Hap */
