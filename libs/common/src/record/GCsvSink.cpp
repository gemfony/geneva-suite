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

#include "common/record/GCsvSink.hpp"

// Standard header files go here
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <format>
#include <fstream>
#include <istream>
#include <sstream>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "common/GCommonHelperFunctionsT.hpp" // parseWhole()

namespace Gem::Common::Record {

namespace {

/** @brief The words of a bool in a field */
constexpr std::string_view TRUE_WORD = "true";
constexpr std::string_view FALSE_WORD = "false";
/** @brief A time stamp in a field, as std::format writes it: ISO 8601, in UTC */
constexpr std::string_view TIME_STAMP_FIELD = "{:%FT%TZ}";

/******************************************************************************/
/**
 * @brief The header line of the columns, without its line break
 * @param columns The columns
 * @return Their names, separated by commas
 */
std::string headerLine(std::vector<GColumn> const &columns) {
    std::string line;
    for(std::size_t i = 0; i < columns.size(); ++i) {
        line += (i == 0 ? "" : ",") + csvField(columns[i].name);
    }
    return line;
}

/******************************************************************************/
/**
 * @brief Reads one CSV record (RFC 4180): a line, and while a quoted field of it is open, the
 * lines that follow, joined by their line breaks. The one reader of a record of a CSV file. A record
 * ends with a line feed, as GCsvSink writes it, or with CR LF, as the RFC has it; a CR inside a quoted
 * field belongs to the text.
 * @param in The file
 * @param record The record, without its last line break
 * @return Whether a complete record was read; false at the end of the file, and for a last record
 *         that ends before its line break (a row cut by a crash)
 */
bool readCsvRecord(std::istream &in, std::string &record) {
    if(not std::getline(in, record)) {
        return false;
    }
    auto quotes = std::ranges::count(record, '"');
    for(std::string more; quotes % 2 != 0 && not in.eof() && std::getline(in, more);) {
        quotes += std::ranges::count(more, '"');
        record += '\n';
        record += more;
    }
    if(in.eof() || quotes % 2 != 0) {
        return false;
    }
    if(record.ends_with('\r')) { // no quoted field is open: the CR is part of the line break
        record.pop_back();
    }
    return true;
}

/******************************************************************************/
/**
 * @brief The fields of a CSV record, by RFC 4180
 * @param line The record (readCsvRecord())
 * @return Its fields, unquoted
 */
std::vector<std::string> fieldsOf(std::string_view line) {
    std::vector<std::string> fields(1);
    bool quoted = false;
    for(std::size_t i = 0; i < line.size(); ++i) {
        char const c = line[i];
        if(quoted && c == '"' && i + 1 < line.size() && line[i + 1] == '"') {
            fields.back() += '"';
            ++i;
        }
        else if(c == '"') {
            quoted = not quoted;
        }
        else if(c == ',' && not quoted) {
            fields.emplace_back();
        }
        else {
            fields.back() += c;
        }
    }
    return fields;
}

/******************************************************************************/
/**
 * @brief The value of a field, read as GCsvSink::writeRow_() writes a value of its column type
 * @param field The field (fieldsOf())
 * @param type The type of its column
 * @return The value; none if the field is no value of that type
 */
std::optional<GValue> valueOf(std::string const &field, ColumnType type) {
    switch(type) {
    case ColumnType::INTEGER:
        return parseWhole<std::int64_t>(field);
    case ColumnType::UNSIGNED:
        return parseWhole<std::uint64_t>(field);
    case ColumnType::FLOATING:
        return parseWhole<double>(field);
    case ColumnType::BOOLEAN:
        if(field == TRUE_WORD || field == FALSE_WORD) {
            return GValue(std::in_place_index<3>, field == TRUE_WORD);
        }
        return std::nullopt;
    case ColumnType::TEXT:
        return GValue(std::in_place_index<4>, field);
    case ColumnType::TIMESTAMP: {
        auto const stamp = parseTimeStamp(field);
        if(not stamp) {
            return std::nullopt;
        }
        return GValue(std::in_place_index<5>, *stamp);
    }
    }
    return std::nullopt;
}

/******************************************************************************/
/**
 * @brief Reads the header of a CSV file and tells whether it is that of the columns
 * @param in The file, at its beginning
 * @param columns The columns
 * @return Whether it is
 */
bool hasHeader(std::istream &in, std::vector<GColumn> const &columns) {
    std::string first;
    return readCsvRecord(in, first) && first == headerLine(columns);
}

} /* namespace */

/******************************************************************************/
/**
 * A field as RFC 4180 has it: enclosed in double quotes (and a double quote written twice)
 * when it holds a comma, a double quote or a line break, or begins or ends with a space
 * @param text The field
 * @return The field as written
 */
std::string csvField(std::string_view text) {
    const bool quote = text.find_first_of(",\"\r\n") != std::string_view::npos ||
                       (not text.empty() && (text.front() == ' ' || text.back() == ' ' ||
                                             text.front() == '\t' || text.back() == '\t'));
    if(not quote) {
        return std::string(text);
    }
    std::string out = "\"";
    for(char const c : text) {
        if(c == '"') {
            out += '"';
        }
        out += c;
    }
    out += '"';
    return out;
}

/******************************************************************************/
/**
 * The next row of a CSV text (RFC 4180): a line, or several lines where a quoted field holds a line
 * break. A row ends with a line feed or with CR LF. The header line is a row like any other.
 *
 * A last row without a line break is taken as cut (a crash ended its writing) and not returned; the
 * RFC allows such a row, so a text of another program that ends without a line break lacks its last
 * row here unless one is appended.
 *
 * @param in The text, at the beginning of a row
 * @return The row's fields, unquoted; none at the end of the text and for a last row without its line
 *         break
 */
std::optional<std::vector<std::string>> readCsvRow(std::istream &in) {
    std::string record;
    if(not readCsvRecord(in, record)) {
        return std::nullopt;
    }
    return fieldsOf(record);
}

/******************************************************************************/
/**
 * A time stamp in the form TIME_STAMP_FIELD writes it, ISO 8601 in UTC
 * ("2026-11-21T22:15:03.123456789Z", the fraction of a second as long as the clock's precision):
 * through std::chrono::parse where the standard library has it (__cpp_lib_chrono 201907), else
 * through Detail::parseTimeStampFallback() (libc++).
 *
 * @param text The time stamp
 * @return The time stamp; none if @p text is no time stamp of this form
 */
std::optional<GTimeStamp> parseTimeStamp(std::string_view text) {
#if __cpp_lib_chrono >= 201907L
    std::istringstream in{std::string(text)};
    GTimeStamp stamp;
    in >> std::chrono::parse(
              std::string(TIME_STAMP_FIELD.substr(2, TIME_STAMP_FIELD.size() - 3)),
              stamp
          );
    if(in.fail() || in.peek() != std::istringstream::traits_type::eof()) {
        return std::nullopt;
    }
    return stamp;
#else
    return Detail::parseTimeStampFallback(text);
#endif
}

/******************************************************************************/
/**
 * A time stamp in the form TIME_STAMP_FIELD writes it, "YYYY-MM-DDThh:mm:ss[.fraction]Z", read
 * field by field, for a standard library without std::chrono::parse. Digits of the fraction beyond
 * the clock's precision are dropped.
 *
 * @param text The time stamp
 * @return The time stamp; none if @p text is no time stamp of this form
 */
std::optional<GTimeStamp> Detail::parseTimeStampFallback(std::string_view text) {
    char const *pos = text.data();
    char const *const end = text.data() + text.size();
    // Reads a number of exactly `digits` digits (any number of digits, with a sign, if 0)
    auto const number = [&](int &value, std::size_t digits) {
        auto const [ptr, ec] = std::from_chars(pos, end, value);
        bool const ok =
            ec == std::errc{} && (digits == 0 || (std::cmp_equal(ptr - pos, digits) && value >= 0));
        pos = ptr;
        return ok;
    };
    auto const separator = [&](char c) {
        if(pos == end || *pos != c) {
            return false;
        }
        ++pos;
        return true;
    };

    int year{};
    int month{};
    int day{};
    int hour{};
    int minute{};
    int second{};
    if(not(number(year, 0) && separator('-') && number(month, 2) && separator('-') &&
           number(day, 2) && separator('T') && number(hour, 2) && separator(':') &&
           number(minute, 2) && separator(':') && number(second, 2))) {
        return std::nullopt;
    }
    std::chrono::nanoseconds fraction{};
    if(pos != end && *pos == '.') {
        ++pos;
        char const *const first = pos;
        std::int64_t scale = 100'000'000;
        for(; pos != end && *pos >= '0' && *pos <= '9'; ++pos, scale /= 10) {
            fraction += std::chrono::nanoseconds{(*pos - '0') * scale};
        }
        if(pos == first) {
            return std::nullopt;
        }
    }
    if(not separator('Z') || pos != end) {
        return std::nullopt;
    }
    std::chrono::year_month_day const date{
        std::chrono::year{year},
        std::chrono::month{static_cast<unsigned>(month)},
        std::chrono::day{static_cast<unsigned>(day)}
    };
    if(not date.ok() || hour > 23 || minute > 59 || second > 59) {
        return std::nullopt;
    }
    return std::chrono::floor<GTimeStamp::duration>(
        std::chrono::sys_days{date} + std::chrono::hours{hour} + std::chrono::minutes{minute} +
        std::chrono::seconds{second} + fraction
    );
}

/******************************************************************************/
/**
 * The rows of a CSV file that a GCsvSink wrote for the given columns: its header must be
 * theirs. A row is read as a whole, also where a text of it spans several lines; a row with
 * another number of fields, and a last row without its line break (a row cut by a crash), is
 * left out.
 *
 * @param file The file
 * @param columns The columns of the stream
 * @return The fields of each row, as text, in column order; none if there is no such file
 */
std::optional<std::vector<std::vector<std::string>>>
GCsvSink::readRows(std::filesystem::path const &file, std::vector<GColumn> const &columns) {
    std::ifstream in(file);
    if(not hasHeader(in, columns)) {
        return std::nullopt;
    }
    std::vector<std::vector<std::string>> rows;
    while(auto fields = readCsvRow(in)) {
        if(fields->size() == columns.size()) {
            rows.push_back(std::move(*fields));
        }
    }
    return rows;
}

/******************************************************************************/
/**
 * The rows of a CSV file that a GCsvSink wrote for the given columns, as values of their types:
 * the inverse of writeRow_(). The rows are those of readRows(); a row with a field that is no
 * value of its column's type (a file edited by hand) is left out.
 *
 * @param file The file
 * @param columns The columns of the stream
 * @return The values of each row, in column order; none if there is no such file
 */
std::optional<std::vector<GRow>>
GCsvSink::readValues(std::filesystem::path const &file, std::vector<GColumn> const &columns) {
    const auto rows = readRows(file, columns);
    if(not rows) {
        return std::nullopt;
    }
    std::vector<GRow> values;
    for(auto const &fields : *rows) {
        GRow row;
        for(std::size_t i = 0; i < columns.size(); ++i) {
            auto value = valueOf(fields[i], columns[i].type);
            if(not value) {
                break;
            }
            row.push_back(std::move(*value));
        }
        if(row.size() == columns.size()) {
            values.push_back(std::move(row));
        }
    }
    return values;
}

/******************************************************************************/
/**
 * The extension of a CSV file.
 *
 * @return ".csv"
 */
std::string GCsvSink::extension_() const {
    return ".csv";
}

/******************************************************************************/
/**
 * Writes the header line.
 *
 * @param out The file
 * @param columns The columns
 */
void GCsvSink::writeStart_(std::ostream &out, std::vector<GColumn> const &columns) {
    out << headerLine(columns) << '\n';
}

/******************************************************************************/
/**
 * Writes one row as one line.
 *
 * @param out The file
 * @param row The row
 */
void GCsvSink::writeRow_(std::ostream &out, GRow const &row) {
    std::string line;
    for(std::size_t i = 0; i < row.size(); ++i) {
        if(i > 0) {
            line += ',';
        }
        std::visit(
            [&line](auto const &value) {
                using V = std::remove_cvref_t<decltype(value)>;
                if constexpr(std::is_same_v<V, bool>) {
                    line += value ? TRUE_WORD : FALSE_WORD;
                }
                else if constexpr(std::is_same_v<V, std::string>) {
                    line += csvField(value);
                }
                else if constexpr(std::is_same_v<V, GTimeStamp>) {
                    line += std::format(TIME_STAMP_FIELD, value);
                }
                else { // the integers and double: the shortest form that reads back unchanged
                    line += std::format("{}", value);
                }
            },
            row[i]
        );
    }
    out << line << '\n';
}

/******************************************************************************/
/**
 * Whether the header line of an existing file is that of the columns.
 *
 * @param existing The file
 * @param columns The columns
 * @return Whether it is
 */
bool GCsvSink::holdsColumns_(
    std::filesystem::path const &existing,
    std::vector<GColumn> const &columns
) const {
    std::ifstream in(existing);
    return hasHeader(in, columns);
}

/******************************************************************************/
/**
 * Reads the next CSV record, also one whose quoted text spans several lines (readCsvRecord()).
 *
 * @param in The file
 * @param record The record, without its last line break
 * @return Whether a complete one was read
 */
bool GCsvSink::readRecord_(std::istream &in, std::string &record) const {
    return readCsvRecord(in, record);
}

/******************************************************************************/
/**
 * A CSV file begins with its header line.
 *
 * @return 1
 */
std::size_t GCsvSink::startLines_() const {
    return 1;
}

/******************************************************************************/
/**
 * The value of one column of a CSV row, as a number.
 *
 * @param line The row (readRecord_())
 * @param column The position of the column
 * @return The value; none if the row has another number of fields than the stream has columns
 *         (a row cut by a crash) or the field is no number
 */
std::optional<double> GCsvSink::numberIn_(std::string const &line, std::size_t column) const {
    const std::vector<std::string> fields = fieldsOf(line);
    if(fields.size() != this->streamColumns_().size() || column >= fields.size()) {
        return std::nullopt;
    }
    return parseWhole<double>(fields[column]);
}

/******************************************************************************/

} /* namespace Gem::Common::Record */
