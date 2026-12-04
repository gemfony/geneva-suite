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
#include "geneva/GNamespaceAliases.hpp"

// Standard header files go here
#include <concepts>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Boost header files go here

// Geneva headers go here
#include "common/GChecks.hpp"
#include "geneva/genome/GGenome.hpp"

namespace Gem::Geneva::Interface {

/******************************************************************************/
/**
 * @brief Common interface that every optimization algorithm must implement.
 *
 * Provides type-safe access (copies, converted by a dynamic_cast) to the best individuals
 * found so far -- both globally and within the current iteration -- as well as basic
 * algorithm metadata and the optimization trigger. The concrete behaviour is supplied by
 * derived classes through the private virtual hooks (the underscore-suffixed members).
 *
 * The accessors of the bests read the algorithm's archives without a lock: they are not called
 * concurrently with optimize() or with any other change of the algorithm. Pluggable monitors run
 * in the thread of optimize(), between two updates of the archives, and may call them. What they
 * hand back is a copy, owned by the caller, which may then be used in any thread.
 *
 * @tparam optimizer_type The concrete optimization algorithm type returned by optimize().
 */
template <typename optimizer_type>
class GOptimizerIT {
public:
    /***************************************************************************/
    // Deleted move construction and move assignment operators. For now moving
    // optimization algorithms seems too complex and of very limited use, so
    // we prevent it until the need arises.

    /** @brief Deleted move constructor (moving optimization algorithms is not supported). */
    GOptimizerIT(GOptimizerIT<optimizer_type> &&) noexcept = delete;
    /** @brief Deleted move assignment (moving optimization algorithms is not supported). */
    GOptimizerIT<optimizer_type> &operator=(GOptimizerIT<optimizer_type> &&) noexcept = delete;

    /***************************************************************************/
    /**
	  * @brief Triggers the optimization cycle, starting to count iterations at a given offset.
	  *
	  * The optimizer is handed back, so that a result is read in the same expression:
	  * alg.optimize().getBestGlobalIndividual<T>()
	  *
	  * @param offset The iteration number at which to start counting (default 0)
	  * @return This optimization algorithm, once the cycle has completed
	  */
    optimizer_type &optimize(std::uint32_t offset = 0) {
        return this->optimize_(offset);
    }

    /***************************************************************************/
    /**
	  * @brief Retrieves the best individual found so far and converts it to a given target type.
	  *
	  * The individual handed back is a fresh copy, solely owned by the caller: it cannot be used to modify
	  * the optimizer's own best. Throws if none was recorded or if the cast to
	  * individual_type fails.
	  *
	  * @tparam individual_type The concrete individual type to cast the best individual to (must derive from Genome::GGenome)
	  * @return A copy of the best individual found in the optimization run
	  */
    //! [results-accessor-signatures#1]
    template <typename individual_type>
        requires std::derived_from<individual_type, Genome::GGenome>
    [[nodiscard]] std::unique_ptr<individual_type> getBestGlobalIndividual() const {
        return castBest_<individual_type>(
            this->getBestGlobalIndividual_(),
            "getBestGlobalIndividual"
        );
    }
    //! [results-accessor-signatures#1]

    /***************************************************************************/
    /**
	  * @brief Retrieves a list of the best individuals found so far and converts them to a given target type.
	  *
	  * The individuals handed back are fresh copies, solely owned by the caller: they cannot be used to
	  * modify the optimizer's own bests. Throws if none was recorded or if any cast fails.
	  *
	  * The list is ordered by the primary criterion, best first, and holds at most as many
	  * individuals as the algorithm records. Which individuals count as the bests is the
	  * algorithm's to say: in its Pareto modes, GEvolutionaryAlgorithm keeps the non-dominated
	  * individuals of the whole run. This is the order of the archive, not the order in which a run
	  * hands its population on (OptimizationAlgorithms::orderForHandOver()): with several criteria
	  * the list is not ordered by fronts and hypervolume contribution. An algorithm that is given
	  * the list brings it into hand-over order when its run starts.
	  *
	  * @tparam individual_type The concrete individual type to cast each best individual to (must derive from Genome::GGenome)
	  * @return A list of copies of the best individuals found in the optimization run
	  */
    //! [results-accessor-signatures#2]
    template <typename individual_type>
        requires std::derived_from<individual_type, Genome::GGenome>
    [[nodiscard]] std::vector<std::unique_ptr<individual_type>> getBestGlobalIndividuals() const {
        std::vector<std::unique_ptr<individual_type>> best_individuals;
        std::vector<std::unique_ptr<Genome::GGenome>> best_base_individuals =
            this->getBestGlobalIndividuals_();

        Gem::Common::checkThat(not best_base_individuals.empty(), NO_BEST_RECORDED);

        best_individuals.reserve(best_base_individuals.size());
        for(auto &ind_ptr : best_base_individuals) {
            best_individuals.push_back(
                castBest_<individual_type>(std::move(ind_ptr), "getBestGlobalIndividuals")
            );
        }

        return best_individuals;
    }
    //! [results-accessor-signatures#2]

    /***************************************************************************/
    /**
	  * @brief Retrieves the best individual found in the iteration and converts it to a given target type.
	  *
	  * The individual handed back is a fresh copy, solely owned by the caller: it cannot be used to modify
	  * the optimizer's own best, and may be used in another thread.
	  * Throws if none was recorded or if the cast to individual_type fails.
	  *
	  * @tparam individual_type The concrete individual type to cast the best individual to (must derive from Genome::GGenome)
	  * @return A copy of the best individual found in the iteration
	  */
    //! [results-accessor-signatures#3]
    template <typename individual_type>
        requires std::derived_from<individual_type, Genome::GGenome>
    [[nodiscard]] std::unique_ptr<individual_type> getBestIterationIndividual() const {
        return castBest_<individual_type>(
            this->getBestIterationIndividual_(),
            "getBestIterationIndividual"
        );
    }
    //! [results-accessor-signatures#3]

    /***************************************************************************/
    /**
	  * @brief Retrieves a list of the best individuals found in the iteration and converts them to a given target type.
	  *
	  * The individuals handed back are fresh copies, solely owned by the caller: they cannot be used to
	  * modify the optimizer's own bests. Throws if none was recorded or if any cast fails.
	  *
	  * @tparam individual_type The concrete individual type to cast each best individual to (must derive from Genome::GGenome)
	  * @return A list of copies of the best individuals found in the iteration
	  */
    //! [results-accessor-signatures#4]
    template <typename individual_type>
        requires std::derived_from<individual_type, Genome::GGenome>
    [[nodiscard]] std::vector<std::unique_ptr<individual_type>>
    getBestIterationIndividuals() const {
        std::vector<std::unique_ptr<individual_type>> best_individuals;
        std::vector<std::unique_ptr<Genome::GGenome>> best_base_individuals =
            this->getBestIterationIndividuals_();

        Gem::Common::checkThat(not best_base_individuals.empty(), NO_BEST_RECORDED);

        best_individuals.reserve(best_base_individuals.size());
        for(auto &ind_ptr : best_base_individuals) {
            best_individuals.push_back(
                castBest_<individual_type>(std::move(ind_ptr), "getBestIterationIndividuals")
            );
        }

        return best_individuals;
    }
    //! [results-accessor-signatures#4]

    /***************************************************************************/
    /**
	  * @brief Returns a descriptive name assigned to this algorithm.
	  *
	  * @return The human-readable name of this optimization algorithm
	  */
    [[nodiscard]] std::string getAlgorithmName() const {
        return this->getAlgorithmName_();
    }

    /***************************************************************************/
    /**
	  * @brief Retrieves the current iteration of this object.
	  *
	  * @return The current iteration counter
	  */
    [[nodiscard]] std::uint32_t getIteration() const {
        return this->getIteration_();
    }

protected:
    /***************************************************************************/
    // Defaulted or constructors / destructors / assignment operators

    /** @brief The default constructor. */
    GOptimizerIT() = default;
    /** @brief The copy constructor. */
    GOptimizerIT(GOptimizerIT<optimizer_type> const &) = default;

    /**
 	  * @brief The destructor.
 	  *
 	  * Making this function protected and non-virtual follows
 	  * this discussion: http://www.gotw.ca/publications/mill18.htm
 	  */
    ~GOptimizerIT() = default;

    /** @brief The copy assignment operator. */
    GOptimizerIT<optimizer_type> &operator=(GOptimizerIT<optimizer_type> const &) = default;

    /***************************************************************************/

private:
    /**
     * @brief Performs the actual optimization cycle, starting to count iterations at a given offset.
     *
     * @param offset The iteration number at which to start counting
     * @return This optimization algorithm, once the cycle has completed
     */
    virtual optimizer_type &optimize_(std::uint32_t offset) = 0;

    /** @brief Calculates the fitness of all required individuals; to be re-implemented in derived classes */
    virtual void evaluatePopulation_() = 0;

    /** @brief Retrieves the best individual found globally, or an empty pointer if none was recorded */
    [[nodiscard]] virtual std::unique_ptr<Genome::GGenome> getBestGlobalIndividual_() const = 0;
    /** @brief Retrieves a list of the best individuals found globally*/
    [[nodiscard]] virtual std::vector<std::unique_ptr<Genome::GGenome>>
    getBestGlobalIndividuals_() const = 0;
    /**
     * @brief Retrieves the best individual found in the current iteration, or an empty pointer if
     * none was recorded
     */
    [[nodiscard]] virtual std::unique_ptr<Genome::GGenome> getBestIterationIndividual_() const = 0;
    /** @brief Retrieves a list of the best individuals found in the current iteration */
    [[nodiscard]] virtual std::vector<std::unique_ptr<Genome::GGenome>>
    getBestIterationIndividuals_() const = 0;

    /** @brief Returns a descriptive name assigned to this algorithm */
    [[nodiscard]] virtual std::string getAlgorithmName_() const = 0;
    /** @brief Retrieves the current iteration of this object */
    [[nodiscard]] virtual std::uint32_t getIteration_() const = 0;

    /***************************************************************************/
    /**
     * @brief Converts a solely-owned best individual to the requested type, or throws.
     *
     * The four accessors above all receive sole ownership from their hooks, so the conversion is a
     * dynamic_cast plus a transfer of ownership -- there is no pointer-cast helper for unique_ptr, and
     * writing it once keeps the four accessors' failure diagnostics identical.
     *
     * @tparam individual_type The type the individual is converted to
     * @param ind_ptr The individual to convert (ownership is taken); empty if none was recorded
     * @param accessor The calling accessor's name, for the diagnostic
     * @return The same individual, owned as an individual_type
     */
    template <typename individual_type>
    static std::unique_ptr<individual_type>
    castBest_(std::unique_ptr<Genome::GGenome> ind_ptr, std::string_view accessor) {
        Gem::Common::checkThat(ind_ptr != nullptr, NO_BEST_RECORDED);
        if(auto *converted = dynamic_cast<individual_type *>(ind_ptr.get()); converted != nullptr) {
            std::ignore = ind_ptr.release(); // ownership passes to the converted pointer
            return std::unique_ptr<individual_type>(converted);
        }
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "In GOptimizerIT<>::" << accessor << "(): Error!" << '\n'
            << "The best individual is not of the requested individual_type." << '\n'
        );
    }

    /***************************************************************************/
    /** @brief Why an accessor of the bests throws when the algorithm has recorded none */
    static constexpr std::string_view NO_BEST_RECORDED =
        "No best individual has been recorded: nothing was evaluated (the optimization has "
        "not run, or a stop request ended it before it evaluated an individual)";
};

/******************************************************************************/

} /* namespace Gem::Geneva::Interface */

/******************************************************************************/
