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
 * Every registered algorithm on problems that are hard for its arithmetic: a value with strong noise,
 * plateaus with jumps, and single values that are NaN or infinite, minimized and maximized, over ranges
 * that hold only a few numbers of their type, over huge ones and without bounds, in double and float;
 * and with the limits of the types as bounds and as start values. A newly registered algorithm enters by
 * being registered. Nothing is said about how good the result is. What holds for every run:
 *
 *   1. It ends within CASE_LIMIT, without a crash and without an exception. It may end early
 *      (earlyEnd()) only if an evaluation gave NaN, which counts as a failed evaluation.
 *   2. Every parameter value evaluate() reads is finite and within its bounds.
 *   3. The best individual reported was evaluated, with the fitness it reports, and no evaluation gave
 *      a better one. Two algorithms promise less, see bestOfAllPromised(): of them the best is only
 *      asked not to be worse than the start. A run whose evaluations all gave NaN reports no best.
 *
 * The problems are drawn from a seeded engine; the random numbers of the algorithms cannot be repeated.
 * A failure therefore prints the whole case, the problem as the C++ text of a StressProblem, which
 * becomes a fixed case as it is. G_STRESS_ROUNDS=<n> in the environment sets how many problems are drawn
 * for each kind of value, range and type (default 5).
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "GRandomInputs.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/concurrency/GCompletionLatch.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "geneva/oa/GOAFactoryT.hpp"

namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Geneva::MaxMode;
using Gem::Geneva::Tests::chance;
using Gem::Geneva::Tests::engine_type;
using Gem::Geneva::Tests::propertySeed;
using Gem::Geneva::Tests::randomFpBounds;
using Gem::Geneva::Tests::uniform;
using Gem::Geneva::Tests::uniformInt;

namespace {

using point_type = std::vector<double>;

/// The iterations of a run
constexpr std::uint32_t ITERATIONS = 25;
/// The time after which a run counts as hanging; it takes a few milliseconds
constexpr std::chrono::seconds CASE_LIMIT{30};

/******************************************************************************/
/** The type of a parameter; the parameters of a problem stand in this order */
enum class NumberType : std::uint8_t {
    DOUBLE,
    FLOAT,
    INT32
};

/** What makes the value of a problem hard */
enum class Landscape : std::uint8_t {
    NOISE,     ///< a bowl, and at every evaluation a random number added
    PLATEAUS,  ///< a bowl cut into steps, and a jump half-way along the first parameter
    NON_FINITE ///< a bowl that is NaN or infinite at single points
};

/** One parameter of a problem */
struct StressParameter {
    NumberType type = NumberType::DOUBLE;
    bool bounded = true; ///< Whether the range is a bound, or else only the init range
    double lower = 0.;
    double upper = 1.;
    double start = 0.;
};

/** A whole problem: with it and the name of the algorithm a run is described */
struct StressProblem {
    Landscape landscape = Landscape::NOISE;
    MaxMode max_mode = MaxMode::MINIMIZE;
    std::vector<StressParameter> parameters;
    double noise = 0.;           ///< NOISE: the largest number added or subtracted
    double steps = 1.;           ///< PLATEAUS: the steps per unit of the bowl (0: a constant)
    double jump = 0.;            ///< PLATEAUS: the height of the jump
    double nan_share = 0.;       ///< NON_FINITE: the share of the points with the value NaN
    double plus_inf_share = 0.;  ///< NON_FINITE: the share of the points with the value infinity
    double minus_inf_share = 0.; ///< NON_FINITE: the share of the points with -infinity
    std::uint64_t salt = 0;      ///< NOISE, NON_FINITE: chooses the noise and the points
};

/** One call of evaluate() */
struct Evaluation {
    point_type x;
    double f = 0.;
};

/******************************************************************************/
/** @brief A number as a C++ literal that reads back as itself @param x The number @return The text */
std::string literal(double x) {
    std::string const text = std::format("{}", x);
    return text.find_first_of(".en") == std::string::npos ? text + "." : text;
}

/**
 * @brief A problem as the C++ text that makes it, in lines that Catch2 does not wrap
 * @param p The problem @return The text
 */
std::string describe(StressProblem const &p) {
    constexpr std::array<std::string_view, 3> TYPES{"DOUBLE", "FLOAT", "INT32"};
    constexpr std::array<std::string_view, 3> LANDSCAPES{"NOISE", "PLATEAUS", "NON_FINITE"};
    std::string text = std::format(
        "{{.landscape = Landscape::{},\n .max_mode = MaxMode::{},\n .parameters = {{\n",
        LANDSCAPES.at(static_cast<std::size_t>(p.landscape)),
        p.max_mode == MaxMode::MAXIMIZE ? "MAXIMIZE" : "MINIMIZE"
    );
    for(auto const &par : p.parameters) {
        text += std::format(
            "  {{.type = NumberType::{}, .bounded = {},\n   .lower = {},\n   .upper = {},\n"
            "   .start = {}}},\n",
            TYPES.at(static_cast<std::size_t>(par.type)),
            par.bounded,
            literal(par.lower),
            literal(par.upper),
            literal(par.start)
        );
    }
    text += " },\n";
    for(auto const &[name, value] :
        {std::pair{"noise", p.noise},
         {"steps", p.steps},
         {"jump", p.jump},
         {"nan_share", p.nan_share},
         {"plus_inf_share", p.plus_inf_share},
         {"minus_inf_share", p.minus_inf_share}}) {
        text += std::format(" .{} = {},\n", name, literal(value));
    }
    return text + std::format(" .salt = {}U}},", p.salt);
}

/******************************************************************************/
/**
 * The function of a problem and the record of its evaluations, shared by all copies of an individual.
 * evaluate() runs in several threads at once; the record is read after the run.
 */
class GEvaluationRecorder {
public:
    explicit GEvaluationRecorder(StressProblem problem)
      : problem_(std::move(problem))
      , noise_engine_(problem_.salt) { /* nothing */
    }

    /** @brief Evaluates a point and records it @param x The point @return Its value */
    double evaluate(point_type const &x) {
        std::scoped_lock const lock(mutex_);
        double const f = value_(x);
        evaluations_.push_back({.x = x, .f = f});
        return f;
    }

    /**
     * @brief Records an exception met while evaluate() read its parameters. The algorithm sees only
     * a failed evaluation, which it may repair, so that the run alone would not show it.
     * @param what What the exception says
     */
    void noteException(std::string const &what) {
        std::scoped_lock const lock(mutex_);
        exceptions_.push_back(what);
    }

    /** @return The evaluations, in their order; not while a run goes on */
    [[nodiscard]] std::vector<Evaluation> const &evaluations() const {
        return evaluations_;
    }
    /** @return What the exceptions noted say; not while a run goes on */
    [[nodiscard]] std::vector<std::string> const &exceptions() const {
        return exceptions_;
    }

private:
    /** @brief The value of the problem @param x The point @return Its value */
    double value_(point_type const &x) {
        // The bowl, each parameter in units of its range: 0 at 0.3
        double bowl = 0.;
        double first = 0.;
        for(std::size_t j = 0; j < x.size(); ++j) {
            auto const &p = problem_.parameters.at(j);
            double const width = p.upper - p.lower;
            double const u = width > 0. ? (x[j] - p.lower) / width : 0.;
            first = j == 0 ? u : first;
            bowl += (u - 0.3) * (u - 0.3);
        }
        double const sign = problem_.max_mode == MaxMode::MAXIMIZE ? -1. : 1.;
        switch(problem_.landscape) {
        case Landscape::NOISE:
            return sign * (bowl + (problem_.noise * uniform(noise_engine_, -1., 1.)));
        case Landscape::PLATEAUS: {
            double const plateau =
                problem_.steps > 0. ? std::floor(bowl * problem_.steps) / problem_.steps : 0.;
            return sign * (plateau + (first > 0.5 ? problem_.jump : 0.));
        }
        case Landscape::NON_FINITE:
            break;
        }
        // A number in [0, 1) that belongs to the point decides what the value is
        std::uint64_t hash = problem_.salt;
        for(double const v : x) {
            hash = (hash ^ std::bit_cast<std::uint64_t>(v)) * 0x9E3779B97F4A7C15U;
            hash ^= hash >> 32U;
        }
        double const share = std::ldexp(static_cast<double>(hash >> 11U), -53);
        if(share < problem_.nan_share) {
            return std::numeric_limits<double>::quiet_NaN();
        }
        if(share < problem_.nan_share + problem_.plus_inf_share) {
            return std::numeric_limits<double>::infinity();
        }
        if(share < problem_.nan_share + problem_.plus_inf_share + problem_.minus_inf_share) {
            return -std::numeric_limits<double>::infinity();
        }
        return sign * bowl;
    }

    StressProblem problem_;
    engine_type noise_engine_;
    std::vector<Evaluation> evaluations_;
    std::vector<std::string> exceptions_;
    std::mutex mutex_; ///< Guards all of the above
};

/******************************************************************************/
/** A StressProblem as an individual */
class GStressIndividual final : public Genome::GGenomeT<GStressIndividual> {
public:
    using genome_only =
        void; // the recorder is not part of a checkpoint or of the wire in this test
    static constexpr std::string_view class_name = "GStressIndividual";

    GStressIndividual() = default;
    GStressIndividual(StressProblem const &problem, std::shared_ptr<GEvaluationRecorder> recorder)
      : recorder_(std::move(recorder)) {
        Genome::GGenomeBuilder builder;
        for(auto const &p : problem.parameters) {
            switch(p.type) {
            case NumberType::DOUBLE:
                add_<double>(builder, p);
                break;
            case NumberType::FLOAT:
                add_<float>(builder, p);
                break;
            case NumberType::INT32:
                add_<std::int32_t>(builder, p);
                break;
            }
        }
        this->setGenome(builder.build());
        this->settings().max_mode = problem.max_mode;
    }

    /** @return The values of all parameters: the double ones, the float ones, the integer ones */
    [[nodiscard]] point_type values() const {
        point_type x = this->fpParameterValues();
        if(this->countParameters<std::int32_t>() > 0) {
            x.append_range(this->parameterValues<std::int32_t>());
        }
        return x;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        point_type x;
        try {
            x = this->values();
        }
        catch(std::exception const &e) {
            recorder_->noteException(e.what());
            throw;
        }
        return {recorder_->evaluate(x)};
    }

private:
    /** @brief Adds a parameter @param builder The builder @param p The parameter */
    template <typename T>
    static void add_(Genome::GGenomeBuilder &builder, StressParameter const &p) {
        auto const lower = static_cast<T>(p.lower);
        auto const upper = static_cast<T>(p.upper);
        auto const start = static_cast<T>(p.start);
        if(p.bounded) {
            builder.add<T>(Genome::Bounds<T>{lower, upper}).init(start);
        }
        else {
            builder.add<T>(Genome::Unbounded<T>{.init_range = {lower, upper}}).init(start);
        }
    }

    std::shared_ptr<GEvaluationRecorder> recorder_;
};

/******************************************************************************/
/**
 * @brief The settings an algorithm runs with: small populations, and no file for the error estimate. An
 * algorithm not named here runs with its defaults.
 * @param mnemonic The algorithm @return The text of its settings file
 */
std::string settingsOf(std::string const &mnemonic) {
    static const std::map<std::string, std::string> SETTINGS{
        {"acor", R"({"archive_size": {"value": 8}, "n_ants": {"value": 4}})"},
        {"ea", R"({"population": {"size": {"value": 8}, "n_parents": {"value": 2}}})"},
        {"errors", R"({"result_file": {"value": null}})"},
        {"ps", R"({"population": {"size": {"value": 10}}})"},
        {"spso2011", R"({"swarm_size": {"value": 8}})"},
        {"swarm", R"({"neighborhoods": {"count": {"value": 2}, "members": {"value": 4}}})"},
    };
    auto const found = SETTINGS.find(mnemonic);
    return found == SETTINGS.end() ? "{}" : found->second;
}

/**
 * @brief Whether the best individual of an algorithm is the best of everything it evaluated. The error
 * estimation hands on the best it was given, and its probes are not among the bests (class
 * documentation). The gradient descent offers its starting points and their difference quotients to
 * the bests, but not the trial steps of its line search.
 * @param mnemonic The algorithm @return Whether it promises that
 */
bool bestOfAllPromised(std::string const &mnemonic) {
    return mnemonic != "errors" and mnemonic != "cgd";
}

using algorithm_factory = OA::GOAFactoryT<OA::GOptimizationAlgorithmBase>;

/** @brief The factories of all registered algorithms @return They */
std::vector<std::shared_ptr<algorithm_factory>> allFactories() {
    std::vector<std::shared_ptr<algorithm_factory>> factories;
    for(auto const &provider : Gem::Geneva::oaFactoryStore()->values()) {
        factories.push_back(std::dynamic_pointer_cast<algorithm_factory>(provider));
        REQUIRE(factories.back());
    }
    REQUIRE(factories.size() >= 10);
    return factories;
}

/** @brief The factory of an algorithm @param mnemonic Its name @return The factory */
std::shared_ptr<algorithm_factory> factoryOf(std::string const &mnemonic) {
    auto const factories = allFactories();
    auto const found = std::ranges::find(factories, mnemonic, &algorithm_factory::mnemonic);
    REQUIRE(found != factories.end());
    return *found;
}

/** @brief A fresh algorithm with the settings of this test @param factory Its factory @return It */
std::shared_ptr<OA::GOptimizationAlgorithmBase> makeAlgorithm(algorithm_factory &factory) {
    const std::filesystem::path file = factory.mnemonic() + ".json"; // in the scratch directory
    if(not std::filesystem::exists(file)) {
        std::ofstream(file) << settingsOf(factory.mnemonic());
    }
    auto algorithm = factory.provideWith({{"settings", file}});
    auto &settings = algorithm->settings();
    settings.max_iterations = ITERATIONS;
    settings.max_stall_iterations = 0;
    settings.n_adaption_threads = 2;
    settings.report_interval = 0;
    settings.emit_termination_reason = false;
    return algorithm;
}

/******************************************************************************/
/** @brief Whether a point keeps to what a problem allows @param p The problem @param x The point */
bool allowed(StressProblem const &p, point_type const &x) {
    bool ok = x.size() == p.parameters.size();
    for(std::size_t j = 0; ok and j < x.size(); ++j) {
        auto const &par = p.parameters[j];
        ok = std::isfinite(x[j]);
        if(par.bounded) {
            // A floating-point range excludes its upper end, unless both ends are one number
            bool const below = par.type == NumberType::INT32 or par.lower == par.upper
                                 ? x[j] <= par.upper
                                 : x[j] < par.upper;
            ok = ok and x[j] >= par.lower and below;
        }
    }
    return ok;
}

/** @brief An evaluation as a text @param e The evaluation @return The text */
std::string describe(Evaluation const &e) {
    return std::format("f({}) = {}", e.x, e.f);
}

/** @brief Appends what is wrong with the best individual of a run (point 3 above) */
void checkBest(
    OA::GOptimizationAlgorithmBase const &algorithm,
    StressProblem const &problem,
    point_type const &start,
    std::vector<Evaluation> const &evaluations,
    std::vector<std::string> &failures
) {
    auto const has_value = [](Evaluation const &e) { return not std::isnan(e.f); };
    bool const any = std::ranges::any_of(evaluations, has_value);
    std::unique_ptr<GStressIndividual> best;
    try {
        best = algorithm.getBestGlobalIndividual<GStressIndividual>();
    }
    catch(std::exception const &e) {
        if(any) {
            failures.push_back(std::string("no best individual: ") + e.what());
        }
        return;
    }
    Evaluation const reported{.x = best->values(), .f = best->rawFitness(0)};
    if(std::ranges::none_of(evaluations, [&](Evaluation const &e) {
           return e.x == reported.x and e.f == reported.f;
       })) {
        failures.push_back("the best was never evaluated so: " + describe(reported));
    }
    // The first evaluation of the start: a later one of the same point may give another value
    auto const at_start = std::ranges::find(evaluations, start, &Evaluation::x);
    double const sign = problem.max_mode == MaxMode::MAXIMIZE ? -1. : 1.;
    for(auto e = evaluations.begin(); e != evaluations.end(); ++e) {
        if((bestOfAllPromised(algorithm.algorithmMnemonic()) or e == at_start) and has_value(*e) and
           sign * e->f < sign * reported.f) {
            failures.push_back(
                std::format(
                    "the best reported is {}, but evaluation {} of {} gave {}{}",
                    describe(reported),
                    e - evaluations.begin(),
                    evaluations.size(),
                    describe(*e),
                    e == at_start ? " at the start" : ""
                )
            );
            break;
        }
    }
}

/**
 * @brief Runs an algorithm on a problem and checks what must hold (the points 1 to 3 above). A run that
 * hangs ends the program, after a message that states the case.
 * @param factory The factory of the algorithm @param problem The problem
 * @return What did not hold, empty if everything did
 */
std::vector<std::string> failuresOf(algorithm_factory &factory, StressProblem const &problem) {
    auto const recorder = std::make_shared<GEvaluationRecorder>(problem);
    auto const algorithm = makeAlgorithm(factory);
    std::vector<std::string> failures;
    point_type start;
    try {
        auto individual = std::make_unique<GStressIndividual>(problem, recorder);
        start = individual->values();
        algorithm->push_back(std::move(individual));
    }
    catch(std::exception const &e) {
        return {std::string("the problem was refused: ") + e.what()};
    }

    auto const ended = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    {
        const std::jthread watchdog([&problem, &factory, ended] {
            if(not ended->wait_for(CASE_LIMIT)) {
                std::cerr << "The algorithm " << factory.mnemonic() << " hangs on\n"
                          << describe(problem) << '\n'
                          << std::flush;
                std::abort();
            }
        });
        try {
            algorithm->optimize();
        }
        catch(std::exception const &e) {
            failures.push_back(std::string("optimize() threw: ") + e.what());
        }
        ended->count_down();
    }

    if(not recorder->exceptions().empty()) {
        failures.push_back(
            std::format(
                "evaluate() could not read its parameters, {} times: {}",
                recorder->exceptions().size(),
                recorder->exceptions().front()
            )
        );
    }
    auto const &evaluations = recorder->evaluations();
    auto const is_allowed = [&](Evaluation const &e) { return allowed(problem, e.x); };
    if(auto const bad = std::ranges::find_if_not(evaluations, is_allowed);
       bad != evaluations.end()) {
        failures.push_back(
            std::format(
                "{} of {} points evaluated are not finite or outside their bounds, the first: {}",
                evaluations.size() - std::ranges::count_if(evaluations, is_allowed),
                evaluations.size(),
                describe(*bad)
            )
        );
    }
    if(algorithm->earlyEnd() and
       std::ranges::none_of(evaluations, [](Evaluation const &e) { return std::isnan(e.f); })) {
        failures.push_back("the run ended early without a NaN: " + *algorithm->earlyEnd());
    }
    if(failures.empty()) {
        checkBest(*algorithm, problem, start, evaluations, failures);
    }
    return failures;
}

/******************************************************************************/
/**
 * @brief Whether a case meets a defect that is known and not repaired yet. Such a case is not run with
 * the others; the test case "a known defect is still there" holds one of each kind and turns red when
 * the defect is repaired. The repair then removes it there and here.
 * @param mnemonic The algorithm @param problem The problem @return Whether the case is left out
 */
bool meetsKnownDefect(std::string const &mnemonic, StressProblem const &problem) {
    // The start as the algorithms see it: in widths of its range from the centre, a bounded one in
    // [-0.5, 0.5). The integer parameters have none and come last.
    auto const starts = GStressIndividual(problem, nullptr).internalFpValues();
    for(std::size_t j = 0; j < starts.size(); ++j) {
        auto const &p = problem.parameters[j];
        double const u = starts[j];
        bool const is_double = p.type == NumberType::DOUBLE;
        if(p.bounded) {
            // "error estimate leaves the range": the probe at the farther end of the range, reached
            // where the value does not curve, is rounded to a point behind that end
            double const last = std::nextafter(0.5, 0.);
            double const probe = last - u >= u + 0.5 ? u + (last - u) : u - (u + 0.5);
            if(mnemonic == "errors" and is_double and (probe < -0.5 or probe > last)) {
                return true;
            }
            continue;
        }
        // "sep-CMA-ES diverges far from the init range"
        if(mnemonic == "sepcma" and std::abs(u) > 1e15) {
            return true;
        }
        // "a step beyond the largest number"
        double const largest = is_double ? std::numeric_limits<double>::max()
                                         : static_cast<double>(std::numeric_limits<float>::max());
        if(std::abs(p.start) > largest / 2. and
           (mnemonic == "ea" or (is_double and (mnemonic == "nm" or mnemonic == "swarm")))) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Runs every registered algorithm on every problem, minimized and maximized, and reports each
 * case that fails with its whole description and what was logged
 * @param problems The problems
 */
void runAll(std::vector<StressProblem> const &problems) {
    const Gem::Common::Testing::GScratchDirectory scratch("geneva-stress");
    for(auto const &factory : allFactories()) {
        for(StressProblem problem : problems) {
            if(meetsKnownDefect(factory->mnemonic(), problem)) {
                continue;
            }
            for(MaxMode const mode : {MaxMode::MINIMIZE, MaxMode::MAXIMIZE}) {
                problem.max_mode = mode;
                auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
                GEM_LOGGER.addLogTarget(log);
                const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
                // Said beforehand, so that the report of a crash states the case as well
                INFO(
                    "algorithm " << factory->mnemonic() << ", settings file "
                                 << settingsOf(factory->mnemonic()) << '\n'
                                 << describe(problem)
                );
                auto const failures = failuresOf(*factory, problem);
                if(failures.empty()) {
                    CHECK(failures.empty()); // counts the case
                    continue;
                }
                for(auto const &failure : failures) {
                    UNSCOPED_INFO("- " << failure);
                }
                for(auto const &message : log->messages()) {
                    UNSCOPED_INFO("log: " << message);
                }
                FAIL_CHECK("the run broke what must hold for every algorithm");
            }
        }
    }
}

/******************************************************************************/
/** The kinds of range that are drawn */
enum class RangeKind : std::uint8_t {
    FEW_VALUES, ///< 1 to 128 neighbouring numbers of the type
    HUGE_WIDTH, ///< ends of up to a tenth of the largest number
    UNBOUNDED   ///< no bounds; the start may lie far outside the init range
};

/** @brief A random parameter of type T @param engine The engine @param kind Its range @return It */
template <typename T>
StressParameter randomParameter(engine_type &engine, RangeKind kind) {
    using limits = std::numeric_limits<T>;
    auto const magnitude = [&engine](double lo, double hi) {
        return static_cast<T>(std::pow(10., uniform(engine, lo, hi)));
    };
    auto const type = std::is_same_v<T, double> ? NumberType::DOUBLE : NumberType::FLOAT;
    T lower = 0;
    T upper = 1;
    T start = 0;
    switch(kind) {
    case RangeKind::FEW_VALUES: {
        lower = magnitude(0., 6.) * (chance(engine, 0.5) ? T(1) : T(-1));
        auto const n = static_cast<int>(std::exp2(uniform(engine, 0., 7.)));
        int const at = uniformInt(engine, 0, n - 1);
        upper = lower;
        start = lower;
        for(int i = 0; i < n; ++i) {
            upper = std::nextafter(upper, limits::max());
            start = i < at ? upper : start;
        }
        break;
    }
    case RangeKind::HUGE_WIDTH: {
        double const largest = limits::max_exponent10 - 1;
        lower = -magnitude(largest / 3., largest);
        upper = magnitude(largest / 3., largest);
        start = std::lerp(lower, upper, static_cast<T>(uniform(engine, 0., 1.)));
        start = chance(engine, 0.2) ? lower : std::min(start, std::nextafter(upper, lower));
        break;
    }
    case RangeKind::UNBOUNDED:
        std::tie(lower, upper) = randomFpBounds<T>(engine);
        start = chance(engine, 0.3) ? magnitude(6., limits::max_exponent10 / 2.)
                                    : std::lerp(lower, upper, T(0.7));
        break;
    }
    return {
        .type = type,
        .bounded = kind != RangeKind::UNBOUNDED,
        .lower = lower,
        .upper = upper,
        .start = start
    };
}

/**
 * @brief A random problem of one to four parameters
 * @param engine The engine @param landscape What makes its value hard
 * @param kind The ranges of its parameters @param type The type of its parameters
 * @return The problem
 */
StressProblem
randomProblem(engine_type &engine, Landscape landscape, RangeKind kind, NumberType type) {
    StressProblem p{.landscape = landscape};
    auto const n = uniformInt<std::size_t>(engine, 1, 4);
    for(std::size_t j = 0; j < n; ++j) {
        p.parameters.push_back(
            type == NumberType::DOUBLE ? randomParameter<double>(engine, kind)
                                       : randomParameter<float>(engine, kind)
        );
    }
    p.salt = engine();
    switch(landscape) {
    case Landscape::NOISE:
        p.noise = std::pow(10., uniform(engine, -1., 2.));
        break;
    case Landscape::PLATEAUS:
        p.steps = chance(engine, 0.1) ? 0. : std::pow(10., uniform(engine, -1., 3.));
        p.jump = std::pow(10., uniform(engine, -3., 6.)) * (chance(engine, 0.5) ? 1. : -1.);
        break;
    case Landscape::NON_FINITE:
        for(double *const share : {&p.nan_share, &p.plus_inf_share, &p.minus_inf_share}) {
            *share = chance(engine, 0.5) ? uniform(engine, 0.01, 0.1) : 0.;
        }
        break;
    }
    return p;
}

/******************************************************************************/
/**
 * @brief Problems of one parameter with the limits of a floating-point type as bounds and starts
 * @return The problems, each a bowl without noise
 */
template <typename T>
std::vector<StressProblem> floatingPointLimits() {
    using limits = std::numeric_limits<T>;
    constexpr auto TYPE = std::is_same_v<T, double> ? NumberType::DOUBLE : NumberType::FLOAT;
    constexpr T MAX = limits::max();
    constexpr T MIN = limits::min();
    constexpr T DENORM = limits::denorm_min();
    std::vector<StressProblem> problems;
    auto const add = [&problems](bool bounded, T lower, T upper, T start) {
        problems.push_back(
            {.parameters = {
                 {.type = TYPE, .bounded = bounded, .lower = lower, .upper = upper, .start = start}
             }}
        );
    };
    std::vector<std::pair<T, T>> const ranges{
        {T(0), MAX},
        {limits::lowest(), T(0)},
        {-MAX / 2, MAX / 2},
        {std::nextafter(MAX / 2, T(0)), MAX / 2},
        {T(0), MIN},
        {MIN, 2 * MIN},
        {DENORM, MIN},
        {T(0), DENORM},
        {-DENORM, DENORM},
    };
    for(auto const &[lower, upper] : ranges) {
        T const largest = std::nextafter(upper, lower);
        add(true, lower, upper, lower);
        if(largest != lower) {
            add(true, lower, upper, largest);
        }
    }
    for(T const start : {MAX, MAX / 2, limits::lowest(), MIN, DENORM}) {
        add(false, T(-1), T(1), start);
    }
    return problems;
}

/**
 * @brief Problems with the limits of int32 as bounds and starts, beside a double, which the
 * algorithms that move only floating-point parameters need
 * @return The problems, each a bowl without noise
 */
std::vector<StressProblem> integerLimits() {
    constexpr double MIN = std::numeric_limits<std::int32_t>::min();
    constexpr double MAX = std::numeric_limits<std::int32_t>::max();
    std::vector<StressProblem> problems;
    for(auto const &[lower, upper] :
        {std::pair{MIN, MAX}, std::pair{MIN, MIN + 1.}, std::pair{MAX - 1., MAX}}) {
        for(double const start : {lower, upper}) {
            problems.push_back(
                {.parameters = {
                     {.lower = -5., .upper = 5., .start = 4.},
                     {.type = NumberType::INT32, .lower = lower, .upper = upper, .start = start}
                 }}
            );
        }
    }
    return problems;
}

} // namespace

/******************************************************************************/
TEST_CASE("every algorithm keeps its promises on numerically hard problems", "[hard-problems]") {
    const std::uint64_t seed = propertySeed();
    INFO("seed " << seed);
    engine_type engine(seed);
    auto const rounds =
        Gem::Common::environmentVariableAs<std::size_t>("G_STRESS_ROUNDS").value_or(5);
    std::vector<StressProblem> problems;
    for(std::size_t round = 0; round < rounds; ++round) {
        for(auto const landscape : {Landscape::NOISE, Landscape::PLATEAUS, Landscape::NON_FINITE}) {
            for(auto const kind :
                {RangeKind::FEW_VALUES, RangeKind::HUGE_WIDTH, RangeKind::UNBOUNDED}) {
                for(auto const type : {NumberType::DOUBLE, NumberType::FLOAT}) {
                    problems.push_back(randomProblem(engine, landscape, kind, type));
                }
            }
        }
    }
    runAll(problems);
}

/******************************************************************************/
TEST_CASE("every algorithm keeps its promises at the limits of the types", "[hard-problems]") {
    SECTION("double") {
        runAll(floatingPointLimits<double>());
    }
    SECTION("float") {
        runAll(floatingPointLimits<float>());
    }
    SECTION("int32") {
        runAll(integerLimits());
    }
}

/******************************************************************************/
TEST_CASE("a known defect is still there", "[hard-problems]") {
    // A red says that a defect is repaired: remove its line here and its condition in
    // meetsKnownDefect(), so that its cases run with all others.
    constexpr double MAX = std::numeric_limits<double>::max();
    constexpr double FLOAT_MAX = std::numeric_limits<float>::max();
    constexpr double FAR = 1234500044707594240.; // a float
    struct Defect {
        std::string name;
        std::string mnemonic;
        StressProblem problem;
    };
    auto const from = [](NumberType type, double start) {
        return StressParameter{
            .type = type,
            .bounded = false,
            .lower = -1.,
            .upper = 1.,
            .start = start
        };
    };
    std::vector<Defect> const defects{
        {"error estimate leaves the range",
         "errors",
         {.landscape = Landscape::PLATEAUS, .parameters = {{.start = 0.}}, .steps = 0.}},
        {"error estimate leaves the range",
         "errors",
         {.landscape = Landscape::PLATEAUS, .parameters = {{.start = 0.25}}, .steps = 0.}},
        {"sep-CMA-ES diverges far from the init range",
         "sepcma",
         {.parameters = {from(NumberType::FLOAT, FAR), from(NumberType::FLOAT, 0.5)}}},
        {"a step beyond the largest number", "ea", {.parameters = {from(NumberType::DOUBLE, MAX)}}},
        {"a step beyond the largest number",
         "ea",
         {.parameters = {from(NumberType::FLOAT, FLOAT_MAX)}}},
        {"a step beyond the largest number", "nm", {.parameters = {from(NumberType::DOUBLE, MAX)}}},
        {"a step beyond the largest number",
         "swarm",
         {.parameters = {from(NumberType::DOUBLE, MAX)}}},
    };
    const Gem::Common::Testing::GScratchDirectory scratch("geneva-stress");
    GEM_LOGGER.addLogTarget(std::make_shared<Gem::Common::Testing::GCapturedLog>());
    const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
    for(auto const &defect : defects) {
        CAPTURE(defect.name, defect.mnemonic);
        CHECK(meetsKnownDefect(defect.mnemonic, defect.problem));
        auto const factory = factoryOf(defect.mnemonic);
        // Some occur in two of three runs only
        bool seen = false;
        for(std::size_t attempt = 0; attempt < 30 and not seen; ++attempt) {
            seen = not failuresOf(*factory, defect.problem).empty();
        }
        CHECK(seen);
    }
}
