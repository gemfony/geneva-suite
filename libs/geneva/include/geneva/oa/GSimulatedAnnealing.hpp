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
#include <tuple>

// Boost headers go here

// Geneva headers go here
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GBaseParChildPersonalityTraits.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GParChild.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief The settings of simulated annealing: those of GParChild and the cooling schedule.
 */
struct GSimulatedAnnealingSettings : GParChildSettings {
    double t0 = SA_T0;       ///< The start temperature (> 0)
    double alpha = SA_ALPHA; ///< The strength of the temperature degradation, in ]0, 1[

    /**
     * @brief The description of the settings: GParChild's and this struct's
     * @return A tuple of the entries
     */
    static auto settings() {
        using S = GSimulatedAnnealingSettings;
        using Gem::Common::setting;
        return std::tuple_cat(
            GParChildSettings::settings(),
            std::make_tuple(
                setting("t0", &S::t0, "The start temperature used in simulated annealing"),
                setting(
                    "alpha",
                    &S::alpha,
                    "The degradation strength used in the cooling\n"
                    "schedule in simulated annealing"
                )
            )
        );
    }

    /** @brief Refuses settings that do not fit (GParChild's check() first) */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GSimulatedAnnealingSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief A population-based simulated annealing optimizer: a \f$(\mu,\lambda)\f$ evolutionary loop whose
 * parent/child replacement uses the Metropolis acceptance criterion with a cooling temperature.
 *
 * @details
 * Like the evolutionary algorithm this is a \f$(\mu,\lambda)\f$ scheme (\f$\mu\f$ parents produce
 * \f$\lambda\f$ children by adaption, "Geneva-style" with larger-than-textbook populations), but the
 * selection step differs: instead of always keeping the best, each parent \f$i\f$ is compared with its
 * child and the child is accepted with the @e Metropolis probability
 * \f[
 *   P(\text{accept child}_i) =
 *   \begin{cases}
 *     1 & \text{if } f_{\text{child}} \le f_{\text{parent}}\ (\text{child is at least as good}),\\[2pt]
 *     \exp\!\Bigl(-\dfrac{f_{\text{child}}-f_{\text{parent}}}{T}\Bigr) & \text{otherwise},
 *   \end{cases}
 * \f]
 * on the minimisation (min-only transformed) fitness. A worse child is thus accepted with a probability
 * that falls off with the fitness gap and rises with the temperature \f$T\f$ -- the mechanism that lets
 * the search climb out of local optima early on. After each generation the temperature is cooled
 * geometrically,
 * \f[
 *   T \leftarrow \max\bigl(\alpha\,T,\ T_{\min}\bigr),\qquad 0 < \alpha < 1,
 * \f]
 * starting from \f$T_0\f$, with \f$\alpha\f$ the degradation strength. The floor
 * \f$T_{\min}=\texttt{std::numeric\_limits<double>::min()}\f$ keeps \f$T\f$ strictly positive so the
 * acceptance probability never evaluates \f$0/0\f$; as \f$T\to T_{\min}\f$ the rule approaches pure
 * greedy (elitist) selection. The newly accepted parents are then re-sorted by fitness for the next
 * generation.
 */
class GSimulatedAnnealing // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOptimizationAlgorithmT<GSimulatedAnnealing, GParChild> {
public:
    // Identifiers consumed by the GOptimizationAlgorithmT scaffold.
    static constexpr std::string_view class_name = "GSimulatedAnnealing";
    static constexpr std::string_view oa_algorithm_name = "Simulated Annealing";
    static constexpr std::string_view oa_mnemonic = "sa";
    /**
     * @brief The personality traits getPersonalityTraits_() hands out: simulated annealing runs on
     * the parent/child framework and needs nothing beyond the parent/child traits.
     */
    using personality_traits_type = GBaseParChildPersonalityTraits;

private:
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    // The test-access point: the unit tests pin the tie rule of the selection on a hand-made
    // population (GPopulationToolsTests.cpp); no public function runs the selection alone.
    friend struct GSimulatedAnnealingTestAccess;

    /** @brief Single declaration of this class'es local data members */
    // The member list is written ONCE, in the static template helper below; the two localMembers()
    // overloads are trivial forwarders. self_type is deduced as the (const) class type.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("settings_", self.settings_),
            Gem::Common::make_member("t_", self.t_)
        );
    }

    // serialize(), load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base (via GOptimizationAlgorithmT) from class_name and localMembers_().
    ///////////////////////////////////////////////////////////////////////

public:
    /***************************************************************************/
    /** @brief The default constructor */
    GSimulatedAnnealing() = default;
    /** @brief A standard copy constructor */
    GSimulatedAnnealing(const GSimulatedAnnealing &) = default;
    /** @brief The standard destructor */
    ~GSimulatedAnnealing() override = default;

    /** @brief The settings struct of this algorithm */
    using settings_type = GSimulatedAnnealingSettings;
    /**
     * @brief The settings of this algorithm; a change takes effect at the start of the next run,
     * which checks them @return The settings
     */
    [[nodiscard]] settings_type &settings() override {
        return settings_;
    }
    /** @brief The settings of this algorithm @return The settings */
    [[nodiscard]] const settings_type &settings() const override {
        return settings_;
    }
    /**
     * @brief Checks settings (settings_type::check()) and takes them over
     * @param settings The settings
     */
    void setSettings(const settings_type &settings) {
        settings.check();
        settings_ = settings;
    }

    /**
     * @brief Retrieves the current temperature. This function is used for simulated annealing.
     */
    double getT() const;

protected:
    /***************************************************************************/
    // Virtual or overridden protected functions

    /**
     * @brief Adds local configuration options to a GParserBuilder object.
     */
    void addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) override;

    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceT base.

    /** @brief Resets the settings of this population to what was configured when the optimize()-call was issued */
    void resetToOptimizationStart_() override;
    /** @brief Builds the run state of a new run: the temperature starts at the setting t0 */
    void initRunState_() override;

    // name_(), clone_(), getAlgorithmName_(), getAlgorithmMnemonic_()
    // are generated by the GOptimizationAlgorithmT scaffold from the oa_* identifiers above.

    /***************************************************************************/

private:
    /***************************************************************************/
    // Virtual or overridden private functions

    /** @brief We submit individuals to the process consumer and wait for processed items. */
    void evaluatePopulation_() override;

    /**
     * @brief Retrieve a GPersonalityTraits object belonging to this algorithm.
     */
    std::shared_ptr<GPersonalityTraits> getPersonalityTraits_() const override;

    /** @brief Choose new parents, based on the SA selection scheme. */
    void selectBest_() override;

    /** @brief Some error checks related to population sizes */
    void populationSanityChecks_() const override;

    /***************************************************************************/

    /** @brief Performs a simulated annealing style sorting and selection */
    void sortSAMode();

    /**
     * @brief Calculates the simulated annealing probability for a child to replace a parent.
     */
    double saProb(const double &f_min_only_parent, const double &f_min_only_child) const;

    /** @brief Updates the temperature. This function is used for simulated annealing. */
    void updateTemperature();

    /***************************************************************************/
    // Data

    /// The current temperature (run state: a new run starts with the setting t0)
    double t_ = SA_T0;

    /** @brief Checks the settings (settings_type::check()) */
    void checkSettings_() const override {
        settings_.check();
    }

    settings_type settings_; ///< The settings of this algorithm
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
