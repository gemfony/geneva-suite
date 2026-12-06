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

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <regex>
#include <sstream>
#include <string>

#include "common/GExceptions.hpp"
#include "common/record/GCsvSink.hpp"
#include "common/record/GRecorder.hpp"
#include "common/testing/GStandardTests.hpp"
#include "dietrich/plotting/GPlotEmitter.hpp"
#include "dietrich/plotting/GPlotEnums.hpp"
#include "dietrich/plotting/GPlotSink.hpp"
#include "dietrich/plotting/GPlotSpec.hpp"

using namespace Gem::Common::Record;
using namespace Gem::Dietrich;

namespace {

// A fresh directory per test case, set as the recorder's directory, and removed at its end
class GScratchDirectory {
public:
    explicit GScratchDirectory(std::string const &tag)
      : dir_(
            Gem::Common::Testing::processScratchPath("gem_plot_sink_tests") /
            (tag + "_" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))
        ) {
        recorder().setDirectory(dir_);
    }
    GScratchDirectory(GScratchDirectory const &) = delete;
    GScratchDirectory &operator=(GScratchDirectory const &) = delete;
    ~GScratchDirectory() {
        recorder().closeAll();
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);
    }
    std::filesystem::path operator/(std::string const &name) const {
        return dir_ / name;
    }

private:
    std::filesystem::path dir_;
};

std::string contentOf(std::filesystem::path const &file) {
    std::ifstream const in(file);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

GPlotSpec curve(std::string name, std::vector<std::string> columns) {
    GPlotSpec spec(PlotKind::GRAPH_2D);
    spec.name = std::move(name);
    spec.columns = std::move(columns);
    return spec;
}

// A sink that shows what it is given at the end, and fills a series of its own
class GLookingSink final : public GPlotSink {
public:
    using GPlotSink::GPlotSink;
    std::size_t bins_x = 0;
    std::size_t bins_y = 0;
    std::size_t own_series = 0;

private:
    void completeLog_(GDataLog &log) override {
        bins_x = log.spec(1).n_bins_x.value_or(0);
        bins_y = log.spec(1).n_bins_y.value_or(0);
        log.append(own_series, 1234.5, 6789.25);
    }
};

} // namespace

/******************************************************************************/

TEST_CASE(
    "a plot sink draws its series from the stream's columns and writes at the end",
    "[dietrich][record]"
) {
    GScratchDirectory const dir("plot");
    GDataLog layout("Progress", 1, 1);
    layout.declareSeries(curve("best", {"iteration", "fitness"}));
    layout.setAddPrintCommand(true);
    {
        auto s = recorder().stream<std::uint64_t, double, std::string>(
            "progress",
            {"iteration", "fitness", "algorithm"},
            WithTime::NONE,
            GStreamOptions{
                .sinks = {std::make_shared<GCsvSink>(), std::make_shared<GPlotSink>(layout)}
            }
        );
        s.append(1, 123.25, "EA");
        s.append(2, 99.5, "EA");
        CHECK(std::filesystem::exists(dir / "progress.csv"));
        CHECK(not std::filesystem::exists(dir / "progress.C"));
    }
    std::string const macro = contentOf(dir / "progress.C");
    CHECK(macro.contains("123.25"));
    CHECK(macro.contains("99.5"));
    CHECK(macro.contains("best"));
    // The macro names the picture by its own file name, beside wherever ROOT runs it, not with the
    // directory of the program that wrote it ("<records dir>/progress.C.png"), so it also works
    // when run from where it lies.
    CHECK(macro.contains("cc->Print(\"progress.C.png\");"));
}

TEST_CASE("the backend is chosen per sink and names the extension", "[dietrich][record]") {
    GScratchDirectory const dir("backend");
    GDataLog layout("Curve", 1, 1);
    layout.declareSeries(curve("c", {"x", "y"}));
    {
        auto s = recorder().stream<double, double>(
            "curve",
            {"x", "y"},
            WithTime::NONE,
            GStreamOptions{.sinks = {std::make_shared<GPlotSink>(layout, PlotBackend::GNUPLOT)}}
        );
        s.append(1., 2.);
    }
    CHECK(std::filesystem::exists(dir / "curve.gp"));
    CHECK_THROWS_AS(GPlotSink(layout, PlotBackend::DATA), Gem::Common::GException);
}

TEST_CASE(
    "a histogram without bins gets one per distinct value; a derived sink completes the plot",
    "[dietrich][record]"
) {
    GScratchDirectory const dir("hist");
    GDataLog layout("Adaptions", 3, 1);
    auto const own = layout.declareSeries(curve("own", {"a", "b"}));
    GPlotSpec hist(PlotKind::HIST_2D);
    hist.columns = {"iteration", "n"};
    layout.declareSeries(hist);
    GPlotSpec hist_1d(PlotKind::HIST_1D);
    hist_1d.columns = {"n"};
    layout.declareSeries(hist_1d);
    auto const sink = std::make_shared<GLookingSink>(layout);
    sink->own_series = own;
    {
        auto s = recorder().stream<std::uint64_t, std::int64_t>(
            "adaptions",
            {"iteration", "n"},
            WithTime::NONE,
            GStreamOptions{.sinks = {sink}}
        );
        for(std::uint64_t it = 0; it < 4; ++it) {
            s.append(it, 1);
            s.append(it, 2);
            s.append(it, 7);
        }
    }
    CHECK(sink->bins_x == 4);
    CHECK(sink->bins_y == 3);
    const std::string macro = contentOf(dir / "adaptions.C");
    CHECK(macro.contains("1234.5"));

    // The automatic range holds every value: the upper edges lie above 3 (the last iteration) and
    // 7. A range that ends at the largest value puts it into ROOT's overflow bin (its upper edge is
    // exclusive), and the last iteration and the largest count are not drawn.
    std::smatch m;
    const std::regex th2d(
        R"re(new TH2D\("[^"]*", "[^"]*",(\d+), ([^,]+), ([^,]+),(\d+), ([^,]+), ([^)]+)\))re"
    );
    REQUIRE(std::regex_search(macro, m, th2d));
    CHECK(std::stod(m[2].str()) <= 0.);
    CHECK(std::stod(m[3].str()) > 3.);
    CHECK(std::stod(m[5].str()) <= 1.);
    CHECK(std::stod(m[6].str()) > 7.);
    const std::regex th1d(R"re(new TH1D\("[^"]*", "[^"]*",(\d+), ([^,]+), ([^)]+)\))re");
    REQUIRE(std::regex_search(macro, m, th1d));
    CHECK(std::stod(m[2].str()) <= 1.);
    CHECK(std::stod(m[3].str()) > 7.);
}

TEST_CASE(
    "a plot sink refuses text columns and series that are only partly the stream's",
    "[dietrich][record]"
) {
    GScratchDirectory const dir("refuse");
    {
        GDataLog layout("Text", 1, 1);
        layout.declareSeries(curve("t", {"x", "name"}));
        auto s = recorder().stream<double, std::string>(
            "text",
            {"x", "name"},
            WithTime::NONE,
            GStreamOptions{.sinks = {std::make_shared<GPlotSink>(layout)}}
        );
        CHECK_THROWS_AS(s.append(1., "a"), Gem::Common::GException);
    }
    {
        GDataLog layout("Partly", 1, 1);
        layout.declareSeries(curve("p", {"x", "missing"}));
        auto s = recorder().stream<double>(
            "partly",
            {"x"},
            WithTime::NONE,
            GStreamOptions{.sinks = {std::make_shared<GPlotSink>(layout)}}
        );
        CHECK_THROWS_AS(s.append(1.), Gem::Common::GException);
    }
}

TEST_CASE("a resumed plot reads the stream's CSV and draws the whole run", "[dietrich][record]") {
    // The earlier run recorded x = 0..4; the resumed run starts after the checkpoint of x = 2 and
    // records x = 3. The stream's CSV is cut back to x <= 2 and then holds the new row; the plot
    // of the resumed stream reads that CSV and draws all of it: 0, 1, 2 of the earlier run and the
    // new 3 -- not the earlier 3 and 4, and not the rows after the resume only.
    GScratchDirectory const dir("plot_resume");
    GDataLog layout("Resume", 1, 1);
    layout.declareSeries(curve("run", {"x", "y"}));
    auto const declare = [&layout](bool resume, bool with_csv, bool plot_first = false) {
        std::vector<std::shared_ptr<GSink>> sinks;
        if(plot_first) {
            sinks.push_back(std::make_shared<GPlotSink>(layout));
        }
        if(with_csv) {
            sinks.push_back(std::make_shared<GCsvSink>());
        }
        if(not plot_first) {
            sinks.push_back(std::make_shared<GPlotSink>(layout));
        }
        return recorder().stream<double, double>(
            "run",
            {"x", "y"},
            WithTime::NONE,
            GStreamOptions{
                .sinks = std::move(sinks),
                .resume = resume,
                .resume_column = "x",
                .resume_after = 2.
            }
        );
    };
    {
        auto s = declare(false, true);
        for(int x = 0; x < 5; ++x) {
            s.append(x, 7770.25 + x);
        }
    }
    {
        auto s = declare(true, true);
        s.append(3., 8883.25);
    }
    std::string macro = contentOf(dir / "run.C");
    for(const char *kept : {"7770.25", "7771.25", "7772.25", "8883.25"}) {
        CHECK(macro.contains(kept));
    }
    for(const char *dropped : {"7773.25", "7774.25"}) {
        CHECK(not macro.contains(dropped));
    }

    // Without a CSV sink on the stream the plot holds the resumed rows only, as it did: the CSV
    // left in the directory is no file of this stream
    {
        auto s = declare(true, false);
        s.append(3., 9993.25);
    }
    macro = contentOf(dir / "run.C");
    CHECK(macro.contains("9993.25"));
    CHECK(not macro.contains("7770.25"));

    // A plot sink opened before the CSV sink reads the file before it is cut back: it leaves out
    // the earlier rows after the resume value itself
    {
        auto s = declare(false, true);
        for(int x = 0; x < 5; ++x) {
            s.append(x, 6660.25 + x);
        }
    }
    {
        auto s = declare(true, true, true);
        s.append(3., 5553.25);
    }
    macro = contentOf(dir / "run.C");
    for(const char *kept : {"6660.25", "6661.25", "6662.25", "5553.25"}) {
        CHECK(macro.contains(kept));
    }
    for(const char *dropped : {"6663.25", "6664.25"}) {
        CHECK(not macro.contains(dropped));
    }
}

TEST_CASE("a plot added to a stream that another library declares draws it", "[dietrich][record]") {
    // As a program would draw courtier's end-of-run report, which courtier declares without
    // knowing dietrich: the plot sink is added by the stream's name beforehand.
    GScratchDirectory const dir("added_plot");
    GDataLog layout("End of run", 1, 1);
    layout.declareSeries(curve("returns", {"requeued", "dropped_returns"}));
    recorder().addSink("report", std::make_shared<GPlotSink>(layout));
    {
        auto s = recorder().stream<std::string, std::uint64_t, std::uint64_t>(
            "report",
            {"consumer", "requeued", "dropped_returns"}
        );
        s.append("beast", 4321, 8765);
    }
    CHECK(std::filesystem::exists(dir / "report.csv"));
    const std::string macro = contentOf(dir / "report.C");
    CHECK(macro.contains("4321"));
    CHECK(macro.contains("8765"));
}

/******************************************************************************/
// The names of dietrich's enums (gem_enum_names()): every name is pinned, as the plot specs' JSON, the
// data export, scripts and the manual quote them, and each name leads back to its value.
TEST_CASE("dietrich's enums: every value has its name", "[dietrich][names]") {
    using Gem::Common::Testing::checkEnumNames;
    checkEnumNames<PlotKind>(
        {{PlotKind::GRAPH_2D, "GRAPH_2D"},
         {PlotKind::GRAPH_2D_ERR, "GRAPH_2D_ERR"},
         {PlotKind::GRAPH_3D, "GRAPH_3D"},
         {PlotKind::GRAPH_4D, "GRAPH_4D"},
         {PlotKind::HIST_1D, "HIST_1D"},
         {PlotKind::HIST_1I, "HIST_1I"},
         {PlotKind::HIST_2D, "HIST_2D"},
         {PlotKind::FUNCTION_1D, "FUNCTION_1D"},
         {PlotKind::FUNCTION_2D, "FUNCTION_2D"}}
    );
    checkEnumNames<LegendSample>(
        {{LegendSample::LINE, "LINE"},
         {LegendSample::MARKER, "MARKER"},
         {LegendSample::LINE_AND_MARKER, "LINE_AND_MARKER"},
         {LegendSample::FILL, "FILL"},
         {LegendSample::COLOUR_MAP, "COLOUR_MAP"}}
    );
    checkEnumNames<GraphPlotMode>(
        {{GraphPlotMode::SCATTER, "SCATTER"}, {GraphPlotMode::CURVE, "CURVE"}}
    );
    checkEnumNames<SurfaceProjection>(
        {{SurfaceProjection::NONE, "NONE"},
         {SurfaceProjection::FLOOR, "FLOOR"},
         {SurfaceProjection::CEILING, "CEILING"}}
    );
    checkEnumNames<LegendPosition>(
        {{LegendPosition::AUTO, "AUTO"},
         {LegendPosition::TOP_LEFT, "TOP_LEFT"},
         {LegendPosition::TOP_RIGHT, "TOP_RIGHT"},
         {LegendPosition::BOTTOM_LEFT, "BOTTOM_LEFT"},
         {LegendPosition::BOTTOM_RIGHT, "BOTTOM_RIGHT"},
         {LegendPosition::CENTER_RIGHT, "CENTER_RIGHT"},
         {LegendPosition::FREEST, "FREEST"}}
    );
    checkEnumNames<DrawOption2D>(
        {{DrawOption2D::EMPTY, ""},
         {DrawOption2D::SURF1, "SURF1"},
         {DrawOption2D::SURF2Z, "SURF2Z"},
         {DrawOption2D::SURF3, "SURF3"},
         {DrawOption2D::SURF4, "SURF4"},
         {DrawOption2D::CONTZ, "CONTZ"},
         {DrawOption2D::CONT1, "CONT1"},
         {DrawOption2D::CONT2, "CONT2"},
         {DrawOption2D::CONT3, "CONT3"},
         {DrawOption2D::TEXT, "TEXT"},
         {DrawOption2D::SCAT, "SCAT"},
         {DrawOption2D::BOX, "BOX"},
         {DrawOption2D::ARR, "ARR"},
         {DrawOption2D::COLZ, "COLZ"},
         {DrawOption2D::LEGO, "LEGO"},
         {DrawOption2D::LEGO1, "LEGO1"},
         {DrawOption2D::SURF1POL, "SURF1POL"},
         {DrawOption2D::SURF1CYL, "SURF1CYL"}}
    );
    checkEnumNames<PlotBackend>(
        {{PlotBackend::ROOT, "ROOT"},
         {PlotBackend::GNUPLOT, "GNUPLOT"},
         {PlotBackend::MATPLOTLIB, "MATPLOTLIB"},
         {PlotBackend::OCTAVE, "OCTAVE"},
         {PlotBackend::DATA, "DATA"}}
    );

    // A spec's JSON carries the names
    GPlotSpec spec(PlotKind::GRAPH_3D);
    spec.plot_mode = GraphPlotMode::CURVE;
    spec.projection = SurfaceProjection::CEILING;
    spec.legend = LegendPosition::BOTTOM_LEFT;
    const std::string json = spec.toJson();
    CHECK(json.contains("\"kind\": \"GRAPH_3D\""));
    CHECK(json.contains("\"plot_mode\": \"CURVE\""));
    CHECK(json.contains("\"projection\": \"CEILING\""));
    CHECK(json.contains("\"legend\": \"BOTTOM_LEFT\""));
}
