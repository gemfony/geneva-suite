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
 * @brief The tests of compare() and GToken, the equality checks behind every compare_(), and so the
 * oracle of every copy, load and round-trip test of the collection. The cases pin each kind of
 * value (numbers with and without a limit, strings, enums, durations, time points, containers,
 * smart pointers, classes with the common interface) under the three expectations, and the messages
 * of a violation. A false "equal" here hides data loss in every other test; a red means such a
 * check is wrong.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <array>
#include <chrono>
#include <deque>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/GCommonInterfaceT.hpp"
#include "common/GContainerT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GMemberReflectionT.hpp"
#include "common/GReflectiveInterfaceT.hpp"

using namespace Gem::Common;

// ---------------------------------------------------------------------------
// GToken: counter / success / message accounting

TEST_CASE("GToken: starts empty and reports zero counters", "[common][expectations][GToken]") {
    GToken const t("MyClass", Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE);
    CHECK(t.callerName() == "MyClass");
    CHECK(t.expectation() == Expectation::EQUALITY);
    CHECK(t.limit() == CE_DEF_SIMILARITY_DIFFERENCE);
    CHECK(GToken("MyClass", Expectation::FP_SIMILARITY, 1e-2).limit() == 1e-2);
    CHECK_FALSE(t.expectationStr().empty());
    CHECK(t.testCounter() == 0);
    CHECK(t.successCounter() == 0);
    CHECK(t.expectationMet()); // zero/zero == met
    CHECK(static_cast<bool>(t));
}

TEST_CASE(
    "GToken: incrTestCounter without matching success ⇒ expectationMet false",
    "[common][expectations][GToken]"
) {
    GToken t("X", Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE);
    t.incrTestCounter();
    CHECK(t.testCounter() == 1);
    CHECK(t.successCounter() == 0);
    CHECK_FALSE(t.expectationMet());
}

TEST_CASE("GToken: equal increments produce a satisfied token", "[common][expectations][GToken]") {
    GToken t("X", Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE);
    t.incrTestCounter();
    t.incrSuccessCounter();
    CHECK(t.expectationMet());
}

TEST_CASE("GToken: registerErrorMessage accumulates strings", "[common][expectations][GToken]") {
    GToken t("X", Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE);
    t.registerErrorMessage("alpha");
    t.registerErrorMessage(GExpectationViolation("beta"));
    auto const msgs = t.getErrorMessages();
    CHECK(msgs.contains("alpha"));
    CHECK(msgs.contains("beta"));
}

TEST_CASE(
    "GToken: toString and operator<< both produce non-empty output mentioning the caller",
    "[common][expectations][GToken]"
) {
    // toString() returns a short "Expectation was met" status while operator<<
    // emits the full counter dump; both must mention the caller name.
    GToken t("MyClass", Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE);
    t.incrTestCounter();
    t.incrSuccessCounter();

    std::ostringstream oss;
    oss << t;
    CHECK_FALSE(oss.str().empty());
    CHECK(oss.str().contains("MyClass"));

    CHECK_FALSE(t.toString().empty());
    CHECK(t.toString().contains("MyClass"));
}

TEST_CASE(
    "GToken: evaluate() throws when expectation is not met",
    "[common][expectations][GToken]"
) {
    GToken t("X", Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE);
    t.incrTestCounter(); // unmet test
    CHECK_THROWS_AS(t.evaluate(), GExpectationViolation);
}

TEST_CASE(
    "GToken: evaluate() does not throw when expectation is met",
    "[common][expectations][GToken]"
) {
    GToken const t("X", Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE);
    CHECK_NOTHROW(t.evaluate());
}

// ---------------------------------------------------------------------------
// compare(): non-FP basic type

TEST_CASE("compare<int>: equal values + EQUALITY do not throw", "[common][expectations][compare]") {
    CHECK_NOTHROW(compare(5, 5, "a", "b", Expectation::EQUALITY));
}

TEST_CASE(
    "compare<int>: unequal values + EQUALITY throw GExpectationViolation",
    "[common][expectations][compare]"
) {
    CHECK_THROWS_AS(compare(5, 6, "a", "b", Expectation::EQUALITY), GExpectationViolation);
}

TEST_CASE(
    "compare<int>: unequal values + INEQUALITY do not throw",
    "[common][expectations][compare]"
) {
    CHECK_NOTHROW(compare(5, 6, "a", "b", Expectation::INEQUALITY));
}

TEST_CASE("compare<int>: equal values + INEQUALITY throw", "[common][expectations][compare]") {
    CHECK_THROWS_AS(compare(5, 5, "a", "b", Expectation::INEQUALITY), GExpectationViolation);
}

// ---------------------------------------------------------------------------
// compare(): floating point — limit honoured

TEST_CASE(
    "compare<double>: within limit + FP_SIMILARITY does not throw",
    "[common][expectations][compare]"
) {
    CHECK_NOTHROW(compare(1.0, 1.0 + 1e-7, "a", "b", Expectation::FP_SIMILARITY, 1e-5));
}

TEST_CASE(
    "compare<double>: outside limit + FP_SIMILARITY throws",
    "[common][expectations][compare]"
) {
    CHECK_THROWS_AS(
        compare(1.0, 1.5, "a", "b", Expectation::FP_SIMILARITY, 1e-5),
        GExpectationViolation
    );
}

// ---------------------------------------------------------------------------
// compare(): std::chrono::duration and time_point

TEST_CASE("compare<duration>: equal durations + EQUALITY pass", "[common][expectations][compare]") {
    using D = std::chrono::seconds;
    CHECK_NOTHROW(compare(D{5}, D{5}, "a", "b", Expectation::EQUALITY));
    CHECK_THROWS_AS(compare(D{5}, D{6}, "a", "b", Expectation::EQUALITY), GExpectationViolation);
}

// ---------------------------------------------------------------------------
// identity / GEM_IDENTITY macro

TEST_CASE(
    "identity / getIdentity: stores references and names",
    "[common][expectations][identity]"
) {
    int a = 1;
    int b = 2;
    auto id = getIdentity(a, b, "a", "b");
    CHECK(&id.x == &a);
    CHECK(&id.y == &b);
    CHECK(id.x_name == "a");
    CHECK(id.y_name == "b");
}

TEST_CASE("identity: stream-out names the items", "[common][expectations][identity]") {
    int const a = 1;
    int const b = 2;
    auto const id = getIdentity(a, b, "first_item", "second_item");
    std::ostringstream oss;
    oss << id;
    CHECK(oss.str().contains("first_item"));
    CHECK(oss.str().contains("second_item"));
}

// ---------------------------------------------------------------------------
// compareIdentity: hands off to compare() and bookkeeps the token

TEST_CASE(
    "compareIdentity<int>: matching values increment success counter",
    "[common][expectations][compareIdentity]"
) {
    GToken tok("X", Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE);
    int const a = 7;
    int const b = 7;
    compareIdentity(getIdentity(a, b, "a", "b"), tok);
    CHECK(tok.testCounter() == 1);
    CHECK(tok.successCounter() == 1);
    CHECK(tok.expectationMet());
}

TEST_CASE(
    "compareIdentity<int>: mismatched values are recorded as failures instead of thrown",
    "[common][expectations][compareIdentity]"
) {
    // compareIdentity catches GExpectationViolation and records into the token —
    // the call must NOT propagate.
    GToken tok("X", Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE);
    int const a = 7;
    int const b = 8;
    CHECK_NOTHROW(compareIdentity(getIdentity(a, b, "a", "b"), tok));
    CHECK(tok.testCounter() == 1);
    CHECK(tok.successCounter() == 0);
    CHECK_FALSE(tok.expectationMet());
    CHECK_FALSE(tok.getErrorMessages().empty());
}

// ---------------------------------------------------------------------------
// compare(): vector<fp> — element-wise comparison with tolerance.

TEST_CASE(
    "compare<vector<double>>: equal vectors + EQUALITY pass",
    "[common][expectations][compare]"
) {
    std::vector<double> const a{1.0, 2.0, 3.0};
    std::vector<double> const b{1.0, 2.0, 3.0};
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::EQUALITY));
}

TEST_CASE(
    "compare<vector<double>>: vectors of different sizes + EQUALITY violate",
    "[common][expectations][compare]"
) {
    std::vector<double> const a{1.0, 2.0};
    std::vector<double> const b{1.0, 2.0, 3.0};
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::EQUALITY), GExpectationViolation);
}

TEST_CASE(
    "compare<vector<double>>: per-element similarity within limit",
    "[common][expectations][compare]"
) {
    std::vector<double> const a{1.0, 2.0};
    std::vector<double> const b{1.0 + 1e-7, 2.0 + 1e-7};
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::FP_SIMILARITY, 1e-5));
}

TEST_CASE(
    "compare<vector<double>>: per-element similarity outside limit fails",
    "[common][expectations][compare]"
) {
    std::vector<double> const a{1.0, 2.0};
    std::vector<double> const b{1.0, 2.5}; // diff > limit
    CHECK_THROWS_AS(
        compare(a, b, "a", "b", Expectation::FP_SIMILARITY, 1e-5),
        GExpectationViolation
    );
}

TEST_CASE(
    "compare<vector<double>>: INEQUALITY satisfied when contents differ",
    "[common][expectations][compare]"
) {
    std::vector<double> const a{1.0, 2.0};
    std::vector<double> const b{1.0, 9.0};
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::INEQUALITY));
}

TEST_CASE(
    "compare<vector<double>>: INEQUALITY violated when contents match",
    "[common][expectations][compare]"
) {
    std::vector<double> const a{1.0, 2.0};
    std::vector<double> const b{1.0, 2.0};
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::INEQUALITY), GExpectationViolation);
}

// ---------------------------------------------------------------------------
// compare(): a container of containers, compared row by row.

TEST_CASE(
    "compare<vector<vector<double>>>: rows are compared with the similarity limit",
    "[common][expectations][compare]"
) {
    std::vector<std::vector<double>> const a{{1.0, 2.0}, {3.0}};
    std::vector<std::vector<double>> const near{{1.0 + 1e-7, 2.0}, {3.0}};
    std::vector<std::vector<double>> const far{{1.0, 2.0}, {3.5}};
    std::vector<std::vector<double>> const short_rows{{1.0, 2.0}};
    CHECK_NOTHROW(compare(a, near, "a", "near", Expectation::FP_SIMILARITY, 1e-5));
    CHECK_THROWS_AS(
        compare(a, far, "a", "far", Expectation::FP_SIMILARITY, 1e-5),
        GExpectationViolation
    );
    CHECK_THROWS_AS(
        compare(a, short_rows, "a", "short_rows", Expectation::EQUALITY),
        GExpectationViolation
    );
    CHECK_NOTHROW(compare(a, far, "a", "far", Expectation::INEQUALITY));
    CHECK_THROWS_AS(compare(a, a, "a", "a", Expectation::INEQUALITY), GExpectationViolation);
}

TEST_CASE(
    "compare<vector<vector<bool>>>: a differing row is reported by its index",
    "[common][expectations][compare]"
) {
    std::vector<std::vector<bool>> const a{{true, false}, {false, false}};
    std::vector<std::vector<bool>> const b{{true, false}, {false, true}};
    CHECK_NOTHROW(compare(a, a, "a", "a", Expectation::EQUALITY));
    try {
        compare(a, b, "a", "b", Expectation::EQUALITY);
        FAIL("the differing row was not found");
    }
    catch(GExpectationViolation const &e) {
        CHECK(std::string_view(e.what()).contains("a[1]"));
    }
}

// ---------------------------------------------------------------------------
// compare(): GCommonInterfaceT-derived objects via the gem_type overload.
// A tiny GCommonInterfaceT-derivative is enough.

namespace {

class GCmpObj : public GCommonInterfaceT<GCmpObj> {
public:
    GCmpObj() = default;
    explicit GCmpObj(int v)
      : v_(v) {
    }
    [[nodiscard]] int v() const {
        return v_;
    }

protected:
    void load_(GCmpObj const *cp) override {
        if(cp) {
            v_ = cp->v_;
        }
    }
    void compare_(GCmpObj const &cp, Expectation const &e, double const &limit) const override {
        GToken token("CmpObj", e, limit);
        compareBase<GCommonInterfaceT<GCmpObj>>(*this, cp, token);
        compareIdentity(Gem::Common::getIdentity(v_, cp.v_, "v_", "cp.v_"), token);
        token.evaluate();
    }

private:
    [[nodiscard]] GCmpObj *clone_() const override {
        return new GCmpObj(*this);
    }

    int v_{0};
};

} // namespace

TEST_CASE(
    "compare<gem_type>: equal Geneva objects + EQUALITY pass",
    "[common][expectations][compare]"
) {
    GCmpObj const a(5);
    GCmpObj const b(5);
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::EQUALITY, 0.));
}

TEST_CASE(
    "compare<gem_type>: unequal Geneva objects + EQUALITY fail",
    "[common][expectations][compare]"
) {
    GCmpObj const a(5);
    GCmpObj const b(6);
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::EQUALITY, 0.), GExpectationViolation);
}

TEST_CASE(
    "compare<gem_type>: unequal Geneva objects + INEQUALITY pass",
    "[common][expectations][compare]"
) {
    GCmpObj const a(5);
    GCmpObj const b(6);
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::INEQUALITY, 0.));
}

TEST_CASE(
    "compare<gem_type>: equal Geneva objects + INEQUALITY fail",
    "[common][expectations][compare]"
) {
    GCmpObj const a(5);
    GCmpObj const b(5);
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::INEQUALITY, 0.), GExpectationViolation);
}

// ---------------------------------------------------------------------------
// compare(): a shared_ptr<gem_type>, through its pointee.

TEST_CASE(
    "compare<shared_ptr<gem_type>>: both null + EQUALITY pass",
    "[common][expectations][compare]"
) {
    std::shared_ptr<GCmpObj> const a;
    std::shared_ptr<GCmpObj> const b;
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::EQUALITY, 0.));
}

TEST_CASE(
    "compare<shared_ptr<gem_type>>: one null one non-null + EQUALITY fail",
    "[common][expectations][compare]"
) {
    std::shared_ptr<GCmpObj> const a;
    auto const b = std::make_shared<GCmpObj>(1);
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::EQUALITY, 0.), GExpectationViolation);
}

TEST_CASE(
    "compare<shared_ptr<gem_type>>: matching contents + EQUALITY pass",
    "[common][expectations][compare]"
) {
    auto const a = std::make_shared<GCmpObj>(7);
    auto const b = std::make_shared<GCmpObj>(7);
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::EQUALITY, 0.));
}

TEST_CASE(
    "compare<shared_ptr<gem_type>>: differing contents + EQUALITY fail",
    "[common][expectations][compare]"
) {
    auto const a = std::make_shared<GCmpObj>(7);
    auto const b = std::make_shared<GCmpObj>(9);
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::EQUALITY, 0.), GExpectationViolation);
}

// ---------------------------------------------------------------------------
// compare(): a vector<shared_ptr<gem_type>>, element by element through the pointees.

TEST_CASE(
    "compare<vector<shared_ptr<gem_type>>>: identical contents + EQUALITY pass",
    "[common][expectations][compare]"
) {
    std::vector<std::shared_ptr<GCmpObj>> const a{
        std::make_shared<GCmpObj>(1),
        std::make_shared<GCmpObj>(2)
    };
    std::vector<std::shared_ptr<GCmpObj>> const b{
        std::make_shared<GCmpObj>(1),
        std::make_shared<GCmpObj>(2)
    };
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::EQUALITY, 0.));
}

TEST_CASE(
    "compare<vector<shared_ptr<gem_type>>>: differing sizes + EQUALITY fail",
    "[common][expectations][compare]"
) {
    std::vector<std::shared_ptr<GCmpObj>> const a{std::make_shared<GCmpObj>(1)};
    std::vector<std::shared_ptr<GCmpObj>> const b{
        std::make_shared<GCmpObj>(1),
        std::make_shared<GCmpObj>(2)
    };
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::EQUALITY, 0.), GExpectationViolation);
}

TEST_CASE(
    "compare<vector<shared_ptr<gem_type>>>: element diff + EQUALITY fail",
    "[common][expectations][compare]"
) {
    std::vector<std::shared_ptr<GCmpObj>> const a{
        std::make_shared<GCmpObj>(1),
        std::make_shared<GCmpObj>(2)
    };
    std::vector<std::shared_ptr<GCmpObj>> const b{
        std::make_shared<GCmpObj>(1),
        std::make_shared<GCmpObj>(99)
    };
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::EQUALITY, 0.), GExpectationViolation);
}

TEST_CASE(
    "compare<vector<shared_ptr<gem_type>>>: INEQUALITY satisfied when one differs",
    "[common][expectations][compare]"
) {
    std::vector<std::shared_ptr<GCmpObj>> const a{
        std::make_shared<GCmpObj>(1),
        std::make_shared<GCmpObj>(2)
    };
    std::vector<std::shared_ptr<GCmpObj>> const b{
        std::make_shared<GCmpObj>(1),
        std::make_shared<GCmpObj>(99)
    };
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::INEQUALITY, 0.));
}

TEST_CASE(
    "compare<vector<shared_ptr<gem_type>>>: nullptr vs non-null element + EQUALITY fail",
    "[common][expectations][compare]"
) {
    std::vector<std::shared_ptr<GCmpObj>> const a{
        std::shared_ptr<GCmpObj>(),
        std::make_shared<GCmpObj>(2)
    };
    std::vector<std::shared_ptr<GCmpObj>> const b{
        std::make_shared<GCmpObj>(1),
        std::make_shared<GCmpObj>(2)
    };
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::EQUALITY, 0.), GExpectationViolation);
}

// ---------------------------------------------------------------------------
// compare(): FP_SIMILARITY on a non-FP type (treated as EQUALITY)

TEST_CASE("compare<int>: FP_SIMILARITY on ints is EQUALITY", "[common][expectations][compare]") {
    CHECK_NOTHROW(compare(7, 7, "a", "b", Expectation::FP_SIMILARITY));
    // A wide limit shows that the limit is not applied to integers
    CHECK_THROWS_AS(
        compare(7, 8, "a", "b", Expectation::FP_SIMILARITY, 1e3),
        GExpectationViolation
    );
}

// ---------------------------------------------------------------------------
// compare(): std::chrono::duration INEQUALITY cases

TEST_CASE(
    "compare<duration>: unequal durations + INEQUALITY pass",
    "[common][expectations][compare]"
) {
    using D = std::chrono::seconds;
    CHECK_NOTHROW(compare(D{5}, D{6}, "a", "b", Expectation::INEQUALITY));
}

TEST_CASE(
    "compare<duration>: equal durations + INEQUALITY throw",
    "[common][expectations][compare]"
) {
    using D = std::chrono::seconds;
    CHECK_THROWS_AS(compare(D{5}, D{5}, "a", "b", Expectation::INEQUALITY), GExpectationViolation);
}

// ---------------------------------------------------------------------------
// compare(): std::chrono::time_point INEQUALITY cases

TEST_CASE(
    "compare<time_point>: different time_points + INEQUALITY pass",
    "[common][expectations][compare]"
) {
    using TP = std::chrono::high_resolution_clock::time_point;
    TP const t1 = TP::clock::now();
    TP const t2 = t1 + std::chrono::nanoseconds{1};
    CHECK_NOTHROW(compare(t1, t2, "a", "b", Expectation::INEQUALITY));
}

// ---------------------------------------------------------------------------
// compare(): a container of values (vector<int>)

TEST_CASE(
    "compare<vector<int>>: equal vectors + EQUALITY pass",
    "[common][expectations][compare]"
) {
    std::vector<int> const a{1, 2, 3};
    std::vector<int> const b{1, 2, 3};
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::EQUALITY));
}

TEST_CASE(
    "compare<vector<int>>: size mismatch + EQUALITY throws",
    "[common][expectations][compare]"
) {
    std::vector<int> const a{1, 2};
    std::vector<int> const b{1, 2, 3};
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::EQUALITY), GExpectationViolation);
}

TEST_CASE(
    "compare<vector<int>>: an element mismatch at the same size throws under EQUALITY",
    "[common][expectations][compare]"
) {
    std::vector<int> const a{1, 2, 3};
    std::vector<int> const b{1, 99, 3};
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::EQUALITY), GExpectationViolation);
}

TEST_CASE(
    "compare<vector<int>>: different vectors + INEQUALITY pass",
    "[common][expectations][compare]"
) {
    std::vector<int> const a{1, 2, 3};
    std::vector<int> const b{1, 99, 3};
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::INEQUALITY));
}

TEST_CASE(
    "compare<vector<int>>: equal vectors + INEQUALITY throws",
    "[common][expectations][compare]"
) {
    std::vector<int> const a{1, 2, 3};
    std::vector<int> const b{1, 2, 3};
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::INEQUALITY), GExpectationViolation);
}

// ---------------------------------------------------------------------------
// compare(): a sorted container (set<int>)

TEST_CASE("compare<set<int>>: equal sets + EQUALITY pass", "[common][expectations][compare]") {
    std::set<int> const a{1, 2, 3};
    std::set<int> const b{1, 2, 3};
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::EQUALITY));
}

TEST_CASE(
    "compare<set<int>>: sets of different sizes + EQUALITY throw",
    "[common][expectations][compare]"
) {
    std::set<int> const a{1, 2};
    std::set<int> const b{1, 2, 3};
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::EQUALITY), GExpectationViolation);
}

TEST_CASE(
    "compare<set<int>>: different elements at the same size throw under EQUALITY",
    "[common][expectations][compare]"
) {
    std::set<int> const a{1, 2, 3};
    std::set<int> const b{1, 2, 4};
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::EQUALITY), GExpectationViolation);
}

TEST_CASE(
    "compare<set<int>>: different sets + INEQUALITY pass",
    "[common][expectations][compare]"
) {
    std::set<int> const a{1, 2, 3};
    std::set<int> const b{1, 2, 4};
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::INEQUALITY));
}

TEST_CASE("compare<set<int>>: equal sets + INEQUALITY throw", "[common][expectations][compare]") {
    std::set<int> const a{1, 2, 3};
    std::set<int> const b{1, 2, 3};
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::INEQUALITY), GExpectationViolation);
}

// ---------------------------------------------------------------------------
// compare(): shared_ptr<gem_type> INEQUALITY cases

TEST_CASE(
    "compare<shared_ptr<gem_type>>: both null + INEQUALITY throw",
    "[common][expectations][compare]"
) {
    std::shared_ptr<GCmpObj> const a;
    std::shared_ptr<GCmpObj> const b;
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::INEQUALITY, 0.), GExpectationViolation);
}

TEST_CASE(
    "compare<shared_ptr<gem_type>>: one null one non-null + INEQUALITY pass",
    "[common][expectations][compare]"
) {
    std::shared_ptr<GCmpObj> const a;
    auto const b = std::make_shared<GCmpObj>(1);
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::INEQUALITY, 0.));
}

TEST_CASE(
    "compare<shared_ptr<gem_type>>: differing contents + INEQUALITY pass",
    "[common][expectations][compare]"
) {
    auto const a = std::make_shared<GCmpObj>(7);
    auto const b = std::make_shared<GCmpObj>(9);
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::INEQUALITY, 0.));
}

TEST_CASE(
    "compare<shared_ptr<gem_type>>: matching contents + INEQUALITY throw",
    "[common][expectations][compare]"
) {
    auto const a = std::make_shared<GCmpObj>(7);
    auto const b = std::make_shared<GCmpObj>(7);
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::INEQUALITY, 0.), GExpectationViolation);
}

// ---------------------------------------------------------------------------
// compare(): vector<shared_ptr<gem_type>> INEQUALITY — identical containers should throw

TEST_CASE(
    "compare<vector<shared_ptr<gem_type>>>: identical containers + INEQUALITY throw",
    "[common][expectations][compare]"
) {
    std::vector<std::shared_ptr<GCmpObj>> const a{
        std::make_shared<GCmpObj>(1),
        std::make_shared<GCmpObj>(2)
    };
    std::vector<std::shared_ptr<GCmpObj>> const b{
        std::make_shared<GCmpObj>(1),
        std::make_shared<GCmpObj>(2)
    };
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::INEQUALITY, 0.), GExpectationViolation);
}

// ---------------------------------------------------------------------------
// compare() over containers of every shape and element kind: each with an expected equality and an
// expected difference, under EQUALITY / FP_SIMILARITY and under INEQUALITY.

namespace {

/** Checks that compare() of a and b meets EQUALITY and fails INEQUALITY. */
template <typename T>
void checkEqual(T const &a, T const &b) {
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::EQUALITY));
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::FP_SIMILARITY));
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::INEQUALITY), GExpectationViolation);
}

/** Checks that compare() of a and b fails EQUALITY and FP_SIMILARITY and meets INEQUALITY. */
template <typename T>
void checkDifferent(T const &a, T const &b) {
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::EQUALITY), GExpectationViolation);
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::FP_SIMILARITY), GExpectationViolation);
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::INEQUALITY));
}

/** Returns the message of the violation compare() of a and b throws under the expectation e. */
template <typename T>
std::string violationOf(
    T const &a,
    T const &b,
    Expectation e,
    double limit,
    std::string const &a_name = "a",
    std::string const &b_name = "b"
) {
    try {
        compare(a, b, a_name, b_name, e, limit);
    }
    catch(GExpectationViolation const &g) {
        return g.what();
    }
    return {};
}

} // namespace

TEST_CASE(
    "compare<deque / list of values>: equal and different",
    "[common][expectations][compare]"
) {
    checkEqual(std::deque<int>{1, 2, 3}, std::deque<int>{1, 2, 3});
    checkDifferent(std::deque<int>{1, 2, 3}, std::deque<int>{1, 2, 4});
    checkDifferent(std::deque<int>{1, 2, 3}, std::deque<int>{1, 2});
    checkEqual(std::list<int>{1, 2, 3}, std::list<int>{1, 2, 3});
    checkDifferent(std::list<int>{1, 2, 3}, std::list<int>{0, 2, 3});
    checkEqual(std::vector<std::string>{"x", "y"}, std::vector<std::string>{"x", "y"});
    checkDifferent(std::vector<std::string>{"x", "y"}, std::vector<std::string>{"x", "z"});
    checkEqual(std::vector<bool>{true, false}, std::vector<bool>{true, false});
    checkDifferent(std::vector<bool>{true, false}, std::vector<bool>{true, true});
}

TEST_CASE(
    "compare<deque / list / set of floating point>: tolerance only under FP_SIMILARITY",
    "[common][expectations][compare]"
) {
    std::deque<double> const d{1.0, 2.0};
    std::deque<double> const d_near{1.0, 2.0 + 1e-7};
    checkEqual(d, d);
    CHECK_NOTHROW(compare(d, d_near, "a", "b", Expectation::FP_SIMILARITY, 1e-5));
    CHECK_THROWS_AS(compare(d, d_near, "a", "b", Expectation::EQUALITY), GExpectationViolation);
    CHECK_NOTHROW(compare(d, d_near, "a", "b", Expectation::INEQUALITY));
    checkDifferent(d, std::deque<double>{1.0, 3.0});

    std::list<float> const l{1.f, 2.f};
    checkEqual(l, l);
    checkDifferent(l, std::list<float>{1.f, 2.5f});
    checkDifferent(l, std::list<float>{1.f});

    std::set<double> const s{1.0, 2.0};
    std::set<double> const s_near{1.0, 2.0 + 1e-7};
    checkEqual(s, std::set<double>{1.0, 2.0});
    CHECK_NOTHROW(compare(s, s_near, "a", "b", Expectation::FP_SIMILARITY, 1e-5));
    CHECK_THROWS_AS(compare(s, s_near, "a", "b", Expectation::EQUALITY), GExpectationViolation);
    checkDifferent(s, std::set<double>{1.0, 2.5});
}

TEST_CASE(
    "compare<vector<double>>: a deviation beyond the limit names its position",
    "[common][expectations][compare]"
) {
    std::vector<double> const a{1.0, 2.0, 3.0};
    std::vector<double> const b{1.0, 2.0, 3.5};
    CHECK(violationOf(a, b, Expectation::FP_SIMILARITY, 1e-5).contains("a[2]"));
    CHECK(violationOf(a, b, Expectation::EQUALITY, 1e-5).contains("b[2]"));
    CHECK(violationOf(a, a, Expectation::INEQUALITY, 1e-5, "lhs_values", "rhs_values")
              .contains("lhs_values"));
}

TEST_CASE(
    "compare<deque<vector<int>>>: rows are compared one by one",
    "[common][expectations][compare]"
) {
    std::deque<std::vector<int>> const a{{1, 2}, {3}};
    checkEqual(a, std::deque<std::vector<int>>{{1, 2}, {3}});
    checkDifferent(a, std::deque<std::vector<int>>{{1, 2}, {4}});
    checkDifferent(a, std::deque<std::vector<int>>{{1, 2}, {3, 4}});
    checkDifferent(a, std::deque<std::vector<int>>{{1, 2}});
}

TEST_CASE(
    "compare<unique_ptr<gem_type>>: null and content are compared like a shared_ptr",
    "[common][expectations][compare]"
) {
    std::unique_ptr<GCmpObj> const null_a;
    std::unique_ptr<GCmpObj> const null_b;
    CHECK_NOTHROW(compare(null_a, null_b, "a", "b", Expectation::EQUALITY));
    CHECK_THROWS_AS(
        compare(null_a, null_b, "a", "b", Expectation::INEQUALITY),
        GExpectationViolation
    );
    auto const one = std::make_unique<GCmpObj>(1);
    auto const one_again = std::make_unique<GCmpObj>(1);
    auto const two = std::make_unique<GCmpObj>(2);
    checkEqual(one, one_again);
    checkDifferent(one, two);
    checkDifferent(one, null_a);
}

TEST_CASE(
    "compare<containers of smart pointers to gem_type>: pointees are compared",
    "[common][expectations][compare]"
) {
    std::vector<std::unique_ptr<GCmpObj>> u_a;
    std::vector<std::unique_ptr<GCmpObj>> u_b;
    std::vector<std::unique_ptr<GCmpObj>> u_c;
    for(int const v : {1, 2}) {
        u_a.push_back(std::make_unique<GCmpObj>(v));
        u_b.push_back(std::make_unique<GCmpObj>(v));
        u_c.push_back(std::make_unique<GCmpObj>(v * 10));
    }
    checkEqual(u_a, u_b);
    checkDifferent(u_a, u_c);
    u_b.push_back(nullptr);
    checkDifferent(u_a, u_b);

    std::deque<std::shared_ptr<GCmpObj>> const s_a{std::make_shared<GCmpObj>(1), nullptr};
    std::deque<std::shared_ptr<GCmpObj>> const s_b{std::make_shared<GCmpObj>(1), nullptr};
    std::deque<std::shared_ptr<GCmpObj>> const s_c{
        std::make_shared<GCmpObj>(1),
        std::make_shared<GCmpObj>(1)
    };
    checkEqual(s_a, s_b);
    checkDifferent(s_a, s_c);
    CHECK(violationOf(s_a, s_c, Expectation::EQUALITY, 0.).contains("a[1]"));
}

TEST_CASE(
    "compare<vector<gem_type>>: objects are compared through their own compare",
    "[common][expectations][compare]"
) {
    checkEqual(
        std::vector<GCmpObj>{GCmpObj(1), GCmpObj(2)},
        std::vector<GCmpObj>{GCmpObj(1), GCmpObj(2)}
    );
    checkDifferent(
        std::vector<GCmpObj>{GCmpObj(1), GCmpObj(2)},
        std::vector<GCmpObj>{GCmpObj(1), GCmpObj(3)}
    );
}

TEST_CASE(
    "compare<array>: values and floating point numbers element by element",
    "[common][expectations][compare]"
) {
    checkEqual(std::array<int, 3>{1, 2, 3}, std::array<int, 3>{1, 2, 3});
    checkDifferent(std::array<int, 3>{1, 2, 3}, std::array<int, 3>{1, 2, 4});
    std::array<double, 2> const a{1.0, 2.0};
    std::array<double, 2> const a_near{1.0, 2.0 + 1e-7};
    CHECK_NOTHROW(compare(a, a_near, "a", "b", Expectation::FP_SIMILARITY, 1e-5));
    CHECK_THROWS_AS(compare(a, a_near, "a", "b", Expectation::EQUALITY), GExpectationViolation);
    checkDifferent(a, std::array<double, 2>{1.0, 2.5});
}

TEST_CASE(
    "compare: a floating point deviation reports the limit and a size difference both sizes",
    "[common][expectations][compare]"
) {
    std::vector<double> const a{1.0, 2.0};
    std::string const deviation =
        violationOf(a, std::vector<double>{1.0, 2.5}, Expectation::FP_SIMILARITY, 1e-5);
    CHECK(deviation.contains("limit"));
    CHECK(deviation.contains("deviation"));
    std::string const sizes = violationOf(a, std::vector<double>{1.0}, Expectation::EQUALITY, 0.);
    CHECK(sizes.contains("a.size() = 2"));
    CHECK(sizes.contains("b.size() = 1"));
}

TEST_CASE("compare<LogType>: an enum is compared as a value", "[common][expectations][compare]") {
    checkEqual(LogType::LOGGING, LogType::LOGGING);
    checkDifferent(LogType::WARNING, LogType::LOGGING);
}

// ---------------------------------------------------------------------------
// The limit a caller passes to compare() is applied to every floating point member: of the class
// itself, of its parent slice, inside a container member, and in GContainerT::compare_base().

namespace {

class GLimitRoot : public GReflectiveInterfaceT<GLimitRoot, GCommonInterfaceT<GLimitRoot>> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(makeMember("root_d_", self.root_d));
    }

public:
    static constexpr std::string_view class_name = "LimitRoot";

    double root_d = 1.0;
};

class GLimitDerived : public GReflectiveInterfaceT<GLimitDerived, GLimitRoot> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(makeMember("d_", self.d), makeMember("v_", self.v));
    }

public:
    static constexpr std::string_view class_name = "GLimitDerived";

    double d = 2.0;
    std::vector<double> v{3.0, 4.0};
};

class GLimitContainer : public GValueContainerT<double> {
public:
    explicit GLimitContainer(std::vector<double> const &values) {
        for(double const v : values) {
            this->push_back(v);
        }
    }
    ~GLimitContainer() override = default;
};

/** Checks that x and y, which deviate by 1e-3 in one place, are similar within 1e-2, not 1e-6. */
template <typename T>
void checkLimitApplied(T const &x, T const &y) {
    CHECK_NOTHROW(x.compare(y, Expectation::FP_SIMILARITY, 1e-2));
    CHECK_THROWS_AS(x.compare(y, Expectation::FP_SIMILARITY, 1e-6), GExpectationViolation);
    CHECK_NOTHROW(compare(x, y, "x", "y", Expectation::FP_SIMILARITY, 1e-2));
    CHECK_THROWS_AS(
        compare(x, y, "x", "y", Expectation::FP_SIMILARITY, 1e-6),
        GExpectationViolation
    );
}

} // namespace

TEST_CASE(
    "compare: the limit a caller passes applies to every floating point member",
    "[common][expectations][compare][limit]"
) {
    GLimitDerived const x;

    SECTION("a member of the class itself") {
        GLimitDerived y;
        y.d += 1e-3;
        checkLimitApplied(x, y);
    }

    SECTION("a member of the parent slice") {
        GLimitDerived y;
        y.root_d += 1e-3;
        checkLimitApplied(x, y);
    }

    SECTION("an element of a container member") {
        GLimitDerived y;
        y.v[1] += 1e-3;
        checkLimitApplied(x, y);
    }
}

TEST_CASE(
    "GContainerT::compare_base: the limit a caller passes applies to the elements",
    "[common][expectations][compare][limit]"
) {
    GLimitContainer const x({1.0, 2.0});
    GLimitContainer const y({1.0, 2.0 + 1e-3});
    CHECK_NOTHROW(x.compare_base(y, Expectation::FP_SIMILARITY, 1e-2));
    CHECK_THROWS_AS(x.compare_base(y, Expectation::FP_SIMILARITY, 1e-6), GExpectationViolation);
}

TEST_CASE(
    "compareIdentity: the comparison takes its limit from the token",
    "[common][expectations][compareIdentity][limit]"
) {
    double const a = 1.0;
    double const b = 1.0 + 1e-3;
    GToken wide("X", Expectation::FP_SIMILARITY, 1e-2);
    compareIdentity(getIdentity(a, b, "a", "b"), wide);
    CHECK(wide.expectationMet());
    GToken narrow_token("X", Expectation::FP_SIMILARITY, 1e-6);
    compareIdentity(getIdentity(a, b, "a", "b"), narrow_token);
    CHECK_FALSE(narrow_token.expectationMet());
}

// ---------------------------------------------------------------------------
// compare() checks the equality of object states: two NaN are equal, a NaN differs from a number.
// Two equal infinities are similar as well (their difference is NaN).

TEST_CASE(
    "compare<double>: two NaN are equal; a NaN and a number differ",
    "[common][expectations][compare][nan]"
) {
    double const nan = std::numeric_limits<double>::quiet_NaN();
    checkEqual(nan, nan);
    checkDifferent(nan, 1.0);
    checkDifferent(1.0, nan);
    checkEqual(std::vector<double>{1.0, nan}, std::vector<double>{1.0, nan});
    checkDifferent(std::vector<double>{1.0, nan}, std::vector<double>{1.0, 2.0});

    float const nan_f = std::numeric_limits<float>::quiet_NaN();
    checkEqual(nan_f, nan_f);
    checkDifferent(nan_f, 0.f);
}

TEST_CASE(
    "compare<double>: an object holding a NaN equals its copy",
    "[common][expectations][compare][nan]"
) {
    GLimitDerived x;
    x.d = std::numeric_limits<double>::quiet_NaN();
    GLimitDerived const copy(x);
    CHECK_NOTHROW(x.compare(copy, Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE));
    CHECK_THROWS_AS(
        x.compare(copy, Expectation::INEQUALITY, CE_DEF_SIMILARITY_DIFFERENCE),
        GExpectationViolation
    );
    GLimitDerived const number;
    CHECK_THROWS_AS(
        x.compare(number, Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE),
        GExpectationViolation
    );
}

TEST_CASE(
    "compare<double>: equal infinities are equal and similar; opposite ones differ",
    "[common][expectations][compare][nan]"
) {
    double const inf = std::numeric_limits<double>::infinity();
    checkEqual(inf, inf);
    checkEqual(-inf, -inf);
    checkDifferent(inf, -inf);
    checkDifferent(inf, 1.0);
}

// ---------------------------------------------------------------------------
// An unordered container is compared with its ==: two equal ones with different bucket counts iterate
// in different orders and are still equal.

TEST_CASE(
    "compare<unordered containers>: equal contents in another bucket order are equal",
    "[common][expectations][compare][unordered]"
) {
    std::unordered_set<int> a;
    std::unordered_set<int> b;
    b.reserve(1000);
    for(int i = 0; i < 20; ++i) {
        a.insert(i);
        b.insert(19 - i);
    }
    checkEqual(a, b);
    std::unordered_set<int> c(a);
    c.erase(7);
    c.insert(70);
    checkDifferent(a, c);
    c.erase(70);
    checkDifferent(a, c);

    std::unordered_map<int, std::string> m;
    std::unordered_map<int, std::string> n;
    n.reserve(1000);
    for(int i = 0; i < 20; ++i) {
        m.emplace(i, std::to_string(i));
        n.emplace(19 - i, std::to_string(19 - i));
    }
    checkEqual(m, n);
    n[3] = "three";
    checkDifferent(m, n);

    std::vector<std::unordered_set<int>> const nested_a{a};
    std::vector<std::unordered_set<int>> const nested_b{b};
    checkEqual(nested_a, nested_b);
}

TEST_CASE(
    "compare<map>: pairs that cannot be printed are compared and reported",
    "[common][expectations][compare]"
) {
    std::map<int, std::string> const a{{1, "one"}, {2, "two"}};
    checkEqual(a, std::map<int, std::string>{{1, "one"}, {2, "two"}});
    checkDifferent(a, std::map<int, std::string>{{1, "one"}, {2, "zwei"}});
    checkDifferent(a, std::map<int, std::string>{{1, "one"}});
    std::string const message = violationOf(
        a,
        std::map<int, std::string>{{1, "one"}, {2, "zwei"}},
        Expectation::EQUALITY,
        0.
    );
    CHECK(message.contains("a[1]"));
    CHECK(message.contains("cannot be printed"));
}

// ---------------------------------------------------------------------------
// The conversion of an identity to a base-class identity names the base.

namespace {

struct ViewBase {
    virtual ~ViewBase() = default;
    int base_value = 1;
};

struct ViewDerived : ViewBase {
    int derived_value = 2;
};

} // namespace

TEST_CASE(
    "identity: the conversion to a base names the base and views the same objects",
    "[common][expectations][identity]"
) {
    ViewDerived const a;
    ViewDerived const b;
    auto const converted = static_cast<Identity<ViewBase>>(getIdentity(a, b, "a", "b"));
    CHECK(converted.x_name.contains("ViewBase"));
    CHECK(converted.x_name.ends_with(")a"));
    CHECK(converted.y_name.contains("ViewBase"));
    CHECK_FALSE(converted.x_name.contains("base_type"));
    CHECK(&converted.x == static_cast<ViewBase const *>(&a));
    CHECK(&converted.y == static_cast<ViewBase const *>(&b));
}

// ---------------------------------------------------------------------------
// The remaining public parts of the comparison

TEST_CASE("GToken: an empty error message is refused", "[common][expectations][GToken]") {
    GToken t("X", Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE);
    CHECK_THROWS_AS(t.registerErrorMessage(std::string{}), GException);
}

TEST_CASE(
    "GToken: INEQUALITY is met by one success; toString() lists failures only for equality",
    "[common][expectations][GToken]"
) {
    GToken inequality("X", Expectation::INEQUALITY, CE_DEF_SIMILARITY_DIFFERENCE);
    CHECK_FALSE(inequality.expectationMet());
    inequality.incrTestCounter();
    inequality.registerErrorMessage("first differs");
    CHECK_FALSE(inequality.expectationMet());
    CHECK(inequality.toString().contains("not met in X"));
    CHECK_FALSE(inequality.toString().contains("first differs"));
    CHECK(inequality.expectationStr() == "INEQUALITY");
    inequality.incrTestCounter();
    inequality.incrSuccessCounter();
    CHECK(inequality.expectationMet());
    CHECK(inequality.toString().contains("met in X"));

    GToken equality("Y", Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE);
    equality.incrTestCounter();
    equality.registerErrorMessage("second differs");
    CHECK(equality.toString().contains("second differs"));
    CHECK_THROWS_AS(equality.evaluate(), GExpectationViolation);
}

namespace {

struct NamedBase {
    virtual ~NamedBase() = default;
    int value = 3;
};

struct NamedDerived : NamedBase {};

} // namespace

TEST_CASE(
    "GEM_IDENTITY / getBaseIdentity / GEM_IDENTITY_CAST: names and objects",
    "[common][expectations][identity]"
) {
    int const first = 1;
    int const second = 2;
    auto const id = GEM_IDENTITY(first, second);
    CHECK(id.x_name == "first");
    CHECK(id.y_name == "second");
    CHECK(&id.x == &first);

    NamedDerived const a;
    NamedDerived const b;
    auto const base_id = getBaseIdentity<NamedDerived, NamedBase>(a, b, "a", "b");
    CHECK(&base_id.x == static_cast<NamedBase const *>(&a));
    CHECK(&base_id.y == static_cast<NamedBase const *>(&b));
    CHECK(base_id.x_name == "a");

    auto const cast_id = GEM_IDENTITY_CAST(NamedBase, a, b);
    CHECK(&cast_id.x == static_cast<NamedBase const *>(&a));
    CHECK(cast_id.x_name == "(const NamedBase&)a");
    CHECK(cast_id.y_name == "(const NamedBase&)b");

    GToken token("X", Expectation::EQUALITY, CE_DEF_SIMILARITY_DIFFERENCE);
    compareIdentity(getIdentity(base_id.x.value, base_id.y.value, "a.value", "b.value"), token);
    CHECK(token.expectationMet());
}

TEST_CASE(
    "compare: the concepts sort types into pointers and ranges and values",
    "[common][expectations][compare]"
) {
    STATIC_REQUIRE(GemPointer<std::shared_ptr<GCmpObj>>);
    STATIC_REQUIRE(GemPointer<std::unique_ptr<GCmpObj>>);
    STATIC_REQUIRE_FALSE(GemPointer<std::shared_ptr<int>>);
    STATIC_REQUIRE(ComparedAsRange<std::vector<int>>);
    STATIC_REQUIRE(ComparedAsRange<std::set<double>>);
    STATIC_REQUIRE_FALSE(ComparedAsRange<std::string>);
    STATIC_REQUIRE_FALSE(ComparedAsRange<GCmpObj>);
    STATIC_REQUIRE(ComparedByValue<int>);
    STATIC_REQUIRE(ComparedByValue<std::string>);
    STATIC_REQUIRE_FALSE(ComparedByValue<double>);
    STATIC_REQUIRE_FALSE(ComparedByValue<GCmpObj>);
    STATIC_REQUIRE_FALSE(ComparedByValue<std::vector<int>>);
    STATIC_REQUIRE_FALSE(ComparedByValue<std::shared_ptr<GCmpObj>>);
}

TEST_CASE(
    "valuesMeet / elementsMeet / valueViolation / byValueExpectationName",
    "[common][expectations][compare]"
) {
    CHECK(valuesMeet(1.0, 1.0 + 1e-3, Expectation::FP_SIMILARITY, 1e-2));
    CHECK_FALSE(valuesMeet(1.0, 1.0 + 1e-3, Expectation::FP_SIMILARITY, 1e-6));
    CHECK_FALSE(valuesMeet(1.0, 1.0 + 1e-3, Expectation::EQUALITY, 1e-2));
    CHECK(valuesMeet(1.0, 1.0 + 1e-3, Expectation::INEQUALITY, 1e-2));
    CHECK(valuesMeet(3, 3, Expectation::FP_SIMILARITY, 0.));
    CHECK(valuesMeet(3, 4, Expectation::INEQUALITY, 0.));

    CHECK(elementsMeet(GCmpObj(1), GCmpObj(1), Expectation::EQUALITY, 0.));
    CHECK_FALSE(elementsMeet(GCmpObj(1), GCmpObj(2), Expectation::EQUALITY, 0.));
    CHECK(elementsMeet(std::vector<int>{1}, std::vector<int>{2}, Expectation::INEQUALITY, 0.));
    CHECK(elementsMeet(2.0, 2.0, Expectation::EQUALITY, 0.));

    std::string const message = valueViolation("EQUALITY", "a", 1, "b", 2);
    CHECK(message.contains("Expectation of EQUALITY was violated"));
    CHECK(message.contains("a = 1"));
    CHECK(message.contains("b = 2"));

    CHECK(byValueExpectationName(Expectation::INEQUALITY) == "INEQUALITY");
    CHECK(byValueExpectationName(Expectation::EQUALITY) == "FP_SIMILARITY / EQUALITY");
    CHECK(byValueExpectationName(Expectation::FP_SIMILARITY) == "FP_SIMILARITY / EQUALITY");
}

TEST_CASE(
    "compareBase / compareMembers: the slice and the member list are compared under the "
    "token",
    "[common][expectations][compareIdentity]"
) {
    GLimitDerived const x;
    GLimitDerived y;
    y.root_d += 1e-3;
    GToken wide("X", Expectation::FP_SIMILARITY, 1e-2);
    compareBase<GLimitRoot>(x, y, wide);
    CHECK(wide.testCounter() == 1);
    CHECK(wide.expectationMet());
    GToken narrow_token("X", Expectation::FP_SIMILARITY, 1e-6);
    compareBase<GLimitRoot>(x, y, narrow_token);
    CHECK_FALSE(narrow_token.expectationMet());

    double const d = 1.0;
    double const d_near = 1.0 + 1e-3;
    int const i = 4;
    GToken members("X", Expectation::FP_SIMILARITY, 1e-2);
    compareMembers(
        std::make_tuple(makeMember("d", d), makeMember("i", i)),
        std::make_tuple(makeMember("d", d_near), makeMember("i", i)),
        members
    );
    CHECK(members.testCounter() == 2);
    CHECK(members.successCounter() == 2);
}

TEST_CASE("compare<time_point>: different time points differ", "[common][expectations][compare]") {
    using TP = std::chrono::system_clock::time_point;
    TP const t1{std::chrono::seconds{10}};
    TP const t2{std::chrono::seconds{11}};
    checkDifferent(t1, t2);
    checkEqual(t1, t1);
}

// ---------------------------------------------------------------------------
// compare(): a smart pointer to a type with its own compare() member but without the Gemfony
// common interface is compared through that member, not by the pointer's address.

namespace {

/** @brief A record with a compare() member and no Gemfony common interface. */
struct MemberCompared {
    double x = 0.;

    void compare(MemberCompared const &cp, Expectation const &e, double const &limit) const {
        GToken token("MemberCompared", e, limit);
        compareIdentity(getIdentity(x, cp.x, "x", "cp.x"), token);
        token.evaluate();
    }
};

} // namespace

TEST_CASE(
    "compare: a smart pointer to a type with a compare() member compares its contents",
    "[common][expectations][compare]"
) {
    static_assert(ComparedThroughMember<MemberCompared>);
    static_assert(GemPointer<std::shared_ptr<MemberCompared>>);
    static_assert(GemPointer<std::unique_ptr<MemberCompared>>);
    static_assert(not ComparedByValue<MemberCompared>);
    static_assert(not ComparedByValue<std::shared_ptr<MemberCompared>>);

    // Two objects with the same contents at different addresses are equal ...
    auto const a = std::make_shared<MemberCompared>(MemberCompared{1.});
    auto const b = std::make_shared<MemberCompared>(MemberCompared{1.});
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::EQUALITY, 0.));
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::INEQUALITY, 0.), GExpectationViolation);

    // ... and two with other contents differ, under the limit of FP_SIMILARITY
    auto const c = std::make_unique<MemberCompared>(MemberCompared{1.5});
    auto const d = std::make_unique<MemberCompared>(MemberCompared{1.});
    CHECK_THROWS_AS(compare(c, d, "c", "d", Expectation::EQUALITY, 0.), GExpectationViolation);
    CHECK_NOTHROW(compare(c, d, "c", "d", Expectation::INEQUALITY, 0.));
    CHECK_NOTHROW(compare(c, d, "c", "d", Expectation::FP_SIMILARITY, 1.));

    // The null rules of the pointer overload: two empty pointers are equal, empty and full differ
    std::shared_ptr<MemberCompared> const empty_1;
    std::shared_ptr<MemberCompared> const empty_2;
    CHECK_NOTHROW(compare(empty_1, empty_2, "e1", "e2", Expectation::EQUALITY, 0.));
    CHECK_THROWS_AS(
        compare(empty_1, a, "e1", "a", Expectation::EQUALITY, 0.),
        GExpectationViolation
    );
    CHECK_NOTHROW(compare(empty_1, a, "e1", "a", Expectation::INEQUALITY, 0.));

    // In a container, element by element through the member
    std::vector<std::shared_ptr<MemberCompared>> const v1{a, std::make_shared<MemberCompared>()};
    std::vector<std::shared_ptr<MemberCompared>> const v2{b, std::make_shared<MemberCompared>()};
    std::vector<std::shared_ptr<MemberCompared>> const v3{b, std::make_shared<MemberCompared>(*c)};
    CHECK_NOTHROW(compare(v1, v2, "v1", "v2", Expectation::EQUALITY, 0.));
    CHECK_THROWS_AS(compare(v1, v3, "v1", "v3", Expectation::EQUALITY, 0.), GExpectationViolation);
}

// ---------------------------------------------------------------------------
// One object, and objects of different classes of one hierarchy: == and the comparison of pointers and
// containers settle both by themselves. compare() called directly converts the other object to the
// type of the first one, so it would read foreign memory in a release build.

namespace {

/** A sibling of GLimitDerived with other members */
class GLimitSibling : public GReflectiveInterfaceT<GLimitSibling, GLimitRoot> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(makeMember("i_", self.i));
    }

public:
    static constexpr std::string_view class_name = "GLimitSibling";

    int i = 1;
};

} // namespace

TEST_CASE("operator==: an object equals itself", "[common][expectations][identity]") {
    GLimitDerived const x;
    GLimitDerived const &same = x;
    CHECK(x == same);
    CHECK_FALSE(x != same);
    // compare() itself keeps its guard, which finds a test that compares an object with itself
    CHECK_THROWS_AS(x.compare(same, Expectation::EQUALITY, 0.), GException);
}

TEST_CASE("operator==: objects of different types are not equal", "[common][expectations][types]") {
    GLimitDerived const derived;
    GLimitSibling const sibling;
    GLimitRoot const root;
    GLimitRoot const &derived_as_root = derived;
    GLimitRoot const &sibling_as_root = sibling;
    CHECK_FALSE(derived_as_root == sibling_as_root);
    CHECK_FALSE(sibling_as_root == derived_as_root);
    CHECK_FALSE(root == derived_as_root); // the same in both orders
    CHECK_FALSE(derived_as_root == root);
}

TEST_CASE(
    "compare<pointers>: one object is equal and objects of different types differ",
    "[common][expectations][types][identity]"
) {
    using pointer_type = std::shared_ptr<GLimitRoot>;
    pointer_type const derived = std::make_shared<GLimitDerived>();
    pointer_type const sibling = std::make_shared<GLimitSibling>();

    for(auto const e : {Expectation::EQUALITY, Expectation::FP_SIMILARITY}) {
        CHECK_NOTHROW(compare(derived, derived, "x", "y", e));
        CHECK_THROWS_WITH(
            compare(derived, sibling, "x", "y", e),
            Catch::Matchers::ContainsSubstring("x and y hold objects of different types")
        );
    }
    CHECK_NOTHROW(compare(derived, sibling, "x", "y", Expectation::INEQUALITY));
    CHECK_THROWS_WITH(
        compare(derived, derived, "x", "y", Expectation::INEQUALITY),
        Catch::Matchers::ContainsSubstring("hold the same object")
    );

    // Within a container, as the members of an object are compared
    std::vector<pointer_type> const a{derived, derived};
    std::vector<pointer_type> const b{derived, sibling};
    CHECK_NOTHROW(compare(a, a, "a", "a", Expectation::EQUALITY));
    CHECK_THROWS_AS(compare(a, b, "a", "b", Expectation::EQUALITY), GExpectationViolation);
    CHECK_NOTHROW(compare(a, b, "a", "b", Expectation::INEQUALITY));
}

namespace {
class GLimitPointers : public GPtrContainerT<GLimitRoot> {
public:
    ~GLimitPointers() override = default;
};
} // namespace

TEST_CASE(
    "GContainerT: containers that share an element compare and count() finds its own element",
    "[common][expectations][types][identity]"
) {
    auto const shared = std::make_shared<GLimitDerived>();
    GLimitPointers a;
    GLimitPointers b;
    a.push_back_noclone(shared);
    b.push_back_noclone(shared);
    CHECK_NOTHROW(a.compare_base(b, Expectation::EQUALITY, 0.));
    a.push_back_noclone(std::make_shared<GLimitDerived>());
    a.push_back_noclone(std::make_shared<GLimitSibling>());
    CHECK(a.count(*shared) == 2);
    CHECK(a.count(static_cast<GLimitRoot const &>(*shared)) == 2);
}
