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
#include <cmath>
#include <istream>
#include <limits>
#include <ostream>
#include <string>

// Boost headers go here

// Geneva headers go here
#include "common/GCommonEnums.hpp"

namespace Gem::Geneva {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * Indicates whether an individual should be maximized or minimized
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class maxMode : Gem::Common::ENUMBASETYPE {
    MINIMIZE = 0,
    MAXIMIZE = 1
};

/******************************************************************************/
/**
 * The default number of individuals to be monitored by GFitnessMonitorT<>
 */
constexpr std::size_t DEFNMONITORINDS = 1;

/******************************************************************************/
/**
 * The default number of stalls, as of which Genevas swarm implementation switches
 * to repulsion mode. Setting this to 0 will force the swarm algorithm to always
 * use the attraction-mode
 */
constexpr std::uint32_t DEFREPULSIONTHRESHOLD = 0;

/******************************************************************************/
/**
 * The maximum number an adaption of an individual should be performed until a
 * valid parameter set was found
 */
constexpr std::size_t DEFMAXRETRIESUNTILVALID = 10;

/******************************************************************************/
/**
 * Indicates whether only active, inactive or all parameters should be extracted
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class activityMode : Gem::Common::ENUMBASETYPE {
    ACTIVEONLY = 0 // Extract only active parameters
        ,
    ALLPARAMETERS = 1 // Extract all parameters
        ,
    INACTIVEONLY = 2 // Only extract inactive parameters
        ,
    DEFAULTACTIVITYMODE = 1 // The default extraction mode
};

/******************************************************************************/
/**
 * The number of calls to the genome's adaption function
 * without actual modifications
 */
constexpr std::size_t DEFMAXUNSUCCESSFULADAPTIONS = 1000;

/******************************************************************************/
/**
 * Helps to better identify raw and transformed fitness
 */
constexpr std::size_t G_RAW_FITNESS = 0;
constexpr std::size_t G_TRANSFORMED_FITNESS = 1;

/******************************************************************************/
/**
 * The number of individuals to be recorded in each iteration
 */
constexpr std::size_t DEFNRECORDBESTINDIVIDUALS = 10;

/******************************************************************************/
/**
 * The worst allowed valid fitness value (positive or negative). This
 * value forms the upper and lower (negative) limit of a sigmoid function.
 */
constexpr double WORSTALLOWEDVALIDFITNESS = 10000.;
constexpr double FITNESSSIGMOIDSTEEPNESS = 1000.;

/******************************************************************************/
/** @brief The optimization algorithm to be used if no others were found */
const std::string DEFAULTOPTALG = "ea";

/******************************************************************************/
// The default number of threads for parallelization with threads lives in the courtier layer as
// Gem::Courtier::DEFAULTNSTDTHREADS (courtier/GCourtierEnums.hpp) -- qualify it at the use site.

/******************************************************************************/
/**
 * The general default population size
 */
constexpr std::size_t DEFAULTPOPULATIONSIZE = 100;

/**
 * The default population size in evolutionary algorithms
 */
constexpr std::size_t DEFAULTEAPOPULATIONSIZE = 42;

/**
 * The default number of parents in evolutionary algorithms
 */
constexpr std::size_t DEFAULTEANPARENTS = 2;

/**
 * The default likelihood for an amalgamation of two obects to take place
 */
constexpr double DEFAULTAMALGAMATIONLIKELIHOOD = 0.;

/******************************************************************************/
/******************************************************************************/
/**
 * Whether reasons for the termination of an optimization run should be emitted
 */
constexpr bool DEFAULTEMITTERMINATIONREASON = true;

/******************************************************************************/
/**
 * The name of a termination file
 */

/******************************************************************************/
/**
 * The number of iterations after which information should be
 * emitted about the inner state of the optimization algorithm.
 */
constexpr std::uint32_t DEFAULTREPORTITER = 1;

/******************************************************************************/
/**
 * The number of iterations after which a checkpoint should be written.
 * 0 means that no checkpoints are written at all.
 */
constexpr std::uint32_t DEFAULTCHECKPOINTIT = 0;

/******************************************************************************/
/**
 * The default number of stalls as of which individuals are asked to update
 * their internal data structures by the optimization algorithm. A value of 0
 * means "disabled".
 */
constexpr std::uint32_t DEFAULTSTALLCOUNTERTHRESHOLD = 0;

/******************************************************************************/
/**
 * The default base name used for check-pointing. Derivatives of this
 * class can build distinguished filenames from this e.g. by adding
 * the current generation.
 */
const std::string DEFAULTCPBASENAME = "geneva.cp";

/******************************************************************************/
/**
 * The default directory used for check-pointing. We choose a directory
 * that will always exist.
 */
const std::string DEFAULTCPDIR = "./checkpoints/";

/******************************************************************************/
/**
 * The default serialization mode used for check-pointing
 */
const Gem::Common::serializationMode DEFAULTCPSERMODE = Gem::Common::serializationMode::GEM_JSON;

/******************************************************************************/
/**
 * The default offset for a new optimization run
 */
constexpr std::uint32_t DEFAULTOFFSET = 0;

/******************************************************************************/
/**
 * The default maximum number of iterations
 */
constexpr std::uint32_t DEFAULTMAXIT = 1000;

/******************************************************************************/
/**
 * The default minimum number of iterations
 */
constexpr std::uint32_t DEFAULTMINIT = 0;

/******************************************************************************/
/**
 * The default maximum number of iterations without improvement. 0 means: ignore
 */
constexpr std::uint32_t DEFAULTMAXSTALLIT = 20;

/******************************************************************************/
/**
 * The default maximum number of evaluations of a run. 0 means: no limit
 */
constexpr std::uint64_t DEFAULTMAXEVALUATIONS = 0;

/**
 * The default time-to-live (in dispatch rounds) of an entry in a networked consumer's late-return
 * buffer: a buffered late return that is not reaped within this many rounds is evicted (and the drop
 * counted/logged). Kept deliberately small -- a late return is only useful for the iteration that
 * immediately follows its submission.
 */
constexpr std::uint64_t DEFAULTLATERETURNTTL = 2;

/**
 * The default capacity of a networked consumer's late-return buffer, expressed as a MULTIPLE of the
 * population size (the cap scales with the population so it is independent of how a generation is
 * chunked into submission batches). 2.0 lets a full generation's worth of returns linger while the
 * next generation is in flight. 0.0 disables late-return buffering entirely.
 */
constexpr double DEFAULTLATERETURNCAPFACTOR = 2.0;

/**
 * The default maximum number of iterations without improvement for paramneter
 * scans. As the algorithm has been instructed to scan an entire range, the
 * value is set to 0 (i.e. it is disabled).
 */
constexpr std::uint32_t DEFAULTMAXPARSCANSTALLIT = 0;

/******************************************************************************/
/**
 * The default quality threshold
 */
constexpr double DEFAULTQUALITYTHRESHOLD = 0.;

/******************************************************************************/
/**
 * Selection of policy for validity-check combiner
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class validityCheckCombinerPolicy : Gem::Common::ENUMBASETYPE {
    MULTIPLYINVALID =
        0 // Multiplies all invalid checks (i.e. return values > 1) or returns 0, if all checks are valid
        ,
    ADDINVALID = 1 // Adds all invalid checks or returns 0, if all checks are valid
};

/******************************************************************************/
/**
 * Selection of policy for evaluation
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class evaluationPolicy : Gem::Common::ENUMBASETYPE {
    USESIMPLEEVALUATION = 0 // Run evaluation function even for invalid parameter sets
        ,
    USEWORSTCASEFORINVALID =
        1 // Assign the worst possible value to invalid individuals, evaluate valid solutions as usual
        ,
    USESIGMOID =
        2 // Assign a multiple of validity_level_ and sigmoid barrier to invalid solutions, apply a sigmoid function to valid evaluations
        ,
    EVALUATIONPOLICY_LAST = evaluationPolicy::USESIGMOID
};

// * Note that this might be accompanied by assistance from the optimization algorithm

/******************************************************************************/
/**
 * Two duplication schemes are supported:
 * - RANDOMDUPLICATIONSCHEME (the default) chooses the parents to be replicated randomly from all
 *   parents
 * - VALUEDUPLICATIONSCHEME prefers parents with a higher fitness
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class duplicationScheme : Gem::Common::ENUMBASETYPE {
    RANDOMDUPLICATIONSCHEME = 1,
    VALUEDUPLICATIONSCHEME = 2,
    DUPLICATIONSCHEME_LAST = duplicationScheme::VALUEDUPLICATIONSCHEME
};

/******************************************************************************/
/**
 * The info function can be called in these three modes
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class infoMode : Gem::Common::ENUMBASETYPE {
    INFOINIT = 0,
    INFOPROCESSING = 1,
    INFOEND = 2,
    INFOMODE_LAST = infoMode::INFOEND
};

/******************************************************************************/
/**
 * The selection mode in EA populations. MUPLUSNU_SINGLEEVAL means that new parents are selected from old
 * parents and their children. MUCOMMNU means that new parents are selected from children only.
 * MUNU1PRETAIN_SINGLEEVAL means that the best parent of the last generation will also become a new parent
 * (unless a better child was found). All other parents are selected from children only.
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class sortingMode : Gem::Common::ENUMBASETYPE {
    MUPLUSNU_SINGLEEVAL = 0,
    MUCOMMANU_SINGLEEVAL = 1,
    MUNU1PRETAIN_SINGLEEVAL = 2,
    MUPLUSNU_PARETO = 3,
    MUCOMMANU_PARETO = 4,
    SORTINGMODE_LAST = sortingMode::MUCOMMANU_PARETO
};

/******************************************************************************/
/**
 * How the evolutionary algorithm's global archive of a Pareto mode is trimmed when it holds more
 * non-dominated individuals than n_record_best_individuals. PRIMARY keeps the best by the first
 * criterion, so it keeps one end of the front. CROWDING removes the most crowded individual (the
 * smallest NSGA-II crowding distance), one at a time, so the ends of the front stay and the rest
 * spreads along it. HYPERVOLUME removes the individual with the smallest exclusive share of the
 * hypervolume, one at a time (as SMS-EMOA selects; two or three criteria). EPSILON keeps one
 * individual per box of an epsilon-dominance archive, with the finest boxes at which it fits. The
 * choice is provisional: it serves the comparison of the trims, after which one of them stays.
 */
enum class paretoArchiveTrim : Gem::Common::ENUMBASETYPE {
    PRIMARY = 0,
    CROWDING = 1,
    HYPERVOLUME = 2,
    EPSILON = 3
};

/******************************************************************************/
/**
 * Settings for simulated annealing
 */
constexpr double SA_T0 = 1000.;   ///< The default start temperature in simulated annealing
constexpr double SA_ALPHA = 0.95; ///< The degradation strength in simulated annealing

/******************************************************************************/

constexpr double DEFAULTSIGMA = 0.025;    ///< Default start value for sigma_
constexpr double DEFAULTSIGMASIGMA = 0.2; ///< Default width of the gaussian used for sigma adaption
constexpr double DEFAULTMINSIGMA = 0.001; ///< Default minimum allowed value for sigma_
constexpr double DEFAULTMAXSIGMA = 1;     ///< Default maximum allowed value for sigma_
constexpr double DEFAULTADPROB = 1.0;     ///< 100 percent adaption probability for all other cases
/// Default probability that a flip adaptor flips one value of its group (bool and int32 groups)
constexpr double DEFAULTFLIPADPROB = 0.05;
constexpr std::uint32_t DEFAULTADAPTIONTHRESHOLD =
    1; // Adaption parameters should be adapted whenever an adaption takes place

/******************************************************************************/
// Adaption modes

// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class adaptionMode : Gem::Common::ENUMBASETYPE {
    ALWAYS = 0,
    WITHPROBABILITY = 1,
    NEVER = 2
};

/******************************************************************************/

constexpr double DEFAULTCPERSONAL = 1.49; ///< Default multiplier for personal distances (swarm)
constexpr double DEFAULTCNEIGHBORHOOD =
    1.49;                                 ///< Default multiplier for neighborhood distances (swarm)
constexpr double DEFAULTCGLOBAL = 1.;     ///< Default multiplier for global distances (swarm)
constexpr double DEFAULTCVELOCITY = 0.72; ///< Default multiplier for velocities (swarm)
constexpr double DEFAULTVELOCITYRANGEPERCENTAGE =
    0.15; ///< Default percentage of velocity range used for initialization of velocities
constexpr std::size_t DEFAULTNNEIGHBORHOODS =
    5; ///< The default size of each neighborhood in swarm algorithms
constexpr std::size_t DEFAULTNNEIGHBORHOODMEMBERS =
    10; ///< The default number of members in each neighborhood

/******************************************************************************/
/**
 * Specifies different update rules in swarms
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class updateRule : Gem::Common::ENUMBASETYPE {
    SWARM_UPDATERULE_LINEAR = 0,
    SWARM_UPDATERULE_CLASSIC = 1,
    UPDATERULE_LAST = SWARM_UPDATERULE_CLASSIC
};

/******************************************************************************/

const updateRule DEFAULTUPDATERULE =
    updateRule::SWARM_UPDATERULE_CLASSIC; ///< The default update rule in swarms

/******************************************************************************/

// Re-export the shared numeric enum stream operators (see numeric_enum_values_v in
// GCommonEnums.hpp) into Gem::Geneva, so that argument-dependent lookup finds
// them for the optimization enums above (and for enums of individuals living in
// this namespace). The opt-in marker specializations follow the namespace end.
using Gem::Common::operator<<;
using Gem::Common::operator>>;

/******************************************************************************/

} /* namespace Gem::Geneva */

/******************************************************************************/
// All optimization enums stream as their underlying numeric value through the
// shared machinery in GCommonEnums.hpp.
namespace Gem::Common {
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::maxMode> =
    numeric_enum_range<Gem::Geneva::maxMode::MINIMIZE, Gem::Geneva::maxMode::MAXIMIZE>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::activityMode> = numeric_enum_range<
    Gem::Geneva::activityMode::ACTIVEONLY,
    Gem::Geneva::activityMode::INACTIVEONLY>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::validityCheckCombinerPolicy> =
    numeric_enum_range<
        Gem::Geneva::validityCheckCombinerPolicy::MULTIPLYINVALID,
        Gem::Geneva::validityCheckCombinerPolicy::ADDINVALID>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::evaluationPolicy> = numeric_enum_range<
    Gem::Geneva::evaluationPolicy::USESIMPLEEVALUATION,
    Gem::Geneva::evaluationPolicy::USESIGMOID>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::duplicationScheme> = numeric_enum_range<
    Gem::Geneva::duplicationScheme::RANDOMDUPLICATIONSCHEME,
    Gem::Geneva::duplicationScheme::VALUEDUPLICATIONSCHEME>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::infoMode> =
    numeric_enum_range<Gem::Geneva::infoMode::INFOINIT, Gem::Geneva::infoMode::INFOEND>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::sortingMode> = numeric_enum_range<
    Gem::Geneva::sortingMode::MUPLUSNU_SINGLEEVAL,
    Gem::Geneva::sortingMode::MUCOMMANU_PARETO>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::paretoArchiveTrim> = numeric_enum_range<
    Gem::Geneva::paretoArchiveTrim::PRIMARY,
    Gem::Geneva::paretoArchiveTrim::EPSILON>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::updateRule> = numeric_enum_range<
    Gem::Geneva::updateRule::SWARM_UPDATERULE_LINEAR,
    Gem::Geneva::updateRule::SWARM_UPDATERULE_CLASSIC>();
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::adaptionMode> =
    numeric_enum_range<Gem::Geneva::adaptionMode::ALWAYS, Gem::Geneva::adaptionMode::NEVER>();

/** @brief The names of the evaluation policies, as an individual's JSON report carries them (see
 *  enum_names_v in GCommonEnums.hpp) */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::evaluationPolicy> =
    std::to_array<std::pair<Gem::Geneva::evaluationPolicy, std::string_view>>(
        {{Gem::Geneva::evaluationPolicy::USESIMPLEEVALUATION, "USESIMPLEEVALUATION"},
         {Gem::Geneva::evaluationPolicy::USEWORSTCASEFORINVALID, "USEWORSTCASEFORINVALID"},
         {Gem::Geneva::evaluationPolicy::USESIGMOID, "USESIGMOID"}}
    );

/** @brief The names of the directions of an optimization, as a configuration file holds them (see enum_names_v in GCommonEnums.hpp) */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::maxMode> =
    std::to_array<std::pair<Gem::Geneva::maxMode, std::string_view>>(
        {{Gem::Geneva::maxMode::MINIMIZE, "MINIMIZE"}, {Gem::Geneva::maxMode::MAXIMIZE, "MAXIMIZE"}}
    );

/** @brief The names of the recombination methods, as a configuration file holds them (see enum_names_v in GCommonEnums.hpp) */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::duplicationScheme> =
    std::to_array<std::pair<Gem::Geneva::duplicationScheme, std::string_view>>(
        {{Gem::Geneva::duplicationScheme::RANDOMDUPLICATIONSCHEME, "RANDOMDUPLICATIONSCHEME"},
         {Gem::Geneva::duplicationScheme::VALUEDUPLICATIONSCHEME, "VALUEDUPLICATIONSCHEME"}}
    );

/** @brief The names of the swarm update rules, as a configuration file holds them (see enum_names_v in GCommonEnums.hpp) */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::updateRule> =
    std::to_array<std::pair<Gem::Geneva::updateRule, std::string_view>>(
        {{Gem::Geneva::updateRule::SWARM_UPDATERULE_LINEAR, "SWARM_UPDATERULE_LINEAR"},
         {Gem::Geneva::updateRule::SWARM_UPDATERULE_CLASSIC, "SWARM_UPDATERULE_CLASSIC"}}
    );

/** @brief The names of the sorting modes, as a configuration file holds them (see enum_names_v in
 *  GCommonEnums.hpp) */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::sortingMode> =
    std::to_array<std::pair<Gem::Geneva::sortingMode, std::string_view>>(
        {{Gem::Geneva::sortingMode::MUPLUSNU_SINGLEEVAL, "MUPLUSNU_SINGLEEVAL"},
         {Gem::Geneva::sortingMode::MUCOMMANU_SINGLEEVAL, "MUCOMMANU_SINGLEEVAL"},
         {Gem::Geneva::sortingMode::MUNU1PRETAIN_SINGLEEVAL, "MUNU1PRETAIN_SINGLEEVAL"},
         {Gem::Geneva::sortingMode::MUPLUSNU_PARETO, "MUPLUSNU_PARETO"},
         {Gem::Geneva::sortingMode::MUCOMMANU_PARETO, "MUCOMMANU_PARETO"}}
    );

/** @brief The names of the trims of a Pareto archive, as a configuration file holds them (see
 *  enum_names_v in GCommonEnums.hpp) */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::paretoArchiveTrim> =
    std::to_array<std::pair<Gem::Geneva::paretoArchiveTrim, std::string_view>>(
        {{Gem::Geneva::paretoArchiveTrim::PRIMARY, "PRIMARY"},
         {Gem::Geneva::paretoArchiveTrim::CROWDING, "CROWDING"},
         {Gem::Geneva::paretoArchiveTrim::HYPERVOLUME, "HYPERVOLUME"},
         {Gem::Geneva::paretoArchiveTrim::EPSILON, "EPSILON"}}
    );
} /* namespace Gem::Common */
