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
 * @file GStressProblems.hpp
 *
 * @brief Problems that are hard for the arithmetic of an algorithm, as data: what a value looks like, the
 * types and the ranges of the parameters. With them come the individual that evaluates such a problem,
 * the recorder that keeps every evaluation of a run, the text a failure prints and the random draw.
 */

#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "GRandomInputs.hpp"
#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GMemberReflectionT.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GSettings.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GConstraint.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GProblemPolicy.hpp"

namespace Gem::Geneva::Tests {

using point_type = std::vector<double>;

/******************************************************************************/
/** The type of a parameter; the parameters of a problem stand in this order */
enum class NumberType : std::uint8_t {
    DOUBLE,
    FLOAT,
    INT32,
    BOOL
};

/** What makes the value of a problem hard */
enum class Landscape : std::uint8_t {
    NOISE,      ///< a bowl, and at every evaluation a random number added
    PLATEAUS,   ///< a bowl cut into steps, and a jump half-way along the first parameter
    NON_FINITE, ///< a bowl that is NaN or infinite at single points
    LIMITS      ///< a bowl that is a limit of double or float at single points
};

/** One parameter of a problem */
struct StressParameter {
    NumberType type = NumberType::DOUBLE;
    bool bounded = true; ///< Whether the range is a bound, or else only the init range
    bool fixed = false;  ///< Whether it keeps its start value
    double lower = 0.;
    double upper = 1.;
    double start = 0.;
};

/** A whole problem: with it, the algorithm and its settings a run is described */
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
    double limit_share = 0.;     ///< LIMITS: the share of the points whose value is a limit
    double scale = 1.;           ///< The factor of the whole value
    double conditioning = 1.;    ///< The factor between the curvatures of two neighbours
    double invalid_share = 0.;   ///< The upper part of the first range that violates a constraint
    EvaluationPolicy eval_policy = EvaluationPolicy::SIMPLE;
    std::size_t n_criteria = 1; ///< The second one is the same with the bowl at another place
    std::uint64_t salt = 0;     ///< Chooses the noise and the single points
};

/** One call of evaluate() */
struct Evaluation {
    point_type x;
    std::vector<double> f; ///< One value per criterion
};

/**
 * @brief Whether a value counts as a failed evaluation: NaN, or the best value possible (an infinity or
 * the largest double of the better side), which no other could replace
 * @param f The value @param mode The direction @return Whether it does
 */
inline bool failed(double f, MaxMode mode) {
    constexpr double LARGEST = std::numeric_limits<double>::max();
    return std::isnan(f) or (mode == MaxMode::MAXIMIZE ? f >= LARGEST : f <= -LARGEST);
}

/** @brief Whether an evaluation failed in any criterion @param e It @param mode The direction */
inline bool failed(Evaluation const &e, MaxMode mode) {
    return std::ranges::any_of(e.f, [mode](double f) { return failed(f, mode); });
}

/******************************************************************************/
/** @brief A number as a C++ literal that reads back as itself @param x The number @return The text */
inline std::string literal(double x) {
    std::string const text = std::format("{}", x);
    return text.find_first_of(".en") == std::string::npos ? text + "." : text;
}

/**
 * @brief A problem as the C++ text that makes it, in lines that Catch2 does not wrap
 * @param p The problem @return The text
 */
inline std::string describe(StressProblem const &p) {
    constexpr std::array<std::string_view, 4> TYPES{"DOUBLE", "FLOAT", "INT32", "BOOL"};
    constexpr std::array<std::string_view, 4>
        LANDSCAPES{"NOISE", "PLATEAUS", "NON_FINITE", "LIMITS"};
    std::string text = std::format(
        "{{.landscape = Landscape::{},\n .max_mode = MaxMode::{},\n .parameters = {{\n",
        LANDSCAPES.at(static_cast<std::size_t>(p.landscape)),
        p.max_mode == MaxMode::MAXIMIZE ? "MAXIMIZE" : "MINIMIZE"
    );
    for(auto const &par : p.parameters) {
        text += std::format(
            "  {{.type = NumberType::{}, .bounded = {}, .fixed = {},\n   .lower = {},\n"
            "   .upper = {},\n   .start = {}}},\n",
            TYPES.at(static_cast<std::size_t>(par.type)),
            par.bounded,
            par.fixed,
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
         {"minus_inf_share", p.minus_inf_share},
         {"limit_share", p.limit_share},
         {"scale", p.scale},
         {"conditioning", p.conditioning},
         {"invalid_share", p.invalid_share}}) {
        text += std::format(" .{} = {},\n", name, literal(value));
    }
    return text + std::format(
                      " .eval_policy = EvaluationPolicy::{},\n .n_criteria = {},\n .salt = {}U}},",
                      Gem::Common::enumName(p.eval_policy),
                      p.n_criteria,
                      p.salt
                  );
}

/** @brief An evaluation as a text @param e The evaluation @return The text */
inline std::string describe(Evaluation const &e) {
    return std::format("f({}) = {}", e.x, e.f);
}

/******************************************************************************/
/**
 * The function of a problem and the record of its evaluations, shared by all copies of an individual.
 * evaluate() runs in several threads at once; the record is read after the run. An individual names its
 * recorder by a number, which survives a checkpoint.
 */
class GEvaluationRecorder {
public:
    /** @brief For create(), which makes it known by its number @param problem Its problem @param id It */
    GEvaluationRecorder(StressProblem problem, std::uint64_t id)
      : problem_(std::move(problem))
      , id_(id)
      , noise_engine_(problem_.salt) { /* nothing */
    }

    /** @brief A new recorder, found by its number as long as it lives @param problem Its problem */
    static std::shared_ptr<GEvaluationRecorder> create(StressProblem problem) {
        std::scoped_lock const lock(all_mutex_);
        auto const recorder = std::make_shared<GEvaluationRecorder>(std::move(problem), ++last_id_);
        std::erase_if(all_, [](auto const &entry) { return entry.second.expired(); });
        all_[last_id_] = recorder;
        return recorder;
    }
    /** @brief The recorder with this number @param id The number @return It; throws if it is gone */
    static std::shared_ptr<GEvaluationRecorder> byId(std::uint64_t id) {
        std::scoped_lock const lock(all_mutex_);
        auto const found = all_.find(id);
        auto recorder = found == all_.end() ? nullptr : found->second.lock();
        Gem::Common::checkThat(recorder != nullptr, "There is no recorder ", id);
        return recorder;
    }

    /** @brief Evaluates a point and records it @param x The point @return Its values */
    std::vector<double> evaluate(point_type const &x) {
        std::scoped_lock const lock(mutex_);
        std::vector<double> f;
        f.reserve(problem_.n_criteria);
        for(std::size_t criterion = 0; criterion < problem_.n_criteria; ++criterion) {
            f.push_back(value_(x, criterion));
        }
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

    /** @return Its number */
    [[nodiscard]] std::uint64_t id() const {
        return id_;
    }
    /** @return The problem */
    [[nodiscard]] StressProblem const &problem() const {
        return problem_;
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
    /** @brief The value of a criterion @param x The point @param criterion Which one @return It */
    double value_(point_type const &x, std::size_t criterion) {
        // The bowl, each parameter in units of its range
        double const centre = criterion == 0 ? 0.3 : 0.7;
        double bowl = 0.;
        double first = 0.;
        double weight = 1.;
        for(std::size_t j = 0; j < x.size(); ++j) {
            auto const &p = problem_.parameters.at(j);
            double const width = p.upper - p.lower;
            double const u = width > 0. ? (x[j] - p.lower) / width : 0.;
            first = j == 0 ? u : first;
            bowl += weight * (u - centre) * (u - centre);
            weight *= problem_.conditioning;
        }
        double const factor =
            problem_.max_mode == MaxMode::MAXIMIZE ? -problem_.scale : problem_.scale;
        if(problem_.landscape == Landscape::NOISE) {
            return factor * (bowl + (problem_.noise * uniform(noise_engine_, -1., 1.)));
        }
        if(problem_.landscape == Landscape::PLATEAUS) {
            double const plateau =
                problem_.steps > 0. ? std::floor(bowl * problem_.steps) / problem_.steps : 0.;
            return factor * (plateau + (first > 0.5 ? problem_.jump : 0.));
        }
        return special_(x, criterion).value_or(factor * bowl);
    }

    /**
     * @brief The value of a single point (NON_FINITE, LIMITS), decided by a number in [0, 1) that belongs
     * to the point
     * @param x The point @param criterion The criterion @return The value, none for an ordinary point
     */
    [[nodiscard]] std::optional<double> special_(point_type const &x, std::size_t criterion) const {
        std::uint64_t hash = problem_.salt + criterion;
        for(double const v : x) {
            hash = (hash ^ std::bit_cast<std::uint64_t>(v)) * 0x9E3779B97F4A7C15U;
            hash ^= hash >> 32U;
        }
        double share = std::ldexp(static_cast<double>(hash >> 11U), -53);
        using limits = std::numeric_limits<double>;
        if(problem_.landscape == Landscape::LIMITS) {
            constexpr double FLOAT_MAX = std::numeric_limits<float>::max();
            constexpr std::array<double, 9> VALUES{
                limits::max(),
                limits::lowest(),
                limits::min(),
                -limits::min(),
                limits::denorm_min(),
                -limits::denorm_min(),
                FLOAT_MAX,
                -FLOAT_MAX,
                0.
            };
            return share < problem_.limit_share ? std::optional{VALUES.at(hash % VALUES.size())}
                                                : std::nullopt;
        }
        for(auto const &[part, value] :
            {std::pair{problem_.nan_share, limits::quiet_NaN()},
             {problem_.plus_inf_share, limits::infinity()},
             {problem_.minus_inf_share, -limits::infinity()}}) {
            if(share < part) {
                return value;
            }
            share -= part;
        }
        return std::nullopt;
    }

    // The registry is global: a checkpoint holds no pointer
    // NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
    inline static std::mutex all_mutex_; ///< Guards the two below
    inline static std::map<std::uint64_t, std::weak_ptr<GEvaluationRecorder>> all_;
    inline static std::uint64_t last_id_ = 0;
    // NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

    StressProblem problem_;
    std::uint64_t id_;
    engine_type noise_engine_;
    std::vector<Evaluation> evaluations_;
    std::vector<std::string> exceptions_;
    std::mutex mutex_; ///< Guards the noise and the two records
};

/******************************************************************************/
/** The upper part of the range of the first parameter is invalid, the more the farther up */
class GUpperPartInvalid final
  : public Gem::Common::GReflectiveInterfaceT<GUpperPartInvalid, Genome::GConstraint> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        using Gem::Common::makeMember;
        return std::make_tuple(
            makeMember("lower_", self.lower_),
            makeMember("width_", self.width_),
            makeMember("share_", self.share_)
        );
    }

public:
    static constexpr std::string_view class_name = "StressUpperPartInvalid";

    GUpperPartInvalid() = default;
    /** @brief The constraint of a problem @param p The problem, with a floating-point parameter first */
    explicit GUpperPartInvalid(StressProblem const &p)
      : lower_(p.parameters.at(0).lower)
      , width_(p.parameters.at(0).upper - p.parameters.at(0).lower)
      , share_(p.invalid_share) { /* nothing */
    }

protected:
    double check_(Genome::GGenome const *individual) const override {
        double const x = individual->fpParameterValues().at(0);
        double const beyond = ((x - lower_) / width_) - (1. - share_);
        return beyond > 0. ? 1. + (1000. * beyond) : 0.;
    }

private:
    double lower_ = 0.; ///< The lower end of the range
    double width_ = 1.; ///< Its width
    double share_ = 0.; ///< The part of it that is invalid
};

} /* namespace Gem::Geneva::Tests */

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::Tests::GUpperPartInvalid) // NOLINT

namespace Gem::Geneva::Tests {

/******************************************************************************/
/**
 * A StressProblem as an individual. The factory of an individual makes it as well: its configuration
 * names the recorder, which holds the problem.
 */
class GStressIndividual final : public Genome::GGenomeT<GStressIndividual> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(Gem::Common::makeMember("recorder_", self.recorder_));
    }

public:
    static constexpr std::string_view class_name = "GStressIndividual";

    /** The configuration of the factory (Genome::GIndividualFactoryT) */
    struct Config {
        std::uint64_t recorder = 0; ///< The number of the recorder
        static auto keys() {
            return std::make_tuple(
                Gem::Common::setting("recorder", &Config::recorder, "The number of the recorder")
            );
        }
    };
    /** @brief The genome of the problem of a recorder @param c Names it @return The genome */
    static Genome::GGenomeData buildGenome(Config const &c) {
        Genome::GGenomeBuilder builder;
        for(auto const &p : GEvaluationRecorder::byId(c.recorder)->problem().parameters) {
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
            case NumberType::BOOL:
                add_<bool>(builder, p);
                break;
            }
        }
        return builder.build();
    }
    /** @brief Takes over what is no genome @param ind The individual @param c The configuration */
    static void applyConfig(GStressIndividual &ind, Config const &c) {
        auto const &p = GEvaluationRecorder::byId(c.recorder)->problem();
        ind.recorder_ = c.recorder;
        ind.setNumberOfResults(p.n_criteria);
        ind.settings().max_mode = p.max_mode;
        ind.settings().eval_policy = p.eval_policy;
        if(p.invalid_share > 0.) {
            ind.addConstraint(GUpperPartInvalid(p));
        }
    }

    GStressIndividual() = default;
    /** @brief The start of a problem @param recorder Records its evaluations and holds the problem */
    explicit GStressIndividual(GEvaluationRecorder const &recorder) {
        Config const c{.recorder = recorder.id()};
        this->setGenome(buildGenome(c));
        applyConfig(*this, c);
    }

    /** @return The values of all parameters, in the order of the problem (NumberType) */
    [[nodiscard]] point_type values() const {
        point_type x = this->fpParameterValues();
        if(this->countParameters<std::int32_t>() > 0) {
            x.append_range(this->parameterValues<std::int32_t>());
        }
        if(this->countParameters<bool>() > 0) {
            x.append_range(this->parameterValues<bool>());
        }
        return x;
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const recorder = GEvaluationRecorder::byId(recorder_);
        point_type x;
        try {
            x = this->values();
        }
        catch(std::exception const &e) {
            recorder->noteException(e.what());
            throw;
        }
        return recorder->evaluate(x);
    }

private:
    /** @brief Adds a parameter @param builder The builder @param p The parameter */
    template <typename T>
    static void add_(Genome::GGenomeBuilder &builder, StressParameter const &p) {
        auto handle = [&] {
            if constexpr(std::is_same_v<T, bool>) {
                return builder.add<bool>();
            }
            else {
                auto const lower = static_cast<T>(p.lower);
                auto const upper = static_cast<T>(p.upper);
                return p.bounded
                         ? builder.add<T>(Genome::Bounds<T>{lower, upper})
                         : builder.add<T>(Genome::Unbounded<T>{.init_range = {lower, upper}});
            }
        }();
        handle.init(static_cast<T>(p.start));
        if(p.fixed) {
            handle.fixed();
        }
    }

    std::uint64_t recorder_ = 0; ///< The number of the recorder
};

/******************************************************************************/
/** The kinds of range that are drawn */
enum class RangeKind : std::uint8_t {
    ORDINARY,   ///< [-5, 5)
    FEW_VALUES, ///< 1 to 128 neighbouring numbers of the type
    HUGE_WIDTH, ///< ends of up to a tenth of the largest number
    UNBOUNDED,  ///< no bounds; the start may lie far outside the init range
    ONE_VALUE   ///< both ends are one number
};

/** @brief A random parameter of type T @param engine The engine @param kind Its range @return It */
template <typename T>
StressParameter randomFpParameter(engine_type &engine, RangeKind kind) {
    using limits = std::numeric_limits<T>;
    auto const magnitude = [&engine](double lo, double hi) {
        return static_cast<T>(std::pow(10., uniform(engine, lo, hi)));
    };
    T lower = -5;
    T upper = 5;
    T start = 4;
    switch(kind) {
    case RangeKind::ORDINARY:
        start = static_cast<T>(uniform(engine, -5., 4.99));
        break;
    case RangeKind::ONE_VALUE:
        lower = upper = start = static_cast<T>(uniform(engine, -5., 5.));
        break;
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
        start = std::min(
            std::lerp(lower, upper, static_cast<T>(uniform(engine, 0., 1.))),
            std::nextafter(upper, lower)
        );
        break;
    }
    case RangeKind::UNBOUNDED:
        std::tie(lower, upper) = randomFpBounds<T>(engine);
        start = chance(engine, 0.3) ? magnitude(6., limits::max_exponent10 / 2.)
                                    : std::lerp(lower, upper, T(0.7));
        break;
    }
    if(kind != RangeKind::UNBOUNDED and chance(engine, 0.2)) {
        start = chance(engine, 0.5) or lower == upper ? lower : std::nextafter(upper, lower);
    }
    return {
        .type = std::is_same_v<T, double> ? NumberType::DOUBLE : NumberType::FLOAT,
        .bounded = kind != RangeKind::UNBOUNDED,
        .lower = lower,
        .upper = upper,
        .start = start
    };
}

/** @brief A random int32 parameter: an ordinary range, the whole one, two values at an end @return It */
inline StressParameter randomIntParameter(engine_type &engine) {
    constexpr std::int32_t MIN = std::numeric_limits<std::int32_t>::min();
    constexpr std::int32_t MAX = std::numeric_limits<std::int32_t>::max();
    constexpr std::array<std::pair<std::int32_t, std::int32_t>, 5> RANGES{
        {{-10, 10}, {MIN, MAX}, {MIN, MIN + 1}, {MAX - 1, MAX}, {3, 3}}
    };
    auto const [lower, upper] = RANGES.at(uniformInt<std::size_t>(engine, 0, RANGES.size() - 1));
    return {
        .type = NumberType::INT32,
        .lower = static_cast<double>(lower),
        .upper = static_cast<double>(upper),
        .start = static_cast<double>(uniformInt(engine, lower, upper))
    };
}

/**
 * @brief One to five random parameters of all types and kinds of range. The first one is a floating-point
 * parameter that can move, which the algorithms without integers need.
 * @param engine The engine @return The parameters, in the order of a problem
 */
inline std::vector<StressParameter> randomParameters(engine_type &engine) {
    using enum RangeKind;
    std::vector<StressParameter> parameters;
    auto const fp_parameter = [&engine](NumberType type, std::size_t n_kinds) {
        constexpr std::array KINDS{ORDINARY, FEW_VALUES, HUGE_WIDTH, UNBOUNDED, ONE_VALUE};
        auto const kind = KINDS.at(uniformInt<std::size_t>(engine, 0, n_kinds - 1));
        return type == NumberType::DOUBLE ? randomFpParameter<double>(engine, kind)
                                          : randomFpParameter<float>(engine, kind);
    };
    // Every double before every float: the first one, which can move, decides whether there are doubles
    bool const starts_with_double = chance(engine, 0.6);
    parameters.push_back(
        fp_parameter(starts_with_double ? NumberType::DOUBLE : NumberType::FLOAT, 4)
    );
    auto const any_parameter = [&](int what) -> StressParameter {
        if(what < 3) {
            return fp_parameter(NumberType::DOUBLE, 5);
        }
        if(what < 6) {
            return fp_parameter(NumberType::FLOAT, 5);
        }
        if(what == 6) {
            return randomIntParameter(engine);
        }
        return {.type = NumberType::BOOL, .start = chance(engine, 0.5) ? 1. : 0.};
    };
    auto const more = uniformInt<std::size_t>(engine, 0, 4);
    for(std::size_t j = 0; j < more; ++j) {
        auto next = any_parameter(uniformInt(engine, starts_with_double ? 0 : 3, 7));
        next.fixed = chance(engine, 0.1);
        parameters.push_back(next);
    }
    std::ranges::stable_sort(parameters.begin() + 1, parameters.end(), {}, &StressParameter::type);
    return parameters;
}

/**
 * @brief Draws what the value of a problem looks like, with its landscape given
 * @param engine The engine @param p The problem
 */
inline void drawValue(engine_type &engine, StressProblem &p) {
    switch(p.landscape) {
    case Landscape::NOISE:
        p.noise = chance(engine, 0.3) ? 0. : std::pow(10., uniform(engine, -1., 2.));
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
    case Landscape::LIMITS:
        p.limit_share = uniform(engine, 0.05, 1.);
        break;
    }
    if(chance(engine, 0.3)) {
        constexpr std::array SCALES{1e-300, 1e-310, 5e-324, 1e300, 1e-30, 1e30};
        p.scale = SCALES.at(uniformInt<std::size_t>(engine, 0, SCALES.size() - 1));
    }
    if(chance(engine, 0.3)) {
        p.conditioning = std::pow(10., uniform(engine, -12., 12.));
    }
    if(chance(engine, 0.3)) {
        using enum EvaluationPolicy;
        p.invalid_share = uniform(engine, 0.1, 0.9);
        p.eval_policy = std::array{SIMPLE, WORST_CASE_FOR_INVALID, SIGMOID}.at(
            uniformInt<std::size_t>(engine, 0, 2)
        );
    }
    p.n_criteria = chance(engine, 0.15) ? 2 : 1;
}

/**
 * @brief A random problem
 * @param engine The engine @param landscape What makes its value hard
 * @return The problem
 */
inline StressProblem randomProblem(engine_type &engine, Landscape landscape) {
    StressProblem p{
        .landscape = landscape,
        .max_mode = chance(engine, 0.5) ? MaxMode::MINIMIZE : MaxMode::MAXIMIZE,
        .parameters = randomParameters(engine),
        .salt = engine()
    };
    drawValue(engine, p);
    return p;
}

/******************************************************************************/

} /* namespace Gem::Geneva::Tests */
