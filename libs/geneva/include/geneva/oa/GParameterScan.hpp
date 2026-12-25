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
#include "common/GCommonMathHelperFunctionsT.hpp" // evenlySpacedAt()
#include "common/GGlobalDefines.hpp"
#include "geneva/GNamespaceAliases.hpp"

// Standard headers go here
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeLayout.hpp" // foldConstrainedFP(), foldConstrainedInt()
#include "geneva/genome/GParameterPropertyParser.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"
#include "hap/GRandomT.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/**
 * @brief How a parameter scan chooses its points (the setting scan_mode).
 */
enum class ScanMode : std::uint8_t {
    RANDOM =
        0,    ///< Every point draws each scanned parameter uniformly within its range (the default)
    GRID = 1, ///< The points of the full grid, each once
    /// Every point scatters each scanned parameter around the value of the start individual
    AROUND_START = 2
};

/** @brief The names of the scan modes, as a configuration file holds them */
constexpr auto gem_enum_names(ScanMode) {
    return std::to_array<std::pair<ScanMode, std::string_view>>(
        {{ScanMode::RANDOM, "RANDOM"},
         {ScanMode::GRID, "GRID"},
         {ScanMode::AROUND_START, "AROUND_START"}}
    );
}

/******************************************************************************/
/**
 * @brief One parameter a run of a parameter scan scans: its specification, how its values are
 * chosen, and the position its traversal has reached. A grid scan computes the grid's value from the
 * position, so that a grid of any size takes no memory; the modes that draw their values draw
 * spec.n_steps of them.
 *
 * @tparam T The parameter type (bool, std::int32_t, float, double)
 */
template <typename T>
struct ScanAxis {
    Genome::ScanSpec<T>
        spec; ///< The position, the range (around the start: reflected into) and steps
    ScanMode mode = ScanMode::RANDOM; ///< How the values are chosen
    T centre = T(0);                  ///< Mode AROUND_START: the value the draws scatter around
    /// Mode AROUND_START: the standard deviation (numeric types) or the flip probability (bool)
    double spread = 0.;
    std::size_t step = 0; ///< The position the traversal has reached

    /**
     * @brief The number of positions of the traversal: the values of the grid, or the number of draws
     * (a boolean grid has two positions whatever its step count says)
     * @return The number of positions before the traversal wraps
     */
    [[nodiscard]] std::size_t nPositions() const {
        return std::is_same_v<T, bool> and ScanMode::GRID == mode ? 2 : spec.n_steps;
    }

    /**
     * @brief Goes on to the next position, back to the first after the last
     * @return Whether the traversal wrapped
     */
    bool advance() {
        if(++step >= nPositions()) {
            step = 0;
            return true;
        }
        return false;
    }

    /**
     * @brief The value at the current position: the grid point, or a value drawn uniformly from the
     * range (floating point [lower, upper), integer [lower, upper], boolean a fair coin), or around
     * the centre: a numeric one normally distributed with the standard deviation spread (an integer
     * one rounded to the nearest integer), reflected into the range as often as it overshoots; a
     * boolean one flipped with the probability spread
     * @param gr The random number generator of the draws
     * @return The value
     */
    [[nodiscard]] T current(Gem::Hap::GRandomBase &gr) const {
        if(ScanMode::GRID == mode) {
            if constexpr(std::is_same_v<T, bool>) {
                return step != 0;
            }
            else {
                return Gem::Common::evenlySpacedAt(
                    spec.n_steps,
                    spec.lower_boundary,
                    spec.upper_boundary,
                    step
                );
            }
        }
        if constexpr(std::is_same_v<T, bool>) {
            const double p = ScanMode::AROUND_START == mode ? spread : 0.5;
            return std::bernoulli_distribution(p)(gr) != (ScanMode::AROUND_START == mode && centre);
        }
        else if(ScanMode::RANDOM == mode) {
            if constexpr(std::is_integral_v<T>) {
                return std::uniform_int_distribution<T>(spec.lower_boundary, spec.upper_boundary)(
                    gr
                );
            }
            else {
                return std::uniform_real_distribution<T>(spec.lower_boundary, spec.upper_boundary)(
                    gr
                );
            }
        }
        else {
            const double x =
                static_cast<double>(centre) + spread * std::normal_distribution<>()(gr);
            if constexpr(std::is_integral_v<T>) {
                // Integers far beyond any range are reflected the same way; the limit keeps the
                // rounding defined
                constexpr double LIMIT = 0x1p62;
                return static_cast<T>(Genome::foldConstrainedInt<std::int64_t>(
                    std::llround(std::clamp(x, -LIMIT, LIMIT)),
                    spec.lower_boundary,
                    spec.upper_boundary
                ));
            }
            else {
                return static_cast<T>(
                    Genome::foldConstrainedFP<double>(x, spec.lower_boundary, spec.upper_boundary)
                );
            }
        }
    }

    /** @brief Compares two scanned parameters @return Whether they are equal */
    bool operator==(const ScanAxis &) const = default;

    /** @brief Serializes the scanned parameter, each member under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        using Gem::Common::archiveNamed;
        archiveNamed(ar, "spec", spec);
        archiveNamed(ar, "mode", mode);
        archiveNamed(ar, "centre", centre);
        archiveNamed(ar, "spread", spread);
        archiveNamed(ar, "step", step);
    }
};

/******************************************************************************/
/**
 * @brief A single scanned parameter value together with its position in its value channel.
 *
 * @tparam T The parameter value type (bool, std::int32_t, float, double)
 */
template <typename T>
struct SingleParameter {
    T value{};          ///< The parameter value to be written into the individual
    std::size_t pos{0}; ///< The parameter's position within its value channel
};

// Convenience aliases for the value/position descriptor of a single scanned parameter
using singleBPar = SingleParameter<bool>;
using singleInt32Par = SingleParameter<std::int32_t>;
using singleFPar = SingleParameter<float>;
using singleDPar = SingleParameter<double>;

/******************************************************************************/
/**
 * This struct holds the entire data to be updated inside of an individual
 */
struct ParSet {
    std::vector<singleBPar> b_par_vec;
    std::vector<singleInt32Par> i_par_vec;
    std::vector<singleFPar> f_par_vec;
    std::vector<singleDPar> d_par_vec;
};

/******************************************************************************/
/** @brief A simple output operator for ParSet object, mostly meant for debugging */
std::ostream &operator<<(std::ostream &os, const ParSet &p_s);

/******************************************************************************/
/**
 * @brief The settings of the parameter scan: the base's, the population size and what is scanned how.
 * A parameter scan needs no stall iterations: its maximum is DEFAULT_MAX_PAR_SCAN_STALL_IT.
 */
struct GParameterScanSettings : GOptimizationAlgorithmSettings {
    std::size_t population_size = DEFAULT_POPULATION_SIZE; ///< The size of the population
    /**
     * The parameters to be scanned, e.g. "d(0, -10., 10., 100)" (a double at position 0, from -10
     * to 10 in 100 steps), or "s(1000)" for 1000 random scans of all parameters. Empty: every active
     * parameter within its bounds (see GParameterScan, "Scan without a specification")
     */
    std::string parameter_options;
    /// How the points are chosen: drawn uniformly, on the grid, or scattered around the start
    ScanMode scan_mode = ScanMode::RANDOM;
    /**
     * Mode AROUND_START: the standard deviation of each numeric parameter, a fraction of its range
     * (or, with scan_sigma_absolute, in its own units); integers at least 0.5 (> 0)
     */
    double scan_sigma = 0.05;
    /// Mode AROUND_START: whether scan_sigma is in the parameters' own units (or relative to the ranges)
    bool scan_sigma_absolute = false;
    /// Mode AROUND_START: the probability with which each boolean parameter is flipped (in [0, 1])
    double scan_flip_probability = 0.1;
    /**
     * How slow, missing and failed evaluations are treated: the grid preset, in every scan mode --
     * a point is waited for, copied once when it is overdue and then given up as a gap of the scan,
     * which its result fills when it comes
     */
    Gem::Courtier::GSubmissionPolicy submission = Gem::Courtier::GSubmissionPolicy::grid();

    /**
     * @brief The description of the settings: the base's and this struct's
     * @return A tuple of the entries
     */
    static auto keys() {
        using S = GParameterScanSettings;
        using Gem::Common::setting;
        using Gem::Common::settingGroup;
        return std::tuple_cat(
            GOptimizationAlgorithmSettings::keys(),
            std::make_tuple(
                settingGroup(
                    "population",
                    setting("size", &S::population_size, "The total size of the population")
                ),
                setting(
                    "parameter_options",
                    &S::parameter_options,
                    "The parameters to be scanned, a comma-separated list of entries such as\n"
                    "\"d(0, -10., 10., 100)\" (the double at position 0, from -10 to 10 in 100\n"
                    "steps). The single entry \"s(1000)\" scans all parameters randomly, with\n"
                    "up to 1000 individuals. Empty: every active parameter within its bounds\n"
                    "(without bounds: its initialization range), 10000 points if scan_mode\n"
                    "draws them, otherwise the full grid: 100 points per floating-point\n"
                    "parameter, every value of an integer one and both of a boolean one,\n"
                    "whatever its size"
                ),
                setting(
                    "scan_mode",
                    &S::scan_mode,
                    "How the points are chosen. Options\n"
                    "RANDOM: each point draws every scanned parameter uniformly in its range\n"
                    "GRID: the points of the full grid, each once\n"
                    "AROUND_START: each point scatters every scanned parameter around the\n"
                    "   start individual: a numeric one normally distributed (scan_sigma),\n"
                    "   reflected at the ends of its range, a boolean one flipped with\n"
                    "   scan_flip_probability"
                ),
                setting(
                    "scan_sigma",
                    &S::scan_sigma,
                    "AROUND_START: the standard deviation of each numeric parameter, a\n"
                    "fraction of its range (or, with scan_sigma_absolute, in its own\n"
                    "units); integers at least 0.5"
                ),
                setting(
                    "scan_sigma_absolute",
                    &S::scan_sigma_absolute,
                    "AROUND_START: whether scan_sigma is in the parameters' own units (true)\n"
                    "or a fraction of each parameter's range (false). Use true when the bounds\n"
                    "are only nominal (e.g. +/-1e100)"
                ),
                setting(
                    "scan_flip_probability",
                    &S::scan_flip_probability,
                    "AROUND_START: the probability with which each boolean parameter is\n"
                    "flipped"
                ),
                Gem::Common::settingBlock("submission", &S::submission)
            )
        );
    }

    /** @brief Refuses settings that do not fit (the base's check() first) */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GParameterScanSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }
};

/******************************************************************************/
/**
 * @brief An exhaustive / sampling parameter-space explorer (not an optimizer in the search-heuristic
 * sense): it evaluates a prescribed set of parameter combinations and reports the best one found.
 *
 * @details
 * A single registered individual defines the genome; it is duplicated and its scanned parameters are
 * overwritten with each combination to be tested. The setting scan_mode chooses how the points of
 * a specification are chosen (GRID, RANDOM, AROUND_START); a simple scan replaces the specification.
 *
 * @par Grid scan (scan_mode GRID)
 * Each scanned coordinate \f$ j \f$ is given an (inclusive) range \f$ [l_j, u_j] \f$ and a step count
 * \f$ s_j \f$; its grid points are spread evenly over the range,
 * \f[
 *   x_{j,k} = l_j + (u_j - l_j)\,\frac{k}{s_j-1},\qquad k = 0,\dots,s_j-1
 * \f]
 * (integer coordinates round each \f$ x_{j,k} \f$ to the nearest integer; booleans always test both
 * \f$ \{\text{false}, \text{true}\} \f$, i.e. \f$ s_j=2 \f$). The Cartesian product of the per-coordinate
 * grids is enumerated odometer-style: the scan advances the first coordinate until it wraps, then carries
 * into the next, and terminates when the last coordinate wraps. It therefore evaluates exactly
 * \f[
 *   N = \prod_{j} s_j
 * \f]
 * combinations. Note that \f$ N \f$ grows @e exponentially with the number of scanned parameters: a mere
 * \f$ 4 \f$ values for each of \f$ 100 \f$ parameters is \f$ 4^{100} \approx 1.6\times10^{60} \f$
 * evaluations -- astronomically infeasible, which is the very reason search heuristics exist. Grid mode is
 * thus only practical for a handful of parameters and steps.
 *
 * @par Ranges and bounds
 * The range of a specification lies within the bounds of its parameter; a floating-point range may end
 * on the upper bound, which (the bounds being half open) is evaluated at the largest value below it.
 * A specification whose range leaves the bounds, or that names a parameter the individual does not
 * have, is refused when the run starts, in every mode.
 *
 * @par Random scan (scan_mode RANDOM, the default)
 * In random mode each scanned coordinate's value is instead drawn uniformly at random from its range on
 * every visit (floating point: \f$ [l_j, u_j) \f$; integer: the inclusive \f$ [l_j, u_j] \f$; boolean:
 * a fair coin). The per-coordinate step count then bounds how many random draws are taken, scattering
 * sample points throughout the chosen subspace.
 *
 * @par Scan around the start (scan_mode AROUND_START)
 * The points scatter around the start individual: the first individual the scan is given, which is the
 * best of a population handed over by a preceding algorithm of a chain (individuals are handed over
 * best first). The number of points follows the rule of the random scan. On every visit a scanned
 * coordinate with the start value \f$ c_j \f$ takes
 * \f[
 *   x_j = c_j + \sigma_j z,\qquad z \sim N(0, 1),\qquad \sigma_j = \text{scan\_sigma}\,(u_j - l_j)
 * \f]
 * (with the setting scan_sigma_absolute, \f$ \sigma_j = \text{scan\_sigma} \f$ in the parameter's own
 * units -- the form to use when the bounds are only nominal, e.g. \f$ \pm 10^{100} \f$). An integer
 * coordinate uses \f$ \max(\sigma_j, 0.5) \f$ and is rounded to the nearest integer. A value outside the
 * range is reflected at its ends, as often as it overshoots, into \f$ [l_j, u_j) \f$ (floating point)
 * or \f$ [l_j, u_j] \f$ (integer), so even a start outside the range yields points within it. A
 * boolean coordinate is flipped with the probability scan_flip_probability.
 *
 * @par Simple scan
 * In simple-scan mode (the specification "s(N)" of the setting parameter_options) the per-parameter specification is ignored: the @e whole
 * individual is randomly (re-)initialized \f$ N \f$ times, sampling the entire active parameter space.
 *
 * @par A resumed scan
 * What is scanned belongs to the run: a run resumed from a checkpoint finishes the scan the checkpoint
 * holds, with its number of points, and one that has ended does nothing. A changed parameter_options takes
 * effect in the next new run. For more points of a random scan, start another one: they are independent
 * draws.
 *
 * @par Scan without a specification
 * With an empty setting parameter_options, every active parameter of the individual is scanned within
 * its declared bounds (floating point \f$ [l_j, u_j) \f$, integer \f$ [l_j, u_j] \f$, boolean both
 * values); a parameter without bounds is scanned within its declared initialization range, and an
 * integer one that can take a single value only is left as it is. In the modes that draw their points
 * (RANDOM, AROUND_START), DEFAULT_PAR_SCAN_POINTS (10000) points are drawn, each of them drawing every
 * parameter anew. On a grid, the full grid is scanned, whatever its size: Genome::GPP_DEFAULT_N_STEPS (100)
 * points per floating-point parameter, every value of an integer one and both of a boolean one. Around
 * the start, a parameter without bounds takes its standard deviation from its initialization range and
 * is not reflected (it has no bounds to be reflected at).
 *
 * In every mode the work is spread across iterations of the configured population size, the best result
 * seen is retained, and the run halts automatically once all combinations / samples have been evaluated.
 */
class GParameterScan // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOptimizationAlgorithmT<GParameterScan> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

public:
    // Identifiers consumed by the GOptimizationAlgorithmT scaffold to generate name_(),
    // getAlgorithmName_() and getAlgorithmMnemonic_().
    static constexpr std::string_view class_name = "GParameterScan";
    static constexpr std::string_view oa_algorithm_name = "Parameter Scan";
    static constexpr std::string_view oa_mnemonic = "ps";
    /**
     * @brief The personality traits getPersonalityTraits_() hands out: an individual only needs to
     * know its position in the population.
     */
    using personality_traits_type = GPositionPersonalityTraits;

private:
    /**
     * @brief Single declaration of this class's local data members, from which serialize(), load_()
     * and compare_() are generated. The scanned parameters are plain values; their positions are the
     * position of a grid scan, which a checkpoint carries.
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("settings_", self.settings_),
            Gem::Common::makeMember("simple_scan_items_", self.simple_scan_items_),
            Gem::Common::makeMember("points_evaluated_", self.points_evaluated_),
            Gem::Common::makeMember("cycle_logic_halt_", self.cycle_logic_halt_),
            Gem::Common::makeMember("b_axes_", self.b_axes_),
            Gem::Common::makeMember("i_axes_", self.i_axes_),
            Gem::Common::makeMember("f_axes_", self.f_axes_),
            Gem::Common::makeMember("d_axes_", self.d_axes_)
        );
    }

    // serialize(), load_(), compare_(), name_() and clone_() are all generated by the
    // Gem::Common::GReflectiveInterfaceT base (via GOptimizationAlgorithmT) from class_name and localMembers_().
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The default constructor */
    GParameterScan();
    /** @brief A standard copy constructor */
    GParameterScan(const GParameterScan &cp);
    ~GParameterScan() override = default;

    /** @brief The settings struct of this algorithm */
    using settings_type = GParameterScanSettings;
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
     * @brief Retrieves the number of simple scans of the run (or 0, if disabled): an "s(N)" of the
     * setting parameter_options, read at the start of a new run
     */
    std::size_t nSimpleScans() const;
    /**
     * @brief Retrieves the number of points of the scan evaluated so far, in every mode; a point
     * whose evaluation gave no result (a gap) counts as well
     */
    std::size_t nPointsEvaluated() const;

protected:
    /***************************************************************************/
    // Virtual or overridden protected functions

private:
    /**
     * @brief A point without a result does not end the scan: it is a gap, and its result reaches
     * the archive when it comes
     * @return false
     */
    [[nodiscard]] bool needsEveryValue_() const override {
        return false;
    }
    /** @brief A value is that of the grid point it submitted @return true */
    [[nodiscard]] bool demandsUnchangedItems_() const override {
        return true;
    }

    /**
     * @brief A point without a result is a gap of the scan, never filled with a copy of another
     * point (evaluatePoints_() takes it out of the population)
     * @return true
     */
    [[nodiscard]] bool leavesGaps_() const override {
        return true;
    }

protected:
    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceT base.

    /** @brief Resets the settings of this population to what was configured when the optimize()-call was issued */
    void resetToOptimizationStart_() override;

    /** @brief Does some preparatory work before the optimization starts */
    void init() override;
    /**
     * @brief Builds the run state of a new run: the parameters to be scanned, the count of random scans
     * and the mark of the end
     */
    void initRunState_() override;

    // name_(), clone_(), getAlgorithmName_(), getAlgorithmMnemonic_()
    // are generated by the GOptimizationAlgorithmT scaffold from the oa_* identifiers above.

    /***************************************************************************/

private:
    /***************************************************************************/
    // Virtual or overridden private functions

    /** @brief The actual business logic to be performed during each iteration. */
    Fitness cycleLogic_() override;
    /** @brief Triggers fitness calculation of a number of individuals */
    void evaluatePopulation_() override;
    /**
     * @brief Evaluates the points of the population and takes those without a result out of it; if none
     * has one, a single point stays, unevaluated, as a population is never empty
     * @return What became of the points
     */
    Gem::Courtier::GBatchOutcome evaluatePoints_();
    /** @brief Offers an iteration's points to the bests of the run, if any of them has a value */
    void updateGlobalBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) override;
    /** @brief The bests of an iteration: none if none of its points has a value */
    void updateIterationBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) override;

    /** @brief A custom halt criterion for the optimization, allowing to stop the loop when no items are left to be scanned */
    bool customHalt_() const override;

    /** @brief Resizes the population to the desired level and does some error checks */
    void adjustPopulation_() override;
    /** @brief The nominal size of the population: the setting population_size @return It */
    [[nodiscard]] std::size_t configuredPopulationSize_() const override;

    /**
     * @brief The evaluations of the next iteration: the population, or what is left of the scan
     * (exact)
     * @return The number of evaluations of the next iteration
     */
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override;

    /**
     * @brief Builds the parameters to be scanned from the setting parameter_options, or, if it is
     * empty, from the bounds of the first individual's parameters
     */
    void buildScanParameters_();
    /** @brief Builds the parameters to be scanned from the bounds of the first individual's parameters */
    void buildScanParametersFromBounds_();
    /** @brief Moves every scanned parameter back to its first position */
    void resetParameterObjects();
    /** @brief Fills the population with the next points of the scan */
    void fillPopulation_();
    /** @brief Writes the current values of the scanned parameters into an individual */
    void writeCurrentPoint_(Genome::GGenome &ind);
    /** @brief Switches to the next parameter set @return Whether there is one */
    bool switchToNextParameterSet();

    /**
     * @brief The scanned parameters of every type, in the order of the traversal: the booleans
     * advance fastest, then the integers, the floats and the doubles
     * @return References to the four lists
     */
    template <typename self_type>
    auto allAxes_(this self_type &self) {
        return std::tie(self.b_axes_, self.i_axes_, self.f_axes_, self.d_axes_);
    }
    /** @brief Calls @p f with the list of scanned parameters of each type @param f The callable */
    template <typename self_type, typename function_type>
    void forEachAxisList_(this self_type &self, const function_type &f) {
        std::apply([&f](auto &...lists) { (f(lists), ...); }, self.allAxes_());
    }
    /** @brief Calls @p f with each scanned parameter, in traversal order @param f The callable */
    template <typename self_type, typename function_type>
    void forEachAxis_(this self_type &self, const function_type &f) {
        self.forEachAxisList_([&f](auto &axes) {
            for(auto &axis : axes) {
                f(axis);
            }
        });
    }

    /// Whether the scan has visited its last point (run state: initRunState_() clears it for a new run)
    bool cycle_logic_halt_ = false;
    /// transient: the points of this run without a result so far (gaps that a late value may fill)
    std::size_t n_open_gaps_ = 0;

    std::vector<ScanAxis<bool>> b_axes_;         ///< The scanned boolean parameters
    std::vector<ScanAxis<std::int32_t>> i_axes_; ///< The scanned integer parameters
    std::vector<ScanAxis<float>> f_axes_;        ///< The scanned float parameters
    std::vector<ScanAxis<double>> d_axes_;       ///< The scanned double parameters

    /**
     * The number of random scans of the entire parameter space of this run, an "s(N)" of the
     * setting parameter_options (0: the parameters are scanned individually)
     */
    std::size_t simple_scan_items_ = 0;
    std::size_t points_evaluated_ = 0; ///< The points of the scan evaluated so far, in every mode

    /***************************************************************************/

    settings_type settings_; ///< The settings of this algorithm
};

} /* namespace Gem::Geneva::OptimizationAlgorithms */
