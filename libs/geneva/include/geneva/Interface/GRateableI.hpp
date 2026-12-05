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
#include <cstddef>
#include <ostream>
#include <sstream>
#include <vector>

// Boost header files go here

// Geneva header files go here
#include "weft/GArchive.hpp"

namespace Gem::Geneva {
/******************************************************************************/
/**
 * The fitness of one evaluation criterion: the raw value evaluate() returned, and the transformed
 * value the algorithms rank by (the raw value, or what the evaluation policy made of it for a
 * candidate that violates its constraints). It reads into a structured binding:
 *
 *     auto const [raw, transformed] = individual.fitness();
 */
struct Fitness {
    double raw = 0.;         ///< the value evaluate() returned
    double transformed = 0.; ///< the value the algorithms rank by

    /** @brief Two fitnesses with equal values are equal. */
    bool operator==(const Fitness &) const = default;
};

/**
 * @brief Writes a fitness as "(raw, transformed)".
 * @param stream The stream. @param f The fitness. @return The stream
 */
inline std::ostream &operator<<(std::ostream &stream, const Fitness &f) {
    return stream << '(' << f.raw << ", " << f.transformed << ')';
}

/**
 * @brief Writes a fitness to an archive, or reads it from one (found by argument-dependent lookup).
 * @param ar The archive. @param f The fitness
 */
template <typename archive_type>
void gem_archive_serialize(archive_type &ar, Fitness &f) {
    ar &Gem::Weft::make_nvp("raw", f.raw);
    ar &Gem::Weft::make_nvp("transformed", f.transformed);
}
} /* namespace Gem::Geneva */

namespace Gem::Geneva::Interface {
/******************************************************************************/
/**
     * @brief A simple interface class for objects that can be evaluated.
     *
     * Defines the public accessors for raw and transformed fitness values (of one criterion, as a
     * Fitness or one value of it, or of all criteria as a vector). The evaluation hook itself (the virtual evaluate()) lives on
     * GGenome, which derives this interface.
     */
class GRateableI {
public:
    /**
     * @brief The stored raw and transformed fitness of an evaluation criterion.
     */
    [[nodiscard]] Fitness fitness(std::size_t criterion = 0) const;
    /**
     * @brief The stored raw fitness of an evaluation criterion.
     */
    //! [constraints:fitness-accessors#1]
    [[nodiscard]] double rawFitness(std::size_t criterion = 0) const;
    //! [constraints:fitness-accessors#1]
    /**
     * @brief The stored transformed fitness of an evaluation criterion.
     */
    //! [constraints:fitness-accessors#2]
    [[nodiscard]] double transformedFitness(std::size_t criterion = 0) const;
    //! [constraints:fitness-accessors#2]

    /**
     * @brief Returns all raw fitness results in a std::vector.
     */
    //! [constraints:fitness-accessors#3]
    [[nodiscard]] std::vector<double> rawFitnesses() const;
    //! [constraints:fitness-accessors#3]
    /**
     * @brief Returns all transformed fitness results in a std::vector.
     */
    //! [constraints:fitness-accessors#4]
    [[nodiscard]] std::vector<double> transformedFitnesses() const;
    //! [constraints:fitness-accessors#4]

protected:
    /**************************************************************************/
    // Defaulted constructors / destructors / assignment operators

    /** @brief The default constructor. */
    GRateableI() = default;
    /** @brief The copy constructor. */
    GRateableI(GRateableI const &) = default;
    /** @brief The move constructor. */
    GRateableI(GRateableI &&) = default;
    /** @brief The destructor. */
    ~GRateableI() = default;

    /** @brief The copy assignment operator. */
    GRateableI &operator=(GRateableI const &) = default;
    /** @brief The move assignment operator. */
    GRateableI &operator=(GRateableI &&) = default;

private:
    /**
     * @brief Retrieves the stored raw fitness with a given id.
     *
     * The argument is the index of the fitness criterion to retrieve.
     *
     * @return The raw (untransformed) fitness value for the requested criterion
     */
    [[nodiscard]] virtual double rawFitness_(std::size_t) const = 0;
    /**
     * @brief Retrieves the stored transformed fitness with a given id.
     *
     * The argument is the index of the fitness criterion to retrieve.
     *
     * @return The transformed fitness value for the requested criterion
     */
    [[nodiscard]] virtual double transformedFitness_(std::size_t) const = 0;

    /**
     * @brief Returns all raw fitness results in a std::vector.
     *
     * @return A vector holding the raw (untransformed) fitness value of every criterion
     */
    [[nodiscard]] virtual std::vector<double> rawFitnesses_() const = 0;
    /**
     * @brief Returns all transformed fitness results in a std::vector.
     *
     * @return A vector holding the transformed fitness value of every criterion
     */
    [[nodiscard]] virtual std::vector<double> transformedFitnesses_() const = 0;
};

/******************************************************************************/
} /* namespace Gem::Geneva::Interface */
