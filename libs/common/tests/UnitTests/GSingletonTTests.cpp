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

/**
 * @file
 * @brief The tests of GSingletonT: one instance per type, created once under a race, reset(), a
 * factory of its own, and the never-destroy policy that keeps the logger and the global options
 * alive until the end of the program.
 */

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <latch>
#include <memory>
#include <set>
#include <thread>
#include <type_traits>
#include <vector>

#include <string>

#include "common/GGlobalOptionsT.hpp" // real never-destroy singleton (GGlobalOptionsT<T>)
#include "common/GLogger.hpp"         // real never-destroy singleton (GLogger)
#include "common/GSingletonT.hpp"

using namespace Gem::Common;

// ---------------------------------------------------------------------------
// Helper payload types. Each TEST_CASE uses a fresh type so the static
// per-template singleton state is isolated — tests cannot pollute each other.

namespace {

struct PayloadDefault {
    int marker = 42;
};

struct PayloadInstance {};

struct PayloadReset {};

struct PayloadConcurrent {
    static std::atomic<int> ctor_count;
    PayloadConcurrent() {
        ++ctor_count;
    }
};
std::atomic<int> PayloadConcurrent::ctor_count{0};

// A type without a default constructor — only reachable via a specialised
// singletonFactory<>. Tests the documented customisation point.
struct PayloadFactorySpecialised {
    explicit PayloadFactorySpecialised(int v)
      : value(v) {
    }
    int value;
};

// Two payloads differing only in their lifetime policy, used to check the
// never-destroy (leaky) semantics: PayloadLeaky opts in below, PayloadLeakyOff
// keeps the default (destroyed-at-exit) behaviour as a baseline for comparison.
struct PayloadLeaky {};
struct PayloadLeakyOff {};

// Detection concept for "GSingletonT<T>::reset() is callable". T is a template
// parameter here, so the constraint check on reset() happens in a dependent
// context and yields false for never-destroy types (rather than the hard error
// a non-dependent requires-expression on a concrete type would produce).
template <typename T>
concept ResettableSingleton = requires { GSingletonT<T>::reset(); };

} // namespace

// Custom factory for the no-default-ctor type. Must be declared in the same
// namespace as the primary template so ADL/standard-lookup can find it.
namespace Gem::Common {
template <>
// NOLINTNEXTLINE(readability-identifier-naming): specializes the library's customisation point, whose name is fixed
std::shared_ptr<PayloadFactorySpecialised> singletonFactory<PayloadFactorySpecialised>() {
    return std::make_shared<PayloadFactorySpecialised>(7);
}

// Opt PayloadLeaky into never-destroy semantics (PayloadLeakyOff stays at the
// default false_type). The specialisation must live in the trait's namespace.
template <>
struct SingletonNeverDestroy<PayloadLeaky> : std::true_type {};
} // namespace Gem::Common

// ---------------------------------------------------------------------------
// Static interface contract

TEST_CASE("GSingletonT: is non-instantiable and exposes STYPE", "[common][singleton]") {
    static_assert(not std::is_default_constructible_v<GSingletonT<PayloadDefault>>);
    static_assert(not std::is_copy_constructible_v<GSingletonT<PayloadDefault>>);
    static_assert(not std::is_move_constructible_v<GSingletonT<PayloadDefault>>);
    static_assert(std::is_same_v<GSingletonT<PayloadDefault>::STYPE, PayloadDefault>);
}

// ---------------------------------------------------------------------------
// instance(): default-construct on first call, reuse afterwards

TEST_CASE(
    "GSingletonT::instance() returns a non-null pointer to a default-constructed instance",
    "[common][singleton]"
) {
    auto sp = GSingletonT<PayloadInstance>::instance();
    REQUIRE(sp);

    auto sp2 = GSingletonT<PayloadInstance>::instance();
    REQUIRE(sp2);
    CHECK(sp.get() == sp2.get()); // same object across calls
    CHECK(sp == sp2);
}

// ---------------------------------------------------------------------------
// reset(): release the stored instance; instance() afterwards builds a fresh one

TEST_CASE(
    "GSingletonT::reset() drops the stored pointer; instance() afterwards builds a fresh one",
    "[common][singleton]"
) {
    auto first = GSingletonT<PayloadReset>::instance();
    REQUIRE(first);

    GSingletonT<PayloadReset>::reset();

    // External users still keep the old object alive — singleton storage is
    // released, but `first` keeps its referent valid.
    CHECK(first);

    auto fresh = GSingletonT<PayloadReset>::instance();
    REQUIRE(fresh);
    CHECK(fresh.get() != first.get()); // brand-new object after the reset
}

// ---------------------------------------------------------------------------
// Customisation point: singletonFactory<T> specialisation

TEST_CASE("GSingletonT: honours singletonFactory<T> specialisation", "[common][singleton]") {
    auto sp = GSingletonT<PayloadFactorySpecialised>::instance();
    REQUIRE(sp);
    CHECK(sp->value == 7); // produced by the user-supplied factory above
}

// ---------------------------------------------------------------------------
// Concurrency: a horde of threads racing on the first instance() call must
// see exactly one constructor invocation, and all returned pointers must
// alias the same object.

TEST_CASE(
    "GSingletonT::instance() constructs exactly once under concurrent first access",
    "[common][singleton][concurrency]"
) {
    // Reset any residual state from previous runs of this TU — the singleton
    // storage is per-type and survives between TEST_CASEs.
    GSingletonT<PayloadConcurrent>::reset();
    PayloadConcurrent::ctor_count.store(0);

    // Workers must not invoke Catch CHECK/REQUIRE — Catch's output-redirect
    // assertion is not thread-safe across simultaneous test threads. Collect
    // pointers from each worker and validate on the main thread.
    constexpr int K_THREADS = 16;
    std::vector<std::shared_ptr<PayloadConcurrent>> results(K_THREADS);
    std::vector<std::thread> ts;
    ts.reserve(K_THREADS);

    // A start gate increases the chance that several threads hit the DCLP
    // window simultaneously, exercising the lock path rather than the cheap
    // post-init load path.
    std::latch go{1};
    for(int i = 0; i < K_THREADS; ++i) {
        ts.emplace_back([i, &results, &go] {
            go.wait();
            results[i] = GSingletonT<PayloadConcurrent>::instance();
        });
    }
    go.count_down();
    for(auto &t : ts) {
        t.join();
    }

    CHECK(PayloadConcurrent::ctor_count.load() == 1);

    REQUIRE(results[0]);
    for(int i = 1; i < K_THREADS; ++i) {
        REQUIRE(results[i]);
        CHECK(results[i].get() == results[0].get());
    }
}

// ---------------------------------------------------------------------------
// Never-destroy lifetime policy: opt-in trait, disabled reset(), and storage that is never
// destroyed.

TEST_CASE("GSingletonT: SingletonNeverDestroy trait wiring is correct", "[common][singleton]") {
    // Opt-in payload vs. default baseline.
    static_assert(SingletonNeverDestroy<PayloadLeaky>::value);
    static_assert(not SingletonNeverDestroy<PayloadLeakyOff>::value);

    // The real singletons we enrolled.
    static_assert(SingletonNeverDestroy<GLogger>::value);
    static_assert(SingletonNeverDestroy<GGlobalOptionsT<std::string>>::value);
    static_assert(SingletonNeverDestroy<GGlobalOptionsT<int>>::value); // partial spec covers any T

    SUCCEED("compile-time trait checks passed");
}

TEST_CASE("GSingletonT::reset() is disabled for never-destroy singletons", "[common][singleton]") {
    // reset() carries a requires-clause, so for a never-destroy type it is not a
    // viable candidate: calling it is ill-formed (a compile error). The
    // ResettableSingleton concept detects this. Resettable types stay callable.
    static_assert(ResettableSingleton<PayloadLeakyOff>);
    static_assert(not ResettableSingleton<PayloadLeaky>);

    // The real never-destroy singletons must likewise reject reset().
    static_assert(not ResettableSingleton<GLogger>);
    static_assert(not ResettableSingleton<GGlobalOptionsT<std::string>>);

    SUCCEED("compile-time reset() availability checks passed");
}

TEST_CASE(
    "GSingletonT: never-destroy instance is a stable singleton held by its storage",
    "[common][singleton]"
) {
    // Singleton identity still holds.
    auto on = GSingletonT<PayloadLeaky>::instance();
    REQUIRE(on);
    CHECK(GSingletonT<PayloadLeaky>::instance().get() == on.get());

    // The never-destroy variant is held like a default singleton built the same way -- by its
    // storage plus our single local -- only its storage is never destroyed (not observable here).
    auto off = GSingletonT<PayloadLeakyOff>::instance();
    REQUIRE(off);
    CHECK(on.use_count() == off.use_count());

    // Dropping all external references keeps it: a later instance() returns the very same object.
    auto *raw = on.get();
    on.reset();
    auto again = GSingletonT<PayloadLeaky>::instance();
    REQUIRE(again);
    CHECK(again.get() == raw); // never rebuilt -> same object
    CHECK(again.use_count() == off.use_count());
}
