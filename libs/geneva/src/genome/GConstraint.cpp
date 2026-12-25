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

#include <algorithm>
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
 *
 * A raw level of NaN (a square root of a negative number, 0 / 0) says that the candidate is invalid but
 * not how far it is from valid. It becomes the largest level, which can be compared: under the policy
 * SIGMOID the level becomes the fitness, and a chain whose state has the fitness NaN would accept no
 * other state, since every comparison with NaN is false.
 */
double GConstraint::check(const GGenome *cp) const {
    double const result = check_(cp);
    if(std::isnan(result)) {
        return std::numeric_limits<double>::max();
    }
    if(allow_negative_) {
        return result <= 1. ? 0. : result;
    }
    if(result >= 0. && result <= 1.) {
        return 0.;
    }
    // A negative raw level is the more invalid the further below 0 it lies. Below the precision of
    // 1 the sum would round to 1, the largest valid level: it is the next double above 1 at least.
    return result < 0. ? std::max(1. + std::abs(result), std::nextafter(1., 2.)) : result;
}

/******************************************************************************/
/**
 * @brief Checks whether the constraint holds for a candidate
 */
bool GConstraint::isValid(const GGenome *cp, double &validity_level) const {
    // check() gives 0 for a valid candidate, a value above 1 for an invalid one
    validity_level = this->check(cp);
    return validity_level <= 1.;
}

/******************************************************************************/
/**
 * @brief Combines the validity levels of several constraints by a policy
 */
double combineConstraints(
    std::span<const std::unique_ptr<GConstraint>> constraints,
    ConstraintCombinerPolicy policy,
    const GGenome *cp
) {
    bool any_invalid = false;
    double result = policy == ConstraintCombinerPolicy::MULTIPLY_INVALID ? 1. : 0.;
    for(const auto &constraint : constraints) {
        double level = 0.;
        if(constraint->isValid(cp, level)) {
            continue;
        }
        any_invalid = true;
        // An invalidity at the numeric limit makes the combination the largest double
        if(std::numeric_limits<double>::max() == level) {
            return std::numeric_limits<double>::max();
        }
        switch(policy) {
        case ConstraintCombinerPolicy::MULTIPLY_INVALID:
            result *= level;
            break;
        case ConstraintCombinerPolicy::ADD_INVALID:
            result += level;
            break;
        default:
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer() << "Got invalid combiner policy: " << policy << '\n'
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
 * @brief Adds a constraint to the group; it is cloned.
 */
void GConstraintCombiner::addConstraint(const GConstraint &constraint) {
    constraints_.push_back(constraint.clone());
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
