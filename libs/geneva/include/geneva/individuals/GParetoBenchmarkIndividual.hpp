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
#include <array>
#include <cstddef>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

// Geneva header files go here
#include "common/GCommonEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeT.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {
class GAdaptionConfig;
} // namespace Gem::Geneva::OptimizationAlgorithms

namespace Gem::Geneva::Individuals {

/******************************************************************************/
/**
 * @brief The multi-criterion benchmark problems a GParetoBenchmarkIndividual evaluates. Each has a
 * known Pareto front, so the quality of a set of trade-offs an algorithm found can be measured against
 * it. All criteria are minimized; every parameter lies in [0, 1).
 */
enum class paretoBenchmark : Gem::Common::ENUMBASETYPE {
    /**
     * ZDT1 (Zitzler, Deb, Thiele 2000), two criteria, n >= 2 parameters:
     * f1 = x1, g = 1 + 9/(n-1) Σᵢ₌₂ⁿ xᵢ, f2 = g·(1 - √(f1/g)).
     * The front (g = 1, i.e. x2 = ... = xn = 0) is convex: f2 = 1 - √f1, f1 in [0, 1].
     */
    ZDT1 = 0,
    /**
     * ZDT2 (Zitzler, Deb, Thiele 2000), two criteria, n >= 2 parameters:
     * f1 = x1, g as for ZDT1, f2 = g·(1 - (f1/g)²).
     * The front (g = 1) is concave: f2 = 1 - f1², f1 in [0, 1].
     */
    ZDT2 = 1,
    /**
     * DTLZ2 (Deb, Thiele, Laumanns, Zitzler 2002) with m >= 2 criteria (three unless set otherwise),
     * n >= m parameters: g = Σᵢ₌ₘⁿ (xᵢ - 0.5)², θⱼ = xⱼ·π/2,
     * f1 = (1+g)·cos θ1 ··· cos θm-1, fk = (1+g)·cos θ1 ··· cos θm-k · sin θm-k+1 (k = 2 ... m);
     * for m = 3: f1 = (1+g)·cos θ1·cos θ2, f2 = (1+g)·cos θ1·sin θ2, f3 = (1+g)·sin θ1.
     * The front (g = 0, i.e. xm = ... = xn = 0.5) is the part of the unit sphere with all fi >= 0.
     */
    DTLZ2 = 2
};

} /* namespace Gem::Geneva::Individuals */

namespace Gem::Common {
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::Individuals::paretoBenchmark> =
    numeric_enum_range<
        Gem::Geneva::Individuals::paretoBenchmark::ZDT1,
        Gem::Geneva::Individuals::paretoBenchmark::DTLZ2>();
/** @brief The names of the multi-criterion benchmark problems (see enum_names_v in GCommonEnums.hpp) */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::Individuals::paretoBenchmark> =
    std::to_array<std::pair<Gem::Geneva::Individuals::paretoBenchmark, std::string_view>>(
        {{Gem::Geneva::Individuals::paretoBenchmark::ZDT1, "ZDT1"},
         {Gem::Geneva::Individuals::paretoBenchmark::ZDT2, "ZDT2"},
         {Gem::Geneva::Individuals::paretoBenchmark::DTLZ2, "DTLZ2"}}
    );
} /* namespace Gem::Common */

namespace Gem::Geneva::Individuals {

using Gem::Common::operator<<;
using Gem::Common::operator>>;

/******************************************************************************/
/**
 * @brief An individual that evaluates one of the multi-criterion benchmark problems ZDT1, ZDT2 or DTLZ2
 * (see paretoBenchmark): n double parameters in [0, 1), each its own adaption group, and two criteria
 * (ZDT1, ZDT2) or any number from two on (DTLZ2), all minimized. It serves the measurement of multi-criterion algorithms and of their
 * archives against a known Pareto front.
 *
 * @par References
 * - E. Zitzler, K. Deb, L. Thiele, "Comparison of Multiobjective Evolutionary Algorithms: Empirical
 *   Results", Evolutionary Computation 8(2):173-195, 2000 (ZDT1, ZDT2).
 * - K. Deb, L. Thiele, M. Laumanns, E. Zitzler, "Scalable Multi-Objective Optimization Test Problems",
 *   Proc. Congress on Evolutionary Computation (CEC 2002), 825-830 (DTLZ2).
 */
class GParetoBenchmarkIndividual : public Genome::GGenomeT<GParetoBenchmarkIndividual> {
    ///////////////////////////////////////////////////////////////////////
    // serialize() / load_() / compare_() / clone_() / name_() are generated by the GReflectiveInterfaceT
    // base (via GGenomeT) from localMembers_(); GReflectiveInterfaceAccess lets the mixin reach it.
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief Single declaration of this class'es local data members */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(Gem::Common::make_member("problem_", self.problem_));
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, for GReflectiveInterfaceT's name_() and compare token. */
    static constexpr std::string_view class_name = "GParetoBenchmarkIndividual";

    /** @brief A genome-less shell, for loading from an archive */
    GParetoBenchmarkIndividual() = default;
    /** @brief Builds the genome of the problem: n_parameters doubles in [0, 1), the problem's
     *  default number of criteria */
    GParetoBenchmarkIndividual(paretoBenchmark problem, std::size_t n_parameters);
    /** @brief Builds the genome of the problem: n_parameters doubles in [0, 1), n_criteria criteria */
    GParetoBenchmarkIndividual(
        paretoBenchmark problem,
        std::size_t n_parameters,
        std::size_t n_criteria
    );
    /** @brief The copy constructor */
    GParetoBenchmarkIndividual(const GParetoBenchmarkIndividual &cp) = default;
    /** @brief The destructor */
    ~GParetoBenchmarkIndividual() override = default;

    /** @brief The problem this individual evaluates */
    [[nodiscard]] paretoBenchmark getProblem() const noexcept;

    /** @brief The default number of criteria of a problem */
    [[nodiscard]] static std::size_t numberOfCriteria(paretoBenchmark problem);
    /** @brief The smallest number of parameters a problem takes with a number of criteria */
    [[nodiscard]] static std::size_t
    minNumberOfParameters(paretoBenchmark problem, std::size_t n_criteria);

    /** @brief A Gauss adaption config for this genome, as an algorithm that adapts it needs */
    [[nodiscard]] std::shared_ptr<OptimizationAlgorithms::GAdaptionConfig>
    buildAdaptionConfig() const;

protected:
    /** @brief The evaluation: the problem's criteria at the current parameters */
    std::vector<double> evaluate() override;

private:
    paretoBenchmark problem_ = paretoBenchmark::ZDT1; ///< The problem this individual evaluates
};

/******************************************************************************/

} /* namespace Gem::Geneva::Individuals */
