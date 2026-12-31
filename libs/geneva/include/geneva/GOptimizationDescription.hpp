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
#include "geneva/GNamespaceAliases.hpp"

// Standard header files go here
#include <concepts>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Geneva header files go here
#include "common/GHmsDuration.hpp"
#include "common/GModuleLoader.hpp"
#include "common/GMoveOnlyFunctionT.hpp"
#include "common/GParserBuilder.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GLauncherT.hpp"
#include "geneva/GModuleLoader.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GOAFactoryT.hpp" // GAlgorithmFiles

namespace Gem::Geneva {

class GOptimizer;

/**
 * The configuration file of the launcher and of Geneva (OptimizationSteps::config_file), relative
 * to the working directory, for the programs that do not name another one.
 */
inline constexpr std::string_view GOPTIMIZER_CONFIG_FILE = "./config/GOptimizer.json";

/**
 * The stream the key record_best_fitness records into, and the meta-optimizer's process mode reads. It is
 * not the default stream of GFitnessMonitor, so that a program may register one of its own beside it
 */
inline constexpr std::string_view RUN_BEST_FITNESS_STREAM = "run_best_fitness";

/******************************************************************************/
/**
 * @brief Where Geneva's consumer modules lie: next to libgemfony-geneva, the module of the
 * consumer @c m as libgemfony-geneva-m.so (threads, websocket, mqtt, mpi and gpu, as far as they are
 * built). A program that builds its consumer or client without a launcher hands this to
 * courtier's functions (Gem::Courtier::buildConsumer() and its neighbours).
 * @return Their location
 */
[[nodiscard]] Gem::Courtier::GConsumerModules consumerModules();

/******************************************************************************/
/**
 * @brief One entry of the option -a (or of the key optimization_algorithms): an algorithm by its mnemonic, with
 * the files named for it in parentheses. GOptimizer adds it as addAlgorithm(mnemonic, files) does.
 */
struct GAlgorithmEntry {
    std::string mnemonic;      ///< The mnemonic of the algorithm, e.g. "ea"
    OA::GAlgorithmFiles files; ///< The files named for it, by name; none: its standard settings

    /** @brief Compares two entries @return Whether they are equal */
    bool operator==(const GAlgorithmEntry &) const = default;
};

/**
 * @brief Reads the value of -a, e.g. "ea(adaption=/some/dir/mut.json, settings=/some/dir/ea1.json),nm":
 * entries separated by commas, each a mnemonic, optionally followed by files in parentheses, each
 * as name=path. Which names an algorithm takes is its factory's (GOAFactoryT::fileNames()).
 * @param value The value of -a; an empty one names no algorithm
 * @param source Where the value was given, named in a message ("-a" or "the key optimization_algorithms")
 * @return The entries, in their order
 * @throws GException naming the entry: one that is not a mnemonic with optional named files in
 * parentheses (an empty entry, an unbalanced parenthesis, text after it, empty parentheses, a path
 * that contains a comma or a parenthesis), a file without its name (with the named form), a name
 * given twice, a name the algorithm does not take, a mnemonic no available algorithm has, a file
 * that does not exist
 */
[[nodiscard]] std::vector<GAlgorithmEntry>
parseAlgorithmList(const std::string &value, const std::string &source = "-a");

/******************************************************************************/
/**
 * @brief What Geneva, the producer of optimization work, says about itself to courtier's launcher
 * (Gem::Courtier::GLauncherT<GGenome>), in every process of a program:
 *  - the keys of the configuration file (n_random_number_threads, individual,
 *    optimization_algorithms, checkpoint, max_run_evaluations, max_run_duration,
 *    record_best_fitness, gpu_random_numbers) and the option
 *    --individual, read before modules are loaded;
 *  - what Geneva takes from a module (an individual, optimization algorithms, evaluation
 *    marshallers) and the module of the individual; the consumer modules of GGenome
 *    (consumerModules());
 *  - the options -a, --checkpoint, --start_individual, --best_individual, --max_run_evaluations,
 *    --max_run_duration and --gpu_random_numbers;
 *  - once the role of the process is known: the random number factory, GPU random numbers on the
 *    submitter if they are chosen, and the check that every polymorphic type is archivable.
 *
 * GOptimizer is built from it on the submitter (GOptimizer(const GOptimizationDescription &)). Its
 * constructor installs the fatal report (Gem::Common::installFatalReport()): an error nobody
 * handles ends the program with its message and the exit code 1.
 */
class GOptimizationDescription final : public Gem::Courtier::GProducerDescriptionI {
public:
    /** @brief Installs the fatal report; nothing is read before the launcher runs */
    GOptimizationDescription();

    /** @brief The keys of the configuration file @param gpb The launcher's parser */
    void addConfiguration(Gem::Common::GParserBuilder &gpb) override;
    /** @brief --individual, which names a module to load @param gpb The launcher's parser */
    void addEarlyOptions(Gem::Common::GParserBuilder &gpb) override;
    /**
     * @brief Individuals, optimization algorithms and evaluation marshallers
     * @return The handlers
     */
    std::vector<Gem::Common::GContributionHandler> moduleHandlers() override;
    /**
     * @brief The module of the individual, if one is named (a plain name: one shipped with Geneva)
     * @return Its path, or nothing
     */
    std::vector<std::filesystem::path> modulesToLoad() override;
    /** @brief Geneva's consumer modules @return consumerModules() */
    [[nodiscard]] std::optional<Gem::Courtier::GConsumerModules> consumerModules() const override;
    /**
     * @brief -a, --checkpoint, --start_individual, --best_individual, --max_run_evaluations,
     * --max_run_duration and --gpu_random_numbers
     * @param gpb The launcher's parser
     * @throws GException if the module named by --individual carries no individual
     */
    void addOptions(Gem::Common::GParserBuilder &gpb) override;
    /**
     * @brief Random numbers, by role; on the submitter the check of the
     * chain (-a, the key optimization_algorithms)
     * @param role The role of the process
     * @throws GException for a malformed entry of -a
     */
    void configure(Gem::Courtier::ProcessRole role) override;

    /**
     * @brief The chain of the run, in its order (parseAlgorithmList()): the one of -a, else the
     * one of the key optimization_algorithms
     * @return Its entries; empty if neither names one
     * @throws GException for a malformed entry
     */
    [[nodiscard]] std::vector<GAlgorithmEntry> algorithms() const;
    /**
     * @brief Where the chain of algorithms() was given @return "-a", "the key optimization_algorithms", or
     * empty if neither names one
     */
    [[nodiscard]] std::string algorithmsSource() const;
    /**
     * @brief The checkpoint named with --checkpoint, else by the key checkpoint
     * @return Its path; not set if none is named
     */
    [[nodiscard]] const std::optional<std::filesystem::path> &checkpointFile() const;
    /**
     * @brief The individual the run starts from, named with --start_individual
     * @return Its file; not set if none is named
     */
    [[nodiscard]] const std::optional<std::filesystem::path> &startIndividualFile() const;
    /**
     * @brief The file the best individual of the run is written to, named with --best_individual
     * @return The file; not set if none is named
     */
    [[nodiscard]] const std::optional<std::filesystem::path> &bestIndividualFile() const;
    /**
     * @brief The most evaluations of the whole run (GOptimizer::setMaxRunEvaluations())
     * @return --max_run_evaluations, else the key max_run_evaluations; 0: no limit
     */
    [[nodiscard]] std::uint64_t maxRunEvaluations() const;
    /**
     * @brief The time limit of the whole run (GOptimizer::setMaxRunDuration())
     * @return --max_run_duration, else the key max_run_duration; 0: no limit
     */
    [[nodiscard]] Gem::Common::GHmsDuration maxRunDuration() const;
    /**
     * @brief Whether the run records its best fitness (a GFitnessMonitor with the stream
     * RUN_BEST_FITNESS_STREAM)
     * @return The key record_best_fitness
     */
    [[nodiscard]] bool recordBestFitness() const;
    /** @brief The threads of the random number factory @return The key n_random_number_threads */
    [[nodiscard]] std::uint16_t nRandomNumberThreads() const;
    /**
     * @brief Whether the submitter's random numbers come from the GPU
     * @return The key gpu_random_numbers, or --gpu_random_numbers if it is given
     */
    [[nodiscard]] bool gpuRandomNumbers() const;
    /** @brief The individual a module contributed @return Its factory; null if none did */
    [[nodiscard]] GIndividualFactoryPtr loadedIndividual() const;

private:
    /**
     * @brief The options for the limits of the whole run (addOptions())
     * @param gpb The launcher's parser
     */
    void addRunLimitOptions_(Gem::Common::GParserBuilder &gpb);
    /**
     * @brief The chain of algorithms as given, the command line before the file
     * @return Its text (none if neither gives one) and where it was given
     */
    [[nodiscard]] std::pair<std::optional<std::string>, std::string_view> algorithmsGiven_() const;

    std::uint16_t n_random_number_threads_ = 0;  ///< The key n_random_number_threads
    bool record_best_fitness_ = false;           ///< The key record_best_fitness
    std::optional<std::string> file_individual_; ///< The key individual
    bool gpu_random_numbers_ = false;          ///< The key gpu_random_numbers, --gpu_random_numbers
    std::optional<std::string> cl_individual_; ///< --individual
    std::optional<std::string> cl_algorithms_; ///< -a, as given
    std::optional<std::string> file_algorithms_;      ///< The key optimization_algorithms, as given
    std::optional<std::filesystem::path> checkpoint_; ///< The key checkpoint, --checkpoint
    std::optional<std::filesystem::path> start_individual_; ///< --start_individual
    std::optional<std::filesystem::path> best_individual_;  ///< --best_individual
    std::uint64_t max_run_evaluations_ = 0;        ///< The key and option max_run_evaluations
    Gem::Common::GHmsDuration max_run_duration_{}; ///< The key and option max_run_duration
    LoadedModule taken_;                           ///< What the modules contributed
};

/******************************************************************************/
/**
 * @brief The optimization of OptimizationSteps: a callable taking the GOptimizer alone, or the
 * GOptimizer and the description it was built from; its value is the exit code
 */
class GOptimizationCall {
public:
    /** @brief No optimization: the submitter produces nothing */
    GOptimizationCall() = default;

    /**
     * @brief A callable taking the GOptimizer and the description
     * @param call The callable
     */
    template <typename call_type>
        requires std::invocable<call_type &, GOptimizer &, const GOptimizationDescription &>
    // NOLINTNEXTLINE(google-explicit-constructor): a lambda is given where the member is named
    GOptimizationCall(call_type call)
      : call_(std::move(call)) { /* nothing */
    }

    /**
     * @brief A callable taking the GOptimizer alone
     * @param call The callable
     */
    template <typename call_type>
        requires (
            std::invocable<call_type &, GOptimizer &> and
            not std::invocable<call_type &, GOptimizer &, const GOptimizationDescription &>
        )
    // NOLINTNEXTLINE(google-explicit-constructor): a lambda is given where the member is named
    GOptimizationCall(call_type call)
      : call_([inner = std::move(call)](GOptimizer &go, const GOptimizationDescription &) mutable {
          return inner(go);
      }) { /* nothing */
    }

    /** @brief Whether a callable was given @return true if one was */
    [[nodiscard]] explicit operator bool() const noexcept {
        return static_cast<bool>(call_);
    }

    /**
     * @brief Runs the optimization
     * @param go The GOptimizer built from the description @param description The description
     * @return The exit code
     */
    int operator()(GOptimizer &go, const GOptimizationDescription &description) {
        return call_(go, description);
    }

private:
    Gem::Common::GMoveOnlyFunctionT<int(GOptimizer &, const GOptimizationDescription &)> call_;
};

/**
 * @brief The steps of an optimization program, for runOptimization(). Only optimize is needed.
 */
struct OptimizationSteps {
    /** The configuration file of the launcher and of Geneva */
    std::filesystem::path config_file = GOPTIMIZER_CONFIG_FILE;
    /** Registers the program's own options into the launcher's parser */
    Gem::Common::GMoveOnlyFunctionT<void(Gem::Common::GParserBuilder &)> user_options;
    /** Every process, once its role is known: may end the program by returning an exit code */
    Gem::Common::GMoveOnlyFunctionT<std::optional<int>(Gem::Courtier::ProcessRole)> prepare;
    /**
     * The submitter only: the optimization, on a GOptimizer built from the description, as
     * [](GOptimizer &go) { ... } or [](GOptimizer &go, const GOptimizationDescription &d) { ... };
     * its value is the exit code
     */
    GOptimizationCall optimize;
};

/**
 * @brief The short form of an optimization program's main(): Geneva's description handed to
 * courtier's launcher, which owns the command line, the modules, the consumer, the role of the
 * process and a client's run; the optimization runs on the submitter with a GOptimizer built from
 * the description. A program that sets something on the launcher builds description and launcher
 * itself (the long form: Gem::Courtier::GLauncherT<GGenome>::run(description, steps)).
 * @param argc The number of arguments @param argv The arguments
 * @param steps What the program does
 * @return The exit code (see Gem::Courtier::GLauncherT::run())
 */
int runOptimization(int argc, char **argv, OptimizationSteps steps);

/******************************************************************************/

} /* namespace Gem::Geneva */

// The launcher of Geneva's item type is instantiated once, in libgemfony-geneva
extern template class Gem::Courtier::GLauncherT<Gem::Geneva::Genome::GGenome>;
