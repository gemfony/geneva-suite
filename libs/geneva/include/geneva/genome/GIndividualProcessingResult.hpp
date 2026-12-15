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
#include <functional>

// Boost header files go here

// Geneva header files go here
#include "common/GArchiveNamed.hpp" // archiveNamed (named-member emitter)
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"

namespace Gem::Geneva::Genome {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * Container for fitness and transformed fitness values, as produced by a candidate's evaluation. This
 * is the shared result currency of the individual hierarchy: a candidate stores one of these per fitness
 * criterion. It is a small value type (two doubles plus a flag) and is the processing_result_type of the
 * courtier processing machinery.
 */
class GIndividualProcessingResult {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;

    /**
     * @brief Serializes this object to/from a GArchive codec
     * @tparam archive_type The GArchive codec type
     * @param ar The archive to read from or write to
     * @param version The serialization version (unused)
     */
    //! [weft-archive-named]
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archiveNamed(ar, "raw_fitness_", raw_fitness_);
        Gem::Common::archiveNamed(ar, "transformed_fitness_", transformed_fitness_);
        Gem::Common::archiveNamed(ar, "transformed_fitness_set_", transformed_fitness_set_);
    }
    //! [weft-archive-named]
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The default constructor */
    GIndividualProcessingResult() = default;

    /**
     * @brief Initialization with a raw fitness
     */
    explicit GIndividualProcessingResult(double raw_fitness);

    /**
     * @brief Initialization with a raw and transformed fitness
     */
    GIndividualProcessingResult(double raw_fitness, double transformed_fitness);

    /**
     * @brief Initialization with a raw fitness and recalculation of the transformed fitness
     */
    GIndividualProcessingResult(double raw_fitness, const std::function<double(double)> &f);

    /**
     * @brief Copy construction
     */
    GIndividualProcessingResult(GIndividualProcessingResult const &) = default;

    /**
     * @brief Move construction
     */
    GIndividualProcessingResult(GIndividualProcessingResult &&) = default;

    ~GIndividualProcessingResult() = default;

    /**
     * @brief Assignment
     * @return A reference to this object
     */
    GIndividualProcessingResult &operator=(GIndividualProcessingResult const &) = default;

    /**
     * @brief Move assignment
     * @return A reference to this object
     */
    GIndividualProcessingResult &operator=(GIndividualProcessingResult &&) = default;

    /**
     * @brief Access to the raw fitness
     */
    [[nodiscard]] double rawFitness() const;

    /**
     * @brief Access to the transformed fitness
     */
    [[nodiscard]] double transformedFitness() const;

    /**
     * @brief Updates the transformed fitness using an external function
     */
    void setTransformedFitnessWith(const std::function<double(double)> &f);

    /**
     * @brief Sets the transformed fitness to a user-defined value
     */
    void setTransformedFitnessTo(double transformed_fitness);

    /** @brief Sets the transformed fitness to the same value as the raw fitness */
    void setTransformedFitnessToRaw();

    /**
     * @brief Checks whether the transformed fitness was set
     */
    [[nodiscard]] bool transformedFitnessSet() const;

    /**
     * @brief Resets the object and stores a new raw value in the class
     */
    void reset(double raw_fitness);

    /**
     * @brief Resets the object and stores a new raw and transformed value in the class
     */
    void reset(double raw_fitness, double transformed_fitness);

    /**
     * @brief Resets the object and stores a new raw value in the class and triggers recalculation of the transformed value
     */
    void reset(double raw_fitness, const std::function<double(double)> &f);

private:
    /***************************************************************************/
    // Data

    double raw_fitness_ = 0.;         ///< The fitness as it comes out of the evaluate() hook
    double transformed_fitness_ = 0.; ///< The fitness as calculated from raw_fitness_ through
    bool transformed_fitness_set_ =
        false; ///< Indicates whether a suitable transformed_fitness_ value is available
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::Genome */

/******************************************************************************/
/**
 * @brief Needed for GArchive serialization
 */
/******************************************************************************/
