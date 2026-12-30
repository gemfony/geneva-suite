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
 * The end of a random-number factory: the process-wide one finalized while a program still draws,
 * and one of a program's own destroyed while its producers wait on a full buffer. Also producers that
 * end and are replaced, and a process forked from the one that draws. A finalized or destroyed factory
 * stays so for the life of the process, so each case runs in a process of its own (CMakeLists.txt
 * registers one ctest entry per tag, with a time limit that turns a hang into a failure).
 */

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <thread>
#include <tuple>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "common/GExceptions.hpp"
#include "common/testing/GChildProcess.hpp"
#include "common/testing/GTestSupport.hpp"
#include "hap/GRandomFactory.hpp"
#include "hap/GRandomT.hpp"
#include "weft/testing/GAllocationHook.hpp"

using namespace Gem::Hap;
using Gem::Common::Testing::eventually;

namespace {
/**
 * Ends the producers without a GPU: each thread that allocates a package while this observer is set
 * finds no memory for its next one.
 */
class GPackageMemoryEnds final : public Gem::Weft::Testing::GAllocationObserver {
public:
    void allocated([[maybe_unused]] void *p, std::size_t size) noexcept override {
        if(sizeof(GRandomContainer) == size) {
            Gem::Weft::Testing::setAllocationControl(
                {.counting = true, .min_size = size, .max_size = size, .counted = 0, .failing = 1}
            );
        }
    }
    void released([[maybe_unused]] void *p) noexcept override { /* nothing */
    }
};
} // namespace

TEST_CASE(
    "A draw after the factory was finalized throws instead of waiting",
    "[draw-after-finalize]"
) {
    auto const factory = randomFactory();
    {
        GRandomT<RandomSource::QUEUE> proxy;
        std::ignore = proxy();
    }
    GRandomT<RandomSource::QUEUE> drawing;
    factory->finalize();
    CHECK(factory->finalized());

    // The packages left in the closed buffer are still handed out, one per new proxy; once they are
    // gone no container will ever come, and the next proxy must say so instead of trying for ever.
    std::string what;
    try {
        for(std::size_t i = 0; i <= GRandomFactory::bufferSize() + 1; ++i) {
            GRandomT<RandomSource::QUEUE> const proxy;
        }
    }
    catch(std::exception const &e) {
        what = e.what();
    }
    CHECK(what.contains("has been finalized"));

    // So must every further draw of a proxy that has used up its package: a proxy is handed on to
    // the next work item after a draw that threw
    auto const draw_to_the_end = [&drawing] {
        for(std::size_t i = 0; i <= DEFAULT_ARRAY_SIZE; ++i) {
            std::ignore = drawing();
        }
    };
    CHECK_THROWS_AS(draw_to_the_end(), Gem::Common::GException);
    CHECK_THROWS_AS(drawing(), Gem::Common::GException);
    CHECK_THROWS_AS(drawing(), Gem::Common::GException);
}

TEST_CASE(
    "A factory destroyed while its producers wait on a full buffer ends them",
    "[factory-destroyed-full-buffer]"
) {
    // A factory of the program's own: its producers fill the buffer and then wait to deliver more.
    // Its destructor must wake them and join them, not wait for a consumer that never comes.
    auto factory = std::make_unique<GRandomFactory>();
    factory->setNRandomNumberThreads(2);
    REQUIRE(eventually([&factory] { return factory->getNewRandomContainer() != nullptr; }));

    // The buffer is full once the count of delivered packages has reached its capacity and stops
    // growing
    const bool full = eventually([&factory] {
        const std::uint64_t before = factory->nPackagesProduced();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return before >= GRandomFactory::bufferSize() && factory->nPackagesProduced() == before;
    });
    REQUIRE(full);

    auto const start = std::chrono::steady_clock::now();
    factory.reset();
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
}

TEST_CASE(
    "An empty package handed back is refused and the producers live on",
    "[empty-package-refused]"
) {
    // The mistake is reported to the caller, in the caller's thread; it does not reach the producer,
    // which would end on it, so that the factory runs out of producers and draws fail.
    auto factory = std::make_unique<GRandomFactory>();
    factory->setNRandomNumberThreads(1);
    REQUIRE(eventually([&factory] { return factory->getNewRandomContainer() != nullptr; }));

    CHECK_THROWS_AS(
        factory->returnUsedPackage(std::unique_ptr<GRandomContainer>{}),
        Gem::Common::GException
    );

    // More packages than the buffer holds: the one producer has to make new ones
    for(std::size_t i = 0; i < GRandomFactory::bufferSize() + 2; ++i) {
        bool delivered = false;
        CHECK_NOTHROW(delivered = eventually([&factory] {
                          return factory->getNewRandomContainer() != nullptr;
                      }));
        REQUIRE(delivered);
    }
}

TEST_CASE("Move assignment goes on with the package of its source", "[moved-package]") {
    // Which words a package holds is not known, but how many: once the factory delivers no more, a
    // proxy ends exactly with the last word of its package
    using Proxy = GRandomT<RandomSource::QUEUE>;
    auto const left = [](Proxy &proxy) {
        std::size_t n = 0;
        try {
            for(; n <= DEFAULT_ARRAY_SIZE; ++n) {
                std::ignore = proxy();
            }
        }
        // NOLINTNEXTLINE(bugprone-empty-catch): no package any more, which is the end asked for
        catch(Gem::Common::GException const &) {
        }
        return n;
    };

    Proxy source;
    Proxy target;
    randomFactory()->finalize();
    while(randomFactory()->getNewRandomContainer()) { // the packages left in the buffer
    }
    for(int i = 0; i < 3; ++i) {
        std::ignore = source();
    }
    REQUIRE(left(target) == DEFAULT_ARRAY_SIZE);

    // The source cannot be given a new package here, which the assignment reports; the target has
    // the old one by then
    CHECK_THROWS_AS(target = std::move(source), Gem::Common::GException);
    CHECK(left(target) == DEFAULT_ARRAY_SIZE - 3);
}

TEST_CASE("Producers that have ended are replaced on request", "[producers-replaced]") {
    GPackageMemoryEnds memory_ends; // declared before the factory, whose producers it sees
    GRandomFactory factory;
    factory.setNRandomNumberThreads(2);
    REQUIRE(eventually([&factory] { return factory.getNewRandomContainer() != nullptr; }));
    CHECK(factory.nRandomNumberThreads() == 2);

    // No package is handed back, so the producers need new ones and end; the draw throws when none is
    // left and the buffer is empty
    Gem::Weft::Testing::setAllocationObserver(&memory_ends);
    CHECK_THROWS_AS(
        eventually([&factory] {
            std::ignore = factory.getNewRandomContainer();
            return false;
        }),
        Gem::Common::GException
    );
    Gem::Weft::Testing::setAllocationObserver(nullptr);
    CHECK(factory.nRandomNumberThreads() == 0);

    // The same number as before: both are missing and are started
    factory.setNRandomNumberThreads(2);
    CHECK(factory.nRandomNumberThreads() == 2);
    CHECK(eventually([&factory] { return factory.getNewRandomContainer() != nullptr; }));
}

TEST_CASE("A forked process that draws gets an error instead of waiting", "[fork-draw]") {
    using Gem::Common::Testing::CHILD_FAILED;
    using Gem::Common::Testing::CHILD_PASSED;
    GRandomT<RandomSource::QUEUE> proxy;
    std::ignore = proxy();

    const int status = Gem::Common::Testing::inChild(
        [&proxy] {
            // The package the proxy holds can be used up; the next one cannot come
            std::size_t n_drawn = 0;
            try {
                for(; n_drawn <= DEFAULT_ARRAY_SIZE; ++n_drawn) {
                    std::ignore = proxy();
                }
            }
            catch(Gem::Common::GException const &e) {
                const std::string what = e.what();
                return n_drawn == DEFAULT_ARRAY_SIZE - 1 && what.contains("forked") &&
                               what.contains("exec()")
                         ? CHILD_PASSED
                         : CHILD_FAILED;
            }
            return CHILD_FAILED;
        },
        std::chrono::seconds(20)
    );
    CHECK(Gem::Common::Testing::passed(status));

    // The parent goes on drawing
    for(std::size_t i = 0; i < 2 * DEFAULT_ARRAY_SIZE; ++i) {
        std::ignore = proxy();
    }
}

TEST_CASE("A forked process gets seeds of its own", "[fork-seeds]") {
    // Without a draw from the factory nothing but the batch of seeds is shared with the child
    std::ignore = randomFactory()->getSeed();
    std::array<int, 2> ends{};
    REQUIRE(::pipe(ends.data()) == 0);
    const int status = Gem::Common::Testing::inChild([&ends] {
        const seed_type seed = randomFactory()->getSeed();
        return ::write(ends[1], &seed, sizeof(seed)) == sizeof(seed)
                 ? Gem::Common::Testing::CHILD_PASSED
                 : Gem::Common::Testing::CHILD_FAILED;
    });
    REQUIRE(Gem::Common::Testing::passed(status));
    seed_type of_child{};
    REQUIRE(::read(ends[0], &of_child, sizeof(of_child)) == sizeof(of_child));
    ::close(ends[0]);
    ::close(ends[1]);
    CHECK(of_child != randomFactory()->getSeed());
}
