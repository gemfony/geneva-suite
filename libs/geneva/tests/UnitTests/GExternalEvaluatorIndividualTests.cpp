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
 * @brief Tests of GExternalEvaluatorIndividual against small sh scripts as the external program:
 * the time limit of an evaluation, the run directory of each exchange, the number of results, the
 * random start, the refusal of an inconsistent setup and the messages of a failed program. No test
 * needs Python.
 */

#include <sys/types.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <boost/json.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "common/GJsonIO.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "courtier/GProcessable.hpp"
#include "courtier/GSlotOutcome.hpp"
#include "courtier/consumers/GStdThreadConsumerT.hpp"
#include "geneva/individuals/GExternalEvaluatorIndividual.hpp"
#include "geneva/testing/GIndividualTests.hpp"

using namespace Gem::Geneva;
using Catch::Matchers::ContainsSubstring;
using Gem::Common::Testing::GScratchDirectory;

namespace {

namespace Fs = std::filesystem;

/******************************************************************************/
/**
 * @brief What the sh script that stands in for the external program does in each step; an empty
 * text gives the standard behaviour
 */
struct GEvaluatorScript {
    std::size_t n_vars_declared = 2; ///< nVars of the setup document
    std::size_t n_vars_listed = 2;   ///< the number of entries of its vars
    std::size_t n_results = 1;       ///< n_results of the setup and result documents
    std::string var_type = "double"; ///< the type word of each variable of the setup document
    std::string init = "exit 0";     ///< --init
    std::string setup;               ///< --setup; standard: the setup document
    std::string evaluate;            ///< --evaluate; standard: the results 1.5, 2.5, ...
    std::string archive = "exit 0";  ///< --archive
    std::string finalize = "exit 0"; ///< --finalize
};

/**
 * @brief Writes the script as dir/evaluator.sh and makes it executable
 * @return The absolute path of the script
 */
Fs::path writeEvaluator(Fs::path const &dir, GEvaluatorScript const &s) {
    std::string vars;
    for(std::size_t i = 0; i < s.n_vars_listed; ++i) {
        vars += std::string(i == 0 ? "" : ",") + R"({"name":"x)" + std::to_string(i) +
                R"(","type":")" + s.var_type + R"(","values":[$v],)" +
                R"("lowerBoundary":-10,"upperBoundary":10,"initRandom":$r})";
    }
    std::string const setup_document =
        std::string(
            R"({"dataType":"setup_data","run_id":"0","n_individuals":1,"individuals":[{"type":"GGenome",)"
        ) +
        R"("nVars":)" + std::to_string(s.n_vars_declared) + R"(,"n_results":)" +
        std::to_string(s.n_results) + R"(,"nBounds":0,"vars":[)" + vars + "]}]}";

    std::string results;
    for(std::size_t i = 0; i < s.n_results; ++i) {
        results += std::string(i == 0 ? "" : ",") + R"({"rawResult":)" +
                   std::to_string(1.5 + static_cast<double>(i)) + "}";
    }
    std::string const result_document =
        std::string(
            R"({"dataType":"run_results","run_id":"0","n_individuals":1,"individuals":[{"isValid":true,)"
        ) +
        R"("n_results":)" + std::to_string(s.n_results) + R"(,"results":[)" + results + "]}]}";

    std::string const setup =
        s.setup.empty() ? "if [ \"$iv\" = random ]; then r=true; v=0; else r=false; v=-10; fi\n"
                          "cat > \"$out\" <<EOF\n" +
                              setup_document + "\nEOF\n"
                        : s.setup;
    std::string const evaluate =
        s.evaluate.empty() ? "cat > \"$out\" <<EOF\n" + result_document + "\nEOF\n" : s.evaluate;

    auto const program = dir / "evaluator.sh";
    {
        std::ofstream out(program);
        out << "#!/bin/sh\n"
               "mode=; in=; out=; iv=random\n"
               "for a in \"$@\"; do\n"
               "  case \"$a\" in\n"
               "    --init|--finalize|--setup|--evaluate|--archive) mode=\"${a#--}\" ;;\n"
               "    --input=*) in=\"${a#--input=}\" ;;\n"
               "    --output=*) out=\"${a#--output=}\" ;;\n"
               "    --initvalues=*) iv=\"${a#--initvalues=}\" ;;\n"
               "  esac\n"
               "done\n"
               "case \"$mode\" in\n"
               "init)\n"
            << s.init << "\n;;\nsetup)\n"
            << setup << "\n;;\nevaluate)\n"
            << evaluate << "\n;;\narchive)\n"
            << s.archive << "\n;;\nfinalize)\n"
            << s.finalize << "\n;;\nesac\n";
    }
    Fs::permissions(program, Fs::perms::owner_all, Fs::perm_options::add);
    return program;
}

/**
 * @brief Writes the factory's configuration file dir/evaluator.json
 * @param more Further entries, each "key": { "value": ... }, separated by commas
 * @return The path of the file
 */
Fs::path writeConfig(Fs::path const &dir, Fs::path const &program, std::string const &more = "") {
    auto const config = dir / "evaluator.json";
    std::ofstream out(config);
    out << R"({ "program_name": { "value": ")" << program.string() << R"(" })"
        << (more.empty() ? "" : ", " + more) << " }";
    return config;
}

/** @brief The message of the error that processing the individual ends with */
std::string processingError(Individuals::GExternalEvaluatorIndividual &ind) {
    try {
        ind.process();
    }
    catch(Gem::Courtier::GProcessingException const &e) {
        return e.what();
    }
    return {};
}

} // namespace

/******************************************************************************/
// A program that hangs does not block its consumer thread for ever: with a time limit the
// evaluation ends as an error that names the limit, and the program is ended and reaped.
TEST_CASE(
    "GExternalEvaluatorIndividual ends an evaluation at its time limit",
    "[geneva][individuals][external]"
) {
    GScratchDirectory const scratch("gem-external-time-limit");
    auto const pid_file = scratch.path() / "pid";
    GEvaluatorScript s;
    s.evaluate = "echo $$ > " + pid_file.string() + "\nexec sleep 30";
    auto const config = writeConfig(
        scratch.path(),
        writeEvaluator(scratch.path(), s),
        R"("evaluation_time_limit": { "value": 1 })"
    );

    Individuals::GExternalEvaluatorIndividualFactory factory(config);
    auto ind = factory.get_as<Individuals::GExternalEvaluatorIndividual>();

    auto const start = std::chrono::steady_clock::now();
    std::string const error = processingError(*ind);
    auto const elapsed = std::chrono::steady_clock::now() - start;

    CHECK(elapsed < std::chrono::seconds(10));
    CHECK(ind->has_errors());
    CHECK_THAT(error, ContainsSubstring("time limit of 1 s"));

    // The program is gone: not even a zombie answers a signal 0
    std::ifstream pid_in(pid_file);
    pid_t pid = 0;
    REQUIRE(pid_in >> pid);
    CHECK(::kill(pid, 0) == -1);
    CHECK(errno == ESRCH);
}

/******************************************************************************/
// A program that writes nothing for its output silence limit is ended, and the evaluation fails
// with that reason; one that keeps writing runs to its end, also past the limit.
TEST_CASE(
    "GExternalEvaluatorIndividual ends a silent program at its output silence limit",
    "[geneva][individuals][external]"
) {
    GScratchDirectory const scratch("gem-external-silence");
    SECTION("a silent program is ended") {
        GEvaluatorScript s;
        s.evaluate = "echo started\nexec sleep 30";
        auto const config = writeConfig(
            scratch.path(),
            writeEvaluator(scratch.path(), s),
            R"("output_silence_limit": { "value": 1 })"
        );
        Individuals::GExternalEvaluatorIndividualFactory factory(config);
        auto ind = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
        CHECK(ind->outputSilenceLimit() == std::chrono::seconds(1));
        auto const start = std::chrono::steady_clock::now();
        std::string const error = processingError(*ind);
        CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
        CHECK(ind->has_errors());
        CHECK_THAT(error, ContainsSubstring("output silence limit"));
    }
    SECTION("a talking program runs past the limit to its end") {
        // Three seconds of a line every 300 ms, then the result document
        GEvaluatorScript s;
        s.evaluate =
            "i=0; while [ $i -lt 10 ]; do echo $i; sleep 0.3; i=$((i+1)); done\n"
            "echo "
            "'{\"dataType\":\"run_results\",\"run_id\":\"0\",\"n_individuals\":1,\"individuals\":[{"
            "\"isValid\":true,\"n_results\":1,\"results\":[{\"rawResult\":1.5}]}]}' > \"$out\"";
        auto const config = writeConfig(
            scratch.path(),
            writeEvaluator(scratch.path(), s),
            R"("output_silence_limit": { "value": 1 })"
        );
        Individuals::GExternalEvaluatorIndividualFactory factory(config);
        auto ind = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
        ind->process();
        CHECK(ind->is_processed());
        CHECK(ind->rawFitness(0) == 1.5);
    }
}

/******************************************************************************/
// A stop request ends a running evaluation program by default (a batch system's warning stops the
// run in time); the key end_on_stop_request switches that off. The program backend's own run of the
// setting is tested with a stop request in courtier (GCourtierProgramStop_*).
TEST_CASE(
    "GExternalEvaluatorIndividual ends its program at a stop request unless told not to",
    "[geneva][individuals][external]"
) {
    GScratchDirectory const scratch("gem-external-stop");
    auto const program = writeEvaluator(scratch.path(), GEvaluatorScript{});
    Individuals::GExternalEvaluatorIndividualFactory by_default(
        writeConfig(scratch.path(), program)
    );
    CHECK(by_default.get_as<Individuals::GExternalEvaluatorIndividual>()->endOnStopRequest());
    Individuals::GExternalEvaluatorIndividualFactory switched_off(
        writeConfig(scratch.path(), program, R"("end_on_stop_request": { "value": false })")
    );
    CHECK_FALSE(
        switched_off.get_as<Individuals::GExternalEvaluatorIndividual>()->endOnStopRequest()
    );
}

/******************************************************************************/
// A program that fails passes what is known of its end -- the exit status or the signal, and the
// last lines of its output -- to the outcome of its slot, beside the message.
TEST_CASE(
    "GExternalEvaluatorIndividual passes the exit status and the output of a failed program on",
    "[geneva][individuals][external]"
) {
    GScratchDirectory const scratch("gem-external-observations");
    GEvaluatorScript s;
    s.evaluate = "echo 'the last words of the program'\nexit 3";
    Individuals::GExternalEvaluatorIndividualFactory factory(
        writeConfig(scratch.path(), writeEvaluator(scratch.path(), s))
    );
    std::vector<std::unique_ptr<Genome::GGenome>> batch;
    batch.push_back(factory.get_as<Individuals::GExternalEvaluatorIndividual>());
    Gem::Courtier::GStdThreadConsumerT<Genome::GGenome> consumer(
        Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 1}
    );
    const Gem::Courtier::GBatchOutcome outcome = consumer.processBatch(
        std::span<std::unique_ptr<Genome::GGenome>>(batch.data(), batch.size()),
        Gem::Courtier::GSubmissionPolicy::allValues()
    );
    REQUIRE(outcome.slots.size() == 1);
    REQUIRE(outcome.slots[0].state == Gem::Courtier::SlotState::ERROR_REPORTED);
    // The batch of which nothing could be evaluated was evaluated once more: two attempts
    REQUIRE(outcome.slots[0].attempts.size() == 2);
    const Gem::Courtier::GAttempt &attempt = outcome.slots[0].attempts[0];
    CHECK(attempt.exit_code == std::optional<int>(3));
    CHECK_FALSE(attempt.signal.has_value());
    CHECK_THAT(attempt.output_tail, ContainsSubstring("the last words of the program"));
    CHECK_THAT(outcome.describe(), ContainsSubstring("exit status 3"));
}

/******************************************************************************/
// A program with more than one result: the individual stores every result.
TEST_CASE(
    "GExternalEvaluatorIndividual stores every result of the program",
    "[geneva][individuals][external]"
) {
    GScratchDirectory const scratch("gem-external-results");
    GEvaluatorScript s;
    s.n_results = 2;
    auto const config = writeConfig(scratch.path(), writeEvaluator(scratch.path(), s));

    Individuals::GExternalEvaluatorIndividualFactory factory(config);
    auto ind = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
    CHECK(ind->nExpectedResults() == 2);

    REQUIRE_NOTHROW(ind->process());
    REQUIRE(ind->numberOfResults() == 2);
    CHECK(ind->rawFitness(0) == 1.5);
    CHECK(ind->rawFitness(1) == 2.5);
}

/******************************************************************************/
// "init_values random" gives each produced individual values of its own within the bounds, not the
// values of the setup; a start at the lower bound stays there.
TEST_CASE(
    "GExternalEvaluatorIndividual starts at random values when the setup asks for it",
    "[geneva][individuals][external]"
) {
    GScratchDirectory const scratch("gem-external-random-start");
    auto const program = writeEvaluator(scratch.path(), GEvaluatorScript{});

    SECTION("random") {
        Individuals::GExternalEvaluatorIndividualFactory factory(
            writeConfig(scratch.path(), program)
        );
        auto const a = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
        auto const b = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
        auto const va = a->parameterValues<double>();
        auto const vb = b->parameterValues<double>();
        REQUIRE(va.size() == 2);
        CHECK(va != vb);
        for(double const v : va) {
            CHECK((v >= -10. and v <= 10.));
        }
        for(double const v : vb) {
            CHECK((v >= -10. and v <= 10.));
        }
    }

    SECTION("min") {
        Individuals::GExternalEvaluatorIndividualFactory factory(
            writeConfig(scratch.path(), program, R"("init_values": { "value": "min" })")
        );
        auto const a = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
        auto const b = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
        CHECK(a->parameterValues<double>() == std::vector<double>{-10., -10.});
        CHECK(b->parameterValues<double>() == std::vector<double>{-10., -10.});
    }
}

/******************************************************************************/
// Neither the setup file (when the setup fails after writing it) nor the archive's input file (when
// --archive fails) stays behind: both live in a run directory that is removed.
TEST_CASE(
    "GExternalEvaluatorIndividual leaves no files behind when the setup or the archive fails",
    "[geneva][individuals][external]"
) {
    GScratchDirectory const scratch("gem-external-leftovers");

    SECTION("setup") {
        GEvaluatorScript s;
        s.setup = "echo '{ not json' > \"$out\"";
        auto const config = writeConfig(scratch.path(), writeEvaluator(scratch.path(), s));
        auto const before = scratch.entries();

        Individuals::GExternalEvaluatorIndividualFactory factory(config);
        CHECK_THROWS(factory.get_as<Individuals::GExternalEvaluatorIndividual>());
        CHECK(scratch.entries() == before);
    }

    SECTION("archive") {
        GEvaluatorScript s;
        s.archive = "exit 1";
        auto const config = writeConfig(scratch.path(), writeEvaluator(scratch.path(), s));

        Individuals::GExternalEvaluatorIndividualFactory factory(config);
        auto const ind = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
        std::vector<std::unique_ptr<Individuals::GExternalEvaluatorIndividual>> archive;
        archive.push_back(std::make_unique<Individuals::GExternalEvaluatorIndividual>(*ind));

        auto const before = scratch.entries();
        CHECK_THROWS_WITH(
            Individuals::GExternalEvaluatorIndividual::archive(archive),
            ContainsSubstring("The external program ") &&
                ContainsSubstring(" in its --archive step.")
        );
        CHECK(scratch.entries() == before);
    }
}

/******************************************************************************/
// The setup document names a variable's type "double", as the parameter document does; the name of a
// class that no longer exists is refused with the word to write instead
TEST_CASE(
    "GExternalEvaluatorIndividual reads variables of type double and refuses the old type word",
    "[geneva][individuals][external]"
) {
    GScratchDirectory const scratch("gem-external-type-word");

    SECTION("double") {
        auto const config =
            writeConfig(scratch.path(), writeEvaluator(scratch.path(), GEvaluatorScript{}));
        Individuals::GExternalEvaluatorIndividualFactory factory(config);
        auto const ind = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
        CHECK(ind->parameterValues<double>().size() == 2);
    }

    SECTION("the old word") {
        GEvaluatorScript s;
        s.var_type = "GConstrainedDoubleObject";
        auto const config = writeConfig(scratch.path(), writeEvaluator(scratch.path(), s));
        Individuals::GExternalEvaluatorIndividualFactory factory(config);
        CHECK_THROWS_WITH(
            factory.get_as<Individuals::GExternalEvaluatorIndividual>(),
            Catch::Matchers::ContainsSubstring(R"(write "double")")
        );
    }
}

/******************************************************************************/
// A failing --finalize is reported, and the program goes on; it does not end the whole process from
// the factory's destructor.
TEST_CASE(
    "GExternalEvaluatorIndividual reports a failing finalize step and goes on",
    "[geneva][individuals][external]"
) {
    GScratchDirectory const scratch("gem-external-finalize");
    auto const marker = scratch.path() / "finalized";
    GEvaluatorScript s;
    s.finalize = "touch " + marker.string() + "\nexit 1";
    auto const config = writeConfig(scratch.path(), writeEvaluator(scratch.path(), s));

    {
        Individuals::GExternalEvaluatorIndividualFactory factory(config);
        (void)factory.get_as<Individuals::GExternalEvaluatorIndividual>();
    } // the destructor runs --finalize

    // Still here: the failure was reported, in the error log of the working directory
    CHECK(Fs::exists(marker));
    std::ifstream log(scratch.path() / "GEM-EXCEPTION.log");
    std::string const text{std::istreambuf_iterator<char>(log), std::istreambuf_iterator<char>()};
    CHECK_THAT(text, ContainsSubstring("--finalize"));
}

/******************************************************************************/
// A setup whose nVars and vars disagree is refused, not truncated silently.
TEST_CASE(
    "GExternalEvaluatorIndividual refuses a setup whose number of variables disagrees",
    "[geneva][individuals][external]"
) {
    GScratchDirectory const scratch("gem-external-nvars");
    GEvaluatorScript s;
    s.n_vars_declared = 3;
    s.n_vars_listed = 4;
    auto const config = writeConfig(scratch.path(), writeEvaluator(scratch.path(), s));

    Individuals::GExternalEvaluatorIndividualFactory factory(config);
    std::string error;
    try {
        (void)factory.get_as<Individuals::GExternalEvaluatorIndividual>();
    }
    catch(std::exception const &e) {
        error = e.what();
    }
    CHECK_THAT(error, ContainsSubstring("nVars 3"));
    CHECK_THAT(error, ContainsSubstring("4 variables"));
}

/******************************************************************************/
// A setup document that lacks an entry is refused with the reason the JSON reader gave, not as
// "Caught unknown exception!".
TEST_CASE(
    "GExternalEvaluatorIndividual names the reason when its setup cannot be read",
    "[geneva][individuals][external]"
) {
    GScratchDirectory const scratch("gem-external-setup-reason");
    GEvaluatorScript s;
    s.setup = R"(echo '{"dataType":"setup_data","n_individuals":1}' > "$out")"; // no run_id
    auto const config = writeConfig(scratch.path(), writeEvaluator(scratch.path(), s));

    Individuals::GExternalEvaluatorIndividualFactory factory(config);
    std::string error;
    try {
        (void)factory.get_as<Individuals::GExternalEvaluatorIndividual>();
    }
    catch(std::exception const &e) {
        error = e.what();
    }
    CHECK_THAT(error, ContainsSubstring("The setup of the external evaluator cannot be read: "));
    CHECK_THAT(error, ContainsSubstring("out of range")); // what boost::json says of a missing key
}

/******************************************************************************/
// A missing result names the command and the program's output; a failed program's error holds an
// excerpt of its output, not all of it; a signal is reported as a signal, not as an error code.
TEST_CASE(
    "GExternalEvaluatorIndividual says how the program failed",
    "[geneva][individuals][external]"
) {
    GScratchDirectory const scratch("gem-external-messages");

    SECTION("no result after exit 0") {
        GEvaluatorScript s;
        s.evaluate = "echo 'the last words of the program'\nexit 0";
        Individuals::GExternalEvaluatorIndividualFactory factory(
            writeConfig(scratch.path(), writeEvaluator(scratch.path(), s))
        );
        auto ind = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
        std::string const error = processingError(*ind);
        CHECK_THAT(error, ContainsSubstring("--evaluate"));
        CHECK_THAT(error, ContainsSubstring("the last words of the program"));
    }

    SECTION("a long output") {
        GEvaluatorScript s;
        s.evaluate = "seq 100000\nexit 1";
        Individuals::GExternalEvaluatorIndividualFactory factory(
            writeConfig(scratch.path(), writeEvaluator(scratch.path(), s))
        );
        auto ind = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
        std::string const error = processingError(*ind);
        CHECK_THAT(error, ContainsSubstring("100000"));
        CHECK(error.size() < 10000);
    }

    SECTION("a signal") {
        GEvaluatorScript s;
        s.evaluate = "kill -KILL $$";
        Individuals::GExternalEvaluatorIndividualFactory factory(
            writeConfig(scratch.path(), writeEvaluator(scratch.path(), s))
        );
        auto ind = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
        CHECK_THAT(processingError(*ind), ContainsSubstring("signal 9"));
    }
}

/******************************************************************************/
// Each evaluation exchanges its files in a run directory of its own in the working directory, so
// evaluations of other objects, processes or hosts that share the working directory never meet the
// same files; the program itself runs in the caller's working directory. The directories stay only
// when remove_exec_temporaries is false.
TEST_CASE(
    "GExternalEvaluatorIndividual exchanges the files of each evaluation in a run directory",
    "[geneva][individuals][external]"
) {
    GScratchDirectory const scratch("gem-external-run-directory");
    auto const cwd_file = scratch.path() / "cwd";
    GEvaluatorScript s;
    s.evaluate = "pwd > " + cwd_file.string() + "\n" + "cat > \"$out\" <<EOF\n" +
                 R"({"n_individuals":1,"individuals":[{"isValid":true,"n_results":1,)" +
                 R"("results":[{"rawResult":1.5}]}]})" + "\nEOF";
    auto const program = writeEvaluator(scratch.path(), s);

    SECTION("kept") {
        Individuals::GExternalEvaluatorIndividualFactory factory(writeConfig(
            scratch.path(),
            program,
            R"("parameter_file": { "value": "params" }, "remove_exec_temporaries": { "value": false })"
        ));
        auto ind = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
        ind->setRunId("run-7");
        auto const before = scratch.entries();
        for(int i = 0; i < 2; ++i) {
            ind->mark_as_due_for_processing();
            REQUIRE_NOTHROW(ind->process());
        }

        std::vector<Fs::path> runs;
        for(auto const &name : scratch.entries()) {
            if(not before.contains(name) and name != "cwd") {
                runs.push_back(scratch.path() / name);
            }
        }
        REQUIRE(runs.size() == 2);
        for(auto const &run : runs) {
            CHECK(Fs::is_directory(run));
            CHECK(Fs::exists(run / "params.json"));
            CHECK(Fs::exists(run / "result.json"));
        }

        // The parameter document is that of a batch of one: the run id and the candidate's values
        std::ifstream params_in(runs.front() / "params.json");
        std::string const params_text(
            (std::istreambuf_iterator<char>(params_in)),
            std::istreambuf_iterator<char>()
        );
        auto const params = Gem::Common::parseJsonString(params_text, "params.json").as_object();
        CHECK(params.at("run_id").as_string() == "run-7");
        CHECK(params.at("n_individuals").to_number<std::size_t>() == 1);
        auto const &vars = params.at("individuals").as_array().at(0).at("vars").as_array();
        std::vector<double> values;
        for(auto const &var : vars) {
            values.push_back(var.at("value").to_number<double>());
        }
        CHECK(values == ind->parameterValues<double>());

        std::ifstream cwd_in(cwd_file);
        std::string cwd;
        std::getline(cwd_in, cwd);
        CHECK(Fs::equivalent(cwd, scratch.path()));
    }

    SECTION("removed") {
        Individuals::GExternalEvaluatorIndividualFactory factory(
            writeConfig(scratch.path(), program)
        );
        auto ind = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
        auto before = scratch.entries();
        REQUIRE_NOTHROW(ind->process());
        before.insert("cwd");
        CHECK(scratch.entries() == before);
    }
}

/******************************************************************************/
// The tests of what only a problem class can get wrong (geneva/testing/GIndividualTests.hpp), with
// individuals of the factory and the script that stands in for the external program
TEST_CASE(
    "checkIndividual — GExternalEvaluatorIndividual",
    "[geneva][individuals][external][individual-kit]"
) {
    GScratchDirectory const scratch("gem-external-kit");
    auto const config =
        writeConfig(scratch.path(), writeEvaluator(scratch.path(), GEvaluatorScript{}));
    Individuals::GExternalEvaluatorIndividualFactory factory(config);
    Gem::Geneva::Testing::checkIndividual<Individuals::GExternalEvaluatorIndividual>(
        {.n_random_inits = 10, .make_individual = [&] {
             return factory.get_as<Individuals::GExternalEvaluatorIndividual>();
         }}
    );
}

/******************************************************************************/
// What a user reads when the program, its setup document or its results do not fit: each message
// names the step, the document or the number that is wrong.
namespace {

/** @brief The text of the refusal when the factory builds an individual from the script @p s */
std::string setupRefusal(GScratchDirectory const &scratch, GEvaluatorScript const &s) {
    Individuals::GExternalEvaluatorIndividualFactory factory(
        writeConfig(scratch.path(), writeEvaluator(scratch.path(), s))
    );
    try {
        (void)factory.get_as<Individuals::GExternalEvaluatorIndividual>();
    }
    catch(std::exception const &e) {
        return e.what();
    }
    return {};
}

/** @brief A script whose --setup step writes the document @p document */
GEvaluatorScript setupWriting(std::string const &document) {
    GEvaluatorScript s;
    s.setup = "cat > \"$out\" <<'EOF'\n" + document + "\nEOF";
    return s;
}

/** @brief A script whose --evaluate step writes the document @p document */
GEvaluatorScript resultWriting(std::string const &document) {
    GEvaluatorScript s;
    s.evaluate = "cat > \"$out\" <<'EOF'\n" + document + "\nEOF";
    return s;
}

/** @brief The message of processing an individual of the script @p s */
std::string resultRefusal(GScratchDirectory const &scratch, GEvaluatorScript const &s) {
    Individuals::GExternalEvaluatorIndividualFactory factory(
        writeConfig(scratch.path(), writeEvaluator(scratch.path(), s))
    );
    auto ind = factory.get_as<Individuals::GExternalEvaluatorIndividual>();
    return processingError(*ind);
}

/** @brief A setup document of one individual with the variables @p vars (a JSON array text) */
std::string
setupDocument(std::string const &vars, std::size_t n_vars, std::size_t n_individuals = 1) {
    return R"({"dataType":"setup_data","run_id":"0","n_individuals":)" +
           std::to_string(n_individuals) + R"(,"individuals":[{"type":"GGenome","nVars":)" +
           std::to_string(n_vars) + R"(,"n_results":1,"nBounds":0,"vars":)" + vars + "}]}";
}

/** @brief One variable of a setup document, with the start flag @p init_random */
std::string variable(std::string const &init_random) {
    return R"({"name":"x","type":"double","values":[0],"lowerBoundary":-10,"upperBoundary":10,)"
           R"("initRandom":)" +
           init_random + "}";
}

} // namespace

TEST_CASE(
    "GExternalEvaluatorIndividual names the program or step or document or number that is wrong",
    "[geneva][individuals][external][usermistake]"
) {
    GScratchDirectory const scratch("gem-external-refusals");

    SECTION("a program name that is empty or names no program") {
        for(auto const &[name, text] :
            {std::pair{std::string(), std::string("Program name was empty")},
             std::pair{
                 (scratch.path() / "no-such-program").string(),
                 std::string("does not seem to exist")
             }}) {
            Individuals::GExternalEvaluatorIndividualFactory factory(
                writeConfig(scratch.path(), name)
            );
            CHECK_THROWS_WITH(
                factory.get_as<Individuals::GExternalEvaluatorIndividual>(),
                ContainsSubstring(text)
            );
        }
    }

    SECTION("the parameter file name and the number of results of an individual") {
        auto const ind = Individuals::GExternalEvaluatorIndividualFactory(
                             writeConfig(scratch.path(), writeEvaluator(scratch.path(), {}))
        )
                             .get_as<Individuals::GExternalEvaluatorIndividual>();
        CHECK_THROWS_WITH(
            ind->setExchangeBaseName(""),
            ContainsSubstring("Invalid file name \"\"")
        );
        CHECK_THROWS_WITH(
            ind->setExchangeBaseName("empty"),
            ContainsSubstring("Invalid file name \"empty\"")
        );
        CHECK_THROWS_WITH(
            ind->setNExpectedResults(0),
            ContainsSubstring("Got invalid number of expected results: 0")
        );
    }

    SECTION("a step that fails") {
        GEvaluatorScript init;
        init.init = "exit 3";
        auto const init_error = setupRefusal(scratch, init);
        CHECK_THAT(init_error, ContainsSubstring("The external program "));
        CHECK_THAT(init_error, ContainsSubstring(" in its --init step."));

        GEvaluatorScript setup;
        setup.setup = "exit 4";
        CHECK_THAT(setupRefusal(scratch, setup), ContainsSubstring(" in its --setup step."));

        GEvaluatorScript none;
        none.setup = "exit 0";
        CHECK_THAT(
            setupRefusal(scratch, none),
            ContainsSubstring("exited with 0 but wrote no setup file")
        );
    }

    SECTION("a setup document that is no object or asks for something that cannot be") {
        CHECK_THAT(
            setupRefusal(scratch, setupWriting("[1]")),
            ContainsSubstring("Setup document is empty or not a JSON object")
        );
        CHECK_THAT(
            setupRefusal(scratch, setupWriting(setupDocument("[" + variable("true") + "]", 1, 2))),
            ContainsSubstring("Received invalid number of setup-individuals: 2")
        );
        CHECK_THAT(
            setupRefusal(scratch, setupWriting(setupDocument("[]", 0))),
            ContainsSubstring("No variables were specified")
        );
        CHECK_THAT(
            setupRefusal(
                scratch,
                setupWriting(
                    setupDocument("[" + variable("true") + "," + variable("false") + "]", 2)
                )
            ),
            ContainsSubstring("The setup asks for a random start of 1 of its 2 variables") &&
                ContainsSubstring("only all or none are supported")
        );
    }

    SECTION("a result document that does not fit") {
        CHECK_THAT(
            resultRefusal(scratch, resultWriting(R"({"n_individuals":2,"individuals":[]})")),
            ContainsSubstring("The result document has 2 individuals (0 entries), the batch 1")
        );
        CHECK_THAT(
            resultRefusal(
                scratch,
                resultWriting(
                    R"({"n_individuals":1,"individuals":[{"isValid":true,"n_results":3,"results":[]}]})"
                )
            ),
            ContainsSubstring("Individual 0 of the result document has 3 results") &&
                ContainsSubstring("expected 1")
        );
        CHECK_THAT(
            resultRefusal(scratch, resultWriting(R"({"n_individuals":1})")),
            ContainsSubstring("The result document of the external program is malformed: ")
        );
        CHECK_THAT(
            resultRefusal(
                scratch,
                resultWriting(R"({"n_individuals":1,"individuals":[{"isValid":false}]})")
            ),
            ContainsSubstring("marked the candidate as invalid")
        );
        GEvaluatorScript none;
        none.evaluate = "exit 0";
        CHECK_THAT(
            resultRefusal(scratch, none),
            ContainsSubstring("exited with 0 but wrote no result file")
        );
    }
}
