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
 * before the consumer is built, so no backend is needed).
 */

// Standard header files go here
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

// Catch2 header files go here
#include <catch2/catch_test_macros.hpp>

// Geneva header files go here
#include "GDemoProcessingContainers.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GLauncherT.hpp"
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
