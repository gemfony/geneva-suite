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

#include "common/record/GFileSink.hpp"

// Standard header files go here
#include <algorithm>
#include <fstream>
#include <istream>
#include <string>
#include <system_error>
#include <vector>

// Geneva header files go here
#include "common/GCommonHelperFunctions.hpp" // backupExistingFile()
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"

namespace Gem::Common::Record {

/******************************************************************************/
/**
 * Opens `<directory>/<stream name><extension>`, creating the directory when needed. An existing
 * file is appended to if the stream resumes and the file holds its columns; otherwise it is
 * backed up and a new file begun.
 *
 * @param info The stream
 */
void GFileSink::open(GStreamInfo const &info) {
    stream_columns_ = info.columns;
    path_ = this->fileFor(info);

    if(not info.directory.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(info.directory, ec);
        if(ec) {
            throw GException(
                GErrorStreamer() << "The directory " << info.directory.string()
                                 << " of the stream \"" << info.name
                                 << "\" could not be created: " << ec.message() << '\n'
            );
        }
    }

    const bool append = info.resume && std::filesystem::exists(path_) &&
                        this->holdsColumns_(path_, stream_columns_);
    if(not append) {
        Gem::Common::backupExistingFile(
            path_.string(),
            "GFileSink::open() of the stream \"" + info.name + "\": Warning!"
        );
    }

    if(append) {
        this->cutBack_(info);
    }
    out_.open(path_, append ? std::ios::app : std::ios::trunc);
    if(not out_) {
        throw GException(
            GErrorStreamer() << "The file " << path_.string() << " of the stream \"" << info.name
                             << "\" could not be opened" << '\n'
        );
    }
    if(not append) {
        this->writeStart_(out_, stream_columns_);
        out_.flush();
    }
}

/******************************************************************************/
/**
 * Cuts the file of a resumed stream back before it appends. A last row without its final line
 * break (a row cut by a crash) is never data: it is dropped, and the drop is logged. With a
 * resume column, the file is also cut back to its checkpoint: the lines a file begins with and
 * every row whose value in that column is at most the resume value are kept, the rows written
 * after the checkpoint and a row that cannot be read are dropped, and the log says how many. The file
 * is rewritten as a
 * whole, so that a crash in the middle leaves the old file or the new one; without a resume
 * column, only if a cut row was dropped.
 *
 * @param info The stream, with its resume column and value
 */
void GFileSink::cutBack_(GStreamInfo const &info) const {
    const auto at = std::ranges::find(stream_columns_, info.resume_column, &GColumn::name);
    const auto column = static_cast<std::size_t>(at - stream_columns_.begin());
    std::vector<std::string> kept;
    std::vector<std::string> unreadable;
    std::size_t n_later = 0;
    std::string line;
    {
        std::ifstream in(path_);
        for(std::size_t n = 0; this->readRecord_(in, line); ++n) {
            if(n < this->startLines_() || info.resume_column.empty()) {
                kept.push_back(line);
                continue;
            }
            const std::optional<double> value = this->numberIn_(line, column);
            if(value) {
                if(*value <= info.resume_after) {
                    kept.push_back(line);
                }
                else {
                    ++n_later;
                }
            }
            else {
                unreadable.push_back(line);
            }
        }
    }
    if(n_later > 0) {
        GEM_LOGGER << "The stream \"" << info.name << "\" resumes: " << n_later << " row(s) of "
                   << path_.string() << " written after the checkpoint (" << info.resume_column
                   << " > " << info.resume_after << ") are dropped." << '\n'
                   << GEM_LOGGING;
    }
    if(not unreadable.empty()) {
        GEM_LOGGER << "The stream \"" << info.name << "\" resumes: " << unreadable.size()
                   << " row(s) of " << path_.string()
                   << " are dropped, as they cannot be read or hold no number in the column "
                   << info.resume_column << ". The first one:" << '\n'
                   << unreadable.front() << '\n'
                   << GEM_WARNING;
    }
    // readRecord_() leaves a last row that was cut before its end in line
    if(not line.empty()) {
        GEM_LOGGER << "The stream \"" << info.name << "\" resumes: the last row of "
                   << path_.string() << " was cut before its end and is dropped:" << '\n'
                   << line << '\n'
                   << GEM_WARNING;
    }
    else if(info.resume_column.empty()) {
        return;
    }
    Gem::Common::replaceFileAtomically(
        path_,
        [&kept](std::ostream &out) {
            for(auto const &row : kept) {
                out << row << '\n';
            }
        },
        "GFileSink::open() of the stream \"" + info.name + "\""
    );
}

/******************************************************************************/
/**
 * Writes what begins a new file: by default nothing, the file begins with its first row.
 */
void GFileSink::writeStart_(
    [[maybe_unused]] std::ostream &out,
    [[maybe_unused]] std::vector<GColumn> const &columns
) { /* nothing */
}

/******************************************************************************/
/**
 * Whether an existing file holds the given columns: by default not, a file without a header cannot
 * be recognized as a stream's own (it is backed up and begun anew, as for a stream that does not
 * resume).
 */
bool GFileSink::holdsColumns_(
    [[maybe_unused]] std::filesystem::path const &existing,
    [[maybe_unused]] std::vector<GColumn> const &columns
) const {
    return false;
}

/******************************************************************************/
/**
 * The number of lines before the rows: by default none.
 */
std::size_t GFileSink::startLines_() const {
    return 0;
}

/******************************************************************************/
/**
 * The value of one column in a row, as a number: by default none, as a file that never resumes
 * (holdsColumns_()) is never cut back.
 */
std::optional<double> GFileSink::numberIn_(
    [[maybe_unused]] std::string const &line,
    [[maybe_unused]] std::size_t column
) const {
    return std::nullopt;
}

/******************************************************************************/
/**
 * Reads the next row of the file, or a line it begins with: by default one line. A kind of file
 * whose rows may span several lines (GCsvSink) reads such a row as a whole.
 *
 * @param in The file
 * @param record The text read, without its last line break
 * @return Whether a complete one was read; false at the end of the file, where record is then
 *         empty or holds a last row that was cut before its end
 */
bool GFileSink::readRecord_(std::istream &in, std::string &record) const {
    return std::getline(in, record) && not in.eof();
}

/******************************************************************************/
/**
 * Writes the rows, one line each, and flushes them to the file.
 *
 * @param rows The rows
 */
void GFileSink::write(std::span<GRow const> rows) {
    for(auto const &row : rows) {
        this->writeRow_(out_, row);
    }
    out_.flush();
    if(not out_) {
        throw GException(GErrorStreamer() << "Writing to " << path_.string() << " failed" << '\n');
    }
}

/******************************************************************************/
/**
 * Closes the file.
 */
void GFileSink::close() {
    out_.close();
}

/******************************************************************************/
/**
 * The file, once the sink is open.
 *
 * @return Its path
 */
std::filesystem::path const &GFileSink::path() const {
    return path_;
}

/******************************************************************************/
/**
 * The file this sink writes for a stream: `<directory>/<stream name><extension>`.
 *
 * @param info The stream
 * @return The path of the file
 */
std::filesystem::path GFileSink::fileFor(GStreamInfo const &info) const {
    return info.directory / (info.name + this->extension_());
}

/******************************************************************************/
/**
 * The columns of the stream, once the sink is open.
 *
 * @return They
 */
std::vector<GColumn> const &GFileSink::streamColumns_() const {
    return stream_columns_;
}

/******************************************************************************/

} /* namespace Gem::Common::Record */
