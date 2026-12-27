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
 * @brief The tests of the recorder (GRecorder, GStream) and its sinks (CSV, JSON Lines, text). The
 * cases pin that every column type is written and reads back unchanged, the time column, that a
 * resumed run appends to its own file and cuts it back to its checkpoint, the backups, and the
 * GSink contract: open before write and close, close also after a failed open, rows held back by
 * flush_every reach the file at the close. A red means records of a run are lost, garbled or
 * duplicated.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <sys/resource.h>

#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <boost/json.hpp>

#include "common/GExceptions.hpp"
#include "common/GJsonIO.hpp"
#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/record/GCsvSink.hpp"
#include "common/record/GJsonLinesSink.hpp"
#include "common/record/GRecorder.hpp"
#include "common/record/GTextSink.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GRecordScratch.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"

#include "common/testing/GChildProcess.hpp"

using namespace Gem::Common::Record;

namespace {

using Gem::Common::Testing::GCapturedLog;
using Gem::Common::Testing::GRecordScratch;
using Gem::Common::Testing::linesOf;

// The fields of one CSV line (RFC 4180, without line breaks inside a field)
std::vector<std::string> csvFields(std::string const &line) {
    std::vector<std::string> fields(1);
    bool quoted = false;
    for(std::size_t i = 0; i < line.size(); ++i) {
        char const c = line[i];
        if(quoted) {
            if(c == '"' && i + 1 < line.size() && line[i + 1] == '"') {
                fields.back() += '"';
                ++i;
            }
            else if(c == '"') {
                quoted = false;
            }
            else {
                fields.back() += c;
            }
        }
        else if(c == '"') {
            quoted = true;
        }
        else if(c == ',') {
            fields.emplace_back();
        }
        else {
            fields.back() += c;
        }
    }
    return fields;
}

// The number of backups of a file in its directory
std::size_t backupsOf(std::filesystem::path const &file) {
    std::size_t n = 0;
    for(auto const &entry : std::filesystem::directory_iterator(file.parent_path())) {
        if(entry.path().filename().string().starts_with(file.filename().string() + ".bak_")) {
            ++n;
        }
    }
    return n;
}

// A sink that notes the calls it gets, and throws where it is told to: a std::exception, or
// something that is none
class GProbeSink final : public GSink {
public:
    enum class FailIn {
        NOWHERE,
        OPEN,
        CLOSE
    };
    explicit GProbeSink(FailIn fail = FailIn::NOWHERE, bool foreign = false)
      : fail_(fail)
      , foreign_(foreign) {
    }
    void open(GStreamInfo const &) override {
        this->note_("open", FailIn::OPEN);
    }
    void write(std::span<GRow const> rows) override {
        calls.push_back("write " + std::to_string(rows.size()));
    }
    void close() override {
        this->note_("close", FailIn::CLOSE);
    }

    std::vector<std::string> calls; ///< The calls, in their order

private:
    void note_(std::string const &call, FailIn here) {
        calls.push_back(call);
        if(fail_ == here) {
            if(foreign_) {
                throw 42; // NOLINT(bugprone-std-exception-baseclass): what the test is about
            }
            throw std::runtime_error("the probe fails in " + call);
        }
    }
    FailIn fail_;
    bool foreign_;
};

// A user's sink that says no more than it must: its extension and how a row is written; with
// RECOGNIZES also that a file is always its own
template <bool RECOGNIZES>
class GBareSinkT final : public GFileSink {
    [[nodiscard]] std::string extension_() const override {
        return ".bare";
    }
    void writeRow_(std::ostream &out, GRow const &row) override {
        out << std::get<std::int64_t>(row.at(0)) << '\n';
    }
    [[nodiscard]] bool holdsColumns_(
        std::filesystem::path const &existing,
        std::vector<GColumn> const &columns
    ) const override {
        return RECOGNIZES || GFileSink::holdsColumns_(existing, columns);
    }
};

GTimeStamp stampOf(std::string const &text) {
    auto const stamp = parseTimeStamp(text);
    REQUIRE(stamp);
    return stamp.value();
}

} // namespace

/******************************************************************************/

TEST_CASE(
    "every column type goes through both sinks and reads back unchanged",
    "[common][record]"
) {
    GRecordScratch const dir("gem_record_tests", "roundtrip");
    const GTimeStamp stamp = std::chrono::system_clock::now();
    const std::string text = "a \"quoted\", text\twith tab";
    const double value = 0.1 + 0.2; // no short decimal form
    {
        auto csv =
            recorder().stream<std::int32_t, std::uint64_t, double, bool, std::string, GTimeStamp>(
                "roundtrip",
                {"i", "u", "d", "b", "s", "t"}
            );
        auto json =
            recorder().stream<std::int32_t, std::uint64_t, double, bool, std::string, GTimeStamp>(
                "roundtrip_json",
                {"i", "u", "d", "b", "s", "t"},
                WithTime::NONE,
                GStreamOptions{.sinks = sinkList(std::make_unique<GJsonLinesSink>())}
            );
        csv.append(-7, std::numeric_limits<std::uint64_t>::max(), value, true, text, stamp);
        json.append(-7, std::numeric_limits<std::uint64_t>::max(), value, true, text, stamp);
        csv.append(0, 0, std::numeric_limits<double>::infinity(), false, "", stamp);
    }

    auto const csv_lines = linesOf(dir / "roundtrip.csv");
    REQUIRE(csv_lines.size() == 3);
    CHECK(csv_lines[0] == "i,u,d,b,s,t");
    auto const fields = csvFields(csv_lines[1]);
    REQUIRE(fields.size() == 6);
    CHECK(std::stoll(fields[0]) == -7);
    CHECK(std::stoull(fields[1]) == std::numeric_limits<std::uint64_t>::max());
    CHECK(std::stod(fields[2]) == value);
    CHECK(fields[3] == "true");
    CHECK(fields[4] == text);
    CHECK(stampOf(fields[5]) == stamp);
    auto const second = csvFields(csv_lines[2]);
    CHECK(second[2] == "inf");
    CHECK(second[3] == "false");
    CHECK(second[4].empty());

    auto const json_lines = linesOf(dir / "roundtrip_json.jsonl");
    REQUIRE(json_lines.size() == 1);
    auto const jv = Gem::Common::parseJsonString(json_lines[0]);
    auto const &object = jv.as_object();
    CHECK(object.at("i").as_int64() == -7);
    CHECK(object.at("u").as_uint64() == std::numeric_limits<std::uint64_t>::max());
    CHECK(object.at("d").as_double() == value);
    CHECK(object.at("b").as_bool());
    CHECK(object.at("s").as_string() == text);
    CHECK(stampOf(std::string(object.at("t").as_string())) == stamp);
    // The members come in column order
    std::vector<std::string> keys;
    for(auto const &member : object) {
        keys.emplace_back(member.key());
    }
    CHECK(keys == std::vector<std::string>{"i", "u", "d", "b", "s", "t"});
}

TEST_CASE("csvField() quotes a field only where RFC 4180 needs it", "[common][record]") {
    CHECK(csvField("plain") == "plain");
    CHECK(csvField("").empty());
    CHECK(csvField("a,b") == R"("a,b")");
    CHECK(csvField(R"(say "hi")") == R"("say ""hi""")");
    CHECK(csvField("two\nlines") == "\"two\nlines\"");
    CHECK(csvField(" padded") == R"(" padded")");
}

/******************************************************************************/
TEST_CASE("a value that is not finite is null in JSON Lines", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "nan");
    {
        auto s = recorder().stream<double>(
            "nan",
            {"d"},
            WithTime::NONE,
            GStreamOptions{.sinks = sinkList(std::make_unique<GJsonLinesSink>())}
        );
        s.append(std::nan(""));
    }
    CHECK(linesOf(dir / "nan.jsonl") == std::vector<std::string>{R"({"d":null})"});
}

TEST_CASE("a stream with columns given at run time checks each row", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "runtime");
    auto s = recorder().stream(
        "runtime",
        {GColumn{.name = "x", .type = ColumnType::FLOATING},
         GColumn{.name = "n", .type = ColumnType::UNSIGNED}}
    );
    s.append(GRow{1.5, std::uint64_t{3}});
    CHECK_THROWS_AS(s.append(GRow{1.5}), Gem::Common::GException);
    CHECK_THROWS_WITH(
        s.append(GRow{std::uint64_t{3}, 1.5}),
        Catch::Matchers::ContainsSubstring("The column \"x\" of the stream \"runtime\" holds ") &&
            Catch::Matchers::ContainsSubstring(" values, but a ") &&
            Catch::Matchers::ContainsSubstring(" value was appended")
    );
    s.close();
    CHECK(linesOf(dir / "runtime.csv") == std::vector<std::string>{"x,n", "1.5,3"});
    CHECK_THROWS_AS(s.append(GRow{1.5, std::uint64_t{3}}), Gem::Common::GException);
}

TEST_CASE("the time column comes first: of the wall or the steady clock", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "time");
    {
        auto wall =
            recorder().stream<std::string, double>("quotes", {"symbol", "price"}, WithTime::WALL);
        auto steady = recorder().stream<int>("ticks", {"n"}, WithTime::STEADY);
        CHECK(wall.isOpen());
        const auto before = std::chrono::system_clock::now();
        wall.append("ACME", 17.25);
        steady.append(1);
        steady.append(2);
        auto const wall_lines = linesOf(dir / "quotes.csv");
        REQUIRE(wall_lines.size() == 2);
        CHECK(wall_lines[0] == "time,symbol,price");
        auto const fields = csvFields(wall_lines[1]);
        CHECK(stampOf(fields[0]) >= before);
        CHECK(fields[1] == "ACME");
    }
    auto const lines = linesOf(dir / "ticks.csv");
    REQUIRE(lines.size() == 3);
    CHECK(lines[0] == "time,n");
    CHECK(std::stod(csvFields(lines[1])[0]) <= std::stod(csvFields(lines[2])[0]));
    CHECK_THROWS_AS(
        recorder().stream<double>("clash", {"time"}, WithTime::STEADY),
        Gem::Common::GException
    );
}

TEST_CASE(
    "a second open stream of a name is refused and both declarers are named",
    "[common][record]"
) {
    GRecordScratch const dir("gem_record_tests", "duplicate");
    auto first = recorder().stream<int>("twice", {"n"});
    try {
        auto const second = recorder().stream<int>("twice", {"n"});
        FAIL("the second declaration was taken");
    }
    catch(Gem::Common::GException const &e) {
        const std::string what = e.what();
        CHECK_THAT(
            what,
            Catch::Matchers::ContainsSubstring("GRecorderTests.cpp", Catch::CaseSensitive::No)
        );
        CHECK(what.find("GRecorderTests.cpp") != what.rfind("GRecorderTests.cpp")); // named twice
        CHECK_THAT(what, Catch::Matchers::ContainsSubstring("two objects of one class"));
    }
    // Free again once closed
    first.close();
    auto const again = recorder().stream<int>("twice", {"n"});
    CHECK(again.isOpen());
    CHECK_THROWS_AS(recorder().stream<int>("a/b", {"n"}), Gem::Common::GException);
    CHECK_THROWS_AS((recorder().stream<int, int>("dup", {"n", "n"})), Gem::Common::GException);
}

TEST_CASE("an existing file is backed up at the first write and not before", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "backup");
    std::filesystem::create_directories(dir / "");
    {
        std::ofstream(dir / "kept.csv") << "older run\n";
    }
    auto s = recorder().stream<int>("kept", {"n"});
    CHECK(backupsOf(dir / "kept.csv") == 0);
    CHECK(linesOf(dir / "kept.csv") == std::vector<std::string>{"older run"});
    s.append(1);
    CHECK(backupsOf(dir / "kept.csv") == 1);
    CHECK(linesOf(dir / "kept.csv") == std::vector<std::string>{"n", "1"});
}

TEST_CASE(
    "a resuming stream appends when its columns match and else starts anew",
    "[common][record]"
) {
    GRecordScratch const dir("gem_record_tests", "resume");
    for(bool const json : {false, true}) {
        auto const sinks = [json] {
            return json ? sinkList(std::make_unique<GJsonLinesSink>())
                        : sinkList(std::make_unique<GCsvSink>());
        };
        auto const file = dir / (json ? "run.jsonl" : "run.csv");
        {
            auto s =
                recorder()
                    .stream<int>("run", {"n"}, WithTime::NONE, GStreamOptions{.sinks = sinks()});
            s.append(1);
        }
        {
            auto s = recorder().stream<int>(
                "run",
                {"n"},
                WithTime::NONE,
                GStreamOptions{.sinks = sinks(), .resume = true}
            );
            s.append(2);
        }
        CHECK(backupsOf(file) == 0);
        CHECK(linesOf(file).size() == (json ? 2 : 3));
        {
            auto s = recorder().stream<int, int>(
                "run",
                {"n", "m"},
                WithTime::NONE,
                GStreamOptions{.sinks = sinks(), .resume = true}
            );
            s.append(3, 4);
        }
        CHECK(backupsOf(file) == 1);
        CHECK(linesOf(file).size() == (json ? 1 : 2));
    }
}

TEST_CASE("a resuming stream first cuts its file back to the checkpoint", "[common][record]") {
    // The earlier run wrote the rows of n = 0..4 and was cut in the middle of a sixth; the resumed
    // run starts after the checkpoint of n = 2. Its stream drops the rows after it, and the broken
    // line, before it appends -- in a CSV and in a JSON Lines file.
    GRecordScratch const dir("gem_record_tests", "cut");
    for(bool const json : {false, true}) {
        auto const sinks = [json] {
            return json ? sinkList(std::make_unique<GJsonLinesSink>())
                        : sinkList(std::make_unique<GCsvSink>());
        };
        auto const file = dir / (json ? "cut.jsonl" : "cut.csv");
        {
            auto s = recorder().stream<std::uint64_t, std::string>(
                "cut",
                {"n", "note"},
                WithTime::NONE,
                GStreamOptions{.sinks = sinks()}
            );
            for(std::uint64_t n = 0; n < 5; ++n) {
                s.append(n, "earlier");
            }
        }
        {
            std::ofstream(file, std::ios::app) << (json ? R"({"n":5,"no)" : "5,earl");
        }
        {
            auto s = recorder().stream<std::uint64_t, std::string>(
                "cut",
                {"n", "note"},
                WithTime::NONE,
                GStreamOptions{
                    .sinks = sinks(),
                    .resume = true,
                    .resume_column = "n",
                    .resume_after = 2.
                }
            );
            s.append(3, "resumed");
        }
        CHECK(backupsOf(file) == 0);
        const auto lines = linesOf(file);
        if(json) {
            CHECK(
                lines == std::vector<std::string>{
                             R"({"n":0,"note":"earlier"})",
                             R"({"n":1,"note":"earlier"})",
                             R"({"n":2,"note":"earlier"})",
                             R"({"n":3,"note":"resumed"})"
                         }
            );
        }
        else {
            CHECK(
                lines == std::vector<std::string>{
                             "n,note",
                             "0,earlier",
                             "1,earlier",
                             "2,earlier",
                             "3,resumed"
                         }
            );
        }
    }
    // The column by which a file is cut back must be a numeric column of the stream
    CHECK_THROWS_AS(
        (recorder().stream<std::string>(
            "cut_text",
            {"note"},
            WithTime::NONE,
            GStreamOptions{.resume = true, .resume_column = "note"}
        )),
        Gem::Common::GException
    );
    CHECK_THROWS_AS(
        (recorder().stream<int>(
            "cut_none",
            {"n"},
            WithTime::NONE,
            GStreamOptions{.resume = true, .resume_column = "m"}
        )),
        Gem::Common::GException
    );
}

TEST_CASE(
    "a resuming stream without a resumeColumn removes a last row cut by a crash",
    "[common][record]"
) {
    // A row without its final line break is never data: the resumed stream drops it before it
    // appends, also where the cut lies in a CSV text of several lines, and keeps every whole row
    GRecordScratch const dir("gem_record_tests", "torn");
    struct Case {
        std::string name;
        bool json;
        std::string torn;
    };
    for(Case const &c :
        {Case{"torn_csv", false, "2,earl"},
         Case{"torn_text", false, "2,\"one line\n"},
         Case{"torn_json", true, R"({"n":2,"no)"}}) {
        auto const sinks = [&c] {
            return c.json ? sinkList(std::make_unique<GJsonLinesSink>())
                          : sinkList(std::make_unique<GCsvSink>());
        };
        auto const file = dir / (c.name + (c.json ? ".jsonl" : ".csv"));
        {
            auto s = recorder().stream<std::uint64_t, std::string>(
                c.name,
                {"n", "note"},
                WithTime::NONE,
                GStreamOptions{.sinks = sinks()}
            );
            s.append(0, "earlier");
            s.append(1, "two\nlines");
        }
        {
            std::ofstream(file, std::ios::app) << c.torn;
        }
        {
            auto s = recorder().stream<std::uint64_t, std::string>(
                c.name,
                {"n", "note"},
                WithTime::NONE,
                GStreamOptions{.sinks = sinks(), .resume = true}
            );
            s.append(3, "resumed");
        }
        CHECK(backupsOf(file) == 0);
        if(c.json) {
            CHECK(
                linesOf(file) == std::vector<std::string>{
                                     R"({"n":0,"note":"earlier"})",
                                     R"({"n":1,"note":"two\nlines"})",
                                     R"({"n":3,"note":"resumed"})"
                                 }
            );
        }
        else {
            CHECK(
                GCsvSink::readRows(
                    file,
                    {GColumn{.name = "n", .type = ColumnType::UNSIGNED},
                     GColumn{.name = "note", .type = ColumnType::TEXT}}
                ) == std::vector<std::vector<std::string>>{
                         {"0", "earlier"},
                         {"1", "two\nlines"},
                         {"3", "resumed"}
                     }
            );
        }
    }
}

TEST_CASE(
    "a CSV row whose text spans several lines survives a resume and reads back whole",
    "[common][record]"
) {
    // A text with a line break is written in quotes over several lines of the file (RFC 4180).
    // Cutting the file back and readRows() read such a row as one record, not line by line.
    GRecordScratch const dir("gem_record_tests", "multiline");
    const std::vector<GColumn> columns{
        GColumn{.name = "n", .type = ColumnType::UNSIGNED},
        GColumn{.name = "note, \"quoted\"", .type = ColumnType::TEXT}
    };
    const std::string tricky = "he said \"x, y\"\r\nand left\n";
    auto const options = [](bool resume) {
        return GStreamOptions{
            .resume = resume,
            .resume_column = resume ? "n" : "",
            .resume_after = 2.
        };
    };
    {
        auto s = recorder().stream("multiline", columns, WithTime::NONE, options(false));
        s.append(GRow{std::uint64_t{0}, std::string("a\nb")});
        s.append(GRow{std::uint64_t{1}, tricky});
        s.append(GRow{std::uint64_t{2}, std::string("plain")});
        s.append(GRow{std::uint64_t{3}, std::string("after\nthe checkpoint")});
    }
    {
        auto s = recorder().stream("multiline", columns, WithTime::NONE, options(true));
        s.append(GRow{std::uint64_t{3}, std::string("resumed")});
    }
    CHECK(backupsOf(dir / "multiline.csv") == 0);
    auto const rows = GCsvSink::readRows(dir / "multiline.csv", columns);
    REQUIRE(rows);
    CHECK(
        rows.value() == std::vector<std::vector<std::string>>{
                            {"0", "a\nb"},
                            {"1", tricky},
                            {"2", "plain"},
                            {"3", "resumed"}
                        }
    );

    // A column name with a line break makes a header of several lines: still the stream's own
    const std::vector<GColumn> named{GColumn{.name = "two\nlines", .type = ColumnType::INTEGER}};
    for(bool const resume : {false, true}) {
        auto s =
            recorder().stream("header", named, WithTime::NONE, GStreamOptions{.resume = resume});
        s.append(GRow{std::int64_t{resume ? 2 : 1}});
    }
    CHECK(backupsOf(dir / "header.csv") == 0);
    CHECK(
        GCsvSink::readRows(dir / "header.csv", named) ==
        std::vector<std::vector<std::string>>{{"1"}, {"2"}}
    );
}

TEST_CASE(
    "GCsvSink::readRows() returns the complete rows of a file written for its columns",
    "[common][record]"
) {
    GRecordScratch const dir("gem_record_tests", "readrows");
    std::filesystem::create_directories(dir / "");
    const std::vector<GColumn> columns{
        GColumn{.name = "n", .type = ColumnType::INTEGER},
        GColumn{.name = "note", .type = ColumnType::TEXT}
    };
    {
        // A row with a missing field and a last row cut by a crash -- with the right number of
        // fields, but without its line break -- are left out
        std::ofstream(dir / "rows.csv") << "n,note\n1,one\n2\n3,\"a, b\"\"c\"\"\nd\"\n4,cu";
    }
    auto const rows = GCsvSink::readRows(dir / "rows.csv", columns);
    REQUIRE(rows);
    CHECK(
        rows.value() == std::vector<std::vector<std::string>>{{"1", "one"}, {"3", "a, b\"c\"\nd"}}
    );

    // No such file, or one written for other columns: none
    CHECK_FALSE(GCsvSink::readRows(dir / "missing.csv", columns));
    {
        std::ofstream(dir / "other.csv") << "n,other\n1,one\n";
    }
    CHECK_FALSE(GCsvSink::readRows(dir / "other.csv", columns));
    // A file of the header alone has no rows
    {
        std::ofstream(dir / "empty.csv") << "n,note\n";
    }
    auto const none = GCsvSink::readRows(dir / "empty.csv", columns);
    REQUIRE(none);
    CHECK(none.value().empty());
}

TEST_CASE("readCsvRow() reads a CSV text row by row with its header", "[common][record]") {
    using row_type = std::vector<std::string>;
    std::istringstream in("n,\"a, b\"\n1,\"two\nlines\"\n\n2,cut");
    CHECK(readCsvRow(in) == row_type{"n", "a, b"});
    CHECK(readCsvRow(in) == row_type{"1", "two\nlines"});
    CHECK(readCsvRow(in) == row_type{""}); // an empty line is a row of one empty field
    CHECK_FALSE(readCsvRow(in));           // cut before its line break
    CHECK_FALSE(readCsvRow(in));

    std::istringstream open("1,\"never closed\n2,x\n");
    CHECK_FALSE(readCsvRow(open));
    std::istringstream empty;
    CHECK_FALSE(readCsvRow(empty));
}

TEST_CASE("readCsvRow() reads rows that end with CR LF", "[common][record]") {
    using row_type = std::vector<std::string>;
    // The line end of RFC 4180, as a spreadsheet writes it. The CR inside a quoted field is part of
    // the text, also in front of a line break there and at the field's end.
    std::istringstream in("rank,global_best\r\n0,2.5\r\n1,\"a\r\nb\rc\r\"\r\n2,\r\n3,cut");
    CHECK(readCsvRow(in) == row_type{"rank", "global_best"});
    CHECK(readCsvRow(in) == row_type{"0", "2.5"});
    CHECK(readCsvRow(in) == row_type{"1", "a\r\nb\rc\r"});
    CHECK(readCsvRow(in) == row_type{"2", ""});
    CHECK_FALSE(readCsvRow(in)); // without its line break, a last row is taken as cut

    // The same reader serves readRows(): such a file is recognized by its header
    GRecordScratch const dir("gem_record_tests", "crlf");
    std::filesystem::create_directories(dir.path());
    std::ofstream(dir / "crlf.csv") << "n,note\r\n1,one\r\n2,two\r\n3,cut";
    auto const rows = GCsvSink::readRows(
        dir / "crlf.csv",
        {GColumn{.name = "n", .type = ColumnType::INTEGER},
         GColumn{.name = "note", .type = ColumnType::TEXT}}
    );
    REQUIRE(rows);
    CHECK(rows.value() == std::vector<row_type>{{"1", "one"}, {"2", "two"}});
}

TEST_CASE(
    "GCsvSink::readValues() reads back every value the sink writes in each column type",
    "[common][record]"
) {
    GRecordScratch const dir("gem_record_tests", "readvalues");
    using std::chrono::duration_cast;
    auto const stamp = [](std::chrono::nanoseconds since_epoch) {
        return GTimeStamp(duration_cast<GTimeStamp::duration>(since_epoch));
    };
    using limits_i = std::numeric_limits<std::int64_t>;
    using limits_u = std::numeric_limits<std::uint64_t>;
    using limits_d = std::numeric_limits<double>;
    // Per column type, the values written, the boundaries among them
    const std::vector<std::pair<ColumnType, std::vector<GValue>>> table{
        {ColumnType::INTEGER,
         {std::int64_t{0}, std::int64_t{-1}, std::int64_t{42}, limits_i::min(), limits_i::max()}},
        {ColumnType::UNSIGNED, {std::uint64_t{0}, std::uint64_t{7}, limits_u::max()}},
        {ColumnType::FLOATING,
         {0.,
          -0.,
          -2.5,
          0.1,
          1e-300,
          limits_d::max(),
          limits_d::infinity(),
          -limits_d::infinity()}},
        {ColumnType::BOOLEAN, {true, false}},
        {ColumnType::TEXT,
         {std::string(""),
          std::string("plain"),
          std::string(" space at the ends "),
          std::string("a, b"),
          std::string("say \"hi\""),
          std::string("two\nlines")}},
        {ColumnType::TIMESTAMP,
         {GTimeStamp{},
          stamp(std::chrono::nanoseconds{1'795'000'000'123'456'789}),
          stamp(std::chrono::nanoseconds{-86'400'500'000'000}),
          std::chrono::system_clock::now()}}
    };
    for(auto const &[type, values] : table) {
        const std::string name = "values_" + Gem::Common::enumName(type);
        const std::vector<GColumn> columns{GColumn{.name = "v", .type = type}};
        {
            auto s = recorder().stream(name, columns, WithTime::NONE);
            for(GValue const &value : values) {
                s.append(GRow{value});
            }
        }
        auto const rows = GCsvSink::readValues(dir / (name + ".csv"), columns);
        REQUIRE(rows);
        REQUIRE(rows.value().size() == values.size());
        for(std::size_t i = 0; i < values.size(); ++i) {
            CAPTURE(name, i);
            CHECK(rows.value()[i] == GRow{values[i]});
        }
    }

    // A row of all types at once, and "nan" (which equals nothing)
    const std::vector<GColumn> all{
        GColumn{.name = "i", .type = ColumnType::INTEGER},
        GColumn{.name = "u", .type = ColumnType::UNSIGNED},
        GColumn{.name = "d", .type = ColumnType::FLOATING},
        GColumn{.name = "b", .type = ColumnType::BOOLEAN},
        GColumn{.name = "t", .type = ColumnType::TEXT},
        GColumn{.name = "s", .type = ColumnType::TIMESTAMP}
    };
    const GRow row{
        std::int64_t{-3},
        std::uint64_t{3},
        limits_d::quiet_NaN(),
        true,
        std::string("x,\"y\""),
        GTimeStamp{}
    };
    {
        auto s = recorder().stream("all", all, WithTime::NONE);
        s.append(row);
    }
    auto const rows = GCsvSink::readValues(dir / "all.csv", all);
    REQUIRE(rows);
    REQUIRE(rows.value().size() == 1);
    CHECK(std::isnan(std::get<double>(rows.value()[0][2])));
    CHECK(rows.value()[0][4] == row[4]);
    CHECK(rows.value()[0][5] == row[5]);

    // A field that is no value of its column's type leaves its row out: a word that is no bool, a
    // negative number in an unsigned column, a number with a remainder
    {
        std::ofstream(dir / "edited.csv") << "n,b\n1,true\n2,yes\n-3,false\n4x,true\n5,false\n";
    }
    const std::vector<GColumn> edited{
        GColumn{.name = "n", .type = ColumnType::UNSIGNED},
        GColumn{.name = "b", .type = ColumnType::BOOLEAN}
    };
    CHECK(
        GCsvSink::readValues(dir / "edited.csv", edited) ==
        std::vector<GRow>{{std::uint64_t{1}, true}, {std::uint64_t{5}, false}}
    );
    CHECK_FALSE(GCsvSink::readValues(dir / "missing.csv", edited));
}

TEST_CASE(
    "parseTimeStamp() and its fallback read every time stamp a GCsvSink writes and nothing else",
    "[common][record]"
) {
    using std::chrono::duration_cast;
    // The fallback is what a standard library without std::chrono::parse uses; both are run here,
    // whichever of them parseTimeStamp() is, so that the fallback is tested with every library
    for(auto const parse :
        {&parseTimeStamp, &Gem::Common::Record::Detail::parseTimeStampFallback}) {
        for(auto const since_epoch :
            {std::chrono::nanoseconds{0},
             std::chrono::nanoseconds{1'795'000'000'123'456'789},
             std::chrono::nanoseconds{-86'400'500'000'000},
             std::chrono::nanoseconds{951'782'400'000'000'000}, // 2000-02-29, a leap day
             duration_cast<std::chrono::nanoseconds>(
                 std::chrono::system_clock::now().time_since_epoch()
             )}) {
            const GTimeStamp stamp(duration_cast<GTimeStamp::duration>(since_epoch));
            const std::string text = std::format("{:%FT%TZ}", stamp);
            CAPTURE(text);
            CHECK(parse(text) == stamp);
        }
        // Digits beyond the clock's precision, and none at all
        CHECK(parse("1970-01-01T00:00:01.5Z") == GTimeStamp{} + std::chrono::milliseconds{1500});
        CHECK(parse("1970-01-01T00:00:01Z") == GTimeStamp{} + std::chrono::seconds{1});
        for(std::string_view const wrong :
            {"",
             "1970-01-01T00:00:00",
             "1970-01-01 00:00:00Z",
             "1970-02-30T00:00:00Z",
             "1970-01-01T24:00:00Z",
             "1970-01-01T00:00:00Zx",
             "1970-01-01T00:00:0xZ"}) {
            CAPTURE(wrong);
            CHECK_FALSE(parse(wrong));
        }
    }
}

TEST_CASE("asNumber() gives a value of each column type as a number", "[common][record]") {
    CHECK(asNumber(GValue(std::int64_t{-3})) == -3.);
    CHECK(asNumber(GValue(std::uint64_t{7})) == 7.);
    CHECK(asNumber(GValue(-2.5)) == -2.5);
    CHECK(asNumber(GValue(true)) == 1.);
    CHECK(asNumber(GValue(false)) == 0.);
    CHECK(asNumber(GValue(std::string("12"))) == 0.);
    CHECK(asNumber(GValue(GTimeStamp{} + std::chrono::milliseconds{1500})) == 1.5);
    CHECK(asNumber(GValue(GTimeStamp{} - std::chrono::seconds{2})) == -2.);
}

TEST_CASE(
    "a stream whose sink fails to open takes no further row and closes only the sinks it opened",
    "[common][record]"
) {
    // The GSink contract: write() and close() only after open(); close() also when open() threw
    GRecordScratch const dir("gem_record_tests", "failopen");
    auto sinks = sinkList(
        std::make_unique<GProbeSink>(),
        std::make_unique<GProbeSink>(GProbeSink::FailIn::OPEN),
        std::make_unique<GProbeSink>()
    );
    auto const probe = [&sinks](std::size_t i) {
        return dynamic_cast<GProbeSink *>(sinks[i].get());
    };
    auto const *const first = probe(0); // the stream owns them until the end of its handle s
    auto const *const failing = probe(1);
    auto const *const third = probe(2);
    auto s = recorder().stream(
        "failopen",
        {GColumn{.name = "n", .type = ColumnType::INTEGER}},
        WithTime::NONE,
        GStreamOptions{.sinks = std::move(sinks)}
    );
    CHECK_THROWS_AS(s.append(GRow{std::int64_t{1}}), std::runtime_error);
    try {
        s.append(GRow{std::int64_t{2}});
        FAIL("a stream whose sink failed to open took a row");
    }
    catch(Gem::Common::GException const &e) {
        CHECK_THAT(e.what(), Catch::Matchers::ContainsSubstring("failed to open"));
    }
    CHECK_THROWS_AS(s.close(), Gem::Common::GException); // the rows held back reach no sink
    CHECK(first->calls == std::vector<std::string>{"open", "close"});
    CHECK(failing->calls == std::vector<std::string>{"open", "close"});
    CHECK(third->calls.empty());
}

TEST_CASE(
    "a sink that throws no std::exception is reported by the handle and by closeAll()",
    "[common][record]"
) {
    // The handle's end and its move assignment do not throw, and closeAll() reports through the log
    GRecordScratch const dir("gem_record_tests", "foreign_exception");
    std::vector<GColumn> const columns{GColumn{.name = "n", .type = ColumnType::INTEGER}};
    auto const declare = [&columns](std::string const &name) {
        auto s = recorder().stream(
            name,
            columns,
            WithTime::NONE,
            GStreamOptions{
                .sinks = sinkList(std::make_unique<GProbeSink>(GProbeSink::FailIn::CLOSE, true))
            }
        );
        s.append(GRow{std::int64_t{1}});
        return s;
    };
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    auto const by_close_all = declare("by_close_all");
    CHECK_NOTHROW(recorder().closeAll());
    CHECK_FALSE(by_close_all.isOpen());
    auto by_close = declare("by_close");
    CHECK_THROWS_AS(by_close.close(), int); // close() itself passes it on
    auto moved_onto = declare("by_move");
    moved_onto = GStream();
    CHECK_FALSE(moved_onto.isOpen());
    {
        auto const s = declare("by_destructor");
    }
    GEM_LOGGER.resetLogTargets();

    // One report per path that may not throw, naming its stream; close() reports by its exception
    for(std::string const name : {"by_close_all", "by_move", "by_destructor"}) {
        CAPTURE(name);
        CHECK(log->messagesWith({"\"" + name + "\"", "could not be closed cleanly"}).size() == 1);
    }
    CHECK(log->messagesWith({"\"by_close\""}).empty());
}

TEST_CASE(
    "a stream whose close fails ends no program when its report fails as well",
    "[common][record]"
) {
    // The report of a failed close from a function that does not throw (the handle's move
    // assignment and destructor) survives a log target that throws: it does not end the program
    // through std::terminate()
    struct ThrowingTarget final : Gem::Common::GBaseLogTarget {
        void log(
            std::string const & /* message */,
            Gem::Common::LogType /* severity */,
            std::string const & /* source */
        ) const override {
            throw std::runtime_error("the log fails");
        }
    };
    GRecordScratch const dir("gem_record_tests", "failing_log");
    std::vector<GColumn> const columns{GColumn{.name = "n", .type = ColumnType::INTEGER}};
    auto const declare = [&columns](std::string const &name) {
        auto s = recorder().stream(
            name,
            columns,
            WithTime::NONE,
            GStreamOptions{
                .sinks = sinkList(std::make_unique<GProbeSink>(GProbeSink::FailIn::CLOSE))
            }
        );
        s.append(GRow{std::int64_t{1}});
        return s;
    };
    auto moved_onto = declare("failing_log_move");
    auto destroyed = std::make_unique<GStream>(declare("failing_log_destructor"));
    GEM_LOGGER.addLogTarget(std::make_shared<ThrowingTarget>());
    moved_onto = GStream();
    destroyed.reset();
    GEM_LOGGER.resetLogTargets();
    CHECK_FALSE(moved_onto.isOpen());
}

TEST_CASE(
    "a handle moved onto an open stream closes that stream and takes over the other",
    "[common][record]"
) {
    GRecordScratch const dir("gem_record_tests", "move");
    auto target = recorder().stream<int>("target", {"n"});
    auto source = recorder().stream<int>("source", {"n"});
    target.append(1);
    source.append(2);
    target = std::move(source);
    CHECK(target.name() == "source");
    CHECK(target.isOpen());
    CHECK_FALSE(source.isOpen()); // NOLINT(bugprone-use-after-move): a moved-from handle is empty
    CHECK(source.name().empty()); // NOLINT(bugprone-use-after-move)
    CHECK(linesOf(dir / "target.csv") == std::vector<std::string>{"n", "1"});
    auto const again = recorder().stream<int>("target", {"n"}); // its name is free again
    CHECK(again.isOpen());
    target.append(3);
    target.close();
    CHECK(linesOf(dir / "source.csv") == std::vector<std::string>{"n", "2", "3"});
}

TEST_CASE("a sink added by name joins the next declaration of that stream", "[common][record]") {
    // A program adds a sink to a stream that another part of it declares later: the sink joins the
    // declarer's sinks (here the default CSV file), for that declaration only.
    GRecordScratch const dir("gem_record_tests", "added");
    recorder().addSink("foreign", std::make_unique<GJsonLinesSink>());
    {
        auto s = recorder().stream<int>("foreign", {"n"});
        s.append(1);
    }
    CHECK(linesOf(dir / "foreign.csv") == std::vector<std::string>{"n", "1"});
    CHECK(linesOf(dir / "foreign.jsonl") == std::vector<std::string>{R"({"n":1})"});
    {
        auto s = recorder().stream<int>("foreign", {"n"});
        s.append(2);
    }
    CHECK(linesOf(dir / "foreign.jsonl") == std::vector<std::string>{R"({"n":1})"}); // not again

    // A stream that is open already is refused: the sink would miss its earlier rows
    auto const open = recorder().stream<int>("open_already", {"n"});
    try {
        recorder().addSink("open_already", std::make_unique<GJsonLinesSink>());
        FAIL("a sink was added to an open stream");
    }
    catch(Gem::Common::GException const &e) {
        CHECK_THAT(e.what(), Catch::Matchers::ContainsSubstring("is open already"));
    }
    CHECK_THROWS_AS(recorder().addSink("nothing", nullptr), Gem::Common::GException);
}

TEST_CASE("rows held back reach the file when the stream closes", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "flush");
    auto s =
        recorder().stream<int>("held", {"n"}, WithTime::NONE, GStreamOptions{.flush_every = 100});
    s.append(1);
    s.append(2);
    CHECK(not std::filesystem::exists(dir / "held.csv"));
    recorder().closeAll();
    CHECK(not s.isOpen());
    CHECK(linesOf(dir / "held.csv") == std::vector<std::string>{"n", "1", "2"});
}

TEST_CASE(
    "rows appended from several threads are whole and keep each thread's order",
    "[common][record]"
) {
    GRecordScratch const dir("gem_record_tests", "threads");
    constexpr int N_THREADS = 8;
    constexpr int N_ROWS = 500;
    {
        auto s = recorder().stream<int, int, std::string>(
            "threads",
            {"thread", "row", "text"},
            WithTime::NONE,
            GStreamOptions{.flush_every = 7}
        );
        std::vector<std::jthread> threads;
        threads.reserve(N_THREADS);
        for(int t = 0; t < N_THREADS; ++t) {
            threads.emplace_back([&s, t] {
                for(int r = 0; r < N_ROWS; ++r) {
                    s.append(t, r, std::string(static_cast<std::size_t>(t + 1) * 10, 'x'));
                }
            });
        }
    }
    auto const lines = linesOf(dir / "threads.csv");
    REQUIRE(lines.size() == 1 + N_THREADS * N_ROWS);
    std::map<int, int> next;
    for(std::size_t i = 1; i < lines.size(); ++i) {
        auto const fields = csvFields(lines[i]);
        REQUIRE(fields.size() == 3);
        int const t = std::stoi(fields[0]);
        CHECK(std::stoi(fields[1]) == next[t]++);
        CHECK(fields[2] == std::string(static_cast<std::size_t>(t + 1) * 10, 'x'));
    }
}

TEST_CASE("the directory is ./records until it is set", "[common][record]") {
    // Other test cases have set it; this checks the documented default of a fresh recorder
    GRecorder const fresh;
    CHECK(fresh.directory() == std::filesystem::path(".") / "records");
}

/******************************************************************************/
TEST_CASE("GTextSink: one row per line with the values separated by a space", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "text");
    {
        auto s = recorder().stream<std::uint64_t, double, bool, std::string>(
            "plain",
            {"n", "x", "ok", "note"},
            WithTime::NONE,
            GStreamOptions{.sinks = sinkList(std::make_unique<GTextSink>())}
        );
        s.append(7, 2.5, true, "some text\n");
        s.append(8, 0.5, false, "");
    }
    CHECK(
        linesOf(dir / "plain.log") ==
        std::vector<std::string>{"7 2.5 true some text", "8 0.5 false"}
    );
    CHECK_FALSE(std::filesystem::exists(dir / "plain.csv")); // the sinks given replace the default
}
TEST_CASE("a handle tells its name and columns and an empty one has none", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "handle");
    auto const s = recorder().stream(
        "described",
        {GColumn{.name = "x", .type = ColumnType::FLOATING}},
        WithTime::WALL
    );
    CHECK(s.name() == "described");
    CHECK(
        s.columns() == std::vector<GColumn>{
                           GColumn{.name = "time", .type = ColumnType::TIMESTAMP},
                           GColumn{.name = "x", .type = ColumnType::FLOATING}
                       }
    );
    auto const typed = recorder().stream<int>("typed", {"n"});
    CHECK(typed.name() == "typed");

    GStream empty;
    CHECK_FALSE(empty.isOpen());
    CHECK(empty.name().empty());
    CHECK(empty.columns().empty());
    CHECK_THROWS_AS(empty.append(GRow{1.}), Gem::Common::GException);
    CHECK_NOTHROW(empty.close());
    GStreamT<int> empty_typed;
    CHECK_FALSE(empty_typed.isOpen());
    CHECK(empty_typed.name().empty());
    CHECK_THROWS_AS(empty_typed.append(1), Gem::Common::GException);
}

TEST_CASE(
    "a file sink names its file by the output rule and knows it once open",
    "[common][record]"
) {
    GRecordScratch const dir("gem_record_tests", "paths");
    auto owned = std::make_unique<GCsvSink>();
    auto const *const csv = owned.get();
    GStreamInfo const info{.name = "where", .directory = dir.path()};
    CHECK(csv->fileFor(info) == dir / "where.csv");
    CHECK(GJsonLinesSink().fileFor(info) == dir / "where.jsonl");
    CHECK(GTextSink().fileFor(info) == dir / "where.log");
    {
        auto s = recorder().stream<int>(
            "where",
            {"n"},
            WithTime::NONE,
            GStreamOptions{.sinks = sinkList(std::move(owned))}
        );
        CHECK(csv->path().empty()); // opened at the first write
        s.append(1);
        CHECK(csv->path() == dir / "where.csv");
    }
}

TEST_CASE("the types of the values: typeOf() columnTypeOf() and toValue()", "[common][record]") {
    static_assert(columnTypeOf<bool>() == ColumnType::BOOLEAN);
    static_assert(columnTypeOf<std::int8_t>() == ColumnType::INTEGER);
    static_assert(columnTypeOf<unsigned short>() == ColumnType::UNSIGNED);
    static_assert(columnTypeOf<float>() == ColumnType::FLOATING);
    static_assert(columnTypeOf<char const *>() == ColumnType::TEXT);
    static_assert(columnTypeOf<std::string const &>() == ColumnType::TEXT);
    static_assert(columnTypeOf<GTimeStamp>() == ColumnType::TIMESTAMP);

    CHECK(toValue(std::int16_t{-3}) == GValue(std::int64_t{-3}));
    CHECK(toValue(std::uint8_t{200}) == GValue(std::uint64_t{200}));
    CHECK(toValue(0.5F) == GValue(0.5));
    CHECK(toValue(true) == GValue(true));
    CHECK(toValue(std::string_view("text")) == GValue(std::string("text")));
    const GTimeStamp stamp = std::chrono::system_clock::now();
    CHECK(toValue(stamp) == GValue(stamp));
    CHECK(typeOf(toValue(std::int16_t{-3})) == ColumnType::INTEGER);
    CHECK(typeOf(GValue(std::uint64_t{1})) == ColumnType::UNSIGNED);
    CHECK(typeOf(GValue(std::string())) == ColumnType::TEXT);
    CHECK(typeOf(GValue(stamp)) == ColumnType::TIMESTAMP);

    CHECK(
        GColumn{.name = "a", .type = ColumnType::TEXT} ==
        GColumn{.name = "a", .type = ColumnType::TEXT}
    );
    CHECK_FALSE(
        GColumn{.name = "a", .type = ColumnType::TEXT} ==
        GColumn{.name = "a", .type = ColumnType::BOOLEAN}
    );
    CHECK_FALSE(
        GColumn{.name = "a", .type = ColumnType::TEXT} ==
        GColumn{.name = "b", .type = ColumnType::TEXT}
    );
    CHECK(Gem::Common::enumName(ColumnType::TIMESTAMP) == "TIMESTAMP");
}

/******************************************************************************/
// A JSON Lines row is one line whatever its text holds: a backslash, a quote, a line break, a
// carriage return and the other control characters are escaped, and the row reads back unchanged.
TEST_CASE(
    "JSON Lines: a text with escapes and control characters reads back unchanged",
    "[common][record]"
) {
    GRecordScratch const dir("gem_record_tests", "escapes");
    std::string const text = "back\\slash \"quote\" lf\n cr\r tab\t bell\x07 unit\x1f end";
    {
        auto s = recorder().stream<std::string>(
            "escapes",
            {"s"},
            WithTime::NONE,
            GStreamOptions{.sinks = sinkList(std::make_unique<GJsonLinesSink>())}
        );
        s.append(text);
    }
    auto const lines = linesOf(dir / "escapes.jsonl");
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].contains(R"(\\slash)"));
    CHECK(lines[0].contains(R"(\r)"));
    CHECK(lines[0].contains(R"(\u0007)"));
    CHECK(lines[0].contains(R"(\u001f)"));
    CHECK(Gem::Common::parseJsonString(lines[0]).as_object().at("s").as_string() == text);
}

/******************************************************************************/
// A resumed stream appends only to a file whose first row has its columns, in their order. Any
// other file -- an empty one, one that is no JSON, one whose first row has other or fewer members
// -- is a file of another stream or another program: it is backed up, not appended to.
TEST_CASE("a resuming JSON Lines stream backs up a file that is not its own", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "foreign_jsonl");
    std::filesystem::create_directories(dir / "");
    std::vector<std::string> const foreign{
        "",
        "not json\n",
        "[0, 1]\n",
        "{\"n\":0}\n",
        "{\"note\":\"x\",\"n\":0}\n",
    };
    for(std::size_t i = 0; i < foreign.size(); ++i) {
        CAPTURE(foreign[i]);
        std::string const name = "foreign_" + std::to_string(i);
        auto const file = dir / (name + ".jsonl");
        std::ofstream(file) << foreign[i];
        {
            auto s = recorder().stream<std::uint64_t, std::string>(
                name,
                {"n", "note"},
                WithTime::NONE,
                GStreamOptions{
                    .sinks = sinkList(std::make_unique<GJsonLinesSink>()),
                    .resume = true
                }
            );
            s.append(1, "own");
        }
        CHECK(backupsOf(file) == 1);
        CHECK(linesOf(file) == std::vector<std::string>{R"({"n":1,"note":"own"})"});
    }
}

/******************************************************************************/
// When a resumed stream cuts its file back, a row it cannot read is no data of the checkpoint: a
// line that is no JSON (a row cut by a crash in the middle of the file), no object, without the
// resume column, or with a value there that is no number, is dropped; the readable rows up to the
// checkpoint stay.
TEST_CASE("a resuming JSON Lines stream drops the rows it cannot read", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "unreadable");
    std::filesystem::create_directories(dir / "");
    auto const file = dir / "unreadable.jsonl";
    std::ofstream(file) << R"({"n":0,"note":"kept"})"
                           "\n"
                        << R"({"n":1,"no)"
                           "\n"
                        << "[1]\n"
                        << R"({"note":"no n"})"
                           "\n"
                        << R"({"n":"one","note":"text"})"
                           "\n"
                        << R"({"n":2,"note":"kept"})"
                           "\n"
                        << R"({"n":7,"note":"after"})"
                           "\n";
    {
        auto s = recorder().stream<std::uint64_t, std::string>(
            "unreadable",
            {"n", "note"},
            WithTime::NONE,
            GStreamOptions{
                .sinks = sinkList(std::make_unique<GJsonLinesSink>()),
                .resume = true,
                .resume_column = "n",
                .resume_after = 5.
            }
        );
        s.append(6, "resumed");
    }
    CHECK(backupsOf(file) == 0);
    CHECK(
        linesOf(file) == std::vector<std::string>{
                             R"({"n":0,"note":"kept"})",
                             R"({"n":2,"note":"kept"})",
                             R"({"n":6,"note":"resumed"})"
                         }
    );
}

/******************************************************************************/
// A file sink that cannot do its work says so, naming the stream: its directory cannot be created
// (a regular file stands in its path), or the disk takes no more rows (here: a limit on the file
// size, in a child process of its own).
TEST_CASE("a file sink refuses a directory that cannot be created", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "no_directory");
    std::filesystem::create_directories(dir / "");
    std::ofstream(dir / "plain_file") << "x";
    recorder().setDirectory(dir / "plain_file" / "records");
    auto s = recorder().stream<int>("nowhere", {"n"});
    CHECK_THROWS_WITH(
        s.append(1),
        Catch::Matchers::ContainsSubstring("could not be created") &&
            Catch::Matchers::ContainsSubstring("\"nowhere\"")
    );
}

TEST_CASE("a file sink reports a write the disk does not take", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "disk_full");
    int const status = Gem::Common::Testing::inChild([] {
        // The writes beyond 4 KiB fail with EFBIG instead of ending the process with SIGXFSZ
        if(std::signal(SIGXFSZ, SIG_IGN) == SIG_ERR) {
            return 97;
        }
        const rlimit limit{4096, 4096};
        if(::setrlimit(RLIMIT_FSIZE, &limit) != 0) {
            return 98;
        }
        auto s = recorder().stream<std::string>("full", {"text"});
        std::string const row(1024, 'x');
        try {
            for(int i = 0; i < 16; ++i) {
                s.append(row);
            }
        }
        catch(Gem::Common::GException const &e) {
            return std::string(e.what()).contains("Writing to") ? 0 : 1;
        }
        return 1; // every write was taken
    });
    CHECK(Gem::Common::Testing::passed(status));
}

/******************************************************************************/
// A sink that fails takes the rows from no other sink

namespace {
/** A sink that fails at one write */
class GFailingOnceSink final : public GSink {
public:
    void open(GStreamInfo const & /*info*/) override { /* nothing */
    }
    void write(std::span<GRow const> /*rows*/) override {
        Gem::Common::checkThat(++n_writes_ != 2, "the second write fails");
    }
    void close() override { /* nothing */
    }

private:
    int n_writes_ = 0; ///< The writes so far
};
} // namespace

TEST_CASE("a sink that fails to write does not take the rows from the others", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "failing_sink");
    {
        auto s = recorder().stream<int>(
            "rows",
            {"n"},
            WithTime::NONE,
            GStreamOptions{
                .sinks =
                    sinkList(std::make_unique<GFailingOnceSink>(), std::make_unique<GCsvSink>())
            }
        );
        s.append(1);
        CHECK_THROWS_WITH(
            s.append(2),
            Catch::Matchers::ContainsSubstring("the second write fails")
        );
        s.append(3);
    }
    CHECK(linesOf(dir / "rows.csv") == std::vector<std::string>{"n", "1", "2", "3"});
}

/******************************************************************************/
// A text that is not UTF-8 (a program's output in Latin-1) must not make its row unreadable: the
// resumed stream would drop the row

TEST_CASE("a JSON Lines row with a text that is not UTF-8 reads back", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "latin1");
    auto const append = [](int n, std::string const &text, bool resume) {
        auto s = recorder().stream<int, std::string>(
            "latin1",
            {"n", "note"},
            WithTime::NONE,
            GStreamOptions{
                .sinks = sinkList(std::make_unique<GJsonLinesSink>()),
                .resume = resume,
                .resume_column = resume ? "n" : "",
                .resume_after = 5.
            }
        );
        s.append(n, text);
    };
    std::string const utf8 = "Gr\xC3\xBC\xC3\x9F"
                             "e";
    append(
        1,
        "Gr\xFC\xDF"
        "e",
        false
    );
    append(2, utf8, true);
    append(3, "end", true);
    auto const lines = linesOf(dir / "latin1.jsonl");
    REQUIRE(lines.size() == 3);
    CHECK(Gem::Common::parseJsonString(lines[0]).at("note").as_string() == utf8);
    CHECK(Gem::Common::parseJsonString(lines[1]).at("note").as_string() == utf8);
}

TEST_CASE("a resuming stream says which rows it drops", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "dropped_rows");
    std::filesystem::create_directories(dir / "");
    std::ofstream(dir / "dropped.jsonl")
        << "{\"n\":0}\n{\"n\":1,\n[1]\n{\"n\":7}\n{\"n\":8}\n{\"n\":9}\n";
    auto const log = std::make_shared<GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    Gem::Common::GScopeExitT const restore([] { GEM_LOGGER.resetLogTargets(); });
    recorder()
        .stream<int>(
            "dropped",
            {"n"},
            WithTime::NONE,
            GStreamOptions{
                .sinks = sinkList(std::make_unique<GJsonLinesSink>()),
                .resume = true,
                .resume_column = "n",
                .resume_after = 5.
            }
        )
        .append(6);
    CHECK(linesOf(dir / "dropped.jsonl") == std::vector<std::string>{"{\"n\":0}", "{\"n\":6}"});
    CHECK(
        log->messagesWith({"\"dropped\" resumes", "3 row(s)", "after the checkpoint"}).size() == 1
    );
    CHECK(
        log->messagesWith({"\"dropped\" resumes", "2 row(s)", "cannot be read", "{\"n\":1,"})
            .size() == 1
    );
}

// What a sink inherits from GFileSink without a word of its own: its file has no header, is never
// taken for the stream's own, and none of its rows can be read. A resuming stream then backs the
// file up and begins anew, instead of adding to a file it does not know.
TEST_CASE("a sink of a user that says nothing about resuming begins anew", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "bare");
    auto const append =
        [](std::vector<std::unique_ptr<GSink>> sinks, std::string const &column, int value) {
            recorder()
                .stream<std::int64_t>(
                    "bare",
                    {"n"},
                    WithTime::NONE,
                    GStreamOptions{
                        .sinks = std::move(sinks),
                        .resume = true,
                        .resume_column = column,
                        .resume_after = 100.
                    }
                )
                .append(value);
        };
    auto const file = dir / "bare.bare";
    append(sinkList(std::make_unique<GBareSinkT<false>>()), "", 1);
    CHECK(linesOf(file) == std::vector<std::string>{"1"}); // no header
    append(sinkList(std::make_unique<GBareSinkT<false>>()), "n", 2);
    CHECK(linesOf(file) == std::vector<std::string>{"2"});
    CHECK(backupsOf(file) == 1);

    // One that recognizes its file, but does not say how a value is read: no line counts as a
    // header, all rows stay without a resume column, and with one none can be shown to lie before
    // the checkpoint
    append(sinkList(std::make_unique<GBareSinkT<true>>()), "", 3);
    CHECK(linesOf(file) == std::vector<std::string>{"2", "3"});
    append(sinkList(std::make_unique<GBareSinkT<true>>()), "n", 4);
    CHECK(linesOf(file) == std::vector<std::string>{"4"});
    CHECK(backupsOf(file) == 1);
}

// The header of a CSV file is no row: it stays when every row lies behind the checkpoint, as when
// a run resumes from its very beginning. Without it the file would be read as a foreign one.
TEST_CASE("a CSV file cut back to nothing keeps its header", "[common][record]") {
    GRecordScratch const dir("gem_record_tests", "all_cut");
    for(int const value : {5, 6}) {
        recorder()
            .stream<int>(
                "all_cut",
                {"n"},
                WithTime::NONE,
                GStreamOptions{.resume = true, .resume_column = "n", .resume_after = 4.}
            )
            .append(value);
    }
    CHECK(linesOf(dir / "all_cut.csv") == std::vector<std::string>{"n", "6"});
    CHECK(backupsOf(dir / "all_cut.csv") == 0);
}
