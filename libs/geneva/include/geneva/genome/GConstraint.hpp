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
#include <memory>
#include <span>
#include <tuple>
#include <vector>

// Boost header files go here

// Geneva header files go here
#include "common/GCommonInterfaceT.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "geneva/GOptimizationEnums.hpp"

namespace Gem::Geneva::Genome {

// Forward declaration: a constraint reads a candidate's parameter values through the value API of GGenome
class GGenome;

/******************************************************************************/
/**
 * @brief A constraint between the parameters of a candidate, checked before it is evaluated.
 *
 * A problem with conditions that bounds alone cannot express (the sum of the parameters below a
 * constant, a point inside a sphere) derives a class from GConstraint and implements check_(),
 * which returns the candidate's validity level: a value in [0, 1] means valid, a value above 1
 * invalid, the larger the further from valid. A negative value is valid when setAllowNegative(true)
 * was called and is otherwise taken as an invalidity of 1 plus its magnitude.
 *
 * GGenome::addConstraint() gives an individual its constraints; the individual's setting
 * constraint_combiner_policy combines several of them. A GConstraintCombiner combines a group of
 * constraints by a policy of its own and is a constraint itself.
 */
// The qualified name of the base stays in one piece: Doxygen does not resolve a base split after
// "::", and the list of the public API (docs/api-surface) would miss the inherited members.
// clang-format off
class GConstraint // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GReflectiveInterfaceBaseT<
        GConstraint,
        Gem::Common::GCommonInterfaceT<GConstraint>> {
    // clang-format on
    ///////////////////////////////////////////////////////////////////////
    // GReflectiveInterfaceAccess lets the mixin reach localMembers_(); this abstract root is
    // never reconstructed on load.
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceBaseT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GConstraint";

    /** @brief The default constructor */
    GConstraint() = default;
    /** @brief The copy constructor */
    GConstraint(const GConstraint &cp) = default;
    /** @brief The destructor */
    ~GConstraint() override = default;

    /**
     * @brief The validity level of a candidate: 0 if it is valid, otherwise a value > 1 that grows
     * with the extent of the invalidity (see the class comment for negative values of check_())
     *
     * @param cp The candidate whose parameters are checked
     * @return 0 if the parameters are valid, otherwise a value > 1
     */
    [[nodiscard]] double check(const GGenome *cp) const;

    /**
     * @brief Checks whether the constraint holds for a candidate
     *
     * @param cp The candidate to be checked
     * @param validity_level Output parameter, filled with the validity level of the candidate (check())
     * @return Whether the constraint holds
     */
    bool isValid(const GGenome *cp, double &validity_level) const;

    /**
     * @brief Checks whether the constraint is violated by a candidate (the negation of isValid())
     *
     * @param cp The candidate to be checked
     * @param validity_level Output parameter, filled with the validity level of the candidate
     * @return Whether the constraint is violated
     */
    bool isInvalid(const GGenome *cp, double &validity_level) const {
        return not this->isValid(cp, validity_level);
    }

    /** @brief @return Whether negative values of check_() are valid */
    [[nodiscard]] bool getAllowNegative() const {
        return allow_negative_;
    }
    /** @brief Sets whether negative values of check_() are valid @param allow_negative Whether they are */
    void setAllowNegative(bool allow_negative) {
        allow_negative_ = allow_negative;
    }

    /**
     * @brief Changes this constraint for the standard tests: it switches whether negative values are
     * valid. A constraint that adds members calls this function and changes its own.
     *
     * @return Whether the constraint was changed (always true)
     */
    bool modifyForTest() {
        this->setAllowNegative(not this->getAllowNegative());
        return true;
    }

protected:
    /**
     * @brief The raw validity level of a candidate, implemented by each constraint: [0, 1] valid,
     * above 1 invalid
     *
     * @return The raw validity level
     */
    virtual double check_(const GGenome *) const = 0;

    /**
     * @brief Adds local configuration options to a GParserBuilder object (a constraint has none)
     *
     * @param gpb The GParserBuilder object to which configuration options should be added
     */
    void addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) override;

    /**
     * @brief The single declaration of this class's local data members, from which load_(),
     * compare_() and serialize() are derived
     * @return A tuple of named references to the local data members
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(Gem::Common::make_member("allow_negative_", self.allow_negative_));
    }

    // load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceBaseT base (clone_ stays pure -- this is the abstract root).

private:
    bool allow_negative_ = false; ///< Whether negative values of check_() are valid
};

/******************************************************************************/
/**
 * @brief Combines the validity levels of several constraints by a policy: 0 if every constraint
 * holds, otherwise the product (MULTIPLYINVALID) or the sum (ADDINVALID) of the levels of the
 * violated ones, the largest double if one of them is at the numeric limits.
 *
 * @param constraints The constraints
 * @param policy How the levels of the violated constraints are combined
 * @param cp The candidate whose parameters are checked
 * @return The combined validity level: 0 (valid) or a value > 1
 */
double combineConstraints(
    std::span<const std::shared_ptr<GConstraint>> constraints,
    validityCheckCombinerPolicy policy,
    const GGenome *cp
);

/******************************************************************************/
/**
 * @brief A constraint that combines a group of constraints by a policy of its own
 * (setCombinerPolicy(), default MULTIPLYINVALID): valid if each of them holds, otherwise the
 * combined level of the violated ones (combineConstraints()). An individual with several
 * constraints needs none (GGenome::addConstraint()); a combiner nests a group with another policy.
 */
class GConstraintCombiner // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GReflectiveInterfaceT<GConstraintCombiner, GConstraint> {
    ///////////////////////////////////////////////////////////////////////
    // Gem::Weft::access default-constructs this concrete type on load;
    // GReflectiveInterfaceAccess lets the mixin reach localMembers_().
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GConstraintCombiner";

    /** @brief The default constructor */
    GConstraintCombiner() = default;

    /**
     * @brief The copy constructor; the constraints are deep-copied
     * @param cp The combiner to copy
     */
    GConstraintCombiner(const GConstraintCombiner &cp);

    /** @brief The destructor */
    ~GConstraintCombiner() override = default;

    /**
     * @brief The assignment operator; the constraints are deep-copied
     * @param cp The combiner to copy
     * @return A reference to this object
     */
    GConstraintCombiner &operator=(const GConstraintCombiner &cp);

    /**
     * @brief Adds a constraint to the group; it is cloned. A null pointer throws.
     * @param c_ptr The constraint to add
     */
    void addConstraint(const std::shared_ptr<GConstraint> &c_ptr);

    /** @brief Sets how the constraints are combined @param combiner_policy The policy */
    void setCombinerPolicy(validityCheckCombinerPolicy combiner_policy) {
        combiner_policy_ = combiner_policy;
    }
    /** @brief @return How the constraints are combined */
    [[nodiscard]] validityCheckCombinerPolicy getCombinerPolicy() const {
        return combiner_policy_;
    }

protected:
    /**
     * @brief The combined validity level of the group (combineConstraints())
     * @param cp The candidate whose parameters are checked
     * @return 0 if every constraint holds, otherwise a value > 1
     */
    double check_(const GGenome *cp) const override;

    /**
     * @brief The single declaration of this class's local data members
     * @return A tuple of named references to the local data members
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_cloneable_container_member("constraints_", self.constraints_),
            Gem::Common::make_member("combiner_policy_", self.combiner_policy_)
        );
    }

private:
    std::vector<std::shared_ptr<GConstraint>> constraints_; ///< The constraints of the group
    /// How the validity levels of the violated constraints are combined
    validityCheckCombinerPolicy combiner_policy_ = validityCheckCombinerPolicy::MULTIPLYINVALID;
};

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
