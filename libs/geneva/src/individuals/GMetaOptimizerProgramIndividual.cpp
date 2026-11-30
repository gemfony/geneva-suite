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

#include "geneva/individuals/GMetaOptimizerProgramIndividual.hpp"

// Standard header files go here
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

// Boost header files go here
#include <boost/json.hpp>

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GFileExchangeRun.hpp"
#include "common/GJsonIO.hpp"
#include "common/GStopRequest.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"

namespace Gem::Geneva::Individuals {

/******************************************************************************/
namespace {

namespace fs = std::filesystem;
namespace json = boost::json;
using Gem::Common::checkThat;

/** @brief The parts of a tuning description; the first four are required */
constexpr std::array<std::string_view, 7> TUNING_PARTS{
    "program",
    "base_config_directory",
    "knobs",
    "budget",
    "arguments",
    "template_directory",
    "fixed"
};

/** @brief A knob of the tuning description */
struct GKnob {
    std::string file;       ///< the configuration file
    std::string key;        ///< the path of the key in it, a/b
    bool is_integer{false}; ///< "int" (else "double")
    bool is_log{false};     ///< "scale": "log": the genome holds log10 of the value
    double lower{0.};       ///< the lower end of its range
    double upper{0.};       ///< the upper end of its range
    double init{0.};        ///< its start value

    /** @brief The label of its group in the genome @return "FILE:KEY" */
    [[nodiscard]] std::string label() const {
        return file + ":" + key;
    }
};

/** @brief The tuning description, an object with known parts @param text Its JSON text */
json::object tuningOf(std::string const &text) {
    json::value v = Gem::Common::parseJsonString(text, "the tuning description");
    checkThat(v.is_object(), "The tuning description must be a JSON object");
    json::object const &t = v.as_object();
    for(auto const &[name, value] : t) {
        checkThat(
            std::ranges::find(TUNING_PARTS, std::string_view(name)) != TUNING_PARTS.end(),
            "The tuning description has the unknown part \"",
            std::string(name),
            "\""
        );
    }
    for(auto const name : std::span(TUNING_PARTS).first(4)) {
        checkThat(t.contains(name), "The tuning description has no \"", std::string(name), "\"");
    }
    return t;
}

/** @brief A number of the tuning description @param o The object @param name The member */
double numberOf(json::object const &o, std::string_view name) {
    auto const *v = o.if_contains(name);
    checkThat(
        v != nullptr and v->is_number(),
        "The tuning description lacks the number \"",
        std::string(name),
        "\""
    );
    return v->to_number<double>();
}

/** @brief A string of the tuning description @param o The object @param name The member */
std::string stringOf(json::object const &o, std::string_view name) {
    auto const *v = o.if_contains(name);
    checkThat(
        v != nullptr and v->is_string(),
        "The tuning description lacks the text \"",
        std::string(name),
        "\""
    );
    return std::string(v->as_string());
}

/** @brief The knobs of the tuning description, checked @param t The tuning description */
std::vector<GKnob> knobsOf(json::object const &t) {
    std::vector<GKnob> knobs;
    for(auto const &v : t.at("knobs").as_array()) {
        json::object const &k = v.as_object();
        std::string const type = stringOf(k, "type");
        checkThat(
            type == "double" or type == "int",
            "A knob has the type \"",
            type,
            "\"; known are \"double\" and \"int\""
        );
        std::string const scale = k.contains("scale") ? stringOf(k, "scale") : "linear";
        checkThat(
            scale == "linear" or scale == "log",
            "A knob has the scale \"",
            scale,
            "\"; known are \"linear\" and \"log\""
        );
        GKnob knob{
            .file = stringOf(k, "file"),
            .key = stringOf(k, "key"),
            .is_integer = type == "int",
            .is_log = scale == "log",
            .lower = numberOf(k, "lower"),
            .upper = numberOf(k, "upper"),
            .init = numberOf(k, "init")
        };
        checkThat(
            knob.lower <= knob.init and knob.init <= knob.upper,
            "The knob ",
            knob.label(),
            " needs lower <= init <= upper"
        );
        // A log scale searches each decade alike, so it needs a positive range of real numbers
        checkThat(
            not knob.is_log or (not knob.is_integer and knob.lower > 0.),
            "The knob ",
            knob.label(),
            " has the scale \"log\", which needs the type \"double\" and lower > 0"
        );
        knobs.push_back(std::move(knob));
    }
    checkThat(not knobs.empty(), "The tuning description has no knob");
    return knobs;
}

/** @brief The budget of the tuning description, checked @param t The tuning description */
OA::GMetaBudget budgetOf(json::object const &t) {
    json::object const &b = t.at("budget").as_object();
    OA::GMetaBudget const budget{
        .start = numberOf(b, "start"),
        .factor = numberOf(b, "factor"),
        .cap = static_cast<std::uint32_t>(numberOf(b, "cap"))
    };
    checkThat(
        budget.start >= 1. and budget.factor >= 1. and budget.cap >= 1,
        "The budget needs start >= 1, factor >= 1 and cap >= 1"
    );
    return budget;
}

/** @brief The values of the knobs in their order: each channel of the genome holds its knobs in
 *  that order (buildGenome()) @param g The genome @param knobs The knobs */
std::vector<double> knobValues(Genome::GGenome const &g, std::vector<GKnob> const &knobs) {
    std::vector<std::int32_t> ints;
    std::vector<double> doubles;
    if(g.countParameters<std::int32_t>() > 0) {
        ints = g.parameterValues<std::int32_t>();
    }
    if(g.countParameters<double>() > 0) {
        doubles = g.parameterValues<double>();
    }
    std::vector<double> values;
    std::size_t i = 0;
    std::size_t d = 0;
    for(auto const &knob : knobs) {
        double const value = knob.is_integer ? static_cast<double>(ints.at(i++)) : doubles.at(d++);
        values.push_back(knob.is_log ? std::pow(10., value) : value);
    }
    return values;
}

/** @brief Sets the value at the path a/b of an override document */
void setAt(json::object &doc, std::string const &key, json::value value) {
    json::object *o = &doc;
    auto const parts = Gem::Common::splitString(key, "/");
    for(std::size_t i = 0; i + 1 < parts.size(); ++i) {
        json::value &next = (*o)[parts[i]];
        if(not next.is_object()) {
            next = json::object();
        }
        o = &next.as_object();
    }
    (*o)[parts.back()] = std::move(value);
}

/** @brief The best fitness in records/best_fitness.csv: the last row of rank 0, column global_best
 *  @param csv The file's content @param dir The run directory, for messages */
double bestFitnessOf(std::string const &csv, fs::path const &dir) {
    std::istringstream in(csv);
    std::string line;
    std::getline(in, line);
    auto const header = Gem::Common::splitFields(line, ",");
    auto const rank = std::ranges::find(header, "rank") - header.begin();
    auto const best = std::ranges::find(header, "global_best") - header.begin();
    checkThat(
        rank < std::ssize(header) and best < std::ssize(header),
        "records/best_fitness.csv of the run in ",
        dir.string(),
        " has no columns rank and global_best"
    );
    std::optional<double> found;
    while(std::getline(in, line)) {
        auto const fields = Gem::Common::splitFields(line, ",");
        if(fields.size() == header.size() and fields[rank] == "0") {
            found = std::stod(fields[best]);
        }
    }
    checkThat(
        found.has_value(),
        "records/best_fitness.csv of the run in ",
        dir.string(),
        " holds no row of rank 0"
    );
    return *found;
}

} // namespace

/******************************************************************************/
/**
 * Registers the options of the configuration file.
 *
 * @param gpb The parser the options are registered on
 * @param c The values the options are read into
 */
void GMetaOptimizerProgramIndividual::describeConfig(Gem::Common::GParserBuilder &gpb, Config &c) {
    gpb.registerFileParameter<std::string>(
        "tuning_file",
        c.tuning_file,
        Config{}.tuning_file,
        Gem::Common::VAR_IS_ESSENTIAL,
        "The tuning description: the program, its configuration files, the knobs and the budget"
    );
    gpb.registerFileParameter<std::size_t>(
        "n_runs_per_optimization",
        c.n_runs_per_optimization,
        Config{}.n_runs_per_optimization,
        Gem::Common::VAR_IS_ESSENTIAL,
        "The runs of the program per candidate, one after the other; their mean is its fitness"
    );
    gpb.registerFileParameter<std::size_t>(
        "max_concurrent_runs",
        c.max_concurrent_runs,
        Config{}.max_concurrent_runs,
        Gem::Common::VAR_IS_ESSENTIAL,
        "The candidates evaluated at once (each run sees every device of the host)"
    );
    gpb.registerFileParameter<double>(
        "sub_run_start_time",
        c.sub_run_start_time,
        Config{}.sub_run_start_time,
        Gem::Common::VAR_IS_ESSENTIAL,
        "The seconds a run may take beyond sub_run_time_per_iteration times its budget (the start "
        "of "
        "the program)"
    );
    gpb.registerFileParameter<double>(
        "sub_run_time_per_iteration",
        c.sub_run_time_per_iteration,
        Config{}.sub_run_time_per_iteration,
        Gem::Common::VAR_IS_ESSENTIAL,
        "The seconds a run may take per iteration of its budget; a run that takes longer is ended "
        "and fails (0: no limit)"
    );
    gpb.registerFileParameter<std::string>(
        "run_directory",
        c.run_directory,
        Config{}.run_directory,
        Gem::Common::VAR_IS_ESSENTIAL,
        "The directory in which every run gets a directory of its own"
    );
}

/******************************************************************************/
/**
 * Builds the genome from the knobs of the tuning description: one labelled group per knob, an int32
 * group for "int", a double group for "double", in the order of the knobs. A knob of the scale "log"
 * is held as log10 of its value, so that the adaption searches each decade of its range alike.
 *
 * @param c The configuration, which names the tuning description
 * @return The genome
 * @throws gem_exception if the tuning description is incomplete or wrong
 */
Genome::GenomeData GMetaOptimizerProgramIndividual::buildGenome(const Config &c) {
    json::object const t = tuningOf(Gem::Common::loadTextDataFromFile(c.tuning_file));
    static_cast<void>(budgetOf(t));
    Genome::GGenomeBuilder b;
    for(auto const &knob : knobsOf(t)) {
        if(knob.is_integer) {
            b.addInt32(
                 Genome::Bounds{
                     static_cast<std::int32_t>(knob.lower),
                     static_cast<std::int32_t>(knob.upper)
                 }
            )
                .init(static_cast<std::int32_t>(knob.init))
                .label(knob.label());
        }
        else if(knob.is_log) {
            b.addDouble(Genome::Bounds{std::log10(knob.lower), std::log10(knob.upper)})
                .init(std::log10(knob.init))
                .label(knob.label());
        }
        else {
            b.addDouble(Genome::Bounds{knob.lower, knob.upper}).init(knob.init).label(knob.label());
        }
    }
    return b.build();
}

/******************************************************************************/
/**
 * The adaption of the genome: a Gauss adaptor per knob (an integer one for "int"), addressed by the
 * knob's label.
 *
 * @param sample A genome built by buildGenome()
 * @param c The configuration, which names the tuning description
 * @return The adaption configuration
 */
std::shared_ptr<OptimizationAlgorithms::GAdaptionConfigBase>
GMetaOptimizerProgramIndividual::buildAdaptionConfig(
    const Genome::GGenome &sample,
    const Config &c
) {
    auto cfg = OA::makeAdaptionConfig<OA::GAdaptionConfigBase>(sample);
    for(auto const &knob : knobsOf(tuningOf(Gem::Common::loadTextDataFromFile(c.tuning_file)))) {
        if(knob.is_integer) {
            cfg->forLabel(knob.label()).intGauss(0.025, 0.2, 0.001, 0.5, 1.);
        }
        else {
            cfg->forLabel(knob.label()).gauss(0.025, 0.2, 0.001, 0.5, 1.);
        }
    }
    return cfg;
}

/******************************************************************************/
/**
 * Takes over the tuning description (its text: a resumed run keeps the one its checkpoint holds) and
 * the settings of the configuration file.
 *
 * @param ind The individual the factory produced
 * @param c The configuration
 */
void GMetaOptimizerProgramIndividual::applyConfig(
    GMetaOptimizerProgramIndividual &ind,
    const Config &c
) {
    checkThat(c.n_runs_per_optimization > 0, "n_runs_per_optimization must be at least 1");
    checkThat(c.max_concurrent_runs > 0, "max_concurrent_runs must be at least 1");
    ind.tuning_ = Gem::Common::loadTextDataFromFile(c.tuning_file);
    ind.n_runs_per_optimization_ = c.n_runs_per_optimization;
    ind.max_concurrent_runs_ = c.max_concurrent_runs;
    checkThat(
        c.sub_run_start_time >= 0. and c.sub_run_time_per_iteration >= 0.,
        "sub_run_start_time and sub_run_time_per_iteration must not be negative"
    );
    ind.sub_run_start_time_ = c.sub_run_start_time;
    ind.sub_run_time_per_iteration_ = c.sub_run_time_per_iteration;
    ind.run_directory_ = c.run_directory;
}

/******************************************************************************/
/**
 * The evaluations that GMetaEvolutionaryAlgorithm runs at once.
 *
 * @return max_concurrent_runs
 */
std::size_t GMetaOptimizerProgramIndividual::maxConcurrentEvaluations() const {
    return max_concurrent_runs_;
}

/******************************************************************************/
/**
 * The relative cost of an evaluation in a meta-iteration, for the look-ahead of the meta-EA.
 *
 * @param meta_iteration The meta-iteration
 * @return The runs times the budget of the meta-iteration
 */
double GMetaOptimizerProgramIndividual::iterationCost(std::uint32_t meta_iteration) const {
    return static_cast<double>(n_runs_per_optimization_) *
           budgetOf(tuningOf(tuning_)).iterations(meta_iteration);
}

/******************************************************************************/
/**
 * The time a run in the meta-iteration may take: sub_run_start_time plus sub_run_time_per_iteration
 * times the budget of the meta-iteration, rounded up to whole seconds.
 *
 * @param meta_iteration The meta-iteration
 * @return The time limit; 0 (none) when sub_run_time_per_iteration is 0
 */
std::chrono::seconds
GMetaOptimizerProgramIndividual::subRunTimeLimit(std::uint32_t meta_iteration) const {
    if(sub_run_time_per_iteration_ <= 0.) {
        return std::chrono::seconds(0);
    }
    double const budget = budgetOf(tuningOf(tuning_)).iterations(meta_iteration);
    return std::chrono::seconds(
        static_cast<std::int64_t>(
            std::ceil(sub_run_start_time_ + (sub_run_time_per_iteration_ * budget))
        )
    );
}

/******************************************************************************/
/**
 * The knobs and their values, for GMetaOptimizationMonitor.
 *
 * @return "FILE:KEY" and the value of each knob, in the order of the tuning description
 */
std::vector<std::pair<std::string, double>> GMetaOptimizerProgramIndividual::knobs() const {
    auto const all = knobsOf(tuningOf(tuning_));
    auto const values = knobValues(*this, all);
    std::vector<std::pair<std::string, double>> result;
    for(std::size_t k = 0; k < all.size(); ++k) {
        result.emplace_back(all[k].label(), values[k]);
    }
    return result;
}

/******************************************************************************/
/**
 * The configuration files of a run: every *.json of base_config_directory with the overrides of
 * "fixed", the values of the knobs, the budget of the meta-iteration and record_best_fitness in
 * GOptimizer.json, applied with Gem::Common::applyConfigOverrides().
 *
 * @param meta_iteration The meta-iteration, for the budget
 * @return Path in the run directory (config/FILE) and content of each file
 * @throws gem_exception if an override names a key the file does not hold, or a file the base
 *         directory does not hold
 */
std::vector<std::pair<std::filesystem::path, std::string>>
GMetaOptimizerProgramIndividual::configFiles(std::uint32_t meta_iteration) const {
    json::object const t = tuningOf(tuning_);
    std::map<std::string, json::object> overrides;
    if(auto const *fixed = t.if_contains("fixed")) {
        for(auto const &[file, doc] : fixed->as_object()) {
            overrides[std::string(file)] = doc.as_object();
        }
    }

    auto const knobs = knobsOf(t);
    auto const values = knobValues(*this, knobs);
    for(std::size_t k = 0; k < knobs.size(); ++k) {
        setAt(
            overrides[knobs[k].file],
            knobs[k].key,
            knobs[k].is_integer ? json::value(static_cast<std::int64_t>(values[k]))
                                : json::value(values[k])
        );
    }
    json::object const &b = t.at("budget").as_object();
    setAt(
        overrides[stringOf(b, "file")],
        stringOf(b, "key"),
        json::value(static_cast<std::int64_t>(budgetOf(t).iterations(meta_iteration)))
    );
    setAt(overrides["GOptimizer.json"], "record_best_fitness", json::value(true));

    std::vector<std::pair<fs::path, std::string>> files;
    std::set<std::string> found;
    fs::path const base = stringOf(t, "base_config_directory");
    for(auto const &entry : fs::directory_iterator(base)) {
        std::string const name = entry.path().filename().string();
        if(entry.path().extension() != ".json") {
            continue;
        }
        json::value doc = Gem::Common::parseJsonFile(entry.path());
        if(auto const it = overrides.find(name); it != overrides.end()) {
            Gem::Common::applyConfigOverrides(doc, it->second);
            found.insert(name);
        }
        files.emplace_back(fs::path("config") / name, Gem::Common::prettyPrintJson(doc));
    }
    for(auto const &[name, doc] : overrides) {
        checkThat(
            found.contains(name),
            "The base configuration directory ",
            base.string(),
            " holds no ",
            name
        );
    }
    return files;
}

/******************************************************************************/
/**
 * The knobs and their values.
 *
 * @return One "FILE:KEY = VALUE" per line
 */
std::string GMetaOptimizerProgramIndividual::print() const {
    auto const knobs = knobsOf(tuningOf(tuning_));
    auto const values = knobValues(*this, knobs);
    std::ostringstream out;
    for(std::size_t k = 0; k < knobs.size(); ++k) {
        out << knobs[k].label() << " = " << values[k] << '\n';
    }
    return out.str();
}

/******************************************************************************/
/**
 * The mean best fitness of n_runs_per_optimization runs of the program, one after the other, each
 * with the configuration files of this candidate and the budget of its meta-iteration
 * (getAssignedIteration()).
 *
 * @return The mean best fitness
 * @throws gem_exception if a run fails, or (throwSubRunInterrupted()) if a stop request ends one
 */
std::vector<double> GMetaOptimizerProgramIndividual::evaluate() {
    json::object const t = tuningOf(tuning_);
    Gem::Common::GFileExchangeSpec spec;
    spec.program = stringOf(t, "program");
    if(auto const *arguments = t.if_contains("arguments")) {
        for(auto const &argument : arguments->as_array()) {
            spec.arguments.emplace_back(argument.as_string());
        }
    }
    if(auto const *dir = t.if_contains("template_directory")) {
        spec.link_from = std::string(dir->as_string());
    }
    spec.inputs = this->configFiles(this->getAssignedIteration());
    spec.result = fs::path("records") / "best_fitness.csv";
    spec.run_inside = true;
    spec.limits.end_on_stop_request = true;
    spec.limits.time_limit = this->subRunTimeLimit(this->getAssignedIteration());

    std::vector<double> bests;
    for(std::size_t run = 0; run < n_runs_per_optimization_; ++run) {
        if(Gem::Common::stopRequested()) {
            OA::throwSubRunInterrupted(class_name);
        }
        auto const result = Gem::Common::runWithFileExchange(spec, run_directory_);
        if(result.program.end == Gem::Common::ProgramEnd::STOP_REQUEST) {
            OA::throwSubRunInterrupted(class_name);
        }
        checkThat(
            result.result.has_value(),
            "The run ",
            result.program.command,
            " ",
            Gem::Common::howItEnded(result.program, spec.limits.time_limit),
            " without a best fitness; its last output:\n",
            result.output_tail
        );
        bests.push_back(bestFitnessOf(*result.result, result.directory));
    }
    return {std::get<0>(Gem::Common::GStandardDeviation(bests))};
}

/******************************************************************************/

} /* namespace Gem::Geneva::Individuals */
