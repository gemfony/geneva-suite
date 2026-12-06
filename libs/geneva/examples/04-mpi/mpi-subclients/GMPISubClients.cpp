/**
 * @file GMPISubClients.cpp
 */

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

// Parallelism inside one evaluation: the processes of an MPI job form courtier's MPI cascade
// (courtier/mpi/GMPICascade.hpp). Rank 0 is the submitter and runs the optimization through
// GOptimizer on courtier's launcher; the other processes form groups of sub_client_group_size
// processes (config/GMPICascade.json). The first process of a group is its lead, a client of the
// MPI consumer, whose items the launcher hands to an item processor; the others are its members,
// which run no Geneva code. A lead evaluates every item in a round of its group: the
// parameter values are shared out over the group, and every process computes its part
// (GParaboloidGroup.hpp). Started as
//   mpirun -np <1 + clients x group size> ./GMPISubClients --consumer mpi

// Standard header files go here
#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <tuple>
#include <vector>

// MPI header files go here
#include <mpi.h>

// Geneva header files go here
#include "common/GConfigEmission.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GStopwatch.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/mpi/GMPICascade.hpp"
#include "courtier/mpi/GMPICascadeConfig.hpp"
#include "geneva/GOptimizer.hpp"

#include "GParaboloidGroup.hpp"
#include "GParaboloidGroupIndividual.hpp"
#include "GParaboloidPart.hpp"

using namespace Gem::Geneva;
using Gem::Courtier::GMPICascade;
using Gem::Courtier::ProcessRole;

namespace {

/******************************************************************************/
/**
 * The submitter: an evolutionary algorithm through GOptimizer.
 *
 * @param go The GOptimizer of the run
 * @return The exit code
 */
int optimize(GOptimizer &go) {
    const auto individual = std::make_shared<GParaboloidGroupIndividual>();
    go.push_back(individual);
    go.addAlgorithm("ea");

    const Gem::Common::GStopwatch stopwatch;
    const auto best = go.optimize().getBestGlobalIndividual<GParaboloidGroupIndividual>();
    std::println(
        "Optimization finished in {} milliseconds",
        std::chrono::duration_cast<std::chrono::milliseconds>(stopwatch.elapsed()).count()
    );

    // The best result, which a group computed in parts, against the same sum in this process alone
    const double by_group = best->rawFitness(0);
    const double by_one =
        sumOfSquares(best->parameterValues<double>(), std::chrono::milliseconds{0});
    if(std::abs(by_group - by_one) > 1e-9 * std::max(1., std::abs(by_one))) {
        std::println(
            "The best result {} of a group differs from {} on one process",
            by_group,
            by_one
        );
        return 1;
    }
    std::println("Best result {}, the same as on one process", by_group);
    return 0;
}

} /* namespace */

/******************************************************************************/

int main(int argc, char **argv) {
    // Geneva's description and courtier's launcher, built before the cascade: a request for the
    // help text is answered before the cascade would start MPI (the long form of a main(), as the
    // launcher is given the leads' item processor below)
    GOptimizationDescription geneva;
    Gem::Courtier::GLauncherT<Genome::GGenome> launcher(argc, argv, GOPTIMIZER_CONFIG_FILE);
    if(launcher.helpRequested()) {
        return launcher.run(geneva, {});
    }
    if(Gem::Common::configEmissionRequested(argc, argv)) {
        // --update_configs: the cascade makes no MPI call, its callable writes its file
        Gem::Common::beginConfigEmission();
    }

    // Declared before the cascade, so that it outlives it
    GParaboloidGroupMember member(
        GParaboloidGroupIndividual::N_PARAMETERS,
        GParaboloidGroupIndividual::DELAY_PER_PARAMETER
    );
    GMPICascade cascade([] {
        auto config = Gem::Common::readSettings<Gem::Courtier::GMPICascadeConfig>(
            std::string(Gem::Courtier::MPI_CASCADE_CONFIG_FILE)
        );
        config.layout = Gem::Courtier::GMPICascadeLayout::SUBMITTER_AND_GROUPS;
        return config;
    });
    if(cascade.role() == ProcessRole::BYSTANDER) { // a member, which runs no Geneva code
        member.setPauses(cascade.config().pause_min, cascade.config().pause_max);
        return cascade.serve(member);
    }

    // A lead: its client of the MPI consumer evaluates every item in a round of its group;
    // process() keeps the item's lifecycle (status, timing; an exception flags the item)
    const auto pause_min = cascade.config().pause_min;
    const auto pause_max = cascade.config().pause_max;
    launcher.registerItemProcessor([&cascade, pause_min, pause_max](Genome::GGenome &item) {
        std::ignore = item.process([&](const Genome::GGenome &candidate) -> std::vector<double> {
            auto const parameters = candidate.parameterValues<double>();
            return {cascade.round([&](MPI_Comm group) {
                return leadHalf(
                    group,
                    parameters,
                    GParaboloidGroupIndividual::DELAY_PER_PARAMETER,
                    pause_min,
                    pause_max
                );
            })};
        });
    });

    const int rc = launcher.run(
        geneva,
        {.prepare = [&cascade](ProcessRole role) -> std::optional<int> {
             // The consumer's role must be the cascade's (none under --update_configs, which
             // runs without MPI)
             if(not Gem::Common::GParserBuilder::updateInPlace()) {
                 cascade.requireRole(role);
             }
             return std::nullopt;
         },
         .produce =
             [&geneva] {
                 GOptimizer go(geneva);
                 return optimize(go);
             }}
    );
    if(cascade.role() == ProcessRole::CLIENT) { // also if the launcher ended before its role
        cascade.release();                      // the members leave serve()
    }
    if(cascade.role() == ProcessRole::SUBMITTER && rc != 0) {
        // A submitter that fails must end the job (GMPICascade, "A submitter that fails"):
        // returning would leave MPI_Finalize waiting for the leads. (Its leads fail alike, so a
        // test cannot make the wait certain; GSubClientOverheadGroups runs the case.)
        cascade.abortJob(rc, "the launcher ended with " + std::to_string(rc));
    }
    return rc;
}
