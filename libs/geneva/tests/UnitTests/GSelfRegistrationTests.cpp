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
 * A problem class registers itself for checkpoints and the network: GGenomeT registers it under its
 * class_name, so the class needs no registration line. A class that is not registered is named at
 * the start of a run, with the line that is missing.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <typeindex>
#include <typeinfo>
#include <vector>

#include "common/GCommonEnums.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GCommandContainerT.hpp"
#include "courtier/GConsumerRegistry.hpp"
#include "courtier/consumers/GWebsocketConsumerT.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "weft/GPolymorphicRegistryT.hpp"

namespace Fs = std::filesystem;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
namespace Genome = Gem::Geneva::Genome;
using Gem::Common::SerializationMode;
using Gem::Geneva::Genome::GGenome;
using Gem::Geneva::Genome::GGenomeBuilder;
using Gem::Geneva::Genome::GGenomeT;

namespace Gem::Tests::SelfRegistration {

/******************************************************************************/
/** @brief A problem written as the quick start writes it: no registration line */
class GSelfRegisteredProblem final : public GGenomeT<GSelfRegisteredProblem> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GSelfRegisteredProblem";

    /** @brief Two doubles in [-5, 5), both starting at 4 */
    GSelfRegisteredProblem() {
        GGenomeBuilder builder;
        builder.add<double>(2, Genome::Bounds{-5., 5.}).init(4.);
        this->setGenome(builder.build());
    }

protected:
    /** @brief (x - 1)^2 + (y + 2)^2 @return The single criterion */
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const [x, y] = this->parameterValues<double, 2>();
        return {(x - 1.) * (x - 1.) + (y + 2.) * (y + 2.)};
    }
};

/** @brief A problem that bypasses GGenomeT and has no registration line */
class GUnregisteredProblem final
  : public Gem::Common::GReflectiveInterfaceT<GUnregisteredProblem, GGenome> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief No members of its own @return An empty tuple */
    template <typename self_type>
    auto localMembers_(this self_type & /* self */) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GUnregisteredProblem";

    /** @brief One double in [-1, 1] */
    GUnregisteredProblem() {
        GGenomeBuilder builder;
        builder.add<double>(1, Genome::Bounds{-1., 1.}).init(0.5);
        this->setGenome(builder.build());
    }

protected:
    /** @brief @return The parameter */
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {this->parameterValues<double, 1>()[0]};
    }
};

} /* namespace Gem::Tests::SelfRegistration */

namespace {

using Gem::Tests::SelfRegistration::GSelfRegisteredProblem;
using Gem::Tests::SelfRegistration::GUnregisteredProblem;
using registry = Gem::Weft::GPolymorphicRegistryT<GGenome>;

/** @brief The parameters of every individual of an algorithm, sorted @param alg The algorithm @return They */
std::vector<std::vector<double>> sortedParameters(OA::GEvolutionaryAlgorithm const &alg) {
    std::vector<std::vector<double>> result;
    for(auto const &ind : alg) {
        result.push_back(ind->parameterValues<double>());
    }
    std::ranges::sort(result);
    return result;
}

} // namespace

/******************************************************************************/
TEST_CASE("A GGenomeT class with a class_name registers itself under it", "[selfreg]") {
    static_assert(
        Gem::Weft::Detail::macroTag<GSelfRegisteredProblem>("ignored") == "GSelfRegisteredProblem"
    );

    CHECK(registry::registered(std::type_index(typeid(GSelfRegisteredProblem))));
    CHECK(registry::tagOf(GSelfRegisteredProblem{}) == "GSelfRegisteredProblem");
    CHECK_FALSE(registry::registered(std::type_index(typeid(GUnregisteredProblem))));
}

/******************************************************************************/
TEST_CASE("A self-registered class survives a checkpoint", "[selfreg][checkpoint]") {
    Fs::path const cp_dir = Gem::Common::Testing::processScratchPath("geneva-selfreg-test");
    const Gem::Common::GScopeExitT remove_cp_dir([&cp_dir] {
        std::error_code ignored;
        Fs::remove_all(cp_dir, ignored);
    });
    OA::GEvolutionaryAlgorithm alg;
    for(std::size_t i = 0; i < 4; ++i) {
        alg.push_back(std::make_unique<GSelfRegisteredProblem>());
    }
    auto config = OA::makeAdaptionConfig(GSelfRegisteredProblem{});
    config.groupDouble(0).gauss(
        {.sigma = 0.5,
         .sigma_sigma = 0.8,
         .min_sigma = 1e-3,
         .max_sigma = 2.,
         .adaption_probability = 1.}
    );
    alg.setAdaptionConfig(config);
    alg.settings().population_size = 4;
    alg.settings().n_parents = 2;
    alg.settings().max_iterations = 2;
    alg.settings().max_stall_iterations = 0;
    alg.settings().report_interval = 0;
    alg.settings().checkpoint_interval = 1000; // the first iteration and the final one
    alg.settings().checkpoint_directory = cp_dir.string();
    alg.settings().checkpoint_base_name = "selfreg.cp";
    alg.optimize();

    Fs::path final_cp;
    for(auto const &entry : Fs::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            final_cp = entry.path();
        }
    }
    REQUIRE_FALSE(final_cp.empty());

    OA::GEvolutionaryAlgorithm restored;
    REQUIRE_NOTHROW(restored.loadCheckpoint(final_cp));
    REQUIRE(restored.size() == alg.size());
    for(auto const &ind : restored) {
        CHECK(dynamic_cast<GSelfRegisteredProblem const *>(ind.get()) != nullptr);
    }
    CHECK(sortedParameters(restored) == sortedParameters(alg));
}

/******************************************************************************/
TEST_CASE("A self-registered class crosses the wire", "[selfreg][wire]") {
    namespace Courtier = Gem::Courtier;
    GSelfRegisteredProblem const original;

    Courtier::GCommandContainerT<GGenome> const work{
        Courtier::GFrameKind::WORK,
        original.clone<GGenome>()
    };
    Courtier::GCommandContainerT<GGenome> received{Courtier::GFrameKind::NONE};
    REQUIRE_NOTHROW(
        Courtier::containerFromString(
            Courtier::containerToString(work, SerializationMode::BINARY),
            received,
            SerializationMode::BINARY
        )
    );
    auto const item = received.releaseItem();
    REQUIRE(item != nullptr);
    REQUIRE(dynamic_cast<GSelfRegisteredProblem const *>(item.get()) != nullptr);
    CHECK_NOTHROW(item->compare(
        original,
        Gem::Common::Expectation::EQUALITY,
        Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
    ));
}

/******************************************************************************/
TEST_CASE("A run names an individual class that is not registered", "[selfreg][goptimizer]") {
    Gem::Geneva::GOptimizer go;
    go.addAlgorithm(std::make_shared<OA::GEvolutionaryAlgorithm>());
    go.push_back(std::make_unique<GUnregisteredProblem>());
    CHECK_THROWS_WITH(
        go.optimize(),
        Catch::Matchers::ContainsSubstring(
            "Gem::Tests::SelfRegistration::GUnregisteredProblem is not registered"
        ) &&
            Catch::Matchers::ContainsSubstring(
                "GEM_REGISTER_ARCHIVABLE(Gem::Tests::SelfRegistration::GUnregisteredProblem)"
            )
    );
}

/******************************************************************************/
TEST_CASE(
    "A self-registered class runs over a websocket consumer and resumes from its checkpoint",
    "[selfreg][checkpoint][net]"
) {
    namespace Courtier = Gem::Courtier;
    namespace Consumers = Gem::Courtier::Consumers;

    Courtier::GWebsocketConsumerConfig config{
        .ip = "127.0.0.1",
        .serialization_mode = SerializationMode::BINARY,
        .n_server_threads = 2,
    };
    auto const consumer = std::make_shared<Courtier::GWebsocketConsumerT<GGenome>>(config);
    consumer->startServer();
    config.port = consumer->port();
    std::vector<std::shared_ptr<Consumers::GWebsocketClientT<GGenome>>> clients;
    std::vector<std::thread> client_threads;
    std::atomic<bool> any_threw{false};
    // Whichever way the case ends -- also by an exception of optimize() or loadCheckpoint() -- the
    // clients are told to close and joined, the server stopped, the registry emptied and the
    // checkpoints removed; a joinable thread left behind would end the whole shard in std::terminate
    Fs::path const cp_dir = Gem::Common::Testing::processScratchPath("geneva-selfreg-net");
    auto const end_network = [&] {
        for(auto const &client : clients) {
            client->flagCloseRequested();
        }
        for(auto &t : client_threads) {
            if(t.joinable()) {
                t.join();
            }
        }
        consumer->stopServer();
        Courtier::GConsumerRegistryT<GGenome>::instance().clear();
        std::error_code ignored;
        Fs::remove_all(cp_dir, ignored);
    };
    Gem::Common::GScopeExitT end_network_on_exception([&end_network] { end_network(); });
    for(std::size_t c = 0; c < 2; ++c) {
        auto const client = std::make_shared<Consumers::GWebsocketClientT<GGenome>>(config);
        clients.push_back(client);
        client_threads.emplace_back([client, &any_threw] {
            try {
                client->run();
            }
            catch(...) {
                any_threw.store(true);
            }
        });
    }
    Courtier::GConsumerRegistryT<GGenome>::instance().setConsumer(consumer);

    auto const config_of = [] {
        auto cfg = OA::makeAdaptionConfig(GSelfRegisteredProblem{});
        cfg.groupDouble(0).gauss(
            {.sigma = 0.5,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-3,
             .max_sigma = 2.,
             .adaption_probability = 1.}
        );
        return cfg;
    };

    // A short run whose individuals cross the wire, with a checkpoint at its end ...
    OA::GEvolutionaryAlgorithm first;
    for(std::size_t i = 0; i < 6; ++i) {
        first.push_back(std::make_unique<GSelfRegisteredProblem>());
    }
    first.setAdaptionConfig(config_of());
    first.settings().population_size = 6;
    first.settings().n_parents = 2;
    first.settings().max_iterations = 2;
    first.settings().max_stall_iterations = 0;
    first.settings().report_interval = 0;
    first.settings().checkpoint_interval = 1000; // the first iteration and the final one
    first.settings().checkpoint_directory = cp_dir.string();
    first.settings().checkpoint_base_name = "selfreg-net.cp";
    first.optimize();

    Fs::path final_cp;
    for(auto const &entry : Fs::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            final_cp = entry.path();
        }
    }

    // ... resumed for one more iteration over the same consumer.
    OA::GEvolutionaryAlgorithm resumed;
    bool resumed_ok = false;
    if(not final_cp.empty()) {
        resumed.loadCheckpoint(final_cp);
        resumed.setAdaptionConfig(config_of());
        resumed.settings().checkpoint_interval = 0;
        resumed.settings().report_interval = 0;
        resumed.settings().max_iterations = resumed.iteration() + 2;
        resumed.optimize(resumed.iteration() + 1);
        resumed_ok = true;
    }

    end_network_on_exception.release();
    end_network();

    REQUIRE_FALSE(final_cp.empty());
    REQUIRE(resumed_ok);
    CHECK(resumed.iteration() > first.iteration());
    CHECK(resumed.getBestGlobalIndividual<GSelfRegisteredProblem>() != nullptr);
    CHECK_FALSE(any_threw.load());
}
