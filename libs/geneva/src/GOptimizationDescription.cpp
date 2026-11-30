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

#include "geneva/GOptimizationDescription.hpp"

// Standard header files go here
#include <algorithm>
#include <filesystem>
#include <format>
#include <mutex>

// Boost header files go here

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GFatalReport.hpp"
#include "common/GLogger.hpp"
#include "common/GModuleLoader.hpp" // directoryOf()
#include "geneva/GOptimizer.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "hap/GRandomFactory.hpp"
#include "weft/GArchivePolymorphic.hpp" // verifyArchiveRegistrations()

// The launcher of Geneva's item type, instantiated once for every Geneva program
template class Gem::Courtier::GLauncherT<Gem::Geneva::Genome::GGenome>;

namespace Gem::Geneva {

/******************************************************************************/
namespace {
/// An object of this library: its address names the library to directoryOf()
const char THIS_LIBRARY = 0;

/**
 * A plain name -- no directory and no extension, e.g. "GExternalEvaluatorIndividual" -- names an
 * individual module shipped with Geneva, lib<name>.so in the directory of this library (where the
 * consumer modules lie as well, in the build tree as in an installation). Anything else is a path.
 *
 * @param named The value of --individual or of individual_plugin_path
 * @return The path of the module to load
 * @throws gem_exception if a plain name names no shipped module
 */
std::filesystem::path individualModule(const std::string &named) {
    const std::filesystem::path given(named);
    if(given.has_parent_path() or given.has_extension()) {
        return given;
    }
    const std::filesystem::path shipped =
        (Gem::Common::directoryOf(&THIS_LIBRARY) / std::format("lib{}.so", named))
            .lexically_normal();
    Gem::Common::checkThat(
        std::filesystem::exists(shipped),
        "'",
        named,
        "' was given as the optimization problem (--individual), but Geneva ships no individual "
        "module of that name (looked for ",
        shipped.string(),
        "). A module of your own is named by its path, e.g. ./lib",
        named,
        ".so"
    );
    return shipped;
}
} // namespace

/******************************************************************************/
/**
 * The entries are separated by the commas outside parentheses, so that a comma inside them is
 * seen as a part of a path and refused as such. Every entry is checked before the first algorithm
 * is made: the run does not start with a part of its chain.
 */
std::vector<GAlgorithmEntry> parseAlgorithmList(const std::string &value) {
    if(Gem::Common::trimWhitespace(value).empty()) {
        return {};
    }

    std::vector<std::string> texts(1);
    int depth = 0;
    for(const char c : value) {
        if(c == ',' and depth == 0) {
            texts.emplace_back();
            continue;
        }
        depth += c == '(' ? 1 : (c == ')' ? -1 : 0);
        depth = std::max(depth, 0);
        texts.back() += c;
    }

    std::vector<GAlgorithmEntry> entries;
    for(const std::string &raw : texts) {
        const std::string text = Gem::Common::trimWhitespace(raw);
        const auto refuse = [&](const std::string &why) {
            return Gem::Common::gem_exception(
                Gem::Common::g_error_streamer()
                << "-a \"" << value << "\": the entry \"" << text << "\" " << why << '\n'
                << "An entry is a mnemonic, optionally followed by a settings file in parentheses, "
                   "e.g. -a \"ea(/some/dir/ea1.json),nm\"."
                << '\n'
            );
        };
        if(text.empty()) {
            throw refuse("is empty (two commas in a row, or one at the start or the end).");
        }
        const auto open = text.find('(');
        if(std::ranges::count(text, '(') != std::ranges::count(text, ')')) {
            throw refuse("has an unbalanced parenthesis.");
        }
        GAlgorithmEntry entry{
            .mnemonic = Gem::Common::trimWhitespace(text.substr(0, open)),
            .settings_file = {}
        };
        if(open != std::string::npos) {
            const auto close = text.find(')', open);
            const std::string path = text.substr(open + 1, close - open - 1);
            if(path.find(',') != std::string::npos) {
                throw refuse(
                    "names a path that contains a comma, which -a cannot carry. Use a path "
                    "without a comma, or addAlgorithm(mnemonic, settings_file) in code."
                );
            }
            if(path.find('(') != std::string::npos or close + 1 != text.size()) {
                throw refuse(
                    "names a path that contains a parenthesis, or has text after the closing "
                    "parenthesis. -a cannot carry a path with a parenthesis: use one without, "
                    "or addAlgorithm(mnemonic, settings_file) in code."
                );
            }
            if(Gem::Common::trimWhitespace(path).empty()) {
                throw refuse("names no file in its parentheses.");
            }
            entry.settings_file = Gem::Common::trimWhitespace(path);
        }
        else if(text.find(')') != std::string::npos) {
            throw refuse("has an unbalanced parenthesis.");
        }
        if(entry.mnemonic.empty()) {
            throw refuse("names no algorithm before its parenthesis.");
        }
        if(std::shared_ptr<Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase>> p;
           not oaFactoryStore()->get(entry.mnemonic, p)) {
            throw refuse("names no available algorithm.\n" + availableAlgorithms());
        }
        if(not entry.settings_file.empty() and
           not std::filesystem::is_regular_file(entry.settings_file)) {
            throw refuse(
                "names the settings file " + entry.settings_file.string() +
                ", which does not exist. -a reads a settings file and does not write one; a copy "
                "of the algorithm's standard file (--update-configs writes it) is a start."
            );
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

/**
 * The consumer modules lie in the directory of this library; the build names their prefix
 * (GENEVA_CONSUMER_MODULE_PREFIX, "libgemfony-geneva-").
 */
Gem::Courtier::GConsumerModules consumerModules() {
    static const Gem::Courtier::GConsumerModules LOCATION{
        .directory = Gem::Common::directoryOf(&THIS_LIBRARY),
        .prefix = GENEVA_CONSUMER_MODULE_PREFIX
    };
    return LOCATION;
}

/******************************************************************************/
/**
 * An error nobody handles ends the program with a message and the exit code 1, not an abort.
 */
GOptimizationDescription::GOptimizationDescription() {
    Gem::Common::installFatalReport();
}

/******************************************************************************/
void GOptimizationDescription::addConfiguration(Gem::Common::GParserBuilder &gpb) {
    gpb.registerFileParameter<std::uint16_t>(
        "n_producer_threads",
        std::uint16_t{0},
        [this](std::uint16_t n) { n_producer_threads_ = n; }
    ) << "The number of threads simultaneously producing random numbers";
    gpb.registerFileParameter<bool>(
        "copy_best_individuals_only",
        true,
        [this](bool copy) { copy_best_individuals_only_ = copy; }
    ) << "Indicates whether only the best individuals should be copied when"
      << '\n'
      << "switching from one optimization algorithm to the next";
    gpb.registerFileParameter<std::string>(
        "individual_plugin_path",
        std::string(),
        [this](std::string const &p) { file_individual_ = p; }
    ) << "Filesystem path to a runtime individual (optimization-problem) plugin (.so) to load at "
         "startup,"
      << '\n'
      << "or the plain name of one shipped with Geneva (e.g. GExternalEvaluatorIndividual)." << '\n'
      << "Empty (the default) means the individual is compiled into this binary. The --individual"
      << '\n'
      << "command-line option overrides this setting.";
    gpb.registerFileParameter<bool>(
        "record_best_fitness",
        false,
        [this](bool record) { record_best_fitness_ = record; }
    ) << "Whether the run records the best fitness of every iteration in the stream best_fitness"
      << '\n'
      << "(records/best_fitness.csv, the monitor GFitnessMonitor), as the meta-optimizer's" << '\n'
      << "process mode reads it";
    gpb.registerFileParameter<bool>(
        "gpu_random_numbers",
        false,
        [this](bool gpu) { gpu_random_numbers_ = gpu; }
    ) << "Whether the random numbers of the server process come from the GPU (in a build with the"
      << '\n'
      << "CUDA random-number backend, where a device is present). It pays when the run draws many"
      << '\n'
      << "random numbers and the GPU is not busy with the evaluations. Clients always use the CPU."
      << '\n'
      << "The --gpu_random_numbers command-line option overrides this setting.";
}

/******************************************************************************/
void GOptimizationDescription::addEarlyOptions(Gem::Common::GParserBuilder &gpb) {
    gpb.registerCLParameter<std::string>(
        "individual,i",
        cl_individual_,
        std::string(),
        "Filesystem path to a runtime individual (optimization-problem) plugin (.so) to load at "
        "startup, or the plain name of one shipped with Geneva (e.g. "
        "GExternalEvaluatorIndividual). "
        "Overrides the individual_plugin_path config-file setting. Omit it to use an individual "
        "compiled into this binary."
    );
}

/******************************************************************************/
/**
 * The handlers count into one record for all modules of the program: one individual in all.
 */
std::vector<Gem::Common::GContributionHandler> GOptimizationDescription::moduleHandlers() {
    return genevaContributionHandlers(taken_);
}

/******************************************************************************/
std::vector<std::filesystem::path> GOptimizationDescription::modulesToLoad() {
    const std::string &named = cl_individual_.empty() ? file_individual_ : cl_individual_;
    if(named.empty()) {
        return {};
    }
    return {individualModule(named)};
}

/******************************************************************************/
std::optional<Gem::Courtier::GConsumerModules> GOptimizationDescription::consumerModules() const {
    return Gem::Geneva::consumerModules();
}

/******************************************************************************/
/**
 * Called once the modules are loaded: the module named as the individual must have contributed
 * it (--module makes no such promise, so a module loaded with it is not checked).
 */
void GOptimizationDescription::addOptions(Gem::Common::GParserBuilder &gpb) {
    if(const auto named = modulesToLoad(); not named.empty()) {
        const auto same = [](const std::filesystem::path &a, const std::filesystem::path &b) {
            return std::filesystem::weakly_canonical(a) == std::filesystem::weakly_canonical(b);
        };
        if(not taken_.individual or not same(named.front(), taken_.individual_module)) {
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer()
                << "'" << named.front().string()
                << "' was given as the optimization problem (--individual), but the module"
                << " carries no individual." << '\n'
                << "A module that contributes algorithms rather than a problem is loaded with "
                   "--module."
                << '\n'
            );
        }
    }

    std::string listing;
    const std::vector<std::string> keys = oaFactoryStore()->keys();
    for(const auto &key : keys) {
        listing += std::format("{}:  {}\n", key, oaFactoryStore()->at(key)->getName());
    }
    gpb.beginCLSection("Optimization options", "Options of the optimization algorithms");
    gpb.registerCLParameter<std::string>(
        "optimizationAlgorithms,a",
        cl_algorithms_,
        std::string(),
        std::format(
            "The chain of algorithms of this run, e.g. "
            "\"ea(/some/dir/ea1.json),nm,ea(/some/dir/ea2.json),cgd\" (quoted in the shell): a "
            "mnemonic per entry, optionally with a settings file in parentheses (without one, the "
            "algorithm's standard file); a path with a comma or a parenthesis cannot be given. "
            "-a replaces every algorithm the program set in code (addAlgorithm(), operator&, "
            "setAlgorithmChain(), registerDefaultAlgorithm()), an algorithm object included; a "
            "log line names what it replaced.\n{} algorithms have been registered:\n{}",
            keys.size(),
            listing
        )
    );
    gpb.registerCLParameter<std::string>(
        "cp_file,f",
        cp_file_,
        std::string("empty"),
        "A file (including its path) holding a checkpoint for the first optimization algorithm. "
        "The run continues from the state it holds, with the settings of this job: halt criteria, "
        "checkpoint settings, threads and report interval come from this job's configuration and "
        "command line, and only the optimization monitors registered by this job observe the run"
    );
    // The configuration file has been read: its value is the default of the option
    gpb.registerCLParameter<bool>(
        "gpu_random_numbers",
        gpu_random_numbers_,
        gpu_random_numbers_,
        "Draw the server's random numbers on the GPU (a build with the CUDA random-number backend "
        "and a device); clients always use the CPU. Overrides the gpu_random_numbers config-file "
        "setting",
        Gem::Common::GCL_IMPLICIT_ALLOWED,
        true
    );
    for(const auto &factory : oaFactoryStore()->values()) {
        factory->addCLOptions(gpb);
    }
}

/******************************************************************************/
/**
 * The archive check runs once per process, after every module is loaded: a type that is registered
 * for its identity but not for the archive fails here, not at the first (possibly remote)
 * deserialization.
 */
void GOptimizationDescription::configure(Gem::Courtier::processRole role) {
    // Only the submitter takes GPU random numbers when they are chosen, before its first draw. A
    // client only evaluates and draws few random numbers; on the GPU each client would pay for a CUDA
    // context, and many clients on one machine exhaust the device's memory.
    if(role == Gem::Courtier::processRole::SUBMITTER && gpu_random_numbers_) {
        Gem::Hap::setUseGpuRandomNumbers(true);
    }
    // A malformed entry of -a is refused at the start, not when the chain is made
    if(role == Gem::Courtier::processRole::SUBMITTER) {
        (void)this->algorithms();
    }
    static std::once_flag archive_check;
    std::call_once(archive_check, [] {
        Gem::Weft::verifyArchiveRegistrations();
        GEM_LOGGER << "GArchive registration self-check passed: "
                   << Gem::Weft::archiveRegisteredHierarchyCount()
                   << " polymorphic hierarchies are fully archive-dispatchable." << '\n'
                   << GEM_LOGGING;
    });
    static std::once_flag random_numbers;
    std::call_once(random_numbers, [this] {
        Gem::Hap::randomFactory()->setNProducerThreads(n_producer_threads_);
    });
}

/******************************************************************************/
std::vector<GAlgorithmEntry> GOptimizationDescription::algorithms() const {
    return parseAlgorithmList(cl_algorithms_);
}

const std::string &GOptimizationDescription::checkpointFile() const {
    return cp_file_;
}

bool GOptimizationDescription::copyBestIndividualsOnly() const {
    return copy_best_individuals_only_;
}

bool GOptimizationDescription::recordBestFitness() const {
    return record_best_fitness_;
}

std::uint16_t GOptimizationDescription::nProducerThreads() const {
    return n_producer_threads_;
}

bool GOptimizationDescription::gpuRandomNumbers() const {
    return gpu_random_numbers_;
}

GIndividualFactoryPtr GOptimizationDescription::loadedIndividual() const {
    return taken_.individual;
}

/******************************************************************************/
int runOptimization(int argc, char **argv, GOptimizationProgram program) {
    GOptimizationDescription description;
    Gem::Courtier::GLauncherT<Genome::GGenome> launcher(argc, argv, program.configFile);
    return launcher.run(
        description,
        {.userOptions = std::move(program.userOptions),
         .prepare = std::move(program.prepare),
         .produce = [&description, &produce = program.produce] -> int {
             if(not produce) {
                 return 0;
             }
             GOptimizer go(description);
             return produce(go, description);
         }}
    );
}

/******************************************************************************/

} /* namespace Gem::Geneva */
