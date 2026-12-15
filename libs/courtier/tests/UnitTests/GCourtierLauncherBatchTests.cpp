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
 * The batch consumer on the launcher: it needs a marshaller for the item type, and the launcher
 * asks for it when the consumer is chosen, before anything runs. Refused without one and with one
 * only for another item type; accepted with one for the item type (prepare() ends the program
 * before the consumer is built, so no backend is needed). An evaluation backend contributed by a
 * module loaded with --module joins the backend registry of its scalar.
 */

// Standard header files go here
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <vector>

// Catch2 header files go here
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

// Geneva header files go here
#include "GDemoProcessingContainers.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/batch/GBackendModule.hpp"
#include "courtier/batch/GMarshallerProviderT.hpp"

using namespace Gem::Courtier;
using namespace Gem::Courtier::Batch;

namespace {

/** @brief A marshaller for the item type @p item_type that is never asked to evaluate */
template <typename item_type>
class GIdleMarshallerT final : public GEvaluationMarshallerIT<item_type, double> {
    using item_ptr = GEvaluationMarshallerIT<item_type, double>::item_ptr;

public:
    [[nodiscard]] std::size_t itemDimension(const item_ptr &) const override {
        return 1;
    }
    [[nodiscard]] std::size_t resultsPerItem(const item_ptr &) const override {
        return 1;
    }
    void pack(std::span<const item_ptr>, std::vector<double> &) const override {
        throw std::logic_error("no evaluation in this test");
    }
    void unpack(std::span<const item_ptr>, const BatchView<double> &, double) const override {
        throw std::logic_error("no evaluation in this test");
    }
};

/** @brief Runs --consumer batch up to prepare() @return What it throws; empty if nothing */
std::string runBatch(bool &prepared) {
    Gem::Common::Testing::GCommandLine cl({"--consumer", "batch"});
    GLauncherT<GSimpleContainer> launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(
        GConsumerModules{
            .directory = GEM_LAUNCHER_TEST_MODULE_DIR,
            .prefix = "libgem_launcher_batch_"
        }
    );
    try {
        (void)launcher.run({.prepare = [&](ProcessRole) -> std::optional<int> {
            prepared = true;
            return 0;
        }});
    }
    catch(const std::exception &e) {
        return e.what();
    }
    return {};
}

} // namespace

TEST_CASE(
    "Launcher: the batch consumer needs a marshaller for the item type",
    "[launcher][batch]"
) {
    const auto store = marshallerProviderStore<GSimpleContainer>();
    const std::string key = marshallerKey<GSimpleContainer>();
    store->remove(key);
    bool prepared = false;

    // None registered
    std::string msg = runBatch(prepared);
    CHECK(msg.contains(
        "no marshaller is registered for the item type Gem::Courtier::GSimpleContainer"
    ));
    CHECK_FALSE(prepared);

    // One for another item type only
    registerMarshaller<GIdleMarshallerT<GFaultyContainer>>();
    msg = runBatch(prepared);
    CHECK(msg.contains(
        "no marshaller is registered for the item type Gem::Courtier::GSimpleContainer"
    ));
    CHECK_FALSE(prepared);

    // One for the item type: the program starts; a second one is refused
    registerMarshaller<GIdleMarshallerT<GSimpleContainer>>();
    CHECK_THROWS_AS(
        registerMarshaller<GIdleMarshallerT<GSimpleContainer>>(),
        Gem::Common::GException
    );
    msg = runBatch(prepared);
    CHECK(msg.empty());
    CHECK(prepared);
    store->remove(key);
    marshallerProviderStore<GFaultyContainer>()->remove(marshallerKey<GFaultyContainer>());
}

// A module loaded with --module contributes an evaluation backend: it joins the registry of its
// scalar under the name it gives itself and evaluates as a registered one; a second contribution
// of the name is refused, and so is a backend for a scalar that is neither float nor double.
TEST_CASE("Launcher: a module contributes an evaluation backend", "[launcher][batch]") {
    REQUIRE_FALSE(backendProviderStore<double>()->contains("test-halves"));
    registerMarshaller<GIdleMarshallerT<GSimpleContainer>>();
    Gem::Common::Testing::GCommandLine cl(
        {"--consumer", "batch", "--module", GEM_LAUNCHER_TEST_BACKEND_MODULE}
    );
    GLauncherT<GSimpleContainer> launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(
        GConsumerModules{
            .directory = GEM_LAUNCHER_TEST_MODULE_DIR,
            .prefix = "libgem_launcher_batch_"
        }
    );
    CHECK(launcher.run({.prepare = [](ProcessRole) -> std::optional<int> { return 0; }}) == 0);
    marshallerProviderStore<GSimpleContainer>()->remove(marshallerKey<GSimpleContainer>());

    std::shared_ptr<Gem::Common::GProviderT<GEvaluationBackendIT<double>>> provider;
    REQUIRE(backendProviderStore<double>()->get("test-halves", provider));
    CHECK_FALSE(backendProviderStore<float>()->contains("test-halves"));
    const auto backend = provider->provide();
    CHECK(backend->name() == "test-halves");
    const std::vector<double> params{1., 3., 2., 6.};
    std::vector<double> results(2);
    std::vector<std::string> failures(2);
    backend->evaluate(
        BatchView<double>{
            .parameters = params,
            .n_items = 2,
            .dim = 2,
            .constants = {},
            .results = results,
            .n_results = 1,
            .failures = failures
        }
    );
    CHECK(results == std::vector<double>{2., 4.});

    const auto handler = backendContributionHandler();
    CHECK_THROWS_WITH(
        Gem::Common::loadModule(GEM_LAUNCHER_TEST_BACKEND_MODULE, std::array{handler}),
        Catch::Matchers::ContainsSubstring("'test-halves', but that name is already registered")
    );
    const GemContribution of_int{
        .kind = BACKEND_CONTRIBUTION_KIND,
        .name_or_mnemonic = "test-ints",
        .make_factory = nullptr,
        .subject = typeid(int).name()
    };
    CHECK_THROWS_WITH(
        handler.check(of_int, Gem::Common::GContributionContext{}),
        Catch::Matchers::ContainsSubstring("a backend evaluates float or double values")
    );
    backendProviderStore<double>()->remove("test-halves");
}
