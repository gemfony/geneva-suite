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

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/GLogger.hpp"
#include "common/GScopeExit.hpp"

using Gem::Common::GScopeExit;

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
TEST_CASE("GScopeExit: the callable runs when the scope is left normally", "[common][scope-exit]") {
    int runs = 0;
    {
        const GScopeExit guard([&runs] { ++runs; });
        CHECK(runs == 0);
    }
    CHECK(runs == 1);
}

/******************************************************************************/
TEST_CASE(
    "GScopeExit: the callable runs when an exception leaves the scope",
    "[common][scope-exit]"
) {
    int runs = 0;
    try {
        const GScopeExit guard([&runs] { ++runs; });
        throw std::runtime_error("leaves the scope");
    }
    catch(const std::runtime_error &) {
        CHECK(runs == 1);
    }
    CHECK(runs == 1);
}

/******************************************************************************/
TEST_CASE("GScopeExit: after release() the callable does not run", "[common][scope-exit]") {
    int runs = 0;
    {
        GScopeExit guard([&runs] { ++runs; });
        guard.release();
    }
    CHECK(runs == 0);
}

/******************************************************************************/
TEST_CASE("GScopeExit: a move hands the callable on; it runs once", "[common][scope-exit]") {
    static_assert(not std::is_copy_constructible_v<GScopeExit<void (*)()>>);
    static_assert(std::is_move_constructible_v<GScopeExit<void (*)()>>);
    int runs = 0;
    {
        GScopeExit first([&runs] { ++runs; });
        {
            const GScopeExit second(std::move(first));
            CHECK(runs == 0);
        }
        CHECK(runs == 1); // the new owner ran it
    }
    CHECK(runs == 1); // the moved-from one did not
}

/******************************************************************************/
TEST_CASE(
    "GScopeExit: an exception of the callable is logged and not thrown",
    "[common][scope-exit]"
) {
    auto capture = std::make_shared<CapturingTarget>();
    GEM_LOGGER.addLogTarget(capture);

    bool ran = false;
    CHECK_NOTHROW([&ran] {
        const GScopeExit guard([&ran] {
            ran = true;
            throw std::runtime_error("the clean-up failed");
        });
    }());
    CHECK(ran);

    bool logged = false;
    for(const auto &m : capture->messages) {
        if(m.find("the clean-up failed") != std::string::npos) {
            logged = true;
        }
    }
    CHECK(logged);

    GEM_LOGGER.resetLogTargets();
}
