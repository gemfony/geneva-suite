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

// Standard headers go here
#include <chrono>
#include <filesystem>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// Geneva headers go here
#include "common/GHmsDuration.hpp"
#include "common/GSettings.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GPostProcessorT.hpp"

namespace Gem::Geneva {

/******************************************************************************/
/**
 * @brief The settings of GExternalPostOptimizer; keys() lets a program read them from a
 * configuration file (Gem::Common::readSettings())
 */
struct GExternalPostOptimizerSettings {
    /**
     * @brief The Geneva program that optimizes the individual: a name without a directory part
     * (GCUDAWorker) is looked up in PATH, a path with one (./GCUDAWorker) is taken relative to the
     * working directory of the process that post-processes (on a client: the client's)
     */
    std::filesystem::path program;
    /** @brief Its options, split at whitespace into separate arguments (no shell, no quoting) */
    std::string options;
    /**
     * @brief The configuration directory of the program's run: every *.json of this directory, as
     * it is when the run starts, with config_overrides applied, goes into config/ of the run
     * directory; empty: none. A relative path is taken relative to the working directory of the
     * process that post-processes (on a client: the client's), whose own configuration directory
     * the default names
     */
    std::filesystem::path config_directory = "./config";
    /**
     * @brief A file of overrides of config_directory, in the form of config-overrides.json
     * ({ "FILE": { "key": value } }), read when each run starts; empty: none
     */
    std::filesystem::path config_overrides;
    /**
     * @brief Every entry of this directory but config/ is linked into the run directory, in which
     * the program runs (data it reads, a module); empty: none. A relative path is taken relative
     * to the working directory of the process that post-processes
     */
    std::filesystem::path template_directory;
    /** @brief Where each run gets a directory of its own, removed after the run */
    std::filesystem::path run_directory = "./post-optimization-runs";
    /** @brief The time after which a run is ended and the post-processing fails (0: none) */
    Gem::Common::GHmsDuration time_limit{};
    /** @brief The time without new output after which a run is ended and fails (0: none) */
    Gem::Common::GHmsDuration output_silence_limit{};
    /**
     * @brief Whether a stop request ends a running program; without, the program is waited for
     * -- on a client only until the end of the run, when the client ends it
     */
    bool end_on_stop_request = true;

    /** @brief Refuses settings that cannot work: a program must be named */
    void check() const;

    /**
     * @brief The keys of the configuration file, each bound to its member (common/GSettings.hpp)
     * @return The description
     */
    // NOLINTNEXTLINE(readability-function-size): a table, one entry per key
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(
            setting(
                "program",
                &GExternalPostOptimizerSettings::program,
                "The Geneva program that optimizes each evaluated individual, started from it\n"
                "(--start_individual) and handing back its best (--best_individual). A name\n"
                "without a directory part (GCUDAWorker) is looked up in PATH, a path with one\n"
                "(./GCUDAWorker) is taken relative to the working directory of the process that\n"
                "evaluates (on a client: the client's)"
            ),
            setting(
                "options",
                &GExternalPostOptimizerSettings::options,
                "The program's options, e.g. its consumer (--consumer batch); split at\n"
                "whitespace into separate arguments (no shell, no quoting)"
            ),
            setting(
                "config_directory",
                &GExternalPostOptimizerSettings::config_directory,
                "The configuration directory of the program's run: every *.json in it, as it is\n"
                "when the run starts, with config_overrides applied, goes into config/ of the run\n"
                "directory; empty: none. The default is the configuration directory of the\n"
                "process that evaluates"
            ),
            setting(
                "config_overrides",
                &GExternalPostOptimizerSettings::config_overrides,
                "A file of overrides of config_directory, in the form of config-overrides.json\n"
                "({ \"FILE\": { \"key\": value } }), read when each run starts; empty: none"
            ),
            setting(
                "template_directory",
                &GExternalPostOptimizerSettings::template_directory,
                "A directory whose entries but config/ (data the program reads, a module) are\n"
                "linked into the run directory, in which the program runs; empty: none"
            ),
            setting(
                "run_directory",
                &GExternalPostOptimizerSettings::run_directory,
                "The directory in which every run gets a directory of its own, removed after\n"
                "the run"
            ),
            setting(
                "time_limit",
                &GExternalPostOptimizerSettings::time_limit,
                "0: none. The time after which a run is ended and the evaluation counts as\n"
                "failed, as hh:mm:ss, mm:ss or seconds (whole seconds; a fraction is rounded up)"
            ),
            setting(
                "output_silence_limit",
                &GExternalPostOptimizerSettings::output_silence_limit,
                "0: none. The time without a new line of output after which a run is ended and\n"
                "the evaluation counts as failed (whole seconds; a fraction is rounded up). The\n"
                "program must flush each line it writes: output to a file is block-buffered"
            ),
            setting(
                "end_on_stop_request",
                &GExternalPostOptimizerSettings::end_on_stop_request,
                "true (the default): a stop request (a batch system's warning signal) ends a\n"
                "running program, and the evaluation counts as failed (on a client it is not\n"
                "returned); false: a running program is waited for -- on a client only until\n"
                "the end of the run, when the client ends it"
            )
        );
    }
};

/******************************************************************************/
/**
 * A post-processor that improves an evaluated individual with a run of an external Geneva program:
 * a distributed local optimization when the individual is evaluated on a client. It writes the
 * individual and the configuration of the run -- the configuration directory of the process that
 * evaluates, with a few overrides, as both are when the run starts -- into a run directory of its
 * own (Gem::Common::runWithFileExchange()), starts the program
 * there with --start_individual and --best_individual (GOptimizer), in its own process with its own
 * consumer -- e.g. --consumer batch on the client's GPU -- and gives the individual the parameters
 * and the fitness of the program's best. A changed individual travels back to the server whole
 * (Genome::GenevaCommand::EVALUATED_AND_MODIFIED); the process that post-processed logs one line
 * for it.
 *
 * The program's best is taken only if it is not worse than the individual, by the fitness of the first
 * criterion and in the individual's own direction (MaxMode); otherwise the individual stays as it is, and
 * one line is logged. Two evaluations are compared, that of this process and that of the program: where
 * config_overrides changes how the program evaluates, or the evaluation is noisy, the comparison is
 * inexact.
 *
 * The individual the program starts from carries no post-processor and no algorithm scratch, and is
 * evaluated there once more, so that every fitness of the program's run comes from the program
 * itself. The program needs the individual's class (linked in, or loaded from a module).
 *
 * A run that fails, is ended (its time limit, its output silence limit, a stop request) or writes no
 * usable best individual makes the post-processing fail with what is known of the program
 * (Gem::Common::GProgramFailure): the individual is reported as failed and keeps the parameters it
 * had. On a client, an evaluation that fails while a stop is requested is not returned at all.
 *
 * Each evaluation starts a program of its own: a client that evaluates m items at once
 * (parallel_evaluations) runs m programs at once, each with its own threads or its own use of the
 * GPU. A client that runs external post-optimizations is best given --parallel_evaluations 1.
 */
class GExternalPostOptimizer // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::
        GReflectiveInterfaceT<GExternalPostOptimizer, GPostProcessorBaseT<Genome::GGenome>> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() and compare token. */
    static constexpr std::string_view class_name = "GExternalPostOptimizer";

    /** @brief Initialization with the settings (check() is applied) */
    explicit GExternalPostOptimizer(GExternalPostOptimizerSettings settings);
    /** @brief The copy constructor @param cp The post-optimizer to copy */
    GExternalPostOptimizer(const GExternalPostOptimizer &cp) = default;
    ~GExternalPostOptimizer() override = default;

    /** @brief The settings @return What runs and how */
    [[nodiscard]] GExternalPostOptimizerSettings settings() const;
    /** @brief Replaces the settings (check() is applied) */
    void setSettings(GExternalPostOptimizerSettings settings);

protected:
    /**
     * @brief Single declaration of this class's local data members
     *
     * @return A tuple of named, comparable/serializable references to this object's local data members
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("program_", self.settings_.program),
            Gem::Common::makeMember("options_", self.settings_.options),
            Gem::Common::makeMember("config_directory_", self.settings_.config_directory),
            Gem::Common::makeMember("config_overrides_", self.settings_.config_overrides),
            Gem::Common::makeMember("template_directory_", self.settings_.template_directory),
            Gem::Common::makeMember("run_directory_", self.settings_.run_directory),
            Gem::Common::makeMember("time_limit_", self.settings_.time_limit),
            Gem::Common::makeMember("output_silence_limit_", self.settings_.output_silence_limit),
            Gem::Common::makeMember("end_on_stop_request_", self.settings_.end_on_stop_request)
        );
    }

    /**
     * @brief Runs the program on a copy of the individual and gives the individual its best
     */
    bool raw_processing_(Genome::GGenome &p) override;

private:
    /** @brief The default constructor, for de-serialization only */
    GExternalPostOptimizer();

    /** @brief The configuration files of a run: file name and text */
    [[nodiscard]] std::vector<std::pair<std::filesystem::path, std::string>> configFiles_() const;

    /**************************************************************************/
    // Data
    GExternalPostOptimizerSettings settings_; ///< What runs and how
};

/******************************************************************************/

} /* namespace Gem::Geneva */
