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
 * Standalone exerciser for the end grace of a networked client (GPeerClientOptions::end_grace):
 * a websocket server and one client in this process, the client's evaluation still running when the
 * server announces the end of the run (stopServer()). The client waits its grace (1 s), then asks
 * its external programs to stop; an evaluation that does not end then ends the process. Run as a
 * subprocess by CTest, which checks the exit status and the output (see the CMakeLists). Usage:
 *
 *   GCourtierClientEndGraceExerciser --scenario=<scenario>
 *
 * Scenarios:
 *   function -- the evaluation is a function that never returns: after the end of the run the
 *               process ends with a plain line and exit code 0, after the grace and the time an
 *               external program is given to end (its result is not needed any more).
 *   function-lost -- as function, but as in halt-then-lost the server vanishes without the end of
 *               the run: the process ends with exit code 1, the server was lost.
 *   program  -- the evaluation runs an external program through the program backend, with its
 *               default settings, that would run a minute: the end grace's stop request ends it,
 *               and the client returns from run() (its process is not ended).
 *   halt-then-lost -- as program, but the client halts at its own time limit first (it keeps
 *               waiting for the result), and then its server vanishes without the end of the run
 *               (a relay between them cuts the connection and refuses new ones): after the
 *               reconnect limit (1 s) the run counts as over, and the grace begins.
 *   stop-default -- without a server: a program backend's evaluation with its default settings,
 *               a stop requested half a second after its start ends the program.
 *   stop-off -- the same with end_on_stop_request false: the program runs to its end (3 s).
 *   client-stop -- a client in a process of its own (stopped-client) gets a stop request (SIGUSR1)
 *               while its external program runs: the program ends, the client returns no error
 *               for it and ends, and another client evaluates the item.
 */

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <sys/types.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "GTcpRelay.hpp"
#include "common/GCommandLineParser.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GFatalReport.hpp"
#include "common/GFileExchangeRun.hpp" // exitedWithSuccess()
#include "common/GParserBuilder.hpp"
#include "common/GStopRequest.hpp"
#include "common/concurrency/GCompletionLatch.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/batch/GProgramBackendT.hpp"
#include "courtier/consumers/GWebsocketConsumerT.hpp"
#include "courtier/transport/GPeerClientT.hpp"
#include "courtier/transport/GWebsocketPeerTransport.hpp"

using Gem::Courtier::GFaultyContainer;
using namespace std::chrono_literals;

namespace {

/** @brief A websocket client of the server @p config names, with an end grace of a second */
std::shared_ptr<Gem::Courtier::Consumers::GPeerClientT<GFaultyContainer>>
makeClient(const Gem::Courtier::GWebsocketConsumerConfig &config) {
    return std::make_shared<Gem::Courtier::Consumers::GPeerClientT<GFaultyContainer>>(
        std::make_unique<Gem::Courtier::Consumers::GWebsocketConnector>(
            config.ip,
            config.port,
            Gem::Courtier::Consumers::GWebsocketPeer::GOptions{
                .name = "end grace client",
                .mode = config.serialization_mode
            }
        ),
        Gem::Courtier::Consumers::GPeerClientOptions{
            .name = "end grace client",
            .mode = config.serialization_mode,
            .reconnect_limit = std::chrono::seconds(1),
            .end_grace = std::chrono::seconds(1)
        }
    );
}

/**
 * @brief Evaluates one item with the program backend, its program a script that sleeps
 * @p seconds and writes no result
 * @param seconds How long the program sleeps
 * @param config The backend's settings (the program name is set here)
 * @return Why the evaluation failed (it always does: the program writes no result)
 */
std::string evaluateWithSleeper(int seconds, Gem::Courtier::Batch::GProgramBackendConfig config) {
    const std::filesystem::path script =
        std::filesystem::absolute("end-grace-sleeper-" + std::to_string(seconds) + ".sh");
    {
        std::ofstream out(script);
        out << "#!/bin/sh\nexec sleep " << seconds << "\n";
    }
    std::filesystem::permissions(
        script,
        std::filesystem::perms::owner_all,
        std::filesystem::perm_options::add
    );
    config.program_name = script.string();
    const std::vector<double> values{1.};
    const auto out =
        Gem::Courtier::Batch::evaluateWithProgram(config, values, 1, 1, {}, 1, "0", "input.json");
    return out.failures.front();
}

/**
 * @brief The program backend's evaluation runs while a stop is requested half a second after its
 * start; with end_on_stop_request (the default) the program is ended, without it it runs to its end
 * @param end_on_stop_request The setting of the backend
 * @return The exit code
 */
int stopScenario(bool end_on_stop_request) {
    Gem::Courtier::Batch::GProgramBackendConfig config;
    if(not end_on_stop_request) {
        config.end_on_stop_request = false;
    }
    const auto start = std::chrono::steady_clock::now();
    const std::jthread stopper([] {
        std::this_thread::sleep_for(500ms);
        Gem::Common::requestStop();
    });
    const std::string failure = evaluateWithSleeper(3, config);
    const auto took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
    std::cout << "the evaluation took " << took.count() << " s: " << failure << '\n';
    const bool ended = failure.contains("was ended by a stop request");
    if(end_on_stop_request) {
        return ended && took < 2.5s ? 0 : 1;
    }
    return not ended && took >= 3s ? 0 : 1;
}

/**
 * @brief The client of client-stop, in a process of its own (a stop request is a process's for
 * good): it evaluates with the program backend and its default settings; the parent sends it a
 * stop request (SIGUSR1) while its program runs
 * @param port The server's port
 * @return The exit code
 */
int stoppedClient(unsigned short port) {
    Gem::Common::installStopHandlers();
    {
        std::ofstream("stopped-client.pid") << ::getpid() << '\n';
    }
    const Gem::Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .port = port,
        .serialization_mode = Gem::Common::SerializationMode::BINARY,
    };
    const auto client = makeClient(config);
    client->setItemProcessor([](GFaultyContainer &item) {
        std::ofstream("stopped-client.began") << "began\n";
        const std::string failure = evaluateWithSleeper(60, {});
        if(not failure.empty()) {
            throw std::runtime_error(failure); // the item is flagged as failed
        }
        item.markAsProcessedWith({true});
    });
    client->run();
    std::cout << "the stopped client returned\n";
    return 0;
}

/**
 * @brief A server whose client gets a stop request while it evaluates: the client returns no
 * error for the evaluation its program ended, it ends, and another client evaluates the item
 * @param self This program
 * @return The exit code
 */
int clientStop(const std::filesystem::path &self) {
    for(const char *file : {"stopped-client.pid", "stopped-client.began"}) {
        std::filesystem::remove(file);
    }
    Gem::Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = Gem::Common::SerializationMode::BINARY,
        .n_threads = 2,
    };
    auto consumer = std::make_shared<Gem::Courtier::GWebsocketConsumerT<GFaultyContainer>>(config);
    consumer->startServer();
    config.port = consumer->port();

    std::vector<std::unique_ptr<GFaultyContainer>> items;
    items.push_back(std::make_unique<GFaultyContainer>(0));
    Gem::Courtier::GBatchOutcome outcome;
    std::jthread batch([&consumer, &items, &outcome] {
        outcome = consumer->processBatch(
            std::span(items.data(), items.size()),
            Gem::Courtier::waitForAll()
        );
    });
    Gem::Common::GProgramResult child_end;
    std::jthread child([&self, &config, &child_end] {
        child_end = Gem::Common::runExternalCommand(
            self,
            {"--scenario=stopped-client", "--port=" + std::to_string(config.port)},
            {},
            Gem::Common::GProgramLimits{.time_limit = std::chrono::seconds(40)}
        );
    });
    const auto give_up_at = std::chrono::steady_clock::now() + 30s;
    while(not std::filesystem::exists("stopped-client.began") &&
          std::chrono::steady_clock::now() < give_up_at) {
        std::this_thread::sleep_for(50ms);
    }
    pid_t pid = 0;
    std::ifstream("stopped-client.pid") >> pid;
    if(pid <= 0 || not std::filesystem::exists("stopped-client.began")) {
        std::cout << "FAIL: the client did not begin its evaluation\n";
        consumer->stopServer();
        return 1;
    }
    ::kill(pid, SIGUSR1); // a batch system's warning
    child.join();
    const bool child_ended = Gem::Common::exitedWithSuccess(child_end);
    std::cout << "the stopped client " << (child_ended ? "ended" : "did not end by itself") << '\n';

    // Another client evaluates the item the stopped one left
    const auto other = makeClient(config);
    other->setItemProcessor([](GFaultyContainer &item) { item.markAsProcessedWith({true}); });
    std::jthread other_thread([other] { other->run(); });
    batch.join();
    consumer->stopServer();
    other_thread.join();
    const bool no_error = outcome.slots.size() == 1 &&
                          outcome.slots[0].state == Gem::Courtier::SlotState::EVALUATED &&
                          outcome.slots[0].attempts.empty();
    std::cout << (no_error ? "no error reached the server; another client evaluated the item"
                           : "FAIL: an error of the stopped evaluation reached the server")
              << '\n';
    return child_ended && no_error ? 0 : 1;
}

} // namespace

// NOLINTNEXTLINE(readability-function-size): one scenario, step by step: server, client, end, wait
int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    std::string scenario;
    Gem::Common::GParserBuilder gpb;
    gpb.registerCLParameter("scenario", scenario, std::string(""), "function | program | ...");
    unsigned short port = 0;
    gpb.registerCLParameter("port", port, static_cast<unsigned short>(0), "stopped-client: port");
    if(gpb.parseCommandLine(argc, argv) == Gem::Common::GCL_HELP_REQUESTED) {
        return 0;
    }
    if(scenario == "client-stop") {
        return clientStop(std::filesystem::absolute(argv[0]));
    }
    if(scenario == "stopped-client") {
        return stoppedClient(port);
    }
    if(scenario == "stop-default" || scenario == "stop-off") {
        return stopScenario(scenario == "stop-default");
    }
    const bool function = scenario == "function" || scenario == "function-lost";
    const bool lost = scenario == "halt-then-lost" || scenario == "function-lost";
    if(not function && scenario != "program" && not lost) {
        std::cerr << "Unknown scenario: " << scenario << '\n';
        return 2;
    }

    Gem::Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = Gem::Common::SerializationMode::BINARY,
        .n_threads = 2,
    };
    auto consumer = std::make_shared<Gem::Courtier::GWebsocketConsumerT<GFaultyContainer>>(config);
    consumer->startServer();
    // The client reaches the server through a relay that can cut the connection
    Gem::Courtier::Tests::GTcpRelay relay(consumer->port());
    config.port = relay.port();

    const auto client = makeClient(config);
    if(lost) {
        client->setMaxTime(std::chrono::milliseconds(500)); // halts while it evaluates
    }
    const auto arrived = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    client->setItemProcessor([arrived, function](GFaultyContainer &item) {
        arrived->count_down();
        if(function) {
            while(true) { // a function in the process that cannot be stopped
                std::this_thread::sleep_for(1s);
            }
        }
        // The program backend's evaluation, with its default settings: a stop request ends it
        std::cout << "the evaluation: " << evaluateWithSleeper(60, {}) << '\n';
        item.markAsProcessedWith({true});
    });
    std::jthread client_thread([client] { client->run(); });

    std::vector<std::unique_ptr<GFaultyContainer>> items;
    items.push_back(std::make_unique<GFaultyContainer>(0));
    std::jthread batch([&consumer, &items] {
        consumer->processBatch(std::span(items.data(), items.size()), Gem::Courtier::waitForAll());
    });
    if(not arrived->wait_for(30s)) {
        std::cerr << "FAIL: the evaluation did not begin\n";
        return 1;
    }
    if(lost) {
        std::this_thread::sleep_for(3s); // the client has halted and keeps waiting
        relay.setAccepting(false);
        relay.cutAll(); // the server is gone, without the end of the run
    }
    const auto ended_at = std::chrono::steady_clock::now();
    if(lost) {
        client_thread.join(); // after the reconnect limit and the grace: run() returns
    }
    consumer->stopServer(); // the end of the run: the batch returns, the clients are told
    batch.join();
    if(client_thread.joinable()) {
        client_thread.join(); // the program scenario: run() returns after the grace
    }
    const auto took = std::chrono::duration<double>(std::chrono::steady_clock::now() - ended_at);
    std::cout << "the client returned after " << took.count() << " s\n";
    return took < 10s ? 0 : 1; // the grace and the end of the program, not the second stage
}
