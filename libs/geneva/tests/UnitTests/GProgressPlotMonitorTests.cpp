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
 * The shipped monitors of GPluggableOptimizationMonitors.hpp on the recording framework
 * (Gem::Common::Record), each driven by a small, real GEvolutionaryAlgorithm: every monitor declares
 * its stream at INIT and appends at ITERATION; the CSV file holds the rows as they come, and
 * the plot of a GPlotSink (a ROOT macro) is written when the stream ends -- here at closeAll(), as
 * courtier's launcher does at the end of a run. The checks are on the files: the columns of the
 * stream, that rows were recorded, and the ROOT macro of the plot.
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/GCommonHelperFunctions.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GScopeExitT.hpp"
#include "common/record/GRecorder.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GRecordScratch.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMetaOptimizationMonitor.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GMonitorStream.hpp"
#include "geneva/oa/GPluggableOptimizationMonitors.hpp"
#include "geneva/oa/GPostProcessorT.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Common::Record::recorder;

namespace {

/******************************************************************************/
/**
 * A tiny flat-genome sphere: three constrained doubles in [-5, 5), sharing one Gauss group, started at
 * 2.0. Enough to give the monitors a profileable parameter (index 0) and a real, evaluated fitness.
 */
class GSphere3 : public Genome::GGenomeT<GSphere3> {
public:
    using genome_only =
        void; // b2: genome-only flat leaf -- opt into GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "Sphere3";

    GSphere3() {
        Genome::GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-5., 5.}).init(2.0);
        this->setGenome(b.build());
    }

    [[nodiscard]] OA::GAdaptionConfig testAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        cfg.groupDouble(0).gauss(
            {.sigma = 0.05,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-9,
             .max_sigma = 5.,
             .adaption_probability = 1.}
        );
        return cfg;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->template parameterValues<double>();
        double s = 0.;
        for(double const x : v) {
            s += x * x;
        }
        return {s};
    }
};

using Gem::Common::loadTextDataFromFile;

using Gem::Common::Testing::GRecordScratch;
using Gem::Common::Testing::linesOf;

/**
 * @brief Runs a small EA on Sphere3 under one monitor, reporting every iteration, and ends the
 * streams as the launcher does at the end of a run
 */
void runUnder(
    const std::shared_ptr<OA::GMonitorBase> &monitor,
    std::size_t population = 12,
    std::size_t parents = 4,
    Gem::Geneva::OptimizationAlgorithms::SortingMode sorting =
        Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_PLUS_NU_SINGLE
) {
    auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
    p->settings().population_size = population;
    p->settings().n_parents = parents;
    p->settings().max_iterations = 4;
    p->settings().report_interval = 1;
    p->settings().sorting_mode = sorting;
    GSphere3 const src;
    p->push_back(src.clone());
    p->setAdaptionConfig(src.testAdaptionConfig());
    p->registerMonitor(monitor);
    REQUIRE_NOTHROW(p->optimize());
    recorder().closeAll();
}

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE(
    "GProgressPlotMonitor records its stream and draws a valid ROOT macro",
    "[monitor][plot][oa]"
) {
    GRecordScratch const dir("geneva_monitor_tests", "progress");
    // One profiled floating-point variable (parameter index 0) -> a 2D "fitness vs. parameter" graph.
    auto const monitor = std::make_shared<Gem::Geneva::GProgressPlotMonitor>();
    monitor->setProfileSpec("d(0, -10, 10, 100)");
    REQUIRE(monitor->nProfileVars() == 1);
    REQUIRE(monitor->streamName() == "progress");
    runUnder(monitor);

    const auto rows = linesOf(dir / "progress.csv");
    REQUIRE(rows.size() > 1);
    CHECK(rows[0] == "algorithm,iteration,chain_iteration,var0,fitness");
    CHECK(rows[1].starts_with("Evolutionary Algorithm,0,0,"));

    const std::string content = loadTextDataFromFile(dir / "progress.C");
    // The 1-variable case sets this plot title, and the curve is emitted as a ROOT TGraph.
    CHECK(content.contains("Fitness as a function of a parameter value"));
    CHECK(content.contains("TGraph"));
}

/******************************************************************************/

TEST_CASE(
    "GProgressPlotMonitor names its axes and draws a 2-d profile over a heat map of the function",
    "[monitor][plot][oa]"
) {
    GRecordScratch const dir("geneva_monitor_tests", "landscape");
    auto const monitor = std::make_shared<Gem::Geneva::GProgressPlotMonitor>();
    monitor->setProfileSpec("d(0, -5, 5), d(1, -5, 5)");
    monitor->setVariableNames({"x", "y"});
    monitor->setLandscapeResolution(7);
    REQUIRE(monitor->variableNames() == std::vector<std::string>{"x", "y"});

    // The settings belong to the monitor's configuration, so a copy carries them.
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization): the copy constructor is under test
    Gem::Geneva::GProgressPlotMonitor const copy(*monitor);
    CHECK(copy.variableNames() == monitor->variableNames());
    CHECK(copy.landscapeResolution() == 7);

    runUnder(monitor);

    // The columns are named after the variables; the landscape is part of the plot only.
    CHECK(linesOf(dir / "progress.csv").at(0) == "algorithm,iteration,chain_iteration,x,y,fitness");
    const std::string content = loadTextDataFromFile(dir / "progress.C");
    // The axes carry the given names instead of "var<index>" ...
    CHECK(content.contains("SetTitle(\"x\")"));
    CHECK(content.contains("SetTitle(\"y\")"));
    CHECK_FALSE(content.contains("SetTitle(\"var0\")"));
    // ... the function, sampled on the 7 x 7 grid, is a heat map on the floor (the floor cells) without
    // its surface, and the candidates lie above it with their shadows on the floor.
    CHECK(content.contains("TGraph2D *graph__0 = new TGraph2D(49,"));
    CHECK(content.contains("TPolyLine"));
    CHECK_FALSE(content.contains("SURF1"));
    CHECK(content.contains("evaluated candidates"));
    CHECK(content.contains("TPolyMarker3D"));
}

/******************************************************************************/

TEST_CASE(
    "GProgressPlotMonitor shows the canvas label as the one title of its one pad",
    "[monitor][plot][oa]"
) {
    // One, two (without a landscape) and three profiled variables: the canvas label is the title of
    // the figure's one pad and is not drawn above it as well, so the figure has one title.
    GRecordScratch const dir("geneva_monitor_tests", "title");
    const std::string label = "Progress of the title check";
    for(const std::string spec :
        {"d(0, -5, 5)", "d(0, -5, 5), d(1, -5, 5)", "d(0, -5, 5), d(1, -5, 5), d(2, -5, 5)"}) {
        auto const monitor = std::make_shared<Gem::Geneva::GProgressPlotMonitor>();
        monitor->setProfileSpec(spec);
        monitor->setCanvasLabel(label);
        monitor->setStreamName("title");
        runUnder(monitor, 8, 2);

        const std::string content = loadTextDataFromFile(dir / "title.C");
        INFO("profile " << spec);
        CHECK(content.contains("n->SetTitle(\"" + label + "\");"));
        CHECK_FALSE(content.contains("TPaveLabel"));
    }
}

/******************************************************************************/

TEST_CASE(
    "GProgressPlotMonitor refuses to profile what is no double parameter",
    "[monitor][plot]"
) {
    // Guards against a specification of another type that is dropped without a word
    using Catch::Matchers::ContainsSubstring;
    Gem::Geneva::GProgressPlotMonitor monitor;
    monitor.setProfileSpec("d(0, -1, 1)");
    for(std::string const spec :
        {"f(0, -1, 1)", "i(0, 0, 5)", "b(0)", "d(1, -1, 1), f(0, -1, 1)"}) {
        CAPTURE(spec);
        CHECK_THROWS_WITH(monitor.setProfileSpec(spec), ContainsSubstring("double"));
        CHECK(monitor.nProfileVars() == 1); // the specification before is kept
    }
    CHECK_THROWS_WITH(monitor.setProfileSpec("s(10)"), ContainsSubstring("double"));
}

/******************************************************************************/

TEST_CASE(
    "GProgressPlotMonitor with no profiled variable records the fitness without a plot",
    "[monitor][plot][oa]"
) {
    GRecordScratch const dir("geneva_monitor_tests", "unprofiled");
    auto const monitor = std::make_shared<Gem::Geneva::GProgressPlotMonitor>();
    REQUIRE(monitor->nProfileVars() == 0);
    runUnder(monitor, 8, 2);

    const auto rows = linesOf(dir / "progress.csv");
    REQUIRE(rows.size() > 1);
    CHECK(rows[0] == "algorithm,iteration,chain_iteration,fitness");
    CHECK_FALSE(std::filesystem::exists(dir / "progress.C"));
}

/******************************************************************************/

TEST_CASE("GFitnessMonitor records the best fitness per rank", "[monitor][oa]") {
    GRecordScratch const dir("geneva_monitor_tests", "fitness");
    auto const monitor = std::make_shared<Gem::Geneva::GFitnessMonitor>();
    monitor->setNMonitorIndividuals(2);
    runUnder(monitor);

    const auto rows = linesOf(dir / "best_fitness.csv");
    CHECK(rows.at(0) == "algorithm,iteration,chain_iteration,rank,global_best,iteration_best");
    // Iterations 0 to 3, two ranks each
    CHECK(rows.size() == 1 + 4 * 2);
}

/******************************************************************************/

TEST_CASE("GFitnessMonitor survives a Pareto run (varying best count)", "[monitor][oa][pareto]") {
    // A Pareto sorting scheme can vary the number of best individuals per iteration; the monitor
    // records as many ranks as there are, up to the number it monitors.
    GRecordScratch const dir("geneva_monitor_tests", "pareto");
    auto const monitor = std::make_shared<Gem::Geneva::GFitnessMonitor>();
    monitor->setNMonitorIndividuals(3);
    runUnder(monitor, 16, 5, Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_PLUS_NU_PARETO);

    const auto rows = linesOf(dir / "best_fitness.csv");
    CHECK(rows.size() > 1);
    CHECK(rows.size() <= 1 + 4 * 3);
}

/******************************************************************************/

TEST_CASE(
    "GNAdaptionsMonitor records the adaptions and draws a histogram + fitness ROOT macro (all "
    "individuals)",
    "[monitor][plot][oa]"
) {
    // Monitor all: the n-adaptions plot is a 2-d histogram, one bin per recorded iteration and per
    // number of adaptions; the fitness plot is a curve.
    GRecordScratch const dir("geneva_monitor_tests", "nadaptions_all");
    auto const monitor = std::make_shared<Gem::Geneva::GNAdaptionsMonitor>();
    monitor->setMonitorBestOnly(false);
    runUnder(monitor);

    const auto rows = linesOf(dir / "n_adaptions.csv");
    CHECK(rows.at(0) == "algorithm,iteration,chain_iteration,individual,n_adaptions,best_fitness");
    CHECK(rows.size() == 1 + 4 * 12);
    const std::string content = loadTextDataFromFile(dir / "n_adaptions.C");
    CHECK(content.contains("Number of parameter adaptions"));
    CHECK(content.contains("TH2D"));   // the 2-d histogram
    CHECK(content.contains("TGraph")); // the fitness curve
}

/******************************************************************************/

TEST_CASE("The settings of the plot monitors read back as they were set", "[monitor][plot]") {
    using Gem::Geneva::GProgressPlotMonitor;
    using canvas_type = std::tuple<std::uint32_t, std::uint32_t>;

    SECTION(
        "the progress monitor: the constructor's two flags, the canvas, the label, the profile"
    ) {
        const GProgressPlotMonitor flagged(true, false);
        CHECK(flagged.monitorBestOnly());
        CHECK_FALSE(flagged.monitorValidOnly());
        CHECK(flagged.canvasDimensions() == canvas_type(1024, 768));

        GProgressPlotMonitor monitor;
        CHECK_FALSE(monitor.addPrintCommand());
        monitor.setAddPrintCommand(true);
        CHECK(monitor.addPrintCommand());
        monitor.setCanvasDimensions(640, 480);
        CHECK(monitor.canvasDimensions() == canvas_type(640, 480));
        monitor.setCanvasLabel("a label");
        CHECK(monitor.canvasLabel() == "a label");
        monitor.setMonitorBestOnly(true);
        CHECK(monitor.monitorBestOnly());
        monitor.setMonitorValidOnly(true);
        CHECK(monitor.monitorValidOnly());
        monitor.setObserveBoundaries(true);
        CHECK(monitor.observeBoundaries());
        CHECK_FALSE(monitor.parameterProfileCreationRequested());
        monitor.setProfileSpec("d(0, -10, 10, 100)");
        CHECK(monitor.parameterProfileCreationRequested());
    }

    SECTION("the monitor of the numbers of adaptions") {
        Gem::Geneva::GNAdaptionsMonitor monitor;
        monitor.setAddPrintCommand(true);
        CHECK(monitor.addPrintCommand());
        monitor.setMonitorBestOnly(true);
        CHECK(monitor.monitorBestOnly());
        monitor.setCanvasDimensions(300, 200);
        CHECK(monitor.canvasDimensions() == canvas_type(300, 200));
    }

    SECTION("the monitor of an adaptor's property") {
        using Gem::Geneva::Genome::ChannelTag;
        Gem::Geneva::GAdaptorPropertyMonitor monitor(ChannelTag::FLOAT);
        CHECK(monitor.channel() == ChannelTag::FLOAT);
        CHECK(Gem::Geneva::GAdaptorPropertyMonitor().channel() == ChannelTag::DOUBLE);
        monitor.setChannel(ChannelTag::INT32);
        CHECK(monitor.channel() == ChannelTag::INT32);
        monitor.setAddPrintCommand(true);
        CHECK(monitor.addPrintCommand());
        monitor.setMonitorBestOnly(true);
        CHECK(monitor.monitorBestOnly());
        monitor.setCanvasDimensions(500, 400);
        CHECK(monitor.canvasDimensions() == canvas_type(500, 400));
    }

    SECTION("the monitor of the processing times") {
        Gem::Geneva::GProcessingTimesMonitor monitor;
        CHECK(monitor.streamName() == "processing_times");
        monitor.setStreamName("times");
        CHECK(monitor.streamName() == "times");
        monitor.setCanvasDimensions(800, 600);
        CHECK(monitor.canvasDimensions() == canvas_type(800, 600));
        monitor.setAddPrintCommand(true);
        CHECK(monitor.addPrintCommand());
    }

    SECTION("the monitor of all solutions") {
        Gem::Geneva::GAllSolutionsMonitor monitor;
        monitor.setUseRawFitness(true);
        CHECK(monitor.usesRawFitness());
        monitor.setShowValidity(true);
        CHECK(monitor.showValidity());
        monitor.setRecordInitial(true);
        CHECK(monitor.recordsInitial());
        monitor.setStreamName("all");
        CHECK(monitor.streamName() == "all");
    }

    SECTION("the monitors of the fitness and of the meta-optimization") {
        Gem::Geneva::GFitnessMonitor fitness;
        fitness.setStreamName("fitness");
        CHECK(fitness.streamName() == "fitness");
        fitness.setNMonitorIndividuals(4);
        CHECK(fitness.nMonitorIndividuals() == 4);

        Gem::Geneva::GMetaOptimizationMonitor meta;
        meta.setStreamName("meta");
        CHECK(meta.streamName() == "meta");
        meta.setNBest(5);
        CHECK(meta.nBest() == 5);
    }
}

TEST_CASE("A collective monitor holds and moves and resets its monitors", "[monitor]") {
    Gem::Geneva::GCollectiveMonitor collective;
    CHECK_FALSE(collective.hasMonitors());
    collective.registerMonitor(std::make_shared<Gem::Geneva::GFitnessMonitor>());
    CHECK(collective.hasMonitors());

    // A moved collective takes the monitors along
    Gem::Geneva::GCollectiveMonitor moved(std::move(collective));
    CHECK(moved.hasMonitors());
    moved.resetMonitors();
    CHECK_FALSE(moved.hasMonitors());
}

/******************************************************************************/

TEST_CASE(
    "GNAdaptionsMonitor records the best individual and draws a curve + fitness ROOT macro",
    "[monitor][plot][oa]"
) {
    GRecordScratch const dir("geneva_monitor_tests", "nadaptions_best");
    auto const monitor = std::make_shared<Gem::Geneva::GNAdaptionsMonitor>();
    monitor->setMonitorBestOnly(true);
    runUnder(monitor);

    CHECK(linesOf(dir / "n_adaptions.csv").size() == 1 + 4);
    const std::string content = loadTextDataFromFile(dir / "n_adaptions.C");
    // Best-only -> the n-adaptions plot is a curve (no histogram).
    CHECK(content.contains("Number of parameter adaptions"));
    CHECK(content.contains("TGraph"));
    CHECK(!content.contains("TH2D"));
}

/******************************************************************************/

TEST_CASE(
    "GAdaptorPropertyMonitor records sigma and draws a property histogram + fitness ROOT macro",
    "[monitor][plot][oa]"
) {
    // The default channel, double: a column "sigma", a 2-d
    // histogram of it over the iterations, a fitness curve beside it. Its default stream name is not
    // that of GNAdaptionsMonitor (both once defaulted to NAdaptions.C).
    GRecordScratch const dir("geneva_monitor_tests", "adaptor_property");
    auto const monitor = std::make_shared<Gem::Geneva::GAdaptorPropertyMonitor>();
    CHECK(monitor->streamName() != Gem::Geneva::GNAdaptionsMonitor().streamName());
    runUnder(monitor);

    const auto rows = linesOf(dir / "adaptor_properties.csv");
    CHECK(rows.at(0) == "algorithm,iteration,chain_iteration,sigma,best_fitness");
    CHECK(rows.size() > 1);
    const std::string content = loadTextDataFromFile(dir / "adaptor_properties.C");
    CHECK(content.contains("Sigma of the double channel")); // the y-axis label
    CHECK(content.contains("TH2D"));                        // the property histogram
    CHECK(content.contains("TGraph"));                      // the fitness curve
}

/******************************************************************************/

namespace {
/**
 * Records, at each ITERATION, the sigmas of the Gauss groups of the best individual of the
 * algorithm's global archive, read from that individual's own adaption state
 */
class GBestSigmaProbe final
  : public Gem::Common::GReflectiveInterfaceT<GBestSigmaProbe, OA::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "ProgressPlotterTestsBestSigmaProbe";

    std::vector<double> sigmas; ///< The best's sigmas, in the order of the iterations

private:
    void
    observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        auto const *const cfg = algorithm.adaptionConfig();
        if(when != Gem::Geneva::InfoMode::ITERATION || not cfg) {
            return;
        }
        algorithm.visitBestGlobalIndividuals([&](Genome::GGenome const &best) {
            for(double const sigma : OA::readAdaptionSigmas(
                    best.scratch(),
                    *cfg,
                    Gem::Geneva::Genome::ChannelTag::DOUBLE
                )) {
                sigmas.push_back(sigma);
            }
            return false; // the best only
        });
    }
};
} // namespace

GEM_REGISTER_ARCHIVABLE(GBestSigmaProbe) // NOLINT

TEST_CASE(
    "GAdaptorPropertyMonitor records the best individual's own sigma in its best-only mode",
    "[monitor][oa]"
) {
    // Guards against the best-only mode recording the configured start sigma instead of the
    // evolved sigma the best individual carries in the archive
    GRecordScratch const dir("geneva_monitor_tests", "adaptor_property_best");
    auto const monitor = std::make_shared<Gem::Geneva::GAdaptorPropertyMonitor>();
    monitor->setMonitorBestOnly();
    auto const probe = std::make_shared<GBestSigmaProbe>();

    auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
    p->settings().population_size = 12;
    p->settings().n_parents = 4;
    p->settings().max_iterations = 10;
    p->settings().report_interval = 1;
    GSphere3 const src;
    p->push_back(src.clone());
    p->setAdaptionConfig(src.testAdaptionConfig());
    p->registerMonitor(monitor);
    p->registerMonitor(probe);
    REQUIRE_NOTHROW(p->optimize());
    recorder().closeAll();

    const auto rows = linesOf(dir / "adaptor_properties.csv");
    REQUIRE(rows.size() == 1 + probe->sigmas.size());
    for(std::size_t i = 0; i < probe->sigmas.size(); ++i) {
        // the column sigma, the fourth of algorithm,iteration,chain_iteration,sigma,best_fitness
        std::string_view row = rows.at(i + 1);
        for(int skip = 0; skip < 3; ++skip) {
            row.remove_prefix(row.find(',') + 1);
        }
        CHECK(
            std::stod(std::string(row.substr(0, row.find(',')))) ==
            Catch::Approx(probe->sigmas.at(i)).epsilon(1e-4)
        );
    }
}

TEST_CASE(
    "GAdaptorPropertyMonitor selects its channel by type and refuses the bool channel",
    "[monitor][oa]"
) {
    // Guards against the selector of free text it replaces: the names of three removed adaptor
    // classes and a property name of which one value counted; every other value recorded nothing,
    // without a word. A channel is a ChannelTag; the one without a sigma is refused.
    using Gem::Geneva::Genome::ChannelTag;
    CHECK_THROWS_WITH(
        Gem::Geneva::GAdaptorPropertyMonitor(ChannelTag::BOOL),
        Catch::Matchers::ContainsSubstring("bool channel")
    );
    Gem::Geneva::GAdaptorPropertyMonitor monitor;
    CHECK_THROWS(monitor.setChannel(ChannelTag::BOOL));
    CHECK(monitor.channel() == ChannelTag::DOUBLE);
}

/******************************************************************************/

TEST_CASE(
    "GProcessingTimesMonitor records the times and draws 1-d and 2-d timing histograms",
    "[monitor][plot][oa]"
) {
    // One plot: four auto-ranged 1-d timing histograms (TH1D) and four 2-d timing-vs-iteration
    // histograms (TH2D).
    GRecordScratch const dir("geneva_monitor_tests", "processing_times");
    auto const monitor = std::make_shared<Gem::Geneva::GProcessingTimesMonitor>(20, 20);
    runUnder(monitor);

    const auto rows = linesOf(dir / "processing_times.csv");
    CHECK(rows.at(0) == "algorithm,iteration,chain_iteration,individual,pre,main,post,total");
    CHECK(rows.size() == 1 + 4 * 12);
    const std::string content = loadTextDataFromFile(dir / "processing_times.C");
    CHECK(content.contains("TH1D"));
    CHECK(content.contains("Pre-processing time [s]"));
    CHECK(content.contains("TH2D"));
    CHECK(content.contains("Iteration"));
}

/******************************************************************************/

TEST_CASE("GAllSolutionsMonitor records every candidate with its parameters", "[monitor][oa]") {
    GRecordScratch const dir("geneva_monitor_tests", "all_solutions");
    auto const monitor = std::make_shared<Gem::Geneva::GAllSolutionsMonitor>();
    monitor->setRecordInitial();
    runUnder(monitor);

    const auto rows = linesOf(dir / "all_solutions.csv");
    CHECK(
        rows.at(0) ==
        "algorithm,iteration,chain_iteration,individual,var0,var1,var2,fitness_0,valid"
    );
    // The initial population (unevaluated: fitness nan, not valid) and four iterations of twelve
    CHECK(rows.size() == 1 + 12 + 4 * 12);
    CHECK(rows.at(1).ends_with(",nan,false"));
    CHECK(rows.at(13).ends_with(",true"));
}

/******************************************************************************/

TEST_CASE(
    "GAllSolutionsMonitor records only the solutions at least as good as its fitness thresholds",
    "[monitor][oa]"
) {
    // The sphere's raw fitness is never negative and is minimized: a threshold far above every
    // fitness lets every evaluated solution through, a negative one none; without thresholds every
    // solution is recorded. Guards against the thresholds being ignored or applied the wrong way.
    GRecordScratch const dir("geneva_monitor_tests", "thresholds");
    auto const all = std::make_shared<Gem::Geneva::GAllSolutionsMonitor>();
    all->setFitnessOnly();
    all->setStreamName("all");
    CHECK(not all->fitnessThresholds().has_value());

    auto const wide = std::make_shared<Gem::Geneva::GAllSolutionsMonitor>(std::vector<double>{1e9});
    wide->setFitnessOnly();
    wide->setStreamName("wide");
    CHECK(
        wide->fitnessThresholds() == std::optional<std::vector<double>>{std::vector<double>{1e9}}
    );

    auto const none = std::make_shared<Gem::Geneva::GAllSolutionsMonitor>();
    none->setFitnessOnly();
    none->setStreamName("none");
    none->setFitnessThresholds(std::vector<double>{-1.});

    auto const reset =
        std::make_shared<Gem::Geneva::GAllSolutionsMonitor>(std::vector<double>{-1.});
    reset->setFitnessOnly();
    reset->setStreamName("reset");
    reset->setFitnessThresholds(std::nullopt);
    CHECK(not reset->fitnessThresholds().has_value());

    auto const collective = std::make_shared<Gem::Geneva::GCollectiveMonitor>();
    collective->registerMonitor(all);
    collective->registerMonitor(wide);
    collective->registerMonitor(none);
    collective->registerMonitor(reset);
    runUnder(collective);

    // Four iterations of twelve candidates, each stream with its header line
    CHECK(linesOf(dir / "all.csv").size() == 1 + 4 * 12);
    CHECK(linesOf(dir / "wide.csv").size() == 1 + 4 * 12);
    CHECK(linesOf(dir / "none.csv").empty()); // no row, so no header either
    CHECK(linesOf(dir / "reset.csv").size() == 1 + 4 * 12);
}

/******************************************************************************/

TEST_CASE(
    "GAllSolutionsMonitor records only the raw or the transformed fitness when asked",
    "[monitor][oa]"
) {
    // With setFitnessOnly() the stream holds the individual and its fitness values only. And
    // setUseRawFitness() is honoured: with a sigmoid evaluation policy the transformed fitness of
    // a valid individual differs from its raw fitness, so two monitors of one run, one raw and one
    // transformed, record different values.
    GRecordScratch const dir("geneva_monitor_tests", "fitness_only");
    auto const raw = std::make_shared<Gem::Geneva::GAllSolutionsMonitor>();
    raw->setFitnessOnly();
    raw->setUseRawFitness(true);
    raw->setStreamName("raw");
    auto const transformed = std::make_shared<Gem::Geneva::GAllSolutionsMonitor>();
    transformed->setFitnessOnly();
    transformed->setUseRawFitness(false);
    transformed->setStreamName("transformed");
    CHECK(transformed->fitnessOnly());

    auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
    p->settings().population_size = 8;
    p->settings().n_parents = 2;
    p->settings().max_iterations = 2;
    p->settings().report_interval = 1;
    GSphere3 src;
    src.settings().eval_policy = Gem::Geneva::EvaluationPolicy::SIGMOID;
    p->push_back(src.clone());
    p->setAdaptionConfig(src.testAdaptionConfig());
    p->registerMonitor(raw);
    p->registerMonitor(transformed);
    REQUIRE_NOTHROW(p->optimize());
    recorder().closeAll();

    const auto raw_rows = linesOf(dir / "raw.csv");
    const auto transformed_rows = linesOf(dir / "transformed.csv");
    CHECK(raw_rows.at(0) == "algorithm,iteration,chain_iteration,individual,fitness_0");
    REQUIRE(raw_rows.size() == 1 + 2 * 8);
    REQUIRE(transformed_rows.size() == raw_rows.size());
    CHECK(raw_rows[1] != transformed_rows[1]);
}

/******************************************************************************/

TEST_CASE("Two monitors of one class need different stream names", "[monitor][oa]") {
    GRecordScratch const dir("geneva_monitor_tests", "twice");
    auto const p = std::make_unique<OA::GEvolutionaryAlgorithm>();
    p->settings().population_size = 8;
    p->settings().n_parents = 2;
    p->settings().max_iterations = 2;
    p->settings().report_interval = 1;
    GSphere3 const src;
    p->push_back(src.clone());
    p->setAdaptionConfig(src.testAdaptionConfig());
    p->registerMonitor(std::make_shared<Gem::Geneva::GFitnessMonitor>());
    p->registerMonitor(std::make_shared<Gem::Geneva::GFitnessMonitor>());
    try {
        p->optimize();
        FAIL("the second monitor's stream was taken");
    }
    catch(const Gem::Common::GException &e) {
        CHECK(std::string(e.what()).contains("two objects of one class"));
    }
}

/******************************************************************************/

TEST_CASE("A copy of a monitor's stream holder is empty", "[monitor][oa]") {
    // The holder lets every monitor keep a defaulted copy constructor: copying a monitor copies its
    // configuration, never its stream, so a clone declares a stream of its own.
    GRecordScratch const dir("geneva_monitor_tests", "copy");
    OA::GEvolutionaryAlgorithm const ea;
    OA::GMonitorStream original;
    REQUIRE_FALSE(original.isOpen());
    original
        .declare("copied", {{.name = "n", .type = Gem::Common::Record::ColumnType::UNSIGNED}}, ea);
    REQUIRE(original.isOpen());
    OA::GMonitorStream copy(original);
    CHECK_FALSE(copy.isOpen());
    CHECK(original.isOpen());
    copy = original;
    CHECK_FALSE(copy.isOpen());
    CHECK(original.isOpen());
}

/******************************************************************************/

TEST_CASE("GProcessingTimesMonitor refuses histograms without bins", "[monitor][oa]") {
    // setNBinsX(0) and setNBinsY(0) refuse 0, and so does the constructor: the plot is never asked
    // for a histogram of zero bins.
    Gem::Geneva::GProcessingTimesMonitor monitor;
    CHECK_THROWS_AS(monitor.setNBinsX(0), Gem::Common::GException);
    CHECK_THROWS_AS(monitor.setNBinsY(0), Gem::Common::GException);
    CHECK(monitor.nBinsX() > 0);
    CHECK(monitor.nBinsY() > 0);
    CHECK_THROWS_AS(Gem::Geneva::GProcessingTimesMonitor(0, 10), Gem::Common::GException);
    CHECK_THROWS_AS(Gem::Geneva::GProcessingTimesMonitor(10, 0), Gem::Common::GException);
    CHECK_NOTHROW(Gem::Geneva::GProcessingTimesMonitor(10, 10));
}

/******************************************************************************/
// The test-access point of GProgressPlotMonitor: its landscape sink is private, and no public function
// shows which sink an assigned plotter draws on.

namespace Gem::Geneva {
struct GProgressPlotMonitorTestAccess {
    static Detail::GLandscapePlotSink *&landscapeSink(GProgressPlotMonitor &p) {
        return p.landscape_sink_;
    }
};
} // namespace Gem::Geneva

TEST_CASE(
    "GProgressPlotMonitor: an assigned plotter keeps its own landscape sink",
    "[geneva][monitors]"
) {
    // An assignment keeps the target's sink: a chain draws its landscape in its own
    using Gem::Geneva::GProgressPlotMonitorTestAccess;
    Gem::Geneva::GProgressPlotMonitor source;
    Gem::Geneva::Detail::GLandscapePlotSink sink(
        Gem::Dietrich::GDataLog("landscape", 1, 1),
        Gem::Dietrich::GDataLog::SeriesId{0}
    );
    GProgressPlotMonitorTestAccess::landscapeSink(source) = &sink;
    Gem::Geneva::GProgressPlotMonitor assigned;
    assigned = source;
    CHECK(
        GProgressPlotMonitorTestAccess::landscapeSink(assigned) !=
        GProgressPlotMonitorTestAccess::landscapeSink(source)
    );
}

/******************************************************************************/
/******************************************************************************/

TEST_CASE(
    "GFitnessMonitor records the last iteration with every report interval",
    "[monitor][oa]"
) {
    // A reader of the result (the meta-optimizer's process mode) takes the last row of rank 0. Guards
    // against a run reported every tenth iteration whose record ends up to nine iterations early.
    struct Case {
        std::uint32_t interval;
        std::uint32_t max_iterations;
        std::vector<int> recorded;
    };
    for(auto const &c : std::vector<Case>{
            {.interval = 10, .max_iterations = 25, .recorded = {0, 10, 20, 24}},
            {.interval = 10, .max_iterations = 21, .recorded = {0, 10, 20}},
            {.interval = 50, .max_iterations = 5, .recorded = {0, 4}},
            {.interval = 1, .max_iterations = 3, .recorded = {0, 1, 2}},
            {.interval = 0, .max_iterations = 3, .recorded = {}}
        }) {
        CAPTURE(c.interval, c.max_iterations);
        GRecordScratch const dir("geneva_monitor_tests", "fitness_last");
        OA::GEvolutionaryAlgorithm ea;
        ea.settings().population_size = 12;
        ea.settings().n_parents = 4;
        ea.settings().max_iterations = c.max_iterations;
        ea.settings().max_stall_iterations = 0;
        ea.settings().report_interval = c.interval;
        ea.push_back(std::make_unique<GSphere3>());
        ea.registerMonitor(std::make_shared<Gem::Geneva::GFitnessMonitor>());
        ea.optimize();
        recorder().closeAll();

        auto const rows = linesOf(dir / "best_fitness.csv");
        REQUIRE(rows.size() == (c.recorded.empty() ? 0 : 1 + c.recorded.size()));
        for(std::size_t k = 0; k < c.recorded.size(); ++k) {
            int const at = c.recorded[k];
            CHECK(rows[k + 1].starts_with(std::format("Evolutionary Algorithm,{0},{0},0,", at)));
        }
        if(not rows.empty()) {
            // The fifth column of the last row is the result of the run
            std::string_view row = rows.back();
            for(int skip = 0; skip < 4; ++skip) {
                row.remove_prefix(row.find(',') + 1);
            }
            CHECK(
                std::stod(std::string(row.substr(0, row.find(',')))) ==
                Catch::Approx(ea.bestGlobalFitness().raw)
            );
        }
    }
}

/******************************************************************************/

namespace {
/** Eight parameters of type T, float, std::int32_t or bool, and none of type double */
template <typename T>
class GOnlyT : public Genome::GGenomeT<GOnlyT<T>> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = [] {
        if constexpr(std::is_same_v<T, float>) {
            return "MonitorTestsOnlyFloat";
        }
        else if constexpr(std::is_same_v<T, bool>) {
            return "MonitorTestsOnlyBool";
        }
        else {
            return "MonitorTestsOnlyInt32";
        }
    }();

    GOnlyT() {
        Genome::GGenomeBuilder b;
        if constexpr(std::is_same_v<T, bool>) {
            b.add<bool>(8);
        }
        else {
            b.add<T>(8, Genome::Bounds<T>{.lower = T(-5), .upper = T(5)});
        }
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double s = 0.;
        for(T const x : this->template parameterValues<T>()) {
            s += static_cast<double>(x) * static_cast<double>(x);
        }
        return {s};
    }
};

/** @brief A short EA that reports every iteration @param start Its start individual @return It */
std::unique_ptr<OA::GEvolutionaryAlgorithm> shortRunFrom(std::unique_ptr<Genome::GGenome> start) {
    auto ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 8;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 3;
    ea->settings().report_interval = 1;
    ea->push_back(std::move(start));
    return ea;
}
} // namespace

TEST_CASE(
    "GProgressPlotMonitor without a profile watches a problem without double parameters",
    "[monitor][plot][oa]"
) {
    // A monitor observes: guards against one that ends the run over a type it does not need
    auto const watched = []<typename individual_type>(std::type_identity<individual_type>) {
        GRecordScratch const dir("geneva_monitor_tests", "no_doubles");
        auto const ea = shortRunFrom(std::make_unique<individual_type>());
        ea->registerMonitor(std::make_shared<Gem::Geneva::GProgressPlotMonitor>());
        CHECK_NOTHROW(ea->optimize());
        recorder().closeAll();
        CHECK(linesOf(dir / "progress.csv").size() == 1 + (3 * 8));
    };
    watched(std::type_identity<GOnlyT<float>>{});
    watched(std::type_identity<GOnlyT<std::int32_t>>{});
    watched(std::type_identity<GOnlyT<bool>>{});
}

TEST_CASE(
    "GProgressPlotMonitor refuses a profile the individuals do not have when the run starts",
    "[monitor][plot][oa]"
) {
    using Catch::Matchers::ContainsSubstring;
    GRecordScratch const dir("geneva_monitor_tests", "profile_refused");
    auto const refusal_of = [](std::string const &profile, std::size_t landscape) {
        auto const ea = shortRunFrom(std::make_unique<GSphere3>());
        auto const monitor = std::make_shared<Gem::Geneva::GProgressPlotMonitor>();
        monitor->setProfileSpec(profile);
        monitor->setLandscapeResolution(landscape);
        ea->registerMonitor(monitor);
        std::string text;
        try {
            ea->optimize();
        }
        catch(Gem::Common::GException const &e) {
            text = e.what();
        }
        recorder().closeAll();
        CHECK(ea->nEvaluations() == (text.empty() ? 8 + (2 * 6) : 0)); // refused before the first
        return text;
    };
    CHECK_THAT(
        refusal_of("d(0, -1, 1), d(5, -1, 1)", 0),
        ContainsSubstring("the profile d(5, -1, 1)") && ContainsSubstring("have 3 double")
    );
    // The parameters lie in [-5, 5): only a landscape evaluates points of the profiled range
    CHECK_THAT(
        refusal_of("d(0, -10, -6), d(1, -5, 5)", 4),
        ContainsSubstring("the profile d(0, -10, -6)") && ContainsSubstring("outside the bounds")
    );
    CHECK(refusal_of("d(0, -10, -6), d(1, -5, 5)", 0).empty());
    CHECK(refusal_of("d(0, -10, -4), d(1, -5, 5)", 4).empty());
}

/******************************************************************************/

namespace {
/** x^2 + y^2 in [-5, 5)^2, without a value for x > 4; counts its evaluations */
class GPartialSphere : public Genome::GGenomeT<GPartialSphere> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "MonitorTestsPartialSphere";
    inline static std::atomic<std::size_t> evaluations{0}; ///< The evaluations so far

    GPartialSphere() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).initRange(0.5, 1.5);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        ++evaluations;
        auto const x = this->parameterValues<double>();
        if(x[0] > 4.) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer() << "no value for x > 4" << '\n'
            );
        }
        return {(x[0] * x[0]) + (x[1] * x[1])};
    }
};

/** A post-processor that moves an individual to the origin, the optimum, and evaluates it there */
class GToOrigin final
  : public Gem::Common::
        GReflectiveInterfaceT<GToOrigin, Gem::Geneva::GPostProcessorBaseT<Genome::GGenome>> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "MonitorTestsToOrigin";
    inline static std::atomic<std::size_t> evaluations{0}; ///< The evaluations it made so far

protected:
    bool raw_processing_(Genome::GGenome &p) override {
        auto origin = p.clone<Genome::GGenome>();
        origin->clearPostProcessor();
        origin->setParameterValues<double>(std::vector<double>{0., 0.});
        origin->process();
        ++evaluations;
        p.cannibalize(*origin);
        return true;
    }
};
} // namespace

GEM_REGISTER_ARCHIVABLE(GToOrigin) // NOLINT

TEST_CASE(
    "The landscape draws the function itself and leaves out points without a value",
    "[monitor][plot][oa]"
) {
    GRecordScratch const dir("geneva_monitor_tests", "landscape_partial");
    bool const post_processed = GENERATE(false, true);
    CAPTURE(post_processed);
    auto start = std::make_unique<GPartialSphere>();
    if(post_processed) {
        auto to_origin = std::make_unique<GToOrigin>();
        to_origin->allowPostProcessingFor("ea");
        start->registerPostProcessor(std::move(to_origin));
    }
    // Steps of a fixed, small size: a self-adapting one can grow until the search leaves [-5, 4]
    OA::GAdaptionConfig small_steps(*start);
    small_steps.groupDouble(0).gauss({.sigma = 0.01, .sigma_sigma = 0.});
    auto const ea = shortRunFrom(std::move(start));
    ea->setAdaptionConfig(small_steps);
    auto const monitor = std::make_shared<Gem::Geneva::GProgressPlotMonitor>();
    monitor->setProfileSpec("d(0, -5, 5), d(1, -5, 5)");
    monitor->setLandscapeResolution(10);
    ea->registerMonitor(monitor);
    GPartialSphere::evaluations = 0;
    GToOrigin::evaluations = 0;
    // The last column of the grid, x = 4.5, has no values; the search does not come near it
    REQUIRE_NOTHROW(ea->optimize());
    recorder().closeAll();

    // One evaluation per grid point, whatever a post-processor does with the individuals of the run
    auto const of_the_search = ea->nEvaluations() + GToOrigin::evaluations;
    CHECK(GPartialSphere::evaluations == of_the_search + 100);
    std::string const content = loadTextDataFromFile(dir / "progress.C");
    CHECK(content.contains("TGraph2D *graph__0 = new TGraph2D(90,"));
    CHECK(content.contains("40.5")); // the function at (-4.5, -4.5)
}

/******************************************************************************/

TEST_CASE(
    "GAllSolutionsMonitor with thresholds leaves out an initial population without a value",
    "[monitor][oa]"
) {
    // Guards against the two settings ending the run together, where each alone works
    GRecordScratch const dir("geneva_monitor_tests", "thresholds_initial");
    auto const monitor =
        std::make_shared<Gem::Geneva::GAllSolutionsMonitor>(std::vector<double>{1e9});
    monitor->setRecordInitial(true);
    REQUIRE_NOTHROW(runUnder(monitor));
    auto const rows = linesOf(dir / "all_solutions.csv");
    CHECK(rows.size() == 1 + (4 * 12)); // the evaluated ones only
}

/******************************************************************************/

TEST_CASE(
    "record_best_fitness works beside a GFitnessMonitor of the program",
    "[monitor][oa][goptimizer]"
) {
    // The meta-optimizer's process mode sets the key in the program it tunes. Guards against a program
    // with a fitness monitor of its own that cannot be tuned, since both record into one stream.
    GRecordScratch const dir("geneva_monitor_tests", "key_and_own");
    auto const config = Gem::Common::Testing::scratchPath("geneva-record-best-fitness.json");
    std::ofstream(config) << R"({ "record_best_fitness": { "value": true } })" << '\n';
    Gem::Geneva::GOptimizationDescription description;
    Gem::Common::GParserBuilder gpb;
    description.addConfiguration(gpb);
    gpb.parseConfigFile(config);
    REQUIRE(description.recordBestFitness());
    {
        Gem::Geneva::GOptimizer go(description);
        go.registerMonitor(std::make_shared<Gem::Geneva::GFitnessMonitor>());
        auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
        ea->settings().max_iterations = 2;
        ea->settings().report_interval = 1;
        go.addAlgorithm(ea);
        go.push_back(std::make_unique<GSphere3>());
        REQUIRE_NOTHROW(go.optimize());
    }
    recorder().closeAll();
    CHECK(linesOf(dir / "best_fitness.csv").size() == 1 + 2);
    CHECK(linesOf(dir / "run_best_fitness.csv") == linesOf(dir / "best_fitness.csv"));
    std::filesystem::remove(config);
}

/******************************************************************************/

/******************************************************************************/

namespace {
/** @brief The fields of a CSV line, none of which holds a comma */
std::vector<std::string> fieldsOf(std::string const &line) {
    return Gem::Common::splitFields(line, ",");
}
} // namespace

TEST_CASE("GNAdaptionsMonitor records how many values were adapted", "[monitor][oa]") {
    // With the adaption probability 1 every adaption changes each of the three values once
    GRecordScratch const dir("geneva_monitor_tests", "nadaptions_number");
    auto const monitor = std::make_shared<Gem::Geneva::GNAdaptionsMonitor>();
    monitor->setMonitorBestOnly(false);
    runUnder(monitor);
    const auto rows = linesOf(dir / "n_adaptions.csv");
    const auto header = fieldsOf(rows.at(0));
    const auto column =
        static_cast<std::size_t>(std::ranges::find(header, "n_adaptions") - header.begin());
    REQUIRE(column < header.size());
    std::size_t n_adapted = 0;
    for(std::string const &row : rows | std::views::drop(1)) {
        // 0: an individual that no adaption has touched (the start)
        std::string const n = fieldsOf(row).at(column);
        CHECK((n == "3" || n == "0"));
        n_adapted += n == "3" ? 1 : 0;
    }
    // The eight children of each iteration after the first
    CHECK(n_adapted >= 3UZ * 8);
}

/******************************************************************************/

TEST_CASE(
    "GStandardMonitor logs the start and each iteration and the end of a run",
    "[monitor][oa]"
) {
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const restore([] { GEM_LOGGER.resetLogTargets(); });

    OA::GEvolutionaryAlgorithm ea;
    ea.settings().population_size = 6;
    ea.settings().n_parents = 2;
    ea.settings().max_iterations = 2;
    ea.settings().report_interval = 1;
    ea.settings().emit_termination_reason = false;
    ea.registerMonitor(std::make_shared<Gem::Geneva::GStandardMonitor>());
    auto const numbers = std::make_shared<Gem::Geneva::GFitnessMonitor>();
    GRecordScratch const dir("geneva_monitor_tests", "standard");
    ea.registerMonitor(numbers);
    ea.push_back(std::make_unique<GSphere3>());
    ea.optimize();
    recorder().closeAll();

    CHECK(log->messagesWith({"Starting an optimization run", ea.algorithmName()}).size() == 1);
    CHECK(log->messagesWith({"End of optimization reached", ea.algorithmName()}).size() == 1);
    // The values of each iteration are those another monitor records: the best of the iteration
    // first, then the best of the run
    const auto rows = linesOf(dir / "best_fitness.csv");
    REQUIRE(rows.size() == 1 + 2);
    CHECK(fieldsOf(rows[0]).at(4) == "global_best");
    CHECK(fieldsOf(rows[0]).at(5) == "iteration_best");
    for(std::size_t iteration = 0; iteration < 2; ++iteration) {
        const auto fields = fieldsOf(rows[iteration + 1]);
        const std::string best = std::format("{:g}", std::stod(fields.at(4)));
        const std::string current = std::format("{:g}", std::stod(fields.at(5)));
        CHECK(
            log->messagesWith({std::format(
                                  "{}: ({}, {}) // best past: ({}, {})",
                                  iteration,
                                  current,
                                  current,
                                  best,
                                  best
                              )})
                .size() == 1
        );
    }
    CHECK(log->messagesWith({"// best past:"}).size() == 2);
}

/******************************************************************************/

TEST_CASE("GAllSolutionsMonitor shows the validity only if it is asked to", "[monitor][oa]") {
    for(bool const shown : {false, true}) {
        CAPTURE(shown);
        GRecordScratch const dir("geneva_monitor_tests", "validity");
        auto const monitor = std::make_shared<Gem::Geneva::GAllSolutionsMonitor>();
        monitor->setShowValidity(shown);
        runUnder(monitor);
        const auto rows = linesOf(dir / "all_solutions.csv");
        REQUIRE(rows.size() > 1);
        const auto header = fieldsOf(rows.at(0));
        const auto valid = std::ranges::find(header, "valid");
        CHECK((valid != header.end()) == shown);
        if(shown) { // a problem without constraints: every solution is valid
            const auto column = static_cast<std::size_t>(valid - header.begin());
            CHECK(std::ranges::all_of(rows | std::views::drop(1), [column](auto const &row) {
                return fieldsOf(row).at(column) == "true";
            }));
        }
    }
}
