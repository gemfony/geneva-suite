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

#include "common/record/GJsonLinesSink.hpp"

// Standard header files go here
#include <cmath>
#include <format>
#include <fstream>
#include <string_view>
#include <type_traits>
#include <variant>

// Boost header files go here
#include <boost/json.hpp>

// Geneva header files go here
#include "common/GJsonIO.hpp" // parseJsonString()

namespace Gem::Common::Record {

/******************************************************************************/
/**
 * The extension of a JSON Lines file.
 *
 * @return ".jsonl"
 */
std::string GJsonLinesSink::extension_() const {
    return ".jsonl";
}

/******************************************************************************/
/**
 * Writes one row as one JSON object on one line, its members the columns in column order.
 *
 * @param out The file
 * @param row The row
 */
void GJsonLinesSink::writeRow_(std::ostream &out, GRow const &row) {
    auto const &columns = this->streamColumns_();
    std::string line = "{";
    for(std::size_t i = 0; i < row.size(); ++i) {
        line += (i == 0 ? "" : ",") +
                boost::json::serialize(boost::json::string_view(columns.at(i).name)) + ":";
        std::visit(
            [&line](auto const &value) {
                using V = std::remove_cvref_t<decltype(value)>;
                if constexpr(std::is_same_v<V, bool>) {
                    line += value ? "true" : "false";
                }
                else if constexpr(std::is_same_v<V, std::string>) {
                    line += boost::json::serialize(boost::json::string_view(value));
                }
                else if constexpr(std::is_same_v<V, GTimeStamp>) {
                    line += boost::json::serialize(
                        boost::json::string_view(std::format("{:%FT%TZ}", value))
                    );
                }
                else if constexpr(std::is_same_v<V, double>) {
                    line += std::isfinite(value) ? std::format("{}", value) : std::string("null");
                }
                else {
                    line += std::format("{}", value);
                }
            },
            row[i]
        );
    }
    line += '}';
    out << line << '\n';
}

/******************************************************************************/
/**
 * Whether the members of the first object of an existing file are the columns, in their order.
 *
 * @param existing The file
 * @param columns The columns
 * @return Whether they are
 */
bool GJsonLinesSink::holdsColumns_(
    std::filesystem::path const &existing,
    std::vector<GColumn> const &columns
) const {
    std::ifstream in(existing);
    std::string first;
    if(not std::getline(in, first)) {
        return false;
    }
    try {
        boost::json::value const jv = Gem::Common::parseJsonString(first, existing.string());
        if(not jv.is_object()) {
            return false;
        }
        auto const &object = jv.as_object();
        if(object.size() != columns.size()) {
            return false;
        }
        std::size_t i = 0;
        for(auto const &member : object) {
            if(member.key() != columns[i++].name) {
                return false;
            }
        }
        return true;
    }
    catch(std::exception const &) {
        return false; // not a JSON object: not this stream's file
    }
}

/******************************************************************************/
/**
 * The value of one column of a JSON Lines row, as a number.
 *
 * @param line The line of the row
 * @param column The position of the column
 * @return The value; none if the line is no JSON object (a row cut by a crash), lacks the column,
 *         or its value is no number
 */
std::optional<double> GJsonLinesSink::numberIn_(std::string const &line, std::size_t column) const {
    try {
        boost::json::value const jv = Gem::Common::parseJsonString(line);
        if(not jv.is_object()) {
            return std::nullopt;
        }
        auto const *value = jv.as_object().if_contains(this->streamColumns_().at(column).name);
        if(value == nullptr || not value->is_number()) {
            return std::nullopt;
        }
        return value->to_number<double>();
    }
    catch(std::exception const &) {
        return std::nullopt; // not a JSON object: a row cut by a crash
    }
}

/******************************************************************************/

} /* namespace Gem::Common::Record */
