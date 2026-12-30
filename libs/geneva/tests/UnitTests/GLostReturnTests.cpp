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
 * An evolutionary algorithm over a networked consumer (the server's shell GPeerConsumerT on the
 * in-process transport of courtier's tests) whose returns are lost: a return a copy repairs, one
 * left outstanding whose slot is filled, one outstanding for a parent (replaced as well),
 * one that arrives after its iteration, and an individual taken out of processing. After
 * each, every checkpoint holds evaluated individuals only, and a run resumed from it evaluates none
 * of them again.
 *
 * The client is a real GPeerClientT that evaluates one item at a time, so its returns arrive in the
 * order the items were handed out: within the first iteration the n-th return is the one of slot n.
 * The cases about a copy run two clients, since a copy never goes to the client that holds the item.
 * Which return is lost is decided by its number (GLossScript), never by a time. The algorithm's
 * time limit (checkpointingEA()) only ends the batch of a lost return: it lies far above the time
 * an in-process return takes, also on a loaded host, so that no return the script lets through is
 * missed.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <boost/asio/any_io_executor.hpp>

#include "GInProcessPeer.hpp"
#include "GInProcessTestSupport.hpp"
#include "common/GHmsDuration.hpp"
#include "common/GLogger.hpp"
#include "common/GScopeExitT.hpp"
#include "common/testing/GCapturedLog.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GCommandContainerT.hpp"
#include "courtier/GConsumerRegistry.hpp"
#include "courtier/consumers/GNetworkedConsumerConfig.hpp"
#include "courtier/consumers/GPeerConsumerT.hpp"
#include "courtier/transport/GPeerClientT.hpp"
#include "courtier/transport/GPeerI.hpp"
#include "geneva/GFaultInjector.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"

#include "GOptimizationAlgorithmBaseTestAccess.hpp"

using Gem::Tests::populationOf;

namespace Fs = std::filesystem;
namespace Genome = Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Courtier::GFrameKind;
using Gem::Courtier::Consumers::GPeerHandlers;
using Gem::Courtier::Consumers::GPeerI;
using Gem::Courtier::Tests::GInProcessConnector;
using Gem::Courtier::Tests::GInProcessListener;
using Gem::Courtier::Tests::GInProcessRoute;
using namespace std::chrono_literals;

namespace {

constexpr auto BIN = Gem::Common::SerializationMode::BINARY;
constexpr std::size_t POPULATION = 6;
constexpr std::size_t PARENTS = 2;

/******************************************************************************/
/// The parameter values of every evaluation of a GLostReturnSphere in this process
std::mutex evaluated_mutex; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
std::vector<std::vector<double>>
    evaluated; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/** A sphere over three doubles that records the values of every evaluation */
class GLostReturnSphere final : public Genome::GGenomeT<GLostReturnSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GLostReturnSphere";

    GLostReturnSphere() {
        Genome::GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-10., 10.}).init(2.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto values = this->parameterValues<double>();
        double sum = 0.;
        for(double const x : values) {
            sum += x * x;
        }
        const std::scoped_lock lock(evaluated_mutex);
        evaluated.push_back(std::move(values));
        return {sum};
    }
};

/******************************************************************************/
/** A GLostReturnSphere whose point (0, 0, x) takes 0.9 s to evaluate */
class GSlowCentreSphere final : public Genome::GGenomeT<GSlowCentreSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GSlowCentreSphere";

    GSlowCentreSphere() {
        Genome::GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-10., 10.}).init(2.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const values = this->parameterValues<double>();
        if(std::abs(values[0]) < 1e-9 && std::abs(values[1]) < 1e-9) {
            std::this_thread::sleep_for(std::chrono::milliseconds(900));
        }
        double sum = 0.;
        for(double const x : values) {
            sum += x * x;
        }
        return {sum};
    }
};

/******************************************************************************/
/// The number (from 0) of the evaluation of a GBestByNumberSphere that has the best value of all
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<std::size_t> best_evaluation{0};
/// How many evaluations of a GBestByNumberSphere there were
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<std::size_t> n_numbered_evaluations{0};
/// The value of that evaluation; the others are 0 or more
constexpr double BEST_BY_NUMBER = -1.;

/** A sphere of which one evaluation, chosen by its number, has a value better than any other */
class GBestByNumberSphere final : public Genome::GGenomeT<GBestByNumberSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GBestByNumberSphere";

    GBestByNumberSphere() {
        Genome::GGenomeBuilder b;
        b.add<double>(3, Genome::Bounds{-10., 10.}).init(2.);
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        if(n_numbered_evaluations.fetch_add(1) == best_evaluation.load()) {
            return {BEST_BY_NUMBER};
        }
        double sum = 0.;
        for(double const x : this->parameterValues<double>()) {
            sum += x * x;
        }
        return {sum};
    }
};

/******************************************************************************/
/** @brief What happens to a return that arrives at the server */
enum class Fate {
    DELIVER, ///< it reaches the session
    LOSE,    ///< it is lost
    HOLD ///< it is kept back and reaches the session before a later one (LossScript::releaseBefore)
};

/**
 * Decides, by its number, what happens to each return (RESULT frame) that arrives at the server's
 * ends: the n-th return of the run is lost or kept back if the script says so. All ends of the
 * server share one script; the tests have one client, so the numbers are those of its returns.
 */
class GLossScript {
public:
    /** @brief The n-th return (from 0) is lost @param n Its number */
    void lose(std::size_t n) {
        const std::scoped_lock lock(mutex_);
        lost_.push_back(n);
    }
    /**
     * @brief The n-th return is kept back and reaches the server before the return numbered
     * @p before @param n Its number @param before The number of the return it precedes
     */
    void hold(std::size_t n, std::size_t before) {
        const std::scoped_lock lock(mutex_);
        held_ = n;
        release_before_ = before;
    }

    /**
     * @brief Called for every return that arrives, in order.
     * @param message The return
     * @param deliver Hands a message to the session
     */
    template <typename deliver_type>
    void arrived(std::string &&message, deliver_type &deliver) {
        std::optional<std::string> released;
        Fate what = Fate::DELIVER;
        {
            const std::scoped_lock lock(mutex_);
            const std::size_t n = n_returns_++;
            if(std::ranges::find(lost_, n) != lost_.end()) {
                what = Fate::LOSE;
                ++n_lost_;
            }
            else if(held_ && *held_ == n) {
                what = Fate::HOLD;
                kept_ = std::move(message);
            }
            if(kept_ && release_before_ && n == *release_before_) {
                released = std::move(kept_);
                kept_.reset();
                ++n_released_;
            }
        }
        if(released) {
            deliver(std::move(*released));
        }
        if(what == Fate::DELIVER) {
            // NOLINTNEXTLINE(bugprone-use-after-move): message is moved only when its fate is HOLD
            deliver(std::move(message));
        }
    }

    /** @brief @return How many returns were lost */
    [[nodiscard]] std::size_t nLost() const {
        const std::scoped_lock lock(mutex_);
        return n_lost_;
    }
    /** @brief @return How many returns that were kept back reached the server */
    [[nodiscard]] std::size_t nReleased() const {
        const std::scoped_lock lock(mutex_);
        return n_released_;
    }

private:
    mutable std::mutex mutex_;
    std::vector<std::size_t> lost_;             ///< The numbers of the returns that are lost
    std::optional<std::size_t> held_;           ///< The number of the return kept back
    std::optional<std::size_t> release_before_; ///< It reaches the server before this one
    std::optional<std::string> kept_;           ///< The return kept back, until it is released
    std::size_t n_returns_ = 0;                 ///< The returns that arrived so far
    std::size_t n_lost_ = 0;                    ///< The returns that were lost
    std::size_t n_released_ = 0;                ///< The returns kept back that were released
};

/******************************************************************************/
/**
 * A server's end that hands every return to the GLossScript before the session sees it; anything
 * else passes unchanged. It is owned by the handlers it installs on the end it wraps and refers to
 * that end weakly, as a role does (GPeerI.hpp, rule 4).
 */
class GLossyPeer final
  : public GPeerI
  , public std::enable_shared_from_this<GLossyPeer> {
public:
    /** @brief @param inner The end it wraps @param script What happens to the returns */
    GLossyPeer(const std::shared_ptr<GPeerI> &inner, std::shared_ptr<GLossScript> script)
      : inner_(inner)
      , executor_(inner->executor())
      , script_(std::move(script)) { /* nothing */
    }

    /** @brief Installs the handlers on the wrapped end, the returns through the script */
    void start(GPeerHandlers handlers) override {
        auto const inner = inner_.lock();
        if(not inner) {
            return;
        }
        inner->start(
            GPeerHandlers{
                .on_open = std::move(handlers.on_open),
                .on_message =
                    [self = this->shared_from_this(),
                     on_message = std::move(handlers.on_message)](std::string &&message) mutable {
                        if(Gem::Courtier::Tests::kindOf<Genome::GGenome>(message) ==
                           GFrameKind::RESULT) {
                            self->script_->arrived(std::move(message), on_message);
                        }
                        else {
                            on_message(std::move(message));
                        }
                    },
                .on_closed = std::move(handlers.on_closed),
            }
        );
    }
    /** @brief Forwards @param message The message */
    void send(Gem::Courtier::Consumers::GMessage message) override {
        if(auto const inner = inner_.lock()) {
            inner->send(std::move(message));
        }
    }
    /** @brief Forwards @param how See GPeerI */
    void close(Gem::Courtier::Consumers::GPeerClose how) override {
        if(auto const inner = inner_.lock()) {
            inner->close(how);
        }
    }
    /** @brief Forwards */
    void abort() override {
        if(auto const inner = inner_.lock()) {
            inner->abort();
        }
    }
    /**
     * @brief @return The wrapped end's executor, kept from the start: GPeerI::executor() always
     * answers
     */
    [[nodiscard]] boost::asio::any_io_executor executor() override {
        return executor_;
    }

private:
    std::weak_ptr<GPeerI> inner_;           ///< The wrapped end
    boost::asio::any_io_executor executor_; ///< The wrapped end's executor, kept
    std::shared_ptr<GLossScript> script_;   ///< What happens to the returns
};

/******************************************************************************/
/**
 * The server's shell on a lossy in-process listener, registered as the process's consumer, and one
 * client in a thread of its own that evaluates one item at a time. The destructor stops the server
 * (the client hears that the run has ended and returns) and takes the consumer out of the registry.
 */
class GLossyNetwork {
public:
    /**
     * @brief @param script What happens to the returns @param n_clients The clients (a copy of an
     * item never goes to the client that holds it)
     */
    explicit GLossyNetwork(std::shared_ptr<GLossScript> script, std::size_t n_clients = 1)
      : listener_(std::make_shared<GInProcessListener>(GInProcessListener::Options{}))
      , shell_(
            std::make_shared<Gem::Courtier::GPeerConsumerT<Genome::GGenome>>(
                "LossyShell",
                std::make_unique<Gem::Courtier::Tests::GWrappingListener>(
                    listener_,
                    [script = std::move(script)](const std::shared_ptr<GPeerI> &peer) {
                        return std::make_shared<GLossyPeer>(peer, script);
                    }
                ),
                2,
                BIN
            )
        ) {
        shell_->startServer();
        Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance().setConsumer(shell_);
        for(std::size_t c = 0; c < n_clients; ++c) {
            auto client = std::make_shared<Gem::Courtier::Consumers::GPeerClientT<Genome::GGenome>>(
                std::make_unique<GInProcessConnector>(std::make_shared<GInProcessRoute>(listener_)),
                Gem::Courtier::Consumers::GPeerClientOptions{.name = "LossyClient", .mode = BIN}
            );
            client_threads_.emplace_back([client] { client->run(); });
            clients_.push_back(std::move(client));
        }
    }

    /** @brief Stops the server, joins the client, and empties the registry */
    ~GLossyNetwork() {
        shell_->stopServer();
        client_threads_.clear(); // joins
        Gem::Courtier::GConsumerRegistryT<Genome::GGenome>::instance().clear();
    }
    GLossyNetwork(GLossyNetwork const &) = delete;
    GLossyNetwork(GLossyNetwork &&) = delete;
    GLossyNetwork &operator=(GLossyNetwork const &) = delete;
    GLossyNetwork &operator=(GLossyNetwork &&) = delete;

    /** @brief @return The number of submitters the shell keeps anything for */
    [[nodiscard]] std::size_t submitterCount() const {
        return shell_->submitterCount();
    }

    /** @brief @return The figure @p name of the shell's end-of-run figures @param name Its name */
    [[nodiscard]] std::uint64_t figure(std::string_view name) const {
        for(auto const &[key, value] : shell_->endOfRunFigures()) {
            if(key == name) {
                return value;
            }
        }
        FAIL("the shell has no figure " << name);
        return 0;
    }

private:
    std::shared_ptr<GInProcessListener> listener_;
    std::shared_ptr<Gem::Courtier::GPeerConsumerT<Genome::GGenome>> shell_;
    std::vector<std::shared_ptr<Gem::Courtier::Consumers::GPeerClientT<Genome::GGenome>>> clients_;
    std::vector<std::jthread> client_threads_;
};

/******************************************************************************/
/** @brief A directory of its own for the checkpoints of one case @param name The case */
Fs::path checkpointDirectory(std::string const &name) {
    return Gem::Common::Testing::scratchPath("geneva-lost-return-" + name);
}

/**
 * @brief An EA of POPULATION individuals and PARENTS parents on a GLostReturnSphere, with a
 * checkpoint after every iteration, kept.
 * @param iterations How many iterations it runs
 * @param cp_dir Where its checkpoints go
 * @return The EA
 */
std::shared_ptr<OA::GEvolutionaryAlgorithm>
checkpointingEA(std::uint32_t iterations, Fs::path const &cp_dir) {
    auto ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = POPULATION;
    ea->settings().n_parents = PARENTS;
    ea->settings().max_iterations = iterations;
    ea->settings().max_stall_iterations = 0;
    ea->settings().report_interval = 0;
    ea->settings().checkpoint_interval = 1;
    ea->settings().checkpoint_overwrite = false;
    ea->settings().checkpoint_directory = cp_dir.string();
    ea->settings().checkpoint_base_name = "lost.cp";
    // A batch may close with half of it back once its limit has passed. The limit is far above
    // the time an in-process return takes, also on a loaded host, so that only a return the script
    // keeps back makes a batch close early
    ea->settings().submission.min_evaluated_share = 0.5;
    ea->settings().submission.overdue_factor = 50.;
    ea->push_back(GLostReturnSphere().clone());
    return ea;
}

/**
 * @brief @param cp_dir A checkpoint directory @param iteration An iteration @return The checkpoint
 * of that iteration
 */
Fs::path checkpointOf(Fs::path const &cp_dir, std::uint32_t iteration) {
    std::string const prefix = "checkpoint-ea-" + std::to_string(iteration) + "-";
    for(auto const &entry : Fs::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().starts_with(prefix)) {
            return entry.path();
        }
    }
    FAIL("no checkpoint of iteration " << iteration << " in " << cp_dir);
    return {};
}

/**
 * @brief Checks a checkpoint: every individual in it is evaluated, and a run resumed from it for
 * one iteration (on the local consumer) evaluates none of them again: only the children it makes.
 * @param cp The checkpoint
 */
void checkCheckpoint(Fs::path const &cp) {
    INFO("checkpoint " << cp.filename());
    OA::GEvolutionaryAlgorithm resumed;
    resumed.loadCheckpoint(cp);
    REQUIRE(resumed.size() >= POPULATION);
    std::vector<std::vector<double>> held;
    for(auto const &ind : resumed) {
        CHECK(ind->is_processed());
        held.push_back(ind->parameterValues<double>());
    }

    resumed.settings().checkpoint_interval = 0;
    resumed.settings().report_interval = 0;
    resumed.settings().max_iterations = resumed.iteration() + 2; // one iteration
    {
        const std::scoped_lock lock(evaluated_mutex);
        evaluated.clear();
    }
    resumed.optimize(resumed.iteration() + 1);
    const std::scoped_lock lock(evaluated_mutex);
    CHECK(evaluated.size() <= POPULATION - PARENTS);
    for(auto const &values : evaluated) {
        CHECK(std::ranges::find(held, values) == held.end());
    }
}

} // anonymous namespace

/******************************************************************************/

TEST_CASE("an EA whose lost return a copy repairs", "[oa][lostreturn]") {
    // The fourth return of the first iteration is lost; the batch waits for all, the item is
    // overdue and goes out as a copy to the other client, and the copy's return arrives
    auto const script = std::make_shared<GLossScript>();
    script->lose(3);
    Fs::path const cp_dir = checkpointDirectory("copy");
    {
        GLossyNetwork const network(script, 2);
        auto const ea = checkpointingEA(2, cp_dir);
        ea->settings().submission.min_evaluated_share = 1.;
        ea->settings().submission.max_copies = 1;
        ea->optimize();
        CHECK(script->nLost() == 1);
        CHECK(network.figure("copies") >= 1);
    }
    checkCheckpoint(checkpointOf(cp_dir, 0));
    checkCheckpoint(checkpointOf(cp_dir, 1));
    Fs::remove_all(cp_dir);
}

TEST_CASE("an EA whose child's return is outstanding fills its slot", "[oa][lostreturn]") {
    // The return of slot 3 (a child) of the first iteration is lost; the batch closes past its
    // limit with its share back, and the EA fills the slot with a copy of an evaluated one
    auto const script = std::make_shared<GLossScript>();
    script->lose(3);
    Fs::path const cp_dir = checkpointDirectory("filled");
    {
        GLossyNetwork const network(script);
        checkpointingEA(2, cp_dir)->optimize();
        CHECK(script->nLost() == 1);
    }
    checkCheckpoint(checkpointOf(cp_dir, 0));
    checkCheckpoint(checkpointOf(cp_dir, 1));
    Fs::remove_all(cp_dir);
}

TEST_CASE("an EA takes a return that arrives after its iteration", "[oa][lostreturn]") {
    // The return of slot 3 (a child) of the first iteration is kept back: the batch closes past its
    // limit and its slot is filled. It arrives before the first return of the second iteration
    // (number POPULATION: the first iteration has POPULATION returns, the kept one among them),
    // the consumer parks it, and the EA takes it at the end of that iteration.
    auto const script = std::make_shared<GLossScript>();
    script->hold(3, POPULATION);
    Fs::path const cp_dir = checkpointDirectory("late");
    {
        GLossyNetwork const network(script);
        checkpointingEA(3, cp_dir)->optimize();
        CHECK(script->nReleased() == 1);
        CHECK(network.figure("late_returns_dropped") == 0); // parked and taken, not dropped
    }
    checkCheckpoint(checkpointOf(cp_dir, 0));
    checkCheckpoint(checkpointOf(cp_dir, 1));
    checkCheckpoint(checkpointOf(cp_dir, 2));
    Fs::remove_all(cp_dir);
}

TEST_CASE("a swarm takes a start particle that arrives after its iteration", "[oa][lostreturn]") {
    // The return of particle 0 of the first iteration is kept back and arrives during the second.
    // The particle starts at the optimum, so it stays in its neighborhood when the surplus is cut, and
    // moves in the third iteration. Guards against a run that ends there with an error because such a
    // particle never got a personal best.
    constexpr std::size_t SWARM = 6;
    auto const script = std::make_shared<GLossScript>();
    script->hold(0, SWARM); // before the first return of the second iteration
    {
        GLossyNetwork const network(script);
        OA::GSwarmAlgorithm swarm;
        swarm.settings().n_neighborhoods = 2;
        swarm.settings().n_neighborhood_members = 3;
        swarm.settings().max_iterations = 4;
        swarm.settings().max_stall_iterations = 0;
        swarm.settings().report_interval = 0;
        swarm.settings().submission.min_evaluated_share = 0.5;
        swarm.settings().submission.overdue_factor = 50.; // see checkpointingEA()
        auto start = std::make_unique<GLostReturnSphere>();
        start->setParameterValues<double>(std::vector<double>{0.01, 0.01, 0.01});
        swarm.push_back(std::move(start));
        CHECK_NOTHROW(swarm.optimize());
        CHECK(script->nReleased() == 1);
        CHECK(network.figure("late_returns_dropped") == 0); // parked and taken
        CHECK(swarm.iteration() == 4);
    }
}

TEST_CASE("a late result joins a later iteration of its algorithm", "[oa][lostreturn]") {
    // The return of slot 3 of the first iteration, the only one with the best value of the run, is
    // kept back until the second iteration: its slot is filled with a copy of another individual. The
    // run has that value only if the algorithm takes the late individual itself. Guards against a
    // filter that takes the late result for that of the slot's new content, and loses it.
    constexpr std::size_t LATE = 3;
    best_evaluation = LATE; // one client: the n-th evaluation is that of slot n
    n_numbered_evaluations = 0;
    auto const script = std::make_shared<GLossScript>();
    script->hold(LATE, POPULATION);
    GLossyNetwork const network(script);
    std::unique_ptr<OA::GOptimizationAlgorithmBase> alg;
    SECTION("the evolutionary algorithm") {
        auto ea = std::make_unique<OA::GEvolutionaryAlgorithm>();
        ea->settings().population_size = POPULATION;
        ea->settings().n_parents = PARENTS;
        ea->settings().submission.min_evaluated_share = 0.5;
        ea->settings().submission.overdue_factor = 50.; // see checkpointingEA()
        ea->settings().max_iterations = 3;
        ea->settings().report_interval = 0;
        alg = std::move(ea);
    }
    SECTION("the swarm") {
        auto swarm = std::make_unique<OA::GSwarmAlgorithm>();
        swarm->settings().n_neighborhoods = 2;
        swarm->settings().n_neighborhood_members = POPULATION / 2;
        swarm->settings().submission.min_evaluated_share = 0.5;
        swarm->settings().submission.overdue_factor = 50.;
        swarm->settings().max_iterations = 3;
        swarm->settings().report_interval = 0;
        alg = std::move(swarm);
    }
    alg->push_back(GBestByNumberSphere().clone());
    alg->optimize();
    REQUIRE(script->nReleased() == 1);
    REQUIRE(network.figure("late_returns_dropped") == 0);
    const auto best = alg->getBestGlobalIndividual<Genome::GGenome>();
    CHECK(best->rawFitness(0) == BEST_BY_NUMBER);
    CHECK(best->assignedIteration() >= 1); // it joined after the iteration it was made in
}

namespace {
/** @brief Fails evaluations by their number (from 0) */
class GFailByNumber : public Gem::Geneva::GFaultInjector {
public:
    explicit GFailByNumber(std::set<std::size_t> numbers)
      : numbers_(std::move(numbers)) {
    }
    Fault evaluate(const Genome::GGenome & /*item*/, Gem::Hap::GRandomBase & /*gr*/) override {
        return numbers_.contains(n_.fetch_add(1)) ? Fault::FLAG_ERROR : Fault::NONE;
    }

private:
    std::set<std::size_t> numbers_;
    std::atomic<std::size_t> n_{0};
};

/** @brief A swarm of two neighborhoods on the network @param n_members Of each @return The swarm */
std::unique_ptr<OA::GSwarmAlgorithm> networkedSwarm(std::size_t n_members) {
    auto swarm = std::make_unique<OA::GSwarmAlgorithm>();
    swarm->settings().n_neighborhoods = 2;
    swarm->settings().n_neighborhood_members = n_members;
    swarm->settings().max_iterations = 2;
    swarm->settings().max_stall_iterations = 0;
    swarm->settings().report_interval = 0;
    swarm->settings().submission.overdue_factor = 50.; // see checkpointingEA()
    // Ends a wait that has no limit, so that the test fails instead of hanging
    swarm->settings().max_duration = Gem::Common::GHmsDuration{20s};
    swarm->push_back(GLostReturnSphere().clone());
    return swarm;
}
} // namespace

TEST_CASE("a swarm goes on when a start point drawn anew never returns", "[oa][lostreturn]") {
    // Seven of ten start points fail, so there is no estimate of the return times; of the seven drawn
    // anew the first never returns and the others fail again. Guards against a wait without an end.
    auto const script = std::make_shared<GLossScript>();
    script->lose(10);
    Gem::Geneva::GFaultInjectorRegistry::set(
        std::make_unique<GFailByNumber>(
            std::set<std::size_t>{0, 1, 2, 3, 4, 5, 6, 11, 12, 13, 14, 15, 16}
        )
    );
    Gem::Common::GScopeExitT const cleared([] { Gem::Geneva::GFaultInjectorRegistry::clear(); });
    GLossyNetwork const network(script);
    auto const swarm = networkedSwarm(5);
    CHECK_NOTHROW(swarm->optimize());
    CHECK(script->nLost() == 1);
    CHECK(swarm->iteration() == 2);
}

TEST_CASE("a swarm does not wait twice for a start point that hangs", "[oa][lostreturn]") {
    // The start point that does not come back is not drawn anew: its slot takes a copy at once
    auto const script = std::make_shared<GLossScript>();
    script->lose(3);
    GLossyNetwork const network(script);
    auto const swarm = networkedSwarm(3);
    CHECK_NOTHROW(swarm->optimize());
    CHECK(script->nLost() == 1);
    CHECK(swarm->iteration() == 2);
    CHECK(swarm->nEvaluations() == 12);
}

TEST_CASE("an EA that ends early names the parent whose error ended it", "[oa][lostreturn]") {
    // Parent 0 does not come back in time, parent 1 reports an error, and only that ends the EA
    auto const script = std::make_shared<GLossScript>();
    script->lose(0);
    Gem::Geneva::GFaultInjectorRegistry::set(
        std::make_unique<GFailByNumber>(std::set<std::size_t>{1})
    );
    Gem::Common::GScopeExitT const cleared([] { Gem::Geneva::GFaultInjectorRegistry::clear(); });
    Fs::path const cp_dir = checkpointDirectory("named");
    GLossyNetwork const network(script);
    auto const ea = checkpointingEA(2, cp_dir);
    ea->push_back(
        populationOf(*ea).at(0)->clone()
    ); // both parents are given: neither is drawn anew
    ea->settings().checkpoint_interval = 0;
    CHECK_NOTHROW(ea->optimize());
    CHECK(script->nLost() == 1);
    CHECK_THAT(
        ea->earlyEnd().value_or(""),
        Catch::Matchers::ContainsSubstring("The individual in slot 1 has no result")
    );
}

TEST_CASE("an EA refuses an individual taken out of processing", "[oa][lostreturn]") {
    // A seed marked ignorable is neither due nor processed: the consumer refuses the batch before
    // anything is sent, and the run ends before its first checkpoint
    auto const script = std::make_shared<GLossScript>();
    Fs::path const cp_dir = checkpointDirectory("ignorable");
    {
        GLossyNetwork const network(script);
        auto const ea = checkpointingEA(2, cp_dir);
        populationOf(*ea).at(0)->mark_as_ignorable();
        CHECK_THROWS_WITH(
            ea->optimize(),
            Catch::Matchers::ContainsSubstring("neither due for processing nor processed")
        );
    }
    CHECK(not Fs::exists(cp_dir));
    Fs::remove_all(cp_dir);
}

/******************************************************************************/
TEST_CASE("an EA whose parent's return is outstanding fills its slot", "[oa][lostreturn]") {
    // Guards against an EA that ends in its first iteration because a parent is slow: the return
    // of slot 0 (a parent) of the first iteration is lost and its batch closes without it. A
    // parent that did not come back in time is replaced like a child (only one that reported an
    // error ends the algorithm), and the run goes on with checkpoints of evaluated individuals.
    auto const script = std::make_shared<GLossScript>();
    script->lose(0);
    Fs::path const cp_dir = checkpointDirectory("parent");
    {
        GLossyNetwork const network(script);
        auto const ea = checkpointingEA(2, cp_dir);
        ea->optimize();
        CHECK(script->nLost() == 1);
        CHECK(ea->iteration() == 2);
    }
    checkCheckpoint(checkpointOf(cp_dir, 0));
    checkCheckpoint(checkpointOf(cp_dir, 1));
    Fs::remove_all(cp_dir);
}

/******************************************************************************/
TEST_CASE("an EA that waits for a lost return halts at its time limit", "[oa][lostreturn]") {
    // Guards against a run held past its max_duration by a batch that waits for all: the return of
    // slot 3 is lost and no copy goes out, so only the end of the run's time ends the wait. The EA
    // fills the slot, completes the iteration, halts and writes its final checkpoint.
    auto const script = std::make_shared<GLossScript>();
    script->lose(3);
    Fs::path const cp_dir = checkpointDirectory("time-limit");
    {
        GLossyNetwork const network(script);
        auto const ea = checkpointingEA(100, cp_dir);
        ea->settings().submission.min_evaluated_share = 1.;
        ea->settings().submission.max_copies = 0;
        ea->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::seconds(2)};
        ea->settings().checkpoint_interval = 50;
        auto const start = std::chrono::steady_clock::now();
        ea->optimize();
        CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(30));
        CHECK(script->nLost() == 1);
        CHECK(ea->iteration() == 1); // the first iteration was completed, then the run halted
    }
    Fs::path final_checkpoint;
    for(auto const &entry : Fs::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().contains("-final-")) {
            final_checkpoint = entry.path();
        }
    }
    REQUIRE_FALSE(final_checkpoint.empty());
    checkCheckpoint(final_checkpoint);
    Fs::remove_all(cp_dir);
}

/******************************************************************************/
TEST_CASE("a CGD whose lost return a copy repairs goes on", "[oa][lostreturn]") {
    // A gradient descent needs every value: the return of a probe of its first gradient is lost,
    // the probe is overdue once the others have come back, a copy goes out to the other client,
    // and its result counts. Return 0 is the starting point, a batch of its own, which gives the
    // submitter its first return times.
    auto const script = std::make_shared<GLossScript>();
    script->lose(2);
    {
        GLossyNetwork const network(script, 2);
        auto const cgd = std::make_unique<OA::GConjugateGradientDescent>();
        cgd->settings().n_starting_points = 1;
        cgd->settings().max_iterations = 2;
        cgd->settings().max_stall_iterations = 0;
        cgd->settings().report_interval = 0;
        cgd->settings().submission.overdue_factor = 50.;
        cgd->push_back(GLostReturnSphere().clone());
        cgd->optimize();
        CHECK(script->nLost() == 1);
        CHECK(network.figure("copies") >= 1);
        CHECK(cgd->iteration() == 2); // it went on: nothing was missing
    }
}

/******************************************************************************/
TEST_CASE("a CGD whose probe is given up ends early or ends the run", "[oa][lostreturn]") {
    // A gradient descent needs every value: a probe whose return is lost is given up after its
    // copies (the grid preset gives up), and the algorithm ends early by default, handing its best
    // on; with on_unresolved END_RUN the run ends with an error. Guards against a given-up slot
    // that an all-values algorithm takes for a value, and against the user's rule having no effect.
    namespace Courtier = Gem::Courtier;
    const auto run = [](OA::OnUnresolved on_unresolved) {
        auto const script = std::make_shared<GLossScript>();
        script->lose(2);
        GLossyNetwork const network(script);
        auto const cgd = std::make_unique<OA::GConjugateGradientDescent>();
        cgd->settings().n_starting_points = 1;
        cgd->settings().max_iterations = 2;
        cgd->settings().max_stall_iterations = 0;
        cgd->settings().report_interval = 0;
        cgd->settings().on_unresolved = on_unresolved;
        cgd->settings().submission = Courtier::GSubmissionPolicy::grid();
        cgd->settings().submission.max_copies = 0;
        cgd->settings().submission.overdue_factor = 50.;
        cgd->push_back(GLostReturnSphere().clone());
        cgd->optimize();
        CHECK(network.figure("given_up") == 1);
        return cgd->iteration();
    };
    CHECK(run(OA::OnUnresolved::END_ALGORITHM) == 0); // ended early in its first iteration
    CHECK_THROWS_WITH(
        run(OA::OnUnresolved::END_RUN),
        Catch::Matchers::ContainsSubstring("on_unresolved END_RUN") &&
            Catch::Matchers::ContainsSubstring("given up")
    );
}

/******************************************************************************/
TEST_CASE("a grid point without a result is a gap that its late value fills", "[oa][lostreturn]") {
    // A scan walks a grid of 3 x 3 points (the third parameter stays 2) in batches of three. The
    // return of point 4, (0, 0, 2), the best one, is held back until the next batch runs: its batch
    // gives it up as a gap (the grid preset; the copy has no other client to go to and is
    // withdrawn), and its value arrives as a late return and fills the gap -- the best the scan
    // records is that point. Guards against a gap that a copy of another point fills, and against a
    // late value that is lost.
    auto const script = std::make_shared<GLossScript>();
    script->hold(4, 6);
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
    {
        GLossyNetwork const network(script);
        OA::GParameterScan scan;
        scan.settings().parameter_options = "d(0, -1., 1., 3), d(1, -1., 1., 3)";
        scan.settings().scan_mode = OA::ScanMode::GRID;
        scan.settings().population_size = 3;
        scan.settings().max_stall_iterations = 0;
        scan.settings().report_interval = 0;
        scan.settings().submission.overdue_factor = 50.;
        scan.push_back(GLostReturnSphere().clone());
        scan.optimize();
        CHECK(script->nReleased() == 1);
        CHECK(network.figure("given_up") == 1);
        const auto best = scan.getBestGlobalIndividual<Genome::GGenome>();
        CHECK(best->rawFitness(0) == 4.); // the late value of point 4 is in the results
        std::set<std::vector<double>> points;
        for(const auto &ind : populationOf(scan)) {
            points.insert(ind->parameterValues<double>());
        }
        CHECK(points.size() == populationOf(scan).size()); // no copy of another point
    }
    CHECK_FALSE(log->messagesWith({"gap(s) in iteration 1"}).empty());
}

/******************************************************************************/
TEST_CASE(
    "the gap of a scan's last batch is filled by a value that comes in time",
    "[oa][lostreturn]"
) {
    // A grid scan of 3 x 3 points in one batch, on two clients; the best point (0, 0, 2) takes
    // 0.9 s. With a stated time of 0.6 s and no copy it is given up as a gap, and the batch -- the
    // last one -- closes. Before the scan ends it waits once more, up to one time limit, and the
    // value that comes then is in its results. Guards against the last batch's gaps, which no later
    // iteration fills, being dropped when the run ends.
    auto const script = std::make_shared<GLossScript>();
    auto const log = std::make_shared<Gem::Common::Testing::GCapturedLog>();
    GEM_LOGGER.addLogTarget(log);
    const Gem::Common::GScopeExitT reset([] { GEM_LOGGER.resetLogTargets(); });
    {
        GLossyNetwork const network(script, 2);
        OA::GParameterScan scan;
        scan.settings().parameter_options = "d(0, -1., 1., 3), d(1, -1., 1., 3)";
        scan.settings().scan_mode = OA::ScanMode::GRID;
        scan.settings().population_size = 9;
        scan.settings().max_stall_iterations = 0;
        scan.settings().report_interval = 0;
        scan.settings().submission.max_copies = 0;
        scan.settings().submission.overdue_after =
            Gem::Common::GHmsDuration{std::chrono::milliseconds(600)};
        scan.push_back(GSlowCentreSphere().clone());
        scan.optimize();
        CHECK(network.figure("given_up") == 1);
        const auto best = scan.getBestGlobalIndividual<Genome::GGenome>();
        CHECK(best->rawFitness(0) == 4.); // the given-up point's value is in the results
    }
    CHECK_FALSE(log->messagesWith({"gap(s) in iteration 0"}).empty());
    CHECK(log->messagesWith({"point(s) without a result"}).empty());
}

/******************************************************************************/
TEST_CASE("a CGD halted by its time limit while it waits is no early end", "[oa][lostreturn]") {
    // A gradient descent waits for a probe whose return is lost (its copy has no other client to
    // go to); the end of max_duration ends the wait. That is a halt: the run ends with what was
    // evaluated, is not recorded as an early end, and on_unresolved END_RUN does not end the run.
    auto const script = std::make_shared<GLossScript>();
    script->lose(2);
    GLossyNetwork const network(script);
    auto const cgd = std::make_unique<OA::GConjugateGradientDescent>();
    cgd->settings().n_starting_points = 1;
    cgd->settings().max_iterations = 100;
    cgd->settings().max_stall_iterations = 0;
    cgd->settings().report_interval = 0;
    cgd->settings().on_unresolved = OA::OnUnresolved::END_RUN;
    cgd->settings().max_duration = Gem::Common::GHmsDuration{std::chrono::seconds(2)};
    cgd->settings().submission.overdue_factor = 50.;
    cgd->push_back(GLostReturnSphere().clone());
    CHECK_NOTHROW(cgd->optimize());
    CHECK_FALSE(cgd->earlyEnd().has_value());
    CHECK(std::ranges::any_of(populationOf(*cgd), [](auto const &ind) {
        return ind->is_processed();
    }));
}

/******************************************************************************/
// Guards against a consumer that grows with every run: each run is a submitter of its own, and the
// consumer keeps its return times and late returns only while the run lasts.
TEST_CASE("sequential runs on one consumer leave nothing behind", "[oa][lostreturn]") {
    auto const script = std::make_shared<GLossScript>();
    GLossyNetwork const network(script);
    for(int run = 0; run < 3; ++run) {
        Fs::path const cp_dir = checkpointDirectory("forget");
        checkpointingEA(2, cp_dir)->optimize();
        CHECK(network.submitterCount() == 0);
        Fs::remove_all(cp_dir);
    }
}
