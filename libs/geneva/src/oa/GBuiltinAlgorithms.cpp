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

/**
 * @file
 * @brief The one place where Geneva's built-in optimization algorithms make themselves selectable.
 *
 * Every algorithm the library ships registers its factory here, at library-load time, through
 * Gem::Geneva::registerOptimizationAlgorithm(): the registration a runtime-loaded algorithm module makes
 * as well (the factory under its mnemonic, once).
 * This file is the complete list of mnemonics a stock Geneva offers, and it doubles as the build's
 * algorithm inventory: every algorithm is always built.
 *
 * Geneva is always built as a shared library, so these load-time initializers are never stripped.
 */

// Geneva headers go here
#include "geneva/oa/GInitializerT.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"

#include "geneva/oa/GAntColonyOptimization.hpp"
#include "geneva/oa/GCmaEvolutionStrategy.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GGeneralizedSimulatedAnnealing.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GParameterScan.hpp"
#include "geneva/oa/GSepCmaEvolutionStrategy.hpp"
#include "geneva/oa/GStandardPSO2011.hpp"
#include "geneva/oa/GSwarmAlgorithm.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

namespace {

/******************************************************************************/
// clang-format off
//! [algo-overview-registration]
// Every algorithm of Geneva. Each factory is the GOptimizationAlgorithmFactoryT
// scaffold instantiated for one algorithm -- that instantiation is the whole factory,
// so it needs no name and no derived class of its own (the scaffold reads the
// mnemonic from the algorithm itself).

const GInitializerT<GOptimizationAlgorithmFactoryT<GAntColonyOptimization>>
    g_aco_registrant;
const GInitializerT<GOptimizationAlgorithmFactoryT<GCmaEvolutionStrategy>>
    g_cmaes_registrant;
const GInitializerT<GOptimizationAlgorithmFactoryT<GConjugateGradientDescent>>
    g_cgd_registrant;
const GInitializerT<GOptimizationAlgorithmFactoryT<GErrorEstimation>> g_errors_registrant;
//! [geneva.oa.registration#2]
const GInitializerT<GOptimizationAlgorithmFactoryT<GEvolutionaryAlgorithm>>
    g_ea_registrant;
//! [geneva.oa.registration#2]
const GInitializerT<GOptimizationAlgorithmFactoryT<GGeneralizedSimulatedAnnealing>>
    g_gsa_registrant;
const GInitializerT<GOptimizationAlgorithmFactoryT<GNelderMead>> g_nm_registrant;
//! [geneva.oa.registration#3]
const GInitializerT<GOptimizationAlgorithmFactoryT<GParameterScan>> g_ps_registrant;
//! [geneva.oa.registration#3]
const GInitializerT<GOptimizationAlgorithmFactoryT<GSepCmaEvolutionStrategy>>
    g_sepcma_registrant;
const GInitializerT<GOptimizationAlgorithmFactoryT<GStandardPSO2011>> g_pso_registrant;
const GInitializerT<GOptimizationAlgorithmFactoryT<GSwarmAlgorithm>> g_swarm_registrant;
//! [algo-overview-registration]
// clang-format on

/******************************************************************************/

} // anonymous namespace

} /* namespace Gem::Geneva::OptimizationAlgorithms */
