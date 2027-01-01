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
 * The optimization algorithms driven end to end on flat-genome problems (mostly a sphere over five
 * bounded doubles started at 3, f = 45), in groups:
 * - every algorithm optimizes a problem: short runs that show the machinery drives the genome, with
 *   loose bars (Invariant 22), and the variants of each algorithm (adaptors, gradient methods,
 *   step controls, Pareto selection);
 * - checkpoints and resumed runs, chains of algorithms in GOptimizer, seeds, the content creator;
 * - the option -a, settings and adaption files and their refusals;
 * - the parameter scan: grids, random scans, the specification grammar;
 * - limits on iterations, evaluations, quality and time, and the reasons a run gives for its end;
 * - which individuals are evaluated (the due/seed rules), the comparison helpers of fitness values.
 * A red in a convergence case means that an algorithm no longer drives the flat genome toward the
 * optimum; in the other groups the comment of the case says what a red means.
 */

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <ranges>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <boost/json/parse.hpp>
#include <boost/json/serialize.hpp>
#include <boost/json/value.hpp>

#include "GAdaptionFiles.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GFactoryT.hpp"
#include "common/GGemCommit.hpp" // gemCommit()
#include "common/GJsonIO.hpp"
#include "common/GLogger.hpp"
#include "common/GModuleManifest.hpp" // GEM_VERSION_STRING
#include "common/GParserBuilder.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GTemplateClassName.hpp"
#include "common/record/GCsvSink.hpp"
#include "common/record/GRecorder.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GLauncherT.hpp"
#include "geneva/GFaultInjector.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GAdaptionAuxKeys.hpp"
#include "geneva/genome/GAdaptionKernels.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeFactory.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/individuals/GLineFitIndividual.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GAntColonyOptimization.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMonitorBase.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GOAFactoryT.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GParetoTools.hpp"
#include "geneva/oa/GPluggableOptimizationMonitors.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "geneva/oa/GStandardPSO2011.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"
#include "geneva/oa/GSwarmAlgorithmPersonalityTraits.hpp"
#include "oa/GAdaptionConfigInternals.hpp" // library-private: what an algorithm does with its configuration
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (the counting monitor)

#include "GSphereTestIndividual.hpp"

#include "GOptimizationAlgorithmBaseTestAccess.hpp"
#include "common/GEnumerate.hpp"

using Gem::Tests::populationOf;

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace Gem::Geneva::Genome {
/** @brief Gives genome data a layout of the test's making (one the builder refuses) */
struct GGenomeDataTestAccess {
    static void setLayout(GGenomeData &data, std::shared_ptr<const GGenomeLayout> layout) {
        data.layout_ = std::move(layout);
    }
};
} /* namespace Gem::Geneva::Genome */

using Gem::Common::Testing::GCapturedLog;
using Gem::Geneva::ActivityMode;

namespace {

constexpr std::size_t N_DIM = 5;

/******************************************************************************/
/**
 * A flat-genome sphere individual: N_DIM constrained doubles in [-5, 5), sharing one Gauss adaptor,
 * started at 3.0 (so the initial fitness is N_DIM * 9 = 45). Authored entirely through the builder;
 * clone/load/compare come from the CRTP base + GGenome.
 */
class GSphereOA : public Genome::GGenomeT<GSphereOA> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    /** @brief Its own name: GOptimizer runs it, so it is registered for checkpoints and the network */
    static constexpr std::string_view class_name = "SphereOA";

    GSphereOA() {
        Genome::GGenomeBuilder b;
        b.add<double>(N_DIM, Genome::Bounds{-5., 5.})
            .init(3.0); // structure only; the adaptor lives on the OA config
        this->setGenome(b.build());
    }

    /** @brief The OA-owned Gauss adaption config for this genome's single double group. */
    [[nodiscard]] OA::GAdaptionConfig testAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        cfg.groupDouble(0).gauss(
            {.sigma = 0.5,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-3,
             .max_sigma = 2.,
             .adaption_probability = 1.}
        );
        return cfg;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        double s = 0.;
        for(double const x : v) {
            s += x * x;
        }
        return {s};
    }
};

/******************************************************************************/
/**
 * GSphereOA as a class of its own that is not registered for checkpoints and the network: it derives
 * from GSphereOA, not from GGenomeT, and has no registration line.
 */
class GUnregisteredSphereOA final
  : public Gem::Common::GReflectiveInterfaceT<GUnregisteredSphereOA, GSphereOA> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief No members of its own @return An empty tuple */
    template <typename self_type>
    auto localMembers_(this self_type & /* self */) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GUnregisteredSphereOA";
};

/******************************************************************************/
/**
 * A WIDE-bounds flat sphere individual: N_DIM constrained doubles in [-25, 25), started at 3.0. Used
 * for the gradient method: CONSTRAINED (not unbounded) because conjugate gradient descent scales its
 * finite-difference step by the parameter RANGE (finite_step * (upper-lower)) -- an unbounded
 * parameter would give an infinite range and hence a degenerate step. The bounds are kept wide enough
 * that the sphere optimum (the origin) and the whole descent path stay well in the interior, so the
 * constrained fold never distorts a line-search probe.
 */
class GSphereWideOA : public Genome::GGenomeT<GSphereWideOA> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GSphereWideOA";

    GSphereWideOA() {
        Genome::GGenomeBuilder b;
        b.add<double>(N_DIM, Genome::Bounds{-25., 25.}).init(3.0);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        double s = 0.;
        for(double const x : v) {
            s += x * x;
        }
        return {s};
    }
};

/******************************************************************************/
/**
 * A continuous flat sphere driven by a BI-GAUSSIAN adaptor (instead of the single gaussian): N_DIM
 * constrained doubles in [-5, 5), started at 3.0. Demonstrates the bi-gauss kernel end-to-end.
 */
class GBiGaussSphereOA : public Genome::GGenomeT<GBiGaussSphereOA> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GBiGaussSphereOA";

    GBiGaussSphereOA() {
        Genome::GGenomeBuilder b;
        // sigma1, sigmaSigma1, minSigma1, maxSigma1, sigma2, sigmaSigma2, minSigma2, maxSigma2,
        // delta, sigmaDelta, minDelta, maxDelta, adProb
        b.add<double>(N_DIM, Genome::Bounds{-5., 5.})
            .init(3.0); // structure only; the adaptor lives on the OA config
        this->setGenome(b.build());
    }

    /** @brief The OA-owned bi-gaussian adaption config for this genome's single double group. */
    [[nodiscard]] OA::GAdaptionConfig testAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        // sigma1, sigmaSigma1, minSigma1, maxSigma1, sigma2, sigmaSigma2, minSigma2, maxSigma2,
        // delta, sigmaDelta, minDelta, maxDelta, adProb
        cfg.groupDouble(0).biGauss(
            {.sigma1 = 0.5,
             .sigma_sigma1 = 0.8,
             .min_sigma1 = 1e-3,
             .max_sigma1 = 2.,
             .sigma2 = 0.5,
             .sigma_sigma2 = 0.8,
             .min_sigma2 = 1e-3,
             .max_sigma2 = 2.,
             .delta = 0.5,
             .sigma_delta = 0.8,
             .min_delta = 0.,
             .max_delta = 2.,
             .adaption_probability = 1.}
        );
        return cfg;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        double s = 0.;
        for(double const x : v) {
            s += x * x;
        }
        return {s};
    }
};

/******************************************************************************/

class GIntSphereOA : public Genome::GGenomeT<GIntSphereOA> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "IntSphereOA";

    GIntSphereOA() {
        Genome::GGenomeBuilder b;
        b.add<std::int32_t>(5, Genome::Bounds{-10, 10})
            .init(7); // structure only; the adaptor lives on the OA config
        this->setGenome(b.build());
    }

    /** @brief The OA-owned flip adaption config for this genome's single int32 group. */
    [[nodiscard]] OA::GAdaptionConfig testAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        cfg.groupInt32(0).flip({.adaption_probability = 1.0});
        return cfg;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<std::int32_t>();
        double s = 0.;
        for(std::int32_t const x : v) {
            s += static_cast<double>(x) * static_cast<double>(x);
        }
        return {s};
    }
};

/******************************************************************************/

class GOneMaxOA : public Genome::GGenomeT<GOneMaxOA> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "OneMaxOA";

    GOneMaxOA() {
        Genome::GGenomeBuilder b;
        b.add<bool>(16).init(false); // structure only; the adaptor lives on the OA config
        this->setGenome(b.build());
    }

    /** @brief The OA-owned flip adaption config for this genome's single bool group. */
    [[nodiscard]] OA::GAdaptionConfig testAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        cfg.groupBool(0).flip({.adaption_probability = 0.25});
        return cfg;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<bool>();
        double false_count = 0.;
        for(bool const x : v) {
            if(not x) {
                false_count += 1.;
            }
        }
        return {false_count}; // minimised -> all true
    }
};

/**
 * A flat individual with a FROZEN (equal-bound) parameter: two free constrained doubles in [-5, 5) plus
 * one parameter fixed at 4 by equal bounds [4, 4]. Used to confirm an algorithm (here swarm, whose
 * per-dimension velocity range is l*(upper-lower) == 0 for the frozen dim) tolerates a fixed parameter
 * rather than crashing.
 */
class GFrozenOA : public Genome::GGenomeT<GFrozenOA> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "FrozenOA";

    GFrozenOA() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(3.0);
        b.add<double>(Genome::Bounds{4., 4.}).init(4.); // a parameter frozen at 4 (lower == upper)
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        double s = 0.;
        for(double const x : v) {
            s += x * x;
        }
        return {s};
    }
};

/******************************************************************************/
// Probe individuals for the parameter-scan tests. Their evaluate() records, thread-safely,
// the parameter values it is handed (evaluation runs on the local thread-pool consumer), so a test can
// inspect -- after optimize() has joined all work -- exactly which values the scan actually evaluated.

// The records are global: the algorithm evaluates clones of the probes, which no test can reach.
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
std::mutex g_scan_probe_mutex;
std::vector<std::int32_t> g_scan_int_samples; ///< every int value the int probe was evaluated at
std::vector<std::pair<double, double>>
    g_scan_pair_samples;               ///< every (x, y) the 2-double probe was evaluated at
std::vector<bool> g_scan_bool_samples; ///< every value the bool probe saw
std::vector<std::pair<bool, double>>
    g_scan_bool_double_samples; ///< every (b, x) the bool-and-double probe was evaluated at
std::vector<std::tuple<double, std::int32_t, bool>>
    g_scan_mixed_samples; ///< every (x, i, b) the mixed probe was evaluated at
std::vector<std::array<double, 4>> g_scan_wide_samples; ///< every point the four-double probe saw
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

/** @brief A single-int32 probe (genome bound [-10, 10]) recording each evaluated int value. */
class GScanIntProbe : public Genome::GGenomeT<GScanIntProbe> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GScanIntProbe";

    GScanIntProbe() {
        Genome::GGenomeBuilder b;
        b.add<std::int32_t>(1, Genome::Bounds{-10, 10}).init(0);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<std::int32_t>();
        {
            std::scoped_lock const lock(g_scan_probe_mutex);
            g_scan_int_samples.push_back(v[0]);
        }
        return {static_cast<double>(v[0]) * static_cast<double>(v[0])};
    }
};

/** @brief A single-boolean probe recording each evaluated boolean value. */
class GScanBoolProbe : public Genome::GGenomeT<GScanBoolProbe> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GScanBoolProbe";

    GScanBoolProbe() {
        Genome::GGenomeBuilder b;
        b.add<bool>(1).init(false);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<bool>();
        {
            std::scoped_lock const lock(g_scan_probe_mutex);
            g_scan_bool_samples.push_back(v[0]);
        }
        return {v[0] ? 1. : 0.};
    }
};

/** @brief A probe with one boolean and one double (bounds [-5, 5)) recording each evaluated pair. */
class GScanBoolDoubleProbe : public Genome::GGenomeT<GScanBoolDoubleProbe> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GScanBoolDoubleProbe";

    GScanBoolDoubleProbe() {
        Genome::GGenomeBuilder b;
        b.add<bool>(1).init(false);
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(0.0);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const b = this->parameterValues<bool>();
        auto const x = this->parameterValues<double>();
        {
            std::scoped_lock const lock(g_scan_probe_mutex);
            g_scan_bool_double_samples.emplace_back(b[0], x[0]);
        }
        return {x[0] * x[0] + (b[0] ? 1. : 0.)};
    }
};

/** @brief A two-double probe (genome bounds [-5, 5)) recording each evaluated (x, y) pair. */
class GScanPairProbe : public Genome::GGenomeT<GScanPairProbe> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GScanPairProbe";

    GScanPairProbe() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(0.0);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        {
            std::scoped_lock const lock(g_scan_probe_mutex);
            g_scan_pair_samples.emplace_back(v[0], v[1]);
        }
        double s = 0.;
        for(double const x : v) {
            s += x * x;
        }
        return {s};
    }
};

/**
 * @brief A probe with a double in [-2, 3), an int32 in [-60, 60] and a boolean, recording each
 * evaluated triple (its full grid: 100 x 121 x 2 points).
 */
class GScanMixedProbe : public Genome::GGenomeT<GScanMixedProbe> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GScanMixedProbe";

    GScanMixedProbe() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-2., 3.}).init(0.);
        b.add<std::int32_t>(1, Genome::Bounds{-60, 60}).init(2);
        b.add<bool>(1).init(false);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double const x = this->parameterValues<double>()[0];
        std::int32_t const i = this->parameterValues<std::int32_t>()[0];
        bool const flag = this->parameterValues<bool>()[0];
        {
            std::scoped_lock const lock(g_scan_probe_mutex);
            g_scan_mixed_samples.emplace_back(x, i, flag);
        }
        return {x * x + std::abs(i) + (flag ? 1. : 0.)};
    }
};

/**
 * @brief A probe with three bounded doubles in [-1, 1), [10, 20) and [-5, -4) and one without bounds
 * (initialization range [100, 101)), recording each evaluated point: its full grid (100^4 points) is
 * too large to be scanned whole.
 */
class GScanWideProbe : public Genome::GGenomeT<GScanWideProbe> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GScanWideProbe";

    GScanWideProbe() {
        Genome::GGenomeBuilder b;
        b.add<double>(Genome::Bounds{-1., 1.}).init(0.);
        b.add<double>(Genome::Bounds{10., 20.}).init(15.);
        b.add<double>(Genome::Bounds{-5., -4.}).init(-4.5);
        b.add<double>(Genome::Unbounded{.init_range = {100., 101.}}).init(100.5);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        {
            std::scoped_lock const lock(g_scan_probe_mutex);
            g_scan_wide_samples.push_back({v[0], v[1], v[2], v[3]});
        }
        return {v[0] * v[0]};
    }
};

/**
 * @brief A ONE-dimensional flat sphere: a single constrained double in [-5, 5), started at 3.0. Used to
 * exercise the n_vert == 2 (1-D) Nelder-Mead simplex path.
 */
class GSphere1D : public Genome::GGenomeT<GSphere1D> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "Sphere1D";

    GSphere1D() {
        Genome::GGenomeBuilder b;
        b.add<double>(1, Genome::Bounds{-5., 5.}).init(3.0);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {v[0] * v[0]};
    }
};

/**
 * @brief A flat individual with INVERTED bounds (lower > upper): three constrained doubles declared as
 * [5, -5]. The genome builder refuses such a range itself, so the bounds are swapped in a copy of the
 * layout it built, and the copy is put into the genome data through the test access: setGenome() has to
 * refuse it as well.
 */
class GInvertedBoundsOA : public Genome::GGenomeT<GInvertedBoundsOA> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GInvertedBoundsOA";

    GInvertedBoundsOA() {
        Genome::GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-5., 5.});
        Genome::GGenomeData g = b.build();
        auto const inverted = std::make_shared<Genome::GGenomeLayout>(*g.layout());
        std::swap(inverted->d.lower, inverted->d.upper); // lower = 5 > upper = -5
        Genome::GGenomeDataTestAccess::setLayout(g, inverted);
        this->setGenome(g);
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        double s = 0.;
        for(double const x : v) {
            s += x * x;
        }
        return {s};
    }
};

/**
 * @brief A MIXED flat individual: 3 constrained doubles in [-5, 5) plus 2 constrained int32 in [-10, 10].
 * Used to confirm sep-CMA-ES (an FP-only evolution strategy) optimizes the doubles, leaves the integers
 * at their start values, and warns rather than crashing on the non-FP parameters.
 */
class GMixedOA : public Genome::GGenomeT<GMixedOA> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "MixedOA";

    GMixedOA() {
        Genome::GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-5., 5.}).init(3.0);
        b.add<std::int32_t>(2, Genome::Bounds{-10, 10}).init(7);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        auto const iv = this->parameterValues<std::int32_t>();
        double s = 0.;
        for(double const x : v) {
            s += x * x;
        }
        for(std::int32_t const x : iv) {
            s += static_cast<double>(x) * static_cast<double>(x);
        }
        return {s};
    }
};

/**
 * @brief An individual with a group on every channel and one group marked as fixed (NEVER), for
 * the derived default adaption configuration.
 */
class GAllChannelsOA : public Genome::GGenomeT<GAllChannelsOA> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GAllChannelsOA";

    GAllChannelsOA() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-1., 1.});
        b.add<float>(2, Genome::Bounds{-1.f, 1.f});
        b.add<std::int32_t>(2, Genome::Bounds{0, 9});
        b.add<bool>(2).separateGroups();
        b.add<double>(Genome::Bounds{-1., 1.}).init(0.).fixed();
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/** @brief An individual whose genome has no parameters: there is nothing to optimize */
class GNoParametersOA : public Genome::GGenomeT<GNoParametersOA> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GNoParametersOA";

    GNoParametersOA() {
        this->setGenome(Genome::GGenomeBuilder().build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

using Gem::Geneva::Tests::bestSphere;

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE("Evolutionary algorithm optimizes a flat individual", "[flat][oa]") {
    // A machinery check (Invariant 22): the algorithm drives the flat genome from the f = 45 start
    // well below it. The bar is loose on purpose; it is not a measure of convergence quality.
    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->settings().population_size = 18;
    pop->settings().n_parents = 6;
    pop->settings().max_iterations = 120;
    pop->settings().report_interval = 100000;
    GSphereOA const src;
    pop->push_back(src.clone());
    pop->setAdaptionConfig(src.testAdaptionConfig());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GSphereOA>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 20.0); // far below the f=45 start
}

/******************************************************************************/

TEST_CASE("the progress line of a run leaves the precision of std::cout as it was", "[flat][oa]") {
    // The progress line printed every report_interval iterations does not leave its precision on
    // std::cout, where everything the program prints afterwards would take it.
    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->settings().population_size = 6;
    pop->settings().n_parents = 2;
    pop->settings().max_iterations = 3;
    pop->settings().report_interval = 1;
    GSphereOA const src;
    pop->push_back(src.clone());
    pop->setAdaptionConfig(src.testAdaptionConfig());

    auto const precision_before = std::cout.precision();
    pop->optimize();
    CHECK(std::cout.precision() == precision_before);
}

/******************************************************************************/

TEST_CASE("EA in a PARETO mode degenerates safely on a single-objective individual", "[flat][oa]") {
    // Selecting a PARETO sorting mode with a single-criterion individual makes Pareto selection
    // degenerate. The EA must fall back to the corresponding single-eval sort (it warns once) and still
    // optimize correctly rather than mis-selecting or crashing.
    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->settings().population_size = 18;
    pop->settings().n_parents = 6;
    pop->settings().max_iterations = 120;
    pop->settings().report_interval = 100000;
    pop->settings().sorting_mode = Gem::Geneva::OptimizationAlgorithms::SortingMode::
        MU_PLUS_NU_PARETO; // multi-objective mode, single-objective problem
    GSphereOA const src;
    pop->push_back(src.clone());
    pop->setAdaptionConfig(src.testAdaptionConfig());
    CHECK_NOTHROW(pop->optimize());

    auto best = pop->getBestGlobalIndividual<GSphereOA>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 20.0); // still converges via the single-eval fallback
}

/******************************************************************************/

TEST_CASE("EA checkpoint round-trip preserves the per-individual adaption scratch", "[flat][oa]") {
    using Gem::Geneva::Genome::AUX_KEY_GAUSS_DOUBLE;
    using Gem::Geneva::Genome::GaussState;
    using Genome::GGenome;

    // The per-individual OA scratch (adaption sigma/state) lives on the individual itself (in its GAuxiliaryStore) and is
    // serialized for check-pointing, so a resumed algorithm keeps its evolved state. Here we seed an individual's
    // scratch (as the EA does at setup), drive its sigma to a known value, round-trip the whole algorithm
    // through the exact checkpoint path (saveCheckpoint -> loadCheckpoint) and confirm the scratch survives. A
    // fully serialization-registered individual (GLineFitIndividual) is used so the algorithm can be
    // serialized to a file.
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};

    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->push_back(Individuals::GLineFitIndividual(data_points).clone());

    auto &ind0 = populationOf(*pop).at(0);
    // The Gauss adaptor lives on the OA-owned config the individual authors (the genome is structure-only).
    auto const cfg = Gem::Tests::lineFitAdaption(*ind0);
    OA::seedAdaptionState(ind0->scratch(), cfg);
    auto const states = ind0->scratch().metaRecords<GaussState<double>>(AUX_KEY_GAUSS_DOUBLE);
    REQUIRE(not states.empty());
    states[0].sigma = 0.123456;
    states[0].counter = 17;

    // Serialize through the checkpoint mechanism, then resume into a fresh algorithm.
    const std::filesystem::path cp =
        Gem::Common::Testing::processScratchPath("checkpoint-ea-scratchtest.cp");
    pop->saveCheckpoint(cp);

    auto const resumed = std::make_unique<OA::GEvolutionaryAlgorithm>();
    resumed->loadCheckpoint(cp);

    REQUIRE(resumed->size() == pop->size());
    auto &rind0 = populationOf(*resumed).at(0);
    REQUIRE(rind0->scratch().hasAux(AUX_KEY_GAUSS_DOUBLE)); // the POD scratch block rode along
    auto const rstates = rind0->scratch().metaRecords<GaussState<double>>(AUX_KEY_GAUSS_DOUBLE);
    REQUIRE(not rstates.empty());
    CHECK(rstates[0].sigma == 0.123456); // the evolved sigma survived the checkpoint intact
    CHECK(rstates[0].counter == 17u);

    // And the resumed algorithm continues optimizing through the scratch-PRESERVING setup path
    // (loadCheckpoint set the resume marker, so setIndividualPersonalities + init() preserve the restored
    // scratch instead of re-seeding it). Exercise it end-to-end and confirm it still converges. The
    // search is stochastic, so the best of three resumed runs must reach the fit (about one run in a
    // hundred misses the slope bar on its own); a resume path that broke the search fails all three.
    const auto resumed_fit = [&](OA::GEvolutionaryAlgorithm &run) {
        run.settings().population_size = 18;
        run.settings().n_parents = 6;
        run.settings().max_iterations = 300;
        run.settings().report_interval = 100000;
        // The resumed algorithm adapts through the OA-owned config (the genome is structure-only); the
        // restored per-individual scratch is preserved, not re-seeded, by the resume path.
        run.setAdaptionConfig(Gem::Tests::lineFitAdaption(*populationOf(run).at(0)));
        run.optimize();
        auto const best = run.getBestGlobalIndividual<Individuals::GLineFitIndividual>();
        REQUIRE(best);
        return best->getLine();
    };
    bool reached = false;
    std::string fits;
    for(int attempt = 0; attempt < 3 and not reached; ++attempt) {
        auto const run = std::make_unique<OA::GEvolutionaryAlgorithm>();
        run->loadCheckpoint(cp);
        const auto [a, b] = resumed_fit(*run);
        fits += std::format(" (offset {}, slope {})", a, b);
        // The resumed run reaches the y = x fit (offset ~0, slope ~1)
        reached = std::abs(a - 0.) < 0.5 and std::abs(b - 1.) < 0.3;
    }
    INFO("the resumed runs:" << fits);
    CHECK(reached);

    std::filesystem::remove(cp);
}

/******************************************************************************/

TEST_CASE(
    "checkpoint round-trip re-shares one problem policy across the population",
    "[flat][oa]"
) {
    // In memory all individuals of a population share one GProblemPolicy; a checkpoint stores a copy with
    // every individual. After loadCheckpoint() the restored population must share one policy again, carry
    // the settings that were saved, and a setter called on one individual must reach every candidate.
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};

    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    Individuals::GLineFitIndividual const proto(data_points);
    for(int i = 0; i < 4; ++i) {
        pop->push_back(proto.clone());
    }
    REQUIRE(pop->size() == 4);
    populationOf(*pop).at(0)->settings().max_mode = Gem::Geneva::MaxMode::MAXIMIZE;
    populationOf(*pop).at(0)->settings().sigmoid_scale = 2.5;
    for(auto const &ind : *pop) {
        REQUIRE(
            ind->policy() == populationOf(*pop).at(0)->policy()
        ); // shared before the checkpoint
    }

    const std::filesystem::path cp =
        Gem::Common::Testing::processScratchPath("checkpoint-ea-policytest.cp");
    pop->saveCheckpoint(cp);

    auto const resumed = std::make_unique<OA::GEvolutionaryAlgorithm>();
    resumed->loadCheckpoint(cp);
    std::filesystem::remove(cp);

    REQUIRE(resumed->size() == pop->size());
    auto const shared = populationOf(*resumed).at(0)->policy();
    for(auto const &ind : *resumed) {
        CHECK(ind->policy() == shared); // one object again
        CHECK(
            ind->settings().max_mode == Gem::Geneva::MaxMode::MAXIMIZE
        ); // the saved settings survived
        CHECK(ind->settings().sigmoid_scale == 2.5);
    }

    populationOf(*resumed).at(3)->settings().max_mode = Gem::Geneva::MaxMode::MINIMIZE;
    for(auto const &ind : *resumed) {
        CHECK(
            ind->settings().max_mode == Gem::Geneva::MaxMode::MINIMIZE
        ); // a change on one reaches all
    }
}

/******************************************************************************/

TEST_CASE(
    "checkpoint directory is created lazily and a final checkpoint is actually written",
    "[flat][oa]"
) {
    namespace Fs = std::filesystem;
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};

    const Fs::path cp_dir =
        Gem::Common::Testing::processScratchPath("geneva-lazy-checkpoint-dir-test");
    Fs::remove_all(cp_dir);

    auto const make_run = [&](std::int32_t checkpoint_interval) {
        auto pop = std::make_shared<OA::GEvolutionaryAlgorithm>();
        pop->push_back(Individuals::GLineFitIndividual(data_points).clone());
        pop->settings().population_size = 18;
        pop->settings().n_parents = 6;
        pop->settings().max_iterations = 5;
        pop->settings().report_interval = 100000;
        pop->setAdaptionConfig(Gem::Tests::lineFitAdaption(*populationOf(*pop).at(0)));
        pop->settings().checkpoint_interval = checkpoint_interval;
        pop->settings().checkpoint_directory = cp_dir.string();
        pop->settings().checkpoint_base_name = "lazy.cp";
        return pop;
    };

    // Setting the checkpoint location creates no directory (nor a GLogger warning) for a configured
    // algorithm, checkpointing enabled or not -- e.g. once per default-constructed algorithm during
    // build-time config materialization. Configuring has no filesystem side effects.
    auto const idle = make_run(0);
    CHECK(not Fs::exists(cp_dir)); // configuring created nothing

    // With checkpointing disabled (checkpoint_interval == 0) a full run must still create nothing --
    // including no "final" checkpoint (checkpoint()'s halted() branch is gated on checkpoint_interval != 0).
    idle->optimize();
    CHECK(not Fs::exists(cp_dir));

    // With checkpointing enabled the directory appears lazily at the first write, and the run ends
    // with a "final" checkpoint. halted_ is only set in the optimize loop's while-condition AFTER
    // the in-loop checkpoint() call, so the post-loop checkpoint() call writes the "final"-tagged
    // file.
    auto const active = make_run(2);
    CHECK(not Fs::exists(cp_dir)); // still lazy
    active->optimize();
    REQUIRE(Fs::is_directory(cp_dir)); // created at the first actual write
    bool have_final = false;
    for(const auto &entry : Fs::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            have_final = true;
        }
    }
    CHECK(have_final); // the run's final state was checkpointed

    Fs::remove_all(cp_dir);
}

/******************************************************************************/

// A problem class without a registration for archives would run locally and fail at the first
// checkpoint, after its first iteration. A run that writes checkpoints refuses it at its start,
// before anything is evaluated or written, and the message names the macro and the class.
TEST_CASE(
    "a run that writes checkpoints refuses an unregistered problem class at its start",
    "[oa]"
) {
    namespace Fs = std::filesystem;
    const Fs::path cp_dir =
        Gem::Common::Testing::processScratchPath("geneva-unregistered-class-test");
    Fs::remove_all(cp_dir);

    OA::GEvolutionaryAlgorithm ea;
    ea.push_back(GUnregisteredSphereOA().clone()); // not registered for archives
    ea.settings().population_size = 6;
    ea.settings().n_parents = 2;
    ea.settings().max_iterations = 2;
    ea.settings().report_interval = 0;
    ea.setAdaptionConfig(GSphereOA().testAdaptionConfig());
    ea.settings().checkpoint_interval = 1;
    ea.settings().checkpoint_directory = cp_dir.string();
    ea.settings().checkpoint_base_name = "unregistered.cp";
    CHECK_THROWS_WITH(
        ea.optimize(),
        Catch::Matchers::ContainsSubstring("GEM_REGISTER_ARCHIVABLE") &&
            Catch::Matchers::ContainsSubstring("GUnregisteredSphereOA")
    );
    CHECK(not Fs::exists(cp_dir)); // refused before the first checkpoint
    CHECK(ea.iteration() == 0);
    Fs::remove_all(cp_dir);
}

/******************************************************************************/

TEST_CASE("a final checkpoint holds the last iteration that ran", "[oa]") {
    // A resume starts at the iteration after the one its checkpoint holds (GOptimizer): the final
    // checkpoint is written before the loop counts on, so a run resumed from it skips no iteration.
    namespace Fs = std::filesystem;
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    const Fs::path cp_dir =
        Gem::Common::Testing::processScratchPath("geneva-final-checkpoint-iteration-test");
    Fs::remove_all(cp_dir);

    auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    ea->push_back(Individuals::GLineFitIndividual(data_points).clone());
    ea->settings().population_size = 4;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 3; // iterations 0, 1 and 2
    ea->settings().report_interval = 0;
    ea->setAdaptionConfig(Gem::Tests::lineFitAdaption(*populationOf(*ea).at(0)));
    ea->settings().checkpoint_interval = 1;
    ea->settings().checkpoint_overwrite =
        false; // keep the numbered checkpoints beside the final one
    ea->settings().checkpoint_directory = cp_dir.string();
    ea->settings().checkpoint_base_name = "iteration.cp";
    ea->optimize();

    Fs::path numbered;
    Fs::path final_checkpoint;
    for(const auto &entry : Fs::directory_iterator(cp_dir)) {
        const auto tokens = Gem::Common::splitString(entry.path().filename().string(), "-");
        REQUIRE(tokens.size() > 2);
        if(tokens[2] == "2") {
            numbered = entry.path();
        }
        else if(tokens[2] == "final") {
            final_checkpoint = entry.path();
        }
    }
    REQUIRE(not numbered.empty());
    REQUIRE(not final_checkpoint.empty());

    OA::GEvolutionaryAlgorithm from_numbered;
    from_numbered.loadCheckpoint(numbered);
    OA::GEvolutionaryAlgorithm from_final;
    from_final.loadCheckpoint(final_checkpoint);
    CHECK(from_numbered.iteration() == 2);
    CHECK(from_final.iteration() == 2);
    CHECK(ea->iteration() == 3); // the run itself still ends having counted on

    Fs::remove_all(cp_dir);
}

/******************************************************************************/

TEST_CASE(
    "a run resumed from a checkpoint follows the settings of the job that resumes it",
    "[oa][goptimizer]"
) {
    // The checkpoint supplies the state of the run; the halt criteria and the checkpoint settings
    // are those of the job that resumes it, so that a run ended by its iteration limit can be
    // continued -- job 2 runs to the limit it is given, not one iteration past job 1's limit.
    namespace Fs = std::filesystem;
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    const Individuals::GLineFitIndividual proto(data_points);
    const auto adaption_config = Gem::Tests::lineFitAdaption(proto);
    const Fs::path base =
        Gem::Common::Testing::processScratchPath("geneva-job-settings-resume-test");
    Fs::remove_all(base);

    // Job 1: iterations 0 to 2, a checkpoint every iteration; the final one holds iteration 2
    auto const job1 = std::make_unique<OA::GEvolutionaryAlgorithm>();
    job1->push_back(proto.clone());
    job1->settings().population_size = 4;
    job1->settings().n_parents = 2;
    job1->settings().max_iterations = 3;
    job1->settings().report_interval = 0;
    job1->setAdaptionConfig(adaption_config);
    job1->settings().checkpoint_interval = 1;
    job1->settings().checkpoint_directory = (base / "checkpoints").string();
    job1->settings().checkpoint_base_name = "settings.cp";
    job1->optimize();
    Fs::path final_checkpoint;
    for(const auto &entry : Fs::directory_iterator(base / "checkpoints")) {
        if(entry.path().filename().string().contains("-final-")) {
            final_checkpoint = base / entry.path().filename();
            Fs::rename(entry.path(), final_checkpoint);
        }
    }
    REQUIRE(not final_checkpoint.empty());
    Fs::remove_all(base / "checkpoints");

    // Job 2: a higher limit, and no checkpoints of its own
    Gem::Common::Testing::GCommandLine command_line(
        {"--consumer", "threads", "--checkpoint", final_checkpoint.string()}
    );
    auto job2 = std::make_shared<OA::GEvolutionaryAlgorithm>();
    {
        Gem::Geneva::GOptimizationDescription geneva;
        Gem::Courtier::GLauncherT<Genome::GGenome> launcher(
            command_line.argc(),
            command_line.argv(),
            base / "GOptimizer.json"
        );
        const int code = launcher.run(geneva, {.produce = [&] {
                                          Gem::Geneva::GOptimizer go(geneva);
                                          job2->settings().population_size = 4;
                                          job2->settings().n_parents = 2;
                                          job2->settings().max_iterations = 6;
                                          job2->settings().report_interval = 0;
                                          job2->settings().checkpoint_interval = 0;
                                          job2->setAdaptionConfig(adaption_config);
                                          go.addAlgorithm(job2);
                                          REQUIRE_NOTHROW(go.optimize());
                                          return 0;
                                      }});
        REQUIRE(code == 0);
    }
    CHECK(job2->startIteration() == 3); // the iteration after the checkpoint's
    CHECK(job2->iteration() == 6);      // ran on to job 2's own limit
    CHECK(job2->settings().max_iterations == 6);
    CHECK(job2->settings().checkpoint_interval == 0);
    CHECK(not Fs::exists(base / "checkpoints")); // job 2 wrote no checkpoint

    Fs::remove_all(base);
}

/******************************************************************************/

namespace {
/** Calls of every GResumeCountingMonitor in the per-iteration phase, over all its objects. */
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the run calls a clone of the monitor
std::size_t resume_monitor_calls = 0;

/** A pluggable monitor that counts the iterations it is called for. */
class GResumeCountingMonitor final
  : public Gem::Common::GReflectiveInterfaceT<GResumeCountingMonitor, OA::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GResumeCountingMonitor";

private:
    void observe_(
        Gem::Geneva::InfoMode when,
        OA::GOptimizationAlgorithmBase const & /*algorithm*/
    ) override {
        if(when == Gem::Geneva::InfoMode::ITERATION) {
            ++resume_monitor_calls;
        }
    }
};
} // namespace

GEM_REGISTER_ARCHIVABLE(GResumeCountingMonitor) // NOLINT

TEST_CASE(
    "a resumed run is watched by the monitors of the job that resumes it",
    "[oa][goptimizer]"
) {
    // Pluggable monitors belong to the job, not to the state of the run: the checkpoint does not
    // bring job 1's monitors back beside job 2's, which would run a monitor twice in every
    // iteration.
    namespace Fs = std::filesystem;
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    const Individuals::GLineFitIndividual proto(data_points);
    const auto adaption_config = Gem::Tests::lineFitAdaption(proto);
    const Fs::path base = Gem::Common::Testing::processScratchPath("geneva-monitors-resume-test");
    Fs::remove_all(base);
    // The stream of a recording monitor goes on in the resumed run: its file is appended to
    auto &recorder = Gem::Common::Record::recorder();
    const Fs::path previous_directory = recorder.directory();
    recorder.setDirectory(base / "records");
    const Fs::path stream_file = base / "records" / "best_fitness.csv";
    const auto data_rows = [&stream_file] { return Gem::Common::Testing::linesOf(stream_file); };

    // Job 1: iterations 0 to 2 under a monitor; the final checkpoint holds iteration 2
    auto const job1 = std::make_unique<OA::GEvolutionaryAlgorithm>();
    job1->push_back(proto.clone());
    job1->settings().population_size = 4;
    job1->settings().n_parents = 2;
    job1->settings().max_iterations = 3;
    job1->settings().report_interval = 1;
    job1->setAdaptionConfig(adaption_config);
    job1->registerMonitor(std::make_shared<GResumeCountingMonitor>());
    job1->registerMonitor(std::make_shared<Gem::Geneva::GFitnessMonitor>());
    job1->settings().checkpoint_interval = 1;
    job1->settings().checkpoint_directory = base.string();
    job1->settings().checkpoint_base_name = "monitors.cp";
    job1->optimize();
    recorder.closeAll();                  // the end of job 1, as its launcher would end it
    REQUIRE(data_rows().size() == 1 + 3); // the header and iterations 0, 1 and 2
    Fs::path final_checkpoint;
    for(const auto &entry : Fs::directory_iterator(base)) {
        if(entry.path().filename().string().contains("-final-")) {
            final_checkpoint = entry.path();
        }
    }
    REQUIRE(not final_checkpoint.empty());

    // The algorithm keeps the monitors it held before the load and takes none from the checkpoint
    OA::GEvolutionaryAlgorithm loaded;
    loaded.loadCheckpoint(final_checkpoint);
    CHECK(not loaded.hasMonitors());

    // Job 2 through GOptimizer with a monitor of its own, reporting every iteration: one call
    // per iteration
    resume_monitor_calls = 0;
    Gem::Common::Testing::GCommandLine command_line(
        {"--consumer", "threads", "--checkpoint", final_checkpoint.string()}
    );
    auto job2 = std::make_shared<OA::GEvolutionaryAlgorithm>();
    {
        Gem::Geneva::GOptimizationDescription geneva;
        Gem::Courtier::GLauncherT<Genome::GGenome> launcher(
            command_line.argc(),
            command_line.argv(),
            base / "GOptimizer.json"
        );
        const int code =
            launcher.run(geneva, {.produce = [&] {
                             Gem::Geneva::GOptimizer go(geneva);
                             go.registerMonitor(std::make_shared<GResumeCountingMonitor>());
                             go.registerMonitor(std::make_shared<Gem::Geneva::GFitnessMonitor>());
                             job2->settings().population_size = 4;
                             job2->settings().n_parents = 2;
                             job2->settings().max_iterations = 6;
                             job2->settings().report_interval = 1;
                             job2->settings().checkpoint_interval = 0;
                             job2->setAdaptionConfig(adaption_config);
                             go.addAlgorithm(job2);
                             REQUIRE_NOTHROW(go.optimize());
                             return 0;
                         }});
        REQUIRE(code == 0);
    }
    REQUIRE(job2->startIteration() == 3);
    REQUIRE(job2->iteration() == 6);
    CHECK(resume_monitor_calls == 3); // iterations 3, 4 and 5, once each

    // The resumed run appended to job 1's file, which was not backed up
    const std::vector<std::string> rows = data_rows();
    REQUIRE(rows.size() == 1 + 6);
    for(std::size_t iteration = 0; iteration < 6; ++iteration) {
        CHECK(
            rows[1 + iteration].starts_with(
                "Evolutionary Algorithm," + std::to_string(iteration) + "," +
                std::to_string(iteration) + ",0,"
            )
        );
    }
    std::size_t backups = 0;
    for(const auto &entry : Fs::directory_iterator(base / "records")) {
        backups += entry.path().filename().string().starts_with("best_fitness.csv.bak_") ? 1 : 0;
    }
    CHECK(backups == 0);

    recorder.setDirectory(previous_directory);
    Fs::remove_all(base);
}

/******************************************************************************/

TEST_CASE(
    "a run resumed from an older checkpoint replaces the rows recorded after it",
    "[oa][goptimizer]"
) {
    // A resumed run cuts the streams of its monitors back to its checkpoint before it appends
    // (GStreamOptions::resumeColumn, GMonitorStream::declare()), so the iterations between the
    // checkpoint and the end of the earlier run -- after a crash, those since the last checkpoint
    // -- do not appear twice.
    namespace Fs = std::filesystem;
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    const Individuals::GLineFitIndividual proto(data_points);
    const auto adaption_config = Gem::Tests::lineFitAdaption(proto);
    const Fs::path base =
        Gem::Common::Testing::processScratchPath("geneva-monitors-older-checkpoint-test");
    Fs::remove_all(base);
    auto &recorder = Gem::Common::Record::recorder();
    const Fs::path previous_directory = recorder.directory();
    recorder.setDirectory(base / "records");

    // Job 1: iterations 0 to 4, a checkpoint after each, all kept
    auto const job1 = std::make_unique<OA::GEvolutionaryAlgorithm>();
    job1->push_back(proto.clone());
    job1->settings().population_size = 4;
    job1->settings().n_parents = 2;
    job1->settings().max_iterations = 5;
    job1->settings().report_interval = 1;
    job1->setAdaptionConfig(adaption_config);
    job1->registerMonitor(std::make_shared<Gem::Geneva::GFitnessMonitor>());
    job1->settings().checkpoint_interval = 1;
    job1->settings().checkpoint_directory = base.string();
    job1->settings().checkpoint_base_name = "older.cp";
    job1->settings().checkpoint_overwrite = false; // keep the older checkpoints
    job1->optimize();
    recorder.closeAll();
    Fs::path older_checkpoint; // the one of iteration 2
    for(const auto &entry : Fs::directory_iterator(base)) {
        if(entry.path().filename().string().starts_with("checkpoint-ea-2-")) {
            older_checkpoint = entry.path();
        }
    }
    REQUIRE(not older_checkpoint.empty());

    // Job 2 resumes from it and runs iterations 3 and 4 again; job 1's rows of 3 and 4 are dropped
    Gem::Common::Testing::GCommandLine command_line(
        {"--consumer", "threads", "--checkpoint", older_checkpoint.string()}
    );
    {
        Gem::Geneva::GOptimizationDescription geneva;
        Gem::Courtier::GLauncherT<Genome::GGenome> launcher(
            command_line.argc(),
            command_line.argv(),
            base / "GOptimizer.json"
        );
        REQUIRE(
            launcher.run(geneva, {.produce = [&] {
                             Gem::Geneva::GOptimizer go(geneva);
                             go.registerMonitor(std::make_shared<Gem::Geneva::GFitnessMonitor>());
                             auto const job2 = std::make_shared<OA::GEvolutionaryAlgorithm>();
                             job2->settings().population_size = 4;
                             job2->settings().n_parents = 2;
                             job2->settings().max_iterations = 5;
                             job2->settings().report_interval = 1;
                             job2->setAdaptionConfig(adaption_config);
                             go.addAlgorithm(job2);
                             REQUIRE_NOTHROW(go.optimize());
                             return 0;
                         }}) == 0
        );
    }

    std::ifstream in(base / "records" / "best_fitness.csv");
    std::vector<std::string> iterations;
    REQUIRE(Gem::Common::Record::readCsvRow(in)); // the header
    while(auto const row = Gem::Common::Record::readCsvRow(in)) {
        iterations.push_back(row->at(0) + "," + row->at(1));
    }
    CHECK(
        iterations == std::vector<std::string>{
                          "Evolutionary Algorithm,0",
                          "Evolutionary Algorithm,1",
                          "Evolutionary Algorithm,2",
                          "Evolutionary Algorithm,3",
                          "Evolutionary Algorithm,4"
                      }
    );

    recorder.setDirectory(previous_directory);
    Fs::remove_all(base);
}

/******************************************************************************/

TEST_CASE("a monitor's stream holds every algorithm of a GOptimizer chain", "[oa][goptimizer]") {
    // GOptimizer registers the same monitor with every algorithm of a chain. Its stream is declared
    // at the first INIT and ends with the run, so it holds the rows of both algorithms and the
    // plot shows them all, not only the last algorithm's data.
    namespace Fs = std::filesystem;
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    const Individuals::GLineFitIndividual proto(data_points);
    const auto adaption_config = Gem::Tests::lineFitAdaption(proto);
    const Fs::path base = Gem::Common::Testing::processScratchPath("geneva-monitors-chain-test");
    Fs::remove_all(base);
    auto &recorder = Gem::Common::Record::recorder();
    const Fs::path previous_directory = recorder.directory();
    recorder.setDirectory(base / "records");

    Gem::Common::Testing::GCommandLine command_line({"--consumer", "threads"});
    {
        Gem::Geneva::GOptimizationDescription geneva;
        Gem::Courtier::GLauncherT<Genome::GGenome> launcher(
            command_line.argc(),
            command_line.argv(),
            base / "GOptimizer.json"
        );
        const int code =
            launcher.run(geneva, {.produce = [&] {
                             Gem::Geneva::GOptimizer go(geneva);
                             go.push_back(proto.clone());
                             auto const plotter =
                                 std::make_shared<Gem::Geneva::GProgressPlotMonitor>();
                             plotter->setProfileSpec("d(0, -10, 10)");
                             go.registerMonitor(plotter);
                             auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
                             ea->settings().population_size = 4;
                             ea->settings().n_parents = 2;
                             ea->settings().max_iterations = 2;
                             ea->settings().report_interval = 1;
                             auto const gsa =
                                 std::make_shared<OA::GGeneralizedSimulatedAnnealing>();
                             gsa->settings().n_chains = 2;
                             gsa->settings().max_iterations = 2;
                             gsa->settings().report_interval = 1;
                             ea->setAdaptionConfig(adaption_config);
                             go.addAlgorithm(ea);
                             go.addAlgorithm(gsa);
                             REQUIRE_NOTHROW(go.optimize());
                             return 0;
                         }});
        REQUIRE(code == 0);
    }

    // The launcher closed the stream at the end of its run: the file holds both algorithms. Each
    // row keeps its algorithm's own iteration (GSA starts again at 0), while chain_iteration counts
    // on through the chain, so a plot over it does not jump back (regression: the plots of a chain
    // ran from the last iteration of the first algorithm back to 0).
    std::ifstream in(base / "records" / "progress.csv");
    CHECK(
        Gem::Common::Record::readCsvRow(in) ==
        std::vector<std::string>{"algorithm", "iteration", "chain_iteration", "var0", "fitness"}
    );
    std::size_t ea_rows = 0;
    std::size_t gsa_rows = 0;
    std::uint64_t ea_last_chain = 0;
    std::uint64_t gsa_first_chain = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t gsa_first_iteration = std::numeric_limits<std::uint64_t>::max();
    while(auto const row = Gem::Common::Record::readCsvRow(in)) {
        std::vector<std::string> const &fields = *row;
        REQUIRE(fields.size() == 5);
        const std::uint64_t iteration = std::stoull(fields[1]);
        const std::uint64_t chain = std::stoull(fields[2]);
        if(fields[0] == "Evolutionary Algorithm") {
            ++ea_rows;
            CHECK(chain == iteration);
            ea_last_chain = std::max(ea_last_chain, chain);
        }
        else if(fields[0] == "Generalized Simulated Annealing") {
            ++gsa_rows;
            gsa_first_chain = std::min(gsa_first_chain, chain);
            gsa_first_iteration = std::min(gsa_first_iteration, iteration);
        }
    }
    CHECK(ea_rows > 0);
    CHECK(gsa_rows > 0);
    CHECK(gsa_first_iteration == 0);
    CHECK(gsa_first_chain == ea_last_chain + 1);
    CHECK(Fs::exists(base / "records" / "progress.C"));

    recorder.setDirectory(previous_directory);
    Fs::remove_all(base);
}

/******************************************************************************/

TEST_CASE(
    "a GOptimizer chain resumed from a checkpoint of its second algorithm goes on counting",
    "[oa][goptimizer]"
) {
    // A checkpoint carries the number of chain iterations before its algorithm
    // (GOptimizationAlgorithmBase::chainOffset(); GOptimizer sets it before every algorithm
    // runs). The monitor stream of a run resumed from a checkpoint of the second algorithm of a
    // chain is cut back at the chain's iteration, not at that algorithm's own, which would drop
    // rows of the first algorithm, and the resumed rows count the chain on.
    namespace Fs = std::filesystem;
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    const Individuals::GLineFitIndividual proto(data_points);
    const auto adaption_config = Gem::Tests::lineFitAdaption(proto);
    const Fs::path base = Gem::Common::Testing::processScratchPath("geneva-chain-resume-test");
    Fs::remove_all(base);
    auto &recorder = Gem::Common::Record::recorder();
    const Fs::path previous_directory = recorder.directory();
    recorder.setDirectory(base / "records");

    // One job of GOptimizer: the algorithms of the chain, a monitor, and (if given) a checkpoint
    // to resume
    const auto run_job =
        [&](std::vector<std::shared_ptr<OA::GOptimizationAlgorithmBase>> const &chain,
            std::string const &cp_file) {
            std::vector<std::string> args{"--consumer", "threads"};
            if(not cp_file.empty()) {
                args.insert(args.end(), {"--checkpoint", cp_file});
            }
            Gem::Common::Testing::GCommandLine command_line(std::move(args));
            Gem::Geneva::GOptimizationDescription geneva;
            Gem::Courtier::GLauncherT<Genome::GGenome> launcher(
                command_line.argc(),
                command_line.argv(),
                base / "GOptimizer.json"
            );
            return launcher.run(geneva, {.produce = [&] {
                                    Gem::Geneva::GOptimizer go(geneva);
                                    if(cp_file.empty()) {
                                        go.push_back(proto.clone());
                                    }
                                    go.registerMonitor(
                                        std::make_shared<Gem::Geneva::GFitnessMonitor>()
                                    );
                                    for(auto const &alg : chain) {
                                        go.addAlgorithm(alg);
                                    }
                                    REQUIRE_NOTHROW(go.optimize());
                                    return 0;
                                }});
        };
    const auto ea = [&adaption_config](std::uint32_t max_iterations) {
        auto const alg = std::make_shared<OA::GEvolutionaryAlgorithm>();
        alg->setAdaptionConfig(adaption_config);
        alg->settings().population_size = 4;
        alg->settings().n_parents = 2;
        alg->settings().max_iterations = max_iterations;
        alg->settings().report_interval = 1;
        return alg;
    };
    const auto gsa = [](std::uint32_t max_iterations) {
        auto const alg = std::make_shared<OA::GGeneralizedSimulatedAnnealing>();
        alg->settings().n_chains = 2;
        alg->settings().max_iterations = max_iterations;
        alg->settings().max_stall_iterations = 0;
        alg->settings().report_interval = 1;
        return alg;
    };

    // Job 1: EA (iterations 0-2 = chain 0-2), then GSA (0-3 = chain 3-6) with a checkpoint each
    auto const gsa1 = gsa(4);
    gsa1->settings().checkpoint_interval = 1;
    gsa1->settings().checkpoint_directory = base.string();
    gsa1->settings().checkpoint_base_name = "chain.cp";
    gsa1->settings().checkpoint_overwrite = false;
    REQUIRE(run_job({ea(3), gsa1}, "") == 0);
    Fs::path gsa_checkpoint; // the one of GSA's iteration 1 = chain iteration 4
    for(const auto &entry : Fs::directory_iterator(base)) {
        if(entry.path().filename().string().starts_with("checkpoint-gsa-1-")) {
            gsa_checkpoint = entry.path();
        }
    }
    REQUIRE(not gsa_checkpoint.empty());

    // Job 2, a new process: GSA resumed from it (iterations 2-3 = chain 5-6), then GSA (0-1 = 7-8)
    REQUIRE(run_job({gsa(4), gsa(2)}, gsa_checkpoint.string()) == 0);

    // The file keeps job 1's rows up to the checkpoint; job 2's rows go on from there
    std::ifstream in(base / "records" / "best_fitness.csv");
    std::vector<std::string> rows;
    REQUIRE(Gem::Common::Record::readCsvRow(in)); // the header
    while(auto const row = Gem::Common::Record::readCsvRow(in)) {
        // algorithm, iteration and chain_iteration
        rows.push_back(row->at(0) + "," + row->at(1) + "," + row->at(2));
    }
    CHECK(
        rows == std::vector<std::string>{
                    "Evolutionary Algorithm,0,0",
                    "Evolutionary Algorithm,1,1",
                    "Evolutionary Algorithm,2,2",
                    "Generalized Simulated Annealing,0,3",
                    "Generalized Simulated Annealing,1,4",
                    "Generalized Simulated Annealing,2,5",
                    "Generalized Simulated Annealing,3,6",
                    "Generalized Simulated Annealing,0,7",
                    "Generalized Simulated Annealing,1,8"
                }
    );

    recorder.setDirectory(previous_directory);
    Fs::remove_all(base);
}

/******************************************************************************/

TEST_CASE(
    "a later EA of a GOptimizer chain takes more individuals than its population size",
    "[oa][goptimizer]"
) {
    // GOptimizer hands an algorithm of a chain the best individuals of the one before -- up to the
    // number of best individuals that algorithm records, 10 by default -- which may be more than
    // its population size. The EA evaluates them all in its first iteration and selects down to its
    // size, also in a Debug build.
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    const Individuals::GLineFitIndividual proto(data_points);
    Gem::Geneva::GOptimizer go;
    go.push_back(proto.clone());
    auto const gsa = std::make_shared<OA::GGeneralizedSimulatedAnnealing>();
    gsa->settings().n_chains = 2;
    gsa->settings().max_iterations = 3;
    gsa->settings().report_interval = 0;
    auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 4;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 2;
    ea->settings().report_interval = 0;
    go.addAlgorithm(gsa);
    ea->setAdaptionConfig(Gem::Tests::lineFitAdaption(proto));
    go.addAlgorithm(ea);
    REQUIRE_NOTHROW(go.optimize());
    // The EA was handed more individuals than its population size, and ran to its end
    CHECK(gsa->getBestGlobalIndividuals<Genome::GGenome>().size() > ea->configuredPopulationSize());
    CHECK(ea->iteration() == 2);
}

/******************************************************************************/

TEST_CASE("an algorithm keeps a copy of the adaption configuration it is given", "[oa]") {
    // Guards against the algorithm sharing the user's object: a change after setAdaptionConfig()
    // does not reach the run
    const GSphereOA src;
    auto given = src.testAdaptionConfig();
    auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 4;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 1;
    ea->settings().report_interval = 0;
    ea->push_back(src.clone());
    ea->setAdaptionConfig(given);
    given.groupDouble(0).gauss({.sigma = 0.25});
    REQUIRE_NOTHROW(ea->optimize());
    REQUIRE(ea->adaptionConfig());
    CHECK(ea->adaptionConfig()->doubleGroups()[0].start_sigma == 0.5);
}

TEST_CASE("individualAs() reads an individual of the population as its type", "[oa]") {
    auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 4;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 1;
    ea->settings().report_interval = 0;
    ea->push_back(GSphereOA().clone());
    REQUIRE_NOTHROW(ea->optimize());
    REQUIRE(ea->size() == 4);
    auto const &first = ea->individualAs<GSphereOA>(0);
    CHECK(first.is_processed());
    CHECK(&ea->individualAs<Genome::GGenome>(3) == &*populationOf(*ea).at(3));
    CHECK_THROWS(ea->individualAs<GSphereOA>(4));
}

TEST_CASE(
    "each algorithm of a GOptimizer chain adapts with its own copy of a configuration given to "
    "both",
    "[oa][goptimizer]"
) {
    // One adaption configuration is given to both algorithms of a chain. An EA installs its step
    // control on the configuration it works with (CSA sets every sigma_sigma to 0), not the given
    // object itself: the user's object stays as it is, and the second EA after it runs with its own
    // step control and adapts its sigma.
    const GSphereOA src;
    auto const registered = src.testAdaptionConfig();
    auto const authored = src.testAdaptionConfig(); // the same, untouched
    Gem::Geneva::GOptimizer go;
    go.push_back(src.clone());
    auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 4;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 2;
    ea->settings().report_interval = 0;
    ea->settings().step_control = OA::StepControl::CSA;
    auto const second = std::make_shared<OA::GEvolutionaryAlgorithm>();
    second->settings().population_size = 4;
    second->settings().n_parents = 2;
    second->settings().max_iterations = 2;
    second->settings().report_interval = 0;
    ea->setAdaptionConfig(registered);
    go.addAlgorithm(ea);
    second->setAdaptionConfig(registered);
    go.addAlgorithm(second);
    REQUIRE_NOTHROW(go.optimize());

    // The EA ran with CSA on a configuration of its own
    REQUIRE(ea->adaptionConfig());
    CHECK(ea->adaptionConfig()->doubleGroups()[0].gauss.sigma_sigma == 0.);

    // The user's object is as it was authored
    CHECK(
        registered.doubleGroups()[0].gauss.sigma_sigma ==
        authored.doubleGroups()[0].gauss.sigma_sigma
    );

    // The second EA adapts with the authored sigma_sigma
    REQUIRE(second->adaptionConfig());
    CHECK(
        second->adaptionConfig()->doubleGroups()[0].gauss.sigma_sigma ==
        authored.doubleGroups()[0].gauss.sigma_sigma
    );
}

/******************************************************************************/

TEST_CASE(
    "GOptimizer holds seeds and no results; its results come from getBest...()",
    "[oa][goptimizer]"
) {
    // GOptimizer is no container of individuals: no iteration, no index, no other container call
    // (after a run it would hold the last algorithm's individuals, and go[0] would look like a result)
    static_assert(not std::ranges::range<Gem::Geneva::GOptimizer>);

    const GSphereOA src;
    Gem::Geneva::GOptimizer go;
    CHECK(go.empty());
    CHECK(go.empty());
    go.push_back(src.clone());
    go.push_back(std::make_unique<GSphereOA>());
    CHECK_FALSE(go.empty());
    CHECK(go.size() == 2);
    go.clear();
    CHECK(go.empty());
    CHECK_THROWS(go.push_back(std::unique_ptr<Gem::Geneva::Genome::GGenome>{}));
    CHECK(go.empty());

    go.push_back(src.clone());
    auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 4;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 2;
    ea->settings().report_interval = 0;
    go.addAlgorithm(ea);
    go.optimize();

    // The result is read through getBest...(); the individuals GOptimizer holds after the run are
    // the last algorithm's bests, as many as getBestGlobalIndividuals()
    const auto best = go.getBestGlobalIndividual<GSphereOA>();
    REQUIRE(best);
    CHECK(best->is_processed());
    CHECK(go.size() == go.getBestGlobalIndividuals<GSphereOA>().size());
    go.clear();
    CHECK(go.empty());
}

/******************************************************************************/

TEST_CASE(
    "The accessors of the bests say that none was recorded before anything was evaluated",
    "[oa][goptimizer]"
) {
    // Guards against an empty archive reported as an internal detail ("Priority queue is empty.")
    // or read past its end
    using Catch::Matchers::ContainsSubstring;
    auto const none = ContainsSubstring("No best individual has been recorded");

    OA::GEvolutionaryAlgorithm const ea;
    CHECK_THROWS_WITH(ea.getBestGlobalIndividual<GSphereOA>(), none);
    CHECK_THROWS_WITH(ea.getBestGlobalIndividuals<GSphereOA>(), none);
    CHECK_THROWS_WITH(ea.getBestIterationIndividual<GSphereOA>(), none);
    CHECK_THROWS_WITH(ea.getBestIterationIndividuals<GSphereOA>(), none);
}

/******************************************************************************/

TEST_CASE("GOptimizer refuses a problem without parameters", "[oa][goptimizer]") {
    // A genome without parameters is refused with a message, not optimized to fitness 0 with
    // exit code 0
    using Catch::Matchers::ContainsSubstring;
    Gem::Geneva::GOptimizer go;
    go.push_back(GNoParametersOA().clone());
    auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 4;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 1;
    ea->settings().report_interval = 0;
    go.addAlgorithm(ea);
    CHECK_THROWS_WITH(
        go.optimize(),
        ContainsSubstring("GNoParametersOA") && ContainsSubstring("has no parameters") &&
            ContainsSubstring("GGenomeBuilder")
    );
}

/******************************************************************************/

namespace {
/**
 * A comma-selection EA for GSphereOA (see largeFixedStep()): its last iteration is often worse
 * than the best it found, which tells "the best found" apart from "the best at the end".
 */
std::shared_ptr<OA::GEvolutionaryAlgorithm> makeCommaEA() {
    auto ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 5;
    ea->settings().n_parents = 1;
    ea->settings().max_iterations = 6;
    ea->settings().max_stall_iterations = 0;
    ea->settings().report_interval = 0;
    ea->settings().sorting_mode =
        Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_COMMA_NU_SINGLE;
    return ea;
}

/** @brief An adaption config for GSphereOA with a large step that does not adapt */
OA::GAdaptionConfig largeFixedStep(GSphereOA const &src) {
    auto cfg = OA::makeAdaptionConfig(src);
    cfg.groupDouble(0).gauss(
        {.sigma = 0.3,
         .sigma_sigma = 0.,
         .min_sigma = 1e-3,
         .max_sigma = 1.,
         .adaption_probability = 1.}
    );
    return cfg;
}

/** @brief The fitness by which the archives order individuals */
double fitnessOf(Genome::GGenome const &ind) {
    return Gem::Geneva::minOnlyTransformedFitness(ind);
}
} // namespace

/******************************************************************************/

TEST_CASE(
    "The visits of the archives of the bests see the entries the copies are made of",
    "[oa][goptimizer]"
) {
    // A visit reads the same entries in the same order as the copying accessors return them; the
    // entries carry the algorithm's personality, the copies do not; a visitor that returns false
    // ends the visit.
    GSphereOA const src;
    auto const ea = makeCommaEA();
    ea->push_back(src.clone());
    ea->setAdaptionConfig(largeFixedStep(src));
    ea->settings().n_record_best_individuals = 4;
    ea->optimize();

    const auto parameters_of = [](Genome::GGenome const &ind) {
        return ind.parameterValues<double>();
    };
    const auto check_visit = [&](auto const &copies, auto const &visit) {
        std::size_t n_visited = 0;
        visit([&](Genome::GGenome const &entry) {
            REQUIRE(n_visited < copies.size());
            CHECK(fitnessOf(entry) == fitnessOf(*copies[n_visited]));
            CHECK(parameters_of(entry) == parameters_of(*copies[n_visited]));
            CHECK(entry.personality() != "PERSONALITY_NONE");
            CHECK(copies[n_visited]->personality() == "PERSONALITY_NONE");
            ++n_visited;
        });
        CHECK(n_visited == copies.size());

        std::size_t n_until_stop = 0;
        visit([&n_until_stop](Genome::GGenome const &) {
            ++n_until_stop;
            return false;
        });
        CHECK(n_until_stop == 1);
    };

    auto const global_copies = ea->getBestGlobalIndividuals<Genome::GGenome>();
    REQUIRE(global_copies.size() > 1);
    check_visit(global_copies, [&ea](auto visitor) { ea->visitBestGlobalIndividuals(visitor); });

    auto const iteration_copies = ea->getBestIterationIndividuals<Genome::GGenome>();
    REQUIRE(not iteration_copies.empty());
    check_visit(iteration_copies, [&ea](auto visitor) {
        ea->visitBestIterationIndividuals(visitor);
    });

    // Nothing is visited before anything was recorded
    OA::GEvolutionaryAlgorithm const empty;
    std::size_t n_visited = 0;
    empty.visitBestGlobalIndividuals([&n_visited](Genome::GGenome const &) { ++n_visited; });
    empty.visitBestIterationIndividuals([&n_visited](Genome::GGenome const &) { ++n_visited; });
    CHECK(n_visited == 0);
}

TEST_CASE(
    "GOptimizer returns the best found rather than the best of the last population",
    "[oa][goptimizer]"
) {
    // getBestGlobalIndividual(s)() return the bests of the whole run, as the algorithm recorded them
    std::size_t n_lost = 0; // runs whose last iteration was worse than the best found
    for(std::size_t run = 0; run < 20; ++run) {
        GSphereOA const src;
        Gem::Geneva::GOptimizer go;
        go.push_back(src.clone());
        auto const ea = makeCommaEA();
        ea->setAdaptionConfig(largeFixedStep(src));
        go.addAlgorithm(ea);
        // optimize() returns the optimizer itself, so a result is read in the same expression
        auto const go_bests = go.optimize().getBestGlobalIndividuals<GSphereOA>();
        auto const ea_bests = ea->getBestGlobalIndividuals<GSphereOA>();
        REQUIRE(go_bests.size() == ea_bests.size());
        for(std::size_t i = 0; i < go_bests.size(); ++i) {
            CHECK(fitnessOf(*go_bests[i]) == fitnessOf(*ea_bests[i]));
        }
        CHECK(fitnessOf(*go.getBestGlobalIndividual<GSphereOA>()) == fitnessOf(*ea_bests[0]));
        if(fitnessOf(*ea->getBestIterationIndividual<GSphereOA>()) > fitnessOf(*ea_bests[0])) {
            ++n_lost;
        }
    }
    // The case that tells the two apart occurred (stochastic: in at least one of N runs)
    CHECK(n_lost > 0);
}

/******************************************************************************/

TEST_CASE(
    "optimize() returns the optimizer itself for an algorithm and for GOptimizer",
    "[oa][goptimizer]"
) {
    // GOptimizerIT::optimize() hands back a reference to the object it ran on, so a result is read
    // in the same expression; GOptimizer does not hide the interface's optimize() with one of its
    // own.
    static_assert(std::is_same_v<
                  decltype(std::declval<OA::GEvolutionaryAlgorithm &>().optimize()),
                  OA::GOptimizationAlgorithmBase &>);
    static_assert(std::is_same_v<
                  decltype(std::declval<Gem::Geneva::GOptimizer &>().optimize()),
                  Gem::Geneva::GOptimizer &>);
    GSphereOA const src;

    SECTION("an algorithm") {
        auto const ea = makeCommaEA();
        ea->push_back(src.clone());
        ea->setAdaptionConfig(largeFixedStep(src));
        CHECK(&ea->optimize() == ea.get());

        auto const chained = makeCommaEA();
        chained->push_back(src.clone());
        chained->setAdaptionConfig(largeFixedStep(src));
        auto const best = chained->optimize().getBestGlobalIndividual<GSphereOA>();
        REQUIRE(best);
        CHECK(fitnessOf(*best) == fitnessOf(*chained->getBestGlobalIndividual<GSphereOA>()));
    }

    SECTION("GOptimizer") {
        Gem::Geneva::GOptimizer go;
        go.push_back(src.clone());
        auto const ea = makeCommaEA();
        ea->setAdaptionConfig(largeFixedStep(src));
        go.addAlgorithm(ea);
        CHECK(&go.optimize() == &go);

        Gem::Geneva::GOptimizer chained;
        chained.push_back(src.clone());
        auto const chained_ea = makeCommaEA();
        chained_ea->setAdaptionConfig(largeFixedStep(src));
        chained.addAlgorithm(chained_ea);
        auto const best = chained.optimize().getBestGlobalIndividual<GSphereOA>();
        REQUIRE(best);
        CHECK(fitnessOf(*best) == fitnessOf(*chained.getBestGlobalIndividual<GSphereOA>()));
    }
}

/******************************************************************************/

TEST_CASE(
    "a GOptimizer chain returns the best found by any of its algorithms",
    "[oa][goptimizer]"
) {
    // The bests of the first algorithm go on into the second and into its archive, so GOptimizer
    // returns the best found by either, not the best of the second algorithm's last population.
    for(std::size_t run = 0; run < 20; ++run) {
        GSphereOA const src;
        Gem::Geneva::GOptimizer go;
        go.push_back(src.clone());
        auto const first = makeCommaEA();
        auto const second = makeCommaEA();
        first->setAdaptionConfig(largeFixedStep(src));
        go.addAlgorithm(first);
        second->setAdaptionConfig(largeFixedStep(src));
        go.addAlgorithm(second);
        go.optimize();

        double const best_found = std::min(
            fitnessOf(*first->getBestGlobalIndividual<GSphereOA>()),
            fitnessOf(*second->getBestGlobalIndividual<GSphereOA>())
        );
        CHECK(fitnessOf(*go.getBestGlobalIndividual<GSphereOA>()) == best_found);
        auto const go_bests = go.getBestGlobalIndividuals<GSphereOA>();
        REQUIRE(not go_bests.empty());
        CHECK(fitnessOf(*go_bests[0]) == best_found);
        CHECK(std::ranges::is_sorted(go_bests, {}, [](auto const &ind) {
            return fitnessOf(*ind);
        }));
        // An individual that went on to the second algorithm is in both archives, but is
        // returned once
        std::set<std::vector<double>> seen;
        for(auto const &ind : go_bests) {
            auto const values = ind->parameterValues<double>();
            CHECK(seen.insert(values).second);
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "GOptimizer's iteration accessors return the last iteration of its last algorithm",
    "[oa][goptimizer]"
) {
    // Before a run there is no iteration, and both kinds of accessors say so.
    GSphereOA const src;
    Gem::Geneva::GOptimizer go;
    go.push_back(src.clone());
    auto const first = makeCommaEA();
    auto const second = makeCommaEA();
    second->settings().population_size = 6;
    second->settings().n_parents = 2; // two parents: an iteration archive of two
    first->setAdaptionConfig(largeFixedStep(src));
    go.addAlgorithm(first);
    second->setAdaptionConfig(largeFixedStep(src));
    go.addAlgorithm(second);
    CHECK_THROWS(go.getBestIterationIndividual<GSphereOA>());
    CHECK_THROWS(go.getBestGlobalIndividual<GSphereOA>());
    go.optimize();

    CHECK(
        fitnessOf(*go.getBestIterationIndividual<GSphereOA>()) ==
        second->bestIterationFitness().transformed
    );
    auto const go_bests = go.getBestIterationIndividuals<GSphereOA>();
    auto const second_bests = second->getBestIterationIndividuals<GSphereOA>();
    REQUIRE(go_bests.size() == 2);
    REQUIRE(second_bests.size() == 2);
    for(std::size_t i = 0; i < go_bests.size(); ++i) {
        CHECK(fitnessOf(*go_bests[i]) == fitnessOf(*second_bests[i]));
    }
}

/******************************************************************************/

TEST_CASE("the iteration archive takes the number of best individuals to record", "[oa]") {
    // n_record_best_individuals sets the capacity of both archives, also in a copy and in a run
    // resumed from a checkpoint. An EA with 15 parents offers 15 individuals per iteration.
    // Setting the number of best individuals resizes the global archive and the iteration archive,
    // and a checkpoint holds it, so a resume has it as well.
    namespace Fs = std::filesystem;
    namespace Individuals = Gem::Geneva::Individuals;
    constexpr std::size_t N_RECORD = Gem::Geneva::DEFAULT_N_RECORD_BEST_INDIVIDUALS + 2;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    const Individuals::GLineFitIndividual src(data_points);
    auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    ea->push_back(src.clone());
    ea->settings().population_size = 30;
    ea->settings().n_parents = 15;
    ea->settings().max_iterations = 2;
    ea->settings().report_interval = 0;
    ea->settings().n_record_best_individuals = N_RECORD;
    ea->setAdaptionConfig(Gem::Tests::lineFitAdaption(src));
    const Fs::path cp_dir = Gem::Common::Testing::processScratchPath("geneva-record-capacity-test");
    Fs::remove_all(cp_dir);
    ea->settings().checkpoint_interval = 1;
    ea->settings().checkpoint_directory = cp_dir.string();
    ea->settings().checkpoint_base_name = "capacity.cp";
    ea->optimize();
    CHECK(ea->getBestIterationIndividuals<Genome::GGenome>().size() == N_RECORD);
    CHECK(ea->getBestGlobalIndividuals<Genome::GGenome>().size() == N_RECORD);

    // One more iteration of an algorithm that continues the run
    auto const one_more_iteration = [&src](OA::GEvolutionaryAlgorithm &alg) {
        alg.settings().checkpoint_interval = 0;
        alg.settings().max_iterations = alg.iteration() + 2;
        alg.setAdaptionConfig(Gem::Tests::lineFitAdaption(src));
        alg.optimize(alg.iteration() + 1);
        return alg.getBestIterationIndividuals<Genome::GGenome>().size();
    };

    OA::GEvolutionaryAlgorithm copy(*ea);
    CHECK(one_more_iteration(copy) == N_RECORD);

    Fs::path cp;
    for(const auto &entry : Fs::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            cp = entry.path();
        }
    }
    REQUIRE(not cp.empty());
    OA::GEvolutionaryAlgorithm resumed;
    resumed.loadCheckpoint(cp);
    Fs::remove_all(cp_dir);
    CHECK(one_more_iteration(resumed) == N_RECORD);
}

/******************************************************************************/

TEST_CASE("a resumed run keeps the best-so-far record and the stall counter", "[oa]") {
    // The best-so-far record and the stall counter belong to the state of a run, which a
    // checkpoint supplies: optimize() does not reset them at the start of a resume, where a resumed
    // run would report and checkpoint only the best of its own iterations (worse than the
    // checkpoint's, where the population keeps no parents) and count stalls anew.
    // The checkpoint is edited to hold a record no fitness can reach (a squared error is >= 0) and a
    // stall counter of 7, so that the outcome is certain.
    namespace Fs = std::filesystem;
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    const Individuals::GLineFitIndividual proto(data_points);
    const auto adaption_config = Gem::Tests::lineFitAdaption(proto);

    auto const job1 = std::make_unique<OA::GEvolutionaryAlgorithm>();
    job1->push_back(proto.clone());
    job1->settings().population_size = 4;
    job1->settings().n_parents = 2;
    job1->settings().max_iterations = 2;
    job1->settings().report_interval = 0;
    job1->setAdaptionConfig(adaption_config);
    const Fs::path cp_dir = Gem::Common::Testing::processScratchPath("geneva-record-resume-test");
    Fs::remove_all(cp_dir);
    job1->settings().checkpoint_interval = 1;
    job1->settings().checkpoint_directory = cp_dir.string();
    job1->settings().checkpoint_base_name = "record.cp";
    job1->optimize();
    Fs::path cp;
    for(const auto &entry : Fs::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            cp = entry.path();
        }
    }
    REQUIRE(not cp.empty());

    std::string content = Gem::Common::loadTextDataFromFile(cp);
    const auto replace_value = [&content](const std::string &key, char end, const std::string &by) {
        const auto at = content.find("\"" + key + "\":");
        REQUIRE(at != std::string::npos);
        const auto from = at + key.size() + 3;
        content.replace(from, content.find(end, from) - from, by);
    };
    // The stalls count against the best of the attempt, which is that of the run without restarts
    for(const std::string record : {"best_known_primary_fitness_", "attempt_best_"}) {
        replace_value(record, '}', R"({"raw":"-1","transformed":"-1")");
    }
    replace_value("stall_counter_", ',', "7");
    {
        std::ofstream out(cp, std::ofstream::trunc);
        out << content;
    }

    OA::GEvolutionaryAlgorithm job2;
    job2.loadCheckpoint(cp);
    Fs::remove_all(cp_dir);
    job2.settings().checkpoint_interval = 0;
    job2.settings().max_iterations = job2.iteration() + 2; // one iteration
    job2.settings().max_stall_iterations = 0;
    job2.setAdaptionConfig(adaption_config);
    job2.optimize(job2.iteration() + 1);

    CHECK(job2.bestGlobalFitness().raw == -1.); // the record went on
    CHECK(job2.stallCounter() == 8);            // and so did the stall count
}

/******************************************************************************/

TEST_CASE("a reset after a loaded checkpoint starts a run of its own", "[oa]") {
    // resetToOptimizationStart() clears the mark "resumed from a checkpoint" as well as the
    // population and the records. Kept, the next optimize() would take the reset record (0, 0) as
    // the best fitness known: no fitness of a minimized, positive function is better, so the record
    // would never follow the run and every iteration would count as a stall.
    namespace Fs = std::filesystem;
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 1.}, {1., 3.}, {2., 2.}};
    const Individuals::GLineFitIndividual proto(
        data_points
    ); // no line fits: the squared error is > 0
    const auto adaption_config = Gem::Tests::lineFitAdaption(proto);

    auto const job1 = std::make_unique<OA::GEvolutionaryAlgorithm>();
    job1->push_back(proto.clone());
    job1->settings().population_size = 4;
    job1->settings().n_parents = 2;
    job1->settings().max_iterations = 2;
    job1->settings().report_interval = 0;
    job1->setAdaptionConfig(adaption_config);
    const Fs::path cp_dir =
        Gem::Common::Testing::processScratchPath("geneva-reset-after-resume-test");
    Fs::remove_all(cp_dir);
    job1->settings().checkpoint_interval = 1;
    job1->settings().checkpoint_directory = cp_dir.string();
    job1->settings().checkpoint_base_name = "reset.cp";
    job1->optimize();
    Fs::path cp;
    for(const auto &entry : Fs::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            cp = entry.path();
        }
    }
    REQUIRE(not cp.empty());

    OA::GEvolutionaryAlgorithm job2;
    job2.loadCheckpoint(cp);
    Fs::remove_all(cp_dir);
    REQUIRE(job2.resumedFromCheckpoint());
    job2.resetToOptimizationStart();
    CHECK_FALSE(job2.resumedFromCheckpoint());

    job2.push_back(proto.clone());
    job2.settings().checkpoint_interval = 0;
    job2.settings().max_iterations = 3;
    job2.settings().max_stall_iterations = 0;
    job2.settings().report_interval = 0;
    job2.setAdaptionConfig(adaption_config);
    job2.optimize();

    const double record = job2.bestGlobalFitness().raw;
    CHECK(record > 0.); // a fitness of this run, not the reset value
    const auto best = job2.getBestGlobalIndividual<Individuals::GLineFitIndividual>();
    REQUIRE(best);
    CHECK(record == best->rawFitness(0));
}

/******************************************************************************/

TEST_CASE("a checkpoint names its algorithm inside the file", "[oa]") {
    // The algorithm's mnemonic is the file's first field: a renamed checkpoint loads, and a file
    // named after another algorithm is not taken for one of it.
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    auto const dir = Gem::Common::Testing::processScratchPath("geneva-checkpoint-names");
    std::filesystem::create_directories(dir);

    OA::GEvolutionaryAlgorithm ea;
    ea.push_back(Individuals::GLineFitIndividual(data_points).clone());
    ea.push_back(Individuals::GLineFitIndividual(data_points).clone());

    // A checkpoint under a name of the user's choice loads
    auto const renamed = dir / "my-run-of-today.cp";
    ea.saveCheckpoint(renamed);
    OA::GEvolutionaryAlgorithm from_renamed;
    CHECK(OA::GOptimizationAlgorithmBaseTestAccess::checkpointFits(from_renamed, renamed));
    REQUIRE_NOTHROW(from_renamed.loadCheckpoint(renamed));
    CHECK(from_renamed.size() == ea.size());
    std::filesystem::remove(renamed);

    // A checkpoint of another algorithm is refused, whatever its name says
    OA::GSwarmAlgorithm swarm;
    swarm.push_back(Individuals::GLineFitIndividual(data_points).clone());
    auto const misnamed = dir / "checkpoint-ea-0-0-misnamed.cp";
    swarm.saveCheckpoint(misnamed);
    OA::GEvolutionaryAlgorithm into_ea;
    CHECK_FALSE(OA::GOptimizationAlgorithmBaseTestAccess::checkpointFits(into_ea, misnamed));
    CHECK_THROWS_WITH(
        into_ea.loadCheckpoint(misnamed),
        Catch::Matchers::ContainsSubstring("was written by the algorithm swarm") &&
            Catch::Matchers::ContainsSubstring("not by this one (ea)")
    );
    std::filesystem::remove_all(dir);
}

namespace {
/** @brief Writes a file anew @param p The file @param text Its text */
void writeFileText(std::filesystem::path const &p, std::string const &text) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << text;
}
/** @brief Replaces the one occurrence of @p what in @p text by @p with (same length) */
void replaceOnce(std::string &text, std::string const &what, std::string const &with) {
    const auto at = text.find(what);
    REQUIRE(at != std::string::npos);
    REQUIRE(text.find(what, at + 1) == std::string::npos);
    REQUIRE(what.size() == with.size());
    text.replace(at, what.size(), with);
}
} // namespace

TEST_CASE("a checkpoint names the Geneva that wrote it and loads with another commit", "[oa]") {
    // A checkpoint stores the version and the commit of the Geneva that wrote it. They are not
    // compared: a checkpoint of another commit loads when its format fits.
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    const std::string commit{Gem::Common::gemCommit()};
    const std::string foreign_commit(commit.size(), 'f');

    for(auto const mode :
        {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
        INFO("serialization mode " << Gem::Common::enumName(mode));
        auto const cp = Gem::Common::Testing::processScratchPath("checkpoint-ea-foreign-commit.cp");
        OA::GEvolutionaryAlgorithm ea;
        ea.settings().checkpoint_format = mode;
        ea.push_back(Individuals::GLineFitIndividual(data_points).clone());
        ea.push_back(Individuals::GLineFitIndividual(data_points).clone());
        ea.saveCheckpoint(cp);

        std::string text = Gem::Common::loadTextDataFromFile(cp);
        CHECK(text.contains(GEM_VERSION_STRING));
        replaceOnce(text, commit, foreign_commit);
        writeFileText(cp, text);

        OA::GEvolutionaryAlgorithm resumed;
        resumed.settings().checkpoint_format = mode;
        CHECK(OA::GOptimizationAlgorithmBaseTestAccess::checkpointFits(resumed, cp));
        REQUIRE_NOTHROW(resumed.loadCheckpoint(cp));
        CHECK(resumed.size() == ea.size());
        std::filesystem::remove(cp);
    }
}

TEST_CASE("a checkpoint that does not load names the Geneva that wrote it and this one", "[oa]") {
    // A checkpoint that cannot be read says which Geneva (version and commit) wrote it and which
    // one reads it, so a user can tell a damaged file from one of another version.
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    const std::string commit{Gem::Common::gemCommit()};
    const std::string foreign_commit(commit.size(), 'f');
    auto const cp = Gem::Common::Testing::processScratchPath("checkpoint-ea-damaged.cp");

    OA::GEvolutionaryAlgorithm ea;
    ea.settings().checkpoint_format = Gem::Common::SerializationMode::BINARY;
    ea.push_back(Individuals::GLineFitIndividual(data_points).clone());
    ea.saveCheckpoint(cp);

    // Written by another commit, and cut off behind its head: the algorithm cannot be read
    std::string text = Gem::Common::loadTextDataFromFile(cp);
    replaceOnce(text, commit, foreign_commit);
    const auto end_of_head = text.find(foreign_commit) + foreign_commit.size();
    writeFileText(cp, text.substr(0, end_of_head + (text.size() - end_of_head) / 2));

    OA::GEvolutionaryAlgorithm resumed;
    resumed.settings().checkpoint_format = Gem::Common::SerializationMode::BINARY;
    const std::string both = std::format(
        "written by Geneva {} ({}), this is {} ({})",
        GEM_VERSION_STRING,
        foreign_commit,
        GEM_VERSION_STRING,
        commit
    );
    std::string message;
    try {
        resumed.loadCheckpoint(cp);
    }
    catch(Gem::Common::GException const &e) {
        message = e.what();
    }
    // The two Genevas come first, then what failed and the underlying error
    const auto at_both = message.find(both);
    REQUIRE(at_both != std::string::npos);
    CHECK(at_both < message.find("Failed to read the checkpoint file"));
    CHECK(message.contains("Underlying error: "));
    std::filesystem::remove(cp);
}

TEST_CASE("a checkpoint with bytes behind it is refused", "[oa]") {
    // Two files in one, or the checkpoint of a Geneva whose algorithm has more members: the binary
    // codec read the first part and said nothing, while JSON refused the file.
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    auto const cp = Gem::Common::Testing::processScratchPath("checkpoint-ea-longer.cp");
    for(auto const mode :
        {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
        INFO(Gem::Common::enumName(mode));
        OA::GEvolutionaryAlgorithm ea;
        ea.settings().checkpoint_format = mode;
        ea.push_back(Individuals::GLineFitIndividual(data_points).clone());
        ea.saveCheckpoint(cp);
        std::string const text = Gem::Common::loadTextDataFromFile(cp);

        OA::GEvolutionaryAlgorithm resumed;
        resumed.settings().checkpoint_format = mode;
        resumed.loadCheckpoint(cp); // as written it loads
        CHECK(resumed.size() == ea.size());

        writeFileText(cp, text + text);
        std::string message;
        try {
            resumed.loadCheckpoint(cp);
        }
        catch(Gem::Common::GException const &e) {
            message = e.what();
        }
        CHECK(message.contains("Failed to read the checkpoint file"));
        if(mode == Gem::Common::SerializationMode::BINARY) {
            CHECK(message.contains(std::format("{} byte(s) follow the value", text.size())));
        }
    }
    std::filesystem::remove(cp);
}

TEST_CASE("a checkpoint read in another format than it was written names the format", "[oa]") {
    // A checkpoint written in one format and read with checkpoint_format naming another fails at
    // its first byte; the message names the format setting as a possible cause.
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    auto const cp = Gem::Common::Testing::processScratchPath("checkpoint-ea-format.cp");

    OA::GEvolutionaryAlgorithm ea;
    ea.settings().checkpoint_format = Gem::Common::SerializationMode::BINARY;
    ea.push_back(Individuals::GLineFitIndividual(data_points).clone());
    ea.saveCheckpoint(cp);

    OA::GEvolutionaryAlgorithm resumed;
    resumed.settings().checkpoint_format = Gem::Common::SerializationMode::JSON;
    std::string message;
    try {
        resumed.loadCheckpoint(cp);
    }
    catch(Gem::Common::GException const &e) {
        message = e.what();
    }
    CHECK(message.contains("checkpoint_format"));
    CHECK(message.contains("(JSON)"));
    std::filesystem::remove(cp);
}

/******************************************************************************/

TEST_CASE("an algorithm states its identity once and on itself", "[oa]") {
    // The mnemonic lives on the algorithm (oa_mnemonic); its factory, the store key and the
    // algorithm object all report that one string.
    OA::GNelderMead const nm;
    CHECK(nm.algorithmMnemonic() == "nm");
    CHECK(nm.algorithmName() == "Nelder-Mead Simplex");
    CHECK(OA::GOptimizationAlgorithmFactoryT<OA::GNelderMead>{}.mnemonic() == "nm");
    std::shared_ptr<Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase>> stored;
    REQUIRE(Gem::Geneva::oaFactoryStore()->get("nm", stored));
    REQUIRE(stored);
    CHECK(stored->mnemonic() == "nm");

    OA::GEvolutionaryAlgorithm const ea;
    CHECK(ea.algorithmMnemonic() == "ea");

    // The meta-EA states its own name, not "Evolutionary Algorithm", and inherits the EA's
    // mnemonic, which it does not restate.
    OA::GMetaEvolutionaryAlgorithm const meta;
    CHECK(meta.algorithmName() == "Meta Evolutionary Algorithm");
    CHECK(meta.algorithmMnemonic() == "ea");
}

/******************************************************************************/

TEST_CASE("a Nelder-Mead checkpoint keeps its individuals' position personalities", "[oa]") {
    // Nelder-Mead installs the shared GPositionPersonalityTraits rather than a traits class of its own.
    // A checkpoint restores that personality with its position, and the check that a checkpoint belongs
    // to this algorithm reads the algorithm named in the file, not the personality type of its individuals.
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};

    OA::GNelderMead nm;
    for(std::size_t i = 0; i < 3; ++i) {
        nm.push_back(Individuals::GLineFitIndividual(data_points).clone());
        auto personality = std::make_unique<OA::GPositionPersonalityTraits>();
        personality->setPopulationPosition(i + 7);
        populationOf(nm).at(i)->setPersonality(std::move(personality));
    }

    auto const cp = Gem::Common::Testing::processScratchPath("nm-position-personality.cp");
    nm.saveCheckpoint(cp);

    OA::GNelderMead resumed;
    CHECK(OA::GOptimizationAlgorithmBaseTestAccess::checkpointFits(resumed, cp));
    REQUIRE_NOTHROW(resumed.loadCheckpoint(cp));
    REQUIRE(resumed.size() == 3);
    for(std::size_t i = 0; i < 3; ++i) {
        auto const &personality =
            populationOf(resumed).at(i)->personalityTraits<OA::GPositionPersonalityTraits>();
        CHECK(personality.name() == "GPositionPersonalityTraits");
        CHECK(personality.populationPosition() == i + 7);
    }

    // Another algorithm refuses the file
    OA::GConjugateGradientDescent cgd;
    CHECK_FALSE(OA::GOptimizationAlgorithmBaseTestAccess::checkpointFits(cgd, cp));
    CHECK_THROWS_WITH(
        cgd.loadCheckpoint(cp),
        Catch::Matchers::ContainsSubstring("was written by the algorithm nm")
    );
    std::filesystem::remove(cp);
}

/******************************************************************************/

TEST_CASE("a checkpoint refuses a serialization mode that is not one of the two", "[oa]") {
    // A checkpoint is not written or read as JSON in a mode that names no codec.
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    auto const cp = Gem::Common::Testing::processScratchPath("checkpoint-unknown-mode-test.cp");
    auto const unknown = static_cast<Gem::Common::SerializationMode>(99);

    OA::GEvolutionaryAlgorithm ea;
    ea.push_back(Individuals::GLineFitIndividual(data_points).clone());
    ea.settings().checkpoint_format = Gem::Common::SerializationMode::JSON;
    ea.saveCheckpoint(cp);

    ea.settings().checkpoint_format = unknown;
    CHECK_THROWS_AS(ea.saveCheckpoint(cp), Gem::Common::GException);

    OA::GEvolutionaryAlgorithm resumed;
    resumed.settings().checkpoint_format = unknown;
    CHECK_THROWS_WITH(
        resumed.loadCheckpoint(cp),
        Catch::Matchers::ContainsSubstring("unknown serialization mode")
    );
    std::filesystem::remove(cp);
}

/******************************************************************************/

TEST_CASE("an empty checkpoint file is reported as empty", "[oa]") {
    // An empty checkpoint file -- left by a job that was killed while it wrote one in place -- is
    // reported as empty, not as "usually means the individual type ... is not available".
    const std::filesystem::path cp =
        Gem::Common::Testing::processScratchPath("checkpoint-ea-0-0-emptytest.cp");
    {
        std::ofstream const create(cp, std::ofstream::trunc);
    }

    OA::GEvolutionaryAlgorithm ea;
    CHECK_THROWS_WITH(
        ea.loadCheckpoint(cp),
        Catch::Matchers::ContainsSubstring("The file is empty") &&
            not Catch::Matchers::ContainsSubstring("individual")
    );
    std::filesystem::remove(cp);
}

/******************************************************************************/

TEST_CASE(
    "a GOptimizer resumed from a checkpoint does not add its own individuals to the population",
    "[oa][goptimizer]"
) {
    // A program that registers its individual with GOptimizer::push_back() (instead of a content
    // creator) and is started again with --checkpoint: the checkpoint brings the whole population.
    // GOptimizer does not add its own individuals to the restored population as well, where the
    // algorithm would stop with "Size of data vector (5) should be 4".
    namespace Fs = std::filesystem;
    namespace Individuals = Gem::Geneva::Individuals;
    const std::vector<std::tuple<double, double>> data_points{{0., 0.}, {1., 1.}, {2., 2.}};
    const Individuals::GLineFitIndividual proto(data_points);
    const auto adaption_config = Gem::Tests::lineFitAdaption(proto);

    const Fs::path base = Gem::Common::Testing::processScratchPath("geneva-goptimizer-resume-test");
    Fs::remove_all(base);

    // Job 1: a short run whose last checkpoint is the final one
    auto const job1 = std::make_unique<OA::GEvolutionaryAlgorithm>();
    job1->push_back(proto.clone());
    job1->settings().population_size = 4;
    job1->settings().n_parents = 2;
    job1->settings().max_iterations = 2;
    job1->settings().report_interval = 0;
    job1->setAdaptionConfig(adaption_config);
    job1->settings().checkpoint_interval = 1;
    job1->settings().checkpoint_directory = (base / "checkpoints").string();
    job1->settings().checkpoint_base_name = "resume.cp";
    job1->optimize();
    Fs::path final_checkpoint;
    for(const auto &entry : Fs::directory_iterator(base / "checkpoints")) {
        if(entry.path().filename().string().contains("-final-")) {
            final_checkpoint = entry.path();
        }
    }
    REQUIRE(not final_checkpoint.empty());

    // Job 2: GOptimizer with --checkpoint and an individual of its own
    Gem::Common::Testing::GCommandLine command_line(
        {"--consumer", "threads", "--checkpoint", final_checkpoint.string()}
    );
    {
        Gem::Geneva::GOptimizationDescription geneva;
        Gem::Courtier::GLauncherT<Genome::GGenome> launcher(
            command_line.argc(),
            command_line.argv(),
            base / "GOptimizer.json"
        );
        const int code =
            launcher.run(geneva, {.produce = [&] {
                             Gem::Geneva::GOptimizer go(geneva);
                             go.push_back(proto.clone());
                             auto const job2 = std::make_shared<OA::GEvolutionaryAlgorithm>();
                             job2->settings().population_size = 4;
                             job2->settings().n_parents = 2;
                             job2->settings().max_iterations =
                                 3; // job 2's own limit: one iteration after job 1's last
                             job2->settings().report_interval = 0;
                             job2->setAdaptionConfig(adaption_config);
                             go.addAlgorithm(job2);
                             REQUIRE_NOTHROW(go.optimize());
                             CHECK(go.getBestGlobalIndividual<Individuals::GLineFitIndividual>());
                             return 0;
                         }});
        REQUIRE(code == 0);
    }

    Fs::remove_all(base);
}

/******************************************************************************/

TEST_CASE("EA runs with the adaption config it was given", "[flat][oa]") {
    // An algorithm uses an adaption config handed to it (GOptimizer hands it the one it holds for
    // the algorithm's type) instead of deriving a default from the genome layout. The given start
    // sigma 0.123 differs from every default, so a run that derived its own config (or dropped the
    // given one) shows another value. That the run converges with such a config is shown by
    // "Evolutionary algorithm optimizes a flat individual".
    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->settings().population_size = 6;
    pop->settings().n_parents = 2;
    pop->settings().max_iterations = 2;
    pop->settings().report_interval = 100000;

    auto ind = GSphereOA().clone();
    auto const &flat = dynamic_cast<Genome::GGenome &>(*ind);
    OA::GAdaptionConfig cfg(flat);
    cfg.groupDouble(0).gauss(
        {.sigma = 0.123,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-3,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    );

    pop->push_back(std::move(ind));
    pop->setAdaptionConfig(cfg);
    REQUIRE_NOTHROW(pop->optimize());

    auto const *const used = pop->adaptionConfig();
    REQUIRE(used);
    REQUIRE(used->doubleGroups().size() == 1);
    CHECK(used->doubleGroups()[0].has_gauss);
    CHECK(used->doubleGroups()[0].start_sigma == 0.123);
}

/******************************************************************************/

TEST_CASE("EA rejects an adaption config built for a different genome", "[flat][oa]") {
    namespace Individuals = Gem::Geneva::Individuals;

    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->settings().population_size = 6;
    pop->settings().n_parents = 2;
    pop->settings().max_iterations = 2;
    pop->settings().report_interval = 100000;
    pop->push_back(GSphereOA().clone()); // genome: a 5-double group

    // A config built from a structurally DIFFERENT genome (a line fit: 2 doubles) must be rejected when
    // the algorithm validates it against its population's genome at setup.
    Individuals::GLineFitIndividual other(
        std::vector<std::tuple<double, double>>{{0., 0.}, {1., 1.}}
    );
    auto const &oflat = dynamic_cast<Genome::GGenome &>(other);
    OA::GAdaptionConfig const cfg(oflat);

    pop->setAdaptionConfig(cfg);
    // checkConsistency rejects the mismatched config at init()
    CHECK_THROWS_WITH(
        pop->optimize(),
        Catch::Matchers::ContainsSubstring("mismatch on the double channel")
    );
}

/******************************************************************************/

TEST_CASE("An adapting algorithm without an adaption config derives the default", "[flat][oa]") {
    // Given no OA-owned config, an adapting algorithm derives one from the genome
    // (defaultAdaptionConfig(): a Gauss adaptor on every floating-point group) and runs with it.
    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->settings().population_size = 6;
    pop->settings().n_parents = 2;
    pop->settings().max_iterations = 2;
    pop->settings().report_interval = 100000;
    pop->push_back(GSphereOA().clone());
    REQUIRE_NOTHROW(pop->optimize());

    auto const *const cfg = pop->adaptionConfig();
    REQUIRE(cfg);
    REQUIRE(cfg->doubleGroups().size() == 1);
    CHECK(cfg->doubleGroups()[0].has_gauss);
    CHECK(cfg->doubleGroups()[0].start_sigma == OA::GaussSettings{}.sigma);
}

/******************************************************************************/

TEST_CASE("defaultAdaptionConfig() gives every group of every channel an adaptor", "[flat][oa]") {
    auto const cfg = OA::defaultAdaptionConfig(GAllChannelsOA());
    CHECK(std::ranges::all_of(cfg.doubleGroups(), [](auto const &x) { return x.has_gauss; }));
    CHECK(std::ranges::all_of(cfg.floatGroups(), [](auto const &x) { return x.has_gauss; }));
    CHECK(std::ranges::all_of(cfg.int32Groups(), [](auto const &x) { return x.has_gauss; }));
    CHECK(std::ranges::all_of(cfg.boolGroups(), [](auto const &x) { return x.has_flip; }));
    // The group the genome marks NEVER keeps its mark
    CHECK_FALSE(cfg.doubleGroups().back().active);
    CHECK_NOTHROW(OA::checkActiveGroupsHaveAdaptors(cfg, "ea"));
}

/******************************************************************************/

TEST_CASE(
    "A given adaption config that leaves an active group without an adaptor is refused",
    "[flat][oa]"
) {
    // Guards against such a group being skipped silently (the run would end with exit code 0
    // and nothing changed).
    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->settings().population_size = 6;
    pop->settings().n_parents = 2;
    pop->settings().max_iterations = 2;
    pop->settings().report_interval = 100000;
    GSphereOA const src;
    pop->push_back(src.clone());
    pop->setAdaptionConfig(OA::makeAdaptionConfig(src)); // no adaptor

    try {
        pop->optimize();
        FAIL("a configuration without an adaptor on an active group was accepted");
    }
    catch(Gem::Common::GException const &e) {
        std::string const what = e.what();
        CHECK(what.contains("\"ea\""));
        CHECK(what.contains("double group 0"));
        CHECK(what.contains("groupDouble(0).gauss"));
        CHECK(what.contains("AdaptionMode::NEVER"));
    }

    // The second way out: the group is marked as fixed on the configuration
    auto fixed = OA::makeAdaptionConfig(src);
    fixed.groupDouble(0).adaptionMode(Gem::Geneva::AdaptionMode::NEVER);
    CHECK_NOTHROW(OA::checkActiveGroupsHaveAdaptors(fixed, "ea"));
}

/******************************************************************************/

namespace {
/** @brief An EA in the Metropolis replacement mode on GSphereOA, with 6 parents */
std::shared_ptr<OA::GEvolutionaryAlgorithm>
metropolisEA(std::size_t population_size, std::uint32_t max_iterations) {
    auto const pop = std::make_shared<OA::GEvolutionaryAlgorithm>();
    pop->settings().sorting_mode = OA::SortingMode::METROPOLIS_SINGLE;
    pop->settings().population_size = population_size;
    pop->settings().n_parents = 6;
    pop->settings().max_iterations = max_iterations;
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 100000;
    GSphereOA const src;
    pop->push_back(src.clone());
    pop->setAdaptionConfig(src.testAdaptionConfig());
    return pop;
}
} // namespace

TEST_CASE("The Metropolis replacement of the EA optimizes a flat individual", "[flat][oa][ea]") {
    // A machinery check (Invariant 22): the mode drives the flat genome from the f = 45 start well
    // below it. The bar is loose on purpose; it is not a measure of convergence quality.
    auto const pop = metropolisEA(18, 120);
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GSphereOA>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 20.0);
}

/******************************************************************************/

TEST_CASE(
    "The Metropolis replacement of the EA refuses a population with fewer children than parents",
    "[flat][oa][ea]"
) {
    // The replacement pairs every parent with one of the n_parents best children, so the size check
    // asks for n_parents children, not one: with 6 parents and 4 children the pairing would run past
    // the end of the population.
    CHECK_THROWS_WITH(
        metropolisEA(10, 3)->optimize(),
        Catch::Matchers::ContainsSubstring("is below 2 * n_parents = 12") &&
            Catch::Matchers::ContainsSubstring("METROPOLIS_SINGLE")
    );
    // As many children as parents is the smallest population that works
    CHECK_NOTHROW(metropolisEA(12, 3)->optimize());
}

/******************************************************************************/

TEST_CASE(
    "The Metropolis replacement of the EA checks its temperature and cooling",
    "[flat][oa][ea]"
) {
    // checkSettings() accepts a positive start temperature and a cooling factor inside ]0, 1[ and
    // refuses each value outside, naming the key: a factor >= 1 would never cool, one <= 0 is
    // meaningless. A red means that a value which does not fit reaches a run, or that a fitting one
    // is refused.
    using Catch::Matchers::ContainsSubstring;
    auto ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    ea->settings().sorting_mode = OA::SortingMode::METROPOLIS_SINGLE;
    CHECK_NOTHROW(ea->checkSettings()); // the defaults
    ea->settings().metropolis_temperature = 5.0;
    ea->settings().metropolis_cooling = 0.7;
    CHECK_NOTHROW(ea->checkSettings());

    const auto refused = [&ea](auto change, std::string const &what) {
        const auto kept = ea->settings();
        change(ea->settings());
        CHECK_THROWS_WITH(ea->checkSettings(), ContainsSubstring(what));
        ea->settings() = kept;
        CHECK_NOTHROW(ea->checkSettings());
    };
    refused(
        [](auto &s) { s.metropolis_temperature = 0.0; },
        "metropolis_temperature is 0; it must be > 0"
    );
    refused(
        [](auto &s) { s.metropolis_temperature = -1.0; },
        "metropolis_temperature is -1; it must be > 0"
    );
    for(double const c : {0.0, 1.0, 1.5, -0.1}) {
        refused(
            [c](auto &s) { s.metropolis_cooling = c; },
            std::format("metropolis_cooling is {}; it must lie in ]0, 1[", c)
        );
    }
}

/******************************************************************************/

TEST_CASE(
    "The Metropolis replacement of the EA cools geometrically and floors above zero",
    "[flat][oa][ea]"
) {
    // Geometric cooling: the temperature after the run is metropolis_temperature *
    // metropolis_cooling^N, strictly decreasing and still positive. A strictly positive floor
    // matters because the acceptance divides by the temperature.
    {
        auto const pop = metropolisEA(18, 40);
        pop->settings().metropolis_temperature = 10.0;
        pop->settings().metropolis_cooling = 0.5;
        pop->optimize();

        const double t = pop->metropolisTemperature();
        CHECK(std::isfinite(t));
        CHECK(t > 0.0);
        CHECK(t == Catch::Approx(10.0 * std::pow(0.5, 40)));
    }

    // Driven hard into the subnormal range, the temperature clamps to a positive floor and never
    // becomes 0 or non-finite
    {
        auto const pop = metropolisEA(18, 50);
        pop->settings().metropolis_temperature = 1.0e-305;
        pop->settings().metropolis_cooling = 0.1;
        pop->optimize();

        const double t = pop->metropolisTemperature();
        CHECK(std::isfinite(t));
        CHECK(t == std::numeric_limits<double>::min());
    }
}

/******************************************************************************/

TEST_CASE(
    "The Metropolis temperature of the EA survives a checkpoint and a resumed run cools on",
    "[flat][oa][ea]"
) {
    // The temperature is run state: a run resumed from a checkpoint goes on from the temperature it
    // was saved with, not from the start temperature of the settings
    auto const pop = metropolisEA(12, 3);
    pop->settings().metropolis_temperature = 8.0;
    pop->settings().metropolis_cooling = 0.5;
    pop->optimize();
    REQUIRE(pop->metropolisTemperature() == Catch::Approx(1.0));

    auto const dir = Gem::Common::Testing::processScratchPath("geneva-metropolis-checkpoint");
    std::filesystem::create_directories(dir);
    auto const file = dir / "metropolis.cp";
    pop->saveCheckpoint(file);

    OA::GEvolutionaryAlgorithm resumed;
    resumed.loadCheckpoint(file);
    CHECK(resumed.metropolisTemperature() == Catch::Approx(1.0));
    std::filesystem::remove_all(dir);
}

/******************************************************************************/

TEST_CASE("Swarm optimization optimizes a flat individual", "[flat][oa]") {
    // A machinery check (Invariant 22): the algorithm drives the flat genome from the f = 45 start
    // well below it. The bar is loose on purpose; it is not a measure of convergence quality.
    auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
    pop->settings().n_neighborhoods = 3;
    pop->settings().n_neighborhood_members = 6; // 3 neighborhoods x 6 members
    pop->settings().max_iterations = 120;
    pop->settings().report_interval = 100000;
    pop->push_back(GSphereOA().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GSphereOA>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 20.0);
}

/******************************************************************************/

TEST_CASE("Swarm optimization refuses a genome without floating-point parameters", "[flat][oa]") {
    // The swarm moves floating-point parameters only, as the other algorithms that refuse such a
    // genome; guards against a run that silently leaves every parameter where it started.
    auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
    pop->settings().n_neighborhoods = 2;
    pop->settings().n_neighborhood_members = 2;
    pop->settings().max_iterations = 2;
    pop->settings().report_interval = 0;
    pop->push_back(GScanIntProbe().clone());
    CHECK_THROWS_WITH(
        pop->optimize(),
        Catch::Matchers::ContainsSubstring("exposes no floating point parameters")
    );
}

/******************************************************************************/

TEST_CASE(
    "Swarm neighborhood-best accessor hands out a sole-owned copy and not the stored best",
    "[flat][oa]"
) {
    // getBestNeighborhoodIndividual<>() clones like its getBest*-named siblings: it does not return
    // a co-owning handle to the algorithm's own stored best, mutable behind its back. Pin both
    // halves: the caller owns a fresh copy, and mutating it leaves the algorithm's
    // stored best untouched (a second retrieval still shows the original values).
    auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
    pop->settings().n_neighborhoods = 2;
    pop->settings().n_neighborhood_members = 4;
    pop->settings().max_iterations = 10;
    pop->settings().report_interval = 100000;
    pop->push_back(GSphereOA().clone());
    pop->optimize();

    std::unique_ptr<GSphereOA> first = pop->getBestNeighborhoodIndividual<GSphereOA>(0);
    REQUIRE(first);
    auto const original_values = first->parameterValues<double>();
    REQUIRE_FALSE(original_values.empty());

    // Mutate the handed-out copy (within the sphere's bounded range [-5,5), which
    // setParameterValues enforces); the algorithm's stored best must not see it
    std::vector<double> mutated = original_values;
    mutated[0] = (original_values[0] < 0.25) ? 4.5 : -4.5; // guaranteed different, in range
    first->setParameterValues<double>(mutated);

    auto second = pop->getBestNeighborhoodIndividual<GSphereOA>(0);
    REQUIRE(second);
    auto const second_values = second->parameterValues<double>();
    CHECK(second_values[0] == original_values[0]);
    CHECK(second.get() != first.get()); // distinct objects, each solely owned
}

/******************************************************************************/

TEST_CASE(
    "Swarm load() reproduces a POPULATED state (neighborhood + global bests past iteration 0)",
    "[flat][oa]"
) {
    // The neighborhood bests (neighborhood_bests_cnt_) and the global best (global_best_ptr_) are
    // deep-cloned and compared through the generic cloneable-member policies. Run a swarm several
    // iterations so those bests are populated (afterFirstIteration, non-null), then pin that load()
    // into a fresh swarm reproduces the whole state and compares EQUAL. A fresh swarm (null bests)
    // is already covered by the [serialization] safety-net; this covers the populated path.
    auto const original = std::make_unique<OA::GSwarmAlgorithm>();
    original->settings().n_neighborhoods = 3;
    original->settings().n_neighborhood_members = 6;
    original->settings().max_iterations = 20;
    original->settings().report_interval = 100000;
    original->push_back(GSphereOA().clone());
    original->optimize();
    REQUIRE(
        original->getBestGlobalIndividual<GSphereOA>()
    ); // it ran -> the bests are populated, non-null

    OA::GSwarmAlgorithm restored;
    REQUIRE_NOTHROW(restored.load(*original)); // folded load_: clones the bests
    CHECK_NOTHROW(
        restored.compare(*original, Gem::Common::Expectation::EQUALITY, 0.)
    ); // folded compare_: bests compared
}

/******************************************************************************/

TEST_CASE("Swarm: a stored personal best carries no personality of its own", "[flat][oa]") {
    // On every improvement the swarm registers the particle as its personal best. A copy of it
    // carries the particle's OA scratch (Inv 6), i.e. the personality holding the previous personal
    // best; the stored best must be a bare individual, or each improvement would nest the previous
    // best one level deeper and every copy of the particle would grow for the rest of the run.
    GSphereOA particle;
    particle.setPersonality(std::make_unique<OA::GSwarmAlgorithmPersonalityTraits>());
    particle.process();
    auto &traits = particle.personalityTraits<OA::GSwarmAlgorithmPersonalityTraits>();

    for(std::size_t k = 0; k < 5; k++) {
        traits.registerPersonalBest(particle); // what each improvement does
        REQUIRE(traits.personalBest());
        CHECK(traits.personalBest()->personality() == "PERSONALITY_NONE");
    }
}

/******************************************************************************/

TEST_CASE("Swarm: the stored neighborhood bests carry no personality", "[flat][oa]") {
    // The neighborhood bests (and the global best cloned from them) are copies of particles; they too
    // must not carry a particle's personality with its personal best into every copy and checkpoint.
    auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
    pop->settings().n_neighborhoods = 2;
    pop->settings().n_neighborhood_members = 4;
    pop->settings().max_iterations = 20;
    pop->settings().report_interval = 100000;
    pop->push_back(GSphereOA().clone());
    pop->optimize();

    for(std::size_t n = 0; n < 2; n++) {
        auto nb = pop->getBestNeighborhoodIndividual<GSphereOA>(n);
        REQUIRE(nb);
        CHECK(nb->personality() == "PERSONALITY_NONE");
    }
}

/******************************************************************************/

TEST_CASE("Swarm tolerates a frozen (equal-bound) parameter", "[flat][oa]") {
    // A fixed parameter: a dimension with upper == lower has a velocity
    // range of l*(upper-lower) == 0; pruneVelocity() must clamp it to zero instead of throwing, and the
    // constrained fold must map the frozen value to its single point instead of dividing by a zero range.
    auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
    pop->settings().n_neighborhoods = 3;
    pop->settings().n_neighborhood_members = 6;
    pop->settings().max_iterations = 60;
    pop->settings().report_interval = 100000;
    pop->push_back(GFrozenOA().clone());
    CHECK_NOTHROW(pop->optimize()); // must NOT crash on the frozen dimension

    auto best = pop->getBestGlobalIndividual<GFrozenOA>();
    REQUIRE(best);
    auto const v = best->parameterValues<double>();
    REQUIRE(v.size() == 3);
    CHECK(v[2] == 4.); // the frozen parameter stayed exactly at its fixed value
}

/******************************************************************************/

TEST_CASE("Swarm normalizes a non-canonical user population at setup", "[flat][oa]") {
    // When the user pushes more than n_neighborhoods but not exactly default_pop_size individuals,
    // the setup normalizes to exactly default_pop_size, every neighborhood at its default member
    // count, without throwing -- it neither discards the user's extra start individuals nor dumps
    // the surplus into the last neighborhood (which would corrupt the topology).
    constexpr std::size_t N_NEIGHBORHOODS = 3;
    constexpr std::size_t N_MEMBERS = 6;
    constexpr std::size_t DEFAULT_POP_SIZE = N_NEIGHBORHOODS * N_MEMBERS; // 18

    SECTION("between n_neighborhoods and default_pop_size -> clone-fill up") {
        auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
        pop->settings().n_neighborhoods = N_NEIGHBORHOODS;
        pop->settings().n_neighborhood_members = N_MEMBERS;
        pop->settings().max_iterations = 40;
        pop->settings().report_interval = 100000;
        for(std::size_t i = 0; i < 10; i++) { // 3 < 10 < 18
            pop->push_back(GSphereOA().clone());
        }
        CHECK_NOTHROW(pop->optimize());
        CHECK(pop->size() == DEFAULT_POP_SIZE); // filled to capacity, nothing discarded mid-setup
        auto best = pop->getBestGlobalIndividual<GSphereOA>();
        REQUIRE(best);
        CHECK(bestSphere(*best) < 20.0);
    }

    SECTION("above default_pop_size -> trim surplus to capacity") {
        auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
        pop->settings().n_neighborhoods = N_NEIGHBORHOODS;
        pop->settings().n_neighborhood_members = N_MEMBERS;
        pop->settings().max_iterations = 40;
        pop->settings().report_interval = 100000;
        for(std::size_t i = 0; i < 25; i++) { // 25 > 18
            pop->push_back(GSphereOA().clone());
        }
        CHECK_NOTHROW(pop->optimize());
        CHECK(
            pop->size() == DEFAULT_POP_SIZE
        ); // surplus trimmed, topology intact (no last-neighborhood dump)
        auto best = pop->getBestGlobalIndividual<GSphereOA>();
        REQUIRE(best);
        CHECK(bestSphere(*best) < 20.0);
    }
}

/******************************************************************************/

TEST_CASE("Inverted parameter bounds are rejected at genome build instead of UB", "[flat][oa]") {
    // A bounded floating-point parameter with lower > upper is malformed: the normalized coordinate model
    // requires a non-negative scale (upper - lower). setGenome() rejects inverted bounds up front with a
    // clear exception (at genome construction), rather than deferring to an OA that happens to trip over
    // the resulting negative range. (lower == upper stays valid -- a frozen parameter.)
    CHECK_THROWS(GInvertedBoundsOA()); // inverted bounds -> clean throw in setGenome(), not UB
}

/******************************************************************************/

TEST_CASE("Swarm with many neighborhoods does not overflow its bookkeeping", "[flat][oa]") {
    // A default-constructed swarm sizes n_neighborhood_members_cnt_ to the DEFAULT neighborhood
    // count, but the settings can raise n_neighborhoods beyond that; adjustPopulation_() resizes
    // the per-neighborhood vectors to the settings first, so fillUpNeighborhood1() does not write
    // past their end. More neighborhoods than the default (5) exercise that (an overflow would be
    // caught under AddressSanitizer; here it must simply run and converge).
    auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
    pop->settings().n_neighborhoods = 8;
    pop->settings().n_neighborhood_members = 8; // 8 neighborhoods (> the default), 64 particles
    pop->settings().max_iterations = 40;
    pop->settings().report_interval = 100000;
    pop->push_back(GSphereOA().clone());
    CHECK_NOTHROW(pop->optimize());

    auto best = pop->getBestGlobalIndividual<GSphereOA>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 20.0);
}

/******************************************************************************/

namespace {
/** The internal floating-point values of every particle, one entry per iteration of the run */
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the run calls a clone of the monitor
std::vector<std::vector<std::vector<double>>> swarm_positions_per_iteration;

/** A pluggable monitor that records the internal values of every particle after each iteration */
class GSwarmPositionMonitor final
  : public Gem::Common::GReflectiveInterfaceT<GSwarmPositionMonitor, OA::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GSwarmPositionMonitor";

private:
    void
    observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        if(when != Gem::Geneva::InfoMode::ITERATION) {
            return;
        }
        std::vector<std::vector<double>> positions;
        for(auto const &ind : algorithm) {
            positions.push_back(ind->internalFpValues(ActivityMode::ADAPTED));
        }
        swarm_positions_per_iteration.push_back(std::move(positions));
    }
};
} // namespace

GEM_REGISTER_ARCHIVABLE(GSwarmPositionMonitor) // NOLINT

TEST_CASE("Swarm: no particle moves farther than the velocity cap in one iteration", "[flat][oa]") {
    // velocity_range_fraction caps every component of a particle's velocity, in both directions,
    // at that fraction of the normalized unit interval; the fold of a bounded parameter can only
    // shorten a step. So every particle of an iteration lies within the cap, in every coordinate,
    // of some particle of the iteration before (its own earlier position). The attraction to the
    // bests is far larger than the cap here, so a cap that misses one direction (e.g. lets a negative
    // component through) moves particles by much more and turns this red.
    constexpr double CAP = 0.002;
    swarm_positions_per_iteration.clear();
    auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
    pop->settings().n_neighborhoods = 2;
    pop->settings().n_neighborhood_members = 4;
    pop->settings().velocity_range_fraction = CAP;
    pop->settings().max_iterations = 6;
    pop->settings().report_interval = 1;
    pop->registerMonitor(std::make_shared<GSwarmPositionMonitor>());
    pop->push_back(GSphereOA().clone());
    pop->optimize();

    REQUIRE(swarm_positions_per_iteration.size() >= 5);
    std::size_t n_moved = 0;
    for(std::size_t t = 1; t < swarm_positions_per_iteration.size(); ++t) {
        auto const &previous = swarm_positions_per_iteration[t - 1];
        for(auto const &particle : swarm_positions_per_iteration[t]) {
            auto const within_cap = [&](std::vector<double> const &before) {
                return std::ranges::all_of(std::views::iota(0UZ, particle.size()), [&](auto i) {
                    return std::abs(particle[i] - before[i]) <= CAP * (1. + 1e-9);
                });
            };
            CAPTURE(t);
            CHECK(std::ranges::any_of(previous, within_cap));
            if(std::ranges::find(previous, particle) == previous.end()) {
                ++n_moved;
            }
        }
    }
    CHECK(n_moved > 0); // the particles did move, so the check above saw steps
}

/******************************************************************************/

namespace {
/** @brief A sphere of five doubles and five floats whose minimum 0 lies on the lower bound of each */
class GSphereAtBound final : public Gem::Geneva::Genome::GGenomeT<GSphereAtBound> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GSphereAtBound";

    GSphereAtBound() {
        Gem::Geneva::Genome::GGenomeBuilder b;
        b.add<double>(5, Gem::Geneva::Genome::Bounds{-5., 5.}).init(3.);
        b.add<float>(5, Gem::Geneva::Genome::Bounds{-5.F, 5.F}).init(3.F);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double sum = 0.;
        for(double const x : this->parameterValues<double>()) {
            sum += (x + 5.) * (x + 5.);
        }
        for(float const x : this->parameterValues<float>()) {
            sum += (static_cast<double>(x) + 5.) * (static_cast<double>(x) + 5.);
        }
        return {sum};
    }
};
} // namespace

TEST_CASE("Swarm converges to an optimum on the bounds", "[flat][oa]") {
    // A position beyond a bound is folded back. With the velocity kept, the particles leave the range
    // again and again: the best value after 1000 iterations was between 0.02 and 0.2 then, and it is 0 when the
    // velocity along a folded parameter becomes 0. The best of three runs, as the search is random.
    double best = std::numeric_limits<double>::max();
    for(int run = 0; run < 3; ++run) {
        auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
        pop->settings().max_iterations = 1000;
        pop->settings().max_stall_iterations = 0;
        pop->settings().report_interval = 0;
        pop->push_back(GSphereAtBound().clone());
        pop->optimize();
        best = std::min(best, pop->bestGlobalFitness().raw);
    }
    CHECK(best < 1e-6);
}

/******************************************************************************/

TEST_CASE(
    "Swarm: the member count of each neighborhood survives load() and a BINARY or JSON round trip",
    "[flat][oa][serialization]"
) {
    // The member counts are runtime state of the swarm (a fresh swarm has 0 members in each of its
    // default neighborhoods). After a run of 3 neighborhoods of 4 members each count is 4, so a copy
    // that dropped the counts would report 0 here. The check goes through the getter, not through
    // compare(): compare() reads the same member list as serialization and loading, and would not
    // see a member missing from it.
    constexpr std::size_t N_NEIGHBORHOODS = 3;
    constexpr std::size_t N_MEMBERS = 4;
    auto const original = std::make_unique<OA::GSwarmAlgorithm>();
    original->settings().n_neighborhoods = N_NEIGHBORHOODS;
    original->settings().n_neighborhood_members = N_MEMBERS;
    original->settings().max_iterations = 3;
    original->settings().report_interval = 100000;
    original->push_back(GSphereOA().clone());
    original->optimize();
    for(std::size_t n = 0; n < N_NEIGHBORHOODS; ++n) {
        REQUIRE(original->currentNNeighborhoodMembers(n) == N_MEMBERS);
    }

    auto const check_counts = [&](OA::GSwarmAlgorithm const &restored) {
        for(std::size_t n = 0; n < N_NEIGHBORHOODS; ++n) {
            CAPTURE(n);
            CHECK(restored.currentNNeighborhoodMembers(n) == N_MEMBERS);
        }
    };

    OA::GSwarmAlgorithm loaded;
    REQUIRE_NOTHROW(loaded.load(*original));
    check_counts(loaded);

    using Gem::Common::SerializationMode;
    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        CAPTURE(mode);
        OA::GSwarmAlgorithm restored;
        REQUIRE_NOTHROW(restored.fromString(original->toString(mode), mode));
        check_counts(restored);
    }
}

/******************************************************************************/

TEST_CASE("Conjugate gradient descent optimizes a flat individual", "[flat][oa]") {
    // A machinery check (Invariant 22): the algorithm drives the flat genome (bounds [-25, 25))
    // from the f = 45 start well below it. The bar is loose on purpose; it is not a measure of
    // convergence quality.
    auto const pop = std::make_unique<OA::GConjugateGradientDescent>();
    pop->settings().n_starting_points = 1;
    pop->settings().max_iterations = 500;
    pop->settings().report_interval = 100000;
    pop->push_back(GSphereWideOA().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GSphereWideOA>();
    REQUIRE(best);
    auto const v = best->parameterValues<double>();
    double sphere = 0.;
    for(double const x : v) {
        sphere += x * x;
    }
    // CGD drives the flat individual and descends from f=45; its default finite-difference step
    // makes convergence gradual, hence the loose bar.
    CHECK(sphere < 10.0);
}

/******************************************************************************/

namespace {
/**
 * An axis-aligned ellipsoid f = sum_k (k + 1) x_k^2 over N_DIM constrained doubles in [-25, 25),
 * started at 3: unlike the sphere, its gradient does not point at the optimum, so the gradient
 * variants take different paths on it.
 */
class GEllipsoidWideOA : public Genome::GGenomeT<GEllipsoidWideOA> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "GEllipsoidWideOA";

    GEllipsoidWideOA() {
        Genome::GGenomeBuilder b;
        b.add<double>(N_DIM, Genome::Bounds{-25., 25.}).init(3.0);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        double s = 0.;
        for(std::size_t k = 0; k < v.size(); ++k) {
            s += static_cast<double>(k + 1) * v[k] * v[k];
        }
        return {s};
    }
};

/**
 * @brief A run of gradient descent from the start of the ellipsoid; the descent is deterministic
 * @param setup Changes the settings @param iterations The iterations of the run
 * @return The best point and the number of evaluations
 */
template <typename setup_type>
std::pair<std::vector<double>, std::uint64_t>
cgdOnEllipsoid(setup_type const &setup, std::uint32_t iterations) {
    auto const pop = std::make_unique<OA::GConjugateGradientDescent>();
    pop->settings().n_starting_points = 1;
    pop->settings().max_iterations = iterations;
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 100000;
    setup(pop->settings());
    pop->push_back(GEllipsoidWideOA().clone());
    pop->optimize();
    auto best = pop->getBestGlobalIndividual<GEllipsoidWideOA>();
    REQUIRE(best);
    return {best->parameterValues<double>(), pop->nEvaluations()};
}
} // namespace

TEST_CASE("Conjugate gradient descent: the settings choose the variant that runs", "[flat][oa]") {
    // The descent is deterministic, so the variants are told apart by what they do on the
    // ellipsoid. A red means that a setting is read but has no effect.
    using gm = OA::DirectionRule;
    using S = OA::GConjugateGradientDescentSettings;
    constexpr std::uint32_t ITERATIONS = 4;

    // Central differences probe each of the N_DIM directions twice per gradient instead of once
    auto const forward = cgdOnEllipsoid([](S &) {}, ITERATIONS);
    auto const central = cgdOnEllipsoid([](S &s) { s.central_differences = true; }, ITERATIONS);
    CHECK(central.second - forward.second == ITERATIONS * N_DIM);

    // L-BFGS takes a path other than the conjugate gradients
    auto const conjugate =
        cgdOnEllipsoid([](S &s) { s.direction_rule = gm::CONJUGATE_PR_PLUS; }, ITERATIONS);
    auto const quasi_newton =
        cgdOnEllipsoid([](S &s) { s.direction_rule = gm::LBFGS; }, ITERATIONS);
    CHECK(conjugate.first != quasi_newton.first);

    // The history of L-BFGS: one pair against ten pairs
    auto const lbfgs = [](std::size_t m) {
        return [m](S &s) {
            s.direction_rule = gm::LBFGS;
            s.lbfgs_memory = m;
        };
    };
    CHECK(
        cgdOnEllipsoid(lbfgs(1), ITERATIONS).first != cgdOnEllipsoid(lbfgs(10), ITERATIONS).first
    );
}

/******************************************************************************/

namespace {
/// Every rule of the search direction
constexpr std::array ALL_DIRECTION_RULES{
    OA::DirectionRule::CONJUGATE_PR_PLUS,
    OA::DirectionRule::STEEPEST_DESCENT,
    OA::DirectionRule::CONJUGATE_FR,
    OA::DirectionRule::CONJUGATE_HS,
    OA::DirectionRule::CONJUGATE_DY,
    OA::DirectionRule::LBFGS
};

/// The curvatures of the quadratic function of GScaledFunction
constexpr std::array SCALED_CURVATURES{1., 10., 3.};

/**
 * scale * f(x / unit) + offset over parameters in [-10 unit, 10 unit), for f a quadratic function of
 * three parameters or the function of Rosenbrock in two: the same problem in other units
 */
class GScaledFunction : public Genome::GGenomeT<GScaledFunction> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief The units are the state beside the genome @return The list of members */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("rosenbrock_", self.rosenbrock_),
            Gem::Common::makeMember("scale_", self.scale_),
            Gem::Common::makeMember("unit_", self.unit_),
            Gem::Common::makeMember("offset_", self.offset_)
        );
    }

public:
    static constexpr std::string_view class_name = "GScaledFunction";

    GScaledFunction() = default;

    /**
     * @brief One of the two functions in the units given, at its start
     * @param rosenbrock Whether it is the function of Rosenbrock @param scale The factor of the value
     * @param unit The unit of the parameters @param offset What is added to the value
     */
    explicit GScaledFunction(
        bool rosenbrock,
        double scale = 1.,
        double unit = 1.,
        double offset = 0.
    )
      : rosenbrock_(rosenbrock)
      , scale_(scale)
      , unit_(unit)
      , offset_(offset) {
        Genome::GGenomeBuilder b;
        for(const double x : rosenbrock ? std::vector{-1.2, 1.} : std::vector{8., 1., -5.}) {
            b.add<double>(Genome::Bounds{-10. * unit, 10. * unit}).init(x * unit);
        }
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto x = this->parameterValues<double>();
        for(double &v : x) {
            v /= unit_;
        }
        double sum = 0.;
        if(rosenbrock_) {
            const double valley = x[1] - (x[0] * x[0]);
            sum = (100. * valley * valley) + ((1. - x[0]) * (1. - x[0]));
        }
        else {
            for(std::size_t i = 0; i < x.size(); ++i) {
                sum += 0.5 * SCALED_CURVATURES.at(i) * x[i] * x[i];
            }
        }
        return {(scale_ * sum) + offset_};
    }

private:
    bool rosenbrock_ = false; ///< Whether the function is that of Rosenbrock
    double scale_ = 1.;       ///< The factor of the value
    double unit_ = 1.;        ///< The unit of the parameters
    double offset_ = 0.;      ///< What is added to the value
};

/// Registers GScaledFunction for checkpoints
bool const g_scaled_function_registrant =
    Gem::Weft::registerArchivable<GScaledFunction>(GScaledFunction::class_name);

/**
 * @brief A descent with the default settings but its rule and its limit
 * @param method The rule of the search direction @param iterations The number of iterations
 * @return The algorithm, without an individual
 */
std::shared_ptr<OA::GConjugateGradientDescent>
descentWith(OA::DirectionRule method, std::uint32_t iterations) {
    auto cgd = std::make_shared<OA::GConjugateGradientDescent>();
    cgd->settings().direction_rule = method;
    cgd->settings().max_iterations = iterations;
    cgd->settings().max_stall_iterations = 0;
    cgd->settings().report_interval = 0;
    return cgd;
}

/**
 * @brief Where a descent from the start of a scaled function ends
 * @param problem The function @param method The rule of the search direction
 * @param iterations The number of iterations
 * @return The point, each parameter as a fraction of its range, 0 in the middle
 */
std::vector<double>
descendScaled(GScaledFunction const &problem, OA::DirectionRule method, std::uint32_t iterations) {
    auto const cgd = descentWith(method, iterations);
    cgd->push_back(problem.clone());
    cgd->optimize();
    return populationOf(*cgd).at(0)->internalFpValues(ActivityMode::ADAPTED);
}

/** @brief The largest difference of two points in a parameter @param a One @param b The other */
double largestDifference(std::vector<double> const &a, std::vector<double> const &b) {
    REQUIRE(a.size() == b.size());
    double largest = 0.;
    for(std::size_t i = 0; i < a.size(); ++i) {
        largest = std::max(largest, std::abs(a[i] - b[i]));
    }
    return largest;
}
} // namespace

TEST_CASE("CGD takes the same path in other units of the value and the parameters", "[oa][cgd]") {
    // Powers of two, so that rounding does not differ between the runs
    auto const scale = GENERATE(0x1p-30, 0x1p-10, 0x1p10, 0x1p30);
    constexpr double UNIT = 0x1p-5;
    constexpr std::uint32_t ITERATIONS = 12;
    for(auto const method : ALL_DIRECTION_RULES) {
        for(bool const rosenbrock : {false, true}) {
            CAPTURE(scale, static_cast<int>(method), rosenbrock);
            auto const end = descendScaled(GScaledFunction(rosenbrock), method, ITERATIONS);
            CHECK(
                largestDifference(
                    end,
                    descendScaled(GScaledFunction(rosenbrock, scale), method, ITERATIONS)
                ) < 1e-9
            );
            CHECK(
                largestDifference(
                    end,
                    descendScaled(GScaledFunction(rosenbrock, scale, UNIT), method, ITERATIONS)
                ) < 1e-9
            );
            // An offset costs digits of the difference quotients; a short run bears it
            constexpr std::uint32_t FEW = 4;
            CHECK(
                largestDifference(
                    descendScaled(GScaledFunction(rosenbrock), method, FEW),
                    descendScaled(GScaledFunction(rosenbrock, 1., 1., 8.), method, FEW)
                ) < 1e-3
            );
        }
    }
}

TEST_CASE("CGD reaches the minimum of a function with small values", "[oa][cgd]") {
    // The values are around 0.04 at the start and the gradient is as small: a step whose length
    // followed the gradient would hardly leave it
    for(auto const method : ALL_DIRECTION_RULES) {
        CAPTURE(static_cast<int>(method));
        auto const end = descendScaled(GScaledFunction(false, 1e-3), method, 60);
        CHECK(largestDifference(end, {0., 0., 0.}) < 1e-3);
    }
}

TEST_CASE("CGD takes conjugate steps on a quadratic function", "[oa][cgd]") {
    // Three parameters: steepest descent in iterations 0 and 3, conjugate directions in between. With
    // exact searches three steps reach the minimum; steepest descent is far from it by then.
    using gm = OA::DirectionRule;
    std::vector<double> const minimum{0., 0., 0.};
    double const steepest =
        largestDifference(descendScaled(GScaledFunction(false), gm::STEEPEST_DESCENT, 7), minimum);
    for(auto const method :
        {gm::CONJUGATE_PR_PLUS, gm::CONJUGATE_FR, gm::CONJUGATE_HS, gm::CONJUGATE_DY}) {
        CAPTURE(static_cast<int>(method), steepest);
        double const conjugate =
            largestDifference(descendScaled(GScaledFunction(false), method, 7), minimum);
        CHECK(conjugate < 0.1 * steepest);
    }
}

TEST_CASE("L-BFGS keeps more pairs than the function has parameters", "[oa][cgd]") {
    // Two parameters: a history dropped every second iteration would never hold more than one pair,
    // so that its size would make no difference
    auto const end = [](std::size_t memory) {
        auto const cgd = descentWith(OA::DirectionRule::LBFGS, 10);
        cgd->settings().lbfgs_memory = memory;
        cgd->push_back(GScaledFunction(true).clone());
        cgd->optimize();
        return populationOf(*cgd).at(0)->internalFpValues(ActivityMode::ADAPTED);
    };
    CHECK(end(1) != end(2));
    CHECK(end(2) != end(5));
}

namespace {
// The state is global: the algorithm evaluates clones of the function, which no test can reach.
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
/**
 * The evaluations of GInterruptedFunction in a run, by number: from the first of these to before the
 * second it returns a value no line search accepts
 */
std::pair<std::size_t, std::size_t> interruption{0, 0};
std::vector<std::vector<double>> interrupted_points; ///< The points evaluated, in their order
std::mutex interrupted_points_mutex;                 ///< Guards interrupted_points
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

/** The quadratic function of GScaledFunction, which returns a huge value for some evaluations */
class GInterruptedFunction : public Genome::GGenomeT<GInterruptedFunction> {
public:
    using genome_only = void; // no members beside the genome
    static constexpr std::string_view class_name = "GInterruptedFunction";

    GInterruptedFunction() {
        Genome::GGenomeBuilder b;
        for(const double x : {8., 1., -5.}) {
            b.add<double>(Genome::Bounds{-10., 10.}).init(x);
        }
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();
        std::scoped_lock const lock(interrupted_points_mutex);
        std::size_t const number = interrupted_points.size();
        interrupted_points.push_back(x);
        if(number >= interruption.first and number < interruption.second) {
            return {1e9};
        }
        double sum = 0.;
        for(std::size_t i = 0; i < x.size(); ++i) {
            sum += 0.5 * SCALED_CURVATURES.at(i) * x[i] * x[i];
        }
        return {sum};
    }
};
} // namespace

namespace {
/** The points of a descent on GInterruptedFunction around the beginning of one of its line searches */
struct SearchStart {
    std::vector<double> previous;            ///< The starting point before the last step
    std::vector<double> point;               ///< The starting point the search begins at
    std::vector<std::vector<double>> trials; ///< The first round, the longest step first
};

/** @brief The gradient of the function of GInterruptedFunction @param x The point @return It */
std::vector<double> gradientOf(std::vector<double> x) {
    for(std::size_t i = 0; i < x.size(); ++i) {
        x[i] *= SCALED_CURVATURES.at(i);
    }
    return x;
}

/** @brief The scalar product of two vectors @param a One @param b The other @return It */
double product(std::vector<double> const &a, std::vector<double> const &b) {
    return std::inner_product(a.begin(), a.end(), b.begin(), 0.);
}

/**
 * @brief Runs a descent of some iterations with central differences, which are exact here
 * @param method The rule of the search direction @param iterations The number of iterations
 * @return The starting point after the last iteration: the middle of the points evaluated last,
 * itself and its difference quotients
 */
std::vector<double> descendRecorded(OA::DirectionRule method, std::uint32_t iterations) {
    interrupted_points.clear();
    auto const cgd = descentWith(method, iterations);
    cgd->settings().central_differences = true;
    cgd->push_back(GInterruptedFunction().clone());
    cgd->optimize();
    constexpr std::size_t LAST = 7;
    std::vector<double> middle(3, 0.);
    for(auto const &x : interrupted_points | std::views::reverse | std::views::take(LAST)) {
        for(std::size_t i = 0; i < middle.size(); ++i) {
            middle[i] += x[i] / static_cast<double>(LAST);
        }
    }
    return middle;
}

/**
 * @brief The line search that iteration number iteration (from 0) of a descent begins with
 * @param method The rule of the search direction @param iteration The iteration, at least 2
 * @return Its start
 */
SearchStart searchOf(OA::DirectionRule method, std::uint32_t iteration) {
    interruption = {0, 0};
    SearchStart start;
    start.previous = descendRecorded(method, iteration - 1);
    start.point = descendRecorded(method, iteration);
    std::size_t const before = interrupted_points.size();
    descendRecorded(method, iteration + 1);
    REQUIRE(interrupted_points.size() >= before + 4);
    for(std::size_t t = 0; t < 4; ++t) { // evaluated in any order
        start.trials.push_back(interrupted_points[before + t]);
    }
    std::ranges::sort(start.trials, std::greater<>{}, [&](auto const &trial) {
        return largestDifference(trial, start.point);
    });
    return start;
}

/**
 * @brief Whether a trial is a point plus a step, to a thousandth of the step
 * @param trial The trial @param point The point @param step The step
 */
void checkStep(
    std::vector<double> const &trial,
    std::vector<double> const &point,
    std::vector<double> const &step
) {
    double const size = largestDifference(step, {0., 0., 0.});
    for(std::size_t i = 0; i < step.size(); ++i) {
        CHECK(std::abs(trial[i] - point[i] - step[i]) < 1e-3 * size);
    }
}
} // namespace

TEST_CASE("CGD predicts the length of a step from the step before", "[oa][cgd]") {
    // alpha_1 (g_1 . d_1) / (g_2 . d_2), here with the negative gradients as directions
    auto const s = searchOf(OA::DirectionRule::STEEPEST_DESCENT, 2);
    auto const g_before = gradientOf(s.previous);
    auto step = gradientOf(s.point);
    double const length_before = (s.previous[0] - s.point[0]) / g_before[0];
    double const length = length_before * product(g_before, g_before) / product(step, step);
    for(double &component : step) {
        component *= -length;
    }
    checkStep(s.trials[1], s.point, step); // the first trial is a longer one
}

TEST_CASE("L-BFGS tries the length 1 first", "[oa][cgd]") {
    // One step taken, one pair (s, y): the direction is -H g with H from the two-loop recursion
    auto const s = searchOf(OA::DirectionRule::LBFGS, 2);
    auto const g = gradientOf(s.point);
    auto y = g;
    std::vector<double> ds(3);
    for(std::size_t i = 0; i < y.size(); ++i) {
        ds[i] = s.point[i] - s.previous[i];
        y[i] -= gradientOf(s.previous)[i];
    }
    double const rho = 1. / product(ds, y);
    double const a = rho * product(ds, g);
    double const gamma = product(ds, y) / product(y, y);
    std::vector<double> step(3);
    for(std::size_t i = 0; i < step.size(); ++i) {
        step[i] = gamma * (g[i] - (a * y[i]));
    }
    double const b = rho * product(y, step);
    for(std::size_t i = 0; i < step.size(); ++i) {
        step[i] = -(step[i] + ((a - b) * ds[i]));
    }
    checkStep(s.trials[1], s.point, step);
}

TEST_CASE("the conjugate directions begin anew every n-th iteration", "[oa][cgd]") {
    using gm = OA::DirectionRule;
    // Whether the trials of an iteration lie along the negative gradient
    auto const along_gradient = [](gm method, std::uint32_t iteration) {
        auto const s = searchOf(method, iteration);
        auto const g = gradientOf(s.point);
        std::vector<double> step(3);
        for(std::size_t i = 0; i < step.size(); ++i) {
            step[i] = s.trials[1][i] - s.point[i];
        }
        return -product(step, g) / std::sqrt(product(step, step) * product(g, g)) > 0.999999;
    };
    for(auto const method :
        {gm::CONJUGATE_PR_PLUS, gm::CONJUGATE_FR, gm::CONJUGATE_HS, gm::CONJUGATE_DY}) {
        CAPTURE(static_cast<int>(method));
        CHECK_FALSE(along_gradient(method, 2)); // three parameters
        CHECK(along_gradient(method, 3));
    }
}

TEST_CASE("CGD begins anew after a search without a step", "[oa][cgd]") {
    // The search of iteration 3 finds only huge values. Iteration 4 then tries the first length of a
    // descent along the negative gradient and does not go on from the directions before: L-BFGS would
    // repeat the same search for ever.
    for(auto const method : ALL_DIRECTION_RULES) {
        CAPTURE(static_cast<int>(method));
        interruption = {0, 0};
        auto const before = descendRecorded(method, 3);
        std::size_t const evaluated = interrupted_points.size();
        interruption = {evaluated, std::numeric_limits<std::size_t>::max()};
        descendRecorded(method, 4);
        interruption.second = interrupted_points.size();
        REQUIRE(interruption.second > interruption.first);
        descendRecorded(method, 5);

        // The four trials of the first round, evaluated in any order; the range is 20 wide
        REQUIRE(interrupted_points.size() >= interruption.second + 4);
        std::vector<double> sizes;
        for(std::size_t t = 0; t < 4; ++t) {
            auto const &trial = interrupted_points.at(interruption.second + t);
            sizes.push_back(largestDifference(trial, before) / 20.);
            // Along the negative gradient: each change divided by its component is the same length
            double const length = (before[0] - trial[0]) / before[0];
            for(std::size_t i = 0; i < trial.size(); ++i) {
                double const step = SCALED_CURVATURES.at(i) * before[i] * length;
                CHECK(std::abs(before[i] - trial[i] - step) < 1e-2 * sizes.back() * 20.);
            }
        }
        std::ranges::sort(sizes, std::greater<>{});
        double const first = OA::GConjugateGradientDescentSettings{}.first_step / 1000.;
        CHECK(sizes[0] == Catch::Approx(4. * first));
        CHECK(sizes[1] == Catch::Approx(first));
        CHECK(sizes[3] == Catch::Approx(first / 16.));
    }
}

TEST_CASE("A resumed CGD takes the path of an uninterrupted one", "[oa][cgd][resume]") {
    // The length of the last step is part of what a checkpoint holds, as the gradient, the direction
    // and the curvature pairs are
    auto const mode =
        GENERATE(Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON);
    constexpr std::uint32_t STOP = 5;
    constexpr std::uint32_t END = 9;
    for(auto const method : ALL_DIRECTION_RULES) {
        CAPTURE(static_cast<int>(method), mode);
        std::filesystem::path const dir =
            Gem::Common::Testing::processScratchPath("cgd-same-path-checkpoints");
        std::filesystem::remove_all(dir);
        auto const first = descentWith(method, STOP);
        first->settings().checkpoint_interval = 1000; // the first iteration and the final one
        first->settings().checkpoint_directory = dir.string();
        first->settings().checkpoint_format = mode;
        first->push_back(GScaledFunction(true).clone());
        first->optimize();

        auto const resumed = descentWith(method, END);
        resumed->settings().checkpoint_format = mode;
        for(auto const &entry : std::filesystem::directory_iterator(dir)) {
            if(entry.path().filename().string().contains("-final-")) {
                resumed->loadCheckpoint(entry.path());
            }
        }
        REQUIRE_FALSE(resumed->empty());
        resumed->settings().max_iterations = END;
        resumed->settings().checkpoint_interval = 0;
        resumed->optimize(resumed->iteration() + 1);
        std::filesystem::remove_all(dir);
        CHECK(
            populationOf(*resumed).at(0)->internalFpValues(ActivityMode::ADAPTED) ==
            descendScaled(GScaledFunction(true), method, END)
        );
    }
}

TEST_CASE("A resumed CGD does not repeat a search that failed", "[oa][cgd][resume]") {
    // The checkpoint of a run that ended because no search found a step says so: the resumed run
    // evaluates nothing and ends again. With another first length the search is another one.
    std::filesystem::path const dir =
        Gem::Common::Testing::processScratchPath("cgd-failed-search-checkpoints");
    std::filesystem::remove_all(dir);
    auto const first = descentWith(OA::DirectionRule::LBFGS, 1000);
    first->settings().checkpoint_interval = 100000; // the first iteration and the final one
    first->settings().checkpoint_directory = dir.string();
    first->push_back(GScaledFunction(false).clone());
    first->optimize();
    CHECK(first->iteration() < 1000);
    double const first_step = first->settings().first_step;
    for(double const factor : {1., 3.}) {
        CAPTURE(factor);
        auto const resumed = descentWith(OA::DirectionRule::LBFGS, 2000);
        for(auto const &entry : std::filesystem::directory_iterator(dir)) {
            if(entry.path().filename().string().contains("-final-")) {
                resumed->loadCheckpoint(entry.path());
            }
        }
        REQUIRE_FALSE(resumed->empty());
        resumed->settings().max_iterations = 2000;
        resumed->settings().checkpoint_interval = 0;
        resumed->settings().first_step = factor * first_step;
        auto const before = resumed->nEvaluations();
        resumed->optimize(resumed->iteration() + 1);
        CHECK(resumed->lastHalt().value_or(OA::Halt{}).name == "no_descent");
        CHECK((resumed->nEvaluations() == before) == (factor == 1.));
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("A CGD resumed with another lbfgs_memory begins anew", "[oa][cgd][resume]") {
    // The checkpoint holds blocks for the number of pairs its run was given. Going on with them would
    // write behind their end, or keep a history of the wrong length.
    auto const [before, after] = GENERATE(std::pair{2, 10}, std::pair{10, 2});
    constexpr std::uint32_t STOP = 8;
    constexpr std::uint32_t MORE = 5;
    CAPTURE(before, after);
    std::filesystem::path const dir =
        Gem::Common::Testing::processScratchPath("cgd-other-memory-checkpoints");
    std::filesystem::remove_all(dir);
    auto const first = descentWith(OA::DirectionRule::LBFGS, STOP);
    first->settings().lbfgs_memory = static_cast<std::size_t>(before);
    first->settings().checkpoint_interval = 1000; // the first iteration and the final one
    first->settings().checkpoint_directory = dir.string();
    first->push_back(GScaledFunction(true).clone());
    first->optimize();

    auto const resumed = descentWith(OA::DirectionRule::LBFGS, STOP + MORE);
    for(auto const &entry : std::filesystem::directory_iterator(dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            resumed->loadCheckpoint(entry.path());
        }
    }
    std::filesystem::remove_all(dir);
    REQUIRE_FALSE(resumed->empty());
    auto const point = populationOf(*resumed).at(0)->internalFpValues(ActivityMode::ADAPTED);
    resumed->settings().max_iterations = STOP + MORE;
    resumed->settings().checkpoint_interval = 0;
    resumed->settings().lbfgs_memory = static_cast<std::size_t>(after);
    resumed->optimize(resumed->iteration() + 1);

    // The path of a new descent from the point of the checkpoint, whose first iteration makes no step
    auto const anew = descentWith(OA::DirectionRule::LBFGS, MORE + 1);
    anew->settings().lbfgs_memory = static_cast<std::size_t>(after);
    auto start = GScaledFunction(true).clone();
    start->setInternalFpValues(point, ActivityMode::ADAPTED);
    anew->push_back(std::move(start));
    anew->optimize();
    CHECK(
        populationOf(*resumed).at(0)->internalFpValues(ActivityMode::ADAPTED) ==
        populationOf(*anew).at(0)->internalFpValues(ActivityMode::ADAPTED)
    );
}

namespace {
/** Counts the individuals of a population with data blocks of the algorithm, after every iteration */
class GScratchCounter final
  : public Gem::Common::GReflectiveInterfaceT<GScratchCounter, OA::GMonitorBase> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief The counter holds the state of a run, no configuration @return An empty list */
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GScratchCounter";

    GScratchCounter() = default;
    /** @brief Counts into a given list @param counts What the monitor fills */
    explicit GScratchCounter(std::vector<std::size_t> &counts)
      : counts_(&counts) { /* nothing */
    }

private:
    /** @brief Counts @param when The stage of the run @param algorithm The algorithm */
    void
    observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        if(when != Gem::Geneva::InfoMode::ITERATION) {
            return;
        }
        constexpr Genome::AuxKey KEYS = 64; // more than any algorithm uses
        counts_->push_back(
            static_cast<std::size_t>(std::ranges::count_if(algorithm, [&](auto const &ind) {
                return std::ranges::any_of(
                    std::views::iota(Genome::AuxKey{0}, KEYS),
                    [&](Genome::AuxKey key) { return ind->scratch().hasAux(key); }
                );
            }))
        );
    }

    std::vector<std::size_t> *counts_ = nullptr; ///< where the counts go
};
} // namespace

TEST_CASE("Only the starting points of a CGD carry the memory of the descent", "[oa][cgd]") {
    // With n parameters there are n children, and the memory is a multiple of n: a copy in each child
    // would make it quadratic, in the population and in a checkpoint
    for(auto const method : ALL_DIRECTION_RULES) {
        CAPTURE(static_cast<int>(method));
        std::vector<std::size_t> counts;
        auto const cgd = descentWith(method, 4);
        cgd->settings().n_starting_points = 2;
        cgd->settings().report_interval = 1; // a monitor is called on reporting iterations only
        cgd->registerMonitor(std::make_shared<GScratchCounter>(counts));
        cgd->push_back(GScaledFunction(false).clone());
        cgd->optimize();
        CHECK(counts == std::vector<std::size_t>(4, 2));
    }
}

/******************************************************************************/

TEST_CASE("Conjugate gradient descent: every beta formula converges", "[flat][oa]") {
    // A machinery check: each conjugate variant runs and descends from f = 45 below 10.
    using gm = OA::DirectionRule;
    for(gm const method :
        {gm::CONJUGATE_PR_PLUS, gm::CONJUGATE_FR, gm::CONJUGATE_HS, gm::CONJUGATE_DY}) {
        auto const pop = std::make_unique<OA::GConjugateGradientDescent>();
        pop->settings().n_starting_points = 1;
        pop->settings().direction_rule = method;
        pop->settings().max_iterations = 500;
        pop->settings().report_interval = 100000;
        pop->push_back(GSphereWideOA().clone());
        pop->optimize();

        auto best = pop->getBestGlobalIndividual<GSphereWideOA>();
        REQUIRE(best);
        auto const v = best->parameterValues<double>();
        double sphere = 0.;
        for(double const x : v) {
            sphere += x * x;
        }
        CHECK(sphere < 10.0); // every conjugate variant (FR / PR+ / HS+ / DY) descends from f=45
    }
}

/******************************************************************************/

TEST_CASE("Conjugate gradient descent: central-difference gradient converges", "[flat][oa]") {
    // A machinery check: the central-difference gradient runs and descends from f = 45 below 10.
    auto const pop = std::make_unique<OA::GConjugateGradientDescent>();
    pop->settings().n_starting_points = 1;
    pop->settings().central_differences = true; // O(h^2) gradient: two probe children per direction
    pop->settings().max_iterations = 500;
    pop->settings().report_interval = 100000;
    pop->push_back(GSphereWideOA().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GSphereWideOA>();
    REQUIRE(best);
    auto const v = best->parameterValues<double>();
    double sphere = 0.;
    for(double const x : v) {
        sphere += x * x;
    }
    CHECK(sphere < 10.0);
}

/******************************************************************************/

TEST_CASE("Conjugate gradient descent: L-BFGS converges", "[flat][oa]") {
    // A machinery check: L-BFGS runs with a short and the default history and descends from
    // f = 45 below 10.
    for(std::size_t const m :
        {static_cast<std::size_t>(3),
         static_cast<std::size_t>(10)}) { // small and default history sizes
        auto const pop = std::make_unique<OA::GConjugateGradientDescent>();
        pop->settings().n_starting_points = 1;
        pop->settings().direction_rule = OA::DirectionRule::LBFGS;
        pop->settings().lbfgs_memory = m;
        pop->settings().max_iterations = 500;
        pop->settings().report_interval = 100000;
        pop->push_back(GSphereWideOA().clone());
        pop->optimize();

        auto best = pop->getBestGlobalIndividual<GSphereWideOA>();
        REQUIRE(best);
        auto const v = best->parameterValues<double>();
        double sphere = 0.;
        for(double const x : v) {
            sphere += x * x;
        }
        CHECK(sphere < 10.0); // the quasi-Newton direction descends from f=45 like the CG variants
    }
}

/******************************************************************************/

TEST_CASE("Nelder-Mead optimizes a flat individual", "[flat][oa]") {
    // A machinery check (Invariant 22): the algorithm drives the flat genome from the f = 45 start
    // well below it. The bar is loose on purpose; it is not a measure of convergence quality.
    auto const pop = std::make_unique<OA::GNelderMead>();
    pop->settings().max_iterations = 200;
    pop->settings().report_interval = 100000;
    pop->push_back(GSphereOA().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GSphereOA>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 5.0); // simplex descent on a sphere converges well
}

/******************************************************************************/

TEST_CASE("Nelder-Mead with oriented restart still converges", "[flat][oa]") {
    // Enabling the oriented restart must not break convergence: on a unimodal sphere a
    // restart re-explores around the best vertex and re-converges to the same optimum.
    auto const pop = std::make_unique<OA::GNelderMead>();
    pop->settings().max_iterations = 300;
    pop->settings().report_interval = 100000;
    pop->settings().restart_threshold = 5; // restart every 5 stalled iterations
    pop->push_back(GSphereOA().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GSphereOA>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 5.0);
}

/******************************************************************************/

TEST_CASE("Nelder-Mead optimizes a 1-D individual", "[flat][oa][nm]") {
    // A 1-D problem makes the simplex a 2-vertex segment (n_vert == 2), where the second-worst vertex IS
    // the best vertex (f_second == f_best) and the "accept reflection between best and second-worst"
    // branch correctly collapses. This exercises that degenerate path end-to-end and confirms it still
    // converges (rather than stalling).
    auto const pop = std::make_unique<OA::GNelderMead>();
    pop->settings().max_iterations = 200;
    pop->settings().report_interval = 100000;
    pop->push_back(GSphere1D().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GSphere1D>();
    REQUIRE(best);
    auto const v = best->parameterValues<double>();
    REQUIRE(v.size() == 1);
    CHECK(v[0] * v[0] < 1.0e-3); // the 1-D simplex descends from f = 9 to the optimum at the origin
}

/******************************************************************************/

namespace {

/**
 * @brief f(x, y) = x^2 + 4 y^2 on the internal coordinate of two unbounded doubles, so that the vertices
 * and trial points of a hand-built simplex are the points the test names.
 */
class GElongatedBowl2D : public Genome::GGenomeT<GElongatedBowl2D> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GElongatedBowl2D";

    GElongatedBowl2D() {
        Genome::GGenomeBuilder b;
        b.add<double>(2, Genome::Unbounded{.init_range = {-1., 1.}}).init(0.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->internalFpValues(ActivityMode::ADAPTED);
        return {(v[0] * v[0]) + (4. * v[1] * v[1])};
    }
};

/** @brief Opens the two Nelder-Mead steps of an iteration, so that a simplex can be driven by hand. */
class GSteppedNelderMead : public OA::GNelderMead {
public:
    using OA::GNelderMead::applyNelderMeadDecision;
    using OA::GNelderMead::proposeTrials;

    /**
     * @brief One simplex of three vertices in two dimensions, plus its four trial slots, laid out
     * by a run of one iteration
     */
    GSteppedNelderMead() {
        this->settings().n_simplices = 1;
        this->settings().max_iterations = 1;
        this->settings().report_interval = 0;
        this->push_back(GElongatedBowl2D().clone());
        this->optimize();
        // The end of a run takes the personalities away; an accepted trial records its position in one
        for(std::size_t i = 0; i < this->size(); ++i) {
            auto personality = std::make_unique<OA::GPositionPersonalityTraits>();
            personality->setPopulationPosition(i);
            this->population().at(i)->setPersonality(std::move(personality));
        }
    }

    void place(std::size_t pos, double x, double y) {
        this->population().at(pos)->setInternalFpValues(
            std::vector<double>{x, y},
            ActivityMode::ADAPTED
        );
    }

    /** @brief What the consumer does in an iteration: every individual that is due is evaluated */
    void evaluateDue() {
        for(auto &ind : this->population()) {
            if(ind->is_due_for_processing()) {
                ind->process();
            }
        }
    }

    std::vector<double> vertex(std::size_t v) const {
        return this->population().at(v)->internalFpValues(ActivityMode::ADAPTED);
    }
};

} // namespace

TEST_CASE("Nelder-Mead applies trials only to the vertex they were built for", "[oa][nm]") {
    // After a shrink (or a restart) the moved vertices are not evaluated yet. Their trials can only be
    // built once their fitness is known: the worst vertex is chosen among real values, and the
    // accepted trial replaces that same vertex. Guards against the trials of one unevaluated vertex
    // being built and then loaded into another vertex that turned out to be the worst.
    GSteppedNelderMead nm;
    nm.place(0, 0., 0.); // f = 0
    nm.evaluateDue();
    nm.place(1, 1., 0.); // f = 1, moved by a shrink: not yet evaluated
    nm.place(2, 0., 1.); // f = 4, moved by a shrink: not yet evaluated

    // The iteration of the shrink, and the next one
    nm.proposeTrials();
    nm.evaluateDue();
    nm.applyNelderMeadDecision();
    CHECK(nm.vertex(1) == std::vector<double>{1., 0.});
    CHECK(nm.vertex(2) == std::vector<double>{0., 1.});

    // With all vertices known, the worst (0, 1) is reflected to (1, -1) with f = 5 >= 4, and its inside
    // contraction (0.25, 0.5) with f = 1.0625 < 4 replaces it (Lagarias et al. 1998, step 4).
    nm.proposeTrials();
    nm.evaluateDue();
    nm.applyNelderMeadDecision();
    CHECK(nm.vertex(0) == std::vector<double>{0., 0.});
    CHECK(nm.vertex(1) == std::vector<double>{1., 0.});
    CHECK(nm.vertex(2) == std::vector<double>{0.25, 0.5});
}

/******************************************************************************/

namespace {

/**
 * @brief One double; the result is +infinity on [0.5, 5), minimized, and -infinity on (-5, -0.5],
 * maximized: the infinity of the worst side, at which every two individuals tie.
 */
class GInfiniteEnergy : public Genome::GGenomeT<GInfiniteEnergy> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GInfiniteEnergy";

    explicit GInfiniteEnergy(double sign = 1.) {
        Genome::GGenomeBuilder b;
        if(sign > 0.) {
            b.add<double>(1, Genome::Bounds{0.5, 5.}).init(3.);
        }
        else {
            b.add<double>(1, Genome::Bounds{-5., -0.5}).init(-3.);
            this->settings().max_mode = Gem::Geneva::MaxMode::MAXIMIZE;
        }
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {std::copysign(
            std::numeric_limits<double>::infinity(),
            this->parameterValues<double>()[0]
        )};
    }
};

} // namespace

TEST_CASE(
    "The Metropolis replacement of the EA accepts a child that ties its parent at infinity",
    "[oa][ea]"
) {
    // A child as good as its parent is accepted (Metropolis: Delta E <= 0). Guards against the
    // difference of two equal infinities, NaN, rejecting every child, so that the parent never moved.
    for(double const sign : {1., -1.}) {
        auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
        ea->settings().sorting_mode = OA::SortingMode::METROPOLIS_SINGLE;
        ea->settings().population_size = 4;
        ea->settings().n_parents = 1;
        ea->settings().max_iterations = 3;
        ea->settings().report_interval = 0;
        ea->push_back(GInfiniteEnergy(sign).clone());
        auto const start = populationOf(*ea).at(0)->parameterValues<double>();
        ea->optimize();
        CHECK(populationOf(*ea).at(0)->parameterValues<double>() != start);
    }
}

/******************************************************************************/

TEST_CASE("Parameter scan sweeps a flat individual", "[flat][oa]") {
    // The scan sweeps the whole 5^5 grid and returns its best point; a red means that the scan
    // misses grid points or does not keep its best.
    auto const pop = std::make_unique<OA::GParameterScan>();
    // A 5-step grid per dimension over [-5, 5] includes 0, so the sphere optimum is on the grid.
    pop->settings().parameter_options =
        "d(0, -5., 5., 5), d(1, -5., 5., 5), d(2, -5., 5., 5), d(3, -5., 5., 5), d(4, -5., 5., 5)";
    pop->settings().max_iterations = 100000; // enough iterations to cover the 5^5 grid
    pop->settings().max_stall_iterations =
        0; // 0 == disabled: sweep the WHOLE grid (the origin is on it),
           // do not stop early on stall-convergence (order/seed dependent)
    pop->settings().report_interval = 100000;
    pop->push_back(GSphereOA().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GSphereOA>();
    REQUIRE(best);
    // The scan swept the grid and returned the best grid point (near the origin); the grid's
    // resolution -- not the optimum -- bounds how close it gets.
    CHECK(bestSphere(*best) < 5.0);
}

/******************************************************************************/

TEST_CASE("Parameter scan grid clone round-trip preserves the grid", "[flat][oa][ps]") {
    // A copy of a grid scan that has not run yet (made by the copy constructor that clone() uses)
    // runs on its own: it builds its grid when it starts, sweeps it and finds the origin (which is on
    // a 3-step [-5, 5] grid). A copy is not a resumed run: its optimize() starts a run of its own.
    // That a copy carries the grid of a running scan is checked by "Parameter scan compare detects
    // scan-state differences"; that a resumed run continues the grid, by "Parameter scan grid resumed
    // from a checkpoint visits the rest once".
    // clang-format off
    //! [ps-direct-construction]
    auto const pop = std::make_unique<OA::GParameterScan>();
    pop->settings().scan_mode = OA::ScanMode::GRID; // pre-computed grid points must survive a clone
    pop->settings().parameter_options = "d(0, -5., 5., 3), d(1, -5., 5., 3), d(2, -5., 5., 3), "
        "d(3, -5., 5., 3), d(4, -5., 5., 3)";
    pop->settings().max_iterations = 100000;
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 100000;
    pop->push_back(GSphereOA().clone());
    //! [ps-direct-construction]
    // clang-format on

    // Deep-copy through the copy constructor (exactly what clone() / load_() use).
    auto const clone = std::make_unique<OA::GParameterScan>(*pop);
    CHECK_NOTHROW(clone->optimize());

    auto best = clone->getBestGlobalIndividual<GSphereOA>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 1.0e-6); // the 3-step grid (-5, 0, 5) per dim includes the origin
}

/******************************************************************************/

TEST_CASE("Parameter scan random int stays within the inclusive bounds", "[flat][oa][ps]") {
    // uniform_int_distribution treats both bounds as inclusive, so upper + 1 would let draws exceed
    // the configured upper bound. A random scan over the inclusive range [3, 5] must therefore
    // never produce a 6.
    {
        std::scoped_lock const lock(g_scan_probe_mutex);
        g_scan_int_samples.clear();
    }

    auto const pop = std::make_unique<OA::GParameterScan>();
    pop->settings().scan_mode = OA::ScanMode::RANDOM; // getRandomItem (inclusive bounds)
    pop->settings().parameter_options =
        "i(0, 3, 5, 60)"; // 60 random draws in the inclusive range [3, 5]
    pop->settings().max_iterations = 100000;
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 100000;
    pop->push_back(GScanIntProbe().clone());
    pop->optimize();

    std::scoped_lock const lock(g_scan_probe_mutex);
    REQUIRE(g_scan_int_samples.size() >= 3);
    std::set<std::int32_t> seen;
    for(std::int32_t const s : g_scan_int_samples) {
        CHECK(s >= 3);
        CHECK(s <= 5); // never 6 (no upper_ + 1 off-by-one)
        seen.insert(s);
    }
    CHECK(seen.size() > 1); // the draws actually vary across the range (randomness happened)
}

/******************************************************************************/

TEST_CASE(
    "Parameter scan grid covers exactly the product of the per-dimension steps",
    "[flat][oa][ps]"
) {
    // A 3x3 grid over two doubles must evaluate exactly 9 distinct combinations and cover the four
    // corners -- no missing points, no duplicates.
    {
        std::scoped_lock const lock(g_scan_probe_mutex);
        g_scan_pair_samples.clear();
    }

    auto const pop = std::make_unique<OA::GParameterScan>();
    pop->settings().scan_mode = OA::ScanMode::GRID; // grid scan
    pop->settings().parameter_options =
        "d(0, -1., 1., 3), d(1, -1., 1., 3)"; // 3 steps each -> {-1, 0, 1}
    pop->settings().max_iterations = 100000;
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 100000;
    pop->push_back(GScanPairProbe().clone());
    pop->optimize();

    std::scoped_lock const lock(g_scan_probe_mutex);
    std::set<std::pair<double, double>> const combos(
        g_scan_pair_samples.begin(),
        g_scan_pair_samples.end()
    );
    CHECK(combos.size() == 9); // exactly product(n_steps) = 3 * 3
    CHECK(
        g_scan_pair_samples.size() == 9
    ); // and each grid point evaluated exactly once (no duplicates)
    // The four corners are present.
    CHECK(combos.count(std::make_pair(-1., -1.)) == 1);
    CHECK(combos.count(std::make_pair(-1., 1.)) == 1);
    CHECK(combos.count(std::make_pair(1., -1.)) == 1);
    CHECK(combos.count(std::make_pair(1., 1.)) == 1);
}

/******************************************************************************/

TEST_CASE("Parameter scan over a boolean visits each of its two values once", "[flat][oa][ps]") {
    // A grid scan steps through a boolean's grid of two values, whatever the spec's step count (100
    // when a bare b(...) gives none): a third step would read past the grid (std::out_of_range),
    // and a step count of 1 would leave `true` unscanned. The grid itself bounds the traversal:
    // every spec below visits false and true exactly once.
    for(const char *spec : {"b(0)", "b(0, false, true, 5)", "b(0, 1)"}) {
        CAPTURE(spec);
        {
            std::scoped_lock const lock(g_scan_probe_mutex);
            g_scan_bool_samples.clear();
        }

        auto const pop = std::make_unique<OA::GParameterScan>();
        pop->settings().scan_mode = OA::ScanMode::GRID; // grid scan
        pop->settings().parameter_options = spec;
        pop->settings().max_iterations = 100000;
        pop->settings().max_stall_iterations = 0;
        pop->settings().report_interval = 100000;
        pop->push_back(GScanBoolProbe().clone());
        CHECK_NOTHROW(pop->optimize());

        std::scoped_lock const lock(g_scan_probe_mutex);
        CHECK(g_scan_bool_samples.size() == 2);
        CHECK(std::ranges::count(g_scan_bool_samples, false) == 1);
        CHECK(std::ranges::count(g_scan_bool_samples, true) == 1);
    }
}

/******************************************************************************/

TEST_CASE(
    "Parameter scan over a boolean and a double visits their cross product",
    "[flat][oa][ps]"
) {
    // The boolean is the fastest digit of the scan's odometer; with a second scanned variable its
    // traversal must still wrap after its two values, or the scan reads past its grid.
    {
        std::scoped_lock const lock(g_scan_probe_mutex);
        g_scan_bool_double_samples.clear();
    }

    auto const pop = std::make_unique<OA::GParameterScan>();
    pop->settings().scan_mode = OA::ScanMode::GRID; // grid scan
    pop->settings().parameter_options = "b(0), d(0, -1., 1., 3)";
    pop->settings().max_iterations = 100000;
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 100000;
    pop->push_back(GScanBoolDoubleProbe().clone());
    CHECK_NOTHROW(pop->optimize());

    std::scoped_lock const lock(g_scan_probe_mutex);
    std::set<std::pair<bool, double>> const combos(
        g_scan_bool_double_samples.begin(),
        g_scan_bool_double_samples.end()
    );
    CHECK(g_scan_bool_double_samples.size() == 6); // 2 * 3, each once
    CHECK(combos.size() == 6);
    for(const bool b : {false, true}) {
        for(const double x : {-1., 0., 1.}) {
            CHECK(combos.count(std::make_pair(b, x)) == 1);
        }
    }
}

/******************************************************************************/

TEST_CASE(
    "Parameter scan mode does not depend on the order of the two settings",
    "[flat][oa][ps]"
) {
    // The scan objects are built from both settings at the start of a run, not when the
    // specification is set: a configuration file applies parameter_options before scan_mode, so
    // with objects built then, "scan_mode": "grid" would come too late and the scan would draw
    // random values (as on the API when the scan mode is set after the specification).
    const auto run_and_count = [](const std::shared_ptr<OA::GParameterScan> &pop) {
        {
            std::scoped_lock const lock(g_scan_probe_mutex);
            g_scan_bool_samples.clear();
        }
        pop->settings().max_iterations = 100000;
        pop->settings().max_stall_iterations = 0;
        pop->settings().report_interval = 100000;
        pop->push_back(GScanBoolProbe().clone());
        CHECK_NOTHROW(pop->optimize());
        std::scoped_lock const lock(g_scan_probe_mutex);
        CHECK(g_scan_bool_samples.size() == 2); // a grid: both values once (a random scan: 100)
        CHECK(std::ranges::count(g_scan_bool_samples, false) == 1);
        CHECK(std::ranges::count(g_scan_bool_samples, true) == 1);
    };

    SECTION("from a configuration file") {
        const auto dir = Gem::Common::Testing::processScratchPath("geneva_parameter_scan_tests");
        std::filesystem::create_directories(dir);
        const auto cfg = dir / "GParameterScan.json";
        {
            std::ofstream out(cfg);
            out << R"json({
                "parameter_options": { "value": "b(0)" },
                "scan_mode": { "value": "GRID" }
            })json"
                << '\n';
        }
        auto const pop = std::make_shared<OA::GParameterScan>();
        Gem::Common::GParserBuilder gpb;
        pop->addConfigurationOptions(gpb);
        REQUIRE_NOTHROW(gpb.parseConfigFile(cfg));
        std::filesystem::remove(cfg);
        CHECK(pop->settings().scan_mode == OA::ScanMode::GRID);
        run_and_count(pop);
    }

    SECTION("on the API, the mode set after the specification") {
        auto const pop = std::make_shared<OA::GParameterScan>();
        pop->settings().parameter_options = "b(0)";
        pop->settings().scan_mode = OA::ScanMode::GRID;
        run_and_count(pop);
    }
}

/******************************************************************************/

TEST_CASE(
    "Parameter scan reads each scan mode from a configuration file and refuses others",
    "[flat][oa][ps]"
) {
    // A configuration file names the mode; a name that is none of the modes is refused when the file
    // is read, a standard deviation that is not positive and finite or a flip probability outside
    // [0, 1] when the settings are checked.
    const auto dir = Gem::Common::Testing::processScratchPath("geneva_parameter_scan_mode_tests");
    std::filesystem::create_directories(dir);
    const auto cfg = dir / "GParameterScan.json";
    const auto parse = [&cfg](std::string const &name) {
        {
            std::ofstream out(cfg);
            out << R"({ "scan_mode": { "value": ")" << name << R"(" } })" << '\n';
        }
        auto const pop = std::make_unique<OA::GParameterScan>();
        Gem::Common::GParserBuilder gpb;
        pop->addConfigurationOptions(gpb);
        gpb.parseConfigFile(cfg);
        std::filesystem::remove(cfg);
        return pop->settings().scan_mode;
    };
    CHECK(parse("RANDOM") == OA::ScanMode::RANDOM);
    CHECK(parse("GRID") == OA::ScanMode::GRID);
    CHECK(parse("AROUND_START") == OA::ScanMode::AROUND_START);
    for(char const *name : {"spiral", "grid", "1", ""}) {
        CAPTURE(name);
        CHECK_THROWS(parse(name));
    }
    std::filesystem::remove(cfg);

    for(double const sigma : {0., -0.1, std::numeric_limits<double>::infinity()}) {
        CAPTURE(sigma);
        OA::GParameterScanSettings settings;
        settings.scan_sigma = sigma;
        CHECK_THROWS_WITH(settings.check(), Catch::Matchers::ContainsSubstring("scan_sigma"));
    }
    for(double const probability : {-0.1, 1.5}) {
        CAPTURE(probability);
        OA::GParameterScanSettings settings;
        settings.scan_flip_probability = probability;
        CHECK_THROWS_WITH(
            settings.check(),
            Catch::Matchers::ContainsSubstring("scan_flip_probability")
        );
    }
    OA::GParameterScanSettings settings;
    settings.scan_mode = static_cast<OA::ScanMode>(7);
    CHECK_THROWS_WITH(settings.check(), Catch::Matchers::ContainsSubstring("scan_mode"));
    settings = OA::GParameterScanSettings{};
    settings.scan_flip_probability = 0.;
    CHECK_NOTHROW(settings.check());
}

/******************************************************************************/

TEST_CASE(
    "A parameter-scan specification with a label is refused when it is parsed",
    "[flat][oa][ps]"
) {
    // A specification addresses each variable by its index; the grammar refuses a trailing label,
    // not only the scan when it runs.
    for(const char *spec :
        {"d(0, -1., 1., 10, x)",
         "f(0, -1., 1., x)",
         "i(0, 0, 5, 3, x)",
         "b(0, x)",
         "b(0, false, true, 5, x)"}) {
        CAPTURE(spec);
        CHECK_THROWS_WITH(
            Genome::parseScanSpecs(spec),
            Catch::Matchers::ContainsSubstring("\"x\"") &&
                Catch::Matchers::ContainsSubstring("is not a step count")
        );
    }
    // The settings of a parameter scan refuse such a specification
    OA::GParameterScan scan;
    scan.settings().parameter_options = "d(0, -1., 1., 10, x)";
    CHECK_THROWS_AS(scan.checkSettings(), Gem::Common::GException);
    scan.settings() = OA::GParameterScanSettings{};

    // An empty field is refused, not skipped: read without it, "d(0,,-1.,1.)" would be a valid spec
    CHECK_THROWS_AS(Genome::parseScanSpecs("d(0,,-1.,1.)"), Gem::Common::GException);

    // The message of a specification that is malformed names the fragment: a type letter that is
    // none, a parenthesis that is missing, an empty field or empty parentheses, and a second
    // simple scan
    for(const char *spec : {"x(0, 1)", "d(0, -1., 1.", "d 0, -1., 1.)", "d(0,,-1.,1.)", "s()"}) {
        CAPTURE(spec);
        CHECK_THROWS_WITH(
            Genome::parseScanSpecs(spec),
            Catch::Matchers::ContainsSubstring("Could not parse parameter-property fragment: ")
        );
    }
    CHECK_THROWS_WITH(
        Genome::parseScanSpecs("s(3), s(4)"),
        Catch::Matchers::ContainsSubstring(
            "Found 2 simple scan entries where a maximum of 1 is allowed"
        )
    );
    // A scan mode that is none of the modes (only a value set in code can be one)
    OA::GParameterScan other_mode;
    other_mode.settings().scan_mode = static_cast<OA::ScanMode>(99);
    CHECK_THROWS_WITH(
        other_mode.checkSettings(),
        Catch::Matchers::ContainsSubstring("The parameter scan's scan_mode is ") &&
            Catch::Matchers::ContainsSubstring("; it is one of ")
    );

    // A number is read as a whole and refused with the parser's message otherwise: "1.x" is not 1,
    // "2.5" is not 2, and text or a number out of range is a GException, not
    // std::invalid_argument / std::out_of_range.
    for(const char *spec :
        {"d(0, -1., 1.x)",
         "f(0, abc, 1.)",
         "i(0, 0, 2.5)",
         "i(0, 0, 99999999999)",
         "s(99999999999999999999999)",
         "b(0, false, yes)"}) {
        CAPTURE(spec);
        CHECK_THROWS_WITH(
            Genome::parseScanSpecs(spec),
            Catch::Matchers::ContainsSubstring("Could not parse parameter-property fragment")
        );
    }

    // The forms without a label are read
    Genome::ScanSpecs const specs =
        Genome::parseScanSpecs("d(3, -1., 1., 10), b(2), b(4, 7), i(1, 0, 5)");
    REQUIRE(specs.d.size() == 1);
    CHECK(specs.d[0].index == 3);
    CHECK(specs.d[0].n_steps == 10);
    REQUIRE(specs.b.size() == 2);
    CHECK(specs.b[0].index == 2);
    CHECK(specs.b[1].index == 4);
    CHECK(specs.b[1].n_steps == 7);
    REQUIRE(specs.i.size() == 1);
    CHECK(specs.i[0].index == 1);
    CHECK(specs.i[0].n_steps == 100); // the default step count
}

/******************************************************************************/

TEST_CASE(
    "A parameter-scan specification with a boundary that is no finite number is refused",
    "[flat][oa][ps]"
) {
    // A boundary that the number reader takes but that is no finite number (a scan over it would
    // evaluate NaN or draw from an infinite range) is refused with a message that names the fragment
    for(const char *spec :
        {"d(0, nan, 1.)",
         "d(0, -1., inf, 5)",
         "f(0, -inf, 1.)",
         "f(0, 0., NaN)",
         "d(0,infinity,1)"}) {
        CAPTURE(spec);
        CHECK_THROWS_WITH(
            Genome::parseScanSpecs(spec),
            Catch::Matchers::ContainsSubstring("are not both finite numbers") &&
                Catch::Matchers::ContainsSubstring(std::string(spec).substr(2, 4))
        );
    }
}

/******************************************************************************/

TEST_CASE("Parameter scan counts the points it evaluated in every mode", "[flat][oa][ps]") {
    // Guards against a scan that counts only the points of a simple scan "s(N)": after a grid, or a
    // scan of a parameter at random, the count was 0
    std::size_t evaluated = 0;
    const auto count = [&evaluated](const std::string &spec) {
        {
            std::scoped_lock const lock(g_scan_probe_mutex);
            g_scan_pair_samples.clear();
        }
        OA::GParameterScan scan;
        scan.settings().parameter_options = spec;
        scan.settings().population_size = 5; // the last batch is not full
        scan.settings().max_iterations = 100000;
        scan.settings().max_stall_iterations = 0;
        scan.settings().report_interval = 100000;
        scan.push_back(GScanPairProbe().clone());
        scan.optimize();
        std::scoped_lock const lock(g_scan_probe_mutex);
        evaluated = g_scan_pair_samples.size();
        return scan.nPointsEvaluated();
    };
    CHECK(count("d(0, 0., 1., 4), d(1, 0., 1., 3)") == 12);
    CHECK(evaluated == 12);
    CHECK(count("s(7)") == 7);
    CHECK(evaluated == 7);
}

/******************************************************************************/

TEST_CASE("Parameter scan simple-scan evaluates exactly N random items", "[flat][oa][ps]") {
    // The counter is incremented before the population-full break, and the population is trimmed to
    // its size (no un-initialized clone kept). A simple scan "s(k)" must evaluate exactly k random
    // items.
    constexpr std::size_t K = 7;
    {
        std::scoped_lock const lock(g_scan_probe_mutex);
        g_scan_pair_samples.clear();
    }

    auto const pop = std::make_unique<OA::GParameterScan>();
    // simple-scan mode: randomly (re-)initialize whole individuals
    pop->settings().parameter_options = "s(" + std::to_string(K) + ")";
    pop->settings().max_iterations = 100000;
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 100000;
    pop->push_back(GScanPairProbe().clone());
    pop->optimize();

    CHECK(pop->nPointsEvaluated() == K); // exact count, not k-1

    std::scoped_lock const lock(g_scan_probe_mutex);
    CHECK(g_scan_pair_samples.size() == K); // exactly k items evaluated, no stale extra
}

/******************************************************************************/

TEST_CASE("Parameter scan compare detects scan-state differences", "[flat][oa][ps]") {
    using Gem::Common::Expectation;

    // Two grid scans that differ only in their parameter specs compare unequal (their settings
    // differ), and a copy of a scan in the middle of its grid compares equal, its grids included. Two
    // scans that differ in their grids alone cannot be made through the public interface; that the
    // grids travel with a copy and an archive is checked by the resumed scans below.
    auto const a = std::make_unique<OA::GParameterScan>();
    a->settings().scan_mode = OA::ScanMode::GRID;
    a->settings().parameter_options = "d(0, -5., 5., 3)";

    auto const b = std::make_unique<OA::GParameterScan>();
    b->settings().scan_mode = OA::ScanMode::GRID;
    b->settings().parameter_options =
        "d(0, -3., 3., 3)"; // same arity / steps, different bounds -> different grid

    CHECK_THROWS(a->compare(*b, Expectation::EQUALITY, 0.)); // grids differ -> not equal

    // A copy compares equal, before a run and in the middle of the grid
    auto const a_clone = std::make_unique<OA::GParameterScan>(*a);
    CHECK_NOTHROW(a->compare(*a_clone, Expectation::EQUALITY, 0.));
    a->settings().population_size = 1;
    a->settings().max_iterations = 2; // of the 3 points
    a->settings().max_stall_iterations = 0;
    a->settings().report_interval = 0;
    a->push_back(GSphereOA().clone());
    a->optimize();
    auto const a_running = std::make_unique<OA::GParameterScan>(*a);
    CHECK_NOTHROW(a->compare(*a_running, Expectation::EQUALITY, 0.));
}

/******************************************************************************/

TEST_CASE("Parameter scan survives a serialization round-trip", "[flat][oa][ps]") {
    using Gem::Common::Expectation;
    using Gem::Common::SerializationMode;

    // A grid scan that has not run yet, written to a string and read back, compares equal (its
    // settings and empty grids). That the grids of a running scan travel with an archive is checked
    // by "Parameter scan grid resumed from a checkpoint visits the rest once", in both formats.
    auto const a = std::make_unique<OA::GParameterScan>();
    a->settings().scan_mode = OA::ScanMode::GRID;
    a->settings().parameter_options =
        "d(0, -5., 5., 3), i(1, 0, 4, 5), b(2)"; // mixed double / int32 / bool grids

    for(auto const mode : {SerializationMode::BINARY, SerializationMode::JSON}) {
        const std::string archived = a->toString(mode);
        auto const restored = std::make_unique<OA::GParameterScan>();
        restored->fromString(archived, mode);
        // Equal on every scan parameter (the grids included) only if the vectors round-tripped.
        CHECK_NOTHROW(a->compare(*restored, Expectation::EQUALITY, 0.));
    }
}

/******************************************************************************/

TEST_CASE("Parameter scan with no scanned parameters does not crash", "[flat][oa][ps]") {
    // With no scanned parameters (and not in simple-scan mode) the central parameter vector is
    // empty; advancing it must halt cleanly instead of dereferencing all_par_cnt_.begin() on an
    // empty container.
    auto const pop = std::make_unique<OA::GParameterScan>();
    pop->settings().max_iterations = 10;
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 100000;
    pop->settings().parameter_options = "s(0)"; // neither scanned parameters nor random scans
    pop->push_back(GSphereOA().clone());
    CHECK_NOTHROW(pop->optimize());
}

/******************************************************************************/

TEST_CASE(
    "Parameter scan without a specification and random scans off covers its full grid in the "
    "bounds",
    "[flat][oa][ps]"
) {
    // Without parameter_options and with scan_mode GRID every parameter is scanned on its full
    // grid within its declared bounds: 100 doubles from the lower bound to just below the upper one,
    // every one of the 121 values of the int32 and both of the boolean, each of the 24200 points
    // once. Guards against a default that scans fixed ranges, only some of the parameters, or a grid
    // cut to a size limit.
    CHECK(OA::GParameterScanSettings{}.parameter_options.empty());
    {
        std::scoped_lock const lock(g_scan_probe_mutex);
        g_scan_mixed_samples.clear();
    }

    auto const pop = std::make_unique<OA::GParameterScan>();
    pop->settings().scan_mode = OA::ScanMode::GRID;
    pop->settings().population_size = 1000;
    pop->settings().max_iterations = 100000;
    pop->settings().report_interval = 0;
    pop->push_back(GScanMixedProbe().clone());
    pop->optimize();
    CHECK(pop->nEvaluations() == 24200);

    std::scoped_lock const lock(g_scan_probe_mutex);
    REQUIRE(g_scan_mixed_samples.size() == 24200);
    std::set<std::tuple<double, std::int32_t, bool>> const points(
        g_scan_mixed_samples.begin(),
        g_scan_mixed_samples.end()
    );
    CHECK(points.size() == 24200);
    std::set<double> xs;
    std::set<std::int32_t> is;
    std::set<bool> flags;
    for(auto const &[x, i, flag] : g_scan_mixed_samples) {
        xs.insert(x);
        is.insert(i);
        flags.insert(flag);
    }
    CHECK(xs.size() == 100);
    CHECK(*xs.begin() == -2.);
    CHECK(*xs.rbegin() < 3.);
    CHECK(*xs.rbegin() > 2.99);
    CHECK(is.size() == 121);
    CHECK(*is.begin() == -60);
    CHECK(*is.rbegin() == 60);
    CHECK(flags == std::set<bool>{false, true});
}

/******************************************************************************/

TEST_CASE(
    "Parameter scan without a specification draws 10000 random points within the bounds",
    "[flat][oa][ps]"
) {
    // Without parameter_options and with scan_mode RANDOM (the default) the scan draws 10000
    // points, each drawing every parameter anew within its bounds (the unbounded one within its
    // initialization range), spread over all of it. Guards against parameters left unscanned,
    // scanned outside their ranges, or drawn fewer times than there are points.
    CHECK(OA::GParameterScanSettings{}.scan_mode == OA::ScanMode::RANDOM);
    {
        std::scoped_lock const lock(g_scan_probe_mutex);
        g_scan_wide_samples.clear();
    }

    auto const pop = std::make_unique<OA::GParameterScan>();
    pop->settings().max_iterations = 100000;
    pop->settings().report_interval = 0;
    pop->push_back(GScanWideProbe().clone());
    pop->optimize();
    CHECK(pop->nEvaluations() == Gem::Geneva::DEFAULT_PAR_SCAN_POINTS);

    std::scoped_lock const lock(g_scan_probe_mutex);
    REQUIRE(g_scan_wide_samples.size() == Gem::Geneva::DEFAULT_PAR_SCAN_POINTS);
    constexpr std::array<std::pair<double, double>, 4> RANGES{
        {{-1., 1.}, {10., 20.}, {-5., -4.}, {100., 101.}}
    };
    for(std::size_t k = 0; k < RANGES.size(); ++k) {
        CAPTURE(k);
        auto const [lower, upper] = RANGES.at(k);
        auto const values =
            g_scan_wide_samples | std::views::transform([k](auto const &p) { return p.at(k); });
        auto const [lowest, highest] = std::ranges::minmax(values);
        // Every point draws the parameter anew (continuous draws do not repeat)
        CHECK(
            std::set<double>(values.begin(), values.end()).size() ==
            Gem::Geneva::DEFAULT_PAR_SCAN_POINTS
        );
        CHECK(lowest >= lower);
        CHECK(highest < upper);
        // Spread over the range: both of its outer tenths are reached
        CHECK(lowest < lower + 0.1 * (upper - lower));
        CHECK(highest > upper - 0.1 * (upper - lower));
    }
}

/******************************************************************************/
// The grid of a parameter scan against a reference computed in the test. A grid scan visits the
// Cartesian product of its axes. A floating-point axis of n steps from l to u holds
// l + (u - l) k / (n - 1), k = 0 .. n - 1, both ends included; a point on the upper bound of a bounded
// parameter (whose range is half open) is evaluated at the largest value below that bound. An integer
// axis holds the same points rounded to the nearest integer, so an axis with more steps than integers
// visits some of them more than once. A boolean axis holds false and true. Parameters the
// specification does not name keep the values of the individual the scan was given.

namespace {

// The record is global: the algorithm evaluates clones of the probe, which no test can reach.
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
/// Every point the grid probe was evaluated at, with the iteration it was evaluated in
std::vector<std::pair<std::uint32_t, std::vector<double>>> g_scan_grid_samples;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

/** @brief The genomes of the grid probe */
enum class GridGenome : std::uint8_t {
    /**
     * Four doubles in [-4, 4), two floats in [-1, 1), three int32 in [-20, 20] and two booleans, each
     * with a start value of its own (the coordinates of a point: 0-3, 4-5, 6-8, 9-10)
     */
    MIXED,
    /**
     * An inactive double in [-4, 4) started at 2.5, a float in [-1, 1), an int32 without bounds
     * (initialization range [2, 4]) and a boolean (the coordinates of a point: 0, 1, 2, 3)
     */
    SMALL
};

/**
 * @brief A probe recording every point it is evaluated at: the values of all its parameters, doubles
 * first, then floats, int32 and booleans, each in the order of its channel.
 */
class GScanGridProbe : public Genome::GGenomeT<GScanGridProbe> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    /** @brief Its own name: a checkpoint holds it */
    static constexpr std::string_view class_name = "GScanGridProbe";

    /** @brief The probe with the mixed genome */
    GScanGridProbe()
      : GScanGridProbe(GridGenome::MIXED) {
    }

    /** @brief The probe with the given genome @param genome Which genome */
    explicit GScanGridProbe(GridGenome genome) {
        Genome::GGenomeBuilder b;
        if(genome == GridGenome::MIXED) {
            for(double const start : {0.25, 0.5, 0.75, 1.25}) {
                b.add<double>(Genome::Bounds{-4., 4.}).init(start);
            }
            for(float const start : {0.125F, -0.375F}) {
                b.add<float>(Genome::Bounds{-1.F, 1.F}).init(start);
            }
            for(std::int32_t const start : {3, -7, 11}) {
                b.add<std::int32_t>(Genome::Bounds{-20, 20}).init(start);
            }
            b.add<bool>().init(true);
            b.add<bool>().init(false);
        }
        else {
            b.add<double>(Genome::Bounds{-4., 4.}).init(2.5).fixed();
            b.add<float>(Genome::Bounds{-1.F, 1.F}).init(0.F);
            b.add<std::int32_t>(Genome::Unbounded<std::int32_t>{.init_range = {2, 4}}).init(3);
            b.add<bool>();
        }
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        std::vector<double> point;
        auto const append = [this, &point]<typename T>(std::type_identity<T>) {
            if(this->countParameters<T>() > 0) {
                for(T const value : this->parameterValues<T>()) {
                    point.push_back(static_cast<double>(value));
                }
            }
        };
        append(std::type_identity<double>{});
        append(std::type_identity<float>{});
        append(std::type_identity<std::int32_t>{});
        append(std::type_identity<bool>{});
        double sum = 0.;
        for(double const x : point) {
            sum += x * x;
        }
        {
            std::scoped_lock const lock(g_scan_probe_mutex);
            g_scan_grid_samples.emplace_back(this->assignedIteration(), std::move(point));
        }
        return {sum};
    }
};

/** @brief One scanned coordinate of a point and the values the reference expects for it */
struct GridAxis {
    std::size_t coord = 0;      ///< The position of the parameter in a recorded point
    std::vector<double> values; ///< Its values on the grid
};

/**
 * @brief A floating-point axis: n points evenly spaced from lower to upper, both included; a point on
 * or above the parameter's upper bound becomes the largest value of fp_type below it
 * @param coord The position of the parameter in a recorded point
 * @param lower The first point
 * @param upper The last point
 * @param n The number of points
 * @param bound The upper bound of the parameter
 * @return The axis
 */
template <std::floating_point fp_type>
GridAxis fpAxis(std::size_t coord, double lower, double upper, std::size_t n, fp_type bound) {
    GridAxis axis{.coord = coord, .values = {}};
    for(std::size_t k = 0; k < n; ++k) {
        double value =
            lower + ((upper - lower) * static_cast<double>(k) / static_cast<double>(n - 1));
        if(value >= static_cast<double>(bound)) {
            value =
                static_cast<double>(std::nextafter(bound, std::numeric_limits<fp_type>::lowest()));
        }
        axis.values.push_back(value);
    }
    return axis;
}

/**
 * @brief An integer axis: n points evenly spaced from lower to upper, each rounded to the nearest
 * integer (exact integer arithmetic; a point halfway between two integers is refused, as the
 * reference does not state how a tie rounds)
 * @param coord The position of the parameter in a recorded point
 * @param lower The first point
 * @param upper The last point, not below lower
 * @param n The number of points
 * @return The axis
 */
GridAxis intAxis(std::size_t coord, std::int64_t lower, std::int64_t upper, std::int64_t n) {
    GridAxis axis{.coord = coord, .values = {}};
    std::int64_t const den = n - 1;
    for(std::int64_t k = 0; k < n; ++k) {
        std::int64_t const num = (upper - lower) * k;
        std::int64_t const rest = num % den;
        REQUIRE(2 * rest != den);
        std::int64_t const nearest = lower + (num / den) + (2 * rest > den ? 1 : 0);
        axis.values.push_back(static_cast<double>(nearest));
    }
    return axis;
}

/** @brief A boolean axis @param coord The position of the parameter in a recorded point @return It */
GridAxis boolAxis(std::size_t coord) {
    return GridAxis{.coord = coord, .values = {0., 1.}};
}

/**
 * @brief The points of a grid: every combination of the values of its axes, the other coordinates as
 * in the start point
 * @param start The values of the individual the scan was given
 * @param axes The scanned coordinates
 * @return The points, as many as the product of the axes' sizes
 */
std::vector<std::vector<double>>
gridPoints(std::vector<double> const &start, std::vector<GridAxis> const &axes) {
    std::vector<std::vector<double>> points{start};
    for(auto const &axis : axes) {
        std::vector<std::vector<double>> extended;
        for(auto const &point : points) {
            for(double const value : axis.values) {
                extended.push_back(point);
                extended.back().at(axis.coord) = value;
            }
        }
        points = std::move(extended);
    }
    return points;
}

/** @brief The start values of the mixed genome, in the order of a recorded point */
std::vector<double> mixedStart() {
    return {0.25, 0.5, 0.75, 1.25, 0.125, -0.375, 3., -7., 11., 1., 0.};
}

/**
 * @brief Checks that the recorded points are the expected ones as a multiset: each expected point
 * as often as the reference holds it, none missing, none other (coordinates equal within 1e-6, far
 * below the spacing of every grid here)
 * @param recorded The recorded points
 * @param expected The points of the reference
 */
void checkSamePoints(
    std::vector<std::vector<double>> recorded,
    std::vector<std::vector<double>> expected
) {
    std::ranges::sort(recorded);
    std::ranges::sort(expected);
    REQUIRE(recorded.size() == expected.size());
    std::size_t mismatches = 0;
    std::optional<std::pair<std::vector<double>, std::vector<double>>> first_mismatch;
    for(std::size_t p = 0; p < recorded.size(); ++p) {
        REQUIRE(recorded[p].size() == expected[p].size());
        for(std::size_t c = 0; c < recorded[p].size(); ++c) {
            if(std::abs(recorded[p][c] - expected[p][c]) > 1e-6) {
                ++mismatches;
                if(not first_mismatch) {
                    first_mismatch.emplace(recorded[p], expected[p]);
                }
                break;
            }
        }
    }
    if(first_mismatch) {
        CAPTURE(first_mismatch->first, first_mismatch->second);
        CHECK(mismatches == 0);
    }
}

/**
 * @brief Checks that the recorded points of the mixed genome lie within its bounds: doubles in
 * [-4, 4), floats in [-1, 1), int32 in [-20, 20]
 * @param recorded The recorded points
 */
void checkMixedBounds(std::vector<std::vector<double>> const &recorded) {
    std::size_t outside = 0;
    for(auto const &point : recorded) {
        for(std::size_t c = 0; c < 4; ++c) {
            outside += (point.at(c) < -4. || point.at(c) >= 4.) ? 1 : 0;
        }
        for(std::size_t c = 4; c < 6; ++c) {
            outside += (point.at(c) < -1. || point.at(c) >= 1.) ? 1 : 0;
        }
        for(std::size_t c = 6; c < 9; ++c) {
            outside += (point.at(c) < -20. || point.at(c) > 20.) ? 1 : 0;
        }
    }
    CHECK(outside == 0);
}

/**
 * @brief Checks how a scan of n_points points spread over its iterations: whole populations in
 * consecutive iterations, the rest in the last one, and no iteration after it
 * @param n_points The number of points of the grid
 * @param pop_size The population size
 * @param iterations_counted The iteration counter of the algorithm after the run
 */
void checkIterations(std::size_t n_points, std::size_t pop_size, std::uint32_t iterations_counted) {
    std::map<std::uint32_t, std::size_t> per_iteration;
    {
        std::scoped_lock const lock(g_scan_probe_mutex);
        for(auto const &sample : g_scan_grid_samples) {
            ++per_iteration[sample.first];
        }
    }
    std::size_t const n_iterations = (n_points + pop_size - 1) / pop_size;
    REQUIRE(per_iteration.size() == n_iterations);
    std::uint32_t const first = per_iteration.begin()->first;
    std::size_t j = 0;
    for(auto const &[iteration, count] : per_iteration) {
        CAPTURE(iteration);
        CHECK(iteration == first + j);
        CHECK(
            count == (j + 1 < n_iterations ? pop_size : n_points - ((n_iterations - 1) * pop_size))
        );
        ++j;
    }
    // The run ends with the iteration that evaluated the last point (the counter has counted on)
    CHECK(iterations_counted == per_iteration.rbegin()->first + 1);
}

/** @brief The points recorded so far, without their iterations @return They */
std::vector<std::vector<double>> recordedPoints() {
    std::scoped_lock const lock(g_scan_probe_mutex);
    std::vector<std::vector<double>> points;
    points.reserve(g_scan_grid_samples.size());
    for(auto const &sample : g_scan_grid_samples) {
        points.push_back(sample.second);
    }
    return points;
}

/** @brief Clears the record of the grid probe */
void clearGridSamples() {
    std::scoped_lock const lock(g_scan_probe_mutex);
    g_scan_grid_samples.clear();
}

/**
 * @brief A grid scan of the given probe, run until its grid is exhausted
 * @param spec The setting parameter_options
 * @param pop_size The population size
 * @param genome The genome of the probe
 * @return The algorithm after the run
 */
std::shared_ptr<OA::GParameterScan>
runGridScan(std::string const &spec, std::size_t pop_size, GridGenome genome = GridGenome::MIXED) {
    clearGridSamples();
    auto const pop = std::make_shared<OA::GParameterScan>();
    pop->settings().scan_mode = OA::ScanMode::GRID;
    pop->settings().parameter_options = spec;
    pop->settings().population_size = pop_size;
    pop->settings().max_iterations = 100000;
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 0;
    pop->push_back(GScanGridProbe(genome).clone());
    pop->optimize();
    return pop;
}

} // namespace

GEM_REGISTER_ARCHIVABLE(GScanGridProbe) // NOLINT

TEST_CASE(
    "Parameter scan grid over four types and indices with gaps matches its reference",
    "[flat][oa][ps]"
) {
    // A double, a float, an int32 and a boolean, each named by an index that leaves others of its
    // channel unscanned, with step counts 5, 3, 5 and 2: 150 points, each evaluated once, the upper
    // ends of the double and the float just below their bounds, every unscanned parameter at its start
    // value. Population sizes of one, between, equal to and above the grid's size divide it into
    // iterations with and without a remainder.
    std::string const spec = "d(3, -4., 4., 5), f(1, -1., 1., 3), i(1, -2, 2, 5), b(0)";
    auto const expected = gridPoints(
        mixedStart(),
        {fpAxis(3, -4., 4., 5, 4.), fpAxis(5, -1., 1., 3, 1.F), intAxis(7, -2, 2, 5), boolAxis(9)}
    );
    REQUIRE(expected.size() == 150);
    for(std::size_t const pop_size : {1UZ, 7UZ, 10UZ, 150UZ, 151UZ}) {
        CAPTURE(pop_size);
        auto const pop = runGridScan(spec, pop_size);
        CHECK(pop->nEvaluations() == 150);
        checkSamePoints(recordedPoints(), expected);
        checkMixedBounds(recordedPoints());
        checkIterations(150, pop_size, pop->iteration());
    }
}

/******************************************************************************/

TEST_CASE(
    "Parameter scan grid of three doubles and a float with uneven steps matches its reference",
    "[flat][oa][ps]"
) {
    // Ranges inside the bounds and one up to the bound, listed out of the order of the channel:
    // 4 x 3 x 2 x 4 = 96 points, each once.
    std::string const spec =
        "d(2, 0.5, 1.5, 3), d(0, -1., 2., 4), d(1, -4., 4., 2), f(0, -0.5, 0.25, 4)";
    auto const expected = gridPoints(
        mixedStart(),
        {fpAxis(2, 0.5, 1.5, 3, 4.),
         fpAxis(0, -1., 2., 4, 4.),
         fpAxis(1, -4., 4., 2, 4.),
         fpAxis(4, -0.5, 0.25, 4, 1.F)}
    );
    REQUIRE(expected.size() == 96);
    auto const pop = runGridScan(spec, 25);
    CHECK(pop->nEvaluations() == 96);
    checkSamePoints(recordedPoints(), expected);
    checkMixedBounds(recordedPoints());
    checkIterations(96, 25, pop->iteration());
}

/******************************************************************************/

TEST_CASE(
    "Parameter scan integer axis with more steps than integers visits rounded points",
    "[flat][oa][ps]"
) {
    // Six steps over [0, 3] are 0, 0.6, 1.2, 1.8, 2.4 and 3, rounded to 0, 1, 1, 2, 2 and 3: the
    // integers 1 and 2 are evaluated twice with every value of the second axis, as the step count asks.
    auto const expected = gridPoints(mixedStart(), {intAxis(8, 0, 3, 6), intAxis(6, -1, 1, 3)});
    REQUIRE(expected.size() == 18);
    auto const pop = runGridScan("i(2, 0, 3, 6), i(0, -1, 1, 3)", 4);
    CHECK(pop->nEvaluations() == 18);
    auto const recorded = recordedPoints();
    checkSamePoints(recorded, expected);
    CHECK(std::set<std::vector<double>>(recorded.begin(), recorded.end()).size() == 12);
    checkIterations(18, 4, pop->iteration());
}

/******************************************************************************/

TEST_CASE(
    "Parameter scan without a specification covers the grid of a small genome in its bounds",
    "[flat][oa][ps]"
) {
    // Without parameter_options and with scan_mode GRID: 100 floats from -1 to just below 1, the
    // three values of the int32's initialization range (it has no bounds), both booleans -- 600
    // points, each once -- and the inactive double keeps its value.
    auto const expected = gridPoints(
        {2.5, 0., 3., 0.},
        {fpAxis(1, -1., 1., 100, 1.F), intAxis(2, 2, 4, 3), boolAxis(3)}
    );
    REQUIRE(expected.size() == 600);
    auto const pop = runGridScan("", 64, GridGenome::SMALL);
    CHECK(pop->nEvaluations() == 600);
    checkSamePoints(recordedPoints(), expected);
    checkIterations(600, 64, pop->iteration());
}

/******************************************************************************/

TEST_CASE("Parameter scan grid resumed from a checkpoint visits the rest once", "[flat][oa][ps]") {
    // A grid scan ended by its iteration limit in the middle of its grid, resumed from its final
    // checkpoint (in each checkpoint format): both runs together evaluate every point of the grid
    // exactly once. Guards against a resumed scan starting its grid again, skipping the points of
    // the iteration after the checkpoint, evaluating the checkpoint's population again, or an
    // archive that drops the grids or the position in them.
    namespace Fs = std::filesystem;
    using Gem::Common::SerializationMode;
    auto const format = GENERATE(SerializationMode::BINARY, SerializationMode::JSON);
    CAPTURE(format);
    std::string const spec = "d(3, -4., 4., 5), f(1, -1., 1., 3), i(1, -2, 2, 5), b(0)";
    auto const expected = gridPoints(
        mixedStart(),
        {fpAxis(3, -4., 4., 5, 4.), fpAxis(5, -1., 1., 3, 1.F), intAxis(7, -2, 2, 5), boolAxis(9)}
    );
    Fs::path const cp_dir = Gem::Common::Testing::processScratchPath("geneva-ps-grid-resume-test");
    Fs::remove_all(cp_dir);

    clearGridSamples();
    auto const first = std::make_unique<OA::GParameterScan>();
    first->settings().scan_mode = OA::ScanMode::GRID;
    first->settings().parameter_options = spec;
    first->settings().population_size = 7;
    first->settings().max_iterations = 5; // 35 of the 150 points
    first->settings().max_stall_iterations = 0;
    first->settings().report_interval = 0;
    first->settings().checkpoint_interval = 1000; // the first iteration and the final one
    first->settings().checkpoint_directory = cp_dir.string();
    first->settings().checkpoint_base_name = "grid.cp";
    first->settings().checkpoint_format = format;
    first->push_back(GScanGridProbe().clone());
    first->optimize();
    CHECK(recordedPoints().size() == 35);

    Fs::path final_checkpoint;
    for(auto const &entry : Fs::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            final_checkpoint = entry.path();
        }
    }
    REQUIRE(not final_checkpoint.empty());

    auto const resumed = std::make_unique<OA::GParameterScan>();
    resumed->settings().checkpoint_format = format; // the format the file is read in
    resumed->loadCheckpoint(final_checkpoint);
    Fs::remove_all(cp_dir);
    resumed->settings().max_iterations = 100000;
    resumed->settings().checkpoint_interval = 0;
    resumed->settings().report_interval = 0;
    resumed->optimize(resumed->iteration() + 1);

    checkSamePoints(recordedPoints(), expected);
    checkIterations(150, 7, resumed->iteration());
}

/******************************************************************************/

TEST_CASE(
    "Parameter scan refuses a range beyond the bounds of its parameter when the run starts",
    "[flat][oa][ps]"
) {
    // A range that leaves the bounds of a bounded parameter, or a parameter the individual does not
    // have, is refused before anything is evaluated, in every scan mode. Guards against
    // such points being evaluated elsewhere than asked: a double clamped to its bound (several grid
    // points evaluated at one value) or an integer folded back into its range.
    for(OA::ScanMode const mode :
        {OA::ScanMode::GRID, OA::ScanMode::RANDOM, OA::ScanMode::AROUND_START}) {
        CAPTURE(mode);
        for(char const *spec :
            {"d(0, -10., 10., 5)",
             "d(1, -4., 4.5, 3)",
             "f(1, -1.5, 1., 3)",
             "i(0, 15, 25, 3)",
             "i(2, -21, 0, 3)"}) {
            CAPTURE(spec);
            clearGridSamples();
            auto const pop = std::make_unique<OA::GParameterScan>();
            pop->settings().scan_mode = mode;
            pop->settings().parameter_options = spec;
            pop->settings().report_interval = 0;
            pop->push_back(GScanGridProbe().clone());
            CHECK_THROWS_WITH(
                pop->optimize(),
                Catch::Matchers::ContainsSubstring("leaves its bounds")
            );
            CHECK(recordedPoints().empty());
        }
        for(char const *spec : {"d(4, -1., 1., 3)", "f(2, -1., 1., 3)", "i(3, 0, 2, 3)", "b(2)"}) {
            CAPTURE(spec);
            clearGridSamples();
            auto const pop = std::make_unique<OA::GParameterScan>();
            pop->settings().scan_mode = mode;
            pop->settings().parameter_options = spec;
            pop->settings().report_interval = 0;
            pop->push_back(GScanGridProbe().clone());
            CHECK_THROWS_WITH(
                pop->optimize(),
                Catch::Matchers::ContainsSubstring("of a type of which the individual has")
            );
            CHECK(recordedPoints().empty());
        }
    }

    // A range up to the bounds, both ends included, is taken (the upper end of a floating-point
    // parameter evaluated just below it)
    auto const pop = runGridScan("d(0, -4., 4., 2), f(0, -1., 1., 2), i(0, -20, 20, 2)", 8);
    checkSamePoints(
        recordedPoints(),
        gridPoints(
            mixedStart(),
            {fpAxis(0, -4., 4., 2, 4.), fpAxis(4, -1., 1., 2, 1.F), intAxis(6, -20, 20, 2)}
        )
    );
}

/******************************************************************************/
// The scan around the start (scan_mode AROUND_START). Each point scatters every scanned parameter
// around the start individual: a numeric one normally distributed (an integer one rounded), reflected
// at the ends of its range, a boolean one flipped. The draws are random, so every check is a property
// of a large sample with a generous tolerance.

namespace {

/** @brief The mean and the standard deviation of one coordinate of the recorded points */
struct CoordStats {
    double mean = 0.; ///< The mean
    double sd = 0.;   ///< The standard deviation
};

/**
 * @brief The mean and standard deviation of one coordinate
 * @param points The recorded points
 * @param coord The coordinate
 * @return Its statistics
 */
CoordStats coordStats(std::vector<std::vector<double>> const &points, std::size_t coord) {
    double sum = 0.;
    double sum_sq = 0.;
    for(auto const &point : points) {
        sum += point.at(coord);
        sum_sq += point.at(coord) * point.at(coord);
    }
    auto const n = static_cast<double>(points.size());
    double const mean = sum / n;
    return {.mean = mean, .sd = std::sqrt(std::max(0., (sum_sq / n) - (mean * mean)))};
}

/**
 * @brief The share of the recorded points whose coordinate has the given value
 * @param points The recorded points
 * @param coord The coordinate
 * @param value The value
 * @return The share, in [0, 1]
 */
double shareOf(std::vector<std::vector<double>> const &points, std::size_t coord, double value) {
    auto const hits =
        std::ranges::count_if(points, [&](auto const &point) { return point.at(coord) == value; });
    return static_cast<double>(hits) / static_cast<double>(points.size());
}

/**
 * @brief A scan around the start of the given individual, run to its end
 * @param start The start individual
 * @param configure Sets the settings that differ from the defaults
 * @return The algorithm after the run
 */
std::shared_ptr<OA::GParameterScan> runAroundStart(
    GScanGridProbe const &start,
    std::function<void(OA::GParameterScanSettings &)> const &configure = {}
) {
    clearGridSamples();
    auto const pop = std::make_shared<OA::GParameterScan>();
    pop->settings().scan_mode = OA::ScanMode::AROUND_START;
    pop->settings().population_size = 500;
    pop->settings().max_iterations = 100000;
    pop->settings().report_interval = 0;
    if(configure) {
        configure(pop->settings());
    }
    pop->push_back(start.clone());
    pop->optimize();
    return pop;
}

} // namespace

TEST_CASE(
    "Parameter scan around the start scatters every parameter around the start individual",
    "[flat][oa][ps]"
) {
    // The defaults: 10000 points; a numeric parameter with the standard deviation 0.05 of its range
    // (doubles 0.4, floats 0.1, integers 2), a boolean flipped with the probability 0.1. Every start
    // lies more than four standard deviations inside its bounds, so the reflection hardly matters.
    // Guards against draws around another centre, with another width, or out of the bounds.
    auto const pop = runAroundStart(GScanGridProbe());
    CHECK(pop->nEvaluations() == Gem::Geneva::DEFAULT_PAR_SCAN_POINTS);
    auto const points = recordedPoints();
    REQUIRE(points.size() == Gem::Geneva::DEFAULT_PAR_SCAN_POINTS);
    checkMixedBounds(points);

    auto const start = mixedStart();
    auto const check_spread = [&](std::size_t coord, double sigma) {
        CAPTURE(coord);
        auto const [mean, sd] = coordStats(points, coord);
        CHECK(std::abs(mean - start.at(coord)) < 0.1 * sigma);
        CHECK(sd > 0.9 * sigma);
        CHECK(sd < 1.1 * sigma);
    };
    for(std::size_t coord = 0; coord < 4; ++coord) {
        check_spread(coord, 0.4);
    }
    for(std::size_t coord = 4; coord < 6; ++coord) {
        check_spread(coord, 0.1);
    }
    for(std::size_t coord = 6; coord < 9; ++coord) {
        check_spread(coord, 2.);
        // Integers: whole numbers, the start and both its neighbours among them
        CHECK(std::ranges::all_of(points, [coord](auto const &p) {
            return p.at(coord) == std::round(p.at(coord));
        }));
        CHECK(shareOf(points, coord, start.at(coord)) > 0.1);
        CHECK(shareOf(points, coord, start.at(coord) - 1.) > 0.1);
        CHECK(shareOf(points, coord, start.at(coord) + 1.) > 0.1);
    }
    for(std::size_t coord = 9; coord < 11; ++coord) {
        CAPTURE(coord);
        double const flipped = shareOf(points, coord, 1. - start.at(coord));
        CHECK(flipped > 0.07);
        CHECK(flipped < 0.13);
    }
}

TEST_CASE(
    "Parameter scan around the start takes an absolute standard deviation and integers at least "
    "0.5",
    "[flat][oa][ps]"
) {
    // With scan_sigma_absolute the standard deviation is scan_sigma in each parameter's own units,
    // whatever its range; an integer one is never below 0.5, so it reaches the neighbours of its
    // start (each with the probability P(0.5 < z * 0.5 < 1.5) = 0.157) and keeps it in 68 % of the
    // points. The flip probability is a setting of its own.
    auto const pop = runAroundStart(GScanGridProbe(), [](auto &s) {
        s.scan_sigma = 0.02;
        s.scan_sigma_absolute = true;
        s.scan_flip_probability = 0.5;
    });
    auto const points = recordedPoints();
    REQUIRE(points.size() == Gem::Geneva::DEFAULT_PAR_SCAN_POINTS);
    auto const start = mixedStart();
    for(std::size_t coord = 0; coord < 6; ++coord) {
        CAPTURE(coord);
        auto const [mean, sd] = coordStats(points, coord);
        CHECK(std::abs(mean - start.at(coord)) < 0.002);
        CHECK(sd > 0.018);
        CHECK(sd < 0.022);
    }
    for(std::size_t coord = 6; coord < 9; ++coord) {
        CAPTURE(coord);
        double const kept = shareOf(points, coord, start.at(coord));
        CHECK(kept > 0.63);
        CHECK(kept < 0.73);
        for(double const neighbour : {start.at(coord) - 1., start.at(coord) + 1.}) {
            double const share = shareOf(points, coord, neighbour);
            CHECK(share > 0.12);
            CHECK(share < 0.19);
        }
    }
    for(std::size_t coord = 9; coord < 11; ++coord) {
        CAPTURE(coord);
        double const flipped = shareOf(points, coord, 1. - start.at(coord));
        CHECK(flipped > 0.45);
        CHECK(flipped < 0.55);
    }
}

TEST_CASE(
    "Parameter scan around a start on the end of its range reflects the draws into the range",
    "[flat][oa][ps]"
) {
    // An own specification whose range begins at the start (double 0.25 in [0.25, 4], int32 3 in
    // [3, 20]): its counts give the 10000 points, and every draw below the range is reflected into
    // it. A reflection gives the density of a halved normal distribution, without a pile-up at the
    // end that clamping would put there (half of all draws).
    auto const pop = runAroundStart(GScanGridProbe(), [](auto &s) {
        s.parameter_options = "d(0, 0.25, 4., 10000), i(0, 3, 20, 1)";
        s.scan_sigma = 0.3; // doubles 1.125, integers 5.1
    });
    auto const points = recordedPoints();
    REQUIRE(points.size() == 10000);
    CHECK(std::ranges::all_of(points, [](auto const &p) {
        return p.at(0) >= 0.25 && p.at(0) < 4. && p.at(6) >= 3. && p.at(6) <= 20.;
    }));
    // The double: about P(|z| < 0.1) = 8 % within a tenth of a standard deviation of the end
    auto const near_end =
        std::ranges::count_if(points, [](auto const &p) { return p.at(0) < 0.25 + 0.1125; });
    CHECK(near_end > 500);
    CHECK(near_end < 1100);
    CHECK(shareOf(points, 0, 0.25) < 0.01);
    // The integer: 3 takes the draws rounded to 3 and to 2 (reflected), P(-0.29 < z < 0.1) = 16 %
    CHECK(shareOf(points, 6, 3.) < 0.25);
    // The parameters without a specification keep their start values
    auto const start = mixedStart();
    for(std::size_t const coord : {1UZ, 2UZ, 3UZ, 4UZ, 5UZ, 7UZ, 8UZ, 9UZ, 10UZ}) {
        CAPTURE(coord);
        CHECK(shareOf(points, coord, start.at(coord)) == 1.);
    }
}

TEST_CASE(
    "Parameter scan around the start draws a parameter without bounds without reflecting it",
    "[flat][oa][ps]"
) {
    // Without a specification, an integer without bounds (initialization range [2, 4]) takes its
    // standard deviation from its initialization range (0.05 * 2, so the minimum 0.5) and is not
    // reflected into it: started at 100, its points stay around 100. The inactive double keeps
    // its value.
    auto start = GScanGridProbe(GridGenome::SMALL);
    start.setParameterValues<std::int32_t>(std::vector<std::int32_t>{100});
    auto const pop = runAroundStart(start);
    auto const points = recordedPoints();
    REQUIRE(points.size() == Gem::Geneva::DEFAULT_PAR_SCAN_POINTS);
    auto const [mean, sd] = coordStats(points, 2);
    CHECK(std::abs(mean - 100.) < 0.05);
    CHECK(sd > 0.45);
    CHECK(sd < 0.65);
    CHECK(shareOf(points, 0, 2.5) == 1.);
}

TEST_CASE(
    "Parameter scan around the start in a chain starts from the best it is given and hands its "
    "best on",
    "[flat][oa][ps]"
) {
    // A chain hands the next algorithm the best individuals of the one before, as GOptimizer does.
    // The scan around the start scatters around the best of them, even when they are given in
    // another order, and the algorithm after it starts from the scan's best. Guards against a
    // centre taken from another individual than the best and against a best lost on the way.
    auto const point_of = [](Genome::GGenome const &ind) {
        std::vector<double> point;
        for(double const x : ind.parameterValues<double>()) {
            point.push_back(x);
        }
        for(float const x : ind.parameterValues<float>()) {
            point.push_back(x);
        }
        for(std::int32_t const x : ind.parameterValues<std::int32_t>()) {
            point.push_back(x);
        }
        for(bool const x : ind.parameterValues<bool>()) {
            point.push_back(x ? 1. : 0.);
        }
        return point;
    };
    GScanGridProbe const proto;
    auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 10;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 3;
    ea->settings().report_interval = 0;
    ea->push_back(proto.clone());
    ea->setAdaptionConfig(OA::defaultAdaptionConfig(proto));
    ea->optimize();
    auto const ea_bests = ea->getBestGlobalIndividuals<Genome::GGenome>();
    REQUIRE(ea_bests.size() > 1);
    auto const centre = point_of(*ea_bests.front());
    double const ea_best = ea_bests.front()->rawFitness();

    clearGridSamples();
    auto const ps = std::make_unique<OA::GParameterScan>();
    ps->settings().scan_mode = OA::ScanMode::AROUND_START;
    ps->settings().scan_sigma = 1e-9;
    ps->settings().scan_sigma_absolute = true;
    ps->settings().scan_flip_probability = 0.;
    ps->settings().population_size = 500;
    ps->settings().max_iterations = 100000;
    ps->settings().report_interval = 0;
    for(auto const &ind : ea_bests | std::views::reverse) {
        ps->push_back(ind->clone());
    }
    ps->optimize();
    auto const points = recordedPoints();
    REQUIRE(points.size() == Gem::Geneva::DEFAULT_PAR_SCAN_POINTS);
    std::size_t off_centre = 0;
    for(auto const &point : points) {
        for(std::size_t coord = 0; coord < point.size(); ++coord) {
            // integers keep a standard deviation of 0.5
            double const tolerance = (coord >= 6 && coord < 9) ? 4. : 1e-6;
            off_centre += std::abs(point.at(coord) - centre.at(coord)) > tolerance ? 1 : 0;
        }
    }
    CHECK(off_centre == 0);

    auto const ps_bests = ps->getBestGlobalIndividuals<Genome::GGenome>();
    double const ps_best = ps_bests.front()->rawFitness();
    CHECK(ps_best <= ea_best);
    auto const next = std::make_unique<OA::GEvolutionaryAlgorithm>();
    next->settings().population_size = 10;
    next->settings().n_parents = 2;
    next->settings().max_iterations = 1;
    next->settings().report_interval = 0;
    for(auto const &ind : ps_bests) {
        next->push_back(ind->clone());
    }
    next->setAdaptionConfig(OA::defaultAdaptionConfig(proto));
    next->optimize();
    CHECK(next->getBestGlobalIndividual<Genome::GGenome>()->rawFitness() <= ps_best);
}

TEST_CASE(
    "Parameter scan around the start resumed from a checkpoint goes on around the same start",
    "[flat][oa][ps]"
) {
    // A scan around the start ended by its iteration limit, resumed from its final checkpoint: the
    // checkpoint carries the start values, standard deviations and the count of the points, so the
    // resumed run draws the rest of the 10000 points around the same start. Guards against a
    // resumed scan drawing around another centre, with another width, or drawing all points again.
    namespace Fs = std::filesystem;
    Fs::path const cp_dir =
        Gem::Common::Testing::processScratchPath("geneva-ps-around-resume-test");
    Fs::remove_all(cp_dir);

    clearGridSamples();
    auto const first = std::make_unique<OA::GParameterScan>();
    first->settings().scan_mode = OA::ScanMode::AROUND_START;
    first->settings().scan_sigma = 0.01;
    first->settings().population_size = 1000;
    first->settings().max_iterations = 3; // 3000 of the 10000 points
    first->settings().report_interval = 0;
    first->settings().checkpoint_interval = 1000; // the first iteration and the final one
    first->settings().checkpoint_directory = cp_dir.string();
    first->settings().checkpoint_base_name = "around.cp";
    first->push_back(GScanGridProbe().clone());
    first->optimize();
    CHECK(recordedPoints().size() == 3000);

    Fs::path final_checkpoint;
    for(auto const &entry : Fs::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            final_checkpoint = entry.path();
        }
    }
    REQUIRE(not final_checkpoint.empty());

    clearGridSamples();
    auto const resumed = std::make_unique<OA::GParameterScan>();
    resumed->loadCheckpoint(final_checkpoint);
    Fs::remove_all(cp_dir);
    CHECK(resumed->settings().scan_mode == OA::ScanMode::AROUND_START);
    CHECK(resumed->settings().scan_sigma == 0.01);
    resumed->settings().max_iterations = 100000;
    resumed->settings().checkpoint_interval = 0;
    resumed->optimize(resumed->iteration() + 1);

    auto const points = recordedPoints();
    CHECK(points.size() == 7000);
    checkMixedBounds(points);
    auto const start = mixedStart();
    for(std::size_t coord = 0; coord < 4; ++coord) {
        CAPTURE(coord);
        auto const [mean, sd] = coordStats(points, coord);
        CHECK(std::abs(mean - start.at(coord)) < 0.01);
        CHECK(sd > 0.07);
        CHECK(sd < 0.09);
    }
}

/******************************************************************************/
// Worked examples for the bi-gaussian + flip kernels, driven end-to-end by an EA.
/******************************************************************************/

TEST_CASE("EA optimizes a flat individual with a BI-GAUSSIAN adaptor", "[flat][oa][bigauss]") {
    // A machinery check: the bi-Gauss kernel drives the EA from f = 45 well below it and keeps
    // every value in its bounds.
    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->settings().population_size = 18;
    pop->settings().n_parents = 6;
    pop->settings().max_iterations = 150;
    pop->settings().report_interval = 100000;
    GBiGaussSphereOA const src;
    pop->push_back(src.clone());
    pop->setAdaptionConfig(src.testAdaptionConfig());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GBiGaussSphereOA>();
    REQUIRE(best);
    auto const v = best->parameterValues<double>();
    double sphere = 0.;
    for(double const x : v) {
        sphere += x * x;
        CHECK(x >= -5.0);
        CHECK(x < 5.0);
    }
    CHECK(sphere < 20.0); // far below the f=45 start
}

/******************************************************************************/

TEST_CASE("EA optimizes a flat INTEGER individual with a FLIP adaptor", "[flat][oa][flip]") {
    // Flips of +-1 march the integers from the 5 * 49 = 245 start toward 0 and stay in [-10, 10]. A
    // red means that the flip kernel or its fold into the range broke. Measured over 40 single runs:
    // median 2, largest 4; the bar is 15, judged by the best of three runs with early out.
    auto const run = [] {
        auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
        pop->settings().population_size = 18;
        pop->settings().n_parents = 6;
        pop->settings().max_iterations = 200;
        pop->settings().report_interval = 100000;
        GIntSphereOA const src;
        pop->push_back(src.clone());
        pop->setAdaptionConfig(src.testAdaptionConfig());
        pop->optimize();

        auto best = pop->getBestGlobalIndividual<GIntSphereOA>();
        REQUIRE(best);
        double sphere = 0.;
        for(std::int32_t const x : best->parameterValues<std::int32_t>()) {
            sphere += static_cast<double>(x) * static_cast<double>(x);
            CHECK(x >= -10);
            CHECK(x <= 10);
        }
        return sphere;
    };
    double sphere = run();
    for(int rerun = 1; rerun < 3 && sphere >= 15.0; ++rerun) {
        sphere = (std::min)(sphere, run());
    }
    CHECK(sphere < 15.0);
}

/******************************************************************************/

TEST_CASE("EA optimizes a flat BOOLEAN OneMax with a FLIP adaptor", "[flat][oa][flip]") {
    // The number of bits still false after one run
    auto const run = [] {
        auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
        pop->settings().population_size = 18;
        pop->settings().n_parents = 6;
        pop->settings().max_iterations = 400;
        pop->settings().report_interval = 100000;
        GOneMaxOA const src;
        pop->push_back(src.clone());
        pop->setAdaptionConfig(src.testAdaptionConfig());
        pop->optimize();

        auto best = pop->getBestGlobalIndividual<GOneMaxOA>();
        REQUIRE(best);
        auto const v = best->parameterValues<bool>();
        return static_cast<std::size_t>(std::ranges::count(v, false));
    };
    // OneMax converges from the all-false start toward all-true; the last few bits are a heavy
    // (coupon-collector) tail, so a small residue is allowed rather than a perfect sweep. Measured
    // over 3000 single runs: residue 0/1/2/3/4 in 73/887/1645/392/3 of them, so one run in
    // about a thousand misses the bar of 3. Best-of-3 with early-out (Invariant 18: a stochastic bar
    // gets best-of-N, never a looser threshold); an algorithm that cannot reach the bar fails all three.
    std::size_t false_count = run();
    for(int rerun = 1; rerun < 3 && false_count > 3; ++rerun) {
        false_count = (std::min)(false_count, run());
    }
    INFO("best-of-3 residue of false bits: " << false_count);
    CHECK(false_count <= 3);
}

/******************************************************************************/
// Library individual: GLineFitIndividual is a flat genome. Beyond the standard
// machinery test, it fits a line end-to-end under an EA.
/******************************************************************************/

TEST_CASE("EA fits a line with the library individual GLineFitIndividual", "[flat][oa][linefit]") {
    namespace Individuals = Gem::Geneva::Individuals;

    // Sample points on the line y = x -> the optimum is offset a = 0, slope b = 1, residual 0. A
    // red means that the EA no longer fits the line through the library individual. Measured over 40
    // single runs: the largest deviation of a or b was 0.034. Best of three runs with early out.
    const std::vector<std::tuple<double, double>>
        data_points{{0., 0.}, {1., 1.}, {2., 2.}, {3., 3.}, {4., 4.}};

    auto const run = [&] {
        auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
        pop->settings().population_size = 18;
        pop->settings().n_parents = 6;
        pop->settings().max_iterations = 400;
        pop->settings().report_interval = 100000;
        Individuals::GLineFitIndividual const src(data_points);
        pop->push_back(src.clone());
        pop->setAdaptionConfig(Gem::Tests::lineFitAdaption(src));
        pop->optimize();

        auto best = pop->getBestGlobalIndividual<Individuals::GLineFitIndividual>();
        REQUIRE(best);
        return best->getLine();
    };
    // offset near 0, slope near 1
    auto const near_line = [](auto const &line) {
        return std::abs(std::get<0>(line)) < 0.5 and std::abs(std::get<1>(line) - 1.) < 0.3;
    };
    auto line = run();
    for(int rerun = 1; rerun < 3 and not near_line(line); ++rerun) {
        line = run();
    }
    INFO("offset " << std::get<0>(line) << " slope " << std::get<1>(line));
    CHECK(near_line(line));
}

/******************************************************************************/
// Separable CMA / CSA evolution strategy ("sepcma"): a from-scratch high-dimensional optimizer.
// O(n) per generation, dimension-scaled CSA + diagonal covariance constants -- it out-converges the
// stock self-adaptive EA at high n on the same fixed evaluation budget.
/******************************************************************************/

namespace {

/** @brief A high-dimensional flat sphere: N constrained doubles in [-5, 5), started at 3.0. */
template <std::size_t N>
class GHighDimSphereT : public Genome::GGenomeT<GHighDimSphereT<N>> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name =
        Gem::Common::templateClassName<"HighDimSphereOA", N>();

    GHighDimSphereT() {
        Genome::GGenomeBuilder b;
        b.add<double>(N, Genome::Bounds{-5., 5.}).init(3.0);
        this->setGenome(b.build());
    }

    /** @brief Gauss adaption config for the stock EA (sepcma needs none -- it owns its own distribution). */
    [[nodiscard]] OA::GAdaptionConfig testAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        cfg.groupDouble(0).gauss(
            {.sigma = 0.5,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-3,
             .max_sigma = 2.,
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

/** @brief Sum of squares of a flat individual's double parameters (its sphere value). */
double sphereValue(const Genome::GGenome &best) {
    auto const v = best.parameterValues<double>();
    double s = 0.;
    for(double const x : v) {
        s += x * x;
    }
    return s;
}

/**
 * @brief A two-objective flat individual: minimise f1 = sum x_i^2 and f2 = sum (x_i - 2)^2 over N_DIM
 * constrained doubles in [-5, 5). The Pareto front is the segment x_i in [0, 2]; used for the NSGA-II
 * selection smoke test.
 */
class GBiObjective : public Genome::GGenomeT<GBiObjective> {
public:
    using genome_only = void; // genome-only flat leaf: GGenomeT's empty localMembers_()
    static constexpr std::string_view class_name = "BiObjective";

    GBiObjective() {
        Genome::GGenomeBuilder b;
        b.add<double>(N_DIM, Genome::Bounds{-5., 5.}).init(3.0);
        this->setGenome(b.build());
        this->setNumberOfResults(2); // two evaluation criteria
    }

    /** @brief A Gauss adaption config for the EA (sep-CMA needs none). */
    [[nodiscard]] OA::GAdaptionConfig testAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        cfg.groupDouble(0).gauss(
            {.sigma = 0.5,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-3,
             .max_sigma = 2.,
             .adaption_probability = 1.}
        );
        return cfg;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        double f1 = 0.;
        double f2 = 0.;
        for(double const x : v) {
            f1 += x * x;
            f2 += (x - 2.) * (x - 2.);
        }
        return {f1, f2}; // criterion 0, criterion 1
    }
};

} /* anonymous namespace */

/******************************************************************************/

TEST_CASE("Separable CMA-ES optimizes a flat individual", "[flat][oa][sepcma]") {
    // sep-CMA-ES needs no adaption config and converges on the sphere from f = 45 below 0.001 in
    // 200 iterations; a red means that its distribution update no longer converges.
    auto const pop = std::make_unique<OA::GSepCmaEvolutionStrategy>();
    pop->settings().max_iterations = 200;
    pop->settings().report_interval = 100000;
    pop->push_back(GSphereOA().clone());
    pop->optimize(); // sepcma owns its own distribution: NO adaption config needed

    auto best = pop->getBestGlobalIndividual<GSphereOA>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 1.0e-3); // sep-CMA drives the sphere far below the f=45 start
}

/******************************************************************************/

TEST_CASE(
    "Pure CSA-ES (no diagonal covariance) optimizes a flat individual",
    "[flat][oa][sepcma]"
) {
    // The step-size control alone (no diagonal covariance) converges the isotropic sphere below
    // 0.01; a red means that the cumulative step-size adaption no longer converges.
    auto const pop = std::make_unique<OA::GSepCmaEvolutionStrategy>();
    pop->settings().use_diagonal_cma = false; // step-size control only
    pop->settings().max_iterations = 300;
    pop->settings().report_interval = 100000;
    pop->push_back(GSphereOA().clone());
    pop->optimize();

    auto best = pop->getBestGlobalIndividual<GSphereOA>();
    REQUIRE(best);
    CHECK(bestSphere(*best) < 1.0e-2); // CSA alone still converges the isotropic sphere
}

/******************************************************************************/

TEST_CASE("Separable CMA-ES out-converges the stock EA at high dimension", "[flat][oa][sepcma]") {
    // The headline claim: on a high-dimensional sphere with a fixed evaluation budget, the
    // dimension-scaled sep-CMA-ES reaches a far better fitness than the stock self-adaptive EA, whose
    // per-individual sigma adaption lacks the 1/n / 1/sqrt(n) scaling. The start fitness is
    // N * 9 = 1800; typical results are about 1100 for the EA and 75 for sep-CMA-ES. The comparison
    // holds for the algorithms, not for one pair of runs: the best of three sep-CMA-ES runs (early
    // out) against the median of three EA runs. A search-quality check, but cheap (about 0.2 s per
    // pair of runs in a Debug build), so it stays in the per-commit tests.
    constexpr std::size_t N = 200;
    using Ind = GHighDimSphereT<N>;

    // Stock EA: (6 + 24) population, 120 generations -> 30 + 119*24 = 2886 evaluations
    // (generation 0 evaluates the full population; later generations only the 24 children).
    auto const run_ea = [] {
        auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
        pop->settings().population_size = 30;
        pop->settings().n_parents = 6;
        pop->settings().max_iterations = 120;
        pop->settings().max_stall_iterations = 0;
        pop->settings().report_interval = 100000;
        Ind const src;
        pop->push_back(src.clone());
        pop->setAdaptionConfig(src.testAdaptionConfig());
        pop->optimize();
        auto best = pop->getBestGlobalIndividual<Ind>();
        REQUIRE(best);
        return sphereValue(*best);
    };
    // sepcma: auto lambda (4 + floor(3 ln 200) = 19) over the same kind of budget (~150 gens), no config.
    auto const run_sepcma = [] {
        auto const pop = std::make_unique<OA::GSepCmaEvolutionStrategy>();
        pop->settings().max_iterations = 150;
        pop->settings().max_stall_iterations = 0;
        pop->settings().report_interval = 100000;
        pop->push_back(Ind().clone());
        pop->optimize();
        auto best = pop->getBestGlobalIndividual<Ind>();
        REQUIRE(best);
        return sphereValue(*best);
    };

    std::array<double, 3> ea_runs{run_ea(), run_ea(), run_ea()};
    std::ranges::sort(ea_runs);
    double const ea_best = ea_runs[1];
    auto const decisive = [&](double f) { return f < ea_best / 3.0 && f < 0.1 * 1800.0; };
    double eab_best = run_sepcma();
    for(int rerun = 1; rerun < 3 && not decisive(eab_best); ++rerun) {
        eab_best = (std::min)(eab_best, run_sepcma());
    }

    INFO("n=" << N << " median stock-ea best=" << ea_best << "  best-of-3 sepcma=" << eab_best);
    CHECK(eab_best < ea_best / 3.0); // a decisive margin, not a coin-flip win
    CHECK(eab_best < 0.1 * 1800.0);  // also an absolute bar: well below 10% of the f=1800 start
}

/******************************************************************************/

TEST_CASE("Separable CMA-ES tolerates (and warns about) non-FP parameters", "[flat][oa][sepcma]") {
    // sep-CMA-ES optimizes only the floating-point parameters. On a mixed individual (doubles + int32) it
    // must not crash: it warns at setup, optimizes the doubles, and leaves the integers at their start
    // value (7). This exercises the non-FP guard path end-to-end.
    auto const pop = std::make_unique<OA::GSepCmaEvolutionStrategy>();
    pop->settings().max_iterations = 150;
    pop->settings().report_interval = 100000;
    pop->push_back(GMixedOA().clone());
    CHECK_NOTHROW(pop->optimize()); // warns about the 2 int parameters, does not throw

    auto best = pop->getBestGlobalIndividual<GMixedOA>();
    REQUIRE(best);
    auto const v = best->parameterValues<double>();
    double fp_sphere = 0.;
    for(double const x : v) {
        fp_sphere += x * x;
    }
    CHECK(fp_sphere < 1.0); // the FP parameters were driven down from the f=27 (doubles) start
    auto const iv = best->parameterValues<std::int32_t>();
    REQUIRE(iv.size() == 2);
    CHECK(iv[0] == 7); // the integer parameters were left untouched at their start value
    CHECK(iv[1] == 7);
}

/******************************************************************************/

TEST_CASE(
    "ea NSGA-II Pareto selection spreads the survivors across the front",
    "[flat][oa][ea][pareto]"
) {
    // The two-objective front of (f1 = sum x^2, f2 = sum (x-2)^2) over N_DIM=5 dims runs from (0,20) to
    // (20,0). With NSGA-II selection (non-dominated front + crowding distance) the mu survivors should
    // spread ALONG that front rather than cluster (a first front + random shuffle would not). We
    // measure the spread (the f1 range the survivors cover) and the 2-D
    // hypervolume of the surviving front (which rewards BOTH convergence and coverage).
    // A search-quality check, but cheap (about 0.6 s in a Debug build), so it stays in the
    // per-commit tests.
    constexpr std::size_t MU = 20;

    // One full optimization run; returns (spread, hypervolume) of the mu surviving parents.
    auto const run = [] {
        auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
        pop->settings().population_size = 3 * MU;
        pop->settings().n_parents = MU;
        pop->settings().max_iterations = 200;
        pop->settings().max_stall_iterations = 0;
        pop->settings().report_interval = 100000;
        pop->settings().sorting_mode =
            Gem::Geneva::OptimizationAlgorithms::SortingMode::MU_PLUS_NU_PARETO;
        GBiObjective const src;
        pop->push_back(src.clone());
        // Seed the two UNDOMINATABLE corner points of the front, (0,20) at x==0 and (20,0) at x==2:
        // no attainable point can dominate either (f1=0 resp. f2=0 is only reached at that exact x), so
        // a correct elitist NSGA-II (rank-1 membership + infinite crowding distance on the boundary)
        // MUST retain both among the mu survivors -- which makes the spread assertion deterministic
        // instead of hinging on whether a run's mutations happen to discover a corner (adjustPopulation_
        // keeps pre-added individuals as-is; only fill-up clones are randomly initialized).
        GBiObjective corner_f1; // x == 0 everywhere -> (f1, f2) = (0, 20)
        corner_f1.setParameterValues<double>(std::vector<double>(N_DIM, 0.0));
        pop->push_back(corner_f1.clone());
        GBiObjective corner_f2; // x == 2 everywhere -> (f1, f2) = (20, 0)
        corner_f2.setParameterValues<double>(std::vector<double>(N_DIM, 2.0));
        pop->push_back(corner_f2.clone());
        pop->setAdaptionConfig(src.testAdaptionConfig());
        pop->optimize();

        // Read the non-dominated members of the final population. It holds the mu survivors of the
        // last selection and the children of the last iteration, in the hand-over order of the end
        // of the run, whose first mu are a trim by hypervolume contribution, not the survivors: a
        // corner can stand behind them. A seeded corner is never made again as a child, so it is in
        // the final population only if every selection kept it.
        std::vector<const Gem::Geneva::Genome::GGenome *> members;
        members.reserve(pop->size());
        for(const auto &i : *pop) {
            members.push_back(&(*i));
        }
        std::vector<std::pair<double, double>> pts; // (f1, f2)
        for(const auto *ind : members) {
            if(std::ranges::none_of(members, [ind](const auto *other) {
                   return OA::paretoDominates(*other, *ind);
               })) {
                pts.emplace_back(ind->transformedFitness(0), ind->transformedFitness(1));
            }
        }
        REQUIRE(pts.size() >= 2);

        // Spread: the f1-range covered by the non-dominated members (the front's f1-extent is 20).
        double min_f1 = pts.front().first;
        double max_f1 = pts.front().first;
        for(const auto &p : pts) {
            min_f1 = (std::min)(min_f1, p.first);
            max_f1 = (std::max)(max_f1, p.first);
        }
        std::vector<std::vector<double>> points;
        points.reserve(pts.size());
        for(const auto &[f1, f2] : pts) {
            points.push_back({f1, f2});
        }
        return std::make_pair(max_f1 - min_f1, OA::hypervolume(points, {20.0, 20.0}));
    };

    // The SPREAD assertion pins NSGA-II's boundary retention and is DETERMINISTIC by construction:
    // both undominatable corners are seeded into the starting population, so a correct elitist
    // Pareto selection retains them through every generation and the non-dominated members' f1-range
    // is the full front extent of 20 (up to normalization round-off); a clustering or non-elitist
    // selection loses them and falls far below the bar. (Without the seeded corners, finding them
    // would be left to mutation, and about one run in forty would end with a converged front whose
    // boundary had not been visited.) The hypervolume remains a genuinely
    // stochastic convergence-AND-spread check: with the default per-parameter step controller
    // (SELF_ADAPT_SCALED -- the appropriate choice for a multi-objective problem, whose
    // single-objective global-sigma controllers do not apply) the surviving front converges to
    // ~250-320 of the 400 reference box, and 200.0 is a generous floor. A rare unlucky seed is
    // retried best-of-3 with early-out (per the Inv-18 house rule: stochastic bars get best-of-N,
    // never a looser threshold) -- a SINGLE run must still clear BOTH bars.
    auto [spread, hv] = run();
    for(int rerun = 1; rerun < 3 && (spread <= 19.9 || hv <= 200.0); ++rerun) {
        std::tie(spread, hv) = run();
    }
    INFO(
        "ea NSGA-II survivors (best attempt): spread(f1 range)="
        << spread << "  hypervolume=" << hv << "  (front f1-extent=20, ref=(20,20))"
    );
    CHECK(spread > 19.9); // the seeded corners survive: full coverage of the 20-wide front
    CHECK(hv > 200.0); // converged AND spread (a clustered/unconverged front falls well below this)
}

/******************************************************************************/

TEST_CASE("OA settings().n_adaption_threads is 0 by default and a copy keeps it", "[flat][oa]") {
    // 0 means automatic, as the option says: init() builds the pool with as many threads as the
    // process has hardware threads assigned (GThreadPool's rule for 0, tested with the pool). It is
    // the default of the algorithms, and a copy keeps it.
    auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    CHECK(ea->settings().n_adaption_threads == 0);
    CHECK(OA::GSwarmAlgorithm{}.settings().n_adaption_threads == 0);
    auto const copy = std::make_unique<OA::GEvolutionaryAlgorithm>(*ea);
    CHECK(copy->settings().n_adaption_threads == 0);
}

TEST_CASE(
    "OA base copy preserves every configuration knob (copy ctor vs localMembers_)",
    "[flat][oa]"
) {
    using Gem::Common::Expectation;

    // The copy constructor of GOptimizationAlgorithmBase copies THROUGH localMembers_(), so clones
    // keep n_adaption_threads and max_iterations (a GOptimizer-configured algorithm
    // cloned into a run keeps those knobs), and any future member joins the copy automatically. Pin
    // non-default values across a copy.
    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->settings().n_adaption_threads = 7;
    pop->settings().max_iterations = 999;

    auto const copy = std::make_unique<OA::GEvolutionaryAlgorithm>(*pop);

    // The settings travel with the copy ...
    CHECK(copy->settings().n_adaption_threads == 7);
    CHECK(copy->settings().max_iterations == 999);

    // ... and the copy compares EQUAL on the full localMembers_-driven state.
    CHECK_NOTHROW(pop->compare(*copy, Expectation::EQUALITY, 0.));
}

/******************************************************************************/

TEST_CASE("individual copy runs through localMembers_ (copy ctor vs single source)", "[flat][oa]") {
    using Gem::Common::Expectation;

    // Companion to the OA-base test above, one level down: GGenome's copy constructor copies
    // THROUGH localMembers_() like load_(), so a member added to the single source is cloned as
    // well; pin a perturbed, non-default state across a copy.
    GSphereOA src;
    src.vetoPostProcessing(true); // pre-/post-veto flags are localMembers_ state
    src.process();                // sets results / validity-related lifecycle state

    auto copy = src.clone();

    // The copy compares EQUAL on the full localMembers_-driven state (a member missing from the
    // copy path would surface as an inequality here).
    CHECK_NOTHROW(src.compare(*copy, Expectation::EQUALITY, 0.));
    CHECK(copy->mayBePostProcessed() == src.mayBePostProcessed());
    CHECK(copy->is_processed());
}

/******************************************************************************/

TEST_CASE(
    "meta-EA orchestration-thread count is real config: copied and serialized AND compared",
    "[flat][oa]"
) {
    using Gem::Common::Expectation;
    using Gem::Common::SerializationMode;

    // n_orchestration_threads_ is full config state routed through localMembers_() on all four
    // paths (only the orchestration pool itself is transient): a configured meta-EA keeps the knob
    // across a serialization round-trip, and two metas differing only in it do not compare EQUAL.
    auto const meta = std::make_unique<OA::GMetaEvolutionaryAlgorithm>();
    meta->setNOrchestrationThreads(5);

    // Copy path
    auto const copy = std::make_unique<OA::GMetaEvolutionaryAlgorithm>(*meta);
    CHECK(copy->nOrchestrationThreads() == 5);
    CHECK_NOTHROW(meta->compare(*copy, Expectation::EQUALITY, 0.));

    // Serialization round-trip
    auto const restored = std::make_unique<OA::GMetaEvolutionaryAlgorithm>();
    restored->fromString(meta->toString(SerializationMode::JSON), SerializationMode::JSON);
    CHECK(restored->nOrchestrationThreads() == 5);

    // compare_ detects a difference in the knob
    auto const other = std::make_unique<OA::GMetaEvolutionaryAlgorithm>();
    other->setNOrchestrationThreads(9);
    CHECK_THROWS(meta->compare(*other, Expectation::EQUALITY, 0.));
}

/******************************************************************************/
// The algorithm factories: get() without a template argument, and an empty product

namespace {

using EAFactory = OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm>;
using AlgorithmPtr = std::unique_ptr<OA::GOptimizationAlgorithmBase>;

// get() without a template argument compiles through the concrete factory and gives what it gives
// through the GFactoryT base. Guards against a member template get<target_type>() without a default
// hiding the base's get().
static_assert(requires(EAFactory &f) {
    { f.get() } -> std::same_as<AlgorithmPtr>;
});
static_assert(requires(Gem::Common::GFactoryT<OA::GOptimizationAlgorithmBase> &f) {
    { f.get() } -> std::same_as<AlgorithmPtr>;
});

/**
 * An algorithm factory whose getObject_() produces nothing, as a faulty user factory might.
 */
class GEmptyProductFactory : public OA::GOAFactoryT<OA::GOptimizationAlgorithmBase> {
public:
    explicit GEmptyProductFactory(std::filesystem::path const &config_file)
      : OA::GOAFactoryT<OA::GOptimizationAlgorithmBase>(config_file) { /* nothing */
    }

    [[nodiscard]] std::unique_ptr<Gem::Common::GFactoryT<OA::GOptimizationAlgorithmBase>>
    clone() const override {
        return std::make_unique<GEmptyProductFactory>(*this);
    }
    [[nodiscard]] std::string mnemonic() const override {
        return "empty";
    }
    [[nodiscard]] std::string algorithmName() const override {
        return "Produces nothing";
    }

protected:
    // One option, so that the factory can write and read its configuration file
    void describeLocalOptions_(Gem::Common::GParserBuilder &gpb) override {
        gpb.registerFileParameter<int>("unused", unused_, 0);
    }

private:
    AlgorithmPtr getObject_(Gem::Common::GParserBuilder & /*gpb*/) override {
        return {};
    }

    int unused_ = 0; ///< The target of the one option
};

} // namespace

TEST_CASE("an algorithm factory's get() returns the algorithm on every path", "[oa][factory]") {
    // get() of the concrete factory and of its GFactoryT base give an algorithm of the factory's
    // type; a red means that one path returns nothing or another type.
    const auto dir = Gem::Common::Testing::processScratchPath("geneva-oa-factory-get-test");
    std::filesystem::create_directories(dir);
    std::filesystem::remove(dir / "GEvolutionaryAlgorithm.json");
    EAFactory factory(dir / "GEvolutionaryAlgorithm.json");

    AlgorithmPtr const direct = factory.get();
    REQUIRE(direct);
    CHECK(dynamic_cast<OA::GEvolutionaryAlgorithm *>(direct.get()) != nullptr);

    Gem::Common::GFactoryT<OA::GOptimizationAlgorithmBase> &as_base = factory;
    AlgorithmPtr const through_base = as_base.get();
    REQUIRE(through_base);
    CHECK(dynamic_cast<OA::GEvolutionaryAlgorithm *>(through_base.get()) != nullptr);

    CHECK(factory.get<OA::GEvolutionaryAlgorithm>());
    CHECK(dynamic_cast<OA::GEvolutionaryAlgorithm *>(factory.provide().get()) != nullptr);
}

namespace {
// The monitors that were called at the start of a run, by their address
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the runs call clones of the monitor
std::vector<const OA::GMonitorBase *> called_monitors;

/** A pluggable monitor that notes which object is called at the start of a run */
class GCalledMonitor final
  : public Gem::Common::GReflectiveInterfaceT<GCalledMonitor, OA::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GCalledMonitor";

private:
    void observe_(
        Gem::Geneva::InfoMode when,
        OA::GOptimizationAlgorithmBase const & /*algorithm*/
    ) override {
        if(when == Gem::Geneva::InfoMode::INIT) {
            called_monitors.push_back(this);
        }
    }
};
} // namespace

GEM_REGISTER_ARCHIVABLE(GCalledMonitor) // NOLINT

TEST_CASE(
    "every algorithm of a factory gets a monitor of its own from the one registered",
    "[oa][factory]"
) {
    // Whichever call produces the algorithm. Guards against two algorithms that write one monitor,
    // and against a monitor that is called for some ways to an algorithm and not for others.
    const auto dir = Gem::Common::Testing::processScratchPath("geneva-oa-factory-monitor-test");
    std::filesystem::create_directories(dir);
    std::filesystem::remove(dir / "GEvolutionaryAlgorithm.json");
    std::filesystem::remove(dir / "other.json");
    EAFactory factory(dir / "GEvolutionaryAlgorithm.json");
    GCalledMonitor const registered;
    factory.registerMonitor(registered);

    std::vector<std::shared_ptr<OA::GOptimizationAlgorithmBase>> const algorithms{
        factory.provide(),
        factory.provide(),
        factory.provideWith({}),
        factory.provideWith({{"settings", dir / "other.json"}}),
        factory.provideFrom(dir / "other.json"),
        factory.get()
    };
    called_monitors.clear();
    for(auto const &algorithm : algorithms) {
        auto &ea = dynamic_cast<OA::GEvolutionaryAlgorithm &>(*algorithm);
        ea.settings().max_iterations = 1;
        ea.settings().report_interval = 1;
        ea.push_back(GElongatedBowl2D().clone());
        ea.optimize();
    }
    REQUIRE(called_monitors.size() == algorithms.size()); // one call per run
    std::ranges::sort(called_monitors);
    CHECK(std::ranges::adjacent_find(called_monitors) == called_monitors.end()); // each its own
    CHECK_FALSE(std::ranges::contains(called_monitors, &registered)); // the user's is a pattern

    factory.resetMonitors();
    called_monitors.clear();
    auto const without = factory.get<OA::GEvolutionaryAlgorithm>();
    without->settings().max_iterations = 1;
    without->push_back(GElongatedBowl2D().clone());
    without->optimize();
    CHECK(called_monitors.empty());
}

TEST_CASE("an algorithm factory refuses an empty product on every path", "[oa][factory]") {
    // get<target_type>() and provide() -- the path of the algorithm store -- both refuse an empty
    // product.
    const auto dir = Gem::Common::Testing::processScratchPath("geneva-oa-factory-empty-test");
    std::filesystem::create_directories(dir);
    std::filesystem::remove(dir / "EmptyProduct.json");
    GEmptyProductFactory factory(dir / "EmptyProduct.json");

    CHECK_THROWS_AS(factory.provide(), Gem::Common::GException);
    CHECK_THROWS_AS(factory.get(), Gem::Common::GException);
    CHECK_THROWS_AS(factory.get<OA::GEvolutionaryAlgorithm>(), Gem::Common::GException);
}

TEST_CASE(
    "The four comparisons of two values under a MaxMode: strict and equal and NaN",
    "[helpers]"
) {
    using Gem::Geneva::MaxMode;
    double const nan = std::numeric_limits<double>::quiet_NaN();
    double const inf = std::numeric_limits<double>::infinity();

    CHECK(Gem::Geneva::isStrictlyBetter(1., 2., MaxMode::MINIMIZE));
    CHECK(Gem::Geneva::isStrictlyWorse(1., 2., MaxMode::MAXIMIZE));
    CHECK(Gem::Geneva::isBetterOrEqual(2., 1., MaxMode::MAXIMIZE));
    CHECK_FALSE(Gem::Geneva::isBetterOrEqual(2., 1., MaxMode::MINIMIZE));
    CHECK(Gem::Geneva::isWorseOrEqual(2., 1., MaxMode::MINIMIZE));
    CHECK_FALSE(Gem::Geneva::isWorseOrEqual(2., 1., MaxMode::MAXIMIZE));

    std::vector<double> const values{nan, -inf, -1., 0., 0., 1., inf, nan};
    for(auto const m : {MaxMode::MINIMIZE, MaxMode::MAXIMIZE}) {
        // a tie is neither strictly better nor strictly worse, but both "or equal"
        CHECK_FALSE(Gem::Geneva::isStrictlyBetter(1., 1., m));
        CHECK_FALSE(Gem::Geneva::isStrictlyWorse(1., 1., m));
        CHECK(Gem::Geneva::isBetterOrEqual(1., 1., m));
        CHECK(Gem::Geneva::isWorseOrEqual(1., 1., m));
        // NaN is worse than every number and equal to NaN
        CHECK(Gem::Geneva::isStrictlyBetter(-inf, nan, m));
        CHECK(Gem::Geneva::isStrictlyWorse(nan, inf, m));
        CHECK_FALSE(Gem::Geneva::isStrictlyBetter(nan, nan, m));
        CHECK(Gem::Geneva::isBetterOrEqual(nan, nan, m));
        CHECK(Gem::Geneva::isWorseOrEqual(nan, nan, m));

        for(double const x : values) {
            for(double const y : values) {
                INFO("x = " << x << ", y = " << y);
                bool const better = Gem::Geneva::isStrictlyBetter(x, y, m);
                bool const worse = Gem::Geneva::isStrictlyBetter(y, x, m);
                CHECK(Gem::Geneva::isBetterOrEqual(x, y, m) == not worse);
                CHECK(Gem::Geneva::isWorseOrEqual(x, y, m) == not better);
                CHECK(Gem::Geneva::isStrictlyWorse(x, y, m) == worse);
            }
        }
    }
}

namespace {
/** @brief A processed GSphereOA under the given direction whose main raw fitness is f */
std::unique_ptr<GSphereOA> sphereWithFitness(double f, Gem::Geneva::MaxMode m) {
    auto ind = std::make_unique<GSphereOA>();
    ind->settings().max_mode = m;
    ind->process();
    ind->setResult(0, f);
    return ind;
}

/**
 * @brief Checks that GBestFirst is a strict weak order on every triple of a population: irreflexive,
 * asymmetric, transitive, and incomparability (a tie) transitive as well
 */
void checkStrictWeakOrder(std::vector<std::unique_ptr<GSphereOA>> const &population) {
    Gem::Geneva::GBestFirst const before;
    for(auto const &a : population) {
        CHECK_FALSE(before(a, a));
        for(auto const &b : population) {
            CHECK_FALSE((before(a, b) && before(b, a)));
            for(auto const &c : population) {
                if(before(a, b) && before(b, c)) {
                    CHECK(before(a, c));
                }
                if(not before(a, b) && not before(b, a) && not before(b, c) && not before(c, b)) {
                    CHECK((not before(a, c) && not before(c, a)));
                }
            }
        }
    }
}
} // namespace

TEST_CASE(
    "The four comparisons of two individuals follow their main fitness and MaxMode",
    "[helpers]"
) {
    using Gem::Geneva::MaxMode;
    double const nan = std::numeric_limits<double>::quiet_NaN();

    for(auto const m : {MaxMode::MINIMIZE, MaxMode::MAXIMIZE}) {
        auto const one = sphereWithFitness(1., m);
        auto const two = sphereWithFitness(2., m);
        auto const other_one = sphereWithFitness(1., m);
        auto const nan_a = sphereWithFitness(nan, m);
        auto const nan_b = sphereWithFitness(nan, m);
        bool const max = MaxMode::MAXIMIZE == m;

        CHECK(Gem::Geneva::isStrictlyBetter(*one, *two) == not max);
        CHECK(Gem::Geneva::isStrictlyWorse(*one, *two) == max);
        CHECK(Gem::Geneva::isBetterOrEqual(*two, *one) == max);
        CHECK(Gem::Geneva::isWorseOrEqual(*two, *one) == not max);

        CHECK_FALSE(Gem::Geneva::isStrictlyBetter(*one, *other_one)); // a tie
        CHECK_FALSE(Gem::Geneva::isStrictlyWorse(*one, *other_one));
        CHECK(Gem::Geneva::isBetterOrEqual(*one, *other_one));
        CHECK(Gem::Geneva::isWorseOrEqual(*one, *other_one));

        CHECK(Gem::Geneva::isStrictlyBetter(*two, *nan_a)); // NaN is worse than every number
        CHECK(Gem::Geneva::isStrictlyWorse(*nan_a, *one));
        CHECK_FALSE(Gem::Geneva::isBetterOrEqual(*nan_a, *one));
        CHECK_FALSE(Gem::Geneva::isStrictlyBetter(*nan_a, *nan_b)); // and equal to NaN
        CHECK(Gem::Geneva::isBetterOrEqual(*nan_a, *nan_b));
        CHECK(Gem::Geneva::isWorseOrEqual(*nan_a, *nan_b));
    }

    // Two individuals of different directions have no common order.
    auto const minimizing = sphereWithFitness(1., MaxMode::MINIMIZE);
    auto const maximizing = sphereWithFitness(1., MaxMode::MAXIMIZE);
    CHECK_THROWS_AS(
        Gem::Geneva::isStrictlyBetter(*minimizing, *maximizing),
        Gem::Common::GException
    );
}

TEST_CASE(
    "GBestFirst sorts individuals best first with NaN last as a strict weak order",
    "[helpers]"
) {
    using Gem::Geneva::GBestFirst;
    using Gem::Geneva::MaxMode;
    double const nan = std::numeric_limits<double>::quiet_NaN();
    double const inf = std::numeric_limits<double>::infinity();
    std::vector<double> const fitness{3., nan, 1., -inf, 2., nan, 1., inf, 3., 1.};

    for(auto const m : {MaxMode::MINIMIZE, MaxMode::MAXIMIZE}) {
        std::vector<std::unique_ptr<GSphereOA>> population;
        std::vector<GSphereOA const *> offered; // the order in which the individuals were offered
        for(double const f : fitness) {
            population.push_back(sphereWithFitness(f, m));
            offered.push_back(population.back().get());
        }

        checkStrictWeakOrder(population);

        // A stable sort puts the best first, NaN last, and keeps tied individuals in their order.
        std::ranges::stable_sort(population, GBestFirst{});
        std::vector<double> const best_first =
            MaxMode::MINIMIZE == m ? std::vector<double>{-inf, 1., 1., 1., 2., 3., 3., inf}
                                   : std::vector<double>{inf, 3., 3., 2., 1., 1., 1., -inf};
        for(std::size_t i = 0; i < best_first.size(); ++i) {
            CHECK(population[i]->rawFitness(0) == best_first[i]);
        }
        CHECK(std::isnan(population[8]->rawFitness(0)));
        CHECK(std::isnan(population[9]->rawFitness(0)));
        auto const offered_at = [&](std::size_t i) {
            return std::ranges::find(offered, population[i].get()) - offered.begin();
        };
        auto const first_one = MaxMode::MINIMIZE == m ? std::size_t{1} : std::size_t{4};
        CHECK(offered_at(first_one) == 2); // the three individuals of fitness 1 in offer order
        CHECK(offered_at(first_one + 1) == 6);
        CHECK(offered_at(first_one + 2) == 9);
        CHECK(offered_at(8) == 1); // the two NaN in offer order
        CHECK(offered_at(9) == 5);

        // An unstable sort and min_element agree on the order; handles of every kind are accepted.
        std::vector<std::shared_ptr<GSphereOA>> shared;
        std::vector<GSphereOA const *> raw;
        for(double const f : fitness) {
            shared.push_back(sphereWithFitness(f, m));
            raw.push_back(shared.back().get());
        }
        std::ranges::sort(shared, GBestFirst{});
        CHECK(shared.front()->rawFitness(0) == best_first.front());
        CHECK(std::isnan(shared.back()->rawFitness(0)));
        CHECK((*std::ranges::min_element(raw, GBestFirst{}))->rawFitness(0) == best_first.front());
        CHECK(GBestFirst{}(*raw.front(), *shared.back())); // two individuals by reference
    }
}

/******************************************************************************/

namespace {
/** @brief A short EA: it shows that the machinery runs, not that it converges */
std::shared_ptr<OA::GEvolutionaryAlgorithm> shortEA() {
    auto ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 4;
    ea->settings().n_parents = 1;
    ea->settings().max_iterations = 1;
    ea->settings().report_interval = 0;
    return ea;
}

/** @brief A short GSA: it shows that the machinery runs, not that it converges */
std::shared_ptr<OA::GGeneralizedSimulatedAnnealing> shortGSA() {
    auto gsa = std::make_shared<OA::GGeneralizedSimulatedAnnealing>();
    gsa->settings().n_chains = 2;
    gsa->settings().max_iterations = 1;
    gsa->settings().report_interval = 0;
    return gsa;
}

} /* anonymous namespace */

/******************************************************************************/
// Individuals given with push_back() are seeds; the content creator fills the rest of the start
// population
namespace {
/** The double parameters of every individual of the first algorithm's start population */
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the run calls a clone of the monitor
std::vector<std::vector<double>> seed_test_start_population;

/** A pluggable monitor that records the start population at the first INIT */
class GStartPopulationMonitor final
  : public Gem::Common::GReflectiveInterfaceT<GStartPopulationMonitor, OA::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GStartPopulationMonitor";

private:
    void
    observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        if(when == Gem::Geneva::InfoMode::INIT and seed_test_start_population.empty()) {
            for(auto const &ind : algorithm) {
                seed_test_start_population.push_back(ind->parameterValues<double>());
            }
        }
    }
};

/** A content creator of GSphereOA individuals that counts the individuals it made */
class GCountingSphereFactory final : public Genome::GGenomeFactory {
public:
    explicit GCountingSphereFactory(std::filesystem::path const &config_file)
      : Genome::GGenomeFactory(config_file) { /* nothing */
    }
    [[nodiscard]] std::unique_ptr<Gem::Common::GFactoryT<Genome::GGenome>> clone() const override {
        return std::make_unique<GCountingSphereFactory>(*this);
    }
    /** @return The number of individuals made so far */
    [[nodiscard]] std::size_t made() const {
        return made_;
    }

protected:
    /** @brief A settings file needs one parameter at least */
    void describeLocalOptions_(Gem::Common::GParserBuilder &gpb) override {
        gpb.registerFileParameter<double>(
            "unused",
            unused_,
            0.,
            Gem::Common::VAR_IS_ESSENTIAL,
            "Not used"
        );
    }
    std::unique_ptr<Genome::GGenome> getObject_(Gem::Common::GParserBuilder &) override {
        ++made_;
        return std::make_unique<GSphereOA>(); // every parameter at 3
    }
    void configureProduct_(std::unique_ptr<Genome::GGenome> &) override { /* nothing */
    }

private:
    std::size_t made_ = 0;
    double unused_ = 0.;
};
} /* anonymous namespace */

GEM_REGISTER_ARCHIVABLE(GStartPopulationMonitor) // NOLINT

TEST_CASE(
    "individuals given with push_back() are seeds and the content creator fills the rest",
    "[oa][goptimizer]"
) {
    // With a pushed individual GOptimizer asks the content creator for the rest of the population,
    // not filling it with random copies of the pushed one
    namespace Fs = std::filesystem;
    const Fs::path config_file =
        Gem::Common::Testing::processScratchPath("geneva-seed-sphere-factory.json");
    seed_test_start_population.clear();

    GSphereOA seed;
    seed.setParameterValues<double>(std::vector<double>(N_DIM, 1.), ActivityMode::ALL);
    auto const creator = std::make_shared<GCountingSphereFactory>(config_file);
    Gem::Geneva::GOptimizer go;
    go.push_back(seed.clone());
    go.registerContentCreator(creator);
    go.registerMonitor(std::make_shared<GStartPopulationMonitor>());
    auto const ea = shortEA();
    ea->settings().report_interval = 1;
    go.addAlgorithm(ea);
    REQUIRE_NOTHROW(go.optimize());

    // The seed first and unchanged, the rest of the population from the creator
    REQUIRE(seed_test_start_population.size() == 4);
    CHECK(seed_test_start_population[0] == std::vector<double>(N_DIM, 1.));
    for(std::size_t i = 1; i < seed_test_start_population.size(); ++i) {
        CAPTURE(i);
        CHECK(seed_test_start_population[i] == std::vector<double>(N_DIM, 3.));
    }
    CHECK(creator->made() == 3);
    Fs::remove(config_file);
}

TEST_CASE("GOptimizer refuses an algorithm object that carries individuals", "[oa][goptimizer]") {
    // The problem reaches GOptimizer, not an algorithm: individuals inside an algorithm object were
    // taken over silently, a third way to give the problem
    using Catch::Matchers::ContainsSubstring;
    Gem::Geneva::GOptimizer go;
    auto const ea = shortEA();
    ea->push_back(GSphereOA().clone());
    CHECK_THROWS_WITH(go.addAlgorithm(ea), ContainsSubstring("push_back"));
    CHECK_THROWS_WITH(go.registerDefaultAlgorithm(ea), ContainsSubstring("push_back"));
    CHECK(go.nAlgorithms() == 0);
}

TEST_CASE("addAlgorithm() by mnemonic takes its settings file by name", "[oa][goptimizer]") {
    // The settings file handed to addAlgorithm() under the name "settings" is the one the
    // algorithm reads; a red means that the file is ignored or another one is read.
    namespace Fs = std::filesystem;
    const Fs::path dir = Gem::Common::Testing::processScratchPath("geneva-settings-file-by-name");
    Fs::remove_all(dir);
    Fs::create_directories(dir);
    const Fs::path settings = dir / "my-ea.json";

    // Absent: written with the defaults
    {
        Gem::Geneva::GOptimizer go;
        go.addAlgorithm("ea", OA::GAlgorithmFiles{{"settings", settings}});
        REQUIRE(Fs::exists(settings));
        CHECK(go.getRegisteredAlgorithms().at(0)->settings().max_iterations == 1000);
    }

    // Present: read
    {
        std::string text = Gem::Common::loadTextDataFromFile(settings);
        auto const key = text.find("\"max_iterations\"");
        REQUIRE(key != std::string::npos);
        auto const value = text.find("\"value\": 1000", key);
        REQUIRE(value != std::string::npos);
        text.replace(value, std::string("\"value\": 1000").size(), "\"value\": 7");
        std::ofstream(settings) << text;
    }
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm("ea", OA::GAlgorithmFiles{{"settings", settings}});
    go.addAlgorithm("gsa", OA::GAlgorithmFiles{});
    auto const algs = go.getRegisteredAlgorithms();
    REQUIRE(algs.size() == 2);
    CHECK(algs[0]->settings().max_iterations == 7);
    CHECK(algs[1]->algorithmMnemonic() == "gsa");

    // The mnemonic's own factory still reads its own file
    std::shared_ptr<Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase>> p;
    REQUIRE(Gem::Geneva::oaFactoryStore()->get("ea", p));
    auto const factory =
        std::dynamic_pointer_cast<OA::GOAFactoryT<OA::GOptimizationAlgorithmBase>>(p);
    REQUIRE(factory);
    CHECK(factory->configFile() != settings);

    CHECK_THROWS_AS(
        go.addAlgorithm("no-such-algorithm", OA::GAlgorithmFiles{{"settings", settings}}),
        Gem::Common::GException
    );
    Fs::remove_all(dir);
}

/******************************************************************************/
// -a names the chain of the run: each entry a mnemonic with optional files in parentheses, each as
// name=path; given, it replaces every algorithm set in code. The description is parsed here as
// the launcher parses it (its options in a parser of their own), without a launcher.
namespace {

/** @brief Geneva's description after a parse of a command line, as the launcher does it */
struct GParsedDescription {
    Gem::Geneva::GOptimizationDescription geneva;
    Gem::Common::GParserBuilder gpb;

    /**
     * @brief Parses @p args (the words after the program's name) and, if one is named, the
     * configuration file @p config_file @param args The command line @param config_file The
     * configuration file
     */
    explicit GParsedDescription(
        std::vector<std::string> args = {},
        std::filesystem::path const &config_file = {}
    ) {
        if(not config_file.empty()) {
            geneva.addConfiguration(gpb);
            gpb.parseConfigFile(config_file);
        }
        geneva.addEarlyOptions(gpb);
        geneva.addOptions(gpb);
        Gem::Common::Testing::GCommandLine command_line(std::move(args));
        (void)gpb.parseCommandLine(command_line.argc(), command_line.argv());
    }
};

/**
 * @brief Writes an EA settings file with the defaults, then sets its max_iterations and a small
 * population, a short run
 * @param file The file
 * @param max_iterations The iterations the EA runs
 */
void writeShortEASettings(std::filesystem::path const &file, std::uint32_t max_iterations) {
    std::shared_ptr<Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase>> p;
    REQUIRE(Gem::Geneva::oaFactoryStore()->get("ea", p));
    auto const factory =
        std::dynamic_pointer_cast<OA::GOAFactoryT<OA::GOptimizationAlgorithmBase>>(p);
    REQUIRE(factory);
    std::filesystem::remove(file);
    (void)factory->provideFrom(file); // an absent file is written with the defaults
    boost::json::value doc = Gem::Common::parseJsonFile(file);
    auto const set = [](boost::json::object &section, char const *key, std::int64_t value) {
        REQUIRE(section.contains(key));
        section[key].as_object()["value"] = value;
    };
    boost::json::object &top = doc.as_object();
    set(top, "max_iterations", max_iterations);
    set(top, "report_interval", 0);
    REQUIRE(top.contains("population"));
    set(top["population"].as_object(), "size", 4);
    set(top["population"].as_object(), "n_parents", 1);
    std::ofstream(file) << boost::json::serialize(doc);
}

/** @brief The mnemonics of the chain of @p go, in their order */
std::vector<std::string> chainOf(Gem::Geneva::GOptimizer &go) {
    std::vector<std::string> mnemonics;
    for(auto const &alg : go.getRegisteredAlgorithms()) {
        mnemonics.push_back(alg->algorithmMnemonic());
    }
    return mnemonics;
}

} // namespace

TEST_CASE(
    "a chain resumed from a final checkpoint that has nothing left to evaluate goes on quietly",
    "[oa][goptimizer][checkpoint]"
) {
    // The first algorithm has done its iterations before the checkpoint. It evaluates nothing, and
    // that is no failure: its bests go on, without a warning and without an early end.
    auto const cp_dir = Gem::Common::Testing::processScratchPath("resumed-nothing-left");
    Gem::Common::GScopeExitT const clean_up([&cp_dir] { std::filesystem::remove_all(cp_dir); });
    auto const make_ea = [&cp_dir] {
        auto ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
        ea->settings().population_size = 4;
        ea->settings().n_parents = 2;
        ea->settings().max_iterations = 2;
        ea->settings().report_interval = 0;
        ea->settings().checkpoint_interval = 100; // the final one only
        ea->settings().checkpoint_directory = cp_dir;
        return ea;
    };
    auto const before = make_ea();
    before->push_back(GSphereOA().clone());
    before->optimize();
    std::string checkpoint;
    for(auto const &entry : std::filesystem::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            checkpoint = entry.path().string();
        }
    }
    REQUIRE_FALSE(checkpoint.empty());

    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const reset_log([] { GEM_LOGGER.resetLogTargets(); });
    GParsedDescription const description({"--checkpoint", checkpoint});
    Gem::Geneva::GOptimizer go(description.geneva);
    auto const resumed = make_ea();
    auto const next = make_ea();
    next->settings().checkpoint_interval = 0;
    go.addAlgorithm(resumed);
    go.addAlgorithm(next);
    go.optimize();
    CHECK_FALSE(resumed->evaluatedAnything());
    CHECK(next->evaluatedAnything());
    CHECK(go.earlyEnds().empty());
    CHECK(log->messagesWith({"NOTHING AT ALL WAS EVALUATED"}).empty());
}

/******************************************************************************/

TEST_CASE("The option -a runs two EAs with their own settings files", "[oa][goptimizer][config]") {
    // Two entries of one mnemonic in -a are two algorithms, each with its own settings file; a red
    // means that the second takes the settings of the first.
    namespace Fs = std::filesystem;
    const Fs::path dir = Gem::Common::Testing::processScratchPath("geneva-option-a-two-eas");
    Fs::create_directories(dir);
    writeShortEASettings(dir / "ea1.json", 2);
    writeShortEASettings(dir / "ea2.json", 3);

    const GParsedDescription parsed(
        {"-a",
         "ea(settings=" + (dir / "ea1.json").string() +
             "), ea( settings = " + (dir / "ea2.json").string() + " )"}
    );
    CHECK(
        parsed.geneva.algorithms() ==
        std::vector<Gem::Geneva::GAlgorithmEntry>{
            {.mnemonic = "ea", .files = {{"settings", dir / "ea1.json"}}},
            {.mnemonic = "ea", .files = {{"settings", dir / "ea2.json"}}}
        }
    );
    Gem::Geneva::GOptimizer go(parsed.geneva);
    go.push_back(GSphereOA().clone());
    REQUIRE_NOTHROW(go.optimize());
    auto const algs = go.getRegisteredAlgorithms();
    REQUIRE(algs.size() == 2);
    CHECK(algs[0]->settings().max_iterations == 2);
    CHECK(algs[1]->settings().max_iterations == 3);
    CHECK(algs[0]->configuredPopulationSize() == 4);
    Fs::remove(dir / "ea1.json");
    Fs::remove(dir / "ea2.json");
}

TEST_CASE(
    "An adapting algorithm runs with the adaption file named for it and else with the default",
    "[oa][goptimizer][config]"
) {
    namespace Fs = std::filesystem;
    using Catch::Matchers::ContainsSubstring;
    const Fs::path dir = Gem::Common::Testing::processScratchPath("geneva-adaption-file-chain");
    Fs::create_directories(dir);
    const Fs::path settings = dir / "ea.json";
    const Fs::path adaption = dir / "mut.json";
    writeShortEASettings(settings, 1);
    std::ofstream(
        adaption
    ) << R"({ "defaults": { "double": { "sigma": { "value": 0.11 }, "adaption_probability": { "value": 0.5 } } } })"
      << '\n';

    // Runs the chain set up by @p set_up on a sphere; the first algorithm's configuration and the log
    const auto run = [](std::function<void(Gem::Geneva::GOptimizer &)> const &set_up,
                        std::vector<std::string> const &args = {}) {
        const GParsedDescription parsed(args);
        Gem::Geneva::GOptimizer go(parsed.geneva);
        go.push_back(GSphereOA().clone());
        set_up(go);
        auto const log = std::make_shared<GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        try {
            go.optimize();
        }
        catch(...) {
            GEM_LOGGER.resetLogTargets();
            throw;
        }
        GEM_LOGGER.resetLogTargets();
        auto const *const cfg = go.getRegisteredAlgorithms().at(0)->adaptionConfig();
        REQUIRE(cfg);
        return std::make_pair(*cfg, log);
    };
    const std::string from_file =
        "the adaption configuration comes from the adaption file " + adaption.string();

    SECTION("-a names it") {
        auto const [cfg, log] =
            run([](auto &) {},
                {"-a",
                 "ea(settings=" + settings.string() + ", adaption=" + adaption.string() + ")"});
        CHECK(cfg.doubleGroups().at(0).start_sigma == 0.11);
        CHECK(cfg.doubleGroups().at(0).start_ad_prob == 0.5);
        CHECK(log->messagesWith({from_file}).size() == 1);
    }

    SECTION("addAlgorithm() in code names it") {
        auto const [cfg, log] = run([&](Gem::Geneva::GOptimizer &go) {
            go.addAlgorithm(
                "ea",
                OA::GAlgorithmFiles{{"settings", settings}, {"adaption", adaption}}
            );
        });
        CHECK(cfg.doubleGroups().at(0).start_sigma == 0.11);
        CHECK(log->messagesWith({from_file}).size() == 1);
    }

    SECTION("without adaption= the default is derived from the genome, and the log says so") {
        auto const [cfg, log] =
            run([](auto &) {}, {"-a", "ea(settings=" + settings.string() + ")"});
        CHECK(cfg.doubleGroups().at(0).start_sigma == OA::GaussSettings{}.sigma);
        CHECK(cfg.doubleGroups().at(0).start_ad_prob == 1.); // automatic: 1 for a double
        CHECK(log->messagesWith({from_file}).empty());
        CHECK(
            log->messagesWith({"no adaption configuration was given, so the default is derived",
                               "-a \"ea(adaption=<file>)\""})
                .size() == 1
        );
    }

    SECTION("a name the algorithm does not take, and a label the genome does not have") {
        Gem::Geneva::GOptimizer go;
        CHECK_THROWS_WITH(
            go.addAlgorithm("nm", OA::GAlgorithmFiles{{"adaption", adaption}}),
            ContainsSubstring("The algorithm \"nm\" takes no file named \"adaption\"")
        );
        const Fs::path labelled = dir / "labelled.json";
        std::ofstream(labelled) << R"({ "labels": { "position": {} } })" << '\n';
        CHECK_THROWS_WITH(
            run([&](Gem::Geneva::GOptimizer &go) {
                go.addAlgorithm(
                    "ea",
                    OA::GAlgorithmFiles{{"settings", settings}, {"adaption", labelled}}
                );
            }),
            ContainsSubstring("names the label \"position\", which the genome does not have")
        );
    }
    Fs::remove_all(dir);
}

TEST_CASE("The option -a replaces every algorithm set in code", "[oa][goptimizer][config]") {
    namespace Fs = std::filesystem;
    const Fs::path dir = Gem::Common::Testing::processScratchPath("geneva-option-a-replace");
    Fs::create_directories(dir);
    writeShortEASettings(dir / "ea.json", 1);
    const std::string chain = "ea(settings=" + (dir / "ea.json").string() + ")";

    // Each way of setting a chain in code, alone and all together: -a gives the run its own chain
    // only, and the log line names what it replaced (none, when nothing was set in code)
    using set_chain_type = std::function<void(Gem::Geneva::GOptimizer &)>;
    std::vector<std::pair<set_chain_type, std::string>> const in_code{
        {[](Gem::Geneva::GOptimizer &) {}, ""},
        {[](Gem::Geneva::GOptimizer &go) { go.addAlgorithm("gsa"); }, "gsa"},
        {[](Gem::Geneva::GOptimizer &go) {
             go.addAlgorithm("gsa");
             go.addAlgorithm("nm");
         },
         "gsa, nm"},
        {[](Gem::Geneva::GOptimizer &go) { go.addAlgorithm(shortGSA()); }, "gsa"},
        {[](Gem::Geneva::GOptimizer &go) { go.registerDefaultAlgorithm("gsa"); },
         "the default algorithm gsa"},
        {[](Gem::Geneva::GOptimizer &go) { go.registerDefaultAlgorithm(shortGSA()); },
         "the default algorithm gsa"},
        {[](Gem::Geneva::GOptimizer &go) {
             go.addAlgorithm(shortGSA());
             go.addAlgorithm("nm");
             go.registerDefaultAlgorithm("swarm");
         },
         "gsa, nm, the default algorithm swarm"},
    };
    for(auto const &[i, set_chain_and_log] : Gem::Common::enumerate(in_code)) {
        auto const &[set_chain, replaced] = set_chain_and_log;
        CAPTURE(i);
        const GParsedDescription parsed({"-a", chain});
        Gem::Geneva::GOptimizer go(parsed.geneva);
        go.push_back(GSphereOA().clone());
        set_chain(go);
        auto const log = std::make_shared<GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        CHECK_NOTHROW(go.optimize());
        GEM_LOGGER.resetLogTargets();
        auto const lines = log->messagesWith({"-a names the chain of this run"});
        CHECK(chainOf(go) == std::vector<std::string>{"ea"});
        CHECK(go.getRegisteredAlgorithms().at(0)->settings().max_iterations == 1);
        if(replaced.empty()) {
            CHECK(lines.empty());
        }
        else {
            REQUIRE(lines.size() == 1);
            CHECK(
                lines.front() ==
                std::format(
                    "-a names the chain of this run ({}); it replaces the algorithms set in code: "
                    "{}\n",
                    chain,
                    replaced
                )
            );
        }
    }

    // Without -a, the chain set in code runs, in the order of the calls
    const GParsedDescription parsed;
    CHECK(parsed.geneva.algorithms().empty());
    CHECK_FALSE(parsed.geneva.checkpointFile().has_value());
    Gem::Geneva::GOptimizer go(parsed.geneva);
    go.addAlgorithm(shortEA());
    go.addAlgorithm("gsa");
    go.addAlgorithm("cgd");
    CHECK(go.nAlgorithms() == 3);
    CHECK_THROWS(go.optimize()); // no individual
    CHECK(chainOf(go) == std::vector<std::string>{"ea", "gsa", "cgd"});
    CHECK(
        GParsedDescription({"--checkpoint", "some/checkpoint.json"}).geneva.checkpointFile() ==
        "some/checkpoint.json"
    );
    Fs::remove(dir / "ea.json");
}

TEST_CASE(
    "The key optimization_algorithms of the configuration file names the chain below -a",
    "[oa][goptimizer][config]"
) {
    // The chain can be kept in GOptimizer.json; precedence -a > file > code > default algorithm
    namespace Fs = std::filesystem;
    using Catch::Matchers::ContainsSubstring;
    const Fs::path dir = Gem::Common::Testing::processScratchPath("geneva-algorithms-key");
    Fs::create_directories(dir);
    writeShortEASettings(dir / "ea.json", 1);
    const std::string file_chain = "ea(settings=" + (dir / "ea.json").string() + "),gsa";
    const auto write_config = [&dir](std::string const &chain) {
        const Fs::path config = dir / "GOptimizer.json";
        std::ofstream(config) << boost::json::serialize(
                                     boost::json::object{
                                         {"optimization_algorithms",
                                          boost::json::object{{"value", chain}}}
                                     }
                                 )
                              << '\n';
        return config;
    };

    SECTION("the file's chain replaces the one set in code") {
        const GParsedDescription parsed({}, write_config(file_chain));
        REQUIRE(parsed.geneva.algorithms().size() == 2);
        Gem::Geneva::GOptimizer go(parsed.geneva);
        go.push_back(GSphereOA().clone());
        go.addAlgorithm(shortGSA());
        go.registerDefaultAlgorithm("nm");
        auto const log = std::make_shared<GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        CHECK_NOTHROW(go.optimize());
        GEM_LOGGER.resetLogTargets();
        auto const lines = log->messagesWith({"names the chain of this run"});
        CHECK(chainOf(go) == std::vector<std::string>{"ea", "gsa"});
        CHECK(go.getRegisteredAlgorithms().at(0)->settings().max_iterations == 1);
        REQUIRE(lines.size() == 1);
        CHECK_THAT(
            lines.front(),
            ContainsSubstring(
                "the key optimization_algorithms names the chain of this run (ea(settings=" +
                (dir / "ea.json").string() +
                "), gsa); it replaces the algorithms set in code: gsa, "
                "the default algorithm nm"
            )
        );
    }

    SECTION("-a wins over the file") {
        const GParsedDescription parsed({"-a", "nm"}, write_config(file_chain));
        const auto entries = parsed.geneva.algorithms();
        REQUIRE(entries.size() == 1);
        CHECK(entries.front().mnemonic == "nm");
    }

    SECTION("null names no chain: the one in code runs; an empty string is refused") {
        const std::filesystem::path config = dir / "GOptimizer.json";
        std::ofstream(config) << R"({ "optimization_algorithms": { "value": null } })" << '\n';
        const GParsedDescription parsed({}, config);
        CHECK(parsed.geneva.algorithms().empty());
        CHECK(parsed.geneva.algorithmsSource().empty());
        CHECK_THROWS_WITH(
            GParsedDescription({}, write_config("")),
            ContainsSubstring("\"optimization_algorithms\" is the empty string")
        );
    }

    SECTION("--checkpoint and -a refuse an empty value") {
        CHECK_THROWS_WITH(
            GParsedDescription({"--checkpoint", ""}),
            ContainsSubstring("--checkpoint was given an empty value")
        );
        CHECK_THROWS_WITH(
            GParsedDescription({"-a", ""}),
            ContainsSubstring("--optimization_algorithms was given an empty value")
        );
    }

    SECTION("the key checkpoint names the checkpoint to resume from; --checkpoint wins") {
        const std::filesystem::path config = dir / "GOptimizer.json";
        std::ofstream(config) << R"({ "checkpoint": { "value": "from/file.json" } })" << '\n';
        CHECK(GParsedDescription({}, config).geneva.checkpointFile() == "from/file.json");
        CHECK(
            GParsedDescription({"-f", "from/option.json"}, config).geneva.checkpointFile() ==
            "from/option.json"
        );
    }

    SECTION("the description reads back the keys of its file") {
        CHECK(GParsedDescription({}).geneva.nRandomNumberThreads() == 0);
        const std::filesystem::path config = dir / "GOptimizer.json";
        std::ofstream(config) << R"({ "n_random_number_threads": { "value": 3 } })" << '\n';
        CHECK(GParsedDescription({}, config).geneva.nRandomNumberThreads() == 3);
    }

    // The launcher reads the early options, loads the modules they name, and only then adds the
    // others: --individual is such an early option
    const auto individual_of = [](const std::string &named) {
        Gem::Geneva::GOptimizationDescription geneva;
        Gem::Common::GParserBuilder gpb;
        geneva.addEarlyOptions(gpb);
        Gem::Common::Testing::GCommandLine command_line({"--individual", named});
        gpb.parseKnownOptions(command_line.argc(), command_line.argv());
        (void)geneva.modulesToLoad();
        geneva.addOptions(gpb);
    };

    SECTION("--individual names a module that carries no individual") {
        CHECK_THROWS_WITH(
            individual_of("./no-individual.so"),
            ContainsSubstring("'./no-individual.so' was given as the optimization problem") &&
                ContainsSubstring("but the module carries no individual.") &&
                ContainsSubstring("is loaded with --module.")
        );
    }

    SECTION("--individual names no shipped individual") {
        CHECK_THROWS_WITH(
            individual_of("NoSuchIndividual"),
            ContainsSubstring("'NoSuchIndividual' was given as the optimization problem") &&
                ContainsSubstring("Geneva ships no individual module of that name") &&
                ContainsSubstring("A module of your own is named by its path")
        );
    }

    SECTION("an old key of the file is refused") {
        const std::filesystem::path config = dir / "GOptimizer.json";
        for(std::string const old_key : {"algorithms", "individual_module_path"}) {
            std::ofstream(config) << "{ \"" << old_key << "\": { \"value\": null } }\n";
            CHECK_THROWS_WITH(
                GParsedDescription({}, config),
                ContainsSubstring("the unknown key \"" + old_key + "\"")
            );
        }
    }

    SECTION("the same checks and messages as -a, naming the key") {
        const GParsedDescription parsed({}, write_config("ea,foo"));
        CHECK_THROWS_WITH(
            parsed.geneva.algorithms(),
            ContainsSubstring(
                "the key optimization_algorithms \"ea,foo\": the entry \"foo\" names no available "
                "algorithm"
            )
        );
    }
    Fs::remove_all(dir);
}

TEST_CASE("The option -a refuses a malformed entry and names it", "[oa][goptimizer][config]") {
    // Each malformed entry of -a is refused with a message that quotes it; a red means that an
    // entry is misread silently or refused without saying which.
    namespace Fs = std::filesystem;
    using Catch::Matchers::ContainsSubstring;
    using Gem::Geneva::GAlgorithmEntry;
    using Gem::Geneva::parseAlgorithmList;
    const Fs::path dir = Gem::Common::Testing::processScratchPath("geneva-option-a-refusals");
    Fs::create_directories(dir);
    const Fs::path file = dir / "my ea.json"; // a blank inside a path is allowed
    std::ofstream(file) << "{}\n";

    SECTION("well-formed lists") {
        CHECK(parseAlgorithmList("").empty());
        CHECK(parseAlgorithmList("  ").empty());
        CHECK(
            parseAlgorithmList(" ea , nm( settings= " + file.string() + " ),ea") ==
            std::vector<GAlgorithmEntry>{
                {.mnemonic = "ea", .files = {}},
                {.mnemonic = "nm", .files = {{"settings", file}}},
                {.mnemonic = "ea", .files = {}}
            }
        );
    }

    SECTION("each malformed entry is named, and the message gives the form") {
        const std::string form = "is not a mnemonic, optionally followed by named files";
        const std::string no_path = "A path that contains a comma or a parenthesis cannot be given";
        for(auto const &[list, entry] : std::vector<std::pair<std::string, std::string>>{
                {"ea,,nm", ""},                                   // an empty entry
                {"ea,", ""},                                      // a comma at the end
                {",ea", ""},                                      // a comma at the start
                {"(settings=x.json)", "(settings=x.json)"},       // no mnemonic
                {"ea(settings=x.json", "ea(settings=x.json"},     // no closing parenthesis
                {"ea)settings=x.json", "ea)settings=x.json"},     // no opening parenthesis
                {"ea(settings=x.json)y", "ea(settings=x.json)y"}, // text after the parenthesis
                {"ea()", "ea()"},                                 // no file
                {"ea( )", "ea( )"},                               // no file
                {"e a", "e a"},                                   // a blank in the mnemonic
                {"ea(settings=/a(1).json),nm", "ea(settings=/a(1).json)"}, // a parenthesis
                {"ea(settings=/a)1.json),nm", "ea(settings=/a)1.json)"},   // an unbalanced one
            }) {
            CAPTURE(list);
            CHECK_THROWS_WITH(
                parseAlgorithmList(list),
                ContainsSubstring(
                    std::format("-a \"{}\": the entry \"{}\" {}", list, entry, form)
                ) and
                    ContainsSubstring(no_path)
            );
        }
    }

    SECTION("an unknown mnemonic is named, with the available ones") {
        CHECK_THROWS_WITH(
            parseAlgorithmList("ea,foo(settings=" + file.string() + ")"),
            ContainsSubstring(
                "the entry \"foo(settings=" + file.string() + ")\" names no available algorithm"
            ) and
                ContainsSubstring("The available algorithms are: ")
        );
    }

    SECTION("files for an algorithm whose provider takes none are refused") {
        // An algorithm of a module may come with a provider that is no factory of files
        class GFilelessProvider final
          : public Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase> {
        public:
            std::unique_ptr<OA::GOptimizationAlgorithmBase> provide() override {
                return nullptr;
            }
            [[nodiscard]] std::string mnemonic() const override {
                return "fileless";
            }
            [[nodiscard]] std::string name() const override {
                return "GFilelessProvider";
            }
        };
        REQUIRE(
            Gem::Geneva::oaFactoryStore()
                ->setOnce("fileless", std::make_shared<GFilelessProvider>())
        );
        CHECK_THROWS_WITH(
            parseAlgorithmList("fileless(settings=" + file.string() + ")"),
            ContainsSubstring("the entry \"fileless(settings=") &&
                ContainsSubstring("is refused: ") &&
                ContainsSubstring("The provider of the algorithm takes no files")
        );
        CHECK_NOTHROW(parseAlgorithmList("fileless"));
        CHECK(Gem::Geneva::oaFactoryStore()->remove("fileless"));
    }

    SECTION("a file that does not exist is named") {
        const Fs::path missing = dir / "missing.json";
        CHECK_THROWS_WITH(
            parseAlgorithmList("ea(settings=" + missing.string() + ")"),
            ContainsSubstring(
                "names the file " + missing.string() + " (settings), which does not exist"
            )
        );
        CHECK_THROWS_WITH(
            parseAlgorithmList("ea(adaption=" + dir.string() + ")"),
            ContainsSubstring("(adaption), which does not exist or is not a file")
        );
    }

    SECTION(
        "files are named; a file without its name, a name twice, a name the algorithm does "
        "not take are refused"
    ) {
        const std::string f = file.string();
        CHECK(
            parseAlgorithmList(
                std::format("ea(adaption={0}, settings={0}),gsa(settings={0})", f)
            ) == std::vector<GAlgorithmEntry>{
                     {.mnemonic = "ea", .files = {{"adaption", file}, {"settings", file}}},
                     {.mnemonic = "gsa", .files = {{"settings", file}}}
                 }
        );
        // The positional form of a settings file is refused with the named form
        CHECK_THROWS_WITH(
            parseAlgorithmList(std::format("ea({})", f)),
            ContainsSubstring(
                std::format(
                    "gives the file {0} without its name. Name it, e.g. ea(settings={0})",
                    f
                )
            )
        );
        CHECK_THROWS_WITH(
            parseAlgorithmList(std::format("ea(settings={0}, settings={0})", f)),
            ContainsSubstring("names the file \"settings\" twice")
        );
        CHECK_THROWS_WITH(
            parseAlgorithmList("ea(mutation=" + f + ")"),
            ContainsSubstring(
                "The algorithm \"ea\" takes no file named \"mutation\"; it takes settings, adaption"
            )
        );
        // Only an adapting algorithm takes an adaption file
        CHECK_THROWS_WITH(
            parseAlgorithmList("nm(adaption=" + f + ")"),
            ContainsSubstring(
                "The algorithm \"nm\" takes no file named \"adaption\"; it takes settings"
            )
        );
        CHECK_THROWS_WITH(
            parseAlgorithmList("ea(settings=" + f + ",)"),
            ContainsSubstring("has an empty place between the commas of its files")
        );
        CHECK_THROWS_WITH(
            parseAlgorithmList("ea(=" + f + ")"),
            ContainsSubstring("which is no name=path")
        );
        // A comma inside the parentheses separates files: a path cannot hold one
        CHECK_THROWS_WITH(
            parseAlgorithmList("ea(settings=/a,b.json)"),
            ContainsSubstring("gives the file b.json without its name")
        );
    }

    SECTION("the description refuses it when the submitter starts") {
        GParsedDescription parsed({"-a", "ea(x.json"});
        CHECK_THROWS_WITH(parsed.geneva.algorithms(), ContainsSubstring("the entry \"ea(x.json\""));
        // Before the configuration of the random numbers: the refusal leaves the process as it was
        CHECK_THROWS_WITH(
            parsed.geneva.configure(Gem::Courtier::ProcessRole::SUBMITTER),
            ContainsSubstring("the entry \"ea(x.json\"")
        );
    }
    Fs::remove_all(dir);
}

/******************************************************************************/

namespace {
/**
 * @brief An EA of 2 parents and 20 children on a line fit (a class registered for checkpoints),
 * halted by nothing but its limit on evaluations (or by @p max_iterations).
 */
std::shared_ptr<OA::GEvolutionaryAlgorithm>
evaluationLimitedEA(std::uint64_t max_evaluations, std::uint32_t max_iterations = 1000) {
    const Gem::Geneva::Individuals::GLineFitIndividual proto(
        std::vector<std::tuple<double, double>>{{0., 0.}, {1., 1.}, {2., 2.}}
    );
    auto ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 22;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = max_iterations;
    ea->settings().max_stall_iterations = 0;
    ea->settings().max_evaluations = max_evaluations;
    ea->settings().report_interval = 0;
    ea->push_back(proto.clone());
    ea->setAdaptionConfig(Gem::Tests::lineFitAdaption(proto));
    return ea;
}
} // namespace

TEST_CASE("a limit on evaluations ends the run before an iteration that would exceed it", "[oa]") {
    // An example: limit 123, 2 parents and 20 children. The first
    // iteration evaluates all 22, every further one the 20 children: 22, 42, ..., 122; the seventh
    // would reach 142 > 123, so the run ends after 6 iterations with 122 evaluations.
    auto const ea = evaluationLimitedEA(123);
    ea->optimize();
    CHECK(ea->iteration() == 6);
    CHECK(ea->nEvaluations() == 122);

    // A limit that the last iteration meets exactly is kept, not cut short
    auto const exact = evaluationLimitedEA(142);
    exact->optimize();
    CHECK(exact->iteration() == 7);
    CHECK(exact->nEvaluations() == 142);

    // A minimum of iterations carries the run past the limit; it ends once the minimum has passed.
    // Guards against a limit that has no effect any more once it was passed.
    auto const minimum = evaluationLimitedEA(50, 10);
    minimum->settings().min_iterations = 4;
    minimum->optimize();
    CHECK(minimum->iteration() == 4);
    CHECK(minimum->nEvaluations() == 82);

    // Without a limit the evaluations are counted all the same
    auto const unlimited = evaluationLimitedEA(0, 3);
    unlimited->optimize();
    CHECK(unlimited->iteration() == 3);
    CHECK(unlimited->nEvaluations() == 62);
}

/******************************************************************************/

namespace {
/**
 * @brief An EA that does not state the evaluations of its iterations, as an algorithm of a user's
 * own that leaves the hook at its default
 */
class GUnstatedCountEA : public OA::GEvolutionaryAlgorithm {
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override {
        return std::nullopt;
    }
};
} // namespace

TEST_CASE("a limit on evaluations that cannot be kept is refused at the start", "[oa]") {
    // The first iteration always runs: a limit below its 22 evaluations leaves no room for it
    auto const ea = evaluationLimitedEA(21);
    CHECK_THROWS_WITH(ea->optimize(), Catch::Matchers::ContainsSubstring("leaves no room"));
    CHECK(ea->nEvaluations() == 0);

    // An algorithm that does not state the evaluations of its iterations refuses the limit
    auto const unstated = std::make_unique<GUnstatedCountEA>();
    unstated->settings().population_size = 6;
    unstated->settings().n_parents = 2;
    unstated->settings().max_evaluations = 100;
    unstated->settings().report_interval = 0;
    unstated->push_back(GSphereOA().clone());
    CHECK_THROWS_WITH(
        unstated->optimize(),
        Catch::Matchers::ContainsSubstring("does not support the limit max_evaluations")
    );
}

/******************************************************************************/

namespace {
/**
 * @brief One algorithm of the evaluation-limit test: its mnemonic, how it is built, whether its
 * stated count is exact (or an upper bound)
 */
struct LimitedAlgorithm {
    std::string name;
    std::function<std::shared_ptr<OA::GOptimizationAlgorithmBase>()> make;
    bool exact = true;
};

/**
 * @brief The algorithms of the test, each small (a short run) and halted by nothing but the limit or
 * the iteration count
 */
std::vector<LimitedAlgorithm> limitedAlgorithms() {
    auto const sphere = [](auto alg) {
        GSphereOA const src;
        alg->push_back(src.clone());
        return alg;
    };
    return {
        {"ea",
         [=] {
             auto const a = sphere(std::make_shared<OA::GEvolutionaryAlgorithm>());
             a->settings().population_size = 8;
             a->settings().n_parents = 2;
             a->setAdaptionConfig(GSphereOA().testAdaptionConfig());
             return std::shared_ptr<OA::GOptimizationAlgorithmBase>(a);
         }},
        {"swarm",
         [=] {
             auto const a = sphere(std::make_shared<OA::GSwarmAlgorithm>());
             a->settings().n_neighborhoods = 2;
             a->settings().n_neighborhood_members = 3;
             return std::shared_ptr<OA::GOptimizationAlgorithmBase>(a);
         }},
        {"spso2011",
         [=] {
             auto const a = sphere(std::make_shared<OA::GStandardPSO2011>());
             a->settings().swarm_size = 6;
             return std::shared_ptr<OA::GOptimizationAlgorithmBase>(a);
         }},
        {"cmaes",
         [=] {
             auto const a = sphere(std::make_shared<OA::GCmaEvolutionStrategy>());
             a->settings().lambda = 6;
             return std::shared_ptr<OA::GOptimizationAlgorithmBase>(a);
         }},
        {"sepcma",
         [=] {
             auto const a = sphere(std::make_shared<OA::GSepCmaEvolutionStrategy>());
             a->settings().lambda = 6;
             a->settings().mu = 3;
             return std::shared_ptr<OA::GOptimizationAlgorithmBase>(a);
         }},
        {"gsa",
         [=] {
             auto const a = sphere(std::make_shared<OA::GGeneralizedSimulatedAnnealing>());
             a->settings().n_chains = 3;
             return std::shared_ptr<OA::GOptimizationAlgorithmBase>(a);
         }},
        {"nm",
         [=] {
             return std::shared_ptr<OA::GOptimizationAlgorithmBase>(
                 sphere(std::make_shared<OA::GNelderMead>())
             );
         },
         false}, // states every vertex and trial; only the changed ones are evaluated
        {"acor",
         [=] {
             auto const a = sphere(std::make_shared<OA::GAntColonyOptimization>());
             a->settings().archive_size = 5;
             a->settings().n_ants = 2;
             return std::shared_ptr<OA::GOptimizationAlgorithmBase>(a);
         }},
        {"ps",
         [=] {
             auto const a = sphere(std::make_shared<OA::GParameterScan>());
             a->settings().parameter_options = "s(1000)";
             return std::shared_ptr<OA::GOptimizationAlgorithmBase>(a);
         }},
        {"cgd",
         [] {
             auto const a = std::make_shared<OA::GConjugateGradientDescent>();
             a->push_back(GSphereWideOA().clone());
             return std::shared_ptr<OA::GOptimizationAlgorithmBase>(a);
         },
         false},
    };
}

/**
 * @brief Runs @p alg with the given limits and no other halt
 * @return the algorithm after its run
 */
std::shared_ptr<OA::GOptimizationAlgorithmBase> runLimited(
    std::shared_ptr<OA::GOptimizationAlgorithmBase> alg,
    std::uint32_t max_iterations,
    std::uint64_t max_evaluations
) {
    alg->settings().max_iterations = max_iterations;
    alg->settings().max_stall_iterations = 0;
    alg->settings().max_evaluations = max_evaluations;
    alg->settings().report_interval = 0;
    alg->optimize();
    return alg;
}
} // namespace

TEST_CASE("every algorithm keeps a limit on evaluations", "[oa]") {
    // Three iterations without a limit give the evaluations of three iterations. With exactly that
    // limit (and no iteration limit) an algorithm that states its count exactly runs the same three
    // iterations; one that states an upper bound (CGD's line searches) may end earlier, but never
    // beyond the limit. The base throws if an iteration requests more than it announced.
    for(auto const &[name, make, exact] : limitedAlgorithms()) {
        INFO("algorithm " << name);
        auto const free_run = runLimited(make(), 3, 0);
        REQUIRE(free_run->iteration() == 3);
        std::uint64_t const three = free_run->nEvaluations();
        REQUIRE(three > 0);

        auto const limited = runLimited(make(), 1000, three);
        CHECK(limited->nEvaluations() <= three);
        CHECK(limited->iteration() <= 3);
        CHECK(limited->iteration() >= 1);
        if(exact) {
            CHECK(limited->iteration() == 3);
            CHECK(limited->nEvaluations() == three);
        }
    }
}

/******************************************************************************/

TEST_CASE("a parameter scan over a grid keeps a limit on evaluations", "[oa]") {
    // A grid of 15 x 15 = 225 points is scanned in batches of the population size, 100: 100, 100
    // and the last 25, which the scan states exactly
    const auto scan = [](std::uint64_t max_evaluations) {
        auto ps = std::make_shared<OA::GParameterScan>();
        ps->settings().parameter_options = "d(0, -5., 5., 15), d(1, -5., 5., 15)";
        ps->settings().scan_mode = OA::ScanMode::GRID;
        ps->push_back(GSphereOA().clone());
        runLimited(ps, 1000, max_evaluations);
        return ps;
    };
    auto const whole = scan(0);
    CHECK(whole->nEvaluations() == 225);
    CHECK(whole->iteration() == 3);

    auto const just = scan(225); // the last, shorter batch fits
    CHECK(just->nEvaluations() == 225);
    CHECK(just->iteration() == 3);

    auto const cut = scan(224); // it does not
    CHECK(cut->nEvaluations() == 200);
    CHECK(cut->iteration() == 2);
}

/******************************************************************************/

TEST_CASE("a resumed run goes on with the evaluations of its checkpoint", "[oa]") {
    // The count is run state and travels in the checkpoint; the limit is the resuming job's. Job 1
    // runs 2 iterations (22 + 20 evaluations); job 2 resumes it with the limit 123 and goes on to
    // 122, as one run with that limit would. A third job with the same limit finds no room left:
    // its halt criteria end it before its first iteration, as they ended job 2.
    namespace Fs = std::filesystem;
    auto const job1 = evaluationLimitedEA(0, 2);
    const Fs::path cp_dir =
        Gem::Common::Testing::processScratchPath("geneva-evaluations-resume-test");
    Fs::remove_all(cp_dir);
    job1->settings().checkpoint_interval = 1;
    job1->settings().checkpoint_directory = cp_dir.string();
    job1->settings().checkpoint_base_name = "evaluations.cp";
    job1->optimize();
    REQUIRE(job1->nEvaluations() == 42);
    const auto final_checkpoint = [&cp_dir] {
        Fs::path cp;
        for(const auto &entry : Fs::directory_iterator(cp_dir)) {
            if(entry.path().filename().string().contains("-final-")) {
                cp = entry.path();
            }
        }
        return cp;
    };
    Fs::path const cp1 = final_checkpoint();
    REQUIRE(not cp1.empty());

    auto const job2 = evaluationLimitedEA(123);
    job2->clear();
    job2->loadCheckpoint(cp1);
    CHECK(job2->nEvaluations() == 42);
    job2->settings().max_evaluations = 123; // the job's own setting, not the checkpoint's 0
    CHECK(job2->settings().max_evaluations == 123);
    Fs::remove_all(cp_dir);
    job2->settings().checkpoint_interval = -1;
    job2->settings().checkpoint_directory = cp_dir.string();
    job2->settings().checkpoint_base_name = "evaluations.cp";
    job2->optimize(job2->iteration() + 1);
    CHECK(job2->nEvaluations() == 122);
    CHECK(job2->iteration() == 6);

    Fs::path const cp2 = final_checkpoint();
    REQUIRE(not cp2.empty());
    auto const job3 = evaluationLimitedEA(123);
    job3->clear();
    job3->loadCheckpoint(cp2);
    Fs::remove_all(cp_dir);
    CHECK(job3->nEvaluations() == 122);
    job3->settings().checkpoint_interval = 0;
    REQUIRE_NOTHROW(job3->optimize(job3->iteration() + 1));
    CHECK(job3->nEvaluations() == 122);
    CHECK(job3->iteration() == 6);
}

/******************************************************************************/

TEST_CASE(
    "A configuration file refuses step_control and direction_rule outside their enumerations",
    "[oa][config]"
) {
    // Each is read as a name or a number of its enumeration and refused otherwise. Guards against
    // a number cast to the enumeration unchecked: "direction_rule": 7 would select a search
    // direction that does not exist
    auto const load = [](auto &algorithm, std::string const &text) {
        Gem::Common::GParserBuilder gpb;
        algorithm.addConfigurationOptions(gpb);
        gpb.loadFromDocument(boost::json::parse(text));
    };
    OA::GConjugateGradientDescent cgd;
    CHECK_THROWS_WITH(
        load(cgd, R"({ "direction_rule": { "value": 7 } })"),
        Catch::Matchers::ContainsSubstring(R"("direction_rule")")
    );
    OA::GEvolutionaryAlgorithm ea;
    CHECK_THROWS_WITH(
        load(ea, R"({ "step_control": { "value": 9 } })"),
        Catch::Matchers::ContainsSubstring(R"("step_control")")
    );

    load(cgd, R"({ "direction_rule": { "value": "CONJUGATE_HS" } })");
    CHECK(cgd.settings().direction_rule == OA::DirectionRule::CONJUGATE_HS);
    load(ea, R"({ "step_control": { "value": "CSA" } })");
    CHECK(ea.settings().step_control == OA::StepControl::CSA);
    load(ea, R"({ "step_control": { "value": 0 } })"); // a number: the numeric form
    CHECK(ea.settings().step_control == OA::StepControl::SELF_ADAPT);
}

/******************************************************************************/
// An algorithm evaluates only the individuals it changed. An individual whose content did not change
// since its last evaluation keeps its result and is not evaluated again.

namespace {

// The counters are global: the algorithm evaluates clones of the probe, which no test can reach.
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<std::uint64_t> repeat_probe_evaluations{0}; ///< every evaluation of a RepeatProbe
std::atomic<std::uint64_t> repeat_probe_repeats{0}; ///< evaluations at the values of the last one
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

/**
 * GSphereWideOA that counts its evaluations and those at exactly the parameter values it was last
 * evaluated at (the values travel with the individual: a copy made by load() or clone() carries the
 * values its source was evaluated at). A flat probe returns 1 everywhere, so a gradient method finds
 * no descent and leaves its starting point where it is.
 */
class GRepeatProbe final : public Gem::Common::GReflectiveInterfaceT<GRepeatProbe, GSphereWideOA> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("flat_", self.flat_),
            Gem::Common::makeMember("last_evaluated_", self.last_evaluated_)
        );
    }

public:
    static constexpr std::string_view class_name = "RepeatProbe";

    /** @brief A probe of the sphere, or (@p flat) of a function that is 1 everywhere */
    explicit GRepeatProbe(bool flat = false)
      : flat_(flat) {
    }

protected:
    std::vector<double> evaluate() const override {
        auto values = this->parameterValues<double>();
        ++repeat_probe_evaluations;
        if(values == last_evaluated_) {
            ++repeat_probe_repeats;
        }
        last_evaluated_ = std::move(values);
        return flat_ ? std::vector<double>{1.} : GSphereWideOA::evaluate();
    }

private:
    bool flat_ = false; ///< Whether the function is 1 everywhere
    /**
     * The parameter values of the last evaluation; mutable: an observation of the evaluations,
     * no part of the problem, which evaluate() writes
     */
    mutable std::vector<double> last_evaluated_;
};

/**
 * Runs @p alg for @p iterations iterations on a GRepeatProbe and checks what every algorithm must
 * keep: no individual is evaluated again at the values of its last evaluation, every evaluation
 * is counted by the algorithm, no individual is left unevaluated, and the result an individual
 * keeps is the one an evaluation of it gives (on this noise-free function).
 * @return The number of evaluations of the run
 */
std::uint64_t runRepeatProbe(
    std::shared_ptr<OA::GOptimizationAlgorithmBase> const &alg,
    std::uint32_t iterations,
    bool flat = false
) {
    alg->push_back(GRepeatProbe(flat).clone());
    alg->settings().max_iterations = iterations;
    alg->settings().max_stall_iterations = 0;
    alg->settings().report_interval = 0;
    repeat_probe_evaluations = 0;
    repeat_probe_repeats = 0;
    alg->optimize();
    REQUIRE(alg->iteration() == iterations);

    std::uint64_t const evaluations = repeat_probe_evaluations;
    CHECK(repeat_probe_repeats == 0);
    CHECK(alg->nEvaluations() == evaluations);
    for(auto const &ind : *alg) {
        REQUIRE(ind->is_processed());
        auto fresh = ind->clone();
        fresh->mark_as_due_for_processing();
        fresh->process();
        CHECK(fresh->rawFitness(0) == ind->rawFitness(0));
    }
    return evaluations;
}

/// Registers GRepeatProbe for checkpoints under its own class_name; the tag it inherits names GSphereWideOA
bool const g_repeat_probe_registrant =
    Gem::Weft::registerArchivable<GRepeatProbe>(GRepeatProbe::class_name);

} // namespace

TEST_CASE("GSA evaluates the proposals and not the unchanged current points", "[oa][due]") {
    // Guards against a chain's current point being evaluated again in every iteration
    constexpr std::size_t CHAINS = 4;
    constexpr std::uint32_t ITERATIONS = 5;
    auto const gsa = std::make_shared<OA::GGeneralizedSimulatedAnnealing>();
    gsa->settings().n_chains = CHAINS;
    std::uint64_t const evaluations = runRepeatProbe(gsa, ITERATIONS);
    // Both slots of every chain in the first iteration, the proposals afterwards
    CHECK(evaluations == (2 * CHAINS) + ((ITERATIONS - 1) * CHAINS));
}

TEST_CASE("Nelder-Mead evaluates the trials and moved vertices only", "[oa][nm][due]") {
    // Guards against the n+1 unchanged vertices of a simplex being evaluated in every iteration
    constexpr std::uint32_t ITERATIONS = 6;
    auto const nm = std::make_shared<OA::GNelderMead>();
    nm->settings().n_simplices = 1;
    std::uint64_t const evaluations = runRepeatProbe(nm, ITERATIONS);
    // All n+5 slots in the first iteration; afterwards the four trials, or the n vertices a shrink
    // moved, whichever is more, never the whole simplex again
    CHECK(evaluations <= (N_DIM + 5) + ((ITERATIONS - 1) * std::max<std::size_t>(N_DIM, 4)));
}

TEST_CASE("CGD does not evaluate a starting point it could not move", "[oa][cgd][due]") {
    // On a function without descent the line search fails in every iteration and the starting
    // point stays where it is: it keeps its result. Guards against evaluating it again each time.
    constexpr std::size_t STARTING_POINTS = 2;
    auto const cgd = std::make_shared<OA::GConjugateGradientDescent>();
    cgd->settings().n_starting_points = STARTING_POINTS;
    // Only the first iteration evaluates: its starting points and their children. Guards against
    // rebuilding the children of an unmoved starting point at the same values and evaluating them
    // again in every later iteration. The second one finds no direction to descend in: the run ends.
    CHECK(runRepeatProbe(cgd, 2, /*flat=*/true) == STARTING_POINTS * (N_DIM + 1));
    // The children kept are the difference quotients of their starting point as it stands
    double const h = cgd->settings().finite_step / 1000.;
    for(std::size_t i = 0; i < STARTING_POINTS; ++i) {
        auto const parent = populationOf(*cgd).at(i)->internalFpValues(ActivityMode::ADAPTED);
        for(std::size_t j = 0; j < N_DIM; ++j) {
            auto expected = parent;
            expected[j] += h;
            auto const child = populationOf(*cgd)
                                   .at(STARTING_POINTS + (i * N_DIM) + j)
                                   ->internalFpValues(ActivityMode::ADAPTED);
            REQUIRE(child.size() == expected.size());
            for(std::size_t k = 0; k < N_DIM; ++k) {
                CHECK(std::abs(child[k] - expected[k]) < 1e-12);
            }
        }
    }
    // A run resumed from a checkpoint goes on with the evaluated children: nothing is due
    std::filesystem::path const cp =
        Gem::Common::Testing::processScratchPath("checkpoint-cgd-unmovedtest.cp");
    cgd->saveCheckpoint(cp);
    auto const resumed = std::make_unique<OA::GConjugateGradientDescent>();
    resumed->loadCheckpoint(cp);
    std::filesystem::remove(cp);
    resumed->settings().n_starting_points = STARTING_POINTS;
    std::uint32_t const start = resumed->iteration() + 1;
    resumed->settings().min_iterations = start + 2; // two iterations, although nothing can move
    resumed->settings().max_iterations = start + 3;
    resumed->settings().max_stall_iterations = 0;
    resumed->settings().report_interval = 0;
    repeat_probe_evaluations = 0;
    resumed->optimize(start);
    CHECK(resumed->iteration() == start + 2);
    CHECK(repeat_probe_evaluations == 0);
    for(auto const &ind : *resumed) {
        CHECK(ind->is_processed());
        CHECK(ind->rawFitness(0) == 1.);
    }
    // On the sphere it moves, and is evaluated where it moved to
    auto const moving = std::make_shared<OA::GConjugateGradientDescent>();
    moving->settings().n_starting_points = 2;
    runRepeatProbe(moving, 4);
}

TEST_CASE("the population-based algorithms evaluate every changed individual once", "[oa][due]") {
    SECTION("EA") {
        auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
        ea->settings().population_size = 8;
        ea->settings().n_parents = 2;
        runRepeatProbe(ea, 4);
    }
    SECTION("EA, METROPOLIS_SINGLE") {
        auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
        ea->settings().sorting_mode = OA::SortingMode::METROPOLIS_SINGLE;
        ea->settings().population_size = 8;
        ea->settings().n_parents = 2;
        runRepeatProbe(ea, 4);
    }
    SECTION("swarm") {
        auto const swarm = std::make_shared<OA::GSwarmAlgorithm>();
        swarm->settings().n_neighborhoods = 2;
        swarm->settings().n_neighborhood_members = 3;
        runRepeatProbe(swarm, 4);
    }
    SECTION("SPSO-2011") {
        auto const pso = std::make_shared<OA::GStandardPSO2011>();
        pso->settings().swarm_size = 6;
        // Every particle moves in every iteration
        CHECK(runRepeatProbe(pso, 4) == static_cast<std::uint64_t>(4 * 6));
    }
    SECTION("sep-CMA-ES") {
        auto const cma = std::make_shared<OA::GSepCmaEvolutionStrategy>();
        cma->settings().lambda = 6;
        cma->settings().mu = 3;
        // Every offspring is sampled anew in every iteration; the first evaluates the start as well
        CHECK(runRepeatProbe(cma, 4) == static_cast<std::uint64_t>((4 * 6) + 1));
    }
}

TEST_CASE("an EA that evaluates inline starts on an evaluated individual", "[oa][due]") {
    // Inline evaluation calls process() itself; it must skip an individual that is already
    // evaluated (a seed handed over by an earlier run) instead of failing on it
    GRepeatProbe seed;
    seed.process();
    REQUIRE(seed.is_processed());

    auto const ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 6;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 2;
    ea->settings().max_stall_iterations = 0;
    ea->settings().report_interval = 0;
    ea->setInlineEvaluation(true);
    ea->push_back(seed.clone());
    repeat_probe_evaluations = 0;
    repeat_probe_repeats = 0;
    REQUIRE_NOTHROW(ea->optimize());
    CHECK(repeat_probe_repeats == 0);
    CHECK(ea->nEvaluations() == repeat_probe_evaluations);
}

/******************************************************************************/
// A seed is an individual handed to the first algorithm. One that is due is evaluated in the first
// iteration; one that is evaluated keeps its result and is not evaluated again, which needs the result
// process() gives it.

namespace {

/** @brief An EA of six individuals and two parents, one iteration, on @p seed */
std::shared_ptr<OA::GEvolutionaryAlgorithm> oneIterationOn(GRepeatProbe const &seed) {
    auto ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 6;
    ea->settings().n_parents = 2;
    ea->settings().max_iterations = 1;
    ea->settings().max_stall_iterations = 0;
    ea->settings().report_interval = 0;
    ea->push_back(seed.clone());
    repeat_probe_evaluations = 0;
    repeat_probe_repeats = 0;
    return ea;
}

} // namespace

TEST_CASE("a seed with a result set by hand is evaluated", "[oa][due][seed]") {
    // setResult() stores a raw result and leaves the seed due: the value is not trusted
    GRepeatProbe seed;
    seed.setResult(0, -1.);
    REQUIRE(seed.is_due_for_processing());
    auto const ea = oneIterationOn(seed);
    ea->optimize();
    CHECK(repeat_probe_evaluations == 6); // the seed and the five individuals made from it
    for(auto const &ind : *ea) {
        REQUIRE(ind->is_processed());
        CHECK(ind->rawFitness(0) >= 0.); // the sphere; -1 would be the value set by hand
    }
    CHECK(ea->bestGlobalFitness().raw >= 0.);
}

TEST_CASE("a seed marked processed with raw results only is refused", "[oa][due][seed]") {
    // markAsProcessedWith() takes results as they are; a raw result that has not been through the
    // evaluation policy would enter the run with a fitness no evaluation gave (here the minimum)
    GRepeatProbe seed;
    seed.markAsProcessedWith({Genome::GIndividualProcessingResult(-1.)});
    REQUIRE(seed.is_processed());
    auto const ea = oneIterationOn(seed);
    CHECK_THROWS_WITH(
        ea->optimize(),
        Catch::Matchers::ContainsSubstring("position 0 is marked as processed") &&
            Catch::Matchers::ContainsSubstring("has not been through the evaluation policy")
    );
    CHECK(repeat_probe_evaluations == 0);
}

TEST_CASE("an evaluated seed is taken as it is and not evaluated again", "[oa][due][seed]") {
    SECTION("evaluated with process()") {
        GRepeatProbe seed;
        seed.process();
        auto const ea = oneIterationOn(seed);
        ea->optimize();
        CHECK(repeat_probe_evaluations == 5); // only the individuals made from the seed
        CHECK(repeat_probe_repeats == 0);
        CHECK(ea->bestGlobalFitness().raw <= N_DIM * 9.);
        // The seed (every parameter at 3) is in the population and keeps the result of its own
        // evaluation, f = N_DIM * 9
        auto const seed_values = std::vector<double>(N_DIM, 3.);
        auto const kept = std::find_if(ea->begin(), ea->end(), [&](auto const &ind) {
            return ind->template parameterValues<double>() == seed_values;
        });
        REQUIRE(kept != ea->end());
        CHECK((*kept)->rawFitness(0) == N_DIM * 9.);
    }
    SECTION("its known raw result handed over with process(results)") {
        // A known solution whose value the user has: process(results) applies the evaluation
        // policy as an evaluation does, and the run keeps the value
        GRepeatProbe seed;
        seed.process({Genome::GIndividualProcessingResult(0.5)});
        auto const ea = oneIterationOn(seed);
        ea->optimize();
        CHECK(repeat_probe_evaluations == 5);
        CHECK(ea->bestGlobalFitness().raw <= 0.5);
    }
}

/******************************************************************************/
// A run that ends between two algorithms of a chain -- after the first one wrote its final
// checkpoint, before the second one starts -- is resumed from that checkpoint

namespace {

/** @brief An individual as the chain compares it: its parameters and its raw fitness */
using chain_member = std::tuple<std::vector<double>, double>;

/** @brief What the end of the EA of a chain shows, recorded by GChainEndMonitor */
struct GChainEnd {
    std::vector<chain_member> population; ///< The EA's population, sorted
    std::vector<chain_member> bests;      ///< The EA's best individuals (what the next one gets)
    std::uint64_t evaluations = 0;        ///< The evaluations of the job up to the EA's end
    std::uint32_t iteration = 0;          ///< The iteration the EA ended at
};

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the run calls a clone of the monitor
GChainEnd chain_end; ///< Written by GChainEndMonitor

/** @brief @param individuals Individuals @return Their parameters and raw fitness, sorted */
template <typename range_type>
std::vector<chain_member> chainMembers(range_type const &individuals) {
    std::vector<chain_member> members;
    members.reserve(individuals.size());
    for(auto const &ind : individuals) {
        members.emplace_back(ind->template parameterValues<double>(), ind->rawFitness(0));
    }
    std::ranges::sort(members);
    return members;
}

/** A pluggable monitor that records the end of the EA of a chain in chain_end */
class GChainEndMonitor final
  : public Gem::Common::GReflectiveInterfaceT<GChainEndMonitor, OA::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GChainEndMonitor";

private:
    void
    observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        if(when != Gem::Geneva::InfoMode::END or algorithm.algorithmMnemonic() != "ea") {
            return;
        }
        chain_end.population = chainMembers(algorithm);
        chain_end.bests = chainMembers(algorithm.getBestGlobalIndividuals<Genome::GGenome>());
        chain_end.evaluations = repeat_probe_evaluations;
        chain_end.iteration = algorithm.iteration();
    }
};

} // namespace

GEM_REGISTER_ARCHIVABLE(GChainEndMonitor) // NOLINT

TEST_CASE(
    "a chain resumed from the final checkpoint of its first algorithm goes on with the second",
    "[oa][goptimizer][resume]"
) {
    namespace Fs = std::filesystem;
    const Fs::path base =
        Gem::Common::Testing::processScratchPath("geneva-chain-final-checkpoint-test");
    Fs::remove_all(base);

    // One job of GOptimizer: the chain (EA, then Nelder-Mead, or Nelder-Mead alone), a seed or the
    // checkpoint to resume
    const auto run_job = [&](bool with_ea, std::string const &cp_file, auto &&check) {
        std::vector<std::string> args{"--consumer", "threads"};
        if(not cp_file.empty()) {
            args.insert(args.end(), {"--checkpoint", cp_file});
        }
        Gem::Common::Testing::GCommandLine command_line(std::move(args));
        Gem::Geneva::GOptimizationDescription geneva;
        Gem::Courtier::GLauncherT<Genome::GGenome> launcher(
            command_line.argc(),
            command_line.argv(),
            base / "GOptimizer.json"
        );
        return launcher.run(geneva, {.produce = [&] {
                                Gem::Geneva::GOptimizer go(geneva);
                                if(cp_file.empty()) {
                                    go.push_back(GRepeatProbe().clone());
                                }
                                go.registerMonitor(std::make_shared<GChainEndMonitor>());
                                if(with_ea) {
                                    auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
                                    ea->settings().population_size = 6;
                                    ea->settings().n_parents = 2;
                                    ea->settings().max_iterations = 3;
                                    ea->settings().max_stall_iterations = 0;
                                    // The monitor is called at the end of a run that reports
                                    ea->settings().report_interval = 1000;
                                    ea->settings().checkpoint_interval = 1;
                                    ea->settings().checkpoint_directory = base.string();
                                    ea->settings().checkpoint_base_name = "chain.cp";
                                    go.addAlgorithm(ea);
                                }
                                auto const nm = std::make_shared<OA::GNelderMead>();
                                nm->settings().n_simplices = 1;
                                nm->settings().max_iterations = 2;
                                nm->settings().max_stall_iterations = 0;
                                nm->settings().report_interval = 0;
                                go.addAlgorithm(nm);
                                repeat_probe_evaluations = 0;
                                check(go);
                                return 0;
                            }});
    };
    const auto runs = [](Gem::Geneva::GOptimizer &go) { REQUIRE_NOTHROW(go.optimize()); };

    // The run without a crash: the EA runs iterations 0 to 2 and writes its final checkpoint
    chain_end = {};
    REQUIRE(run_job(true, "", runs) == 0);
    GChainEnd const uninterrupted = chain_end;
    REQUIRE(uninterrupted.iteration == 3);
    REQUIRE(uninterrupted.evaluations > 0);
    Fs::path final_checkpoint;
    for(const auto &entry : Fs::directory_iterator(base)) {
        if(entry.path().filename().string().starts_with("checkpoint-ea-final-")) {
            final_checkpoint = entry.path();
        }
    }
    REQUIRE(not final_checkpoint.empty());

    // The crash after the final checkpoint: the same chain resumed from it. The EA had met its
    // halt criterion, so it runs no further iteration and evaluates nothing, and Nelder-Mead gets
    // what it would have got. Guards against the resumed EA running one more iteration first.
    chain_end = {};
    REQUIRE(run_job(true, final_checkpoint.string(), runs) == 0);
    CHECK(chain_end.evaluations == 0);
    CHECK(chain_end.iteration == uninterrupted.iteration);
    CHECK(chain_end.population == uninterrupted.population);
    CHECK(chain_end.bests == uninterrupted.bests);

    // Nelder-Mead alone cannot resume from the EA's checkpoint: a checkpoint is resumed by the
    // algorithm that wrote it, which stands first in the chain
    REQUIRE(run_job(false, final_checkpoint.string(), [](Gem::Geneva::GOptimizer &go) {
                CHECK_THROWS_WITH(
                    go.optimize(),
                    Catch::Matchers::ContainsSubstring(
                        "was not written by the first algorithm of the chain (nm)"
                    )
                );
            }) == 0);

    // A checkpoint file that is not there is named as the checkpoint, not as a data file
    const std::string missing = (base / "no-such-checkpoint.cp").string();
    REQUIRE(run_job(false, missing, [&](Gem::Geneva::GOptimizer &go) {
                CHECK_THROWS_WITH(
                    go.optimize(),
                    Catch::Matchers::ContainsSubstring("Cannot load the checkpoint file") &&
                        Catch::Matchers::ContainsSubstring("no-such-checkpoint.cp") &&
                        Catch::Matchers::ContainsSubstring("It does not exist")
                );
            }) == 0);

    Fs::remove_all(base);
}

/******************************************************************************/
namespace {
template <typename alg_type>
concept CallsInformationUpdate =
    requires(alg_type &alg) { alg.informationUpdate(Gem::Geneva::InfoMode::END); };
template <typename alg_type>
concept CallsCheckpoint = requires(const alg_type &alg) { alg.checkpoint(true); };
template <typename alg_type>
concept CallsAddCleanStoredBests =
    requires(alg_type &alg, Gem::Geneva::Genome::GGenomeFixedSizePriorityQueue &archive) {
        alg.addCleanStoredBests(archive);
    };
} // namespace

TEST_CASE("The calls of an algorithm's run loop are its own", "[oa]") {
    // A program or a monitor that ran the monitors or wrote a checkpoint out of turn would disturb
    // the run, so only the run loop calls them
    STATIC_REQUIRE_FALSE(CallsInformationUpdate<OA::GEvolutionaryAlgorithm>);
    STATIC_REQUIRE_FALSE(CallsCheckpoint<OA::GEvolutionaryAlgorithm>);
    STATIC_REQUIRE_FALSE(CallsAddCleanStoredBests<OA::GEvolutionaryAlgorithm>);
    STATIC_REQUIRE_FALSE(CallsInformationUpdate<OA::GOptimizationAlgorithmBase>);
}

/******************************************************************************/
namespace {
template <typename alg_type>
concept IndexesPopulation = requires(alg_type &alg) { alg.at(0); };
template <typename alg_type>
concept ResizesPopulation = requires(alg_type &alg) { alg.resize(1); };
template <typename alg_type>
concept CrossesPopulation = requires(alg_type &alg, alg_type &other) { alg.crossOver(other, 0); };
} // namespace

TEST_CASE(
    "An algorithm holds its population and a program only adds or drops individuals",
    "[oa]"
) {
    // The population is no container a program changes: an index, a resize or a cross-over of the
    // population from outside the run would look like results or disturb the run
    STATIC_REQUIRE_FALSE(IndexesPopulation<OA::GEvolutionaryAlgorithm>);
    STATIC_REQUIRE_FALSE(ResizesPopulation<OA::GEvolutionaryAlgorithm>);
    STATIC_REQUIRE_FALSE(CrossesPopulation<OA::GEvolutionaryAlgorithm>);
    // A monitor reads the individuals of an iteration
    STATIC_REQUIRE(std::ranges::range<const OA::GEvolutionaryAlgorithm>);

    const GSphereOA src;
    OA::GEvolutionaryAlgorithm ea;
    CHECK(ea.empty());
    ea.push_back(src.clone());
    ea.push_back(std::make_unique<GSphereOA>());
    CHECK(ea.size() == 2);
    CHECK(std::ranges::distance(std::as_const(ea)) == 2);
    CHECK_THROWS(ea.push_back(std::unique_ptr<Gem::Geneva::Genome::GGenome>{}));
    CHECK(ea.size() == 2);
    ea.clear();
    CHECK(ea.empty());
}

/******************************************************************************/

TEST_CASE(
    "The optimization of a program takes the GOptimizer alone or with the description",
    "[goptimizer]"
) {
    Gem::Geneva::GOptimizer go;
    Gem::Geneva::GOptimizationDescription const description;
    Gem::Geneva::GOptimizationCall alone = [](Gem::Geneva::GOptimizer &) { return 3; };
    Gem::Geneva::GOptimizationCall with_description =
        [&description](Gem::Geneva::GOptimizer &, const Gem::Geneva::GOptimizationDescription &d) {
            return &d == &description ? 4 : 5;
        };
    Gem::Geneva::GOptimizationCall const none;
    CHECK(alone(go, description) == 3);
    CHECK(with_description(go, description) == 4);
    CHECK_FALSE(none);
    CHECK(Gem::Geneva::OptimizationSteps{}.config_file == Gem::Geneva::GOPTIMIZER_CONFIG_FILE);
}

/******************************************************************************/

TEST_CASE("GOptimizer reports its monitors", "[oa][goptimizer]") {
    // The getters of GOptimizer's monitors follow registerMonitor() and resetMonitors().
    Gem::Geneva::GOptimizer go;
    CHECK_FALSE(go.hasMonitors());
    go.registerMonitor(std::make_shared<Gem::Geneva::GFitnessMonitor>());
    CHECK(go.hasMonitors());
    go.resetMonitors();
    CHECK_FALSE(go.hasMonitors());
}

/******************************************************************************/
// What the algorithms do in the situations a short run on a sphere does not reach: failed
// evaluations in the first iteration of a swarm, a growing population, and the halts by quality and
// by time

namespace {
/** @brief Fails the first @p n evaluations of one swarm neighborhood in the first iteration */
class GFirstIterationLosses : public Gem::Geneva::GFaultInjector {
public:
    GFirstIterationLosses(std::size_t neighborhood, std::size_t n)
      : neighborhood_(neighborhood)
      , n_(n) {
    }
    Fault evaluate(const Genome::GGenome &item, Gem::Hap::GRandomBase & /*gr*/) override {
        auto const *const traits = dynamic_cast<const OA::GSwarmAlgorithmPersonalityTraits *>(
            item.scratch().personalityRef().get()
        );
        if(traits && traits->neighborhood() == neighborhood_ && item.assignedIteration() == 0 &&
           n_failed_.fetch_add(1) < n_) {
            return Fault::FLAG_ERROR;
        }
        return Fault::NONE;
    }
    /** @return The evaluations that were made to fail */
    [[nodiscard]] std::size_t nFailed() const {
        return std::min(n_failed_.load(), n_);
    }

private:
    std::size_t neighborhood_;
    std::size_t n_;
    std::atomic<std::size_t> n_failed_{0};
};

/** The population sizes seen after each iteration, written by GPopulationSizeMonitor */
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the run calls a clone of the monitor
std::vector<std::size_t> population_sizes;

/** A pluggable monitor that records the population size after each iteration */
class GPopulationSizeMonitor final
  : public Gem::Common::GReflectiveInterfaceT<GPopulationSizeMonitor, OA::GMonitorBase> {
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GPopulationSizeMonitor";

private:
    void
    observe_(Gem::Geneva::InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        if(when == Gem::Geneva::InfoMode::ITERATION) {
            population_sizes.push_back(algorithm.size());
        }
    }
};
} // namespace

GEM_REGISTER_ARCHIVABLE(GPopulationSizeMonitor) // NOLINT

TEST_CASE("Swarm: members lost in the first iteration are drawn anew", "[flat][oa][faultinj]") {
    // Two of the four evaluations of neighborhood 1 fail in the first iteration; the particles are
    // drawn anew and stay in their neighborhood, so every later iteration starts with the nominal
    // topology. A red means that a failed first evaluation ends the run or breaks the topology.
    auto injector = std::make_unique<GFirstIterationLosses>(1, 2);
    auto const *const watch = injector.get();
    Gem::Geneva::GFaultInjectorRegistry::set(std::move(injector));

    auto const pop = std::make_unique<OA::GSwarmAlgorithm>();
    pop->settings().n_neighborhoods = 3;
    pop->settings().n_neighborhood_members = 4;
    pop->settings().max_iterations = 5;
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 100000;
    pop->settings().emit_termination_reason = false;
    pop->push_back(GSphereOA().clone());
    CHECK_NOTHROW(pop->optimize());
    const std::size_t n_failed = watch->nFailed(); // read before clearing: the registry owns it
    Gem::Geneva::GFaultInjectorRegistry::clear();

    CHECK(n_failed == 2); // the case was really met
    CHECK(pop->size() == 12);
    for(std::size_t n = 0; n < 3; ++n) {
        CAPTURE(n);
        CHECK(pop->currentNNeighborhoodMembers(n) == 4);
    }
    auto best = pop->getBestGlobalIndividual<GSphereOA>();
    REQUIRE(best);
    CHECK(std::isfinite(best->rawFitness(0)));
}

/******************************************************************************/

TEST_CASE("EA: a growth rate grows the population each iteration up to its maximum", "[flat][oa]") {
    // growth_rate adds that many children per iteration (from the second on) while the grown
    // population stays within max_population_size; the setting population_size follows, so that a
    // run resumed from a checkpoint has the grown population. A red means that the population does not
    // grow, grows beyond its maximum, or that the setting does not follow.
    population_sizes.clear();
    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->settings().population_size = 6;
    pop->settings().n_parents = 2;
    pop->settings().growth_rate = 2;
    pop->settings().max_population_size = 11;
    pop->settings().max_iterations = 6;
    pop->settings().max_stall_iterations = 0;
    pop->settings().report_interval = 1;
    pop->registerMonitor(std::make_shared<GPopulationSizeMonitor>());
    pop->push_back(GSphereOA().clone());
    pop->setAdaptionConfig(GSphereOA().testAdaptionConfig());
    REQUIRE_NOTHROW(pop->optimize());

    CHECK(population_sizes == std::vector<std::size_t>{6, 8, 10, 10, 10, 10});
    CHECK(pop->settings().population_size == 10);
    CHECK(pop->size() == 10);
}

/******************************************************************************/

TEST_CASE("A run ends at its quality threshold and says so", "[flat][oa]") {
    // With a quality threshold and no other limit within reach, the run ends in the iteration whose
    // best reaches the threshold, and emit_termination_reason names the reason. A red means that the
    // threshold does not end a run or that the run does not say why it ended.
    auto const log = std::make_shared<GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->settings().population_size = 18;
    pop->settings().n_parents = 6;
    pop->settings().max_iterations = 100000;
    pop->settings().max_stall_iterations = 0;
    pop->settings().quality_threshold = 1.;
    pop->settings().report_interval = 100000;
    pop->settings().emit_termination_reason = true;
    pop->push_back(GSphereOA().clone());
    pop->setAdaptionConfig(GSphereOA().testAdaptionConfig());
    pop->optimize();
    GEM_LOGGER.resetLogTargets();

    CHECK(pop->bestGlobalFitness().raw <= 1.);
    CHECK(pop->iteration() < 100000);
    CHECK(log->messagesWith({"has reached the threshold 1\n"}).size() == 1);
}

/******************************************************************************/

TEST_CASE("A run says in full why it ended", "[flat][oa]") {
    // The text of three criteria, word for word. A red means that a
    // part of a reason is missing, or that it names another value than the one that ended the run.
    auto const run = [](auto const &limit) {
        auto const log = std::make_shared<GCapturedLog>();
        GEM_LOGGER.addLogTarget(log);
        OA::GEvolutionaryAlgorithm pop;
        pop.settings().population_size = 6;
        pop.settings().n_parents = 2;
        pop.settings().max_iterations = 100000;
        pop.settings().max_stall_iterations = 0;
        pop.settings().report_interval = 100000;
        limit(pop.settings());
        pop.push_back(GSphereOA().clone());
        pop.setAdaptionConfig(GSphereOA().testAdaptionConfig());
        pop.optimize();
        GEM_LOGGER.resetLogTargets();
        // The value the text of the quality threshold names
        return std::pair{
            log->messagesWith({"Terminating optimization run because"}),
            std::format("{:g}", pop.bestGlobalFitness().raw)
        };
    };

    auto const [quality, best] = run([](auto &s) { s.quality_threshold = 1.e10; });
    REQUIRE(quality.size() == 1);
    CHECK(quality.front().contains(
        "Terminating optimization run because the best value " + best +
        " has reached the threshold 1e+10\n"
    ));

    auto const stalls = run([](auto &s) { s.max_stall_iterations = 2; }).first;
    REQUIRE(stalls.size() == 1);
    CHECK(stalls.front().contains(
        "Terminating optimization run because nothing better was found for 2 iteration(s)\n"
    ));

    // 6 evaluations in the first iteration, 4 in every later one
    auto const evaluations = run([](auto &s) { s.max_evaluations = 12; }).first;
    REQUIRE(evaluations.size() == 1);
    CHECK(evaluations.front().contains(
        "Terminating optimization run because the next iteration's 4 evaluations "
        "would exceed the limit of 12 evaluations (10 used)\n"
    ));

    // Nothing is logged if the settings do not ask for it
    CHECK(run([](auto &s) {
              s.max_evaluations = 12;
              s.emit_termination_reason = false;
          }).first.empty());
}

/******************************************************************************/

TEST_CASE("A run ends after its maximum duration and says so", "[flat][oa]") {
    // With max_duration of one second and no other limit within reach, the run ends after that
    // second (and not much later), and emit_termination_reason names the reason. A red means that a
    // run with a time limit does not end in time.
    auto const log = std::make_shared<GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    auto const pop = std::make_unique<OA::GEvolutionaryAlgorithm>();
    pop->settings().population_size = 6;
    pop->settings().n_parents = 2;
    pop->settings().max_iterations = std::numeric_limits<std::uint32_t>::max();
    pop->settings().max_stall_iterations = 0;
    pop->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::seconds(1)};
    pop->settings().report_interval = 100000;
    pop->settings().emit_termination_reason = true;
    pop->push_back(GSphereOA().clone());
    pop->setAdaptionConfig(GSphereOA().testAdaptionConfig());
    auto const start = std::chrono::steady_clock::now();
    pop->optimize();
    auto const elapsed = std::chrono::steady_clock::now() - start;
    GEM_LOGGER.resetLogTargets();

    CHECK(elapsed >= std::chrono::seconds(1));
    CHECK(elapsed < std::chrono::seconds(30));
    CHECK(log->messagesWith({"the time limit of 1 s has passed"}).size() == 1);
}

/******************************************************************************/

TEST_CASE(
    "A parameter-scan specification is read into its index bounds and step count",
    "[flat][oa][ps]"
) {
    // Each fragment gives the index, the lower and upper bound and the number of steps (100 when
    // left out); a boolean gives the index and, optionally, the steps. A simple scan discards the
    // explicit fragments beside it with a warning. A red means that a bound, a sign or a step count
    // lands in the wrong field.
    Genome::ScanSpecs const specs =
        Genome::parseScanSpecs("d(0, -10.3, 12.8, 100), i(1, 0, 5, 20), f(2, -2, 10), b(3)");
    REQUIRE(specs.d.size() == 1);
    CHECK(specs.d[0].index == 0);
    CHECK(specs.d[0].lower_boundary == -10.3);
    CHECK(specs.d[0].upper_boundary == 12.8);
    CHECK(specs.d[0].n_steps == 100);
    REQUIRE(specs.i.size() == 1);
    CHECK(specs.i[0].index == 1);
    CHECK(specs.i[0].lower_boundary == 0);
    CHECK(specs.i[0].upper_boundary == 5);
    CHECK(specs.i[0].n_steps == 20);
    REQUIRE(specs.f.size() == 1);
    CHECK(specs.f[0].index == 2);
    CHECK(specs.f[0].lower_boundary == -2.F);
    CHECK(specs.f[0].upper_boundary == 10.F);
    CHECK(specs.f[0].n_steps == 100);
    REQUIRE(specs.b.size() == 1);
    CHECK(specs.b[0].index == 3);
    CHECK_FALSE(specs.simple_scan_items.has_value());

    auto const log = std::make_shared<GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Genome::ScanSpecs const simple = Genome::parseScanSpecs("s(50), d(0, -1., 1., 10)");
    GEM_LOGGER.resetLogTargets();
    CHECK(simple.simple_scan_items == 50);
    CHECK(simple.d.empty());
    CHECK(log->messagesWith({"The explicit components will be discarded"}).size() == 1);
}
