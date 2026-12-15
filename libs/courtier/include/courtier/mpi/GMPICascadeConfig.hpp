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

/*
 * The configuration of the MPI cascade (GMPICascade.hpp): how many processes a group has, how the
 * processes of the base communicator are laid out, and how long a wait of the cascade pauses
 * between two looks. This header includes no MPI header: a program reads and writes the
 * configuration file, and a test checks it, without MPI.
 */

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard headers go here
#include <chrono>
#include <cstdint>
#include <string>
#include <tuple>

// Geneva headers go here
#include "common/GCommonEnums.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GSettings.hpp"
#include "common/concurrency/GBackoff.hpp"
#include "courtier/GCourtierEnums.hpp"

namespace Gem::Courtier {

/******************************************************************************/
/**
 * How the processes of a cascade's base communicator are laid out. The layout follows from how the
 * program is started (the consumer it is started for), so it is set by the program and is not a
 * key of the configuration file.
 */
enum class GMPICascadeLayout : Gem::Common::ENUMBASETYPE {
    SUBMITTER_AND_GROUPS =
        0,          ///< base rank 0 submits through courtier's MPI protocol; groups follow
    GROUPS_ONLY = 1 ///< every rank belongs to a group; the leads reach their work otherwise
};

/** @brief The names of the layouts */
constexpr auto gem_enum_names(GMPICascadeLayout) {
    return std::to_array<std::pair<GMPICascadeLayout, std::string_view>>(
        {{GMPICascadeLayout::SUBMITTER_AND_GROUPS, "SUBMITTER_AND_GROUPS"},
         {GMPICascadeLayout::GROUPS_ONLY, "GROUPS_ONLY"}}
    );
}

/******************************************************************************/
/**
 * @brief The configuration of a cascade (GMPICascade). An aggregate, as the consumers'
 * configuration structs: a program may fill it itself or read the group size and the poll
 * pauses from the cascade's configuration file with Gem::Common::readSettings(), which checks the
 * values (check()) on rank 0 when it reads them; every rank checks them again after the broadcast.
 *
 * Only rank 0 of the base communicator provides it; the cascade broadcasts rank 0's values to every
 * rank and checks them there (check()), so that every rank refuses a bad configuration alike.
 */
struct GMPICascadeConfig {
    /// The processes of one group, the lead included; the key sub_client_group_size of the file
    std::uint16_t group_size = MPI_CASCADE_DEFAULT_GROUP_SIZE;
    /// How the base communicator is laid out; set by the program, no key
    GMPICascadeLayout layout = GMPICascadeLayout::SUBMITTER_AND_GROUPS;
    /**
     * The first pause of a polled wait of the cascade after a look that found nothing; the key
     * sub_client_poll_pause_min_us of the file
     */
    std::chrono::microseconds pause_min = MPI_PEER_POLL_PAUSE_MIN;
    /// The longest pause of a polled wait of the cascade; the key sub_client_poll_pause_max_us
    std::chrono::microseconds pause_max = MPI_PEER_POLL_PAUSE_MAX;
    // NOLINTEND(readability-identifier-naming)

    /**
     * @brief The keys of the file MPI_CASCADE_CONFIG_FILE, read with Gem::Common::readSettings(),
     * which writes the file with the current values as its defaults if it is absent (under
     * --update_configs it is refreshed in place) and runs check(). The layout has no key: the
     * program sets it.
     * @return The description (common/GSettings.hpp)
     */
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(
            setting(
                "sub_client_group_size",
                &GMPICascadeConfig::group_size,
                "The number of processes of one group of the MPI cascade, the lead included; each "
                "group evaluates one item at a time"
            ),
            setting(
                "sub_client_poll_pause_min_us",
                &GMPICascadeConfig::pause_min,
                "The shortest pause in microseconds between two looks of a waiting process of the "
                "MPI cascade (a member waiting for its lead, a lead waiting for its members); the "
                "pause doubles up to sub_client_poll_pause_max_us while nothing comes. Greater "
                "than 0"
            ),
            setting(
                "sub_client_poll_pause_max_us",
                &GMPICascadeConfig::pause_max,
                "The longest pause in microseconds between two looks of a waiting process of the "
                "MPI cascade; at least sub_client_poll_pause_min_us"
            )
        );
    }

    /**
     * @brief Refuses a configuration a cascade cannot use: a group size of 0, a layout that is
     * not one of the two, or poll pauses that break GBackoff's rule (GBackoff::check()).
     *
     * @throws GException naming what is wrong
     */
    void check() const {
        if(group_size == 0) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "The group size of the MPI cascade (sub_client_group_size) is 0; a group has "
                << "at least one process, its lead" << '\n'
            );
        }
        if(layout != GMPICascadeLayout::SUBMITTER_AND_GROUPS &&
           layout != GMPICascadeLayout::GROUPS_ONLY) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "The layout of the MPI cascade has the unknown value "
                << static_cast<Gem::Common::ENUMBASETYPE>(layout) << '\n'
            );
        }
        try {
            Gem::Common::Concurrency::GBackoff::check(pause_min, pause_max);
        }
        catch(const Gem::Common::GException &) {
            using micro = std::chrono::duration<double, std::micro>;
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "The poll pauses of the MPI cascade must satisfy "
                << "0 < sub_client_poll_pause_min_us <= sub_client_poll_pause_max_us, but "
                << "sub_client_poll_pause_min_us is " << micro(pause_min).count()
                << " and sub_client_poll_pause_max_us is " << micro(pause_max).count() << '\n'
            );
        }
    }
};

/******************************************************************************/

} /* namespace Gem::Courtier */
