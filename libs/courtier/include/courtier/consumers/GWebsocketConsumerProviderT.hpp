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

// Geneva header files go here
#include "courtier/consumers/GPeerConsumerProviderT.hpp"
#include "courtier/consumers/GWebsocketConsumerT.hpp"
#include "courtier/transport/GWebsocketTransportT.hpp" // GWebsocketClientT

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief The provider of the websocket consumer ("websocket"): a server and its clients, which
 * connect to it. Its options are the description of GWebsocketConsumerConfig.
 * @tparam processable_type The item type
 */
template <ProcessableItem processable_type>
using GWebsocketConsumerProviderT =
    GPeerConsumerProviderT<processable_type, GWebsocketConsumerT, Consumers::GWebsocketClientT>;

/******************************************************************************/

} /* namespace Gem::Courtier */
