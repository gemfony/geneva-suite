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
#include <functional>
#include <mutex>
#include <regex>

// Boost header files go here

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommandLineParser.hpp" // the options without a default
#include "common/GCommonHelperFunctions.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GFatalReport.hpp"
#include "common/GLogger.hpp"
#include "common/GModuleLoader.hpp" // directoryOf(), moduleFile()
#include "geneva/GOptimizer.hpp"
#include "geneva/oa/GFactoryStore.hpp"
#include "hap/GRandomFactory.hpp"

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
 * @param named The value of --individual or of the key individual
 * @return The path of the module to load
 * @throws GException if a plain name names no shipped module
 */
std::filesystem::path individualModule(const std::string &named) {
    std::filesystem::path given(named); // not const: it is moved out by the return
    if(given.has_parent_path() or given.has_extension()) {
        return given;
    }
    const std::filesystem::path shipped =
        Gem::Common::moduleFile(Gem::Common::directoryOf(&THIS_LIBRARY), named).lexically_normal();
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

/**
 * The files of an entry of -a, "name=path, name=path": a file without its name, an empty place
 * and a name given twice are refused.
 *
 * @param text The text between the parentheses (empty: no files)
 * @param mnemonic The mnemonic of the entry, for the named form in a message
 * @param refuse Makes the exception that names the entry, from the reason
 * @return The files, by name
 */
OA::GAlgorithmFiles namedFiles(
    const std::string &text,
    const std::string &mnemonic,
    const std::function<Gem::Common::GException(const std::string &)> &refuse
) {
    OA::GAlgorithmFiles files;
    if(text.empty()) {
        return files;
    }
    for(const std::string &item : Gem::Common::splitFields(text, ",")) {
        if(item.empty()) {
            throw refuse("has an empty place between the commas of its files");
        }
        const auto equals = item.find('=');
        if(equals == std::string::npos) {
            throw refuse(
                std::format(
                    "gives the file {0} without its name. Name it, e.g. {1}(settings={0})",
                    item,
                    mnemonic
                )
            );
        }
        const std::string name = Gem::Common::trimWhitespace(item.substr(0, equals));
        const std::string path = Gem::Common::trimWhitespace(item.substr(equals + 1));
        if(name.empty() or path.empty()) {
            throw refuse(std::format("has \"{}\", which is no name=path", item));
        }
        if(not files.emplace(name, path).second) {
            throw refuse(std::format("names the file \"{}\" twice", name));
        }
    }
    return files;
}
} // namespace

/******************************************************************************/
/**
 * The entries are separated by the commas outside parentheses, the named files of an entry by
 * those inside them. Every entry is checked before the first algorithm is made: a run does not
 * start with a part of its chain.
 */
std::vector<GAlgorithmEntry>
parseAlgorithmList(const std::string &value, const std::string &source) {
    std::vector<std::string> texts(1);
    int depth = 0;
    for(const char c : value) {
        if(c == ',' and depth == 0) {
            texts.emplace_back();
            continue;
        }
        depth = std::max(0, depth + static_cast<int>(c == '(') - static_cast<int>(c == ')'));
        texts.back() += c;
    }
    if(texts.size() == 1 and Gem::Common::trimWhitespace(texts.front()).empty()) {
        return {};
    }

    // A mnemonic, optionally named files in parentheses; neither holds a parenthesis
    static const std::regex ENTRY(R"(\s*([^(),\s]+)\s*(?:\(([^()]*[^()\s][^()]*)\))?\s*)");
    std::vector<GAlgorithmEntry> entries;
    for(const std::string &text : texts) {
        const auto refuse = [&](const std::string &why) {
            return Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << source << " \"" << value << "\": the entry \""
                << Gem::Common::trimWhitespace(text) << "\" " << why << '\n'
            );
        };
        std::smatch match;
        if(not std::regex_match(text, match, ENTRY)) {
            throw refuse(
                "is not a mnemonic, optionally followed by named files in parentheses, e.g. "
                "-a \"ea(adaption=/some/dir/mut.json, settings=/some/dir/ea1.json),nm\" (an empty "
                "entry, an unbalanced parenthesis, text after it, empty parentheses). A path that "
                "contains a comma or a parenthesis cannot be given with -a; addAlgorithm(mnemonic, "
                "files) in code takes it."
            );
        }
        GAlgorithmEntry entry{.mnemonic = match[1].str(), .files = {}};
        std::shared_ptr<Gem::Common::GProviderT<OA::GOptimizationAlgorithmBase>> p;
        if(not oaFactoryStore()->get(entry.mnemonic, p)) {
            throw refuse("names no available algorithm.\n" + availableAlgorithms());
        }
        entry.files =
            namedFiles(match[2].matched ? match[2].str() : std::string(), entry.mnemonic, refuse);
        const auto factory =
            std::dynamic_pointer_cast<OA::GOAFactoryT<OA::GOptimizationAlgorithmBase>>(p);
        try {
            Gem::Common::checkThat(
                factory != nullptr or entry.files.empty(),
                "The provider of the algorithm takes no files"
            );
            if(factory) {
                factory->checkFileNames(entry.files);
            }
        }
        catch(const Gem::Common::GException &e) {
            throw refuse("is refused: " + Gem::Common::trimWhitespace(e.what()));
        }
        for(auto const &[name, path] : entry.files) {
            if(not std::filesystem::is_regular_file(path)) {
                throw refuse(
                    "names the file " + path.string() + " (" + name +
                    "), which does not exist or is not a file. -a reads files and does not write "
                    "them; for the settings, a copy of the algorithm's standard file "
                    "(--update_configs writes it) is a start."
                );
            }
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
        "n_random_number_threads",
        std::uint16_t{0},
        [this](std::uint16_t n) { n_random_number_threads_ = n; }
    ) << "The number of threads simultaneously producing random numbers";
    gpb.registerFileParameter<std::optional<std::string>>(
        "individual",
        std::nullopt,
        [this](std::optional<std::string> const &p) { file_individual_ = p; }
    ) << "Filesystem path to a runtime individual (optimization-problem) module (.so) to load at "
         "startup,"
      << '\n'
      << "or the plain name of one shipped with Geneva (e.g. GExternalEvaluatorIndividual)." << '\n'
      << "null (the default) means the individual is compiled into this binary. The --individual"
      << '\n'
      << "command-line option overrides this setting.";
    gpb.registerFileParameter<std::optional<std::string>>(
        "optimization_algorithms",
        std::nullopt,
        [this](std::optional<std::string> const &chain) { file_algorithms_ = chain; }
    ) << "The chain of algorithms of a run, written as the value of -a, e.g."
      << '\n'
      << "\"ea(adaption=./mut.json, settings=./ea1.json),nm,cgd\": a mnemonic per entry, optionally"
      << '\n'
      << "with named files in parentheses. null (the default) names none here. -a on the command"
      << '\n'
      << "line wins over it." << '\n'
      << "Given, it replaces the algorithms the program sets in code.";
    gpb.registerFileParameter<std::optional<std::filesystem::path>>(
        "checkpoint",
        std::nullopt,
        [this](std::optional<std::filesystem::path> const &cp) { checkpoint_ = cp; }
    ) << "null: none. A checkpoint file (with its path) of the first algorithm of the chain."
      << '\n'
      << "The run continues from the state it holds. --checkpoint wins over it";
    gpb.registerFileParameter<std::uint64_t>(
        "max_run_evaluations",
        std::uint64_t{0},
        [this](std::uint64_t n) { max_run_evaluations_ = n; }
    ) << "0: none. The maximum number of evaluations of the whole run, through all algorithms of"
      << '\n'
      << "the chain (max_evaluations of an algorithm limits that one). An iteration that could"
      << '\n'
      << "exceed it is not begun. A resumed run counts those before its checkpoint. min_iterations"
      << '\n'
      << "and min_duration of the running algorithm come first: until both are reached the run goes"
      << '\n'
      << "on, beyond this limit if need be. --max_run_evaluations wins over it";
    gpb.registerFileParameter<Gem::Common::GHmsDuration>(
        "max_run_duration",
        Gem::Common::GHmsDuration{},
        [this](Gem::Common::GHmsDuration const &d) { max_run_duration_ = d; }
    ) << "0: none. The maximum duration of the whole run, through all algorithms of the chain, in"
      << '\n'
      << "the format hours:minutes:seconds (max_duration of an algorithm limits that one). The run"
      << '\n'
      << "then ends with its result, also while it waits for evaluations. A resumed run has the"
      << '\n'
      << "whole time again. min_iterations and min_duration of the running algorithm come first:"
      << '\n'
      << "until both are reached the run goes on, beyond this duration if need be." << '\n'
      << "--max_run_duration wins over it";
    gpb.registerFileParameter<bool>(
        "record_best_fitness",
        false,
        [this](bool record) { record_best_fitness_ = record; }
    ) << "Whether the run records its best fitness in every reported iteration and in the last one,"
      << '\n'
      << "in the stream " << RUN_BEST_FITNESS_STREAM << " (records/" << RUN_BEST_FITNESS_STREAM
      << ".csv, the monitor" << '\n'
      << "GFitnessMonitor), as the meta-optimizer's process mode reads it. A program may register"
      << '\n'
      << "a GFitnessMonitor of its own beside it";
    gpb.registerFileParameter<bool>(
        "gpu_random_numbers",
        false,
        [this](bool gpu) { gpu_random_numbers_ = gpu; }
    ) << "Whether the random numbers of the submitter come from the GPU (in a build with the"
      << '\n'
      << "CUDA random-number backend, where a device is present). It pays when the run draws many"
      << '\n'
      << "random numbers and the GPU is not busy with the evaluations. Clients always use the CPU."
      << '\n'
      << "The --gpu_random_numbers command-line option overrides this setting.";
}

/******************************************************************************/
void GOptimizationDescription::addEarlyOptions(Gem::Common::GParserBuilder &gpb) {
    gpb.registerCLParameter(
        "individual,i",
        cl_individual_,
        "Filesystem path to a runtime individual (optimization-problem) module (.so) to load at "
        "startup, or the plain name of one shipped with Geneva (e.g. "
        "GExternalEvaluatorIndividual). "
        "Overrides the individual config-file setting. Omit it to use an individual "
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
    const std::optional<std::string> &named = cl_individual_ ? cl_individual_ : file_individual_;
    if(not named) {
        return {};
    }
    return {individualModule(*named)};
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
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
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
        listing += std::format("{}:  {}\n", key, oaFactoryStore()->at(key)->name());
    }
    gpb.beginCLSection("Optimization options");
    gpb.registerCLParameter(
        "optimization_algorithms,a",
        cl_algorithms_,
        std::format(
            "The chain of algorithms of this run, e.g. "
            "\"ea(adaption=/some/dir/mut.json, settings=/some/dir/ea1.json),nm,cgd\" (quoted in "
            "the shell): a mnemonic per entry, optionally with files in parentheses, each as "
            "name=path: settings= the algorithm's settings file (without it, its standard file), "
            "adaption= an adapting algorithm's adaption file (without it, the default derived from "
            "the genome); a path with a comma or a parenthesis cannot be given. "
            "-a replaces every algorithm the program set in code (addAlgorithm(), "
            "registerDefaultAlgorithm()), an algorithm object included; a "
            "log line names what it replaced. The key optimization_algorithms of the configuration "
            "file takes a "
            "chain of the same form; -a wins over it.\n{} algorithms have been registered:\n{}",
            keys.size(),
            listing
        )
    );
    gpb.registerCLParameter(
        "checkpoint,f",
        checkpoint_,
        "A file (including its path) holding a checkpoint for the first optimization algorithm. "
        "The run continues from the state it holds, with the settings of this job: halt criteria, "
        "checkpoint settings, threads and report interval come from this job's configuration, and "
        "only the optimization monitors registered by this job observe the run. Its individuals "
        "must "
        "be of the class and layout (parameters, groups, bounds) of the program's individuals. "
        "Overrides the checkpoint config-file setting"
    );
    gpb.registerCLParameter(
        "start_individual",
        start_individual_,
        "A file holding one individual, as --best_individual writes it: the run starts from it, "
        "evaluated anew (a fitness it carries is not taken). It must be of the class and layout "
        "of the program's individuals. It comes first among the start individuals, and the first "
        "algorithm fills its population from them; a content creator does not add to it. Not "
        "together with --checkpoint"
    );
    gpb.registerCLParameter(
        "best_individual",
        best_individual_,
        "A file the best individual of the run is written to at its end (replaced as a whole). A "
        "file of that name is removed when the run starts, so a run without a result leaves "
        "none. --start_individual reads it and may name the same file, to improve it run by run: "
        "the file then stays until the best of the run replaces it"
    );
    this->addRunLimitOptions_(gpb);
    // The configuration file has been read: its value is the default of the option
    gpb.registerCLParameter<bool>(
        "gpu_random_numbers",
        gpu_random_numbers_,
        gpu_random_numbers_,
        "Draw the submitter's random numbers on the GPU (a build with the CUDA random-number "
        "backend "
        "and a device); clients always use the CPU. Overrides the gpu_random_numbers config-file "
        "setting",
        Gem::Common::GCL_IMPLICIT_ALLOWED,
        true
    );
}

/******************************************************************************/
void GOptimizationDescription::configure(Gem::Courtier::ProcessRole role) {
    // A malformed entry of -a or of the key optimization_algorithms is refused at the start, not when the chain
    // is made, and before anything of the process is configured
    if(role == Gem::Courtier::ProcessRole::SUBMITTER) {
        (void)this->algorithms();
    }
    // Only the submitter takes GPU random numbers when they are chosen, before its first draw. A
    // client only evaluates and draws few random numbers; on the GPU each client would pay for a CUDA
    // context, and many clients on one machine exhaust the device's memory.
    if(role == Gem::Courtier::ProcessRole::SUBMITTER && gpu_random_numbers_) {
        Gem::Hap::setUseGpuRandomNumbers(true);
    }
    static std::once_flag random_numbers;
    std::call_once(random_numbers, [this] {
        Gem::Hap::randomFactory()->setNRandomNumberThreads(n_random_number_threads_);
    });
}

/******************************************************************************/
std::vector<GAlgorithmEntry> GOptimizationDescription::algorithms() const {
    auto const [text, source] = algorithmsGiven_();
    return text ? parseAlgorithmList(*text, std::string(source)) : std::vector<GAlgorithmEntry>{};
}

std::string GOptimizationDescription::algorithmsSource() const {
    return std::string(algorithmsGiven_().second);
}

std::pair<std::optional<std::string>, std::string_view>
GOptimizationDescription::algorithmsGiven_() const {
    if(cl_algorithms_) {
        return {cl_algorithms_, "-a"};
    }
    if(file_algorithms_) {
        return {file_algorithms_, "the key optimization_algorithms"};
    }
    return {std::nullopt, ""};
}

const std::optional<std::filesystem::path> &GOptimizationDescription::checkpointFile() const {
    return checkpoint_;
}

const std::optional<std::filesystem::path> &GOptimizationDescription::startIndividualFile() const {
    return start_individual_;
}

const std::optional<std::filesystem::path> &GOptimizationDescription::bestIndividualFile() const {
    return best_individual_;
}

void GOptimizationDescription::addRunLimitOptions_(Gem::Common::GParserBuilder &gpb) {
    gpb.registerCLParameter<std::uint64_t>(
        "max_run_evaluations",
        max_run_evaluations_,
        max_run_evaluations_,
        "0: none. The maximum number of evaluations of the whole run, through all algorithms of "
        "the "
        "chain; an iteration that could exceed it is not begun. A resumed run counts those before "
        "its checkpoint. min_iterations and min_duration of the running algorithm come first. "
        "Overrides the max_run_evaluations config-file setting"
    );
    gpb.registerCLParameter<Gem::Common::GHmsDuration>(
        "max_run_duration",
        max_run_duration_,
        max_run_duration_,
        "0: none. The maximum duration of the whole run, through all algorithms of the chain, as "
        "hh:mm:ss, mm:ss or seconds; the run ends with its result. min_iterations and min_duration "
        "of the running algorithm come first. Overrides the max_run_duration config-file setting",
        Gem::Common::GCL_IMPLICIT_NOT_ALLOWED,
        Gem::Common::GHmsDuration{}
    );
}

/******************************************************************************/
std::uint64_t GOptimizationDescription::maxRunEvaluations() const {
    return max_run_evaluations_;
}

/******************************************************************************/
Gem::Common::GHmsDuration GOptimizationDescription::maxRunDuration() const {
    return max_run_duration_;
}

/******************************************************************************/
bool GOptimizationDescription::recordBestFitness() const {
    return record_best_fitness_;
}

std::uint16_t GOptimizationDescription::nRandomNumberThreads() const {
    return n_random_number_threads_;
}

bool GOptimizationDescription::gpuRandomNumbers() const {
    return gpu_random_numbers_;
}

GIndividualFactoryPtr GOptimizationDescription::loadedIndividual() const {
    return taken_.individual;
}

/******************************************************************************/
int runOptimization(int argc, char **argv, OptimizationSteps steps) {
    GOptimizationDescription description;
    Gem::Courtier::GLauncherT<Genome::GGenome> launcher(argc, argv, steps.config_file);
    return launcher.run(
        description,
        {.user_options = std::move(steps.user_options),
         .prepare = std::move(steps.prepare),
         .produce = [&description, &optimize = steps.optimize] -> int {
             if(not optimize) {
                 return 0;
             }
             GOptimizer go(description);
             return optimize(go, description);
         }}
    );
}

/******************************************************************************/

} /* namespace Gem::Geneva */
