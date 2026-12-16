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
 *   function -- the evaluation is a function that never returns: the process ends with a message,
 *               after the grace and the time an external program is given to end.
 *   program  -- the evaluation runs an external program that would run a minute, ended by a stop
 *               request: the program ends after the grace, and the client returns from run().
 *   halt-then-lost -- as program, but the client halts at its own time limit first (it keeps
 *               waiting for the result), and then its server vanishes without the end of the run
 *               (a relay between them cuts the connection and refuses new ones): after the
 *               reconnect limit (1 s) the run counts as over, and the grace begins.
 */

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "GTcpRelay.hpp"
#include "common/GCommandLineParser.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GFatalReport.hpp"
#include "common/GParserBuilder.hpp"
#include "common/concurrency/GCompletionLatch.hpp"
#include "courtier/GSubmissionPolicy.hpp"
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

} // namespace

// NOLINTNEXTLINE(readability-function-size): one scenario, step by step: server, client, end, wait
int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    std::string scenario;
    Gem::Common::GParserBuilder gpb;
    gpb.registerCLParameter("scenario", scenario, std::string(""), "function | program");
    if(gpb.parseCommandLine(argc, argv) == Gem::Common::GCL_HELP_REQUESTED) {
        return 0;
    }
    if(scenario != "function" && scenario != "program" && scenario != "halt-then-lost") {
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
    if(scenario == "halt-then-lost") {
        client->setMaxTime(std::chrono::milliseconds(500)); // halts while it evaluates
    }
    const auto arrived = std::make_shared<Gem::Common::Concurrency::GCompletionLatch>(1);
    client->setItemProcessor([arrived, scenario](GFaultyContainer &item) {
        arrived->count_down();
        if(scenario == "function") {
            while(true) { // a function in the process that cannot be stopped
                std::this_thread::sleep_for(1s);
            }
        }
        const auto run = Gem::Common::runExternalCommand(
            "sh",
            {"-c", "exec sleep 60"},
            {},
            Gem::Common::GProgramLimits{.end_on_stop_request = true}
        );
        std::cout << "the program " << Gem::Common::howItEnded(run, std::chrono::seconds(0))
                  << '\n';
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
    if(scenario == "halt-then-lost") {
        std::this_thread::sleep_for(3s); // the client has halted and keeps waiting
        relay.setAccepting(false);
        relay.cutAll(); // the server is gone, without the end of the run
    }
    const auto ended_at = std::chrono::steady_clock::now();
    if(scenario == "halt-then-lost") {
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
