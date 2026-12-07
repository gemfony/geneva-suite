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
 * Multi-process exerciser for the courtier MPI consumer with LARGE work items, to cover the path
 * of messages above 20 KB. Each work item carries thousands of doubles, so its serialized wire
 * message far exceeds 20 KB; the consumer must deliver it both ways (master -> worker -> master),
 * with receives sized dynamically via MPI_Iprobe + MPI_Get_count.
 *
 * Like GCourtierMpiExerciser, MPI fixes the rank layout at launch, so this is launched by CTest via
 * `mpirun -np N`: rank 0 is the submitter (its consumer serves work and drives the batch), every
 * other rank a client (GMPIConsumerWorkerNodeT). The master prints OK / FAIL and returns 0 only
 * when every (large) item made the full round-trip AND a single item genuinely serializes to more
 * than 20 KB (so the test is proven to exercise the large-message path).
 */

#include "common/GGlobalDefines.hpp"
#include "weft/GBinaryArchive.hpp" // Gem::Weft::GBinary[IO]Archive

#include <cstddef>
#include <memory>
#include <print>
#include <span>
#include <sstream>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "courtier/GCourtierEnums.hpp" // ProcessRole
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/consumers/GMPIConsumerT.hpp"
#include "courtier/mpi/GMPIEnvironment.hpp"

namespace Courtier = Gem::Courtier;
using Gem::Courtier::GRandomNumberContainer;

namespace {

// 20 KB: a payload above it needs the dynamically-sized receive path; a fixed-size receive buffer
// of this size would refuse it.
constexpr std::size_t FIXED_RECEIVE_BYTES = 1024UZ * 20UZ;

// Each item holds this many doubles. At ~8 bytes per double in a binary archive this is ~40 KB --
// comfortably above FIXED_RECEIVE_BYTES even before the command-container / archive overhead.
constexpr std::size_t DOUBLES_PER_ITEM = 5000;

// A small number of items keeps the test quick while still spreading work across the worker ranks.
constexpr std::size_t N_ITEMS = 8;

/** @brief Serialized size (binary) of one work item, used to prove the payload exceeds 20 KB. */
std::size_t serializedSizeOfOneItem() {
    GRandomNumberContainer probe(DOUBLES_PER_ITEM);
    Gem::Weft::GBinaryOArchive oa;
    oa &Gem::Weft::makeNvp("item", probe);
    return oa.str().size();
}

} // namespace

int main(int argc, char **argv) {
    // Declared before the consumer and the client, so that it outlives them; it finalizes MPI at
    // the end of main.
    const auto environment = std::make_shared<Courtier::Consumers::GMPIEnvironment>(&argc, &argv);

    // A client serves the master until the master announces the end of the run.
    if(environment->role() == Courtier::ProcessRole::CLIENT) {
        const auto client =
            std::make_shared<Courtier::Consumers::GMPIConsumerWorkerNodeT<GRandomNumberContainer>>(
                environment,
                Courtier::Consumers::MPIConsumerConfig{}
            );
        client->run();
        return 0;
    }

    const auto consumer =
        std::make_shared<Courtier::GMPIConsumerT<GRandomNumberContainer>>(environment);

    // Confirm the payload really is larger than 20 KB, so a pass genuinely exercises the
    // large-message path (rather than silently using tiny items).
    const std::size_t item_bytes = serializedSizeOfOneItem();
    if(item_bytes <= FIXED_RECEIVE_BYTES) {
        std::println(
            "FAIL: per-item payload is only {} bytes, not above the {} bytes a fixed receive "
            "buffer would hold; "
            "the test would not exercise the large-message path",
            item_bytes,
            FIXED_RECEIVE_BYTES
        );
        consumer->startServer();
        consumer->stopServer();
        return 1;
    }

    consumer->startServer();

    std::vector<std::unique_ptr<GRandomNumberContainer>> items;
    items.reserve(N_ITEMS);
    for(std::size_t i = 0; i < N_ITEMS; ++i) {
        items.push_back(std::make_unique<GRandomNumberContainer>(DOUBLES_PER_ITEM));
    }

    consumer->processBatch(
        std::span<std::unique_ptr<GRandomNumberContainer>>(items.data(), items.size()),
        Courtier::GSubmissionPolicy::full_success_or_fatal()
    );

    consumer->stopServer();

    std::size_t processed = 0;
    for(const auto &it : items) {
        if(it && it->is_processed()) {
            ++processed;
        }
    }

    if(processed == N_ITEMS) {
        std::println(
            "OK: {}/{} large items ({} bytes each, above the {} bytes a fixed receive buffer would "
            "hold) processed over MPI ({} ranks)",
            processed,
            N_ITEMS,
            item_bytes,
            FIXED_RECEIVE_BYTES,
            environment->size()
        );
        return 0;
    }
    std::println("FAIL: only {}/{} large items processed", processed, N_ITEMS);
    return 1;
}
