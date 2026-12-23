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

// Standard headers
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// Geneva headers
#include "common/GCommonHelperFunctions.hpp" // GProgramResult (a call that failed)
#include "common/GHmsDuration.hpp"
#include "common/GSettings.hpp"
#include "courtier/GCourtierEnums.hpp" // PROGRAM_BACKEND_CONFIG_FILE, PROGRAM_BACKEND_NAME
#include "courtier/batch/GEvaluationBackendIT.hpp"

namespace Gem::Courtier::Batch {

/******************************************************************************/
/**
 * @brief The program backend's configuration (PROGRAM_BACKEND_CONFIG_FILE). The keys have the
 * names, meanings and defaults of the keys of the same purpose of an external evaluator individual
 * (a user such as Geneva's GExternalEvaluatorIndividual, docs/external-program.md), so that a user
 * learns them once.
 */
struct GProgramBackendConfig {
    std::string program_name = "./evaluator/evaluator.py"; ///< The external evaluation program
    std::optional<std::string> custom_options;             ///< not set: no custom options
    bool remove_exec_temporaries = true;                   ///< Whether run directories are removed
    /// The time after which a call is ended and its batch fails (0: none)
    Gem::Common::GHmsDuration evaluation_time_limit{};
    /// The time without new output after which a call is ended and its batch fails (0: none)
    Gem::Common::GHmsDuration output_silence_limit{};
    /**
     * Whether a stop request (Gem::Common::stopRequested()) ends a running call: a batch system's
     * warning ends running evaluations (they fail), and a client at the end of a run stops it
     */
    bool end_on_stop_request = true;

    /**
     * @brief The keys of the configuration file
     * @return The description (common/GSettings.hpp)
     */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(
            setting(
                "program_name",
                &GProgramBackendConfig::program_name,
                "The external program that evaluates a whole batch in one call"
            ),
            setting(
                "custom_options",
                &GProgramBackendConfig::custom_options,
                "Any custom options you wish to pass to the external program,\n"
                "split at whitespace into separate arguments (no shell, no quoting); null for none"
            ),
            setting(
                "remove_exec_temporaries",
                &GProgramBackendConfig::remove_exec_temporaries,
                "Indicates, whether the run directory of each call of the external program\n"
                "should be removed afterwards"
            ),
            setting(
                "evaluation_time_limit",
                &GProgramBackendConfig::evaluation_time_limit,
                "0: none. The time after which a call is ended and its whole batch counts as "
                "failed, as hh:mm:ss, mm:ss or seconds (whole seconds; a fraction is rounded up)"
            ),
            setting(
                "output_silence_limit",
                &GProgramBackendConfig::output_silence_limit,
                "0: none. The time without a new line of output (standard output or error) after "
                "which a call is ended and its whole batch counts as failed (whole seconds; a "
                "fraction is rounded up). The program must flush each line it writes: output to a "
                "file is block-buffered"
            ),
            setting(
                "end_on_stop_request",
                &GProgramBackendConfig::end_on_stop_request,
                "true (the default): a stop request ends a running evaluation program -- a batch "
                "system's warning signal (SIGUSR1, SIGHUP) on this process ends running "
                "evaluations, which count as failed, so that the run can stop and write its "
                "checkpoint in time, and a client at the end of a run stops its program; false: "
                "a running program is waited for -- on a client only until the end of the run, "
                "when the client ends it"
            )
        );
    }
};

/******************************************************************************/
/**
 * @brief What one call of the external program gave for a batch: n_items * n_results results,
 * row-major, and one reason per item it could not evaluate (empty for the others)
 */
struct ProgramBatchResults {
    std::vector<double> results;       ///< n_items * n_results values, row-major
    std::vector<std::string> failures; ///< n_items reasons; empty: the item was evaluated
    /// How the call ended, if it failed as a whole (not set: it ended with exit status 0)
    std::optional<Gem::Common::GProgramResult> failed_call;
    std::string output_tail; ///< The last lines of the call's output, if it failed as a whole
};

/**
 * @brief Evaluates a batch with one call of the external program of @p config:
 * `program [custom_options] --evaluate --input=FILE --output=FILE [--constants=FILE]`, in a run
 * directory of its own. This is the one writer of the parameter document and the one reader of the
 * result document of docs/external-program.md, with n_individuals the size of the batch: the
 * parameter document carries the values of each item in `vars`, the result document `isValid` and
 * `results[].rawResult` per item. A user that evaluates one candidate at a time (a user such as
 * Geneva's external evaluator individual) calls it with a batch of one. The problem constants, if
 * there are any, are one more file of raw bytes. A call that ends otherwise than with exit status
 * 0, reaches the time limit, or writes no or a malformed result document fails every item with the
 * reason; `isValid: false` fails its item alone. A result may be NaN, Infinity or -Infinity, as
 * Python writes them: it is handed on as the item's result, and what it means is up to the item.
 * @param config The program and its limits
 * @param parameters n_items * dim values, row-major
 * @param n_items The items of the batch
 * @param dim The values of one item
 * @param constants The problem constants (may be empty)
 * @param n_results The results of one item
 * @param run_id The run id the parameter document carries
 * @param parameter_file The name of the parameter document in the run directory
 * @return The results and the failures
 */
[[nodiscard]] ProgramBatchResults evaluateWithProgram(
    const GProgramBackendConfig &config,
    std::span<const double> parameters,
    std::size_t n_items,
    std::size_t dim,
    std::span<const std::byte> constants,
    std::size_t n_results,
    std::string_view run_id = "0",
    std::string_view parameter_file = "parameters.json"
);

/******************************************************************************/
/**
 * @brief The program evaluation backend: an external program evaluates a whole batch in one call
 * (evaluateWithProgram()). One call per batch pays the program's start-up (a simulation's setup, a
 * model's load) once per batch instead of once per candidate. Values reach the program as JSON
 * numbers, so a float batch is widened to double on the way out and narrowed on the way back.
 *
 * Built always; it joins the backend registry under PROGRAM_BACKEND_NAME for both scalars when the
 * library is loaded.
 *
 * @tparam scalar_type The element of the parameters and the results (float or double)
 */
template <typename scalar_type>
class GProgramBackendT final : public GEvaluationBackendIT<scalar_type> {
public:
    /**
     * @brief A backend that reads its configuration from @p config_file in initialize()
     * @param config_file The configuration file
     */
    explicit GProgramBackendT(
        std::filesystem::path config_file = std::filesystem::path(PROGRAM_BACKEND_CONFIG_FILE)
    )
      : config_file_(std::move(config_file)) { /* nothing */
    }

    /**
     * @brief Reads the configuration file; the program needs nothing of the marshaller
     * @param marshaller Unused
     */
    void initialize([[maybe_unused]] const GMarshallerBase &marshaller) override {
        config_ = Gem::Common::readSettings<GProgramBackendConfig>(config_file_);
    }

    /**
     * @brief Evaluates the batch with one call of the program; see evaluateWithProgram()
     * @param batch The packed batch and the buffers of its results and failures
     */
    void evaluate(const BatchView<scalar_type> &batch) override {
        // The program reads JSON numbers: a float batch is widened, a double batch read in place
        const std::vector<double> widened =
            std::is_same_v<scalar_type, double>
                ? std::vector<double>{}
                : std::vector<double>(batch.parameters.begin(), batch.parameters.end());
        const std::span<const double> parameters = [&] -> std::span<const double> {
            if constexpr(std::is_same_v<scalar_type, double>) {
                return batch.parameters;
            }
            else {
                return widened;
            }
        }();
        const ProgramBatchResults out = evaluateWithProgram(
            config_,
            parameters,
            batch.n_items,
            batch.dim,
            batch.constants,
            batch.n_results
        );
        for(std::size_t i = 0; i < out.results.size(); ++i) {
            batch.results[i] = static_cast<scalar_type>(out.results[i]);
        }
        for(std::size_t i = 0; i < batch.n_items; ++i) {
            batch.failures[i] = out.failures[i];
        }
        // How a call that failed as a whole ended reaches the items it failed
        if(out.failed_call && batch.failed_call != nullptr) {
            *batch.failed_call =
                GFailedCall{.run = *out.failed_call, .output_tail = out.output_tail};
        }
    }

    /** @brief Writes PROGRAM_BACKEND_CONFIG_FILE's defaults, keeping present values */
    void materializeConfigFile() const override {
        (void)Gem::Common::readSettings<GProgramBackendConfig>(config_file_);
    }

    /** @brief The name the backend is registered under @return PROGRAM_BACKEND_NAME */
    // NOLINTNEXTLINE(modernize-use-string-view): an override of a virtual; another backend may build its name, which a view would leave dangling
    [[nodiscard]] std::string name() const override {
        return std::string(PROGRAM_BACKEND_NAME);
    }

private:
    std::filesystem::path config_file_; ///< The configuration file, read in initialize()
    GProgramBackendConfig config_;      ///< The configuration, read in initialize()
};

/******************************************************************************/

} /* namespace Gem::Courtier::Batch */
