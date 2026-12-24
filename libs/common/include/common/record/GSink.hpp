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

// Standard header files go here
#include <concepts>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

// Boost header files go here

// Geneva header files go here
#include "common/record/GRecordTypes.hpp"

namespace Gem::Common::Record {

/******************************************************************************/
/**
 * What a sink is told about its stream when it is opened.
 */
struct GStreamInfo {
    std::string name;             ///< The name of the stream; a file sink names its file after it
    std::vector<GColumn> columns; ///< The columns, the automatic time column included
    std::filesystem::path directory; ///< The directory of the recorder when the stream was declared
    bool resume = false; ///< The stream continues a run that was resumed (GStreamOptions)
    std::string
        resume_column; ///< With resume: the column by which a file is cut back (GStreamOptions)
    double resume_after = 0.; ///< With resume: the last value of resumeColumn whose rows are kept
    std::filesystem::path csv_file; ///< The file of the stream's GCsvSink; empty if it has none
};

/******************************************************************************/
/**
 * Where the rows of a stream go. A stream calls its sinks under its own lock, one call at a time
 * and in this order: open() once, before the first rows; write() with the rows of each flush, in
 * the order they were appended; close() once, at the end of the stream -- only if open() was
 * called, and then also when open() threw (a sink must tolerate that); after such a failure the
 * stream takes no further row, and the sinks after the failed one are neither opened nor closed.
 * A sink belongs to its one stream, which owns it, and therefore needs no lock of its own. It
 * reports a failure by throwing; the stream passes the exception on to the caller of append() or
 * close().
 *
 * The framework ships GCsvSink, GJsonLinesSink and GTextSink. Another library or a program may add its own.
 */
class GSink {
public:
    /** @brief The default constructor */
    GSink() = default;
    /** @brief The destructor */
    virtual ~GSink() = default;

    GSink(GSink const &) = delete;
    GSink(GSink &&) = delete;
    GSink &operator=(GSink const &) = delete;
    GSink &operator=(GSink &&) = delete;

    /** @brief Prepares for the rows of a stream, before the first of them @param info The stream */
    virtual void open(GStreamInfo const &info) = 0;
    /** @brief Takes rows of the stream, in the order they were appended @param rows The rows */
    virtual void write(std::span<GRow const> rows) = 0;
    /** @brief Ends the stream: no row follows */
    virtual void close() = 0;
};

/******************************************************************************/
/**
 * @brief The sinks of a stream as a list (GStreamOptions::sinks). A list in braces cannot be written
 * with them: it copies its elements, and a std::unique_ptr is only moved.
 * @code
 * GStreamOptions{.sinks = sinkList(std::make_unique<GCsvSink>(), std::make_unique<GTextSink>())}
 * @endcode
 *
 * @tparam sink_type The types of the sinks
 * @param sinks The sinks, in the order in which the stream calls them
 * @return The list that owns them
 */
template <std::derived_from<GSink>... sink_type>
[[nodiscard]] std::vector<std::unique_ptr<GSink>> sinkList(std::unique_ptr<sink_type>... sinks) {
    std::vector<std::unique_ptr<GSink>> list;
    list.reserve(sizeof...(sinks));
    (list.push_back(std::move(sinks)), ...);
    return list;
}

/******************************************************************************/

} /* namespace Gem::Common::Record */
