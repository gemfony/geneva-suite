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

#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"
#include "geneva/GNamespaceAliases.hpp"

// Standard header files go here
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Boost header files go here
#include <boost/json.hpp>

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"

/**
 * @file
 * The knobs of a tuning description, the JSON object both meta-optimizers read
 * (GMetaOptimizerProgramIndividual, GMetaOptimizerIndividualT): its part "knobs" is a list of
 * { "file", "key" (a path into the file, "population/size"), "type" ("double" or "int"), "lower",
 * "upper", "init", optionally "scale": "log" }. A double knob of the scale "log" (lower > 0) is
 * searched as log10 of its value, each decade alike.
 */

namespace Gem::Geneva::Individuals {

/******************************************************************************/
/// What the key final_rating_factor of either umbrella-individual says in its configuration file
inline constexpr const char *FINAL_RATING_FACTOR_HELP =
    "After the search the best settings are rated again, with this many times\n"
    "n_runs_per_candidate new runs each; they are ordered by these ratings alone, and the\n"
    "best one is rated once more, for the value that is reported (0: no such rating).\n"
    "Left out in a PARETO sorting mode, after a stop, and where a limit on time or\n"
    "evaluations leaves no room for it";

/******************************************************************************/
/** @brief A knob of a tuning description: a key of a configuration file the meta-optimization searches */
struct GMetaKnob {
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

/******************************************************************************/
/**
 * @brief A number of a tuning description
 * @param o The object @param name The member @return Its value
 * @throws GException if the object has no number of that name
 */
inline double tuningNumberOf(boost::json::object const &o, std::string_view name) {
    auto const *v = o.if_contains(name);
    Gem::Common::checkThat(
        v != nullptr and v->is_number(),
        "The tuning description lacks the number \"",
        std::string(name),
        "\""
    );
    return o.at(name).to_number<double>();
}

/**
 * @brief A text of a tuning description
 * @param o The object @param name The member @return Its value
 * @throws GException if the object has no text of that name
 */
inline std::string tuningStringOf(boost::json::object const &o, std::string_view name) {
    auto const *v = o.if_contains(name);
    Gem::Common::checkThat(
        v != nullptr and v->is_string(),
        "The tuning description lacks the text \"",
        std::string(name),
        "\""
    );
    return std::string(o.at(name).as_string());
}

/******************************************************************************/
/**
 * @brief The knobs of a tuning description, checked
 * @param t The tuning description
 * @return The knobs, in their order
 * @throws GException if "knobs" is missing or empty, or a knob is incomplete or does not fit
 */
inline std::vector<GMetaKnob> metaKnobsOf(boost::json::object const &t) {
    using Gem::Common::checkThat;
    auto const *list = t.if_contains("knobs");
    checkThat(list != nullptr and list->is_array(), "The tuning description has no list \"knobs\"");
    std::vector<GMetaKnob> knobs;
    for(auto const &v : list->as_array()) {
        checkThat(v.is_object(), "A knob of the tuning description must be a JSON object");
        boost::json::object const &k = v.as_object();
        std::string const type = tuningStringOf(k, "type");
        checkThat(
            type == "double" or type == "int",
            "A knob has the type \"",
            type,
            R"("; known are "double" and "int")"
        );
        std::string const scale = k.contains("scale") ? tuningStringOf(k, "scale") : "linear";
        checkThat(
            scale == "linear" or scale == "log",
            "A knob has the scale \"",
            scale,
            R"("; known are "linear" and "log")"
        );
        GMetaKnob knob{
            .file = tuningStringOf(k, "file"),
            .key = tuningStringOf(k, "key"),
            .is_integer = type == "int",
            .is_log = scale == "log",
            .lower = tuningNumberOf(k, "lower"),
            .upper = tuningNumberOf(k, "upper"),
            .init = tuningNumberOf(k, "init")
        };
        checkThat(
            knob.lower <= knob.init and knob.init <= knob.upper,
            "The knob ",
            knob.label(),
            " needs lower <= init <= upper"
        );
        const auto fits_int32 = [](double v) {
            return v == std::trunc(v) and v >= std::numeric_limits<std::int32_t>::min() and
                   v <= std::numeric_limits<std::int32_t>::max();
        };
        checkThat(
            not knob.is_integer or
                (fits_int32(knob.lower) and fits_int32(knob.init) and fits_int32(knob.upper)),
            "The knob ",
            knob.label(),
            R"( has the type "int": lower, init and upper are whole numbers of 32 bits)"
        );
        // A log scale searches each decade alike, so it needs a positive range of real numbers
        checkThat(
            not knob.is_log or (not knob.is_integer and knob.lower > 0.),
            "The knob ",
            knob.label(),
            R"( has the scale "log", which needs the type "double" and lower > 0)"
        );
        knobs.push_back(std::move(knob));
    }
    checkThat(not knobs.empty(), "The tuning description has no knob");
    return knobs;
}

/******************************************************************************/
/**
 * @brief The genome of the knobs: one labelled group per knob ("FILE:KEY"), an int32 group for
 * "int", a double group for "double", in the order of the knobs; a knob of the scale "log" is held
 * as log10 of its value
 * @param knobs The knobs
 * @return The genome
 */
inline Genome::GGenomeData metaKnobGenome(std::vector<GMetaKnob> const &knobs) {
    Genome::GGenomeBuilder b;
    for(auto const &knob : knobs) {
        if(knob.is_integer) {
            b.add<std::int32_t>(Genome::Bounds{
                                    .lower = static_cast<std::int32_t>(knob.lower),
                                    .upper = static_cast<std::int32_t>(knob.upper)
                                })
                .init(static_cast<std::int32_t>(knob.init))
                .label(knob.label());
        }
        else if(knob.is_log) {
            b.add<double>(
                 Genome::Bounds{.lower = std::log10(knob.lower), .upper = std::log10(knob.upper)}
            )
                .init(std::log10(knob.init))
                .label(knob.label());
        }
        else {
            b.add<double>(Genome::Bounds{.lower = knob.lower, .upper = knob.upper})
                .init(knob.init)
                .label(knob.label());
        }
    }
    return b.build();
}

/**
 * @brief The values of the knobs in their order: each channel of the genome holds its knobs in
 * that order (metaKnobGenome())
 * @param g The genome @param knobs The knobs
 * @return The values (a log-scaled knob's as 10 to the power of its genome value)
 */
inline std::vector<double>
metaKnobValues(Genome::GGenome const &g, std::vector<GMetaKnob> const &knobs) {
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
        // 10^log10(bound) may round to just outside the range
        values.push_back(
            knob.is_log ? std::clamp(std::pow(10., value), knob.lower, knob.upper) : value
        );
    }
    return values;
}

/**
 * @brief Sets the value at the path a/b of a JSON document, making the objects on the way
 * @param doc The document @param key The path @param value The value
 */
inline void setJsonAt(boost::json::object &doc, std::string const &key, boost::json::value value) {
    boost::json::object *o = &doc;
    auto const parts = Gem::Common::splitString(key, "/");
    for(std::size_t i = 0; i + 1 < parts.size(); ++i) {
        boost::json::value &next = (*o)[parts[i]];
        if(not next.is_object()) {
            next = boost::json::object();
        }
        o = &next.as_object();
    }
    (*o)[parts.back()] = std::move(value);
}

/******************************************************************************/

} /* namespace Gem::Geneva::Individuals */
