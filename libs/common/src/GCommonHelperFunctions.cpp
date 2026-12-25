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

#include "common/GCommonHelperFunctions.hpp"

// Standard library headers used directly in this translation unit
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iterator>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#ifdef __linux__
#include <sched.h> // sched_getaffinity
#endif
#include <csignal> // SIGTERM, SIGKILL
#include <map>
#include <mutex>
#include <sys/wait.h> // WIFSIGNALED, WTERMSIG, WEXITSTATUS
#include <unistd.h>   // close()
#ifdef __linux__
#include <sys/syscall.h> // SYS_pidfd_open, SYS_pidfd_send_signal
#endif

// Boost.Process v2: BOOST_PROCESS_USE_STD_FS is set for this library in its CMakeLists.txt, so the
// process paths are std::filesystem paths, whichever filesystem the Boost.Process library uses
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/process/v2/environment.hpp>
#include <boost/process/v2/process.hpp>
#include <boost/process/v2/start_dir.hpp>
#include <boost/process/v2/stdio.hpp>
#include <boost/system/error_code.hpp>

// Other Geneva headers whose symbols are used directly
#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GStopRequest.hpp"
#include "common/GStopwatch.hpp"

namespace {
/******************************************************************************/
/**
 * Asks the system how many hardware threads this process may run on. On Linux that is the size
 * of the affinity mask (a batch system or taskset may assign a job a few cores of a large node);
 * when the mask cannot be read (more than CPU_SETSIZE processors), and on other systems, it is
 * std::thread::hardware_concurrency().
 *
 * @return The number of assigned hardware threads, or 0 if the system does not say
 */
unsigned int askNHardwareThreads() {
#ifdef __linux__
    cpu_set_t assigned;
    CPU_ZERO(&assigned);
    if(0 == sched_getaffinity(0, sizeof(assigned), &assigned)) {
        const int n = CPU_COUNT(&assigned);
        if(n > 0) {
            return static_cast<unsigned int>(n);
        }
    }
#endif
    return std::thread::hardware_concurrency();
}

/******************************************************************************/
/**
 * Reads a text from left to right: whitespace, single characters and numbers. The parsers of
 * lists below are written with it.
 */
class GTextScanner {
public:
    /**
     * @brief Starts at the beginning of @p text, which must outlive the scanner
     * @param text The text
     */
    explicit GTextScanner(std::string_view text)
      : text_(text) { /* nothing */
    }

    /** @brief Moves past whitespace */
    void skipWhitespace() {
        while(not atEnd() && std::isspace(static_cast<unsigned char>(text_[pos_])) != 0) {
            ++pos_;
        }
    }

    /**
     * @brief Whether the whole text has been read
     * @return true at the end of the text
     */
    [[nodiscard]] bool atEnd() const {
        return pos_ >= text_.size();
    }

    /**
     * @brief The text not read yet, for messages
     * @return The rest of the text
     */
    [[nodiscard]] std::string_view rest() const {
        return text_.substr(pos_);
    }

    /**
     * @brief Moves past whitespace and then past @p c, if @p c comes next
     * @param c The character
     * @return Whether @p c came next
     */
    [[nodiscard]] bool consume(char c) {
        skipWhitespace();
        if(atEnd() || text_[pos_] != c) {
            return false;
        }
        ++pos_;
        return true;
    }

    /**
     * @brief Moves past whitespace and then reads a number (std::from_chars; a leading '+' is
     * accepted, as by parseWhole())
     * @tparam num_type The arithmetic type of the number
     * @return The number, or none if no number of the type comes next
     */
    template <typename num_type>
    [[nodiscard]] std::optional<num_type> number() {
        skipWhitespace();
        num_type value{};
        const char *first = Gem::Common::Detail::withoutPlus(rest()).data();
        auto [ptr, ec] = std::from_chars(first, text_.data() + text_.size(), value);
        if(ec != std::errc() || ptr == first) {
            return std::nullopt;
        }
        pos_ = static_cast<std::size_t>(ptr - text_.data());
        return value;
    }

private:
    std::string_view text_; ///< The text
    std::size_t pos_ = 0;   ///< Where the next read starts
};

/******************************************************************************/
/**
 * Parses a non-empty, separator-delimited list of numbers, tolerating arbitrary
 * surrounding whitespace.
 *
 * @tparam num_type The arithmetic type each element is parsed into (via std::from_chars)
 * @param s The input text to parse
 * @param sep The separator character expected between elements
 * @return The numbers on a full parse; otherwise the unconsumed remainder of the input (so the
 * caller can say where the text stops being a list)
 */
template <typename num_type>
std::expected<std::vector<num_type>, std::string>
parseSeparatedNumbers(std::string_view s, char sep) {
    std::vector<num_type> out;
    GTextScanner scan(s);
    scan.skipWhitespace();
    if(scan.atEnd()) { // the grammar `num % sep` requires at least one element
        return std::unexpected(std::string(scan.rest()));
    }
    while(true) {
        const std::optional<num_type> value = scan.number<num_type>();
        if(not value) {
            return std::unexpected(std::string(scan.rest()));
        }
        out.push_back(*value);
        scan.skipWhitespace();
        if(scan.atEnd()) {
            break; // list fully consumed
        }
        if(not scan.consume(sep)) { // trailing garbage
            return std::unexpected(std::string(scan.rest()));
        }
    }
    return out;
}

/******************************************************************************/
/**
 * Refuses a text that stringToUIntTupleVec() cannot read
 *
 * @param raw The whole text
 * @param rest Where it stops being a list of pairs
 */
[[noreturn]] void refusePairList(std::string const &raw, std::string_view rest) {
    throw Gem::Common::GException(
        Gem::Common::GErrorStreamer()
        << "the text \"" << raw << "\" is not a list of pairs (a,b) of integers >= 0 separated by"
        << " ','; it stops being one at \"" << rest << "\"" << '\n'
    );
}

/******************************************************************************/
/**
 * Writes one word of a command line as a POSIX shell would need it: unchanged if it consists of
 * characters the shell does not interpret, otherwise in single quotes. Used for messages only.
 *
 * @param word The word to show
 * @return The word, quoted where needed
 */
std::string shellQuotedForDisplay(std::string const &word) {
    constexpr std::string_view PLAIN_CHARACTERS =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_@%+=:,./-";
    if(not word.empty() and word.find_first_not_of(PLAIN_CHARACTERS) == std::string::npos) {
        return word;
    }
    std::string quoted{"'"};
    for(char const c : word) {
        if(c == '\'') {
            quoted += "'\\''"; // end the quote, an escaped quote, reopen
        }
        else {
            quoted += c;
        }
    }
    return quoted + "'";
}
} /* anonymous namespace */

namespace Gem::Common {

/******************************************************************************/
/**
 * This function is meant to determine the last-write-time of a file in a given path.
 * The file will be created, if it does not exist, the optional text is appended (an
 * existing file keeps its content), its last-write time is set to now, and it is
 * removed afterwards, if a) the file did not exist before and b) the user wants the
 * file to be removed. A file that cannot be written is a GException. The time of the last write to the file will be
 * returned, so this function can be used to create a time marker from the file system.
 *
 * @param path The path (including file name) to the file to be touched
 * @param content An optional content for the file (default empty)
 * @param remove_if_not_present Indicates whether the file should be removed after having been touched (default false)
 * @return The time of the last write to the file (usable as a filesystem-based time marker)
 */
std::filesystem::file_time_type touchTime(
    std::filesystem::path const &path,
    std::string const &content,
    bool remove_if_not_present
) {
    bool const file_already_existed = std::filesystem::exists(path);
    {
        // Append: an existing file keeps its content
        std::ofstream ofs(path, std::ios::app);
        ofs << content;
        ofs.close(); // the content is on disk before the time is set and read
        checkThat(not ofs.fail(), "touchTime(): could not write to ", path.string());
    }
    // Opening for appending, and appending nothing, moves no time: set it, as touch does
    std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now());
    auto last_write_time = std::filesystem::last_write_time(path);
    if(remove_if_not_present && not file_already_existed) {
        std::filesystem::remove(path);
    }
    return last_write_time;
}

/******************************************************************************/
/**
 * Whether a file was modified after a time (see the header). A file that vanishes between the two
 * questions counts as not modified.
 *
 * @param path The file
 * @param since The time, on the file clock
 * @return true if the file exists and its last write is later than @p since
 */
bool modifiedAfter(std::filesystem::path const &path, std::filesystem::file_time_type since) {
    std::error_code ec;
    const auto written = std::filesystem::last_write_time(path, ec);
    return not ec && written > since;
}

/******************************************************************************/
/**
 * Draws 64 random bits for an identifier (a file name, a connection id, the salt of a process).
 * Each thread has an engine of its own, seeded on first use with eight 32-bit words of
 * std::random_device through std::seed_seq. A single word of std::random_device (2^32 seeds)
 * is not enough: with n engines two share a seed with a probability of about n^2 / 2^33, which
 * reaches tens of percent for the threads of a thousand nodes, and two engines with one seed
 * draw the same identifiers. That probability cannot be shown by a unit test; the tests pin
 * that the identifiers of many threads differ.
 *
 * @return 64 random bits
 */
std::uint64_t randomBits64() {
    thread_local std::mt19937_64 engine = [] {
        std::random_device device;
        std::array<std::random_device::result_type, 8> entropy{};
        std::ranges::generate(entropy, std::ref(device));
        std::seed_seq seed(entropy.begin(), entropy.end());
        return std::mt19937_64(seed);
    }();
    return engine();
}

/******************************************************************************/
/**
 * The number of hardware threads assigned to this process (hyperthreads count as threads): on
 * Linux the size of its affinity mask, elsewhere std::thread::hardware_concurrency(). It is read
 * once, on the first call, from the mask of the calling thread (normally the one the process
 * started with), and then stays the same. If the system says nothing, a warning is logged and
 * DEFAULT_N_HARDWARE_THREADS is used. A request for 0 threads throughout the collection means this
 * number. Thread-safe.
 *
 * @return The number of hardware threads assigned to this process, at least 1
 */
unsigned int getNHardwareThreads() {
    static const unsigned int N_THREADS = [] {
        const unsigned int n = askNHardwareThreads();
        if(n == 0) {
            GEM_LOGGER << "The system does not say how many hardware threads this process may use."
                       << '\n'
                       << "Using the default value " << DEFAULT_N_HARDWARE_THREADS << " instead."
                       << '\n'
                       << GEM_WARNING;
            return DEFAULT_N_HARDWARE_THREADS;
        }
        return n;
    }();
    return N_THREADS;
}

/******************************************************************************/
/**
 * This function loads textual (ASCII) data from an external file. Note that this function is
 * not currently meant to be used with binary data, although it should work with that as well
 * (at least in theory -- this is untested). There is no check whether the data loaded represents
 * a text.
 *
 * @param p The name of the file to be loaded
 * @return The data contained in the file, as a single string
 */
std::string loadTextDataFromFile(std::filesystem::path const &p) {
    checkThat(std::filesystem::exists(p), "The file ", p.string(), " does not exist");
    std::ifstream source_file_stream(p);
    checkThat(
        static_cast<bool>(source_file_stream),
        "Could not open file ",
        p.string(),
        " for reading"
    );
    return {std::istreambuf_iterator<char>(source_file_stream), std::istreambuf_iterator<char>()};
}

/******************************************************************************/
/**
 * This function loads textual (ASCII) data from an external file line by line and emits
 * a std::vector of strings, each holding a single line
 *
 * @param p The name of the file to be loaded
 * @return A std::vector holding the non-empty lines of the file
 */
std::vector<std::string> loadTextLinesFromFile(std::filesystem::path const &p) {
    std::istringstream source(loadTextDataFromFile(p));
    std::string line;
    std::vector<std::string> str_result_vec;
    while(std::getline(source, line)) {
        // Omit empty lines, store everything else in the vector
        if(not line.empty()) {
            str_result_vec.push_back(line);
        }
    }
    return str_result_vec;
}

/******************************************************************************/
/**
 * How a program that runExternalCommand() ran ended, for messages.
 *
 * @param run How it ended
 * @param time_limit The time limit of the run, named when it was reached
 * @return E.g. "exited with status 1" or "was ended by signal 9"
 */
std::string howItEnded(GProgramResult const &run, std::chrono::seconds time_limit) {
    switch(run.end) {
    case ProgramEnd::EXITED:
        return "exited with status " + std::to_string(run.code);
    case ProgramEnd::SIGNALLED:
        return "was ended by signal " + std::to_string(run.code);
    case ProgramEnd::TIME_LIMIT:
        return "was ended: the time limit of " + std::to_string(time_limit.count()) +
               " s was reached";
    case ProgramEnd::STOP_REQUEST:
        return "was ended by a stop request";
    case ProgramEnd::OUTPUT_SILENCE:
        return "was ended: it wrote no output for longer than its output silence limit";
    }
    return {};
}

/******************************************************************************/
namespace {

/**
 * @brief The programs runExternalCommand() runs in this process, for endExternalProgramsNow(): each
 * by a handle that names its process alone (a pidfd on Linux, so that a process number used again
 * after the program has ended is never signalled; elsewhere the process number)
 */
struct GRunningPrograms {
    std::mutex mutex;                  ///< guards the other members
    std::map<std::uint64_t, int> pids; ///< key: a number of the run; value: the process number
    std::map<std::uint64_t, int> fds;  ///< key: a number of the run; value: its pidfd, if one
    std::uint64_t next = 0;            ///< the number of the next run
    bool closed = false;               ///< no program may start any more
};

/** @brief The programs of this process @return The record, built once and never destroyed */
GRunningPrograms &runningPrograms() {
    // Never destroyed, so that a thread that still runs a program at the end of the process finds
    // it; the record is changed behind the const pointer, so it is a variable, no constant
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory,readability-identifier-naming)
    static auto *const programs = new GRunningPrograms();
    return *programs;
}

/**
 * @brief Sends a signal to a recorded program
 * @param pid Its process number @param fd Its pidfd, or -1 @param signal The signal
 */
void signalProgram(int pid, int fd, int signal) noexcept {
#if defined(__linux__) && defined(SYS_pidfd_send_signal)
    if(fd >= 0) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): the system call has no other form
        static_cast<void>(::syscall(SYS_pidfd_send_signal, fd, signal, nullptr, 0));
        return;
    }
#endif
    static_cast<void>(fd);
    static_cast<void>(::kill(pid, signal));
}

/**
 * @brief The record of one running program: made after its start under the lock of the record
 * (refused once endExternalProgramsNow() has run), removed when the program has ended and been
 * waited for
 */
class GRunningProgramMark {
public:
    /** @brief Records the program with the process number @p pid */
    explicit GRunningProgramMark(int pid) {
        auto &programs = runningPrograms();
        key_ = programs.next++;
        programs.pids.emplace(key_, pid);
#if defined(__linux__) && defined(SYS_pidfd_open)
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): the system call has no other form
        auto const fd = static_cast<int>(::syscall(SYS_pidfd_open, pid, 0));
        if(fd >= 0) {
            programs.fds.emplace(key_, fd);
        }
#endif
    }
    /** @brief Forgets the program; never throws */
    ~GRunningProgramMark() {
        auto &programs = runningPrograms();
        const std::scoped_lock lock(programs.mutex);
        programs.pids.erase(key_);
        if(auto const it = programs.fds.find(key_); it != programs.fds.end()) {
            static_cast<void>(::close(it->second));
            programs.fds.erase(it);
        }
    }
    GRunningProgramMark(GRunningProgramMark const &) = delete;
    GRunningProgramMark(GRunningProgramMark &&) = delete;
    GRunningProgramMark &operator=(GRunningProgramMark const &) = delete;
    GRunningProgramMark &operator=(GRunningProgramMark &&) = delete;

private:
    std::uint64_t key_ = 0; ///< the number of the run
};

/**
 * @brief Signals every recorded program
 * @param signal The signal
 * @return Whether a program is recorded
 */
bool signalRunningPrograms(int signal) noexcept {
    auto &programs = runningPrograms();
    const std::scoped_lock lock(programs.mutex);
    for(auto const &[key, pid] : programs.pids) {
        auto const fd = programs.fds.find(key);
        signalProgram(pid, fd == programs.fds.end() ? -1 : fd->second, signal);
    }
    return not programs.pids.empty();
}

/**
 * @brief Waits until no program is recorded any more, or the time is up
 * @param until The end of the wait
 * @return Whether no program is recorded
 */
bool waitForRunningPrograms(std::chrono::steady_clock::time_point until) noexcept {
    auto &programs = runningPrograms();
    while(true) {
        {
            const std::scoped_lock lock(programs.mutex);
            if(programs.pids.empty()) {
                return true;
            }
        }
        if(std::chrono::steady_clock::now() >= until) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

} // namespace

/******************************************************************************/
/**
 * Ends every program runExternalCommand() runs in this process and lets no further one start (see
 * the declaration).
 *
 * @param grace The time between SIGTERM and SIGKILL
 */
void endExternalProgramsNow(std::chrono::seconds grace) noexcept {
    {
        auto &programs = runningPrograms();
        const std::scoped_lock lock(programs.mutex);
        programs.closed = true;
    }
    if(not signalRunningPrograms(SIGTERM)) {
        return;
    }
    if(waitForRunningPrograms(std::chrono::steady_clock::now() + grace)) {
        return;
    }
    signalRunningPrograms(SIGKILL);
    static_cast<void>(
        waitForRunningPrograms(std::chrono::steady_clock::now() + std::chrono::seconds(1))
    );
}

/******************************************************************************/
/**
 * Runs an external program without a shell and waits for it to end, within the given limits (see
 * the declaration for the contract). The end of the program is noticed at once; the time limit, the
 * size of the output file (for the output silence limit) and the stop request are looked at every
 * 100 ms, and only while one of them applies.
 *
 * @param program The program to run; a name without a directory part is looked up in PATH, a
 * relative path is taken relative to the caller's working directory
 * @param arguments The arguments, each passed to the program as one argument, unchanged
 * @param command_output_file_name A file that receives the program's standard output and standard
 * error (truncated first); empty to let the program inherit both
 * @param limits The working directory, the time limit, whether a stop request ends the program, and
 * the grace between SIGTERM and SIGKILL
 * @return How the program ended, its exit status or signal, the command as a shell would show it,
 * and how long it ran
 * @throws GException if the program is not found, the output file cannot be opened, or the
 * program cannot be started or waited for
 */
// NOLINTNEXTLINE(readability-function-size,readability-function-cognitive-complexity): one run, start to end: the command line, the child, its wait and its end
GProgramResult runExternalCommand(
    std::filesystem::path const &program,
    std::vector<std::string> const &arguments,
    std::filesystem::path const &command_output_file_name,
    GProgramLimits const &limits
) {
    namespace Process = boost::process::v2;
    using clock = std::chrono::steady_clock;

    GProgramResult result;
    result.command = shellQuotedForDisplay(program.string());
    for(auto const &argument : arguments) {
        result.command += ' ' + shellQuotedForDisplay(argument);
    }
    if(not command_output_file_name.empty()) {
        result.command +=
            " > " + shellQuotedForDisplay(command_output_file_name.string()) + " 2>&1";
    }

    if(limits.output_silence_limit.count() > 0 and command_output_file_name.empty()) {
        throw GException(
            GErrorStreamer() << "In runExternalCommand(): an output silence limit of "
                             << limits.output_silence_limit.count()
                             << " s needs an output file to watch, and none was given" << '\n'
                             << "Command: " << result.command << '\n'
        );
    }

    // A name without a directory part is looked up in PATH, as a shell does. A relative path
    // is made absolute here, because the child resolves it only after changing its directory.
    std::filesystem::path const executable = program.has_parent_path()
                                               ? std::filesystem::absolute(program)
                                               : Process::environment::find_executable(program);
    if(executable.empty()) {
        throw GException(
            GErrorStreamer() << "In runExternalCommand(): program " << program.string()
                             << " was not found in PATH" << '\n'
                             << "Command: " << result.command << '\n'
        );
    }

    // Standard output and standard error share one open file, like "> file 2>&1" in a shell
    std::unique_ptr<std::FILE, int (*)(std::FILE *)> output_file{nullptr, &std::fclose};
    if(not command_output_file_name.empty()) {
        output_file.reset(std::fopen(command_output_file_name.string().c_str(), "w"));
        if(not output_file) {
            int const open_error = errno;
            throw GException(
                GErrorStreamer() << "In runExternalCommand(): cannot open the output file "
                                 << command_output_file_name.string() << ": "
                                 << std::generic_category().message(open_error) << '\n'
                                 << "Command: " << result.command << '\n'
            );
        }
    }

    // One I/O context per call: concurrent calls share no state. The child closes every inherited
    // file descriptor but its standard streams, so a file another thread opens meanwhile does not
    // leak into it.
    boost::asio::io_context context;
    boost::system::error_code ec;
    // Not const: the launcher calls the setup hooks of non-const objects only and skips the others
    Process::process_stdio stdio{
        .in = {},
        .out = output_file ? output_file.get() : stdout,
        .err = output_file ? output_file.get() : stderr
    };
    GTimeLimit const time_limit{limits.time_limit};
    // The start and its record happen under the record's lock, so that endExternalProgramsNow()
    // sees every program that has started and none starts after it
    std::optional<GRunningProgramMark> mark;
    auto &programs = runningPrograms();
    std::unique_lock record_lock(programs.mutex);
    if(programs.closed) {
        throw GException(
            GErrorStreamer() << "In runExternalCommand(): the process ends its external programs "
                             << "(endExternalProgramsNow()), so no program is started any more"
                             << '\n'
                             << "Command: " << result.command << '\n'
        );
    }
    auto child = limits.working_directory.empty()
                   ? Process::default_process_launcher()(context, ec, executable, arguments, stdio)
                   : Process::default_process_launcher()(
                         context,
                         ec,
                         executable,
                         arguments,
                         stdio,
                         Process::process_start_dir{limits.working_directory}
                     );
    if(not ec) {
        mark.emplace(static_cast<int>(child.id()));
    }
    record_lock.unlock();

    if(not ec) {
        bool ended = false;
        boost::asio::steady_timer timer(context);
        child.async_wait([&](boost::system::error_code const &wait_error, int /* exit_code */) {
            ended = true;
            ec = wait_error;
            timer.cancel();
        });

        // Ends the program when a limit is reached: SIGTERM first, SIGKILL after the grace
        std::optional<ProgramEnd> ended_by;
        clock::time_point kill_at;
        // The output file grows while the program writes; its size is compared every look
        std::uintmax_t output_size = 0;
        clock::time_point last_output = clock::now();
        auto const silent_too_long = [&](clock::time_point now) {
            if(limits.output_silence_limit.count() == 0) {
                return false;
            }
            std::error_code size_error;
            auto const size = std::filesystem::file_size(command_output_file_name, size_error);
            if(not size_error and size != output_size) {
                output_size = size;
                last_output = now;
            }
            return now - last_output >= limits.output_silence_limit;
        };
        std::function<void(boost::system::error_code const &)> watch =
            [&](boost::system::error_code const &timer_error) {
                if(timer_error or ended) {
                    return;
                }
                auto const now = clock::now();
                boost::system::error_code ignored; // the program may have ended meanwhile
                if(not ended_by) {
                    if(limits.end_on_stop_request and stopRequested()) {
                        ended_by = ProgramEnd::STOP_REQUEST;
                    }
                    else if(time_limit.expired()) {
                        ended_by = ProgramEnd::TIME_LIMIT;
                    }
                    else if(silent_too_long(now)) {
                        ended_by = ProgramEnd::OUTPUT_SILENCE;
                    }
                    if(ended_by) {
                        child.request_exit(ignored);
                        kill_at = now + limits.grace;
                    }
                }
                else if(now >= kill_at) {
                    child.terminate(ignored); // also reaps it; the wait above then completes
                    return;
                }
                // A time cannot wake the watch: it looks every 100 ms while a limit or the grace
                // runs. A stop request wakes it (on_stop below), so it needs no look of its own.
                if(ended_by or limits.time_limit.count() > 0 or
                   limits.output_silence_limit.count() > 0) {
                    timer.expires_after(std::chrono::milliseconds(100));
                    timer.async_wait(watch);
                }
            };
        if(limits.time_limit.count() > 0 or limits.output_silence_limit.count() > 0) {
            watch({});
        }
        // A stop request looks at once, on the thread of this call; a look posted after run() has
        // returned is not run. A look re-arms the timer, which cancels the wait of the one before.
        std::optional<std::stop_callback<std::function<void()>>> on_stop;
        if(limits.end_on_stop_request) {
            on_stop.emplace(stopToken(), [&] { boost::asio::post(context, [&] { watch({}); }); });
        }

        context.run();

        if(not ec) {
            int const status = child.native_exit_code();
            if(WIFSIGNALED(status)) {
                result.end = ProgramEnd::SIGNALLED;
                result.code = WTERMSIG(status);
            }
            else {
                result.code = WEXITSTATUS(status);
            }
            if(ended_by) {
                result.end = *ended_by;
            }
            else if(limits.end_on_stop_request and stopRequested()) {
                result.end = ProgramEnd::STOP_REQUEST;
            }
        }
    }
    result.duration = time_limit.elapsed();
    if(ec) {
        throw GException(
            GErrorStreamer() << "In runExternalCommand(): the program could not be run: "
                             << ec.message() << '\n'
                             << "Command: " << result.command << '\n'
        );
    }

    return result;
}

/******************************************************************************/
/**
 * @brief Trims leading and trailing whitespace (spaces, tabs, CR, LF) from a string.
 *
 * @param s The string to trim
 * @return The trimmed string; an empty string if @p s is whitespace-only
 */
std::string trimWhitespace(std::string_view s) {
    const auto b = s.find_first_not_of(WHITE_SPACE);
    if(b == std::string_view::npos) {
        return {};
    }
    const auto e = s.find_last_not_of(WHITE_SPACE);
    return std::string(s.substr(b, e - b + 1));
}

/******************************************************************************/
/**
 * @brief The number of typing errors between two words: insertions, deletions, substitutions and
 * swaps of two neighbouring characters (the optimal string alignment distance; a swap counts once,
 * and no character is edited twice). Case counts: "Size" and "size" are one error apart.
 *
 * @param first One word
 * @param second The other word
 * @return The smallest number of such errors that turns @p first into @p second
 */
std::size_t editDistance(std::string_view first, std::string_view second) {
    // Three rows of the distance matrix: the one two back (for a swap), the last and the current
    std::vector<std::size_t> before(second.size() + 1);
    std::vector<std::size_t> last(second.size() + 1);
    std::vector<std::size_t> current(second.size() + 1);
    for(std::size_t col = 0; col <= second.size(); ++col) {
        last.at(col) = col;
    }
    for(std::size_t row = 1; row <= first.size(); ++row) {
        current.at(0) = row;
        for(std::size_t col = 1; col <= second.size(); ++col) {
            const std::size_t substitution = first[row - 1] == second[col - 1] ? 0 : 1;
            current.at(col) = std::min(
                {last.at(col) + 1, current.at(col - 1) + 1, last.at(col - 1) + substitution}
            );
            if(row > 1 && col > 1 && first[row - 1] == second[col - 2] &&
               first[row - 2] == second[col - 1]) {
                current.at(col) = std::min(current.at(col), before.at(col - 2) + 1);
            }
        }
        std::swap(before, last);
        std::swap(last, current);
    }
    return last.at(second.size());
}

/******************************************************************************/
/**
 * @brief The name closest to a word that is none of them, for a message such as "did you mean
 * ...?". A name is close if it is at most a third of the word's length (and at least two) typing
 * errors away (see editDistance()); a word that resembles no name gets no proposal rather than an
 * arbitrary one. Of equally close names the first in alphabetical order is returned.
 *
 * @param word The word that was not found, e.g. a misspelled configuration key
 * @param names The names it may have been meant as
 * @return The closest name, or nothing if no name is close
 */
std::optional<std::string>
nearestName(std::string_view word, std::vector<std::string> const &names) {
    const std::size_t limit = std::max<std::size_t>(2, word.size() / 3);
    std::optional<std::string> nearest;
    std::size_t nearest_distance = limit + 1;
    for(auto const &name : names) {
        const std::size_t distance = editDistance(word, name);
        if(distance < nearest_distance ||
           (distance == nearest_distance && nearest.has_value() && name < *nearest)) {
            nearest = name;
            nearest_distance = distance;
        }
    }
    return nearest;
}

/******************************************************************************/
/**
 * @brief Splits a string into a vector of strings, according to a separator character.
 *
 * The fragments of splitFields() without the empty ones: "a,,b" and "a,b," both give {"a", "b"}.
 *
 * @param str The string to be split
 * @param sep A single-character C-string holding the separator character
 * @return A std::vector holding the (whitespace-trimmed, non-empty) fragments
 * @throws GException if @p sep is not one character
 */
std::vector<std::string> splitString(std::string const &str, const char *sep) {
    std::vector<std::string> result = splitFields(str, sep);
    std::erase_if(result, [](const std::string &fragment) { return fragment.empty(); });
    return result;
}

/******************************************************************************/
/**
 * @brief Splits a string into its fields between separators, keeping empty fields, for a text whose
 * fields count by their position ("0,,1" has three fields, the second empty).
 *
 * Each field is trimmed of white space (as trimWhitespace()). A text of n separators has n + 1
 * fields: an empty text is one empty field, and a separator at the end gives an empty last field.
 *
 * @param str The string to be split
 * @param sep A single-character C-string holding the separator character
 * @return The whitespace-trimmed fields, in order, empty ones included
 * @throws GException if @p sep is not one character
 */
std::vector<std::string> splitFields(std::string const &str, const char *sep) {
    checkThat(1 == std::string(sep).size(), "separator \"", sep, "\" is not one character");

    std::vector<std::string> result;
    const char sep_char = sep[0];
    const std::string_view sv{str};
    std::string_view::size_type start = 0;
    for(;;) {
        const auto pos = sv.find(sep_char, start);
        // One shared tail for every field, including the remainder after the last separator
        result.push_back(trimWhitespace(sv.substr(start, pos - start)));
        if(pos == std::string_view::npos) {
            return result;
        }
        start = pos + 1;
    }
}

/******************************************************************************/
/**
 * Splits a string into a vector of unsigned int, if possible, or throws
 * an exception. The list must at least contain one entry and must be
 * separated by the @p sep character.
 *
 * @param raw The string to be parsed (must contain at least one entry)
 * @param sep The separator character between entries (default: ',')
 * @return A std::vector holding the parsed unsigned int values
 * @throws GException naming the text and where it stops being such a list
 */
std::vector<unsigned int> stringToUIntVec(std::string const &raw, char sep) {
    auto parsed = parseSeparatedNumbers<unsigned int>(raw, sep);
    checkThat(
        parsed.has_value(),
        "the text \"",
        raw,
        "\" is not a list of integers >= 0 separated by '",
        sep,
        "'; it stops being one at \"",
        parsed.error_or(""),
        "\""
    );
    return std::move(*parsed);
}

/******************************************************************************/
/**
 * Splits a string into a vector of double values, if possible, or throws
 * an exception. The list must at least contain one entry and must be
 * comma-separated.
 *
 * @param raw The comma-separated string to be parsed (must contain at least one entry)
 * @return A std::vector holding the parsed double values
 * @throws GException naming the text and where it stops being such a list
 */
std::vector<double> stringToDoubleVec(std::string const &raw) {
    auto parsed = parseSeparatedNumbers<double>(raw, ',');
    checkThat(
        parsed.has_value(),
        "the text \"",
        raw,
        "\" is not a list of numbers separated by ','; it stops being one at \"",
        parsed.error_or(""),
        "\""
    );
    return std::move(*parsed);
}

/******************************************************************************/
/**
 * Splits a string into a vector of unsigned int-tuples, if possible, or
 * throws an exception. The string should have the form "(1,2), (3,4)" etc.
 *
 * @param raw The string to be parsed (must contain at least one "(a,b)" tuple)
 * @return A std::vector holding the parsed (unsigned int, unsigned int) tuples
 */
std::vector<std::tuple<unsigned int, unsigned int>> stringToUIntTupleVec(std::string const &raw) {
    // A non-empty, comma-separated list of "(a,b)" unsigned-int pairs with arbitrary whitespace.
    std::vector<std::tuple<unsigned int, unsigned int>> result;
    GTextScanner scan(raw);
    auto const expect = [&](char c) {
        if(not scan.consume(c)) {
            refusePairList(raw, scan.rest());
        }
    };
    auto const parse_uint = [&] -> unsigned int {
        if(const std::optional<unsigned int> value = scan.number<unsigned int>()) {
            return *value;
        }
        refusePairList(raw, scan.rest());
    };

    scan.skipWhitespace();
    if(scan.atEnd()) { // the grammar requires at least one tuple
        refusePairList(raw, scan.rest());
    }
    while(true) {
        expect('(');
        unsigned int const a = parse_uint();
        expect(',');
        unsigned int const b = parse_uint();
        expect(')');
        result.emplace_back(a, b);

        scan.skipWhitespace();
        if(scan.atEnd()) {
            break; // list fully consumed
        }
        expect(','); // the tuple separator; anything else is trailing garbage
    }

    return result;
}

/******************************************************************************/
/**
 * Translates a string of the type "00:10:30" into a std::chrono::duration<double>
 * object denoting hours:minutes:seconds. The seconds may carry a fraction of up to three digits,
 * to the millisecond ("0.3", "10:00.5", "00:00:00.300").
 *
 * @param duration_string A "hours:minutes:seconds" style string (1, 2 or 3 colon-separated fields
 *        of whole numbers, the last one optionally followed by a fraction)
 * @return The corresponding duration as a std::chrono::duration<double>
 * @throws GException if the text is no such duration
 */
std::chrono::duration<double> durationFromString(std::string const &duration_string) {
    const std::size_t dot = duration_string.find('.');
    std::chrono::milliseconds fraction{0};
    if(dot != std::string::npos) {
        std::string digits = duration_string.substr(dot + 1);
        checkThat(
            not digits.empty() && digits.size() <= 3 &&
                std::ranges::all_of(digits, [](unsigned char c) { return std::isdigit(c) != 0; }),
            "The fraction of a second in \"",
            duration_string,
            "\" is not one to three digits at the end"
        );
        digits.resize(3, '0'); // ".3" is 300 ms
        fraction = std::chrono::milliseconds(std::stoi(digits));
    }
    const std::vector<unsigned int> timings = stringToUIntVec(duration_string.substr(0, dot), ':');

    std::chrono::seconds whole{0};
    switch(timings.size()) {
    case 1:
        whole = std::chrono::seconds(timings.at(0));
        break;

    case 2:
        whole = std::chrono::minutes(timings.at(0)) + std::chrono::seconds(timings.at(1));
        break;

    case 3:
        whole = std::chrono::hours(timings.at(0)) + std::chrono::minutes(timings.at(1)) +
                std::chrono::seconds(timings.at(2));
        break;

    default:
        throw GException(
            GErrorStreamer() << "Invalid number of fields present in \"" << duration_string
                             << "\": " << timings.size() << '\n'
        );
    }
    return whole + fraction;
}

/******************************************************************************/
/**
 * Converts the current time to a string
 *
 * @return The current local time, formatted as a human-readable string
 */
std::string currentTimeAsString() {
    std::ostringstream oss;
    std::time_t const now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    struct tm timeinfo{};

    localtime_r(&now, &timeinfo);

    oss << std::put_time(&timeinfo, "%c");
    return oss.str();
}

/******************************************************************************/
/**
 * Returns the number of milliseconds since 1.1.1970
 *
 * @return The number of milliseconds elapsed since the Unix epoch, as a string
 */
std::string getMSSince1970() {
    std::chrono::time_point<std::chrono::system_clock> const p1; // 1970
    std::chrono::time_point<std::chrono::system_clock> const p2 = std::chrono::system_clock::now();
    std::chrono::milliseconds const ms_since_1970 =
        std::chrono::duration_cast<std::chrono::milliseconds>(p2 - p1);
    return std::to_string(
        ms_since_1970.count()
    ); // Cannot use Gem::Common::to_string here as we do not want to include GCommonHelperFunctionsT.hpp
}

/******************************************************************************/
/**
 * Moves an existing output file out of the way, so a fresh one can be written. See the
 * declaration for why this is a shared function rather than a per-site block.
 *
 * @param file_name The output file to back up if it exists
 * @param context The caller's identification, used verbatim as the first line of the warning
 *   (e.g. "GMyLogger::write(): Warning!")
 * @return true if a backup was made, false if there was no such file
 */
bool backupExistingFile(const std::string &file_name, std::string_view context) {
    if(not std::filesystem::exists(file_name)) {
        return false;
    }

    // Two backups within one millisecond would have one name, and a rename over an existing file
    // succeeds silently: a counter keeps the name free
    std::string const stem = file_name + ".bak_" + getMSSince1970();
    std::string new_file_name = stem;
    for(std::size_t n = 1; std::filesystem::exists(new_file_name); ++n) {
        new_file_name = stem + "_" + std::to_string(n);
    }

    std::error_code ec;
    std::filesystem::rename(file_name, new_file_name, ec);
    if(ec) {
        throw GException(
            GErrorStreamer() << "In " << context << '\n'
                             << "Could not rename the existing file " << file_name << " to "
                             << new_file_name << ": " << ec.message() << '\n'
        );
    }

    GEM_LOGGER << "In " << context << '\n'
               << "Attempt to output information to file " << file_name << '\n'
               << "which already exists. The old file was renamed to" << '\n'
               << new_file_name << '\n'
               << GEM_WARNING;

    return true;
}

/******************************************************************************/
/**
 * Replaces a file as a whole through a temporary file beside it; documented at the declaration.
 */
void replaceFileAtomically(
    std::filesystem::path const &target,
    std::function<void(std::ostream &)> const &write,
    std::string_view context
) {
    checkThat(
        not target.filename().empty(),
        "In ",
        context,
        ": the path \"",
        target.string(),
        "\" names no file"
    );
    if(not target.parent_path().empty()) {
        std::error_code ec;
        std::filesystem::create_directories(target.parent_path(), ec);
        if(ec) {
            throw GException(
                GErrorStreamer() << "In " << context << ": Error!" << '\n'
                                 << "Could not create the directory "
                                 << target.parent_path().string() << ": " << ec.message() << '\n'
            );
        }
    }

    // The same directory, so the same filesystem: the rename below is atomic there. A name of
    // its own per call, so that writers of one target never share a temporary file; noreplace
    // refuses a name that exists already instead of filling another writer's file.
    std::filesystem::path const tmp_path =
        target.parent_path() /
        std::format(".{}.{:016x}.tmp", target.filename().string(), randomBits64());
    auto const fail = [&](std::string const &what) {
        std::error_code ignore;
        std::filesystem::remove(tmp_path, ignore);
        throw GException(
            GErrorStreamer() << "In " << context << ": Error!" << '\n'
                             << what << '\n'
        );
    };

    {
        // binary: the bytes reach the file as the writer gives them (a binary archive, a plot with
        // NUL bytes), on every platform
        std::ofstream ofs(
            tmp_path,
            std::ofstream::out | std::ofstream::binary | std::ofstream::noreplace
        );
        if(not ofs) {
            // Not fail(): removing the name could remove a file that is not ours
            throw GException(
                GErrorStreamer() << "In " << context << ": Error!" << '\n'
                                 << "Could not create the temporary file " << tmp_path.string()
                                 << '\n'
            );
        }
        // The permissions of the file that is replaced, before the content is in the new one
        std::error_code ignore_status;
        auto const replaced = std::filesystem::status(target, ignore_status);
        if(std::filesystem::is_regular_file(replaced)) {
            std::error_code ignore;
            std::filesystem::permissions(tmp_path, replaced.permissions(), ignore);
        }
        try {
            write(ofs);
        }
        catch(...) {
            ofs.close();
            std::error_code ignore;
            std::filesystem::remove(tmp_path, ignore);
            throw;
        }
        ofs.close(); // flushes: a full disk shows here, before the target is touched
        if(ofs.fail()) {
            fail("Could not write the temporary file " + tmp_path.string());
        }
    }

    std::error_code ec;
    std::filesystem::rename(tmp_path, target, ec);
    if(ec) {
        fail(
            "Could not rename " + tmp_path.string() + " over " + target.string() + ": " +
            ec.message()
        );
    }
}

/******************************************************************************/

} /* namespace Gem::Common */
