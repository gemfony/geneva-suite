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
 * Tests of dietrich's plot description (GPlotSpec, GDataLog) and of every backend: the ROOT,
 * gnuplot, matplotlib and Octave scripts and the data export. They assert on the emitted text
 * directly, on purpose -- a code generator is correct when it writes the text its tool accepts --
 * and need none of the tools. A red case names a plot feature whose text changed or got lost.
 * Whether the real tools accept the text is checked by the validity tests of the GDataLogFigures
 * program (GDataLogRootValidity and its siblings, registered only when the tool is found).
 ********************************************************************************/

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iterator>
#include <limits>
#include <locale>
#include <optional>
#include <regex>
#include <span>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "dietrich/plotting/GDataLog.hpp"

#include "common/GExceptions.hpp"
#include "common/GJsonIO.hpp" // parseJsonString(): the JSON a spec and a manifest write must parse
#include "common/testing/GTestSupport.hpp" // processScratchPath()

using namespace Gem::Common;
using namespace Gem::Dietrich; // the plotting types under test live here

namespace {

/**
 * One series of a pad: what it draws and its rows.
 */
struct Series {
    GPlotSpec spec;                        ///< what the series draws
    std::vector<std::vector<double>> rows; ///< its data, a row per point
};

/**
 * A spec of the given kind and label.
 * @param kind The kind of plot
 * @param name The plot label
 * @return The spec
 */
GPlotSpec specOf(PlotKind kind, const std::string &name = {}) {
    GPlotSpec spec(kind);
    spec.name = name;
    return spec;
}

/**
 * A histogram spec with its bins and, if given, its fixed ranges.
 * @param kind HIST_1D, HIST_1I or HIST_2D
 * @param n_bins_x The number of bins along x
 * @param range_x The fixed range along x (none: from the data)
 * @return The spec
 */
GPlotSpec histogramOf(
    PlotKind kind,
    std::size_t n_bins_x,
    std::optional<std::tuple<double, double>> range_x = std::nullopt
) {
    GPlotSpec spec(kind);
    spec.n_bins_x = n_bins_x;
    spec.range_x = std::move(range_x);
    return spec;
}

/**
 * @param s A series
 * @param name A plot label
 * @return The series, labelled
 */
Series labelled(Series s, const std::string &name) {
    s.spec.name = name;
    return s;
}

/**
 * A log of the given pads: in each pad the first series is the primary and the others are laid
 * over it.
 * @param label The canvas label
 * @param c_x_div The number of pad columns
 * @param c_y_div The number of pad rows
 * @param pads The series of each pad
 * @return The log
 */
GDataLog logOf(
    const std::string &label,
    std::size_t c_x_div,
    std::size_t c_y_div,
    const std::vector<std::vector<Series>> &pads
) {
    GDataLog log(label, c_x_div, c_y_div);
    for(const auto &pad : pads) {
        std::optional<GDataLog::SeriesId> primary;
        for(const auto &s : pad) {
            const GDataLog::SeriesId id = primary.has_value() ? log.overlaySeries(*primary, s.spec)
                                                              : log.declareSeries(s.spec);
            primary = primary.value_or(id);
            for(const auto &row : s.rows) {
                log.append(id, row);
            }
        }
    }
    return log;
}

/**
 * A log of one pad.
 * @param pad The primary, then its overlays
 * @param label The canvas label
 * @return The log
 */
GDataLog padLog(const std::vector<Series> &pad, const std::string &label = "one pad") {
    return logOf(label, 1, 1, {pad});
}

/**
 * The document of one pad through the given backend.
 * @param pad The primary, then its overlays
 * @param backend The backend
 * @return The document
 */
std::string render(const std::vector<Series> &pad, PlotBackend backend) {
    return padLog(pad).plot(backend);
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

/**
 * The number of entries of the legend of a pad, as the data export lists them: the series that
 * carry a legend sample.
 * @param pad The primary, then its overlays
 * @return The number of legend entries
 */
std::size_t legendEntryCount(const std::vector<Series> &pad) {
    const auto manifest = csvManifest(render(pad, PlotBackend::CSV));
    return static_cast<std::size_t>(
        std::ranges::count_if(manifest.at("series").as_array(), [](const boost::json::value &s) {
            return s.as_object().contains("legend_sample");
        })
    );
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

/******************************************************************************/
// User strings must be escaped before they go into a ROOT C-string literal.
TEST_CASE("ROOT escapes user strings in its literals", "[plotting]") {
    GPlotSpec spec = specOf(PlotKind::GRAPH_2D, "line1\nline2"); // an embedded newline
    spec.x_label = "a\"b";                                       // an embedded double quote

    const std::string s = render({Series{spec, {{1.0, 2.0}}}}, PlotBackend::ROOT);

    // The quote is backslash-escaped (a\"b), never a bare a"b that closes the literal early.
    CHECK(s.contains("a\\\"b"));
    // The newline is emitted as the two characters backslash-n, not a raw line break.
    CHECK(s.contains("line1\\nline2"));
    CHECK(!s.contains("line1\nline2"));
}

/******************************************************************************/
// Coordinates are emitted at full (round-trippable) precision, not the
// default 6 significant digits, and locale-independently.
TEST_CASE("ROOT writes coordinates in full precision", "[plotting]") {
    const std::string s =
        render({Series{specOf(PlotKind::GRAPH_2D), {{1.0 / 3.0, 2.0 / 3.0}}}}, PlotBackend::ROOT);

    // 6-significant-digit default would render 0.333333; full precision keeps many more digits.
    CHECK(s.contains("3333333333"));
    // Locale-independent: the decimal separator is a dot, never a comma.
    CHECK(!s.contains("0,33333"));
}

/******************************************************************************/
// The poly-line of a 3-d curve must receive every data point, including the first (no point 0
// dropped, no origin vertex left in its place).
TEST_CASE("a 3-d curve's poly-line emits every point including the first", "[plotting]") {
    GPlotSpec spec = specOf(PlotKind::GRAPH_3D);
    spec.plot_mode = GraphPlotMode::CURVE;
    const std::string s =
        render({Series{spec, {{1., 1., 1.}, {2., 2., 2.}, {3., 3., 3.}}}}, PlotBackend::ROOT);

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
TEST_CASE("a 3-d graph sets its axis titles after the draw command", "[plotting]") {
    GPlotSpec spec = specOf(PlotKind::GRAPH_3D);
    spec.x_label = "x_axis";
    spec.y_label = "y_axis";
    spec.z_label = "z_axis";
    spec.drawing_args = "SURF2Z";

    const std::string s =
        render({Series{spec, {{1., 1., 1.}, {2., 1., 1.}, {1., 2., 1.}}}}, PlotBackend::ROOT);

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
// Functions emit a QUOTED draw option, and the 2-d function honours its drawing arguments (an
// unquoted option, or for 2-d an empty one, is wrong).
TEST_CASE("functions emit a quoted and honoured draw option", "[plotting]") {
    const std::tuple<double, double> rx(-1., 1.);
    const std::tuple<double, double> ry(-1., 1.);

    GPlotSpec f2 = specOf(PlotKind::FUNCTION_2D);
    f2.function = "x*y";
    f2.range_x = rx;
    f2.range_y = ry;
    f2.drawing_args = "surf1";
    CHECK(render({Series{f2, {}}}, PlotBackend::ROOT).contains("->Draw(\"surf1\")"));

    GPlotSpec f1 = specOf(PlotKind::FUNCTION_1D);
    f1.function = "sin(x)";
    f1.range_x = rx;
    f1.drawing_args = "L";
    CHECK(render({Series{f1, {}}}, PlotBackend::ROOT).contains("->Draw(\"L\")"));
}

/******************************************************************************/
// A histogram without data has no range of its own: its pad is an empty frame, as that of any other
// series without a point.
TEST_CASE("a histogram without data is an empty frame that says so", "[plotting]") {
    const Series empty{histogramOf(PlotKind::HIST_1D, 10), {}};
    CHECK(render({empty}, PlotBackend::ROOT).contains("no point to draw"));
}

/******************************************************************************/
// The gnuplot backend emits a valid gnuplot script for graphs.
TEST_CASE("gnuplot backend emits a multiplot script for a 2-d graph", "[plotting]") {
    GPlotSpec spec = specOf(PlotKind::GRAPH_2D, "a\"b"); // an embedded double quote (escaped)
    spec.x_label = "the x axis";

    const std::string s = logOf("gnuplot graphs", 1, 1, {{Series{spec, {{1.0, 2.0}, {3.0, 4.0}}}}})
                              .plot(PlotBackend::GNUPLOT);

    // The multiplot grid is present; the data is a named datablock (NOT an inline '-' inside
    // multiplot, which gnuplot cannot read) referenced by a 2-d plot command.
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
// The gnuplot backend uses splot for a 3-d graph.
TEST_CASE("gnuplot backend uses splot for a 3-d graph", "[plotting]") {
    const std::string s =
        render({Series{specOf(PlotKind::GRAPH_3D), {{1.0, 2.0, 3.0}}}}, PlotBackend::GNUPLOT);
    CHECK(s.contains("$D0 << EOD"));
    CHECK(s.contains("splot $D0 "));
    CHECK(s.contains("1 2 3"));
}

/******************************************************************************/
// The gnuplot backend rejects what is not a graph (histograms, functions).
TEST_CASE("gnuplot backend throws for histograms and functions", "[plotting]") {
    CHECK_THROWS(render(
        {Series{histogramOf(PlotKind::HIST_1D, 10, std::make_tuple(0.0, 1.0)), {{0.5}}}},
        PlotBackend::GNUPLOT
    ));
    GPlotSpec f = specOf(PlotKind::FUNCTION_1D);
    f.function = "sin(x)";
    f.range_x = std::make_tuple(-1., 1.);
    CHECK_THROWS(render({Series{f, {}}}, PlotBackend::GNUPLOT));
}

/******************************************************************************/
// The matplotlib backend emits a headless, Agg-selected Python script for a 2-d graph, with
// escaped labels and an axes plot call.
TEST_CASE("matplotlib backend emits a headless plot script for a 2-d graph", "[plotting]") {
    GPlotSpec spec = specOf(PlotKind::GRAPH_2D, "a\"b"); // an embedded double quote (escaped)
    spec.x_label = "the x axis";

    const std::string s =
        logOf("matplotlib graphs", 1, 1, {{Series{spec, {{1.0, 2.0}, {3.0, 4.0}}}}})
            .plot(PlotBackend::MATPLOTLIB);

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
// The matplotlib backend uses a 3-d projection for a 3-d graph.
TEST_CASE("matplotlib backend uses a 3d projection for a 3-d graph", "[plotting]") {
    const std::string s =
        render({Series{specOf(PlotKind::GRAPH_3D), {{1.0, 2.0, 3.0}}}}, PlotBackend::MATPLOTLIB);
    CHECK(s.contains("projection=\"3d\""));
    CHECK(s.contains("set_zlabel("));
}

/******************************************************************************/
// The matplotlib backend emits ax.hist / ax.hist2d for the histograms.
TEST_CASE("matplotlib backend emits hist calls for histograms", "[plotting]") {
    {
        const std::string s = render(
            {Series{
                histogramOf(PlotKind::HIST_1D, 7, std::make_tuple(0.0, 1.0)),
                {{0.25}, {0.75}}
            }},
            PlotBackend::MATPLOTLIB
        );
        // A 1-d histogram is a flat (non-3d) Axes with an ax.hist(...) call honouring the bin
        // count.
        CHECK(s.contains(".hist("));
        CHECK(s.contains("bins=7"));
        CHECK(!s.contains("projection=\"3d\""));
    }
    {
        GPlotSpec h = histogramOf(PlotKind::HIST_2D, 5, std::make_tuple(0.0, 1.0));
        h.n_bins_y = 3;
        h.range_y = std::make_tuple(0.0, 1.0);
        const std::string s = render({Series{h, {{0.25, 0.5}}}}, PlotBackend::MATPLOTLIB);
        // A 2-d histogram uses ax.hist2d(...) with the per-axis bin counts and a colourbar.
        CHECK(s.contains(".hist2d("));
        CHECK(s.contains("bins=[5, 3]"));
        CHECK(s.contains("colorbar("));
    }
}

/******************************************************************************/
// Functions are a ROOT-only capability: the matplotlib backend refuses them.
TEST_CASE("matplotlib backend throws for functions", "[plotting]") {
    GPlotSpec f = specOf(PlotKind::FUNCTION_1D);
    f.function = "sin(x)";
    f.range_x = std::make_tuple(-1., 1.);
    CHECK_THROWS(render({Series{f, {}}}, PlotBackend::MATPLOTLIB));
}

/******************************************************************************/
// The Octave backend emits a base-function .m script for a 2-d graph, with a figure, a subplot, a
// plot() call, a doubled-apostrophe label and no trailing print (terminal-agnostic).
TEST_CASE("octave backend emits a .m script for a 2-d graph", "[plotting]") {
    GPlotSpec spec = specOf(PlotKind::GRAPH_2D, "a'b"); // an embedded apostrophe (doubled)
    spec.x_label = "the x axis";

    const std::string s = logOf("octave graphs", 1, 1, {{Series{spec, {{1.0, 2.0}, {3.0, 4.0}}}}})
                              .plot(PlotBackend::OCTAVE);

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
    // The backend's files take the .m extension.
    CHECK(fileExtension(PlotBackend::OCTAVE) == ".m");
}

/******************************************************************************/
// The Octave backend uses plot3 + zlabel for a 3-d graph.
TEST_CASE("octave backend uses plot3 for a 3-d graph", "[plotting]") {
    const std::string s =
        render({Series{specOf(PlotKind::GRAPH_3D), {{1.0, 2.0, 3.0}}}}, PlotBackend::OCTAVE);
    CHECK(s.contains("plot3("));
    CHECK(s.contains("zlabel("));
}

/******************************************************************************/
// The Octave backend emits hist() for a 1-d histogram and a base accumarray-based 2-d
// histogram (no hist3 toolbox dependency) for a 2-d histogram.
TEST_CASE("octave backend writes the w values of a 4-d graph as a column", "[plotting]") {
    // Guards against a 4-d graph of three points that Octave refuses: it reads three values in a row
    // as one RGB colour
    auto const script = render(
        {{.spec = specOf(PlotKind::GRAPH_4D, "s"),
          .rows = {{0., 0., 0., 7.}, {1., 1., 1., 8.}, {2., 2., 2., 9.}}}},
        PlotBackend::OCTAVE
    );
    CHECK(script.contains("36, [7, 8, 9]', 'filled')"));
}

TEST_CASE("octave backend emits histogram calls for histograms", "[plotting]") {
    {
        const std::string s = render(
            {Series{
                histogramOf(PlotKind::HIST_1D, 7, std::make_tuple(0.0, 1.0)),
                {{0.25}, {0.75}}
            }},
            PlotBackend::OCTAVE
        );
        // A 1-d histogram uses hist() honouring the bin count: 7 bins over its range of 0 to 1.
        CHECK(s.contains("hist("));
        CHECK(s.contains("linspace(0, 1, 8)"));
    }
    {
        GPlotSpec h = histogramOf(PlotKind::HIST_2D, 5, std::make_tuple(0.0, 1.0));
        h.n_bins_y = 3;
        h.range_y = std::make_tuple(0.0, 1.0);
        const std::string s = render({Series{h, {{0.25, 0.5}}}}, PlotBackend::OCTAVE);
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
    GPlotSpec h2 = histogramOf(PlotKind::HIST_2D, 5, std::make_tuple(0.0, 1.0));
    h2.n_bins_y = 3;
    h2.range_y = std::make_tuple(0.0, 1.0);
    const std::string s =
        logOf(
            "octave every kind",
            4,
            2,
            {{Series{specOf(PlotKind::GRAPH_2D), {{1.0, 2.0}}}},
             {Series{specOf(PlotKind::GRAPH_2D_ERR), {{1.0, 0.1, 2.0, 0.2}}}},
             {Series{specOf(PlotKind::GRAPH_3D), {{1.0, 2.0, 3.0}}}},
             {Series{specOf(PlotKind::GRAPH_4D), {{1., 2., 3., 4.}}}},
             {Series{histogramOf(PlotKind::HIST_1D, 5, std::make_tuple(0.0, 1.0)), {{0.5}}}},
             {Series{histogramOf(PlotKind::HIST_1I, 5, std::make_tuple(0.0, 10.0)), {{2.}}}},
             {Series{h2, {{0.25, 0.5}}}}}
        ).plot(PlotBackend::OCTAVE);

    std::istringstream lines(s);
    std::string line;
    while(std::getline(lines, line)) {
        INFO(line);
        CHECK_FALSE(std::regex_search(line, std::regex("(^|[^A-Za-z0-9_])_[A-Za-z]")));
    }
}

/******************************************************************************/
// Functions are a ROOT-only capability: the Octave backend refuses them.
TEST_CASE("octave backend throws for functions", "[plotting]") {
    GPlotSpec f = specOf(PlotKind::FUNCTION_1D);
    f.function = "sin(x)";
    f.range_x = std::make_tuple(-1., 1.);
    CHECK_THROWS(render({Series{f, {}}}, PlotBackend::OCTAVE));
}

/******************************************************************************/
// The CSV backend exports the raw series data: the manifest as the first line, then
// a column-name row and the data rows for a 2-d graph (NOT a rendered plot).
TEST_CASE("data backend (CSV) emits the raw series data for a 2-d graph", "[plotting]") {
    const std::string s =
        logOf(
            "data csv",
            1,
            1,
            {{Series{specOf(PlotKind::GRAPH_2D, "my series"), {{1.0, 2.0}, {3.0, 4.0}}}}}
        ).plot(PlotBackend::CSV);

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
    const std::string s =
        logOf(
            std::string(
                "canvas\x02"
                "label"
            ),
            1,
            1,
            {{Series{histogramOf(PlotKind::HIST_1D, 7, std::make_tuple(1e-7, 2e-7)), {{1.5e-7}}}}}
        ).plot(PlotBackend::NPZ);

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
    const std::string s =
        logOf("data npz", 1, 1, {{Series{specOf(PlotKind::GRAPH_2D), {{1.0, 2.0}, {3.0, 4.0}}}}})
            .plot(PlotBackend::NPZ);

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
    const std::string s =
        logOf("data npz", 1, 1, {{Series{specOf(PlotKind::GRAPH_2D), {{1.0, -2.5}}}}})
            .plot(PlotBackend::NPZ);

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

    // The archive's checksum of the member, at byte 14 of its local header at the start of the
    // archive, little-endian: the CRC-32 that zlib gives for the member's bytes
    CHECK(s.substr(14, 4) == std::string("\x85\x5D\x0A\x09", 4));
}

/******************************************************************************/
// A function and a 4-d graph carry in their spec what ROOT draws them from -- the formula; the
// markers' sizes, order and number, where they differ from the defaults.
TEST_CASE("functions and 4-d graphs report their drawing in the GPlotSpec", "[plotting]") {
    SECTION("a 1-d function") {
        GPlotSpec f = specOf(PlotKind::FUNCTION_1D);
        f.function = "sin(x)";
        f.range_x = std::make_tuple(-2., 3.);
        f.n_bins_x = 42;
        CHECK(f.toJson().contains("\"function\": \"sin(x)\""));
    }
    SECTION("a 4-d graph: its markers where they differ from the defaults") {
        const std::vector<std::vector<double>> rows{{0., 0., 0., 1.}};
        const auto plain =
            firstSeriesOf(render({Series{specOf(PlotKind::GRAPH_4D), rows}}, PlotBackend::CSV));
        CHECK_FALSE(plain.contains("marker_size"));
        CHECK_FALSE(plain.contains("small_w_large_marker"));
        CHECK_FALSE(plain.contains("n_best"));

        GPlotSpec g = specOf(PlotKind::GRAPH_4D);
        g.marker_size = std::make_tuple(0.25, 2.5);
        g.small_w_large_marker = false;
        g.n_best = 3;
        const auto set = firstSeriesOf(render({Series{g, rows}}, PlotBackend::CSV));
        CHECK(set.at("marker_size").as_array() == boost::json::array{0.25, 2.5});
        CHECK(set.at("small_w_large_marker").as_bool() == false);
        CHECK(set.at("n_best").to_number<int>() == 3);
    }
}

/******************************************************************************/
// Every plot kind is drawn by the ROOT backend from what its plot spec and its data say: the
// objects of its kind, with the spec's labels, bins, ranges, formula and markers.
TEST_CASE("ROOT draws every plot kind from its GPlotSpec", "[plotting]") {
    const std::vector<std::vector<double>> xy{{0., 1.}, {1., 3.}, {2., 2.}};
    const auto macro = [](const GPlotSpec &spec, const std::vector<std::vector<double>> &rows) {
        return render({Series{spec, rows}}, PlotBackend::ROOT);
    };
    SECTION("2-d graph") {
        GPlotSpec spec(PlotKind::GRAPH_2D);
        spec.name = "a graph";
        spec.x_label = "the x";
        spec.plot_mode = GraphPlotMode::CURVE;
        spec.arrows = true;
        const std::string m = macro(spec, xy);
        CHECK(m.contains("TGraph *graph_0 = new TGraph(3, x_array__0, y_array__0);"));
        CHECK(m.contains("y_array__0[1] = 3;"));
        CHECK(m.contains("graph_0->GetXaxis()->SetTitle(\"the x\");"));
        CHECK(m.contains("graph_0->SetTitle(\"a graph\");"));
        CHECK(occurrences(m, "new TArrow(") == 2); // between neighbouring points
    }
    SECTION("2-d graph with errors") {
        GPlotSpec spec(PlotKind::GRAPH_2D_ERR);
        spec.plot_mode = GraphPlotMode::SCATTER;
        const std::string m = macro(spec, {{0., 0.1, 1., 0.2}, {1., 0.1, 2., 0.3}});
        CHECK(m.contains("new TGraphErrors(2, x_array__0, y_array__0, ex_array__0 ,ey_array__0);"));
        CHECK(m.contains("ey_array__0[1] = 0.29999999999999999;"));
        CHECK(m.contains("graph__0->Draw(\"AP\");"));
    }
    SECTION("3-d graph") {
        GPlotSpec spec(PlotKind::GRAPH_3D);
        spec.plot_mode = GraphPlotMode::CURVE;
        spec.floor_shadow = true;
        const std::string m = macro(spec, {{0., 0., 1.}, {1., 0., 2.}, {0., 1., 3.}});
        CHECK(m.contains("TGraph2D *graph__0 = new TGraph2D(3,"));
        CHECK(m.contains("TPolyLine3D *lines_graph__0"));
        CHECK(m.contains("shadow_graph__0"));
    }
    SECTION("4-d graph: its markers from the spec") {
        GPlotSpec spec(PlotKind::GRAPH_4D);
        spec.n_best = 2;
        spec.marker_size = std::make_tuple(0.5, 1.5);
        const std::string m =
            macro(spec, {{0., 0., 0., 3.}, {1., 0., 1., 1.}, {0., 1., 2., 2.}, {1., 1., 3., 4.}});
        CHECK(m.contains("TH3F *fr__0"));
        CHECK(occurrences(m, "new TPolyMarker3D(1);") == 2); // the two best only
        CHECK(m.contains("pm3d__0_0->SetMarkerSize(3);"));   // the best: twice the largest
        CHECK(m.contains("pm3d__0_0->SetPoint(0, 1, 0, 1); // w = 1"));
    }
    SECTION("1-d histograms, fixed and automatic range") {
        GPlotSpec spec(PlotKind::HIST_1D);
        spec.n_bins_x = 4;
        spec.range_x = std::make_tuple(-1., 1.);
        CHECK(macro(spec, {{0.5}})
                  .contains("TH1D *histD_0 = new TH1D(\"histD_0\", \"histD_0\",4, -1, 1);"));
        spec.range_x.reset();
        const std::string m = macro(spec, {{1.}, {3.}});
        CHECK(m.contains("new TH1D(\"histD_0\", \"histD_0\",4, 1, 3.5);")); // a bin above
        CHECK(m.contains("histD_0->Fill(3.0000000000000000);"));
    }
    SECTION("1-d integer histogram") {
        GPlotSpec spec(PlotKind::HIST_1I);
        spec.n_bins_x = 5;
        spec.range_x = std::make_tuple(0., 5.);
        const std::string m = macro(spec, {{1.}, {4.}});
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
        const std::string m = macro(spec, xy);
        CHECK(m.contains("new TH2D(\"hist2D_0\", \"hist2D_0\",3, 0, 3,6, 0, 6);"));
        CHECK(m.contains("hist2D_0->Draw(\"LEGO\");"));
    }
    SECTION("functions") {
        GPlotSpec spec(PlotKind::FUNCTION_1D);
        spec.function = "x*x";
        spec.range_x = std::make_tuple(0., 2.);
        spec.n_bins_x = 17;
        const std::string m = macro(spec, {});
        CHECK(m.contains("TF1 *func1D_0 = new TF1(\"func1D_0\", \"x*x\",0, 2);"));
        CHECK(m.contains("func1D_0->SetNpx(17);"));
        GPlotSpec spec2(PlotKind::FUNCTION_2D);
        spec2.function = "x+y";
        spec2.range_x = std::make_tuple(0., 1.);
        spec2.range_y = std::make_tuple(-1., 1.);
        spec2.n_bins_y = 9;
        const std::string m2 = macro(spec2, {});
        CHECK(m2.contains("TF2 *func2D_0 = new TF2(\"func2D_0\", \"x+y\",0, 1, -1, 1);"));
        CHECK(m2.contains("func2D_0->SetNpy(9);"));
        spec2.range_y = std::make_tuple(1., -1.);
        CHECK_THROWS(macro(spec2, {})); // an empty range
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
    const GDataLog log = logOf("one spec", 1, 1, {{Series{spec, rows}, Series{spec2, rows2}}});
    const std::string root = log.plot(PlotBackend::ROOT);
    const std::string gp = log.plot(PlotBackend::GNUPLOT);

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
// A log sorts a series by its first column before it is drawn when asked, and stops when told; its
// canvas settings -- the pixel size and the print command of a ROOT macro -- reach the macro.
TEST_CASE(
    "a data log sorts a series by its first column and prints itself when asked",
    "[plotting]"
) {
    GDataLog log("Progress information", 1, 1);
    log.setCanvasDimensions(640, 480);
    log.setAddPrintCommand(true);
    const auto id = log.declareSeries(specOf(PlotKind::GRAPH_2D, "progress"));
    log.append(id, 2., 1.);
    log.append(id, 0., 5.);
    log.append(id, 1., 3.); // deliberately out of x order
    CHECK_FALSE(log.sortsByFirstColumn(id));
    log.setSortByFirstColumn(id, true);
    CHECK(log.sortsByFirstColumn(id));

    const std::string m = log.plot(PlotBackend::ROOT, "progress.C");
    CHECK(m.contains("x_array__0[0] = 0;"));
    CHECK(m.contains("y_array__0[0] = 5;"));
    CHECK(m.contains("x_array__0[2] = 2;"));
    CHECK(m.contains("y_array__0[2] = 1;"));
    CHECK(m.contains(R"(TCanvas *cc = new TCanvas("cc", "cc",0,0,640,480);)"));
    CHECK(m.contains("cc->Print(\"progress.C.png\");"));
    // Without a file name there is no picture to name
    CHECK_FALSE(log.plot(PlotBackend::ROOT).contains("cc->Print("));

    // Switched off again, the rows are drawn in the order they were appended
    log.setSortByFirstColumn(id, false);
    CHECK_FALSE(log.sortsByFirstColumn(id));
    const std::string unsorted = log.plot(PlotBackend::ROOT);
    CHECK(unsorted.contains("x_array__0[0] = 2;"));
    CHECK(unsorted.contains("x_array__0[2] = 1;"));
}

/******************************************************************************/
// An integer histogram holds whole numbers within 32 bits: a fraction is cut off toward zero, and a
// value beyond 32 bits is refused when the log is drawn.
TEST_CASE(
    "an integer histogram truncates a fraction and refuses a value beyond 32 bits",
    "[plotting]"
) {
    const GPlotSpec counts = histogramOf(PlotKind::HIST_1I, 10, std::make_tuple(0., 10.));

    const std::string m = render({Series{counts, {{3.0}, {4.7}}}}, PlotBackend::ROOT);
    CHECK(m.contains("histI_0->Fill(3);"));
    CHECK(m.contains("histI_0->Fill(4);")); // 4.7, truncated

    CHECK_THROWS_AS(render({Series{counts, {{3.0e10}}}}, PlotBackend::ROOT), GException);
}

/******************************************************************************/
// Surface projections: a 3-d graph drawn as a surface with its colour map on the floor or ceiling.
namespace {
/** @brief A small sampled surface (3 x 3 grid), optionally projected, with z from 0 to 4 */
Series smallSurface(SurfaceProjection where) {
    Series surface{specOf(PlotKind::GRAPH_3D), {}};
    for(int i = -1; i <= 1; ++i) {
        for(int j = -1; j <= 1; ++j) {
            surface.rows.push_back(
                {static_cast<double>(i),
                 static_cast<double>(j),
                 static_cast<double>(i * i + j * j) * 2.}
            );
        }
    }
    surface.spec.projection = where;
    return surface;
}
} // namespace

TEST_CASE("A surface projection is reported in the plot spec and its JSON", "[plotting]") {
    const auto spec =
        firstSeriesOf(render({smallSurface(SurfaceProjection::FLOOR)}, PlotBackend::CSV));
    CHECK(textOf(spec.at("projection")) == "FLOOR");

    // An unprojected 3-d graph reports no projection at all.
    CHECK_FALSE(firstSeriesOf(render({smallSurface(SurfaceProjection::NONE)}, PlotBackend::CSV))
                    .contains("projection"));
}

TEST_CASE(
    "ROOT draws a ceiling projection with SURF3 and a floor projection by hand",
    "[plotting]"
) {
    const std::string ceiling =
        render({smallSurface(SurfaceProjection::CEILING)}, PlotBackend::ROOT);
    CHECK(ceiling.contains("Draw(\"SURF3Z\")"));
    CHECK(ceiling.contains("SetMinimum(0)"));
    CHECK(ceiling.contains("SetMaximum(4)"));

    const std::string floor = render({smallSurface(SurfaceProjection::FLOOR)}, PlotBackend::ROOT);
    CHECK(floor.contains("Draw(\"SURF1Z\")"));
    CHECK(floor.contains("WCtoNDC("));
    CHECK(floor.contains("Draw(\"SURF1 same\")"));
}

TEST_CASE("ROOT's box of a 3-d graph holds the points laid over it", "[plotting]") {
    // One point at the height z over the 3 x 3 surface, whose values run from 0 to 4.
    const auto with_point = [](SurfaceProjection where, double z) {
        return render(
            {smallSurface(where), Series{specOf(PlotKind::GRAPH_3D), {{0.5, 0.5, z}}}},
            PlotBackend::ROOT
        );
    };

    // Within the surface's range ROOT keeps its own box.
    CHECK_FALSE(render({smallSurface(SurfaceProjection::NONE)}, PlotBackend::ROOT)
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
    const Series plain = smallSurface(SurfaceProjection::FLOOR);
    CHECK_FALSE(firstSeriesOf(render({plain}, PlotBackend::CSV)).contains("n_bins_x"));
    CHECK_FALSE(render({plain}, PlotBackend::ROOT).contains("SetNpx("));

    Series fine = smallSurface(SurfaceProjection::FLOOR);
    fine.spec.n_bins_x = 150;
    fine.spec.n_bins_y = 120;
    const auto spec = firstSeriesOf(render({fine}, PlotBackend::CSV));
    CHECK(spec.at("n_bins_x").to_number<std::size_t>() == 150);
    CHECK(spec.at("n_bins_y").to_number<std::size_t>() == 120);

    // ROOT interpolates its TGraph2D onto that grid, gnuplot grids the data with dgrid3d.
    const std::string root = render({fine}, PlotBackend::ROOT);
    CHECK(root.contains("->SetNpx(150);"));
    CHECK(root.contains("->SetNpy(120);"));
    CHECK(render({fine}, PlotBackend::GNUPLOT).contains("set dgrid3d 150,120"));
}

TEST_CASE(
    "ROOT names each 3-d graph and keeps the axis titles of one seen from above",
    "[plotting]"
) {
    // Two 3-d graphs in one macro: each gets a name of its own, or the second would replace the
    // first in ROOT's current directory.
    Series map = smallSurface(SurfaceProjection::NONE);
    map.spec.drawing_args = "CONT4Z";
    Series surface = smallSurface(SurfaceProjection::NONE);
    surface.spec.drawing_args = "SURF1";
    const std::string m = logOf("two views", 2, 1, {{map}, {surface}}).plot(PlotBackend::ROOT);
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
    Series g = smallSurface(SurfaceProjection::FLOOR);
    g.spec.drawing_args = "SURF2Z";
    CHECK_THROWS(render({g}, PlotBackend::ROOT));

    const std::vector<Series> primary{
        smallSurface(SurfaceProjection::NONE),
        smallSurface(SurfaceProjection::FLOOR)
    };
    CHECK_THROWS(render(primary, PlotBackend::ROOT));
    CHECK_THROWS(render(primary, PlotBackend::GNUPLOT));
    CHECK_THROWS(render(primary, PlotBackend::MATPLOTLIB));
    CHECK_THROWS(render(primary, PlotBackend::OCTAVE));
}

TEST_CASE("The script backends draw a projected surface with their own means", "[plotting]") {
    const std::string gp_floor =
        render({smallSurface(SurfaceProjection::FLOOR)}, PlotBackend::GNUPLOT);
    // Weighted by the 8th power of the distance: gnuplot's default leaves a spike at every point
    CHECK(gp_floor.contains("set dgrid3d 50,50 qnorm 8\n"));
    CHECK(gp_floor.contains("set pm3d at bs"));
    CHECK(gp_floor.contains("with pm3d"));
    CHECK(gp_floor.contains("unset pm3d")); // the next pad starts from the defaults again
    CHECK(render({smallSurface(SurfaceProjection::CEILING)}, PlotBackend::GNUPLOT)
              .contains("set pm3d at ts"));

    const std::string mpl =
        render({smallSurface(SurfaceProjection::FLOOR)}, PlotBackend::MATPLOTLIB);
    CHECK(mpl.contains("plot_trisurf("));
    CHECK(mpl.contains("tricontourf("));
    CHECK(mpl.contains("offset=0"));
    CHECK(mpl.contains("set_zlim(0, 4)"));

    const std::string oct = render({smallSurface(SurfaceProjection::CEILING)}, PlotBackend::OCTAVE);
    CHECK(oct.contains("delaunay("));
    CHECK(oct.contains("4 * ones(size(z_))"));
    CHECK(oct.contains("zlim([0 4])"));
}

TEST_CASE(
    "A projected map can be drawn without its surface under points casting floor shadows",
    "[plotting]"
) {
    // The map alone: the surface is not drawn, and with it goes the colour scale.
    Series map = smallSurface(SurfaceProjection::FLOOR);
    map.spec.surface = false;

    // Points above it, casting shadows on the floor.
    GPlotSpec points_spec = specOf(PlotKind::GRAPH_3D);
    points_spec.floor_shadow = true;
    const Series points{points_spec, {{0.5, 0.5, 3.0}, {-0.5, 0.0, 1.0}}};
    const std::vector<Series> pad{map, points};

    const auto series = csvManifest(render(pad, PlotBackend::CSV)).at("series").as_array();
    REQUIRE(series.size() == 2);
    CHECK(series[0].at("surface").as_bool() == false);
    CHECK(series[1].at("floor_shadow").as_bool() == true);

    const std::string root = render(pad, PlotBackend::ROOT);
    CHECK(root.contains("WCtoNDC(")); // the map, cell by cell
    CHECK_FALSE(root.contains("SURF1"));
    CHECK(root.contains("TPolyMarker3D")); // the shadows
    CHECK(root.contains("GetRmin()[2]"));  // at the floor of the box

    const std::string gp = render(pad, PlotBackend::GNUPLOT);
    CHECK(gp.contains("set pm3d at b\n"));
    CHECK(gp.contains("using 1:2:(0) with points"));

    const std::string mpl = render(pad, PlotBackend::MATPLOTLIB);
    CHECK_FALSE(mpl.contains("plot_trisurf("));
    CHECK_FALSE(mpl.contains("colorbar("));
    CHECK(mpl.contains("get_zlim()[0]"));

    const std::string oct = render(pad, PlotBackend::OCTAVE);
    CHECK_FALSE(oct.contains("colorbar;"));
    CHECK(oct.contains("zl_(1) * ones(size(xs_))"));

    // Both settings are refused where there is no 3-d box.
    GPlotSpec flat(PlotKind::GRAPH_2D);
    flat.floor_shadow = true;
    CHECK_THROWS(render({Series{flat, {{0., 0.}}}}, PlotBackend::ROOT));
}

/******************************************************************************/
// Octave keeps the flat 2-d view under `hold on`; a 3-d graph must ask for the 3-d view, or a helix
// is drawn as a circle.
TEST_CASE("Octave draws a 3-d graph in a 3-d view", "[plotting]") {
    const std::string s = render(
        {Series{specOf(PlotKind::GRAPH_3D), {{1.0, 2.0, 3.0}, {2.0, 3.0, 4.0}}}},
        PlotBackend::OCTAVE
    );
    CHECK(s.contains("plot3("));
    CHECK(s.contains("view(3);"));
}

/******************************************************************************/
// Logarithmic axes: a plot can ask for a logarithmic x- or y-axis, and every backend writes what
// its tool needs for that. A plot that does not ask for one gets the script it always got.
namespace {

/** @brief A graph over three decades, with the axis scales as asked for. */
Series decadesGraph(bool log_x, bool log_y) {
    Series g{specOf(PlotKind::GRAPH_2D), {{0.01, 1.0}, {0.1, 10.0}, {1.0, 100.0}}};
    g.spec.x_log = log_x;
    g.spec.y_log = log_y;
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

/** @brief The script of @p backend for the given pads, one above the other. */
std::string scriptFor(PlotBackend backend, const std::vector<std::vector<Series>> &pads) {
    return logOf("axes", 1, pads.size(), pads).plot(backend);
}

} /* anonymous namespace */

// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per backend; the count comes from the assertion macros
TEST_CASE("Logarithmic axes reach every backend", "[plotting][logaxis]") {
    const auto log_x = decadesGraph(true, false);
    const auto log_y = decadesGraph(false, true);
    const auto linear = decadesGraph(false, false);

    SECTION("ROOT sets the scale on the pad before it draws") {
        const std::string s = scriptFor(PlotBackend::ROOT, {{log_x}, {log_y}});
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

    SECTION("ROOT moves the title of an x axis with exponents down, clear of them") {
        const std::string moved = "else if(gPad->GetLogx()) h->GetXaxis()->SetTitleOffset(";
        const std::string s = scriptFor(PlotBackend::ROOT, {{log_x}});
        CHECK(s.contains(moved));
        CHECK(s.find("Draw(") < s.find(moved));
        CHECK_FALSE(scriptFor(PlotBackend::ROOT, {{linear}}).contains(moved));
    }

    SECTION("gnuplot switches the scale on, and off again for the next pad") {
        const std::string s = scriptFor(PlotBackend::GNUPLOT, {{log_x}, {linear}, {log_y}});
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
        const std::string py = scriptFor(PlotBackend::MATPLOTLIB, {{log_x}, {log_y}});
        CHECK(py.contains("ax.set_xscale(\"log\")"));
        CHECK(py.contains("ax.set_yscale(\"log\")"));
        const std::string m = scriptFor(PlotBackend::OCTAVE, {{log_x}, {log_y}});
        CHECK(m.contains("set(gca, 'XScale', 'log');"));
        CHECK(m.contains("set(gca, 'YScale', 'log');"));
    }

    SECTION("a plot with linear axes gets no scale command in any backend") {
        for(const auto backend :
            {PlotBackend::ROOT,
             PlotBackend::GNUPLOT,
             PlotBackend::MATPLOTLIB,
             PlotBackend::OCTAVE}) {
            const std::string s = scriptFor(backend, {{linear}});
            CHECK_FALSE(s.contains("SetLog"));
            CHECK_FALSE(s.contains("MoreLogLabels"));
            CHECK_FALSE(s.contains("logscale"));
            CHECK_FALSE(s.contains("scale(\"log\")"));
            CHECK_FALSE(s.contains("Scale', 'log'"));
        }
    }
}

TEST_CASE("The logarithmic axes are part of a series' spec", "[plotting][logaxis]") {
    // The spec writes them into its JSON only when set.
    const GPlotSpec spec = decadesGraph(true, false).spec;
    CHECK(spec.toJson().contains("\"x_log\": true"));
    CHECK_FALSE(spec.toJson().contains("y_log"));
    CHECK_FALSE(decadesGraph(false, false).spec.toJson().contains("_log"));
    // ... and so does the data export's manifest.
    const auto exported = firstSeriesOf(render({decadesGraph(true, false)}, PlotBackend::CSV));
    CHECK(exported.at("x_log").as_bool());
    CHECK_FALSE(exported.contains("y_log"));
}

/******************************************************************************/
// Several graphs in one pad must be told apart and must all be visible. gnuplot does that by
// itself; ROOT, matplotlib and Octave have to be told.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per backend; the count comes from the assertion macros
TEST_CASE(
    "Overlaid graphs get colours and a legend and room in every backend",
    "[plotting][overlay]"
) {
    const std::vector<Series> overlaid{
        labelled(decadesGraph(false, false), "first"),
        labelled(decadesGraph(false, false), "second"),
        labelled(decadesGraph(false, false), "third")
    };

    SECTION("ROOT: a colour per graph, one frame for all, a legend") {
        const std::string s = scriptFor(PlotBackend::ROOT, {overlaid});
        CHECK(s.contains("->SetLineColor(4);"));
        CHECK(s.contains("->SetLineColor(2);"));
        CHECK(s.contains("->SetLineColor(8);"));
        CHECK(s.contains("->SetMarkerColor(8);"));
        CHECK(s.contains("new TLegend(0.3, 0.21);")); // ROOT's own placement
        CHECK(s.contains("graph_0->SetMinimum("));
        CHECK(s.contains("graph_0->GetXaxis()->SetLimits("));
        // The frame and the legend come after the last graph is drawn.
        CHECK(drawnBeforeLegend(s));
    }

    SECTION("matplotlib and Octave show the legend their plot calls prepared") {
        CHECK(scriptFor(PlotBackend::MATPLOTLIB, {overlaid}).contains("ax.legend(handles=["));
        CHECK(scriptFor(PlotBackend::OCTAVE, {overlaid})
                  .contains("legend(s_, {'first', 'second', 'third'});"));
    }

    SECTION("a pad with a single graph gets none of this") {
        const auto single = decadesGraph(false, false);
        const std::string root = scriptFor(PlotBackend::ROOT, {{single}});
        CHECK_FALSE(root.contains("SetLineColor"));
        CHECK_FALSE(root.contains("BuildLegend"));
        CHECK_FALSE(root.contains("SetMinimum"));
        CHECK_FALSE(scriptFor(PlotBackend::MATPLOTLIB, {{single}}).contains("ax.legend("));
        CHECK_FALSE(scriptFor(PlotBackend::OCTAVE, {{single}}).contains("legend"));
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
        Series first = labelled(decadesGraph(false, false), "websocket");
        Series second = labelled(decadesGraph(false, false), "MPI");
        if(set) {
            first.spec.pad_title = "Up to 1 s";
            first.spec.legend = LegendPosition::BOTTOM_RIGHT;
            first.spec.line_width = 2;
            second.spec.line_width = 2;
        }
        return std::vector<Series>{first, second};
    };
    const auto script = [&pad](PlotBackend backend, bool set) {
        GDataLog log = padLog(pad(set), "The figure");
        log.setShowCanvasLabel(not set);
        return log.plot(backend);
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
        auto first = pad(true);
        first.front().spec.legend = LegendPosition::CENTER_RIGHT;
        const GDataLog log = padLog(first, "The figure");
        CHECK(log.plot(PlotBackend::GNUPLOT).contains("set key right center"));
        CHECK(log.plot(PlotBackend::MATPLOTLIB).contains("], loc=\"center right\")"));
        CHECK(log.plot(PlotBackend::OCTAVE).contains("legend('location', 'east');"));
    }

    SECTION("the settings travel through a GPlotSpec and a GDataLog") {
        const GPlotSpec spec = pad(true).front().spec;
        const std::string json = spec.toJson();
        CHECK(json.contains("\"pad_title\": \"Up to 1 s\""));
        CHECK(json.contains("\"legend\": \"BOTTOM_RIGHT\""));
        CHECK(json.contains("\"line_width\": 2"));
        const auto exported = firstSeriesOf(script(PlotBackend::CSV, true));
        CHECK(textOf(exported.at("pad_title")) == "Up to 1 s");
        CHECK(textOf(exported.at("legend")) == "BOTTOM_RIGHT");
        CHECK(exported.at("line_width").to_number<int>() == 2);

        GPlotSpec s(PlotKind::GRAPH_2D);
        s.name = "websocket";
        s.pad_title = "All";
        s.columns = {"x", "y"};
        GDataLog log = padLog({Series{s, {{1., 2.}, {2., 3.}}}}, "The figure");
        log.setShowCanvasLabel(false);
        CHECK_FALSE(log.showCanvasLabel());
        CHECK(log.plot(PlotBackend::ROOT).contains("n->SetTitle(\"All\");"));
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
    // a progress monitor draws for two parameters.
    const auto map_under_points = [](const std::string &map_label,
                                     const std::string &points_label) {
        Series map = labelled(smallSurface(SurfaceProjection::FLOOR), map_label);
        map.spec.surface = false;
        GPlotSpec points = specOf(PlotKind::GRAPH_3D, points_label);
        points.floor_shadow = true;
        return std::vector<Series>{map, Series{points, {{0.5, 0.5, 3.0}, {-0.5, 0.0, 1.0}}}};
    };

    SECTION("a 3-d pad with an overlay and no labels has no legend in any backend") {
        const auto map = map_under_points("", "");
        CHECK(legendEntryCount(map) == 0);
        CHECK_FALSE(render(map, PlotBackend::ROOT).contains("Legend"));
        CHECK_FALSE(render(map, PlotBackend::MATPLOTLIB).contains("ax.legend("));
        CHECK_FALSE(render(map, PlotBackend::OCTAVE).contains("legend"));
    }

    SECTION("a 2-d pad with an overlay and no labels has none either") {
        const std::vector<Series> first{decadesGraph(false, false), decadesGraph(false, false)};
        CHECK(legendEntryCount(first) == 0);
        CHECK_FALSE(render(first, PlotBackend::ROOT).contains("Legend"));
        CHECK_FALSE(render(first, PlotBackend::MATPLOTLIB).contains("ax.legend("));
        CHECK_FALSE(render(first, PlotBackend::OCTAVE).contains("legend"));
    }

    SECTION("a labelled 3-d pad gets its legend where it was asked for, built from its series") {
        auto map = map_under_points("the landscape", "evaluated candidates");
        map.front().spec.legend = LegendPosition::BOTTOM_RIGHT;
        CHECK(legendEntryCount(map) == 2);
        const std::string s = render(map, PlotBackend::ROOT);
        CHECK(s.contains("new TLegend(0.56, 0.13, 0.88, 0.29);"));
        CHECK(s.contains("->SetTextSize(0.045);"));
        // Only the series enter, each once, named in the script: not the map's cells, the shadows
        // or the frame, which TPad::BuildLegend() would have listed.
        CHECK(s.contains("legend->AddEntry(graph__0_0, \"evaluated candidates\", \"p\");"));
        CHECK(s.contains("legend->AddEntry(sample, \"the landscape\", \"f\");"));
        CHECK(occurrences(s, "legend->AddEntry(") == 2);
        CHECK_FALSE(s.contains("BuildLegend"));
        // The legend comes after everything of the pad is drawn.
        CHECK(drawnBeforeLegend(s));
        CHECK(render(map, PlotBackend::MATPLOTLIB).contains("], loc=\"lower right\")"));
        CHECK(render(map, PlotBackend::OCTAVE)
                  .contains("legend(s_, {'the landscape', 'evaluated candidates'});"));
    }

    SECTION("a placed legend is sized for the labelled series only") {
        auto map = map_under_points("", "evaluated candidates");
        map.front().spec.legend = LegendPosition::BOTTOM_RIGHT;
        CHECK(legendEntryCount(map) == 1);
        CHECK(render(map, PlotBackend::ROOT).contains("new TLegend(0.56, 0.13, 0.88, 0.225);"));
    }

    SECTION("a placed legend draws a label too long for its box smaller, ROOT's own one need not") {
        auto map = map_under_points("the landscape", "evaluated candidates");
        map.front().spec.legend = LegendPosition::TOP_LEFT;
        const std::string placed = render(map, PlotBackend::ROOT);
        CHECK(placed.contains("widest_at(size)"));
        CHECK(placed.contains("size = TMath::Max(floor_size, size * room / widest);"));
        CHECK(placed.contains("legend->SetTextSize(size);"));
        // ROOT's own placement on a 2-d pad sizes the text to its box itself. (The legend's own
        // measuring code, not GetXsize(): the canvas label measures itself too.)
        const std::vector<Series> first{
            labelled(decadesGraph(false, false), "first"),
            labelled(decadesGraph(false, false), "second")
        };
        CHECK_FALSE(render(first, PlotBackend::ROOT).contains("widest_at"));
    }

    SECTION("a single series gets no legend, labelled or not") {
        const std::vector<Series> single{
            labelled(smallSurface(SurfaceProjection::NONE), "a surface")
        };
        CHECK(legendEntryCount(single) == 0);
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
        Series scatter = labelled(decadesGraph(false, false), "points");
        scatter.spec.plot_mode = GraphPlotMode::SCATTER;
        Series curve = labelled(decadesGraph(false, false), "a curve");
        curve.spec.plot_mode = GraphPlotMode::CURVE;
        const std::string s = render({scatter, curve}, PlotBackend::ROOT);
        CHECK(s.contains("legend->AddEntry(graph_0, \"points\", \"p\");"));
        CHECK(s.contains("legend->AddEntry(graph_0_0, \"a curve\", \"lp\");"));
        CHECK_FALSE(s.contains("InheritsFrom"));
    }

    SECTION("a labelled 4-d graph laid over another is listed, in ROOT and in Octave") {
        const auto cloud = [](const std::string &label) {
            return Series{
                specOf(PlotKind::GRAPH_4D, label),
                {{0., 0., 0., 1.}, {1., 1., 1., 2.}, {2., 0., 1., 3.}}
            };
        };
        const std::vector<Series> first{cloud("first"), cloud("second")};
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
        Series map = labelled(smallSurface(SurfaceProjection::FLOOR), "the landscape");
        map.spec.surface = false;
        // white space names nothing
        const std::vector<Series> pad{
            map,
            Series{specOf(PlotKind::GRAPH_3D, " "), {{0.5, 0.5, 3.0}}}
        };
        REQUIRE(legendEntryCount(pad) == 1);
        CHECK(
            textOf(firstSeriesOf(render(pad, PlotBackend::CSV)).at("legend_sample")) == "COLOUR_MAP"
        );
        const std::string mpl = render(pad, PlotBackend::MATPLOTLIB);
        CHECK(mpl.contains(
            "ax.legend(handles=[_legend_sample(_colours[0], \"COLOUR_MAP\", 0, \"-\")], "
            "labels=[\"the "
            "landscape\"], loc=\"upper left\")"
        ));
        CHECK_FALSE(mpl.contains("ax.legend()"));
        const std::string oct = render(pad, PlotBackend::OCTAVE);
        // A filled sample is a square marker: a patch without data never reaches the gnuplot
        // toolkit's key.
        CHECK(oct.contains(
            "s_(end + 1) = plot3(NaN, NaN, NaN, 'LineStyle', 'none', 'Marker', 's', 'MarkerSize', "
            "10, 'MarkerFaceColor', cs_{1}"
        ));
        CHECK_FALSE(oct.contains("patch("));
        CHECK(oct.contains("legend(s_, {'the landscape'});"));
        const std::string root = render(pad, PlotBackend::ROOT);
        CHECK(root.contains("legend->AddEntry(sample, \"the landscape\", \"f\");"));
        CHECK(occurrences(root, "legend->AddEntry(") == 1);
    }

    SECTION("matplotlib and Octave draw a scatter plot as markers alone, as its sample shows") {
        Series scatter = labelled(decadesGraph(false, false), "points");
        scatter.spec.plot_mode = GraphPlotMode::SCATTER;
        const std::vector<Series> pad{scatter, labelled(decadesGraph(false, false), "a curve")};
        const std::string mpl = render(pad, PlotBackend::MATPLOTLIB);
        CHECK(mpl.contains("marker=\"o\", linestyle=\"none\", label=\"points\""));
        CHECK(mpl.contains(
            "_legend_sample(_colours[0], \"MARKER\", 0, \"-\"), _legend_sample(_colours[1], "
            "\"LINE_AND_MARKER\", 0, \"-\")"
        ));
        const std::string oct = render(pad, PlotBackend::OCTAVE);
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
    Series first = labelled(decadesGraph(false, false), "first");
    first.spec.plot_mode = GraphPlotMode::SCATTER;
    const std::vector<Series> pad{first, decadesGraph(false, false)}; // the second has no label

    SECTION("gnuplot names the listed series alone and shows no key where there is no legend") {
        const std::string gp = render(pad, PlotBackend::GNUPLOT);
        CHECK(gp.contains("with points pointtype 7 title \"first\""));
        CHECK(gp.contains("with linespoints notitle"));
        CHECK_FALSE(gp.contains("unset key"));
        const std::string one =
            render({labelled(decadesGraph(false, false), "alone")}, PlotBackend::GNUPLOT);
        CHECK(one.contains("unset key"));
        CHECK(one.contains("set key default"));
    }

    SECTION("the data export says which series the legend lists, with which sample") {
        const auto series =
            csvManifest(padLog(pad, "data csv").plot(PlotBackend::CSV)).at("series").as_array();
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
        Series map = labelled(smallSurface(SurfaceProjection::FLOOR), "the landscape");
        map.spec.surface = false;
        return std::vector<Series>{
            map,
            Series{specOf(PlotKind::GRAPH_3D, points_label), {{0.5, 0.5, 3.0}}}
        };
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
        const std::vector<Series> first{
            labelled(decadesGraph(false, false), "first"),
            labelled(decadesGraph(false, false), "second")
        };
        CHECK(render(first, PlotBackend::ROOT)
                  .contains("TLegend *legend = new TLegend(0.3, 0.21); // placed by ROOT"));
        CHECK_FALSE(render(first, PlotBackend::MATPLOTLIB).contains("loc="));
    }

    SECTION("gnuplot puts the key of a 3-d pad at the top left") {
        const std::vector<Series> points{
            Series{specOf(PlotKind::GRAPH_3D, "points"), {{0.5, 0.5, 3.0}}},
            Series{specOf(PlotKind::GRAPH_3D, "more points"), {{0.2, 0.1, 1.0}}}
        };
        CHECK(render(points, PlotBackend::GNUPLOT).contains("set key top left"));
    }

    SECTION("a label too long for its box: no smaller than the floor, and the box grows") {
        const std::string long_label(120, 'x');
        auto map = map_under_points(long_label);
        map.front().spec.legend = LegendPosition::TOP_LEFT;
        const std::string left = render(map, PlotBackend::ROOT);
        CHECK(left.contains("floor_size = 0.035;"));
        CHECK(left.contains(
            "legend->SetX2(TMath::Min(TMath::Max(x2, 1. - gPad->GetRightMargin() - 0.02), x1 + "
            "width));"
        ));
        CHECK(left.contains("e->SetLabel((text + \"...\").Data());"));
        map.front().spec.legend = LegendPosition::BOTTOM_RIGHT;
        const std::string right = render(map, PlotBackend::ROOT);
        CHECK(right.contains(
            "legend->SetX1(TMath::Max(TMath::Min(x1, gPad->GetLeftMargin() + 0.01), x2 - width));"
        ));
        CHECK(LEGEND_MIN_TEXT_SIZE < LEGEND_TEXT_SIZE);
    }
}

/******************************************************************************/
// One resolved description per series, drawStyleOf(): every backend takes both its drawing of a
// series and the series' legend sample from it, the data export carries it for the external
// renderer, and ROOT's draw option of a 2-d graph is made from it.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per case; the count comes from the assertion macros
TEST_CASE(
    "Every backend draws a series and its legend sample from one draw style",
    "[plotting][overlay][legend][style]"
) {
    const auto errors = [](const std::string &label) {
        return Series{
            specOf(PlotKind::GRAPH_2D_ERR, label),
            {{1., 0.1, 2., 0.2}, {2., 0.1, 3., 0.2}}
        };
    };

    SECTION("an error-bar curve is drawn with its line and listed with it, in every backend") {
        const std::vector<Series> first{errors("first"), errors("second")};
        const std::string mpl = render(first, PlotBackend::MATPLOTLIB);
        CHECK(mpl.contains("fmt=\"-o\""));
        CHECK(mpl.contains("_legend_sample(_colours[0], \"LINE_AND_MARKER\", 0, \"-\")"));
        const std::string oct = render(first, PlotBackend::OCTAVE);
        CHECK(oct.contains("], '-o');"));
        CHECK(render(first, PlotBackend::GNUPLOT).contains("with xyerrorlines title \"first\""));
        CHECK(render(first, PlotBackend::ROOT).contains("->Draw(\"APL\");"));
        const auto series = firstSeriesOf(padLog(first, "data").plot(PlotBackend::CSV));
        CHECK(textOf(series.at("draw_style")) == "line+markers+error_bars");
        CHECK(textOf(series.at("legend_sample")) == "LINE_AND_MARKER");
    }

    SECTION("a line sample takes the series' line width in matplotlib and Octave") {
        Series first = labelled(decadesGraph(false, false), "first");
        first.spec.line_width = 2;
        Series second = labelled(decadesGraph(false, false), "second");
        second.spec.line_width = 2;
        CHECK(render({first, second}, PlotBackend::MATPLOTLIB)
                  .contains("_legend_sample(_colours[0], \"LINE_AND_MARKER\", 2, \"-\")"));
        CHECK(render({first, second}, PlotBackend::OCTAVE)
                  .contains("'Color', cs_{1}, 'LineWidth', 2);"));
    }

    SECTION("a 2-d histogram's own option and a graph's arrows reach the draw style") {
        GPlotSpec boxes(PlotKind::HIST_2D);
        CHECK(drawStyleOf(boxes).colour_map); // no option: ROOT draws COL
        boxes.drawing_args = "BOX";
        CHECK(drawStyleOf(boxes).fill); // boxes in the histogram's colours
        CHECK_FALSE(isThreeDimensional(boxes));
        GPlotSpec surface(PlotKind::HIST_2D);
        surface.drawing_args = "SURF1";
        CHECK(drawStyleOf(surface).colour_map);
        CHECK(isThreeDimensional(surface));
        Series arrows = decadesGraph(false, false);
        arrows.spec.arrows = true;
        CHECK(firstSeriesOf(render({arrows}, PlotBackend::CSV)).at("arrows").as_bool());
        // the arrows join the points, ROOT draws them alone
        CHECK_FALSE(drawStyleOf(arrows.spec).line);
        CHECK(legendSampleOf(drawStyleOf(arrows.spec)) == LegendSample::MARKER);
        CHECK(drawStyleOf(arrows.spec).arrows);
    }

    SECTION("a 3-d curve's sample is an object of its own; the drawn graph keeps its line") {
        GPlotSpec curve = specOf(PlotKind::GRAPH_3D, "a curve");
        curve.plot_mode = GraphPlotMode::CURVE;
        const std::string root = render(
            {labelled(smallSurface(SurfaceProjection::NONE), "points"),
             Series{curve, {{0., 0., 1.}, {1., 1., 2.}}}},
            PlotBackend::ROOT
        );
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

    std::vector<Series> pad{labelled(smallSurface(SurfaceProjection::NONE), "series 0")};
    for(int i = 1; i < 9; ++i) {
        pad.push_back(
            Series{specOf(PlotKind::GRAPH_3D, "series " + std::to_string(i)), {{0.1 * i, 0.2, 1.}}}
        );
    }
    REQUIRE(legendEntryCount(pad) == 9);
    const std::string root = render(pad, PlotBackend::ROOT);
    CHECK(
        root.contains("new TLegend(0.01, 0.7, 0.35, 0.92); // a 3-d pad: the band at the top left")
    );
    CHECK(root.contains("legend->SetTextSize(0.025);"));
    CHECK(root.contains("\"series 5\""));
    CHECK_FALSE(root.contains("\"series 6\", "));
    CHECK(root.contains("legend->AddEntry((TObject *)nullptr, \"and 3 more\", \"\");"));
    CHECK(occurrences(root, "legend->AddEntry(") == 7);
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
        GPlotSpec points_spec = specOf(PlotKind::GRAPH_2D, "points");
        points_spec.plot_mode = GraphPlotMode::SCATTER;
        points_spec.legend = LegendPosition::FREEST;
        Series points{points_spec, {}};
        for(int i = 0; i <= 40; ++i) {
            points.rows.push_back({static_cast<double>(i), 8. + 0.05 * (i % 7)});
        }
        const std::vector<Series> pad{
            points,
            Series{specOf(PlotKind::GRAPH_2D, "a line"), {{20., 0.}, {40., 0.5}}}
        };
        CHECK(render(pad, PlotBackend::ROOT).contains("new TLegend(0.56, 0.42, 0.88, 0.58);"));
        CHECK(render(pad, PlotBackend::MATPLOTLIB).contains("], loc=\"center right\")"));
        CHECK(render(pad, PlotBackend::OCTAVE).contains("legend('location', 'east');"));
        CHECK(render(pad, PlotBackend::GNUPLOT).contains("set key right center"));
        CHECK(textOf(firstSeriesOf(render(pad, PlotBackend::CSV)).at("legend")) == "FREEST");

        Series map = labelled(smallSurface(SurfaceProjection::NONE), "a surface");
        map.spec.legend = LegendPosition::FREEST;
        CHECK(render(
                  {map, labelled(smallSurface(SurfaceProjection::NONE), "another")},
                  PlotBackend::ROOT
        )
                  .contains("// a 3-d pad: the band at the top left"));
    }
}

/******************************************************************************/
// 4-d graphs laid over each other share the primary's frame, which holds all their points; every
// marker paints its one point only.
TEST_CASE(
    "Overlaid 4-d graphs share one frame that holds all their points",
    "[plotting][overlay]"
) {
    const std::string root = render(
        {Series{specOf(PlotKind::GRAPH_4D), {{0., 0., 0., 1.}, {2., 1., 1., 2.}}},
         Series{specOf(PlotKind::GRAPH_4D), {{3., -1., 4., 1.}, {1., 0.5, 0.5, 3.}}}},
        PlotBackend::ROOT
    );
    CHECK(root.contains("new TH3F(\"fr__0\",\"fr__0\",10, 0, 3, 10, -1, 1, 10, 0, 4);"));
    CHECK_FALSE(root.contains("fr__0_0"));
    CHECK(root.contains("pm3d__0_1->SetPoint(0, "));
    CHECK(root.contains("pm3d__0_0_1->SetPoint(0, "));
    CHECK_FALSE(root.contains("->SetPoint(1, "));
}

/******************************************************************************/
namespace {

/**
 * The numbers of the first call in a macro that matches.
 * @param macro The macro
 * @param call The call up to its opening bracket
 * @return Its arguments that are numbers
 */
std::vector<double> argumentsOf(const std::string &macro, const std::string &call) {
    CAPTURE(call);
    const auto at = macro.find(call + "(");
    REQUIRE(at != std::string::npos);
    std::istringstream in(
        macro.substr(at + call.size() + 1, macro.find(')', at) - at - call.size() - 1)
    );
    in.imbue(std::locale::classic());
    std::vector<double> numbers;
    for(std::string part; std::getline(in, part, ',');) {
        std::istringstream text(part);
        text.imbue(std::locale::classic());
        if(double v = 0.; text >> v) {
            numbers.push_back(v);
        }
    }
    return numbers;
}

/**
 * Checks that an axis holds two values with some room, and no more than that.
 * @param lo The lower end of the axis
 * @param hi Its upper end
 * @param lowest The lowest value it has to hold
 * @param highest The highest value
 */
void checkHolds(double lo, double hi, double lowest, double highest) {
    CAPTURE(lo, hi);
    const double room = 0.11 * (highest - lowest);
    CHECK(lo <= lowest);
    CHECK(lo >= lowest - room);
    CHECK(hi >= highest);
    CHECK(hi <= highest + room);
}

} // namespace

// ROOT takes the axes of a pad from its first series and draws of the others only what lies on them,
// so the macro sets a range that holds everything. The cases below read its numbers.
TEST_CASE(
    "ROOT's frame holds every graph and error bar and marker of a 2-d pad",
    "[plotting][overlay]"
) {
    const auto frame = [](const std::vector<Series> &pad, const std::string &graph) {
        const std::string macro = render(pad, PlotBackend::ROOT);
        const auto x = argumentsOf(macro, graph + "->GetXaxis()->SetLimits");
        const auto lo = argumentsOf(macro, graph + "->SetMinimum");
        const auto hi = argumentsOf(macro, graph + "->SetMaximum");
        REQUIRE(x.size() == 2);
        return std::array{x[0], x[1], lo.at(0), hi.at(0)};
    };
    const GPlotSpec graph = specOf(PlotKind::GRAPH_2D);

    SECTION("two graphs, the second with error bars beyond the first") {
        const auto f = frame(
            {Series{specOf(PlotKind::GRAPH_2D_ERR), {{0., 0., 0., 0.}, {1., 0., 1., 0.}}},
             Series{specOf(PlotKind::GRAPH_2D_ERR), {{5., 1., 7., 2.}}}},
            "graph__0"
        );
        checkHolds(f[0], f[1], 0., 6.);
        checkHolds(f[2], f[3], 0., 9.);
    }
    SECTION("a marker beside a single graph") {
        GPlotSpec marked = graph;
        marked.markers.push_back(PlotMarker{.x = 20., .y = 50., .label = "far away"});
        const auto f = frame({Series{marked, {{0., 0.}, {3., 9.}}}}, "graph_0");
        checkHolds(f[0], f[1], 0., 20.);
        checkHolds(f[2], f[3], 0., 50.);
        // One within the graph's range leaves ROOT's own frame
        marked.markers.front() = PlotMarker{.x = 2., .y = 4.};
        CHECK_FALSE(
            render({Series{marked, {{0., 0.}, {3., 9.}}}}, PlotBackend::ROOT).contains("SetLimits")
        );
    }
    SECTION("a value of 0 on a logarithmic axis does not push the others out of the frame") {
        // ROOT begins an axis whose lower end is 0 at a thousandth of its upper end
        GPlotSpec best = graph;
        best.y_log = true;
        const Series falling{best, {{0., 1e4}, {1., 1e-3}, {2., 1e-11}, {3., 0.}}};
        const Series mean{graph, {{0., 1e4}, {1., 1.}, {2., 1e-2}, {3., 1e-3}}};
        for(const auto &pad : {std::vector{falling}, std::vector{falling, mean}}) {
            const auto f = frame(pad, "graph_0");
            CHECK(f[2] > 0.);
            CHECK(f[2] <= 1e-11);
            CHECK(f[2] > 1e-12);
            CHECK(f[3] >= 1e4);
            checkHolds(f[0], f[1], 0., 3.);
        }
    }
}

TEST_CASE("ROOT draws overlaid histograms and functions into one frame", "[plotting][overlay]") {
    // x1, y1, x2, y2 of the empty frame drawn before the series
    const auto frame = [](const std::string &macro) {
        CHECK(macro.find("DrawFrame(") < macro.find("->Draw(\"same\")"));
        CHECK_FALSE(macro.contains("->Draw(\"\")")); // no series brings axes of its own
        return argumentsOf(macro, "gPad->DrawFrame");
    };
    const Series low{histogramOf(PlotKind::HIST_1D, 2, std::tuple{0., 2.}), {{0.5}, {1.5}}};
    const Series high{
        histogramOf(PlotKind::HIST_1D, 2, std::tuple{4., 8.}),
        {{4.}, {5.}, {5.5}, {8.}}
    };

    SECTION("1-d histograms: all bins, up to the fullest one") {
        const auto f = frame(render({low, high}, PlotBackend::ROOT));
        REQUIRE(f.size() == 4);
        checkHolds(f[0], f[2], 0., 8.);
        CHECK(f[1] == 0.);
        checkHolds(0., f[3], 0., 3.);
        const std::string macro = render({low, high}, PlotBackend::ROOT);
        CHECK(macro.contains("histD_0->SetLineColor(4);"));
        CHECK(macro.contains("histD_0_0->SetLineColor(2);"));
        CHECK_FALSE(render({low}, PlotBackend::ROOT).contains("DrawFrame"));
        CHECK_FALSE(render({low}, PlotBackend::ROOT).contains("SetLineColor"));
    }
    SECTION("a logarithmic axis begins below a bin of one entry") {
        Series first = low;
        first.spec.y_log = true;
        const auto f = frame(render({first, high}, PlotBackend::ROOT));
        CHECK(f.at(1) > 0.);
        CHECK(f.at(1) < 1.);
    }
    SECTION("a marker beside a single histogram") {
        Series marked = low;
        marked.spec.markers.push_back(PlotMarker{.x = 9., .y = 5.});
        const auto f = frame(render({marked}, PlotBackend::ROOT));
        checkHolds(f.at(0), f.at(2), 0., 9.);
        checkHolds(0., f.at(3), 0., 5.);
    }
    SECTION("2-d histograms, in matplotlib too, whose axes would be the last one's") {
        GPlotSpec map = histogramOf(PlotKind::HIST_2D, 2, std::tuple{0., 1.});
        map.range_y = std::tuple{0., 1.};
        GPlotSpec other = histogramOf(PlotKind::HIST_2D, 2, std::tuple{30., 31.});
        other.range_y = std::tuple{20., 21.};
        const std::vector<Series> pad{{map, {{0.5, 0.5}}}, {other, {{30.5, 20.5}}}};
        const auto f = argumentsOf(render(pad, PlotBackend::ROOT), "gPad->DrawFrame");
        checkHolds(f.at(0), f.at(2), 0., 31.);
        checkHolds(f.at(1), f.at(3), 0., 21.);
        const std::string python = render(pad, PlotBackend::MATPLOTLIB);
        CHECK(argumentsOf(python, "ax.set_xlim") == std::vector{0., 31.});
        CHECK(argumentsOf(python, "ax.set_ylim") == std::vector{0., 21.});
    }
    SECTION("1-d functions: the macro looks up their values") {
        GPlotSpec f1 = specOf(PlotKind::FUNCTION_1D);
        f1.function = "x*x";
        f1.range_x = std::tuple{-1., 1.};
        GPlotSpec f2 = f1;
        f2.function = "10*x*x+5";
        f2.range_x = std::tuple{-3., 3.};
        const std::string macro = render({Series{f1, {}}, Series{f2, {}}}, PlotBackend::ROOT);
        CHECK(macro.contains("for(TF1 *f : {func1D_0, func1D_0_0})"));
        CHECK(macro.contains("func1D_0->SetLineColor(4);"));
        CHECK(macro.contains("func1D_0_0->SetLineColor(2);"));
        const auto f = frame(macro);
        checkHolds(f.at(0), f.at(1), -3., 3.);
        CHECK_FALSE(render({Series{f1, {}}}, PlotBackend::ROOT).contains("DrawFrame"));
    }
}

TEST_CASE("ROOT's box holds what lies beside the first 3-d graph", "[plotting][overlay]") {
    const Series points{specOf(PlotKind::GRAPH_3D), {{0., 0., 0.}, {1., 1., 1.}, {0., 1., 2.}}};
    const Series beside{specOf(PlotKind::GRAPH_3D), {{20., -3., 1.}}};
    const std::string cloud = render({points, beside}, PlotBackend::ROOT);
    CHECK(cloud.contains("graph__0->SetHistogram(box_graph__0);"));
    // The cells, the range of x, the cells, the range of y
    const auto box = argumentsOf(cloud, "box_graph__0 = new TH2D");
    REQUIRE(box.size() == 6);
    CHECK(std::vector(box.begin() + 1, box.begin() + 3) == std::vector{0., 20.});
    CHECK(std::vector(box.begin() + 4, box.end()) == std::vector{-3., 1.});
    CHECK_FALSE(render({points, points}, PlotBackend::ROOT).contains("SetHistogram"));

    // A surface ends where its points end: ROOT would continue it at 0 to the walls of the box
    Series surface = points;
    surface.spec.projection = SurfaceProjection::FLOOR;
    const std::string mapped = render({surface, beside}, PlotBackend::ROOT);
    CHECK(mapped.contains("graph__0->Draw(\"TRI1Z\");"));
    CHECK(mapped.contains("if(x_c < 0 || x_c > 1 || y_c < 0 || y_c > 1) continue;"));
    CHECK(render({surface, points}, PlotBackend::ROOT).contains("graph__0->Draw(\"SURF1Z\");"));

    // A marker beside the points, on a 3-d and on a 4-d graph
    Series marked = points;
    marked.spec.markers.push_back(PlotMarker{.x = 0.5, .y = 0.5, .z = 7.});
    CHECK(argumentsOf(render({marked}, PlotBackend::ROOT), "graph__0->SetMaximum").at(0) == 7.);
    Series cloud_4d{specOf(PlotKind::GRAPH_4D), {{0., 0., 0., 1.}, {1., 1., 1., 2.}}};
    cloud_4d.spec.markers = marked.spec.markers;
    CHECK(argumentsOf(render({cloud_4d}, PlotBackend::ROOT), "TH3F").back() == 7.);
}

TEST_CASE("ROOT's box of points that agree in a coordinate is not empty", "[plotting]") {
    // Guards against a box without a height, which ROOT cannot draw, and a colour that is 0 / 0
    const auto values = GENERATE(3., -2e7, 1e300);
    CAPTURE(values);
    const std::vector<double> row{values, values, values, 1.};
    const auto box = argumentsOf(
        render({Series{specOf(PlotKind::GRAPH_4D), {row, row}}}, PlotBackend::ROOT),
        "TH3F"
    );
    REQUIRE(box.size() == 9);
    for(const std::size_t axis : {1UZ, 4UZ, 7UZ}) {
        CHECK(box[axis] < values);
        CHECK(values < box[axis + 1]);
    }
    GPlotSpec map = specOf(PlotKind::GRAPH_3D);
    map.projection = SurfaceProjection::FLOOR;
    map.surface = false;
    const std::string macro = render(
        {Series{map, {{0., 0., values}, {1., 0., values}, {0., 1., values}}}},
        PlotBackend::ROOT
    );
    CHECK(
        argumentsOf(macro, "graph__0->SetMinimum").at(0) <
        argumentsOf(macro, "graph__0->SetMaximum").at(0)
    );
}

TEST_CASE(
    "3-d points and Octave's histograms have the colour of their place",
    "[plotting][overlay]"
) {
    const Series points{specOf(PlotKind::GRAPH_3D), {{0., 0., 0.}, {1., 1., 1.}}};
    const std::string root = render({points, points, points}, PlotBackend::ROOT);
    CHECK(root.contains("graph__0->SetMarkerColor(4);"));
    CHECK(root.contains("graph__0_0->SetMarkerColor(2);"));
    CHECK(root.contains("graph__0_1->SetMarkerColor(8);"));
    const std::string python = render({points, points, points}, PlotBackend::MATPLOTLIB);
    const std::string octave = render({points, points, points}, PlotBackend::OCTAVE);
    for(const char *colour : {"#0000ff", "#ff0000", "#59d354"}) {
        CHECK(python.contains(std::format("color=\"{}\"", colour)));
    }
    for(const char *colour : {"[0 0 1]", "[1 0 0]", "[0.35 0.83 0.33]"}) {
        CHECK(octave.contains(std::format("'Color', {}", colour)));
    }
    // Alone in its pad a cloud is red
    CHECK(render({points}, PlotBackend::ROOT).contains("graph__0->SetMarkerColor(2);"));
    CHECK(render({points}, PlotBackend::MATPLOTLIB).contains("color=\"#ff0000\""));

    const Series bars{histogramOf(PlotKind::HIST_1D, 2), {{0.5}, {1.5}}};
    const std::string histograms = render({bars, bars}, PlotBackend::OCTAVE);
    CHECK(histograms.contains("set(b_(1), 'FaceColor', [0 0 1]);"));
    CHECK(histograms.contains("set(b_(1), 'FaceColor', [1 0 0]);"));
    CHECK_FALSE(render({bars}, PlotBackend::OCTAVE).contains("set(b_(1)"));
}

TEST_CASE("an overlay's own option does not wipe the pad in ROOT", "[plotting][overlay]") {
    // "A" draws axes, and an option without "same" clears the pad first
    const auto drawn = [](PlotKind kind, std::size_t n_columns, const std::string &args) {
        GPlotSpec spec = specOf(kind);
        const std::vector<std::vector<double>> rows{
            std::vector<double>(n_columns, 0.),
            std::vector<double>(n_columns, 1.)
        };
        const Series first{spec, rows};
        spec.drawing_args = args;
        const std::string macro = render({first, Series{spec, rows}}, PlotBackend::ROOT);
        const auto last = macro.rfind("->Draw(\"");
        return macro.substr(last + 8, macro.find('"', last + 8) - last - 8);
    };
    CHECK(drawn(PlotKind::GRAPH_2D, 2, "AP") == "P,same");
    CHECK(drawn(PlotKind::GRAPH_2D, 2, "alp") == "lp,same");
    CHECK(drawn(PlotKind::GRAPH_2D, 2, "AL,same") == "L,same");
    CHECK(drawn(PlotKind::GRAPH_2D, 2, "L,same") == "L,same");
    CHECK(drawn(PlotKind::GRAPH_2D_ERR, 4, "AP") == "P,same");
    CHECK(drawn(PlotKind::GRAPH_3D, 3, "P0") == "P0,same");
    CHECK(drawn(PlotKind::HIST_1D, 1, "E") == "E,same");
}

TEST_CASE("a 2-d curve whose points lie at one place is a visible marker in ROOT", "[plotting]") {
    const GPlotSpec curve = specOf(PlotKind::GRAPH_2D);
    CHECK(render({Series{curve, {{1., 2.}}}}, PlotBackend::ROOT).contains("SetMarkerStyle(20)"));
    CHECK(render({Series{curve, {{1., 2.}, {1., 2.}}}}, PlotBackend::ROOT)
              .contains("SetMarkerStyle(20)"));
    CHECK_FALSE(
        render({Series{curve, {{1., 2.}, {2., 2.}}}}, PlotBackend::ROOT).contains("SetMarkerStyle")
    );
}

/******************************************************************************/
// A figure whose data leave no corner free makes room for its legend: the frame leaves the legend a
// band of its own below (or above) the data.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per case; the count comes from the assertion macros
TEST_CASE("A pad can leave its legend a band of its own", "[plotting][overlay][legend]") {
    std::vector<Series> pad{
        labelled(decadesGraph(false, false), "first"),
        labelled(decadesGraph(false, false), "second")
    };
    GPlotSpec &first = pad.front().spec;
    first.legend = LegendPosition::BOTTOM_RIGHT;
    CHECK_FALSE(render(pad, PlotBackend::ROOT).contains("the legend's band"));
    first.legend_room = true;
    const std::string below = render(pad, PlotBackend::ROOT);
    CHECK(below.contains("the legend's band: no data under the legend, by construction"));
    CHECK(below.contains("const double edge = 0.31; // of the pad"));
    CHECK(below.contains("if(new_lo < lo) graph_0->SetMinimum(g(new_lo));"));
    // The macro is the user's: it carries no notes for a test that reads it
    CHECK_FALSE(below.contains("// legend room:"));
    CHECK_FALSE(below.contains("// legend entries:"));
    CHECK_FALSE(below.contains("// legend entry:"));
    first.legend = LegendPosition::TOP_LEFT;
    const std::string above = render(pad, PlotBackend::ROOT);
    CHECK(above.contains("const double edge = 0.7; // of the pad"));
    CHECK(above.contains("if(new_hi > hi) graph_0->SetMaximum(g(new_hi));"));
    // No band where the legend lies in no corner.
    first.legend = LegendPosition::CENTER_RIGHT;
    CHECK_FALSE(render(pad, PlotBackend::ROOT).contains("the legend's band"));
    // It travels through the spec into the data export.
    first.legend = LegendPosition::BOTTOM_RIGHT;
    CHECK(first.toJson().contains("\"legend_room\": true"));
    CHECK(firstSeriesOf(render(pad, PlotBackend::CSV)).at("legend_room").as_bool());
}

/******************************************************************************/
// A 2-d histogram keeps its drawing option as a choice: as an overlay it is still drawn into the
// pad of its primary.
TEST_CASE(
    "A 2-d histogram overlay keeps its option and its place in the pad",
    "[plotting][overlay]"
) {
    GPlotSpec boxes = histogramOf(PlotKind::HIST_2D, 10);
    boxes.n_bins_y = 10;
    boxes.drawing_args = "BOX";
    const std::vector<Series> pad{
        Series{boxes, {{0., 0.}, {1., 1.}}},
        Series{boxes, {{0.5, 0.5}, {0.2, 0.8}}}
    };
    const auto series = csvManifest(render(pad, PlotBackend::CSV)).at("series").as_array();
    REQUIRE(series.size() == 2);
    CHECK(textOf(series[1].at("drawing_args")) == "BOX");
    CHECK(render(pad, PlotBackend::ROOT).contains("->Draw(\"BOX,same\");"));

    // Any option of an overlay is laid over the primary, in whatever case it is written; one that
    // says "same" itself is taken as it is
    for(const auto &[args, drawn] : std::vector<std::pair<std::string, std::string>>{
            {"COL", "COL,same"},
            {"colz", "colz,same"},
            {"LEGO2", "LEGO2,same"},
            {"LEGO2 same", "LEGO2 same"},
            {"SURF Same", "SURF Same"}
        }) {
        GPlotSpec own = boxes;
        own.drawing_args = args;
        const std::vector<Series> own_pad{
            Series{boxes, {{0., 0.}, {1., 1.}}},
            Series{own, {{0.5, 0.5}, {0.2, 0.8}}}
        };
        CHECK(render(own_pad, PlotBackend::ROOT).contains("->Draw(\"" + drawn + "\");"));
    }
}

/******************************************************************************/
// matplotlib and Octave draw a 2-d histogram flat, also where ROOT draws it as a surface: a
// marker of such a pad carries a height (ROOT's pad is 3-d), which the flat drawing leaves out.
TEST_CASE("a marker of a 2-d histogram drawn flat is placed without its height", "[plotting]") {
    GPlotSpec lego = histogramOf(PlotKind::HIST_2D, 10);
    lego.n_bins_y = 10;
    lego.drawing_args = "LEGO";
    lego.markers.push_back(
        PlotMarker{.x = 1.5, .y = 2.5, .z = 7., .shape = Marker::OPEN_CIRCLE, .label = "opt"}
    );
    const std::vector<Series> pad{Series{lego, {{1., 2.}, {2., 3.}}}};

    const std::string py = render(pad, PlotBackend::MATPLOTLIB);
    CHECK(py.contains("ax.plot([1.5], [2.5], marker="));
    CHECK(py.contains("ax.annotate(\"opt\", (1.5, 2.5)"));
    CHECK_FALSE(py.contains("[7]"));
    CHECK_FALSE(py.contains("ax.text(1.5, 2.5, 7"));

    const std::string m = render(pad, PlotBackend::OCTAVE);
    CHECK(m.contains("plot(1.5, 2.5, 'LineStyle'"));
    CHECK(m.contains("text(1.5, 2.5, '"));
    CHECK_FALSE(m.contains("plot3(1.5"));

    // ROOT draws the pad in 3-d and the marker at its height
    CHECK(render(pad, PlotBackend::ROOT).contains("SetPoint(0, 1.5, 2.5, 7)"));
}

/******************************************************************************/
// The canvas label of a ROOT figure has one text size, whatever its letters: ROOT's own size
// follows the height of the label's letters, so a label without descenders came out smaller than
// one with them. The size is set, and only a label too wide for its box is drawn smaller.
TEST_CASE(
    "The canvas label of a ROOT figure has one text size whatever its letters",
    "[plotting]"
) {
    GDataLog log =
        padLog({Series{specOf(PlotKind::GRAPH_2D), {{1.0, 2.0}}}}, "nm on the Zakharov function");

    const std::string s = log.plot(PlotBackend::ROOT);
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
    log.setShowCanvasLabel(false);
    CHECK_FALSE(log.plot(PlotBackend::ROOT).contains("canvasTitle"));
}

/******************************************************************************/
// writeToFile() looks at its stream: a file it cannot open (a directory that cannot be created,
// an empty name) is refused with a message, so the caller does not believe the plot saved.
TEST_CASE("writeToFile refuses a file it cannot write", "[plotting]") {
    const GDataLog log = padLog({Series{specOf(PlotKind::GRAPH_2D), {{1.0, 2.0}}}}, "a figure");

    const std::filesystem::path dir = Gem::Common::Testing::processScratchPath("dietrich-write");
    std::filesystem::create_directories(dir);
    // A directory that does not exist is created; one that cannot be (a file in its place) is not
    log.writeToFile(dir / "no-such-directory" / "figure.C");
    CHECK(std::filesystem::exists(dir / "no-such-directory" / "figure.C"));
    log.writeToFile(dir / "plain");
    CHECK_THROWS_AS(log.writeToFile(dir / "plain" / "figure.C"), GException);
    CHECK_THROWS_AS(log.writeToFile(std::filesystem::path{}), GException);

    // A file that can be written is written in full.
    const std::filesystem::path file = dir / "figure.C";
    log.writeToFile(file);
    REQUIRE(std::filesystem::exists(file));
    CHECK(std::filesystem::file_size(file) == log.plot(PlotBackend::ROOT, file).size());
    std::filesystem::remove_all(dir);
}

/******************************************************************************/
// ROOT puts an axis title at the far end of its axis. In a 3-d graph the x title then ran into the
// colour palette of a projected surface and the y title into the tick labels of its own axis. The
// titles of the two floor axes are centred and set further out.
TEST_CASE("The floor-axis titles of a 3-d graph are centred and clear of the ticks", "[plotting]") {
    for(const auto projection : {SurfaceProjection::NONE, SurfaceProjection::FLOOR}) {
        GPlotSpec spec = specOf(PlotKind::GRAPH_3D);
        spec.projection = projection;
        spec.x_label = "input 1";
        spec.y_label = "input 2";
        Series g{spec, {}};
        for(int i = 0; i < 3; ++i) {
            for(int j = 0; j < 3; ++j) {
                g.rows.push_back(
                    {static_cast<double>(i), static_cast<double>(j), static_cast<double>(i * j)}
                );
            }
        }
        const std::string s = render({g}, PlotBackend::ROOT);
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
// series' own that names ROOT's star marker keeps its stars.
TEST_CASE("A 2-d scatter plot draws visible markers in ROOT", "[plotting]") {
    const std::string marker = "->SetMarkerStyle(20);";
    const std::string size = "->SetMarkerSize(0.5);";
    const auto graph = [](PlotKind kind, GraphPlotMode mode) {
        GPlotSpec spec = specOf(kind);
        spec.plot_mode = mode;
        return spec;
    };

    const std::string s = render(
        {Series{graph(PlotKind::GRAPH_2D, GraphPlotMode::SCATTER), {{1.0, 2.0}, {2.0, 3.0}}}},
        PlotBackend::ROOT
    );
    CHECK(s.contains(marker));
    CHECK(s.contains(size));

    const std::string e = render(
        {Series{
            graph(PlotKind::GRAPH_2D_ERR, GraphPlotMode::SCATTER),
            {{1.0, 0.1, 2.0, 0.2}, {3.0, 0.3, 4.0, 0.4}}
        }},
        PlotBackend::ROOT
    );
    CHECK(e.contains(marker));
    CHECK(e.contains(size));

    CHECK_FALSE(
        render(
            {Series{graph(PlotKind::GRAPH_2D, GraphPlotMode::CURVE), {{1.0, 2.0}, {2.0, 3.0}}}},
            PlotBackend::ROOT
        )
            .contains(size)
    );

    // A draw option of the series' own that names ROOT's star marker keeps its stars as they were
    GPlotSpec stars = graph(PlotKind::GRAPH_2D, GraphPlotMode::SCATTER);
    stars.drawing_args = "A*";
    CHECK_FALSE(
        render({Series{stars, {{1.0, 2.0}, {2.0, 3.0}}}}, PlotBackend::ROOT).contains(size)
    );
}

/******************************************************************************/
// The line of a 2-d graph and of a 1-d function takes its spec's line style in every backend, and
// so does its legend sample; a series that sets none draws a solid line.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per backend; the count comes from the assertion macros
TEST_CASE("A line style reaches every backend and the legend", "[plotting][linestyle]") {
    const auto pad = [](bool set) {
        Series first = labelled(decadesGraph(false, false), "upper");
        Series second = labelled(decadesGraph(false, false), "lower");
        if(set) {
            first.spec.line_style = LineStyle::SHORT_DASHED;
            second.spec.line_style = LineStyle::DOTTED;
        }
        return std::vector<Series>{first, second};
    };

    SECTION("ROOT sets the style of each graph") {
        const std::string s = render(pad(true), PlotBackend::ROOT);
        CHECK(s.contains("->SetLineStyle(2);"));
        CHECK(s.contains("->SetLineStyle(3);"));
    }

    SECTION("gnuplot gives each dataset its dash pattern, which its key takes") {
        const std::string s = render(pad(true), PlotBackend::GNUPLOT);
        CHECK(s.contains("with linespoints dashtype \"-\" title \"upper\""));
        CHECK(s.contains("with linespoints dashtype \".\" title \"lower\""));
    }

    SECTION("matplotlib draws each line and its legend sample in its style") {
        const std::string s = render(pad(true), PlotBackend::MATPLOTLIB);
        CHECK(s.contains(R"(marker="o", linestyle="--", label="upper")"));
        CHECK(s.contains(R"(marker="o", linestyle=":", label="lower")"));
        CHECK(s.contains(R"(_legend_sample(_colours[0], "LINE_AND_MARKER", 0, "--"))"));
        CHECK(s.contains(R"(_legend_sample(_colours[1], "LINE_AND_MARKER", 0, ":"))"));
        auto first = pad(true);
        first.front().spec.line_style = LineStyle::LONG_DASHED;
        CHECK(render(first, PlotBackend::MATPLOTLIB).contains("linestyle=(0, (8, 3)), label="));
    }

    SECTION("Octave draws each line and its legend sample in its style, and refuses a long dash") {
        const std::string s = render(pad(true), PlotBackend::OCTAVE);
        CHECK(s.contains("], '--o');"));
        CHECK(s.contains("], ':o');"));
        CHECK(s.contains("'LineStyle', '--', 'Marker', 'o', 'Color', cs_{1});"));
        CHECK(s.contains("'LineStyle', ':', 'Marker', 'o', 'Color', cs_{2});"));
        auto first = pad(true);
        first.front().spec.line_style = LineStyle::LONG_DASH_DOT;
        CHECK_THROWS_AS(render(first, PlotBackend::OCTAVE), GException);
    }

    SECTION("the data export names the style of each series") {
        std::vector<std::string> styles;
        for(const auto &series :
            csvManifest(padLog(pad(true), "data").plot(PlotBackend::CSV)).at("series").as_array()) {
            if(series.as_object().contains("line_style")) {
                styles.push_back(textOf(series.at("line_style")));
            }
        }
        CHECK(std::ranges::contains(styles, "SHORT_DASHED"));
        CHECK(std::ranges::contains(styles, "DOTTED"));
    }

    SECTION("a graph with errors draws its line in its style") {
        GPlotSpec spec = specOf(PlotKind::GRAPH_2D_ERR);
        spec.line_style = LineStyle::SHORT_DASH_DOT;
        const std::vector<Series> g{Series{spec, {{1., 0.1, 2., 0.2}, {2., 0.1, 3., 0.2}}}};
        CHECK(render(g, PlotBackend::ROOT).contains("->SetLineStyle(4);"));
        CHECK(
            render(g, PlotBackend::GNUPLOT).contains("with xyerrorlines dashtype \"-.\" notitle")
        );
        CHECK(render(g, PlotBackend::MATPLOTLIB)
                  .contains(R"(fmt="", marker="o", linestyle="-.", label=)"));
        CHECK(render(g, PlotBackend::OCTAVE).contains("], '-.o');"));
    }

    SECTION("a 1-d function draws its line in its style") {
        GPlotSpec f = specOf(PlotKind::FUNCTION_1D);
        f.function = "x*x";
        f.range_x = std::make_tuple(-1., 1.);
        f.line_style = LineStyle::LONG_DASH_DOT_DOT;
        CHECK(render({Series{f, {}}}, PlotBackend::ROOT).contains("->SetLineStyle(6);"));
    }

    SECTION("the style travels through a GPlotSpec, its JSON and a GDataLog") {
        const GPlotSpec spec = pad(true).front().spec;
        CHECK(spec.toJson().contains("\"line_style\": \"SHORT_DASHED\""));

        GPlotSpec s(PlotKind::GRAPH_2D);
        s.plot_mode = GraphPlotMode::CURVE;
        s.columns = {"x", "y"};
        s.line_style = LineStyle::DOTTED;
        CHECK(render({Series{s, {{1., 2.}, {2., 3.}}}}, PlotBackend::ROOT)
                  .contains("->SetLineStyle(3);"));
    }

    SECTION("without a style every line is solid") {
        const auto first = pad(false);
        CHECK_FALSE(first.front().spec.toJson().contains("line_style"));
        CHECK_FALSE(render(first, PlotBackend::ROOT).contains("SetLineStyle"));
        CHECK_FALSE(render(first, PlotBackend::GNUPLOT).contains("dashtype"));
        CHECK_FALSE(render(first, PlotBackend::MATPLOTLIB).contains("linestyle=\""));
        CHECK(render(first, PlotBackend::OCTAVE).contains("], '-o');"));
    }

    SECTION("the line through the points of a 3-d graph stays solid") {
        GPlotSpec curve = specOf(PlotKind::GRAPH_3D);
        curve.plot_mode = GraphPlotMode::CURVE;
        curve.line_style = LineStyle::DOTTED;
        CHECK(drawStyleOf(curve).line);
        CHECK(drawStyleOf(curve).line_style == LineStyle::STRAIGHT);
    }
}

/******************************************************************************/
// gnuplot refuses an option of a dataset's style that follows its title once the style has an
// option before it; guards against a scatter plot with a line width that gnuplot cannot read.
TEST_CASE("a point or marker that holds NaN or infinity is left out of a picture", "[plotting]") {
    // Guards against one such value costing the figure: nan and inf are no literals of a ROOT macro
    // or a Python script, and a range or an order that a NaN enters is none
    constexpr double INF = std::numeric_limits<double>::infinity();
    constexpr double QUIET_NAN = std::numeric_limits<double>::quiet_NaN();
    auto const backend = GENERATE(
        PlotBackend::ROOT,
        PlotBackend::GNUPLOT,
        PlotBackend::MATPLOTLIB,
        PlotBackend::OCTAVE
    );
    auto const bad = GENERATE_COPY(QUIET_NAN, -QUIET_NAN, INF, -INF);

    SECTION("a point: the document is that of the other points") {
        auto const [kind, n_columns] = GENERATE(
            std::pair{PlotKind::GRAPH_2D, 2UZ},
            std::pair{PlotKind::GRAPH_2D_ERR, 4UZ},
            std::pair{PlotKind::GRAPH_3D, 3UZ},
            std::pair{PlotKind::GRAPH_4D, 4UZ},
            std::pair{PlotKind::HIST_1D, 1UZ},
            std::pair{PlotKind::HIST_2D, 2UZ}
        );
        bool const histogram = kind == PlotKind::HIST_1D or kind == PlotKind::HIST_2D;
        if(histogram and backend == PlotBackend::GNUPLOT) {
            return; // draws none
        }
        GPlotSpec const spec = histogram ? histogramOf(kind, 5) : specOf(kind, "s");
        auto const row = [n_columns](double first) {
            std::vector<double> values;
            values.reserve(n_columns);
            for(std::size_t c = 0; c < n_columns; ++c) {
                values.push_back(first + (0.5 * static_cast<double>(c * c)));
            }
            return values;
        };
        std::vector<std::vector<double>> const rows{row(3.), row(1.), row(2.), row(5.)};
        for(std::size_t column = 0; column < n_columns; ++column) {
            for(std::size_t at = 0; at <= rows.size(); ++at) {
                auto with_bad = rows;
                auto bad_row = row(4.);
                bad_row[column] = bad;
                with_bad.insert(with_bad.begin() + static_cast<std::ptrdiff_t>(at), bad_row);
                INFO("column " << column << ", row " << at);
                CHECK(
                    render({{.spec = spec, .rows = with_bad}}, backend) ==
                    render({{.spec = spec, .rows = rows}}, backend)
                );
            }
        }
    }

    SECTION("a marker, one whose contour point was not found, say") {
        GPlotSpec without = specOf(PlotKind::GRAPH_2D, "s");
        without.markers = {PlotMarker{.x = 1., .y = 2.}};
        GPlotSpec with = without;
        with.markers.push_back(PlotMarker{.x = 1., .y = bad});
        std::vector<std::vector<double>> const rows{{0., 1.}, {1., 2.}};
        CHECK(
            render({{.spec = with, .rows = rows}}, backend) ==
            render({{.spec = without, .rows = rows}}, backend)
        );
    }

    SECTION("a series sorted by its first column") {
        auto const sorted = [backend](std::vector<double> const &x) {
            GDataLog log("sorted", 1, 1);
            auto const id = log.declareSeries(specOf(PlotKind::GRAPH_2D, "s"));
            log.setSortByFirstColumn(id, true);
            for(double const v : x) {
                log.append(id, v, 0.);
            }
            return log.plot(backend);
        };
        CHECK(sorted({3., bad, 1., 2.}) == sorted({3., 1., 2.}));
    }
}

TEST_CASE("a series that lost its points to NaN is left out of the picture", "[plotting]") {
    // Guards against a script that its tool refuses, or a figure that is not written at all, because
    // no row of a series could be drawn: every value is NaN when a quantity could never be computed
    constexpr double QUIET_NAN = std::numeric_limits<double>::quiet_NaN();
    auto const backend = GENERATE(
        PlotBackend::ROOT,
        PlotBackend::GNUPLOT,
        PlotBackend::MATPLOTLIB,
        PlotBackend::OCTAVE
    );
    GPlotSpec surface = specOf(PlotKind::GRAPH_3D);
    surface.projection = SurfaceProjection::FLOOR;
    auto const [spec, n_columns, n_left] = GENERATE_COPY(
        std::tuple{specOf(PlotKind::GRAPH_2D), 2UZ, 0UZ},
        std::tuple{specOf(PlotKind::GRAPH_2D_ERR), 4UZ, 0UZ},
        std::tuple{specOf(PlotKind::GRAPH_3D), 3UZ, 0UZ},
        std::tuple{surface, 3UZ, 2UZ},
        std::tuple{specOf(PlotKind::GRAPH_4D), 4UZ, 0UZ},
        std::tuple{histogramOf(PlotKind::HIST_1D, 5), 1UZ, 0UZ},
        std::tuple{histogramOf(PlotKind::HIST_2D, 5), 2UZ, 0UZ}
    );
    bool const histogram = spec.kind == PlotKind::HIST_1D or spec.kind == PlotKind::HIST_2D;
    CAPTURE(backend, spec.kind);
    auto const rows = [n = n_columns](std::size_t n_rows, double first) {
        std::vector<std::vector<double>> r;
        r.reserve(n_rows);
        for(std::size_t i = 0; i < n_rows; ++i) {
            r.emplace_back(n, first + static_cast<double>(i));
        }
        return r;
    };
    Series lost{.spec = spec, .rows = rows(4, QUIET_NAN)};
    lost.spec.name = "lost";
    lost.spec.x_label = "the x of the pad";
    // Too few rows for the kind are lost as well
    std::ranges::copy(rows(n_left, 1.), std::back_inserter(lost.rows));

    // Alone in its pad: a frame with the pad's title, which says so
    auto const alone = render({lost}, backend);
    CHECK(alone.contains("no point to draw"));
    CHECK(alone.contains("lost"));
    CHECK(alone.contains("the x of the pad"));
    // The frame's corners are drawn by no backend; ROOT draws no axes without a marker or line
    if(backend == PlotBackend::ROOT) {
        CHECK(alone.contains("->Draw(\"AP\")"));
        CHECK(alone.contains("->SetMarkerColor(0)"));
    }
    CHECK((backend != PlotBackend::GNUPLOT or alone.contains("points pointsize 0")));
    CHECK((backend != PlotBackend::OCTAVE or alone.contains("'Marker', 'none'")));
    CHECK_FALSE(alone.contains("nan"));

    // Before another one: the pad is that of the other one, with the labels of the first
    if(not histogram or backend != PlotBackend::GNUPLOT) {
        Series kept{.spec = spec, .rows = rows(5, 1.)};
        kept.spec.projection.reset(); // an overlay is no surface
        kept.spec.name = "kept";
        auto const with = render({lost, kept}, backend);
        kept.spec.x_label = lost.spec.x_label;
        CHECK(with == render({kept}, backend));
    }
}

TEST_CASE("a series with too few rows for its kind does not cost its neighbours", "[plotting]") {
    // The rule for a series that lost its rows holds for one that never had them, or whose points give
    // no surface. Guards against a figure that its tool refuses, or that is not written at all,
    // because one of its series is empty
    auto const backend = GENERATE(
        PlotBackend::ROOT,
        PlotBackend::GNUPLOT,
        PlotBackend::MATPLOTLIB,
        PlotBackend::OCTAVE
    );
    GPlotSpec projected = specOf(PlotKind::GRAPH_3D, "few");
    projected.projection = SurfaceProjection::FLOOR;
    GPlotSpec surface = specOf(PlotKind::GRAPH_3D, "few");
    surface.drawing_args = "SURF1Z";
    GPlotSpec logarithmic = specOf(PlotKind::GRAPH_2D, "few");
    logarithmic.y_log = true;
    using Rows = std::vector<std::vector<double>>;
    const auto [spec, n_columns, rows] = GENERATE_COPY(
        std::tuple{specOf(PlotKind::GRAPH_2D, "few"), 2UZ, Rows{}},
        std::tuple{logarithmic, 2UZ, Rows{{0., 0.}, {1., 0.}}}, // no place on the axis
        std::tuple{specOf(PlotKind::GRAPH_4D, "few"), 4UZ, Rows{}},
        std::tuple{histogramOf(PlotKind::HIST_1D, 5), 1UZ, Rows{}},
        std::tuple{projected, 3UZ, Rows{{0., 0., 1.}, {1., 1., 2.}}},
        std::tuple{projected, 3UZ, Rows{{0., 0., 1.}, {1., 3., 2.}, {2., 6., 3.}, {3., 9., 5.}}},
        std::tuple{surface, 3UZ, Rows{{0., 1., 1.}, {1., 1., 2.}, {2., 1., 3.}}}
    );
    CAPTURE(backend, spec.kind, rows);
    if(spec.kind == PlotKind::HIST_1D and backend == PlotBackend::GNUPLOT) {
        return; // gnuplot draws no histograms
    }
    const Series few{spec, rows};
    CHECK(render({few}, backend).contains("no point to draw"));

    // Beside a series with rows it is left out, before it and after it
    GPlotSpec kept_spec = specOf(spec.kind, "kept");
    kept_spec.n_bins_x = spec.n_bins_x;
    kept_spec.y_log = spec.y_log;
    const Series kept{
        kept_spec,
        {std::vector<double>(n_columns, 1.), std::vector<double>(n_columns, 2.)}
    };
    CHECK(render({few, kept}, backend) == render({kept}, backend));
    if(not spec.projection.has_value()) { // an overlay is no projected surface
        CHECK(render({kept, few}, backend) == render({kept}, backend));
    }
}

TEST_CASE("the markers of a 2-d pad without a point to draw are drawn", "[plotting]") {
    GPlotSpec spec = specOf(PlotKind::GRAPH_2D, "s");
    spec.markers.push_back(PlotMarker{.x = 3., .y = 4., .label = "the optimum"});
    const auto macro = render({Series{spec, {}}}, PlotBackend::ROOT);
    CHECK(macro.contains("the optimum"));
    CHECK(macro.contains("new TMarker(3, 4, "));
    CHECK_FALSE(macro.contains("no point to draw"));
}

TEST_CASE(
    "every backend draws the points of best w of a 4-d graph that asks for them",
    "[plotting]"
) {
    const std::vector<std::vector<double>>
        rows{{10., 0., 0., 3.}, {11., 0., 1., 1.}, {12., 1., 2., 2.}, {13., 1., 3., 4.}};
    const auto reduced = [&rows](std::vector<std::size_t> const &kept) {
        std::vector<std::vector<double>> r;
        r.reserve(kept.size());
        for(std::size_t const i : kept) {
            r.push_back(rows[i]);
        }
        return r;
    };
    GPlotSpec all = specOf(PlotKind::GRAPH_4D, "s");
    GPlotSpec best = all;
    best.n_best = 2;
    for(auto const backend :
        {PlotBackend::ROOT, PlotBackend::GNUPLOT, PlotBackend::MATPLOTLIB, PlotBackend::OCTAVE}) {
        CAPTURE(backend);
        if(backend == PlotBackend::ROOT) {
            continue; // its markers are scaled by all points, see below
        }
        best.small_w_large_marker = all.small_w_large_marker = true;
        CHECK(render({{best, rows}}, backend) == render({{all, reduced({1, 2})}}, backend));
        best.small_w_large_marker = all.small_w_large_marker = false;
        CHECK(render({{best, rows}}, backend) == render({{all, reduced({3, 0})}}, backend));
    }
    // ROOT: the second best is as large among the two as it is among all
    best.small_w_large_marker = all.small_w_large_marker = true;
    const std::string two = render({{best, rows}}, PlotBackend::ROOT);
    CHECK(occurrences(two, "new TPolyMarker3D(1);") == 2);
    const std::regex second(R"(pm3d__0_1->SetMarkerSize\([^)]*\);)");
    std::smatch of_two;
    REQUIRE(std::regex_search(two, of_two, second));
    CHECK(render({{all, rows}}, PlotBackend::ROOT).contains(of_two.str()));
    // The export keeps every row; its script takes the best of them
    best.small_w_large_marker = false;
    const auto csv = render({{best, rows}}, PlotBackend::CSV);
    CHECK(csv.contains("11,0,1,1"));
    CHECK(textOf(csvManifest(csv).at("matplotlib"))
              .contains("[numpy.argsort(-_data[\"series_0\"][:, 3], kind=\"stable\")[:2]]"));
}

TEST_CASE(
    "a number that a script cannot hold is refused by the name of its setting",
    "[plotting]"
) {
    constexpr double QUIET_NAN = std::numeric_limits<double>::quiet_NaN();
    constexpr double INFINITE = std::numeric_limits<double>::infinity();
    const auto refused = [](const GPlotSpec &spec, std::size_t n_columns, const std::string &name) {
        CAPTURE(name);
        CHECK_THROWS_WITH(
            render({Series{spec, {std::vector<double>(n_columns, 1.)}}}, PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring("\"" + name + "\"")
        );
    };
    for(const auto &[lo, hi] :
        {std::pair{QUIET_NAN, 1.}, std::pair{-INFINITE, INFINITE}, std::pair{10., 0.}}) {
        refused(histogramOf(PlotKind::HIST_1D, 5, std::tuple{lo, hi}), 1, "range_x");
        GPlotSpec map = histogramOf(PlotKind::HIST_2D, 5);
        map.range_y = std::tuple{lo, hi};
        refused(map, 2, "range_y");
        GPlotSpec cloud = specOf(PlotKind::GRAPH_4D);
        cloud.marker_size = std::tuple{lo, hi};
        refused(cloud, 4, "marker_size");
    }
    for(const double size : {QUIET_NAN, INFINITE, -1.}) {
        GPlotSpec graph = specOf(PlotKind::GRAPH_2D);
        graph.markers.push_back(PlotMarker{.x = 1., .y = 1., .size = size});
        refused(graph, 2, "size");
    }
}

TEST_CASE("of a marker of size 0 the label alone is drawn", "[plotting]") {
    GPlotSpec spec = specOf(PlotKind::GRAPH_2D);
    spec.markers.push_back(PlotMarker{.x = 1., .y = 2., .size = 0., .label = "here"});
    const Series s{spec, {{0., 0.}, {3., 3.}}};
    CHECK_FALSE(render({s}, PlotBackend::ROOT).contains("TMarker"));
    CHECK_FALSE(render({s}, PlotBackend::OCTAVE).contains("'MarkerSize', 0"));
    for(auto const backend :
        {PlotBackend::ROOT, PlotBackend::GNUPLOT, PlotBackend::MATPLOTLIB, PlotBackend::OCTAVE}) {
        CHECK(render({s}, backend).contains("here"));
    }
}

TEST_CASE("a text that is no UTF-8 is drawn with question marks", "[plotting]") {
    // Guards against a script or a manifest that its reader refuses as a whole for one byte
    GPlotSpec spec = specOf(
        PlotKind::GRAPH_2D,
        "Gr\xf6\xdf"
        "e"
    ); // Latin-1
    spec.x_label = "Gr\xc3\xb6\xc3\x9f"
                   "e in \xc2\xb5m"; // UTF-8
    spec.y_label = std::string("a\0b", 3);
    spec.pad_title = std::string("cut \xc3");
    spec.markers.push_back(PlotMarker{.x = 0., .y = 0., .label = "\xfc"});
    const Series s{spec, {{0., 0.}, {1., 1.}}};
    const std::string python = padLog({s}, "\xe4").plot(PlotBackend::MATPLOTLIB);
    CHECK(python.contains("\"Gr??e\""));
    CHECK(python.contains("\"" + spec.x_label + "\""));
    CHECK(python.contains("\"a?b\""));
    CHECK(python.contains("\"cut ?\""));
    CHECK(python.contains("suptitle(\"?\")"));
    const auto manifest = csvManifest(render({s}, PlotBackend::CSV));
    CHECK(textOf(manifest.at("series").as_array().at(0).at("name")) == "Gr??e");
}

TEST_CASE("the script of a data export reads the arrays of the series it draws", "[plotting]") {
    // The first series holds no point that can be drawn, so the script begins with the second one.
    // Guards against arrays counted by the series drawn, which gives every later one the data of another
    Series const lost{
        .spec = specOf(PlotKind::GRAPH_2D, "lost"),
        .rows = {{std::numeric_limits<double>::quiet_NaN(), 0.}}
    };
    Series const kept{.spec = specOf(PlotKind::GRAPH_2D, "kept"), .rows = {{0., 1.}, {1., 2.}}};
    auto const csv = logOf("export", 2, 1, {{lost, kept}, {kept}}).plot(PlotBackend::CSV);
    auto const script = textOf(csvManifest(csv).at("matplotlib"));
    CHECK_FALSE(script.contains("series_0"));
    CHECK(script.contains("series_1"));
    CHECK(script.contains("series_2"));
}

TEST_CASE("a data export holds NaN and infinity and its script leaves them out", "[plotting]") {
    Series const s{
        .spec = specOf(PlotKind::GRAPH_2D, "s"),
        .rows = {{0., 1.}, {1., std::numeric_limits<double>::quiet_NaN()}, {2., -3.}}
    };
    auto const csv = render({s}, PlotBackend::CSV);
    CHECK(csv.contains("1,nan"));
    CHECK(textOf(csvManifest(csv).at("matplotlib")).contains("numpy.isfinite"));
}

TEST_CASE("ROOT gives the points of a 4-d graph with equal w one marker size", "[plotting]") {
    // Guards against 0 / 0 as the size, which the macro cannot hold
    for(bool const small_w_large_marker : {true, false}) {
        GPlotSpec spec = specOf(PlotKind::GRAPH_4D, "s");
        spec.small_w_large_marker = small_w_large_marker;
        auto const macro = render(
            {{.spec = spec, .rows = {{0., 0., 0., 7.}, {1., 1., 1., 7.}, {2., 2., 2., 7.}}}},
            PlotBackend::ROOT
        );
        CHECK_FALSE(macro.contains("nan"));
        CHECK(occurrences(macro, "SetMarkerSize(1)") == 2); // the third is drawn as the best
    }
}

/******************************************************************************/

TEST_CASE("gnuplot writes a dataset's title after its style and options", "[plotting]") {
    Series cloud = labelled(decadesGraph(false, false), "cloud");
    cloud.spec.plot_mode = GraphPlotMode::SCATTER;
    cloud.spec.line_width = 2;
    const std::vector<Series> g{cloud, labelled(decadesGraph(false, false), "curve")};
    const std::string s = render(g, PlotBackend::GNUPLOT);
    CHECK(s.contains(R"(with points pointtype 7 linewidth 2 title "cloud")"));
    CHECK(s.contains(R"(with linespoints title "curve")"));
}

/******************************************************************************/
// A series' own line and marker colours reach every backend, its legend sample shows them, and a
// series without them keeps the colour of its place.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- one section per backend; the count comes from the assertion macros
TEST_CASE("A colour of a series' own reaches every backend and the legend", "[plotting][colour]") {
    // An orange curve, and a dark-green curve with violet markers
    const auto pad = [](bool set) {
        Series first = labelled(decadesGraph(false, false), "upper");
        Series second = labelled(decadesGraph(false, false), "lower");
        if(set) {
            first.spec.line_colour = Color::ORANGE;
            second.spec.line_colour = Color::DARK_GREEN;
            second.spec.marker_colour = Color::VIOLET;
        }
        return std::vector<Series>{first, second};
    };

    SECTION("ROOT colours each graph's line and markers, and the legend copies the graphs") {
        const std::string s = render(pad(true), PlotBackend::ROOT);
        CHECK(s.contains("graph_0->SetLineColor(807);\n"));
        CHECK(s.contains("graph_0->SetMarkerColor(807);\n"));
        CHECK(s.contains("graph_0_0->SetLineColor(418);\n"));
        CHECK(s.contains("graph_0_0->SetMarkerColor(882);\n"));
        CHECK(s.contains(R"(legend->AddEntry(graph_0, "upper", "lp");)"));
        CHECK(s.contains(R"(legend->AddEntry(graph_0_0, "lower", "lp");)"));
    }

    SECTION("without colours of their own the graphs keep the colours of their places") {
        const std::string s = render(pad(false), PlotBackend::ROOT);
        CHECK(s.contains("graph_0->SetLineColor(4);\n   graph_0->SetMarkerColor(4);\n"));
        CHECK(s.contains("graph_0_0->SetLineColor(2);\n   graph_0_0->SetMarkerColor(2);\n"));
        auto first = pad(false);
        first.front().spec.line_colour = Color::BROWN;
        const std::string mixed = render(first, PlotBackend::ROOT);
        CHECK(mixed.contains("graph_0->SetLineColor(803);"));
        CHECK(mixed.contains("graph_0_0->SetLineColor(2);"));
    }

    SECTION("a graph alone in its pad takes its own colour, and none without one") {
        Series alone = decadesGraph(false, false);
        CHECK_FALSE(render({alone}, PlotBackend::ROOT).contains("SetLineColor"));
        alone.spec.line_colour = Color::MAGENTA;
        const std::string s = render({alone}, PlotBackend::ROOT);
        CHECK(s.contains("graph_0->SetLineColor(6);"));
        CHECK(s.contains("graph_0->SetMarkerColor(6);"));
    }

    SECTION("gnuplot draws each dataset, and so its key sample, in the line's colour") {
        const std::string s = render(pad(true), PlotBackend::GNUPLOT);
        CHECK(s.contains(R"(with linespoints linecolor rgb "#ff6600" title "upper")"));
        CHECK(s.contains(R"(with linespoints linecolor rgb "#009900" title "lower")"));
        CHECK_FALSE(render(pad(false), PlotBackend::GNUPLOT).contains("linecolor"));
    }

    SECTION("matplotlib draws each line and its markers, and makes their legend samples alike") {
        const std::string s = render(pad(true), PlotBackend::MATPLOTLIB);
        CHECK(s.contains(R"(marker="o", color="#ff6600", label="upper")"));
        CHECK(s.contains(
            R"(marker="o", color="#009900", markerfacecolor="#6600cc", markeredgecolor="#6600cc", label="lower")"
        ));
        // The orange sample takes the colour its series was drawn in; the violet markers are
        // given to the second sample before the legend is built.
        CHECK(s.contains(
            R"(ax.legend(handles=[_legend_sample(_colours[0], "LINE_AND_MARKER", 0, "-"), _sample_1])"
        ));
        CHECK(s.contains(
            "_sample_1 = _legend_sample(_colours[1], \"LINE_AND_MARKER\", 0, \"-\")\n"
            "_sample_1.set_markerfacecolor(\"#6600cc\")\n"
            "_sample_1.set_markeredgecolor(\"#6600cc\")\n"
        ));
        const std::string plain = render(pad(false), PlotBackend::MATPLOTLIB);
        CHECK_FALSE(plain.contains("color=\""));
        CHECK_FALSE(plain.contains("_sample_"));
    }

    SECTION("Octave draws each line and its markers, and its legend samples, in their colours") {
        const std::string s = render(pad(true), PlotBackend::OCTAVE);
        CHECK(s.contains("], '-o', 'Color', [1 0.4 0]);"));
        CHECK(s.contains("], '-o', 'Color', [0 0.6 0], 'MarkerEdgeColor', [0.4 0 0.8]);"));
        CHECK(s.contains("'Marker', 'o', 'Color', cs_{1});"));
        CHECK(s.contains("'Marker', 'o', 'Color', cs_{2}, 'MarkerEdgeColor', [0.4 0 0.8]);"));
        CHECK_FALSE(render(pad(false), PlotBackend::OCTAVE).contains("MarkerEdgeColor"));
    }

    SECTION("the data export names the colours of each series") {
        const auto series =
            csvManifest(padLog(pad(true), "data").plot(PlotBackend::CSV)).at("series").as_array();
        REQUIRE(series.size() == 2);
        CHECK(textOf(series.at(0).at("line_colour")) == "ORANGE");
        CHECK_FALSE(series.at(0).as_object().contains("marker_colour"));
        CHECK(textOf(series.at(1).at("line_colour")) == "DARK_GREEN");
        CHECK(textOf(series.at(1).at("marker_colour")) == "VIOLET");
    }

    SECTION("a scatter plot takes its marker colour in every backend") {
        Series cloud = labelled(decadesGraph(false, false), "cloud");
        cloud.spec.plot_mode = GraphPlotMode::SCATTER;
        cloud.spec.marker_colour = Color::CYAN;
        const std::vector<Series> g{cloud, labelled(decadesGraph(false, false), "curve")};
        const std::string root = render(g, PlotBackend::ROOT);
        CHECK(root.contains("graph_0->SetLineColor(4);")); // no line drawn: its place's colour
        CHECK(root.contains("graph_0->SetMarkerColor(7);"));
        CHECK(render(g, PlotBackend::GNUPLOT)
                  .contains(R"(with points pointtype 7 linecolor rgb "#00ffff" title "cloud")"));
        CHECK(render(g, PlotBackend::MATPLOTLIB)
                  .contains(R"(linestyle="none", color="#00ffff", label="cloud")"));
        CHECK(render(g, PlotBackend::OCTAVE).contains("], 'o', 'Color', [0 1 1]);"));
    }

    SECTION("a graph with errors draws its line and its error bars in its colour") {
        GPlotSpec spec = specOf(PlotKind::GRAPH_2D_ERR);
        spec.line_colour = Color::RED;
        const std::vector<Series> g{Series{spec, {{1., 0.1, 2., 0.2}, {2., 0.1, 3., 0.2}}}};
        CHECK(render(g, PlotBackend::ROOT).contains("graph__0->SetLineColor(2);"));
        CHECK(render(g, PlotBackend::GNUPLOT)
                  .contains(R"(with xyerrorlines linecolor rgb "#ff0000" notitle)"));
        CHECK(render(g, PlotBackend::MATPLOTLIB).contains(R"(fmt="-o", color="#ff0000", label=)"));
        CHECK(render(g, PlotBackend::OCTAVE).contains("], '-o', 'Color', [1 0 0]);"));
    }

    SECTION("a 1-d function draws its line in its colour") {
        GPlotSpec f = specOf(PlotKind::FUNCTION_1D);
        f.function = "x*x";
        f.range_x = std::make_tuple(-1., 1.);
        CHECK_FALSE(render({Series{f, {}}}, PlotBackend::ROOT).contains("SetLineColor"));
        f.line_colour = Color::BROWN;
        CHECK(render({Series{f, {}}}, PlotBackend::ROOT).contains("func1D_0->SetLineColor(803);"));
    }

    SECTION("the colours travel through a GPlotSpec and its JSON") {
        const GPlotSpec spec = pad(true).back().spec;
        CHECK(spec.toJson().contains("\"line_colour\": \"DARK_GREEN\""));
        CHECK(spec.toJson().contains("\"marker_colour\": \"VIOLET\""));
        CHECK_FALSE(pad(false).back().spec.toJson().contains("colour"));
        CHECK(drawStyleOf(spec).marker_colour == Color::VIOLET);
        CHECK(drawStyleOf(pad(true).front().spec).marker_colour == Color::ORANGE);
    }

    SECTION("a 3-d path takes its colours in every backend") {
        GPlotSpec path = specOf(PlotKind::GRAPH_3D);
        path.name = "path";
        path.plot_mode = GraphPlotMode::CURVE;
        const auto drawn = [&path](PlotBackend backend) {
            const std::vector<std::vector<double>> rows{{1., 2., 3.}, {2., 3., 4.}, {3., 5., 4.}};
            GPlotSpec cloud = specOf(PlotKind::GRAPH_3D);
            cloud.name = "cloud";
            return render({Series{cloud, rows}, Series{path, rows}}, backend);
        };
        // Without colours of its own: ROOT's black line, the markers in the colour of its place
        const std::string plain = drawn(PlotBackend::ROOT);
        CHECK(plain.contains("lines_graph__0_0->SetLineWidth(3);\n"));
        CHECK_FALSE(plain.contains("lines_graph__0_0->SetLineColor"));

        path.line_colour = Color::BLACK; // the markers follow the line
        const std::string root = drawn(PlotBackend::ROOT);
        CHECK(root.contains("lines_graph__0_0->SetLineColor(1);\n"));
        CHECK(root.contains("graph__0_0->SetMarkerColor(1);\n"));
        CHECK_FALSE(root.contains("graph__0->SetMarkerColor(1);\n"));

        path.line_colour = Color::BROWN;
        path.marker_colour = Color::VIOLET;
        const std::string both = drawn(PlotBackend::ROOT);
        CHECK(both.contains("lines_graph__0_0->SetLineColor(803);\n"));
        CHECK(both.contains("graph__0_0->SetMarkerColor(882);\n"));
        // The legend's sample is copied from the drawn objects
        CHECK(both.contains("SetLineColor(lines_graph__0_0->GetLineColor());"));

        CHECK(drawn(PlotBackend::GNUPLOT).contains("linecolor rgb"));
        CHECK(drawn(PlotBackend::MATPLOTLIB).contains(R"(markerfacecolor="#6600cc")"));
        CHECK(drawn(PlotBackend::OCTAVE).contains("'MarkerEdgeColor', [0.4 0 0.8]"));
    }

    SECTION("a kind without a line of its own refuses the colours, naming them") {
        GPlotSpec histogram = histogramOf(PlotKind::HIST_1D, 4);
        histogram.line_colour = Color::RED;
        CHECK_THROWS_WITH(
            render({Series{histogram, {{1.}, {2.}}}}, PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring("\"line_colour\"")
        );
        GPlotSpec points = specOf(PlotKind::GRAPH_4D);
        points.marker_colour = Color::RED;
        CHECK_THROWS_WITH(
            render({Series{points, {{1., 2., 3., 4.}, {2., 3., 4., 5.}}}}, PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring("\"marker_colour\"")
        );
    }

    SECTION("every colour has a name and a colour of its own in the script backends") {
        std::vector<std::string> hexes;
        for(const auto &[colour, name] : gem_enum_names(Color{})) {
            CHECK(Gem::Common::enumName(colour) == name);
            GPlotSpec s = specOf(PlotKind::GRAPH_2D);
            s.line_colour = colour;
            const std::string script =
                render({Series{s, {{1., 2.}, {2., 3.}}}}, PlotBackend::GNUPLOT);
            const std::string prefix = "linecolor rgb \"";
            const auto at = script.find(prefix);
            REQUIRE(at != std::string::npos);
            hexes.push_back(script.substr(at + prefix.size(), 7));
        }
        // guards against a colour that the script backends draw as another one
        std::ranges::sort(hexes);
        CHECK(std::ranges::adjacent_find(hexes) == hexes.end());
    }
}

/******************************************************************************/
// A legend outside the frame: every backend puts it right of the frame, which makes room for it.
TEST_CASE("A legend can lie outside the frame at its right", "[plotting][legend]") {
    GPlotSpec first = specOf(PlotKind::GRAPH_2D, "first");
    first.legend = LegendPosition::OUTSIDE_RIGHT;
    const std::vector<Series> pad{
        Series{first, {{1., 2.}, {2., 3.}}},
        Series{specOf(PlotKind::GRAPH_2D, "second"), {{1., 3.}, {2., 4.}}}
    };

    SECTION("ROOT narrows the frame and puts the legend beside it") {
        const std::string s = render(pad, PlotBackend::ROOT);
        const auto [x1, y1, x2, y2] = legendBox(LegendPosition::OUTSIDE_RIGHT, 2);
        CHECK(x1 > 0.6);
        CHECK(x2 <= 1.);
        CHECK(y2 == 0.9);
        CHECK(s.contains("TLegend *legend = new TLegend(0.66, 0.74, 0.98, 0.9);"));
        CHECK(s.contains("gPad->SetRightMargin(0.36); // the frame ends left of the legend"));
        // A long label widens the box towards the frame, which the margin follows
        CHECK(s.contains("legend->SetX1(TMath::Min(x1, TMath::Max(0.5, x2 - width)));"));
        CHECK(s.contains("gPad->SetRightMargin(1. - legend->GetX1() + 0.02);"));
        CHECK(drawnBeforeLegend(s));
    }

    SECTION("a legend inside the frame leaves the frame as it is") {
        GPlotSpec corner = first;
        corner.legend = LegendPosition::TOP_RIGHT;
        const std::vector<Series> inside{
            Series{corner, {{1., 2.}, {2., 3.}}},
            Series{specOf(PlotKind::GRAPH_2D, "second"), {{1., 3.}, {2., 4.}}}
        };
        CHECK_FALSE(render(inside, PlotBackend::ROOT).contains("SetRightMargin"));
    }

    SECTION("the script backends put it outside in their own words") {
        CHECK(render(pad, PlotBackend::GNUPLOT).contains("set key outside right top"));
        CHECK(render(pad, PlotBackend::MATPLOTLIB)
                  .contains(R"(loc="upper left", bbox_to_anchor=(1.02, 1.0), borderaxespad=0.0))"));
        CHECK(render(pad, PlotBackend::OCTAVE).contains("legend('location', 'northeastoutside');"));
    }

    SECTION("the place travels through the spec's JSON") {
        CHECK(first.toJson().contains("\"legend\": \"OUTSIDE_RIGHT\""));
    }
}

/******************************************************************************/
// A 4-d graph reaches the script backends as points whose colour is the fourth value.
TEST_CASE(
    "gnuplot and matplotlib colour the points of a 4-d graph by the fourth value",
    "[plotting]"
) {
    const std::vector<Series> g{
        Series{specOf(PlotKind::GRAPH_4D, "a cloud"), {{1., 2., 3., 4.}, {5., 6., 7., 8.}}}
    };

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
// Every backend that places a legend names the corner the spec asked for in its own words.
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
        GPlotSpec first = specOf(PlotKind::GRAPH_2D, "first");
        first.legend = corner.position;
        const std::vector<Series> pad{
            Series{first, {{1., 2.}, {2., 3.}}},
            Series{specOf(PlotKind::GRAPH_2D, "second"), {{1., 3.}, {2., 4.}}}
        };

        CHECK(render(pad, PlotBackend::GNUPLOT).contains(corner.gnuplot));
        CHECK(render(pad, PlotBackend::MATPLOTLIB).contains(corner.matplotlib));
        CHECK(render(pad, PlotBackend::OCTAVE).contains(corner.octave));
    }
}

/******************************************************************************/
// The ROOT backend refuses what it cannot draw, naming the cause, instead of writing a macro that
// ROOT then rejects.
TEST_CASE("the ROOT backend refuses an empty function range", "[plotting]") {
    SECTION("a function whose lower boundary is not below its upper boundary") {
        GPlotSpec f = specOf(PlotKind::FUNCTION_1D);
        f.function = "x";
        f.range_x = std::make_tuple(1., 1.);
        CHECK_THROWS_WITH(
            render({Series{f, {}}}, PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring("lower boundary")
        );
    }

    SECTION("a function without a formula") {
        GPlotSpec f = specOf(PlotKind::FUNCTION_1D);
        f.range_x = std::make_tuple(0., 1.);
        CHECK_THROWS_WITH(
            render({Series{f, {}}}, PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring("needs its formula")
        );
    }
}

/******************************************************************************/
// A pad grid has room for a fixed number of plots; the script backends leave out the rest.
TEST_CASE("series beyond the pad grid are left out of a gnuplot script", "[plotting]") {
    const std::string s = logOf(
                              "one pad only",
                              1,
                              1,
                              {{Series{specOf(PlotKind::GRAPH_2D), {{11., 12.}}}},
                               {Series{specOf(PlotKind::GRAPH_2D), {{21., 22.}}}}}
    ).plot(PlotBackend::GNUPLOT);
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
    CHECK_THROWS_WITH(
        log.setSortByFirstColumn(7, true),
        Catch::Matchers::ContainsSubstring("out of range")
    );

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
// The canvas and the print command of a data log read back as they were set.
TEST_CASE("a data log reports the canvas it was given", "[plotting]") {
    GDataLog log("canvas", 2, 3);
    CHECK(log.canvasLabel() == "canvas");
    CHECK(log.padColumns() == 2);
    CHECK(log.padRows() == 3);
    CHECK(log.canvasDimensions() == std::tuple<std::uint32_t, std::uint32_t>(1024, 768));
    log.setCanvasDimensions(640, 480);
    CHECK(log.canvasDimensions() == std::tuple<std::uint32_t, std::uint32_t>(640, 480));

    CHECK_FALSE(log.addPrintCommand());
    log.setAddPrintCommand(true);
    CHECK(log.addPrintCommand());
    log.setAddPrintCommand(false);
    CHECK_FALSE(log.addPrintCommand());
}

/******************************************************************************/
// A function takes no rows; the marker sizes of a 4-d graph must be non-negative and ordered. A log
// that holds such a series refuses to be drawn.
TEST_CASE("a plot refuses settings and rows its kind cannot take", "[plotting]") {
    GPlotSpec f = specOf(PlotKind::FUNCTION_1D, "f");
    f.function = "x";
    f.range_x = std::make_tuple(0., 1.);
    CHECK_THROWS_WITH(
        render({Series{f, {{1.}}}}, PlotBackend::ROOT),
        Catch::Matchers::ContainsSubstring("has no rows")
    );

    const std::vector<std::vector<double>> rows{{0., 0., 0., 1.}, {1., 1., 1., 2.}};
    GPlotSpec cloud = specOf(PlotKind::GRAPH_4D);
    cloud.marker_size = std::make_tuple(-1., 1.);
    CHECK_THROWS_WITH(
        render({Series{cloud, rows}}, PlotBackend::ROOT),
        Catch::Matchers::ContainsSubstring("need 0 <= minimum <= maximum")
    );
    cloud.marker_size = std::make_tuple(2., 1.);
    CHECK_THROWS_WITH(
        render({Series{cloud, rows}}, PlotBackend::ROOT),
        Catch::Matchers::ContainsSubstring("need 0 <= minimum <= maximum")
    );
    cloud.marker_size = std::make_tuple(2., 3.);
    CHECK_NOTHROW(render({Series{cloud, rows}}, PlotBackend::ROOT));
}

/******************************************************************************/
// A histogram with a fixed range is binned over that range by every backend, as ROOT bins it;
// guards against the script backends binning from the smallest to the largest sample instead.
TEST_CASE("every backend bins a histogram over its fixed range", "[plotting]") {
    const std::vector<Series> h1{
        Series{histogramOf(PlotKind::HIST_1D, 8, std::make_tuple(-4.0, 4.0)), {{0.5}, {1.5}}}
    };
    GPlotSpec h2_spec = histogramOf(PlotKind::HIST_2D, 5, std::make_tuple(-2.0, 2.0));
    h2_spec.n_bins_y = 3;
    h2_spec.range_y = std::make_tuple(0.0, 6.0);
    const std::vector<Series> h2{Series{h2_spec, {{0.25, 0.5}, {0.75, 1.5}}}};
    // Auto-ranged along y: only x carries a range
    GPlotSpec h2x_spec = h2_spec;
    h2x_spec.range_y = std::make_tuple(1.0, 1.0);
    const std::vector<Series> h2x{Series{h2x_spec, {{0.25, 0.5}, {0.75, 1.5}}}};
    const std::vector<Series> h1a{Series{histogramOf(PlotKind::HIST_1D, 8), {{0.5}, {1.5}}}};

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
    CHECK(render(h2x, PlotBackend::OCTAVE).contains("ey_ = linspace(0.5, 1.5, nby_ + 1)"));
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
// ROOT counts a value on the upper edge of a range as beyond it, the other backends into the last bin:
// the macro fills such a value into the middle of that bin. Guards against a histogram of 0..10 over
// (0, 10) whose largest values are missing.
TEST_CASE("ROOT counts a value on the upper edge of a fixed range", "[plotting]") {
    const std::tuple range{0., 10.};
    const auto macro = [](const GPlotSpec &spec, const std::vector<std::vector<double>> &rows) {
        return render({Series{spec, rows}}, PlotBackend::ROOT);
    };
    const std::string reals =
        macro(histogramOf(PlotKind::HIST_1D, 5, range), {{0.}, {10.}, {10.5}});
    CHECK(reals.contains("histD_0->Fill(0.0000000000000000);"));
    CHECK(reals.contains("histD_0->Fill(9.0000000000000000);"));
    CHECK(reals.contains("histD_0->Fill(10.500000000000000);")); // beyond the range as before
    CHECK(macro(histogramOf(PlotKind::HIST_1I, 10, range), {{3.}, {10.}})
              .contains("histI_0->Fill(9.5);"));
    GPlotSpec map = histogramOf(PlotKind::HIST_2D, 5, range);
    map.n_bins_y = 2;
    map.range_y = std::tuple{0., 4.};
    CHECK(
        macro(map, {{1., 4.}, {10., 1.}}).contains("Fill(1.0000000000000000, 3.0000000000000000)")
    );
    CHECK(
        macro(map, {{1., 4.}, {10., 1.}}).contains("Fill(9.0000000000000000, 1.0000000000000000)")
    );
    // A range from the data ends above the largest value
    CHECK(
        macro(histogramOf(PlotKind::HIST_1D, 5), {{0.}, {10.}}).contains("Fill(10.000000000000000)")
    );
}

TEST_CASE("Octave shows the bin of a 2-d histogram of equal values", "[plotting]") {
    const std::string octave = render(
        {Series{histogramOf(PlotKind::HIST_2D, 10), {{3., 7.}, {3., 7.}}}},
        PlotBackend::OCTAVE
    );
    CHECK(octave.contains("ex_ = linspace(2.5, 3.5, "));
    CHECK(octave.contains("ey_ = linspace(6.5, 7.5, "));
}

/******************************************************************************/
TEST_CASE("a semicolon in a title does not become ROOT's axis title", "[plotting]") {
    // ROOT reads "a;b" as a title and the title of the x axis
    GPlotSpec spec = specOf(PlotKind::GRAPH_2D, "loss; train #; test");
    spec.x_label = "steps; all";
    const Series s{spec, {{0., 0.}, {1., 1.}}};
    const std::string graph = render({s}, PlotBackend::ROOT);
    CHECK(graph.contains("graph_0->SetTitle(\"loss#; train #; test\");"));
    CHECK(graph.contains("GetXaxis()->SetTitle(\"steps; all\");")); // read as it is
    spec.pad_title = "a;b";
    CHECK(render({Series{spec, s.rows}}, PlotBackend::ROOT).contains("n->SetTitle(\"a#;b\");"));
}

TEST_CASE("ROOT gets the letters of Latin-1 as it reads them", "[plotting]") {
    const std::string macro = render(
        {Series{
            specOf(
                PlotKind::GRAPH_2D,
                "Gr\xc3\xb6\xc3\x9f"
                "e 5 \xc2\xb5m"
            ),
            {{0., 0.}}
        }},
        PlotBackend::ROOT
    );
    CHECK(macro.contains(R"("Gr\366\337e 5 \265m")"));
}

TEST_CASE("a whole number beyond 64 bits is a floating-point number in a script", "[plotting]") {
    // Python reads 12345678901234567168 as an integer that numpy has no type for
    const Series large{histogramOf(PlotKind::HIST_1D, 5), {{1.2345678901234567e19}, {-3e19}, {4.}}};
    CHECK(render({large}, PlotBackend::MATPLOTLIB).contains("[12345678901234567168.0, -3e+19, 4]"));
}

TEST_CASE("Octave draws the errors in x", "[plotting]") {
    const std::string octave = render(
        {Series{specOf(PlotKind::GRAPH_2D_ERR), {{1., 0.5, 7., 0.25}, {2., 0.125, 8., 0.75}}}},
        PlotBackend::OCTAVE
    );
    CHECK(octave.contains("x_ = [1, 2]; dx_ = [0.5, 0.125]; y_ = [7, 8];"));
    CHECK(octave.contains("plot([x_ - dx_; x_ + dx_], [y_; y_], '-', 'Color', c_);"));
}

/******************************************************************************/
// The CSV manifest holds the canvas title and a series' name as JSON strings, so that a reader gets
// back a name holding a quote, a backslash or text that looks like a key=value pair.
TEST_CASE("the manifest holds names as JSON strings that a reader gets back", "[plotting]") {
    const std::string s =
        padLog(
            {Series{specOf(PlotKind::GRAPH_2D, R"(fit "A" pad=3 of \5)"), {{1.0, 2.0}}}},
            R"(a "canvas" c_x_div=7)"
        )
            .plot(PlotBackend::CSV);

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
    CHECK(
        firstSeriesOf(
            render(
                {Series{histogramOf(PlotKind::HIST_1D, 7, std::make_tuple(0.0, 1.0)), {{0.5}}}},
                PlotBackend::CSV
            )
        )
            .at("n_bins_x")
            .to_number<int>() == 7
    );
    GPlotSpec h2 = histogramOf(PlotKind::HIST_2D, 5, std::make_tuple(0.0, 1.0));
    h2.n_bins_y = 3;
    h2.range_y = std::make_tuple(0.0, 1.0);
    const auto h2_series = firstSeriesOf(render({Series{h2, {{0.25, 0.5}}}}, PlotBackend::CSV));
    CHECK(h2_series.at("n_bins_x").to_number<int>() == 5);
    CHECK(h2_series.at("n_bins_y").to_number<int>() == 3);
    // A graph has no bins
    CHECK_FALSE(
        firstSeriesOf(render({Series{specOf(PlotKind::GRAPH_2D), {{1.0, 2.0}}}}, PlotBackend::CSV))
            .contains("n_bins_x")
    );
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
TEST_CASE("the CSV export quotes a column name that holds a comma or a quote", "[plotting]") {
    GDataLog log("names", 1, 1);
    GPlotSpec spec(PlotKind::GRAPH_2D);
    spec.columns = {"time, in s", R"(the "y")"};
    log.append(log.declareSeries(spec), 1., 2.);
    // Unquoted, the first name would read as two columns and the second as broken quoting
    CHECK_THAT(
        log.plot(PlotBackend::CSV),
        Catch::Matchers::ContainsSubstring("\n\"time, in s\",\"the \"\"y\"\"\"\n1,2\n")
    );
    // An only column without a name would leave a blank line, which ends a section
    GPlotSpec unnamed(PlotKind::HIST_1D);
    unnamed.columns = {""};
    CHECK(render({Series{unnamed, {{1.}}}}, PlotBackend::CSV).ends_with("\n\"\"\n1\n"));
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
// A marker with a legend label is an entry of the pad's legend after the series, and the sample is
// the marker itself, in its shape, size and colour.
TEST_CASE("a marker's legend label reaches the legend of every backend", "[plotting]") {
    GPlotSpec first = specOf(PlotKind::GRAPH_2D, "first");
    first.markers = {
        PlotMarker{.x = 1., .y = 2.}, // not in the legend
        PlotMarker{
            .x = 3.,
            .y = 4.,
            .shape = Marker::CLOSED_STAR,
            .colour = Color::RED,
            .size = 3.,
            .legend_label = "the star"
        }
    };
    const std::vector<std::vector<double>> rows{{0., 1.}, {4., 5.}};
    const std::vector<Series> alone{{.spec = first, .rows = rows}};
    std::vector<Series> two = alone;
    two.push_back({.spec = specOf(PlotKind::GRAPH_2D, "second"), .rows = rows});

    SECTION("ROOT") {
        const std::string s = render(two, PlotBackend::ROOT);
        const auto second = s.find(R"(, "second", "lp");)");
        const auto star = s.find(R"(legend->AddEntry(marker_0_1, "the star", "p");)");
        REQUIRE(second != std::string::npos);
        REQUIRE(star != std::string::npos);
        CHECK(second < star);
        CHECK(s.find("marker_0_1->SetMarkerSize(3);") < star);
        CHECK_FALSE(s.contains("AddEntry(marker_0_0"));
        CHECK_FALSE(s.contains("marker_0_1->SetName(")); // a TMarker has none
    }

    SECTION("gnuplot") {
        const std::string s = render(two, PlotBackend::GNUPLOT);
        CHECK(s.contains(R"(pointsize 3 linecolor rgb "#ff0000" title "the star")"));
        CHECK(s.contains(R"(pointsize 1 linecolor rgb "#000000" notitle)"));
    }

    SECTION("matplotlib") {
        const std::string s = render(two, PlotBackend::MATPLOTLIB);
        CHECK(s.contains("_marker_1, = ax.plot([3], [4], marker=\"*\", markersize=18"));
        CHECK_FALSE(s.contains("_marker_0"));
        CHECK(s.contains(R"(, _marker_1], labels=["first", "second", "the star"])"));
    }

    SECTION("Octave") {
        const std::string s = render(two, PlotBackend::OCTAVE);
        CHECK(s.contains("m_1_ = plot(3, 4, "));
        CHECK(s.contains("s_(end + 1) = m_1_;"));
        CHECK(s.contains("legend(s_, {'first', 'second', 'the star'});"));
    }

    SECTION("the data export") {
        const auto manifest = csvManifest(render(two, PlotBackend::CSV));
        const auto &series = manifest.at("series").as_array();
        const auto &markers = series.at(0).as_object().at("markers").as_array();
        CHECK_FALSE(markers.at(0).as_object().contains("legend_label"));
        CHECK(textOf(markers.at(1).as_object().at("legend_label")) == "the star");
        CHECK(textOf(series.at(0).as_object().at("legend_sample")) == "LINE_AND_MARKER");
    }

    SECTION("a single series is the pad's title; the legend lists the marker alone") {
        const std::string root = render(alone, PlotBackend::ROOT);
        CHECK(root.contains(R"(legend->AddEntry(marker_0_1, "the star", "p");)"));
        CHECK_FALSE(root.contains("legend->AddEntry(graph"));
        CHECK(render(alone, PlotBackend::MATPLOTLIB)
                  .contains(R"(ax.legend(handles=[_marker_1], labels=["the star"])"));
    }

    SECTION("the entry still names its marker when one before it cannot be drawn") {
        auto lost = two;
        lost.front().spec.markers.front().x = std::numeric_limits<double>::quiet_NaN();
        CHECK(render(lost, PlotBackend::ROOT)
                  .contains(R"(legend->AddEntry(marker_0_0, "the star", "p");)"));
        lost.front().spec.markers.back().y = std::numeric_limits<double>::quiet_NaN();
        CHECK_FALSE(render(lost, PlotBackend::ROOT).contains("the star"));
    }

    SECTION("a pad without a point to draw keeps the place of its legend") {
        auto empty = alone;
        empty.front().spec.legend = LegendPosition::OUTSIDE_RIGHT;
        const std::string outside = "bbox_to_anchor";
        REQUIRE(render(empty, PlotBackend::MATPLOTLIB).contains(outside));
        empty.front().rows.clear();
        const std::string s = render(empty, PlotBackend::MATPLOTLIB);
        CHECK(s.contains(R"(labels=["the star"])"));
        CHECK(s.contains(outside));
    }

    SECTION("on a 3-d pad") {
        GPlotSpec space = specOf(PlotKind::GRAPH_3D, "space");
        space.markers = {
            PlotMarker{.x = 1., .y = 2., .z = 3., .size = 2., .legend_label = "the top"}
        };
        const std::vector<Series> pad{{.spec = space, .rows = {{0., 0., 0.}, {1., 2., 3.}}}};
        CHECK(render(pad, PlotBackend::ROOT)
                  .contains(R"(legend->AddEntry(marker_0_0, "the top", "p");)"));
        CHECK(render(pad, PlotBackend::GNUPLOT).contains(R"( title "the top")"));
        const std::string python = render(pad, PlotBackend::MATPLOTLIB);
        CHECK(python.contains("_marker_0, = ax.plot([1], [2], [3], "));
        CHECK(python.contains(R"(ax.legend(handles=[_marker_0], labels=["the top"])"));
        const std::string octave = render(pad, PlotBackend::OCTAVE);
        CHECK(octave.contains("m_0_ = plot3(1, 2, 3, "));
        CHECK(octave.contains("s_(end + 1) = m_0_;"));
    }

    SECTION("a marker without a shape has no sample to show and is refused") {
        auto bare = alone;
        bare.front().spec.markers.back().size = 0.;
        CHECK_THROWS_WITH(
            render(bare, PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring(
                "marker 1 of series \"first\" has a legend label, but no shape"
            )
        );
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
// A spec says only what it changes; the defaults of its kind fill the rest. A setting its kind does
// not use, 0 bins and column names of the wrong number are refused, naming the series and the
// setting.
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

    SECTION("a 2-d histogram keeps ROOT's own drawing unless its spec names one") {
        GPlotSpec h(PlotKind::HIST_2D);
        h.name = "h2";
        CHECK_THAT(
            one(h, {0.5, 0.5}).plot(PlotBackend::CSV),
            Catch::Matchers::ContainsSubstring(R"("drawing_args":"")")
        );
    }

    SECTION("the settings of another kind are refused, naming the setting") {
        const auto refused =
            [&](const GPlotSpec &spec, std::vector<double> row, const std::string &what) {
                CHECK_THROWS_WITH(
                    one(spec, std::move(row)).plot(PlotBackend::ROOT),
                    Catch::Matchers::ContainsSubstring(what)
                );
            };
        GPlotSpec curve(PlotKind::GRAPH_2D);
        curve.name = "curve";
        curve.projection = SurfaceProjection::FLOOR;
        refused(
            curve,
            {0., 0.},
            R"(series "curve" of kind "GRAPH_2D" sets "projection", which a plot of its kind does )"
            "not use"
        );
        GPlotSpec fixed(PlotKind::GRAPH_2D);
        fixed.range_x = std::make_tuple(0., 1.);
        refused(fixed, {0., 0.}, R"(sets "range_x")");
        GPlotSpec flat(PlotKind::GRAPH_2D);
        flat.floor_shadow = true;
        refused(flat, {0., 0.}, R"(sets "floor_shadow")");
        GPlotSpec best(PlotKind::GRAPH_2D);
        best.n_best = 3;
        refused(best, {0., 0.}, R"(sets "n_best")");
        GPlotSpec cloud(PlotKind::GRAPH_3D);
        cloud.arrows = true;
        refused(cloud, {0., 0., 0.}, R"(of kind "GRAPH_3D" sets "arrows")");
        GPlotSpec counts(PlotKind::HIST_1D);
        counts.plot_mode = GraphPlotMode::CURVE;
        refused(counts, {0.}, R"(of kind "HIST_1D" sets "plot_mode")");
    }

    SECTION("column names of a number the kind does not have are refused") {
        GPlotSpec curve(PlotKind::GRAPH_2D);
        curve.name = "curve";
        curve.columns = {"t", "v", "w"};
        CHECK_THROWS_WITH(
            one(curve, {0., 0.}).plot(PlotBackend::CSV),
            Catch::Matchers::ContainsSubstring(
                R"(series "curve" names 3 columns, a plot of kind "GRAPH_2D" has 2)"
            )
        );
        curve.columns = {"t", "v"};
        CHECK_THAT(
            one(curve, {0., 0.}).plot(PlotBackend::CSV),
            Catch::Matchers::ContainsSubstring("t,v")
        );
    }

    SECTION("a 2-d histogram with a fixed range along one axis alone takes it in every backend") {
        GPlotSpec h(PlotKind::HIST_2D);
        h.name = "h2";
        h.n_bins_x = 4;
        h.n_bins_y = 2;
        h.range_x = std::make_tuple(-3., 3.);
        const GDataLog log = one(h, {0.5, 0.5});
        CHECK_THAT(log.plot(PlotBackend::ROOT), Catch::Matchers::ContainsSubstring("4, -3, 3,2, "));
        CHECK_THAT(
            log.plot(PlotBackend::MATPLOTLIB),
            Catch::Matchers::ContainsSubstring("range=[(-3, 3), None]")
        );
        const auto series = firstSeriesOf(log.plot(PlotBackend::CSV));
        CHECK(series.at("range_x").as_array() == boost::json::array{-3., 3.});
        CHECK_FALSE(series.contains("range_y"));
    }

    SECTION("0 bins are refused, also in a projection") {
        GPlotSpec h(PlotKind::HIST_1D);
        h.name = "h";
        h.n_bins_x = 0;
        CHECK_THROWS_WITH(
            one(h, {0.5}).plot(PlotBackend::MATPLOTLIB),
            Catch::Matchers::ContainsSubstring(R"(series "h" sets "n_bins_x" to 0)")
        );
        GDataLog log("defaults", 1, 1);
        GPlotSpec curve(PlotKind::GRAPH_2D);
        curve.name = "curve";
        const auto id = log.declareSeries(curve);
        log.append(id, std::vector<double>{0., 1.});
        static_cast<void>(log.declareProjection(id, 1, 0));
        CHECK_THROWS_WITH(
            log.plot(PlotBackend::MATPLOTLIB),
            Catch::Matchers::ContainsSubstring(
                R"(series "curve / y-projection" sets "n_bins_x" to 0)"
            )
        );
    }

    SECTION("a row of the wrong size is refused, naming its series") {
        GPlotSpec curve(PlotKind::GRAPH_2D);
        curve.name = "curve";
        CHECK_THROWS_WITH(
            one(curve, {0., 1., 2.}).plot(PlotBackend::ROOT),
            Catch::Matchers::ContainsSubstring(
                R"(series "curve" holds a row of 3 values, its kind has 2 columns)"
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

    // The manifest names the function too; it has no section in the CSV and an empty array in the
    // .npz
    const std::string csv = log.plot(PlotBackend::CSV);
    const auto manifest = csvManifest(csv);
    const auto &series = manifest.at("series").as_array();
    REQUIRE(series.size() == 2);
    CHECK(textOf(series.at(1).as_object().at("name")) == "a function");
    CHECK(textOf(series.at(1).as_object().at("kind")) == "FUNCTION_1D");
    CHECK(csv.ends_with("\nx,y\n0,1\n"));
    const std::string npz = log.plot(PlotBackend::NPZ);
    CHECK(npz.contains("series_1.npy"));
    CHECK(npz.contains("'shape': (0, 0)"));
    CHECK_FALSE(manifest.contains("matplotlib"));
    CHECK(textOf(manifest.at("matplotlib_refused")).contains("does not support"));
}

/******************************************************************************/
// Whole scripts, compared with stored ones that were read line by line: a histogram with an exchanged
// range or bin count, or a pad drawn into another one's place, still makes a script that runs.
TEST_CASE("the ROOT script of the three kinds of histogram", "[plotting][stored]") {
    GPlotSpec widths = histogramOf(PlotKind::HIST_1D, 4, std::make_tuple(0., 2.));
    widths.name = "widths";
    widths.x_label = "width";
    widths.y_label = "count";
    GPlotSpec numbers = histogramOf(PlotKind::HIST_1I, 3, std::make_tuple(0., 3.));
    numbers.name = "numbers";
    GPlotSpec pairs = histogramOf(PlotKind::HIST_2D, 2, std::make_tuple(0., 1.));
    pairs.name = "pairs";
    pairs.x_label = "left";
    pairs.y_label = "right";
    pairs.n_bins_y = 5;
    pairs.range_y = std::make_tuple(-1., 1.5);
    const std::vector<std::vector<Series>> pads{
        {Series{widths, {{0.5}, {1.25}}}},
        {Series{numbers, {{1.}}}},
        {Series{pairs, {{0.25, 0.75}}}}
    };
    const std::string script = logOf("hists", 1, 3, pads).plot(PlotBackend::ROOT);
    CHECK(script.contains("graphPad->Divide(1,3);"));
    // What follows the canvas: the declarations, the data and the pads
    const auto start = script.find("   //===================  Header Section");
    REQUIRE(start != std::string::npos);
    CHECK(
        script.substr(start) == R"root(   //===================  Header Section ====================

   // Header data for the primary series
   TH1D *histD_0 = new TH1D("histD_0", "histD_0",4, 0, 2);


   // Header data for the primary series
   TH1I *histI_1 = new TH1I("histI_1", "histI_1",3, 0, 3);


   // Header data for the primary series
   TH2D *hist2D_2 = new TH2D("hist2D_2", "hist2D_2",2, 0, 1,5, -1, 1.5);


   //===================  Data Section ======================

   // Body data for the primary series
   histD_0->Fill(0.50000000000000000);
   histD_0->Fill(1.2500000000000000);


   // Body data for the primary series
   histI_1->Fill(1);


   // Body data for the primary series
   hist2D_2->Fill(0.25000000000000000, 0.75000000000000000);


   //===================  Plot Section ======================

   graphPad->cd(1);
   // Footer data for the primary series
   histD_0->SetTitle("widths");
   histD_0->GetXaxis()->SetTitle("width");
   histD_0->GetYaxis()->SetTitle("count");
   histD_0->Draw("");


   graphPad->cd(2);
   // Footer data for the primary series
   histI_1->SetTitle("numbers");
   histI_1->GetXaxis()->SetTitle("");
   histI_1->GetYaxis()->SetTitle("");
   histI_1->Draw("");


   graphPad->cd(3);
   // Footer data for the primary series
   hist2D_2->SetTitle("pairs");
   hist2D_2->GetXaxis()->SetTitle("left");
   hist2D_2->GetYaxis()->SetTitle("right");
   hist2D_2->Draw("");


   graphPad->cd();
   cc->cd();
}
)root"
    );
}

TEST_CASE("the gnuplot script of two pads", "[plotting][stored]") {
    GPlotSpec course = specOf(PlotKind::GRAPH_2D, "course");
    course.x_label = "step";
    course.y_label = "value";
    GPlotSpec path = specOf(PlotKind::GRAPH_3D, "path");
    path.x_label = "x";
    path.y_label = "y";
    path.z_label = "z";
    const std::vector<std::vector<Series>> pads{
        {Series{course, {{1., 2.}, {3., 4.5}}}},
        {Series{path, {{1., 2., 3.}, {4., 5., 6.}}}}
    };
    const std::string script = logOf("graphs", 2, 1, pads).plot(PlotBackend::GNUPLOT);
    CHECK(script == R"plot($D0 << EOD
1 2
3 4.5
EOD
$D1 << EOD
1 2 3
4 5 6
EOD

set multiplot layout 1,2 title "graphs"

   set xlabel "step"
   set ylabel "value"
   set title "course"
   unset key
   plot $D0 with linespoints notitle

   set key default
   set xlabel "x"
   set ylabel "y"
   set zlabel "z"
   set title "path"
   unset key
   splot $D1 with points pointtype 7 notitle

   set key default
unset multiplot
)plot");
}
