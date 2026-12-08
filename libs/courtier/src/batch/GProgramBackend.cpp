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

// Standard headers
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

// Boost headers
#include <boost/json.hpp>

// Geneva headers
#include "common/GCommonHelperFunctions.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GFileExchangeRun.hpp"
#include "common/GJsonIO.hpp"
#include "courtier/batch/GProgramBackendT.hpp"

namespace Gem::Courtier::Batch {

namespace {

/// The result document of a call in its run directory
constexpr std::string_view RESULT_FILE = "result.json";
/// The problem constants of a call in its run directory
constexpr std::string_view CONSTANTS_FILE = "constants.bin";

/**
 * @brief An argument naming a file in the run directory, for the program
 * @param option The option, e.g. "--input="
 * @param name The file's name in the run directory
 * @return The option with the file's absolute path
 */
std::string runFileArgument(std::string_view option, std::string_view name) {
    return std::string(option) + std::string(Gem::Common::RUN_DIRECTORY) + "/" + std::string(name);
}

/**
 * @brief The parameter document of a batch (docs/external-program.md, n_individuals the batch size)
 * @param parameters The values, row-major
 * @param n_items The items
 * @param dim The values of an item
 * @param n_results The results of an item
 * @param run_id The run id of the document
 * @return The document
 */
boost::json::object parameterDocument(
    std::span<const double> parameters,
    std::size_t n_items,
    std::size_t dim,
    std::size_t n_results,
    std::string_view run_id
) {
    boost::json::array individuals;
    for(std::size_t i = 0; i < n_items; ++i) {
        boost::json::array vars;
        for(const double value : parameters.subspan(i * dim, dim)) {
            vars.push_back(boost::json::object{{"value", value}, {"type", "double"}});
        }
        individuals.push_back(
            boost::json::object{{"nVars", dim}, {"vars", std::move(vars)}, {"n_results", n_results}}
        );
    }
    return boost::json::object{
        {"dataType", "run_parameters"},
        {"run_id", run_id},
        {"n_individuals", n_items},
        {"individuals", std::move(individuals)}
    };
}

/**
 * @brief Reads the result document of a batch into @p out; throws on a malformed document
 * @param text The document
 * @param command The command that wrote it, for messages
 * @param n_items The items
 * @param n_results The results of an item
 * @param out Receives the results and the failures of the invalid items
 */
void readResultDocument(
    const std::string &text,
    const std::string &command,
    std::size_t n_items,
    std::size_t n_results,
    ProgramBatchResults &out
) {
    const boost::json::value doc =
        Gem::Common::parseJsonString(text, "the result file of " + command);
    const boost::json::object &root = doc.as_object();
    const auto n_individuals = root.at("n_individuals").to_number<std::size_t>();
    const boost::json::array &individuals = root.at("individuals").as_array();
    if(n_individuals != n_items || individuals.size() != n_items) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "The result document has " << n_individuals << " individuals (" << individuals.size()
            << " entries), the batch " << n_items << '\n'
        );
    }
    for(std::size_t i = 0; i < n_items; ++i) {
        const boost::json::object &individual = individuals.at(i).as_object();
        if(not individual.at("isValid").as_bool()) {
            out.failures[i] =
                "The external program marked the candidate as invalid (isValid false)";
            continue;
        }
        const auto item_results = individual.at("n_results").to_number<std::size_t>();
        const boost::json::array &results = individual.at("results").as_array();
        if(item_results != n_results || results.size() != n_results) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "Individual " << i << " of the result document has " << item_results
                << " results (" << results.size() << " entries), expected " << n_results << '\n'
            );
        }
        for(std::size_t k = 0; k < n_results; ++k) {
            out.results[i * n_results + k] =
                results.at(k).as_object().at("rawResult").to_number<double>();
        }
    }
}

/**
 * @brief The reason of a failed call, with the command and the last lines of its output
 * @param what What happened
 * @param run The run
 * @return The reason
 */
std::string failureOf(const std::string &what, const Gem::Common::GFileExchangeResult &run) {
    std::ostringstream message;
    message << what << '\n' << "Command: " << run.program.command << '\n';
    if(not run.output_tail.empty()) {
        message << "Last lines of the program's output:" << '\n' << run.output_tail << '\n';
    }
    return message.str();
}

} // namespace

/******************************************************************************/
/**
 * The program is started without a shell; the custom options are split at whitespace into
 * separate arguments.
 */
ProgramBatchResults evaluateWithProgram(
    const GProgramBackendConfig &config,
    std::span<const double> parameters,
    std::size_t n_items,
    std::size_t dim,
    std::span<const std::byte> constants,
    std::size_t n_results,
    std::string_view run_id,
    std::string_view parameter_file
) {
    ProgramBatchResults out{
        .results = std::vector<double>(n_items * n_results, 0.),
        .failures = std::vector<std::string>(n_items)
    };
    const auto time_limit =
        std::chrono::ceil<std::chrono::seconds>(config.evaluation_time_limit.value);

    Gem::Common::GFileExchangeSpec spec;
    spec.program = config.program_name;
    std::istringstream words(config.custom_options.value_or(""));
    for(std::string word; words >> word;) {
        spec.arguments.push_back(std::move(word));
    }
    spec.arguments.emplace_back("--evaluate");
    spec.arguments.push_back(runFileArgument("--input=", parameter_file));
    spec.arguments.push_back(runFileArgument("--output=", RESULT_FILE));
    spec.inputs.emplace_back(
        parameter_file,
        Gem::Common::prettyPrintJson(parameterDocument(parameters, n_items, dim, n_results, run_id))
    );
    if(not constants.empty()) {
        spec.arguments.push_back(runFileArgument("--constants=", CONSTANTS_FILE));
        spec.inputs.emplace_back(
            CONSTANTS_FILE,
            std::string(reinterpret_cast<const char *>(constants.data()), constants.size())
        );
    }
    spec.result = RESULT_FILE;
    spec.limits.time_limit = time_limit;
    spec.keep = not config.remove_exec_temporaries;

    const auto run = Gem::Common::runWithFileExchange(spec, ".");

    // A failed call costs its batch, not the run: every item fails with the reason
    const auto fail_all = [&out](const std::string &reason) {
        for(std::string &failure : out.failures) {
            failure = reason;
        }
    };
    if(run.program.end != Gem::Common::ProgramEnd::EXITED || run.program.code != 0) {
        fail_all(failureOf(
            "The external program " + Gem::Common::howItEnded(run.program, time_limit),
            run
        ));
        return out;
    }
    if(not run.result) {
        fail_all(failureOf(
            "The external program exited with 0 but wrote no result file " +
                std::string(RESULT_FILE),
            run
        ));
        return out;
    }
    try {
        readResultDocument(*run.result, run.program.command, n_items, n_results, out);
    }
    catch(const std::exception &e) {
        std::ranges::fill(out.results, 0.);
        fail_all(failureOf(
            std::string("The result document of the external program is malformed: ") + e.what(),
            run
        ));
    }
    return out;
}

/******************************************************************************/

namespace {

/**
 * @brief Registers the program backend for both scalars under PROGRAM_BACKEND_NAME when the
 * library is loaded, as the backend registry's shipped backends do
 */
class GProgramBackendRegistrant {
public:
    /** @brief Registers the two forms of the backend */
    GProgramBackendRegistrant() {
        registerBackend<GProgramBackendT<double>>(std::string(PROGRAM_BACKEND_NAME));
        registerBackend<GProgramBackendT<float>>(std::string(PROGRAM_BACKEND_NAME));
    }
};

/// Registers the program backend when the library is loaded
const GProgramBackendRegistrant g_program_backend_registrant;

} // namespace

/******************************************************************************/

} /* namespace Gem::Courtier::Batch */
