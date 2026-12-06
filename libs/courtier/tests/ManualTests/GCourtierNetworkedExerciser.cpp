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
 * Standalone, multi-PROCESS exerciser for the courtier websocket consumer. Unlike the in-process
 * loopback unit tests, this runs the server and the clients as separate OS processes (typically
 * launched together by startLocalJobs.sh), so it validates the real cross-process behaviour.
 *
 *   server : GCourtierNetworkedExerciser [-c websocket] [--websocket_port P] [--n_work_items N] [--fault_every K]
 *   client : GCourtierNetworkedExerciser  --client [-c websocket] [--websocket_ip HOST] [--websocket_port P]
 *
 * The server submits a batch through the courtier span+policy executor and prints OK/FAIL plus the
 * processed count; with --fault_every K, every K-th item throws and the clone-on-partial-return
 * policy is used (so every slot must still end up processed).
 */

#include <cstddef>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "common/GCommandLineParser.hpp"
#include "common/GFatalReport.hpp"
#include "common/GParserBuilder.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/consumers/GWebsocketConsumerT.hpp"
#include "courtier/transport/GWebsocketTransportT.hpp"

using Gem::Courtier::FaultMode;
using Gem::Courtier::GFaultyContainer;
namespace Courtier = Gem::Courtier;
namespace Consumers = Gem::Courtier::Consumers;

namespace {

constexpr auto BIN = Gem::Common::SerializationMode::BINARY;

int runServer(unsigned short port, std::size_t n, std::size_t fault_every) {
    const auto consumer = std::make_shared<Courtier::GWebsocketConsumerT<GFaultyContainer>>(
        Courtier::GWebsocketConsumerConfig{.port = port, .serialization_mode = BIN}
    );
    consumer->startServer();
    port = consumer->port();
    std::cout << "[server] courtier websocket consumer listening on port " << port
              << "; submitting " << n << " items (faultEvery=" << fault_every << ")\n"
              << std::flush;

    std::vector<std::unique_ptr<GFaultyContainer>> items;
    items.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        const bool faulty = fault_every > 0 && (i % fault_every == 0);
        items.push_back(
            std::make_unique<GFaultyContainer>(
                i,
                faulty ? FaultMode::THROW_PROCESSING : FaultMode::NONE
            )
        );
    }

    const auto policy = fault_every > 0 ? Courtier::GSubmissionPolicy::clone_on_partial_return()
                                        : Courtier::GSubmissionPolicy::full_success_or_fatal();

    consumer->processBatch(
        std::span<std::unique_ptr<GFaultyContainer>>(items.data(), items.size()),
        policy
    );
    consumer->stopServer();

    std::size_t processed = 0;
    for(const auto &it : items) {
        if(it && it->is_processed()) {
            ++processed;
        }
    }

    if(processed == n) {
        std::cout << "[server] OK: " << processed << "/" << n << " items processed\n" << std::flush;
        return 0;
    }
    std::cout << "[server] FAIL: only " << processed << "/" << n << " items processed\n"
              << std::flush;
    return 1;
}

int runClient(const std::string &ip, unsigned short port) {
    std::cout << "[client] connecting to " << ip << ":" << port << " (websocket)\n" << std::flush;
    const auto client = std::make_shared<Consumers::GWebsocketClientT<GFaultyContainer>>(
        Courtier::GWebsocketConsumerConfig{.ip = ip, .port = port, .serialization_mode = BIN}
    );
    client->run();
    return 0;
}

} /* anonymous namespace */

int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    std::string consumer;
    bool is_client = false;
    std::string websocket_ip;
    unsigned short websocket_port = 0;
    std::size_t n = 0;
    std::size_t fault_every = 0;

    // Use Geneva's own command-line parser. The option names (--consumer, --websocket_*) match what
    // real Geneva programs expose, so this exerciser is drop-in with startLocalJobs.sh.
    Gem::Common::GParserBuilder gpb;
    gpb.registerCLParameter(
        "consumer,c",
        consumer,
        std::string("websocket"),
        "the consumer to exercise: websocket (the websocket consumer)"
    );
    gpb.registerCLParameter(
        "client",
        is_client,
        false,
        "run as a client (default: server)",
        Gem::Common::GCL_IMPLICIT_ALLOWED,
        true
    );
    gpb.registerCLParameter(
        "websocket_ip",
        websocket_ip,
        std::string("127.0.0.1"),
        "server ip/host the websocket client connects to"
    );
    gpb.registerCLParameter(
        "websocket_port",
        websocket_port,
        static_cast<unsigned short>(10000),
        "the websocket server's TCP port"
    );
    gpb.registerCLParameter("n_work_items", n, 200uz, "number of work items the server submits");
    gpb.registerCLParameter(
        "fault_every",
        fault_every,
        0uz,
        "every K-th item throws (0 = none); switches to clone-on-partial-return"
    );

    if(gpb.parseCommandLine(argc, argv) == Gem::Common::GCL_HELP_REQUESTED) {
        return 0;
    }

    if(consumer != "websocket") {
        std::cerr << "Unknown consumer \"" << consumer
                  << "\"; the consumer that exists is: websocket\n";
        return 1;
    }

    if(is_client) {
        return runClient(websocket_ip, websocket_port);
    }
    return runServer(websocket_port, n, fault_every);
}
