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

#include "geneva/oa/GPostProcessorT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GSerializableFunctionObjectT.hpp"
#include "common/concurrency/GThreadPool.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)

#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"
#include <atomic>
#include <memory>
#include <string>
#include <utility>

// Registration of GEvolutionaryAlgorithmPostOptimizer for the GArchive codecs: the concrete type is
// registered once, in this translation unit.
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::GEvolutionaryAlgorithmPostOptimizer) // NOLINT

namespace Gem::Geneva {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief Initialization with the configuration file of the inner evolutionary algorithm. The nested
 * refinement always runs inline on the submitting thread (raw_processing_() enables
 * setInlineEvaluation on the inner EA) -- there is no execution-mode selection.
 *
 * @param oa_config_file The path to the JSON configuration file for the inner evolutionary algorithm
 */
GEvolutionaryAlgorithmPostOptimizer::GEvolutionaryAlgorithmPostOptimizer(std::string oa_config_file)
  : oa_config_file_(std::move(oa_config_file)) {
    /* nothing */
}

/******************************************************************************/
/**
 * @brief Allows to specify the name of a configuration file for the inner optimization algorithm
 *
 * @param oa_config_file The path to the JSON configuration file for the inner evolutionary algorithm
 */
void GEvolutionaryAlgorithmPostOptimizer::setOAConfigFile(const std::string &oa_config_file) {
    oa_config_file_ = oa_config_file;
}

/******************************************************************************/
/**
 * @brief Allows to retrieve the configuration file for the inner optimization algorithm
 *
 * @return The path to the JSON configuration file for the inner evolutionary algorithm
 */
std::string GEvolutionaryAlgorithmPostOptimizer::getOAConfigFile() const {
    return oa_config_file_;
}

/******************************************************************************/
/**
 * @brief The actual post-processing takes place here (no further checks)
 *
 * Runs an inner evolutionary algorithm to locally refine the given individual and writes the
 * optimized parameter data back into it.
 *
 * @param p The individual to be post-processed; on return it carries the refined parameter data
 * @return Always true, indicating that post-processing was performed
 */
bool GEvolutionaryAlgorithmPostOptimizer::raw_processing_(Genome::GGenome &p) {
    // Make sure p is processed
    if(not p.is_processed()) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer() << "Provided base_type has dirty flag set." << '\n'
        );
    }

    // Clone the individual for post-processing. The clone starts the inner algorithm's run without
    // the scratch of the algorithm that evaluated p (its adaption state and personality): a run takes
    // over only individuals without one. p keeps its own scratch -- only the parameter values and the
    // fitness are loaded back below.
    auto p_unopt_ptr = p.template clone<Genome::GGenome>();
    p_unopt_ptr->resetPersonality();

    // Make sure the post-optimization does not trigger post-optimization recursively: the sub-EA's
    // population must carry NO post-processor (the optimization algorithm decides post-processing
    // eligibility at setup from the post-processor + its own mnemonic; with no post-processor there is
    // nothing to recurse into). The veto flag alone is not enough -- the sub-EA's setIndividualPersonalities
    // recomputes eligibility and would clear it.
    p_unopt_ptr->clearPostProcessor();
    p_unopt_ptr->vetoPostProcessing(true);

    // Retrieve an evolutionary algorithm
    OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm> ea_factory(oa_config_file_);
    auto ea_ptr = ea_factory.get<OA::GEvolutionaryAlgorithm>();

    // Post-processing refines each individual locally, inside the individual's own process() -- which
    // itself runs on the one work consumer (a thread-pool worker, or a remote client) when the outer
    // optimization is evaluated. So the inner refinement EA must NOT submit to that work consumer: that
    // would re-enter the pool it is running on (a nested-pool thread explosion / deadlock) or, on a
    // remote client, have no consumer at all. It therefore evaluates its population INLINE, in the
    // calling thread. The outer optimization already parallelises across the individuals being
    // post-processed, so inline inner evaluation costs no useful parallelism.
    ea_ptr->setInlineEvaluation(true);

    // The genome carries only structure -- the adaptors live on an OA-owned config. The post-optimizer is
    // a GENERIC local refiner with no knowledge of the problem's specific adaptor configuration, so it
    // takes the configuration derived from the genome's own structure (Gauss on every FP group, integer
    // Gauss on every int32 group, flip on every bool group), with numbers of its own: a wide start sigma,
    // as a refiner of a single individual wants, whose self-adaption rate the EA chooses (automatic).
    auto adaption_config = OA::defaultAdaptionConfig(
        *p_unopt_ptr,
        {.sigma = 0.5, .min_sigma = 1e-3, .max_sigma = 2., .adaption_probability = 1.},
        {.adaption_probability = 1.}
    );

    // Add our individual to the algorithm (the population owns its individuals by unique_ptr; the
    // optimized result is read back below).
    ea_ptr->push_back(std::move(p_unopt_ptr));
    ea_ptr->setAdaptionConfig(std::move(adaption_config));

    // Perform the actual (sub-)optimization
    ea_ptr->optimize();

    // Retrieve the best individual
    auto const p_opt_ptr = ea_ptr->getBestGlobalIndividual<Genome::GGenome>();

    // Make sure subsequent optimization cycles may generally perform post-optimization again.
    // This needs to be done on the optimized individual, as it will be loaded into the
    // original individual.
    p_opt_ptr->vetoPostProcessing(false);

    // Load the parameter data into the argument base_type (will also clear the dirty flag)
    p.cannibalize(*p_opt_ptr);

    return true;
}

/******************************************************************************/
/**
 * @brief The standard constructor. Intentionally private, as it is only needed
 * for de-serialization purposes.
 */
GEvolutionaryAlgorithmPostOptimizer::GEvolutionaryAlgorithmPostOptimizer() = default;

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva */
