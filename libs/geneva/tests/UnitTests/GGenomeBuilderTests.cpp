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
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "common/GExceptions.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeLayout.hpp"
#include "geneva/genome/GGenomeT.hpp"

using namespace Gem::Geneva;
using namespace Gem::Geneva::Genome;

namespace Gem::Tests {

/******************************************************************************/
/** An individual that takes the genome a test has built, to see what the builder's start values and
 *  ranges become once they are set. */
class GBuilderFormsIndividual : public GGenomeT<GBuilderFormsIndividual> {
public:
    using genome_only = void; // the genome is all the state there is
    static constexpr std::string_view class_name = "GBuilderFormsIndividual";

    GBuilderFormsIndividual() = default;
    explicit GBuilderFormsIndividual(const GenomeData &g) {
        this->setGenome(g);
    }
    GBuilderFormsIndividual(const GBuilderFormsIndividual &) = default;

protected:
    std::vector<double> evaluate() override {
        return {0.};
    }
};

} /* namespace Gem::Tests */

using Gem::Tests::GBuilderFormsIndividual;

namespace {

/******************************************************************************/
/** One line of the table of forms: an old add call and its spelling in the named forms */
struct FormPair {
    std::string old_form;                            ///< the old call, as text
    std::function<void(GGenomeBuilder &)> add_old;   ///< makes the old call
    std::function<void(GGenomeBuilder &)> add_named; ///< makes the call in the named forms
};

/** The 24 old forms, each with the named form that replaces it */
std::vector<FormPair> tableOfForms() {
    static const std::vector<double> d_starts{0.1, 0.4, -0.2};
    static const std::vector<float> f_starts{0.1f, 0.4f, -0.2f};
    using B = GGenomeBuilder;
    return {
        // double
        {"addDouble(init, min, max)",
         [](B &b) { b.addDouble(1., -10., 10.); },
         [](B &b) { b.addDouble(Genome::bounds{-10., 10.}).init(1.); }},
        {"addDouble(init)",
         [](B &b) { b.addDouble(0.5); },
         [](B &b) { b.addDouble(Genome::unbounded{.init_range = {0., 1.}}).init(0.5); }},
        {"addDoubleGroup(n, min, max)",
         [](B &b) { b.addDoubleGroup(3, -5., 5.); },
         [](B &b) { b.addDoubles(3, Genome::bounds{-5., 5.}); }},
        {"addDoubleArray(n, min, max)",
         [](B &b) { b.addDoubleArray(3, -5., 5.); },
         [](B &b) { b.addDoubles(3, Genome::bounds{-5., 5.}).separateGroups(); }},
        {"addDoublePlainGroup(n, lo, hi)",
         [](B &b) { b.addDoublePlainGroup(4, -1., 1.); },
         [](B &b) { b.addDoubles(4, Genome::unbounded{.init_range = {-1., 1.}}); }},
        {"addDoublePlainArray(n, lo, hi)",
         [](B &b) { b.addDoublePlainArray(4, -1., 1.); },
         [](B &b) {
             b.addDoubles(4, Genome::unbounded{.init_range = {-1., 1.}}).separateGroups();
         }},
        {"addDoubleGroup(starts, min, max)",
         [](B &b) { b.addDoubleGroup(d_starts, -1., 1.); },
         [](B &b) { b.addDoubles(d_starts.size(), Genome::bounds{-1., 1.}).init(d_starts); }},
        {"addDoublePlainGroup(starts, lo, hi)",
         [](B &b) { b.addDoublePlainGroup(d_starts, -2., 2.); },
         [](B &b) {
             b.addDoubles(d_starts.size(), Genome::unbounded{.init_range = {-2., 2.}})
                 .init(d_starts);
         }},
        {"addDoubleRandom(min, max)",
         [](B &b) { b.addDoubleRandom(-3., 7.); },
         [](B &b) { b.addDouble(Genome::bounds{-3., 7.}); }},
        {"addDoublePlainRandom(lo, hi)",
         [](B &b) { b.addDoublePlainRandom(-2., 2.); },
         [](B &b) { b.addDouble(Genome::unbounded{.init_range = {-2., 2.}}); }},
        // float
        {"addFloat(init, min, max)",
         [](B &b) { b.addFloat(1.f, -10.f, 10.f); },
         [](B &b) { b.addFloat(Genome::bounds{-10.f, 10.f}).init(1.f); }},
        {"addFloat(init)",
         [](B &b) { b.addFloat(0.5f); },
         [](B &b) { b.addFloat(Genome::unbounded{.init_range = {0.f, 1.f}}).init(0.5f); }},
        {"addFloatGroup(n, min, max)",
         [](B &b) { b.addFloatGroup(3, -5.f, 5.f); },
         [](B &b) { b.addFloats(3, Genome::bounds{-5.f, 5.f}); }},
        {"addFloatArray(n, min, max)",
         [](B &b) { b.addFloatArray(3, -5.f, 5.f); },
         [](B &b) { b.addFloats(3, Genome::bounds{-5.f, 5.f}).separateGroups(); }},
        {"addFloatGroup(starts, min, max)",
         [](B &b) { b.addFloatGroup(f_starts, -1.f, 1.f); },
         [](B &b) { b.addFloats(f_starts.size(), Genome::bounds{-1.f, 1.f}).init(f_starts); }},
        {"addFloatRandom(min, max)",
         [](B &b) { b.addFloatRandom(-3.f, 7.f); },
         [](B &b) { b.addFloat(Genome::bounds{-3.f, 7.f}); }},
        {"addFloatPlainRandom(lo, hi)",
         [](B &b) { b.addFloatPlainRandom(-2.f, 2.f); },
         [](B &b) { b.addFloat(Genome::unbounded{.init_range = {-2.f, 2.f}}); }},
        // int32
        {"addInt32(init, min, max)",
         [](B &b) { b.addInt32(3, -100, 100); },
         [](B &b) { b.addInt32(Genome::bounds{-100, 100}).init(3); }},
        {"addInt32(init)",
         [](B &b) { b.addInt32(7); },
         [](B &b) { b.addInt32(Genome::unbounded{.init_range = {0, 1}}).init(7); }},
        {"addInt32Group(n, min, max)",
         [](B &b) { b.addInt32Group(3, 0, 9); },
         [](B &b) { b.addInt32s(3, Genome::bounds{0, 9}); }},
        {"addInt32Array(n, min, max)",
         [](B &b) { b.addInt32Array(3, 0, 9); },
         [](B &b) { b.addInt32s(3, Genome::bounds{0, 9}).separateGroups(); }},
        // bool
        {"addBool(init)", [](B &b) { b.addBool(true); }, [](B &b) { b.addBool().init(true); }},
        {"addBoolGroup(n)", [](B &b) { b.addBoolGroup(4); }, [](B &b) { b.addBools(4); }},
        {"addBoolArray(n)",
         [](B &b) { b.addBoolArray(4); },
         [](B &b) { b.addBools(4).separateGroups(); }},
    };
}

/** Whether two builders describe the same genome: start values, every per-value array, the groups
 *  and the content id of the layout */
void checkSameGenome(const GGenomeBuilder &old_builder, const GGenomeBuilder &named_builder) {
    const GenomeData was = old_builder.build();
    const GenomeData is = named_builder.build();
    CHECK(is.dv == was.dv);
    CHECK(is.fv == was.fv);
    CHECK(is.iv == was.iv);
    CHECK(is.bv == was.bv);
    CHECK(is.layout->d.groups == was.layout->d.groups);
    CHECK(is.layout->f.groups == was.layout->f.groups);
    CHECK(is.layout->i.groups == was.layout->i.groups);
    CHECK(is.layout->b.groups == was.layout->b.groups);
    CHECK(is.layout->sameStructure(*was.layout));
    CHECK(is.layout->layoutId() == was.layout->layoutId());
}

/******************************************************************************/
// What does not compile, asked through concepts: an expression that is refused makes the concept false

template <typename lower_type, typename upper_type>
concept MakesBounds =
    requires(lower_type lower, upper_type upper) { Genome::bounds{lower, upper}; };

template <typename T>
concept MakesUnbounded = requires(T lo, T hi) { Genome::unbounded{.init_range = {lo, hi}}; };

template <typename... args_type>
concept CallsAddDoubles = requires(GGenomeBuilder b, args_type... args) { b.addDoubles(args...); };

template <typename... args_type>
concept CallsAddFloats = requires(GGenomeBuilder b, args_type... args) { b.addFloats(args...); };

template <typename... args_type>
concept CallsAddInt32s = requires(GGenomeBuilder b, args_type... args) { b.addInt32s(args...); };

template <typename... args_type>
concept CallsAddBools = requires(GGenomeBuilder b, args_type... args) { b.addBools(args...); };

template <typename builder_type>
concept TakesNumbersWithoutName = requires(builder_type b) { b.addDoubles(2, {-5., 5.}); };

} /* namespace */

/******************************************************************************/
TEST_CASE(
    "GGenomeBuilder: every old add form has a named form with the same genome",
    "[flat][builder]"
) {
    const std::vector<FormPair> table = tableOfForms();
    REQUIRE(table.size() == 24);

    // Each form by itself
    for(const FormPair &pair : table) {
        INFO(pair.old_form);
        GGenomeBuilder old_builder;
        GGenomeBuilder named_builder;
        pair.add_old(old_builder);
        pair.add_named(named_builder);
        checkSameGenome(old_builder, named_builder);
    }

    // All of them in one genome, so that each form is also met behind other parameters of its type
    GGenomeBuilder old_builder;
    GGenomeBuilder named_builder;
    for(const FormPair &pair : table) {
        pair.add_old(old_builder);
        pair.add_named(named_builder);
    }
    checkSameGenome(old_builder, named_builder);
    CHECK(named_builder.build().layout->d.size() == 24);
}

/******************************************************************************/
/**
 * The layout of the pinned-id test of GGenomeTests.cpp, written in the named forms: the content id is the
 * one the old forms gave it before the named forms existed, so what is serialized has not changed.
 */
TEST_CASE(
    "GGenomeBuilder: the named forms give the pinned layout id",
    "[flat][builder][layoutid]"
) {
    GGenomeBuilder b;
    b.addDoubles(5, Genome::bounds{-10., 10.}).label("x");
    b.addInt32s(2, Genome::bounds{-5, 5});
    b.addBools(3).separateGroups();
    const LayoutId id = b.build().layout->layoutId();
    CHECK(id.hi == 0x3ab2f5c7d557a43bULL);
    CHECK(id.lo == 0x36f5220c4a8d4ea3ULL);
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: every type has every form", "[flat][builder]") {
    GGenomeBuilder b;
    // The forms the old interface had for double only: unbounded groups, and a start value each
    b.addFloats(2, Genome::unbounded{.init_range = {-1.f, 1.f}}).separateGroups();
    b.addInt32s(3, Genome::unbounded{.init_range = {-4, 4}})
        .init(std::vector<std::int32_t>{1, 2, 3});
    b.addInt32s(2, Genome::bounds{0, 9}).init(std::vector<std::int32_t>{8, 9});
    b.addBools(3).init(std::vector<bool>{true, false, true});
    b.addDouble(Genome::bounds{4., 4.}); // equal bounds: a parameter fixed at 4
    const GenomeData g = b.build();

    const ChannelLayout<float> &f = g.layout->f;
    REQUIRE(f.size() == 2);
    CHECK(f.groups.size() == 2);
    CHECK(f.fold == std::vector<std::uint8_t>{0, 0});
    CHECK(f.init_lower == std::vector<float>{-1.f, -1.f});
    CHECK(f.init_upper == std::vector<float>{1.f, 1.f});
    CHECK(g.fv == std::vector<float>{-1.f, -1.f}); // without init(): the lower end

    const ChannelLayout<std::int32_t> &i = g.layout->i;
    REQUIRE(i.size() == 5);
    REQUIRE(i.groups.size() == 2);
    CHECK(i.groups[0].len == 3);
    CHECK(i.groups[1].len == 2);
    CHECK(i.fold == std::vector<std::uint8_t>{0, 0, 0, 1, 1});
    CHECK(i.lower == std::vector<std::int32_t>{-4, -4, -4, 0, 0});
    CHECK(i.upper == std::vector<std::int32_t>{4, 4, 4, 9, 9});
    CHECK(
        g.iv == std::vector<std::int32_t>{1, 2, 3, 8, 9}
    ); // 9: the upper bound of an int is a value

    CHECK(g.layout->b.groups.size() == 1);
    CHECK(g.bv == std::vector<std::uint8_t>{1, 0, 1});

    // What the genome makes of it
    GBuilderFormsIndividual ind(g);
    CHECK(ind.parameterValues<std::int32_t>() == std::vector<std::int32_t>{1, 2, 3, 8, 9});
    CHECK(ind.parameterValues<double>() == std::vector<double>{4.});
    ind.randomInit(activityMode::ALLPARAMETERS);
    for(const float x : ind.parameterValues<float>()) {
        CHECK(x >= -1.f);
        CHECK(x < 1.f);
    }
    const std::vector<std::int32_t> ints = ind.parameterValues<std::int32_t>();
    for(std::size_t k = 0; k < ints.size(); ++k) {
        CHECK(ints[k] >= (k < 3 ? -4 : 0));
        CHECK(ints[k] <= (k < 3 ? 4 : 9));
    }
    CHECK(ind.parameterValues<double>() == std::vector<double>{4.});
}

/******************************************************************************/
TEST_CASE(
    "GGenomeBuilder: a parameter without a start value starts at the lower end",
    "[flat][builder]"
) {
    GGenomeBuilder b;
    b.addDoubles(2, Genome::bounds{-5., 5.});
    b.addDoubles(2, Genome::unbounded{.init_range = {-1., 1.}});
    b.addDoubles(2, Genome::bounds{-5., 5.}).init(4.);
    b.addDoubles(2, Genome::bounds{-5., 5.}).init(std::vector<double>{-2., 3.});
    GBuilderFormsIndividual ind(b.build());
    const std::vector<double> expected{-5., -5., -1., -1., 4., 4., -2., 3.};
    const std::vector<double> values = ind.parameterValues<double>();
    REQUIRE(values.size() == expected.size());
    for(std::size_t k = 0; k < expected.size(); ++k) {
        CHECK(std::abs(values[k] - expected[k]) < 1e-12);
    }

    // randomInit() draws every parameter inside its bounds or its init range
    ind.randomInit(activityMode::ALLPARAMETERS);
    const std::vector<double> drawn = ind.parameterValues<double>();
    for(std::size_t k = 0; k < drawn.size(); ++k) {
        const double lower = (k == 2 || k == 3) ? -1. : -5.;
        CHECK(drawn[k] >= lower);
        CHECK(drawn[k] < -lower);
    }
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: the calls of a handle may come in any order", "[flat][builder]") {
    const std::vector<double> starts{0.1, 0.2, 0.3};

    GGenomeBuilder one;
    one.addDoubles(3, Genome::bounds{-1., 1.})
        .label("x")
        .adaptionMode(adaptionMode::NEVER)
        .init(starts)
        .separateGroups();

    GGenomeBuilder other;
    other.addDoubles(3, Genome::bounds{-1., 1.})
        .separateGroups()
        .separateGroups() // a second call changes nothing
        .init(starts)
        .adaptionMode(adaptionMode::NEVER)
        .label("x");

    checkSameGenome(one, other);

    const GenomeData g = one.build();
    CHECK(g.dv == starts);
    REQUIRE(g.layout->d.groups.size() == 3);
    for(std::uint32_t k = 0; k < 3; ++k) {
        const GroupStructure<double> &group = g.layout->d.groups[k];
        CHECK(group.start == k);
        CHECK(group.len == 1);
        CHECK(g.layout->labelName(group.label_id) == "x");
        CHECK_FALSE(group.active);
    }
    CHECK(g.layout->d.active == std::vector<std::uint8_t>{0, 0, 0});
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: a handle stays usable after further add calls", "[flat][builder]") {
    GGenomeBuilder b;
    auto first = b.addDoubles(2, Genome::bounds{-1., 1.});
    auto ints = b.addInt32s(2, Genome::bounds{0, 9});
    b.addDoubles(3, Genome::bounds{-2., 2.});

    first.init(0.5).label("first").adaptionMode(adaptionMode::NEVER);
    ints.separateGroups(); // no further int32 parameters were added: allowed

    const GenomeData g = b.build();
    CHECK(g.dv == std::vector<double>{0.5, 0.5, -2., -2., -2.});
    REQUIRE(g.layout->d.groups.size() == 2);
    CHECK(g.layout->labelName(g.layout->d.groups[0].label_id) == "first");
    CHECK(g.layout->d.groups[1].label_id == -1);
    CHECK(g.layout->d.active == std::vector<std::uint8_t>{0, 0, 1, 1, 1});
    CHECK(g.layout->i.groups.size() == 2);

    // separateGroups() would change the indices of the groups added after it
    CHECK_THROWS_WITH(
        first.separateGroups(),
        Catch::Matchers::ContainsSubstring("before the next one")
    );
    CHECK(b.build().layout->sameStructure(*g.layout)); // the refused call changed nothing
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: misuse of the named forms is refused when it runs", "[flat][builder]") {
    using Catch::Matchers::ContainsSubstring;
    GGenomeBuilder b;

    SECTION("a count of zero or below") {
        CHECK_THROWS_WITH(
            b.addDoubles(0, Genome::bounds{-5., 5.}),
            ContainsSubstring("asked for 0 parameter(s)")
        );
        CHECK_THROWS_WITH(b.addInt32s(-2, Genome::bounds{0, 9}), ContainsSubstring("asked for -2"));
        CHECK_THROWS_AS(b.addBools(std::size_t{0}), Gem::Common::gem_exception);
        CHECK(b.build().layout->d.groups.empty()); // nothing was added
    }

    SECTION("an inverted range") {
        CHECK_THROWS_WITH(b.addDoubles(2, Genome::bounds{5., -5.}), ContainsSubstring("inverted"));
        CHECK_THROWS_WITH(b.addInt32(Genome::bounds{9, 0}), ContainsSubstring("inverted"));
        CHECK_THROWS_WITH(
            b.addFloats(2, Genome::unbounded{.init_range = {1.f, -1.f}}),
            ContainsSubstring("inverted")
        );
        CHECK_NOTHROW(b.addDouble(Genome::bounds{4., 4.})); // equal: a fixed parameter
    }

    SECTION("a start vector of another size") {
        auto handle = b.addDoubles(3, Genome::bounds{-5., 5.});
        CHECK_THROWS_WITH(
            handle.init(std::vector<double>{1., 2.}),
            ContainsSubstring("2 start value(s) were given for 3 parameter(s)")
        );
        CHECK_THROWS_AS(
            handle.separateGroups().init(std::vector<double>{1., 2., 3., 4.}),
            Gem::Common::gem_exception
        );
        CHECK(b.build().dv == std::vector<double>{-5., -5., -5.}); // the refused calls set nothing
    }

    SECTION("a start value outside the bounds, when the genome is set") {
        b.addDoubles(2, Genome::bounds{-1., 1.}).init(std::vector<double>{0., 1.5});
        CHECK_THROWS_AS(GBuilderFormsIndividual(b.build()), Gem::Common::gem_exception);
    }
}

/******************************************************************************/
TEST_CASE("GGenomeBuilder: misuse of the named forms does not compile", "[flat][builder]") {
    // The numbers of a range have one type, and it is double, float or int32 -- never bool
    STATIC_REQUIRE(MakesBounds<double, double>);
    STATIC_REQUIRE(MakesBounds<float, float>);
    STATIC_REQUIRE(MakesBounds<std::int32_t, std::int32_t>);
    STATIC_REQUIRE_FALSE(MakesBounds<int, double>);
    STATIC_REQUIRE_FALSE(MakesBounds<bool, bool>);
    STATIC_REQUIRE_FALSE(MakesBounds<unsigned int, unsigned int>);
    STATIC_REQUIRE_FALSE(MakesBounds<std::int64_t, std::int64_t>);
    STATIC_REQUIRE(MakesUnbounded<double>);
    STATIC_REQUIRE(MakesUnbounded<float>);
    STATIC_REQUIRE(MakesUnbounded<std::int32_t>);
    STATIC_REQUIRE_FALSE(MakesUnbounded<bool>);

    // An add call takes the range with numbers of its own type
    STATIC_REQUIRE(CallsAddDoubles<int, Genome::bounds<double>>);
    STATIC_REQUIRE(CallsAddDoubles<std::size_t, Genome::unbounded<double>>);
    STATIC_REQUIRE_FALSE(CallsAddDoubles<int, Genome::bounds<std::int32_t>>);
    STATIC_REQUIRE_FALSE(CallsAddDoubles<int, Genome::bounds<float>>);
    STATIC_REQUIRE(CallsAddFloats<int, Genome::bounds<float>>);
    STATIC_REQUIRE_FALSE(CallsAddFloats<int, Genome::bounds<double>>);
    STATIC_REQUIRE_FALSE(CallsAddFloats<int, Genome::unbounded<double>>);
    STATIC_REQUIRE(CallsAddInt32s<int, Genome::unbounded<std::int32_t>>);
    STATIC_REQUIRE_FALSE(CallsAddInt32s<int, Genome::bounds<double>>);

    // A bool parameter has no range
    STATIC_REQUIRE(CallsAddBools<int>);
    STATIC_REQUIRE_FALSE(CallsAddBools<int, Genome::bounds<std::int32_t>>);
    STATIC_REQUIRE_FALSE(CallsAddBools<int, Genome::unbounded<double>>);

    // A count is an integer: a start value written in its place is not taken for one
    STATIC_REQUIRE_FALSE(CallsAddDoubles<double, Genome::bounds<double>>);
    STATIC_REQUIRE_FALSE(CallsAddInt32s<float, Genome::bounds<std::int32_t>>);
    STATIC_REQUIRE_FALSE(CallsAddBools<double>);

    // Numbers without the name that says what they are: the shape that could be misread
    STATIC_REQUIRE_FALSE(CallsAddDoubles<int, double, double>);
    STATIC_REQUIRE_FALSE(CallsAddInt32s<int, int, int>);
    STATIC_REQUIRE_FALSE(TakesNumbersWithoutName<GGenomeBuilder>);
}
