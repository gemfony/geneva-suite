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
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

// Boost header files go here
#include <boost/json.hpp>

// Geneva header files go here
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GNumberOrAuto.hpp"
#include "common/GSettings.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"
#include "hap/GRandomT.hpp"

namespace Gem::Geneva::Individuals {

/******************************************************************************/

inline constexpr std::string_view GEEI_DEF_PROGNAME = "./evaluator/evaluator.py";
inline constexpr std::string_view GEEI_DEFAULT_PAR_FILE_BASE_NAME = "parameter_file";
inline constexpr bool GEEI_DEFAULT_REMOVE_TEMPORARIES = true;
inline constexpr std::chrono::seconds GEEI_DEFAULT_EVALUATION_TIME_LIMIT{0};

/******************************************************************************/
/**
 * This individual calls an external program to evaluate a given set of parameters. The
 * structure of the individual is determined from information given by the external program; its
 * parameters are double values.
 *
 * External programs should understand at least the following command line
 * arguments with obvious meanings
 *
 * --init
 * --setup --initvalues=[min/max/random] --output=setupFile.json
 * --evaluate --input=paramsFile.json   --output=result_file.json
 * --archive  --input=archiveFile.json
 * --finalize
 *
 * The program is started without a shell (Gem::Common::runExternalCommand): each of these arguments
 * reaches it as one argument, file names unquoted. The configured custom options ("custom_options")
 * are placed before them, split at whitespace into separate arguments; quotes in them are not
 * interpreted. A program that needs shell syntax is called through a script.
 *
 * The parameter / result / setup files exchanged with the external program are JSON documents,
 * described in docs/external-program.md. Installed as the module libGExternalEvaluatorIndividual.so,
 * the individual is run without a program of one's own by
 * "geneva-optimize --individual GExternalEvaluatorIndividual". Each --setup, --evaluate and --archive
 * exchanges its files in a run directory of its own, created in the working directory and removed
 * afterwards (Gem::Common::runWithFileExchange); the file names passed to the program are absolute.
 * The program itself runs in the caller's working directory. An evaluation that takes longer than
 * its time limit is ended and counts as failed.
 *
 * A program that is ended (time limit) gets SIGTERM; if it starts further programs, it passes the
 * signal on to them or replaces itself with exec.
 */
class GExternalEvaluatorIndividual : public Genome::GGenomeT<GExternalEvaluatorIndividual> {
    ///////////////////////////////////////////////////////////////////////

    // The archive still default-constructs the concrete type on load; GReflectiveInterfaceAccess lets the mixin
    // reach the private localMembers_() below (from which serialize/load_/compare_/clone_/name_ derive).
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief Single declaration of this class's local data members
     * @return A tuple of named member references driving the generated serialize()/load_()/compare_()
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("program_name_", self.program_name_),
            Gem::Common::makeMember("custom_options_", self.custom_options_),
            Gem::Common::makeMember("parameter_file_base_name_", self.parameter_file_base_name_),
            Gem::Common::makeMember("run_id_", self.run_id_),
            Gem::Common::makeMember("remove_exec_temporaries_", self.remove_exec_temporaries_),
            Gem::Common::makeMember("evaluation_time_limit_", self.evaluation_time_limit_),
            Gem::Common::makeMember("output_silence_limit_", self.output_silence_limit_),
            Gem::Common::makeMember("end_on_stop_request_", self.end_on_stop_request_)
        );
    }

    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() and compare token. */
    static constexpr std::string_view class_name = "GExternalEvaluatorIndividual";

    /***************************************************************************/
    GExternalEvaluatorIndividual();

    /**
     * @brief Sets the name of the external evaluation program
     */
    void setProgramName(const std::string &program_name);
    /**
     * @brief Retrieves the name of the external evaluation program
     */
    [[nodiscard]] std::string programName() const;

    /**
     * @brief Sets any custom options that need to be passed to the external evaluation program
     */
    void setCustomOptions(const std::string &custom_options);
    /**
     * @brief Retrieves any custom options that need to be passed to the external evaluation program
     */
    [[nodiscard]] std::string customOptions() const;

    /**
     * @brief Sets the name (without ".json") of the parameter file in an evaluation's run directory
     */
    void setExchangeBaseName(const std::string &parameter_file);
    /**
     * @brief Retrieves the name (without ".json") of the parameter file in an evaluation's run directory
     */
    [[nodiscard]] std::string exchangeBaseName() const;

    /**
     * @brief Sets the number of results to be expected from the external evaluation program
     */
    void setNExpectedResults(const std::size_t &n_results);
    /**
     * @brief Retrieves the number of results to be expected from the external evaluation program
     */
    [[nodiscard]] std::size_t nExpectedResults() const;

    /**
     * @brief Allows to assign a run-id to this individual
     */
    void setRunId(const std::string &run_id);
    /**
     * @brief Allows to retrieve the run-id assigned to this individual
     */
    [[nodiscard]] std::string runId() const;

    /**
     * @brief Allows to specify whether the run directories of the exchanges should be removed
     */
    void setRemoveExecTemporaries(bool remove_exec_temporaries);
    /**
     * @brief Allows to check whether the run directories of the exchanges are removed
     */
    [[nodiscard]] bool removeExecTemporaries() const;

    /**
     * @brief Sets the time after which an evaluation is ended as failed; 0: none
     */
    void setEvaluationTimeLimit(std::chrono::seconds evaluation_time_limit);
    /**
     * @brief Retrieves the time after which an evaluation is ended as failed; 0: none
     */
    [[nodiscard]] std::chrono::seconds evaluationTimeLimit() const;

    /**
     * @brief Sets the time without a new line of output after which an evaluation is ended as
     * failed; 0: none
     */
    void setOutputSilenceLimit(std::chrono::seconds output_silence_limit);
    /**
     * @brief Retrieves the time without a new line of output after which an evaluation is ended
     * as failed; 0: none
     */
    [[nodiscard]] std::chrono::seconds outputSilenceLimit() const;

    /**
     * @brief Sets whether a stop request (Gem::Common::stopRequested()) ends a running evaluation
     * program, which then counts as failed: a batch system's warning ends running evaluations, and
     * a client at the end of a run stops its program. On by default.
     */
    void setEndOnStopRequest(bool end_on_stop_request);
    /** @brief @return Whether a stop request ends a running evaluation program */
    [[nodiscard]] bool endOnStopRequest() const;

    /***************************************************************************/
    /**
     * The configuration read from the config file by GIndividualFactoryT<GExternalEvaluatorIndividual>.
     * Besides the Gauss / bi-Gauss adaptor settings and the external-program parameters, three fields
     * (run_id, n_results_expected, random_start) are not parsed from the file but DISCOVERED by
     * buildGenome() when it queries the external evaluator; buildGenome writes them back so
     * applyConfig() can hand them to each produced individual.
     */
    struct Config {
        std::string program_name = std::string(GEEI_DEF_PROGNAME);
        std::optional<std::string> custom_options; ///< null: no custom options
        std::string parameter_file_base_name = std::string(GEEI_DEFAULT_PAR_FILE_BASE_NAME);
        std::string init_values = "random";
        bool remove_exec_temporaries = GEEI_DEFAULT_REMOVE_TEMPORARIES;
        Gem::Common::GHmsDuration evaluation_time_limit{GEEI_DEFAULT_EVALUATION_TIME_LIMIT};
        Gem::Common::GHmsDuration output_silence_limit{}; ///< 0: none
        bool end_on_stop_request = true; ///< Whether a stop request ends a running evaluation
        // Discovered by buildGenome() from the external evaluator's setup output (not parsed from file):
        std::string run_id;
        std::size_t n_results_expected = 1;
        bool random_start = false; ///< whether the setup asked for random start values

        /**
         * @brief The keys of the configuration file, each bound to its member (common/GSettings.hpp)
         * @return The description
         */
        // NOLINTNEXTLINE(readability-function-size): a table, one entry per key
        static auto keys() {
            using Gem::Common::setting;
            return std::make_tuple(
                setting(
                    "program_name",
                    &Config::program_name,
                    "The name of the external evaluation program"
                ),
                setting(
                    "custom_options",
                    &Config::custom_options,
                    "Any custom options you wish to pass to the external evaluator,\n"
                    "split at whitespace into separate arguments (no shell, no quoting); null for "
                    "none"
                ),
                setting(
                    "parameter_file",
                    &Config::parameter_file_base_name,
                    "The name (without .json) of the parameter file\n"
                    "in the run directory of each evaluation"
                ),
                setting(
                    "init_values",
                    &Config::init_values,
                    "Indicates, whether individuals should be initialized randomly (random),\n"
                    "with the lower (min) or upper (max) boundary of their value ranges"
                ),
                setting(
                    "remove_exec_temporaries",
                    &Config::remove_exec_temporaries,
                    "Indicates, whether the run directory of each exchange with the external "
                    "program\n"
                    "should be removed afterwards"
                ),
                setting(
                    "evaluation_time_limit",
                    &Config::evaluation_time_limit,
                    "0: none. The time after which an evaluation is ended and counts as failed, "
                    "as hh:mm:ss, mm:ss or seconds (whole seconds; a fraction is rounded up)"
                ),
                setting(
                    "output_silence_limit",
                    &Config::output_silence_limit,
                    "0: none. The time without a new line of output (standard output or error) "
                    "after which an evaluation is ended and counts as failed (whole seconds; a "
                    "fraction is rounded up). The program must flush each line it writes: output "
                    "to a file is block-buffered"
                ),
                setting(
                    "end_on_stop_request",
                    &Config::end_on_stop_request,
                    "true (the default): a stop request ends a running evaluation program -- a "
                    "batch "
                    "system's warning signal (SIGUSR1, SIGHUP) on this process ends running "
                    "evaluations, which count as failed, so that the run can stop and write its "
                    "checkpoint in time, and a client at the end of a run stops its program; "
                    "false: a running program is waited for -- on a client only until the end of "
                    "the run, when the client ends it"
                )
            );
        }
    };

    /**
     * @brief Queries the external evaluator for the individual structure and builds the flat genome;
     *  also records the discovered run_id / n_results_expected back into @p c.
     */
    static Genome::GGenomeData buildGenome(Config &c);
    /**
     * @brief Per-object post-config hook: applies the external-program parameters + discovered metadata
     */
    static void applyConfig(GExternalEvaluatorIndividual &ind, const Config &c);
    /**
     * @brief Teardown hook (called when the factory is destroyed): runs the external program --finalize
     */
    static void finalize(const Config &c);
    /**
     * @brief Submits a batch of best individuals to the external program for archiving (--archive).
     *  Reads the program name / custom options / exchange base name / run-id from the individuals.
     */
    static void archive(const std::vector<std::unique_ptr<GExternalEvaluatorIndividual>> &arch);

protected:
    /***************************************************************************/
    /**
     * @brief The evaluation hook: runs the external evaluation program and returns its per-criterion results.
     */
    [[nodiscard]] std::vector<double> evaluate() const final;

private:
    /***************************************************************************/

    std::string program_name_; ///< The name of the external program to be executed
    std::string
        custom_options_; ///< Any custom options that need to be provided to the external program
    std::string parameter_file_base_name_; ///< The name of the parameter file in the run directory
    std::string run_id_;                   ///< Identifies this run with a unique id
    bool remove_exec_temporaries_ =
        GEEI_DEFAULT_REMOVE_TEMPORARIES; ///< Indicates whether the run directories should be removed
    std::chrono::seconds evaluation_time_limit_{GEEI_DEFAULT_EVALUATION_TIME_LIMIT}; ///< 0: none
    bool end_on_stop_request_ = true; ///< Whether a stop request ends a running evaluation
    std::chrono::seconds output_silence_limit_{0}; ///< 0: none
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A factory for GExternalEvaluatorIndividual objects: an alias for the generic, config-driven
 * GIndividualFactoryT, for which GExternalEvaluatorIndividual supplies Config::keys() and the static
 * buildGenome / applyConfig / finalize hooks (plus the static archive() helper).
 * Call sites use ctor(path), get_as<>() and registerContentCreator().
 */
using GExternalEvaluatorIndividualFactory =
    Gem::Geneva::Genome::GIndividualFactoryT<GExternalEvaluatorIndividual>;

/******************************************************************************/

} /* namespace Gem::Geneva::Individuals */

/*************************************************************************************************/
///////////////////////////////////////////////////////////////////////////////////////////////////
/*************************************************************************************************/
