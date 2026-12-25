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
 * @brief The values of the benchmark functions (GBenchmarkFunctions.hpp) by which users judge an
 * algorithm: each at its documented minimum and at a point off its symmetries, in two and five
 * dimensions, and the text form of each for a figure (GFunctionIndividual::get2DROOTFunction()). The
 * expected values were computed from the published formulas, apart from the code. A red means that
 * a function has another landscape than its name says.
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/individuals/GBenchmarkFunctions.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"

using Catch::Approx;
using Gem::Geneva::Individuals::GFunctionIndividual;
using Gem::Geneva::Individuals::SolverFunction;

namespace {

using Point = std::vector<double>;

/** A function with its values at the points below, and its documented best point, if it has one */
struct Reference {
    SolverFunction function;
    Point two;              ///< A point in two dimensions off the function's symmetries
    double value_two;       ///< The value there
    Point five;             ///< The same in five dimensions
    double value_five;      ///< The value there
    double best_coordinate; ///< Every coordinate of the best point; NaN: there is no such point
    double best_value;      ///< The best value in two dimensions
};

/** @return Every benchmark function with its values */
std::vector<Reference> references() {
    constexpr double NONE = std::numeric_limits<double>::quiet_NaN();
    const Point two{0.7, -1.3};
    const Point five{0.7, -1.3, 0.4, 1.9, -0.6};
    using enum SolverFunction;
    return {
        {PARABOLA, two, 2.18, five, 6.31, 0., 0.},
        {NOISY_PARABOLA, two, 3.112572235541688, five, 18.927731603370326, 0., 0.},
        {ROSENBROCK, two, 320.5, five, 2568.54, 1., 0.},
        {ACKLEY, two, 0.17223878355313516, five, -0.826241883249175, NONE, NONE},
        {RASTRIGIN, two, 28.360339887498945, five, 70.58050983124842, 0., 0.},
        {SCHWEFEL,
         two,
         0.3308159982439987,
         five,
         -0.20402134224597573,
         420.968746,
         -418.98288727243374},
        {SALOMON, two, 2.1367506813851933, five, 2.2483695836112223, 0., 0.},
        {NEG_PARABOLA, two, -2.18, five, -6.31, 0., 0.},
        {ACKLEY_CANONICAL, two, 5.7530624164203985, five, 5.991101095565341, 0., 0.},
        {GRIEWANK, two, 0.536725132458245, five, 0.7483421862072483, 0., 0.},
        {LEVY, two, 0.5120755468790142, five, 1.9665859910367565, 1., 0.},
        {STYBLINSKI_TANG, two, -17.3919, five, -39.58825, -2.903534, -78.3323314075428},
        {ELLIPSOID, two, 1690000.49, five, 474372.1560245353, 0., 0.},
        // Its domain is [0, pi], and its best point has different coordinates (see below)
        {MICHALEWICZ,
         {2.2, 1.5},
         -1.624269731884688,
         {2.2, 1.5, 1.3, 1.9, 1.7},
         -4.269989684871762,
         NONE,
         NONE},
        {ZAKHAROV, two, 3.89700625, five, 24.57150625, 0., 0.}
    };
}

/** @param function A function @param x A point @return The function's value there */
double valueAt(SolverFunction function, const Point &x) {
    return Gem::Geneva::Benchmarks::eval(
        static_cast<int>(function),
        x.data(),
        static_cast<int>(x.size())
    );
}

} // namespace

TEST_CASE("The benchmark functions have their documented values", "[geneva][benchmark-functions]") {
    const auto all = references();
    REQUIRE(all.size() == Gem::Common::Detail::enum_values_v<SolverFunction>.size());
    for(const auto &r : all) {
        INFO("Function: " << Gem::Common::enumName(r.function));
        CHECK(valueAt(r.function, r.two) == Approx(r.value_two).epsilon(1e-12));
        CHECK(valueAt(r.function, r.five) == Approx(r.value_five).epsilon(1e-12));
        if(not std::isnan(r.best_coordinate)) {
            const Point best(2, r.best_coordinate);
            CHECK(valueAt(r.function, best) == Approx(r.best_value).margin(1e-12).epsilon(1e-12));
            // The best value: a step to either side, and along the diagonal, is worse
            const double sign = r.function == SolverFunction::NEG_PARABOLA ? -1. : 1.;
            for(const double step : {-0.05, 0.05}) {
                CHECK(sign * valueAt(r.function, {best[0] + step, best[1]}) > sign * r.best_value);
                CHECK(sign * valueAt(r.function, {best[0], best[1] + step}) > sign * r.best_value);
                CHECK(
                    sign * valueAt(r.function, {best[0] + step, best[1] + step}) >
                    sign * r.best_value
                );
            }
        }
    }
    // The best points of Michalewicz's function that the literature gives for m = 10
    CHECK(
        valueAt(SolverFunction::MICHALEWICZ, {2.20290552, std::numbers::pi / 2}) ==
        Approx(-1.8013034).epsilon(1e-7)
    );
    CHECK(
        valueAt(SolverFunction::MICHALEWICZ, {2.202906, 1.570796, 1.284992, 1.923058, 1.720470}) ==
        Approx(-4.687658).epsilon(1e-6)
    );
}

// The figures of the documentation and of the examples draw a function from this text. The text is
// a formula in ROOT's words; with those words defined and "^" replaced it is C++, and a program
// made of all of them, built by the compiler of this build, gives their values.
TEST_CASE(
    "The text form of each benchmark function is the function",
    "[geneva][benchmark-functions]"
) {
    // "^2" becomes a call: an operand of "^" is a name or a parenthesis, an exponent one digit
    const auto as_cpp = [](std::string text) {
        for(auto at = text.find('^'); at != std::string::npos; at = text.find('^')) {
            std::size_t begin = at - 1;
            if(text[begin] == ')') {
                for(int depth = 1; depth > 0;) {
                    --begin;
                    depth += text[begin] == ')' ? 1 : 0;
                    depth -= text[begin] == '(' ? 1 : 0;
                }
                while(begin > 0 && std::isalpha(static_cast<unsigned char>(text[begin - 1])) != 0) {
                    --begin; // the name of the function called
                }
            }
            text = std::format(
                "{}pow({},{}){}",
                text.substr(0, begin),
                text.substr(begin, at - begin),
                text[at + 1],
                text.substr(at + 2)
            );
        }
        return text;
    };

    const auto dir = Gem::Common::Testing::scratchDirectory("benchmark-function-texts");
    const auto all = references();
    {
        std::ofstream program(dir / "texts.cpp");
        program << "#include <cmath>\n#include <cstdio>\nusing namespace std;\n"
                << "const double pi = acos(-1.);\n"
                << "int main() {\n";
        for(const auto &r : all) {
            program << "    { const double x = " << r.two[0] << ", y = " << r.two[1]
                    << R"(; printf("%.17g\n", )"
                    << as_cpp(GFunctionIndividual::get2DROOTFunction(r.function)) << "); }\n";
        }
        program << "}\n";
    }
    const std::string command = std::string("cd \"") + dir.string() + "\" && \"" +
                                GENEVA_TEST_CXX_COMPILER +
                                "\" -std=c++17 texts.cpp -o texts > log.txt 2>&1 && ./texts > "
                                "values.txt";
    // NOLINTNEXTLINE(bugprone-command-processor,concurrency-mt-unsafe): the build's own compiler, called while no other thread of the test runs
    const int status = std::system(command.c_str());
    INFO(Gem::Common::loadTextDataFromFile(dir / "log.txt"));
    REQUIRE(status == 0);
    const auto values =
        Gem::Common::parseNumbers<double>(Gem::Common::loadTextDataFromFile(dir / "values.txt"));
    REQUIRE(values.has_value());
    REQUIRE(values.value().size() == all.size());
    for(std::size_t i = 0; i < all.size(); ++i) {
        INFO("Function: " << Gem::Common::enumName(all[i].function));
        CHECK(values.value()[i] == Approx(all[i].value_two).epsilon(1e-12));
    }
    std::filesystem::remove_all(dir);
}
