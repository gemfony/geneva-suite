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
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <boost/json.hpp>

#include "common/GCommonHelperFunctions.hpp"
#include "common/GExceptions.hpp"
#include "common/GFileExchangeRun.hpp"
#include "common/GJsonIO.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/batch/GCUDABackendT.hpp"
#include "geneva/individuals/GMetaOptimizerProgramIndividual.hpp"
#include "geneva/oa/GAdaptionRules.hpp"

// The class to be tested
#include "GImageIndividual.hpp"
#include "GImageMonitor.hpp" // the start population
#include "GMonaLisaFlip.hpp"
#include "GMonaLisaGPUMarshaller.hpp"
#include "GMonaLisaProblem.hpp" // loadTarget()
#include "geneva/testing/GBatchParityTests.hpp"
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

TEST_CASE("GImageIndividual: start_radius sets every radius", "[examples][monalisa]") {
    for(bool const mutate_alpha : {false, true}) {
        GImageIndividual::Config c;
        c.n_triangles = 20;
        c.start_radius = 0.1;
        c.mutate_alpha_channel = mutate_alpha;
        for(double const r : radiiOf(c)) {
            CHECK(std::abs(r - 0.1) < 1e-6);
        }
    }
}

TEST_CASE("GImageIndividual: a negative start_radius draws the radii", "[examples][monalisa]") {
    CHECK(GImageIndividual::Config{}.start_radius == -1.);

    GImageIndividual::Config c;
    c.n_triangles = 20;
    c.start_radius = -1.;
    auto const radii = radiiOf(c);
    for(double const r : radii) {
        CHECK(r >= c.min_radius);
        CHECK(r < c.max_radius);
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
    namespace Fs = std::filesystem;
    const Fs::path dir = Fs::current_path() / "image_individual_test_configs";
    Fs::create_directories(dir);
    const Fs::path cfg = dir / name;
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
        {"n_triangles", 501},
        {"min_radius", -0.1},
        {"start_radius", 0.5},
        {"min_opaqueness", -0.1},
        {"max_opaqueness", 1.5},
        {"bg_red", 2.}
    };
    for(auto const &[key, value] : cases) {
        INFO(key << " = " << boost::json::serialize(value));
        auto const cfg = configWith("refused.json", key, value);
        CHECK_THROWS_AS(GImageIndividualFactory(cfg).get(), Gem::Common::GException);
        std::filesystem::remove(cfg);
    }
}

TEST_CASE(
    "GImageIndividual: a key of an earlier version is refused with its name now",
    "[examples][monalisa]"
) {
    auto const file = Gem::Common::Testing::scratchPath("former.json");
    for(std::string const which : {"min", "max", "start"}) {
        std::ofstream(file) << R"({ ")" << which << R"(_size": { "value": 0.1 } })";
        CHECK_THROWS_WITH(
            GImageIndividualFactory(file).get(),
            Catch::Matchers::ContainsSubstring("is called \"" + which + "_radius\" now")
        );
        std::filesystem::remove(file);
    }
}

TEST_CASE(
    "GImageIndividual: the documented boundary values of the configuration file are accepted",
    "[examples][monalisa]"
) {
    std::vector<std::pair<std::string, boost::json::value>> const cases{
        {"bg_red", -1.},
        {"bg_green", 1.},
        {"max_radius", 1.},
        {"max_opaqueness", 1.},
        {"n_triangles", 500}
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
    return {ind->nTriangles(), ind->getTriangleData().size()};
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
        f.setConfigFile(seven);
        CHECK(trianglesOf(f) == counts{7, 7});
    }
    SECTION("load()") {
        GImageIndividualFactory f(five);
        CHECK(trianglesOf(f) == counts{5, 5});
        f.load(GImageIndividualFactory(seven));
        CHECK(trianglesOf(f) == counts{7, 7});
    }
    SECTION("the new file is checked") {
        auto const zero = configWith("zero.json", "n_triangles", 0);
        GImageIndividualFactory f(five);
        CHECK(trianglesOf(f) == counts{5, 5});
        f.setConfigFile(zero);
        CHECK_THROWS_AS(f.get(), Gem::Common::GException);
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
             auto ind = std::make_unique<GImageIndividual>();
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
    namespace Fs = std::filesystem;
    Gem::Common::GRunDirectory const dir(Fs::current_path(), "meta-tuning-test");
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
    CHECK(ranges.contains("labels/main/sigma_sigma"));
    CHECK(ranges.contains("labels/loc/sigma_sigma"));
    CHECK_FALSE(ranges.contains("learning_rate_c"));

    for(int candidate = 0; candidate < 10; ++candidate) {
        auto const ind = factory.get_as<Individuals::GMetaOptimizerProgramIndividual>();
        if(candidate > 0) { // the first one holds the start values
            ind->randomInit(ActivityMode::ALL);
        }
        for(std::uint32_t const g : {0U, 4U, 11U, 30U}) {
            INFO("candidate " << candidate << ", meta-iteration " << g << ":\n" << ind->print());
            std::map<std::string, boost::json::value> files;
            Fs::path const config =
                dir.path() / ("c" + std::to_string(candidate) + "-" + std::to_string(g)) / "config";
            Fs::create_directories(config);
            for(auto const &[path, content] : ind->configFiles(g)) {
                files[path.filename().string()] = Gem::Common::parseJsonString(content);
                std::ofstream(config / path.filename()) << content;
            }

            auto const &ea = files["GEvolutionaryAlgorithm.json"];
            CHECK(valueAt(files["GImageGeneral.json"], "log_images") == boost::json::value(false));
            CHECK(valueAt(ea, "checkpoint/interval").to_number<std::int64_t>() == 0);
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
            // GImageIndividual accepts its file, and the adaption file reads and fits its genome
            CHECK_NOTHROW(GImageIndividualFactory(config / "GImageIndividual.json").get());
            CHECK_NOTHROW(
                OA::GAdaptionRules(config / "GImageAdaption.json")
                    .resolve(*GImageIndividualFactory(config / "GImageIndividual.json").get())
            );
        }
    }
}

/******************************************************************************/
// The renderer (GMonaLisaProblem.hpp) and the kernel (kernels/monalisa_eval.cu) take the same
// steps: per tile the list of the triangles whose circumcircle can touch it, per pixel the circle
// test, the edge test and the blend, and the sum in fixed parts joined in a fixed tree.

namespace {

/** @brief A canvas of its own for the renderer tests: width, height and a target pattern. */
struct Canvas {
    int width;
    int height;
    std::vector<float> rgb;
};

/** @brief A @p width x @p height canvas with a fixed pattern in [0,1]. */
Canvas canvasOf(int width, int height) {
    Canvas c{
        .width = width,
        .height = height,
        .rgb = std::vector<float>(
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3
        )
    };
    for(std::size_t i = 0; i < c.rgb.size(); ++i) {
        c.rgb[i] = static_cast<float>((i * 37 % 101) / 100.);
    }
    return c;
}

/**
 * @brief @p n genomes of @p n_triangles triangles as the factory makes them (each blended with
 * its own alpha), as floats.
 */
std::vector<std::vector<float>> randomGenomes(std::size_t n_triangles, int n) {
    GImageIndividual::Config c;
    c.n_triangles = n_triangles;
    c.mutate_alpha_channel = true;
    std::vector<std::vector<float>> genomes;
    for(int i = 0; i < n; ++i) {
        GImageIndividual ind;
        ind.setGenome(GImageIndividual::buildGenome(c));
        GImageIndividual::applyConfig(ind, c);
        auto const values = ind.parameterValues<gimage_fp_t>();
        genomes.emplace_back(values.begin(), values.end());
    }
    return genomes;
}

/**
 * @brief A genome of triangles that cross the borders of the tiles and the edges of the image: the
 * centres on tile corners, tile edges, the image's edges and corners, radii from below a pixel to
 * beyond a tile.
 */
std::vector<float> borderGenome(int width, int height) {
    using MonaLisa::TILE;
    std::vector<std::pair<double, double>> centres; // in pixels
    for(int y = 0; y <= height; y += TILE) {
        for(int x = 0; x <= width; x += TILE) {
            centres.emplace_back(x, y);       // a tile corner
            centres.emplace_back(x + 7.3, y); // on a horizontal tile edge
            centres.emplace_back(x, y + 0.5); // on a vertical tile edge, a pixel centre high
        }
    }
    centres.emplace_back(width, height / 2.); // the image's right and lower edges
    centres.emplace_back(width / 2., height);
    centres.emplace_back(width, height);
    const double scale = std::min(width, height);
    const std::vector<double> radii{0.4, 1., 2.5, 8., 15.5, 16., 23., 40.}; // in pixels
    std::vector<float> g;
    int i = 0;
    for(auto const &[cx, cy] : centres) {
        const double radius = radii[static_cast<std::size_t>(i) % radii.size()];
        const double turn = (i % 7) / 7.;
        for(double const v :
            {cx / width,
             cy / height,
             std::min(radius / scale, 1.),
             turn,
             std::fmod(turn + 0.31, 1.),
             std::fmod(turn + 0.64, 1.),
             (i % 5) / 4.,
             (i % 3) / 2.,
             (i % 4) / 3.,
             0.2 + (i % 6) / 10.}) {
            g.push_back(static_cast<float>(v));
        }
        ++i;
    }
    for(double const bg : {0.1, 0.5, 0.9}) {
        g.push_back(static_cast<float>(bg));
    }
    return g;
}

/**
 * @brief The colours of a loop over all pixels and all triangles, without tiles: the circle
 * test, the edge test and the blend, in genome order.
 */
std::vector<float> referenceColours(std::vector<float> const &g, int width, int height) {
    const std::size_t n_triangles = (g.size() - 3) / 10;
    std::vector<float> rgb;
    for(int y = 0; y < height; ++y) {
        for(int x = 0; x < width; ++x) {
            const float px = static_cast<float>(x) + 0.5f;
            const float py = static_cast<float>(y) + 0.5f;
            float r = g[10 * n_triangles];
            float gr = g[10 * n_triangles + 1];
            float b = g[10 * n_triangles + 2];
            for(std::size_t t = 0; t < n_triangles; ++t) {
                const float *tri = g.data() + 10 * t;
                const auto corners = MonaLisa::cornersOf(tri, width, height);
                if(MonaLisa::insideCircle(px, py, MonaLisa::circleOf(tri, width, height)) &&
                   MonaLisa::insideTriangle(px, py, corners.data())) {
                    MonaLisa::blend(r, gr, b, tri);
                }
            }
            rgb.insert(rgb.end(), {r, gr, b});
        }
    }
    return rgb;
}

/** @brief The colours of the tiled renderer, in the order of referenceColours(). */
std::vector<float> tiledColours(std::vector<float> const &g, int width, int height) {
    std::vector<float> rgb(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3);
    MonaLisa::RenderScratch<float> scratch;
    MonaLisa::renderTiles(
        g.data(),
        static_cast<int>(g.size()),
        width,
        height,
        scratch,
        [&](int x, int y, int, float r, float gr, float b) {
            const std::size_t idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                     static_cast<std::size_t>(x)) *
                                    3;
            rgb[idx] = r;
            rgb[idx + 1] = gr;
            rgb[idx + 2] = b;
        }
    );
    return rgb;
}

/** @brief The score of the colours @p rgb against @p canvas with the renderer's parts and tree. */
// NOLINTNEXTLINE(readability-function-size) -- the renderer's order of the sum exactly (tile, pixel, channel into the part of the pixel), so the result can be compared bit for bit
float scoreOfColours(std::vector<float> const &rgb, Canvas const &canvas) {
    std::array<float, MonaLisa::TILE_PARTS> parts{};
    for(int y0 = 0; y0 < canvas.height; y0 += MonaLisa::TILE) {
        for(int x0 = 0; x0 < canvas.width; x0 += MonaLisa::TILE) {
            for(int k = 0; k < MonaLisa::TILE_PARTS; ++k) {
                const int x = x0 + k % MonaLisa::TILE;
                const int y = y0 + k / MonaLisa::TILE;
                if(x < canvas.width && y < canvas.height) {
                    const std::size_t idx =
                        (static_cast<std::size_t>(y) * static_cast<std::size_t>(canvas.width) +
                         static_cast<std::size_t>(x)) *
                        3;
                    for(std::size_t ch = 0; ch < 3; ++ch) {
                        parts[static_cast<std::size_t>(k)] +=
                            MonaLisa::deviation(canvas.rgb[idx + ch], rgb[idx + ch]);
                    }
                }
            }
        }
    }
    return static_cast<float>(MonaLisa::joinParts(parts));
}

void checkTiledEqualsReference() {
    for(auto const &[width, height] :
        std::vector<std::pair<int, int>>{{120, 90}, {37, 23}, {16, 16}, {17, 33}, {5, 3}}) {
        auto const canvas = canvasOf(width, height);
        std::vector<std::vector<float>> genomes{borderGenome(width, height)};
        for(std::size_t const n_triangles : {1UL, 300UL, 500UL}) {
            for(auto &g : randomGenomes(n_triangles, 2)) {
                genomes.push_back(std::move(g));
            }
        }
        for(auto const &g : genomes) {
            INFO(width << " x " << height << ", " << (g.size() - 3) / 10 << " triangles");
            auto const reference = referenceColours(g, width, height);
            // Bit for bit: the lists hold every triangle the circle test of a pixel accepts, in order
            CHECK(tiledColours(g, width, height) == reference);
            MonaLisa::RenderScratch<float> scratch;
            CHECK(
                MonaLisa::score(
                    g.data(),
                    static_cast<int>(g.size()),
                    width,
                    height,
                    canvas.rgb.data(),
                    scratch
                ) == scoreOfColours(reference, canvas)
            );
        }
    }
}

void checkTileTestConservative() {
    using MonaLisa::TILE;
    constexpr int W = 70;
    constexpr int H = 50;
    std::mt19937 engine(std::random_device{}());
    std::uniform_real_distribution<double> position(-30., 100.);
    std::uniform_real_distribution<double> radius(0., 40.);
    std::uniform_int_distribution<int> pixel(0, W);
    std::vector<MonaLisa::Circle<float>> circles;
    for(int i = 0; i < 4000; ++i) {
        const auto r = static_cast<float>(radius(engine));
        circles.push_back(
            {.cx = static_cast<float>(position(engine)),
             .cy = static_cast<float>(position(engine)),
             .r2 = r * r}
        );
        // A circle through pixel centres: its centre on a pixel centre, an integer radius
        const auto n = static_cast<float>(i % 25);
        circles.push_back(
            {.cx = static_cast<float>(pixel(engine)) + 0.5f,
             .cy = static_cast<float>(pixel(engine) % H) + 0.5f,
             .r2 = n * n}
        );
    }
    int touching = 0;
    for(auto const &c : circles) {
        for(int y0 = 0; y0 < H; y0 += TILE) {
            for(int x0 = 0; x0 < W; x0 += TILE) {
                bool accepted = false;
                for(int k = 0; k < MonaLisa::TILE_PARTS; ++k) {
                    const int column = k % TILE;
                    const int row = k / TILE;
                    accepted = accepted || MonaLisa::insideCircle(
                                               static_cast<float>(x0 + column) + 0.5f,
                                               static_cast<float>(y0 + row) + 0.5f,
                                               c
                                           );
                }
                if(accepted) {
                    ++touching;
                    INFO(
                        "circle " << c.cx << ", " << c.cy << ", r^2 " << c.r2 << ", tile " << x0
                                  << ", " << y0
                    );
                    REQUIRE(MonaLisa::circleTouchesTile(x0, y0, c));
                }
            }
        }
    }
    CHECK(touching > 1000);
}

} // namespace

TEST_CASE(
    "The tiled renderer colours every pixel as a loop over all triangles does",
    "[examples][monalisa]"
) {
    checkTiledEqualsReference();
}

TEST_CASE(
    "The tile test never drops a circle that the pixel test accepts for a pixel of the tile",
    "[examples][monalisa]"
) {
    checkTileTestConservative();
}

TEST_CASE("The parts of the sum are joined in a fixed tree", "[examples][monalisa]") {
    std::array<float, MonaLisa::TILE_PARTS> parts{};
    for(std::size_t k = 0; k < parts.size(); ++k) {
        parts[k] = static_cast<float>(k);
    }
    CHECK(MonaLisa::joinParts(parts) == 255. * 256. / 2.);
    // Values whose sum depends on the order of the additions: in order, 1 + 2^53 + 1 is 2^53 in
    // double (each 1 is lost); the tree adds part 0 and part 16 first, so that the two 1s meet
    parts.fill(0.f);
    parts[0] = 1.f;
    parts[1] = 9007199254740992.f; // 2^53
    parts[16] = 1.f;
    CHECK(MonaLisa::joinParts(parts) == 9007199254740994.);
}

/******************************************************************************/
// The kernel on the device. Registered only where this host has a CUDA device.

namespace {

/** @brief The launch geometry a test asks of the kernel; set before each launch */
class GLaunchNeeds final : public Gem::Courtier::Batch::GCUDAKernelNeedsI {
public:
    [[nodiscard]] int parallelWorkPerItem() const override {
        return threads;
    }
    [[nodiscard]] std::size_t sharedMemoryPerBlock(std::size_t /*dim*/) const override {
        return shared;
    }
    [[nodiscard]] std::size_t scratchBytesPerItem(std::size_t /*dim*/) const override {
        return scratch;
    }

    int threads = 1;         ///< The threads of an item
    std::size_t shared = 0;  ///< The shared memory of a block, in bytes
    std::size_t scratch = 0; ///< The device memory of an item, in bytes
};

/** @brief The kernel for a fitness measure, compiled once, run on a canvas. */
class GKernel {
public:
    /**
     * @param block_x The block size the configuration sets (for one thread per item only)
     * @param measure The fitness measure the kernel is compiled for
     */
    explicit GKernel(
        unsigned int block_x = MonaLisa::TILE_PARTS,
        MonaLisa::FitnessMeasure measure = MonaLisa::FitnessMeasure::PIXEL
    )
      : measure_(measure) {
        backend_.acquireKernel(
            Gem::Courtier::Batch::KernelSpec{
                .path = GIMAGE_TEST_KERNEL,
                .block_x = block_x,
                .definitions =
                    {"MONALISA_FITNESS_MEASURE=" + std::to_string(std::to_underlying(measure))}
            },
            needs_
        );
    }

    /** @brief The kernel compiled for @p measure, with the configuration's block size of an item */
    explicit GKernel(MonaLisa::FitnessMeasure measure)
      : GKernel(MonaLisa::TILE_PARTS, measure) { /* nothing */
    }

    /**
     * @brief The scores of the genomes @p genomes (all of one size) against @p canvas, with
     * @p shared bytes of shared memory per block and @p threads threads per item; the problem
     * constants in the layout of @p blob_measure (by default the kernel's measure), as the
     * marshaller packs them; @p scratch bytes of device memory per item (by default what the
     * marshaller asks for); the container table @p table in front of them (by default the
     * triangles, then the background).
     */
    std::vector<float> evaluate(
        std::vector<std::vector<float>> const &genomes,
        Canvas const &canvas,
        std::size_t shared,
        int threads = MonaLisa::TILE_PARTS,
        std::optional<MonaLisa::FitnessMeasure> blob_measure = std::nullopt,
        std::optional<std::size_t> scratch = std::nullopt,
        const std::optional<std::vector<float>> &table = std::nullopt
    ) {
        auto const layout = blob_measure.value_or(measure_);
        const auto dim = static_cast<float>(genomes.front().size());
        auto const bytes = MonaLisa::GMonaLisaGPUMarshaller::problemConstantsOf(
            MonaLisa::targetOf(canvas.width, canvas.height, canvas.rgb, layout),
            table.value_or(std::vector<float>{2.f, 0.f, dim - 3.f, dim - 3.f, 3.f})
        );
        std::vector<float> params;
        for(auto const &g : genomes) {
            params.insert(params.end(), g.begin(), g.end());
        }
        std::vector<float> scores(genomes.size());
        std::vector<std::string> failures(genomes.size());
        needs_.threads = threads;
        needs_.shared = shared;
        needs_.scratch = scratch.value_or(
            MonaLisa::GMonaLisaGPUMarshaller::kernelScratchBytes(
                canvas.width,
                canvas.height,
                measure_
            )
        );
        backend_.evaluate(
            Gem::Courtier::Batch::BatchView<float>{
                .parameters = params,
                .n_items = genomes.size(),
                .dim = genomes.front().size(),
                .constants = bytes,
                .results = scores,
                .n_results = 1,
                .failures = failures
            }
        );
        return scores;
    }

private:
    GLaunchNeeds needs_; ///< The geometry of the next launch; the backend observes it
    Gem::Courtier::Batch::GCUDABackendT<float> backend_;
    MonaLisa::FitnessMeasure measure_;
};

/** @brief The shared memory the kernel for @p measure needs for genomes of @p dim scalars. */
std::size_t
sharedFor(std::size_t dim, MonaLisa::FitnessMeasure measure = MonaLisa::FitnessMeasure::PIXEL) {
    return MonaLisa::GMonaLisaGPUMarshaller::kernelSharedBytes((dim - 3) / 10, measure);
}

/** @brief The CPU score of the genome @p g against @p canvas with the fitness measure @p measure */
double
cpuScore(std::vector<float> const &g, Canvas const &canvas, MonaLisa::FitnessMeasure measure) {
    MonaLisa::RenderScratch<float> scratch;
    return MonaLisa::scoreOf(
        MonaLisa::targetOf(canvas.width, canvas.height, canvas.rgb, measure),
        g.data(),
        static_cast<int>(g.size()),
        scratch
    );
}

/**
 * @brief The genome @p g with every triangle made transparent (alpha 0) whose circle test or edge
 * test is close to undecided at a pixel centre of a @p width x @p height canvas.
 *
 * The CPU and the GPU differ in the rounding of single operations (a fused multiply-add, the last
 * bit of a sine): enough to move a pixel centre that lies on an edge to the other side of it, but
 * far less than the margin used here (1e-4 of the size of the terms of a test, in double). The
 * triangles left therefore colour every pixel alike on both sides, and a transparent triangle
 * changes no colour (it blends as (1 - 0) * colour + 0 * its colour, exactly), so the scores of the
 * two sides differ only in the rounding of the sums.
 */
std::vector<float> unambiguous(std::vector<float> g, int width, int height) {
    constexpr double MARGIN = 1e-4;
    const std::size_t n_triangles = (g.size() - 3) / 10;
    for(std::size_t t = 0; t < n_triangles; ++t) {
        std::array<double, 10> tri{};
        std::copy_n(g.begin() + static_cast<std::ptrdiff_t>(10 * t), 10, tri.begin());
        const auto circle = MonaLisa::circleOf(tri.data(), width, height);
        const auto c = MonaLisa::cornersOf(tri.data(), width, height);
        const double r = std::sqrt(circle.r2);
        const auto close = [&](int x, int y) {
            const double px = x + 0.5;
            const double py = y + 0.5;
            const double dx = px - circle.cx;
            const double dy = py - circle.cy;
            const double d2 = dx * dx + dy * dy;
            if(std::abs(d2 - circle.r2) <= MARGIN * (d2 + circle.r2 + 1.)) {
                return true;
            }
            if(d2 > circle.r2) {
                return false; // the edge test is not reached
            }
            for(std::size_t k = 0; k < 3; ++k) {
                const double xa = c[2 * k];
                const double ya = c[2 * k + 1];
                const double xb = c[(2 * k + 2) % 6];
                const double yb = c[(2 * k + 3) % 6];
                const double s =
                    std::abs(px - xb) + std::abs(py - yb) + std::abs(xa - xb) + std::abs(ya - yb);
                if(std::abs((px - xb) * (ya - yb) - (py - yb) * (xa - xb)) <=
                   MARGIN * (s * s + s)) {
                    return true;
                }
            }
            return false;
        };
        bool ambiguous = false;
        for(int y = std::max(0, static_cast<int>(circle.cy - r) - 1);
            y < std::min(height, static_cast<int>(circle.cy + r) + 2) && not ambiguous;
            ++y) {
            for(int x = std::max(0, static_cast<int>(circle.cx - r) - 1);
                x < std::min(width, static_cast<int>(circle.cx + r) + 2) && not ambiguous;
                ++x) {
                ambiguous = close(x, y);
            }
        }
        if(ambiguous) {
            g[10 * t + 9] = 0.f;
        }
    }
    return g;
}

/** @brief The fitness measures the kernel computes */
const std::vector<MonaLisa::FitnessMeasure> BUILT_MEASURES{
    MonaLisa::FitnessMeasure::PIXEL,
    MonaLisa::FitnessMeasure::MULTI_RESOLUTION,
    MonaLisa::FitnessMeasure::SSIM,
    MonaLisa::FitnessMeasure::MS_SSIM,
    MonaLisa::FitnessMeasure::FLIP
};

/**
 * @brief The canvas sizes @p sizes for the fitness measure @p measure: for ms_ssim, which needs
 * 176 x 176 pixels, sizes of that order whose edges are not multiples of the tiles
 */
std::vector<std::pair<int, int>>
sizesFor(MonaLisa::FitnessMeasure measure, std::vector<std::pair<int, int>> sizes) {
    if(measure == MonaLisa::FitnessMeasure::MS_SSIM) {
        return {{185, 177}, {200, 190}};
    }
    return sizes;
}

void checkRepeatable(MonaLisa::FitnessMeasure measure) {
    GKernel kernel(measure);
    auto const [width, height] = sizesFor(measure, {{120, 90}}).front();
    auto const canvas = canvasOf(width, height);
    auto genomes = randomGenomes(300, 16);
    genomes.push_back(genomes.front()); // the same individual twice in one launch
    const std::size_t shared = sharedFor(genomes.front().size(), measure);
    auto const first = kernel.evaluate(genomes, canvas, shared);
    CHECK(first.back() == first.front());
    for(int launch = 1; launch < 5; ++launch) {
        INFO("launch " << launch);
        CHECK(kernel.evaluate(genomes, canvas, shared) == first);
    }
}

/**
 * The parity of the kernel with the CPU, on random genomes of 1, 300 and 500 triangles and
 * on triangles across the borders of the tiles and the image, with every fitness measure.
 *
 * The two sides take the same steps; what remains is the rounding of single operations: nvcc
 * contracts a multiply and an add into one fused operation, and the device sine and cosine may
 * differ from the host's in the last bit. That can put a pixel centre that lies on an edge on the
 * other side of it, and one pixel coloured differently can change the score by more than a whole
 * lost tile of windows or block (ssim: one pixel lies in 121 windows; multi_resolution: in a 4x4
 * block of weight 16 or more). The genomes are therefore made unambiguous() first: every pixel is
 * coloured alike on both sides, and the scores may differ only by the rounding of the sums
 * (@p relative; measured on an RTX 4090: equal, or apart by 1.2e-7 of the score), so a tile, window or block the kernel loses or misplaces fails the test.
 * @param relative The relative deviation from the CPU allowed
 * @param measure The fitness measure
 */
void checkParity(double relative, MonaLisa::FitnessMeasure measure) {
    GKernel kernel(measure);
    for(auto const &[width, height] : sizesFor(measure, {{120, 90}, {37, 23}})) {
        auto const canvas = canvasOf(width, height);
        std::vector<std::vector<std::vector<float>>> batches{
            {unambiguous(borderGenome(width, height), width, height)}
        };
        for(std::size_t const n_triangles : {1UL, 300UL, 500UL}) {
            auto &batch = batches.emplace_back();
            for(auto const &g : randomGenomes(n_triangles, 4)) {
                batch.push_back(unambiguous(g, width, height));
            }
        }
        for(auto const &genomes : batches) {
            const std::size_t dim = genomes.front().size();
            std::vector<double> cpu;
            cpu.reserve(genomes.size());
            for(auto const &g : genomes) {
                cpu.push_back(cpuScore(g, canvas, measure));
            }
            auto const main = kernel.evaluate(genomes, canvas, sharedFor(dim, measure));
            for(std::size_t i = 0; i < genomes.size(); ++i) {
                INFO(
                    width << " x " << height << ", " << (dim - 3) / 10 << " triangles, item " << i
                          << ": gpu " << main[i] << ", cpu " << cpu[i] << ", relative "
                          << std::abs(static_cast<double>(main[i]) - cpu[i]) / cpu[i]
                );
                CHECK(std::abs(static_cast<double>(main[i]) - cpu[i]) <= relative * cpu[i]);
            }
        }
    }
}

} // namespace

TEST_CASE(
    "The GPU scores the same individual the same at every launch",
    "[examples][monalisa][gpu]"
) {
    for(auto const measure : BUILT_MEASURES) {
        INFO(Gem::Common::enumName(measure));
        checkRepeatable(measure);
    }
}

TEST_CASE("The GPU kernel scores an individual as the CPU does", "[examples][monalisa][gpu]") {
    // The kernel's shared memory is sized for the triangles in use
    CHECK(sharedFor(3003) == 64 + 10 * 4 + 300 * 36);
    CHECK(sharedFor(5003) == 64 + 16 * 4 + 500 * 36);
    CHECK(sharedFor(13) == 64 + 2 * 4 + 1 * 36);
    // multi_resolution: the lower halves of the 16 4x4 blocks of a tile, three channels; the most
    // triangles (500) still fit into the 48 KB of a block
    constexpr auto MR = MonaLisa::FitnessMeasure::MULTI_RESOLUTION;
    CHECK(sharedFor(3003, MR) == 64 + 10 * 4 + 300 * 36 + 48 * 4);
    CHECK(sharedFor(5003, MR) == 64 + 16 * 4 + 500 * 36 + 48 * 4);
    CHECK(sharedFor(5003, MR) <= 48UZ * 1024);
    // ssim: the colours of a tile's region of 26 x 26 pixels and the moments of its 26 rows per
    // window column (three moments of a channel); the most triangles (500) fit
    constexpr auto SSIM = MonaLisa::FitnessMeasure::SSIM;
    CHECK(sharedFor(3003, SSIM) == 64 + 10 * 4 + 300 * 36 + (26 * 26 * 3 + 26 * 16 * 3) * 4);
    CHECK(sharedFor(5003, SSIM) == 64 + 16 * 4 + 500 * 36 + (26 * 26 * 3 + 26 * 16 * 3) * 4);
    CHECK(sharedFor(5003, SSIM) <= 48UZ * 1024);
    // ms_ssim: the same as ssim; the scales 2 to 5 of the image in device memory of its own
    constexpr auto MS_SSIM = MonaLisa::FitnessMeasure::MS_SSIM;
    CHECK(sharedFor(5003, MS_SSIM) == sharedFor(5003, SSIM));
    CHECK(
        MonaLisa::GMonaLisaGPUMarshaller::kernelScratchBytes(633, 577, MS_SSIM) ==
        (316UZ * 288UZ + 158UZ * 144UZ + 79UZ * 72UZ + 39UZ * 36UZ) * 3 * 4
    );
    CHECK(MonaLisa::GMonaLisaGPUMarshaller::kernelScratchBytes(633, 577, SSIM) == 0);
    // flip: the differences of a tile's region of 36 x 36 pixels and four sums of its 36 rows per
    // column of the tile; the most triangles (500) fit
    constexpr auto FLIP = MonaLisa::FitnessMeasure::FLIP;
    CHECK(sharedFor(5003, FLIP) == 64 + 16 * 4 + 500 * 36 + (36 * 36 * 3 + 36 * 16 * 4) * 4);
    CHECK(sharedFor(5003, FLIP) <= 47UZ * 1024); // the driver keeps 1 KB of the 48 for itself

    // A few units in the last place of the result
    for(auto const measure : BUILT_MEASURES) {
        INFO(Gem::Common::enumName(measure));
        // Rounding of the float sums only: 2080 comparisons on an RTX 4090 gave at most 9.9e-8 of the
        // score, one verification run 7.1e-7 (500 triangles); a tile left out of the CPU score moved it by
        // 5e-4 to 1e-2 of it and more (median 1.5e-2, 112 checks)
        checkParity(5e-6, measure);
    }
}

// The batch path -- the marshaller packs the individuals, the CUDA backend scores them with the
// kernel -- gives every individual the score of its own evaluate(), with every fitness measure. The
// individuals are random and made unambiguous() as in checkParity(), so the two sides may differ
// only by the rounding of the sums (measured on an RTX 4090: equal for all 24 individuals; the
// tolerance is that of the kernel's own parity check); a parameter packed out of place, a result
// read from another individual or a target the kernel misreads moves the score by far more.
TEST_CASE("The batch path scores an individual as evaluate() does", "[examples][monalisa][gpu]") {
    for(auto const measure : BUILT_MEASURES) {
        INFO(Gem::Common::enumName(measure));
        MonaLisa::loadTarget(GIMAGE_TEST_TARGET, measure);
        const MonaLisa::GMonaLisaGPUMarshaller marshaller;
        Gem::Courtier::Batch::GCUDABackendT<float> backend;
        backend.acquireKernel(
            Gem::Courtier::Batch::KernelSpec{
                .path = GIMAGE_TEST_KERNEL,
                .definitions = marshaller.kernelDefinitions()
            },
            marshaller
        );
        GImageIndividual::Config c;
        c.n_triangles = 40;
        c.mutate_alpha_channel = true;
        c.min_opaqueness = 0.; // so that unambiguous() may make a triangle transparent
        const MonaLisa::Target &target = MonaLisa::target();
        const double largest = Gem::Geneva::Testing::checkBatchParity<GImageIndividual>(
            marshaller,
            backend,
            {.n_individuals = 6,
             .relative_tolerance = 5e-6,
             .make_individual =
                 [&] {
                     auto ind = std::make_unique<GImageIndividual>();
                     ind->setGenome(GImageIndividual::buildGenome(c));
                     GImageIndividual::applyConfig(*ind, c);
                     return ind;
                 },
             .prepare =
                 [&](GImageIndividual &ind) {
                     const auto values = ind.parameterValues<gimage_fp_t>();
                     ind.setParameterValues<gimage_fp_t>(unambiguous(
                         std::vector<float>(values.begin(), values.end()),
                         target.width,
                         target.height
                     ));
                 }}
        );
        INFO("largest relative deviation " << largest);
        // The marshaller packed the container "triangles" first, the background after it, and sizes
        // the kernel's shared memory for the triangles in use
        CHECK(marshaller.containerTable() == std::vector<float>{2.f, 0.f, 400.f, 400.f, 3.f});
        CHECK(marshaller.sharedMemoryPerBlock(403) == sharedFor(403, measure));
        CHECK(largest <= 5e-6);
    }
}

/**
 * @brief A launch without the kernel's geometry or shared memory scores every individual NaN (an
 * evaluation error) with the fitness measure @p measure, one byte too little included (guards
 * against a kernel whose own count of its shared memory misses a buffer of the measure); the block
 * size the configuration sets does not matter.
 */
void checkWrongLaunchGivesNaN(MonaLisa::FitnessMeasure measure) {
    auto const [width, height] = sizesFor(measure, {{37, 23}}).front();
    auto const canvas = canvasOf(width, height);
    auto const genomes = randomGenomes(300, 3);
    const std::size_t needed = sharedFor(genomes.front().size(), measure);
    GKernel kernel(measure);
    for(std::size_t const shared : {needed - 1, std::size_t{0}}) {
        INFO(shared << " bytes of shared memory");
        for(float const score : kernel.evaluate(genomes, canvas, shared)) {
            CHECK(std::isnan(score));
        }
    }
    {
        INFO("128 threads per item");
        for(float const score : kernel.evaluate(genomes, canvas, needed, 128)) {
            CHECK(std::isnan(score));
        }
    }
    if(measure == MonaLisa::FitnessMeasure::MS_SSIM) {
        // One byte too little device memory per item, or none (guards against scales written past
        // an item's memory into the next item's)
        const std::size_t scratch =
            MonaLisa::GMonaLisaGPUMarshaller::kernelScratchBytes(width, height, measure);
        for(std::size_t const bytes : {scratch - 1, std::size_t{0}}) {
            INFO(bytes << " bytes of device memory per item");
            for(float const score :
                kernel
                    .evaluate(genomes, canvas, needed, MonaLisa::TILE_PARTS, std::nullopt, bytes)) {
                CHECK(std::isnan(score));
            }
        }
    }
    // A container table the kernel does not know: one container, triangles not 10 scalars each,
    // a background of 4, a part beyond the row
    for(std::vector<float> const &table : std::vector<std::vector<float>>{
            {1.f, 0.f, 3003.f, 0.f, 0.f},
            {2.f, 0.f, 2999.f, 3000.f, 3.f},
            {2.f, 0.f, 3000.f, 2999.f, 4.f},
            {2.f, 3.f, 3000.f, 3001.f, 3.f}
        }) {
        INFO("the container table starting " << table[0] << ", " << table[1] << ", " << table[2]);
        for(float const score : kernel.evaluate(
                genomes,
                canvas,
                needed,
                MonaLisa::TILE_PARTS,
                std::nullopt,
                std::nullopt,
                table
            )) {
            CHECK(std::isnan(score));
        }
    }
    INFO("a configured block size of 128");
    auto const scores = GKernel(128, measure).evaluate(genomes, canvas, needed);
    CHECK(scores == kernel.evaluate(genomes, canvas, needed));
    for(float const score : scores) {
        CHECK(not std::isnan(score));
    }
}

TEST_CASE(
    "A launch without the kernel's geometry or shared memory scores NaN",
    "[examples][monalisa][gpu]"
) {
    for(auto const measure : BUILT_MEASURES) {
        INFO(Gem::Common::enumName(measure));
        checkWrongLaunchGivesNaN(measure);
    }
}

/**
 * @brief A kernel given problem constants in the layout of another fitness measure scores every
 * individual NaN instead of reading past their end or misreading them.
 */
void checkOtherLayoutGivesNaN() {
    auto const canvas = canvasOf(185, 177); // ms_ssim needs 176 x 176
    auto const genomes = randomGenomes(30, 2);
    for(auto const measure : BUILT_MEASURES) {
        GKernel kernel(measure);
        const std::size_t shared = sharedFor(genomes.front().size(), measure);
        for(auto const layout : BUILT_MEASURES) {
            INFO(Gem::Common::enumName(measure) << " kernel, " << Gem::Common::enumName(layout));
            for(float const score :
                kernel.evaluate(genomes, canvas, shared, MonaLisa::TILE_PARTS, layout)) {
                CHECK(std::isnan(score) == (layout != measure));
            }
        }
    }
}

TEST_CASE(
    "A kernel given the problem constants of another fitness measure scores NaN",
    "[examples][monalisa][gpu]"
) {
    checkOtherLayoutGivesNaN();
}

/******************************************************************************/
// The fitness measures

namespace {

/**
 * @brief A @p width x @p height canvas of one grey @p grey whose pixel (@p x, @p y) has the red
 * value @p red, and the genome without triangles that paints the grey: the image it renders
 * differs from the canvas in that one value only.
 */
std::pair<Canvas, std::vector<float>>
oneWrongPixel(int width, int height, int x, int y, double grey, double red) {
    Canvas c{
        .width = width,
        .height = height,
        .rgb = std::vector<float>(
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3,
            static_cast<float>(grey)
        )
    };
    c.rgb
        [(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
          static_cast<std::size_t>(x)) *
         3] = static_cast<float>(red);
    return {c, std::vector<float>(3, static_cast<float>(grey))};
}

/** @brief The deviation of one channel by the definition, in double */
double deviationOf(double d) {
    return d * d / (d * d + 0.04);
}

/**
 * @brief multi_resolution by its definition on a 4x4 image of grey 0.5 whose pixel (1, 2) has the
 * red value 0.7: the pixel deviates by 0.2; its 2x2 block's red mean (0.7 + 3 * 0.5) / 4 by 0.05;
 * the 4x4 block's (0.7 + 15 * 0.5) / 16 by 0.0125. The levels have 16, 4 and 1 blocks, so the
 * weights are 4 and 16.
 */
double handComputed() {
    return deviationOf(0.2) + 4. * deviationOf(0.05) + 16. * deviationOf(0.0125);
}

void checkHandComputed() {
    auto const [canvas, genome] = oneWrongPixel(4, 4, 1, 2, 0.5, 0.7);
    const double expected = handComputed();
    CHECK(std::abs(expected - 0.797551) < 1e-6); // 0.5 + 0.235294 + 0.062257
    CHECK(
        std::abs(cpuScore(genome, canvas, MonaLisa::FitnessMeasure::MULTI_RESOLUTION) - expected) <
        1e-6
    );
    CHECK(std::abs(cpuScore(genome, canvas, MonaLisa::FitnessMeasure::PIXEL) - 0.5) < 1e-6);
}

/**
 * @brief An image scored against itself: 0 with multi_resolution, on canvases whose edges are and
 * are not multiples of the blocks and the tiles
 */
void checkIdenticalIsZero() {
    for(auto const &[width, height] :
        std::vector<std::pair<int, int>>{{120, 90}, {37, 23}, {16, 16}, {17, 33}, {5, 3}}) {
        for(auto const &g : randomGenomes(300, 2)) {
            INFO(width << " x " << height);
            Canvas const canvas{
                .width = width,
                .height = height,
                .rgb = tiledColours(g, width, height)
            };
            CHECK(cpuScore(g, canvas, MonaLisa::FitnessMeasure::MULTI_RESOLUTION) == 0.);
        }
    }
}

} // namespace

TEST_CASE(
    "The fitness measures have names and need targets of their size",
    "[examples][monalisa]"
) {
    using Catch::Matchers::ContainsSubstring;
    using MonaLisa::FitnessMeasure;
    // Read from a configuration file as the program reads it: by name, an unknown name refused with
    // the nearest one
    const auto read = [](std::string const &name) {
        auto measure = FitnessMeasure::PIXEL;
        Gem::Common::GParserBuilder gpb;
        gpb.registerFileParameter<FitnessMeasure>(
            "fitness_measure",
            measure,
            FitnessMeasure::PIXEL,
            Gem::Common::VAR_IS_ESSENTIAL,
            "The fitness measure"
        );
        boost::json::object entry;
        entry["value"] = name;
        boost::json::object doc;
        doc["fitness_measure"] = entry;
        gpb.loadFromDocument(doc);
        return measure;
    };
    CHECK(read("MULTI_RESOLUTION") == FitnessMeasure::MULTI_RESOLUTION);
    CHECK(read("PIXEL") == FitnessMeasure::PIXEL);
    CHECK_THROWS_WITH(
        read("MULTI_RESOLUTOIN"),
        ContainsSubstring("did you mean \"MULTI_RESOLUTION\"?")
    );
    CHECK(read("SSIM") == FitnessMeasure::SSIM);
    CHECK(read("MS_SSIM") == FitnessMeasure::MS_SSIM);
    CHECK(read("FLIP") == FitnessMeasure::FLIP);
    // ms_ssim needs a window at its coarsest scale, the image halved four times: 176 x 176 pixels
    CHECK_THROWS_WITH(
        MonaLisa::targetOf(
            176,
            175,
            std::vector<float>(176UZ * 175 * 3, 0.5f),
            FitnessMeasure::MS_SSIM
        ),
        ContainsSubstring("'MS_SSIM' needs a target of at least 176 x 176 pixels") &&
            ContainsSubstring("has 176 x 175")
    );
    CHECK_NOTHROW(
        MonaLisa::targetOf(
            176,
            176,
            std::vector<float>(176UZ * 176 * 3, 0.5f),
            FitnessMeasure::MS_SSIM
        )
    );
    // ssim needs a whole window: a target of 10 x 11 pixels is refused, one of 11 x 11 loaded. The
    // targets are other files than the one loaded above: each load reads the file it names (guards
    // against a loader that keeps the first file of the process and refuses every other one)
    auto const dir = Gem::Common::Testing::scratchDirectory("GImageIndividualTests-ssim");
    for(auto const &[w, h] : std::vector<std::pair<int, int>>{{10, 11}, {11, 11}}) {
        auto const png = (dir / (std::to_string(w) + "x" + std::to_string(h) + ".png")).string();
        MonaLisa::writeRGBtoPNG(
            png,
            std::vector<unsigned char>(static_cast<std::size_t>(w * h * 3), 128),
            w,
            h
        );
        if(w < MonaLisa::SSIM_EDGE) {
            CHECK_THROWS_WITH(
                MonaLisa::loadTarget(png, FitnessMeasure::SSIM),
                ContainsSubstring("needs a target of at least 11 x 11 pixels")
            );
        }
        else {
            CHECK_NOTHROW(MonaLisa::loadTarget(png, FitnessMeasure::SSIM));
            CHECK(MonaLisa::target().ssim.target.size() == 6);
        }
    }
    // Loading the target with ssim builds the target's window statistics
    MonaLisa::loadTarget(GIMAGE_TEST_TARGET, FitnessMeasure::SSIM);
    {
        auto const &t = MonaLisa::target();
        CHECK(t.measure == FitnessMeasure::SSIM);
        CHECK(t.ssim.target.size() == std::size_t(t.width - 10) * std::size_t(t.height - 10) * 6);
    }
    // Loading the target with ms_ssim builds its scales and their window statistics
    MonaLisa::loadTarget(GIMAGE_TEST_TARGET, FitnessMeasure::MS_SSIM);
    {
        auto const &t = MonaLisa::target();
        CHECK(t.measure == FitnessMeasure::MS_SSIM);
        CHECK(t.ms_ssim.scales.back().size() == 39UZ * 36 * 3); // 633 x 577 halved four times
        CHECK(t.ms_ssim.windows.back().target.size() == 29UZ * 26 * 6);
    }
    // Loading the target with flip filters it
    MonaLisa::loadTarget(GIMAGE_TEST_TARGET, FitnessMeasure::FLIP);
    CHECK(MonaLisa::target().flip.target.size() == 633UZ * 577 * MonaLisa::FLIP_TARGET_SCALARS);
    // Loading the target with multi_resolution builds the target's block means; pixel drops them
    MonaLisa::loadTarget(GIMAGE_TEST_TARGET, FitnessMeasure::MULTI_RESOLUTION);
    auto const &t = MonaLisa::target();
    CHECK(t.measure == FitnessMeasure::MULTI_RESOLUTION);
    CHECK(t.pyramid.level1.size() == std::size_t(t.width / 2) * std::size_t(t.height / 2) * 3);
    CHECK(t.pyramid.level2.size() == std::size_t(t.width / 4) * std::size_t(t.height / 4) * 3);
    MonaLisa::loadTarget(GIMAGE_TEST_TARGET);
    CHECK(t.measure == FitnessMeasure::PIXEL);
    CHECK(t.pyramid.level1.empty());
    CHECK(t.ssim.target.empty());
    CHECK(t.ms_ssim.windows.front().target.empty());
    CHECK(t.flip.target.empty());
}

TEST_CASE("A refused target leaves the loaded target as it was", "[examples][monalisa]") {
    using Catch::Matchers::ContainsSubstring;
    using MonaLisa::FitnessMeasure;
    // A process that has loaded a target and survives a refused load (it catches the exception)
    // scores against the target it had: a target that took the new image's size but kept the old
    // block means would be read past their end
    auto const dir = Gem::Common::Testing::scratchDirectory("GImageIndividualTests-refused");
    auto const png = (dir / "10x5.png").string();
    MonaLisa::writeRGBtoPNG(png, std::vector<unsigned char>(10UZ * 5 * 3, 128), 10, 5);
    MonaLisa::loadTarget(GIMAGE_TEST_TARGET, FitnessMeasure::MULTI_RESOLUTION);
    // A snapshot, not a reference: the checks below compare the target after the refused load with it
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
    MonaLisa::Target const before = MonaLisa::target();
    CHECK_THROWS_WITH(
        MonaLisa::loadTarget(png, FitnessMeasure::SSIM),
        ContainsSubstring("needs a target of at least 11 x 11 pixels")
    );
    auto const &t = MonaLisa::target();
    CHECK(t.width == before.width);
    CHECK(t.height == before.height);
    CHECK(t.rgb == before.rgb);
    CHECK(t.measure == before.measure);
    CHECK(t.pyramid.level1 == before.pyramid.level1);
    CHECK(t.pyramid.level2 == before.pyramid.level2);
    CHECK(t.ssim.target == before.ssim.target);
}

TEST_CASE("A PNG is read back whole and refused when it ends early", "[examples][monalisa]") {
    // A whole file is read back as written. Without its last 20 bytes (the end of the image data
    // and the end marker) libpng reports the missing rows by its longjmp, and the loader returns false
    auto const dir = Gem::Common::Testing::scratchDirectory("GImageIndividualTests-truncated");
    auto const whole = (dir / "whole.png").string();
    std::vector<unsigned char> rgb(12UZ * 7 * 3);
    for(std::size_t i = 0; i < rgb.size(); ++i) {
        rgb[i] = static_cast<unsigned char>(i % 251);
    }
    MonaLisa::writeRGBtoPNG(whole, rgb, 12, 7);

    std::vector<unsigned char> back;
    int width = 0;
    int height = 0;
    REQUIRE(MonaLisa::loadPngToRGB(whole, back, width, height));
    CHECK(width == 12);
    CHECK(height == 7);
    CHECK(back == rgb);

    auto const truncated = (dir / "truncated.png").string();
    std::filesystem::copy_file(whole, truncated, std::filesystem::copy_options::overwrite_existing);
    std::filesystem::resize_file(truncated, std::filesystem::file_size(whole) - 20);
    std::vector<unsigned char> none;
    CHECK_FALSE(MonaLisa::loadPngToRGB(truncated, none, width, height));
}

TEST_CASE(
    "An image that cannot be written is reported and the run goes on",
    "[examples][monalisa]"
) {
    using Catch::Matchers::ContainsSubstring;
    auto const dir = Gem::Common::Testing::scratchDirectory("monalisa-writer");
    std::vector<unsigned char> const rgb(12UZ * 7 * 3, 128);
    auto const missing = (dir / "no-such-directory" / "1.png").string();
    CHECK_THROWS_WITH(
        MonaLisa::writeRGBtoPNG(missing, rgb, 12, 7),
        ContainsSubstring(missing) && ContainsSubstring("No such file or directory")
    );
    // A full disk shows only when the buffered bytes are written, at the end of so small a file
    if(std::filesystem::exists("/dev/full")) {
        CHECK_THROWS_WITH(
            MonaLisa::writeRGBtoPNG("/dev/full", rgb, 12, 7),
            ContainsSubstring("No space left on device")
        );
    }

    auto const captured = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(captured);
    {
        // More tasks than run at once, every second of which fails; the last fail in the destructor
        GAsyncImageWriter writer;
        for(std::size_t i = 0; i < 3 * GAsyncImageWriter::MAX_RUNNING; ++i) {
            auto const target =
                i % 2 == 0 ? dir / (std::to_string(i) + ".png") : std::filesystem::path(missing);
            CHECK_NOTHROW(writer.submit([rgb, target] {
                MonaLisa::writeRGBtoPNG(target.string(), rgb, 12, 7);
            }));
        }
        writer.waitAll();
        CHECK_NOTHROW(writer.submit([rgb, missing] {
            MonaLisa::writeRGBtoPNG(missing, rgb, 12, 7);
        }));
    }
    GEM_LOGGER.resetLogTargets();
    CHECK(captured->messagesWith({missing, "No such file or directory"}).size() == 7);
    for(std::size_t i = 0; i < 3 * GAsyncImageWriter::MAX_RUNNING; i += 2) {
        CHECK(std::filesystem::exists(dir / (std::to_string(i) + ".png")));
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("The cause of an unwritten image is the one libpng names", "[examples][monalisa]") {
    using Catch::Matchers::ContainsSubstring;
    // libpng refuses the size itself: no system call has failed, and what errno holds from an earlier
    // one is not the cause
    errno = EAGAIN;
    CHECK_THROWS_WITH(
        MonaLisa::writeRGBtoPNG("/dev/null", {}, 0, 0),
        ContainsSubstring("Invalid IHDR data") &&
            !ContainsSubstring("Resource temporarily unavailable")
    );
    // An image larger than the buffer of the file: the write fails inside libpng, for a cause of the
    // system
    if(std::filesystem::exists("/dev/full")) {
        std::vector<unsigned char> noise(200UZ * 200 * 3);
        for(std::size_t i = 0; i < noise.size(); ++i) { // scattered values, which do not compress
            noise[i] = static_cast<unsigned char>((i * i * 2654435761U) >> 21U);
        }
        CHECK_THROWS_WITH(
            MonaLisa::writeRGBtoPNG("/dev/full", noise, 200, 200),
            ContainsSubstring("Write Error") && ContainsSubstring("No space left on device")
        );
    }
}

TEST_CASE("The image writer goes on while a log target throws", "[examples][monalisa]") {
    // A log target of the program that cannot write, while the writer reports a lost image
    class GThrowingTarget : public Gem::Common::GBaseLogTarget {
    public:
        void log(
            std::string const & /* message */,
            Gem::Common::LogType /* severity */,
            std::string const & /* source */
        ) const override {
            ++n_calls_;
            throw std::runtime_error("the log target failed");
        }
        [[nodiscard]] int calls() const {
            return n_calls_.load();
        }

    private:
        mutable std::atomic<int> n_calls_{0};
    };
    const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
    const auto lost = [] { throw std::runtime_error("the image is lost"); };

    // Collected by waitAll(), and by submit() once the task has ended
    for(bool const by_submit : {false, true}) {
        const auto target = std::make_shared<GThrowingTarget>();
        GEM_LOGGER.resetLogTargets();
        GEM_LOGGER.addLogTarget(target);
        GAsyncImageWriter writer;
        writer.submit(lost);
        if(by_submit) {
            CHECK(Gem::Common::Testing::eventually([&writer, &target] {
                writer.submit([] {});
                return target->calls() > 0;
            }));
        }
        else {
            CHECK_NOTHROW(writer.waitAll());
        }
        std::atomic<int> n_run{0};
        CHECK_NOTHROW(writer.submit([&n_run] { ++n_run; }));
        CHECK_NOTHROW(writer.waitAll());
        CHECK(n_run.load() == 1);
        CHECK(target->calls() == 1); // the lost image was reported once
    }
}

TEST_CASE("multi_resolution gives what its definition says", "[examples][monalisa]") {
    checkHandComputed();
    checkIdenticalIsZero();
}

TEST_CASE("The GPU scores multi_resolution by its definition", "[examples][monalisa][gpu]") {
    constexpr auto MR = MonaLisa::FitnessMeasure::MULTI_RESOLUTION;
    {
        auto const [canvas, genome] = oneWrongPixel(4, 4, 1, 2, 0.5, 0.7);
        auto const scores = GKernel(MR).evaluate({genome}, canvas, sharedFor(3, MR));
        CHECK(std::abs(scores.front() - handComputed()) < 1e-6);
    }
    // A uniform image against the background of its colour
    Canvas const grey{.width = 37, .height = 23, .rgb = std::vector<float>(37UZ * 23 * 3, 0.25f)};
    CHECK(GKernel(MR).evaluate({{0.25f, 0.25f, 0.25f}}, grey, sharedFor(3, MR)).front() == 0.f);
}

/******************************************************************************/
// ssim

namespace {

/**
 * @brief ssim by its definition (Wang et al. 2004, eq. (13)-(16), C1 = 0.01^2, C2 = 0.03^2, the
 * 11 x 11 Gaussian window of standard deviation 1.5 normalized to unit sum) on an 11 x 11 target of
 * grey 0.5 whose centre pixel has the red value 0.7, against the uniform grey 0.5: one window; green
 * and blue are equal (SSIM 1); red has mx = 0.5, vx = sxy = 0, my = 0.5 + 0.2 wc and
 * vy = 0.04 wc (1 - wc), wc the weight of the centre.
 */
double ssimHandComputed() {
    double sum = 0.;
    for(int k = -5; k <= 5; ++k) {
        sum += std::exp(-k * k / 4.5);
    }
    const double wc = 1. / (sum * sum);
    const double my = 0.5 + 0.2 * wc;
    const double vy = 0.04 * wc * (1. - wc);
    constexpr double C1 = 1e-4;
    constexpr double C2 = 9e-4;
    return 1. - (2. * 0.5 * my + C1) * C2 / ((0.25 + my * my + C1) * (vy + C2));
}

/**
 * @brief The CPU's ssim of the hand case against ssimHandComputed(), within @p tolerance.
 *
 * Measured: 4.1e-8, on the host and on an RTX 4090 alike (the float sums of the differences, the
 * target's statistics in double); the tolerance is 1e-6, far below the term of a window (0.75
 * here).
 */
void checkSsimHandComputed(double tolerance) {
    auto const [canvas, genome] = oneWrongPixel(11, 11, 5, 5, 0.5, 0.7);
    CHECK(std::abs(ssimHandComputed() - 0.745156) < 1e-6);
    CHECK(
        std::abs(cpuScore(genome, canvas, MonaLisa::FitnessMeasure::SSIM) - ssimHandComputed()) <
        tolerance
    );
}

/**
 * @brief An image scored against itself: 0 with ssim, on canvases whose edges are and are not
 * multiples of the tiles, down to a single window
 */
void checkSsimIdenticalIsZero() {
    for(auto const &[width, height] :
        std::vector<std::pair<int, int>>{{120, 90}, {37, 23}, {16, 16}, {17, 33}, {11, 11}}) {
        for(auto const &g : randomGenomes(300, 2)) {
            INFO(width << " x " << height);
            Canvas const canvas{
                .width = width,
                .height = height,
                .rgb = tiledColours(g, width, height)
            };
            CHECK(cpuScore(g, canvas, MonaLisa::FitnessMeasure::SSIM) == 0.);
        }
    }
}

} // namespace

TEST_CASE("ssim gives what its definition says", "[examples][monalisa]") {
    checkSsimHandComputed(1e-6);
    checkSsimIdenticalIsZero();
    // The weights along one axis are those of the paper's window: symmetric, largest at the
    // centre, of unit sum
    auto const w = MonaLisa::ssimWeights<float>();
    double sum = 0.;
    for(float const v : w) {
        sum += v;
    }
    CHECK(std::abs(sum - 1.) < 1e-6);
    CHECK(w[5] == *std::ranges::max_element(w));
    CHECK(w[0] == w[10]);
    CHECK(w[1] == w[9]);
}

TEST_CASE("The GPU scores ssim by its definition", "[examples][monalisa][gpu]") {
    constexpr auto SSIM = MonaLisa::FitnessMeasure::SSIM;
    {
        auto const [canvas, genome] = oneWrongPixel(11, 11, 5, 5, 0.5, 0.7);
        auto const scores = GKernel(SSIM).evaluate({genome}, canvas, sharedFor(3, SSIM));
        CHECK(std::abs(scores.front() - ssimHandComputed()) < 1e-6);
    }
    // A uniform image against the background of its colour, down to a single window
    for(auto const &[width, height] : std::vector<std::pair<int, int>>{{37, 23}, {11, 11}}) {
        INFO(width << " x " << height);
        Canvas const grey{
            .width = width,
            .height = height,
            .rgb = std::vector<float>(static_cast<std::size_t>(width * height * 3), 0.25f)
        };
        CHECK(
            GKernel(SSIM).evaluate({{0.25f, 0.25f, 0.25f}}, grey, sharedFor(3, SSIM)).front() == 0.f
        );
    }
}

/******************************************************************************/
// The measures against their definitions on images of several tiles

namespace {

/**
 * @brief multi_resolution by its definition, in double, for the image @p x against the target
 * @p y (both @p width x @p height, three channels): the deviations of the pixels, plus for the 2x2
 * and the 4x4 blocks wholly inside the image the deviations of their means, each level weighted by
 * the pixel count over its block count. A plain loop over the blocks, without tiles.
 */
// NOLINTNEXTLINE(readability-function-size) -- the definition as its plain loop nest (blocks, channels, pixels of a block), the reference the tiled code is checked against
double multiResolutionByDefinition(
    int width,
    int height,
    std::vector<double> const &x,
    std::vector<double> const &y
) {
    double total = 0.;
    for(std::size_t i = 0; i < x.size(); ++i) {
        total += deviationOf(y[i] - x[i]);
    }
    for(int const edge : {2, 4}) {
        const int bw = width / edge;
        const int bh = height / edge;
        if(bw * bh == 0) {
            continue;
        }
        const double weight = static_cast<double>(width) * height / (static_cast<double>(bw) * bh);
        for(int by = 0; by < bh; ++by) {
            for(int bx = 0; bx < bw; ++bx) {
                for(int c = 0; c < 3; ++c) {
                    double mx = 0.;
                    double my = 0.;
                    for(int j = 0; j < edge; ++j) {
                        for(int i = 0; i < edge; ++i) {
                            const std::size_t at = (static_cast<std::size_t>(by * edge + j) *
                                                        static_cast<std::size_t>(width) +
                                                    static_cast<std::size_t>(bx * edge + i)) *
                                                       3 +
                                                   static_cast<std::size_t>(c);
                            mx += x[at];
                            my += y[at];
                        }
                    }
                    total += weight * deviationOf((my - mx) / (edge * edge));
                }
            }
        }
    }
    return total;
}

/**
 * @brief ssim by its definition (Wang et al. 2004, eq. (13)-(16)), in double, for the image @p x
 * against the target @p y (both @p width x @p height, three channels): the sum of 1 - SSIM over
 * the 11 x 11 windows wholly inside the image and the three channels, with the Gaussian window of
 * standard deviation 1.5 normalized to unit sum, C1 = 0.01^2 and C2 = 0.03^2. A plain loop over
 * the window centres, without tiles.
 */
// NOLINTNEXTLINE(readability-function-size) -- the definition as its plain loop nest (windows, channels, window rows and columns), the reference the tiled code is checked against
double ssimByDefinition(
    int width,
    int height,
    std::vector<double> const &x,
    std::vector<double> const &y
) {
    std::array<double, 11> g{};
    double sum = 0.;
    for(int k = 0; k < 11; ++k) {
        g[static_cast<std::size_t>(k)] = std::exp(-(k - 5) * (k - 5) / 4.5);
        sum += g[static_cast<std::size_t>(k)];
    }
    constexpr double C1 = 1e-4;
    constexpr double C2 = 9e-4;
    double total = 0.;
    for(int cy = 5; cy < height - 5; ++cy) {
        for(int cx = 5; cx < width - 5; ++cx) {
            for(int c = 0; c < 3; ++c) {
                const auto at = [&](std::vector<double> const &img, int i, int j) {
                    return img
                        [(static_cast<std::size_t>(cy + j) * static_cast<std::size_t>(width) +
                          static_cast<std::size_t>(cx + i)) *
                             3 +
                         static_cast<std::size_t>(c)];
                };
                const auto weight = [&](int i, int j) {
                    return g[static_cast<std::size_t>(i) + 5] * g[static_cast<std::size_t>(j) + 5] /
                           (sum * sum);
                };
                double mx = 0.;
                double my = 0.;
                for(int j = -5; j <= 5; ++j) {
                    for(int i = -5; i <= 5; ++i) {
                        mx += weight(i, j) * at(x, i, j);
                        my += weight(i, j) * at(y, i, j);
                    }
                }
                double vx = 0.;
                double vy = 0.;
                double sxy = 0.;
                for(int j = -5; j <= 5; ++j) {
                    for(int i = -5; i <= 5; ++i) {
                        const double dx = at(x, i, j) - mx;
                        const double dy = at(y, i, j) - my;
                        vx += weight(i, j) * dx * dx;
                        vy += weight(i, j) * dy * dy;
                        sxy += weight(i, j) * dx * dy;
                    }
                }
                total += 1. - (2. * mx * my + C1) * (2. * sxy + C2) /
                                  ((mx * mx + my * my + C1) * (vx + vy + C2));
            }
        }
    }
    return total;
}

/**
 * @brief The CPU score and, with @p kernel, the GPU score of @p measure against its definition on
 * non-uniform canvases of several tiles: unambiguous() random genomes rendered over the canvas
 * pattern (referenceColours(), no tiles). Every window and block of the image counts and differs
 * from its neighbours, so a tile, window or block that is lost, counted twice or read at the wrong
 * index changes the score by far more than @p relative.
 */
void checkAgainstDefinition(MonaLisa::FitnessMeasure measure, double relative, GKernel *kernel) {
    for(auto const &[width, height] : std::vector<std::pair<int, int>>{{37, 23}, {120, 90}}) {
        auto const canvas = canvasOf(width, height);
        std::vector<double> const target(canvas.rgb.begin(), canvas.rgb.end());
        for(auto const &random : randomGenomes(300, 2)) {
            auto const g = unambiguous(random, width, height);
            std::size_t transparent = 0; // about half of them on 120 x 90, fewer on 37 x 23
            for(std::size_t t = 9; t + 3 < g.size(); t += 10) {
                transparent += g[t] == 0.f && random[t] != 0.f ? 1 : 0;
            }
            INFO(transparent << " triangles made transparent");
            CHECK(transparent < 300 * 2 / 3);
            auto const colours = referenceColours(g, width, height);
            std::vector<double> const rendered(colours.begin(), colours.end());
            const double expected =
                measure == MonaLisa::FitnessMeasure::SSIM
                    ? ssimByDefinition(width, height, rendered, target)
                    : multiResolutionByDefinition(width, height, rendered, target);
            const double cpu = cpuScore(g, canvas, measure);
            INFO(
                width << " x " << height << ": definition " << expected << ", cpu relative "
                      << (cpu - expected) / expected
            );
            CHECK(std::abs(cpu - expected) <= relative * expected);
            if(kernel != nullptr) {
                const double gpu =
                    kernel->evaluate({g}, canvas, sharedFor(g.size(), measure)).front();
                INFO("gpu relative " << (gpu - expected) / expected);
                CHECK(std::abs(gpu - expected) <= relative * expected);
            }
        }
    }
}

} // namespace

/**
 * The relative deviation from the definition (summed in double) allowed for the sums in float:
 * measured on an RTX 4090 and the host up to 1.0e-7 (multi_resolution) and 6.5e-8 (ssim), 48
 * random genomes each. One lost 4x4 block of 120 x 90 changes the score by about 1e-3 of it, one
 * lost tile of windows by about 3e-2.
 */
constexpr double DEFINITION_FLOAT = 1e-6;

/**
 * The same for ms_ssim, whose score takes logarithms and powers of the sums over five scales and so
 * spreads their rounding further: measured on an RTX 4090 and the host (gcc) up to 6.6e-7 in 480
 * random pairs (median 6e-8), and once 1.5e-6. The scale of the smallest weight left out changes
 * the score by 0.7e-2 to 3e-2 of it (12 pairs).
 */
constexpr double DEFINITION_FLOAT_MS_SSIM = 1e-5;

TEST_CASE(
    "multi_resolution and ssim score images of several tiles by their definitions",
    "[examples][monalisa]"
) {
    for(auto const measure :
        {MonaLisa::FitnessMeasure::MULTI_RESOLUTION, MonaLisa::FitnessMeasure::SSIM}) {
        INFO(Gem::Common::enumName(measure));
        checkAgainstDefinition(measure, DEFINITION_FLOAT, nullptr);
    }
}

TEST_CASE(
    "The GPU scores multi_resolution and ssim on images of several tiles by their definitions",
    "[examples][monalisa][gpu]"
) {
    for(auto const measure :
        {MonaLisa::FitnessMeasure::MULTI_RESOLUTION, MonaLisa::FitnessMeasure::SSIM}) {
        INFO(Gem::Common::enumName(measure));
        GKernel kernel(measure);
        checkAgainstDefinition(measure, DEFINITION_FLOAT, &kernel);
    }
}

namespace {

/**
 * The relative deviation of ssim in float from its definition near the optimum, where 1 - SSIM is
 * small. The sums are those of the difference d = x - y of the candidate and the target, so every
 * rounding error scales with d: per window and channel at most about 60 units of rounding (2^-24)
 * of its term (two stages of 11 sums, the weights rounded to float, the final term), 4e-6. The
 * score is a sum of such terms; a variance formed as E[x x] - mx^2 instead would be off by about
 * 1e-7 / C2 of a window, far more than the terms (about 1e-3) themselves.
 */
constexpr double NEAR_OPTIMUM = 1e-5;

/**
 * @brief A 37 x 23 target of the flat grey @p grey whose four pixels are off by 1/255 in one channel
 * each, and the genome without triangles that paints the grey.
 */
std::pair<Canvas, std::vector<float>> nearlyFlat(double grey) {
    constexpr int W = 37;
    constexpr int H = 23;
    Canvas c{
        .width = W,
        .height = H,
        .rgb = std::vector<float>(static_cast<std::size_t>(W * H * 3), static_cast<float>(grey))
    };
    for(auto const &[x, y, ch, step] : std::vector<std::tuple<int, int, int, double>>{
            {8, 7, 0, 1.},
            {20, 11, 1, -1.},
            {30, 15, 2, 1.},
            {9, 16, 0, -1.}
        }) {
        c.rgb[(static_cast<std::size_t>(y) * W + x) * 3 + ch] =
            static_cast<float>(grey + step / 255.);
    }
    return {c, std::vector<float>(3, static_cast<float>(grey))};
}

/** @brief The relative deviation of @p score from @p expected, reported */
double relativeTo(double score, double expected) {
    INFO("score " << score << ", definition " << expected);
    REQUIRE(expected > 0.);
    return std::abs(score - expected) / expected;
}

} // namespace

TEST_CASE("ssim is exact near the optimum in bright and dark images", "[examples][monalisa]") {
    constexpr auto SSIM = MonaLisa::FitnessMeasure::SSIM;
    for(double const grey : {0.9, 0.1}) {
        INFO("grey " << grey);
        auto const [canvas, genome] = nearlyFlat(grey);
        std::vector<double> const target(canvas.rgb.begin(), canvas.rgb.end());
        std::vector<double> const flat(target.size(), static_cast<double>(genome.front()));
        const double expected = ssimByDefinition(canvas.width, canvas.height, flat, target);
        CHECK(relativeTo(cpuScore(genome, canvas, SSIM), expected) <= NEAR_OPTIMUM);
    }
    // A target of 8-bit noise around the grey 0.9 and a candidate equal to it but for every tenth
    // value, which is off by 1/255: the late phase of a run in a bright, smooth area
    constexpr int W = 37;
    constexpr int H = 23;
    std::mt19937 engine(std::random_device{}());
    std::uniform_int_distribution<int> level(225, 235);
    std::vector<float> target(static_cast<std::size_t>(W * H * 3));
    std::vector<float> candidate(target.size());
    for(std::size_t i = 0; i < target.size(); ++i) {
        const int v = level(engine);
        target[i] = static_cast<float>(v / 255.);
        candidate[i] = static_cast<float>((i % 10 == 3 ? v + 1 : v) / 255.);
    }
    auto const stats = MonaLisa::ssimStatisticsOf(W, H, target.data());
    std::vector<float> rows;
    const double score =
        MonaLisa::dissimilarityOf(W, H, candidate.data(), target.data(), stats, rows);
    const double expected = ssimByDefinition(
        W,
        H,
        std::vector<double>(candidate.begin(), candidate.end()),
        std::vector<double>(target.begin(), target.end())
    );
    CHECK(relativeTo(score, expected) <= NEAR_OPTIMUM);
}

TEST_CASE("The GPU scores ssim exactly near the optimum", "[examples][monalisa][gpu]") {
    constexpr auto SSIM = MonaLisa::FitnessMeasure::SSIM;
    for(double const grey : {0.9, 0.1}) {
        INFO("grey " << grey);
        auto const [canvas, genome] = nearlyFlat(grey);
        std::vector<double> const target(canvas.rgb.begin(), canvas.rgb.end());
        std::vector<double> const flat(target.size(), static_cast<double>(genome.front()));
        const double expected = ssimByDefinition(canvas.width, canvas.height, flat, target);
        const double gpu = GKernel(SSIM).evaluate({genome}, canvas, sharedFor(3, SSIM)).front();
        CHECK(relativeTo(gpu, expected) <= NEAR_OPTIMUM);
        CHECK(gpu == static_cast<float>(cpuScore(genome, canvas, SSIM)));
    }
}

/******************************************************************************/
// ms_ssim

namespace {

/** @brief The image @p img (@p w x @p h, three channels) with each 2x2 block wholly inside it replaced by its mean */
std::vector<double> halvedByDefinition(int w, int h, std::vector<double> const &img) {
    const auto at = [&](int x, int y, int c) {
        return img
            [(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
              static_cast<std::size_t>(x)) *
                 3 +
             static_cast<std::size_t>(c)];
    };
    std::vector<double> out;
    for(int by = 0; by < h / 2; ++by) {
        for(int bx = 0; bx < w / 2; ++bx) {
            for(int c = 0; c < 3; ++c) {
                out.push_back(
                    (at(2 * bx, 2 * by, c) + at(2 * bx + 1, 2 * by, c) + at(2 * bx, 2 * by + 1, c) +
                     at(2 * bx + 1, 2 * by + 1, c)) /
                    4.
                );
            }
        }
    }
    return out;
}

/**
 * @brief The mean over the 11 x 11 windows wholly inside the image @p x and the target @p y (both
 * @p w x @p h, three channels) of channel @p c of c s = (2 sxy + C2) / (vx + vy + C2), with
 * @p luminance of l c s (SSIM), Wang et al. eq. (1)-(4): the Gaussian window of standard deviation
 * 1.5 normalized to unit sum, C1 = 0.01^2, C2 = 0.03^2, the window statistics in two passes
 */
// NOLINTNEXTLINE(readability-function-size) -- the definition as its plain loop nest (windows, window pixels), the reference the tiled code is checked against
double meanTermByDefinition(
    int w,
    int h,
    std::vector<double> const &x,
    std::vector<double> const &y,
    int c,
    bool luminance
) {
    std::array<double, 11> g{};
    double sum = 0.;
    for(int k = 0; k < 11; ++k) {
        g[static_cast<std::size_t>(k)] = std::exp(-(k - 5) * (k - 5) / 4.5);
        sum += g[static_cast<std::size_t>(k)];
    }
    constexpr double C1 = 1e-4;
    constexpr double C2 = 9e-4;
    double total = 0.;
    for(int cy = 5; cy < h - 5; ++cy) {
        for(int cx = 5; cx < w - 5; ++cx) {
            const auto at = [&](std::vector<double> const &img, int i, int k) {
                return img
                    [(static_cast<std::size_t>(cy + k) * static_cast<std::size_t>(w) +
                      static_cast<std::size_t>(cx + i)) *
                         3 +
                     static_cast<std::size_t>(c)];
            };
            const auto weight = [&](int i, int k) {
                return g[static_cast<std::size_t>(i) + 5] * g[static_cast<std::size_t>(k) + 5] /
                       (sum * sum);
            };
            double mx = 0.;
            double my = 0.;
            for(int k = -5; k <= 5; ++k) {
                for(int i = -5; i <= 5; ++i) {
                    mx += weight(i, k) * at(x, i, k);
                    my += weight(i, k) * at(y, i, k);
                }
            }
            double vx = 0.;
            double vy = 0.;
            double sxy = 0.;
            for(int k = -5; k <= 5; ++k) {
                for(int i = -5; i <= 5; ++i) {
                    const double dx = at(x, i, k) - mx;
                    const double dy = at(y, i, k) - my;
                    vx += weight(i, k) * dx * dx;
                    vy += weight(i, k) * dy * dy;
                    sxy += weight(i, k) * dx * dy;
                }
            }
            const double l = luminance ? (2. * mx * my + C1) / (mx * mx + my * my + C1) : 1.;
            total += l * (2. * sxy + C2) / (vx + vy + C2);
        }
    }
    return total / ((w - 10.) * (h - 10.));
}

/**
 * @brief ms_ssim by its definition (Wang, Simoncelli and Bovik 2003, eq. (7) and section 3), in
 * double, for the image @p x against the target @p y (both @p width x @p height, three channels):
 * scale 1 the image, each further scale the one before halvedByDefinition(); per scale and channel
 * meanTermByDefinition() (c s at scales 1 to 4, SSIM at scale 5); per channel
 * 1 - prod_j mean_j^e_j (1 if a mean is not positive), summed over the channels. Whole images,
 * without tiles.
 */
double msSsimByDefinition(int width, int height, std::vector<double> x, std::vector<double> y) {
    constexpr std::array<double, 5> EXPONENTS{0.0448, 0.2856, 0.3001, 0.2363, 0.1333};
    std::array<double, 3> log_ms{};
    std::array<bool, 3> none{};
    int w = width;
    int h = height;
    for(std::size_t j = 0; j < 5; ++j) {
        if(j > 0) {
            x = halvedByDefinition(w, h, x);
            y = halvedByDefinition(w, h, y);
            w /= 2;
            h /= 2;
        }
        for(std::size_t c = 0; c < 3; ++c) {
            const double mean = meanTermByDefinition(w, h, x, y, static_cast<int>(c), j == 4);
            none[c] = none[c] || mean <= 0.;
            log_ms[c] += none[c] ? 0. : EXPONENTS[j] * std::log(mean);
        }
    }
    double result = 0.;
    for(std::size_t c = 0; c < 3; ++c) {
        result += none[c] ? 1. : 1. - std::exp(log_ms[c]);
    }
    return result;
}

/**
 * @brief The CPU score and, with @p kernel, the GPU score of ms_ssim against its definition, for
 * a candidate that resembles its target as one in a run does: the target is rendered from an
 * unambiguous() random genome, the candidate is that genome with every third triangle taken from
 * another one. Every scale counts: a scale lost or computed from the wrong pixels changes the score
 * by far more than @p relative.
 */
void checkMsSsimAgainstDefinition(double relative, GKernel *kernel) {
    constexpr auto MS_SSIM = MonaLisa::FitnessMeasure::MS_SSIM;
    for(auto const &[width, height] : std::vector<std::pair<int, int>>{{185, 177}, {200, 190}}) {
        for(int pair = 0; pair < 2; ++pair) {
            auto const genomes = randomGenomes(300, 2);
            auto const a = unambiguous(genomes[0], width, height);
            auto g = a;
            auto const b = unambiguous(genomes[1], width, height);
            for(std::size_t t = 0; t + 3 < g.size(); t += 30) {
                std::copy_n(
                    b.begin() + static_cast<std::ptrdiff_t>(t),
                    10,
                    g.begin() + static_cast<std::ptrdiff_t>(t)
                );
            }
            auto const target_colours = referenceColours(a, width, height);
            Canvas const canvas{.width = width, .height = height, .rgb = target_colours};
            auto const colours = referenceColours(g, width, height);
            const double expected = msSsimByDefinition(
                width,
                height,
                std::vector<double>(colours.begin(), colours.end()),
                std::vector<double>(target_colours.begin(), target_colours.end())
            );
            INFO(width << " x " << height << ": definition " << expected);
            CHECK(expected > 0.);
            CHECK(expected < 1.5); // the candidate resembles its target at every scale
            const double cpu = cpuScore(g, canvas, MS_SSIM);
            CHECK(relativeTo(cpu, expected) <= relative);
            if(kernel != nullptr) {
                const double gpu =
                    kernel->evaluate({g}, canvas, sharedFor(g.size(), MS_SSIM)).front();
                CHECK(relativeTo(gpu, expected) <= relative);
            }
        }
    }
}

} // namespace

TEST_CASE("ms_ssim gives what its definition says", "[examples][monalisa]") {
    constexpr auto MS_SSIM = MonaLisa::FitnessMeasure::MS_SSIM;
    checkMsSsimAgainstDefinition(DEFINITION_FLOAT_MS_SSIM, nullptr);
    // An image scored against itself: 0, on canvases whose edges are and are not multiples of the
    // tiles and of 16 (the pixels of scale 5)
    for(auto const &[width, height] : std::vector<std::pair<int, int>>{{185, 177}, {176, 192}}) {
        for(auto const &g : randomGenomes(300, 2)) {
            INFO(width << " x " << height);
            Canvas const canvas{
                .width = width,
                .height = height,
                .rgb = tiledColours(g, width, height)
            };
            CHECK(cpuScore(g, canvas, MS_SSIM) == 0.);
        }
    }
    // A mean c s that is not positive gives MS-SSIM 0, the term 1 of its channel
    MonaLisa::MsSsimSums sums{};
    sums[2] = {0., 1e6, 0.};
    CHECK(MonaLisa::msSsimDissimilarity(sums, 185, 177) == 1.);
}

TEST_CASE("The GPU scores ms_ssim by its definition", "[examples][monalisa][gpu]") {
    constexpr auto MS_SSIM = MonaLisa::FitnessMeasure::MS_SSIM;
    GKernel kernel(MS_SSIM);
    checkMsSsimAgainstDefinition(DEFINITION_FLOAT_MS_SSIM, &kernel);
    // A uniform image against the background of its colour
    Canvas const grey{
        .width = 185,
        .height = 177,
        .rgb = std::vector<float>(185UZ * 177 * 3, 0.25f)
    };
    CHECK(kernel.evaluate({{0.25f, 0.25f, 0.25f}}, grey, sharedFor(3, MS_SSIM)).front() == 0.f);
}

/******************************************************************************/
// flip

namespace {

/** @brief An image in double, @p width x @p height, three channels */
struct Picture {
    int width;
    int height;
    std::vector<double> rgb;

    /** @brief Channel @p c of the pixel (@p x, @p y), outside the image that of the nearest pixel */
    [[nodiscard]] double at(int x, int y, int c) const {
        const auto xi = static_cast<std::size_t>(std::clamp(x, 0, width - 1));
        const auto yi = static_cast<std::size_t>(std::clamp(y, 0, height - 1));
        return rgb[(yi * static_cast<std::size_t>(width) + xi) * 3 + static_cast<std::size_t>(c)];
    }
};

/** @brief The CIELAB coordinates' function f, in its exact form */
double labFunction(double t) {
    constexpr double D = 6. / 29.;
    return t > D * D * D ? std::cbrt(t) : t / (3. * D * D) + 4. / 29.;
}

/**
 * The matrix from linear sRGB to XYZ with D65, luminance 1, to seven digits, and its inverse,
 * written out here so that the reference shares no code with the measure
 */
constexpr std::array<double, 9> XYZ_OF_RGB{
    0.41239080,
    0.35758434,
    0.18048079,
    0.21263901,
    0.71516868,
    0.07219232,
    0.01933082,
    0.11919478,
    0.95053215
};
constexpr std::array<double, 9> RGB_OF_XYZ{
    3.24096994,
    -1.53738318,
    -0.49861076,
    -0.96924364,
    1.87596750,
    0.04155506,
    0.05563008,
    -0.20397696,
    1.05697151
};
constexpr std::array<double, 3> WHITE{0.95045593, 1.0, 1.08905775};

/** @brief @p m times @p v */
std::array<double, 3> product(std::array<double, 9> const &m, std::array<double, 3> const &v) {
    std::array<double, 3> out{};
    for(std::size_t k = 0; k < 9; ++k) {
        out[k / 3] += m[k] * v[k % 3];
    }
    return out;
}

/** @brief The Yy cx cz image of the sRGB image @p img (section 4.1.1 of the FLIP paper) */
Picture opponentPicture(Picture img) {
    for(std::size_t i = 0; i < img.rgb.size(); i += 3) {
        std::array<double, 3> linear{};
        for(std::size_t c = 0; c < 3; ++c) {
            const double s = img.rgb[i + c];
            linear[c] = s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
        }
        const auto xyz = product(XYZ_OF_RGB, linear);
        const double y = xyz[1];
        img.rgb[i] = 116. * y - 16.;
        img.rgb[i + 1] = 500. * (xyz[0] / WHITE[0] - y);
        img.rgb[i + 2] = 200. * (y - xyz[2] / WHITE[2]);
    }
    return img;
}

/** @brief A filter of @p radius given by its weight at (x, y), applied to channel @p c around a pixel */
template <typename weight_function_type>
double filteredAt(
    Picture const &img,
    int px,
    int py,
    int c,
    int radius,
    weight_function_type const &weight
) {
    double positive = 0.;
    double negative = 0.;
    double positive_sum = 0.;
    double negative_sum = 0.;
    for(int y = -radius; y <= radius; ++y) {
        for(int x = -radius; x <= radius; ++x) {
            const double g = weight(x, y);
            (g > 0. ? positive : negative) += std::abs(g);
            (g > 0. ? positive_sum : negative_sum) += g * img.at(px + x, py + y, c);
        }
    }
    return positive_sum / positive + (negative > 0. ? negative_sum / negative : 0.);
}

/** @brief The Hunt-adjusted L*a*b* colour of the linear RGB colour @p rgb, eq. (7) */
std::array<double, 3> adjustedLab(std::array<double, 3> const &rgb) {
    const auto xyz = product(XYZ_OF_RGB, rgb);
    const double fx = labFunction(xyz[0] / WHITE[0]);
    const double fy = labFunction(xyz[1]);
    const double fz = labFunction(xyz[2] / WHITE[2]);
    const double l = 116. * fy - 16.;
    return {l, l / 100. * 500. * (fx - fy), l / 100. * 200. * (fy - fz)};
}

/** @brief The HyAB distance, eq. (8) */
double hyab(std::array<double, 3> const &r, std::array<double, 3> const &t) {
    return std::abs(r[0] - t[0]) + std::hypot(r[1] - t[1], r[2] - t[2]);
}

/** @brief A pixel of an image as FLIP compares it: its colour, edge and point feature */
struct Seen {
    std::array<double, 3> lab;
    double edge;
    double point;
};

/** @brief The pixel (@p x, @p y) of the Yy cx cz image @p img through the filters at 67 pixels per degree */
Seen seenAt(Picture const &img, int x, int y) {
    constexpr double PPD = 67.;
    constexpr double PI2 = std::numbers::pi * std::numbers::pi;
    const auto g = [](double a, double b, int i, int j) { // eq. (4) at the distance of (i, j)
        return a * std::sqrt(std::numbers::pi / b) *
               std::exp(-PI2 / b * (i * i + j * j) / (PPD * PPD));
    };
    const std::array<double, 3> f{
        filteredAt(img, x, y, 0, 10, [&](int i, int j) { return g(1., 0.0047, i, j); }),
        filteredAt(img, x, y, 1, 10, [&](int i, int j) { return g(1., 0.0053, i, j); }),
        filteredAt(img, x, y, 2, 10, [&](int i, int j) {
            return g(34.1, 0.04, i, j) + g(13.5, 0.025, i, j);
        })
    };
    const double fy = (f[0] + 16.) / 116.;
    auto rgb =
        product(RGB_OF_XYZ, {(f[1] / 500. + fy) * WHITE[0], fy, (fy - f[2] / 200.) * WHITE[2]});
    std::ranges::for_each(rgb, [](double &v) { v = std::clamp(v, 0., 1.); });
    // The features: Yy brought to [0,1] by (Yy + 16) / 116; the constant 16 / 116 drops out
    constexpr double S2 = 0.5 * 0.082 * PPD * (0.5 * 0.082 * PPD);
    const auto gauss = [&](int i, int j) { return std::exp(-(i * i + j * j) / (2. * S2)); };
    const auto first = [&](int along, int i, int j) { return along * gauss(i, j); };
    const auto second = [&](int along, int i, int j) {
        return (along * along / S2 - 1.) * gauss(i, j);
    };
    const auto feature = [&](auto const &weight) {
        return std::hypot(
                   filteredAt(img, x, y, 0, 9, [&](int i, int j) { return weight(i, i, j); }),
                   filteredAt(img, x, y, 0, 9, [&](int i, int j) { return weight(j, i, j); })
               ) /
               116.;
    };
    return {.lab = adjustedLab(rgb), .edge = feature(first), .point = feature(second)};
}

/**
 * @brief The mean FLIP value by the definition (Andersson et al. 2020, eq. (4)-(10), border pixels
 * repeated), in double, of the image @p test against @p reference: both images filtered with the
 * two-dimensional kernels, pixel by pixel, without tiles, separation or differences.
 */
double flipByDefinition(Picture const &reference, Picture const &test) {
    const auto a = opponentPicture(reference);
    const auto b = opponentPicture(test);
    const double c_max = std::pow(hyab(adjustedLab({0., 1., 0.}), adjustedLab({0., 0., 1.})), 0.7);
    double total = 0.;
    for(int y = 0; y < a.height; ++y) {
        for(int x = 0; x < a.width; ++x) {
            const auto r = seenAt(a, x, y);
            const auto t = seenAt(b, x, y);
            const double e = std::pow(hyab(r.lab, t.lab), 0.7);
            const double colour = e < 0.4 * c_max ? 0.95 / (0.4 * c_max) * e
                                                  : 0.95 + 0.05 * (e - 0.4 * c_max) / (0.6 * c_max);
            const double feature = std::sqrt(
                std::max(std::abs(r.edge - t.edge), std::abs(r.point - t.point)) /
                std::numbers::sqrt2
            );
            total += colour > 0. ? std::pow(colour, 1. - feature) : 0.;
        }
    }
    return total / (a.width * a.height);
}

/** @brief A genome without triangles whose background is not a number */
const std::vector<float> NAN_GENOME(3, std::numeric_limits<float>::quiet_NaN());

/** @brief The CPU's FLIP value of the image @p test against @p reference (sRGB in float) */
double flipOfImages(int w, int h, std::vector<float> const &reference, std::vector<float> test) {
    std::vector<std::array<float, MonaLisa::FLIP_ROW_SUMS>> rows;
    return MonaLisa::flipOf(
        w,
        h,
        test,
        reference.data(),
        MonaLisa::flipStatisticsOf(w, h, reference.data()),
        rows
    );
}

/** @brief A @p w x @p h image of the one colour (@p r, @p g, @p b) */
std::vector<float> uniform(int w, int h, float r, float g, float b) {
    std::vector<float> img;
    for(int i = 0; i < w * h; ++i) {
        img.insert(img.end(), {r, g, b});
    }
    return img;
}

/**
 * The relative deviation of flip in float from its definition: measured on the host and on an
 * RTX 4090 up to 9.7e-7 for the nearly equal images and 1.8e-7 otherwise. A tile, a filter or the
 * repeated border left out changes the score by far more.
 */
constexpr double DEFINITION_FLOAT_FLIP = 5e-6;

/**
 * @brief The CPU score and, with @p kernel, the GPU score of flip against flipByDefinition(): random
 * genomes over the canvas pattern, and the nearly equal images of nearlyFlat() (guards against
 * rounding errors that the roots of small differences blow up)
 */
void checkFlipAgainstDefinition(GKernel *kernel) {
    constexpr auto FLIP = MonaLisa::FitnessMeasure::FLIP;
    std::vector<std::pair<Canvas, std::vector<float>>> cases{nearlyFlat(0.9), nearlyFlat(0.1)};
    for(auto const &[width, height] :
        std::vector<std::pair<int, int>>{{37, 23}, {50, 40}, {5, 3}}) {
        cases.emplace_back(
            canvasOf(width, height),
            unambiguous(randomGenomes(300, 1).front(), width, height)
        );
    }
    // Dark images: the linear part of CIELAB's f, and the step across its limit
    for(float const background : {0.05f, 0.9f}) {
        Canvas dark{.width = 37, .height = 23, .rgb = std::vector<float>(37UZ * 23 * 3)};
        for(std::size_t i = 0; i < dark.rgb.size(); ++i) {
            dark.rgb[i] = 0.02f + 0.01f * static_cast<float>(i % 7);
        }
        cases.emplace_back(std::move(dark), std::vector<float>(3, background));
    }
    for(auto const &[canvas, g] : cases) {
        const int w = canvas.width;
        const int h = canvas.height;
        auto const colours = referenceColours(g, w, h);
        const double expected = flipByDefinition(
            {.width = w, .height = h, .rgb = {canvas.rgb.begin(), canvas.rgb.end()}},
            {.width = w, .height = h, .rgb = {colours.begin(), colours.end()}}
        );
        INFO(w << " x " << h << ", " << (g.size() - 3) / 10 << " triangles");
        CHECK(relativeTo(cpuScore(g, canvas, FLIP), expected) <= DEFINITION_FLOAT_FLIP);
        if(kernel != nullptr) {
            const double gpu = kernel->evaluate({g}, canvas, sharedFor(g.size(), FLIP)).front();
            CHECK(relativeTo(gpu, expected) <= DEFINITION_FLOAT_FLIP);
        }
    }
}

} // namespace

TEST_CASE("The stages of flip give the values of its paper", "[examples][monalisa]") {
    using Catch::Matchers::WithinAbs;
    auto const c = MonaLisa::flipConstants<double>();
    // Eq. (6): 3 sigma_max p with sigma_max = sqrt(0.04 / (2 pi^2)) is 9.05, so the radius is 10;
    // section 4.2.1: 3 w p / 2 with w = 0.082 is 8.24, so 9
    CHECK(
        std::ceil(3. * std::sqrt(0.04 / 2.) / std::numbers::pi * MonaLisa::FLIP_PPD) ==
        MonaLisa::FLIP_RADIUS
    );
    CHECK(std::ceil(1.5 * 0.082 * MonaLisa::FLIP_PPD) == MonaLisa::FLIP_FEATURE_RADIUS);
    // The filters have unit sum, the derivatives +1 and -1; the first is odd, the second even
    for(auto const &w : {c.luminance, c.red_green, c.blue_yellow1, c.blue_yellow2}) {
        CHECK_THAT(std::accumulate(w.begin(), w.end(), 0.), WithinAbs(1., 1e-14));
        CHECK(w.front() == w.back());
    }
    CHECK_THAT(c.share1 + c.share2, WithinAbs(1., 1e-14));
    for(auto const &w : {c.edge, c.point}) {
        CHECK_THAT(std::accumulate(w.begin(), w.end(), 0.), WithinAbs(0., 1e-14));
        CHECK_THAT(
            std::accumulate(
                w.begin(),
                w.end(),
                0.,
                [](double sum, double v) { return sum + std::abs(v); }
            ),
            WithinAbs(2., 1e-14)
        );
    }
    CHECK_THAT(c.edge.front() + c.edge.back(), WithinAbs(0., 1e-14));
    CHECK_THAT(c.point.front() - c.point.back(), WithinAbs(0., 1e-14));
    // White is (1,1,1) relative to itself, and the way back inverts the way there
    auto const white = MonaLisa::opponentOf(c.to_xyz, 1., 1., 1.);
    CHECK_THAT(white[0], WithinAbs(1., 1e-14));
    CHECK_THAT(white[1], WithinAbs(0., 1e-14));
    CHECK_THAT(white[2], WithinAbs(0., 1e-14));
    auto const o = MonaLisa::opponentOf(c.to_xyz, 0.2, 0.5, 0.7);
    auto const back = MonaLisa::times(c.to_rgb, o[0], o[1], o[2]);
    CHECK_THAT(back[0], WithinAbs(0.2, 1e-14));
    CHECK_THAT(back[1], WithinAbs(0.5, 1e-14));
    CHECK_THAT(back[2], WithinAbs(0.7, 1e-14));
    // Section 4.1.3: the largest distance is 203, to the power 0.7 it is 41
    CHECK(std::round(MonaLisa::flipLargestDistance()) == 203.);
    CHECK(std::round(c.knee / 0.4) == 41.);
    // The sRGB curve, and CIELAB's f with its change on both sides of the limit and across it
    CHECK(MonaLisa::linearOf(0.) == 0.);
    CHECK(MonaLisa::linearOf(1.) == 1.);
    CHECK_THAT(MonaLisa::linearOf(0.5), WithinAbs(0.21404114, 1e-8));
    for(auto const &[t, dt] : std::vector<std::pair<double, double>>{
            {0.5, 0.2},
            {0.5, -0.3},
            {0.001, 0.002},
            {0.001, 0.3},
            {0.3, -0.299}
        }) {
        INFO("f from " << t << " by " << dt);
        CHECK_THAT(
            MonaLisa::cielabChange(t, MonaLisa::cielabFunction(t), dt),
            WithinAbs(labFunction(t + dt) - labFunction(t), 1e-14)
        );
    }
    CHECK_THAT(MonaLisa::magnitudeChange(3., 4., 3., 4.), WithinAbs(5., 1e-14));
    CHECK_THAT(MonaLisa::magnitudeChange(3., 4., -3., -4.), WithinAbs(5., 1e-14));
    CHECK(MonaLisa::magnitudeChange(0., 0., 0., 0.) == 0.);
}

TEST_CASE("flip gives what its definition says", "[examples][monalisa]") {
    using Catch::Matchers::WithinAbs;
    constexpr int W = 37;
    constexpr int H = 23;
    // Uniform images have no features. Black and white are 100 apart: 100^0.7 = 25.12 lies above the
    // knee 0.4 c_max. Green and blue are the two colours farthest apart: 1
    const double c_max = MonaLisa::flipConstants<double>().knee / 0.4;
    const double black_white = 0.95 + 0.05 * (std::pow(100., 0.7) - 0.4 * c_max) / (0.6 * c_max);
    auto const black = uniform(W, H, 0.f, 0.f, 0.f);
    auto const white = uniform(W, H, 1.f, 1.f, 1.f);
    CHECK_THAT(flipOfImages(W, H, black, white), WithinAbs(black_white, 1e-6));
    CHECK_THAT(flipOfImages(W, H, white, black), WithinAbs(black_white, 1e-6));
    CHECK_THAT(
        flipOfImages(W, H, uniform(W, H, 0.f, 1.f, 0.f), uniform(W, H, 0.f, 0.f, 1.f)),
        WithinAbs(1., 1e-6)
    );
    // The two images may change places
    auto const x = tiledColours(randomGenomes(300, 1).front(), W, H);
    auto const y = canvasOf(W, H).rgb;
    const double forward = flipOfImages(W, H, x, y);
    CHECK(relativeTo(flipOfImages(W, H, y, x), forward) <= DEFINITION_FLOAT_FLIP);
    // An image against itself, down to a single pixel: exactly 0
    for(auto const &[w, h] : std::vector<std::pair<int, int>>{{37, 23}, {16, 16}, {5, 3}, {1, 1}}) {
        INFO(w << " x " << h);
        auto const g = randomGenomes(300, 1).front();
        Canvas const canvas{.width = w, .height = h, .rgb = tiledColours(g, w, h)};
        CHECK(cpuScore(g, canvas, MonaLisa::FitnessMeasure::FLIP) == 0.);
    }
    checkFlipAgainstDefinition(nullptr);
    // What is not a number is not a perfect image
    CHECK(std::isnan(cpuScore(NAN_GENOME, canvasOf(W, H), MonaLisa::FitnessMeasure::FLIP)));
}

TEST_CASE("The GPU scores flip by its definition", "[examples][monalisa][gpu]") {
    constexpr auto FLIP = MonaLisa::FitnessMeasure::FLIP;
    GKernel kernel(FLIP);
    checkFlipAgainstDefinition(&kernel);
    // A uniform image against the background of its colour
    Canvas const grey{.width = 37, .height = 23, .rgb = std::vector<float>(37UZ * 23 * 3, 0.25f)};
    CHECK(kernel.evaluate({{0.25f, 0.25f, 0.25f}}, grey, sharedFor(3, FLIP)).front() == 0.f);
    // What is not a number is not a perfect image
    CHECK(std::isnan(kernel.evaluate({NAN_GENOME}, grey, sharedFor(3, FLIP)).front()));
}

TEST_CASE("A kernel compiled without a fitness measure is refused", "[examples][monalisa][gpu]") {
    using Catch::Matchers::ContainsSubstring;
    const GLaunchNeeds needs;
    Gem::Courtier::Batch::KernelSpec spec{.path = GIMAGE_TEST_KERNEL};
    Gem::Courtier::Batch::GCUDABackendT<float> backend;
    CHECK_THROWS_WITH(
        backend.acquireKernel(spec, needs),
        ContainsSubstring("MONALISA_FITNESS_MEASURE is not defined")
    );
    spec.definitions = {"MONALISA_FITNESS_MEASURE=5"};
    Gem::Courtier::Batch::GCUDABackendT<float> other;
    CHECK_THROWS_WITH(
        other.acquireKernel(spec, needs),
        ContainsSubstring(
            "pixel (0), multi_resolution (1), ssim (2), ms_ssim (3) and flip (4) only"
        )
    );
}

TEST_CASE("A start population reads back as it was written", "[examples][monalisa]") {
    std::vector<std::vector<gimage_fp_t>> individuals{
        {static_cast<gimage_fp_t>(0),
         static_cast<gimage_fp_t>(1),
         static_cast<gimage_fp_t>(0.1),
         std::nextafter(static_cast<gimage_fp_t>(1), static_cast<gimage_fp_t>(0))},
        {std::numeric_limits<gimage_fp_t>::denorm_min(),
         static_cast<gimage_fp_t>(1) / static_cast<gimage_fp_t>(3)}
    };
    for(auto const &g : randomGenomes(30, 2)) {
        individuals.push_back(g);
    }
    std::string const text = MonaLisa::startPopulationText(individuals);
    CHECK(MonaLisa::readStartPopulation(text) == individuals);
    CHECK(MonaLisa::textId(text) == MonaLisa::textId(MonaLisa::startPopulationText(individuals)));
    CHECK(MonaLisa::textId(text) != MonaLisa::textId(text + "0"));
    CHECK(MonaLisa::textId(text).size() == 32);
    CHECK_THROWS(MonaLisa::readStartPopulation("0.5 x\n"));
}

TEST_CASE(
    "A start population keeps its last individual without a final line end",
    "[examples][monalisa]"
) {
    using Catch::Matchers::ContainsSubstring;
    using values = std::vector<std::vector<gimage_fp_t>>;
    CHECK(MonaLisa::readStartPopulation("0.5 0.25") == values{{0.5, 0.25}});
    CHECK(MonaLisa::readStartPopulation("0.5 0.25\n0.75 1") == values{{0.5, 0.25}, {0.75, 1}});
    CHECK(MonaLisa::readStartPopulation("0.5 0.25\n0.75 1\n") == values{{0.5, 0.25}, {0.75, 1}});
    // An empty line in the middle would be an individual without values: it is refused by number
    CHECK_THROWS_WITH(
        MonaLisa::readStartPopulation("0.5\n\n0.75\n"),
        ContainsSubstring("line 2 holds no value")
    );
    // A file without an individual would start the run from a random population: refused
    CHECK_THROWS_WITH(MonaLisa::readStartPopulation(""), ContainsSubstring("no individual"));
    // A file with Windows line ends holds the same individuals
    CHECK(
        MonaLisa::readStartPopulation("0.5 0.25\r\n0.75 1\r\n") == values{{0.5, 0.25}, {0.75, 1}}
    );
    // Two numbers without a blank between them are none, instead of two others
    for(std::string const line : {"0.5 0.2.5", "1-2", "0,5"}) {
        CHECK_THROWS_WITH(
            MonaLisa::readStartPopulation("0.5 0.25\n" + line + "\n"),
            ContainsSubstring("not a number in line 2")
        );
    }
}
