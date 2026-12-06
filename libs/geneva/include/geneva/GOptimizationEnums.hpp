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
enum class MaxMode : Gem::Common::ENUMBASETYPE {
    MINIMIZE = 0,
    MAXIMIZE = 1
};

/** @brief The names of the directions of an optimization, as a configuration file holds them */
constexpr auto gem_enum_names(MaxMode) {
    return std::to_array<std::pair<MaxMode, std::string_view>>(
        {{MaxMode::MINIMIZE, "MINIMIZE"}, {MaxMode::MAXIMIZE, "MAXIMIZE"}}
    );
}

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
 * Which parameters of a genome a call that reads or writes values selects: all of them (the default of
 * every such call), those the algorithms adapt, or those fixed at their start value with the builder's
 * GParameterHandle::fixed().
 */
enum class ActivityMode : Gem::Common::ENUMBASETYPE {
    ALL = 0,     ///< every parameter
    ADAPTED = 1, ///< the parameters the algorithms adapt
    FIXED = 2    ///< the parameters fixed with GParameterHandle::fixed()
};

constexpr auto gem_enum_names(ActivityMode) {
    return std::to_array<std::pair<ActivityMode, std::string_view>>(
        {{ActivityMode::ALL, "ALL"},
         {ActivityMode::ADAPTED, "ADAPTED"},
         {ActivityMode::FIXED, "FIXED"}}
    );
}

/******************************************************************************/
/**
 * The number of calls to the genome's adaption function
 * without actual modifications
 */
constexpr std::size_t DEFMAXUNSUCCESSFULADAPTIONS = 1000;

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
const Gem::Common::SerializationMode DEFAULTCPSERMODE = Gem::Common::SerializationMode::JSON;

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

/**
 * The number of points a parameter scan without a specification of its own evaluates when it draws
 * them (its setting scan_mode RANDOM or AROUND_START); each point draws every parameter anew.
 */
constexpr std::size_t DEFAULTPARSCANPOINTS = 10000;

/**
 * The default standard deviation of a parameter scan around its start (scan_mode AROUND_START), as a
 * fraction of each parameter's range
 */
constexpr double DEFAULTPARSCANSIGMA = 0.05;

/**
 * The default probability with which a parameter scan around its start (scan_mode AROUND_START)
 * flips a boolean parameter
 */
constexpr double DEFAULTPARSCANFLIPPROB = 0.1;

/******************************************************************************/
/**
 * Selection of policy for validity-check combiner
 */
enum class ValidityCheckCombinerPolicy : Gem::Common::ENUMBASETYPE {
    MULTIPLY_INVALID =
        0 // Multiplies all invalid checks (i.e. return values > 1) or returns 0, if all checks are valid
        ,
    ADD_INVALID = 1 // Adds all invalid checks or returns 0, if all checks are valid
};

/** @brief The names of the ways several violated constraints combine, as a configuration file holds them */
constexpr auto gem_enum_names(ValidityCheckCombinerPolicy) {
    return std::to_array<std::pair<ValidityCheckCombinerPolicy, std::string_view>>(
        {{ValidityCheckCombinerPolicy::MULTIPLY_INVALID, "MULTIPLY_INVALID"},
         {ValidityCheckCombinerPolicy::ADD_INVALID, "ADD_INVALID"}}
    );
}

/******************************************************************************/
/**
 * Selection of policy for evaluation
 */
enum class EvaluationPolicy : Gem::Common::ENUMBASETYPE {
    SIMPLE = 0 // Run evaluation function even for invalid parameter sets
        ,
    WORST_CASE_FOR_INVALID =
        1 // Assign the worst possible value to invalid individuals, evaluate valid solutions as usual
        ,
    SIGMOID =
        2 // Assign a multiple of validity_level_ and sigmoid barrier to invalid solutions, apply a sigmoid function to valid evaluations
};

/**
 * @brief The names of the evaluation policies, as an individual's JSON report carries them
 */
constexpr auto gem_enum_names(EvaluationPolicy) {
    return std::to_array<std::pair<EvaluationPolicy, std::string_view>>(
        {{EvaluationPolicy::SIMPLE, "SIMPLE"},
         {EvaluationPolicy::WORST_CASE_FOR_INVALID, "WORST_CASE_FOR_INVALID"},
         {EvaluationPolicy::SIGMOID, "SIGMOID"}}
    );
}

// * Note that this might be accompanied by assistance from the optimization algorithm

/******************************************************************************/
namespace OptimizationAlgorithms {

/**
 * Two duplication schemes are supported:
 * - RANDOM (the default) chooses the parents to be replicated randomly from all
 *   parents
 * - BY_FITNESS prefers parents with a higher fitness
 */
enum class DuplicationScheme : Gem::Common::ENUMBASETYPE {
    RANDOM = 1,
    BY_FITNESS = 2
};

/** @brief The names of the recombination methods, as a configuration file holds them */
constexpr auto gem_enum_names(DuplicationScheme) {
    return std::to_array<std::pair<DuplicationScheme, std::string_view>>(
        {{DuplicationScheme::RANDOM, "RANDOM"}, {DuplicationScheme::BY_FITNESS, "BY_FITNESS"}}
    );
}

} /* namespace OptimizationAlgorithms */

/******************************************************************************/
/**
 * When a monitor is called (GMonitorBase::observe_())
 */
enum class InfoMode : Gem::Common::ENUMBASETYPE {
    INIT = 0,      ///< at the start of an algorithm
    ITERATION = 1, ///< after a reported iteration (setting report_interval)
    END = 2        ///< at the end of an algorithm
};

constexpr auto gem_enum_names(InfoMode) {
    return std::to_array<std::pair<InfoMode, std::string_view>>(
        {{InfoMode::INIT, "INIT"}, {InfoMode::ITERATION, "ITERATION"}, {InfoMode::END, "END"}}
    );
}

/******************************************************************************/
namespace OptimizationAlgorithms {

/**
 * The selection mode in EA populations. MU_PLUS_NU_SINGLE means that new parents are selected from old
 * parents and their children. MUCOMMNU means that new parents are selected from children only.
 * MU_COMMA_NU_KEEP_BEST_SINGLE means that the best parent of the last generation will also become a new parent
 * (unless a child at least as good was found). All other parents are selected from children only.
 * Of a parent and a child of equal fitness the child survives, in this mode and in MU_PLUS_NU_SINGLE.
 */
enum class SortingMode : Gem::Common::ENUMBASETYPE {
    MU_PLUS_NU_SINGLE = 0,
    MU_COMMA_NU_SINGLE = 1,
    MU_COMMA_NU_KEEP_BEST_SINGLE = 2,
    MU_PLUS_NU_PARETO = 3,
    MU_COMMA_NU_PARETO = 4
};

/**
 * @brief The names of the sorting modes, as a configuration file holds them
 */
constexpr auto gem_enum_names(SortingMode) {
    return std::to_array<std::pair<SortingMode, std::string_view>>(
        {{SortingMode::MU_PLUS_NU_SINGLE, "MU_PLUS_NU_SINGLE"},
         {SortingMode::MU_COMMA_NU_SINGLE, "MU_COMMA_NU_SINGLE"},
         {SortingMode::MU_COMMA_NU_KEEP_BEST_SINGLE, "MU_COMMA_NU_KEEP_BEST_SINGLE"},
         {SortingMode::MU_PLUS_NU_PARETO, "MU_PLUS_NU_PARETO"},
         {SortingMode::MU_COMMA_NU_PARETO, "MU_COMMA_NU_PARETO"}}
    );
}

} /* namespace OptimizationAlgorithms */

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
/// Default start distance of the two peaks of a bi-Gauss adaptor, a fraction of the range
constexpr double DEFAULTDELTA = 0.5;
constexpr std::uint32_t DEFAULTADAPTIONTHRESHOLD =
    1; // Adaption parameters should be adapted whenever an adaption takes place

/******************************************************************************/
// Adaption modes

enum class AdaptionMode : Gem::Common::ENUMBASETYPE {
    ALWAYS = 0,
    WITH_PROBABILITY = 1,
    NEVER = 2
};

/** @brief The names of the adaption modes, as an adaption file holds them */
constexpr auto gem_enum_names(AdaptionMode) {
    return std::to_array<std::pair<AdaptionMode, std::string_view>>(
        {{AdaptionMode::ALWAYS, "ALWAYS"},
         {AdaptionMode::WITH_PROBABILITY, "WITH_PROBABILITY"},
         {AdaptionMode::NEVER, "NEVER"}}
    );
}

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
namespace OptimizationAlgorithms {

/**
 * Specifies different update rules in swarms
 */
enum class UpdateRule : Gem::Common::ENUMBASETYPE {
    LINEAR = 0,
    CLASSIC = 1
};

/** @brief The names of the swarm update rules, as a configuration file holds them */
constexpr auto gem_enum_names(UpdateRule) {
    return std::to_array<std::pair<UpdateRule, std::string_view>>(
        {{UpdateRule::LINEAR, "LINEAR"}, {UpdateRule::CLASSIC, "CLASSIC"}}
    );
}

} /* namespace OptimizationAlgorithms */

/******************************************************************************/

const OptimizationAlgorithms::UpdateRule DEFAULTUPDATERULE =
    OptimizationAlgorithms::UpdateRule::CLASSIC; ///< The default update rule in swarms

/******************************************************************************/

// Re-export the shared numeric enum stream operators (see GCommonEnums.hpp) into
// Gem::Geneva, so that argument-dependent lookup finds them for the optimization
// enums above (and for enums of individuals living in this namespace).
using Gem::Common::operator<<;
using Gem::Common::operator>>;

/******************************************************************************/

} /* namespace Gem::Geneva */
