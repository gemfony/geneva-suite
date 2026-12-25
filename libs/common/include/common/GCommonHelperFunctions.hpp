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

// Standard headers go here
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <optional>
#include <source_location>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <typeinfo>
#include <utility>
#include <vector>

// Geneva headers go here
#include "common/GCommonEnums.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"

namespace Gem::Common {

namespace Detail {
/**
 * @brief The text of a number without a leading '+', which std::from_chars does not know ("+-1" stays
 * as it is and is refused)
 * @param number The text @return The text from its sign '-' or its first digit on
 */
[[nodiscard]] constexpr std::string_view withoutPlus(std::string_view number) {
    return number.starts_with('+') && not number.substr(1).starts_with('-') ? number.substr(1)
                                                                            : number;
}
} /* namespace Detail */

/******************************************************************************/
/**
 * @brief Touches a file in a given path, optionally appending content, and returns its last-write
 * time; an existing file keeps its content.
 */
std::filesystem::file_time_type touchTime(
    std::filesystem::path const &path,
    std::string const &content = "",
    bool remove_if_not_present = false
);

/******************************************************************************/
/**
 * @brief Whether a file was modified after a time: a file that does not exist was not (a user may
 * create it only to signal, as a termination file).
 */
[[nodiscard]] bool
modifiedAfter(std::filesystem::path const &path, std::filesystem::file_time_type since);

/******************************************************************************/
/**
 * @brief The number of hardware threads assigned to this process (its affinity mask on Linux).
 */
unsigned int getNHardwareThreads();

/******************************************************************************/
/**
 * @brief 64 random bits for identifiers, from an engine per thread seeded with 256 bits of
 * std::random_device.
 */
[[nodiscard]] std::uint64_t randomBits64();

/******************************************************************************/
/**
 * @brief Loads textual (ASCII) data from an external file.
 */
std::string loadTextDataFromFile(std::filesystem::path const &p);

/******************************************************************************/
/**
 * @brief Loads textual (ASCII) data from an external file, putting it line by line into a std::vector.
 */
std::vector<std::string> loadTextLinesFromFile(std::filesystem::path const &p);

/******************************************************************************/
/**
 * @brief How a program started by runExternalCommand() ended
 */
enum class ProgramEnd {
    EXITED,        ///< it ended by itself with an exit status
    SIGNALLED,     ///< a signal ended it that runExternalCommand() did not send
    TIME_LIMIT,    ///< runExternalCommand() ended it: the time limit was reached
    STOP_REQUEST,  ///< a stop was requested (stopRequested()) while it ran
    OUTPUT_SILENCE ///< runExternalCommand() ended it: it wrote no output for too long
};

/******************************************************************************/
/**
 * @brief What runExternalCommand() may do besides waiting for the program to end
 */
struct GProgramLimits {
    /** @brief The program's working directory; empty: the caller's */
    std::filesystem::path working_directory;
    /** @brief Wall-clock time after which the program is ended; 0: none */
    std::chrono::seconds time_limit{0};
    /**
     * @brief Time without new output (standard output or standard error) after which the program
     * is ended; 0: none. Needs an output file, whose size is watched: output written to a file is
     * block-buffered by most programs, so a program under this limit must flush each line it
     * writes (or write enough), else its output reaches the file late and it may be ended though
     * it works.
     */
    std::chrono::seconds output_silence_limit{0};
    /** @brief Whether a stop request (stopRequested()) ends the program */
    bool end_on_stop_request = false;
    /** @brief Time between SIGTERM and SIGKILL when the program is ended */
    std::chrono::seconds grace{10};
};

/******************************************************************************/
/**
 * @brief How a program started by runExternalCommand() ended, for the caller's decision and messages
 */
struct GProgramResult {
    /** @brief How it ended */
    ProgramEnd end = ProgramEnd::EXITED;
    /** @brief The exit status, or the number of the signal that ended it */
    int code = 0;
    /** @brief The command as a shell would show it, for messages only */
    std::string command;
    /** @brief Wall-clock time from the start to the end */
    std::chrono::duration<double> duration{};
};

/******************************************************************************/
/**
 * @brief Runs an external program and waits for it to end, within the given limits.
 *
 * The program is started directly, without a shell: each element of the argument list reaches it as
 * one argument, unchanged -- spaces and quotes included. Shell syntax (pipes, redirections, \$VAR,
 * globs, quoting) is therefore not interpreted; a program that needs it is given a script to run. A
 * program name without a directory part is looked up in PATH; a relative path is taken relative to
 * the caller's working directory, also when the program runs in another one. Standard input is
 * inherited; standard output and standard error go to the output file when one is given, otherwise
 * they are inherited. It changes no process-wide signal disposition; several threads may call it at
 * once.
 *
 * A program that reaches the time limit, that writes no new output for the output silence limit,
 * or that runs when a stop is requested and the limits say end_on_stop_request, gets SIGTERM and,
 * if it is still running after the grace, SIGKILL. The output silence limit needs an output file:
 * without one, a set limit is refused. The
 * program stays in the caller's process group, so Ctrl-C and a hangup of the terminal reach it too;
 * a program that starts further programs passes SIGTERM on to them (or replaces itself with exec),
 * otherwise they outlive it. With end_on_stop_request a program that ends while a stop is requested
 * counts as ended by the stop request even if it exited by itself: a batch system's warning may have
 * reached it as well, and what it wrote may be incomplete. endExternalProgramsNow() ends every
 * program it runs, whatever the limits say, and after it no program is started any more.
 */
GProgramResult runExternalCommand(
    std::filesystem::path const &program,
    std::vector<std::string> const &arguments,
    std::filesystem::path const &command_output_file_name,
    GProgramLimits const &limits = {}
);

/******************************************************************************/
/**
 * @brief Ends every program that runExternalCommand() runs in this process now, whatever its limits
 * say, and lets no further one start: for a process about to leave whose programs' results are not
 * needed (a user such as courtier's client after the end of the run), so that no program outlives it
 * and none runs in a directory the process removes as it leaves.
 *
 * Each program gets SIGTERM; one still running after @p grace gets SIGKILL. Only the program
 * runExternalCommand() started is signalled: a program that starts further programs passes SIGTERM
 * on to them (or replaces itself with exec), otherwise they outlive it. The call returns once every
 * program has ended, at most about a second after the SIGKILL; from then on runExternalCommand()
 * refuses to start a program. Several threads may call it; it never throws.
 */
void endExternalProgramsNow(std::chrono::seconds grace) noexcept;

/******************************************************************************/
/**
 * @brief An external program that failed, with what is known of its end: thrown by a caller of
 * runExternalCommand() that cannot go on without the program's result, so that a handler can tell
 * the exit status or the signal and the end of the program's output apart from the message (a
 * user such as courtier's processing passes them on with the failed evaluation).
 */
class GProgramFailure : public GException {
public:
    /**
     * @brief @param what The message @param run How the program ended
     * @param output_tail The last lines of its output (empty if not known)
     */
    GProgramFailure(const std::string &what, GProgramResult run, std::string output_tail)
      : GException(what)
      , run_(std::move(run))
      , output_tail_(std::move(output_tail)) { /* nothing */
    }
    /** @brief @return How the program ended */
    [[nodiscard]] const GProgramResult &run() const noexcept {
        return run_;
    }
    /** @brief @return The last lines of the program's output (empty if not known) */
    [[nodiscard]] const std::string &outputTail() const noexcept {
        return output_tail_;
    }

private:
    GProgramResult run_;      ///< How the program ended
    std::string output_tail_; ///< The last lines of its output
};

/******************************************************************************/
/**
 * @brief How a program that runExternalCommand() ran ended, for messages: "exited with status 1",
 * "was ended by signal 9", "was ended: the time limit of 5 s was reached", "was ended by a stop
 * request"
 */
[[nodiscard]] std::string howItEnded(GProgramResult const &run, std::chrono::seconds time_limit);

/******************************************************************************/
/**
 * @brief Returns a textual label for a given serialization mode.
 *
 * constexpr / string_view: the labels are fixed strings, so a constexpr
 * lookup avoids per-call std::string allocation. Returning string_view
 * lets call sites stream the result directly (it implicitly converts to
 * std::string where one is required).
 *
 * @param s The serialization mode to describe
 * @return A textual label for the given serialization mode (empty for invalid enumerators)
 */
constexpr std::string_view serializationModeToString(SerializationMode s) noexcept {
    switch(s) {
    case SerializationMode::BINARY:
        return "GArchive binary mode";
    case SerializationMode::JSON:
        return "GArchive JSON mode";
    }
    return {}; // unreachable for valid enumerator inputs
}

/******************************************************************************/
/// The characters trimWhitespace() removes and parseNumbers() reads as separators
inline constexpr std::string_view WHITE_SPACE = " \t\r\n";

/******************************************************************************/
/**
 * @brief Trims leading and trailing whitespace (spaces, tabs, CR, LF) from a string.
 */
std::string trimWhitespace(std::string_view s);

/******************************************************************************/
/**
 * @brief The number of typing errors between two words: insertions, deletions, substitutions and
 * swaps of two neighbouring characters (the optimal string alignment distance).
 */
[[nodiscard]] std::size_t editDistance(std::string_view first, std::string_view second);

/******************************************************************************/
/**
 * @brief The name closest to a word that is none of them (see editDistance()), for a message such
 * as "did you mean ...?"; nothing if no name is close.
 */
[[nodiscard]] std::optional<std::string>
nearestName(std::string_view word, std::vector<std::string> const &names);

/******************************************************************************/
/**
 * @brief Splits a string into a vector of strings, according to a separator character.
 */
std::vector<std::string> splitString(std::string const &str, const char *sep);

/******************************************************************************/
/**
 * @brief Splits a string into its fields between separators, keeping empty fields.
 */
std::vector<std::string> splitFields(std::string const &str, const char *sep);

/******************************************************************************/
/**
 * @brief Splits a string into a vector of unsigned int values, if possible (throws on failure).
 */
std::vector<unsigned int> stringToUIntVec(std::string const &raw, char sep = ',');

/******************************************************************************/
/**
 * @brief Splits a string into a vector of double values, if possible (throws on failure).
 */
std::vector<double> stringToDoubleVec(std::string const &raw);

/******************************************************************************/
/**
 * @brief Splits a string of the form "(1,2), (3,4)" into a vector of unsigned int-tuples (throws on failure).
 */
std::vector<std::tuple<unsigned int, unsigned int>> stringToUIntTupleVec(std::string const &raw);

/******************************************************************************/
/**
 * @brief Translates a string of the type "00:10:30" into a std::chrono::duration<double>; the
 * seconds may carry a fraction to the millisecond ("00:00:00.300").
 */
std::chrono::duration<double> durationFromString(std::string const &duration_string);

/******************************************************************************/
/**
 * @brief Returns the number of milliseconds since 1.1.1970.
 */
std::string getMSSince1970();

/******************************************************************************/
/**
 * @brief Moves an existing output file out of the way, so a fresh one can be written.
 *
 * If (and only if) @p file_name names an existing file, it is renamed to
 * "<file_name>.bak_<milliseconds-since-1970>" (with "_<n>" appended if a backup of that name exists
 * already) and then a warning naming both the original and the backup is emitted. A failed rename
 * is a GException naming @p context. Doing nothing when the file is absent is the normal case,
 * not an error.
 *
 * This exists as one shared function rather than as a block repeated at each output site: the
 * hand-copied form let a site test one file name while reporting another (a diagnostic naming
 * a file it had not touched), which is impossible here because the caller supplies the name
 * exactly once.
 */
bool backupExistingFile(const std::string &file_name, std::string_view context);

/******************************************************************************/
/**
 * @brief Replaces a file as a whole: what @p write puts into the stream it is given becomes the
 * content of @p target, or nothing changes.
 *
 * @p write fills a temporary file beside @p target (".<name>.<random>.tmp" in the same directory, so
 * on the same filesystem), which is then renamed over @p target. A reader, and a process that is ended
 * while it writes, sees the old file or the new one, never a part of the new one. Each call has a
 * temporary file of its own, so several threads or processes may replace one target at the same time:
 * the target then holds the whole content of the writer that renamed last. If @p write throws or the
 * stream fails, the temporary file is removed, @p target is left as it was and the error is passed on
 * (a failed stream as a GException naming @p context). A file that is replaced keeps its permissions;
 * a target that is a symbolic link is replaced by a file, not followed. Only a process that is ended while it
 * writes leaves its temporary file behind.
 *
 * @param target The file to replace (it need not exist yet; a missing directory is created; a path
 *        without a file name is refused)
 * @param write Writes the new content into the stream it is given
 * @param context The caller, named in the messages of the exceptions
 */
void replaceFileAtomically(
    std::filesystem::path const &target,
    std::function<void(std::ostream &)> const &write,
    std::string_view context
);

/******************************************************************************/

} /* namespace Gem::Common */
