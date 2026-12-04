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

#include "geneva/genome/GProblemPolicy.hpp"

// The constraint reads the genome's parameter values, so its full definition is needed here.
#include "geneva/genome/GGenome.hpp"

namespace Gem::Geneva::Genome {

/******************************************************************************/
/**
 * @brief The copy constructor. Copies the member list (localMembers_()); the constraints are deep-cloned.
 * @param cp The policy to copy from
 */
GProblemPolicy::GProblemPolicy(GProblemPolicy const &cp) {
    Gem::Common::g_load_members(this->localMembers_(), cp.localMembers_());
}

/******************************************************************************/
/**
 * @brief The copy assignment operator. Deep-clones the constraints.
 * @param cp The policy to copy from
 * @return A reference to this object
 */
GProblemPolicy &GProblemPolicy::operator=(GProblemPolicy const &cp) {
    // Copy-construct (which copies the one member list, including the constraints' deep-clone) and
    // move-assign the result, so the two copy paths cannot drift apart when a member is added.
    if(this != &cp) {
        *this = GProblemPolicy(cp);
    }
    return *this;
}

/******************************************************************************/
/**
 * @brief Adds a constraint to this policy (the constraint is cloned, so the policy owns its own copy).
 * Throws on an empty pointer.
 * @param c_ptr The constraint to add (must not be empty)
 */
void GProblemPolicy::addConstraint(const std::shared_ptr<GConstraint> &c_ptr) {
    if(not c_ptr) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer() << "Tried to add an empty constraint object" << '\n'
        );
    }

    // We store a clone, so two policies never share one constraint object.
    constraints_.push_back(c_ptr->clone());
}

/******************************************************************************/
/**
 * @brief Checks whether a candidate fulfils the constraints, combined by the setting
 * constraint_combiner_policy. Without constraints the candidate is always valid and the validity level
 * is 0.
 * @param genome The genome whose feasibility is checked
 * @param validity_level Out-parameter receiving the combined validity level (0 or a value > 1)
 * @return true if the candidate satisfies every constraint (or there is none), false otherwise
 */
bool GProblemPolicy::fulfillsConstraints(const GGenome &genome, double &validity_level) const {
    validity_level =
        combineConstraints(constraints_, settings_.constraint_combiner_policy, &genome);
    return validity_level <= 1.;
}

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
