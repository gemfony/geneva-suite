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
 * @brief Tests of the configuration structs of the consumer families
 * (courtier/consumers/G*Config.hpp) and of the thread-pool consumer built from its struct.
 */

// The configuration structs must be usable without the consumers: a program names a consumer
// by its struct. If one of the headers pulls in Boost.Asio, Beast or MPI, this file does not
// compile. (Every Boost.Asio header defines BOOST_ASIO_VERSION, every Beast header
// BOOST_BEAST_VERSION, mpi.h MPI_VERSION.)
#include "courtier/consumers/GMPIConsumerConfig.hpp"
#include "courtier/consumers/GMqttConsumerConfig.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "courtier/consumers/GWebsocketConsumerConfig.hpp"
#include "courtier/mpi/GMPICascadeConfig.hpp" // read by programs and tests without MPI

#if defined(BOOST_ASIO_VERSION) || defined(BOOST_BEAST_VERSION)
#error "A consumer configuration header includes Boost.Asio or Boost.Beast"
#endif
#ifdef MPI_VERSION
#error "A consumer configuration header includes MPI"
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <atomic>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "GDemoProcessingContainers.hpp"
#include "GLateCapacityTestSupport.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GExceptions.hpp"
#include "common/concurrency/GCompletionLatch.hpp"
#include "common/testing/GSettingsKeyTests.hpp"
#include "common/testing/GStandardTests.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GConsumerSpec.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GProcessingContainerT.hpp"
#include "courtier/GSubmissionPolicy.hpp"
#include "courtier/batch/GBatchConsumerConfig.hpp"
#include "courtier/batch/GCUDABackendConfig.hpp"
#include "courtier/batch/GProgramBackendT.hpp"
#include "courtier/consumers/GNetworkedConsumerConfig.hpp"
#include "courtier/consumers/GPeerClientConfig.hpp"
#include "courtier/consumers/GStdThreadConsumerT.hpp"
#include "courtier/consumers/GWebsocketConsumerT.hpp"

using Gem::Courtier::GMqttConsumerConfig;
using Gem::Courtier::GStdThreadConsumerConfig;
using Gem::Courtier::GWebsocketConsumerConfig;
using Gem::Courtier::Consumers::MPIConsumerConfig;

/******************************************************************************/
// The structs are plain, copyable aggregates and name the mnemonic of their family.
static_assert(std::is_aggregate_v<GStdThreadConsumerConfig>);
static_assert(std::is_aggregate_v<GWebsocketConsumerConfig>);
static_assert(std::copyable<GStdThreadConsumerConfig>);
static_assert(std::copyable<GWebsocketConsumerConfig>);
static_assert(GStdThreadConsumerConfig::MNEMONIC == "threads");
static_assert(GWebsocketConsumerConfig::MNEMONIC == "websocket");
static_assert(std::is_aggregate_v<MPIConsumerConfig>);
static_assert(std::copyable<MPIConsumerConfig>);
static_assert(MPIConsumerConfig::MNEMONIC == "mpi");
static_assert(std::is_aggregate_v<GMqttConsumerConfig>);
static_assert(std::copyable<GMqttConsumerConfig>);
static_assert(GMqttConsumerConfig::MNEMONIC == "mqtt");

namespace {

/******************************************************************************/
/**
 * A work item that records the thread it was processed on, in a set shared by all items, and
 * then registers a result. With a rendezvous it waits until as many items as the rendezvous counts
 * are processed at the same time, which only as many worker threads can do.
 */
class GThreadProbe : public Gem::Courtier::GProcessingContainerT<GThreadProbe, double> {
    ///////////////////////////////////////////////////////////////////////

    friend struct Gem::Weft::GAccess;
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamedBase<Gem::Courtier::GProcessingContainerT<GThreadProbe, double>>(
            ar,
            "GProcessingContainerT_ThreadProbe",
            *this
        );
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief What all items of one test share: the ids of the threads that processed them */
    struct Seen {
        std::mutex mutex;              ///< Guards ids
        std::set<std::thread::id> ids; ///< The threads that processed an item
        /// Where the items meet, if they must run at the same time (not owned)
        Gem::Common::Concurrency::GCompletionLatch *rendezvous = nullptr;
        std::atomic<int> missed{0}; ///< Items that waited in vain for the others at the rendezvous
    };

    /**
     * @brief An item due for processing that records into @p seen
     * @param seen Where the thread is recorded
     */
    explicit GThreadProbe(Seen *seen)
      : seen_(seen) {
        this->mark_as_due_for_processing();
    }
    /** @brief For deserialization only */
    GThreadProbe() = default;

private:
    /** @brief Records the thread, takes a little time, and registers a result */
    void process_([[maybe_unused]] const std::vector<double> &res_vec) final {
        {
            const std::scoped_lock lock(seen_->mutex);
            seen_->ids.insert(std::this_thread::get_id());
        }
        if(seen_->rendezvous != nullptr) {
            seen_->rendezvous->count_down();
            if(not seen_->rendezvous->wait_for(std::chrono::seconds(2))) {
                ++seen_->missed;
            }
        }
        else {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        this->registerResult(0, 1.);
    }

    Seen *seen_ = nullptr; ///< Where the thread is recorded (not owned)
};

using probe_ptr = std::unique_ptr<GThreadProbe>;

/**
 * @brief Runs @p n items through @p consumer and returns how many were processed
 * @param consumer The consumer
 * @param seen Where the items record their threads
 * @param n The number of items
 * @return The number of processed items
 */
std::size_t runBatch(
    Gem::Courtier::GStdThreadConsumerT<GThreadProbe> &consumer,
    GThreadProbe::Seen &seen,
    std::size_t n
) {
    std::vector<probe_ptr> batch;
    batch.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        batch.push_back(std::make_unique<GThreadProbe>(&seen));
    }
    consumer.processBatch(
        std::span<probe_ptr>(batch.data(), batch.size()),
        Gem::Courtier::GSubmissionPolicy::allValues()
    );
    std::size_t n_processed = 0;
    for(const auto &item : batch) {
        if(item && item->is_processed()) {
            ++n_processed;
        }
    }
    return n_processed;
}

} // anonymous namespace

/******************************************************************************/
// The defaults are a contract with the users' configuration files and scripts: a red means a
// default changed, which every run that relies on it would feel without a word
TEST_CASE("the defaults of the consumer configurations", "[courtier][config]") {
    const GStdThreadConsumerConfig threads{};
    CHECK(threads.n_threads == 0);

    const GWebsocketConsumerConfig websocket{};
    CHECK(websocket.ip == "localhost");
    CHECK(websocket.port == 0);
    CHECK(websocket.serialization_mode == Gem::Common::SerializationMode::BINARY);
    CHECK(websocket.n_server_threads == Gem::Courtier::CONSUMER_SERVER_THREADS);
    CHECK(websocket.ping_interval.value == Gem::Courtier::CONSUMER_PING_INTERVAL);
    CHECK_FALSE(websocket.verbose_control_frames);
    CHECK(websocket.client_prefetch_depth == 1);
    // The server listens on every IPv4 interface
    CHECK(websocket.listen_address == "0.0.0.0");

    // The MQTT consumer meets its clients on a broker on this host, under the prefix "gem"
    const GMqttConsumerConfig mqtt{};
    CHECK(mqtt.ip == "127.0.0.1");
    CHECK(mqtt.port == 1883);
    CHECK(mqtt.topic_prefix == "gem");
    CHECK(mqtt.ping_interval.value == Gem::Courtier::CONSUMER_PING_INTERVAL);
    CHECK(mqtt.client_prefetch_depth == 1);
    CHECK(mqtt.client_parallel_evaluations == 1);

    // The MPI consumer's sessions run on two threads unless told otherwise (one more thread polls),
    // and its client fetches the next item while it evaluates one
    const MPIConsumerConfig mpi{};
    CHECK(mpi.n_server_threads == 2);
    CHECK(mpi.serialization_mode == Gem::Common::SerializationMode::BINARY);
    CHECK(mpi.client_prefetch_depth == 2);
    CHECK(mpi.client_parallel_evaluations == 1);
    CHECK(mpi.client_first_contact_limit.value == std::chrono::seconds(0));
    CHECK(mpi.ping_interval.value == Gem::Courtier::CONSUMER_PING_INTERVAL);
}

/******************************************************************************/
// A red means the thread-pool consumer ignores n_threads: a user's machine is under- or
// over-subscribed
TEST_CASE(
    "the thread-pool consumer runs as many worker threads as its configuration says",
    "[courtier][config]"
) {
    SECTION("one thread") {
        GThreadProbe::Seen seen;
        const auto consumer = std::make_shared<Gem::Courtier::GStdThreadConsumerT<GThreadProbe>>(
            GStdThreadConsumerConfig{.n_threads = 1}
        );
        CHECK(runBatch(*consumer, seen, 16) == 16);
        CHECK(seen.ids.size() == 1);
        // A local consumer has no clients: GBaseConsumerT's answer
        CHECK(consumer->connectedClients() == std::optional<std::size_t>{0});
    }

    SECTION("four threads") {
        // Four items that each wait for the other three: they complete together only on four
        // worker threads at once. A consumer that ran fewer would make them wait in vain.
        constexpr std::size_t N = 4;
        Gem::Common::Concurrency::GCompletionLatch rendezvous(N);
        GThreadProbe::Seen seen;
        seen.rendezvous = &rendezvous;
        const auto consumer = std::make_shared<Gem::Courtier::GStdThreadConsumerT<GThreadProbe>>(
            GStdThreadConsumerConfig{.n_threads = N}
        );
        CHECK(runBatch(*consumer, seen, N) == N);
        CHECK(seen.missed.load() == 0);
        CHECK(seen.ids.size() == N);
    }

    SECTION("built without arguments") {
        GThreadProbe::Seen seen;
        const auto consumer = std::make_shared<Gem::Courtier::GStdThreadConsumerT<GThreadProbe>>();
        CHECK(runBatch(*consumer, seen, 16) == 16);
        CHECK_FALSE(seen.ids.empty());
    }
}

/******************************************************************************/
// A spec carries the configuration struct of its family in a std::any. configOf() is the one way a
// provider reads it: an empty spec means the family's defaults, and the struct of another family is
// refused with a message that says what was expected and what was found -- not with the
// std::bad_any_cast that std::any_cast would throw.
TEST_CASE("configOf() gives the defaults for an empty configuration", "[courtier][config]") {
    using Gem::Courtier::configOf;
    using Gem::Courtier::ConsumerSpec;

    const GWebsocketConsumerConfig reference{};
    const auto defaults = configOf<GWebsocketConsumerConfig>(ConsumerSpec{.mnemonic = "websocket"});
    CHECK(defaults.ip == reference.ip);
    CHECK(defaults.port == reference.port);
    CHECK(defaults.n_server_threads == reference.n_server_threads);
    CHECK(defaults.ping_interval == reference.ping_interval);
    CHECK(defaults.client_prefetch_depth == reference.client_prefetch_depth);

    const ConsumerSpec carried{
        .mnemonic = "websocket",
        .config = GWebsocketConsumerConfig{.ip = "server", .port = 4711}
    };
    CHECK(configOf<GWebsocketConsumerConfig>(carried).ip == "server");
    CHECK(configOf<GWebsocketConsumerConfig>(carried).port == 4711);
}

/******************************************************************************/
TEST_CASE("configOf() refuses the configuration of another family", "[courtier][config]") {
    const Gem::Courtier::ConsumerSpec mismatched{
        .mnemonic = "websocket",
        .config = GStdThreadConsumerConfig{.n_threads = 2}
    };
    std::string message;
    try {
        (void)Gem::Courtier::configOf<GWebsocketConsumerConfig>(mismatched);
    }
    catch(const Gem::Common::GException &e) {
        message = e.what();
    }
    REQUIRE_FALSE(message.empty());
    CHECK(message.contains("\"websocket\""));
    CHECK(message.contains("Gem::Courtier::GWebsocketConsumerConfig"));
    CHECK(message.contains("Gem::Courtier::GStdThreadConsumerConfig"));
}

/******************************************************************************/
// The default consumer is the thread-pool consumer, by the mnemonic of its struct; the family
// structs satisfy the concept the typed front door is constrained on, a plain value does not.
static_assert(Gem::Courtier::DEFAULT_CONSUMER_MNEMONIC == GStdThreadConsumerConfig::MNEMONIC);
static_assert(Gem::Courtier::ConsumerConfig<GStdThreadConsumerConfig>);
static_assert(Gem::Courtier::ConsumerConfig<GWebsocketConsumerConfig>);
static_assert(Gem::Courtier::ConsumerConfig<MPIConsumerConfig>);
static_assert(not Gem::Courtier::ConsumerConfig<int>);

/******************************************************************************/
// The configuration of the MPI cascade (courtier/mpi/GMPICascadeConfig.hpp): its three keys, the
// group size and the two poll pauses, are read from a file that is written with their defaults if
// it is absent; a file that cannot be parsed is refused, never replaced by the defaults.

TEST_CASE(
    "the configuration of the MPI cascade is read from its file",
    "[courtier][config][cascade]"
) {
    const auto dir = Gem::Common::Testing::scratchDirectory("gem_cascade_config_load");

    SECTION("an absent file is written with the default group size") {
        const auto file = dir / "config" / "GMPICascade.json";
        Gem::Courtier::GMPICascadeConfig config;
        config = Gem::Common::readSettings(file.string(), config);
        CHECK(config.group_size == Gem::Courtier::MPI_CASCADE_DEFAULT_GROUP_SIZE);
        CHECK(config.group_size == 4);
        REQUIRE(std::filesystem::exists(file));
        const std::string text = Gem::Common::loadTextDataFromFile(file);
        CHECK(text.contains("\"sub_client_group_size\""));
        CHECK(text.contains("\"sub_client_poll_pause_min_us\""));
        CHECK(text.contains("\"sub_client_poll_pause_max_us\""));
        Gem::Courtier::GMPICascadeConfig reread{.group_size = 0};
        reread = Gem::Common::readSettings(file.string(), reread);
        CHECK(reread.group_size == 4);
    }

    SECTION("a file with a group size of 3 gives 3") {
        const auto file = dir / "three.json";
        std::ofstream(file) << R"({ "sub_client_group_size": { "value": 3 } })";
        Gem::Courtier::GMPICascadeConfig config;
        config = Gem::Common::readSettings(file.string(), config);
        CHECK(config.group_size == 3);
        CHECK(config.pause_min == Gem::Courtier::MPI_PEER_POLL_PAUSE_MIN);
        CHECK(config.pause_max == Gem::Courtier::MPI_PEER_POLL_PAUSE_MAX);
    }

    SECTION("a file with the two poll pauses gives them") {
        const auto file = dir / "pauses.json";
        std::ofstream(file) << R"({ "sub_client_poll_pause_min_us": { "value": 20 },
                                    "sub_client_poll_pause_max_us": { "value": 400 } })";
        Gem::Courtier::GMPICascadeConfig config;
        config = Gem::Common::readSettings(file.string(), config);
        CHECK(config.pause_min == std::chrono::microseconds(20));
        CHECK(config.pause_max == std::chrono::microseconds(400));
        CHECK(config.group_size == Gem::Courtier::MPI_CASCADE_DEFAULT_GROUP_SIZE);
    }

    SECTION("a file that cannot be parsed is refused") {
        const auto file = dir / "broken.json";
        std::ofstream(file) << "{ this is not JSON";
        const Gem::Courtier::GMPICascadeConfig config;
        CHECK_THROWS_AS(
            (void)Gem::Common::readSettings(file.string(), config),
            Gem::Common::GException
        );
    }

    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

TEST_CASE(
    "the configuration of the MPI cascade refuses what a cascade cannot use",
    "[courtier][config][cascade]"
) {
    using Catch::Matchers::ContainsSubstring;
    using Gem::Courtier::GMPICascadeConfig;
    using std::chrono::microseconds;
    CHECK_NOTHROW(GMPICascadeConfig{}.check());
    CHECK_THROWS_WITH(
        GMPICascadeConfig{.group_size = 0}.check(),
        ContainsSubstring("The group size of the MPI cascade (sub_client_group_size) is 0")
    );
    CHECK_THROWS_WITH(
        GMPICascadeConfig{.pause_min = microseconds(0)}.check(),
        ContainsSubstring("sub_client_poll_pause_min_us is 0 and")
    );
    // An unknown layout, the value that check() refuses
    CHECK_THROWS_WITH(
        (GMPICascadeConfig{.layout = (static_cast<Gem::Courtier::GMPICascadeLayout>(7))}.check()),
        ContainsSubstring("The layout of the MPI cascade has the unknown value 7")
    );
    CHECK_THROWS_WITH(
        (GMPICascadeConfig{.pause_min = microseconds(20), .pause_max = microseconds(10)}.check()),
        ContainsSubstring(
            "sub_client_poll_pause_min_us is 20 and sub_client_poll_pause_max_us is 10"
        )
    );
    CHECK_NOTHROW((GMPICascadeConfig{
        .group_size = 1,
        .pause_min = microseconds(1),
        .pause_max = microseconds(1)
    }
                       .check()));
}

/******************************************************************************/
// A configuration file that still holds a key of an earlier version is refused with the key's
// name now. Guards against a renamed key that a user's file holds being taken for a typo.
TEST_CASE(
    "Consumer configurations: a key of an earlier version is refused with its new name",
    "[courtier][config]"
) {
    using Catch::Matchers::ContainsSubstring;
    const auto path = Gem::Common::Testing::processScratchPath("gem_former_keys.json");
    for(const auto &[former, key] :
        {std::pair<std::string, std::string>{"n_threads", "n_server_threads"},
         std::pair<std::string, std::string>{"clientPrefetchDepth", "prefetch_depth"}}) {
        INFO(former);
        std::filesystem::remove(path);
        std::ofstream(path) << R"({ ")" << former << R"(": { "value": 2 } })";
        CHECK_THROWS_WITH(
            Gem::Common::readSettings<Gem::Courtier::GWebsocketConsumerConfig>(path),
            ContainsSubstring("\"" + former + "\"") &&
                ContainsSubstring("is called \"" + key + "\" now")
        );
    }
    std::filesystem::remove(path);
    std::ofstream(path) << R"({ "n_threads": { "value": 2 } })";
    CHECK_THROWS_WITH(
        Gem::Common::readSettings<MPIConsumerConfig>(path),
        ContainsSubstring("is called \"n_server_threads\" now")
    );
    CHECK_THROWS_WITH(
        Gem::Common::readSettings<GMqttConsumerConfig>(path),
        ContainsSubstring("is called \"n_server_threads\" now")
    );
    std::filesystem::remove(path);
    std::ofstream(path) << R"({ "mqtt_topic": { "value": "gem" } })";
    CHECK_THROWS_WITH(
        Gem::Common::readSettings<GMqttConsumerConfig>(path),
        ContainsSubstring("is called \"mqtt_topic_prefix\" now")
    );
    std::filesystem::remove(path);
    std::ofstream(path) << R"({ "nThreads": { "value": 2 } })";
    CHECK_THROWS_WITH(
        Gem::Common::readSettings<Gem::Courtier::GStdThreadConsumerConfig>(path),
        ContainsSubstring("is called \"n_threads\" now")
    );
    std::filesystem::remove(path);
}

// The key a user writes reaches the member it names: of two members of one type exchanged between
// their keys the configuration would take each value for the other, without a word.
TEST_CASE("each key of courtier's configurations holds its member", "[courtier][config]") {
    using namespace Gem::Courtier;
    using namespace Gem::Courtier::Consumers;
    using Gem::Common::Testing::checkSettingKeys;
    {
        using S = GSubmissionPolicy;
        checkSettingKeys<S>(
            std::pair("min_evaluated_share", &S::min_evaluated_share),
            std::pair("overdue_basis", &S::overdue_basis),
            std::pair("overdue_factor", &S::overdue_factor),
            std::pair("overdue_after", &S::overdue_after),
            std::pair("max_copies", &S::max_copies),
            std::pair("on_copies_used_up", &S::on_copies_used_up),
            std::pair("max_failed_retries", &S::max_failed_retries),
            std::pair("keep_late_returns", &S::keep_late_returns)
        );
    }
    {
        using S = Batch::GBatchConsumerConfig;
        checkSettingKeys<S>(std::pair("backend", &S::backend));
    }
    {
        using S = Batch::GCUDABackendConfig;
        checkSettingKeys<S>(
            std::pair("kernel_path", &S::kernel_path),
            std::pair("kernel_entry", &S::kernel_entry),
            std::pair("device_id", &S::device_id),
            std::pair("block_x", &S::block_x)
        );
    }
    {
        using S = Batch::GProgramBackendConfig;
        checkSettingKeys<S>(
            std::pair("program_name", &S::program_name),
            std::pair("custom_options", &S::custom_options),
            std::pair("remove_exec_temporaries", &S::remove_exec_temporaries),
            std::pair("evaluation_time_limit", &S::evaluation_time_limit),
            std::pair("output_silence_limit", &S::output_silence_limit),
            std::pair("end_on_stop_request", &S::end_on_stop_request)
        );
    }
    {
        using S = GStdThreadConsumerConfig;
        checkSettingKeys<S>(std::pair("n_threads", &S::n_threads));
    }
    {
        using S = GNetworkedConsumerConfig;
        checkSettingKeys<S>(
            std::pair("late_return_capacity_factor", &S::late_return_capacity_factor)
        );
    }
    {
        using S = PeerClientConfig<1>;
        checkSettingKeys<S, GNetworkedConsumerConfig>(
            std::pair("prefetch_depth", &S::client_prefetch_depth),
            std::pair("parallel_evaluations", &S::client_parallel_evaluations),
            std::pair("first_contact_limit", &S::client_first_contact_limit),
            std::pair("client_end_grace", &S::client_end_grace)
        );
    }
    {
        using S = MPIConsumerConfig;
        checkSettingKeys<S, PeerClientConfig<2>>(
            std::pair("n_server_threads", &S::n_server_threads),
            std::pair("serialization_mode", &S::serialization_mode),
            std::pair("ping_interval", &S::ping_interval)
        );
    }
    {
        using S = GMqttConsumerConfig;
        checkSettingKeys<S, PeerClientConfig<1>>(
            std::pair("mqtt_ip", &S::ip),
            std::pair("mqtt_port", &S::port),
            std::pair("mqtt_topic_prefix", &S::topic_prefix),
            std::pair("serialization_mode", &S::serialization_mode),
            std::pair("n_server_threads", &S::n_server_threads),
            std::pair("ping_interval", &S::ping_interval),
            std::pair("reconnect_limit", &S::client_reconnect_limit)
        );
    }
    {
        using S = GWebsocketConsumerConfig;
        checkSettingKeys<S, PeerClientConfig<1>>(
            std::pair("websocket_ip", &S::ip),
            std::pair("websocket_port", &S::port),
            std::pair("websocket_listen_address", &S::listen_address),
            std::pair("serialization_mode", &S::serialization_mode),
            std::pair("n_server_threads", &S::n_server_threads),
            std::pair("ping_interval", &S::ping_interval),
            std::pair("websocket_verbose_control_frames", &S::verbose_control_frames),
            std::pair("reconnect_limit", &S::client_reconnect_limit)
        );
    }
    {
        using S = GMPICascadeConfig;
        checkSettingKeys<S>(
            std::pair("sub_client_group_size", &S::group_size),
            std::pair("sub_client_poll_pause_min_us", &S::pause_min),
            std::pair("sub_client_poll_pause_max_us", &S::pause_max)
        );
    }
}

// How many late returns a consumer keeps is a multiple of the population, from the configuration
// of its family. A consumer that did not take the value over would keep another number, and no
// other sign of it would be seen. (The MQTT consumer is asked in GCourtierMqttConsumerTests, the
// MPI consumer in GCourtierMpiExerciser.)
TEST_CASE("the websocket consumer keeps as many late returns as configured", "[courtier][config]") {
    for(const auto &[factor, expected] :
        std::vector<std::pair<double, std::size_t>>{{0.25, 1}, {0.5, 2}, {2., 4}}) {
        GWebsocketConsumerConfig config;
        config.late_return_capacity_factor = factor;
        Gem::Courtier::GWebsocketConsumerT<Gem::Courtier::GFaultyContainer> consumer(config);
        CHECK(Gem::Courtier::Tests::keptLateReturns(consumer, 4) == expected);
    }
}
