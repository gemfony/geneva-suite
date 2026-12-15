/**
 * @file GDemoProcessingContainers.cpp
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

#include "GDemoProcessingContainers.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GEnumerate.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "courtier/GProcessingContainerT.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <iostream>
#include <memory>
#include <random>
#include <ranges>
#include <thread>
#include <vector>

namespace Gem::Courtier {

/********************************************************************************************/
/**
* The standard constructor -- Initialization with a single number (can e.g. be used as an id).
*
* @param snr The number to be stored in the object
*/
GSimpleContainer::GSimpleContainer(const std::size_t &snr)
  : Gem::Courtier::GProcessingContainerT<GSimpleContainer, bool>(1)
  , stored_number_(snr) { /* nothing */
}

/********************************************************************************************/
/**
* @brief Performs this object's processing task -- a no-op, as this class exists only for
* debugging and benchmarking. The input vector is ignored.
*/
void GSimpleContainer::process_([[maybe_unused]] const std::vector<bool> &res_vec) { /* nothing */
}

/********************************************************************************************/
/**
* @brief Prints this object's stored number to std::cout.
*/
void GSimpleContainer::print() const {
    std::cout << "storedNumber_ = " << stored_number_ << '\n';
}

/********************************************************************************************/
/**
 * @brief Retrieves the pay-load number.
 */
std::size_t GSimpleContainer::get_stored_number() const {
    return stored_number_;
}

/********************************************************************************************/
/**
 * The standard constructor -- Initialization with an amount of random numbers
 *
 * The numbers come from a standard engine, one per construction, seeded from std::random_device:
 * the tests only sort them, so any engine serves, and courtier and its tests do not depend on hap.
 *
 * @param nrnr The desired amount of random numbers to be added to the random_numbers_ vector
 */
GRandomNumberContainer::GRandomNumberContainer(const std::size_t &nrnr)
  : Gem::Courtier::GProcessingContainerT<GRandomNumberContainer, bool>(1) {
    std::mt19937_64 engine{std::random_device{}()};
    std::uniform_real_distribution<double> uniform_real_distribution;
    random_numbers_.reserve(nrnr);
    for(std::size_t i = 0; i < nrnr; i++) {
        random_numbers_.push_back(uniform_real_distribution(engine));
    }
}

/********************************************************************************************/
/**
 * @brief Performs this object's processing task: sorts the stored array of random numbers in place.
 * The input vector is ignored.
 */
void GRandomNumberContainer::process_([[maybe_unused]] const std::vector<bool> &res_vec) {
    std::ranges::sort(random_numbers_);
}

/********************************************************************************************/
/**
 * @brief Prints this object's random-number container (index and value per line) to std::cout.
 */
void GRandomNumberContainer::print() const {
    for(auto const &[i, value] : Gem::Common::enumerate(random_numbers_)) {
        std::cout << i << ": " << value << '\n';
    }
}

/********************************************************************************************/
/**
 * The standard constructor for the fault-injecting container.
 *
 * @param stored_number An id, used by tests to check item conservation
 * @param fm The fault to exhibit during process_()
 * @param sleep_ms The sleep length (ms) used by FaultMode::SLEEP
 */
GFaultyContainer::GFaultyContainer(std::size_t stored_number, FaultMode fm, unsigned int sleep_ms)
  : Gem::Courtier::GProcessingContainerT<GFaultyContainer, bool>(1)
  , stored_number_(stored_number)
  , fault_mode_(fm)
  , sleep_ms_(sleep_ms) { /* nothing */
}

/********************************************************************************************/
/**
 * @brief Performs this object's processing task by exhibiting the configured (mis-)behaviour.
 *
 * THROW_PROCESSING raises the dedicated GProcessingException (a std::exception, so it hits
 * GProcessableT::process()'s catch(std::exception&) branch); THROW_FATAL throws a non-std::exception,
 * exercising process()'s catch(...) fallback instead. The two modes thus cover process()'s two catch
 * handlers; either branch marks the item EXCEPTION_CAUGHT and re-throws it as a GProcessingException,
 * which the worker turns into a flagged item (same outcome). The input vector is ignored.
 */
void GFaultyContainer::process_([[maybe_unused]] const std::vector<bool> &res_vec) {
    switch(fault_mode_) {
    case FaultMode::NONE:
    case FaultMode::THROW_LOADING: // the fault is in the loading; an item that got through is fine
    case FaultMode::THROW_SAVING:  // likewise for the saving
    case FaultMode::THROW_SAVING_RESULT:
        registerResult(0, true);
        break;

    case FaultMode::SLEEP:
        std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms_));
        registerResult(0, true);
        break;

    case FaultMode::FLAG_ERROR:
        force_set_error("GFaultyContainer: injected FLAG_ERROR");
        break;

    case FaultMode::THROW_PROCESSING:
        throw GProcessingException(
            Gem::Common::GErrorStreamer()
            << "GFaultyContainer: injected GProcessingException" << '\n'
        );

    case FaultMode::THROW_FATAL:
        // Deliberately throw something that is NOT a std::exception, so it exercises
        // process()'s catch(...) fallback rather than its catch(std::exception&) branch.
        throw "GFaultyContainer: injected non-std::exception"; // NOLINT(bugprone-std-exception-baseclass)
    }
}

/********************************************************************************************/
namespace {
/// The load faults still armed in this process (see GFaultyContainer::armLoadFaults()).
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<std::size_t> g_load_faults_left{0};
/// The save faults still armed in this process (see GFaultyContainer::armSaveFaults()).
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<std::size_t> g_save_faults_left{0};

/** @brief Uses up one fault of @p left @param left The armed faults @return Whether one was left */
bool consumeFault(std::atomic<std::size_t> &left) noexcept {
    std::size_t n = left.load();
    while(n > 0) {
        if(left.compare_exchange_weak(n, n - 1)) {
            return true;
        }
    }
    return false;
}
} // namespace

/**
 * @brief Arms load faults in this process.
 *
 * @param n How many loads of an item with FaultMode::THROW_LOADING are to fail from now on
 */
void GFaultyContainer::armLoadFaults(std::size_t n) noexcept {
    g_load_faults_left.store(n);
}

/**
 * @brief How many armed load faults have not fired yet.
 *
 * @return The load faults still armed
 */
std::size_t GFaultyContainer::armedLoadFaults() noexcept {
    return g_load_faults_left.load();
}

/**
 * @brief Uses up one armed load fault.
 *
 * @return Whether one was left
 */
bool GFaultyContainer::consumeLoadFault() noexcept {
    return consumeFault(g_load_faults_left);
}

/**
 * @brief Arms save faults in this process.
 *
 * @param n How many saves of an item with FaultMode::THROW_SAVING (or of a processed item with
 *        THROW_SAVING_RESULT) are to fail from now on
 */
void GFaultyContainer::armSaveFaults(std::size_t n) noexcept {
    g_save_faults_left.store(n);
}

/**
 * @brief Uses up one armed save fault.
 *
 * @return Whether one was left
 */
bool GFaultyContainer::consumeSaveFault() noexcept {
    return consumeFault(g_save_faults_left);
}

/********************************************************************************************/
/**
 * @brief Retrieves the configured fault mode.
 *
 * @return The fault this container exhibits during process_()
 */
FaultMode GFaultyContainer::get_fault_mode() const {
    return fault_mode_;
}

/********************************************************************************************/
/**
 * @brief Retrieves the stored id number.
 *
 * @return The id used by tests to check item conservation
 */
std::size_t GFaultyContainer::get_stored_number() const {
    return stored_number_;
}

/********************************************************************************************/
/**
 * @brief A batch of numbered items, some of them faulty
 *
 * @param n How many items
 * @param first The number of the first item; the others follow it
 * @param faulty The positions in the batch of the items that exhibit @p fm
 * @param fm The fault of those items
 * @return The items
 */
std::vector<std::unique_ptr<GFaultyContainer>>
makeBatch(std::size_t n, std::size_t first, const std::vector<std::size_t> &faulty, FaultMode fm) {
    std::vector<std::unique_ptr<GFaultyContainer>> items;
    items.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        items.push_back(
            std::make_unique<GFaultyContainer>(
                first + i,
                std::ranges::contains(faulty, i) ? fm : FaultMode::NONE
            )
        );
    }
    return items;
}

/********************************************************************************************/
/**
 * @brief Counts the processed items of a batch
 *
 * @param items The batch; an empty slot counts as not processed
 * @return How many items are there and processed
 */
std::size_t countProcessed(const std::vector<std::unique_ptr<GFaultyContainer>> &items) {
    return static_cast<std::size_t>(std::ranges::count_if(items, [](const auto &item) {
        return item && item->is_processed();
    }));
}

/********************************************************************************************/

} // namespace Gem::Courtier
