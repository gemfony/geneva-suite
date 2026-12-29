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
 * The launcher (courtier/GLauncherT.hpp) on the item type GSimpleContainer, with the consumer
 * modules of launcher/: the default consumer from its module, --help and --show_all, a malformed
 * command line, the refusals (a shortened switch that is read before the parse, an unknown consumer, a module that cannot be loaded, a module for
 * another item type, --client for a consumer without clients, a consumer that misses a
 * prerequisite, a second item type, a second run()), a choice in main() against options given
 * explicitly, prepare() and the release of the consumer, the client gate (--wait_for_clients,
 * --client_wait_limit); consumer and client built without a launcher; the options of the shipped
 * thread-pool and websocket providers; --record_dir, the consumer's end-of-run report and the
 * streams closed when run() ends.
 *
 * Every launcher here distributes GSimpleContainer, but for the one case that is refused because
 * of it: the item type is recorded once per process.
 */

// Standard header files go here
#include <any>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>

// Catch2 header files go here
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

// Geneva header files go here
#include "GDemoProcessingContainers.hpp"
#include "common/GJsonIO.hpp"
#include "common/GScopeExitT.hpp"
#include "common/record/GRecorder.hpp"
#include "common/testing/GCapturedStream.hpp"
#include "common/testing/GScratchDirectory.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GBaseClientT.hpp"
#include "courtier/GBaseConsumerT.hpp"
#include "courtier/GConsumerModule.hpp"
#include "courtier/GConsumerProviderT.hpp"
#include "courtier/GConsumerRegistry.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/consumers/GMPIConsumerConfig.hpp"
#include "courtier/consumers/GMqttConsumerConfig.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "courtier/consumers/GWebsocketConsumerConfig.hpp"
#include "courtier/consumers/GWebsocketConsumerProviderT.hpp"
#include "launcher/GLauncherTestSupport.hpp"

using Gem::Common::Testing::GCommandLine;
using Gem::Courtier::GConsumerModules;
using Gem::Courtier::GLauncherT;
using Gem::Courtier::GSimpleContainer;
using Gem::Courtier::ProcessRole;
using Gem::Courtier::Tests::GNeedyConsumerConfig;
using Gem::Courtier::Tests::lastNeedyConfig;
using Gem::Courtier::Tests::needyHasClients;
using Gem::Courtier::Tests::needySupplied;

namespace {

using launcher_type = GLauncherT<GSimpleContainer>;

/** @brief Where the consumer modules of these tests lie */
GConsumerModules testModules() {
    return GConsumerModules{
        .directory = GEM_LAUNCHER_TEST_MODULE_DIR,
        .prefix = "libgem_launcher_test_"
    };
}

/** @brief Submits eight items through the process consumer @return How many came back processed */
std::size_t submitEight() {
    const auto consumer =
        Gem::Courtier::GConsumerRegistryT<GSimpleContainer>::instance().consumer();
    if(not consumer) {
        return 0;
    }
    std::vector<std::unique_ptr<GSimpleContainer>> batch;
    batch.reserve(8);
    for(std::size_t i = 0; i < 8; ++i) {
        batch.push_back(std::make_unique<GSimpleContainer>(i));
    }
    consumer->processBatch(
        std::span<std::unique_ptr<GSimpleContainer>>(batch.data(), batch.size()),
        Gem::Courtier::waitForAll()
    );
    std::size_t processed = 0;
    for(const auto &item : batch) {
        processed += item && item->is_processed() ? 1 : 0;
    }
    return processed;
}

/** @brief The text of what a run throws; empty if it throws nothing */
template <typename function_type>
std::string refusalOf(function_type &&f) {
    try {
        std::forward<function_type>(f)();
    }
    catch(const std::exception &e) {
        return e.what();
    }
    return {};
}

} // namespace

/******************************************************************************/

TEST_CASE("Launcher: the default consumer comes from its module", "[launcher]") {
    GCommandLine cl({});
    launcher_type launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(testModules());
    std::size_t processed = 0;
    int produced = 0;
    const int code = launcher.run({.produce = [&] {
        ++produced;
        processed = submitEight();
        return 7;
    }});
    CHECK(code == 7);
    CHECK(produced == 1);
    CHECK(processed == 8);
    CHECK(launcher.role() == ProcessRole::SUBMITTER);
    // Released at the end of run()
    CHECK(Gem::Courtier::GConsumerRegistryT<GSimpleContainer>::instance().consumer() == nullptr);
}

TEST_CASE("Launcher: --help and --show_all return 0 and produce nothing", "[launcher]") {
    for(const std::string flag : {"--help", "--show_all"}) {
        GCommandLine cl({flag});
        launcher_type launcher(cl.argc(), cl.argv());
        launcher.setConsumerModules(testModules());
        CHECK(launcher.helpRequested()); // told before run(), without side effects
        int produced = 0;
        double tolerance = 0.;
        int code = -1;
        std::string help;
        {
            const Gem::Common::Testing::GCapturedStream capture(std::cout);
            code = launcher.run({
                .user_options =
                    [&](Gem::Common::GParserBuilder &gpb) {
                        gpb.registerCLParameter(
                            "tolerance",
                            tolerance,
                            0.1,
                            "the program's own option"
                        );
                    },
                .produce =
                    [&] {
                        ++produced;
                        return 0;
                    },
            });
            help = capture.text();
        }
        INFO(help);
        CHECK(code == 0);
        CHECK(produced == 0);
        CHECK(help.contains("--consumer"));
        CHECK(help.contains("--client"));
        CHECK(help.contains("--module"));
        CHECK(help.contains("--tolerance"));
        CHECK(help.contains("available consumers: needy, threads"));
        // Of the consumers only the chosen one's options are listed, and the text says how to see
        // another one's: the consumers share option names
        CHECK(help.contains("--n_threads"));
        CHECK_FALSE(help.contains("--needy_threads"));
        CHECK(help.contains("--consumer <name> --help"));
    }
}

TEST_CASE("Launcher: a malformed command line returns 1 and produces nothing", "[launcher]") {
    GCommandLine cl({"--nonsense"});
    CHECK_FALSE(launcher_type(cl.argc(), cl.argv()).helpRequested());
    launcher_type launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(testModules());
    int produced = 0;
    const int code = launcher.run({.produce = [&] {
        ++produced;
        return 0;
    }});
    CHECK(code == 1);
    CHECK(produced == 0);
}

TEST_CASE("Launcher: refusals", "[launcher]") {
    int produced = 0;
    const launcher_type::Steps steps;
    const auto run = [&](std::vector<std::string> args) {
        GCommandLine cl(std::move(args));
        launcher_type launcher(cl.argc(), cl.argv());
        launcher.setConsumerModules(testModules());
        return refusalOf([&] {
            (void)launcher.run({.produce = [&] {
                ++produced;
                return 0;
            }});
        });
    };

    SECTION("an unknown consumer") {
        const std::string msg = run({"--consumer", "nosuch"});
        CHECK(msg.contains("libgem_launcher_test_nosuch.so does not exist"));
        CHECK(msg.contains("available: needy, threads"));
    }
    SECTION("a consumer under its former name, refused with the new one") {
        CHECK(
            run({"--consumer", "stc"}).contains("The consumer \"stc\" is called \"threads\" now.")
        );
        CHECK(run({"--consumer", "beast"})
                  .contains("The consumer \"beast\" is called \"websocket\" now."));
        CHECK(run({"--consumer", "gpu"}).contains("The consumer \"gpu\" is called \"batch\" now."));
    }
    SECTION("a module that cannot be loaded") {
        const std::string msg = run({"--module", "/nonexistent/libnothing.so"});
        CHECK(msg.contains("Could not load the module '/nonexistent/libnothing.so'"));
    }
    SECTION("a consumer module for another item type") {
        const std::string msg = run({"--module", GEM_LAUNCHER_TEST_FOREIGN_MODULE});
        CHECK(msg.contains("Gem::Courtier::GRandomNumberContainer"));
        CHECK(msg.contains("this program distributes Gem::Courtier::GSimpleContainer"));
    }
    SECTION("--client for a consumer without clients") {
        const std::string msg = run({"--client"});
        CHECK(msg.contains("the consumer \"threads\" has no clients"));
    }
    SECTION("--wait_for_clients for a consumer without clients") {
        const std::string msg = run({"--wait_for_clients", "2"});
        CHECK(msg.contains(
            "--wait_for_clients was given, but the consumer \"threads\" has no clients"
        ));
    }
    SECTION("a consumer that misses a prerequisite") {
        needySupplied() = false;
        const std::string msg = run({"--consumer", "needy"});
        CHECK(msg.contains("The consumer \"needy\" cannot be used: the test has supplied nothing"));
    }
    CHECK(produced == 0);
}

TEST_CASE("Launcher: a choice in main() against options given explicitly", "[launcher]") {
    needySupplied() = true;
    const auto run = [](std::vector<std::string> args, bool choose) {
        lastNeedyConfig().reset();
        GCommandLine cl(std::move(args));
        launcher_type launcher(cl.argc(), cl.argv());
        launcher.setConsumerModules(testModules());
        if(choose) {
            launcher.setConsumer(GNeedyConsumerConfig{.n_threads = 3, .label = "main"});
        }
        REQUIRE(launcher.run({.produce = [] { return submitEight() == 8 ? 0 : 1; }}) == 0);
        REQUIRE(lastNeedyConfig().has_value());
        return *lastNeedyConfig();
    };

    // main() wins over the defaults of the command line ...
    auto config = run({}, true);
    CHECK(config.n_threads == 3);
    CHECK(config.label == "main");
    // ... and loses against an option given explicitly, option by option
    config = run({"--needy_threads", "2"}, true);
    CHECK(config.n_threads == 2);
    CHECK(config.label == "main");
    // --consumer wins over the consumer chosen in main(): threads, so needy is not built
    lastNeedyConfig().reset();
    {
        GCommandLine cl({"--consumer", "threads"});
        launcher_type launcher(cl.argc(), cl.argv());
        launcher.setConsumerModules(testModules());
        launcher.setConsumer(GNeedyConsumerConfig{});
        CHECK(launcher.run({.produce = [] { return submitEight() == 8 ? 0 : 1; }}) == 0);
        CHECK_FALSE(lastNeedyConfig().has_value());
    }
    // Without a choice in main() the consumer's configuration file holds (written with the
    // defaults if it is absent), and an option given explicitly wins over it
    std::filesystem::remove(Gem::Courtier::Tests::GNeedyConsumerConfig::CONFIG_FILE);
    config = run({"--consumer", "needy", "--needy_label", "cl"}, false);
    CHECK(config.n_threads == 1);
    CHECK(config.label == "cl");
    CHECK(std::filesystem::exists(Gem::Courtier::Tests::GNeedyConsumerConfig::CONFIG_FILE));
    std::filesystem::remove(Gem::Courtier::Tests::GNeedyConsumerConfig::CONFIG_FILE);
    Gem::Common::writeSettings(
        std::filesystem::path(Gem::Courtier::Tests::GNeedyConsumerConfig::CONFIG_FILE),
        GNeedyConsumerConfig{.n_threads = 5, .label = "file"}
    );
    config = run({"--consumer", "needy", "--needy_label", "cl"}, false);
    CHECK(config.n_threads == 5);
    CHECK(config.label == "cl");
    std::filesystem::remove(Gem::Courtier::Tests::GNeedyConsumerConfig::CONFIG_FILE);
}

TEST_CASE("Launcher: prepare() may end the program before anything runs", "[launcher]") {
    GCommandLine cl({});
    launcher_type launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(testModules());
    int produced = 0;
    std::optional<ProcessRole> seen;
    const int code = launcher.run({
        .prepare = [&](ProcessRole role) -> std::optional<int> {
            seen = role;
            return 5;
        },
        .produce =
            [&] {
                ++produced;
                return 0;
            },
    });
    CHECK(code == 5);
    CHECK(seen == ProcessRole::SUBMITTER);
    CHECK(produced == 0);
}

TEST_CASE("Launcher: the consumer is released when produce() throws", "[launcher]") {
    GCommandLine cl({});
    launcher_type launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(testModules());
    const std::string msg = refusalOf([&] {
        (void)launcher.run({.produce = [] -> int { throw std::runtime_error("produce failed"); }});
    });
    CHECK(msg == "produce failed");
    CHECK(Gem::Courtier::GConsumerRegistryT<GSimpleContainer>::instance().consumer() == nullptr);
}

TEST_CASE("Launcher: a consumer the program put in its place is not released", "[launcher]") {
    auto &registry = Gem::Courtier::GConsumerRegistryT<GSimpleContainer>::instance();
    auto replacement = std::make_shared<Gem::Courtier::GStdThreadConsumerT<GSimpleContainer>>(
        Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 1}
    );
    GCommandLine cl({});
    launcher_type launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(testModules());
    CHECK(launcher.run({.produce = [&] {
        registry.setConsumer(replacement);
        return 0;
    }}) == 0);
    CHECK(registry.consumer() == replacement);
    registry.clear();
}

// A consumer named on the command line wins over the one main() builds, as over one it chooses.
// Guards against a submitter that runs on the program's own consumer while the clients of the same
// command line wait for a server that does not exist.
TEST_CASE(
    "Launcher: --consumer on the command line wins over the program's own consumer",
    "[launcher]"
) {
    needySupplied() = true;
    lastNeedyConfig().reset();
    GCommandLine cl({"--consumer", "needy"});
    launcher_type launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(testModules());
    int made = 0;
    launcher.setConsumer([&] -> launcher_type::consumer_ptr {
        ++made;
        return std::make_shared<Gem::Courtier::GStdThreadConsumerT<GSimpleContainer>>(
            Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 2}
        );
    });
    CHECK(launcher.run({.produce = [] { return submitEight() == 8 ? 0 : 1; }}) == 0);
    CHECK(made == 0);
    CHECK(lastNeedyConfig().has_value()); // the consumer that was built
}

TEST_CASE("Launcher: the program's own consumer is built on the submitter", "[launcher]") {
    GCommandLine cl({});
    launcher_type launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(testModules());
    int made = 0;
    launcher.setConsumer([&] -> launcher_type::consumer_ptr {
        ++made;
        return std::make_shared<Gem::Courtier::GStdThreadConsumerT<GSimpleContainer>>(
            Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 2}
        );
    });
    CHECK(launcher.run({.produce = [] { return submitEight() == 8 ? 0 : 1; }}) == 0);
    CHECK(made == 1);
}

namespace {

/** @brief A consumer that evaluates in place and answers connectedClients() as the test says */
class GGatedConsumer final : public Gem::Courtier::GBaseConsumerT<GSimpleContainer> {
public:
    using answer_type = std::function<std::optional<std::size_t>()>;
    /**
     * @param answer What connectedClients() answers, asked once per call
     * @param most What maxClients() answers
     */
    explicit GGatedConsumer(answer_type answer, std::optional<std::size_t> most = std::nullopt)
      : answer_(std::move(answer))
      , most_(most) {
    }
    [[nodiscard]] std::optional<std::size_t> maxClients() const override {
        return most_;
    }
    [[nodiscard]] std::optional<std::size_t> connectedClients() const override {
        return answer_();
    }

private:
    void dispatch_(
        std::span<item_ptr> items,
        const Gem::Courtier::GSubmissionPolicy & /* policy */,
        std::span<Gem::Courtier::GSlotReport> /* reports */
    ) override {
        for(auto &item : items) {
            if(item && item->processingStatus() == Gem::Courtier::ProcessingStatus::DO_PROCESS) {
                item->process();
            }
        }
    }
    answer_type answer_;
    std::optional<std::size_t> most_;
};

} // namespace

// The client gate: the submitter asks its consumer for the connected clients after building it and
// before produce(), until there are --wait_for_clients of them; at --client_wait_limit it ends the run
// without producing. A networked server whose clients are started one after another would
// otherwise finish with the first and leave a later one waiting for a server that is gone.
TEST_CASE("Launcher: the client gate of --wait_for_clients and --client_wait_limit", "[launcher]") {
    needySupplied() = true;
    needyHasClients() = true; // the gate is refused for a consumer without clients
    struct Restore {
        Restore() = default;
        Restore(const Restore &) = delete;
        Restore &operator=(const Restore &) = delete;
        Restore(Restore &&) = delete;
        Restore &operator=(Restore &&) = delete;
        ~Restore() {
            needyHasClients() = false;
        }
    } const restore;

    std::size_t asked = 0; // how often connectedClients() was asked
    std::optional<std::size_t> asked_before_produce;
    std::string out;                 // what the run wrote to std::cout
    std::optional<std::size_t> most; // how many clients the consumer can have
    // Runs the launcher with the options of "needy" and a GGatedConsumer; returns the refusal, empty
    // if none
    const auto run = [&](std::vector<std::string> args, GGatedConsumer::answer_type answer) {
        GCommandLine cl(std::move(args));
        launcher_type launcher(cl.argc(), cl.argv());
        launcher.setConsumerModules(testModules());
        launcher.setConsumer(GNeedyConsumerConfig{});
        launcher.setConsumer([&] -> launcher_type::consumer_ptr {
            return std::make_shared<GGatedConsumer>(std::move(answer), most);
        });
        const Gem::Common::Testing::GCapturedStream capture(std::cout);
        const std::string msg = refusalOf([&] {
            (void)launcher.run({.produce = [&] {
                asked_before_produce = asked;
                return submitEight() == 8 ? 0 : 1;
            }});
        });
        out = capture.text();
        return msg;
    };

    SECTION("the submitter waits until the consumer reports the clients, then produces") {
        // The program's output keeps its format: the wait leaves the precision and the flags of
        // std::cout as they were (a precision of 1 would cut every double printed later)
        const std::streamsize precision = std::cout.precision();
        const std::ios_base::fmtflags flags = std::cout.flags();
        // 0, 0, 0, 1, 1, 1, 2: the seventh answer is the first with two clients
        CHECK(run({"--wait_for_clients", "2"}, [&] {
                  return std::optional<std::size_t>(asked++ / 3);
              }).empty());
        CHECK(asked_before_produce == std::optional<std::size_t>(7));
        CHECK(asked == 7);
        CHECK(out.contains("Waiting for 2 clients (at most 00:10:00)"));
        CHECK(out.contains("Waiting for clients: 2 of 2 clients connected after"));
        CHECK(std::cout.precision() == precision);
        CHECK(std::cout.flags() == flags);
    }
    SECTION("too few clients end the run at the limit, before produce()") {
        const auto start = std::chrono::steady_clock::now();
        const std::string msg = run({"--wait_for_clients", "3", "--client_wait_limit", "1"}, [&] {
            ++asked;
            return std::optional<std::size_t>(2);
        });
        CHECK(std::chrono::steady_clock::now() - start >= std::chrono::seconds(1));
        CHECK(msg.contains(
            "only 2 of 3 clients connected within the limit of 1 s (--client_wait_limit)"
        ));
        CHECK_FALSE(asked_before_produce.has_value());
        CHECK(asked > 1);
        CHECK(
            Gem::Courtier::GConsumerRegistryT<GSimpleContainer>::instance().consumer() == nullptr
        );
    }
    SECTION("more clients than the consumer can ever have are refused at once") {
        most = 2;
        const auto start = std::chrono::steady_clock::now();
        const std::string msg = run({"--wait_for_clients", "3", "--client_wait_limit", "20"}, [&] {
            ++asked;
            return std::optional<std::size_t>(0);
        });
        CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
        CHECK(msg.contains("--wait_for_clients asks for 3 clients"));
        CHECK(msg.contains("can have 2 at most"));
        CHECK_FALSE(asked_before_produce.has_value());
        // As many as it can have are waited for
        CHECK(run({"--wait_for_clients", "2"}, [&] {
                  return std::optional<std::size_t>(2);
              }).empty());
    }
    SECTION("a consumer that cannot tell how many clients it has is not waited for") {
        CHECK(run({"--wait_for_clients", "2"}, [&] {
                  ++asked;
                  return std::optional<std::size_t>{};
              }).empty());
        CHECK(asked_before_produce == std::optional<std::size_t>(1));
        CHECK(out.contains("cannot tell how many clients are connected"));
    }
    SECTION("without --wait_for_clients the consumer is not asked") {
        CHECK(run({}, [&] {
                  ++asked;
                  return std::optional<std::size_t>(0);
              }).empty());
        CHECK(asked_before_produce == std::optional<std::size_t>(0));
        CHECK_FALSE(out.contains("Waiting for"));
    }
}

TEST_CASE("Without a launcher: consumer and client from the modules", "[launcher]") {
    auto &registry = Gem::Courtier::GConsumerRegistryT<GSimpleContainer>::instance();
    registry.clear();

    SECTION("a consumer from its configuration struct, registered as the process consumer") {
        auto consumer = Gem::Courtier::buildConsumer<GSimpleContainer>(
            Gem::Courtier::GStdThreadConsumerConfig{.n_threads = 2},
            testModules()
        );
        CHECK(consumer != nullptr);
        CHECK(registry.consumer() == consumer);
        CHECK(submitEight() == 8);
    }
    SECTION("the default consumer, built once if the process has none") {
        auto first = Gem::Courtier::ensureProcessConsumer<GSimpleContainer>(testModules());
        CHECK(first != nullptr);
        CHECK(registry.consumer() == first);
        CHECK(Gem::Courtier::ensureProcessConsumer<GSimpleContainer>(testModules()) == first);
    }
    SECTION("refusals") {
        CHECK(refusalOf([] {
                  (void)Gem::Courtier::buildConsumerClient<GSimpleContainer>(
                      Gem::Courtier::ConsumerSpec{.mnemonic = "threads"},
                      testModules()
                  );
              }).contains("The consumer \"threads\" does not provide a client"));
        CHECK(refusalOf([] {
                  (void)Gem::Courtier::consumerProvider<GSimpleContainer>("nosuch", testModules());
              }).contains("libgem_launcher_test_nosuch.so does not exist"));
        CHECK(refusalOf([] {
                  (void)Gem::Courtier::consumerProvider<GSimpleContainer>("nosuch", std::nullopt);
              }).contains("No module provides the consumer \"nosuch\""));
        CHECK(registry.consumer() == nullptr);
    }
    registry.clear();
}

TEST_CASE("Launcher: run() runs once", "[launcher]") {
    GCommandLine cl({});
    launcher_type launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(testModules());
    CHECK(launcher.run({}) == 0);
    CHECK(refusalOf([&] { (void)launcher.run({}); }).contains("a launcher runs once"));
}

TEST_CASE("Launcher: a second item type in the process is refused", "[launcher]") {
    GCommandLine cl({});
    const launcher_type first(cl.argc(), cl.argv());
    const std::string msg = refusalOf([&] {
        const GLauncherT<Gem::Courtier::GRandomNumberContainer> second(cl.argc(), cl.argv());
    });
    CHECK(msg.contains("A process distributes one kind of item"));
    CHECK(msg.contains("Gem::Courtier::GRandomNumberContainer"));
}

namespace {

/** @brief A producer description that records the launcher's calls */
class GRecordingDescription final : public Gem::Courtier::GProducerDescriptionI {
public:
    std::vector<std::string> calls;
    std::string own = "unset";

    void addConfiguration(Gem::Common::GParserBuilder &) override {
        calls.emplace_back("configuration");
    }
    void addEarlyOptions(Gem::Common::GParserBuilder &) override {
        calls.emplace_back("early");
    }
    std::vector<Gem::Common::GContributionHandler> moduleHandlers() override {
        calls.emplace_back("handlers");
        return {};
    }
    std::vector<std::filesystem::path> modulesToLoad() override {
        calls.emplace_back("modules");
        return {};
    }
    [[nodiscard]] std::optional<GConsumerModules> consumerModules() const override {
        return testModules();
    }
    void addOptions(Gem::Common::GParserBuilder &gpb) override {
        calls.emplace_back("options");
        gpb.registerCLParameter<std::string>(
            "producer_option",
            own,
            "unset",
            "the producer's option"
        );
    }
    void configure(ProcessRole role) override {
        calls.emplace_back(
            role == ProcessRole::SUBMITTER ? "configure submitter" : "configure other"
        );
    }
};

} // namespace

TEST_CASE("Launcher: the steps of a producer description in their order", "[launcher]") {
    GCommandLine cl({"--producer_option", "given"});
    launcher_type launcher(cl.argc(), cl.argv());
    GRecordingDescription description; // names the consumer modules itself
    std::vector<std::string> seen_at_produce;
    CHECK(launcher.run(description, {.produce = [&] {
                           seen_at_produce = description.calls;
                           return submitEight() == 8 ? 0 : 1;
                       }}) == 0);
    CHECK(
        seen_at_produce == std::vector<std::string>{
                               "configuration",
                               "early",
                               "handlers",
                               "modules",
                               "options",
                               "configure submitter"
                           }
    );
    CHECK(description.own == "given");
}

TEST_CASE("Launcher: --update_configs runs the program on the default consumer", "[refresh]") {
    needySupplied() = true;
    lastNeedyConfig().reset();
    GCommandLine cl({"--update_configs", "--consumer", "needy"});
    launcher_type launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(testModules());
    int produced = 0;
    std::size_t processed = 0;
    CHECK(launcher.run({.produce = [&] {
        ++produced;
        processed = submitEight();
        return 3;
    }}) == 0);
    CHECK(produced == 1);
    CHECK(processed == 8);
    CHECK_FALSE(lastNeedyConfig().has_value()); // the default consumer, not the one asked for
    CHECK(std::filesystem::exists(Gem::Courtier::LAUNCHER_CONFIG_FILE));
    // One file per consumer: courtier's, whether their modules are built or not, and the loaded
    // module's
    for(const std::string_view file :
        {Gem::Courtier::GStdThreadConsumerConfig::CONFIG_FILE,
         Gem::Courtier::GWebsocketConsumerConfig::CONFIG_FILE,
         Gem::Courtier::GMqttConsumerConfig::CONFIG_FILE,
         Gem::Courtier::Consumers::MPIConsumerConfig::CONFIG_FILE,
         GNeedyConsumerConfig::CONFIG_FILE}) {
        INFO(file);
        CHECK(std::filesystem::exists(file));
    }
}

// The switches that are read before the parse, by their full names, are refused when the parser
// takes a shortened form of them: guards against a program that runs in full where the user asked
// it only to write its configuration files.
TEST_CASE("Launcher: a shortened --update_configs is refused", "[refresh]") {
    for(const char *shortened : {"--update_config", "--ignore_unknown"}) {
        INFO(shortened);
        GCommandLine cl({shortened});
        launcher_type launcher(cl.argc(), cl.argv());
        launcher.setConsumerModules(testModules());
        int produced = 0;
        CHECK_THROWS_WITH(
            launcher.run(
                {.produce =
                     [&] {
                         ++produced;
                         return 0;
                     }}
            ),
            Catch::Matchers::ContainsSubstring("must be written in full")
        );
        CHECK(produced == 0);
    }
}

/******************************************************************************/
// The options of the shipped providers, parsed as the launcher parses them

namespace {

/**
 * @brief Parses @p args (without the program's name) with the options of @p provider
 * @param provider The provider @param args The command line @param help Receives --show_all's text
 * @return The configuration the provider takes from the parse
 */
template <typename config_type, typename provider_type>
config_type
parsedConfig(provider_type &provider, std::vector<std::string> args, std::string *help = nullptr) {
    Gem::Common::GParserBuilder gpb;
    provider.registerOptions(gpb);
    GCommandLine cl(std::move(args));
    {
        const Gem::Common::Testing::GCapturedStream capture(std::cout);
        (void)gpb.parseCommandLine(cl.argc(), cl.argv());
        if(help != nullptr) {
            *help = capture.text();
        }
    }
    return std::any_cast<config_type>(provider.configuration(gpb, std::any{}));
}

/** @brief The websocket provider of the tests' item type */
using GWebsocketProvider = Gem::Courtier::GWebsocketConsumerProviderT<GSimpleContainer>;
/** @brief Its configuration */
using GWebsocketConfig = Gem::Courtier::GWebsocketConsumerConfig;

} // namespace

TEST_CASE("The io thread option of the websocket consumer takes effect", "[launcher][options]") {
    GWebsocketProvider provider;
    CHECK(
        parsedConfig<GWebsocketConfig>(provider, {"--n_server_threads", "7"}).n_server_threads == 7
    );
    CHECK(
        parsedConfig<GWebsocketConfig>(provider, {"--n_server_threads", "0"}).n_server_threads == 0
    ); // hardware
    // Without the option the documented default applies, not the number of hardware threads.
    CHECK(
        parsedConfig<GWebsocketConfig>(provider, {}).n_server_threads ==
        Gem::Courtier::CONSUMER_SERVER_THREADS
    );
}

// The serialization option names the modes there are, and the parser refuses a value that names
// none.
TEST_CASE(
    "The serialization option names the modes there are and refuses others",
    "[launcher][options]"
) {
    GWebsocketProvider provider;
    std::string help;
    (void)parsedConfig<GWebsocketConfig>(provider, {"--show_all"}, &help);
    // The help text wraps its lines: compare with every run of white space as one blank
    const auto squeeze = [](const std::string &text) {
        std::string out;
        for(const char c : text) {
            const bool blank = c == ' ' || c == '\n' || c == '\t';
            if(not blank || out.empty() || out.back() != ' ') {
                out.push_back(blank ? ' ' : c);
            }
        }
        return out;
    };
    help = squeeze(help);
    CHECK(help.contains("--serialization_mode"));
    CHECK(help.contains("(one of BINARY or JSON)")); // the names, from the enum's table
    for(const std::string_view stale : {"TEXTMODE", "XMLMODE", "BINARYMODE (", "GEM_JSONMODE"}) {
        INFO(stale);
        CHECK_FALSE(help.contains(stale));
    }
    for(const auto mode :
        {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
        CHECK(
            parsedConfig<GWebsocketConfig>(
                provider,
                {"--serialization_mode", std::to_string(std::to_underlying(mode))}
            )
                .serialization_mode == mode
        );
    }
    CHECK_THROWS(
        parsedConfig<GWebsocketConfig>(provider, {"--serialization_mode", "0"})
    ); // 0 is no serialization mode
    CHECK_THROWS(
        parsedConfig<GWebsocketConfig>(provider, {"--serialization_mode", "2"})
    ); // nor is 2
}

// The defaults of the websocket consumer's options are those of its configuration struct: an
// option left unset leaves the consumer as a default-constructed configuration describes it. The
// port is the one exception: on the command line server and client are two processes and meet on
// CONSUMER_DEFAULT_PORT, while a configuration built in a program lets the server pick a free port.
TEST_CASE("The websocket consumer's options default to its configuration", "[launcher][options]") {
    GWebsocketProvider provider;
    const auto websocket = parsedConfig<GWebsocketConfig>(provider, {});
    const Gem::Courtier::GWebsocketConsumerConfig defaults;
    CHECK(websocket.ip == defaults.ip);
    CHECK(websocket.port == Gem::Courtier::CONSUMER_DEFAULT_PORT);
    CHECK(websocket.listen_address == defaults.listen_address);
    CHECK(websocket.serialization_mode == defaults.serialization_mode);
    CHECK(websocket.n_server_threads == defaults.n_server_threads);
    CHECK(websocket.ping_interval == defaults.ping_interval);
    CHECK(websocket.verbose_control_frames == defaults.verbose_control_frames);
    CHECK(websocket.client_prefetch_depth == defaults.client_prefetch_depth);
    CHECK(websocket.client_parallel_evaluations == defaults.client_parallel_evaluations);
    CHECK(websocket.client_first_contact_limit == defaults.client_first_contact_limit);
    CHECK(websocket.client_reconnect_limit == defaults.client_reconnect_limit);
}

// A consumer is configured by a file of its own as well as by options: every key of the file is an
// option of the same name, a missing file is written with the defaults of the command line (the
// port on which server and clients meet included), and an option given explicitly wins over the
// file, which holds otherwise.
TEST_CASE(
    "The keys of the websocket consumer's file are its options; an option wins over the file",
    "[launcher][options]"
) {
    const std::filesystem::path file(Gem::Courtier::GWebsocketConsumerConfig::CONFIG_FILE);
    GWebsocketProvider provider;
    std::filesystem::remove(file);
    std::string all;
    CHECK(
        parsedConfig<GWebsocketConfig>(provider, {"--show_all"}, &all).port ==
        Gem::Courtier::CONSUMER_DEFAULT_PORT
    );
    (void)parsedConfig<GWebsocketConfig>(provider, {});
    REQUIRE(std::filesystem::exists(file));
    const auto doc = Gem::Common::parseJsonFile(file).as_object();
    CHECK(doc.at("websocket_port").at("value").as_int64() == Gem::Courtier::CONSUMER_DEFAULT_PORT);
    std::size_t n_keys = 0;
    for(const auto &entry : doc) {
        if(entry.key() != "header") {
            INFO(entry.key());
            CHECK(all.contains("--" + std::string(entry.key()) + " "));
            ++n_keys;
        }
    }
    CHECK(n_keys == 13);

    std::filesystem::remove(file);
    GWebsocketConfig in_file{.ip = "filehost"};
    in_file.client_prefetch_depth = 3;
    Gem::Common::writeSettings(file, in_file);
    const auto websocket = parsedConfig<GWebsocketConfig>(provider, {"--prefetch_depth", "5"});
    CHECK(websocket.ip == "filehost");
    CHECK(websocket.client_prefetch_depth == 5);
    CHECK(parsedConfig<GWebsocketConfig>(provider, {}).client_prefetch_depth == 3);
    std::filesystem::remove(file);
}

// The websocket consumer's options are its configuration's description (common/GSettings.hpp):
// their names, the defaults the help text shows and which of them --help leaves out are pinned,
// because a command-line option is a contract with the user's scripts (CODING-STYLE 4.4). A
// duration is given as its count in seconds.
TEST_CASE(
    "The websocket consumer's options keep their names and defaults and listing",
    "[launcher][options]"
) {
    GWebsocketProvider provider;
    std::string help;
    std::string all;
    (void)parsedConfig<GWebsocketConfig>(provider, {"--help"}, &help);
    (void)parsedConfig<GWebsocketConfig>(provider, {"--show_all"}, &all);
    for(const std::string listed :
        {"--websocket_ip arg (=localhost)",
         "--websocket_port arg (=10000)",
         "--websocket_listen_address arg (=0.0.0.0)",
         "--serialization_mode arg (=BINARY)",
         "--n_server_threads arg (=",
         "--ping_interval arg (=00:00:15)",
         "--prefetch_depth arg (=1)",
         "--parallel_evaluations arg (=1)",
         "--first_contact_limit arg (=00:00:00)",
         "--reconnect_limit arg (=00:10:00)",
         "--client_end_grace arg (=00:01:00)"}) {
        INFO(listed);
        CHECK(help.contains(listed));
        CHECK(all.contains(listed));
    }
    for(const std::string hidden :
        {"--websocket_verbose_control_frames [=arg(=1)] (=0)",
         "--late_return_capacity_factor arg (=2)"}) {
        INFO(hidden);
        CHECK_FALSE(help.contains(hidden));
        CHECK(all.contains(hidden));
    }
    const auto websocket = parsedConfig<GWebsocketConfig>(
        provider,
        {"--ping_interval", "3", "--reconnect_limit", "0"}
    );
    CHECK(websocket.ping_interval.value == std::chrono::seconds(3));
    CHECK(websocket.client_reconnect_limit.value == std::chrono::seconds(0));
    CHECK_THROWS(parsedConfig<GWebsocketConfig>(provider, {"--ping_interval", "-1"}));
}

// --websocket_listen_address sets the address the server listens on; --websocket_ip, the server's
// address for its clients, is another option and keeps its default.
TEST_CASE("The option --websocket_listen_address sets listenAddress", "[launcher][options]") {
    GWebsocketProvider provider;
    const auto websocket =
        parsedConfig<GWebsocketConfig>(provider, {"--websocket_listen_address", "127.0.0.1"});
    CHECK(websocket.listen_address == "127.0.0.1");
    CHECK(websocket.ip == Gem::Courtier::GWebsocketConsumerConfig{}.ip);
}

/******************************************************************************/

namespace {

/**
 * @brief A fresh directory for the records of one test case; the recorder's directory is
 * restored and the directory removed at the end
 */
class GRecordDirectory {
public:
    explicit GRecordDirectory(const std::string &tag)
      : dir_(
            Gem::Common::Testing::processScratchPath("gem_launcher_record_tests") /
            (tag + "_" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))
        ) {
    }
    GRecordDirectory(const GRecordDirectory &) = delete;
    GRecordDirectory &operator=(const GRecordDirectory &) = delete;
    GRecordDirectory(GRecordDirectory &&) = delete;
    GRecordDirectory &operator=(GRecordDirectory &&) = delete;
    ~GRecordDirectory() {
        Gem::Common::Record::recorder().setDirectory(previous_);
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);
    }
    [[nodiscard]] const std::filesystem::path &path() const {
        return dir_;
    }

private:
    std::filesystem::path dir_;
    std::filesystem::path previous_ = Gem::Common::Record::recorder().directory();
};

/** @brief A consumer that evaluates in place and counts something: its end-of-run report */
class GCountingConsumer final : public Gem::Courtier::GBaseConsumerT<GSimpleContainer> {
public:
    [[nodiscard]] figures_type endOfRunFigures() const override {
        return {{"counted", 3}};
    }

private:
    void dispatch_(
        std::span<item_ptr> items,
        const Gem::Courtier::GSubmissionPolicy & /* policy */,
        std::span<Gem::Courtier::GSlotReport> /* reports */
    ) override {
        for(auto &item : items) {
            if(item && item->processingStatus() == Gem::Courtier::ProcessingStatus::DO_PROCESS) {
                item->process();
            }
        }
    }
};

using Gem::Common::Testing::linesOf;

} // namespace

TEST_CASE(
    "Launcher: --record_dir and the end-of-run report; the streams are closed at the end",
    "[launcher][record]"
) {
    const GRecordDirectory dir("normal");
    GCommandLine cl({"--record_dir", dir.path().string()});
    launcher_type launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(testModules());
    Gem::Common::Record::GStreamT<int> stream;
    CHECK(launcher.run({.produce = [&] {
        stream = Gem::Common::Record::recorder().stream<int>("launcher_records", {"n"});
        stream.append(1);
        submitEight();
        return 0;
    }}) == 0);
    // closeAll() at the end of run()
    CHECK(not stream.isOpen());
    CHECK(linesOf(dir.path() / "launcher_records.csv") == std::vector<std::string>{"n", "1"});
    // A local consumer counts nothing and writes no report (not even "threads,0", which would back up
    // the previous one with a warning in every run).
    CHECK_FALSE(std::filesystem::exists(dir.path() / "courtier.csv"));
}

TEST_CASE("Launcher: a consumer that counts records its end-of-run report", "[launcher][record]") {
    const GRecordDirectory dir("report");
    GCommandLine cl({"--record_dir", dir.path().string()});
    launcher_type launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(testModules());
    launcher.setConsumer([] { return std::make_shared<GCountingConsumer>(); });
    CHECK(launcher.run({.produce = [] { return submitEight() == 8 ? 0 : 1; }}) == 0);
    CHECK(
        linesOf(dir.path() / "courtier.csv") ==
        std::vector<std::string>{
            "consumer,counted",
            std::string(Gem::Courtier::DEFAULT_CONSUMER_MNEMONIC) + ",3"
        }
    );
}

TEST_CASE(
    "Launcher: the streams are closed and the report recorded when produce() throws",
    "[launcher][record]"
) {
    const GRecordDirectory dir("throws");
    GCommandLine cl({"--record_dir", dir.path().string()});
    launcher_type launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(testModules());
    launcher.setConsumer([] { return std::make_shared<GCountingConsumer>(); });
    Gem::Common::Record::GStreamT<int> stream;
    const std::string msg = refusalOf([&] {
        (void)launcher.run({.produce = [&] -> int {
            stream = Gem::Common::Record::recorder().stream<int>("launcher_records", {"n"});
            stream.append(2);
            throw std::runtime_error("produce failed");
        }});
    });
    CHECK(msg == "produce failed");
    CHECK(not stream.isOpen());
    CHECK(linesOf(dir.path() / "launcher_records.csv") == std::vector<std::string>{"n", "2"});
    CHECK(linesOf(dir.path() / "courtier.csv").size() == 2);
}
/******************************************************************************/
// The consumer handler makes the checks of every store kind (common's storeContributionHandler()),
// called as the loader calls them, without a .so.
namespace {

/** @brief A consumer provider that builds nothing; its name and the catalogue it sees are set */
class GProbeConsumerProvider final : public Gem::Courtier::GConsumerProviderT<GSimpleContainer> {
public:
    /**
     * @brief Names the provider and the catalogue it claims to see
     * @param name Its mnemonic @param witness The catalogue it sees; nullptr: the program's
     */
    explicit GProbeConsumerProvider(std::string name, const void *witness = nullptr)
      : name_(std::move(name))
      , witness_(witness) { /* nothing */
    }
    /** @brief The name it gives itself @return It */
    [[nodiscard]] std::string mnemonic() const override {
        return name_;
    }
    /** @brief A name for listings @return "GProbeConsumerProvider" */
    [[nodiscard]] std::string name() const override {
        return "GProbeConsumerProvider";
    }
    /** @brief Registers no options */
    void registerOptions(Gem::Common::GParserBuilder & /*gpb*/) override {
    }
    /** @brief Reads nothing @return An empty configuration */
    [[nodiscard]] std::any configuration(
        const Gem::Common::GParserBuilder & /*gpb*/,
        const std::any & /*chosen*/
    ) const override {
        return {};
    }
    /** @brief Builds no consumer @return nullptr */
    consumer_ptr setup(const Gem::Courtier::ConsumerSpec & /*spec*/) override {
        return nullptr;
    }
    /** @brief Builds no client @return nullptr */
    [[nodiscard]] client_ptr
    buildClient(const Gem::Courtier::ConsumerSpec & /*spec*/) const override {
        return nullptr;
    }
    /** @brief Has no clients @return false */
    [[nodiscard]] bool needsClient() const override {
        return false;
    }
    /** @brief The catalogue it claims to see @return It */
    [[nodiscard]] const void *storeWitness() const override {
        return witness_ != nullptr ? witness_ : GConsumerProviderT::storeWitness();
    }

private:
    std::string name_;    ///< Its mnemonic
    const void *witness_; ///< The catalogue it claims to see; nullptr: the program's
};

} // namespace

TEST_CASE("The consumer handler makes the checks of a store kind", "[launcher][reject]") {
    const auto handler = Gem::Courtier::consumerContributionHandler<GSimpleContainer>();
    const Gem::Common::GContributionContext context{
        .path = {},
        .description = "'probe'",
        .index = 0
    };
    const char *subject = typeid(GSimpleContainer).name();
    const auto catalog = Gem::Courtier::consumerCatalog<GSimpleContainer>();

    SECTION("a module that does not share the program's catalogue") {
        const GemModuleManifest *manifest = Gem::Common::singleContributionManifest<
            Gem::Courtier::GConsumerProviderPtrT<GSimpleContainer>>(
            Gem::Courtier::CONSUMER_CONTRIBUTION_KIND,
            "probe-unshared",
            [] {
                static const int OTHER_CATALOGUE = 0;
                return std::make_shared<GProbeConsumerProvider>("probe-unshared", &OTHER_CATALOGUE);
            },
            subject
        );
        REQUIRE_NOTHROW(handler.check(manifest->contributions[0], context));
        const std::string msg =
            refusalOf([&] { handler.take(manifest->contributions[0], context); });
        CHECK(msg.contains("exported symbols"));
        CHECK_FALSE(catalog->contains("probe-unshared"));
    }

    SECTION("a name the catalogue holds is refused before the module is called") {
        REQUIRE(
            catalog->setOnce("probe-taken", std::make_shared<GProbeConsumerProvider>("probe-taken"))
        );
        const GemModuleManifest *manifest = Gem::Common::singleContributionManifest<
            Gem::Courtier::GConsumerProviderPtrT<GSimpleContainer>>(
            Gem::Courtier::CONSUMER_CONTRIBUTION_KIND,
            "probe-taken",
            [] { return std::make_shared<GProbeConsumerProvider>("probe-taken"); },
            subject
        );
        const std::string msg =
            refusalOf([&] { handler.check(manifest->contributions[0], context); });
        CHECK(msg.contains("'probe-taken'"));
        CHECK(msg.contains("already registered"));
        CHECK(catalog->remove("probe-taken"));
    }

    SECTION("a good contribution joins the catalogue") {
        const GemModuleManifest *manifest = Gem::Common::singleContributionManifest<
            Gem::Courtier::GConsumerProviderPtrT<GSimpleContainer>>(
            Gem::Courtier::CONSUMER_CONTRIBUTION_KIND,
            "probe-good",
            [] { return std::make_shared<GProbeConsumerProvider>("probe-good"); },
            subject
        );
        REQUIRE_NOTHROW(handler.check(manifest->contributions[0], context));
        REQUIRE_NOTHROW(handler.take(manifest->contributions[0], context));
        CHECK(catalog->remove("probe-good"));
    }
}

/******************************************************************************/

TEST_CASE(
    "Launcher: an unknown key of the configuration file ends the run unless "
    "--ignore_unknown_keys is given",
    "[launcher]"
) {
    const auto config = Gem::Common::Testing::processScratchPath("GLauncherUnknownKey.json");
    {
        std::ofstream out(config);
        out << R"({ "consumr": { "value": "stc" } })" << '\n';
    }
    int produced = 0;
    const auto run = [&](std::vector<std::string> args) {
        GCommandLine cl(std::move(args));
        launcher_type launcher(cl.argc(), cl.argv(), config);
        launcher.setConsumerModules(testModules());
        return refusalOf([&] {
            (void)launcher.run({.produce = [&] {
                ++produced;
                return 0;
            }});
        });
    };

    const std::string msg = run({});
    CHECK(msg.contains(R"(contains the unknown key "consumr")"));
    CHECK(msg.contains(R"(Did you mean "consumer"?)"));
    CHECK(produced == 0);

    CHECK(run({"--ignore_unknown_keys"}).empty());
    CHECK(produced == 1);
    Gem::Common::GParserBuilder::resetProcessSettings();
    std::filesystem::remove(config);
}

/******************************************************************************/
// A consumer family of the test itself, registered in the catalogue for the length of one case:
// its client records the time limit it was given, and it builds no consumer

namespace {

/** @brief The configuration of the family "clientful" */
struct GClientfulConfig {
    /// The mnemonic of the family
    static constexpr std::string_view MNEMONIC = "clientful";
    /// The configuration file of the family, relative to the working directory
    static constexpr std::string_view CONFIG_FILE = "./config/GClientfulConsumer.json";
    /// A number, set with --clientful_n
    unsigned int n = 1;

    /** @brief The options @return The description */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(
            setting("clientful_n", &GClientfulConfig::n, "[clientful] n").hidden()
        );
    }
};

/** @brief A client that ends at once and records the time limit the launcher gave it */
class GRecordingClient final : public Gem::Courtier::GBaseClientT<GSimpleContainer> {
public:
    /// The limit of the last client that ran, in seconds
    static std::optional<double> &lastMaxTime() {
        static std::optional<double> max_time;
        return max_time;
    }

private:
    void run_() override {
        lastMaxTime() = this->maxTime().count();
    }
};

/** @brief A provider with a client and without a consumer */
class GClientfulProvider final
  : public Gem::Courtier::GConfiguredConsumerProviderT<GSimpleContainer, GClientfulConfig> {
public:
    // NOLINTNEXTLINE(modernize-use-string-view): an override of a virtual
    [[nodiscard]] std::string name() const override {
        return "GClientfulConsumer";
    }
    [[nodiscard]] bool needsClient() const override {
        return true;
    }
    consumer_ptr setup(const Gem::Courtier::ConsumerSpec &) override {
        return nullptr;
    }
    [[nodiscard]] client_ptr buildClient(const Gem::Courtier::ConsumerSpec &) const override {
        return std::make_shared<GRecordingClient>();
    }
};

/** @brief Registers the provider "clientful" and removes it at the end of the scope */
struct GClientfulRegistration {
    GClientfulRegistration() {
        REQUIRE(
            Gem::Courtier::consumerCatalog<GSimpleContainer>()
                ->setOnce("clientful", std::make_shared<GClientfulProvider>())
        );
    }
    GClientfulRegistration(const GClientfulRegistration &) = delete;
    GClientfulRegistration &operator=(const GClientfulRegistration &) = delete;
    GClientfulRegistration(GClientfulRegistration &&) = delete;
    GClientfulRegistration &operator=(GClientfulRegistration &&) = delete;
    ~GClientfulRegistration() {
        (void)Gem::Courtier::consumerCatalog<GSimpleContainer>()->remove("clientful");
    }
};

} // namespace

TEST_CASE("Launcher: what main() sets for the client and for the modules", "[launcher]") {
    const GClientfulRegistration registration;
    using namespace std::chrono_literals;
    const auto run = [](std::vector<std::string> args, auto prepare) {
        GRecordingClient::lastMaxTime().reset();
        GCommandLine cl(std::move(args));
        launcher_type launcher(cl.argc(), cl.argv());
        launcher.setConsumerModules(testModules());
        prepare(launcher);
        return refusalOf([&] { (void)launcher.run({.produce = [] { return 0; }}); });
    };

    SECTION("setClientMode() makes the process a client, setMaxClientTime() limits it") {
        CHECK(run({"--consumer", "clientful"}, [](launcher_type &launcher) {
                  launcher.setClientMode(true).setMaxClientTime(2.5s);
              }).empty());
        CHECK(GRecordingClient::lastMaxTime() == std::optional<double>(2.5));
    }
    SECTION("--client and --max_client_duration win over main()") {
        CHECK(run(
                  {"--consumer", "clientful", "--client", "--max_client_duration", "7"},
                  [](launcher_type &launcher) {
                      launcher.setClientMode(false).setMaxClientTime(2.5s);
                  }
        ).empty());
        CHECK(GRecordingClient::lastMaxTime() == std::optional<double>(7.));
    }
    SECTION("without setClientMode() the process is the submitter, which builds no consumer") {
        CHECK(run({"--consumer", "clientful"}, [](launcher_type &) {
              }).contains("No consumer was built for \"clientful\"."));
        CHECK_FALSE(GRecordingClient::lastMaxTime().has_value());
    }
    SECTION("setClientMode() for a consumer without clients is refused") {
        CHECK(
            run({}, [](launcher_type &launcher) {
                launcher.setClientMode(true);
            }).contains("Client mode was requested, but the consumer \"threads\" has no clients.")
        );
    }
    SECTION("a module added with addModulePath() is loaded like --module") {
        CHECK(run({}, [](launcher_type &launcher) {
                  launcher.addModulePath(GEM_LAUNCHER_TEST_FOREIGN_MODULE);
              }).contains("this program distributes Gem::Courtier::GSimpleContainer"));
    }
    SECTION("a program's own consumer that is null is refused") {
        CHECK(run({}, [](launcher_type &launcher) {
                  launcher.setConsumer([] -> launcher_type::consumer_ptr { return nullptr; });
              }).contains("No consumer was built for \"threads\"."));
    }
}

TEST_CASE("A consumer that cannot be built is refused naming its mnemonic", "[launcher]") {
    const GClientfulRegistration registration;
    CHECK(refusalOf([] {
              (void)Gem::Courtier::buildConsumer<GSimpleContainer>(
                  Gem::Courtier::ConsumerSpec{.mnemonic = "clientful"},
                  std::nullopt
              );
          }).contains("No consumer was built for \"clientful\"."));
}

TEST_CASE("Launcher: a module that cannot be loaded or does not hold its consumer", "[launcher]") {
    Gem::Common::Testing::GScratchDirectory const scratch("gem_launcher_bad_modules");
    // A file that is no shared object, and a module that holds another consumer than its name says
    std::ofstream(scratch.path() / "libgem_launcher_test_broken.so")
        << "this is no shared object\n";
    std::filesystem::copy_file(
        std::filesystem::path(GEM_LAUNCHER_TEST_MODULE_DIR) / "libgem_launcher_test_threads.so",
        scratch.path() / "libgem_launcher_test_misnamed.so"
    );
    // The copy contributes "threads": a catalogue that holds the name already would refuse it. The
    // default consumer is put back at the end, also when a check fails, for the cases that follow.
    const auto catalog = Gem::Courtier::consumerCatalog<GSimpleContainer>();
    Gem::Courtier::GConsumerProviderPtrT<GSimpleContainer> threads;
    REQUIRE(catalog->get("threads", threads));
    REQUIRE(catalog->remove("threads"));
    const Gem::Common::GScopeExitT put_back([catalog, threads] {
        (void)catalog->remove("threads"); // what the misnamed module may have contributed
        (void)catalog->setOnce("threads", threads);
    });
    const GConsumerModules modules{.directory = scratch.path(), .prefix = "libgem_launcher_test_"};
    const auto refusal = [&](const std::string &consumer) {
        return refusalOf([&] {
            (void)Gem::Courtier::consumerProvider<GSimpleContainer>(consumer, modules);
        });
    };
    const std::string broken = refusal("broken");
    CHECK(broken.contains("The module "));
    CHECK(broken.contains(
        "libgem_launcher_test_broken.so of the consumer \"broken\" could not be loaded:"
    ));
    CHECK(broken.contains("Could not load the module"));
    const std::string misnamed = refusal("misnamed");
    CHECK(misnamed.contains(
        "libgem_launcher_test_misnamed.so does not provide the consumer \"misnamed\"."
    ));
}

/******************************************************************************/
// A consumer family whose provider breaks the launcher's rules on request: it states a role that
// contradicts the client switch, or it is to have clients and builds none

namespace {

/** @brief The configuration of the family "unruly" */
struct GUnrulyConfig {
    /// The mnemonic of the family
    static constexpr std::string_view MNEMONIC = "unruly";
    /// The configuration file of the family, relative to the working directory
    static constexpr std::string_view CONFIG_FILE = "./config/GUnrulyConsumer.json";
    /// A number, set with --unruly_n
    unsigned int n = 1;

    /** @brief The options @return The description */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(setting("unruly_n", &GUnrulyConfig::n, "[unruly] n").hidden());
    }
};

/** @brief How the provider "unruly" breaks the rules */
enum class Unruly {
    CONTRARY_ROLE, ///< It states the role the client switch does not ask for
    NO_CLIENT      ///< It is to have clients, and builds none
};

/** @brief A provider that breaks one rule of the launcher, as it is told */
class GUnrulyProvider final
  : public Gem::Courtier::GConfiguredConsumerProviderT<GSimpleContainer, GUnrulyConfig> {
public:
    /** @brief @param how Which rule it breaks */
    explicit GUnrulyProvider(Unruly how)
      : how_(how) { /* nothing */
    }
    // NOLINTNEXTLINE(modernize-use-string-view): an override of a virtual
    [[nodiscard]] std::string name() const override {
        return "GUnrulyConsumer";
    }
    [[nodiscard]] bool needsClient() const override {
        return true;
    }
    [[nodiscard]] Gem::Courtier::ProcessRole
    role(const Gem::Courtier::ConsumerSpec &, bool client_requested) const override {
        const bool client = how_ == Unruly::CONTRARY_ROLE ? not client_requested : client_requested;
        return client ? Gem::Courtier::ProcessRole::CLIENT : Gem::Courtier::ProcessRole::SUBMITTER;
    }
    consumer_ptr setup(const Gem::Courtier::ConsumerSpec &) override {
        return nullptr;
    }
    [[nodiscard]] client_ptr buildClient(const Gem::Courtier::ConsumerSpec &) const override {
        return nullptr;
    }

private:
    Unruly how_; ///< Which rule it breaks
};

} // namespace

TEST_CASE("Launcher: a provider that breaks its rules is refused", "[launcher]") {
    const auto how = GENERATE(Unruly::CONTRARY_ROLE, Unruly::NO_CLIENT);
    const auto catalog = Gem::Courtier::consumerCatalog<GSimpleContainer>();
    REQUIRE(catalog->setOnce("unruly", std::make_shared<GUnrulyProvider>(how)));
    const Gem::Common::GScopeExitT unregister([catalog] { (void)catalog->remove("unruly"); });

    GCommandLine cl({"--consumer", "unruly", "--client"});
    launcher_type launcher(cl.argc(), cl.argv());
    launcher.setConsumerModules(testModules());
    int produced = 0;
    const std::string refusal = refusalOf([&] {
        (void)launcher.run({.produce = [&] {
            ++produced;
            return 0;
        }});
    });
    if(how == Unruly::CONTRARY_ROLE) {
        CHECK(refusal.contains(
            "The consumer \"unruly\" states the role SUBMITTER for this process, "
            "which contradicts the client switch"
        ));
    }
    else {
        CHECK(refusal.contains("The consumer \"unruly\" does not provide a client."));
    }
    CHECK(produced == 0);
}
