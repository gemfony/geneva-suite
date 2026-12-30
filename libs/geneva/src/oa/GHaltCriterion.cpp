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

#include "geneva/oa/GHaltCriterion.hpp"

#include <typeinfo>
#include <utility>

#include "common/GChecks.hpp"
#include "common/GTypeToStringT.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/** @brief The constructor (see the header) */
GHaltCriterion::GHaltCriterion(std::string name, HaltKind kind)
  : name_(std::move(name))
  , kind_(kind) {
    Gem::Common::checkThat(not name_.empty(), "A halt criterion needs a name");
}

/******************************************************************************/
/** @brief Tells the criterion that a run starts (see the header) */
void GHaltCriterion::startRun() {
    this->startRun_();
}

/******************************************************************************/
/** @brief Asks the criterion (see the header) */
std::optional<Halt> GHaltCriterion::check(HaltContext const &now) {
    std::optional<Halt> halt = this->check_(now);
    if(halt) {
        halt->name = name_;
        halt->kind = kind_;
    }
    return halt;
}

/******************************************************************************/
/** @brief A copy, with the same state (see the header) */
std::unique_ptr<GHaltCriterion> GHaltCriterion::clone() const {
    auto copy = this->clone_();
    Gem::Common::checkThat(copy != nullptr, "clone_() of the halt criterion ", name_, " gave none");
    auto const &made = *copy;
    Gem::Common::checkThat(
        typeid(made) == typeid(*this),
        "The class ",
        Gem::Common::typeName(typeid(*this)),
        " of the halt criterion ",
        name_,
        " needs a clone_() of its own: that of its base makes a ",
        Gem::Common::typeName(typeid(made))
    );
    return copy;
}

/******************************************************************************/
/** @brief The type of algorithm the criterion is made for, if another one is given (see the header) */
std::string GHaltCriterion::missingAlgorithm(GOptimizationAlgorithmBase const &algorithm) const {
    return this->missingAlgorithm_(algorithm);
}

/******************************************************************************/
/** @brief Refuses an algorithm the criterion is not made for (see the header) */
void GHaltCriterion::requireFits(GOptimizationAlgorithmBase const &algorithm) const {
    std::string const missing = this->missingAlgorithm_(algorithm);
    Gem::Common::checkThat(
        missing.empty(),
        "The halt criterion ",
        name_,
        " is made for the algorithm ",
        missing,
        ", not for ",
        algorithm.algorithmMnemonic(),
        ". Register it with such an algorithm, or with GOptimizer, which asks it only in those"
    );
}

/******************************************************************************/
/** @brief The halt that ends the algorithm (see the header) */
Halt GHaltCriterion::endAlgorithm(std::string reason) {
    return Halt{.action = HaltAction::END_ALGORITHM, .reason = std::move(reason)};
}

/******************************************************************************/
/** @brief The halt that ends the whole run (see the header) */
Halt GHaltCriterion::endRun(std::string reason) {
    return Halt{.action = HaltAction::END_RUN, .reason = std::move(reason)};
}

/******************************************************************************/
/** @brief Every algorithm fits, unless a derived class says otherwise (see the header) */
std::string
GHaltCriterion::missingAlgorithm_(GOptimizationAlgorithmBase const & /*algorithm*/) const {
    return {};
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
