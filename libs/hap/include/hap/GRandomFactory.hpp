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
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <type_traits>
#include <vector>

#include <sys/types.h> // pid_t

// Geneva headers go here
#include "common/GChecks.hpp"
#include "common/GSingletonT.hpp"
#include "common/GStopwatch.hpp"
#include "common/concurrency/GMPMCQueueT.hpp"
#include "common/concurrency/GThreadGroup.hpp"
#include "hap/GHapEnums.hpp"
#include "hap/GRandomDefines.hpp"
#include "hap/GXoshiro256pp.hpp"

/******************************************************************************/

namespace Gem::Hap {

// The scalar CPU engine: xoshiro256++ (GXoshiro256pp.hpp), 64-bit output from a 32-byte state (the
// Mersenne twister has about 2.5 KiB). Another engine put here must deliver 64 random bits per call.
using G_CPU_BASE_GENERATOR = GXoshiro256pp;

/**
 * @brief Name of the compiled-in public CPU engine (G_CPU_BASE_GENERATOR).
 *
 * For diagnostics / benchmark labelling; reflects exactly what consumers get.
 * A substituted engine (see G_CPU_BASE_GENERATOR above) is labelled "unknown"
 * rather than guessed at -- whoever substitutes an engine extends this label.
 *
 * @return A static string literal naming the engine ("xoshiro256++" or "unknown")
 */
inline const char *cpuEngineName() noexcept {
    if constexpr(std::is_same_v<G_CPU_BASE_GENERATOR, GXoshiro256pp>) {
        return "xoshiro256++";
    }
    else {
        return "unknown";
    }
}

class GRandomFactory;
template <RandomSource S>
class GRandomT;

namespace Detail {
class GFillBackend;
} /* namespace Detail */

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief A package of DEFAULT_ARRAY_SIZE raw random words and a read cursor, handed to a QUEUE proxy.
 *
 * The factory fills a package in one bulk call of its fill backend; the proxy reads it one word at a
 * time and returns it, and the factory refills only the words that were read. One proxy owns a
 * package at a time, so the package needs no synchronization. Only the factory, its friend, can
 * construct and refill one.
 */
class GRandomContainer {
    friend class GRandomFactory;

public:
    /***************************************************************************/
    // Deleted constructors and assignment operators

    GRandomContainer() = delete; ///< The default constructor -- intentionally deleted
    GRandomContainer(const GRandomContainer &) =
        delete; ///< The copy constructor -- intentionally deleted
    GRandomContainer(GRandomContainer &&) =
        delete; ///< The move constructor -- intentionally deleted
    GRandomContainer &operator=(const GRandomContainer &) = delete; ///< intentionally deleted
    GRandomContainer &operator=(GRandomContainer &&) = delete;      ///< Intentionally deleted

    /***************************************************************************/
    /** @brief The destructor */
    ~GRandomContainer() = default;

    /***************************************************************************/
    /**
	  * @brief Returns the size of the buffer.
	  *
	  * @return The fixed number of random numbers a full container holds (DEFAULT_ARRAY_SIZE)
	  */
    static std::size_t size() {
        return DEFAULT_ARRAY_SIZE;
    }

    /***************************************************************************/
    /**
	  * @brief Returns the current read position within the buffer.
	  *
	  * @return The index of the next random number to be handed out
	  */
    [[nodiscard]] std::size_t currentPosition() const {
        return current_pos_;
    }

    /***************************************************************************/
    /**
	  * @brief Allows to check whether the buffer has run empty.
	  *
	  * @return true if every random number in the container has been consumed, false otherwise
	  */
    [[nodiscard]] bool empty() const {
        return (current_pos_ >= DEFAULT_ARRAY_SIZE);
    }

    /***************************************************************************/
    /**
	  * @brief Returns the next random number from the package.
	  *
	  * Advances the internal read position. The caller ensures the container is
	  * not empty() beforehand; only a build without NDEBUG checks it (this runs once
	  * per random number, so the check is a GEM_DEBUG_CHECK).
	  *
	  * @return The next raw random value, then increments the read position
	  */
    G_CPU_BASE_GENERATOR::result_type next() {
        GEM_DEBUG_CHECK(not empty(), "next() on an exhausted container of ", DEFAULT_ARRAY_SIZE);

        return r_[current_pos_++];
    }

private:
    /** @brief Builds the package and fills all of it from the backend */
    explicit GRandomContainer(Detail::GFillBackend &backend);

    /** @brief Refills the words that were read and resets the cursor */
    void refresh(Detail::GFillBackend &backend);

    /***************************************************************************/

    std::size_t current_pos_ = 0; ///< The current position in the array
    std::array<G_CPU_BASE_GENERATOR::result_type, DEFAULT_ARRAY_SIZE>
        r_{}; ///< Holds the actual random numbers
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief The process-global factory of random-number packages behind the QUEUE source.
 *
 * A pool of producer threads fills GRandomContainer packages and pushes them onto a bounded "fresh"
 * buffer; QUEUE proxies pop full packages and push used ones onto a "return" buffer, from which the
 * producers take them for refilling. The producers thus run ahead of demand and refill while the
 * consumers do other work. A producer that fails logs its error and ends; the others carry on. The
 * factory also hands out seeds (getSeed()) to the other sources. One instance exists per process,
 * reached through randomFactory(). The engines (xoshiro256++, on the CPU or, where chosen, numbers from
 * cuRAND) favour throughput over cryptographic strength.
 *
 * @par After fork()
 * A forked process has no producer threads. If they were started before the fork, a request for a
 * package in the child throws GException; the words left in a package that a proxy held at the fork
 * can still be drawn there, but they are the ones the parent draws, too. So the child runs another
 * program with exec(), or uses numbers drawn before the fork. Seeds (getSeed()) are its own.
 */
class GRandomFactory {
    friend class GRandomT<RandomSource::QUEUE>; ///< Reports a wait: warnOfMissingPackage()

public:
    /**
     * @brief The default constructor. The single instance is created lazily by
     * randomFactory() through the GSingletonT lifetime manager.
     */
    GRandomFactory() = default;
    /** @brief The destructor */
    ~GRandomFactory();

    /***************************************************************************/
    // Prevent copying and moving

    GRandomFactory(GRandomFactory const &) = delete;
    GRandomFactory(GRandomFactory &&) = delete;
    GRandomFactory &operator=(GRandomFactory const &) = delete;
    GRandomFactory &operator=(GRandomFactory &&) = delete;

    /***************************************************************************/

    /**
     * @brief Finalization code for the GRandomFactory (stops producer threads and cleans up). Called by
     * one thread at a time; a later call does nothing
     */
    void finalize();

    /**
     * @brief Whether finalize() has run, i.e. the factory is permanently shut down.
     *
     * A finalized factory has closed (terminally) its producer/return buffers and joined its
     * producer threads. getNewRandomContainer() still hands out the packages left in the buffer;
     * once these are used up, it returns empty pointers for ever. A consumer that got one thus tells a
     * transient "buffer momentarily empty" (retry) apart from a terminal "no more random numbers will
     * ever come" (stop retrying), and fails instead of asking for ever once the factory is down (e.g.
     * during process teardown).
     *
     * @return true once finalize() has completed; false while the factory is live
     */
    [[nodiscard]] bool finalized() const {
        return finalized_.load();
    }

    /**
     * @brief Sets the number of producer threads for this factory.
     *
     * Once the producers run, the number is compared with those that live, so a request for the same
     * number replaces producers that have ended with an error.
     * Threads added while the producers run are started at once, and the call returns when each of them
     * has finished its start, as the first getNewRandomContainer() does: without a time limit, with a
     * warning while it waits. If only some of the added threads can be created, those run and are
     * counted; if none can, the call throws and nothing is changed.
     */
    //! [hap-factory-tuning#1]
    void setNRandomNumberThreads(const std::uint16_t &n_producer_threads);
    //! [hap-factory-tuning#1]

    /**
     * @brief Retrieves the current number of producer threads.
     *
     * Before the lazy thread start this is the count the first getNewRandomContainer() call
     * will launch; afterwards it is the number of producers that live: one that has ended,
     * with an error or by finalize(), is not counted.
     *
     * @return The number of threads simultaneously producing random number packages
     */
    [[nodiscard]] std::uint16_t nRandomNumberThreads() const noexcept {
        return threads_started_ ? static_cast<std::uint16_t>(n_living_producers_.load())
                                : n_producer_threads_.load();
    }

    /**
     * @brief Allows to retrieve the size of the random number array held by each container.
     */
    static std::size_t currentArraySize();

    /**
     * @brief Allows to retrieve the size of the bounded buffer of containers.
     */
    static std::size_t bufferSize();

    /**
     * @brief Delivers a new random number container with the current standard size to clients.
     *
     * The first call starts the producer threads and waits until each of them has finished its start
     * -- has built its engine and filled its first container, or has ended -- so that no producer is
     * still creating GPU resources when the program can end. That wait has no time limit; if it takes
     * longer than 10 s, a warning names what is waited for, and again every
     * 60 s. Other threads that draw meanwhile are served from the producers that
     * have finished their start. Only the call that starts the producers is held behind their
     * start: a program must not end -- return from main() or call std::exit() -- while another of
     * its threads is still in a call to hap. Every call, the first after its wait included, then
     * waits at most DEFAULT_FACTORY_GET_WAIT milliseconds for a filled container and returns a null
     * pointer if none came (counted in nGetTimeouts()); callers retry. A proxy that retries warns
     * as described above, once per interval for all waits of the process. If none came and no
     * producer thread is left -- each has ended with an error -- the call throws GException with
     * the reason and the last producer's error, so that no caller waits for ever. It also throws
     * in a process forked from the one that started the producers (see the class).
     *
     * If only k of the n producer threads can be created, the factory runs with those k: the
     * producer count (nRandomNumberThreads()) becomes k, a warning names both numbers, and the
     * start counts as done. If not one can be created, the call throws, and the factory stays as
     * if never started: a later call tries again.
     */
    std::unique_ptr<GRandomContainer> getNewRandomContainer();
    /**
     * @brief Retrieval of a new seed for external or internal random number generators.
     *
     * Thread-safe; hands out the next seed of a batch made from fresh non-deterministic entropy.
     */
    seed_type getSeed();

    /**
     * @brief Allows recycling of partially used packages.
     *
     * Returns a (possibly partially consumed) container to the factory so its
     * used entries can be refilled and the container reused. An empty pointer is
     * refused with GException.
     */
    void returnUsedPackage(std::unique_ptr<GRandomContainer> &&p);

    /**
     * @brief The number of random-number packages the producer threads have delivered to the fresh
     * buffer over the factory's lifetime.
     *
     * A supply-throughput signal: it climbs continuously while producers keep the buffer fed. Read
     * together with nGetTimeouts() to reason about whether production keeps up with demand.
     *
     * @return The lifetime count of packages delivered to the fresh buffer
     */
    //! [hap-factory-tuning#3]
    [[nodiscard]] std::uint64_t nPackagesProduced() const noexcept {
        return n_packages_produced_.load(std::memory_order_relaxed);
    }
    //! [hap-factory-tuning#3]

    /**
     * @brief The number of times getNewRandomContainer() returned empty because no package became
     * available within the internal timeout -- i.e. production could not keep up with demand.
     *
     * This is the aggregate starvation signal: every consumer-side retry (a proxy waiting for a new
     * package) corresponds to one such timeout here. A non-zero and rising value indicates the
     * producer pool is under-supplying its consumers (consider more producer threads).
     *
     * @return The lifetime count of empty (timed-out) getNewRandomContainer() results
     */
    //! [hap-factory-tuning#4]
    [[nodiscard]] std::uint64_t nGetTimeouts() const noexcept {
        return n_get_timeouts_.load(std::memory_order_relaxed);
    }
    //! [hap-factory-tuning#4]

private:
    /// The state of one start of producer threads (defined in the source file)
    struct GProducerStart;

    /**
     * @brief Starts producer threads.
     */
    std::shared_ptr<GProducerStart> startProducers(std::uint16_t n_new);

    /**
     * @brief Returns when each producer of a start has finished its start; warns while it waits.
     */
    void awaitStart(GProducerStart &start);

    /** @brief Whether this process was forked from the one that started the producer threads */
    [[nodiscard]] bool startedInOtherProcess() const;

    /** @brief Warns, once per interval for the process, that a proxy waits for a package */
    void warnOfMissingPackage(Gem::Common::GStopwatch const &waiting) const;

    /**
     * @brief The production of random number packages takes place here.
     *
     * Runs in a dedicated producer thread, continuously filling fresh containers
     * (and refilling recycled ones) until a stop is requested.
     */
    void producer(seed_type seed, std::shared_ptr<GProducerStart> start);

    std::atomic<std::uint64_t> n_packages_produced_{
        0
    }; ///< Lifetime count of packages delivered to the fresh buffer (supply-throughput signal)
    std::atomic<std::uint64_t> n_get_timeouts_{
        0
    }; ///< Lifetime count of empty getNewRandomContainer() results (aggregate starvation signal)

    std::atomic<bool> finalized_{false};
    /// Whether the producer threads have been launched (their start may still run)
    std::atomic<bool> threads_started_{false};
    std::atomic<std::uint16_t> n_producer_threads_{
        autoProducerThreadCount()
    }; ///< The number of producer threads the first request starts (hardware-derived by default)
    /// The process that started the producers; written once, before threads_started_ is set
    pid_t start_process_ = 0;
    /**
     * The producer threads that have not ended: counted up before a thread is created, down by the
     * producer when it ends. A draw that times out while it is 0 throws instead of waiting for ever.
     */
    std::atomic<std::uint32_t> n_living_producers_{0};

    Gem::Common::Concurrency::GThreadGroup
        producer_threads_; ///< A thread group that holds the raw-random-word producer threads

    /**
     * @brief A bounded buffer holding the random number packages. Its queue backend is
     * FACTORY_QUEUE_BACKEND (GHapEnums.hpp).
     */
    Gem::Common::Concurrency::GMPMCQueueT<
        std::unique_ptr<GRandomContainer>,
        DEFAULT_FACTORY_BUFFER_SIZE,
        FACTORY_QUEUE_BACKEND>
        p_fresh_bfr_;
    /** @brief A bounded buffer holding random number packages ready for recycling */
    Gem::Common::Concurrency::GMPMCQueueT<
        std::unique_ptr<GRandomContainer>,
        DEFAULT_FACTORY_BUFFER_SIZE,
        FACTORY_QUEUE_BACKEND>
        p_ret_bfr_;

    /**
     * Orders the start of producer threads: the first getNewRandomContainer() and
     * setNRandomNumberThreads(). Not held by the first draw while it waits for the start. Also guards
     * last_producer_error_ (a producer reports its start as finished before it takes the lock).
     */
    mutable std::mutex thread_creation_mutex_;
    /// The error with which the last failing producer ended (guarded by thread_creation_mutex_)
    std::string last_producer_error_;

    /**
     * Source of non-deterministic random numbers. getSeed() draws a fresh set of entropy words
     * from it for every seed batch -- a std::seed_seq built once and kept would regenerate the
     * same batch each time (see the comment in GRandomFactory::getSeed()).
     */
    std::random_device nondet_rng_;

    mutable std::mutex seeding_mutex_; ///< Regulates start-up of the seeding process
    std::vector<seed_type> seed_collection_ =
        std::vector<seed_type>(DEFAULT_SEED_VECTOR_SIZE); ///< Holds pre-calculated seeds
    /// The next seed of seed_collection_ to hand out; at the end, a new batch is made first
    std::vector<seed_type>::const_iterator seed_cit_ = seed_collection_.end();
    pid_t seed_process_ = 0; ///< The process that made the batch (guarded by seeding_mutex_)
};

/******************************************************************************/
/**
 * @brief Chooses or declines random-number generation on the GPU for this process.
 *
 * The default is @c false: every bulk source refills its containers on the CPU. In a build with the
 * CUDA random-number backend, calling this function with @c true lets the sources that start
 * afterwards refill on the GPU when a device is present; each pays for a CUDA context of its own. That
 * pays off in a process that draws many random numbers, on a GPU that is not busy with other work such
 * as the evaluations of the same run. Call it before the first random number is drawn: a source that
 * started on the CPU stays there. Called with @c false, it makes the sources that draw from the GPU
 * switch to the CPU at their next refill. In a build without the CUDA backend the setting has no
 * effect.
 *
 * @param use Whether this process draws its random numbers on the GPU (where a device is present)
 */
void setUseGpuRandomNumbers(bool use) noexcept;

/**
 * @brief Reports whether this process has chosen GPU random-number generation.
 *
 * @return The value last set through setUseGpuRandomNumbers(), @c false by default
 */
[[nodiscard]] bool usesGpuRandomNumbers() noexcept;

/**
 * @brief Reports how many bulk random-number sources currently draw from the GPU.
 *
 * A source counts from the moment it has chosen the GPU, before its CUDA resources exist, and stops
 * counting when it switches to the CPU, either because GPU use was forbidden or because a CUDA call
 * failed. Once setUseGpuRandomNumbers(false) has returned and this count has been seen at 0, no
 * source uses the GPU and none begins to. Always 0 in a build without the CUDA backend.
 *
 * @return The number of sources that currently use the GPU
 */
[[nodiscard]] std::size_t nGpuRandomSources() noexcept;

/*
 * The functions marked "(test hook)" below are fault-injection seams for tests: they are always
 * compiled, no production code calls them, and while no test switches them on they change nothing.
 */

/**
 * @brief Makes every GPU source behave as if its next CUDA call failed (test hook).
 *
 * @param fail Whether GPU calls should be treated as failed
 */
void simulateGpuRandomFailureForTests(bool fail);

/**
 * @brief The stages a bulk random-number source passes when it starts on the GPU (test hook).
 *
 * START_FINISHED is reached by every producer thread of the factory, on the GPU or the CPU, once its
 * source has filled its first container (or the producer has ended before).
 */
enum class GpuSourceStartStage {
    GPU_CHOSEN = 0,       ///< The source has found GPU use allowed and a device present
    CONTEXT_CREATION = 1, ///< The source is about to create its CUDA resources (the slow step)
    START_FINISHED = 2    ///< A producer has finished its start
};

/**
 * @brief Holds every bulk source that starts on the GPU at the given stage, or lets the held ones go
 * (test hook).
 *
 * START_FINISHED is reached by every producer thread, so held there, a producer on the CPU waits as
 * well -- after it has filled its first container and before it delivers it. Starting sources wait
 * at a held stage until it is released, or for at most 60 seconds; the first @p n_pass sources that
 * reach the stage after it was held pass without waiting. Call it from one thread only, and release
 * every stage it held before the process ends.
 */
void holdGpuRandomSourceStartsForTests(
    GpuSourceStartStage stage,
    bool hold,
    std::size_t n_pass = 0
);

/**
 * @brief Makes every bulk source that starts on the GPU throw when it reaches the given stage, as a
 * failing call there would, or stops doing so (test hook).
 *
 * The exception is a std::runtime_error; the producer whose source throws ends, as on any other
 * exception. START_FINISHED cannot be made to throw.
 */
void failGpuRandomSourceStartsForTests(GpuSourceStartStage stage, bool fail);

/**
 * @brief Reports how many bulk sources have reached the given stage of a GPU start since the process
 * began, including those held there (test hook).
 */
[[nodiscard]] std::size_t nGpuRandomSourceStartsForTests(GpuSourceStartStage stage);

/**
 * @brief Makes the creation of the factory's producer threads fail, as a lack of system resources
 * would, or stops doing so (test hook).
 *
 * While it is on, the first @p n_pass creations from the call on succeed and every later one throws a
 * std::system_error.
 *
 * @param fail Whether creations fail
 * @param n_pass How many creations succeed before the others fail
 */
void failProducerThreadCreationsForTests(bool fail, std::size_t n_pass = 0);

/**
 * @brief Sets how long a call waits, for the start of producer threads or for a package, before it
 * warns, and how long the process is then silent about such waits (test hook).
 *
 * The defaults are 10 s and 60 s. The interval that runs is ended, so that the next wait can warn.
 *
 * @param first The wait before a warning
 * @param repeat The time between two warnings of the process
 */
void setProducerStartWarningPeriodsForTests(
    std::chrono::milliseconds first,
    std::chrono::milliseconds repeat
);

/******************************************************************************/
/**
 * A single, global GRandomFactory exists as a singleton. Access it through
 * randomFactory(), which forwards to the GSingletonT<GRandomFactory> lifetime
 * manager. The factory is thread-safe and handed out by shared_ptr, so it is created
 * once on first access and shared for the life of the process: it is created before
 * main() and finalized after it by the library's lifecycle guard (GRandomFactory.cpp),
 * which joins the producer threads; there is deliberately no reset facility.
 *
 * @return A shared_ptr to the single, global GRandomFactory instance
 */
[[nodiscard]] inline std::shared_ptr<GRandomFactory> randomFactory() {
    return Gem::Common::GSingletonT<GRandomFactory>::instance();
}

} /* namespace Gem::Hap */
