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

#include "geneva/genome/GConstraint.hpp"

#include <cmath>
#include <limits>

#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE

// The combiner travels and is checkpointed inside an individual's problem policy
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::Genome::GConstraintCombiner) // NOLINT

namespace Gem::Geneva::Genome {

/******************************************************************************/
/**
 * @brief The validity level of a candidate: check_()'s raw level, mapped to 0 when it is valid
 */
double GConstraint::check(const GGenome *cp) const {
    double const result = check_(cp);
    if(allow_negative_) {
        return result <= 1. ? 0. : result;
    }
    if(result >= 0. && result <= 1.) {
        return 0.;
    }
    // A negative raw level is the more invalid the further below 0 it lies
    return result < 0. ? 1. + std::abs(result) : result;
}

/******************************************************************************/
/**
 * @brief Checks whether the constraint holds for a candidate
 */
bool GConstraint::isValid(const GGenome *cp, double &validity_level) const {
    validity_level = this->check(cp);
    if(std::numeric_limits<double>::max() == validity_level ||
       std::numeric_limits<double>::lowest() == validity_level) {
        return false;
    }
    if(allow_negative_) {
        return validity_level <= 1.;
    }
    return validity_level >= 0. && validity_level <= 1.;
}

/******************************************************************************/
/**
 * @brief Adds local configuration options to a GParserBuilder object (a constraint has none)
 */
void GConstraint::addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) {
    Gem::Common::GCommonInterfaceT<GConstraint>::addConfigurationOptions_(gpb);
}

/******************************************************************************/
/**
 * @brief Combines the validity levels of several constraints by a policy
 */
double combineConstraints(
    std::span<const std::shared_ptr<GConstraint>> constraints,
    validityCheckCombinerPolicy policy,
    const GGenome *cp
) {
    bool any_invalid = false;
    double result = policy == validityCheckCombinerPolicy::MULTIPLYINVALID ? 1. : 0.;
    for(const auto &constraint : constraints) {
        double level = 0.;
        if(constraint->isValid(cp, level)) {
            continue;
        }
        any_invalid = true;
        // An invalidity at the numeric limits makes the combination the largest double
        if(std::numeric_limits<double>::max() == level ||
           std::numeric_limits<double>::lowest() == level) {
            return std::numeric_limits<double>::max();
        }
        switch(policy) {
        case validityCheckCombinerPolicy::MULTIPLYINVALID:
            result *= level;
            break;
        case validityCheckCombinerPolicy::ADDINVALID:
            result += level;
            break;
        default:
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer() << "Got invalid combiner policy: " << policy << '\n'
            );
        }
    }
    return any_invalid ? result : 0.;
}

/******************************************************************************/
/**
 * @brief The copy constructor; the constraints are deep-copied
 */
GConstraintCombiner::GConstraintCombiner(const GConstraintCombiner &cp)
  : Gem::Common::GReflectiveInterfaceT<GConstraintCombiner, GConstraint>(cp)
  , combiner_policy_(cp.combiner_policy_) {
    Gem::Common::copyCloneableSmartPointerContainer(cp.constraints_, constraints_);
}

/******************************************************************************/
/**
 * @brief The assignment operator; the constraints are deep-copied
 */
GConstraintCombiner &GConstraintCombiner::operator=(const GConstraintCombiner &cp) {
    if(this != &cp) {
        this->load_(&cp);
    }
    return *this;
}

/******************************************************************************/
/**
 * @brief Adds a constraint to the group; it is cloned. A null pointer throws.
 */
void GConstraintCombiner::addConstraint(const std::shared_ptr<GConstraint> &c_ptr) {
    Gem::Common::checkThat(
        c_ptr != nullptr,
        "GConstraintCombiner::addConstraint(): got no constraint"
    );
    constraints_.push_back(c_ptr->clone());
}

/******************************************************************************/
/**
 * @brief The combined validity level of the group (combineConstraints())
 */
double GConstraintCombiner::check_(const GGenome *cp) const {
    return combineConstraints(constraints_, combiner_policy_, cp);
}

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
