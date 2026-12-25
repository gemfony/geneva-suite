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
 * @brief The tests of the non-template helpers of GCommonHelperFunctions: the hardware thread
 * count, file helpers (touchTime(), loading text, backing up and atomically replacing a file), the
 * list readers of configuration texts, time texts and runExternalCommand() with its limits. A red
 * means a run uses a wrong thread count, loses or overwrites a file, misreads a list option, or a
 * program it starts escapes its time limit.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#ifdef __linux__
#include <sched.h> // sched_getaffinity
#endif
#include <unistd.h> // geteuid

#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GConfigEmission.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GStopRequest.hpp"

#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GChildProcess.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"

using namespace Gem::Common;
using namespace Gem::Common::Testing;

// Each filesystem TEST_CASE uses a path of its own in the scratch directory of this process, so
// concurrent runs do not collide.
namespace {
using Gem::Common::Testing::scratchPath;

/** @brief The whole content of @p p */
std::string wholeFile(std::filesystem::path const &p) {
    std::ifstream const in(p, std::ios::binary);
    std::ostringstream content;
    content << in.rdbuf();
    return content.str();
}

/** @brief Writes @p text through replaceFileAtomically() */
void replaceWith(std::filesystem::path const &target, std::string const &text) {
    replaceFileAtomically(target, [&text](std::ostream &os) { os << text; }, "GUnitTest");
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// serializationModeToString — pure constexpr lookup.

TEST_CASE(
    "serializationModeToString: maps known modes to their labels",
    "[common][helper-nonT][serialization-mode]"
) {
    static_assert(serializationModeToString(SerializationMode::BINARY) == "GArchive binary mode");
    static_assert(serializationModeToString(SerializationMode::JSON) == "GArchive JSON mode");
    SUCCEED();
}

// ---------------------------------------------------------------------------
// getNHardwareThreads — sanity bounds only (machine-dependent value).

TEST_CASE("getNHardwareThreads: returns a positive value", "[common][helper-nonT][threads]") {
    CHECK(getNHardwareThreads() >= 1u);
    // Default cap; the function applies a maximum to guard against silly
    // values. Bound is generous enough to survive 256-core CI rigs.
    CHECK(getNHardwareThreads() <= 4096u);
    // Read once: the same number on every call
    CHECK(getNHardwareThreads() == getNHardwareThreads());
}

// getNHardwareThreads() counts the threads assigned to the process, not those of the machine, also
// for a process that a batch system or taskset has given a few of them. The test is meaningful in
// the run that CTest makes under "taskset -c 0" (GCommonHelperFunctionsTests_affinity).
TEST_CASE(
    "getNHardwareThreads: counts the threads assigned to the process",
    "[common][helper-nonT][threads][affinity]"
) {
#ifdef __linux__
    cpu_set_t assigned;
    CPU_ZERO(&assigned);
    if(0 == sched_getaffinity(0, sizeof(assigned), &assigned)) {
        CHECK(getNHardwareThreads() == static_cast<unsigned int>(CPU_COUNT(&assigned)));
    }
    else { // more processors than a cpu_set_t holds: the function falls back to the machine's
        CHECK(getNHardwareThreads() >= 1u);
    }
#else
    CHECK(getNHardwareThreads() >= 1u);
#endif
}

TEST_CASE(
    "DEFAULT_MAX_N_HARDWARE_THREADS: not below the fallback thread count",
    "[common][helper-nonT][threads]"
) {
    STATIC_CHECK(DEFAULT_N_HARDWARE_THREADS >= 1u);
    STATIC_CHECK(DEFAULT_MAX_N_HARDWARE_THREADS >= DEFAULT_N_HARDWARE_THREADS);
}

// ---------------------------------------------------------------------------
// randomBits64 -- whether two engines share a seed is a matter of probability that a unit test
// cannot show (see the function); what can be pinned is that the draws of many threads differ.

TEST_CASE(
    "randomBits64: the draws of eight threads all differ",
    "[common][helper-nonT][random-bits]"
) {
    constexpr std::size_t N_THREADS = 8;
    constexpr std::size_t N_DRAWS = 10000;
    std::vector<std::vector<std::uint64_t>> draws(N_THREADS);
    {
        std::vector<std::jthread> threads;
        threads.reserve(draws.size());
        for(auto &mine : draws) {
            threads.emplace_back([&mine] {
                for(std::size_t i = 0; i < N_DRAWS; ++i) {
                    mine.push_back(randomBits64());
                }
            });
        }
    }
    std::set<std::uint64_t> all;
    for(const auto &mine : draws) {
        all.insert(mine.begin(), mine.end());
    }
    CHECK(all.size() == N_THREADS * N_DRAWS);
}

// ---------------------------------------------------------------------------
// touchTime / loadTextDataFromFile / loadTextLinesFromFile

TEST_CASE("touchTime: creates a file with the given content", "[common][helper-nonT][file]") {
    auto const p = scratchPath("touch_create.txt");

    auto const t = touchTime(p, "hello world", false);
    REQUIRE(std::filesystem::exists(p));
    CHECK(loadTextDataFromFile(p) == "hello world");
    (void)t; // returned timestamp is informational

    std::filesystem::remove(p);
}

TEST_CASE(
    "touchTime: an existing file keeps its content and the new content is appended",
    "[common][helper-nonT][file]"
) {
    // Touching an existing file keeps its content, also with the default empty content (a file
    // opened in the default mode would be truncated)
    auto const p = scratchPath("touch_keeps.txt");

    touchTime(p, "before", false);
    REQUIRE(loadTextDataFromFile(p) == "before");
    touchTime(p);
    CHECK(loadTextDataFromFile(p) == "before");
    touchTime(p, " after", false);
    CHECK(loadTextDataFromFile(p) == "before after");

    std::filesystem::remove(p);
}

TEST_CASE(
    "touchTime: touching an existing file moves its time forward",
    "[common][helper-nonT][file]"
) {
    auto const p = scratchPath("touch_time_moves.txt");
    touchTime(p, "x", false);
    auto const old_time = std::filesystem::last_write_time(p) - std::chrono::hours(1);
    std::filesystem::last_write_time(p, old_time);

    // Compared as a bool: Catch2 cannot print a file time that counts in __int128 (libc++)
    CHECK((touchTime(p) > old_time));
    CHECK((std::filesystem::last_write_time(p) > old_time));

    std::filesystem::remove(p);
}

TEST_CASE(
    "touchTime: a file that cannot be written is a GException",
    "[common][helper-nonT][file]"
) {
    CHECK_THROWS_AS(touchTime(scratchPath("absent-directory") / "file.txt"), GException);
}

TEST_CASE(
    "touchTime: remove_if_not_present cleans up newly-created files",
    "[common][helper-nonT][file]"
) {
    auto const p = scratchPath("touch_remove.txt");

    touchTime(p, "x", true); // path did not exist, so this should remove it
    CHECK_FALSE(std::filesystem::exists(p));
}

TEST_CASE(
    "loadTextLinesFromFile: returns one entry per non-empty line",
    "[common][helper-nonT][file]"
) {
    auto const p = scratchPath("lines.txt");
    {
        std::ofstream o(p);
        o << "first\n\nsecond\nthird\n";
    }
    CHECK(loadTextLinesFromFile(p) == std::vector<std::string>{"first", "second", "third"});

    std::filesystem::remove(p);
}

// ---------------------------------------------------------------------------
// splitString / stringToUIntVec / stringToDoubleVec / stringToUIntTupleVec

TEST_CASE("splitString: splits on a separator character", "[common][helper-nonT][split]") {
    auto v = splitString("a,b,c", ",");
    REQUIRE(v.size() == 3);
    CHECK(v[0] == "a");
    CHECK(v[1] == "b");
    CHECK(v[2] == "c");
}

TEST_CASE("splitString: an empty text has no fragments", "[common][helper-nonT][split]") {
    CHECK(splitString("", ",").empty());
}

TEST_CASE(
    "splitString: a separator of more than one character throws",
    "[common][helper-nonT][split]"
) {
    CHECK_THROWS_AS(splitString("a,b", ",;"), GException);
    CHECK_THROWS_AS(splitString("a,b", ""), GException);
}

TEST_CASE(
    "splitString: drops empty fragments and trims the others",
    "[common][helper-nonT][split]"
) {
    CHECK(splitString(" a ,, b ,", ",") == std::vector<std::string>{"a", "b"});
}

TEST_CASE(
    "splitFields: keeps empty fields by their position and trims each field",
    "[common][helper-nonT][split]"
) {
    using fields = std::vector<std::string>;
    // One row per text: a text of n separators has n + 1 fields
    CHECK(splitFields("a,b,c", ",") == fields{"a", "b", "c"});
    CHECK(splitFields(" 0 ,, 1 ", ",") == fields{"0", "", "1"});
    CHECK(splitFields("a,", ",") == fields{"a", ""});
    CHECK(splitFields(",a", ",") == fields{"", "a"});
    CHECK(splitFields("", ",") == fields{""});
    CHECK(splitFields(",", ",") == fields{"", ""});
    CHECK(splitFields("a;b", ",") == fields{"a;b"});
    CHECK_THROWS_AS(splitFields("a,b", ",;"), GException);
}

TEST_CASE("stringToUIntVec: parses comma-separated unsigned ints", "[common][helper-nonT][split]") {
    CHECK(stringToUIntVec("1,2,3,4", ',') == std::vector<unsigned int>{1, 2, 3, 4});
    CHECK(stringToUIntVec("1, 2, 3, 4") == std::vector<unsigned int>{1, 2, 3, 4});
}

TEST_CASE("stringToDoubleVec: parses comma-separated doubles", "[common][helper-nonT][split]") {
    auto v = stringToDoubleVec("1.5,2.5,3.5");
    REQUIRE(v.size() == 3);
    CHECK(v[0] == 1.5);
    CHECK(v[2] == 3.5);
}

TEST_CASE(
    "stringToUIntTupleVec: parses a sequence of parenthesized pairs",
    "[common][helper-nonT][split]"
) {
    using pairs = std::vector<std::tuple<unsigned int, unsigned int>>;
    CHECK(stringToUIntTupleVec("(1,2),(3,4)") == pairs{{1, 2}, {3, 4}});
    CHECK(stringToUIntTupleVec("(1,2), (3,4 ) , (3    ,  5)") == pairs{{1, 2}, {3, 4}, {3, 5}});
}

// A list reader that fails names the whole text, what it expected and where it stopped.
TEST_CASE(
    "the list readers name the text and what was expected and where it stopped",
    "[common][helper-nonT][split]"
) {
    using Catch::Matchers::ContainsSubstring;
    CHECK_THROWS_WITH(
        stringToUIntVec("1,x,3", ','),
        ContainsSubstring("\"1,x,3\"") && ContainsSubstring("integers >= 0") &&
            ContainsSubstring("at \"x,3\"")
    );
    CHECK_THROWS_WITH(
        stringToDoubleVec("1.5;2"),
        ContainsSubstring("\"1.5;2\"") && ContainsSubstring("numbers") &&
            ContainsSubstring("at \";2\"")
    );
    CHECK_THROWS_WITH(
        stringToUIntTupleVec("(1,2),(3,x)"),
        ContainsSubstring("\"(1,2),(3,x)\"") && ContainsSubstring("pairs") &&
            ContainsSubstring("at \"x)\"")
    );
}

// ---------------------------------------------------------------------------
// durationFromString

TEST_CASE(
    "durationFromString: 'HH:MM:SS' converts to a duration<double>",
    "[common][helper-nonT][duration]"
) {
    auto const d = durationFromString("00:01:30");
    CHECK(d.count() == 90.0);

    auto const d2 = durationFromString("01:00:00");
    CHECK(d2.count() == 3600.0);
}

// ---------------------------------------------------------------------------
// currentTimeAsString / getMSSince1970: sanity checks (non-empty / numeric).

TEST_CASE(
    "currentTimeAsString: returns a non-empty timestamp string",
    "[common][helper-nonT][time]"
) {
    CHECK_FALSE(currentTimeAsString().empty());
}

TEST_CASE(
    "getMSSince1970: returns a numeric string with reasonable magnitude",
    "[common][helper-nonT][time]"
) {
    auto const s = getMSSince1970();
    REQUIRE_FALSE(s.empty());
    for(char const c : s) {
        CHECK(std::isdigit(static_cast<unsigned char>(c)));
    }
    // > 1e12 (well past year 2001 in ms)
    auto const ms = std::stoll(s);
    CHECK(ms > 1'000'000'000'000LL);
}

// ---------------------------------------------------------------------------
// backupExistingFile
//
// Every output site that replaces a file with a backup goes through this one function, which takes
// the name once, so a site cannot rename one file while its warning names another. The recorder's
// file and plot sinks (Gem::Common::Record) are those sites. These cases pin the function's
// contract.

TEST_CASE(
    "backupExistingFile: renames an existing file out of the way",
    "[common][helper-nonT][backup]"
) {
    const std::filesystem::path dir =
        Gem::Common::Testing::processScratchPath("gem-backup-existing-file-test");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    const std::filesystem::path target = dir / "results.txt";
    {
        std::ofstream ofs(target);
        ofs << "original content" << '\n';
    }
    REQUIRE(std::filesystem::exists(target));

    // A decoy file in the same directory: the warning must name the file that was renamed, never
    // another one, or it sends the user looking at an untouched file.
    const std::filesystem::path decoy = dir / "unrelated-other-output.txt";
    {
        std::ofstream ofs(decoy);
        ofs << "decoy" << '\n';
    }

    auto const capture = std::make_shared<GCapturedLog>();
    GEM_LOGGER.addLogTarget(capture);

    CHECK(Gem::Common::backupExistingFile(target.string(), "GUnitTest: Warning!"));

    // Match the "which file?" line SPECIFICALLY. Checking only that the target path occurs
    // somewhere in the message is not enough: the backup name is the target name plus a
    // suffix, so it contains the target path as a substring and would mask a wrong report.
    const std::string expected_line = "Attempt to output information to file " + target.string();

    bool names_the_renamed_file = false;
    for(const auto &m : capture->messages()) {
        if(m.contains("GUnitTest: Warning!") && m.contains(expected_line)) {
            names_the_renamed_file = true;
        }
        // ...and no message may mention a file this call did not touch.
        CHECK(not m.contains(decoy.filename().string()));
    }
    CHECK(names_the_renamed_file);

    GEM_LOGGER.resetLogTargets();
    std::filesystem::remove(decoy);

    // The original name is free again, and exactly one backup carrying the content exists.
    CHECK_FALSE(std::filesystem::exists(target));

    std::vector<std::filesystem::path> backups;
    for(const auto &entry : std::filesystem::directory_iterator(dir)) {
        if(entry.path().filename().string().starts_with("results.txt.bak_")) {
            backups.push_back(entry.path());
        }
    }
    REQUIRE(backups.size() == 1);

    std::ifstream ifs(backups.front());
    std::string content;
    std::getline(ifs, content);
    CHECK(content == "original content");

    std::filesystem::remove_all(dir);
}

TEST_CASE(
    "backupExistingFile: does nothing when the file is absent",
    "[common][helper-nonT][backup]"
) {
    const std::filesystem::path dir =
        Gem::Common::Testing::processScratchPath("gem-backup-absent-file-test");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    const std::filesystem::path target = dir / "never-written.txt";
    REQUIRE_FALSE(std::filesystem::exists(target));

    CHECK_FALSE(Gem::Common::backupExistingFile(target.string(), "GUnitTest: Warning!"));

    // No stray backup was invented for a file that was never there.
    CHECK(std::filesystem::is_empty(dir));

    std::filesystem::remove_all(dir);
}

TEST_CASE(
    "backupExistingFile: backups within one millisecond keep their own names",
    "[common][helper-nonT][backup]"
) {
    // Two backups within one millisecond keep distinct names. A rename over an existing file
    // succeeds silently, so a name that carries only the millisecond would let the second backup
    // replace the first.
    constexpr std::size_t N_BACKUPS = 20;
    auto const dir = scratchDirectory("backup-same-millisecond");
    auto const target = dir / "results.txt";

    for(std::size_t i = 0; i < N_BACKUPS; ++i) {
        std::ofstream(target) << "content " << i;
        REQUIRE(backupExistingFile(target.string(), "GUnitTest: Warning!"));
    }

    std::set<std::string> contents;
    for(auto const &entry : std::filesystem::directory_iterator(dir)) {
        contents.insert(wholeFile(entry.path()));
    }
    CHECK(contents.size() == N_BACKUPS);
    CHECK(entriesIn(dir) == N_BACKUPS);

    std::filesystem::remove_all(dir);
}

TEST_CASE(
    "backupExistingFile: a failed rename is a GException and no backup is reported",
    "[common][helper-nonT][backup]"
) {
    // The warning that names the backup follows a successful rename, and a failed rename is
    // reported as a GException, not as a std::filesystem::filesystem_error.
    if(::geteuid() == 0) {
        SKIP("run as root: a directory without write permission does not stop the rename");
    }
    auto const dir = scratchDirectory("backup-rename-fails");
    auto const target = dir / "results.txt";
    std::ofstream(target) << "original";
    std::filesystem::permissions(
        dir,
        std::filesystem::perms::owner_write,
        std::filesystem::perm_options::remove
    );

    auto const capture = std::make_shared<GCapturedLog>();
    GEM_LOGGER.addLogTarget(capture);
    CHECK_THROWS_AS(backupExistingFile(target.string(), "GUnitTest: Warning!"), GException);
    GEM_LOGGER.resetLogTargets();
    for(auto const &m : capture->messages()) {
        CHECK(not m.contains(".bak_"));
    }

    std::filesystem::permissions(dir, std::filesystem::perms::owner_all);
    CHECK(wholeFile(target) == "original");
    std::filesystem::remove_all(dir);
}

// ---------------------------------------------------------------------------
// replaceFileAtomically -- what the declaration promises: the new content as a whole, or nothing
// changes, and no temporary file is left behind; also with several writers of one file at once.

TEST_CASE(
    "replaceFileAtomically: creates and replaces a file and leaves no temporary file",
    "[common][helper-nonT][replace-file]"
) {
    auto const dir = scratchDirectory("replace-creates");
    auto const target = dir / "data.txt";

    replaceWith(target, "first");
    CHECK(wholeFile(target) == "first");
    replaceWith(target, "second, longer content");
    CHECK(wholeFile(target) == "second, longer content");
    CHECK(entriesIn(dir) == 1);

    std::filesystem::remove_all(dir);
}

TEST_CASE(
    "replaceFileAtomically: a file that is replaced keeps its permissions",
    "[common][helper-nonT][replace-file]"
) {
    auto const dir = scratchDirectory("replace-permissions");
    auto const target = dir / "data.txt";
    replaceWith(target, "old");
    constexpr auto OWNER_ONLY =
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write;
    std::filesystem::permissions(target, OWNER_ONLY);

    replaceWith(target, "new");
    CHECK(wholeFile(target) == "new");
    CHECK(std::filesystem::status(target).permissions() == OWNER_ONLY);

    std::filesystem::remove_all(dir);
}

TEST_CASE(
    "replaceFileAtomically: a throwing writer leaves the target as it was",
    "[common][helper-nonT][replace-file]"
) {
    auto const dir = scratchDirectory("replace-throws");
    auto const target = dir / "data.txt";
    replaceWith(target, "old");

    CHECK_THROWS_AS(
        replaceFileAtomically(
            target,
            [](std::ostream &os) {
                os << "half of the new";
                throw std::runtime_error("the writer fails");
            },
            "GUnitTest"
        ),
        std::runtime_error // passed on as it is
    );
    CHECK(wholeFile(target) == "old");
    CHECK(entriesIn(dir) == 1);

    std::filesystem::remove_all(dir);
}

TEST_CASE(
    "replaceFileAtomically: a failed stream is a GException and leaves the target as it was",
    "[common][helper-nonT][replace-file]"
) {
    auto const dir = scratchDirectory("replace-stream-fails");
    auto const target = dir / "data.txt";
    replaceWith(target, "old");

    // A full disk shows as a failed stream; the writer sets the state that a failed write sets
    CHECK_THROWS_AS(
        replaceFileAtomically(
            target,
            [](std::ostream &os) {
                os << "new";
                os.setstate(std::ios::badbit);
            },
            "GUnitTest"
        ),
        GException
    );
    CHECK(wholeFile(target) == "old");
    CHECK(entriesIn(dir) == 1);

    std::filesystem::remove_all(dir);
}

TEST_CASE(
    "replaceFileAtomically: a missing directory is created",
    "[common][helper-nonT][replace-file]"
) {
    auto const dir = scratchDirectory("replace-no-dir");
    auto const target = dir / "absent" / "below" / "data.txt";
    replaceWith(target, "x");
    CHECK(wholeFile(target) == "x");
    CHECK(entriesIn(target.parent_path()) == 1);

    std::filesystem::remove_all(dir);
}

TEST_CASE(
    "replaceFileAtomically: a directory that cannot be created is a GException",
    "[common][helper-nonT][replace-file]"
) {
    auto const dir = scratchDirectory("replace-dir-is-file");
    replaceWith(dir / "plain", "a file where the directory would be");
    CHECK_THROWS_AS(replaceWith(dir / "plain" / "data.txt", "x"), GException);
    CHECK(wholeFile(dir / "plain") == "a file where the directory would be");
    CHECK_THROWS_AS(replaceWith(dir / "", "x"), GException); // a path that names no file
    CHECK(entriesIn(dir) == 1);

    std::filesystem::remove_all(dir);
}

TEST_CASE(
    "replaceFileAtomically: a target that cannot be replaced is a GException",
    "[common][helper-nonT][replace-file]"
) {
    auto const dir = scratchDirectory("replace-target-is-dir");
    auto const target = dir / "data.txt";
    std::filesystem::create_directories(target / "inside"); // a non-empty directory
    CHECK_THROWS_AS(replaceWith(target, "x"), GException);
    CHECK(std::filesystem::is_directory(target / "inside"));
    CHECK(entriesIn(dir) == 1); // the temporary file is gone

    std::filesystem::remove_all(dir);
}

TEST_CASE(
    "replaceFileAtomically: several writers of one file at once",
    "[common][helper-nonT][replace-file]"
) {
    // Writers that replace one file at the same time each use a temporary file of their own. Guards
    // against one shared temporary name, with which a rename publishes a mixture and a writer whose
    // temporary file has already been renamed away fails with "No such file".
    constexpr std::size_t N_WRITERS = 8;
    constexpr std::size_t N_ROUNDS = 200;
    constexpr std::size_t LENGTH = 8192;

    auto const dir = scratchDirectory("replace-several-writers");
    auto const target = dir / "data.txt";
    replaceWith(target, std::string(LENGTH, 'a'));

    // A content is whole if it is LENGTH times the letter of one writer
    auto const whole = [](std::string const &content) {
        return content.size() == LENGTH &&
               std::ranges::all_of(content, [&](char c) { return c == content.front(); });
    };

    std::atomic<std::size_t> failed_writes{0};
    std::atomic<std::size_t> partial_reads{0};
    std::atomic<bool> writing{true};
    std::vector<std::thread> writers;
    writers.reserve(N_WRITERS);
    for(std::size_t w = 0; w < N_WRITERS; ++w) {
        writers.emplace_back([&, w] {
            std::string const mine(LENGTH, static_cast<char>('a' + w));
            for(std::size_t r = 0; r < N_ROUNDS; ++r) {
                try {
                    replaceWith(target, mine);
                }
                catch(...) {
                    ++failed_writes;
                }
            }
        });
    }
    std::thread reader([&] {
        while(writing) {
            if(not whole(wholeFile(target))) {
                ++partial_reads;
            }
        }
    });
    for(auto &t : writers) {
        t.join();
    }
    writing = false;
    reader.join();

    CHECK(failed_writes == 0);
    CHECK(partial_reads == 0);
    CHECK(whole(wholeFile(target)));
    CHECK(entriesIn(dir) == 1);

    std::filesystem::remove_all(dir);
}

// ---------------------------------------------------------------------------
// runExternalCommand -- programs are started without a shell. The tests run sh with a script of
// their own as an ordinary program; "sh" is given without a directory, so the PATH lookup is
// exercised too.

TEST_CASE(
    "runExternalCommand: an argument with spaces arrives as one argument",
    "[common][helper-nonT][external-command]"
) {
    // The arguments reach the program one by one; joined into one string for system(), the shell
    // would split "two  words here" into three arguments
    auto const out = scratchPath("external-command-spaces.txt");
    auto const run = runExternalCommand(
        "sh",
        {"-c", R"(printf '%s|%s' "$#" "$1")", "sh", "two  words here"},
        out
    );
    CHECK(run.end == ProgramEnd::EXITED);
    CHECK(run.code == 0);
    CHECK(loadTextDataFromFile(out) == "1|two  words here");
    // Shown as a shell would need it: words with spaces or quotes in single quotes
    CHECK(run.command.starts_with(
        "sh -c 'printf '\\''%s|%s'\\'' \"$#\" \"$1\"' sh 'two  words here' > "
    ));
    std::filesystem::remove(out);
}

TEST_CASE(
    "runExternalCommand: standard output and standard error go to the emptied output file",
    "[common][helper-nonT][external-command]"
) {
    auto const out = scratchPath("external-command-output.txt");
    {
        std::ofstream old(out);
        old << "content of an earlier run that must be gone";
    }
    auto const run = runExternalCommand("sh", {"-c", "echo to-stdout; echo to-stderr >&2"}, out);
    CHECK(run.code == 0);
    CHECK(loadTextDataFromFile(out) == "to-stdout\nto-stderr\n");
    std::filesystem::remove(out);
}

TEST_CASE(
    "runExternalCommand: tells an exit status from the signal that ended the program",
    "[common][helper-nonT][external-command]"
) {
    auto const three = runExternalCommand("sh", {"-c", "exit 3"}, {});
    CHECK(three.end == ProgramEnd::EXITED);
    CHECK(three.code == 3);
    auto const zero = runExternalCommand("sh", {"-c", "exit 0"}, {});
    CHECK(zero.end == ProgramEnd::EXITED);
    CHECK(zero.code == 0);
    // A signal is told apart from an exit code: SIGTERM is not reported as "exit 15"
    auto const killed = runExternalCommand("sh", {"-c", "kill -TERM $$"}, {});
    CHECK(killed.end == ProgramEnd::SIGNALLED);
    CHECK(killed.code == SIGTERM);
    auto const fifteen = runExternalCommand("sh", {"-c", "exit 15"}, {});
    CHECK(fifteen.end == ProgramEnd::EXITED);
    CHECK(fifteen.code == 15);
}

TEST_CASE(
    "runExternalCommand: a missing program raises GException",
    "[common][helper-nonT][external-command]"
) {
    // With a directory part the path is used as given; without one PATH is searched
    CHECK_THROWS_WITH(
        runExternalCommand("/gem-no-such-directory/gem-no-such-program", {"x"}, {}),
        Catch::Matchers::ContainsSubstring("Command: /gem-no-such-directory/gem-no-such-program x")
    );
    CHECK_THROWS_AS(runExternalCommand("gem-no-such-program-in-path", {}, {}), GException);
}

TEST_CASE(
    "runExternalCommand: the time limit ends the program with SIGTERM",
    "[common][helper-nonT][external-command]"
) {
    auto const run = runExternalCommand(
        "sh",
        {"-c", "exec sleep 30"},
        {},
        GProgramLimits{.time_limit = std::chrono::seconds(1)}
    );
    CHECK(run.end == ProgramEnd::TIME_LIMIT);
    CHECK(run.code == SIGTERM);
    // The upper bounds here and below are far below the 30 s the program would sleep without the
    // limit, and wide enough for a start of the shell on a loaded host
    CHECK(run.duration >= std::chrono::seconds(1));
    CHECK(run.duration < std::chrono::seconds(20));
}

TEST_CASE(
    "runExternalCommand: the output silence limit ends a silent program and spares a talking one",
    "[common][helper-nonT][external-command]"
) {
    using Catch::Matchers::ContainsSubstring;
    auto const out = scratchPath("external-command-silence.txt");
    SECTION("a program that writes nothing is ended") {
        auto const run = runExternalCommand(
            "sh",
            {"-c", "echo started; exec sleep 30"},
            out,
            GProgramLimits{.output_silence_limit = std::chrono::seconds(1)}
        );
        CHECK(run.end == ProgramEnd::OUTPUT_SILENCE);
        CHECK(run.duration >= std::chrono::seconds(1));
        CHECK(run.duration < std::chrono::seconds(20));
        CHECK_THAT(howItEnded(run, {}), ContainsSubstring("output silence limit"));
    }
    SECTION("a program that writes more often than the limit runs to its end") {
        // Writes for three seconds, a line every 300 ms, under a limit of one second
        auto const run = runExternalCommand(
            "sh",
            {"-c", "i=0; while [ $i -lt 10 ]; do echo $i; sleep 0.3; i=$((i+1)); done; exit 0"},
            out,
            GProgramLimits{.output_silence_limit = std::chrono::seconds(1)}
        );
        CHECK(run.end == ProgramEnd::EXITED);
        CHECK(run.code == 0);
        CHECK(run.duration >= std::chrono::seconds(2));
    }
    SECTION("a limit without an output file to watch is refused before the program runs") {
        CHECK_THROWS_WITH(
            runExternalCommand(
                "sh",
                {"-c", "exit 0"},
                {},
                GProgramLimits{.output_silence_limit = std::chrono::seconds(1)}
            ),
            ContainsSubstring("needs an output file")
        );
    }
    std::filesystem::remove(out);
}

TEST_CASE(
    "runExternalCommand: a program that ignores SIGTERM is killed after the grace",
    "[common][helper-nonT][external-command]"
) {
    // exec keeps the ignored SIGTERM, so no orphaned sleep outlives the test
    auto const run = runExternalCommand(
        "sh",
        {"-c", "trap '' TERM; exec sleep 30"},
        {},
        GProgramLimits{.time_limit = std::chrono::seconds(1), .grace = std::chrono::seconds(1)}
    );
    CHECK(run.end == ProgramEnd::TIME_LIMIT);
    CHECK(run.code == SIGKILL);
    CHECK(run.duration >= std::chrono::seconds(2));
    CHECK(run.duration < std::chrono::seconds(20));
}

TEST_CASE(
    "runExternalCommand: the program runs in the working directory and a relative path still works",
    "[common][helper-nonT][external-command]"
) {
    auto const dir = scratchDirectory("external-command-working-directory");
    // Deeper than any test directory, so that the relative path below cannot reach the script from
    // there through ".." clamped at the root
    auto const work = dir / "w/o/r/k/i/n/g/d/i/r/e/c/t/o/r/y";
    std::filesystem::create_directories(work);
    auto const script = dir / "where.sh";
    {
        std::ofstream out(script);
        out << "#!/bin/sh\npwd\n";
    }
    std::filesystem::permissions(
        script,
        std::filesystem::perms::owner_exec,
        std::filesystem::perm_options::add
    );
    auto const out = dir / "output.txt";

    // Relative to the caller's working directory, which is not the program's
    auto const relative = std::filesystem::relative(script, std::filesystem::current_path());
    REQUIRE(relative.is_relative());
    REQUIRE(not std::filesystem::exists(work / relative));
    auto const run =
        runExternalCommand(relative, {}, out, GProgramLimits{.working_directory = work});
    CHECK(run.end == ProgramEnd::EXITED);
    CHECK(run.code == 0);
    CHECK(
        std::filesystem::path(trimWhitespace(loadTextDataFromFile(out))) ==
        std::filesystem::canonical(work)
    );

    std::filesystem::remove_all(dir);
}

TEST_CASE(
    "runExternalCommand: a stop request ends the program when the limits say so",
    "[common][helper-nonT][external-command][stop-request]"
) {
    // The stop flag cannot be cleared, so each case runs in a child process of its own. The program
    // asks for the stop itself: it sends SIGUSR1 to the process that started it.
    CHECK(passed(inChild([] {
        installStopHandlers();
        auto const run = runExternalCommand(
            "sh",
            {"-c", "kill -USR1 $PPID; exec sleep 30"},
            {},
            GProgramLimits{.end_on_stop_request = true}
        );
        bool const held = run.end == ProgramEnd::STOP_REQUEST and run.code == SIGTERM and
                          run.duration < std::chrono::seconds(20);
        return held ? CHILD_PASSED : CHILD_FAILED;
    })));

    // A program that ends by itself after the request counts as ended by it as well. It ignores
    // the SIGTERM the request sends, which could otherwise end it before its own exit.
    CHECK(passed(inChild([] {
        installStopHandlers();
        auto const run = runExternalCommand(
            "sh",
            {"-c", "trap '' TERM; kill -USR1 $PPID; exit 0"},
            {},
            GProgramLimits{.end_on_stop_request = true}
        );
        return run.end == ProgramEnd::STOP_REQUEST and run.code == 0 ? CHILD_PASSED : CHILD_FAILED;
    })));
}

TEST_CASE(
    "runExternalCommand: without end_on_stop_request a stop request does not end the program",
    "[common][helper-nonT][external-command][stop-request]"
) {
    CHECK(passed(inChild([] {
        installStopHandlers();
        auto const run =
            runExternalCommand("sh", {"-c", "kill -USR1 $PPID; sleep 0.5; exit 4"}, {});
        bool const held = stopRequested() and run.end == ProgramEnd::EXITED and run.code == 4 and
                          run.duration >= std::chrono::milliseconds(500);
        return held ? CHILD_PASSED : CHILD_FAILED;
    })));
}

namespace {
/**
 * Runs the command of thread @p t @p calls times; each call echoes a word of the thread's own and
 * ends with an exit code of the thread's own. @return The number of calls whose code or output
 * was wrong
 */
int failedExternalCommands(int t, int calls) {
    auto const out = scratchPath("external-command-thread-" + std::to_string(t) + ".txt");
    std::string const word = "thread " + std::to_string(t) + " says hello";
    int failures = 0;
    for(int i = 0; i < calls; ++i) {
        auto const run = runExternalCommand(
            "sh",
            {"-c", R"(printf '%s' "$1"; exit "$2")", "sh", word, std::to_string(t % 3)},
            out
        );
        // A missing output is a failure of this call, not an exception in a worker thread
        if(run.code != t % 3 or not std::filesystem::exists(out) or
           loadTextDataFromFile(out) != word) {
            ++failures;
        }
    }
    std::filesystem::remove(out);
    return failures;
}
} // namespace

TEST_CASE(
    "runExternalCommand: concurrent calls from several threads keep their own arguments and output",
    "[common][helper-nonT][external-command]"
) {
    constexpr int N_THREADS = 8;
    constexpr int CALLS_PER_THREAD = 5;
    std::vector<int> failures(N_THREADS, 0);
    {
        std::vector<std::jthread> threads;
        threads.reserve(N_THREADS);
        for(int t = 0; t < N_THREADS; ++t) {
            threads.emplace_back([t, &failures] {
                failures[static_cast<std::size_t>(t)] = failedExternalCommands(t, CALLS_PER_THREAD);
            });
        }
    }
    for(int t = 0; t < N_THREADS; ++t) {
        CHECK(failures[static_cast<std::size_t>(t)] == 0);
    }
}

TEST_CASE("Gem::Common::editDistance counts the four typing errors", "[common][helpers]") {
    using Gem::Common::editDistance;
    CHECK(editDistance("", "") == 0);
    CHECK(editDistance("abc", "") == 3);
    CHECK(editDistance("", "abc") == 3);
    CHECK(editDistance("max_stall_iteration", "max_stal_iteration") == 1); // a deletion
    CHECK(editDistance("size", "sizes") == 1);                             // an insertion
    CHECK(editDistance("size", "sine") == 1);                              // a substitution
    CHECK(editDistance("sorting", "sotring") == 1);                        // a swap of neighbours
    CHECK(editDistance("Size", "size") == 1);                              // case counts
    CHECK(editDistance("kitten", "sitting") == 3);
    CHECK(editDistance("ca", "abc") == 3); // no character is edited twice
}

TEST_CASE("Gem::Common::nearestName proposes a close name only", "[common][helpers]") {
    using Gem::Common::nearestName;
    std::vector<std::string> const names{"max_iteration", "max_stall_iteration", "min_iteration"};
    CHECK(nearestName("max_stal_iteration", names) == "max_stall_iteration");
    CHECK(nearestName("min_iteraton", names) == "min_iteration");
    CHECK_FALSE(nearestName("population", names).has_value());
    CHECK_FALSE(nearestName("x", std::vector<std::string>{}).has_value());
    // Of equally close names, the first in alphabetical order
    CHECK(nearestName("ab", std::vector<std::string>{"ac", "aa"}) == "aa");
}

TEST_CASE(
    "Gem::Common::commandLineHasFlag finds a switch as a whole argument",
    "[common][helpers]"
) {
    Gem::Common::Testing::GCommandLine words({"--ignore_unknown_keys", "--update_configs=1", "x"});
    REQUIRE(words.argc() == 4);
    CHECK(Gem::Common::commandLineHasFlag(4, words.argv(), Gem::Common::IGNORE_UNKNOWN_KEYS_FLAG));
    CHECK_FALSE(
        Gem::Common::commandLineHasFlag(4, words.argv(), Gem::Common::CONFIG_EMISSION_FLAG)
    );
    CHECK_FALSE(Gem::Common::commandLineHasFlag(1, words.argv(), "prog")); // not the program name
}

TEST_CASE("Gem::Common::howItEnded names each way a program ends", "[common][helpers]") {
    using Gem::Common::GProgramResult;
    using Gem::Common::howItEnded;
    using Gem::Common::ProgramEnd;
    CHECK(howItEnded({.end = ProgramEnd::EXITED, .code = 1}, {}) == "exited with status 1");
    CHECK(howItEnded({.end = ProgramEnd::SIGNALLED, .code = 9}, {}) == "was ended by signal 9");
    CHECK(
        howItEnded({.end = ProgramEnd::TIME_LIMIT, .code = 15}, std::chrono::seconds(5)) ==
        "was ended: the time limit of 5 s was reached"
    );
    CHECK(
        howItEnded({.end = ProgramEnd::STOP_REQUEST, .code = 15}, {}) ==
        "was ended by a stop request"
    );
}

TEST_CASE(
    "loadTextDataFromFile / loadTextLinesFromFile: a missing file is refused by its name",
    "[common][helper-nonT][file]"
) {
    auto const missing = scratchPath("no_such_file.txt");
    std::filesystem::remove(missing);
    using Catch::Matchers::ContainsSubstring;
    CHECK_THROWS_WITH(
        loadTextDataFromFile(missing),
        ContainsSubstring(missing.string()) && ContainsSubstring("does not exist")
    );
    CHECK_THROWS_WITH(
        loadTextLinesFromFile(missing),
        ContainsSubstring(missing.string()) && ContainsSubstring("does not exist")
    );
}

TEST_CASE(
    "runExternalCommand: an output file that cannot be opened is refused before the program runs",
    "[common][helper-nonT][external-command]"
) {
    auto const dir = scratchDirectory("external-command-unopenable-output");
    auto const marker = dir / "ran.txt";
    // A directory in the place of the output file
    auto const output = dir / "output_is_a_directory";
    std::filesystem::create_directories(output);
    using Catch::Matchers::ContainsSubstring;
    CHECK_THROWS_WITH(
        runExternalCommand("sh", {"-c", "touch " + marker.string()}, output),
        ContainsSubstring("cannot open the output file") && ContainsSubstring(output.string())
    );
    CHECK_FALSE(std::filesystem::exists(marker));
    std::filesystem::remove_all(dir);
}

TEST_CASE(
    "number lists take a leading plus as a single number does",
    "[common][helper-nonT][split]"
) {
    CHECK(stringToDoubleVec("+1, +2.5,-3") == std::vector<double>{1., 2.5, -3.});
    CHECK(stringToUIntVec("+1,2") == std::vector<unsigned int>{1u, 2u});
    CHECK_THROWS_AS(stringToDoubleVec("+-1"), GException);
    CHECK_THROWS_AS(stringToDoubleVec("++1"), GException);
    CHECK_THROWS_AS(stringToDoubleVec("1,+"), GException);
}
