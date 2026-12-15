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

#include "geneva/oa/GAdaption.hpp"

#include <utility>

#include "GAdaptionConfigInternals.hpp"

/******************************************************************************/

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief Copies the configuration, refuses one that does not fit the genome or leaves an active
 * group without an adaptor, chooses the automatic self-adaption rates (the unscaled ones) and seeds
 * the adaption state
 *
 * @param ind The individual whose genome the configuration describes
 * @param cfg The configuration
 */
GStandaloneAdaptor::GStandaloneAdaptor(const Genome::GGenome &ind, GAdaptionConfig cfg)
  : cfg_(std::move(cfg)) {
    cfg_.checkConsistency(ind);
    checkActiveGroupsHaveAdaptors(cfg_, "GStandaloneAdaptor");
    resolveAutomaticRates(cfg_);
    seedAdaptionState(scratch_, cfg_);
}

/******************************************************************************/
/**
 * @brief Resets an individual's per-group adaption state to the config's seed values: the state
 * blocks are seeded anew, as at the start of a run
 *
 * @param scratch The auxiliary store of the individual
 * @param cfg The configuration
 */
void resetAdaptionState(Genome::GAuxiliaryStore &scratch, const GAdaptionConfig &cfg) {
    seedAdaptionState(scratch, cfg);
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
