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

#include "common/GGlobalDefines.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "common/GCommonEnums.hpp"

namespace Gem::Courtier {

/******************************************************************************/
/**
 * @brief How one slot of a batch ended when the submission returned
 */
enum class SlotState : Gem::Common::ENUMBASETYPE {
    EVALUATED = 0,      ///< The slot's item was evaluated in this submission
    ERROR_REPORTED = 1, ///< Every attempt to evaluate it reported an error
    OUTSTANDING = 2,    ///< Nothing came back before the batch closed
    GIVEN_UP = 3,       ///< Nothing came back, and the consumer gave the slot up
    NOT_DUE = 4 ///< Nothing to evaluate: the item was processed before, or the slot is empty
};

/******************************************************************************/
/**
 * @brief What is known of one attempt to evaluate an item that reported an error. Courtier does not
 * classify it (a bug, a crash, a hang look alike from outside); it passes on what it observed.
 */
struct GAttempt {
    std::string message;          ///< The error text the evaluation reported
    std::optional<int> exit_code; ///< An external program's exit status, if known
    std::optional<int> signal;    ///< The signal that ended an external program, if known
    std::string output_tail;      ///< The last lines of an external program's output
    std::chrono::duration<double> duration{}; ///< How long the attempt took, as the consumer saw it
};

/******************************************************************************/
/**
 * @brief The outcome of one slot of a submission
 */
struct GSlotOutcome {
    SlotState state = SlotState::EVALUATED; ///< How the slot ended
    /// The attempts that reported an error, in order, also those of items a repair replaced
    std::vector<GAttempt> attempts;
    /// Outstanding: the time since the item was first handed out (0: it never was)
    std::chrono::duration<double> outstanding_for{};
    std::size_t copies = 0; ///< Outstanding: the copies of the item that went out besides it
    /**
     * Whether the submitter put an evaluated item into the slot, which had no result (the callable
     * of GBaseConsumerT::processBatch()); the state still says how the evaluation ended
     */
    bool filled = false;

    /** @brief @return Whether the evaluation of the slot's item came to no result */
    [[nodiscard]] bool withoutResult() const noexcept {
        return state != SlotState::EVALUATED && state != SlotState::NOT_DUE;
    }
    /** @brief @return Whether the slot holds no evaluated item */
    [[nodiscard]] bool unresolved() const noexcept {
        return this->withoutResult() && not filled;
    }
};

/******************************************************************************/
/**
 * @brief The outcome of every slot of a submission, in the order of the batch (GBaseConsumerT::
 * processBatch()). The submitter decides from it what to do with a slot that holds no evaluated
 * item; describe() puts what was observed into words for its messages.
 */
struct GBatchOutcome {
    std::vector<GSlotOutcome> slots; ///< One entry per slot of the batch
    /**
     * Whether the wait for the batch was ended by its producer's wait end (a stop request, a
     * deadline, a termination file; GSubmissionPolicy::wait_end) while slots were open: the slots
     * without a result are no sign of trouble with their evaluation
     */
    bool wait_ended = false;

    /**
     * @brief The number of slots in a state
     * @param state The state
     * @return How many slots ended in it
     */
    [[nodiscard]] std::size_t count(SlotState state) const noexcept {
        return static_cast<std::size_t>(std::ranges::count(slots, state, &GSlotOutcome::state));
    }

    /** @brief @return Whether some slot holds no evaluated item */
    [[nodiscard]] bool anyUnresolved() const noexcept {
        return std::ranges::any_of(slots, &GSlotOutcome::unresolved);
    }

    /**
     * @brief The slots without a result in words, also those the submitter filled: for each, its
     * position and state, the attempts of an error reported (message, exit status or signal, the
     * end of the output, duration), the time and copies of an outstanding one
     * @return The text; empty if every slot that was due is evaluated
     */
    [[nodiscard]] std::string describe() const {
        std::ostringstream text;
        for(std::size_t pos = 0; pos < slots.size(); ++pos) {
            describeSlot(text, pos, slots[pos]);
        }
        return text.str();
    }

private:
    /**
     * @brief Puts one slot into words, if its evaluation came to no result
     * @param text Where the words go @param pos The slot's position @param slot The slot
     */
    static void describeSlot(std::ostringstream &text, std::size_t pos, const GSlotOutcome &slot) {
        switch(slot.state) {
        case SlotState::EVALUATED:
        case SlotState::NOT_DUE:
            break;
        case SlotState::ERROR_REPORTED: {
            text << "Slot " << pos << ": an error was reported in each of " << slot.attempts.size()
                 << " attempt(s)" << '\n';
            for(std::size_t a = 0; a < slot.attempts.size(); ++a) {
                describeAttempt(text, a, slot.attempts[a]);
            }
        } break;
        case SlotState::OUTSTANDING:
        case SlotState::GIVEN_UP:
            text << "Slot " << pos << ": nothing came back"
                 << (slot.state == SlotState::GIVEN_UP ? " and it was given up" : "")
                 << " (out for " << slot.outstanding_for.count() << " s, " << slot.copies
                 << " copies)" << '\n';
            break;
        }
    }

    /**
     * @brief Puts one attempt into words
     * @param text Where the words go @param a The attempt's position @param attempt The attempt
     */
    static void describeAttempt(std::ostringstream &text, std::size_t a, const GAttempt &attempt) {
        text << "  attempt " << (a + 1) << " (" << attempt.duration.count() << " s)";
        if(attempt.exit_code) {
            text << ", exit status " << *attempt.exit_code;
        }
        if(attempt.signal) {
            text << ", ended by signal " << *attempt.signal;
        }
        text << ": " << attempt.message << '\n';
        if(not attempt.output_tail.empty()) {
            text << "  the end of its output:" << '\n' << attempt.output_tail << '\n';
        }
    }
};

/******************************************************************************/
/**
 * @brief What a consumer's dispatch round tells about one slot besides the item's status: how long
 * its evaluation took as the consumer saw it, and, for a slot left outstanding, how long it has
 * been out and how many copies went out besides it
 */
struct GSlotReport {
    std::chrono::duration<double> duration{};        ///< A returned slot: how long it took
    std::chrono::duration<double> outstanding_for{}; ///< An outstanding slot: how long it is out
    std::size_t copies = 0;                          ///< An outstanding slot: its copies
    bool given_up = false; ///< An outstanding slot: the consumer gave it up after its copies
};

/******************************************************************************/

} /* namespace Gem::Courtier */
