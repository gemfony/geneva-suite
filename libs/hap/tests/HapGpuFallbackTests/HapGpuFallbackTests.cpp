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

/*
 * Tests of the GPU switch and the CPU fall-back of Hap's bulk random-number sources, and of the
 * start of the factory's producer threads: the wait for it, its warnings, and producers that cannot
 * be created or that end.
 *
 * The switch is process-wide and a GPU source, once left, is not re-entered, so each test case runs in
 * its own process: CMakeLists.txt registers one ctest entry per tag. GPU use is off by default, so the
 * cases that need a GPU source allow it first; they are skipped (SKIP, exit code 4) in builds without
 * the CUDA backend or without a device.
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "common/GLogger.hpp"
#include "common/concurrency/GCompletionLatch.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GTestSupport.hpp"
#include "hap/GCUDARng.hpp"
#include "hap/GRandomFactory.hpp"
#include "hap/GRandomT.hpp"

using namespace Gem::Hap;
using Gem::Common::Testing::eventually;

namespace {

/**
 * Pulls containers from the factory and hands them back, so that the producers keep refilling,
 * until the predicate holds or the time limit is reached.
 *
 * @param done The condition to wait for
 * @return Whether the condition held before the time limit
 */
template <typename pred_type>
bool drawUntil(pred_type done, std::chrono::seconds limit = std::chrono::seconds(30)) {
    auto const deadline = std::chrono::steady_clock::now() + limit;
    while(not done()) {
        if(std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        if(auto p = randomFactory()->getNewRandomContainer()) {
            randomFactory()->returnUsedPackage(std::move(p));
        }
    }
    return true;
}

/**
 * Checks that the factory still delivers random words: a fresh container holds varying values.
 */
void requireRandomWords() {
    std::unique_ptr<GRandomContainer> p;
    REQUIRE(drawUntil([&p]() {
        return static_cast<bool>(p = randomFactory()->getNewRandomContainer());
    }));
    std::set<std::uint64_t> values;
    while(not p->empty()) {
        values.insert(p->next());
    }
    REQUIRE(values.size() > GRandomContainer::size() / 2);
}

/**
 * Waits until at least one source draws from the GPU; skips the test case if none does.
 */
void requireGpuSource() {
    if(not drawUntil([] { return nGpuRandomSources() > 0; }, std::chrono::seconds(10))) {
        SKIP("No random-number source uses the GPU (no CUDA backend in this build, or no device)");
    }
}

/**
 * Holds every source that starts on the GPU at one stage, and lets them go when it leaves scope -- also
 * when a REQUIRE ends the test case, so that no producer waits on the hold while the process ends.
 */
class GStartHold {
public:
    /**
     * @brief Holds starting GPU sources at the given stage, after the first n_pass.
     * @param stage The stage @param n_pass How many sources pass before the others wait
     */
    explicit GStartHold(GpuSourceStartStage stage, std::size_t n_pass = 0)
      : stage_(stage) {
        holdGpuRandomSourceStartsForTests(stage_, true, n_pass);
    }

    /** @brief Lets the held sources go on. */
    void release() {
        holdGpuRandomSourceStartsForTests(stage_, false);
    }

    /** @brief Lets the held sources go on. */
    ~GStartHold() {
        release();
    }

    GStartHold(GStartHold const &) = delete;
    GStartHold &operator=(GStartHold const &) = delete;

private:
    GpuSourceStartStage stage_;
};

/**
 * Starts a single producer thread and waits until its source reaches the given stage of a GPU start;
 * skips the test case if it does not (no CUDA backend in this build, or no device). The first draw,
 * which starts the producer and returns only when its start has finished, runs on a thread of its
 * own, so that the test case can act while the source is held.
 */
class GHeldStart {
public:
    /**
     * @brief Starts the producer and waits for its source at the held stage.
     *
     * @param hold The hold the source will wait at
     * @param stage The stage to wait for
     */
    GHeldStart(GStartHold &hold, GpuSourceStartStage stage)
      : hold_(hold) {
        randomFactory()->setNRandomNumberThreads(1);
        first_draw_ = std::thread([] { std::ignore = randomFactory()->getNewRandomContainer(); });
        if(not Gem::Common::Testing::eventually([stage] {
               return nGpuRandomSourceStartsForTests(stage) != 0;
           })) {
            first_draw_.join(); // the destructor does not run when the constructor skips
            SKIP("No random-number source starts on the GPU (no CUDA backend or no device)");
        }
    }

    /** @brief Lets the held source go and waits for the first draw. */
    ~GHeldStart() {
        hold_.release();
        first_draw_.join();
    }

    GHeldStart(GHeldStart const &) = delete;
    GHeldStart &operator=(GHeldStart const &) = delete;

private:
    GStartHold &hold_;
    std::thread first_draw_;
};

/**
 * Lets the sources held at a stage go once the test case has made its check -- or, when the call under
 * test waits for the held sources, once that has become plain: the sources that were not held have
 * finished their start and the check has not come within 200 ms.
 */
class GReleaseAfterCheck {
public:
    /**
     * @brief Starts the helper thread.
     *
     * @param hold The hold to release
     * @param n_free How many producers finish their start without being held
     */
    GReleaseAfterCheck(GStartHold &hold, std::size_t n_free)
      : thread_([this, &hold, n_free] {
          while(not checked_.wait_for(std::chrono::milliseconds(200))) {
              if((nGpuRandomSourceStartsForTests(GpuSourceStartStage::START_FINISHED) >= n_free) &&
                 (not checked_.wait_for(std::chrono::milliseconds(200)))) {
                  break;
              }
          }
          hold.release();
      }) { /* nothing */
    }

    /** @brief Tells the helper thread that the check has been made. */
    void checked() {
        if(checked_.remaining() > 0) {
            std::ignore = checked_.count_down();
        }
    }

    /** @brief Releases the hold at once; the helper thread is joined when thread_ is destroyed. */
    // checked() counts the latch down only while it is armed, so the check in count_down() cannot fail
    // NOLINTNEXTLINE(bugprone-exception-escape)
    ~GReleaseAfterCheck() {
        checked();
    }

    GReleaseAfterCheck(GReleaseAfterCheck const &) = delete;
    GReleaseAfterCheck &operator=(GReleaseAfterCheck const &) = delete;

private:
    Gem::Common::Concurrency::GCompletionLatch checked_{1};
    std::jthread thread_; ///< declared last, so joined first: it uses checked_
};

/**
 * Takes one container from the factory, trying until one arrives.
 */
void takeOneContainer() {
    REQUIRE(drawUntil([]() {
        return static_cast<bool>(randomFactory()->getNewRandomContainer());
    }));
}

/**
 * Skips the test case if no source has chosen the GPU (no CUDA backend in this build, or no device).
 */
void requireGpuChoice() {
    if(nGpuRandomSourceStartsForTests(GpuSourceStartStage::GPU_CHOSEN) == 0) {
        SKIP("No random-number source starts on the GPU (no CUDA backend or no device)");
    }
}

} // namespace

TEST_CASE("A process that does not choose the GPU draws on the CPU", "[cpu-by-default]") {
    CHECK_FALSE(usesGpuRandomNumbers());

    randomFactory()->setNRandomNumberThreads(2);
    for(std::size_t i = 0; i < 4 * GRandomFactory::bufferSize(); i++) {
        if(auto p = randomFactory()->getNewRandomContainer()) {
            randomFactory()->returnUsedPackage(std::move(p));
        }
    }
    requireRandomWords();
    // No source has even chosen the GPU, so none has created a CUDA context
    CHECK(nGpuRandomSourceStartsForTests(GpuSourceStartStage::GPU_CHOSEN) == 0);
    CHECK(nGpuRandomSources() == 0);
}

TEST_CASE("GPU switched off before the first draw: no source uses the GPU", "[gpu-off-at-start]") {
    setUseGpuRandomNumbers(false);
    REQUIRE_FALSE(usesGpuRandomNumbers());

    for(std::size_t i = 0; i < 4 * GRandomFactory::bufferSize(); i++) {
        if(auto p = randomFactory()->getNewRandomContainer()) {
            randomFactory()->returnUsedPackage(std::move(p));
        }
        REQUIRE(nGpuRandomSources() == 0);
    }
    requireRandomWords();
}

TEST_CASE("GPU switched off while sources use it: they move to the CPU", "[gpu-off-later]") {
    setUseGpuRandomNumbers(true);
    requireGpuSource();

    setUseGpuRandomNumbers(false);
    REQUIRE(drawUntil([]() { return nGpuRandomSources() == 0; }));
    requireRandomWords();
}

TEST_CASE("A failing GPU source moves to the CPU and keeps delivering", "[gpu-failure]") {
    setUseGpuRandomNumbers(true);
    // One producer, so that the source seen on the GPU is the only one: with more, a producer thread
    // that starts only after the simulated failure has ended may legitimately take the GPU.
    randomFactory()->setNRandomNumberThreads(1);
    requireGpuSource();

    simulateGpuRandomFailureForTests(true);
    REQUIRE(drawUntil([]() { return nGpuRandomSources() == 0; }));
    simulateGpuRandomFailureForTests(false);

    // Failed sources stay on the CPU, even though GPU use is still allowed
    REQUIRE(usesGpuRandomNumbers());
    requireRandomWords();
    REQUIRE(nGpuRandomSources() == 0);
}

TEST_CASE("A failing CUDA call leaves its buffer to the caller", "[gpu-failure-leaves-buffer]") {
#ifdef HAP_USE_CUDA
    if(not GCudaRNG::deviceAvailable()) {
        SKIP("No CUDA device");
    }
    GCudaRNG rng(0x9e3779b97f4a7c15ULL);
    REQUIRE_FALSE(rng.failed());

    constexpr std::uint64_t SENTINEL = 0x5a5a5a5a5a5a5a5aULL;
    std::vector<std::uint64_t> buffer(64, SENTINEL);
    simulateGpuRandomFailureForTests(true);
    bool filled = true;
    CHECK_NOTHROW(filled = rng.generate(buffer.data(), buffer.size()));
    simulateGpuRandomFailureForTests(false);

    // The failure is reported, and the buffer is not filled from an engine of GCudaRNG's own: the
    // caller (GFillBackend) fills it from its CPU engine
    CHECK_FALSE(filled);
    CHECK(rng.failed());
    CHECK(std::ranges::all_of(buffer, [](std::uint64_t w) { return w == SENTINEL; }));
#else
    SKIP("No CUDA backend in this build");
#endif
}

TEST_CASE(
    "GPU switched off while a source creates its GPU resources: the source is counted",
    "[gpu-off-while-creating]"
) {
    setUseGpuRandomNumbers(true);
    GStartHold hold(GpuSourceStartStage::CONTEXT_CREATION);
    GHeldStart const start(hold, GpuSourceStartStage::CONTEXT_CREATION);

    setUseGpuRandomNumbers(false);
    // The source is about to use the GPU, so a caller waiting for the count to reach 0 must wait for it
    REQUIRE(nGpuRandomSources() == 1);

    hold.release();
    REQUIRE(drawUntil([]() { return nGpuRandomSources() == 0; }));
    requireRandomWords();
}

TEST_CASE(
    "GPU fails while a source creates its GPU resources: the source is counted",
    "[gpu-failure-while-creating]"
) {
    setUseGpuRandomNumbers(true);
    GStartHold hold(GpuSourceStartStage::CONTEXT_CREATION);
    GHeldStart const start(hold, GpuSourceStartStage::CONTEXT_CREATION);

    simulateGpuRandomFailureForTests(true);
    REQUIRE(nGpuRandomSources() == 1);

    hold.release();
    REQUIRE(drawUntil([]() { return nGpuRandomSources() == 0; }));
    simulateGpuRandomFailureForTests(false);
    requireRandomWords();
    REQUIRE(nGpuRandomSources() == 0);
}

TEST_CASE(
    "GPU switched off after a source chose it: the source starts on the CPU",
    "[gpu-off-after-choice]"
) {
    setUseGpuRandomNumbers(true);
    GStartHold hold(GpuSourceStartStage::GPU_CHOSEN);
    GHeldStart const start(hold, GpuSourceStartStage::GPU_CHOSEN);

    setUseGpuRandomNumbers(false);
    REQUIRE(nGpuRandomSources() == 0);

    hold.release();
    requireRandomWords(); // the only producer has left its start: its words reached the factory
    // Switched off before it counted itself, the source never began to use the GPU
    REQUIRE(nGpuRandomSourceStartsForTests(GpuSourceStartStage::CONTEXT_CREATION) == 0);
    REQUIRE(nGpuRandomSources() == 0);
}

TEST_CASE(
    "The first draw returns when every producer has finished its start",
    "[start-awaited-first-draw]"
) {
    setUseGpuRandomNumbers(true);
    randomFactory()->setNRandomNumberThreads(2);
    GStartHold hold(GpuSourceStartStage::CONTEXT_CREATION, 1); // the second source waits
    GReleaseAfterCheck release(hold, 1);

    takeOneContainer();
    const std::size_t n_finished =
        nGpuRandomSourceStartsForTests(GpuSourceStartStage::START_FINISHED);
    release.checked();
    requireGpuChoice();
    REQUIRE(n_finished == 2);
}

TEST_CASE(
    "Adding producers returns when they have finished their start",
    "[start-awaited-more-producers]"
) {
    setUseGpuRandomNumbers(true);
    randomFactory()->setNRandomNumberThreads(1);
    takeOneContainer();
    requireGpuChoice();
    REQUIRE(nGpuRandomSourceStartsForTests(GpuSourceStartStage::START_FINISHED) == 1);

    GStartHold hold(GpuSourceStartStage::CONTEXT_CREATION);
    GReleaseAfterCheck release(hold, 1);
    randomFactory()->setNRandomNumberThreads(2);
    const std::size_t n_finished =
        nGpuRandomSourceStartsForTests(GpuSourceStartStage::START_FINISHED);
    release.checked();
    REQUIRE(n_finished == 2);
}

TEST_CASE("The program ends cleanly right after its first draw", "[exit-after-first-draw]") {
    setUseGpuRandomNumbers(true);
    // ctest gives this case 10 seconds. A producer still inside the creation of the process's first
    // CUDA resources when the program ends makes the exit hang or abort. The single source is held just
    // before that creation and let go once the first draw has returned -- with or without a number.
    randomFactory()->setNRandomNumberThreads(1);
    GStartHold hold(GpuSourceStartStage::CONTEXT_CREATION);
    GReleaseAfterCheck const release(hold, 0);
    std::ignore = randomFactory()->getNewRandomContainer();
    // Without a source on the GPU nothing was held and the case would pass without testing anything
    requireGpuChoice();
    // Leaving the case lets the source go; the process ends right after
}

TEST_CASE(
    "A start that takes long is reported while the call waits for it",
    "[start-wait-warning]"
) {
    setUseGpuRandomNumbers(true);
    setProducerStartWarningPeriodsForTests(
        std::chrono::milliseconds(300),
        std::chrono::milliseconds(300)
    );
    auto capture = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(capture);

    GStartHold hold(GpuSourceStartStage::CONTEXT_CREATION);
    {
        GHeldStart const start(hold, GpuSourceStartStage::CONTEXT_CREATION);
        // The call waits for the held source: it says so, names the stage and repeats it
        const bool warned_twice = eventually(
            [&capture] { return capture->messagesWith({"has not finished"}).size() >= 2; },
            std::chrono::seconds(5)
        );
        for(auto const &m : capture->messages()) {
            UNSCOPED_INFO(m);
        }
        CHECK(warned_twice);
        CHECK(capture->messagesWith({"building its random-number engine"}).size() >= 2);
    }
    GEM_LOGGER.resetLogTargets();
}

TEST_CASE(
    "The first draw waits for a held start without a time limit and then returns a container",
    "[start-wait-first-draw]"
) {
    setUseGpuRandomNumbers(true);
    GStartHold hold(GpuSourceStartStage::CONTEXT_CREATION);
    std::atomic<bool> returned{false};
    std::atomic<bool> got_container{false};
    randomFactory()->setNRandomNumberThreads(1);
    std::thread first_draw([&returned, &got_container] {
        got_container.store(static_cast<bool>(randomFactory()->getNewRandomContainer()));
        returned.store(true);
    });
    const bool held = eventually(
        [] { return nGpuRandomSourceStartsForTests(GpuSourceStartStage::CONTEXT_CREATION) > 0; },
        std::chrono::seconds(10)
    );
    if(not held) {
        first_draw.join();
        SKIP("No random-number source starts on the GPU (no CUDA backend or no device)");
    }

    // Five times the time limit of a draw: the first draw still waits, it does not return empty
    std::this_thread::sleep_for(5 * std::chrono::milliseconds(DEFAULT_FACTORY_GET_WAIT));
    CHECK_FALSE(returned.load());

    hold.release();
    first_draw.join();
    CHECK(got_container.load());
}

TEST_CASE(
    "A draw from another thread is served while the first draw waits for a start",
    "[start-wait-others-served]"
) {
    setUseGpuRandomNumbers(true);
    randomFactory()->setNRandomNumberThreads(2);
    GStartHold hold(GpuSourceStartStage::CONTEXT_CREATION, 1); // the second source waits
    std::atomic<bool> first_returned{false};
    std::thread first_draw([&first_returned] {
        std::ignore = randomFactory()->getNewRandomContainer();
        first_returned.store(true);
    });
    // The source that was let through has finished its start, the other one is held
    const bool one_finished = eventually(
        [] { return nGpuRandomSourceStartsForTests(GpuSourceStartStage::START_FINISHED) >= 1; },
        std::chrono::seconds(10)
    );
    if(not one_finished ||
       nGpuRandomSourceStartsForTests(GpuSourceStartStage::CONTEXT_CREATION) < 2) {
        hold.release();
        first_draw.join();
        SKIP("No random-number source starts on the GPU (no CUDA backend or no device)");
    }

    std::atomic<bool> second_returned{false};
    std::atomic<bool> second_got_container{false};
    std::thread second_draw([&second_returned, &second_got_container] {
        // The producer that has started fills the buffer: within a few tries a container comes
        for(int i = 0; i < 5 && not second_got_container.load(); ++i) {
            second_got_container.store(static_cast<bool>(randomFactory()->getNewRandomContainer()));
        }
        second_returned.store(true);
    });
    const bool served =
        eventually([&second_returned] { return second_returned.load(); }, std::chrono::seconds(3));
    const bool first_waited = not first_returned.load();
    hold.release();
    second_draw.join();
    first_draw.join();
    CHECK(served);
    CHECK(second_got_container.load());
    CHECK(first_waited);
}

TEST_CASE(
    "A source whose start throws after it has counted itself takes the count back",
    "[gpu-start-throws]"
) {
    setUseGpuRandomNumbers(true);
    randomFactory()->setNRandomNumberThreads(1);
    failGpuRandomSourceStartsForTests(GpuSourceStartStage::CONTEXT_CREATION, true);
    // The only producer ends while it starts; the first draw returns when it has, with nothing, or
    // throws because no producer is left ([no-producer-left]). Either is right here: the count is what
    // this case checks
    try {
        std::ignore = randomFactory()->getNewRandomContainer();
    }
    catch(std::exception const &e) {
        UNSCOPED_INFO("The draw threw: " << e.what());
    }
    failGpuRandomSourceStartsForTests(GpuSourceStartStage::CONTEXT_CREATION, false);
    requireGpuChoice();
    REQUIRE(nGpuRandomSourceStartsForTests(GpuSourceStartStage::CONTEXT_CREATION) == 1);
    CHECK(nGpuRandomSources() == 0);
}

TEST_CASE("A draw throws when no producer thread is left", "[no-producer-left]") {
    setUseGpuRandomNumbers(true);
    // When every producer has ended with an error, the draw throws, naming the reason and the last
    // producer's error, instead of a proxy waiting for ever for a container, silently.
    // The test's time limit (CMake) turns a hang into a failure.
    randomFactory()->setNRandomNumberThreads(1);
    failGpuRandomSourceStartsForTests(GpuSourceStartStage::CONTEXT_CREATION, true);
    std::string what;
    try {
        GRandomT<RandomSource::QUEUE> proxy; // the only producer ends while it starts
        std::ignore = proxy();
    }
    catch(std::exception const &e) {
        what = e.what();
    }
    failGpuRandomSourceStartsForTests(GpuSourceStartStage::CONTEXT_CREATION, false);
    requireGpuChoice();
    CHECK(what.contains("No producer thread of the random-number factory is left"));
    CHECK(what.contains("(test hook)"));
}

namespace {
/**
 * @brief The number of producers that have finished their start since the process began.
 * @return The number of finished starts
 */
std::size_t nFinishedStarts() {
    return nGpuRandomSourceStartsForTests(GpuSourceStartStage::START_FINISHED);
}
} // namespace

TEST_CASE(
    "Only some producer threads can be created: the factory runs with those",
    "[producer-creation-fails]"
) {
    randomFactory()->setNRandomNumberThreads(4);

    // The third creation fails: two producers run, they are counted, the start is done
    failProducerThreadCreationsForTests(true, 2);
    CHECK_NOTHROW(std::ignore = randomFactory()->getNewRandomContainer());
    failProducerThreadCreationsForTests(false);
    CHECK(randomFactory()->nRandomNumberThreads() == 2);
    CHECK(nFinishedStarts() == 2);

    // A second draw starts nothing
    CHECK_NOTHROW(std::ignore = randomFactory()->getNewRandomContainer());
    CHECK(randomFactory()->nRandomNumberThreads() == 2);
    CHECK(nFinishedStarts() == 2);

    // Adding two producers of which only one can be created: three run
    failProducerThreadCreationsForTests(true, 1);
    CHECK_NOTHROW(randomFactory()->setNRandomNumberThreads(4));
    failProducerThreadCreationsForTests(false);
    CHECK(randomFactory()->nRandomNumberThreads() == 3);
    CHECK(nFinishedStarts() == 3);
    requireRandomWords();
}

TEST_CASE(
    "A start that has not finished is reported and a draw meanwhile times out",
    "[start-wait-warning-cpu]"
) {
    // Every producer passes START_FINISHED, on the CPU as well: held there, the only producer has
    // filled its first container but not delivered it. The call that started it warns while it waits,
    // and a draw from another thread finds the buffer empty: it returns nothing after its time limit
    // and counts the timeout.
    setProducerStartWarningPeriodsForTests(
        std::chrono::milliseconds(50),
        std::chrono::milliseconds(50)
    );
    auto capture = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(capture);
    randomFactory()->setNRandomNumberThreads(1);

    std::jthread first_draw; // declared before the hold: the hold is let go before the join
    GStartHold hold(GpuSourceStartStage::START_FINISHED);
    first_draw = std::jthread([] { std::ignore = randomFactory()->getNewRandomContainer(); });
    REQUIRE(eventually([] { return nFinishedStarts() > 0; }, std::chrono::seconds(10)));

    const std::uint64_t timeouts_before = randomFactory()->nGetTimeouts();
    CHECK_FALSE(randomFactory()->getNewRandomContainer());
    CHECK(randomFactory()->nGetTimeouts() == timeouts_before + 1);

    const bool warned_twice = eventually(
        [&capture] { return capture->messagesWith({"has not finished"}).size() >= 2; },
        std::chrono::seconds(5)
    );
    for(auto const &m : capture->messages()) {
        UNSCOPED_INFO(m);
    }
    CHECK(warned_twice);

    hold.release();
    first_draw.join();
    GEM_LOGGER.resetLogTargets();
    requireRandomWords();
}

TEST_CASE(
    "Proxies that wait for a package say so once per interval for the whole process",
    "[proxy-wait-warning]"
) {
    // The only producer is held before it delivers its first package: the call that started it waits
    // for its start, and two proxies wait for a package.
    setProducerStartWarningPeriodsForTests(std::chrono::milliseconds(0), std::chrono::minutes(1));
    auto capture = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(capture);
    randomFactory()->setNRandomNumberThreads(1);

    std::vector<std::jthread> waiting; // declared before the hold: it is let go before the join
    GStartHold hold(GpuSourceStartStage::START_FINISHED);
    waiting.emplace_back([] { std::ignore = randomFactory()->getNewRandomContainer(); });
    REQUIRE(eventually([] { return nFinishedStarts() > 0; }, std::chrono::seconds(10)));
    for(int i = 0; i < 2; ++i) {
        waiting.emplace_back([] { GRandomT<RandomSource::QUEUE> const proxy; });
    }

    // Three threads wait and ask again many times within the minute: one warning
    const std::uint64_t timeouts_before = randomFactory()->nGetTimeouts();
    REQUIRE(eventually([timeouts_before] {
        return randomFactory()->nGetTimeouts() >= timeouts_before + 8;
    }));
    CHECK(capture->messagesWith({"producer thread(s)", " s"}).size() == 1);

    // Without an interval the proxies say it at every try, for as long as they wait
    setProducerStartWarningPeriodsForTests(
        std::chrono::milliseconds(0),
        std::chrono::milliseconds(0)
    );
    const bool proxies_warned = eventually([&capture] {
        return capture->messagesWith({"A draw waits for random numbers", "1 producer thread(s)"})
                   .size() >= 3;
    });
    for(auto const &m : capture->messages()) {
        UNSCOPED_INFO(m);
    }
    CHECK(proxies_warned);

    // Nothing was ended by the warnings: once the producer goes on, every draw is served
    hold.release();
    waiting.clear();
    GEM_LOGGER.resetLogTargets();
    requireRandomWords();
}

TEST_CASE(
    "Some producer threads cannot be created and the others end: the draw throws",
    "[producer-creation-fails-none-left]"
) {
    setUseGpuRandomNumbers(true);
    // Of three producers one is created and ends while it starts; the two that cannot be created
    // must not stay counted as living, or the draw would wait for them for ever instead of throwing.
    // The test's time limit (CMake) turns that hang into a failure.
    randomFactory()->setNRandomNumberThreads(3);
    failProducerThreadCreationsForTests(true, 1);
    failGpuRandomSourceStartsForTests(GpuSourceStartStage::CONTEXT_CREATION, true);
    std::string what;
    try {
        GRandomT<RandomSource::QUEUE> proxy;
        std::ignore = proxy();
    }
    catch(std::exception const &e) {
        what = e.what();
    }
    failGpuRandomSourceStartsForTests(GpuSourceStartStage::CONTEXT_CREATION, false);
    failProducerThreadCreationsForTests(false);
    requireGpuChoice();
    CHECK(randomFactory()->nRandomNumberThreads() == 0); // the one that ran has ended
    CHECK(what.contains("No producer thread of the random-number factory is left"));
}

TEST_CASE(
    "No producer thread can be created: the draw throws and a later draw tries again",
    "[producer-creation-fails-all]"
) {
    randomFactory()->setNRandomNumberThreads(2);

    failProducerThreadCreationsForTests(true, 0);
    CHECK_THROWS(std::ignore = randomFactory()->getNewRandomContainer());
    CHECK(nFinishedStarts() == 0);

    // The factory is as if never started: the next draw starts both producers
    failProducerThreadCreationsForTests(false);
    CHECK_NOTHROW(std::ignore = randomFactory()->getNewRandomContainer());
    CHECK(randomFactory()->nRandomNumberThreads() == 2);
    CHECK(nFinishedStarts() == 2);
    requireRandomWords();
}
