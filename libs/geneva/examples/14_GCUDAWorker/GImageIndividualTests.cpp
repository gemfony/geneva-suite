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

#include <cmath>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <boost/json.hpp>

#include "common/GExceptions.hpp"
#include "common/GJsonIO.hpp"

// The class to be tested
#include "GImageIndividual.hpp"
#include "GMonaLisaProblem.hpp" // loadTarget()
#include "geneva/testing/GIndividualTests.hpp"

using namespace Gem::Geneva;

/******************************************************************************/
/**
 * @brief The radii of an individual made from a Config the way the factory makes it: the genome
 * structure first, then the per-object hook.
 * @param c The configuration of the individual
 * @return The radius of every triangle
 */
static std::vector<double> radiiOf(GImageIndividual::Config const &c) {
    GImageIndividual ind;
    ind.setGenome(GImageIndividual::buildGenome(c));
    GImageIndividual::applyConfig(ind, c);
    std::vector<double> radii;
    for(auto const &t : ind.getTriangleData()) {
        radii.push_back(static_cast<double>(t.radius));
    }
    return radii;
}

/******************************************************************************/

TEST_CASE("GImageIndividual: start_size sets every radius", "[examples][monalisa]") {
    for(bool const mutate_alpha : {false, true}) {
        GImageIndividual::Config c;
        c.n_triangles = 20;
        c.start_size = 0.1;
        c.mutate_alpha_channel = mutate_alpha;
        for(double const r : radiiOf(c)) {
            CHECK(std::abs(r - 0.1) < 1e-6);
        }
    }
}

TEST_CASE("GImageIndividual: a negative start_size draws the radii", "[examples][monalisa]") {
    CHECK(GImageIndividual::Config{}.start_size == -1.);

    GImageIndividual::Config c;
    c.n_triangles = 20;
    c.start_size = -1.;
    auto const radii = radiiOf(c);
    for(double const r : radii) {
        CHECK(r >= c.min_size);
        CHECK(r < c.max_size);
    }
    CHECK(std::set<double>(radii.begin(), radii.end()).size() > 1);
}

/******************************************************************************/
/**
 * @brief Writes the factory's configuration file with one value changed, the way a user edits it.
 * @param name The file name, inside a directory of the working directory (the test's build
 *        directory, so that two builds running the test at once do not share the file)
 * @param key The option to change
 * @param value The value the file is to hold for it
 * @return The path of the written file
 */
static std::filesystem::path
configWith(std::string const &name, std::string const &key, boost::json::value value) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::current_path() / "image_individual_test_configs";
    fs::create_directories(dir);
    const fs::path cfg = dir / name;
    GImageIndividualFactory(cfg).writeConfigFile("GImageIndividual test configuration");
    boost::json::value doc = Gem::Common::parseJsonFile(cfg);
    boost::json::object overrides;
    overrides[key] = std::move(value);
    Gem::Common::applyConfigOverrides(doc, overrides);
    Gem::Common::writeJsonFile(cfg, doc);
    return cfg;
}

TEST_CASE(
    "GImageIndividual: a value out of range in the configuration file is refused",
    "[examples][monalisa]"
) {
    std::vector<std::pair<std::string, boost::json::value>> const cases{
        {"n_triangles", 0},
        {"n_triangles", 1001},
        {"min_size", -0.1},
        {"start_size", 0.5},
        {"min_opaqueness", -0.1},
        {"max_opaqueness", 1.5},
        {"min_ad_prob", 0.3},
        {"ad_prob", 0.5},
        {"loc_ad_prob", 0.01},
        {"adapt_ad_prob", 2.},
        {"sigma", 5.},
        {"min_sigma", -0.1},
        {"max_sigma", 0.01},
        {"sigma_sigma", 2.},
        {"loc_sigma", 1.5},
        {"loc_min_sigma", -0.1},
        {"loc_max_sigma", 0.05},
        {"loc_sigma_sigma", 2.},
        {"bg_red", 2.}
    };
    for(auto const &[key, value] : cases) {
        INFO(key << " = " << boost::json::serialize(value));
        auto const cfg = configWith("refused.json", key, value);
        CHECK_THROWS_AS(GImageIndividualFactory(cfg).get(), Gem::Common::gem_exception);
        std::filesystem::remove(cfg);
    }
}

TEST_CASE(
    "GImageIndividual: the documented boundary values of the configuration file are accepted",
    "[examples][monalisa]"
) {
    std::vector<std::pair<std::string, boost::json::value>> const cases{
        {"bg_red", -1.},
        {"bg_green", 1.},
        {"max_size", 1.},
        {"max_opaqueness", 1.},
        {"n_triangles", 1000}
    };
    for(auto const &[key, value] : cases) {
        INFO(key << " = " << boost::json::serialize(value));
        auto const cfg = configWith("accepted.json", key, value);
        CHECK_NOTHROW(GImageIndividualFactory(cfg).get());
        std::filesystem::remove(cfg);
    }
}

/******************************************************************************/
/** @brief The triangle count of a produced individual and of its genome */
static std::pair<std::size_t, std::size_t> trianglesOf(GImageIndividualFactory &f) {
    auto const ind = f.get_as<GImageIndividual>();
    REQUIRE(ind);
    return {ind->getNTriangles(), ind->getTriangleData().size()};
}

TEST_CASE(
    "GImageIndividual: a factory pointed at another configuration file builds its genome anew",
    "[examples][monalisa]"
) {
    auto const five = configWith("five.json", "n_triangles", 5);
    auto const seven = configWith("seven.json", "n_triangles", 7);
    using counts = std::pair<std::size_t, std::size_t>;

    SECTION("setConfigFile()") {
        GImageIndividualFactory f(five);
        CHECK(trianglesOf(f) == counts{5, 5});
        f.setConfigFile(seven.string());
        CHECK(trianglesOf(f) == counts{7, 7});
    }
    SECTION("load()") {
        GImageIndividualFactory f(five);
        CHECK(trianglesOf(f) == counts{5, 5});
        f.load(std::make_shared<GImageIndividualFactory>(seven));
        CHECK(trianglesOf(f) == counts{7, 7});
    }
    SECTION("the new file is checked") {
        auto const zero = configWith("zero.json", "n_triangles", 0);
        GImageIndividualFactory f(five);
        CHECK(trianglesOf(f) == counts{5, 5});
        f.setConfigFile(zero.string());
        CHECK_THROWS_AS(f.get(), Gem::Common::gem_exception);
        std::filesystem::remove(zero);
    }
    std::filesystem::remove(five);
    std::filesystem::remove(seven);
}

/******************************************************************************/
// What only a problem class can get wrong (geneva/testing/GIndividualTests.hpp): evaluation against
// the target image of the example, copies through the archives, random start inside the bounds,
// registration.
TEST_CASE("checkIndividual -- GImageIndividual", "[examples][monalisa]") {
    Gem::Geneva::MonaLisa::loadTarget(GIMAGE_TEST_TARGET);
    GImageIndividual::Config c;
    c.n_triangles = 20;
    Gem::Geneva::Testing::checkIndividual<GImageIndividual>(
        {.n_random_inits = 10, .make_individual = [&] {
             auto ind = std::make_shared<GImageIndividual>();
             ind->setGenome(GImageIndividual::buildGenome(c));
             GImageIndividual::applyConfig(*ind, c);
             return ind;
         }}
    );
}
