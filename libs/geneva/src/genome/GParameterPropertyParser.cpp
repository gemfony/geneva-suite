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

#include "geneva/genome/GParameterPropertyParser.hpp"
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp" // parseWhole()
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Gem::Geneva::Genome {

namespace {

/**
 * @brief Aborts parsing with a message that reports the offending fragment
 * @param raw The (sub)string that could not be parsed
 */
[[noreturn]] void fail(std::string_view raw) {
    throw Gem::Common::GException(
        Gem::Common::GErrorStreamer()
        << "Could not parse parameter-property fragment: " << raw << '\n'
    );
}

/**
 * @brief Reads a token as a whole as a value of par_type (Gem::Common::parseWhole()), failing the
 * parse otherwise: a remainder ("1.5x"), a number out of range or of another kind ("1.5" for an
 * integer) and an empty token are refused. A bool is "true", "false", "1" or "0".
 *
 * @tparam par_type The type of the value
 * @param s The token to convert
 * @param raw The enclosing fragment, for the message
 * @return The value
 */
template <typename par_type>
par_type readToken(const std::string &s, const std::string &raw) {
    std::optional<par_type> value = Gem::Common::parseWhole<par_type>(s);
    if(not value) {
        fail(raw);
    }
    return *value;
}

/**
 * @brief Reads the optional step count of a spec: the tokens from @p first on. At most one
 * token may follow, and it must be an unsigned number; anything else -- a label, a name -- is
 * refused with a message that names it.
 *
 * @param tok The comma-split argument tokens of the spec
 * @param first The position of the step count in @p tok
 * @param raw The fragment, for the messages
 * @return The step count, or GPP_DEFAULT_N_STEPS if none is given
 */
std::size_t
readNSteps(const std::vector<std::string> &tok, std::size_t first, const std::string &raw) {
    for(std::size_t k = first; k < tok.size(); ++k) {
        if(not Gem::Common::parseWhole<std::size_t>(tok[k])) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "\"" << tok[k] << "\" in (" << raw << ") is not a step count." << '\n'
                << "A parameter-scan specification carries no label or name: a variable is"
                << " addressed by its index (a progress plot names its variables with"
                << " setVariableNames())." << '\n'
            );
        }
    }
    if(tok.size() > first + 1) {
        fail(raw);
    }
    return tok.size() == first + 1 ? readToken<std::size_t>(tok[first], raw) : GPP_DEFAULT_N_STEPS;
}

/**
 * @brief The specification of a numeric (d/f/i) parameter: index, lower and upper boundary, and
 * an optional step count (readNSteps())
 *
 * @tparam par_type double, float or std::int32_t
 * @param tok The comma-split argument tokens of the spec
 * @param raw The fragment, for the messages
 * @return The specification
 */
template <typename par_type>
ScanSpec<par_type> numericSpec(const std::vector<std::string> &tok, const std::string &raw) {
    if(tok.size() < 3) {
        fail(raw);
    }
    ScanSpec<par_type> spec{
        .index = readToken<std::size_t>(tok[0], raw),
        .lower_boundary = readToken<par_type>(tok[1], raw),
        .upper_boundary = readToken<par_type>(tok[2], raw)
    };
    if constexpr(std::is_floating_point_v<par_type>) {
        // The number reader takes "nan" and "inf" as numbers; no scan runs over such a range
        Gem::Common::checkThat(
            std::isfinite(spec.lower_boundary) and std::isfinite(spec.upper_boundary),
            "The boundaries in (",
            raw,
            ") are not both finite numbers."
        );
    }
    spec.n_steps = readNSteps(tok, 3, raw);
    return spec;
}

/**
 * @brief The specification of a boolean parameter: index[,lower,upper][,nSteps]. The step count
 * is the number of draws of a random scan; a grid visits the two values whatever it says.
 *
 * @param tok The comma-split argument tokens of the spec
 * @param raw The fragment, for the messages
 * @return The specification
 */
ScanSpec<bool> boolSpec(const std::vector<std::string> &tok, const std::string &raw) {
    if(tok.empty() || tok[0].empty()) {
        fail(raw);
    }
    ScanSpec<bool> spec{.index = readToken<std::size_t>(tok[0], raw), .upper_boundary = true};
    std::size_t n_steps_at = 1; // b(index[, nSteps])
    if(tok.size() >= 3) {       // b(index, lower, upper[, nSteps])
        spec.lower_boundary = readToken<bool>(tok[1], raw);
        spec.upper_boundary = readToken<bool>(tok[2], raw);
        n_steps_at = 3;
    }
    spec.n_steps = readNSteps(tok, n_steps_at, raw);
    return spec;
}

/**
 * @brief Splits a description into its (type, content) fragments of the form type'('content')',
 * separated by whitespace or commas
 * @param s The description
 * @return The fragments in the order of the description
 * @throws GException for a type letter that is none or a missing parenthesis
 */
std::vector<std::pair<char, std::string>> fragments(std::string_view s) {
    std::vector<std::pair<char, std::string>> result;
    std::size_t i = 0;
    const auto skip_sep = [&] {
        while(i < s.size() && std::string_view(" \t\n\r,").contains(s[i])) {
            ++i;
        }
    };
    skip_sep();
    while(i < s.size()) {
        if(not std::string_view("dfibs").contains(s[i])) {
            fail(s.substr(i));
        }
        const char type = s[i++];
        if(i >= s.size() || s[i] != '(') {
            fail(s.substr(i));
        }
        const std::size_t close = s.find(')', ++i);
        if(close == std::string_view::npos) {
            fail(s);
        }
        result.emplace_back(type, std::string(s.substr(i, close - i)));
        i = close + 1;
        skip_sep();
    }
    return result;
}

} /* anonymous namespace */

/******************************************************************************/
/**
 * Reads the description of a parameter scan; the grammar is documented at the declaration.
 */
ScanSpecs parseScanSpecs(std::string_view description) {
    ScanSpecs specs;
    std::size_t n_simple_scans = 0;
    for(auto const &[type, content] : fragments(description)) {
        // The fields by position, empty ones kept: "d(0,,1)" is refused, not read as "d(0,1)"
        const std::vector<std::string> tok = Gem::Common::splitFields(content, ",");
        switch(type) {
        case 'd':
            specs.d.push_back(numericSpec<double>(tok, content));
            break;
        case 'f':
            specs.f.push_back(numericSpec<float>(tok, content));
            break;
        case 'i':
            specs.i.push_back(numericSpec<std::int32_t>(tok, content));
            break;
        case 'b':
            specs.b.push_back(boolSpec(tok, content));
            break;
        default: // 's', the only other letter fragments() lets through
            if(tok.empty()) {
                fail(content);
            }
            specs.simple_scan_items = readToken<std::size_t>(tok[0], content);
            ++n_simple_scans;
        }
    }

    Gem::Common::checkThat(
        n_simple_scans <= 1,
        "Found ",
        n_simple_scans,
        " simple scan entries where a maximum of 1 is allowed"
    );
    if(specs.simple_scan_items &&
       (not specs.d.empty() || not specs.f.empty() || not specs.i.empty() || not specs.b.empty())) {
        GEM_LOGGER << "You have specified both a simple-scan component and explicit" << '\n'
                   << "scan-components. The explicit components will be discarded." << '\n'
                   << GEM_WARNING;
        specs = ScanSpecs{.simple_scan_items = specs.simple_scan_items};
    }
    return specs;
}

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
