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

/********************************************************************************
 * Tests of dietrich's plot description (GPlotSpec, GDataLog, makePlotter, the plotters and
 * the designer) and of every emitter: the ROOT, gnuplot, matplotlib and Octave scripts and
 * the data export. They assert on the emitted text directly, on purpose -- a code generator
 * is correct when it writes the text its tool accepts -- and need none of the tools. A red
 * case names a plot feature whose text changed or got lost. Whether the real tools accept
 * the text is checked by the validity tests of the GPlotDesignerTest program
 * (GPlotDesignerRootValidity and its siblings, registered only when the tool is found).
 ********************************************************************************/

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <memory>
#include <regex>
#include <span>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "dietrich/GPlotDesigner.hpp"

#include "common/GJsonIO.hpp" // parseJsonString(): the JSON a spec and a manifest write must parse
#include "common/testing/GStandardTests.hpp"

using namespace Gem::Common;
using namespace Gem::Dietrich; // the plotting types under test live here

namespace {
/**
 * The ROOT macro of one pad that holds @p p (and its overlays).
 * @param p The pad's primary plotter
 * @return The macro
 */
std::string rootMacroOf(const std::shared_ptr<GBasePlotter> &p) {
    GPlotDesigner gpd("one pad", 1, 1);
    gpd.registerPlotter(p);
    return gpd.plot();
}

/**
 * The manifest of a CSV data export: the JSON of its first line, `# manifest.json: {...}`.
 * @param csv The export
 * @return The manifest
 */
boost::json::object csvManifest(const std::string &csv) {
    const std::string prefix = "# manifest.json: ";
    REQUIRE(csv.starts_with(prefix));
    const auto end = csv.find('\n');
    return parseJsonString(csv.substr(prefix.size(), end - prefix.size()), "csv manifest")
        .as_object();
}

/**
 * A JSON string as a std::string.
 * @param v The JSON value, a string
 * @return Its text
 */
std::string textOf(const boost::json::value &v) {
    return std::string(v.as_string());
}

/**
 * The manifest entry of the first series of a CSV data export.
 * @param csv The export
 * @return The entry
 */
boost::json::object firstSeriesOf(const std::string &csv) {
    return csvManifest(csv).at("series").as_array().at(0).as_object();
}
} // namespace

/******************************************************************************/
// User strings must be escaped before they go into a ROOT C-string literal.
TEST_CASE("GPlotDesigner escapes user strings in emitted ROOT literals", "[plotting]") {
    auto const g = std::make_shared<GGraph2D>();
    *g &std::tuple<double, double>(1.0, 2.0);
    g->setXAxisLabel(std::string("a\"b"));        // an embedded double quote
    g->setPlotLabel(std::string("line1\nline2")); // an embedded newline

    const std::string s = rootMacroOf(g);

    // The quote is backslash-escaped (a\"b), never a bare a"b that closes the literal early.
    CHECK(s.contains("a\\\"b"));
    // The newline is emitted as the two characters backslash-n, not a raw line break.
    CHECK(s.contains("line1\\nline2"));
    CHECK(!s.contains("line1\nline2"));
}

/******************************************************************************/
// Coordinates are emitted at full (round-trippable) precision, not the
// default 6 significant digits, and locale-independently.
TEST_CASE("GPlotDesigner emits full-precision coordinates", "[plotting]") {
    auto const g = std::make_shared<GGraph2D>();
    *g &std::tuple<double, double>(1.0 / 3.0, 2.0 / 3.0);

    const std::string s = rootMacroOf(g);

    // 6-significant-digit default would render 0.333333; full precision keeps many more digits.
    CHECK(s.contains("3333333333"));
    // Locale-independent: the decimal separator is a dot, never a comma.
    CHECK(!s.contains("0,33333"));
}

/******************************************************************************/
// The GGraph3D poly-line must receive every data point, including the first (no point 0 dropped,
// no origin vertex left in its place).
TEST_CASE("GGraph3D poly-line emits every point including the first", "[plotting]") {
    auto const g = std::make_shared<GGraph3D>();
    g->setDrawLines(true);
    *g &std::tuple<double, double, double>(1., 1., 1.);
    *g &std::tuple<double, double, double>(2., 2., 2.);
    *g &std::tuple<double, double, double>(3., 3., 3.);

    const std::string s = rootMacroOf(g);

    const std::string::size_type poly = s.find("TPolyLine3D");
    REQUIRE(poly != std::string::npos);

    // Count the poly-line's SetPoint() calls (those after the TPolyLine3D declaration).
    std::size_t n = 0;
    for(std::string::size_type pos = s.find("->SetPoint(", poly); pos != std::string::npos;
        pos = s.find("->SetPoint(", pos + 1)) {
        ++n;
    }
    CHECK(n == 3); // all three points
    // Index 0 is the FIRST data point (1,1,1), not the second.
    CHECK(s.find("->SetPoint(0, 1, 1, 1)", poly) != std::string::npos);
}

/******************************************************************************/
// A TGraph2D owns no axes: GetXaxis() reaches into an internal histogram that ROOT REBUILDS when
// the graph is painted with a surface / colour-map option, which discards any title set
// beforehand. The axis titles must therefore be emitted after the draw command AND after the pad
// update that forces the painting; set before the draw, every SURF*/COLZ plot -- e.g. a scanned
// fitness landscape -- comes out with unlabelled axes.
TEST_CASE("GGraph3D sets its axis titles after the draw command", "[plotting]") {
    auto const g = std::make_shared<GGraph3D>();
    g->setXAxisLabel(std::string("x_axis"));
    g->setYAxisLabel(std::string("y_axis"));
    g->setZAxisLabel(std::string("z_axis"));
    g->setDrawingArguments(std::string("SURF2Z"));
    *g &std::tuple<double, double, double>(1., 1., 1.);

    const std::string s = rootMacroOf(g);

    const std::string::size_type draw = s.find("->Draw(\"SURF2Z\")");
    REQUIRE(draw != std::string::npos);

    // The pad update between them is what forces the painting the titles must survive.
    const std::string::size_type update = s.find("gPad->Update();");
    REQUIRE(update != std::string::npos);
    CHECK(update > draw);

    for(const auto *axis : {"x_axis", "y_axis", "z_axis"}) {
        const std::string::size_type title = s.find(axis);
        REQUIRE(title != std::string::npos);
        CHECK(title > update); // a title set before the draw would be discarded
    }
}

/******************************************************************************/
// Function plotters emit a QUOTED draw option, and the 2D plotter honours its configured drawing
// arguments (an unquoted option, or for 2D an empty one, is wrong).
TEST_CASE("function plotters emit a quoted and honoured draw option", "[plotting]") {
    const std::tuple<double, double> rx(-1., 1.);
    const std::tuple<double, double> ry(-1., 1.);

    auto const f2 = std::make_shared<GFunctionPlotter2D>("x*y", rx, ry);
    f2->setDrawingArguments("surf1");
    CHECK(rootMacroOf(f2).contains("->Draw(\"surf1\")"));

    auto const f1 = std::make_shared<GFunctionPlotter1D>("sin(x)", rx);
    f1->setDrawingArguments("L");
    CHECK(rootMacroOf(f1).contains("->Draw(\"L\")"));
}

/******************************************************************************/
// An auto-ranged histogram with no data must throw (not dereference end()).
TEST_CASE("auto-ranged histogram with no data throws instead of UB", "[plotting]") {
    // 10 bins, no data added -> default min==max -> auto-range path
    CHECK_THROWS(rootMacroOf(std::make_shared<GHistogram1D>(10)));
}

/******************************************************************************/
// The generic project<I>() implementation must produce correctly labelled, fully
// filled projections for every axis, on both the explicit-range and the
// auto-range (boundaries derived via getMinMax) path.
TEST_CASE("project<I> yields labelled 1-d projections for every axis", "[plotting]") {
    GGraph4D g;
    g.setPlotLabel("traj");
    g.setXAxisLabel("a");
    g.setYAxisLabel("b");
    g.setZAxisLabel("c");
    g.add(1., 10., 100., 1000.);
    g.add(2., 20., 200., 2000.);
    g.add(3., 30., 300., 3000.);

    auto const px = g.projectX(10, {0., 4.});
    auto const py = g.projectY(10, {}); // default range -> auto-ranged from the data
    auto const pz = g.projectZ(10, {});
    auto const pw = g.projectW(10, {});

    CHECK(px->currentSize() == 3);
    CHECK(pw->currentSize() == 3);
    CHECK(px->xAxisLabel() == "a");
    CHECK(py->xAxisLabel() == "b");
    CHECK(pz->xAxisLabel() == "c");
    CHECK(pw->xAxisLabel() == "w"); // no fourth GBasePlotter axis label
    CHECK(px->yAxisLabel() == "Number of entries");
    CHECK(px->plotLabel() == "traj / x-projection");
    CHECK(pw->plotLabel() == "traj / w-projection");

    // The two-axis collectors (histogram header) share the same implementation
    GGraph2D g2;
    g2.setPlotLabel("xy");
    g2.setYAxisLabel("y");
    g2.add(1., 5.);
    g2.add(2., 6.);
    auto const p2y = g2.projectY(4, {});
    CHECK(p2y->currentSize() == 2);
    CHECK(p2y->xAxisLabel() == "y");
    CHECK(p2y->plotLabel() == "xy / y-projection");
}

/******************************************************************************/
// The gnuplot backend emits a valid gnuplot script for graph plotters.
TEST_CASE("gnuplot backend emits a multiplot script for a GGraph2D", "[plotting]") {
    auto const g = std::make_shared<GGraph2D>();
    (*g) & std::tuple<double, double>(1.0, 2.0);
    (*g) & std::tuple<double, double>(3.0, 4.0);
    g->setPlotLabel(std::string("a\"b")); // an embedded double quote (must be escaped)
    g->setXAxisLabel(std::string("the x axis"));

    GPlotDesigner gpd("gnuplot graphs", 1, 1);
    gpd.setPlotBackend(PlotBackend::GNUPLOT);
    gpd.registerPlotter(g);

    const std::string s = gpd.plot();

    // The multiplot grid is present; the data is a named datablock (NOT an inline '-' inside multiplot,
    // which gnuplot cannot read) referenced by a 2-d plot command.
    CHECK(s.contains("set multiplot"));
    CHECK(s.contains("$D0 << EOD"));
    CHECK(s.contains("plot $D0 "));
    CHECK(!s.contains("plot '-'"));
    CHECK(s.contains("unset multiplot"));
    // The data rows are present (in the datablock).
    CHECK(s.contains("1 2"));
    CHECK(s.contains("3 4"));
    // Labels are gnuplot-escaped (a\"b), never a bare a"b that closes the literal early.
    CHECK(s.contains("a\\\"b"));
    CHECK(s.contains("the x axis"));
}

/******************************************************************************/
// A copy, and an assigned designer, emit through the backend of their source: a copy of a gnuplot
// designer emits gnuplot, not ROOT.
TEST_CASE("a copied or assigned designer keeps its source's backend", "[plotting][copy]") {
    auto const g = std::make_shared<GGraph2D>();
    (*g) & std::tuple<double, double>(1.0, 2.0);

    GPlotDesigner gpd("gnuplot copy", 1, 1);
    gpd.setPlotBackend(PlotBackend::GNUPLOT);
    gpd.registerPlotter(g);
    const std::string original = gpd.plot();
    REQUIRE(original.contains("set multiplot"));

    const GPlotDesigner copied(gpd);
    CHECK(copied.plot() == original);

    GPlotDesigner assigned("assigned", 1, 1);
    assigned = gpd;
    CHECK(assigned.plot() == original);
}

/******************************************************************************/
// The gnuplot backend uses splot for a GGraph3D.
TEST_CASE("gnuplot backend uses splot for a GGraph3D", "[plotting]") {
    auto const g = std::make_shared<GGraph3D>();
    (*g) & std::tuple<double, double, double>(1.0, 2.0, 3.0);

    GPlotDesigner gpd("gnuplot 3d", 1, 1);
    gpd.setPlotBackend(PlotBackend::GNUPLOT);
    gpd.registerPlotter(g);

    const std::string s = gpd.plot();
    CHECK(s.contains("$D0 << EOD"));
    CHECK(s.contains("splot $D0 "));
    CHECK(s.contains("1 2 3"));
}

/******************************************************************************/
// The gnuplot backend rejects non-graph plotters (histograms, functions).
TEST_CASE("gnuplot backend throws for non-graph plotters", "[plotting]") {
    {
        auto const h = std::make_shared<GHistogram1D>(10, 0.0, 1.0);
        (*h) & 0.5;
        GPlotDesigner gpd("gnuplot hist", 1, 1);
        gpd.setPlotBackend(PlotBackend::GNUPLOT);
        gpd.registerPlotter(h);
        CHECK_THROWS(gpd.plot());
    }
    {
        const std::tuple<double, double> rx(-1., 1.);
        auto const f = std::make_shared<GFunctionPlotter1D>("sin(x)", rx);
        GPlotDesigner gpd("gnuplot func", 1, 1);
        gpd.setPlotBackend(PlotBackend::GNUPLOT);
        gpd.registerPlotter(f);
        CHECK_THROWS(gpd.plot());
    }
}

/******************************************************************************/
// The matplotlib backend emits a headless, Agg-selected Python script for a GGraph2D,
// with escaped labels and an axes plot call.
TEST_CASE("matplotlib backend emits a headless plot script for a GGraph2D", "[plotting]") {
    auto const g = std::make_shared<GGraph2D>();
    (*g) & std::tuple<double, double>(1.0, 2.0);
    (*g) & std::tuple<double, double>(3.0, 4.0);
    g->setPlotLabel(std::string("a\"b")); // an embedded double quote (must be escaped)
    g->setXAxisLabel(std::string("the x axis"));

    GPlotDesigner gpd("matplotlib graphs", 1, 1);
    gpd.setPlotBackend(PlotBackend::MATPLOTLIB);
    gpd.registerPlotter(g);

    const std::string s = gpd.plot();

    // The script selects the headless Agg backend BEFORE importing pyplot, builds a figure with a
    // subplot, and plots into the axes -- but never calls savefig (terminal-agnostic).
    CHECK(s.contains("matplotlib.use(\"Agg\")"));
    CHECK(s.contains("add_subplot("));
    CHECK(s.contains(".plot("));
    CHECK(!s.contains("savefig"));
    // The data values are present in the emitted list literals, x and y each in its own.
    CHECK(s.contains("[1, 3]"));
    CHECK(s.contains("[2, 4]"));
    // Labels are python-escaped (a\"b), never a bare a"b that closes the literal early.
    CHECK(s.contains("a\\\"b"));
    CHECK(s.contains("the x axis"));
}

/******************************************************************************/
// The matplotlib backend uses a 3-d projection for a GGraph3D.
TEST_CASE("matplotlib backend uses a 3d projection for a GGraph3D", "[plotting]") {
    auto const g = std::make_shared<GGraph3D>();
    (*g) & std::tuple<double, double, double>(1.0, 2.0, 3.0);

    GPlotDesigner gpd("matplotlib 3d", 1, 1);
    gpd.setPlotBackend(PlotBackend::MATPLOTLIB);
    gpd.registerPlotter(g);

    const std::string s = gpd.plot();
    CHECK(s.contains("projection=\"3d\""));
    CHECK(s.contains("set_zlabel("));
}

/******************************************************************************/
// The matplotlib backend emits ax.hist / ax.hist2d for the histogram plotters.
TEST_CASE("matplotlib backend emits hist calls for histograms", "[plotting]") {
    {
        auto const h = std::make_shared<GHistogram1D>(7, 0.0, 1.0);
        (*h) & 0.25;
        (*h) & 0.75;
        GPlotDesigner gpd("matplotlib hist1d", 1, 1);
        gpd.setPlotBackend(PlotBackend::MATPLOTLIB);
        gpd.registerPlotter(h);

        const std::string s = gpd.plot();
        // A 1-d histogram is a flat (non-3d) Axes with an ax.hist(...) call honouring the bin count.
        CHECK(s.contains(".hist("));
        CHECK(s.contains("bins=7"));
        CHECK(!s.contains("projection=\"3d\""));
    }
    {
        auto const h = std::make_shared<GHistogram2D>(5, 3, 0.0, 1.0, 0.0, 1.0);
        (*h) & std::tuple<double, double>(0.25, 0.5);
        GPlotDesigner gpd("matplotlib hist2d", 1, 1);
        gpd.setPlotBackend(PlotBackend::MATPLOTLIB);
        gpd.registerPlotter(h);

        const std::string s = gpd.plot();
        // A 2-d histogram uses ax.hist2d(...) with the per-axis bin counts and a colourbar.
        CHECK(s.contains(".hist2d("));
        CHECK(s.contains("bins=[5, 3]"));
        CHECK(s.contains("colorbar("));
    }
}

/******************************************************************************/
// Function plotters are a ROOT-only capability: the matplotlib backend refuses them.
TEST_CASE("matplotlib backend throws for function plotters", "[plotting]") {
    const std::tuple<double, double> rx(-1., 1.);
    auto const f = std::make_shared<GFunctionPlotter1D>("sin(x)", rx);
    GPlotDesigner gpd("matplotlib func", 1, 1);
    gpd.setPlotBackend(PlotBackend::MATPLOTLIB);
    gpd.registerPlotter(f);
    CHECK_THROWS(gpd.plot());
}

/******************************************************************************/
// The Octave backend emits a base-function .m script for a GGraph2D, with a figure, a
// subplot, a plot() call, a doubled-apostrophe label and no trailing print (terminal-agnostic).
TEST_CASE("octave backend emits a .m script for a GGraph2D", "[plotting]") {
    auto const g = std::make_shared<GGraph2D>();
    (*g) & std::tuple<double, double>(1.0, 2.0);
    (*g) & std::tuple<double, double>(3.0, 4.0);
    g->setPlotLabel(std::string("a'b")); // an embedded apostrophe (must be doubled)
    g->setXAxisLabel(std::string("the x axis"));

    GPlotDesigner gpd("octave graphs", 1, 1);
    gpd.setPlotBackend(PlotBackend::OCTAVE);
    gpd.registerPlotter(g);

    const std::string s = gpd.plot();

    // A figure with a subplot and a plot() call, but never a print/saveas (terminal-agnostic).
    CHECK(s.contains("figure();"));
    CHECK(s.contains("subplot("));
    CHECK(s.contains("plot("));
    CHECK(!s.contains("print("));
    CHECK(!s.contains("saveas("));
    // The x values land in an inline row-vector literal.
    CHECK(s.contains("[1, 3]"));
    // Labels are octave-escaped (a''b), never a bare a'b that would close the literal early.
    CHECK(s.contains("a''b"));
    CHECK(s.contains("the x axis"));
    // The emitter advertises the .m extension.
    CHECK(GOctaveEmitter{}.fileExtension() == std::string(".m"));
}

/******************************************************************************/
// The Octave backend uses plot3 + zlabel for a GGraph3D.
TEST_CASE("octave backend uses plot3 for a GGraph3D", "[plotting]") {
    auto const g = std::make_shared<GGraph3D>();
    (*g) & std::tuple<double, double, double>(1.0, 2.0, 3.0);

    GPlotDesigner gpd("octave 3d", 1, 1);
    gpd.setPlotBackend(PlotBackend::OCTAVE);
    gpd.registerPlotter(g);

    const std::string s = gpd.plot();
    CHECK(s.contains("plot3("));
    CHECK(s.contains("zlabel("));
}

/******************************************************************************/
// The Octave backend emits hist() for a 1-d histogram and a base accumarray-based 2-d
// histogram (no hist3 toolbox dependency) for a 2-d histogram.
TEST_CASE("octave backend emits histogram calls for histograms", "[plotting]") {
    {
        auto const h = std::make_shared<GHistogram1D>(7, 0.0, 1.0);
        (*h) & 0.25;
        (*h) & 0.75;
        GPlotDesigner gpd("octave hist1d", 1, 1);
        gpd.setPlotBackend(PlotBackend::OCTAVE);
        gpd.registerPlotter(h);

        const std::string s = gpd.plot();
        // A 1-d histogram uses hist() honouring the bin count: 7 bins over its range of 0 to 1.
        CHECK(s.contains("hist("));
        CHECK(s.contains("linspace(0, 1, 8)"));
    }
    {
        auto const h = std::make_shared<GHistogram2D>(5, 3, 0.0, 1.0, 0.0, 1.0);
        (*h) & std::tuple<double, double>(0.25, 0.5);
        GPlotDesigner gpd("octave hist2d", 1, 1);
        gpd.setPlotBackend(PlotBackend::OCTAVE);
        gpd.registerPlotter(h);

        const std::string s = gpd.plot();
        // A 2-d histogram is binned with histc + accumarray (base only, no hist3) and drawn
        // with imagesc + a colourbar; the per-axis bin counts come from the spec.
        CHECK(s.contains("accumarray("));
        CHECK(s.contains("imagesc("));
        CHECK(s.contains("colorbar;"));
        CHECK(s.contains("nbx_ = 5; nby_ = 3;"));
    }
}

/******************************************************************************/
// The Octave script must run in MATLAB as well, which refuses an identifier that begins with an
// underscore; guards against any plot kind's call naming such a variable.
TEST_CASE(
    "the Octave script of every plot kind names no variable with a leading underscore",
    "[plotting]"
) {
    auto const g2 = std::make_shared<GGraph2D>();
    (*g2) & std::tuple<double, double>(1.0, 2.0);
    auto const g2e = std::make_shared<GGraph2ED>();
    (*g2e) & std::tuple<double, double, double, double>(1.0, 0.1, 2.0, 0.2);
    auto const g3 = std::make_shared<GGraph3D>();
    (*g3) & std::tuple<double, double, double>(1.0, 2.0, 3.0);
    auto const g4 = std::make_shared<GGraph4D>();
    g4->add(1., 2., 3., 4.);
    auto const h1 = std::make_shared<GHistogram1D>(5, 0.0, 1.0);
    (*h1) & 0.5;
    auto const h1i = std::make_shared<GHistogram1I>(5, 0.0, 10.0);
    (*h1i) & static_cast<std::int32_t>(2);
    auto const h2 = std::make_shared<GHistogram2D>(5, 3, 0.0, 1.0, 0.0, 1.0);
    (*h2) & std::tuple<double, double>(0.25, 0.5);

    GPlotDesigner gpd("octave every kind", 4, 2);
    gpd.setPlotBackend(PlotBackend::OCTAVE);
    for(const std::shared_ptr<GBasePlotter> &p :
        std::vector<std::shared_ptr<GBasePlotter>>{g2, g2e, g3, g4, h1, h1i, h2}) {
        gpd.registerPlotter(p);
    }
    const std::string s = gpd.plot();

    std::istringstream lines(s);
    std::string line;
    while(std::getline(lines, line)) {
        INFO(line);
        CHECK_FALSE(std::regex_search(line, std::regex("(^|[^A-Za-z0-9_])_[A-Za-z]")));
    }
}

/******************************************************************************/
// Function plotters are a ROOT-only capability: the Octave backend refuses them.
TEST_CASE("octave backend throws for function plotters", "[plotting]") {
    const std::tuple<double, double> rx(-1., 1.);
    auto const f = std::make_shared<GFunctionPlotter1D>("sin(x)", rx);
    GPlotDesigner gpd("octave func", 1, 1);
    gpd.setPlotBackend(PlotBackend::OCTAVE);
    gpd.registerPlotter(f);
    CHECK_THROWS(gpd.plot());
}

/******************************************************************************/
// The CSV backend exports the raw series data: the manifest as the first line, then
// a column-name row and the data rows for a GGraph2D (NOT a rendered plot).
TEST_CASE("data backend (CSV) emits the raw series data for a GGraph2D", "[plotting]") {
    auto const g = std::make_shared<GGraph2D>();
    (*g) & std::tuple<double, double>(1.0, 2.0);
    (*g) & std::tuple<double, double>(3.0, 4.0);
    g->setPlotLabel(std::string("my series"));

    GPlotDesigner gpd("data csv", 1, 1);
    gpd.setDataFormat(DataFormat::CSV);
    gpd.registerPlotter(g);

    const std::string s = gpd.plot();

    // The manifest records the title and the pad grid, and per series its name, plot kind, role,
    // columns and pad / overlay placement, and the script that draws the export.
    const auto manifest = csvManifest(s);
    const auto &canvas = manifest.at("canvas").as_object();
    CHECK(canvas.at("label").as_string() == "data csv");
    CHECK(canvas.at("c_x_div").to_number<int>() == 1);
    CHECK(canvas.at("c_y_div").to_number<int>() == 1);
    const auto series = firstSeriesOf(s);
    CHECK(series.at("name").as_string() == "my series");
    CHECK(series.at("kind").as_string() == "GRAPH_2D");
    CHECK(series.at("role").as_string() == "xy");
    CHECK(series.at("columns").as_array() == boost::json::array{"x", "y"});
    CHECK(series.at("pad").to_number<int>() == 0);
    CHECK(series.at("secondary").as_bool() == false);
    CHECK(textOf(manifest.at("matplotlib")).contains(R"(_data["series_0"][:, 1])"));
    // The column-name header row, on a line of its own.
    CHECK(s.contains("\nx,y\n"));
    // The data rows, full precision, dot decimal separator.
    CHECK(s.contains("1,2"));
    CHECK(s.contains("3,4"));
    // No data is written into the manifest's script, and no other backend's text is in the export.
    CHECK(!textOf(manifest.at("matplotlib")).contains("[1, 3]"));
    CHECK(!s.contains("TCanvas"));
}

/******************************************************************************/
// GPlotSpec: a GGraph2D reports kind==GRAPH_2D with columns {"x","y"}, and its
// toJson() carries the kind string and the (escaped) label.
TEST_CASE("GGraph2D reports a GRAPH_2D GPlotSpec", "[plotting]") {
    GGraph2D g;
    g.setPlotLabel(std::string("a\"b")); // an embedded double quote (must be escaped in JSON)
    g.setXAxisLabel(std::string("the x axis"));

    const GPlotSpec spec = g.plotSpec();
    CHECK(spec.kind == PlotKind::GRAPH_2D);
    CHECK(spec.role == std::string("xy"));
    CHECK(spec.columns == std::vector<std::string>({"x", "y"}));
    CHECK(spec.name == std::string("a\"b"));
    CHECK(spec.x_label == std::string("the x axis"));
    CHECK_FALSE(spec.n_bins_x.has_value());

    const std::string j = spec.toJson();
    // The kind string is present.
    CHECK(j.contains("GRAPH_2D"));
    // The embedded quote is JSON-escaped (a\"b), never a bare a"b closing the string early.
    CHECK(j.contains("a\\\"b"));
    // The column names appear in the JSON.
    CHECK(j.contains("\"x\""));
    CHECK(j.contains("\"y\""));
}

/******************************************************************************/
// GPlotSpec: a GHistogram1D reports kind==HIST_1D and carries its bin count in n_bins_x.
TEST_CASE("GHistogram1D reports a HIST_1D GPlotSpec with n_bins_x", "[plotting]") {
    GHistogram1D const h(7, 0.0, 1.0);

    const GPlotSpec spec = h.plotSpec();
    CHECK(spec.kind == PlotKind::HIST_1D);
    CHECK(spec.role == std::string("distribution"));
    REQUIRE(spec.n_bins_x.has_value());
    CHECK(spec.n_bins_x.value() == 7);

    const std::string j = spec.toJson();
    CHECK(j.contains("HIST_1D"));
    CHECK(j.contains("\"n_bins_x\": 7"));
}

/******************************************************************************/
// toJson() keeps small numbers (with six fixed decimals, a range of 1e-7 would become 0.000000)
// and escapes every control character, not only \n, \r, \t, so the text stays JSON.
TEST_CASE("GPlotSpec toJson keeps small numbers and escapes control characters", "[plotting]") {
    GPlotSpec spec(PlotKind::HIST_1D);
    spec.x_label = std::string(
        "a\x01"
        "b"
    );
    spec.range_x = std::make_tuple(1e-7, 2e-7);
    spec.marker_size = std::make_tuple(0.123456789, 3e-9);

    boost::json::value parsed;
    REQUIRE_NOTHROW(parsed = parseJsonString(spec.toJson(), "GPlotSpec::toJson()"));
    auto const &obj = parsed.as_object();
    CHECK(
        obj.at("x_label").as_string() == "a\x01"
                                         "b"
    );
    auto const &range = obj.at("range_x").as_array();
    CHECK(range.at(0).to_number<double>() == 1e-7);
    CHECK(range.at(1).to_number<double>() == 2e-7);
    auto const &marker = obj.at("marker_size").as_array();
    CHECK(marker.at(0).to_number<double>() == 0.123456789);
    CHECK(marker.at(1).to_number<double>() == 3e-9);
}

/******************************************************************************/
// The NPZ manifest is JSON as well when a label holds a control character, and it
// carries a small histogram range in full.
TEST_CASE("data backend (NPZ) writes a manifest that parses", "[plotting]") {
    auto const h = std::make_shared<GHistogram1D>(7, 1e-7, 2e-7);
    (*h) & 1.5e-7;

    GPlotDesigner gpd(
        std::string(
            "canvas\x02"
            "label"
        ),
        1,
        1
    );
    gpd.setDataFormat(DataFormat::NPZ);
    gpd.registerPlotter(h);
    const std::string s = gpd.plot();

    // The archive is stored uncompressed: the manifest's bytes follow its name in the local file
    // header and end where the central directory begins.
    std::string const member = "manifest.json";
    auto const begin = s.find(member);
    REQUIRE(begin != std::string::npos);
    auto const end = s.find(std::string("PK\x01\x02", 4), begin);
    REQUIRE(end != std::string::npos);
    std::string const manifest = s.substr(begin + member.size(), end - begin - member.size());

    boost::json::value parsed;
    REQUIRE_NOTHROW(parsed = parseJsonString(manifest, "manifest.json"));
    auto const &obj = parsed.as_object();
    CHECK(
        obj.at("canvas").as_object().at("label").as_string() == "canvas\x02"
                                                                "label"
    );
    auto const &series = obj.at("series").as_array();
    REQUIRE(series.size() == 1);
    auto const &entry = series.at(0).as_object();
    CHECK(entry.at("kind").as_string() == "HIST_1D");
    CHECK(entry.at("pad").to_number<std::size_t>() == 0);
    auto const &range = entry.at("range_x").as_array();
    CHECK(range.at(0).to_number<double>() == 1e-7);
    CHECK(range.at(1).to_number<double>() == 2e-7);
}

/******************************************************************************/
// The NPZ backend produces a non-empty binary numpy .npz archive: the bytes
// begin with the ZIP local-file-header signature "PK\x03\x04".
TEST_CASE("data backend (NPZ) emits a non-empty ZIP/.npz archive", "[plotting]") {
    auto const g = std::make_shared<GGraph2D>();
    (*g) & std::tuple<double, double>(1.0, 2.0);
    (*g) & std::tuple<double, double>(3.0, 4.0);

    GPlotDesigner gpd("data npz", 1, 1);
    gpd.setDataFormat(DataFormat::NPZ);
    gpd.registerPlotter(g);

    const std::string s = gpd.plot();

    REQUIRE(s.size() > 4);
    // The .npz is an uncompressed ZIP: it begins with the local file header signature.
    CHECK(s.compare(0, 4, std::string("PK\x03\x04", 4)) == 0);
    // It is a real archive: an end-of-central-directory record ("PK\x05\x06") is present.
    CHECK(s.contains(std::string("PK\x05\x06", 4)));
    // The .npy member magic and the manifest member name are embedded.
    CHECK(s.contains(std::string("\x93NUMPY", 6)));
    CHECK(s.contains("manifest.json"));
}

/******************************************************************************/
// The numbers of a .npy member are little-endian, as its header (`<f8`) says, on every host, not
// in the byte order of the machine. The bytes of known values are pinned.
TEST_CASE("data backend (NPZ) writes the numbers of a .npy little-endian", "[plotting]") {
    auto const g = std::make_shared<GGraph2D>();
    (*g) & std::tuple<double, double>(1.0, -2.5);

    GPlotDesigner gpd("data npz", 1, 1);
    gpd.setDataFormat(DataFormat::NPZ);
    gpd.registerPlotter(g);
    const std::string s = gpd.plot();

    // The member: the magic (6 bytes), the version (2), the length of the header (2, LE), the
    // header, then the data of the one row in C order: x, then y.
    auto const npy = s.find(std::string("\x93NUMPY", 6));
    REQUIRE(npy != std::string::npos);
    REQUIRE(s.size() > npy + 10);
    std::size_t const header_length =
        static_cast<unsigned char>(s[npy + 8]) +
        (static_cast<std::size_t>(static_cast<unsigned char>(s[npy + 9])) << 8);
    CHECK((10 + header_length) % 64 == 0);
    CHECK(s.substr(npy + 10, header_length).contains("'descr': '<f8'"));
    std::string const data{
        "\x00\x00\x00\x00\x00\x00\xF0\x3F"  // 1.0  (binary64 0x3FF0000000000000)
        "\x00\x00\x00\x00\x00\x00\x04\xC0", // -2.5 (binary64 0xC004000000000000)
        16
    };
    CHECK(s.substr(npy + 10 + header_length, data.size()) == data);
}

/******************************************************************************/
// dataColumns(): a plotter reports type-tagged (float64 / int32) views of its columns in
// storage order; a dataless plotter reports an empty list.
TEST_CASE("dataColumns reports columns generically in storage order", "[plotting]") {
    // GGraph2ED stores four float64 columns (x, ex, y, ey) -- the tricky reorder case.
    GGraph2ED g;
    g &std::tuple<double, double, double, double>(1.0, 0.1, 2.0, 0.2);
    g &std::tuple<double, double, double, double>(3.0, 0.3, 4.0, 0.4);

    const auto cols = g.dataColumns();
    REQUIRE(cols.size() == 4); // matches plotSpec().columns {"x","ex","y","ey"}
    CHECK(g.plotSpec().columns.size() == cols.size());
    // Each column is the float64 alternative of the type-tagged variant.
    const auto *x = std::get<const std::vector<double> *>(cols[0]);
    REQUIRE(x->size() == 2);
    CHECK((*x)[0] == 1.0);                                              // x
    CHECK((*std::get<const std::vector<double> *>(cols[1]))[0] == 0.1); // ex
    CHECK((*std::get<const std::vector<double> *>(cols[2]))[0] == 2.0); // y
    CHECK((*std::get<const std::vector<double> *>(cols[3]))[1] == 0.4); // ey

    // The integer histogram exports its samples as a TRUE int32 column.
    GHistogram1I hi(5, 0.0, 10.0);
    hi &static_cast<std::int32_t>(2);
    hi &static_cast<std::int32_t>(7);
    const auto icols = hi.dataColumns();
    REQUIRE(icols.size() == 1);
    const auto *iv = std::get<const std::vector<std::int32_t> *>(icols[0]); // int32 alternative
    REQUIRE(iv->size() == 2);
    CHECK((*iv)[0] == 2);
    CHECK((*iv)[1] == 7);

    // A function plotter holds no sample columns at all.
    GFunctionPlotter1D const fp(std::string("x^2"), std::tuple<double, double>(-1.0, 1.0));
    CHECK(fp.dataColumns().empty());
}

/******************************************************************************/
// makePlotter(): the inverse of plotSpec(). A plotter -> spec -> makePlotter round-trip
// reproduces the same plotSpec() (kind, role, labels, columns, bins).
TEST_CASE("makePlotter reconstructs a plotter from its GPlotSpec", "[plotting]") {
    SECTION("graph round-trips kind/labels/columns") {
        GGraph2ED orig;
        orig.setPlotLabel(std::string("err series"));
        orig.setXAxisLabel(std::string("xx"));
        orig.setYAxisLabel(std::string("yy"));
        orig.setDrawingArguments(std::string("AP"));

        const GPlotSpec spec = orig.plotSpec();
        const auto rebuilt = makePlotter(spec);
        REQUIRE(rebuilt != nullptr);

        const GPlotSpec rspec = rebuilt->plotSpec();
        CHECK(rspec.kind == PlotKind::GRAPH_2D_ERR);
        CHECK(rspec.role == spec.role);
        CHECK(rspec.name == std::string("err series"));
        CHECK(rspec.x_label == std::string("xx"));
        CHECK(rspec.y_label == std::string("yy"));
        CHECK(rspec.drawing_args == std::string("AP"));
        CHECK(rspec.columns == spec.columns);
        // The rebuilt plotter is empty (no data carried by the spec).
        CHECK(std::get<const std::vector<double> *>(rebuilt->dataColumns()[0])->empty());
    }

    SECTION("auto-ranged histogram round-trips its bin counts (no range)") {
        GHistogram2D const orig(6, 8);
        const GPlotSpec spec = orig.plotSpec();
        CHECK_FALSE(spec.range_x.has_value()); // auto-ranged -> no fixed range carried
        CHECK_FALSE(spec.range_y.has_value());
        const auto rebuilt = makePlotter(spec);

        const GPlotSpec rspec = rebuilt->plotSpec();
        CHECK(rspec.kind == PlotKind::HIST_2D);
        REQUIRE(rspec.n_bins_x.has_value());
        REQUIRE(rspec.n_bins_y.has_value());
        CHECK(rspec.n_bins_x.value() == 6);
        CHECK(rspec.n_bins_y.value() == 8);
    }

    SECTION("fixed-range 1-d histogram round-trips its bins AND its range") {
        GHistogram1D const orig(7, -2.0, 3.0);
        const GPlotSpec spec = orig.plotSpec();
        REQUIRE(spec.range_x.has_value());
        CHECK(std::get<0>(spec.range_x.value()) == -2.0);
        CHECK(std::get<1>(spec.range_x.value()) == 3.0);

        const auto rebuilt = makePlotter(spec);
        const auto *h = dynamic_cast<const GHistogram1D *>(rebuilt.get());
        REQUIRE(h != nullptr);
        CHECK(h->nBinsX() == 7);
        CHECK(h->minX() == -2.0);
        CHECK(h->maxX() == 3.0);
    }

    SECTION("fixed-range 2-d histogram round-trips both axis ranges") {
        GHistogram2D const orig(5, 9, -4.0, 4.0, 0.0, 10.0);
        const GPlotSpec spec = orig.plotSpec();
        REQUIRE(spec.range_x.has_value());
        REQUIRE(spec.range_y.has_value());

        const auto rebuilt = makePlotter(spec);
        const auto *h = dynamic_cast<const GHistogram2D *>(rebuilt.get());
        REQUIRE(h != nullptr);
        CHECK(h->nBinsX() == 5);
        CHECK(h->nBinsY() == 9);
        CHECK(h->minX() == -4.0);
        CHECK(h->maxX() == 4.0);
        CHECK(h->minY() == 0.0);
        CHECK(h->maxY() == 10.0);
    }

    SECTION("a fixed-range integer histogram round-trips through its spec") {
        GHistogram1I const orig(5, 0.0, 10.0);
        const GPlotSpec spec = orig.plotSpec();
        REQUIRE(spec.range_x.has_value());

        const auto rebuilt = makePlotter(spec);
        const auto *h = dynamic_cast<const GHistogram1I *>(rebuilt.get());
        REQUIRE(h != nullptr);
        CHECK(h->nBinsX() == 5);
        CHECK(h->minX() == 0.0);
        CHECK(h->maxX() == 10.0);
    }

    SECTION("a function without formula and a range-less integer histogram cannot be rebuilt") {
        GPlotSpec const fspec(PlotKind::FUNCTION_1D);
        CHECK_THROWS(makePlotter(fspec));
        // HIST_1I with no range still cannot be reconstructed (no auto-range form).
        GPlotSpec const ispec(PlotKind::HIST_1I);
        CHECK_THROWS(makePlotter(ispec));
    }
}

/******************************************************************************/
// A function and a 4-d graph report in their GPlotSpec what ROOT draws them from -- the formula,
// its range and sampling; the markers' sizes, order and number -- and makePlotter() rebuilds them
// from it.
TEST_CASE("functions and 4-d graphs report their drawing in the GPlotSpec", "[plotting]") {
    SECTION("a 1-d function") {
        GFunctionPlotter1D f("sin(x)", std::make_tuple(-2., 3.));
        f.setNSamplesX(42);
        const GPlotSpec spec = f.plotSpec();
        CHECK(spec.function == "sin(x)");
        REQUIRE(spec.range_x.has_value());
        CHECK(spec.range_x.value() == std::make_tuple(-2., 3.));
        CHECK(spec.n_bins_x == 42);
        CHECK(spec.toJson().contains("\"function\": \"sin(x)\""));
        const GPlotSpec rebuilt = makePlotter(spec)->plotSpec();
        CHECK(rebuilt.toJson() == spec.toJson());
    }
    SECTION("a 2-d function") {
        GFunctionPlotter2D f("x*y", std::make_tuple(-1., 1.), std::make_tuple(0., 2.));
        f.setNSamplesX(20);
        f.setNSamplesY(30);
        const GPlotSpec spec = f.plotSpec();
        CHECK(spec.function == "x*y");
        REQUIRE(spec.range_y.has_value());
        CHECK(spec.range_y.value() == std::make_tuple(0., 2.));
        CHECK(spec.n_bins_x == 20);
        CHECK(spec.n_bins_y == 30);
        const GPlotSpec rebuilt = makePlotter(spec)->plotSpec();
        CHECK(rebuilt.toJson() == spec.toJson());
    }
    SECTION("a 4-d graph: its markers where they differ from the defaults") {
        GGraph4D const plain;
        const GPlotSpec plain_spec = plain.plotSpec();
        CHECK_FALSE(plain_spec.marker_size.has_value());
        CHECK_FALSE(plain_spec.small_w_large_marker.has_value());
        CHECK_FALSE(plain_spec.n_best.has_value());
        CHECK_FALSE(plain_spec.toJson().contains("marker"));

        GGraph4D g;
        g.setMinMarkerSize(0.25);
        g.setMaxMarkerSize(2.5);
        g.setSmallWLargeMarker(false);
        g.setNBest(3);
        const GPlotSpec spec = g.plotSpec();
        REQUIRE(spec.marker_size.has_value());
        CHECK(spec.marker_size.value() == std::make_tuple(0.25, 2.5));
        CHECK(spec.small_w_large_marker == false);
        CHECK(spec.n_best == 3);
        CHECK(spec.toJson().contains("\"n_best\": 3"));
        CHECK(spec.toJson().contains("\"small_w_large_marker\": false"));
        const auto rebuilt = makePlotter(spec);
        const auto *g4 = dynamic_cast<const GGraph4D *>(rebuilt.get());
        REQUIRE(g4 != nullptr);
        CHECK(g4->minMarkerSize() == 0.25);
        CHECK(g4->maxMarkerSize() == 2.5);
        CHECK_FALSE(g4->smallWLargeMarker());
        CHECK(g4->nBest() == 3);
    }
}

/******************************************************************************/
namespace {
/**
 * A plotter built from a plot spec (makePlotter()), with rows of data.
 * @param spec The spec
 * @param rows Its data, a row per point
 * @return The plotter
 */
std::shared_ptr<GBasePlotter>
fromSpec(const GPlotSpec &spec, const std::vector<std::vector<double>> &rows) {
    std::shared_ptr<GBasePlotter> p = makePlotter(spec);
    for(const auto &row : rows) {
        p->appendRow(row);
    }
    return p;
}

/**
 * @param text A text
 * @param what A piece of it
 * @return How often the piece occurs in the text
 */
std::size_t occurrences(const std::string &text, const std::string &what) {
    std::size_t n = 0;
    for(auto at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) {
        ++n;
    }
    return n;
}
} // namespace

// Every plot kind is drawn by the ROOT emitter from what its plot spec and its data say: a plotter
// built from a spec (makePlotter()) gets the objects of its kind, with the spec's labels, bins,
// ranges, formula and markers.
TEST_CASE("ROOT draws every plot kind from its GPlotSpec", "[plotting]") {
    const std::vector<std::vector<double>> xy{{0., 1.}, {1., 3.}, {2., 2.}};
    SECTION("2-d graph") {
        GPlotSpec spec(PlotKind::GRAPH_2D);
        spec.name = "a graph";
        spec.x_label = "the x";
        spec.plot_mode = GraphPlotMode::CURVE;
        spec.arrows = true;
        const std::string m = rootMacroOf(fromSpec(spec, xy));
        CHECK(m.contains("TGraph *graph_0 = new TGraph(3, x_array__0, y_array__0);"));
        CHECK(m.contains("y_array__0[1] = 3;"));
        CHECK(m.contains("graph_0->GetXaxis()->SetTitle(\"the x\");"));
        CHECK(m.contains("graph_0->SetTitle(\"a graph\");"));
        CHECK(occurrences(m, "new TArrow(") == 2); // between neighbouring points
    }
    SECTION("2-d graph with errors") {
        GPlotSpec spec(PlotKind::GRAPH_2D_ERR);
        spec.plot_mode = GraphPlotMode::SCATTER;
        const std::string m = rootMacroOf(fromSpec(spec, {{0., 0.1, 1., 0.2}, {1., 0.1, 2., 0.3}}));
        CHECK(m.contains("new TGraphErrors(2, x_array__0, y_array__0, ex_array__0 ,ey_array__0);"));
        CHECK(m.contains("ey_array__0[1] = 0.29999999999999999;"));
        CHECK(m.contains("graph__0->Draw(\"AP\");"));
    }
    SECTION("3-d graph") {
        GPlotSpec spec(PlotKind::GRAPH_3D);
        spec.plot_mode = GraphPlotMode::CURVE;
        spec.floor_shadow = true;
        const std::string m =
            rootMacroOf(fromSpec(spec, {{0., 0., 1.}, {1., 0., 2.}, {0., 1., 3.}}));
        CHECK(m.contains("TGraph2D *graph__0 = new TGraph2D(3,"));
        CHECK(m.contains("TPolyLine3D *lines_graph__0"));
        CHECK(m.contains("shadow_graph__0"));
    }
    SECTION("4-d graph: its markers from the spec") {
        GPlotSpec spec(PlotKind::GRAPH_4D);
        spec.n_best = 2;
        spec.marker_size = std::make_tuple(0.5, 1.5);
        const std::string m = rootMacroOf(
            fromSpec(spec, {{0., 0., 0., 3.}, {1., 0., 1., 1.}, {0., 1., 2., 2.}, {1., 1., 3., 4.}})
        );
        CHECK(m.contains("TH3F *fr__0"));
        CHECK(occurrences(m, "new TPolyMarker3D(1);") == 2); // the two best only
        CHECK(m.contains("pm3d__0_0->SetMarkerSize(3);"));   // the best: twice the largest
        CHECK(m.contains("pm3d__0_0->SetPoint(0, 1, 0, 1); // w = 1"));
    }
    SECTION("1-d histograms, fixed and automatic range") {
        GPlotSpec spec(PlotKind::HIST_1D);
        spec.n_bins_x = 4;
        spec.range_x = std::make_tuple(-1., 1.);
        CHECK(rootMacroOf(fromSpec(spec, {{0.5}}))
                  .contains("TH1D *histD_0 = new TH1D(\"histD_0\", \"histD_0\",4, -1, 1);"));
        spec.range_x.reset();
        const std::string m = rootMacroOf(fromSpec(spec, {{1.}, {3.}}));
        CHECK(m.contains("new TH1D(\"histD_0\", \"histD_0\",4, 1, 3.5);")); // a bin above
        CHECK(m.contains("histD_0->Fill(3.0000000000000000);"));
        spec.n_bins_x = 4;
        CHECK_THROWS(rootMacroOf(fromSpec(spec, {}))); // no data to take the range from
    }
    SECTION("1-d integer histogram") {
        GPlotSpec spec(PlotKind::HIST_1I);
        spec.n_bins_x = 5;
        spec.range_x = std::make_tuple(0., 5.);
        const std::string m = rootMacroOf(fromSpec(spec, {{1.}, {4.}}));
        CHECK(m.contains("TH1I *histI_0 = new TH1I(\"histI_0\", \"histI_0\",5, 0, 5);"));
        CHECK(m.contains("histI_0->Fill(4);"));
    }
    SECTION("2-d histogram") {
        GPlotSpec spec(PlotKind::HIST_2D);
        spec.n_bins_x = 3;
        spec.n_bins_y = 6;
        spec.range_x = std::make_tuple(0., 3.);
        spec.range_y = std::make_tuple(0., 6.);
        spec.drawing_args = "LEGO";
        const std::string m = rootMacroOf(fromSpec(spec, xy));
        CHECK(m.contains("new TH2D(\"hist2D_0\", \"hist2D_0\",3, 0, 3,6, 0, 6);"));
        CHECK(m.contains("hist2D_0->Draw(\"LEGO\");"));
    }
    SECTION("functions") {
        GPlotSpec spec(PlotKind::FUNCTION_1D);
        spec.function = "x*x";
        spec.range_x = std::make_tuple(0., 2.);
        spec.n_bins_x = 17;
        const std::string m = rootMacroOf(makePlotter(spec));
        CHECK(m.contains("TF1 *func1D_0 = new TF1(\"func1D_0\", \"x*x\",0, 2);"));
        CHECK(m.contains("func1D_0->SetNpx(17);"));
        GPlotSpec spec2(PlotKind::FUNCTION_2D);
        spec2.function = "x+y";
        spec2.range_x = std::make_tuple(0., 1.);
        spec2.range_y = std::make_tuple(-1., 1.);
        spec2.n_bins_y = 9;
        const std::string m2 = rootMacroOf(makePlotter(spec2));
        CHECK(m2.contains("TF2 *func2D_0 = new TF2(\"func2D_0\", \"x+y\",0, 1, -1, 1);"));
        CHECK(m2.contains("func2D_0->SetNpy(9);"));
        spec2.range_y = std::make_tuple(1., -1.);
        CHECK_THROWS(rootMacroOf(makePlotter(spec2))); // an empty range
    }
}

/******************************************************************************/
// One plot spec, two backends: ROOT and gnuplot draw the same series -- the same values in the same
// order -- with the same axis labels and the same legend.
TEST_CASE("ROOT and gnuplot draw the same content from one GPlotSpec", "[plotting]") {
    GPlotSpec spec(PlotKind::GRAPH_2D);
    spec.name = "series one";
    spec.x_label = "the x";
    spec.y_label = "the y";
    spec.plot_mode = GraphPlotMode::CURVE;
    GPlotSpec spec2 = spec;
    spec2.name = "series two";
    std::vector<std::vector<double>> rows;
    std::vector<std::vector<double>> rows2;
    for(int i = 0; i < 6; ++i) {
        rows.push_back({0.5 * i, (i * i) + (1. / 3.)});
        rows2.push_back({0.5 * i, 2. - (0.1 * i)});
    }
    const auto primary = fromSpec(spec, rows);
    primary->registerSecondaryPlotter(fromSpec(spec2, rows2));

    GPlotDesigner root_gpd("one spec", 1, 1);
    root_gpd.registerPlotter(primary);
    const std::string root = root_gpd.plot();
    GPlotDesigner gp_gpd("one spec", 1, 1);
    gp_gpd.setPlotBackend(PlotBackend::GNUPLOT);
    gp_gpd.registerPlotter(primary);
    const std::string gp = gp_gpd.plot();

    // The series as each backend states them: ROOT's arrays, gnuplot's datablocks.
    const auto root_series = [&root](const std::string &suffix, std::size_t n) {
        std::vector<std::vector<double>> values;
        for(std::size_t i = 0; i < n; ++i) {
            std::vector<double> row;
            for(const std::string axis : {"x", "y"}) {
                const std::string key = std::format("{}_array_{}[{}] = ", axis, suffix, i);
                const auto at = root.find(key);
                REQUIRE(at != std::string::npos);
                row.push_back(std::stod(root.substr(at + key.size())));
            }
            values.push_back(row);
        }
        return values;
    };
    const auto gnuplot_series = [&gp](const std::string &block) {
        std::vector<std::vector<double>> values;
        const auto at = gp.find(block + " << EOD\n");
        REQUIRE(at != std::string::npos);
        std::istringstream lines(gp.substr(at + block.size() + 8));
        for(std::string line; std::getline(lines, line) and line != "EOD";) {
            std::istringstream fields(line);
            double x = 0.;
            double y = 0.;
            fields >> x >> y;
            values.push_back({x, y});
        }
        return values;
    };
    CHECK(root_series("_0", rows.size()) == rows);
    CHECK(gnuplot_series("$D0") == rows);
    CHECK(root_series("_0_0", rows2.size()) == rows2);
    CHECK(gnuplot_series("$D1") == rows2);

    // The labels and the legend.
    CHECK(root.contains("->GetXaxis()->SetTitle(\"the x\");"));
    CHECK(gp.contains("set xlabel \"the x\""));
    CHECK(root.contains("->GetYaxis()->SetTitle(\"the y\");"));
    CHECK(gp.contains("set ylabel \"the y\""));
    for(const std::string label : {"series one", "series two"}) {
        CHECK(root.contains(", \"" + label + "\", \"lp\");")); // legend->AddEntry(...)
        CHECK(gp.contains("title \"" + label + "\""));
    }
}

/******************************************************************************/
// GPlotSpec carries the GGraph2D/2ED plot mode (scatter vs curve), and makePlotter
// applies it -- so the choice round-trips through the spec.
TEST_CASE("GPlotSpec round-trips the graph plot mode", "[plotting]") {
    GGraph2D g;
    g.setPlotMode(GraphPlotMode::SCATTER);
    REQUIRE(g.plotSpec().plot_mode.has_value());
    CHECK(g.plotSpec().plot_mode.value() == GraphPlotMode::SCATTER);

    const auto rebuilt = makePlotter(g.plotSpec());
    const auto *g2 = dynamic_cast<const GGraph2D *>(rebuilt.get());
    REQUIRE(g2 != nullptr);
    CHECK(g2->plotMode() == GraphPlotMode::SCATTER);
}

/******************************************************************************/
// GDataLog (the plotter-object-free API) must produce the SAME output as the plotter-object path:
// declare specs + push data == build plotters + add data, so that a user of either way gets the
// same bytes of emitted output.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one coherent byte-identity invariant (plotter-object output == GDataLog output) exercised via SECTIONs across every plot kind; each section is a self-contained plotter-object-vs-GDataLog comparison, already about as separated as Catch2 sections allow
TEST_CASE(
    "GDataLog emits the same bytes as the same plot built from plotter objects",
    "[plotting]"
) {
    SECTION("a 2-d graph with a scatter overlay (plot mode + overlay + labels + data)") {
        // --- Plotter objects: build them, set modes/labels, add data, register. ---
        auto const prim = std::make_shared<GGraph2D>();
        prim->setPlotLabel("global best");
        prim->setXAxisLabel("Iteration");
        prim->setYAxisLabel("Best Fitness");
        prim->setPlotMode(GraphPlotMode::CURVE);
        prim->add(0., 5.);
        prim->add(1., 3.);
        prim->add(2., 2.);

        auto const over = std::make_shared<GGraph2D>();
        over->setPlotLabel("iteration best");
        over->setXAxisLabel("Iteration");
        over->setYAxisLabel("Best Fitness");
        over->setPlotMode(GraphPlotMode::SCATTER);
        over->add(0., 6.);
        over->add(1., 4.);
        over->add(2., 3.);
        prim->registerSecondaryPlotter(over);

        GPlotDesigner gpd_objects("Progress", 1, 1);
        gpd_objects.registerPlotter(prim);
        const std::string from_objects = gpd_objects.plot();

        // --- Declare specs (from the same plotters' plotSpec()) + push the data. ---
        GDataLog log("Progress", 1, 1);
        const auto pid = log.declareSeries(prim->plotSpec());
        log.append(pid, 0., 5.);
        log.append(pid, 1., 3.);
        log.append(pid, 2., 2.);
        const auto oid = log.overlaySeries(pid, over->plotSpec());
        log.append(oid, 0., 6.);
        log.append(oid, 1., 4.);
        log.append(oid, 2., 3.);

        CHECK(log.nSeries() == 2);
        CHECK(log.toDesigner().plot() == from_objects);
    }

    SECTION("a 1-d (auto-ranged) histogram (bins round-trip through the spec)") {
        // Auto-ranged: makePlotter rebuilds via the single-bin-count ctor, so both sides
        // derive the same range from the data. (The fixed-range case is covered in the
        // dedicated sections below.)
        auto const h = std::make_shared<GHistogram1D>(12);
        h->setPlotLabel("a distribution");
        h->setXAxisLabel("value");
        // Compute the sample data ONCE and feed both paths from it, so both receive bit-identical
        // doubles. Recomputing 0.1*i-1.0 separately per path is NOT reproducible across compilers:
        // clang FMA-contracts the `const double v = ...` statement but not the `& (...)` argument
        // expression, so the two paths would otherwise Fill() values differing in the last ULP and
        // the byte-identity check would (correctly) fail on that incidental difference, not on any
        // real divergence between the plotting paths.
        std::vector<double> data;
        data.reserve(20);
        for(int i = 0; i < 20; ++i) {
            data.push_back(0.1 * static_cast<double>(i) - 1.0);
        }
        for(const double v : data) {
            (*h) & v;
        }
        GPlotDesigner gpd_objects("Dist", 1, 1);
        gpd_objects.registerPlotter(h);
        const std::string from_objects = gpd_objects.plot();

        GDataLog log("Dist", 1, 1);
        const auto id = log.declareSeries(h->plotSpec());
        for(const double v : data) {
            log.append(id, std::span<const double>(&v, 1));
        }
        CHECK(log.toDesigner().plot() == from_objects);
    }

    SECTION("a FIXED-range 1-d histogram (range round-trips through the spec)") {
        // A fixed-range histogram (as the monitors use) round-trips its range through
        // GPlotSpec, so GDataLog emits byte-identically to the plotter-object path.
        auto const h = std::make_shared<GHistogram1D>(15, -1.0, 2.0);
        h->setPlotLabel("a fixed distribution");
        h->setXAxisLabel("value");
        // Compute the data once and feed both paths from it (see the auto-ranged section above for
        // why per-path recomputation is not bit-reproducible across compilers).
        std::vector<double> data;
        data.reserve(20);
        for(int i = 0; i < 20; ++i) {
            data.push_back(0.1 * static_cast<double>(i) - 1.0);
        }
        for(const double v : data) {
            (*h) & v;
        }
        GPlotDesigner gpd_objects("Dist", 1, 1);
        gpd_objects.registerPlotter(h);
        const std::string from_objects = gpd_objects.plot();

        GDataLog log("Dist", 1, 1);
        const auto id = log.declareSeries(h->plotSpec());
        for(const double v : data) {
            log.append(id, std::span<const double>(&v, 1));
        }
        CHECK(log.toDesigner().plot() == from_objects);
    }

    SECTION("a FIXED-range 2-d histogram (both axis ranges round-trip)") {
        auto const h = std::make_shared<GHistogram2D>(10, 10, -4.0, 4.0, -4.0, 4.0);
        h->setPlotLabel("a 2-d fixed distribution");
        h->setXAxisLabel("x");
        h->setYAxisLabel("y");
        // Compute the (x, y) samples once and feed both paths from them (see the 1-d auto-ranged
        // section for why per-path recomputation is not bit-reproducible across compilers).
        std::vector<std::pair<double, double>> data;
        data.reserve(12);
        for(int i = 0; i < 12; ++i) {
            data.emplace_back(
                0.5 * static_cast<double>(i) - 3.0,
                3.0 - 0.4 * static_cast<double>(i)
            );
        }
        for(const auto &[x, y] : data) {
            h->add(x, y);
        }
        GPlotDesigner gpd_objects("Dist2D", 1, 1);
        gpd_objects.registerPlotter(h);
        const std::string from_objects = gpd_objects.plot();

        GDataLog log("Dist2D", 1, 1);
        const auto id = log.declareSeries(h->plotSpec());
        for(const auto &[x, y] : data) {
            log.append(id, x, y);
        }
        CHECK(log.toDesigner().plot() == from_objects);
    }

    SECTION("sortX + setAddPrintCommand + canvas dimensions round-trip") {
        // Unsorted x data exercises sortByFirstColumn; print command + canvas dims
        // exercise the forwarded designer settings. (These are exactly the GProgressPlotMonitorT
        // END touchpoints.)
        auto const g = std::make_shared<GGraph2D>();
        g->setPlotLabel("progress");
        g->setXAxisLabel("Iteration");
        g->setYAxisLabel("Fitness");
        g->setPlotMode(GraphPlotMode::CURVE);
        g->add(2., 1.);
        g->add(0., 5.);
        g->add(1., 3.); // deliberately out of x order
        g->sortX();
        GPlotDesigner gpd_objects("Progress information", 1, 1);
        gpd_objects.setCanvasDimensions(1024, 768);
        gpd_objects.setAddPrintCommand(true);
        gpd_objects.registerPlotter(g);
        const std::string from_objects = gpd_objects.plot();

        // Build a fresh unsorted graph so its spec carries no accidental sort.
        auto const gs = std::make_shared<GGraph2D>();
        gs->setPlotLabel("progress");
        gs->setXAxisLabel("Iteration");
        gs->setYAxisLabel("Fitness");
        gs->setPlotMode(GraphPlotMode::CURVE);

        GDataLog log("Progress information", 1, 1);
        log.setCanvasDimensions(1024, 768);
        log.setAddPrintCommand(true);
        const auto id = log.declareSeries(gs->plotSpec());
        log.append(id, 2., 1.);
        log.append(id, 0., 5.);
        log.append(id, 1., 3.); // same out-of-order data
        log.sortByFirstColumn(id);

        CHECK(log.toDesigner().plot() == from_objects);
    }
}

/******************************************************************************/
// Standard GCommonInterfaceT-contract tests: every plotter / designer / decorator is run through the
// construction / clone / load / (de-)serialization round-trips of the installed harness
// (common/testing/GStandardTests.hpp). makeTestObject<T>() is specialized for the types without a
// public default constructor.

namespace Gem::Common::Testing {

template <>
std::shared_ptr<GHistogram1D> makeTestObject<GHistogram1D>() {
    return std::make_shared<GHistogram1D>(static_cast<std::size_t>(20));
}
template <>
std::shared_ptr<GHistogram1I> makeTestObject<GHistogram1I>() {
    return std::make_shared<GHistogram1I>(static_cast<std::size_t>(20), 0.0, 10.0);
}
template <>
std::shared_ptr<GHistogram2D> makeTestObject<GHistogram2D>() {
    return std::make_shared<GHistogram2D>(
        static_cast<std::size_t>(20),
        static_cast<std::size_t>(20)
    );
}
template <>
std::shared_ptr<GFunctionPlotter1D> makeTestObject<GFunctionPlotter1D>() {
    return std::make_shared<GFunctionPlotter1D>(
        std::string("x"),
        std::tuple<double, double>(-1.0, 1.0)
    );
}
template <>
std::shared_ptr<GFunctionPlotter2D> makeTestObject<GFunctionPlotter2D>() {
    return std::make_shared<GFunctionPlotter2D>(
        std::string("x*y"),
        std::tuple<double, double>(-1.0, 1.0),
        std::tuple<double, double>(-1.0, 1.0)
    );
}
template <>
std::shared_ptr<GPlotDesigner> makeTestObject<GPlotDesigner>() {
    return std::make_shared<GPlotDesigner>(
        std::string("test canvas"),
        static_cast<std::size_t>(1),
        static_cast<std::size_t>(1)
    );
}
template <>
std::shared_ptr<GMarkerT<double>> makeTestObject<GMarkerT<double>>() {
    return std::make_shared<GMarkerT<double>>(
        std::tuple<double, double>(0.0, 0.0),
        Marker::CLOSED_CIRCLE,
        Color::BLACK,
        0.05
    );
}

} // namespace Gem::Common::Testing

/******************************************************************************/

TEMPLATE_TEST_CASE(
    "Dietrich plotting types satisfy the standard GCommonInterfaceT contract (no failure expected)",
    "[plotting][standard]",
    GGraph2D,
    GGraph2ED,
    GGraph3D,
    GGraph4D,
    GHistogram1D,
    GHistogram1I,
    GHistogram2D,
    GFunctionPlotter1D,
    GFunctionPlotter2D,
    GPlotDesigner,
    GMarkerT<double>,
    GDecoratorContainer2DT<double>
) {
    STATIC_REQUIRE(Gem::Common::Testing::ModifiableForTest<TestType>);
    Gem::Common::Testing::checkRoundTrips<TestType>();
}

/******************************************************************************/

TEMPLATE_TEST_CASE(
    "Dietrich plotting types satisfy the standard GCommonInterfaceT contract (failures expected)",
    "[plotting][standard]",
    GGraph2D,
    GGraph2ED,
    GGraph3D,
    GGraph4D,
    GHistogram1D,
    GHistogram1I,
    GHistogram2D,
    GFunctionPlotter1D,
    GFunctionPlotter2D,
    GPlotDesigner,
    GMarkerT<double>,
    GDecoratorContainer2DT<double>
) {
    Gem::Common::Testing::checkMisuse<TestType>();
}

/******************************************************************************/
// GMarker's bounded decoratorData() draws an in-range marker and clips an out-of-range one (an
// inverted clipping would draw only the markers OUTSIDE the axis ranges).

TEST_CASE(
    "GMarker clips to the plot boundaries (in-range drawn and out-of-range empty)",
    "[plotting][decorators]"
) {
    const GMarkerT<double>
        marker(std::tuple<double, double>(0.5, 0.5), Marker::CLOSED_CIRCLE, Color::BLACK, 0.05);

    const std::tuple<double, double> x_range(0.0, 1.0);
    const std::tuple<double, double> y_range(0.0, 1.0);

    // In range -> the marker's plotting code is emitted
    CHECK_FALSE(marker.decoratorData(x_range, y_range, "  ", 0).empty());

    // Outside either axis range -> clipped away
    const std::tuple<double, double> far_x(2.0, 3.0);
    const std::tuple<double, double> far_y(-5.0, -4.0);
    CHECK(marker.decoratorData(far_x, y_range, "  ", 0).empty());
    CHECK(marker.decoratorData(x_range, far_y, "  ", 0).empty());
}

/******************************************************************************/
// The integer histogram is fillable through the generic appendRow(span<const double>) path
// GDataLog::toDesigner() uses, not only constructible through the generic plot machinery
// (makePlotter / GPlotSpec "HIST_1I"), so a HIST_1I data log does not throw at realize time.
// appendRow checked-narrows into int32 axes (range-checked, fraction truncated, matching the
// tuple insertion operators).

TEST_CASE("GHistogram1I is fillable through the generic appendRow path", "[plotting][collectors]") {
    GHistogram1I hist(10, 0., 10.);

    // A representable value lands in the (int32) column
    const std::array<double, 1> ok_row{3.0};
    CHECK_NOTHROW(hist.appendRow(std::span<const double>(ok_row)));

    // A fractional value is truncated (tuple-insertion semantics), not rejected
    const std::array<double, 1> frac_row{4.7};
    CHECK_NOTHROW(hist.appendRow(std::span<const double>(frac_row)));

    // An out-of-int32-range value is rejected with a clear error, an error of the collection
    const std::array<double, 1> big_row{3.0e10};
    CHECK_THROWS_AS(hist.appendRow(std::span<const double>(big_row)), Gem::Common::GException);

    // Both accepted rows are visible through the generic column view: 4.7 was truncated to 4
    const auto cols = hist.dataColumns();
    REQUIRE(cols.size() == 1);
    const auto *values = std::get<const std::vector<std::int32_t> *>(cols[0]);
    REQUIRE(values->size() == 2);
    CHECK((*values)[0] == 3);
    CHECK((*values)[1] == 4);
}

/******************************************************************************/
// Surface projections: a 3-d graph drawn as a surface with its colour map on the floor or ceiling.
namespace {
/** @brief A small sampled surface (3 x 3 grid), optionally projected, with z from 0 to 4 */
std::shared_ptr<GGraph3D> smallSurface(SurfaceProjection where) {
    auto g = std::make_shared<GGraph3D>();
    for(int i = -1; i <= 1; ++i) {
        for(int j = -1; j <= 1; ++j) {
            (*g) & std::tuple<double, double, double>(
                       static_cast<double>(i),
                       static_cast<double>(j),
                       static_cast<double>(i * i + j * j) * 2.
                   );
        }
    }
    g->setSurfaceProjection(where);
    return g;
}

/** @brief Renders one plotter on a 1x1 canvas through the given backend */
std::string render(const std::shared_ptr<GBasePlotter> &p, PlotBackend backend) {
    GPlotDesigner gpd("projection", 1, 1);
    gpd.setPlotBackend(backend);
    gpd.registerPlotter(p);
    return gpd.plot();
}
} // namespace

TEST_CASE("A surface projection is reported in the plot spec and its JSON", "[plotting]") {
    auto const g = smallSurface(SurfaceProjection::FLOOR);
    const GPlotSpec spec = g->plotSpec();
    REQUIRE(spec.projection.has_value());
    CHECK(spec.projection.value() == SurfaceProjection::FLOOR);
    CHECK(spec.toJson().contains("\"projection\": \"FLOOR\""));

    // An unprojected 3-d graph reports no projection at all.
    CHECK(not smallSurface(SurfaceProjection::NONE)->plotSpec().projection.has_value());
}

TEST_CASE(
    "makePlotter applies a projection and a 3-d curve and refuses a projection elsewhere",
    "[plotting]"
) {
    GPlotSpec spec(PlotKind::GRAPH_3D);
    spec.projection = SurfaceProjection::CEILING;
    spec.plot_mode = GraphPlotMode::CURVE;
    auto const p = makePlotter(spec);
    auto *g3d = dynamic_cast<GGraph3D *>(p.get());
    REQUIRE(g3d != nullptr);
    CHECK(g3d->surfaceProjection() == SurfaceProjection::CEILING);
    CHECK(g3d->drawLines());

    GPlotSpec flat(PlotKind::GRAPH_2D);
    flat.projection = SurfaceProjection::FLOOR;
    CHECK_THROWS(makePlotter(flat));
}

TEST_CASE(
    "ROOT draws a ceiling projection with SURF3 and a floor projection by hand",
    "[plotting]"
) {
    const std::string ceiling = render(smallSurface(SurfaceProjection::CEILING), PlotBackend::ROOT);
    CHECK(ceiling.contains("Draw(\"SURF3Z\")"));
    CHECK(ceiling.contains("SetMinimum(0)"));
    CHECK(ceiling.contains("SetMaximum(4)"));

    const std::string floor = render(smallSurface(SurfaceProjection::FLOOR), PlotBackend::ROOT);
    CHECK(floor.contains("Draw(\"SURF1Z\")"));
    CHECK(floor.contains("WCtoNDC("));
    CHECK(floor.contains("Draw(\"SURF1 same\")"));
}

TEST_CASE("ROOT's box of a 3-d graph holds the points laid over it", "[plotting]") {
    // One point at the height z over the 3 x 3 surface, whose values run from 0 to 4.
    const auto with_point = [](SurfaceProjection where, double z) {
        auto const surface = smallSurface(where);
        auto const point = std::make_shared<GGraph3D>();
        (*point) & std::tuple<double, double, double>(0.5, 0.5, z);
        surface->registerSecondaryPlotter(point);
        return render(surface, PlotBackend::ROOT);
    };

    // Within the surface's range ROOT keeps its own box.
    CHECK_FALSE(render(smallSurface(SurfaceProjection::NONE), PlotBackend::ROOT)
                    .contains("graph__0->SetMinimum"));
    CHECK_FALSE(with_point(SurfaceProjection::NONE, 1.).contains("graph__0->SetMinimum"));

    // Below or above it the box reaches the point, which ROOT would otherwise leave out.
    const std::string below = with_point(SurfaceProjection::NONE, -3.);
    CHECK(below.contains("graph__0->SetMinimum(-3);"));
    CHECK(below.contains("graph__0->SetMaximum(4);"));
    const std::string above = with_point(SurfaceProjection::NONE, 7.);
    CHECK(above.contains("graph__0->SetMinimum(0);"));
    CHECK(above.contains("graph__0->SetMaximum(7);"));

    // A projected map lies at the bottom of the box, below the point.
    const std::string projected = with_point(SurfaceProjection::FLOOR, -3.);
    CHECK(projected.contains("graph__0->SetMinimum(-3);"));
    CHECK(projected.contains("const double z_p = -3;"));
}

TEST_CASE(
    "A 3-d graph's surface resolution reaches the spec and the interpolating backends",
    "[plotting]"
) {
    // The default: no resolution of its own, so the backends keep theirs.
    auto const plain = smallSurface(SurfaceProjection::FLOOR);
    CHECK(plain->surfaceResolution() == std::make_tuple(std::size_t(0), std::size_t(0)));
    CHECK(not plain->plotSpec().n_bins_x.has_value());
    CHECK_FALSE(render(plain, PlotBackend::ROOT).contains("SetNpx("));

    auto const fine = smallSurface(SurfaceProjection::FLOOR);
    fine->setSurfaceResolution(150, 120);
    const GPlotSpec spec = fine->plotSpec();
    CHECK(spec.n_bins_x == std::size_t(150));
    CHECK(spec.n_bins_y == std::size_t(120));

    // ROOT interpolates its TGraph2D onto that grid, gnuplot grids the data with dgrid3d.
    const std::string root = render(fine, PlotBackend::ROOT);
    CHECK(root.contains("->SetNpx(150);"));
    CHECK(root.contains("->SetNpy(120);"));
    CHECK(render(fine, PlotBackend::GNUPLOT).contains("set dgrid3d 150,120"));

    // makePlotter() rebuilds it from the spec, and a copy carries it along.
    auto const rebuilt = makePlotter(spec);
    auto *g3d = dynamic_cast<GGraph3D *>(rebuilt.get());
    REQUIRE(g3d != nullptr);
    CHECK(g3d->surfaceResolution() == std::make_tuple(std::size_t(150), std::size_t(120)));
    const GGraph3D &copy(*fine);
    CHECK(copy.surfaceResolution() == fine->surfaceResolution());
}

TEST_CASE(
    "ROOT names each 3-d graph and keeps the axis titles of one seen from above",
    "[plotting]"
) {
    // Two 3-d graphs in one macro: each gets a name of its own, or the second would replace the
    // first in ROOT's current directory.
    auto const map = smallSurface(SurfaceProjection::NONE);
    map->setDrawingArguments("CONT4Z");
    auto const surface = smallSurface(SurfaceProjection::NONE);
    surface->setDrawingArguments("SURF1");
    GPlotDesigner gpd("two views", 2, 1);
    gpd.setPlotBackend(PlotBackend::ROOT);
    gpd.registerPlotter(map);
    gpd.registerPlotter(surface);
    const std::string m = gpd.plot();
    CHECK(m.contains("graph__0->SetName(\"graph__0\");"));
    CHECK(m.contains("graph__1->SetName(\"graph__1\");"));

    // Seen from above the frame is flat: the titles stand at the usual distance, not at the far
    // offsets of a 3-d box, which would push them out of the pad.
    CHECK(m.contains("graph__0->GetXaxis()->SetTitleOffset(1.25);"));
    CHECK(m.contains("graph__0->GetYaxis()->SetTitleOffset(1.25);"));
    CHECK(m.contains("graph__1->GetXaxis()->SetTitleOffset(2);"));
    CHECK(m.contains("graph__1->GetYaxis()->SetTitleOffset(2.5);"));
    // ... and its colour scale gets a margin wide enough for its labels.
    CHECK(occurrences(m, "gPad->SetRightMargin(0.17);") == 1);
}

TEST_CASE("A projection refuses custom drawing arguments and being an overlay", "[plotting]") {
    auto const g = smallSurface(SurfaceProjection::FLOOR);
    g->setDrawingArguments("SURF2Z");
    CHECK_THROWS(render(g, PlotBackend::ROOT));

    auto const primary = smallSurface(SurfaceProjection::NONE);
    primary->registerSecondaryPlotter(smallSurface(SurfaceProjection::FLOOR));
    CHECK_THROWS(render(primary, PlotBackend::ROOT));
    CHECK_THROWS(render(primary, PlotBackend::GNUPLOT));
    CHECK_THROWS(render(primary, PlotBackend::MATPLOTLIB));
    CHECK_THROWS(render(primary, PlotBackend::OCTAVE));
}

TEST_CASE("The script backends draw a projected surface with their own means", "[plotting]") {
    const std::string gp_floor =
        render(smallSurface(SurfaceProjection::FLOOR), PlotBackend::GNUPLOT);
    // Weighted by the 8th power of the distance: gnuplot's default leaves a spike at every point
    CHECK(gp_floor.contains("set dgrid3d 50,50 qnorm 8\n"));
    CHECK(gp_floor.contains("set pm3d at bs"));
    CHECK(gp_floor.contains("with pm3d"));
    CHECK(gp_floor.contains("unset pm3d")); // the next pad starts from the defaults again
    CHECK(render(smallSurface(SurfaceProjection::CEILING), PlotBackend::GNUPLOT)
              .contains("set pm3d at ts"));

    const std::string mpl = render(smallSurface(SurfaceProjection::FLOOR), PlotBackend::MATPLOTLIB);
    CHECK(mpl.contains("plot_trisurf("));
    CHECK(mpl.contains("tricontourf("));
    CHECK(mpl.contains("offset=0"));
    CHECK(mpl.contains("set_zlim(0, 4)"));

    const std::string oct = render(smallSurface(SurfaceProjection::CEILING), PlotBackend::OCTAVE);
    CHECK(oct.contains("delaunay("));
    CHECK(oct.contains("4 * ones(size(z_))"));
    CHECK(oct.contains("zlim([0 4])"));
}

TEST_CASE(
    "A projected map can be drawn without its surface under points casting floor shadows",
    "[plotting]"
) {
    // The map alone: the surface is not drawn, and with it goes the colour scale.
    auto const map = smallSurface(SurfaceProjection::FLOOR);
    map->setDrawSurface(false);
    CHECK(not map->drawSurface());
    CHECK(map->plotSpec().toJson().contains("\"surface\": false"));

    // Points above it, casting shadows on the floor.
    auto const points = std::make_shared<GGraph3D>();
    (*points) & std::tuple<double, double, double>(0.5, 0.5, 3.0);
    (*points) & std::tuple<double, double, double>(-0.5, 0.0, 1.0);
    points->setFloorShadow(true);
    CHECK(points->floorShadow());
    CHECK(points->plotSpec().toJson().contains("\"floor_shadow\": true"));
    map->registerSecondaryPlotter(points);

    const std::string root = render(map, PlotBackend::ROOT);
    CHECK(root.contains("WCtoNDC(")); // the map, cell by cell
    CHECK_FALSE(root.contains("SURF1"));
    CHECK(root.contains("TPolyMarker3D")); // the shadows
    CHECK(root.contains("GetRmin()[2]"));  // at the floor of the box

    const std::string gp = render(map, PlotBackend::GNUPLOT);
    CHECK(gp.contains("set pm3d at b\n"));
    CHECK(gp.contains("using 1:2:(0) with points"));

    const std::string mpl = render(map, PlotBackend::MATPLOTLIB);
    CHECK_FALSE(mpl.contains("plot_trisurf("));
    CHECK_FALSE(mpl.contains("colorbar("));
    CHECK(mpl.contains("get_zlim()[0]"));

    const std::string oct = render(map, PlotBackend::OCTAVE);
    CHECK_FALSE(oct.contains("colorbar;"));
    CHECK(oct.contains("zl_(1) * ones(size(xs_))"));

    // makePlotter honours both fields, and refuses them where there is no 3-d box.
    GPlotSpec spec(PlotKind::GRAPH_3D);
    spec.projection = SurfaceProjection::FLOOR;
    spec.surface = false;
    spec.floor_shadow = true;
    const auto plotter = makePlotter(spec);
    auto *built = dynamic_cast<GGraph3D *>(plotter.get());
    REQUIRE(built != nullptr);
    CHECK(not built->drawSurface());
    CHECK(built->floorShadow());
    GPlotSpec flat(PlotKind::GRAPH_2D);
    flat.floor_shadow = true;
    CHECK_THROWS(makePlotter(flat));
}

/******************************************************************************/
// Octave keeps the flat 2-d view under `hold on`; a 3-d graph must ask for the 3-d view, or a helix
// is drawn as a circle.
TEST_CASE("Octave draws a 3-d graph in a 3-d view", "[plotting]") {
    auto const g = std::make_shared<GGraph3D>();
    (*g) & std::tuple<double, double, double>(1.0, 2.0, 3.0);
    (*g) & std::tuple<double, double, double>(2.0, 3.0, 4.0);

    GPlotDesigner gpd("octave 3d", 1, 1);
    gpd.setPlotBackend(PlotBackend::OCTAVE);
    gpd.registerPlotter(g);

    const std::string s = gpd.plot();
    CHECK(s.contains("plot3("));
    CHECK(s.contains("view(3);"));
}

/******************************************************************************/
// Logarithmic axes: a plotter can ask for a logarithmic x- or y-axis, and every backend writes
// what its tool needs for that. A plot that does not ask for one gets the script it always got.
namespace {

/** @brief A graph over three decades, with the axis scales as asked for. */
std::shared_ptr<GGraph2D> decadesGraph(bool log_x, bool log_y) {
    auto g = std::make_shared<GGraph2D>();
    (*g) & std::tuple<double, double>(0.01, 1.0);
    (*g) & std::tuple<double, double>(0.1, 10.0);
    (*g) & std::tuple<double, double>(1.0, 100.0);
    g->setXAxisLogarithmic(log_x);
    g->setYAxisLogarithmic(log_y);
    return g;
}

/**
 * @brief Whether everything of a ROOT script is drawn before its (one) legend is built: after
 * `new TLegend(` the only drawing is the legend's own.
 */
bool drawnBeforeLegend(const std::string &s) {
    const auto at = s.find("new TLegend(");
    if(at == std::string::npos) {
        return false;
    }
    const std::string tail = s.substr(at);
    std::size_t draws = 0;
    for(auto p = tail.find("Draw("); p != std::string::npos; p = tail.find("Draw(", p + 1)) {
        ++draws;
    }
    std::size_t legend_draws = 0;
    for(auto p = tail.find("legend->Draw("); p != std::string::npos;
        p = tail.find("legend->Draw(", p + 1)) {
        ++legend_draws;
    }
    return draws == legend_draws and legend_draws == 1;
}

/** @brief The script of @p backend for the given plotters, one pad each. */
std::string scriptFor(PlotBackend backend, const std::vector<std::shared_ptr<GGraph2D>> &graphs) {
    GPlotDesigner gpd("axes", 1, graphs.size());
    gpd.setPlotBackend(backend);
    for(const auto &g : graphs) {
        gpd.registerPlotter(g);
    }
    return gpd.plot();
}

} /* anonymous namespace */

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per backend; the count comes from the assertion macros
TEST_CASE("A plotter's logarithmic axes reach every backend", "[plotting][logaxis]") {
    const auto log_x = decadesGraph(true, false);
    const auto log_y = decadesGraph(false, true);
    const auto linear = decadesGraph(false, false);

    SECTION("ROOT sets the scale on the pad before it draws") {
        const std::string s = scriptFor(PlotBackend::ROOT, {log_x, log_y});
        const auto first_pad = s.find("graphPad->cd(1);");
        const auto second_pad = s.find("graphPad->cd(2);");
        REQUIRE(first_pad != std::string::npos);
        REQUIRE(second_pad != std::string::npos);
        const std::string pad_one = s.substr(first_pad, second_pad - first_pad);
        const std::string pad_two = s.substr(second_pad);
        CHECK(pad_one.contains("gPad->SetLogx(1);"));
        CHECK_FALSE(pad_one.contains("SetLogy"));
        CHECK(pad_one.find("gPad->SetLogx(1);") < pad_one.find("Draw("));
        CHECK(pad_two.contains("gPad->SetLogy(1);"));
        CHECK_FALSE(pad_two.contains("SetLogx"));
        // An axis between two powers of ten would have no labels: both pads ask for more of
        // them, after the graph is drawn (the range is not known before).
        for(const std::string &pad : {pad_one, pad_two}) {
            REQUIRE(pad.contains("SetMoreLogLabels"));
            CHECK(pad.contains("SetNoExponent"));
            CHECK(pad.find("Draw(") < pad.find("SetMoreLogLabels"));
        }
    }

    SECTION("gnuplot switches the scale on, and off again for the next pad") {
        const std::string s = scriptFor(PlotBackend::GNUPLOT, {log_x, linear, log_y});
        const auto on = s.find("set logscale x");
        const auto off = s.find("unset logscale x");
        const auto on_y = s.find("set logscale y");
        REQUIRE(on != std::string::npos);
        REQUIRE(off != std::string::npos);
        REQUIRE(on_y != std::string::npos);
        CHECK(on < off);
        CHECK(off < on_y);
    }

    SECTION("matplotlib and Octave set the scale of the axes object") {
        const std::string py = scriptFor(PlotBackend::MATPLOTLIB, {log_x, log_y});
        CHECK(py.contains("ax.set_xscale(\"log\")"));
        CHECK(py.contains("ax.set_yscale(\"log\")"));
        const std::string m = scriptFor(PlotBackend::OCTAVE, {log_x, log_y});
        CHECK(m.contains("set(gca, 'XScale', 'log');"));
        CHECK(m.contains("set(gca, 'YScale', 'log');"));
    }

    SECTION("a plot with linear axes gets no scale command in any backend") {
        for(const auto backend :
            {PlotBackend::ROOT,
             PlotBackend::GNUPLOT,
             PlotBackend::MATPLOTLIB,
             PlotBackend::OCTAVE}) {
            const std::string s = scriptFor(backend, {linear});
            CHECK_FALSE(s.contains("SetLog"));
            CHECK_FALSE(s.contains("MoreLogLabels"));
            CHECK_FALSE(s.contains("logscale"));
            CHECK_FALSE(s.contains("scale(\"log\")"));
            CHECK_FALSE(s.contains("Scale', 'log'"));
        }
    }
}

TEST_CASE(
    "The logarithmic axes are part of a plotter's state and of its spec",
    "[plotting][logaxis]"
) {
    const auto g = decadesGraph(true, false);
    CHECK(g->xAxisLogarithmic());
    CHECK_FALSE(g->yAxisLogarithmic());

    // A copy has them; a plotter that differs in them is a different plotter.
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization) -- the copy is what is tested
    const GGraph2D copy(*g);
    CHECK(copy.xAxisLogarithmic());
    CHECK(copy == *g);
    GGraph2D changed(*g);
    changed.setYAxisLogarithmic(true);
    CHECK(changed != *g);

    // The spec reports them, writes them into its JSON only when set, and a plotter built from
    // the spec has them again.
    const GPlotSpec spec = g->plotSpec();
    CHECK(spec.x_log);
    CHECK_FALSE(spec.y_log);
    CHECK(spec.toJson().contains("\"x_log\": true"));
    CHECK_FALSE(spec.toJson().contains("y_log"));
    CHECK_FALSE(decadesGraph(false, false)->plotSpec().toJson().contains("_log"));
    const auto rebuilt = makePlotter(spec);
    REQUIRE(rebuilt);
    CHECK(rebuilt->xAxisLogarithmic());
    CHECK_FALSE(rebuilt->yAxisLogarithmic());
}

/******************************************************************************/
// Several graphs in one pad must be told apart and must all be visible. gnuplot does that by
// itself; ROOT, matplotlib and Octave have to be told.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per backend; the count comes from the assertion macros
TEST_CASE(
    "Overlaid graphs get colours and a legend and room in every backend",
    "[plotting][overlay]"
) {
    const auto overlaid = [] {
        auto first = decadesGraph(false, false);
        first->setPlotLabel("first");
        auto const second = decadesGraph(false, false);
        second->setPlotLabel("second");
        auto const third = decadesGraph(false, false);
        third->setPlotLabel("third");
        first->registerSecondaryPlotter(second);
        first->registerSecondaryPlotter(third);
        return first;
    };

    SECTION("ROOT: a colour per graph, one frame for all, a legend") {
        const std::string s = scriptFor(PlotBackend::ROOT, {overlaid()});
        CHECK(s.contains("->SetLineColor(4);"));
        CHECK(s.contains("->SetLineColor(2);"));
        CHECK(s.contains("->SetLineColor(8);"));
        CHECK(s.contains("->SetMarkerColor(8);"));
        CHECK(s.contains("new TLegend(0.3, 0.21);")); // ROOT's own placement
        CHECK(s.contains("first->SetMinimum("));
        CHECK(s.contains("first->GetXaxis()->SetLimits("));
        // The frame takes in the error bars too, or those of the extreme points are cut off.
        CHECK(s.contains("g->GetErrorYlow(i)"));
        CHECK(s.contains("g->GetErrorYhigh(i)"));
        CHECK(s.contains("g->GetErrorXlow(i)"));
        CHECK(s.contains("g->GetErrorXhigh(i)"));
        // The frame and the legend come after the last graph is drawn.
        CHECK(drawnBeforeLegend(s));
    }

    SECTION("matplotlib and Octave show the legend their plot calls prepared") {
        CHECK(scriptFor(PlotBackend::MATPLOTLIB, {overlaid()}).contains("ax.legend(handles=["));
        CHECK(scriptFor(PlotBackend::OCTAVE, {overlaid()})
                  .contains("legend(s_, {'first', 'second', 'third'});"));
    }

    SECTION("a pad with a single graph gets none of this") {
        const auto single = decadesGraph(false, false);
        const std::string root = scriptFor(PlotBackend::ROOT, {single});
        CHECK_FALSE(root.contains("SetLineColor"));
        CHECK_FALSE(root.contains("BuildLegend"));
        CHECK_FALSE(root.contains("SetMinimum"));
        CHECK_FALSE(scriptFor(PlotBackend::MATPLOTLIB, {single}).contains("ax.legend("));
        CHECK_FALSE(scriptFor(PlotBackend::OCTAVE, {single}).contains("legend"));
    }
}

/******************************************************************************/
// A pad's title apart from the label of its first series, a legend in a chosen corner, the width
// of a line and a figure without the canvas title: each reaches every backend, and a plot that
// does not use them is emitted with the defaults.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per backend; the count comes from the assertion macros
TEST_CASE(
    "A pad title and a placed legend and a line width and an untitled figure reach every backend",
    "[plotting][overlay][padtitle]"
) {
    const auto pad = [](bool set) {
        auto first = decadesGraph(false, false);
        first->setPlotLabel("websocket");
        auto const second = decadesGraph(false, false);
        second->setPlotLabel("MPI");
        first->registerSecondaryPlotter(second);
        if(set) {
            first->setPadTitle("Up to 1 s");
            first->setLegendPosition(LegendPosition::BOTTOM_RIGHT);
            first->setLineWidth(2);
            second->setLineWidth(2);
        }
        return first;
    };
    const auto script = [&pad](PlotBackend backend, bool set) {
        GPlotDesigner gpd("The figure", 1, 1);
        gpd.setPlotBackend(backend);
        gpd.setShowCanvasLabel(not set);
        gpd.registerPlotter(pad(set));
        return gpd.plot();
    };

    SECTION("ROOT: the legend takes the labels, then the pad takes its title") {
        const std::string s = script(PlotBackend::ROOT, true);
        CHECK(s.contains("SetTitle(\"websocket\");"));
        CHECK(s.contains("SetTitle(\"MPI\");"));
        const auto legend = s.find("new TLegend(0.56, 0.13, 0.88, 0.29);");
        CHECK(s.contains("legend->SetTextSize(0.045);"));
        const auto title = s.find("n->SetTitle(\"Up to 1 s\");");
        REQUIRE(legend != std::string::npos);
        REQUIRE(title != std::string::npos);
        CHECK(legend < title);
        CHECK(s.contains("->SetLineWidth(2);"));
        CHECK_FALSE(s.contains("TPaveLabel"));
        CHECK(s.contains(R"(new TPad("Graphs", "Graphs", 0.01, 0.01, 0.99, 0.99);)"));
    }

    SECTION("gnuplot, matplotlib and Octave") {
        const std::string gp = script(PlotBackend::GNUPLOT, true);
        CHECK(gp.contains("set title \"Up to 1 s\""));
        CHECK(gp.contains("title \"websocket\""));
        CHECK(gp.contains("set key bottom right"));
        CHECK(gp.contains("set key default"));
        CHECK(gp.contains("linewidth 2"));
        CHECK_FALSE(gp.contains("The figure"));
        const std::string py = script(PlotBackend::MATPLOTLIB, true);
        CHECK(py.contains("ax.set_title(\"Up to 1 s\")"));
        CHECK(py.contains("label=\"websocket\""));
        CHECK(py.contains("], loc=\"lower right\")"));
        CHECK(py.contains("linewidth=2"));
        CHECK_FALSE(py.contains("suptitle"));
        const std::string m = script(PlotBackend::OCTAVE, true);
        CHECK(m.contains("title('Up to 1 s');"));
        CHECK(m.contains("'-o', 'LineWidth', 2"));
        CHECK(m.contains("legend(s_, {'websocket', 'MPI'});"));
        CHECK(m.contains("legend('location', 'southeast');"));
    }

    SECTION("without the settings every backend emits its defaults") {
        const std::string root = script(PlotBackend::ROOT, false);
        CHECK(root.contains("new TLegend(0.3, 0.21);"));
        CHECK(root.contains("TPaveLabel"));
        CHECK_FALSE(root.contains("SetLineWidth"));
        CHECK_FALSE(root.contains("the title of the pad"));
        CHECK(script(PlotBackend::GNUPLOT, false).contains("title \"The figure\""));
        CHECK_FALSE(script(PlotBackend::GNUPLOT, false).contains("set key"));
        CHECK(
            script(PlotBackend::MATPLOTLIB, false).contains("labels=[\"websocket\", \"MPI\"])\n")
        );
        CHECK(script(PlotBackend::MATPLOTLIB, false).contains("fig.suptitle(\"The figure\")"));
        CHECK_FALSE(script(PlotBackend::OCTAVE, false).contains("'location'"));
        CHECK_FALSE(GPlotSpec(PlotKind::GRAPH_2D).toJson().contains("pad_title"));
    }

    SECTION("the middle of the right side") {
        const auto [x1, y1, x2, y2] = legendBox(LegendPosition::CENTER_RIGHT, 3);
        CHECK(std::abs(x2 - 0.88) < 1e-12);
        CHECK(std::abs(((y1 + y2) / 2.) - 0.5) < 1e-12);
        auto const first = pad(true);
        first->setLegendPosition(LegendPosition::CENTER_RIGHT);
        GPlotDesigner gpd("The figure", 1, 1);
        gpd.registerPlotter(first);
        gpd.setPlotBackend(PlotBackend::GNUPLOT);
        CHECK(gpd.plot().contains("set key right center"));
        gpd.setPlotBackend(PlotBackend::MATPLOTLIB);
        CHECK(gpd.plot().contains("], loc=\"center right\")"));
        gpd.setPlotBackend(PlotBackend::OCTAVE);
        CHECK(gpd.plot().contains("legend('location', 'east');"));
    }

    SECTION("the settings travel through a GPlotSpec and a GDataLog") {
        const auto first = pad(true);
        const GPlotSpec spec = first->plotSpec();
        CHECK(spec.pad_title == "Up to 1 s");
        CHECK(spec.legend == LegendPosition::BOTTOM_RIGHT);
        CHECK(spec.line_width == 2u);
        const std::string json = spec.toJson();
        CHECK(json.contains("\"pad_title\": \"Up to 1 s\""));
        CHECK(json.contains("\"legend\": \"BOTTOM_RIGHT\""));
        CHECK(json.contains("\"line_width\": 2"));
        const auto rebuilt = makePlotter(spec);
        CHECK(rebuilt->padTitle() == "Up to 1 s");
        CHECK(rebuilt->legendPosition() == LegendPosition::BOTTOM_RIGHT);
        CHECK(rebuilt->lineWidth() == 2u);
        CHECK(first->clone<GGraph2D>()->padTitle() == "Up to 1 s");

        GDataLog log("The figure", 1, 1);
        GPlotSpec s(PlotKind::GRAPH_2D);
        s.name = "websocket";
        s.pad_title = "All";
        s.columns = {"x", "y"};
        const auto id = log.declareSeries(s);
        log.append(id, 1., 2.);
        log.append(id, 2., 3.);
        log.setShowCanvasLabel(false);
        auto gpd = log.toDesigner();
        CHECK_FALSE(gpd.showCanvasLabel());
        gpd.setPlotBackend(PlotBackend::ROOT);
        CHECK(gpd.plot().contains("n->SetTitle(\"All\");"));
    }
}

/******************************************************************************/
// A legend names series. It lists the labelled series of a pad, and a pad none of whose series
// carries a label gets no legend at all -- in 3-d as in 2-d. In ROOT the legend is built from the
// series alone: TPad::BuildLegend() made an entry of every object drawn into the pad, so a colour
// map drawn cell by cell under points filled the legend with thousands of cells and left an
// unreadable box over the pad.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per case; the count comes from the assertion macros
TEST_CASE(
    "A legend lists the labelled series of a pad and a pad without any gets none",
    "[plotting][overlay][legend]"
) {
    // A colour map on the floor of the box, without its surface, under points casting shadows: what
    // a progress plotter draws for two parameters.
    const auto map_under_points = [](const std::string &map_label,
                                     const std::string &points_label) {
        auto map = smallSurface(SurfaceProjection::FLOOR);
        map->setDrawSurface(false);
        map->setPlotLabel(map_label);
        auto const points = std::make_shared<GGraph3D>();
        (*points) & std::tuple<double, double, double>(0.5, 0.5, 3.0);
        (*points) & std::tuple<double, double, double>(-0.5, 0.0, 1.0);
        points->setFloorShadow(true);
        points->setPlotLabel(points_label);
        map->registerSecondaryPlotter(points);
        return map;
    };

    SECTION("a 3-d pad with an overlay and no labels has no legend in any backend") {
        const auto map = map_under_points("", "");
        CHECK(map->legendEntries().empty());
        CHECK_FALSE(render(map, PlotBackend::ROOT).contains("Legend"));
        CHECK_FALSE(render(map, PlotBackend::MATPLOTLIB).contains("ax.legend("));
        CHECK_FALSE(render(map, PlotBackend::OCTAVE).contains("legend"));
    }

    SECTION("a 2-d pad with an overlay and no labels has none either") {
        auto const first = decadesGraph(false, false);
        first->registerSecondaryPlotter(decadesGraph(false, false));
        CHECK(first->legendEntries().empty());
        CHECK_FALSE(render(first, PlotBackend::ROOT).contains("Legend"));
        CHECK_FALSE(render(first, PlotBackend::MATPLOTLIB).contains("ax.legend("));
        CHECK_FALSE(render(first, PlotBackend::OCTAVE).contains("legend"));
    }

    SECTION("a labelled 3-d pad gets its legend where it was asked for, built from its series") {
        const auto map = map_under_points("the landscape", "evaluated candidates");
        map->setLegendPosition(LegendPosition::BOTTOM_RIGHT);
        CHECK(map->legendEntries().size() == 2);
        const std::string s = render(map, PlotBackend::ROOT);
        CHECK(s.contains("new TLegend(0.56, 0.13, 0.88, 0.29);"));
        CHECK(s.contains("->SetTextSize(0.045);"));
        // Only the series enter, each once, named in the script: not the map's cells, the shadows
        // or the frame, which TPad::BuildLegend() would have listed.
        CHECK(s.contains("legend->AddEntry(graph__0_0, \"evaluated candidates\", \"p\");"));
        CHECK(s.contains("legend->AddEntry(sample, \"the landscape\", \"f\");"));
        CHECK(s.contains("legend entries: 2"));
        CHECK_FALSE(s.contains("BuildLegend"));
        // The legend comes after everything of the pad is drawn.
        CHECK(drawnBeforeLegend(s));
        CHECK(render(map, PlotBackend::MATPLOTLIB).contains("], loc=\"lower right\")"));
        CHECK(render(map, PlotBackend::OCTAVE)
                  .contains("legend(s_, {'the landscape', 'evaluated candidates'});"));
    }

    SECTION("a placed legend is sized for the labelled series only") {
        const auto map = map_under_points("", "evaluated candidates");
        map->setLegendPosition(LegendPosition::BOTTOM_RIGHT);
        CHECK(map->legendEntries().size() == 1);
        CHECK(render(map, PlotBackend::ROOT).contains("new TLegend(0.56, 0.13, 0.88, 0.225);"));
    }

    SECTION("a placed legend draws a label too long for its box smaller, ROOT's own one need not") {
        const auto map = map_under_points("the landscape", "evaluated candidates");
        map->setLegendPosition(LegendPosition::TOP_LEFT);
        const std::string placed = render(map, PlotBackend::ROOT);
        CHECK(placed.contains("widest_at(size)"));
        CHECK(placed.contains("size = TMath::Max(floor_size, size * room / widest);"));
        CHECK(placed.contains("legend->SetTextSize(size);"));
        // ROOT's own placement on a 2-d pad sizes the text to its box itself. (The legend's own
        // measuring code, not GetXsize(): the canvas label measures itself too.)
        auto const first = decadesGraph(false, false);
        first->setPlotLabel("first");
        auto const second = decadesGraph(false, false);
        second->setPlotLabel("second");
        first->registerSecondaryPlotter(second);
        CHECK_FALSE(render(first, PlotBackend::ROOT).contains("widest_at"));
    }

    SECTION("a single series gets no legend, labelled or not") {
        auto const single = smallSurface(SurfaceProjection::NONE);
        single->setPlotLabel("a surface");
        CHECK(single->legendEntries().empty());
        CHECK_FALSE(render(single, PlotBackend::ROOT).contains("Legend"));
    }
}

/******************************************************************************/
// The legend of a pad is one description -- which series, in which order, with which text and
// which sample -- that every backend draws. A sample shows how its series is drawn: a line for a
// line, markers for points, both for a curve through points, the bars of a histogram, the middle
// colour of a colour map.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per case; the count comes from the assertion macros
TEST_CASE(
    "A legend entry's sample shows how its series is drawn in every backend",
    "[plotting][overlay][legend]"
) {
    SECTION("the sample follows the draw mode of every kind of series") {
        GPlotSpec g2(PlotKind::GRAPH_2D);
        g2.plot_mode = GraphPlotMode::SCATTER;
        CHECK(legendSampleOf(drawStyleOf(g2)) == LegendSample::MARKER);
        g2.plot_mode = GraphPlotMode::CURVE;
        CHECK(legendSampleOf(drawStyleOf(g2)) == LegendSample::LINE_AND_MARKER);
        g2.drawing_args = "L,same";
        CHECK(legendSampleOf(drawStyleOf(g2)) == LegendSample::LINE);
        g2.drawing_args = "A*";
        CHECK(legendSampleOf(drawStyleOf(g2)) == LegendSample::MARKER);
        GPlotSpec g3(PlotKind::GRAPH_3D);
        CHECK(legendSampleOf(drawStyleOf(g3)) == LegendSample::MARKER);
        g3.plot_mode = GraphPlotMode::CURVE;
        CHECK(legendSampleOf(drawStyleOf(g3)) == LegendSample::LINE_AND_MARKER);
        g3.projection = SurfaceProjection::FLOOR;
        CHECK(legendSampleOf(drawStyleOf(g3)) == LegendSample::COLOUR_MAP);
        GPlotSpec surface(PlotKind::GRAPH_3D);
        surface.drawing_args = "SURF2Z";
        CHECK(legendSampleOf(drawStyleOf(surface)) == LegendSample::COLOUR_MAP);
        CHECK(legendSampleOf(drawStyleOf(GPlotSpec(PlotKind::GRAPH_4D))) == LegendSample::MARKER);
        CHECK(legendSampleOf(drawStyleOf(GPlotSpec(PlotKind::HIST_1D))) == LegendSample::FILL);
        GPlotSpec h2(PlotKind::HIST_2D);
        CHECK(legendSampleOf(drawStyleOf(h2)) == LegendSample::COLOUR_MAP); // no option: ROOT's COL
        h2.drawing_args = "COLZ";
        CHECK(legendSampleOf(drawStyleOf(h2)) == LegendSample::COLOUR_MAP);
        h2.drawing_args = "BOX";
        CHECK(legendSampleOf(drawStyleOf(h2)) == LegendSample::FILL);
        CHECK(legendSampleOf(drawStyleOf(GPlotSpec(PlotKind::FUNCTION_1D))) == LegendSample::LINE);
    }

    SECTION("ROOT draws each sample from its series' object as the description says") {
        auto const scatter = decadesGraph(false, false);
        scatter->setPlotMode(GraphPlotMode::SCATTER);
        scatter->setPlotLabel("points");
        auto const curve = decadesGraph(false, false);
        curve->setPlotMode(GraphPlotMode::CURVE);
        curve->setPlotLabel("a curve");
        scatter->registerSecondaryPlotter(curve);
        const std::string s = render(scatter, PlotBackend::ROOT);
        CHECK(s.contains("legend->AddEntry(graph_0, \"points\", \"p\");"));
        CHECK(s.contains("legend->AddEntry(graph_0_0, \"a curve\", \"lp\");"));
        CHECK_FALSE(s.contains("InheritsFrom"));
    }

    SECTION("a labelled 4-d graph laid over another is listed, in ROOT and in Octave") {
        const auto cloud = [](const std::string &label) {
            auto g = std::make_shared<GGraph4D>();
            (*g) & std::tuple<double, double, double, double>(0., 0., 0., 1.);
            (*g) & std::tuple<double, double, double, double>(1., 1., 1., 2.);
            (*g) & std::tuple<double, double, double, double>(2., 0., 1., 3.);
            g->setPlotLabel(label);
            return g;
        };
        auto const first = cloud("first");
        first->registerSecondaryPlotter(cloud("second"));
        const std::string root = render(first, PlotBackend::ROOT);
        CHECK(root.contains("legend->AddEntry(pm3d__0_1, \"first\", \"p\");"));
        CHECK(root.contains("legend->AddEntry(pm3d__0_0_1, \"second\", \"p\");"));
        CHECK_FALSE(
            root.contains("fr__0_0")
        ); // an overlay draws no frame of its own: the pad keeps its box
        const std::string oct = render(first, PlotBackend::OCTAVE);
        CHECK(oct.contains("legend(s_, {'first', 'second'});"));
        CHECK_FALSE(oct.contains("legend('show')"));
    }

    SECTION("a labelled map without its surface is listed in matplotlib and Octave too") {
        auto const map = smallSurface(SurfaceProjection::FLOOR);
        map->setDrawSurface(false);
        map->setPlotLabel("the landscape");
        auto const points = std::make_shared<GGraph3D>();
        (*points) & std::tuple<double, double, double>(0.5, 0.5, 3.0);
        points->setPlotLabel(" "); // white space names nothing
        map->registerSecondaryPlotter(points);
        REQUIRE(map->legendEntries().size() == 1);
        CHECK(map->legendEntries()[0].sample == LegendSample::COLOUR_MAP);
        const std::string mpl = render(map, PlotBackend::MATPLOTLIB);
        CHECK(mpl.contains(
            "ax.legend(handles=[_legend_sample(_colours[0], \"COLOUR_MAP\", 0, \"-\")], "
            "labels=[\"the "
            "landscape\"], loc=\"upper left\")"
        ));
        CHECK_FALSE(mpl.contains("ax.legend()"));
        const std::string oct = render(map, PlotBackend::OCTAVE);
        // A filled sample is a square marker: a patch without data never reaches the gnuplot
        // toolkit's key.
        CHECK(oct.contains(
            "s_(end + 1) = plot3(NaN, NaN, NaN, 'LineStyle', 'none', 'Marker', 's', 'MarkerSize', "
            "10, 'MarkerFaceColor', cs_{1}"
        ));
        CHECK_FALSE(oct.contains("patch("));
        CHECK(oct.contains("legend(s_, {'the landscape'});"));
        const std::string root = render(map, PlotBackend::ROOT);
        CHECK(root.contains("legend->AddEntry(sample, \"the landscape\", \"f\");"));
        CHECK(root.contains("legend entries: 1"));
    }

    SECTION("matplotlib and Octave draw a scatter plot as markers alone, as its sample shows") {
        auto const scatter = decadesGraph(false, false);
        scatter->setPlotMode(GraphPlotMode::SCATTER);
        scatter->setPlotLabel("points");
        auto const curve = decadesGraph(false, false);
        curve->setPlotLabel("a curve");
        scatter->registerSecondaryPlotter(curve);
        const std::string mpl = render(scatter, PlotBackend::MATPLOTLIB);
        CHECK(mpl.contains("marker=\"o\", linestyle=\"none\", label=\"points\""));
        CHECK(mpl.contains(
            "_legend_sample(_colours[0], \"MARKER\", 0, \"-\"), _legend_sample(_colours[1], "
            "\"LINE_AND_MARKER\", 0, \"-\")"
        ));
        const std::string oct = render(scatter, PlotBackend::OCTAVE);
        CHECK(oct.contains("], 'o');"));
        CHECK(oct.contains("], '-o');"));
        CHECK_FALSE(oct.contains("DisplayName")); // a named object would enter the key twice
    }
}

/******************************************************************************/
// gnuplot and the data export (for an external renderer) follow the same legend description as
// ROOT, matplotlib and Octave: no key for a single series or none labelled, the listed series
// alone, and how each is drawn.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per backend; the count comes from the assertion macros
TEST_CASE(
    "gnuplot and the data export follow the legend description",
    "[plotting][overlay][legend]"
) {
    const auto pad = [] {
        auto first = decadesGraph(false, false);
        first->setPlotMode(GraphPlotMode::SCATTER);
        first->setPlotLabel("first");
        auto const second = decadesGraph(false, false); // no label
        first->registerSecondaryPlotter(second);
        return first;
    };

    SECTION("gnuplot names the listed series alone and shows no key where there is no legend") {
        const std::string gp = render(pad(), PlotBackend::GNUPLOT);
        CHECK(gp.contains("with points pointtype 7 title \"first\""));
        CHECK(gp.contains("with linespoints notitle"));
        CHECK_FALSE(gp.contains("unset key"));
        auto const single = decadesGraph(false, false);
        single->setPlotLabel("alone");
        const std::string one = render(single, PlotBackend::GNUPLOT);
        CHECK(one.contains("unset key"));
        CHECK(one.contains("set key default"));
    }

    SECTION("the data export says which series the legend lists, with which sample") {
        GPlotDesigner gpd("data csv", 1, 1);
        gpd.setDataFormat(DataFormat::CSV);
        gpd.registerPlotter(pad());
        const auto series = csvManifest(gpd.plot()).at("series").as_array();
        REQUIRE(series.size() == 2);
        CHECK(textOf(series[0].at("draw_style")) == "markers");
        CHECK(textOf(series[0].at("legend_sample")) == "MARKER");
        CHECK(textOf(series[1].at("draw_style")) == "line+markers");
        CHECK_FALSE(series[1].as_object().contains("legend_sample"));
    }
}

/******************************************************************************/
// Where a legend lies and how small its text may get. On a 3-d pad ROOT's own placement sees only
// the pad's 2-d grid and put the legend over the front-left axis; AUTO there is the band at the top
// left, in every backend the upper left. A label too long for its box is drawn smaller down to a
// readable size, and then the box grows away from its side of the pad.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per case; the count comes from the assertion macros
TEST_CASE(
    "A 3-d pad's legend lies at the upper left and a long label widens its box",
    "[plotting][overlay][legend]"
) {
    const auto map_under_points = [](const std::string &points_label) {
        auto map = smallSurface(SurfaceProjection::FLOOR);
        map->setDrawSurface(false);
        map->setPlotLabel("the landscape");
        auto const points = std::make_shared<GGraph3D>();
        (*points) & std::tuple<double, double, double>(0.5, 0.5, 3.0);
        points->setPlotLabel(points_label);
        map->registerSecondaryPlotter(points);
        return map;
    };

    SECTION("AUTO on a 3-d pad is the band at the top left, on a 2-d pad ROOT's own placement") {
        const auto map = map_under_points("evaluated candidates");
        const auto [x1, y1, x2, y2] = legendBox3D(2);
        CHECK(std::abs(y2 - 0.92) < 1e-12);
        CHECK(std::abs(y1 - 0.82) < 1e-12);
        CHECK(std::abs(x1 - 0.01) < 1e-12);
        const std::string root = render(map, PlotBackend::ROOT);
        CHECK(root.contains(
            "TLegend *legend = new TLegend(0.01, 0.82, 0.35, 0.92); // a 3-d pad: the band at the "
            "top left"
        ));
        CHECK(root.contains("legend->SetTextSize(0.035);"));
        CHECK_FALSE(root.contains("new TLegend(0.3, 0.21)"));
        CHECK(render(map, PlotBackend::MATPLOTLIB).contains("], loc=\"upper left\")"));
        CHECK(render(map, PlotBackend::OCTAVE).contains("legend('location', 'northwest');"));
        auto const first = decadesGraph(false, false);
        first->setPlotLabel("first");
        auto const second = decadesGraph(false, false);
        second->setPlotLabel("second");
        first->registerSecondaryPlotter(second);
        CHECK(render(first, PlotBackend::ROOT)
                  .contains("TLegend *legend = new TLegend(0.3, 0.21); // placed by ROOT"));
        CHECK_FALSE(render(first, PlotBackend::MATPLOTLIB).contains("loc="));
    }

    SECTION("gnuplot puts the key of a 3-d pad at the top left") {
        auto const points = std::make_shared<GGraph3D>();
        (*points) & std::tuple<double, double, double>(0.5, 0.5, 3.0);
        points->setPlotLabel("points");
        auto const more = std::make_shared<GGraph3D>();
        (*more) & std::tuple<double, double, double>(0.2, 0.1, 1.0);
        more->setPlotLabel("more points");
        points->registerSecondaryPlotter(more);
        CHECK(render(points, PlotBackend::GNUPLOT).contains("set key top left"));
    }

    SECTION("a label too long for its box: no smaller than the floor, and the box grows") {
        const std::string long_label(120, 'x');
        auto const map = map_under_points(long_label);
        map->setLegendPosition(LegendPosition::TOP_LEFT);
        const std::string left = render(map, PlotBackend::ROOT);
        CHECK(left.contains("floor_size = 0.035;"));
        CHECK(left.contains(
            "legend->SetX2(TMath::Min(TMath::Max(x2, 1. - gPad->GetRightMargin() - 0.02), x1 + "
            "width));"
        ));
        CHECK(left.contains("e->SetLabel((text + \"...\").Data());"));
        map->setLegendPosition(LegendPosition::BOTTOM_RIGHT);
        const std::string right = render(map, PlotBackend::ROOT);
        CHECK(right.contains(
            "legend->SetX1(TMath::Max(TMath::Min(x1, gPad->GetLeftMargin() + 0.01), x2 - width));"
        ));
        CHECK(LEGEND_MIN_TEXT_SIZE < LEGEND_TEXT_SIZE);
    }
}

/******************************************************************************/
// One resolved description per series, GBasePlotter::drawStyle(): every backend takes both its
// drawing of a series and the series' legend sample from it, the data export carries it for the
// external renderer, and ROOT's draw option of a 2-d graph is made from it.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per case; the count comes from the assertion macros
TEST_CASE(
    "Every backend draws a series and its legend sample from one draw style",
    "[plotting][overlay][legend][style]"
) {
    const auto errors = [](const std::string &label) {
        auto g = std::make_shared<GGraph2ED>();
        (*g) & std::tuple<double, double, double, double>(1., 0.1, 2., 0.2);
        (*g) & std::tuple<double, double, double, double>(2., 0.1, 3., 0.2);
        g->setPlotLabel(label);
        return g;
    };

    SECTION("an error-bar curve is drawn with its line and listed with it, in every backend") {
        auto const first = errors("first");
        first->registerSecondaryPlotter(errors("second"));
        CHECK(first->drawStyle().line);
        CHECK(first->drawStyle().error_bars);
        const std::string mpl = render(first, PlotBackend::MATPLOTLIB);
        CHECK(mpl.contains("fmt=\"-o\""));
        CHECK(mpl.contains("_legend_sample(_colours[0], \"LINE_AND_MARKER\", 0, \"-\")"));
        const std::string oct = render(first, PlotBackend::OCTAVE);
        CHECK(oct.contains("], '-o');"));
        CHECK(render(first, PlotBackend::GNUPLOT).contains("with xyerrorlines title \"first\""));
        CHECK(render(first, PlotBackend::ROOT).contains("->Draw(\"APL\");"));
        GPlotDesigner gpd("data", 1, 1);
        gpd.setDataFormat(DataFormat::CSV);
        gpd.registerPlotter(first);
        const auto series = firstSeriesOf(gpd.plot());
        CHECK(textOf(series.at("draw_style")) == "line+markers+error_bars");
        CHECK(textOf(series.at("legend_sample")) == "LINE_AND_MARKER");
    }

    SECTION("a line sample takes the series' line width in matplotlib and Octave") {
        auto const first = decadesGraph(false, false);
        first->setPlotLabel("first");
        first->setLineWidth(2);
        auto const second = decadesGraph(false, false);
        second->setPlotLabel("second");
        second->setLineWidth(2);
        first->registerSecondaryPlotter(second);
        CHECK(render(first, PlotBackend::MATPLOTLIB)
                  .contains("_legend_sample(_colours[0], \"LINE_AND_MARKER\", 2, \"-\")"));
        CHECK(render(first, PlotBackend::OCTAVE).contains("'Color', cs_{1}, 'LineWidth', 2);"));
    }

    SECTION("a 2-d histogram's own option and a graph's arrows reach the draw style") {
        GHistogram2D boxes(10, 10);
        CHECK(boxes.drawStyle().colour_map); // no option: ROOT draws COL
        boxes.setDrawOption(DrawOption2D::BOX);
        CHECK(boxes.drawStyle().fill); // boxes in the histogram's colours
        CHECK_FALSE(isThreeDimensional(boxes.plotSpec()));
        GHistogram2D surface(10, 10);
        surface.setDrawOption(DrawOption2D::SURF1);
        CHECK(surface.drawStyle().colour_map);
        CHECK(isThreeDimensional(surface.plotSpec()));
        auto const arrows = decadesGraph(false, false);
        arrows->setDrawArrows(true);
        CHECK(arrows->plotSpec().toJson().contains("\"arrows\": true"));
        CHECK_FALSE(arrows->drawStyle().line); // the arrows join the points, ROOT draws them alone
        CHECK(legendSampleOf(arrows->drawStyle()) == LegendSample::MARKER);
        CHECK(makePlotter(arrows->plotSpec())->drawStyle().arrows);
    }

    SECTION("a 3-d curve's sample is an object of its own; the drawn graph keeps its line") {
        auto const map = smallSurface(SurfaceProjection::NONE);
        map->setPlotLabel("points");
        auto const curve = std::make_shared<GGraph3D>();
        (*curve) & std::tuple<double, double, double>(0., 0., 1.);
        (*curve) & std::tuple<double, double, double>(1., 1., 2.);
        curve->setDrawLines(true);
        curve->setPlotLabel("a curve");
        map->registerSecondaryPlotter(curve);
        const std::string root = render(map, PlotBackend::ROOT);
        // Only the poly-line has width 3, not the drawn graph.
        CHECK(root.contains("lines_graph__0_0->SetLineWidth(3);"));
        CHECK_FALSE(root.contains("\ngraph__0_0->SetLineWidth(3);"));
        CHECK_FALSE(root.contains(" graph__0_0->SetLineWidth(3);"));
        CHECK(root.contains("TGraph *legend_graph__0_0 = new TGraph();"));
        CHECK(root.contains("legend->AddEntry(legend_graph__0_0, \"a curve\", \"lp\");"));
    }
}

/******************************************************************************/
// The band of a 3-d pad has a bottom: five entries reach it, six or seven share it at a second,
// lower text size, and more are summed up in a last row.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per case; the count comes from the assertion macros
TEST_CASE(
    "The band of a 3-d pad's legend keeps its bottom for many series",
    "[plotting][overlay][legend]"
) {
    CHECK(std::abs(std::get<1>(legendBox3D(5)) - 0.70) < 1e-12);
    CHECK(std::abs(std::get<1>(legendBox3D(9)) - 0.70) < 1e-12);
    CHECK(legendTextSize3D(5) == LEGEND_MIN_TEXT_SIZE);
    CHECK(legendTextSize3D(6) == LEGEND_CROWDED_TEXT_SIZE);

    auto const primary = smallSurface(SurfaceProjection::NONE);
    primary->setPlotLabel("series 0");
    for(int i = 1; i < 9; ++i) {
        auto const more = std::make_shared<GGraph3D>();
        (*more) & std::tuple<double, double, double>(0.1 * i, 0.2, 1.);
        more->setPlotLabel("series " + std::to_string(i));
        primary->registerSecondaryPlotter(more);
    }
    REQUIRE(primary->legendEntries().size() == 9);
    const std::string root = render(primary, PlotBackend::ROOT);
    CHECK(
        root.contains("new TLegend(0.01, 0.7, 0.35, 0.92); // a 3-d pad: the band at the top left")
    );
    CHECK(root.contains("legend->SetTextSize(0.025);"));
    CHECK(root.contains("\"series 5\""));
    CHECK_FALSE(root.contains("\"series 6\", "));
    CHECK(root.contains("legend->AddEntry((TObject *)nullptr, \"and 3 more series\", \"\");"));
    CHECK(root.contains("legend entries: 7"));
}

/******************************************************************************/
// ROOT's own placement of a 2-d legend does not avoid data; FREEST puts it in the corner that
// covers the fewest of the pad's points and line samples, in every backend.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per case; the count comes from the assertion macros
TEST_CASE(
    "FREEST puts a 2-d legend in the corner its data leave most free",
    "[plotting][overlay][legend]"
) {
    SECTION("the freest corner of points and a curve") {
        // A cloud along the top and a curve through the lower right: the lower right, the first
        // preference, is covered, the middle of the right side, the second, is free.
        std::vector<std::pair<double, double>> cloud;
        for(int i = 0; i <= 40; ++i) {
            cloud.emplace_back(i, 8. + 0.05 * (i % 7));
        }
        const std::vector<std::vector<std::pair<double, double>>> curve{{{20., 0.}, {40., 0.5}}};
        CHECK(freestLegendCorner(curve, {cloud}, 2) == LegendPosition::CENTER_RIGHT);
        // A point in the lower left instead of the curve: the lower right is free.
        auto with_point = cloud;
        with_point.emplace_back(0., 0.);
        CHECK(freestLegendCorner({}, {with_point}, 2) == LegendPosition::BOTTOM_RIGHT);
        // Covered everywhere: the corner that covers the fewest.
        std::vector<std::pair<double, double>> everywhere;
        for(int i = 0; i <= 40; ++i) {
            for(int j = 0; j <= 40; ++j) {
                if(i <= 30 || j <= 30) { // the top right is left a little freer
                    everywhere.emplace_back(i, j);
                }
            }
        }
        CHECK(freestLegendCorner({}, {everywhere}, 2) == LegendPosition::TOP_RIGHT);
        // A box that grows for a long label is judged at its grown width: points at the left of the
        // middle of the right side leave it free for a narrow box only.
        std::vector<std::pair<double, double>> left_of_middle{{0., 0.}, {40., 10.}};
        for(int i = 10; i <= 20; ++i) {
            left_of_middle.emplace_back(i, 5.);
        }
        const std::vector<std::vector<std::pair<double, double>>> bottom_curve{
            {{0., 0.}, {40., 0.}}
        };
        CHECK(
            freestLegendCorner(bottom_curve, {left_of_middle}, 2) == LegendPosition::CENTER_RIGHT
        );
        CHECK(
            freestLegendCorner(bottom_curve, {left_of_middle}, 2, false, false, 0.75) !=
            LegendPosition::CENTER_RIGHT
        );
        // A vertex of a curve weighs as much as a marker: a box over a piece of line with two
        // vertices is freer than one over ten markers.
        std::vector<std::pair<double, double>> right_cloud{{0., 0.}, {40., 10.}};
        for(int i = 0; i < 10; ++i) {
            right_cloud.emplace_back(35. + 0.3 * i, 1.); // the lower right
            right_cloud.emplace_back(35. + 0.3 * i, 5.); // the middle of the right side
            right_cloud.emplace_back(2. + 0.3 * i, 9.);  // the top left
            right_cloud.emplace_back(35. + 0.3 * i, 9.); // the top right
        }
        const std::vector<std::vector<std::pair<double, double>>> low_left{{{0., 0.5}, {8., 0.5}}};
        CHECK(freestLegendCorner(low_left, {right_cloud}, 2) == LegendPosition::BOTTOM_LEFT);
        // A segment that crosses a box without a vertex inside counts like a marker: a box it
        // crosses is no freer than one over a single marker (the first of them in the order of
        // preference is taken), however little of the segment lies inside.
        const std::vector<std::vector<std::pair<double, double>>> crossing{
            {{30., 3.6}, {30., 6.4}}
        };
        const std::vector<std::vector<std::pair<double, double>>> markers{
            {{0., 0.},
             {40., 10.},
             {38., 1.}, // the range; one marker in the lower right
             {2., 9.},
             {3., 9.},
             {4., 9.},
             {2., 1.},
             {3., 1.}, // three in the top left and lower left,
             {4., 1.},
             {36., 9.},
             {37., 9.},
             {38., 9.}}
        }; // and in the top right
        CHECK(freestLegendCorner(crossing, markers, 2) == LegendPosition::BOTTOM_RIGHT);
        // A segment is straight in the pad, as it is drawn: on a logarithmic x axis the line from
        // (1, 0) to (1000, 1) runs diagonally across the pad and leaves the lower right free. (As a
        // straight line in the data it would hug the bottom and rise at the right.)
        const std::vector<std::vector<std::pair<double, double>>> diagonal{{{1., 0.}, {1000., 1.}}};
        CHECK(freestLegendCorner(diagonal, {}, 1, true) == LegendPosition::BOTTOM_RIGHT);
    }

    SECTION("every backend places a FREEST legend in that corner; a 3-d pad keeps its band") {
        auto const points = std::make_shared<GGraph2D>();
        points->setPlotMode(GraphPlotMode::SCATTER);
        points->setPlotLabel("points");
        auto const line = std::make_shared<GGraph2D>();
        line->setPlotLabel("a line");
        for(int i = 0; i <= 40; ++i) {
            (*points) & std::tuple<double, double>(i, 8. + 0.05 * (i % 7));
        }
        (*line) & std::tuple<double, double>(20., 0.);
        (*line) & std::tuple<double, double>(40., 0.5);
        points->registerSecondaryPlotter(line);
        points->setLegendPosition(LegendPosition::FREEST);
        CHECK(points->legendPosition() == LegendPosition::FREEST);
        CHECK(points->legendPlace() == LegendPosition::CENTER_RIGHT);
        CHECK(render(points, PlotBackend::ROOT).contains("new TLegend(0.56, 0.42, 0.88, 0.58);"));
        CHECK(render(points, PlotBackend::MATPLOTLIB).contains("], loc=\"center right\")"));
        CHECK(render(points, PlotBackend::OCTAVE).contains("legend('location', 'east');"));
        CHECK(render(points, PlotBackend::GNUPLOT).contains("set key right center"));
        CHECK(points->plotSpec().toJson().contains("\"legend\": \"FREEST\""));

        auto const map = smallSurface(SurfaceProjection::NONE);
        map->setPlotLabel("a surface");
        auto const more = smallSurface(SurfaceProjection::NONE);
        more->setPlotLabel("another");
        map->registerSecondaryPlotter(more);
        map->setLegendPosition(LegendPosition::FREEST);
        CHECK(map->legendPlace() == LegendPosition::AUTO);
        CHECK(render(map, PlotBackend::ROOT).contains("// a 3-d pad: the band at the top left"));
    }
}

/******************************************************************************/
// 4-d graphs laid over each other share the primary's frame, which holds all their points; every
// marker paints its one point only.
TEST_CASE(
    "Overlaid 4-d graphs share one frame that holds all their points",
    "[plotting][overlay]"
) {
    auto const first = std::make_shared<GGraph4D>();
    (*first) & std::tuple<double, double, double, double>(0., 0., 0., 1.);
    (*first) & std::tuple<double, double, double, double>(2., 1., 1., 2.);
    auto const second = std::make_shared<GGraph4D>();
    (*second) & std::tuple<double, double, double, double>(3., -1., 4., 1.);
    (*second) & std::tuple<double, double, double, double>(1., 0.5, 0.5, 3.);
    first->registerSecondaryPlotter(second);
    const std::string root = render(first, PlotBackend::ROOT);
    CHECK(root.contains("new TH3F(\"fr__0\",\"fr__0\",10, 0, 3, 10, -1, 1, 10, 0, 4);"));
    CHECK_FALSE(root.contains("fr__0_0"));
    CHECK(root.contains("pm3d__0_1->SetPoint(0, "));
    CHECK(root.contains("pm3d__0_0_1->SetPoint(0, "));
    CHECK_FALSE(root.contains("->SetPoint(1, "));
}

/******************************************************************************/
// A figure whose data leave no corner free makes room for its legend: the frame leaves the legend a
// band of its own below (or above) the data.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per case; the count comes from the assertion macros
TEST_CASE("A pad can leave its legend a band of its own", "[plotting][overlay][legend]") {
    auto const first = decadesGraph(false, false);
    first->setPlotLabel("first");
    auto const second = decadesGraph(false, false);
    second->setPlotLabel("second");
    first->registerSecondaryPlotter(second);
    first->setLegendPosition(LegendPosition::BOTTOM_RIGHT);
    CHECK_FALSE(render(first, PlotBackend::ROOT).contains("the legend's band"));
    first->setLegendRoom(true);
    const std::string below = render(first, PlotBackend::ROOT);
    CHECK(below.contains("the legend's band: no data under the legend, by construction"));
    CHECK(below.contains("const double edge = 0.31; // of the pad"));
    CHECK(below.contains("if(new_lo < lo) first->SetMinimum(g(new_lo));"));
    CHECK(below.contains("// legend room: 1"));
    first->setLegendPosition(LegendPosition::TOP_LEFT);
    const std::string above = render(first, PlotBackend::ROOT);
    CHECK(above.contains("const double edge = 0.7; // of the pad"));
    CHECK(above.contains("if(new_hi > hi) first->SetMaximum(g(new_hi));"));
    // No band where the legend lies in no corner.
    first->setLegendPosition(LegendPosition::CENTER_RIGHT);
    CHECK_FALSE(render(first, PlotBackend::ROOT).contains("the legend's band"));
    // It travels through the spec.
    first->setLegendPosition(LegendPosition::BOTTOM_RIGHT);
    CHECK(first->plotSpec().toJson().contains("\"legend_room\": true"));
    CHECK(makePlotter(first->plotSpec())->legendRoom());
}

/******************************************************************************/
// A 2-d histogram rebuilt from its plot spec keeps its setDrawOption() choice as a choice: as an overlay
// it is still drawn into the pad of its primary.
TEST_CASE(
    "A 2-d histogram rebuilt from its spec keeps its option and its place as an overlay",
    "[plotting][overlay]"
) {
    auto const primary = std::make_shared<GHistogram2D>(10, 10);
    primary->setDrawOption(DrawOption2D::BOX);
    (*primary) & std::tuple<double, double>(0., 0.);
    (*primary) & std::tuple<double, double>(1., 1.);
    auto const original = std::make_shared<GHistogram2D>(10, 10);
    original->setDrawOption(DrawOption2D::BOX);
    auto rebuilt = makePlotter(original->plotSpec());
    auto *h2 = dynamic_cast<GHistogram2D *>(rebuilt.get());
    REQUIRE(h2 != nullptr);
    (*h2) & std::tuple<double, double>(0.5, 0.5);
    (*h2) & std::tuple<double, double>(0.2, 0.8);
    CHECK(h2->drawOption() == DrawOption2D::BOX);
    CHECK(h2->plotSpec().drawing_args == "BOX");
    primary->registerSecondaryPlotter(std::shared_ptr<GBasePlotter>(std::move(rebuilt)));
    const std::string root = render(primary, PlotBackend::ROOT);
    CHECK(root.contains("->Draw(\"BOX,same\");"));
}

/******************************************************************************/
// The canvas label of a ROOT figure has one text size, whatever its letters: ROOT's own size follows
// the height of the label's letters, so a label without descenders came out smaller than one with
// them. The size is set, and only a label too wide for its box is drawn smaller.
TEST_CASE(
    "The canvas label of a ROOT figure has one text size whatever its letters",
    "[plotting]"
) {
    auto const g = std::make_shared<GGraph2D>();
    (*g) & std::tuple<double, double>(1.0, 2.0);
    GPlotDesigner gpd("nm on the Zakharov function", 1, 1);
    gpd.registerPlotter(g);

    const std::string s = gpd.plot();
    std::ostringstream size;
    size.imbue(std::locale::classic());
    size << "double size = " << CANVAS_LABEL_TEXT_SIZE << ";";
    const auto label = s.find("new TPaveLabel(");
    const auto set = s.find("canvasTitle->SetTextSize(size);");
    const auto draw = s.find("canvasTitle->Draw();");
    REQUIRE(label != std::string::npos);
    CHECK(s.contains(size.str()));
    REQUIRE(set != std::string::npos);
    REQUIRE(draw != std::string::npos);
    CHECK(label < set);
    CHECK(set < draw);
    // Without a canvas label there is nothing to size.
    gpd.setShowCanvasLabel(false);
    CHECK_FALSE(gpd.plot().contains("canvasTitle"));
}

/******************************************************************************/
// writeToFile() looks at its stream: a file it cannot open (a directory that cannot be created,
// an empty name) is refused with a message, so the caller does not believe the plot saved.
TEST_CASE("writeToFile refuses a file it cannot write", "[plotting]") {
    auto const g = std::make_shared<GGraph2D>();
    (*g) & std::tuple<double, double>(1.0, 2.0);
    GPlotDesigner gpd("a figure", 1, 1);
    gpd.registerPlotter(g);

    const std::filesystem::path dir = Gem::Common::Testing::processScratchPath("dietrich-write");
    std::filesystem::create_directories(dir);
    // A directory that does not exist is created; one that cannot be (a file in its place) is not
    gpd.writeToFile(dir / "no-such-directory" / "figure.C");
    CHECK(std::filesystem::exists(dir / "no-such-directory" / "figure.C"));
    gpd.writeToFile(dir / "plain");
    CHECK_THROWS_AS(gpd.writeToFile(dir / "plain" / "figure.C"), GException);
    CHECK_THROWS_AS(gpd.writeToFile(std::filesystem::path{}), GException);

    // A file that can be written is written in full.
    const std::filesystem::path file = dir / "figure.C";
    gpd.writeToFile(file);
    REQUIRE(std::filesystem::exists(file));
    CHECK(std::filesystem::file_size(file) == gpd.plot(file).size());
    std::filesystem::remove_all(dir);
}

/******************************************************************************/
// ROOT puts an axis title at the far end of its axis. In a 3-d graph the x title then ran into the
// colour palette of a projected surface and the y title into the tick labels of its own axis. The
// titles of the two floor axes are centred and set further out.
TEST_CASE("The floor-axis titles of a 3-d graph are centred and clear of the ticks", "[plotting]") {
    for(const auto projection : {SurfaceProjection::NONE, SurfaceProjection::FLOOR}) {
        auto const g = std::make_shared<GGraph3D>();
        for(int i = 0; i < 3; ++i) {
            for(int j = 0; j < 3; ++j) {
                (*g) & std::tuple<double, double, double>(i, j, i * j);
            }
        }
        g->setSurfaceProjection(projection);
        g->setXAxisLabel("input 1");
        g->setYAxisLabel("input 2");
        const std::string s = rootMacroOf(g);
        CHECK(s.contains("->GetXaxis()->CenterTitle();"));
        CHECK(s.contains("->GetYaxis()->CenterTitle();"));
        CHECK(s.contains("->GetXaxis()->SetTitleOffset(2);"));
        CHECK(s.contains("->GetYaxis()->SetTitleOffset(2.5);"));
    }
}

/******************************************************************************/
// ROOT's own default marker is a dot of one pixel: the points of a scatter plot come out faint and
// the legend sample, which copies the marker, invisible. A scatter plot -- also one with error bars
// -- draws small filled circles; a curve keeps its line without them, and a draw option of the
// plotter's own that names ROOT's star marker keeps its stars.
TEST_CASE("A 2-d scatter plot draws visible markers in ROOT", "[plotting]") {
    const std::string marker = "->SetMarkerStyle(20);";
    const std::string size = "->SetMarkerSize(0.5);";

    auto const scatter = std::make_shared<GGraph2D>();
    scatter->setPlotMode(GraphPlotMode::SCATTER);
    (*scatter) & std::tuple<double, double>(1.0, 2.0);
    (*scatter) & std::tuple<double, double>(2.0, 3.0);
    const std::string s = rootMacroOf(scatter);
    CHECK(s.contains(marker));
    CHECK(s.contains(size));

    auto const with_errors = std::make_shared<GGraph2ED>();
    with_errors->setPlotMode(GraphPlotMode::SCATTER);
    (*with_errors) & std::tuple<double, double, double, double>(1.0, 0.1, 2.0, 0.2);
    (*with_errors) & std::tuple<double, double, double, double>(3.0, 0.3, 4.0, 0.4);
    const std::string e = rootMacroOf(with_errors);
    CHECK(e.contains(marker));
    CHECK(e.contains(size));

    auto const curve = std::make_shared<GGraph2D>();
    curve->setPlotMode(GraphPlotMode::CURVE);
    (*curve) & std::tuple<double, double>(1.0, 2.0);
    (*curve) & std::tuple<double, double>(2.0, 3.0);
    CHECK_FALSE(rootMacroOf(curve).contains(size));

    // A draw option of the plotter's own that names ROOT's star marker keeps its stars as they were
    auto const stars = std::make_shared<GGraph2D>();
    stars->setPlotMode(GraphPlotMode::SCATTER);
    stars->setDrawingArguments("A*");
    (*stars) & std::tuple<double, double>(1.0, 2.0);
    (*stars) & std::tuple<double, double>(2.0, 3.0);
    CHECK_FALSE(rootMacroOf(stars).contains(size));
}

/******************************************************************************/
// The line of a 2-d graph and of a 1-d function takes the plotter's line style in every backend,
// and so does its legend sample; a plotter that sets none draws a solid line.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per backend; the count comes from the assertion macros
TEST_CASE("A line style reaches every backend and the legend", "[plotting][linestyle]") {
    const auto pad = [](bool set) {
        auto first = decadesGraph(false, false);
        first->setPlotLabel("upper");
        auto const second = decadesGraph(false, false);
        second->setPlotLabel("lower");
        first->registerSecondaryPlotter(second);
        if(set) {
            first->setLineStyle(LineStyle::SHORT_DASHED);
            second->setLineStyle(LineStyle::DOTTED);
        }
        return first;
    };

    SECTION("ROOT sets the style of each graph") {
        const std::string s = render(pad(true), PlotBackend::ROOT);
        CHECK(s.contains("->SetLineStyle(2);"));
        CHECK(s.contains("->SetLineStyle(3);"));
    }

    SECTION("gnuplot gives each dataset its dash pattern, which its key takes") {
        const std::string s = render(pad(true), PlotBackend::GNUPLOT);
        CHECK(s.contains("title \"upper\" dashtype \"-\""));
        CHECK(s.contains("title \"lower\" dashtype \".\""));
    }

    SECTION("matplotlib draws each line and its legend sample in its style") {
        const std::string s = render(pad(true), PlotBackend::MATPLOTLIB);
        CHECK(s.contains(R"(marker="o", linestyle="--", label="upper")"));
        CHECK(s.contains(R"(marker="o", linestyle=":", label="lower")"));
        CHECK(s.contains(R"(_legend_sample(_colours[0], "LINE_AND_MARKER", 0, "--"))"));
        CHECK(s.contains(R"(_legend_sample(_colours[1], "LINE_AND_MARKER", 0, ":"))"));
        auto const first = pad(true);
        first->setLineStyle(LineStyle::LONG_DASHED);
        CHECK(render(first, PlotBackend::MATPLOTLIB).contains("linestyle=(0, (8, 3)), label="));
    }

    SECTION("Octave draws each line and its legend sample in its style, and refuses a long dash") {
        const std::string s = render(pad(true), PlotBackend::OCTAVE);
        CHECK(s.contains("], '--o');"));
        CHECK(s.contains("], ':o');"));
        CHECK(s.contains("'LineStyle', '--', 'Marker', 'o', 'Color', cs_{1});"));
        CHECK(s.contains("'LineStyle', ':', 'Marker', 'o', 'Color', cs_{2});"));
        auto const first = pad(true);
        first->setLineStyle(LineStyle::LONG_DASH_DOT);
        CHECK_THROWS_AS(render(first, PlotBackend::OCTAVE), GException);
    }

    SECTION("the data export names the style of each series") {
        GPlotDesigner gpd("data", 1, 1);
        gpd.setDataFormat(DataFormat::CSV);
        gpd.registerPlotter(pad(true));
        std::vector<std::string> styles;
        for(const auto &series : csvManifest(gpd.plot()).at("series").as_array()) {
            if(series.as_object().contains("line_style")) {
                styles.push_back(textOf(series.at("line_style")));
            }
        }
        CHECK(std::ranges::contains(styles, "SHORT_DASHED"));
        CHECK(std::ranges::contains(styles, "DOTTED"));
    }

    SECTION("a graph with errors draws its line in its style") {
        auto const g = std::make_shared<GGraph2ED>();
        (*g) & std::tuple<double, double, double, double>(1., 0.1, 2., 0.2);
        (*g) & std::tuple<double, double, double, double>(2., 0.1, 3., 0.2);
        g->setLineStyle(LineStyle::SHORT_DASH_DOT);
        CHECK(rootMacroOf(g).contains("->SetLineStyle(4);"));
        CHECK(
            render(g, PlotBackend::GNUPLOT).contains("with xyerrorlines notitle dashtype \"-.\"")
        );
        CHECK(render(g, PlotBackend::MATPLOTLIB)
                  .contains(R"(fmt="", marker="o", linestyle="-.", label=)"));
        CHECK(render(g, PlotBackend::OCTAVE).contains("], '-.o');"));
    }

    SECTION("a 1-d function draws its line in its style") {
        auto const f =
            std::make_shared<GFunctionPlotter1D>("x*x", std::tuple<double, double>(-1., 1.));
        f->setLineStyle(LineStyle::LONG_DASH_DOT_DOT);
        CHECK(rootMacroOf(f).contains("->SetLineStyle(6);"));
    }

    SECTION("the style travels through a GPlotSpec, its JSON, a clone and a GDataLog") {
        const auto first = pad(true);
        const GPlotSpec spec = first->plotSpec();
        CHECK(spec.line_style == LineStyle::SHORT_DASHED);
        CHECK(spec.toJson().contains("\"line_style\": \"SHORT_DASHED\""));
        CHECK(makePlotter(spec)->lineStyle() == LineStyle::SHORT_DASHED);
        CHECK(first->clone<GGraph2D>()->lineStyle() == LineStyle::SHORT_DASHED);
        CHECK(first->legendEntries().at(1).line_style == LineStyle::DOTTED);

        GDataLog log("log", 1, 1);
        GPlotSpec s(PlotKind::GRAPH_2D);
        s.plot_mode = GraphPlotMode::CURVE;
        s.columns = {"x", "y"};
        s.line_style = LineStyle::DOTTED;
        const auto id = log.declareSeries(s);
        log.append(id, 1., 2.);
        log.append(id, 2., 3.);
        CHECK(log.toDesigner().plot().contains("->SetLineStyle(3);"));
    }

    SECTION("without a style every line is solid") {
        const auto first = pad(false);
        CHECK_FALSE(first->plotSpec().line_style.has_value());
        CHECK_FALSE(first->plotSpec().toJson().contains("line_style"));
        CHECK_FALSE(render(first, PlotBackend::ROOT).contains("SetLineStyle"));
        CHECK_FALSE(render(first, PlotBackend::GNUPLOT).contains("dashtype"));
        CHECK_FALSE(render(first, PlotBackend::MATPLOTLIB).contains("linestyle=\""));
        CHECK(render(first, PlotBackend::OCTAVE).contains("], '-o');"));
    }

    SECTION("the line through the points of a 3-d graph stays solid") {
        auto const curve = std::make_shared<GGraph3D>();
        (*curve) & std::tuple<double, double, double>(0., 0., 1.);
        (*curve) & std::tuple<double, double, double>(1., 1., 2.);
        curve->setDrawLines(true);
        curve->setLineStyle(LineStyle::DOTTED);
        CHECK(curve->drawStyle().line);
        CHECK(curve->drawStyle().line_style == LineStyle::STRAIGHT);
    }
}

/******************************************************************************/
// A 4-d graph reaches the script backends as points whose colour is the fourth value.
TEST_CASE(
    "gnuplot and matplotlib colour the points of a GGraph4D by the fourth value",
    "[plotting]"
) {
    auto const g = std::make_shared<GGraph4D>();
    (*g) & std::tuple<double, double, double, double>(1., 2., 3., 4.);
    (*g) & std::tuple<double, double, double, double>(5., 6., 7., 8.);
    g->setPlotLabel("a cloud");

    SECTION("gnuplot reads four columns and maps the fourth to a palette") {
        const std::string s = render(g, PlotBackend::GNUPLOT);
        CHECK(s.contains("set palette"));
        CHECK(s.contains("using 1:2:3:4 with points palette"));
        CHECK(s.contains("1 2 3 4"));
        CHECK(s.contains("5 6 7 8"));
    }

    SECTION("matplotlib scatters the points in 3-d, coloured by the fourth value") {
        const std::string s = render(g, PlotBackend::MATPLOTLIB);
        CHECK(s.contains(".scatter([1, 5], [2, 6], [3, 7], c=[4, 8]"));
        CHECK(s.contains(".colorbar(_sc"));
    }
}

/******************************************************************************/
// Every backend that places a legend names the corner the plotter asked for in its own words.
TEST_CASE("the script backends name every legend corner in their own words", "[plotting][legend]") {
    struct Corner {
        LegendPosition position;
        const char *gnuplot;
        const char *matplotlib;
        const char *octave;
    };
    const std::array<Corner, 5> corners{
        {{LegendPosition::TOP_LEFT, "set key top left", "loc=\"upper left\"", "'northwest'"},
         {LegendPosition::TOP_RIGHT, "set key top right", "loc=\"upper right\"", "'northeast'"},
         {LegendPosition::BOTTOM_LEFT, "set key bottom left", "loc=\"lower left\"", "'southwest'"},
         {LegendPosition::BOTTOM_RIGHT,
          "set key bottom right",
          "loc=\"lower right\"",
          "'southeast'"},
         {LegendPosition::CENTER_RIGHT, "set key right center", "loc=\"center right\"", "'east'"}}
    };

    for(const auto &corner : corners) {
        CAPTURE(static_cast<int>(corner.position));
        auto const first = std::make_shared<GGraph2D>();
        (*first) & std::tuple<double, double>(1., 2.);
        (*first) & std::tuple<double, double>(2., 3.);
        first->setPlotLabel("first");
        auto const second = std::make_shared<GGraph2D>();
        (*second) & std::tuple<double, double>(1., 3.);
        (*second) & std::tuple<double, double>(2., 4.);
        second->setPlotLabel("second");
        first->registerSecondaryPlotter(second);
        first->setLegendPosition(corner.position);

        CHECK(render(first, PlotBackend::GNUPLOT).contains(corner.gnuplot));
        CHECK(render(first, PlotBackend::MATPLOTLIB).contains(corner.matplotlib));
        CHECK(render(first, PlotBackend::OCTAVE).contains(corner.octave));
    }
}

/******************************************************************************/
// The ROOT emitter refuses what it cannot draw, naming the cause, instead of writing a macro that
// ROOT then rejects.
TEST_CASE(
    "the ROOT emitter refuses a surface of too few points and an empty function range",
    "[plotting]"
) {
    SECTION("a projected surface of two points") {
        auto const g = std::make_shared<GGraph3D>();
        (*g) & std::tuple<double, double, double>(0., 0., 1.);
        (*g) & std::tuple<double, double, double>(1., 1., 2.);
        g->setSurfaceProjection(SurfaceProjection::FLOOR);
        CHECK_THROWS_WITH(
            render(g, PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring("at least three points")
        );
    }

    SECTION("a function whose lower boundary is not below its upper boundary") {
        auto const f =
            std::make_shared<GFunctionPlotter1D>("x", std::tuple<double, double>(1., 1.));
        CHECK_THROWS_WITH(
            render(f, PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring("lower boundary")
        );
    }

    SECTION("a function without a formula") {
        auto const f = std::make_shared<GFunctionPlotter1D>("", std::tuple<double, double>(0., 1.));
        CHECK_THROWS_WITH(
            render(f, PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring("no formula")
        );
    }
}

/******************************************************************************/
// A designer and a plotter refuse an empty or incompatible part when it is handed over, not when
// the plot is written.
TEST_CASE(
    "a designer and a plotter refuse empty or incompatible parts at registration",
    "[plotting]"
) {
    GPlotDesigner gpd("refusals", 1, 1);
    CHECK_THROWS_WITH(
        gpd.registerPlotter(nullptr),
        Catch::Matchers::ContainsSubstring("empty plotter")
    );
    CHECK_THROWS_WITH(gpd.setEmitter(nullptr), Catch::Matchers::ContainsSubstring("empty emitter"));

    auto const graph = std::make_shared<GGraph2D>();
    CHECK_THROWS_WITH(
        graph->registerSecondaryPlotter(nullptr),
        Catch::Matchers::ContainsSubstring("empty secondary")
    );
    CHECK_THROWS_WITH(
        graph->registerSecondaryPlotter(std::make_shared<GHistogram1D>(5, 0., 1.)),
        Catch::Matchers::ContainsSubstring("incompatible secondary")
    );
}

/******************************************************************************/
// A pad grid has room for a fixed number of plots; the script backends leave out the rest.
TEST_CASE("plotters beyond the pad grid are left out of a gnuplot script", "[plotting]") {
    auto const first = std::make_shared<GGraph2D>();
    (*first) & std::tuple<double, double>(11., 12.);
    auto const second = std::make_shared<GGraph2D>();
    (*second) & std::tuple<double, double>(21., 22.);

    GPlotDesigner gpd("one pad only", 1, 1);
    gpd.setPlotBackend(PlotBackend::GNUPLOT);
    gpd.registerPlotter(first);
    gpd.registerPlotter(second);

    const std::string s = gpd.plot();
    CHECK(s.contains("11 12"));
    CHECK_FALSE(s.contains("21 22"));
}

/******************************************************************************/
// A data log refuses a series that does not exist and takes a row in every shape it offers.
TEST_CASE("a data log refuses unknown series and takes rows in every shape", "[plotting]") {
    GDataLog log("a log", 1, 2);
    GPlotSpec spec(PlotKind::GRAPH_3D);
    spec.columns = {"x", "y", "z"};
    const auto id = log.declareSeries(spec);

    CHECK_THROWS_WITH(
        log.overlaySeries(7, spec),
        Catch::Matchers::ContainsSubstring("not a valid primary")
    );
    const auto overlay = log.overlaySeries(id, spec);
    CHECK_THROWS_WITH(
        log.overlaySeries(overlay, spec),
        Catch::Matchers::ContainsSubstring("not a valid primary")
    );
    CHECK_THROWS_WITH(log.append(7, 1., 2.), Catch::Matchers::ContainsSubstring("out of range"));
    CHECK_THROWS_WITH(log.sortByFirstColumn(7), Catch::Matchers::ContainsSubstring("out of range"));

    log.append(id, 1., 2., 3.);
    log.append(id, std::tuple<double, double, double>(4., 5., 6.));
    log.append(id, 7., 8., 9., 10.); // a fourth value is carried, whatever the spec reads
    log.append(id, std::tuple<double, double, double, double>(11., 12., 13., 14.));

    CHECK(log.nSeries() == 2);
    REQUIRE(log.rows(id).size() == 4);
    CHECK(log.rows(id)[1] == std::vector<double>{4., 5., 6.});
    CHECK(log.rows(id)[2] == std::vector<double>{7., 8., 9., 10.});
    CHECK(log.rows(id)[3] == std::vector<double>{11., 12., 13., 14.});
    CHECK(log.spec(id).columns == std::vector<std::string>{"x", "y", "z"});
}

/******************************************************************************/
// The canvas, print command and indentation of a designer read back as they were set, and
// resetting the plotters drops those registered.
TEST_CASE("a designer reports the canvas and the indentation it was given", "[plotting]") {
    GPlotDesigner gpd("canvas", 1, 1);
    gpd.setCanvasLabel("another label");
    CHECK(gpd.canvasLabel() == "another label");
    gpd.setCanvasDimensions(std::tuple<std::uint32_t, std::uint32_t>(640, 480));
    CHECK(gpd.canvasDimensions() == std::tuple<std::uint32_t, std::uint32_t>(640, 480));

    gpd.setAddPrintCommand(false);
    CHECK_FALSE(gpd.addPrintCommand());
    gpd.setAddPrintCommand(true);
    CHECK(gpd.addPrintCommand());

    gpd.setNIndentionSpaces(6);
    CHECK(gpd.nIndentionSpaces() == 6);
    CHECK(gpd.indent() == "      ");

    // Resetting the plotters drops what was registered: nothing of it is drawn afterwards.
    auto const graph = std::make_shared<GGraph2D>();
    (*graph) & std::tuple<double, double>(71., 72.);
    gpd.setPlotBackend(PlotBackend::GNUPLOT);
    gpd.registerPlotter(graph);
    CHECK(gpd.plot().contains("71 72"));
    gpd.resetPlotters();
    CHECK_FALSE(gpd.plot().contains("71 72"));
}

/******************************************************************************/
// A plotter that collects no rows refuses a generic row; marker sizes must be non-negative and
// ordered; a marker comment of a plotter reaches its ROOT macro.
TEST_CASE("plotters refuse settings and rows they cannot take", "[plotting]") {
    GFunctionPlotter1D f("x", std::tuple<double, double>(0., 1.));
    const std::array<double, 1> row{1.};
    CHECK_THROWS_WITH(
        f.appendRow(std::span<const double>(row)),
        Catch::Matchers::ContainsSubstring("generic row append")
    );

    GGraph4D cloud;
    CHECK_THROWS(cloud.setMinMarkerSize(-1.));
    cloud.setMinMarkerSize(2.);
    CHECK_THROWS(cloud.setMaxMarkerSize(1.));
    CHECK_NOTHROW(cloud.setMaxMarkerSize(3.));

    // The marker of a plotter's data structures is a comment in its ROOT macro.
    auto const graph = std::make_shared<GGraph2D>();
    (*graph) & std::tuple<double, double>(1., 2.);
    graph->setDataStructureMarker("a marker of the data");
    CHECK(graph->dsMarker() == "a marker of the data");
    CHECK(render(graph, PlotBackend::ROOT).contains("// a marker of the data"));
}

/******************************************************************************/
// A histogram with a fixed range is binned over that range by every backend, as ROOT bins it; guards
// against the script backends binning from the smallest to the largest sample instead.
TEST_CASE("every backend bins a histogram over its fixed range", "[plotting]") {
    auto const h1 = std::make_shared<GHistogram1D>(8, -4.0, 4.0);
    (*h1) & 0.5;
    (*h1) & 1.5;
    auto const h2 = std::make_shared<GHistogram2D>(5, 3, -2.0, 2.0, 0.0, 6.0);
    (*h2) & std::tuple<double, double>(0.25, 0.5);
    (*h2) & std::tuple<double, double>(0.75, 1.5);
    // Auto-ranged along y: only x carries a range
    auto const h2x = std::make_shared<GHistogram2D>(5, 3, -2.0, 2.0, 1.0, 1.0);
    (*h2x) & std::tuple<double, double>(0.25, 0.5);
    (*h2x) & std::tuple<double, double>(0.75, 1.5);
    auto const h1a = std::make_shared<GHistogram1D>(8); // auto-ranged
    (*h1a) & 0.5;
    (*h1a) & 1.5;

    const std::string mpl1 = render(h1, PlotBackend::MATPLOTLIB);
    CHECK(mpl1.contains("bins=8, range=(-4, 4)"));
    const std::string mpl2 = render(h2, PlotBackend::MATPLOTLIB);
    CHECK(mpl2.contains("bins=[5, 3], range=[(-2, 2), (0, 6)]"));
    CHECK(render(h2x, PlotBackend::MATPLOTLIB).contains("range=[(-2, 2), None]"));
    CHECK_FALSE(render(h1a, PlotBackend::MATPLOTLIB).contains("range="));

    // Octave: the bin edges are the range's; samples outside it are left out, as ROOT leaves them
    const std::string oct1 = render(h1, PlotBackend::OCTAVE);
    CHECK(oct1.contains("linspace(-4, 4, 9)"));
    const std::string oct2 = render(h2, PlotBackend::OCTAVE);
    CHECK(oct2.contains("ex_ = linspace(-2, 2, nbx_ + 1)"));
    CHECK(oct2.contains("ey_ = linspace(0, 6, nby_ + 1)"));
    CHECK(
        render(h2x, PlotBackend::OCTAVE).contains("ey_ = linspace(min(hy_), max(hy_), nby_ + 1)")
    );
    CHECK_FALSE(render(h1a, PlotBackend::OCTAVE).contains("linspace("));

    // The data export carries the range for the external renderer, in the CSV's manifest
    CHECK(
        firstSeriesOf(render(h1, PlotBackend::CSV)).at("range_x").as_array() ==
        boost::json::array{-4., 4.}
    );
    const auto h2x_series = firstSeriesOf(render(h2x, PlotBackend::CSV));
    CHECK(h2x_series.at("range_x").as_array() == boost::json::array{-2., 2.});
    CHECK_FALSE(h2x_series.contains("range_y"));
}

/******************************************************************************/
// A graph with errors stores (x, error_x, y, error_y); its y projection must histogram the y values
// under the y label, not the x errors that the storage's second column holds.
TEST_CASE("the y projection of a graph with errors histograms its y values", "[plotting]") {
    // The samples a projection holds
    auto const samples = [](const auto &projection) {
        return *std::get<const std::vector<double> *>(projection->dataColumns().at(0));
    };
    GGraph2ED g;
    g.setPlotLabel("fit");
    g.setXAxisLabel("t");
    g.setYAxisLabel("v");
    g &std::tuple<double, double, double, double>(1.0, 0.1, 10.0, 0.5);
    g &std::tuple<double, double, double, double>(2.0, 0.2, 20.0, 0.5);
    g &std::tuple<double, double, double, double>(3.0, 0.3, 30.0, 0.5);

    auto const py = g.projectY(4, {0., 40.});
    CHECK(samples(py) == std::vector<double>{10.0, 20.0, 30.0});
    CHECK(py->xAxisLabel() == "v");
    CHECK(py->plotLabel() == "fit / y-projection");
    // Auto-ranged from the y values, not from the x errors
    auto const auto_py = g.projectY(4, {});
    CHECK(samples(auto_py) == std::vector<double>{10.0, 20.0, 30.0});
    CHECK(auto_py->plotSpec().range_x == std::make_tuple(10.0, 30.0));

    auto const px = g.projectX(4, {});
    CHECK(samples(px) == std::vector<double>{1.0, 2.0, 3.0});
    CHECK(px->xAxisLabel() == "t");
}

/******************************************************************************/
// The CSV manifest holds the canvas title and a series' name as JSON strings, so that a reader gets
// back a name holding a quote, a backslash or text that looks like a key=value pair.
TEST_CASE("the CSV export quotes names so that a reader gets them back", "[plotting]") {
    auto const g = std::make_shared<GGraph2D>();
    g->setPlotLabel(R"(fit "A" pad=3 of \5)");
    (*g) & std::tuple<double, double>(1.0, 2.0);
    GPlotDesigner gpd(R"(a "canvas" c_x_div=7)", 1, 1);
    gpd.setPlotBackend(PlotBackend::CSV);
    gpd.registerPlotter(g);
    const std::string s = gpd.plot();

    const auto manifest = csvManifest(s);
    CHECK(manifest.at("canvas").at("label").as_string() == R"(a "canvas" c_x_div=7)");
    CHECK(manifest.at("canvas").at("c_x_div").to_number<int>() == 1);
    CHECK(firstSeriesOf(s).at("name").as_string() == R"(fit "A" pad=3 of \5)");
    CHECK(firstSeriesOf(s).at("pad").to_number<int>() == 0);
}

/******************************************************************************/
// The CSV export carries a histogram's bin counts, so that an external renderer draws the bins the
// histogram declares instead of a default number.
TEST_CASE("the CSV export carries a histogram's bin counts", "[plotting]") {
    auto const h1 = std::make_shared<GHistogram1D>(7, 0.0, 1.0);
    (*h1) & 0.5;
    CHECK(firstSeriesOf(render(h1, PlotBackend::CSV)).at("n_bins_x").to_number<int>() == 7);
    auto const h2 = std::make_shared<GHistogram2D>(5, 3, 0.0, 1.0, 0.0, 1.0);
    (*h2) & std::tuple<double, double>(0.25, 0.5);
    const auto h2_series = firstSeriesOf(render(h2, PlotBackend::CSV));
    CHECK(h2_series.at("n_bins_x").to_number<int>() == 5);
    CHECK(h2_series.at("n_bins_y").to_number<int>() == 3);
    // A graph has no bins
    auto const g = std::make_shared<GGraph2D>();
    (*g) & std::tuple<double, double>(1.0, 2.0);
    CHECK_FALSE(firstSeriesOf(render(g, PlotBackend::CSV)).contains("n_bins_x"));
}

/******************************************************************************/
namespace {

/**
 * A log of two pads: a 2-d curve with an overlay, and a 3-d graph -- what every backend draws.
 */
GDataLog twoPadLog() {
    GDataLog log("two pads", 2, 1);
    GPlotSpec curve(PlotKind::GRAPH_2D);
    curve.name = "curve";
    curve.plot_mode = GraphPlotMode::CURVE;
    const auto c = log.declareSeries(curve);
    for(int i = 0; i < 5; ++i) {
        log.append(c, static_cast<double>(i), static_cast<double>(i * i));
    }
    GPlotSpec over(PlotKind::GRAPH_2D);
    over.name = "overlay";
    const auto o = log.overlaySeries(c, over);
    log.append(o, 1., 2.);
    log.append(o, 3., 4.);
    GPlotSpec space(PlotKind::GRAPH_3D);
    space.name = "space";
    const auto s = log.declareSeries(space);
    log.append(s, 0., 1., 2.);
    log.append(s, 1., 2., 0.);
    return log;
}

/**
 * A log of one 2-d curve with two markers: a red star labelled "min" and an open blue circle
 * without a label.
 */
GDataLog markedLog() {
    GDataLog log("marked", 1, 1);
    GPlotSpec spec(PlotKind::GRAPH_2D);
    spec.name = "curve";
    spec.markers.push_back(
        PlotMarker{
            .x = 1.,
            .y = 0.5,
            .shape = Marker::CLOSED_STAR,
            .colour = Color::RED,
            .size = 2.,
            .label = "min"
        }
    );
    spec.markers.push_back(
        PlotMarker{.x = 2., .y = 3., .shape = Marker::OPEN_CIRCLE, .colour = Color::BLUE}
    );
    const auto id = log.declareSeries(spec);
    log.append(id, 0., 1.);
    log.append(id, 1., 0.5);
    log.append(id, 2., 1.);
    return log;
}

} // namespace

/******************************************************************************/
TEST_CASE("GDataLog plot() writes what its designer writes", "[plotting]") {
    const GDataLog log = twoPadLog();
    for(const PlotBackend backend :
        {PlotBackend::ROOT,
         PlotBackend::GNUPLOT,
         PlotBackend::MATPLOTLIB,
         PlotBackend::OCTAVE,
         PlotBackend::CSV,
         PlotBackend::NPZ}) {
        GPlotDesigner gpd = log.toDesigner();
        gpd.setPlotBackend(backend);
        CHECK(log.plot(backend) == gpd.plot());
    }
}

/******************************************************************************/
TEST_CASE("a data log writes its data as CSV or as a numpy archive", "[plotting]") {
    const GDataLog log = twoPadLog();
    CHECK(log.plot(PlotBackend::CSV).starts_with("# manifest.json: "));
    CHECK(log.plot(PlotBackend::NPZ).starts_with("PK")); // a zip archive
    CHECK(fileExtension(PlotBackend::ROOT) == ".C");
    CHECK(fileExtension(PlotBackend::GNUPLOT) == ".gp");
    CHECK(fileExtension(PlotBackend::MATPLOTLIB) == ".py");
    CHECK(fileExtension(PlotBackend::OCTAVE) == ".m");
    CHECK(fileExtension(PlotBackend::CSV) == ".csv");
    CHECK(fileExtension(PlotBackend::NPZ) == ".npz");
}

/******************************************************************************/
TEST_CASE("a marker and its label reach every backend", "[plotting]") {
    const GDataLog log = markedLog();

    SECTION("ROOT") {
        const std::string macro = log.plot(PlotBackend::ROOT);
        CHECK_THAT(macro, Catch::Matchers::ContainsSubstring("new TMarker(1, 0.5, 29);"));
        CHECK_THAT(macro, Catch::Matchers::ContainsSubstring("marker_0_0->SetMarkerColor(2);"));
        CHECK_THAT(macro, Catch::Matchers::ContainsSubstring("marker_0_0->SetMarkerSize(2);"));
        CHECK_THAT(macro, Catch::Matchers::ContainsSubstring("new TLatex(1, 0.5, \"  min\");"));
        CHECK_THAT(macro, Catch::Matchers::ContainsSubstring("new TMarker(2, 3, 4);"));
        CHECK_THAT(macro, not Catch::Matchers::ContainsSubstring("marker_label_0_1"));
    }

    SECTION("gnuplot") {
        const std::string script = log.plot(PlotBackend::GNUPLOT);
        CHECK_THAT(script, Catch::Matchers::ContainsSubstring("$M0 << EOD\n1 0.5\n2 3\nEOD\n"));
        CHECK_THAT(
            script,
            Catch::Matchers::ContainsSubstring(
                "set label 1 \"min\" at 1,0.5 offset character 1,0 textcolor rgb \"#ff0000\" front"
            )
        );
        CHECK_THAT(
            script,
            Catch::Matchers::ContainsSubstring(
                ", $M0 every ::0::0 with points pointtype 3 pointsize 2 linecolor rgb \"#ff0000\" "
                "notitle"
            )
        );
        CHECK_THAT(
            script,
            Catch::Matchers::ContainsSubstring(
                ", $M0 every ::1::1 with points pointtype 6 pointsize 1 linecolor rgb \"#0000ff\" "
                "notitle"
            )
        );
        CHECK_THAT(script, Catch::Matchers::ContainsSubstring("unset label"));
    }

    SECTION("matplotlib") {
        const std::string script = log.plot(PlotBackend::MATPLOTLIB);
        CHECK_THAT(
            script,
            Catch::Matchers::ContainsSubstring(
                "ax.plot([1], [0.5], marker=\"*\", markersize=12, color=\"#ff0000\", "
                "markerfacecolor=\"#ff0000\", linestyle=\"none\", zorder=5)"
            )
        );
        CHECK_THAT(
            script,
            Catch::Matchers::ContainsSubstring(
                "ax.annotate(\"min\", (1, 0.5), xytext=(10, 0), textcoords=\"offset points\", "
                "va=\"center\", color=\"#ff0000\", zorder=5)"
            )
        );
        CHECK_THAT(
            script,
            Catch::Matchers::ContainsSubstring(
                "marker=\"o\", markersize=6, color=\"#0000ff\", markerfacecolor=\"none\""
            )
        );
    }

    SECTION("Octave") {
        const std::string script = log.plot(PlotBackend::OCTAVE);
        CHECK_THAT(
            script,
            Catch::Matchers::ContainsSubstring(
                "plot(1, 0.5, 'LineStyle', 'none', 'Marker', 'p', 'MarkerSize', 12, 'Color', "
                "[1 0 0], 'MarkerFaceColor', [1 0 0]);"
            )
        );
        CHECK_THAT(
            script,
            Catch::Matchers::ContainsSubstring("text(1, 0.5, '    min', 'Color', [1 0 0]);")
        );
        CHECK_THAT(
            script,
            Catch::Matchers::ContainsSubstring(
                "'Marker', 'o', 'MarkerSize', 6, 'Color', [0 0 1], 'MarkerFaceColor', 'none');"
            )
        );
    }

    SECTION("the data export") {
        const auto manifest = csvManifest(log.plot(PlotBackend::CSV));
        const auto &series = manifest.at("series").as_array().at(0).as_object();
        CHECK(series.at("markers").as_array().size() == 2);
        // The script the export carries draws the markers as the matplotlib backend does
        CHECK(textOf(manifest.at("matplotlib")).contains("ax.plot([1], [0.5], marker=\"*\""));
    }

    SECTION("the JSON of the spec") {
        const auto json = Gem::Common::parseJsonString(log.spec(0).toJson()).as_object();
        const auto &markers = json.at("markers").as_array();
        REQUIRE(markers.size() == 2);
        CHECK(markers[0].as_object().at("shape").as_string() == "CLOSED_STAR");
        CHECK(markers[0].as_object().at("colour").as_string() == "RED");
        CHECK(markers[0].as_object().at("label").as_string() == "min");
        CHECK(not markers[1].as_object().contains("label"));
        CHECK(not markers[1].as_object().contains("z"));
    }
}

/******************************************************************************/
TEST_CASE("a marker a pad cannot draw is refused", "[plotting]") {
    SECTION("a marker with a z value on a 2-d pad") {
        GDataLog log("refused", 1, 1);
        GPlotSpec spec(PlotKind::GRAPH_2D);
        spec.name = "flat";
        spec.markers.push_back(PlotMarker{.x = 1., .y = 1., .z = 2.});
        log.append(log.declareSeries(spec), 0., 0.);
        CHECK_THROWS_WITH(
            log.plot(PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring(
                "marker 0 of series \"flat\" has a z value, but its pad is 2-d"
            )
        );
    }

    SECTION("a marker without a z value on a 3-d pad") {
        GDataLog log("refused", 1, 1);
        GPlotSpec spec(PlotKind::GRAPH_3D);
        spec.name = "space";
        spec.markers.push_back(PlotMarker{.x = 1., .y = 1.});
        log.append(log.declareSeries(spec), 0., 0., 0.);
        for(const PlotBackend backend :
            {PlotBackend::ROOT,
             PlotBackend::GNUPLOT,
             PlotBackend::MATPLOTLIB,
             PlotBackend::OCTAVE}) {
            CHECK_THROWS_WITH(
                log.plot(backend),
                Catch::Matchers::ContainsSubstring(
                    "marker 0 of series \"space\" has no z value, but its pad is 3-d"
                )
            );
        }
    }
}

/******************************************************************************/
TEST_CASE("a marker on a 3-d pad and its label reach every backend", "[plotting]") {
    GDataLog log("space", 1, 1);
    GPlotSpec spec(PlotKind::GRAPH_3D);
    spec.name = "points";
    spec.markers.push_back(
        PlotMarker{
            .x = 1.,
            .y = 2.,
            .z = 3.,
            .shape = Marker::OPEN_CIRCLE,
            .colour = Color::RED,
            .size = 2.,
            .label = "top"
        }
    );
    const auto id = log.declareSeries(spec);
    log.append(id, 0., 0., 0.);
    log.append(id, 1., 2., 3.);

    SECTION("ROOT") {
        const std::string macro = log.plot(PlotBackend::ROOT);
        CHECK_THAT(macro, Catch::Matchers::ContainsSubstring("new TPolyMarker3D(1, 4);"));
        CHECK_THAT(macro, Catch::Matchers::ContainsSubstring("marker_0_0->SetPoint(0, 1, 2, 3);"));
        CHECK_THAT(
            macro,
            Catch::Matchers::ContainsSubstring(
                "gPad->GetView()->WCtoNDC(marker_0_0_at, marker_0_0_on);"
            )
        );
        CHECK_THAT(
            macro,
            Catch::Matchers::ContainsSubstring(
                "new TLatex(marker_0_0_on[0], marker_0_0_on[1], \"  top\");"
            )
        );
        CHECK_THAT(macro, not Catch::Matchers::ContainsSubstring("new TMarker("));
    }

    SECTION("gnuplot") {
        const std::string script = log.plot(PlotBackend::GNUPLOT);
        CHECK_THAT(script, Catch::Matchers::ContainsSubstring("$M0 << EOD\n1 2 3\nEOD\n"));
        CHECK_THAT(script, Catch::Matchers::ContainsSubstring("set label 1 \"top\" at 1,2,3 "));
        CHECK_THAT(script, Catch::Matchers::ContainsSubstring(", $M0 every ::0::0 with points"));
    }

    SECTION("matplotlib") {
        const std::string script = log.plot(PlotBackend::MATPLOTLIB);
        CHECK_THAT(
            script,
            Catch::Matchers::ContainsSubstring("ax.plot([1], [2], [3], marker=\"o\"")
        );
        CHECK_THAT(
            script,
            Catch::Matchers::ContainsSubstring(
                "ax.text(1, 2, 3, \"  top\", color=\"#ff0000\", zorder=5)"
            )
        );
    }

    SECTION("Octave") {
        const std::string script = log.plot(PlotBackend::OCTAVE);
        CHECK_THAT(
            script,
            Catch::Matchers::ContainsSubstring("plot3(1, 2, 3, 'LineStyle', 'none', 'Marker', 'o'")
        );
        CHECK_THAT(script, Catch::Matchers::ContainsSubstring("text(1, 2, 3, '    top'"));
    }
}

/******************************************************************************/
TEST_CASE("a projection counts one column of a series in a pad of its own", "[plotting]") {
    GDataLog log("projections", 2, 2);
    GPlotSpec fit(PlotKind::GRAPH_2D_ERR);
    fit.name = "fit";
    fit.x_label = "t";
    fit.y_label = "v";
    const auto id = log.declareSeries(fit);
    log.append(id, std::vector<double>{1., 0.1, 10., 0.5});
    log.append(id, std::vector<double>{2., 0.2, 20., 0.5});
    log.append(id, std::vector<double>{3., 0.3, 30., 0.5});

    // On a graph with errors (x ex y ey) the y values are column 2, not the x errors
    const auto py = log.declareProjection(id, 2, 4);
    CHECK(log.rows(py) == std::vector<std::vector<double>>{{10.}, {20.}, {30.}});
    CHECK(log.spec(py).kind == PlotKind::HIST_1D);
    CHECK(log.spec(py).name == "fit / y-projection");
    CHECK(log.spec(py).x_label == "v");
    CHECK(log.spec(py).y_label == "Number of entries");
    CHECK(log.spec(py).n_bins_x == 4);
    CHECK_FALSE(log.spec(py).range_x.has_value()); // the range comes from the data
    CHECK_FALSE(log.primaryOf(py).has_value());    // a pad of its own

    const auto px = log.declareProjection(id, 0, 4);
    CHECK(log.rows(px) == std::vector<std::vector<double>>{{1.}, {2.}, {3.}});
    CHECK(log.spec(px).x_label == "t");
    // A column without an axis of its own is labelled with its name
    CHECK(log.spec(log.declareProjection(id, 1, 4)).x_label == "ex");

    // It takes the rows the source holds when it is called
    log.append(id, std::vector<double>{4., 0.4, 40., 0.5});
    CHECK(log.rows(py).size() == 3);

    // Drawn as a histogram of its own
    CHECK_THAT(
        log.plot(PlotBackend::MATPLOTLIB),
        Catch::Matchers::ContainsSubstring("fit / y-projection")
    );

    CHECK_THROWS_WITH(
        log.declareProjection(id, 4, 4),
        Catch::Matchers::ContainsSubstring(
            "series \"fit\" (kind GRAPH_2D_ERR) has no column 4 to project"
        )
    );
    GPlotSpec function(PlotKind::FUNCTION_1D);
    function.name = "f";
    function.function = "x";
    function.range_x = std::make_tuple(0., 1.);
    CHECK_THROWS_WITH(
        log.declareProjection(log.declareSeries(function), 0, 4),
        Catch::Matchers::ContainsSubstring("has no column 0 to project")
    );
    CHECK_THROWS_WITH(
        log.declareProjection(99, 0, 4),
        Catch::Matchers::ContainsSubstring("series id 99 is out of range")
    );
}

/******************************************************************************/
// A spec says only what it changes; the defaults of its kind fill the rest, and settings its kind
// cannot have are refused, naming the kind.
TEST_CASE("a spec is completed with the defaults of its kind", "[plotting]") {
    const auto one = [](const GPlotSpec &spec, std::vector<double> row) {
        GDataLog log("defaults", 1, 1);
        log.append(log.declareSeries(spec), row);
        return log;
    };

    SECTION("a histogram has ten bins unless its spec says otherwise") {
        GPlotSpec h(PlotKind::HIST_1D);
        h.name = "h";
        CHECK_THAT(
            one(h, {0.5}).plot(PlotBackend::MATPLOTLIB),
            Catch::Matchers::ContainsSubstring("bins=10")
        );
    }

    SECTION("a 2-d histogram is drawn as boxes unless its spec says otherwise") {
        GPlotSpec h(PlotKind::HIST_2D);
        h.name = "h2";
        CHECK_THAT(
            one(h, {0.5, 0.5}).plot(PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring("->Draw(\"BOX\")")
        );
    }

    SECTION("the settings of another kind are refused") {
        GPlotSpec curve(PlotKind::GRAPH_2D);
        curve.projection = SurfaceProjection::FLOOR;
        CHECK_THROWS_WITH(
            one(curve, {0., 0.}).plot(PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring(
                "a surface projection was requested for a plot of "
                "kind \"GRAPH_2D\""
            )
        );
        GPlotSpec flat(PlotKind::GRAPH_2D);
        flat.floor_shadow = true;
        CHECK_THROWS_WITH(
            one(flat, {0., 0.}).plot(PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring(
                "only a 3-d graph (GRAPH_3D) has a surface or a floor"
            )
        );
    }

    SECTION("an integer histogram needs its range, a function its formula and range") {
        const GPlotSpec counts(PlotKind::HIST_1I);
        CHECK_THROWS_WITH(
            one(counts, {1.}).plot(PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring(
                "an integer histogram (kind \"HIST_1I\") needs a "
                "fixed value range"
            )
        );
        GPlotSpec function(PlotKind::FUNCTION_1D);
        function.function = "x";
        GDataLog log("defaults", 1, 1);
        log.declareSeries(function);
        CHECK_THROWS_WITH(
            log.plot(PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring(
                "a function (kind \"FUNCTION_1D\") needs its "
                "formula and the range it is drawn over"
            )
        );
    }

    SECTION("an overlay of another kind is refused, naming both kinds") {
        GDataLog log("mixed", 1, 1);
        GPlotSpec curve(PlotKind::GRAPH_2D);
        curve.name = "curve";
        GPlotSpec histogram(PlotKind::HIST_1D);
        histogram.name = "counts";
        const auto id = log.declareSeries(curve);
        log.append(id, 0., 0.);
        log.append(log.overlaySeries(id, histogram), std::vector<double>{1.});
        CHECK_THROWS_WITH(
            log.plot(PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring(
                "a pad of kinds GRAPH_2D and HIST_1D is not drawn yet (overlay \"counts\")"
            )
        );
    }
}

/******************************************************************************/
TEST_CASE("a data export the matplotlib backend cannot draw carries no script", "[plotting]") {
    GPlotSpec curve(PlotKind::GRAPH_2D);
    curve.name = "curve";
    GPlotSpec function(PlotKind::FUNCTION_1D);
    function.name = "a function";
    function.function = "x*x";
    function.range_x = std::make_tuple(0., 1.);
    GDataLog log("with a function", 2, 1);
    log.append(log.declareSeries(curve), 0., 1.);
    log.declareSeries(function);

    const auto manifest = csvManifest(log.plot(PlotBackend::CSV));
    CHECK(manifest.at("series").as_array().size() == 1); // a function has no data to export
    CHECK_FALSE(manifest.contains("matplotlib"));
    CHECK(textOf(manifest.at("matplotlib_refused")).contains("does not support"));
}
