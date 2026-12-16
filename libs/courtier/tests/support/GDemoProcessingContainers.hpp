/**
 * @file GDemoProcessingContainers.hpp
 * The work items of courtier's tests and of its documentation program. They are not part of
 * the courtier library: they are built into courtier's test-support library
 * (libs/courtier/tests/support), which links courtier and common only.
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

// Standard headers go here
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GArchiveNamed.hpp" // archiveNamed / archiveNamedBase (named member / base emitters)
#include "courtier/GProcessingContainerT.hpp"
#include "courtier/GSubmissionPolicy.hpp"

namespace Gem::Courtier {

/**********************************************************************************************/
/**
 * This class implements the simplest-possible processing container object, used for tests of
 * the courtier lib.
 */
class GSimpleContainer final : public Gem::Courtier::GProcessingContainerT<GSimpleContainer, bool> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;

    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamedBase<Gem::Courtier::GProcessingContainerT<GSimpleContainer, bool>>(
            ar,
            "GProcessingContainerT_GSimpleContainer",
            *this
        );
        Gem::Common::archiveNamed(ar, "stored_number_", stored_number_);
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /**
     * @brief The standard constructor -- Initialization with a stored pay-load number
     * @param snr The number to store as this object's pay-load
     */
    explicit GSimpleContainer(const std::size_t &snr);
    /** @brief The copy constructor */
    GSimpleContainer(const GSimpleContainer &) = default;
    /** @brief The copy assignment operator */
    GSimpleContainer &operator=(const GSimpleContainer &) = default;
    /** @brief The move constructor */
    GSimpleContainer(GSimpleContainer &&) noexcept = default;
    /** @brief The move assignment operator */
    GSimpleContainer &operator=(GSimpleContainer &&) noexcept = default;
    /** @brief The destructor */
    ~GSimpleContainer() override = default;

    /** @brief Prints out this object's stored pay-load number */
    void print() const;
    /** @brief @return The pay-load number, so that a test can check it survived a round trip */
    [[nodiscard]] std::size_t get_stored_number() const;

private:
    /** @brief The default constructor -- only needed for de-serialization purposes */
    GSimpleContainer() = default;
    /**
     * @brief Allows to specify the tasks to be performed for this object (a no-op for this demo container)
     * @param res_vec An optional externally injected evaluation result vector (unused here)
     */
    void process_(const std::vector<bool> &res_vec) final;

    std::size_t stored_number_ = 0; ///< Holds the pay-load of this object
};

/**********************************************************************************************/
/**
 * This class implements a container of random objects, used for tests of the courtier lib.
 */
class GRandomNumberContainer final
  : public Gem::Courtier::GProcessingContainerT<GRandomNumberContainer, bool> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;

    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamedBase<
            Gem::Courtier::GProcessingContainerT<GRandomNumberContainer, bool>>(
            ar,
            "GProcessingContainerT_GRandomNumberContainer",
            *this
        );
        Gem::Common::archiveNamed(ar, "random_numbers_", random_numbers_);
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /**
     * @brief The standard constructor -- Initialization with an amount of random numbers
     * @param nrnr The desired count of random numbers to generate and store as the pay-load
     */
    explicit GRandomNumberContainer(const std::size_t &nrnr);

    /******************************************************************************************/
    // Defaulted constructors, destructor and assignment operators

    // Default constructor is in the private section (only needed for de-serialization)

    GRandomNumberContainer(const GRandomNumberContainer &) = default;
    ~GRandomNumberContainer() override = default;

    GRandomNumberContainer &operator=(GRandomNumberContainer const &) = default;

    GRandomNumberContainer(GRandomNumberContainer &&) noexcept = default;
    GRandomNumberContainer &operator=(GRandomNumberContainer &&) noexcept = default;

    /******************************************************************************************/

    /** @brief Prints out this object's random number container (index and value per line) */
    void print() const;

private:
    /** @brief The default constructor -- only needed for de-serialization purposes */
    GRandomNumberContainer() = default;
    /**
     * @brief Performs this object's processing task: sorts the stored random numbers in place
     * @param res_vec An optional externally injected evaluation result vector (unused here)
     */
    void process_(const std::vector<bool> &res_vec) final;

    std::vector<double> random_numbers_; ///< Holds the pay-load of this object
};

/**********************************************************************************************/
/**
 * Fault modes the GFaultyContainer can be asked to exhibit during process_(). The mode is
 * stored in the item and survives serialization, so it triggers identically whether the item
 * is processed locally (GStdThread/GSerial consumer) or on a remote client over the wire.
 */
enum class FaultMode : std::uint8_t {
    NONE = 0,       ///< Normal: register a result, no fault
    SLEEP = 1,      ///< Sleep for sleep_ms_ then register a result (slow worker)
    FLAG_ERROR = 2, ///< Call force_set_error() (clean error flag, no throw)
    THROW_PROCESSING =
        3, ///< Throw GProcessingException (a std::exception → process()'s catch(std::exception&); item flagged)
    THROW_FATAL = 4,   ///< Throw a non-std::exception: process()'s catch(...) path; item flagged
    THROW_LOADING = 5, ///< Throw while loading while load faults are armed (armLoadFaults())
    THROW_SAVING = 6,  ///< Throw while saving while save faults are armed (armSaveFaults())
    THROW_SAVING_RESULT = 7 ///< Like THROW_SAVING, but only an item that has been processed
};

/**********************************************************************************************/
/**
 * A processing container that can be instructed to misbehave during process_(), for stress-
 * and fault-injection tests of the courtier submission path. Like the other demo containers it
 * has no dependency on the geneva optimization library. The fault mode is serialized, so a
 * remote client will exhibit it after deserialization.
 */
class GFaultyContainer final : public Gem::Courtier::GProcessingContainerT<GFaultyContainer, bool> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;

    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        using Gem::Common::archiveNamed;
        Gem::Common::archiveNamedBase<Gem::Courtier::GProcessingContainerT<GFaultyContainer, bool>>(
            ar,
            "GProcessingContainerT_GFaultyContainer",
            *this
        );
        archiveNamed(ar, "stored_number_", stored_number_);
        archiveNamed(ar, "fault_mode_", fault_mode_);
        archiveNamed(ar, "sleep_ms_", sleep_ms_);
        if constexpr(not Gem::Common::archive_is_saving_v<archive_type>) {
            if(fault_mode_ == FaultMode::THROW_LOADING && consumeLoadFault()) {
                throw std::runtime_error("GFaultyContainer: injected failure while loading");
            }
        }
        else {
            if((fault_mode_ == FaultMode::THROW_SAVING ||
                (fault_mode_ == FaultMode::THROW_SAVING_RESULT && this->is_processed())) &&
               consumeSaveFault()) {
                throw std::runtime_error("GFaultyContainer: injected failure while saving");
            }
        }
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /**
     * @brief Standard constructor -- an id, the fault to exhibit, and an optional sleep length
     * @param stored_number An id used by tests to check item conservation
     * @param fm The fault mode to exhibit during process_() (defaults to NONE = normal behaviour)
     * @param sleep_ms The sleep length in milliseconds used by FaultMode::SLEEP (defaults to 0)
     */
    explicit GFaultyContainer(
        std::size_t stored_number,
        FaultMode fm = FaultMode::NONE,
        unsigned int sleep_ms = 0
    );
    GFaultyContainer(const GFaultyContainer &) = default;
    GFaultyContainer &operator=(const GFaultyContainer &) = default;
    GFaultyContainer(GFaultyContainer &&) noexcept = default;
    GFaultyContainer &operator=(GFaultyContainer &&) noexcept = default;
    ~GFaultyContainer() override = default;

    /**
     * @brief Retrieves the configured fault mode
     * @return The fault mode this container will exhibit during process_()
     */
    [[nodiscard]] FaultMode get_fault_mode() const;
    /**
     * @brief Retrieves the stored id/number
     * @return The id/number stored in this container
     */
    [[nodiscard]] std::size_t get_stored_number() const;

    /**
     * @brief Arms load faults in this process: the next @p n loads of an item with
     * FaultMode::THROW_LOADING throw. Without it such an item loads like any other, so the
     * process that submits the items and takes their results back is not affected.
     * @param n How many loads are to fail
     */
    static void armLoadFaults(std::size_t n) noexcept;
    /** @brief @return How many armed load faults have not fired yet */
    [[nodiscard]] static std::size_t armedLoadFaults() noexcept;
    /**
     * @brief Arms save faults in this process: the next @p n saves of an item with
     * FaultMode::THROW_SAVING (or of a processed item with THROW_SAVING_RESULT) throw.
     * @param n How many saves are to fail
     */
    static void armSaveFaults(std::size_t n) noexcept;

private:
    /** @brief The default constructor -- only needed for de-serialization purposes */
    GFaultyContainer() = default;
    /** @brief Uses up one armed load fault. @return Whether one was left */
    [[nodiscard]] static bool consumeLoadFault() noexcept;
    /** @brief Uses up one armed save fault. @return Whether one was left */
    [[nodiscard]] static bool consumeSaveFault() noexcept;
    /**
     * @brief Performs the configured (mis-)behaviour
     * @param res_vec An optional externally injected evaluation result vector (unused here)
     */
    void process_(const std::vector<bool> &res_vec) final;

    std::size_t stored_number_ = 0;          ///< Identifies the item (for conservation checks)
    FaultMode fault_mode_ = FaultMode::NONE; ///< The fault to exhibit during process_()
    unsigned int sleep_ms_ = 0;              ///< Sleep length for FaultMode::SLEEP
};

/**********************************************************************************************/
/**
 * @brief A batch of @p n items, numbered from @p first; the items at the positions @p faulty
 * exhibit @p fm, the others none
 */
std::vector<std::unique_ptr<GFaultyContainer>> makeBatch(
    std::size_t n,
    std::size_t first = 0,
    const std::vector<std::size_t> &faulty = {},
    FaultMode fm = FaultMode::THROW_PROCESSING
);

/** @brief @return How many items of @p items are there and processed */
std::size_t countProcessed(const std::vector<std::unique_ptr<GFaultyContainer>> &items);

/**********************************************************************************************/

/******************************************************************************/
/**
 * @brief The policy of the tests of other things than the time limits: a batch waits for all its
 * items and no copy goes out. Evaluations in a test take microseconds, so the limits derived from
 * them are as short, and the copies and early closes they would trigger on a loaded host are not
 * what such a test is about.
 * @return The all-values preset without copies
 */
inline GSubmissionPolicy waitForAll() {
    GSubmissionPolicy policy = GSubmissionPolicy::allValues();
    policy.max_copies = 0;
    return policy;
}

} /* namespace Gem::Courtier */
