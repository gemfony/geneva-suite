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

#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard header files go here
#include <algorithm>
#include <any>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <typeinfo>
#include <utility>
#include <vector>

// Boost header files go here
#include <boost/json/object.hpp>

// Geneva header files go here
#include "common/GCommandLineParser.hpp"
#include "common/GCommonHelperFunctions.hpp" // durationFromString()
#include "common/GConfigEmission.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GModuleLoader.hpp"
#include "common/GMoveOnlyFunctionT.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GStopRequest.hpp"
#include "common/GStopwatch.hpp"       // GStopwatch, the wait for clients
#include "common/record/GRecorder.hpp" // --record_dir, closeAll() at the end of run()
#include "courtier/GBaseClientT.hpp"
#include "courtier/GConsumerModule.hpp"
#include "courtier/GConsumerProviderT.hpp"
#include "courtier/GConsumerRegistry.hpp"
#include "courtier/GConsumerSpec.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GProcessable.hpp"
#include "courtier/batch/GBackendModule.hpp" // backendContributionHandler()
#include "courtier/consumers/GMPIConsumerConfig.hpp"
#include "courtier/consumers/GMqttConsumerConfig.hpp"
#include "courtier/consumers/GStdThreadConsumerConfig.hpp"
#include "courtier/consumers/GWebsocketConsumerConfig.hpp"

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief Records the item type the launchers of this process distribute: the first launcher's,
 * for the life of the process. One consumer transports one kind of item, and a process has one
 * consumer (Invariant 5).
 * @param item_type The item type of a launcher being built
 * @throws GException if a launcher for another item type was built before
 */
void claimItemType(const std::type_info &item_type);

/// How long the submitter waits at most for the clients of --wait_for_clients (--client_wait_limit)
inline constexpr std::chrono::seconds DEFAULT_CLIENT_WAIT_LIMIT{600};

/******************************************************************************/
/**
 * @brief Where the consumer modules of an item type lie: the module of the consumer @c m is
 * @c directory/(prefix + m + suffix). The launcher loads the one of the chosen consumer if no
 * module named by the program or on the command line provides it.
 */
struct GConsumerModules {
    std::filesystem::path directory; ///< The directory of the modules
    std::string prefix;              ///< The file name before the mnemonic
    std::string suffix = ".so";      ///< The file name after the mnemonic

    /** @brief The module of a consumer @param mnemonic The consumer @return Its path */
    [[nodiscard]] std::filesystem::path moduleOf(const std::string &mnemonic) const {
        return Gem::Common::moduleFile(directory, mnemonic, prefix, suffix);
    }
    /** @brief The consumers whose modules lie in the directory @return Their mnemonics */
    [[nodiscard]] std::vector<std::string> available() const;
    /**
     * @brief Modules that lie next to the running program
     * @param prefix The file name before the mnemonic @return Their location
     */
    [[nodiscard]] static GConsumerModules besideProgram(std::string prefix);
};

/******************************************************************************/
namespace Detail {

/** @brief An error of the free functions @param what Why @return The exception to throw */
inline Gem::Common::GException consumerError(const std::string &what) {
    // NOLINTNEXTLINE(modernize-return-braced-init-list): GException's constructor is explicit
    return Gem::Common::GException(Gem::Common::GErrorStreamer() << what << '\n');
}

/**
 * @brief The new name of a consumer that was renamed, for the refusal of the old one
 * @param mnemonic A consumer that was not found @return " It is called now ...", or empty
 */
inline std::string renamedConsumer(const std::string &mnemonic) {
    for(const auto &[old_name, new_name] :
        {std::pair{"stc", "threads"}, std::pair{"beast", "websocket"}, std::pair{"gpu", "batch"}}) {
        if(mnemonic == old_name) {
            return std::string(" The consumer \"") + old_name + "\" is called \"" + new_name +
                   "\" now.";
        }
    }
    return {};
}

/**
 * @brief Writes the configuration files of courtier's consumers (--update_configs), whether
 * their modules were built or not, so that every build writes the same files
 */
inline void writeShippedConsumerFiles() {
    (void)readConsumerConfigFile<GStdThreadConsumerConfig>();
    (void)readConsumerConfigFile<GWebsocketConsumerConfig>();
    (void)readConsumerConfigFile<GMqttConsumerConfig>();
    (void)readConsumerConfigFile<Consumers::MPIConsumerConfig>();
}

} // namespace Detail

/******************************************************************************/
/**
 * @brief The consumers of an item type a program can choose: those of its catalogue and those
 * whose modules lie at @p location
 * @param location Where the consumer modules lie, if anywhere
 * @return "a, b, c", or "none"
 */
template <ProcessableItem processable_type>
[[nodiscard]] std::string consumerListing(const std::optional<GConsumerModules> &location);

/**
 * @brief The provider of a consumer: from the catalogue of the item type or, if no module loaded
 * so far provides it, from its module at @p location, which is loaded then. The launcher finds
 * its consumer this way; so does a program that builds its consumer or client without one.
 * @param mnemonic The consumer
 * @param location Where the consumer modules lie, if anywhere
 * @return The provider (never null)
 * @throws GException if no module provides the consumer or its module cannot be loaded
 */
template <ProcessableItem processable_type>
[[nodiscard]] GConsumerProviderPtrT<processable_type>
consumerProvider(const std::string &mnemonic, const std::optional<GConsumerModules> &location);

/**
 * @brief Builds the consumer of a submitter without a launcher and registers it as the process
 * consumer (GConsumerRegistryT)
 * @param spec The consumer and its configuration
 * @param location Where the consumer modules lie, if anywhere
 * @return The consumer
 * @throws GException as consumerProvider(), or if the provider builds none
 */
template <ProcessableItem processable_type>
std::shared_ptr<GBaseConsumerT<processable_type>>
buildConsumer(const ConsumerSpec &spec, const std::optional<GConsumerModules> &location);

/**
 * @brief As buildConsumer(const ConsumerSpec &, ...), from the configuration struct of the
 * consumer's family, which names the consumer @param config The configuration
 * @param location Where the consumer modules lie, if anywhere @return The consumer
 */
template <ProcessableItem processable_type, ConsumerConfig config_type>
std::shared_ptr<GBaseConsumerT<processable_type>>
buildConsumer(const config_type &config, const std::optional<GConsumerModules> &location) {
    return buildConsumer<processable_type>(
        ConsumerSpec{.mnemonic = std::string(config_type::MNEMONIC), .config = config},
        location
    );
}

/**
 * @brief Builds the client of a consumer without a launcher (the caller runs it)
 * @param spec The consumer and its configuration
 * @param location Where the consumer modules lie, if anywhere
 * @return The client
 * @throws GException as consumerProvider(), or for a consumer without clients
 */
template <ProcessableItem processable_type>
std::shared_ptr<GBaseClientT<processable_type>>
buildConsumerClient(const ConsumerSpec &spec, const std::optional<GConsumerModules> &location);

/**
 * @brief As buildConsumerClient(const ConsumerSpec &, ...), from the configuration struct of the
 * consumer's family @param config The configuration
 * @param location Where the consumer modules lie, if anywhere @return The client
 */
template <ProcessableItem processable_type, ConsumerConfig config_type>
std::shared_ptr<GBaseClientT<processable_type>>
buildConsumerClient(const config_type &config, const std::optional<GConsumerModules> &location) {
    return buildConsumerClient<processable_type>(
        ConsumerSpec{.mnemonic = std::string(config_type::MNEMONIC), .config = config},
        location
    );
}

/**
 * @brief The process consumer; if the process has none, the default consumer
 * (DEFAULT_CONSUMER_MNEMONIC) is built from its module and registered. For a producer that runs
 * without a launcher and was given no consumer.
 * @param location Where the consumer modules lie, if anywhere
 * @return The process consumer (never null)
 * @throws GException as consumerProvider()
 */
template <ProcessableItem processable_type>
std::shared_ptr<GBaseConsumerT<processable_type>>
ensureProcessConsumer(const std::optional<GConsumerModules> &location);

/******************************************************************************/
/**
 * @brief What a library that produces work (a user such as Geneva) says about itself to the
 * launcher. Every function is called in every process, in the order of the launcher's steps
 * (GLauncherT::run()); all do nothing by default.
 */
class GProducerDescriptionI { // NOLINT(cppcoreguidelines-special-member-functions)
public:
    /** @brief The (defaulted) destructor */
    virtual ~GProducerDescriptionI() = default;

    /**
     * @brief Step 2: the producer's keys of the launcher's configuration file
     * @param gpb The launcher's parser
     */
    virtual void addConfiguration(Gem::Common::GParserBuilder &gpb) {
        (void)gpb;
    }
    /**
     * @brief Step 3: options that must be known before modules are loaded
     * @param gpb The launcher's parser
     */
    virtual void addEarlyOptions(Gem::Common::GParserBuilder &gpb) {
        (void)gpb;
    }
    /**
     * @brief Step 3: what the producer accepts from a module besides consumers
     * @return One handler per kind
     */
    virtual std::vector<Gem::Common::GContributionHandler> moduleHandlers() {
        return {};
    }
    /**
     * @brief Step 3: further modules to load, from its early options and configuration
     * @return Their paths
     */
    virtual std::vector<std::filesystem::path> modulesToLoad() {
        return {};
    }
    /**
     * @brief Step 3: where the consumer modules of its item type lie, if the program did not say
     * @return Their location, or nothing
     */
    [[nodiscard]] virtual std::optional<GConsumerModules> consumerModules() const {
        return {};
    }
    /**
     * @brief Step 4: its options, in the one command line and the one help text
     * @param gpb The launcher's parser
     */
    virtual void addOptions(Gem::Common::GParserBuilder &gpb) {
        (void)gpb;
    }
    /**
     * @brief Step 6: after the parse, when the role of the process is known
     * @param role The role
     */
    virtual void configure(ProcessRole role) {
        (void)role;
    }
};

/******************************************************************************/
/**
 * @brief The start of a program that distributes items of one type: courtier owns its command
 * line, the modules, the choice of consumer, the role of the process, the client run and the
 * release of the consumer. The program says what it produces (Steps); courtier and the command
 * line say where and how it is processed.
 *
 * run() first installs the handlers of a stop request (Gem::Common::installStopHandlers()), in
 * every process: a producer that asks for it ends its work cleanly (a user such as Geneva's
 * algorithms after the current iteration); a client or MPI worker halts: it takes no new work,
 * and an evaluation whose program the request ended returns no result -- the server hands the
 * item to another client (GPeerClientT). Then it goes
 * through these steps, in every process:
 *  1. --update_configs: configuration emission is begun, the consumer is the default one, the
 *     process is the submitter (no role is asked for), and in step 8 the configuration file of
 *     every consumer is written (one per consumer: courtier's, and those of the consumer modules
 *     at the module location, which are loaded for this and build no consumer);
 *     --ignore_unknown_keys: a key of a
 *     configuration file that no parameter reads is warned about and ignored instead of ending
 *     the program (Gem::Common::GParserBuilder::setUnknownKeyIsError());
 *  2. the configuration file (keys "consumer", "modules", the description's);
 *  3. an early parse of --consumer, --module and the description's early options; the modules
 *     are loaded (configuration, addModulePath(), --module, the description's), each with the
 *     handlers of consumers and evaluation backends and the description's handlers; then, if none
 *     of them provides the chosen
 *     consumer, its module from setConsumerModules() or the description's location;
 *  4. the full parse: the launcher's, the chosen consumer's (the consumers share option names,
 *     so only the chosen one's are known), the description's and the program's options; --help
 *     and --show_all print the help text and make run() return 0, a malformed command line prints
 *     the error and the help text and makes it return 1;
 *  5. the consumer is checked (known, nothing missing, --client and --wait_for_clients only for
 *     a consumer with clients), its configuration is taken (a choice of main() or its
 *     configuration file, with the options given explicitly on top) and the role of the process
 *     is asked for;
 *  6. the description is configured; 7. prepare(role), which may end the program;
 *  8. a bystander returns 0; a client builds its client and runs it; the submitter builds the
 *     consumer (or the program's, setConsumer(make), unless --consumer names one), registers it as
 *     the process consumer,
 *     waits for the clients of --wait_for_clients (the client gate), calls produce() and releases
 *     the consumer again -- also if produce() or the gate throws; at its release a consumer that
 *     counts something records its end-of-run report (GBaseConsumerT::recordEndOfRun(), the
 *     stream "courtier"; a local consumer has none).
 *
 * However run() ends -- normally, by an exception or after a stop request -- it closes the streams
 * of the recorder (Gem::Common::Record::GRecorder::closeAll()), so their files are complete;
 * --record_dir sets the directory they are written to (default ./records).
 *
 * The client gate: with --wait_for_clients N the submitter asks its consumer every
 * 100 ms how many clients are connected (GBaseConsumerT::connectedClients()) until it
 * reports N, and throws if fewer have connected within --client_wait_limit seconds, or at once if
 * so many can never connect (GBaseConsumerT::maxClients()); a consumer that
 * cannot tell (std::nullopt) is not waited for, and the output says so. A connected client asks
 * for work at once and waits until the first batch is submitted, so no item is processed before
 * every client is there -- the condition of a measurement, and of a run whose clients must all
 * take part. Not under --update_configs. A stop request (installStopHandlers()) ends the wait:
 * the submitter then produces nothing and run() returns 0.
 *
 * A choice made in main() (setConsumer(), setClientMode(), setMaxClientTime()) loses against an
 * option given explicitly on the command line, option by option, and wins against a default.
 *
 * @tparam processable_type The item type; one per process
 */
template <ProcessableItem processable_type>
class GLauncherT {
public:
    /** @brief A consumer of this item type */
    using consumer_ptr = std::shared_ptr<GBaseConsumerT<processable_type>>;

    /** @brief What the program does, by role */
    struct Steps {
        /** Step 4: registers the program's own options into the launcher's parser */
        Gem::Common::GMoveOnlyFunctionT<void(Gem::Common::GParserBuilder &)> user_options;
        /** Step 7, every process: may end the program by returning an exit code */
        Gem::Common::GMoveOnlyFunctionT<std::optional<int>(ProcessRole)> prepare;
        /** Step 8, the submitter only: produces the work; its value is the exit code */
        Gem::Common::GMoveOnlyFunctionT<int()> produce;
    };

    /**
     * @brief Takes the command line; nothing is parsed before run()
     * @param argc The number of arguments @param argv The arguments
     * @param config_file The launcher's configuration file
     * @throws GException if a launcher for another item type was built in this process
     */
    GLauncherT(int argc, char **argv, std::filesystem::path config_file = LAUNCHER_CONFIG_FILE)
      : argc_(argc)
      , argv_(argv)
      , config_file_(std::move(config_file)) {
        claimItemType(typeid(processable_type));
    }

    /**
     * @brief Chooses the consumer and its configuration (its struct names the mnemonic)
     * @param config The configuration @return This launcher
     */
    template <ConsumerConfig config_type>
    GLauncherT &setConsumer(const config_type &config) {
        chosen_ = ConsumerSpec{.mnemonic = std::string(config_type::MNEMONIC), .config = config};
        return *this;
    }
    /**
     * @brief A consumer the program builds itself, on the submitter only (a networked consumer
     * binds its port when it is built). With --consumer on the command line it is not built: the
     * consumer named there is used. @param make Builds it @return This launcher
     */
    GLauncherT &setConsumer(Gem::Common::GMoveOnlyFunctionT<consumer_ptr()> make) {
        make_consumer_ = std::move(make);
        return *this;
    }
    /**
     * @brief Where the consumer modules of the item type lie; under --update_configs every module
     * there is loaded, so that its configuration file is written @param modules Their location
     * @return This launcher
     */
    GLauncherT &setConsumerModules(GConsumerModules modules) {
        consumer_modules_ = std::move(modules);
        return *this;
    }
    /** @brief A module to load, as with --module @param path The module @return This launcher */
    GLauncherT &addModulePath(std::filesystem::path path) {
        module_paths_.push_back(std::move(path));
        return *this;
    }
    /**
     * @brief Whether the process is a client, unless --client says it
     * @param client_mode Client or not @return This launcher
     */
    GLauncherT &setClientMode(bool client_mode) {
        client_mode_ = client_mode;
        return *this;
    }
    /**
     * @brief How long a client runs at most, unless --max_client_duration says it
     * @param max_time The time; 0: no limit @return This launcher
     */
    GLauncherT &setMaxClientTime(std::chrono::duration<double> max_time) {
        max_client_time_ = max_time;
        return *this;
    }
    /**
     * @brief Processes the items of a client instead of their own process()
     * @param processor The function @return This launcher
     */
    GLauncherT &registerItemProcessor(GItemProcessorT<processable_type> processor) {
        item_processor_ = std::move(processor);
        return *this;
    }

    /**
     * @brief Runs the program (see the class comment); once per launcher
     * @param description The producer; not owned, outlives the call
     * @param steps What the program does
     * @return 0, the value of prepare() or produce(), 1 for a malformed command line, or 1 for a
     *         client that halted on an error
     * @throws GException for a second call and for every refusal (unknown or unusable
     *         consumer, a module that cannot be loaded); whatever the program throws passes on
     *         after the consumer was released
     */
    int run(GProducerDescriptionI &description, Steps steps) {
        return run_(description, std::move(steps));
    }
    /**
     * @brief Runs a program without a producer description @param steps What it does
     * @return As run(GProducerDescriptionI &, Steps)
     */
    int run(Steps steps) {
        GProducerDescriptionI none;
        return run_(none, std::move(steps));
    }

    /**
     * @brief Whether the command line asks for the help text (--help, -h or --show_all), which run()
     * prints before anything else happens; a scan without side effects, for a program that would
     * otherwise start something first (an MPI cascade)
     * @return Whether one of the three options is given
     */
    [[nodiscard]] bool helpRequested() const {
        for(int i = 1; i < argc_; ++i) {
            const std::string_view arg(argv_[i]);
            if(arg == "--help" or arg == "-h" or arg == "--show_all") {
                return true;
            }
        }
        return false;
    }

    /** @brief The role of this process, valid once run() has asked for it @return The role */
    [[nodiscard]] ProcessRole role() const {
        return role_;
    }

private:
    /**
     * @brief See run() @param description The producer @param steps What the program does
     * @return The exit code
     */
    int run_(GProducerDescriptionI &description, Steps steps);
    /** @brief Steps 2 and 3 */
    void loadModules_(GProducerDescriptionI &description);
    /**
     * @brief The provider of the chosen consumer, its module loaded if needed
     * @param description The producer @return It
     */
    GConsumerProviderPtrT<processable_type>
    chosenProvider_(const GProducerDescriptionI &description);
    /**
     * @brief Step 8 for a client @param provider Its provider @param spec Its spec
     * @return The exit code
     */
    int runClient_(const GConsumerProviderT<processable_type> &provider, const ConsumerSpec &spec);
    /**
     * @brief Step 8 for the submitter @param provider Its provider @param spec Its spec
     * @param steps What the program does @return The exit code
     */
    int runSubmitter_(
        GConsumerProviderT<processable_type> &provider,
        const ConsumerSpec &spec,
        Steps &steps
    );
    /**
     * @brief The client gate (see the class comment) @param consumer The process consumer
     * @return false if a stop was requested while it waited
     * @throws GException if fewer than --wait_for_clients clients connect within the limit, or can
     *         connect at all
     */
    [[nodiscard]] bool waitForClients_(const GBaseConsumerT<processable_type> &consumer) const;
    /**
     * @brief The available consumers, for the help text and the refusals @param description The
     * producer @return "a, b, c"
     */
    [[nodiscard]] std::string listing_(const GProducerDescriptionI &description) const;
    /** @brief A refusal of the launcher @param what Why @return The exception to throw */
    static Gem::Common::GException refusal_(const std::string &what) {
        return Gem::Common::GException(Gem::Common::GErrorStreamer() << what << '\n');
    }

    int argc_;                          ///< The command line
    char **argv_;                       ///< The command line
    std::filesystem::path config_file_; ///< The launcher's configuration file
    bool ran_ = false;                  ///< run() was called

    // Choices made in main()
    std::optional<ConsumerSpec> chosen_;                            ///< setConsumer(config)
    Gem::Common::GMoveOnlyFunctionT<consumer_ptr()> make_consumer_; ///< setConsumer(make)
    std::optional<GConsumerModules> consumer_modules_;              ///< setConsumerModules()
    std::vector<std::filesystem::path> module_paths_;               ///< addModulePath()
    std::optional<bool> client_mode_;                               ///< setClientMode()
    std::optional<std::chrono::duration<double>> max_client_time_;  ///< setMaxClientTime()
    GItemProcessorT<processable_type> item_processor_;              ///< registerItemProcessor()

    // What run() found
    Gem::Common::GParserBuilder gpb_;       ///< The one parser of the command line and the file
    bool refresh_ = false;                  ///< --update_configs
    std::string file_consumer_;             ///< The key "consumer" of the configuration file
    std::vector<std::string> file_modules_; ///< The key "modules"
    std::string cl_consumer_;               ///< --consumer
    std::vector<std::string> cl_modules_;   ///< --module
    bool cl_client_ = false;                ///< --client
    bool cl_update_configs_ = false;      ///< --update_configs (read by configEmissionRequested())
    bool cl_ignore_unknown_keys_ = false; ///< --ignore_unknown_keys (read by commandLineHasFlag())
    Gem::Common::GHmsDuration cl_max_client_duration_; ///< --max_client_duration
    std::size_t cl_wait_for_clients_ = 0;              ///< --wait_for_clients
    Gem::Common::GHmsDuration cl_client_wait_limit_{
        DEFAULT_CLIENT_WAIT_LIMIT
    }; ///< --client_wait_limit
    std::string cl_record_dir_;                 ///< --record_dir
    std::string mnemonic_;                      ///< The chosen consumer
    ProcessRole role_ = ProcessRole::SUBMITTER; ///< The role of this process
};

/******************************************************************************/

template <ProcessableItem processable_type>
// NOLINTNEXTLINE(readability-function-size) -- the steps of the class comment, in their order; each is a few lines
int GLauncherT<processable_type>::run_(GProducerDescriptionI &description, Steps steps) {
    if(ran_) {
        throw refusal_("run() was called a second time; a launcher runs once.");
    }
    ran_ = true;
    // The streams of the recorder are closed when run() ends, however it ends: normally, by an
    // exception, or after a stop request
    const Gem::Common::GScopeExitT close_records([] {
        Gem::Common::Record::recorder().closeAll();
    });
    Gem::Common::installStopHandlers();

    // Step 1
    refresh_ = Gem::Common::configEmissionRequested(argc_, argv_);
    if(refresh_) {
        Gem::Common::beginConfigEmission();
    }
    if(Gem::Common::commandLineHasFlag(argc_, argv_, Gem::Common::IGNORE_UNKNOWN_KEYS_FLAG)) {
        Gem::Common::GParserBuilder::setUnknownKeyIsError(false);
    }

    // Steps 2 and 3
    loadModules_(description);
    const GConsumerProviderPtrT<processable_type> provider = chosenProvider_(description);

    // Step 4: every option, in one parse and one help text; of the consumers only the chosen one's
    // (they share names such as --n_threads)
    gpb_.beginCLSection(
        "Consumer options (of \"" + mnemonic_ +
            "\"; those of another consumer: --consumer <name> --help) (available consumers: " +
            listing_(description) + ")",
        "Further consumer options"
    );
    gpb_.registerCLFlag(
        "client",
        cl_client_,
        "Run as a client of a networked consumer. The MPI consumer ignores it: the role of a "
        "process follows its rank"
    );
    gpb_.registerCLParameter<Gem::Common::GHmsDuration>(
        "max_client_duration",
        cl_max_client_duration_,
        Gem::Common::GHmsDuration{},
        "0: none. The maximum run time of a client, as hh:mm:ss, mm:ss or seconds",
        Gem::Common::GCL_IMPLICIT_NOT_ALLOWED,
        Gem::Common::GHmsDuration{}
    );
    gpb_.registerCLParameter<std::size_t>(
        "wait_for_clients",
        cl_wait_for_clients_,
        static_cast<std::size_t>(0),
        "The submitter waits, before it produces anything, until its consumer reports this many "
        "connected clients (0: it does not wait). A client counts once it has asked for work on "
        "an open connection; one that has died without its connection ending counts until the "
        "transport notices the loss, and one that has connected again after such a loss counts "
        "for its old connection too until then. A consumer that cannot tell how many clients it "
        "has is not waited for; the output says so. Refused for a consumer without clients"
    );
    gpb_.registerCLParameter<Gem::Common::GHmsDuration>(
        "client_wait_limit",
        cl_client_wait_limit_,
        Gem::Common::GHmsDuration{DEFAULT_CLIENT_WAIT_LIMIT},
        "How long the submitter waits for the clients of --wait_for_clients, as hh:mm:ss, mm:ss or "
        "seconds; the program ends with an error if fewer have connected by then",
        Gem::Common::GCL_IMPLICIT_NOT_ALLOWED,
        Gem::Common::GHmsDuration{}
    );
    gpb_.registerCLParameter<std::string>(
        "record_dir",
        cl_record_dir_,
        Gem::Common::Record::recorder().directory().string(),
        "The directory into which the streams of the recorder write their files "
        "(Gem::Common::Record), "
        "created when needed; in it, a networked consumer's end-of-run report courtier.csv"
    );
    provider->registerOptions(gpb_);
    description.addOptions(gpb_);
    if(steps.user_options) {
        gpb_.beginCLSection("Program options", "Further program options");
        steps.user_options(gpb_);
    }
    try {
        if(gpb_.parseCommandLine(argc_, argv_) == Gem::Common::GCL_HELP_REQUESTED) {
            return 0;
        }
    }
    catch(const Gem::Common::GCommandLineError &e) {
        std::cerr << e.what() << '\n' << e.usage() << '\n';
        return EXIT_FAILURE;
    }
    // The two switches of step 1 are read before the parse, by their full names; the parser also
    // takes a shortened name, which step 1 has missed
    for(const auto &[flag, early, parsed] :
        {std::tuple{Gem::Common::CONFIG_EMISSION_FLAG, refresh_, cl_update_configs_},
         std::tuple{
             Gem::Common::IGNORE_UNKNOWN_KEYS_FLAG,
             Gem::Common::commandLineHasFlag(argc_, argv_, Gem::Common::IGNORE_UNKNOWN_KEYS_FLAG),
             cl_ignore_unknown_keys_
         }}) {
        if(early != parsed) {
            throw refusal_(
                "The switch " + std::string(flag) +
                " is read before the command line is parsed and must be written in full."
            );
        }
    }
    if(gpb_.givenExplicitly("record_dir")) {
        Gem::Common::Record::recorder().setDirectory(cl_record_dir_);
    }

    // Step 5: the chosen consumer and the role of this process
    if(const std::string missing = provider->missingPrerequisite(); not missing.empty()) {
        throw refusal_("The consumer \"" + mnemonic_ + "\" cannot be used: " + missing);
    }
    const bool client_requested =
        gpb_.givenExplicitly("client") ? cl_client_ : client_mode_.value_or(false);
    const bool role_at_runtime = provider->determinesRoleAtRuntime();
    if(client_requested && not refresh_ && not role_at_runtime && not provider->needsClient()) {
        throw refusal_(
            "Client mode was requested, but the consumer \"" + mnemonic_ + "\" has no clients."
        );
    }
    if(cl_wait_for_clients_ > 0 && not refresh_ && not role_at_runtime &&
       not provider->needsClient()) {
        throw refusal_(
            "--wait_for_clients was given, but the consumer \"" + mnemonic_ + "\" has no clients."
        );
    }
    const std::any chosen_config =
        chosen_ && chosen_->mnemonic == mnemonic_ ? chosen_->config : std::any{};
    const ConsumerSpec spec{
        .mnemonic = mnemonic_,
        .config = provider->configuration(gpb_, chosen_config)
    };
    role_ = refresh_ ? ProcessRole::SUBMITTER : provider->role(spec, client_requested);
    if(not role_at_runtime && (role_ == ProcessRole::SUBMITTER) == client_requested &&
       not refresh_) {
        throw refusal_(
            "The consumer \"" + mnemonic_ + "\" states the role " + Gem::Common::enumName(role_) +
            " for this process, which contradicts the client switch, although it does not "
            "determine the role at run time."
        );
    }

    // Steps 6 and 7
    description.configure(role_);
    if(steps.prepare) {
        if(const std::optional<int> code = steps.prepare(role_)) {
            return *code;
        }
    }

    // Step 8
    switch(role_) {
    case ProcessRole::BYSTANDER:
        return 0;
    case ProcessRole::CLIENT:
        return runClient_(*provider, spec);
    case ProcessRole::SUBMITTER:
        break;
    }
    const int code = runSubmitter_(*provider, spec, steps);
    return refresh_ ? 0 : code;
}

/******************************************************************************/

template <ProcessableItem processable_type>
void GLauncherT<processable_type>::loadModules_(GProducerDescriptionI &description) {
    // Step 2: the configuration file
    gpb_.registerFileParameter<std::string>(
        "consumer",
        std::string(DEFAULT_CONSUMER_MNEMONIC),
        [this](const std::string &c) { file_consumer_ = c; }
    ) << "The consumer used when none is given on the command line (--consumer).";
    gpb_.registerFileParameter<std::string>(
        "modules",
        file_modules_,
        std::vector<std::string>(),
        Gem::Common::VAR_IS_SECONDARY,
        "Modules (.so) loaded at the start, e.g. consumer or evaluation-backend modules. "
        "Repeated --module options add to this list."
    );
    description.addConfiguration(gpb_);
    // --help and --show_all write no file into the run directory: without the file, the defaults
    // are applied, which are the values a new file would hold
    if(helpRequested() and not gpb_.configFileExists(config_file_)) {
        gpb_.loadFromDocument(boost::json::object{}, config_file_);
    }
    else {
        gpb_.parseConfigFile(config_file_);
    }

    // Step 3: the options that decide which modules are loaded
    gpb_.registerCLParameter<std::string>(
        "consumer,c",
        cl_consumer_,
        std::string(),
        "The consumer that processes the items (the available ones are listed below); default: "
        "the configuration file's, " +
            std::string(DEFAULT_CONSUMER_MNEMONIC) + " if it names none"
    );
    gpb_.registerCLRepeatableParameter<std::string>(
        "module,m",
        cl_modules_,
        "A module (.so) to load at the start, e.g. a consumer's (repeatable)"
    );
    gpb_.registerCLFlag(
        std::string(Gem::Common::CONFIG_EMISSION_FLAG).substr(2),
        cl_update_configs_,
        "Write the configuration files of this program with their defaults, keep the values of "
        "present ones, and end; runs on the default consumer"
    );
    gpb_.registerCLFlag(
        std::string(Gem::Common::IGNORE_UNKNOWN_KEYS_FLAG).substr(2),
        cl_ignore_unknown_keys_,
        "A key of a configuration file that no parameter reads is warned about and ignored; "
        "without this switch it ends the program"
    );
    description.addEarlyOptions(gpb_);
    try {
        gpb_.parseKnownOptions(argc_, argv_);
    }
    catch(const Gem::Common::GCommandLineError &) { // NOLINT(bugprone-empty-catch): reported below
        // The full parse reports it, with the help text of every option
    }

    std::vector<Gem::Common::GContributionHandler> handlers{
        consumerContributionHandler<processable_type>(),
        Batch::backendContributionHandler()
    };
    for(auto &handler : description.moduleHandlers()) {
        handlers.push_back(std::move(handler));
    }
    std::vector<std::filesystem::path> paths(file_modules_.begin(), file_modules_.end());
    paths.insert(paths.end(), module_paths_.begin(), module_paths_.end());
    paths.insert(paths.end(), cl_modules_.begin(), cl_modules_.end());
    for(auto &path : description.modulesToLoad()) {
        paths.push_back(std::move(path));
    }
    for(const auto &path : paths) {
        Gem::Common::loadModule(path, handlers);
    }
}

/******************************************************************************/

template <ProcessableItem processable_type>
GConsumerProviderPtrT<processable_type>
GLauncherT<processable_type>::chosenProvider_(const GProducerDescriptionI &description) {
    const std::optional<GConsumerModules> location =
        consumer_modules_ ? consumer_modules_ : description.consumerModules();
    // The command line wins over main(), main() over the configuration file
    if(refresh_) {
        mnemonic_ = std::string(DEFAULT_CONSUMER_MNEMONIC);
        // Every consumer module at the location is loaded, so that its provider writes its
        // configuration file in step 8; none of them builds a consumer. A module that cannot be
        // loaded writes no file, and the log says so: the other files are written all the same.
        if(location) {
            for(const auto &name : location->available()) {
                try {
                    std::ignore = consumerProvider<processable_type>(name, location);
                }
                catch(const std::exception &e) {
                    GEM_LOGGER
                        << "--update_configs writes no configuration file for the consumer \""
                        << name << "\": " << e.what() << '\n'
                        << GEM_WARNING;
                }
            }
        }
    }
    else if(not cl_consumer_.empty()) {
        mnemonic_ = cl_consumer_;
    }
    else if(chosen_) {
        mnemonic_ = chosen_->mnemonic;
    }
    else {
        mnemonic_ = file_consumer_;
    }

    return consumerProvider<processable_type>(mnemonic_, location);
}

/******************************************************************************/

template <ProcessableItem processable_type>
int GLauncherT<processable_type>::runClient_(
    const GConsumerProviderT<processable_type> &provider,
    const ConsumerSpec &spec
) {
    const std::shared_ptr<GBaseClientT<processable_type>> client = provider.buildClient(spec);
    if(not client) {
        throw refusal_("The consumer \"" + mnemonic_ + "\" does not provide a client.");
    }
    if(item_processor_) {
        client->setItemProcessor(std::move(item_processor_));
    }
    client->setMaxTime(
        gpb_.givenExplicitly("max_client_duration") || not max_client_time_
            ? std::chrono::duration<double>(cl_max_client_duration_.value)
            : *max_client_time_
    );
    client->run();
    return client->terminalErrorFlagged() ? EXIT_FAILURE : 0;
}

/******************************************************************************/

template <ProcessableItem processable_type>
int GLauncherT<processable_type>::runSubmitter_(
    GConsumerProviderT<processable_type> &provider,
    const ConsumerSpec &spec,
    Steps &steps
) {
    if(refresh_) { // the files of the consumers, which are not built under --update_configs
        Detail::writeShippedConsumerFiles();
        for(const auto &p : consumerCatalog<processable_type>()->values()) {
            p->materializeConfigFiles();
        }
    }

    // A consumer named on the command line wins over the one the program builds
    const bool own_consumer = make_consumer_ && not refresh_ && cl_consumer_.empty();
    const consumer_ptr consumer = own_consumer ? make_consumer_() : provider.setup(spec);
    if(not consumer) {
        throw refusal_("No consumer was built for \"" + mnemonic_ + "\".");
    }

    auto &registry = GConsumerRegistryT<processable_type>::instance();
    registry.setConsumer(consumer);
    // Released also if produce() throws, and only if the program did not replace it
    // and then records the consumer's end-of-run report (not under --update_configs, which runs
    // nothing of its own)
    class GRelease {
    public:
        GRelease(
            GConsumerRegistryT<processable_type> &registry,
            consumer_ptr consumer,
            std::string mnemonic,
            bool report
        )
          : registry_(registry)
          , consumer_(std::move(consumer))
          , mnemonic_(std::move(mnemonic))
          , report_(report) {
        }
        GRelease(const GRelease &) = delete;
        GRelease &operator=(const GRelease &) = delete;
        GRelease(GRelease &&) = delete;
        GRelease &operator=(GRelease &&) = delete;
        ~GRelease() {
            if(report_) {
                try {
                    consumer_->recordEndOfRun(mnemonic_);
                }
                catch(const std::exception &e) {
                    GEM_LOGGER << "The end-of-run report of the consumer \"" << mnemonic_
                               << "\" could not be recorded:" << '\n'
                               << e.what() << '\n'
                               << GEM_WARNING;
                }
            }
            if(registry_.consumer() == consumer_) {
                registry_.clear();
            }
        }

    private:
        GConsumerRegistryT<processable_type> &registry_;
        consumer_ptr consumer_;
        std::string mnemonic_;
        bool report_;
    };
    const GRelease release(registry, consumer, mnemonic_, not refresh_);
    // A stop at the gate ends the program: produce() would submit work the missing clients cannot
    // take, and a run halts only after an iteration, so it would not end at once
    if(not refresh_ && not waitForClients_(*consumer)) {
        return 0;
    }
    return steps.produce ? steps.produce() : 0;
}

/******************************************************************************/

template <ProcessableItem processable_type>
bool GLauncherT<processable_type>::waitForClients_(
    const GBaseConsumerT<processable_type> &consumer
) const {
    const std::size_t wanted = cl_wait_for_clients_;
    if(wanted == 0) {
        return true;
    }
    const Gem::Common::GStopwatch waiting;
    std::optional<std::size_t> connected = consumer.connectedClients();
    if(not connected) {
        std::cout << "Waiting for clients: the consumer \"" << mnemonic_
                  << "\" cannot tell how many clients are connected; the program starts without "
                     "waiting for "
                  << wanted << " clients\n"
                  << std::flush;
        return true;
    }
    if(const auto most = consumer.maxClients(); most && *most < wanted) {
        throw refusal_(
            "--wait_for_clients asks for " + std::to_string(wanted) +
            " clients, but the consumer \"" + mnemonic_ + "\" can have " + std::to_string(*most) +
            " at most: an MPI job keeps the ranks it was started with, and one of them submits the "
            "work. Start the job with more processes, or wait for fewer clients."
        );
    }
    std::cout << "Waiting for " << wanted << " clients (at most " << cl_client_wait_limit_ << ")\n"
              << std::flush;
    while(*connected < wanted) {
        if(Gem::Common::stopRequested()) {
            std::cout << "Waiting for clients: a stop was requested with " << *connected << " of "
                      << wanted << " clients connected; nothing is produced\n"
                      << std::flush;
            return false;
        }
        if(waiting.elapsed() >= cl_client_wait_limit_.value) {
            throw refusal_(
                "only " + std::to_string(*connected) + " of " + std::to_string(wanted) +
                " clients connected within the limit of " +
                std::format(
                    "{}",
                    std::chrono::duration<double>(cl_client_wait_limit_.value).count()
                ) +
                " s (--client_wait_limit)"
            );
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
        connected = consumer.connectedClients().value_or(0);
    }
    // Formatted apart, so that std::cout keeps its precision for what the program prints
    std::cout << "Waiting for clients: " << *connected << " of " << wanted
              << " clients connected after " << std::format("{:.1f}", waiting.elapsedSeconds())
              << " s\n"
              << std::flush;
    return true;
}

/******************************************************************************/

template <ProcessableItem processable_type>
std::string GLauncherT<processable_type>::listing_(const GProducerDescriptionI &description) const {
    return consumerListing<processable_type>(
        consumer_modules_ ? consumer_modules_ : description.consumerModules()
    );
}

/******************************************************************************/
// The free functions

template <ProcessableItem processable_type>
std::string consumerListing(const std::optional<GConsumerModules> &location) {
    std::vector<std::string> names;
    for(const auto &p : consumerCatalog<processable_type>()->values()) {
        names.push_back(p->mnemonic());
    }
    if(location) {
        for(auto &name : location->available()) {
            names.push_back(std::move(name));
        }
    }
    std::ranges::sort(names);
    const auto [first, last] = std::ranges::unique(names);
    names.erase(first, last);
    const auto result =
        names | std::views::join_with(std::string_view(", ")) | std::ranges::to<std::string>();
    return result.empty() ? "none" : result;
}

template <ProcessableItem processable_type>
GConsumerProviderPtrT<processable_type>
consumerProvider(const std::string &mnemonic, const std::optional<GConsumerModules> &location) {
    const auto catalog = consumerCatalog<processable_type>();
    if(not catalog->contains(mnemonic)) {
        if(not location) {
            throw Detail::consumerError(
                "No module provides the consumer \"" + mnemonic +
                "\" (available: " + consumerListing<processable_type>(location) +
                "). Name its module with --module." + Detail::renamedConsumer(mnemonic)
            );
        }
        const std::filesystem::path module = location->moduleOf(mnemonic);
        if(not std::filesystem::exists(module)) {
            throw Detail::consumerError(
                "The consumer \"" + mnemonic + "\" is not available: its module " +
                module.string() +
                " does not exist (available: " + consumerListing<processable_type>(location) +
                ")." + Detail::renamedConsumer(mnemonic)
            );
        }
        try {
            Gem::Common::loadModule(
                module,
                std::array{consumerContributionHandler<processable_type>()}
            );
        }
        catch(const std::exception &e) {
            throw Detail::consumerError(
                "The module " + module.string() + " of the consumer \"" + mnemonic +
                "\" could not be loaded:\n" + e.what()
            );
        }
        if(not catalog->contains(mnemonic)) {
            throw Detail::consumerError(
                "The module " + module.string() + " does not provide the consumer \"" + mnemonic +
                "\"."
            );
        }
    }
    GConsumerProviderPtrT<processable_type> provider;
    catalog->get(mnemonic, provider);
    return provider;
}

template <ProcessableItem processable_type>
std::shared_ptr<GBaseConsumerT<processable_type>>
buildConsumer(const ConsumerSpec &spec, const std::optional<GConsumerModules> &location) {
    std::shared_ptr<GBaseConsumerT<processable_type>> consumer =
        consumerProvider<processable_type>(spec.mnemonic, location)->setup(spec);
    if(not consumer) {
        throw Detail::consumerError("No consumer was built for \"" + spec.mnemonic + "\".");
    }
    GConsumerRegistryT<processable_type>::instance().setConsumer(consumer);
    return consumer;
}

template <ProcessableItem processable_type>
std::shared_ptr<GBaseClientT<processable_type>>
buildConsumerClient(const ConsumerSpec &spec, const std::optional<GConsumerModules> &location) {
    std::shared_ptr<GBaseClientT<processable_type>> client =
        consumerProvider<processable_type>(spec.mnemonic, location)->buildClient(spec);
    if(not client) {
        throw Detail::consumerError(
            "The consumer \"" + spec.mnemonic + "\" does not provide a client."
        );
    }
    return client;
}

template <ProcessableItem processable_type>
std::shared_ptr<GBaseConsumerT<processable_type>>
ensureProcessConsumer(const std::optional<GConsumerModules> &location) {
    return GConsumerRegistryT<processable_type>::instance().ensureConsumer([&location] {
        const std::string mnemonic(DEFAULT_CONSUMER_MNEMONIC);
        std::shared_ptr<GBaseConsumerT<processable_type>> consumer =
            consumerProvider<processable_type>(mnemonic, location)
                ->setup(ConsumerSpec{.mnemonic = mnemonic});
        if(not consumer) {
            throw Detail::consumerError("No consumer was built for \"" + mnemonic + "\".");
        }
        return consumer;
    });
}

/******************************************************************************/

} /* namespace Gem::Courtier */
