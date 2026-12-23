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
 * @file
 * A tiny external evaluator for the tests of the program backend. Called with
 * `[options] --evaluate --input=FILE --output=FILE [--constants=FILE]`, it reads the parameter
 * document of a batch and writes the result document: result k of an item is the sum of the
 * squares of its values plus k, plus the double in the constants file if there is one. With
 * --negative-invalid an item whose first value is negative is marked invalid. Other options choose a
 * misbehaviour: --crash exits with 3, --sleep waits 30 s, --garbage writes a malformed document,
 * --silent writes none.
 */

// Standard headers
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

// Boost headers
#include <boost/json.hpp>

namespace {

/**
 * @brief The text of a file
 * @param path The file
 * @return Its content
 */
std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/** @brief What the command line asks for */
struct Call {
    std::string input;             ///< The parameter document
    std::string output;            ///< The result document
    std::string constants;         ///< The problem constants (empty: none)
    std::string misbehaviour;      ///< --crash, --sleep, --garbage, --silent, or empty
    bool negative_invalid = false; ///< Whether an item with a negative first value is invalid
    bool negative_nan = false;     ///< Whether the results of such an item are NaN
};

/**
 * @brief Reads the command line
 * @param args The arguments after the program's name
 * @return The call
 */
Call readCall(std::span<char *const> args) {
    Call call;
    for(const std::string_view arg : args) {
        if(arg.starts_with("--input=")) {
            call.input = arg.substr(8);
        }
        else if(arg.starts_with("--output=")) {
            call.output = arg.substr(9);
        }
        else if(arg.starts_with("--constants=")) {
            call.constants = arg.substr(12);
        }
        else if(arg == "--negative-invalid") {
            call.negative_invalid = true;
        }
        else if(arg == "--negative-nan") {
            call.negative_nan = true;
        }
        else if(arg != "--evaluate") {
            call.misbehaviour = arg;
        }
    }
    return call;
}

/**
 * @brief The result document for the parameter document @p doc
 * @param doc The parameter document
 * @param offset Added to every result
 * @param call Whether an item with a negative first value is invalid, or has the result NaN
 * @return The result document
 */
boost::json::object resultDocument(const boost::json::value &doc, double offset, const Call &call) {
    const boost::json::array &individuals = doc.at("individuals").as_array();
    boost::json::array out;
    for(const boost::json::value &individual : individuals) {
        const boost::json::array &vars = individual.at("vars").as_array();
        const auto n_results = individual.at("n_results").to_number<std::size_t>();
        double sum = 0.;
        for(const boost::json::value &var : vars) {
            const auto value = var.at("value").to_number<double>();
            sum += value * value;
        }
        const bool negative = not vars.empty() && vars.at(0).at("value").to_number<double>() < 0.;
        const bool valid = not(call.negative_invalid && negative);
        if(call.negative_nan && negative) {
            sum = std::numeric_limits<double>::quiet_NaN();
        }
        boost::json::array results;
        for(std::size_t k = 0; k < n_results; ++k) {
            results.push_back(
                boost::json::object{{"rawResult", sum + static_cast<double>(k) + offset}}
            );
        }
        out.push_back(
            boost::json::object{{"isValid", valid}, {"n_results", n_results}, {"results", results}}
        );
    }
    return boost::json::object{
        {"dataType", "run_results"},
        {"run_id", "0"},
        {"n_individuals", individuals.size()},
        {"individuals", out}
    };
}

} // namespace

int main(int argc, char *const *argv) {
    const Call call =
        readCall(std::span<char *const>(argv + 1, static_cast<std::size_t>(argc - 1)));
    if(call.misbehaviour == "--crash") {
        std::cerr << "the evaluator gives up on this batch\n" << std::flush;
        return 3;
    }
    if(call.misbehaviour == "--sleep") {
        std::this_thread::sleep_for(std::chrono::seconds(30));
    }
    if(call.misbehaviour == "--silent") {
        return 0;
    }
    if(call.misbehaviour == "--garbage") {
        std::ofstream(call.output) << "{ this is not JSON";
        return 0;
    }

    double offset = 0.;
    if(not call.constants.empty()) {
        const std::string bytes = readFile(call.constants);
        if(bytes.size() == sizeof(double)) {
            std::memcpy(&offset, bytes.data(), sizeof(double));
        }
    }
    // Parsed with full precision, so that every value reads back as it was written
    boost::json::parse_options precise;
    precise.numbers = boost::json::number_precision::precise;
    // A NaN is written as Python's json.dump writes it: NaN, not null
    boost::json::serialize_options as_python;
    as_python.allow_infinity_and_nan = true;
    std::ofstream(call.output) << boost::json::serialize(
        resultDocument(boost::json::parse(readFile(call.input), {}, precise), offset, call),
        as_python
    );
    return 0;
}
