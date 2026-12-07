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
 * @brief The tests of GScopeExitT, which runs a callable when a scope is left: normally, by an
 * exception, not after release(), once after a move, and without throwing from a destructor.
 */

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"

using Gem::Common::GScopeExitT;

namespace {

/** @brief A log target that keeps every message routed to it */
struct CapturingTarget : Gem::Common::GBaseLogTarget {
    void log(const std::string &msg) const override {
        messages.push_back(msg);
    }
    void logWithSource(const std::string &msg, const std::string & /* extension */) const override {
        messages.push_back(msg);
    }
    mutable std::vector<std::string> messages;
};

} // anonymous namespace

/******************************************************************************/
TEST_CASE(
    "GScopeExitT: the callable runs when the scope is left normally",
    "[common][scope-exit]"
) {
    int runs = 0;
    {
        const GScopeExitT guard([&runs] { ++runs; });
        CHECK(runs == 0);
    }
    CHECK(runs == 1);
}

/******************************************************************************/
TEST_CASE(
    "GScopeExitT: the callable runs when an exception leaves the scope",
    "[common][scope-exit]"
) {
    int runs = 0;
    try {
        const GScopeExitT guard([&runs] { ++runs; });
        throw std::runtime_error("leaves the scope");
    }
    catch(const std::runtime_error &) {
        CHECK(runs == 1);
    }
    CHECK(runs == 1);
}

/******************************************************************************/
TEST_CASE("GScopeExitT: after release() the callable does not run", "[common][scope-exit]") {
    int runs = 0;
    {
        GScopeExitT guard([&runs] { ++runs; });
        guard.release();
    }
    CHECK(runs == 0);
}

/******************************************************************************/
TEST_CASE("GScopeExitT: a move hands the callable on; it runs once", "[common][scope-exit]") {
    static_assert(not std::is_copy_constructible_v<GScopeExitT<void (*)()>>);
    static_assert(std::is_move_constructible_v<GScopeExitT<void (*)()>>);
    int runs = 0;
    {
        GScopeExitT first([&runs] { ++runs; });
        {
            const GScopeExitT second(std::move(first));
            CHECK(runs == 0);
        }
        CHECK(runs == 1); // the new owner ran it
    }
    CHECK(runs == 1); // the moved-from one did not
}

/******************************************************************************/
TEST_CASE(
    "GScopeExitT: an exception of the callable is logged and not thrown",
    "[common][scope-exit]"
) {
    auto const capture = std::make_shared<CapturingTarget>();
    GEM_LOGGER.addLogTarget(capture);

    bool ran = false;
    CHECK_NOTHROW([&ran] {
        const GScopeExitT guard([&ran] {
            ran = true;
            throw std::runtime_error("the clean-up failed");
        });
    }());
    CHECK(ran);

    bool logged = false;
    for(const auto &m : capture->messages) {
        if(m.contains("the clean-up failed")) {
            logged = true;
        }
    }
    CHECK(logged);

    GEM_LOGGER.resetLogTargets();
}
