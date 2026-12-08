/**
 * @file GSleepGroupIndividual.hpp
 */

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
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

// Geneva header files go here
#include "common/GSettings.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "geneva/genome/GGenomeT.hpp"

namespace Gem::Geneva::SubClientOverhead {

/******************************************************************************/
/**
 * The individual of GSubClientOverhead. Its evaluation of a nominal duration sleeps, as
 * GDelayIndividual's does, and its fitness is the sum of the squares of its parameter values.
 * evaluate() does it all in one process: the serial reference and a client without sub-clients.
 * A client with sub-clients evaluates it in its group of processes instead, with the item
 * processor of its lead (GSubClientOverhead.cpp): every process of the group gets a message with
 * an equal part of the time (or, if the evaluation is not split, the whole duration) and its share
 * of the parameter values, sleeps, and answers with the sum of the squares of its share; the
 * fitness is the sum of the answers. The individual itself knows nothing of MPI.
 */
class GSleepGroupIndividual // NOLINT(cppcoreguidelines-special-member-functions)
  : public Genome::GGenomeT<GSleepGroupIndividual> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("evaluation_time_", self.evaluation_time_),
            Gem::Common::makeMember("split_", self.split_)
        );
    }

public:
    /** @brief The class name, consumed by the generated name_() and compare token */
    static constexpr std::string_view class_name = "GSleepGroupIndividual";

    /**
     * @brief What the configuration file of the benchmark holds; the keys are those of
     * GDelayIndividual's file, so that the scripts set both alike
     */
    struct Config {
        std::size_t n_variables = 100;                           ///< Ballast double parameters
        std::string delays = "(0,10), (0,100), (1,0)";           ///< The (s,ms) evaluation times
        std::string result_file = "fullResults.C";               ///< The plot script
        std::string short_result_file = "shortDelayResults.txt"; ///< The table
        std::uint32_t n_measurements = 3;                        ///< Measurements per time
        Gem::Common::GHmsDuration inter_measurement_delay{
            std::chrono::seconds(1)
        }; ///< Between two times
        bool split_evaluation = true; ///< The group shares the time (or each sleeps all of it)
        /// The shortest pause between two looks; courtier's default for the waits of MPI
        std::chrono::microseconds poll_pause_min = Gem::Courtier::MPI_PEER_POLL_PAUSE_MIN;
        /// The longest pause between two looks; courtier's default for the waits of MPI
        std::chrono::microseconds poll_pause_max = Gem::Courtier::MPI_PEER_POLL_PAUSE_MAX;

        /** @brief The keys of the configuration file (common/GSettings.hpp) @return The description */
        static auto keys() {
            using Gem::Common::setting;
            return std::make_tuple(
                setting(
                    "n_variables",
                    &Config::n_variables,
                    "The number of (ballast) double parameters of the genome"
                ),
                setting(
                    "delays",
                    &Config::delays,
                    "The evaluation times the benchmark cycles through, as (seconds,milliseconds), "
                    "..."
                ),
                setting("result_file", &Config::result_file, "The plot script of the results"),
                setting(
                    "short_result_file",
                    &Config::short_result_file,
                    "The table of the results"
                ),
                setting(
                    "n_measurements",
                    &Config::n_measurements,
                    "The number of measurements of each evaluation time"
                ),
                setting(
                    "inter_measurement_delay",
                    &Config::inter_measurement_delay,
                    "The wait after the measurements of an evaluation time, as hh:mm:ss,\n"
                    "mm:ss or seconds"
                ),
                setting(
                    "split_evaluation",
                    &Config::split_evaluation,
                    "Whether the processes of a group share an evaluation time (or each sleeps all "
                    "of it)"
                ),
                setting(
                    "poll_pause_min",
                    &Config::poll_pause_min,
                    "Microseconds: the first pause of a process that looks for a message and finds "
                    "none;"
                    " the pause doubles up to poll_pause_max"
                ),
                setting(
                    "poll_pause_max",
                    &Config::poll_pause_max,
                    "Microseconds: the longest pause between two looks for a message"
                )
            );
        }
    };

    /** @brief The default constructor (for the archive) */
    GSleepGroupIndividual() = default;
    /** @brief The copy constructor */
    GSleepGroupIndividual(const GSleepGroupIndividual &) = default;
    /** @brief The destructor */
    ~GSleepGroupIndividual() override = default;

    /** @brief The evaluation times of a configuration */
    static std::vector<std::chrono::duration<double>> evaluationTimes(const Config &);
    /** @brief An individual of the given evaluation time */
    static std::shared_ptr<GSleepGroupIndividual>
    create(const Config &, const std::chrono::duration<double> &);

    /** @brief The nominal duration of an evaluation [s] */
    [[nodiscard]] double evaluationTime() const noexcept;
    /** @brief Whether the processes of a group share the evaluation time */
    [[nodiscard]] bool split() const noexcept;

protected:
    /** @brief Sleeps the evaluation time and computes the fitness, in this process alone */
    [[nodiscard]] std::vector<double> evaluate() const final;

private:
    double evaluation_time_ = 0.; ///< The nominal duration of an evaluation [s]
    bool split_ = true;           ///< Whether the group shares it
};

/**
 * The configuration file of GSleepGroupIndividual, relative to the working directory, for the
 * programs that do not name another one.
 */
inline constexpr std::string_view GSLEEPGROUPINDIVIDUAL_CONFIG_FILE =
    "./config/GSleepGroupIndividual.json";

} /* namespace Gem::Geneva::SubClientOverhead */
