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

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <streambuf>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GRecordLogTarget.hpp"
#include "common/record/GJsonLinesSink.hpp"
#include "common/record/GRecorder.hpp"
#include "common/record/GTextSink.hpp"
#include "common/testing/GStandardTests.hpp"

using namespace Gem::Common;

// ---------------------------------------------------------------------------
// Capture-target: a log sink that stores every message it receives for the
// test to inspect. Used in place of the console/file loggers.

namespace {

class CapturingTarget : public GBaseLogTarget {
public:
    using GBaseLogTarget::log;
    using GBaseLogTarget::logWithSource;
    void log(std::string const &msg) const override {
        std::scoped_lock const lk(m_);
        messages.push_back(msg);
    }
    void logWithSource(std::string const &msg, std::string const &src) const override {
        std::scoped_lock const lk(m_);
        messages.push_back("[" + src + "] " + msg);
    }
    mutable std::mutex m_;
    mutable std::vector<std::string> messages;
};

// Build a unique scratch path for file-based tests.
std::filesystem::path scratch(std::string const &tag) {
    auto base = Gem::Common::Testing::processScratchPath("gem_logger_tests");
    std::filesystem::create_directories(base);
    return base / tag;
}

} // namespace

// ---------------------------------------------------------------------------
// GManipulator

TEST_CASE("GManipulator: stores log type with no accompanying info", "[common][logger]") {
    GManipulator const m(logType::STDOUT);
    CHECK(m.getLogType() == logType::STDOUT);
    CHECK_FALSE(m.hasAccompInfo());
    CHECK(m.getAccompInfo().empty());
}

TEST_CASE("GManipulator: stores accompanying info when provided", "[common][logger]") {
    GManipulator const m("call-site-info", logType::ERROR_REPORT);
    CHECK(m.getLogType() == logType::ERROR_REPORT);
    CHECK(m.hasAccompInfo());
    CHECK(m.getAccompInfo() == "call-site-info");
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
    CHECK(s.getExtension().empty());
    CHECK_FALSE(s.hasOneTimeLogFile());
}

TEST_CASE("GLogStreamer: extension ctor populates the extension field", "[common][logger]") {
    // Explicit std::string disambiguates against the path ctor (the bare
    // string literal would otherwise be a viable conversion to both).
    GLogStreamer const s{std::string{"module-a"}};
    CHECK(s.hasExtension());
    CHECK(s.getExtension() == "module-a");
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
    CHECK(s.getOneTimeLogFile() == p);
    CHECK_FALSE(s.hasExtension());
}

TEST_CASE("GLogStreamer: templated operator<< accumulates streamable values", "[common][logger]") {
    GLogStreamer s;
    s << "x=" << 42 << " y=" << 3.5;
    CHECK(s.content().contains("x=42"));
    CHECK(s.content().contains("y=3.5"));
}

TEST_CASE(
    "GLogStreamer: std::endl manipulator goes through the dedicated overload",
    "[common][logger]"
) {
    GLogStreamer s;
    s << "line1" << std::endl << "line2";
    CHECK(s.content().contains("line1\n"));
    CHECK(s.content().contains("line2"));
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

TEST_CASE("GConsoleLogger::log: callable", "[common][logger]") {
    // log() writes to std::clog. We can't easily intercept that here without
    // redirecting global streams, so we only assert it does not throw.
    GConsoleLogger const l;
    CHECK_NOTHROW(l.log("hello\n"));
    CHECK_NOTHROW(l.logWithSource("hello\n", "source-x"));
}

// The severity overloads of GBaseLogTarget are callable through the concrete type. GConsoleLogger
// overrides only the forms without severity; a using-declaration keeps the severity forms callable.
static_assert(requires(GConsoleLogger const &l) {
    l.log(std::string(), logType::WARNING);
    l.logWithSource(std::string(), std::string(), logType::WARNING);
});

TEST_CASE(
    "GConsoleLogger: the severity overloads log through the concrete type",
    "[common][logger]"
) {
    std::ostringstream captured;
    std::streambuf *const old_buffer = std::clog.rdbuf(captured.rdbuf());
    GConsoleLogger const l;
    l.log("with severity\n", logType::WARNING);
    l.logWithSource("with source and severity\n", "source-y", logType::WARNING);
    std::clog.rdbuf(old_buffer);

    CHECK(captured.str().contains("with severity\n"));
    CHECK(captured.str().contains("\"source-y\""));
    CHECK(captured.str().contains("with source and severity\n"));
}

// ---------------------------------------------------------------------------
// GLogger: target registration / dispatch

TEST_CASE("GLogger: addLogTarget+log routes to every registered target", "[common][logger]") {
    // We instantiate a private GLogger just so we
    // get its public API without entangling with the singleton.
    GLogger g;
    auto t1 = std::make_shared<CapturingTarget>();
    auto t2 = std::make_shared<CapturingTarget>();
    g.addLogTarget(t1);
    g.addLogTarget(t2);
    CHECK(g.hasLogTargets());

    g.log("hello\n");
    REQUIRE(t1->messages.size() == 1);
    REQUIRE(t2->messages.size() == 1);
    CHECK(t1->messages[0] == "hello\n");
    CHECK(t2->messages[0] == "hello\n");
}

TEST_CASE("GLogger::resetLogTargets clears the registry", "[common][logger]") {
    GLogger g;
    g.addLogTarget(std::make_shared<CapturingTarget>());
    REQUIRE(g.hasLogTargets());
    g.resetLogTargets();
    CHECK_FALSE(g.hasLogTargets());
}

TEST_CASE("GLogger::addLogTarget(empty) throws", "[common][logger]") {
    GLogger g;
    CHECK_THROWS_AS(g.addLogTarget(std::shared_ptr<GBaseLogTarget>{}), gem_exception);
}

TEST_CASE("GLogger::setDefaultLogTarget(empty) throws", "[common][logger]") {
    GLogger g;
    CHECK_THROWS_AS(g.setDefaultLogTarget(std::shared_ptr<GBaseLogTarget>{}), gem_exception);
}

TEST_CASE(
    "GLogger: without custom targets log() falls back to the default target",
    "[common][logger]"
) {
    GLogger g;
    auto def = std::make_shared<CapturingTarget>();
    g.setDefaultLogTarget(def);
    CHECK_FALSE(g.hasLogTargets());

    g.log("via-default\n");
    REQUIRE(def->messages.size() == 1);
    CHECK(def->messages[0] == "via-default\n");
}

TEST_CASE("GLogger::logWithSource: forwards to logWithSource on each target", "[common][logger]") {
    GLogger g;
    auto t1 = std::make_shared<CapturingTarget>();
    g.addLogTarget(t1);

    g.logWithSource("payload\n", "modX");
    REQUIRE(t1->messages.size() == 1);
    CHECK(t1->messages[0] == "[modX] payload\n");
}

// ---------------------------------------------------------------------------
// LOCATIONSTRING / GEM_ERROR / GEM_WARNING / GEM_LOGGING / GEM_FILE / GEM_STDOUT / GEM_STDERR
// macros — only check that they compile and yield the expected log type.

TEST_CASE(
    "GLogger macros: each produces a GManipulator of the expected type",
    "[common][logger][macros]"
) {
    GManipulator const gex = GEM_ERROR;
    CHECK(gex.getLogType() == logType::ERROR_REPORT);
    GManipulator const gterm = GEM_TERMINATION;
    CHECK(gterm.getLogType() == logType::TERMINATION);
    GManipulator const gwarn = GEM_WARNING;
    CHECK(gwarn.getLogType() == logType::WARNING);
    GManipulator const glog = GEM_LOGGING;
    CHECK(glog.getLogType() == logType::LOGGING);
    GManipulator const gfile = GEM_FILE;
    CHECK(gfile.getLogType() == logType::FILE);
    GManipulator const gso = GEM_STDOUT;
    CHECK(gso.getLogType() == logType::STDOUT);
    GManipulator const gse = GEM_STDERR;
    CHECK(gse.getLogType() == logType::STDERR);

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
// These go through the real `GEM_LOGGER` singleton (the warning/logging paths go to the registered
// targets -- by default the console). GEM_ERROR is tested in GErrorReportTests, in a working
// directory of its own, as it writes GEM-EXCEPTION.log. TERMINATION is deliberately NOT exercised
// -- it would call std::terminate().

TEST_CASE(
    "GLogStreamer << GEM_WARNING does not throw; emits to the logger sink",
    "[common][logger][manipulator]"
) {
    CHECK_NOTHROW(GEM_LOGGER << "warning text" << '\n' << GEM_WARNING);
}

TEST_CASE(
    "GLogStreamer << GEM_LOGGING does not throw; emits to the logger sink",
    "[common][logger][manipulator]"
) {
    CHECK_NOTHROW(GEM_LOGGER << "logging text" << '\n' << GEM_LOGGING);
}

TEST_CASE(
    "GLogStreamer << GEM_STDOUT does not throw; writes via toStdOut",
    "[common][logger][manipulator]"
) {
    CHECK_NOTHROW(GEM_LOGGER << "to stdout " << 42 << '\n' << GEM_STDOUT);
}

TEST_CASE(
    "GLogStreamer << GEM_STDERR does not throw; writes via toStdErr",
    "[common][logger][manipulator]"
) {
    CHECK_NOTHROW(GEM_LOGGER << "to stderr " << 42 << '\n' << GEM_STDERR);
}

TEST_CASE(
    "GLogStreamer << GEM_FILE with a path writes to that file",
    "[common][logger][manipulator]"
) {
    auto path = scratch("one_time.log");
    std::filesystem::remove(path);

    CHECK_NOTHROW(GEM_LOGGER.toFile(path) << "one-time-payload" << '\n' << GEM_FILE);
    REQUIRE(std::filesystem::exists(path));

    std::ifstream ifs(path);
    std::string const content{std::istreambuf_iterator<char>(ifs), {}};
    CHECK(content.contains("one-time-payload"));

    std::filesystem::remove(path);
}

TEST_CASE("GLogStreamer << GEM_FILE without a path throws", "[common][logger][manipulator]") {
    // The path-less form must complain: there is no destination to write to.
    CHECK_THROWS_AS(GEM_LOGGER << "should-fail" << '\n' << GEM_FILE, gem_exception);
}

TEST_CASE(
    "GLogStreamer << GEM_WARNING with extension forwards through logWithSource",
    "[common][logger][manipulator]"
) {
    // GEM_LOGGER.withSource() captures a source name; the WARNING arm
    // then routes through logWithSource on every registered target.
    CHECK_NOTHROW(
        GEM_LOGGER.withSource("unit-test-module") << "warning with source" << '\n'
                                                  << GEM_WARNING
    );
}

TEST_CASE(
    "GLogStreamer << GEM_LOGGING with extension forwards through logWithSource",
    "[common][logger][manipulator]"
) {
    CHECK_NOTHROW(
        GEM_LOGGER.withSource("unit-test-module") << "logging with source" << '\n'
                                                  << GEM_LOGGING
    );
}

// ---------------------------------------------------------------------------
// terminateApplication() through the GLogger template surface: we do NOT
// call it on the real singleton (it would terminate the process). Instead we
// instantiate a private GLogger and just check that the lock /
// stderr write portion of the function compiles & accepts input.
//
// (The post-stderr std::terminate() call is intentionally unreachable in
// tests; this is documented in COVERAGE.md as an excluded death path.)

TEST_CASE(
    "GLogger::toStdOut / toStdErr emit the supplied message",
    "[common][logger][manipulator]"
) {
    GLogger g;
    CHECK_NOTHROW(g.toStdOut("via toStdOut\n"));
    CHECK_NOTHROW(g.toStdErr("via toStdErr\n"));
}

// ---------------------------------------------------------------------------
// GLogger::setDefaultLogTarget: success path — verify the default is actually used

TEST_CASE("GLogger::setDefaultLogTarget routes log() through the new default", "[common][logger]") {
    GLogger g;
    auto cap = std::make_shared<CapturingTarget>();
    g.setDefaultLogTarget(cap);

    g.log("routed-via-default\n");
    REQUIRE(cap->messages.size() == 1);
    CHECK(cap->messages[0] == "routed-via-default\n");
}

TEST_CASE(
    "GLogger::setDefaultLogTarget routes logWithSource() through the new default",
    "[common][logger]"
) {
    GLogger g;
    auto cap = std::make_shared<CapturingTarget>();
    g.setDefaultLogTarget(cap);

    g.logWithSource("payload\n", "ext");
    REQUIRE(cap->messages.size() == 1);
    CHECK(cap->messages[0] == "[ext] payload\n");
}

// ---------------------------------------------------------------------------
// Re-entry: a target whose own path logs again through GEM_LOGGER on the same thread (a record
// sink's backup warning, a plot emitter's warning). The inner call must not lock the logger's
// mutex a second time -- a deadlock -- and must not reach the targets; it goes to std::cerr.

namespace {

// Redirects std::cerr into a string for the life of the object
class CerrCapture {
public:
    CerrCapture()
      : old_(std::cerr.rdbuf(buffer_.rdbuf())) {
    }
    ~CerrCapture() {
        std::cerr.rdbuf(old_);
    }
    CerrCapture(CerrCapture const &) = delete;
    CerrCapture &operator=(CerrCapture const &) = delete;
    CerrCapture(CerrCapture &&) = delete;
    CerrCapture &operator=(CerrCapture &&) = delete;

    [[nodiscard]] std::string text() const {
        return buffer_.str();
    }

private:
    std::ostringstream buffer_;
    std::streambuf *old_;
};

// A target that logs again through GEM_LOGGER from inside log(), with the given manipulator
class ReenteringTarget : public GBaseLogTarget {
public:
    using GBaseLogTarget::log;
    using GBaseLogTarget::logWithSource;
    explicit ReenteringTarget(logType inner)
      : inner_(inner) {
    }
    void log(std::string const &msg) const override {
        messages.push_back(msg);
        GEM_LOGGER << "inner message" << '\n' << GManipulator(inner_);
    }
    void logWithSource(std::string const &msg, std::string const &src) const override {
        this->log("[" + src + "] " + msg);
    }
    mutable std::vector<std::string> messages;

private:
    logType inner_;
};

// Logs twice through a ReenteringTarget: the outer messages reach it, the inner ones std::cerr
void checkReentry(logType inner) {
    auto target = std::make_shared<ReenteringTarget>(inner);
    GEM_LOGGER.addLogTarget(target);
    std::string err;
    {
        CerrCapture const capture;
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
    checkReentry(logType::LOGGING);
}

TEST_CASE(
    "GLogger: a target that logs again with GEM_WARNING does not deadlock",
    "[common][logger][reentry]"
) {
    checkReentry(logType::WARNING);
}

TEST_CASE(
    "GLogger: a target that writes with GEM_STDERR does not deadlock",
    "[common][logger][reentry]"
) {
    checkReentry(logType::STDERR);
}

// ---------------------------------------------------------------------------
// Severity: the targets learn the kind of message

namespace {

// A target that records the severity and the source of each message
class SeverityTarget : public GBaseLogTarget {
public:
    struct Entry {
        logType severity;
        std::string source;
        std::string message;
    };
    void log(std::string const &msg) const override {
        entries.push_back({logType::FILE, "", msg}); // only the severity overloads are expected
    }
    void logWithSource(std::string const &msg, std::string const &src) const override {
        entries.push_back({logType::FILE, src, msg});
    }
    void log(std::string const &msg, logType severity) const override {
        entries.push_back({severity, "", msg});
    }
    void
    logWithSource(std::string const &msg, std::string const &src, logType severity) const override {
        entries.push_back({severity, src, msg});
    }
    mutable std::vector<Entry> entries;
};

} // namespace

TEST_CASE(
    "GLogger: GEM_LOGGING and GEM_WARNING pass their severity to the targets",
    "[common][logger]"
) {
    auto target = std::make_shared<SeverityTarget>();
    GEM_LOGGER.addLogTarget(target);
    GEM_LOGGER << "plain" << '\n' << GEM_LOGGING;
    GEM_LOGGER << "careful" << '\n' << GEM_WARNING;
    GEM_LOGGER.withSource("modY") << "plain with source" << '\n' << GEM_LOGGING;
    GEM_LOGGER.withSource("modY") << "careful with source" << '\n' << GEM_WARNING;
    GEM_LOGGER.resetLogTargets();

    REQUIRE(target->entries.size() == 4);
    CHECK(target->entries[0].severity == logType::LOGGING);
    CHECK(target->entries[0].message == "plain\n");
    CHECK(target->entries[1].severity == logType::WARNING);
    CHECK(target->entries[1].message.contains("careful"));
    CHECK(target->entries[2].severity == logType::LOGGING);
    CHECK(target->entries[2].source == "modY");
    CHECK(target->entries[3].severity == logType::WARNING);
    CHECK(target->entries[3].source == "modY");
}

// A string literal names a source with withSource(), a character string a file with toFile(): the
// literal must not be ambiguous between a std::string and a std::filesystem::path.
TEST_CASE("GLogger: withSource() and toFile() take a string literal", "[common][logger]") {
    auto target = std::make_shared<SeverityTarget>();
    GEM_LOGGER.addLogTarget(target);
    GEM_LOGGER.withSource("solver") << "from the solver" << '\n' << GEM_LOGGING;
    GEM_LOGGER.resetLogTargets();

    REQUIRE(target->entries.size() == 1);
    CHECK(target->entries[0].source == "solver");
    CHECK(target->entries[0].message == "from the solver\n");

    auto const path = scratch("literal_file.log");
    std::filesystem::remove(path);
    // A character pointer, the type a literal decays to (a literal would write to the working directory)
    GEM_LOGGER.toFile(path.c_str()) << "to the file" << '\n' << GEM_FILE;
    std::ifstream ifs(path);
    std::string const content{std::istreambuf_iterator<char>(ifs), {}};
    CHECK(content.contains("to the file"));
    std::filesystem::remove(path);
}

TEST_CASE(
    "GLogger::log: a target without the severity overloads still gets the message",
    "[common][logger]"
) {
    GLogger g;
    auto target = std::make_shared<CapturingTarget>();
    g.addLogTarget(target);
    g.log("a warning\n", logType::WARNING);
    g.logWithSource("an exit\n", "modZ", logType::EXIT);
    REQUIRE(target->messages.size() == 2);
    CHECK(target->messages[0] == "a warning\n");
    CHECK(target->messages[1] == "[modZ] an exit\n");
}

// ---------------------------------------------------------------------------
// Release: a target whose destructor logs (a record target closes its stream, and a failed
// close is reported through the log) must not be destroyed under the logger's mutex.

namespace {

class LogsWhenDestroyedTarget : public GBaseLogTarget {
public:
    using GBaseLogTarget::log;
    using GBaseLogTarget::logWithSource;
    LogsWhenDestroyedTarget() = default;
    LogsWhenDestroyedTarget(LogsWhenDestroyedTarget const &) = delete;
    LogsWhenDestroyedTarget(LogsWhenDestroyedTarget &&) = delete;
    LogsWhenDestroyedTarget &operator=(LogsWhenDestroyedTarget const &) = delete;
    LogsWhenDestroyedTarget &operator=(LogsWhenDestroyedTarget &&) = delete;
    ~LogsWhenDestroyedTarget() override {
        GEM_LOGGER << "a target is destroyed" << '\n' << GEM_LOGGING;
    }
    void log(std::string const &) const override { /* nothing */
    }
    void logWithSource(std::string const &, std::string const &) const override { /* nothing */
    }
};

} // namespace

TEST_CASE(
    "GLogger::resetLogTargets: a target whose destructor logs does not deadlock",
    "[common][logger][release]"
) {
    GEM_LOGGER.addLogTarget(std::make_shared<LogsWhenDestroyedTarget>());
    GEM_LOGGER.resetLogTargets();
    CHECK_FALSE(GEM_LOGGER.hasLogTargets());
}

TEST_CASE(
    "GLogger::setDefaultLogTarget: a replaced default whose destructor logs does not deadlock",
    "[common][logger][release]"
) {
    GEM_LOGGER.setDefaultLogTarget(std::make_shared<LogsWhenDestroyedTarget>());
    GEM_LOGGER.setDefaultLogTarget(std::make_shared<GConsoleLogger>());
    CHECK_FALSE(GEM_LOGGER.hasLogTargets());
}

// ---------------------------------------------------------------------------
// GRecordLogTarget: the log as a stream of the recorder

namespace {

// A fresh record directory per test case; at its end the targets are reset (which closes the
// log stream) and every other stream is closed
class RecordScratch {
public:
    explicit RecordScratch(std::string const &tag)
      : dir_(scratch(
            tag + "_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())
        )) {
        Record::recorder().setDirectory(dir_);
    }
    RecordScratch(RecordScratch const &) = delete;
    RecordScratch(RecordScratch &&) = delete;
    RecordScratch &operator=(RecordScratch const &) = delete;
    RecordScratch &operator=(RecordScratch &&) = delete;
    ~RecordScratch() {
        GEM_LOGGER.resetLogTargets();
        Record::recorder().closeAll();
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);
    }
    std::filesystem::path operator/(std::string const &name) const {
        return dir_ / name;
    }

private:
    std::filesystem::path dir_;
};

// The records of a CSV file, each a list of its fields; a quoted field may hold line breaks
std::vector<std::vector<std::string>> csvRecords(std::filesystem::path const &file) {
    std::ifstream in(file);
    std::string const text{std::istreambuf_iterator<char>(in), {}};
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
    RecordScratch const dir("severity");
    Record::recorder().addSink("log", std::make_shared<Record::GJsonLinesSink>());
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
    RecordScratch const dir("multiline");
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
    RecordScratch const dir("threads");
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
    RecordScratch const dir("backup");
    std::filesystem::create_directories(dir / "");
    std::ofstream(dir / "log.csv") << "an earlier file\n";
    GEM_LOGGER.addLogTarget(std::make_shared<GRecordLogTarget>());
    std::string err;
    {
        CerrCapture const capture;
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
    RecordScratch const dir("closed");
    GEM_LOGGER.addLogTarget(std::make_shared<GRecordLogTarget>());
    GEM_LOGGER << "before the close" << '\n' << GEM_LOGGING;
    Record::recorder().closeAll();
    std::string err;
    {
        CerrCapture const capture;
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
    RecordScratch const dir("text");
    GEM_LOGGER.addLogTarget(
        std::make_shared<GRecordLogTarget>(
            "plain",
            std::vector<std::shared_ptr<Record::GSink>>{std::make_shared<Record::GTextSink>()}
        )
    );
    GEM_LOGGER << "first message" << '\n' << GEM_LOGGING;
    GEM_LOGGER << "second message, no line break" << GEM_LOGGING;
    GEM_LOGGER.withSource("modA") << "from a source" << '\n' << GEM_LOGGING;
    GEM_LOGGER << "careful" << '\n' << GEM_WARNING;
    GEM_LOGGER.resetLogTargets();

    std::ifstream in(dir / "plain.log");
    std::vector<std::string> lines;
    for(std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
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
    CHECK(m.getLogType() == logType::EXIT);
    CHECK(m.getReturnCode() == 7);
    CHECK(m.hasAccompInfo());
    CHECK(m.getAccompInfo().contains("GLoggerTests.cpp"));

    // Without a return code it is 0
    CHECK(GManipulator(logType::LOGGING).getReturnCode() == 0);
}

TEST_CASE(
    "locationString(): names the file and line and function of the call",
    "[common][logger]"
) {
    std::string const where = placeOfThisFunction();
    CHECK(where.starts_with("in file "));
    CHECK(where.contains("GLoggerTests.cpp near line "));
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
    CHECK((g << std::endl).content() == "\n");
    CHECK((g << std::hex << 255).content() == "ff");
    CHECK((g << upperCase << std::hex << 255).content() == "FF");

    GLogStreamer s;
    s << std::hex << 255 << ' ' << upperCase << 255;
    CHECK(s.content() == "ff FF");
}

TEST_CASE("GLogger::toStdOut / toStdErr write the message unchanged", "[common][logger]") {
    std::ostringstream out;
    std::ostringstream err;
    std::streambuf *const old_out = std::cout.rdbuf(out.rdbuf());
    std::streambuf *const old_err = std::cerr.rdbuf(err.rdbuf());
    GLogger g;
    g.toStdOut("to standard output\n");
    g.toStdErr("to standard error\n");
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);

    CHECK(out.str() == "to standard output\n");
    CHECK(err.str() == "to standard error\n");
}
