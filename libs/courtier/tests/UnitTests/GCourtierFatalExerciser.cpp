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
 * Standalone exerciser for the fatal end of a consumer that cannot route a batch. It exits the
 * process via GEM_LOGEXIT (std::exit, a clean non-zero exit -- no core dump), which cannot be
 * observed in-process by Catch2, so each scenario is driven from CTest as a subprocess and asserted
 * via the process exit status (see the CMakeLists). A consumer never ends the program for an
 * evaluation that failed or did not come back: it reports it (GCourtierPolicyTests). Usage:
 *
 *   GCourtierFatalExerciser --scenario=<scenario>
 *
 * Scenarios:
 *   ok                    -- a clean batch: returns 0 (control case).
 *   fatal-oversized-batch -- a networked batch one slot larger than a correlation id can address:
 *                            must exit non-zero.
 */

#include <cstdlib>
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
#include "courtier/consumers/GNetworkedConsumerT.hpp"
#include "courtier/consumers/GStdThreadConsumerT.hpp"

using namespace Gem::Courtier;
using Gem::Courtier::GFaultyContainer;

namespace {

using item_ptr = std::unique_ptr<GFaultyContainer>;

/**
 * @brief A networked consumer without a transport, exposing dispatch_() so the size check at its
 * entry can be reached directly.
 */
class GOversizeProbe : public GNetworkedConsumerT<GFaultyContainer> {
public:
    using GNetworkedConsumerT<GFaultyContainer>::dispatch_;
};

/**
 * @brief Runs one scenario @param scenario Its name @return The exit code of a scenario that
 * returns; a fatal one ends the process before
 */
int runScenario(const std::string &scenario) {
    auto consumer = std::make_shared<GStdThreadConsumerT<GFaultyContainer>>(
        GStdThreadConsumerConfig{.n_threads = 4}
    );
    const auto work_on =
        [&consumer](std::vector<item_ptr> &batch, const GSubmissionPolicy &policy) {
            consumer->processBatch(std::span<item_ptr>(batch.data(), batch.size()), policy);
        };

    if(scenario == "ok") {
        auto batch = makeBatch(8);
        work_on(batch, GSubmissionPolicy::allValues());
        std::cout << "ok: returned normally\n";
        return 0;
    }
    if(scenario == "fatal-oversized-batch") {
        // One slot more than the slot index of a correlation id can address: the networked consumer
        // must refuse the batch rather than let two slots share an id. The span holds null slots
        // only; the size check comes before any slot is looked at.
        std::vector<item_ptr> batch(GOversizeProbe::maxBatchSize() + 1);
        GOversizeProbe probe;
        std::vector<GSlotReport> reports(batch.size());
        probe.dispatch_(
            std::span<item_ptr>(batch.data(), batch.size()),
            GSubmissionPolicy::allValues(),
            reports
        );
        std::cout << "fatal-oversized-batch: ERROR -- returned without terminating\n";
        return 0; // should be unreachable
    }

    std::cerr << "Unknown scenario: " << scenario << '\n';
    return 2;
}

} /* anonymous namespace */

int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    std::string scenario;
    Gem::Common::GParserBuilder gpb;
    gpb.registerCLParameter(
        "scenario",
        scenario,
        std::string(""),
        "which fatal path to exercise: ok | fatal-unfixable | fatal-none-fatal | fatal-none-clone"
        " | fatal-not-substitutable | fatal-oversized-batch"
    );
    if(gpb.parseCommandLine(argc, argv) == Gem::Common::GCL_HELP_REQUESTED) {
        return 0;
    }
    if(scenario.empty()) {
        std::cerr << "Error: --scenario is required "
                     "(ok | fatal-unfixable | fatal-none-fatal | fatal-none-clone | "
                     "fatal-not-substitutable | fatal-oversized-batch)\n";
        return 2;
    }

    return runScenario(scenario);
}
