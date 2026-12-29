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
 * @brief The tests of the logger: GManipulator, GLogStreamer, the console logger, GLogger with its
 * targets, the GEM_ macros, the record log target, and that a target that logs again does not
 * deadlock. The cases capture what reaches each target or stream. A red means log messages are
 * lost, routed to the wrong place, or a program hangs in its logging.
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iostream>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "common/GCommonHelperFunctions.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GRecordLogTarget.hpp"
#include "common/record/GJsonLinesSink.hpp"
#include "common/record/GRecorder.hpp"
#include "common/record/GTextSink.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GCapturedStream.hpp"
#include "common/testing/GRecordScratch.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"

using namespace Gem::Common;

// The captured log (GCapturedLog) stores every message it receives for the test to inspect; it
// is used in place of the console/file loggers.

namespace {

using Gem::Common::Testing::GCapturedLog;
using Gem::Common::Testing::GCapturedStream;
using Gem::Common::Testing::GRecordScratch;
using Gem::Common::Testing::scratchPath;
} // namespace

// ---------------------------------------------------------------------------
// GManipulator

TEST_CASE("GManipulator: stores log type with no accompanying info", "[common][logger]") {
    GManipulator const m(LogType::STDOUT);
    CHECK(m.logType() == LogType::STDOUT);
    CHECK_FALSE(m.hasAccompInfo());
    CHECK(m.accompInfo().empty());
}

TEST_CASE("GManipulator: stores accompanying info when provided", "[common][logger]") {
    GManipulator const m("call-site-info", LogType::ERROR_REPORT);
    CHECK(m.logType() == LogType::ERROR_REPORT);
    CHECK(m.hasAccompInfo());
    CHECK(m.accompInfo() == "call-site-info");
}

// ---------------------------------------------------------------------------
// GLogStreamer

TEST_CASE(
    "GLogStreamer: default ctor leaves content/extension/log-file empty",
    "[common][logger]"
) {
    GLogStreamer const s;
    CHECK(s.content().empty());
    CHECK_FALSE(s.hasExtension());
    CHECK(s.extension().empty());
    CHECK_FALSE(s.hasOneTimeLogFile());
}

TEST_CASE("GLogStreamer: extension ctor populates the extension field", "[common][logger]") {
    // Explicit std::string disambiguates against the path ctor (the bare
    // string literal would otherwise be a viable conversion to both).
    GLogStreamer const s{std::string{"module-a"}};
    CHECK(s.hasExtension());
    CHECK(s.extension() == "module-a");
    CHECK_FALSE(s.hasOneTimeLogFile());
}

TEST_CASE(
    "GLogStreamer: filesystem-path ctor populates the one-time log file",
    "[common][logger]"
) {
    // Brace-initialise to avoid most-vexing-parse (the temporary path would
    // otherwise be read as a function declaration).
    std::filesystem::path p{"/tmp/foo.log"};
    GLogStreamer const s{p};
    CHECK(s.hasOneTimeLogFile());
    CHECK(s.oneTimeLogFile() == p);
    CHECK_FALSE(s.hasExtension());
}

TEST_CASE("GLogStreamer: templated operator<< accumulates streamable values", "[common][logger]") {
    GLogStreamer s;
    s << "x=" << 42 << " y=" << 3.5;
    CHECK(s.content().contains("x=42"));
    CHECK(s.content().contains("y=3.5"));
}

TEST_CASE(
    "GLogStreamer: std::endl and std::flush go through the manipulator overload",
    "[common][logger]"
) {
    GLogStreamer s;
    // NOLINTNEXTLINE(performance-avoid-endl): the manipulator overload is the subject
    s << "line1" << std::endl;
    s << "line2" << std::flush;
    CHECK(s.content() == "line1\nline2");
}

TEST_CASE("GLogStreamer::reset() drops the accumulated content", "[common][logger]") {
    GLogStreamer s;
    s << "some-payload";
    REQUIRE_FALSE(s.content().empty());
    s.reset();
    CHECK(s.content().empty());
}

// ---------------------------------------------------------------------------
// GConsoleLogger

TEST_CASE(
    "GConsoleLogger: log() writes to std::clog and names the source of a message that has one",
    "[common][logger]"
) {
    std::string text;
    {
        GCapturedStream const captured(std::clog);
        GConsoleLogger const l;
        l.log("hello\n", LogType::LOGGING, "");
        l.log("with source\n", LogType::WARNING, "source-x");
        text = captured.text();
    }

    CHECK(text.contains("hello\n"));
    CHECK_FALSE(text.contains("source \"\""));
    CHECK(text.contains("\"source-x\""));
    CHECK(text.contains("with source\n"));
}

// ---------------------------------------------------------------------------
// GLogger: target registration / dispatch

TEST_CASE("GLogger: addLogTarget+log routes to every registered target", "[common][logger]") {
    // We instantiate a private GLogger just so we
    // get its public API without entangling with the singleton.
    GLogger g;
    auto const t1 = std::make_shared<GCapturedLog>();
    auto const t2 = std::make_shared<GCapturedLog>();
    g.addLogTarget(t1);
    g.addLogTarget(t2);
    CHECK(g.hasLogTargets());

    g.log("hello\n");
    REQUIRE(t1->messages().size() == 1);
    REQUIRE(t2->messages().size() == 1);
    CHECK(t1->messages()[0] == "hello\n");
    CHECK(t2->messages()[0] == "hello\n");
}

TEST_CASE("GLogger::resetLogTargets clears the registry", "[common][logger]") {
    GLogger g;
    g.addLogTarget(std::make_shared<GCapturedLog>());
    REQUIRE(g.hasLogTargets());
    g.resetLogTargets();
    CHECK_FALSE(g.hasLogTargets());
}

TEST_CASE("GLogger::addLogTarget(empty) throws", "[common][logger]") {
    GLogger g;
    CHECK_THROWS_AS(g.addLogTarget(std::shared_ptr<GBaseLogTarget>{}), GException);
}

TEST_CASE("GLogger::setDefaultLogTarget(empty) throws", "[common][logger]") {
    GLogger g;
    CHECK_THROWS_AS(g.setDefaultLogTarget(std::shared_ptr<GBaseLogTarget>{}), GException);
}

TEST_CASE(
    "GLogger: without custom targets log() falls back to the default target",
    "[common][logger]"
) {
    GLogger g;
    auto const def = std::make_shared<GCapturedLog>();
    g.setDefaultLogTarget(def);
    CHECK_FALSE(g.hasLogTargets());

    g.log("via-default\n");
    REQUIRE(def->messages().size() == 1);
    CHECK(def->messages()[0] == "via-default\n");
}

TEST_CASE("GLogger::logWithSource: forwards to logWithSource on each target", "[common][logger]") {
    GLogger g;
    auto const t1 = std::make_shared<GCapturedLog>();
    g.addLogTarget(t1);

    g.logWithSource("payload\n", "modX");
    REQUIRE(t1->messages().size() == 1);
    CHECK(t1->messages()[0] == "[modX] payload\n");
}

// ---------------------------------------------------------------------------
// LOCATIONSTRING / GEM_ERROR / GEM_WARNING / GEM_LOGGING / GEM_FILE / GEM_STDOUT / GEM_STDERR
// macros: each yields its log type, and those that name the place of the call carry it.

TEST_CASE(
    "GLogger macros: each produces a GManipulator of the expected type",
    "[common][logger][macros]"
) {
    GManipulator const gex = GEM_ERROR;
    CHECK(gex.logType() == LogType::ERROR_REPORT);
    GManipulator const gterm = GEM_TERMINATION;
    CHECK(gterm.logType() == LogType::TERMINATION);
    GManipulator const gwarn = GEM_WARNING;
    CHECK(gwarn.logType() == LogType::WARNING);
    GManipulator const glog = GEM_LOGGING;
    CHECK(glog.logType() == LogType::LOGGING);
    GManipulator const gfile = GEM_FILE;
    CHECK(gfile.logType() == LogType::FILE);
    GManipulator const gso = GEM_STDOUT;
    CHECK(gso.logType() == LogType::STDOUT);
    GManipulator const gse = GEM_STDERR;
    CHECK(gse.logType() == LogType::STDERR);

    // Macros that include a location string should populate accomp info.
    CHECK(gex.hasAccompInfo());
    CHECK(gwarn.hasAccompInfo());

    // Macros that do not should leave it empty.
    CHECK_FALSE(glog.hasAccompInfo());
    CHECK_FALSE(gfile.hasAccompInfo());
}

// ---------------------------------------------------------------------------
// GLogStreamer::operator<<(GManipulator&): switch arms.
//
// These go through the real `GEM_LOGGER` singleton. The WARNING and LOGGING arms, with and without a
// source, are checked with a recording target further down. GEM_ERROR is tested in GErrorReportTests,
// in a working directory of its own, as it writes GEM-EXCEPTION.log. TERMINATION is not exercised: it
// calls std::terminate().

TEST_CASE(
    "GLogStreamer << GEM_STDOUT and GEM_STDERR write the message to their stream",
    "[common][logger][manipulator]"
) {
    std::string out;
    std::string err;
    {
        GCapturedStream const captured_out(std::cout);
        GCapturedStream const captured_err(std::cerr);
        GEM_LOGGER << "to stdout " << 42 << '\n' << GEM_STDOUT;
        GEM_LOGGER << "to stderr " << 43 << '\n' << GEM_STDERR;
        out = captured_out.text();
        err = captured_err.text();
    }

    CHECK(out == "to stdout 42\n");
    CHECK(err == "to stderr 43\n");
}

TEST_CASE(
    "GLogStreamer << GEM_FILE with a path writes to that file",
    "[common][logger][manipulator]"
) {
    auto const path = scratchPath("one_time.log");

    CHECK_NOTHROW(GEM_LOGGER.toFile(path) << "one-time-payload" << '\n' << GEM_FILE);
    REQUIRE(std::filesystem::exists(path));

    std::string const content = loadTextDataFromFile(path);
    CHECK(content.contains("one-time-payload"));

    std::filesystem::remove(path);
}

TEST_CASE("GLogStreamer << GEM_FILE without a path throws", "[common][logger][manipulator]") {
    // The path-less form must complain: there is no destination to write to.
    CHECK_THROWS_AS(GEM_LOGGER << "should-fail" << '\n' << GEM_FILE, GException);
}

TEST_CASE(
    "GLogger::setDefaultLogTarget routes logWithSource() through the new default",
    "[common][logger]"
) {
    GLogger g;
    auto const cap = std::make_shared<GCapturedLog>();
    g.setDefaultLogTarget(cap);

    g.logWithSource("payload\n", "ext");
    REQUIRE(cap->messages().size() == 1);
    CHECK(cap->messages()[0] == "[ext] payload\n");
}

// ---------------------------------------------------------------------------
// Re-entry: a target whose own path logs again through GEM_LOGGER on the same thread (a record
// sink's backup warning, a plot sink's warning). The inner call must not lock the logger's
// mutex a second time -- a deadlock -- and must not reach the targets; it goes to std::cerr.

namespace {

// A target that logs again through GEM_LOGGER from inside log(), with the given manipulator
class GReenteringTarget : public GBaseLogTarget {
public:
    explicit GReenteringTarget(LogType inner)
      : inner_(inner) {
    }
    void
    log(std::string const &msg, LogType /* severity */, std::string const &src) const override {
        messages.push_back(src.empty() ? msg : std::format("[{}] {}", src, msg));
        GEM_LOGGER << "inner message" << '\n' << GManipulator(inner_);
    }
    mutable std::vector<std::string> messages;

private:
    LogType inner_;
};

// Logs twice through a GReenteringTarget: the outer messages reach it, the inner ones std::cerr
void checkReentry(LogType inner) {
    auto const target = std::make_shared<GReenteringTarget>(inner);
    GEM_LOGGER.addLogTarget(target);
    std::string err;
    {
        GCapturedStream const capture(std::cerr);
        GEM_LOGGER << "outer message" << '\n' << GEM_LOGGING;
        GEM_LOGGER.withSource("src") << "outer with source" << '\n' << GEM_WARNING;
        err = capture.text();
    }
    GEM_LOGGER.resetLogTargets();

    REQUIRE(target->messages.size() == 2);
    CHECK(target->messages[0] == "outer message\n");
    CHECK(target->messages[1].starts_with("[src] "));
    CHECK(target->messages[1].contains("outer with source"));
    auto const first = err.find("inner message");
    REQUIRE(first != std::string::npos);
    CHECK(err.find("inner message", first + 1) != std::string::npos);
}

} // namespace

TEST_CASE(
    "GLogger: a target that logs again with GEM_LOGGING does not deadlock",
    "[common][logger][reentry]"
) {
    checkReentry(LogType::LOGGING);
}

TEST_CASE(
    "GLogger: a target that logs again with GEM_WARNING does not deadlock",
    "[common][logger][reentry]"
) {
    checkReentry(LogType::WARNING);
}

TEST_CASE(
    "GLogger: a target that writes with GEM_STDERR does not deadlock",
    "[common][logger][reentry]"
) {
    checkReentry(LogType::STDERR);
}

// ---------------------------------------------------------------------------
// Severity: the targets learn the kind of message

namespace {

// A target that records the severity and the source of each message
class GSeverityTarget : public GBaseLogTarget {
public:
    struct Entry {
        LogType severity;
        std::string source;
        std::string message;
    };
    void log(std::string const &msg, LogType severity, std::string const &src) const override {
        entries.push_back({severity, src, msg});
    }
    mutable std::vector<Entry> entries;
};

} // namespace

TEST_CASE(
    "GLogger: GEM_LOGGING and GEM_WARNING pass their severity to the targets",
    "[common][logger]"
) {
    auto const target = std::make_shared<GSeverityTarget>();
    GEM_LOGGER.addLogTarget(target);
    GEM_LOGGER << "plain" << '\n' << GEM_LOGGING;
    GEM_LOGGER << "careful" << '\n' << GEM_WARNING;
    GEM_LOGGER.withSource("modY") << "plain with source" << '\n' << GEM_LOGGING;
    GEM_LOGGER.withSource("modY") << "careful with source" << '\n' << GEM_WARNING;
    GEM_LOGGER.resetLogTargets();

    REQUIRE(target->entries.size() == 4);
    CHECK(target->entries[0].severity == LogType::LOGGING);
    CHECK(target->entries[0].message == "plain\n");
    CHECK(target->entries[1].severity == LogType::WARNING);
    CHECK(target->entries[1].message.contains("careful"));
    CHECK(target->entries[2].severity == LogType::LOGGING);
    CHECK(target->entries[2].source == "modY");
    CHECK(target->entries[3].severity == LogType::WARNING);
    CHECK(target->entries[3].source == "modY");
}

// A string literal names a source with withSource(), a character string a file with toFile(): the
// literal must not be ambiguous between a std::string and a std::filesystem::path.
TEST_CASE("GLogger: withSource() and toFile() take a string literal", "[common][logger]") {
    auto const target = std::make_shared<GSeverityTarget>();
    GEM_LOGGER.addLogTarget(target);
    GEM_LOGGER.withSource("solver") << "from the solver" << '\n' << GEM_LOGGING;
    GEM_LOGGER.resetLogTargets();

    REQUIRE(target->entries.size() == 1);
    CHECK(target->entries[0].source == "solver");
    CHECK(target->entries[0].message == "from the solver\n");

    auto const path = scratchPath("literal_file.log");
    // A character pointer, the type a literal decays to (a literal would write to the working directory)
    GEM_LOGGER.toFile(path.c_str()) << "to the file" << '\n' << GEM_FILE;
    std::string const content = loadTextDataFromFile(path);
    CHECK(content.contains("to the file"));
    std::filesystem::remove(path);
}

TEST_CASE(
    "GLogger::log: a target without the severity overloads still gets the message",
    "[common][logger]"
) {
    GLogger g;
    auto const target = std::make_shared<GCapturedLog>();
    g.addLogTarget(target);
    g.log("a warning\n", LogType::WARNING);
    g.logWithSource("an exit\n", "modZ", LogType::EXIT);
    REQUIRE(target->messages().size() == 2);
    CHECK(target->messages()[0] == "a warning\n");
    CHECK(target->messages()[1] == "[modZ] an exit\n");
}

// ---------------------------------------------------------------------------
// Release: a target whose destructor logs (a record target closes its stream, and a failed
// close is reported through the log) must not be destroyed under the logger's mutex.

namespace {

class GLogsWhenDestroyedTarget : public GBaseLogTarget {
public:
    GLogsWhenDestroyedTarget() = default;
    GLogsWhenDestroyedTarget(GLogsWhenDestroyedTarget const &) = delete;
    GLogsWhenDestroyedTarget(GLogsWhenDestroyedTarget &&) = delete;
    GLogsWhenDestroyedTarget &operator=(GLogsWhenDestroyedTarget const &) = delete;
    GLogsWhenDestroyedTarget &operator=(GLogsWhenDestroyedTarget &&) = delete;
    ~GLogsWhenDestroyedTarget() override {
        GEM_LOGGER << "a target is destroyed" << '\n' << GEM_LOGGING;
    }
    void log(std::string const &, LogType, std::string const &) const override { /* nothing */
    }
};

} // namespace

TEST_CASE(
    "GLogger::resetLogTargets: a target whose destructor logs does not deadlock",
    "[common][logger][release]"
) {
    GEM_LOGGER.addLogTarget(std::make_shared<GLogsWhenDestroyedTarget>());
    GEM_LOGGER.resetLogTargets();
    CHECK_FALSE(GEM_LOGGER.hasLogTargets());
}

TEST_CASE(
    "GLogger::setDefaultLogTarget: a replaced default whose destructor logs does not deadlock",
    "[common][logger][release]"
) {
    GEM_LOGGER.setDefaultLogTarget(std::make_shared<GLogsWhenDestroyedTarget>());
    GEM_LOGGER.setDefaultLogTarget(std::make_shared<GConsoleLogger>());
    CHECK_FALSE(GEM_LOGGER.hasLogTargets());
}

// ---------------------------------------------------------------------------
// GRecordLogTarget: the log as a stream of the recorder

namespace {

// The records of a CSV file, each a list of its fields; a quoted field may hold line breaks
std::vector<std::vector<std::string>> csvRecords(std::filesystem::path const &file) {
    std::string const text = loadTextDataFromFile(file);
    std::vector<std::vector<std::string>> records;
    std::vector<std::string> fields(1);
    bool quoted = false;
    for(std::size_t i = 0; i < text.size(); ++i) {
        char const c = text[i];
        if(quoted && c == '"' && i + 1 < text.size() && text[i + 1] == '"') {
            fields.back() += '"';
            ++i;
        }
        else if(c == '"') {
            quoted = not quoted;
        }
        else if(not quoted && c == ',') {
            fields.emplace_back();
        }
        else if(not quoted && c == '\n') {
            records.push_back(std::exchange(fields, std::vector<std::string>(1)));
        }
        else {
            fields.back() += c;
        }
    }
    return records;
}

} // namespace

TEST_CASE(
    "GRecordLogTarget: severity and source arrive in their columns",
    "[common][logger][record]"
) {
    GRecordScratch const dir("gem_test_scratch", "severity");
    Record::recorder().addSink("log", std::make_unique<Record::GJsonLinesSink>());
    GEM_LOGGER.addLogTarget(std::make_shared<GRecordLogTarget>());
    GEM_LOGGER << "plain message" << '\n' << GEM_LOGGING;
    GEM_LOGGER.withSource("modA") << "careful" << '\n' << GEM_WARNING;
    GEM_LOGGER.resetLogTargets();

    auto const rows = csvRecords(dir / "log.csv");
    REQUIRE(rows.size() == 3);
    CHECK(rows[0] == std::vector<std::string>{"time", "severity", "source", "text"});
    REQUIRE(rows[1].size() == 4);
    CHECK(rows[1][0].ends_with('Z'));
    CHECK(rows[1][1] == "LOGGING");
    CHECK(rows[1][2].empty());
    CHECK(rows[1][3] == "plain message\n");
    REQUIRE(rows[2].size() == 4);
    CHECK(rows[2][1] == "WARNING");
    CHECK(rows[2][2] == "modA");
    CHECK(rows[2][3].contains("careful"));
    CHECK(std::filesystem::exists(dir / "log.jsonl")); // the sink of addSink() joined the stream
}

TEST_CASE("GRecordLogTarget: a multi-line message is one row", "[common][logger][record]") {
    GRecordScratch const dir("gem_test_scratch", "multiline");
    GEM_LOGGER.addLogTarget(std::make_shared<GRecordLogTarget>());
    std::string const message = "first line\nsecond line, with a comma\n\"quoted\"\n";
    GEM_LOGGER << message << GEM_LOGGING;
    GEM_LOGGER.resetLogTargets();

    auto const rows = csvRecords(dir / "log.csv");
    REQUIRE(rows.size() == 2);
    REQUIRE(rows[1].size() == 4);
    CHECK(rows[1][3] == message);
}

TEST_CASE(
    "GRecordLogTarget: messages from several threads stay whole",
    "[common][logger][record]"
) {
    GRecordScratch const dir("gem_test_scratch", "threads");
    GEM_LOGGER.addLogTarget(std::make_shared<GRecordLogTarget>());
    constexpr std::size_t N_THREADS = 8;
    constexpr std::size_t N_MESSAGES = 50;
    std::set<std::string> expected;
    for(std::size_t t = 0; t < N_THREADS; ++t) {
        for(std::size_t i = 0; i < N_MESSAGES; ++i) {
            expected.insert(
                std::format("thread {} message {}\nsecond line of {}/{}\n", t, i, t, i)
            );
        }
    }
    {
        std::vector<std::jthread> threads;
        threads.reserve(N_THREADS);
        for(std::size_t t = 0; t < N_THREADS; ++t) {
            threads.emplace_back([t] {
                for(std::size_t i = 0; i < N_MESSAGES; ++i) {
                    GEM_LOGGER << "thread " << t << " message " << i << '\n'
                               << "second line of " << t << "/" << i << '\n'
                               << GEM_LOGGING;
                }
            });
        }
    }
    GEM_LOGGER.resetLogTargets();

    auto const rows = csvRecords(dir / "log.csv");
    REQUIRE(rows.size() == 1 + N_THREADS * N_MESSAGES);
    std::set<std::string> texts;
    for(std::size_t r = 1; r < rows.size(); ++r) {
        REQUIRE(rows[r].size() == 4);
        texts.insert(rows[r][3]);
    }
    CHECK(texts == expected);
}

TEST_CASE(
    "GRecordLogTarget: the backup warning of its own stream goes to std::cerr",
    "[common][logger][record]"
) {
    GRecordScratch const dir("gem_test_scratch", "backup");
    std::filesystem::create_directories(dir / "");
    std::ofstream(dir / "log.csv") << "an earlier file\n";
    GEM_LOGGER.addLogTarget(std::make_shared<GRecordLogTarget>());
    std::string err;
    {
        GCapturedStream const capture(std::cerr);
        GEM_LOGGER << "the first message" << '\n'
                   << GEM_LOGGING; // the sink backs up log.csv and warns
        err = capture.text();
    }
    GEM_LOGGER.resetLogTargets();

    CHECK(err.contains("Attempt to output information to file"));
    auto const rows = csvRecords(dir / "log.csv");
    REQUIRE(rows.size() == 2);
    CHECK(rows[1][3] == "the first message\n");
}

TEST_CASE(
    "GRecordLogTarget: a message after closeAll() goes to std::cerr",
    "[common][logger][record]"
) {
    GRecordScratch const dir("gem_test_scratch", "closed");
    GEM_LOGGER.addLogTarget(std::make_shared<GRecordLogTarget>());
    GEM_LOGGER << "before the close" << '\n' << GEM_LOGGING;
    Record::recorder().closeAll();
    std::string err;
    {
        GCapturedStream const capture(std::cerr);
        CHECK_NOTHROW(GEM_LOGGER << "after the close" << '\n' << GEM_LOGGING);
        err = capture.text();
    }
    GEM_LOGGER.resetLogTargets();

    CHECK(err.contains("after the close"));
    auto const rows = csvRecords(dir / "log.csv");
    REQUIRE(rows.size() == 2);
    CHECK(rows[1][3] == "before the close\n");
}

TEST_CASE(
    "GRecordLogTarget with a GTextSink: one message per line with time and severity in front",
    "[common][logger][record]"
) {
    GRecordScratch const dir("gem_test_scratch", "text");
    GEM_LOGGER.addLogTarget(
        std::make_shared<GRecordLogTarget>(
            "plain",
            Record::sinkList(std::make_unique<Record::GTextSink>())
        )
    );
    GEM_LOGGER << "first message" << '\n' << GEM_LOGGING;
    GEM_LOGGER << "second message, no line break" << GEM_LOGGING;
    GEM_LOGGER.withSource("modA") << "from a source" << '\n' << GEM_LOGGING;
    GEM_LOGGER << "careful" << '\n' << GEM_WARNING;
    GEM_LOGGER.resetLogTargets();

    std::vector<std::string> const lines = Gem::Common::Testing::linesOf(dir / "plain.log");
    REQUIRE(lines.size() > 4);
    // "2026-11-22T14:56:03Z LOGGING first message": the time to the second, in UTC
    REQUIRE(lines[0].size() > 21);
    CHECK(lines[0][20] == ' ');
    CHECK(lines[0][4] == '-');
    CHECK(lines[0][10] == 'T');
    CHECK(lines[0][19] == 'Z');
    CHECK(lines[0].substr(21) == "LOGGING first message");
    CHECK(lines[1].substr(21) == "LOGGING second message, no line break");
    CHECK(lines[2].substr(21) == "LOGGING modA from a source");
    CHECK(lines[3].substr(21) == "WARNING"); // the banner of a warning begins on the next line
    CHECK(std::ranges::any_of(lines, [](std::string const &l) { return l.contains("careful"); }));
}

// ---------------------------------------------------------------------------
// The rest of the public surface: GEM_LOGEXIT's manipulator, locationString(), GEM_LOGGER_PTR, the
// manipulator overloads of GLogger and GLogStreamer, and what toStdOut() / toStdErr() write

namespace {
/** @brief A manipulator of the std::ios form, as a user may write one */
std::ios &upperCase(std::ios &stream) {
    stream.setf(std::ios::uppercase);
    return stream;
}

/** @brief Calls locationString() from a function whose name the test knows */
std::string placeOfThisFunction() {
    return locationString();
}
} // namespace

TEST_CASE(
    "GManipulator: GEM_LOGEXIT stores the return code and the place",
    "[common][logger][macros]"
) {
    GManipulator const m = GEM_LOGEXIT(7);
    CHECK(m.logType() == LogType::EXIT);
    CHECK(m.returnCode() == 7);
    CHECK(m.hasAccompInfo());
    CHECK(m.accompInfo().contains("GLoggerTests.cpp"));

    // Without a return code it is 0
    CHECK(GManipulator(LogType::LOGGING).returnCode() == 0);
}

TEST_CASE(
    "locationString(): names the file and line and function of the call",
    "[common][logger]"
) {
    std::string const where = placeOfThisFunction();
    CHECK(where.starts_with("in file "));
    CHECK(where.contains("GLoggerTests.cpp at line "));
    CHECK(where.contains("placeOfThisFunction"));
}

TEST_CASE("GEM_LOGGER_PTR: is the logger that GEM_LOGGER names", "[common][logger]") {
    CHECK(GEM_LOGGER_PTR.get() == &GEM_LOGGER);
}

TEST_CASE(
    "GLogger and GLogStreamer: the three kinds of stream manipulators reach the message",
    "[common][logger]"
) {
    GLogger g;
    // NOLINTNEXTLINE(performance-avoid-endl): the manipulator overload is the subject
    std::string const with_endl = (g << std::endl).content();
    CHECK(with_endl == "\n");
    CHECK((g << '\n').content() == "\n");
    CHECK((g << std::hex << 255).content() == "ff");
    CHECK((g << upperCase << std::hex << 255).content() == "FF");

    GLogStreamer s;
    s << std::hex << 255 << ' ' << upperCase << 255;
    CHECK(s.content() == "ff FF");
}

TEST_CASE("GLogger::toStdOut / toStdErr write the message unchanged", "[common][logger]") {
    std::string out;
    std::string err;
    {
        GCapturedStream const captured_out(std::cout);
        GCapturedStream const captured_err(std::cerr);
        GLogger g;
        g.toStdOut("to standard output\n");
        g.toStdErr("to standard error\n");
        out = captured_out.text();
        err = captured_err.text();
    }

    CHECK(out == "to standard output\n");
    CHECK(err == "to standard error\n");
}

// ---------------------------------------------------------------------------
// A target that throws: its message goes to std::cerr, the other targets get theirs, and the caller of
// the logger notices nothing (in a pool's worker the exception would end the process)

namespace {
/** A target that cannot write */
class GThrowingTarget : public GBaseLogTarget {
public:
    void
    log(std::string const & /*message*/,
        LogType /*severity*/,
        std::string const & /*source*/) const override {
        throw std::runtime_error("the disk is full");
    }
};
} // namespace

TEST_CASE("GLogger: a target that throws disturbs neither caller nor targets", "[common][logger]") {
    GCapturedStream const err(std::cerr);
    GLogger logger;
    SECTION("a registered target") {
        auto const after = std::make_shared<GCapturedLog>();
        logger.addLogTarget(std::make_shared<GThrowingTarget>());
        logger.addLogTarget(after);
        CHECK_NOTHROW(logger.log("the message", LogType::ERROR_REPORT));
        CHECK_NOTHROW(logger.logWithSource("another", "module", LogType::LOGGING));
        CHECK(after->messages() == std::vector<std::string>{"the message", "[module] another"});
    }
    SECTION("the default target") {
        logger.setDefaultLogTarget(std::make_shared<GThrowingTarget>());
        CHECK_NOTHROW(logger.log("the message", LogType::LOGGING));
    }
    CHECK(err.text().contains("the disk is full"));
    CHECK(err.text().contains("the message"));
}
