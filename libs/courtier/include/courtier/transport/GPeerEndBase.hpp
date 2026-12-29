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

// Standard headers go here
#include <atomic>
#include <deque>
#include <string>
#include <utility>

// Boost headers go here
#include <boost/asio/any_io_executor.hpp>

// Geneva headers go here
#include "courtier/transport/GPeerI.hpp"

namespace Gem::Courtier::Consumers {

/******************************************************************************/
/**
 * What the ends of the transports that move a message as a whole (websocket, MQTT) have in common:
 * the role's handlers and their end (report_()), the hold on the handler context until then, the
 * request of a close from any thread (close(), which hands the close to the end's own executor
 * after the messages handed over before) and the queue of the messages that wait to be sent.
 * The rest -- how a message is written, how a close goes out -- is the transport's.
 */
class GPeerEndBase : public GPeerI {
public:
    /**
     * @brief Closes in the regular way after what was handed to send() before: the first call
     * hands the close to the end's executor (postClose_()), every later one does nothing. Any
     * thread, also inside one of the peer's handlers.
     * @param how What the other end is told
     */
    void close(GPeerClose how) final {
        if(close_requested_.exchange(true)) {
            return;
        }
        this->postClose_(how);
    }

protected:
    /** @brief The end's constructor sets owner_work_, once it has its handler strand */
    GPeerEndBase() = default;

    /**
     * @brief Begins the close on the end's own executor, after the messages handed over before;
     * called once, by close()
     * @param how What the other end is told
     */
    virtual void postClose_(GPeerClose how) = 0;

    /**
     * @brief On the handler strand (or where no handler runs any more): tells the role that the
     * connection is over, once, drops the handlers and with them the end's hold on the role, and
     * lets go of the handler context
     * @param end Why it ended @param how What the other end's close said
     * @param detail Words about it
     */
    void report_(GPeerEnd end, GPeerClose how, const std::string &detail) {
        GPeerHandlers handlers = std::move(handlers_);
        handlers_ = GPeerHandlers{};
        if(handlers.on_closed) {
            handlers.on_closed(end, how, detail);
        }
        owner_work_ = {};
    }

    GPeerHandlers handlers_; ///< Set by start(); used on the handler strand; dropped at the end
    /// A tracked executor of the handler context: keeps it busy until the end has been reported
    boost::asio::any_io_executor owner_work_;
    std::deque<GMessage> send_queue_;          ///< Messages waiting to be sent (end's executor)
    std::atomic<bool> close_requested_{false}; ///< close() was called (any thread)
};

/******************************************************************************/

} /* namespace Gem::Courtier::Consumers */
