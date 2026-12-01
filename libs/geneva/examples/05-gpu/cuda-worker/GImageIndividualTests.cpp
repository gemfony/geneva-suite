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

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <boost/json.hpp>

#include "common/GCommonHelperFunctions.hpp"
#include "common/GExceptions.hpp"
#include "common/GFileExchangeRun.hpp"
#include "common/GJsonIO.hpp"
#include "courtier/gpu/GGPUBackendFactory.hpp"
#include "courtier/gpu/GGPUDeviceBackendI.hpp"
#include "geneva/individuals/GMetaOptimizerProgramIndividual.hpp"

// The class to be tested
#include "GImageIndividual.hpp"
#include "GMonaLisaGPUMarshaller.hpp"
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
        {"sigma_sigma", "auto"},
        {"loc_sigma_sigma", 1.},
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

/******************************************************************************/
/**
 * @brief The value a configuration file holds for a key.
 * @param doc The file, in the form GParserBuilder writes
 * @param key The path of the key, a/b
 * @return The "value" member of the key, or null if the file does not hold the key
 */
static boost::json::value valueAt(boost::json::value const &doc, std::string const &key) {
    boost::json::value const *v = &doc;
    for(auto const &part : Gem::Common::splitString(key, "/")) {
        v = v->is_object() ? v->as_object().if_contains(part) : nullptr;
        if(v == nullptr) {
            return nullptr;
        }
    }
    auto const *value = v->is_object() ? v->as_object().if_contains("value") : nullptr;
    return value != nullptr ? *value : boost::json::value(nullptr);
}

// The meta-optimization's tuning description (meta-optimization/, README "Meta-optimization"),
// as the build writes it for the build tree: what every sub-run of it would be given. A knob key
// the program does not know, or a combination of knob values GImageIndividual refuses, would
// otherwise only show at the first run on the GPU.
TEST_CASE(
    "The meta-optimization's sub-runs write no images and no checkpoints and every knob reaches "
    "the program",
    "[examples][monalisa]"
) {
    namespace fs = std::filesystem;
    Gem::Common::GRunDirectory const dir(fs::current_path(), "meta-tuning-test");
    {
        std::ofstream out(dir.path() / "GMetaOptimizerProgramIndividual.json");
        out << R"({ "tuning_file": { "value": ")" << GIMAGE_TEST_TUNING
            << R"(" }, "run_directory": { "value": ")" << (dir.path() / "runs").string()
            << R"(" } })";
    }
    Individuals::GMetaOptimizerProgramIndividualFactory factory(
        dir.path() / "GMetaOptimizerProgramIndividual.json"
    );
    auto const tuning = Gem::Common::parseJsonFile(GIMAGE_TEST_TUNING);
    auto const &budget = tuning.as_object().at("budget").as_object();
    OA::GMetaBudget const schedule{
        .start = budget.at("start").to_number<double>(),
        .factor = budget.at("factor").to_number<double>(),
        .cap = budget.at("cap").to_number<std::uint32_t>()
    };

    // A floor (min_X) lies below every value its knob X may take, also at the corners of the ranges,
    // which random candidates rarely reach
    std::map<std::string, std::pair<double, double>> ranges;
    for(auto const &knob : tuning.as_object().at("knobs").as_array()) {
        ranges[std::string(knob.at("key").as_string())] = {
            knob.at("lower").to_number<double>(),
            knob.at("upper").to_number<double>()
        };
    }
    for(auto const &[key, range] : ranges) {
        if(auto const pos = key.find("min_"); pos != std::string::npos) {
            std::string bounded = key;
            bounded.erase(pos, 4);
            INFO(key << " bounds " << bounded);
            REQUIRE(ranges.contains(bounded));
            CHECK(range.second <= ranges[bounded].first);
        }
    }

    // The population size is fixed, not searched
    CHECK_FALSE(ranges.contains("population/size"));
    // The adaption rates of both groups are searched as given numbers; learning_rate_c, which acts
    // only on rates the EA computes itself, would be a dimension without effect
    CHECK(ranges.contains("sigma_sigma"));
    CHECK(ranges.contains("loc_sigma_sigma"));
    CHECK_FALSE(ranges.contains("learning_rate_c"));

    for(int candidate = 0; candidate < 10; ++candidate) {
        auto const ind = factory.get_as<Individuals::GMetaOptimizerProgramIndividual>();
        if(candidate > 0) { // the first one holds the start values
            ind->randomInit(activityMode::ALLPARAMETERS);
        }
        for(std::uint32_t const g : {0U, 4U, 11U, 30U}) {
            INFO("candidate " << candidate << ", meta-iteration " << g << ":\n" << ind->print());
            std::map<std::string, boost::json::value> files;
            fs::path const config =
                dir.path() / ("c" + std::to_string(candidate) + "-" + std::to_string(g)) / "config";
            fs::create_directories(config);
            for(auto const &[path, content] : ind->configFiles(g)) {
                files[path.filename().string()] = Gem::Common::parseJsonString(content);
                std::ofstream(config / path.filename()) << content;
            }

            auto const &ea = files["GEvolutionaryAlgorithm.json"];
            CHECK(valueAt(files["GImageGeneral.json"], "log_images") == boost::json::value(false));
            CHECK(valueAt(ea, "cp_interval").to_number<std::int64_t>() == 0);
            CHECK(valueAt(ea, "max_stall_iterations").to_number<std::int64_t>() == 0);
            // The budget is in iterations and reaches every sub-run; no limit on evaluations
            // ends a run before it
            CHECK(
                valueAt(ea, "max_iterations").to_number<std::int64_t>() == schedule.iterations(g)
            );
            CHECK(valueAt(ea, "max_evaluations").to_number<std::int64_t>() == 0);
            // Every sub-run has the same step control, whatever its base file says
            CHECK(valueAt(ea, "step_control") == boost::json::value("SELF_ADAPT"));
            for(auto const &[label, value] : ind->knobs()) {
                auto const colon = label.find(':');
                auto const held = valueAt(files[label.substr(0, colon)], label.substr(colon + 1));
                INFO(label);
                REQUIRE(held.is_number());
                CHECK(std::abs(held.to_number<double>() - value) <= 1e-9 * std::abs(value));
            }
            // The fixed population fits one GPU wave (768 candidates at 300 triangles, README)
            CHECK(valueAt(ea, "population/size").to_number<std::int64_t>() == 768);
            // GImageIndividual accepts the combination (ad_prob within its floor, ...)
            CHECK_NOTHROW(GImageIndividualFactory(config / "GImageIndividual.json").get());
        }
    }
}

/******************************************************************************/
// The kernel's cache of the triangles is sized at launch for the triangles in use
// (GMonaLisaGPUMarshaller::sharedMemoryPerBlock()). The device scores what the CPU scores (the float
// kernel within the precision of its fast sine and cosine and of its sum of per-thread parts), with
// the cache and without it (a launch whose cache is too small for the triangles takes the uncached
// path). Registered only where this host has a CUDA device.
TEST_CASE("The GPU kernel scores an individual as the CPU does", "[examples][monalisa][gpu]") {
    namespace GPU = Gem::Courtier::GPU;
    // A canvas of its own, wider than high, so that a swap of the axes would show; small enough
    // for the CPU reference to take no time
    auto &canvas = Gem::Geneva::MonaLisa::mutableTarget();
    canvas.width = 120;
    canvas.height = 90;
    canvas.rgb.resize(std::size_t{120} * 90 * 3);
    for(std::size_t i = 0; i < canvas.rgb.size(); ++i) {
        canvas.rgb[i] = static_cast<gimage_fp_t>((i * 37 % 101) / 100.);
    }

    MonaLisa::GMonaLisaGPUMarshaller const marshaller;
    auto backend = GPU::makeBackend<gimage_fp_t>(GPU::BackendKind::CUDA);
    GPU::KernelSpec spec;
    spec.path = GIMAGE_TEST_KERNEL;
    spec.launch.block_x = static_cast<unsigned int>(marshaller.parallelWorkPerItem());
    backend->initialize(spec);
    auto const pconst = marshaller.problemConstants();

    // The float kernel's corners come from __cosf/__sinf, which shifts a few edge pixels
    constexpr double PARITY = std::is_same_v<gimage_fp_t, float> ? 1e-4 : 1e-9;
    constexpr int N_ITEMS = 4;
    for(std::size_t const n_triangles : {1UL, 300UL, 1000UL}) {
        GImageIndividual::Config c;
        c.n_triangles = n_triangles;
        c.mutate_alpha_channel = true; // the blending of every triangle with its own alpha
        std::vector<gimage_fp_t> params;
        std::vector<double> cpu;
        for(int i = 0; i < N_ITEMS; ++i) {
            GImageIndividual ind;
            ind.setGenome(GImageIndividual::buildGenome(c));
            GImageIndividual::applyConfig(ind, c);
            auto const values = ind.parameterValues<gimage_fp_t>();
            cpu.push_back(
                MonaLisa::scoreAgainstTarget(values.data(), static_cast<int>(values.size()))
            );
            params.insert(params.end(), values.begin(), values.end());
        }
        std::size_t const dim = params.size() / N_ITEMS;
        std::size_t const cache = marshaller.sharedMemoryPerBlock(dim);
        CHECK(cache == n_triangles * (std::is_same_v<gimage_fp_t, float> ? 36 : 48));

        for(std::size_t const shared : {cache, cache / 2, std::size_t{0}}) {
            std::vector<gimage_fp_t> gpu(N_ITEMS);
            backend->evaluate(
                params.data(),
                N_ITEMS,
                static_cast<int>(dim),
                pconst.data(),
                pconst.size(),
                gpu.data(),
                marshaller.parallelWorkPerItem(),
                shared
            );
            for(int i = 0; i < N_ITEMS; ++i) {
                double const deviation =
                    std::abs(static_cast<double>(gpu[i]) - cpu[i]) / std::max(cpu[i], 1.);
                INFO(
                    n_triangles << " triangles, " << shared << " bytes of cache, item " << i
                                << ": gpu " << gpu[i] << ", cpu " << cpu[i]
                );
                CHECK(deviation <= PARITY);
            }
        }
    }
}
