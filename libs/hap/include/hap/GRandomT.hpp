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
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>

// Geneva headers go here
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GStopwatch.hpp"
#include "hap/GHapEnums.hpp"
#include "hap/GQuarantineSource.hpp"
#include "hap/GRandomBase.hpp"
#include "hap/GRandomFactory.hpp"
#include "hap/GStagedSource.hpp"

namespace Gem::Hap {

/******************************************************************************/
/**
 * A proxy that hands out raw random words from the source S, as a uniform random bit generator for
 * the distributions of the standard library and of hap. Each source is a specialization below; a
 * source without one is an incomplete type.
 */
template <Gem::Hap::RandomSource S = Gem::Hap::RandomSource::QUEUE>
class GRandomT;

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief QUEUE proxy: hands out the words of packages that the global factory's producer threads fill.
 *
 * The proxy holds one GRandomContainer (DEFAULT_ARRAY_SIZE words) taken from the process-global
 * Gem::Hap::GRandomFactory and serves it one word at a time; an exhausted package goes back to the
 * factory for refilling, and the proxy takes a full one. A draw costs an array read, and one queue
 * operation per package. The proxy is used by one thread at a time; all synchronization lives in the
 * factory's buffers. A copy takes a package of its own; a moved-from proxy is given a new one.
 * In a forked process a proxy can be used until its package is empty, with the same words as in the
 * parent; then a draw throws (see GRandomFactory).
 */
template <>
class GRandomT<Gem::Hap::RandomSource::QUEUE> : public Gem::Hap::GRandomBase {
public:
    /***************************************************************************/
    /**
     * @brief Acquires the factory and a first package; may throw (see getNewRandomContainer()).
     */
    GRandomT()
      : grf_(randomFactory()) {
        this->getNewRandomContainer();
    }

    /***************************************************************************/
    /**
     * @brief Returns the held package to the factory for refilling.
     */
    ~GRandomT() override {
        if(p_) {
            grf_->returnUsedPackage(std::move(p_));
        }
    }

    /***************************************************************************/
    /**
     * @brief Builds a proxy with a package of its own: every proxy hands out its own words.
     *
     * @param cp The proxy to be "copied" (not read)
     */
    GRandomT([[maybe_unused]] GRandomT const &cp)
      : GRandomT() { /* nothing */
    }

    /***************************************************************************/
    /**
     * @brief Takes over the package of cp and gives cp a new one, so that it stays usable.
     *
     * @param cp The proxy whose package is taken over
     */
    // NOLINTNEXTLINE(bugprone-unsafe-to-allow-exceptions): may throw on purpose, re-supplying the source with a fresh container can fail
    GRandomT(GRandomT &&cp) noexcept(false)
      : p_(std::move(cp.p_))
      , grf_(randomFactory()) {
        cp.getNewRandomContainer();
    }

    /***************************************************************************/
    /**
     * @brief Does nothing: every proxy keeps its own words.
     *
     * @param cp The proxy to be "assigned" (not read)
     * @return A reference to this object
     */
    // NOLINTNEXTLINE(bugprone-unhandled-self-assignment) -- intentionally trivial: each instance owns independent state
    GRandomT &operator=([[maybe_unused]] GRandomT const &cp) {
        return *this;
    }

    /***************************************************************************/
    /**
     * @brief Takes over the package of cp and gives cp a new one; this proxy keeps its factory.
     *
     * @param cp The proxy whose package is taken over
     * @return A reference to this object
     */
    // NOLINTNEXTLINE(bugprone-unsafe-to-allow-exceptions): may throw on purpose, re-supplying the source with a fresh container can fail
    GRandomT &operator=(GRandomT &&cp) noexcept(false) {
        p_ = std::move(cp.p_);
        cp.getNewRandomContainer();
        return *this;
    }

    /***************************************************************************/
    /**
     * @brief Retrieves the id of the calling thread, for debugging.
     *
     * @return The std::thread::id of the calling thread
     */
    static std::thread::id threadId() {
        return std::this_thread::get_id();
    }

private:
    /***************************************************************************/
    /**
     * @brief Hands out the next word of the package; an exhausted package is exchanged first.
     *
     * @return The next raw random value
     */
    GRandomBase::result_type int_random() override {
        // No package: the last draw found no producer and threw. This one asks again
        if(not p_ or p_->empty()) {
            if(p_) {
                grf_->returnUsedPackage(std::move(p_));
            }
            getNewRandomContainer();
        }
        return p_->next();
    }

    /***************************************************************************/
    /**
     * @brief Takes a full package from the factory, retrying while none is ready.
     *
     * The factory waits at most DEFAULT_FACTORY_GET_WAIT for a package and returns an empty pointer
     * if none came; that is transient, so the call asks again (the factory throws itself when no
     * producer is left). A wait that lasts is reported with a warning. A finalized factory never
     * delivers again: then the call throws instead of spinning for ever.
     */
    void getNewRandomContainer() {
        p_ = grf_->getNewRandomContainer();
        for(const Gem::Common::GStopwatch waiting; not p_; p_ = grf_->getNewRandomContainer()) {
            if(grf_->finalized()) {
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "The random-number factory has been finalized (permanently shut down);"
                    << '\n'
                    << "no further random-number containers will be produced." << '\n'
                );
            }
            grf_->warnOfMissingPackage(waiting);
        }
    }

    /***************************************************************************/
    /** @brief The package of random words this proxy serves */
    std::unique_ptr<GRandomContainer> p_;
    /** @brief The global GRandomFactory, held for the life of the proxy */
    std::shared_ptr<Gem::Hap::GRandomFactory> grf_;
};

/******************************************************************************/
/**
 * @brief The default random-number proxy of hap.
 *
 * Its source is chosen at configure time by the CMake option HAP_RANDOM_SOURCE
 * (queue|local|staged|quarantine), which defines one of the macros below on the hap target's public
 * interface; without a macro it is QUEUE.
 */
#ifdef HAP_DEFAULT_SOURCE_LOCAL
using GRandom = GRandomT<Gem::Hap::RandomSource::LOCAL>;
#elifdef HAP_DEFAULT_SOURCE_STAGED
using GRandom = GRandomT<Gem::Hap::RandomSource::STAGED>;
#elifdef HAP_DEFAULT_SOURCE_QUARANTINE
using GRandom = GRandomT<Gem::Hap::RandomSource::QUARANTINE>;
#else
using GRandom = GRandomT<Gem::Hap::RandomSource::QUEUE>;
#endif

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief LOCAL proxy: a scalar xoshiro256++ engine of its own, seeded by the factory's getSeed().
 *
 * Nothing is shared between proxies: no queue, no pool, no background thread. A copy or a move
 * builds a proxy with a freshly seeded engine of its own.
 */
template <>
class GRandomT<Gem::Hap::RandomSource::LOCAL> : public Gem::Hap::GRandomBase {
public:
    /***************************************************************************/
    /**
     * @brief Seeds the engine from the factory's getSeed().
     */
    GRandomT()
      : rng_(randomFactory()->getSeed()) { /* nothing */
    }

    /***************************************************************************/
    /**
     * @brief Builds a proxy with an engine of its own.
     *
     * @param cp The proxy to be "copied" (not read)
     */
    GRandomT([[maybe_unused]] GRandomT const &cp)
      : GRandomT() { /* nothing */
    }

    /***************************************************************************/
    /** @brief The destructor */
    ~GRandomT() override = default;

    /***************************************************************************/
    /**
     * @brief Does nothing: every proxy keeps its own engine.
     *
     * @param cp The proxy to be "assigned" (not read)
     * @return A reference to this object
     */
    // NOLINTNEXTLINE(bugprone-unhandled-self-assignment) -- intentionally trivial: each instance owns independent state
    GRandomT &operator=([[maybe_unused]] GRandomT const &cp) noexcept {
        return *this;
    }

private:
    /***************************************************************************/
    /**
     * @brief Draws one word from the engine of this proxy.
     *
     * @return One raw random value
     */
    GRandomBase::result_type int_random() override {
        return rng_();
    }

    /***************************************************************************/
    /** @brief The engine of this proxy */
    G_CPU_BASE_GENERATOR rng_;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief STAGED proxy: two private chunks copied from the shared, bulk-filled staging ring.
 *
 * The proxy serves words from one chunk (STAGED_CHUNK_WORDS words) while the other waits full; when
 * the active one is spent, the two change roles and the spent one is refilled by a copy out of the
 * ring (Detail::stagedClaim()). After the copy nothing is shared, so a proxy may lie idle for any
 * time. A copy or a move builds a proxy that claims chunks of its own.
 */
template <>
class GRandomT<Gem::Hap::RandomSource::STAGED> : public Gem::Hap::GRandomBase {
public:
    /***************************************************************************/
    /**
     * @brief Fills both chunks from the staging ring.
     */
    GRandomT() {
        Gem::Hap::Detail::stagedClaim(buf_[0].data());
        Gem::Hap::Detail::stagedClaim(buf_[1].data());
    }

    /***************************************************************************/
    /**
     * @brief Builds a proxy that claims chunks of its own.
     *
     * @param cp The proxy to be "copied" (not read)
     */
    GRandomT([[maybe_unused]] GRandomT const &cp)
      : GRandomT() { /* nothing */
    }

    /***************************************************************************/
    /** @brief The destructor */
    ~GRandomT() override = default;

    /***************************************************************************/
    /**
     * @brief Does nothing: every proxy keeps its own chunks.
     *
     * @param cp The proxy to be "assigned" (not read)
     * @return A reference to this object
     */
    // NOLINTNEXTLINE(bugprone-unhandled-self-assignment) -- intentionally trivial: each instance owns independent state
    GRandomT &operator=([[maybe_unused]] GRandomT const &cp) noexcept {
        return *this;
    }

private:
    /***************************************************************************/
    /**
     * @brief Hands out the next word; a spent chunk changes roles with the full one and is refilled.
     *
     * @return The next raw random value
     */
    GRandomBase::result_type int_random() override {
        if(pos_ >= Gem::Hap::STAGED_CHUNK_WORDS) {
            active_ ^= 1;
            pos_ = 0;
            Gem::Hap::Detail::stagedClaim(buf_[active_ ^ 1].data());
        }
        return buf_[active_][pos_++];
    }

    /***************************************************************************/
    /** @brief The two private chunks */
    std::array<std::array<std::uint64_t, Gem::Hap::STAGED_CHUNK_WORDS>, 2> buf_{};
    /** @brief Index (0/1) of the chunk being served */
    std::size_t active_ = 0;
    /** @brief Read position within the active chunk */
    std::size_t pos_ = 0;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief QUARANTINE proxy: reads chunks in place from the shared, bulk-filled staging ring.
 *
 * The proxy claims a span of QUARANTINE_CHUNK_WORDS words in the ring
 * (Detail::quarantineClaimSpan()) and serves its words where they lie, without a copy; a spent span
 * is replaced by the next claim. A read may meet the ring's producer refilling that span: aligned
 * 64-bit reads then yield the old or the new word, never a torn one. A copy or a move builds a proxy
 * that claims spans of its own.
 */
template <>
class GRandomT<Gem::Hap::RandomSource::QUARANTINE> : public Gem::Hap::GRandomBase {
public:
    /***************************************************************************/
    /**
     * @brief Claims a first span in the staging ring.
     */
    GRandomT()
      : span_(Gem::Hap::Detail::quarantineClaimSpan()) { /* nothing */
    }

    /***************************************************************************/
    /**
     * @brief Builds a proxy that claims spans of its own.
     *
     * @param cp The proxy to be "copied" (not read)
     */
    GRandomT([[maybe_unused]] GRandomT const &cp)
      : GRandomT() { /* nothing */
    }

    /***************************************************************************/
    /** @brief The destructor */
    ~GRandomT() override = default;

    /***************************************************************************/
    /**
     * @brief Does nothing: every proxy keeps its own span.
     *
     * @param cp The proxy to be "assigned" (not read)
     * @return A reference to this object
     */
    // NOLINTNEXTLINE(bugprone-unhandled-self-assignment) -- intentionally trivial: each instance owns independent state
    GRandomT &operator=([[maybe_unused]] GRandomT const &cp) noexcept {
        return *this;
    }

private:
    /***************************************************************************/
    /**
     * @brief Hands out the next word of the span; a spent span is replaced by the next claim.
     *
     * @return The next raw random value
     */
    GRandomBase::result_type int_random() override {
        if(pos_ >= Gem::Hap::QUARANTINE_CHUNK_WORDS) {
            span_ = Gem::Hap::Detail::quarantineClaimSpan();
            pos_ = 0;
        }
        return span_[pos_++];
    }

    /***************************************************************************/
    /** @brief The claimed span inside the staging ring (read in place) */
    const std::uint64_t *span_;
    /** @brief Read position within the span */
    std::size_t pos_ = 0;
};

/******************************************************************************/

} /* namespace Gem::Hap */
