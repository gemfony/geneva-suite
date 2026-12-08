/**
 * @file three_layer_network.cpp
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

/**
 * A documentation program for the manual's chapter on the batch consumer: an evaluation backend of
 * one's own. The backend scores a whole packed batch on the CPU, the sum of squares of each row
 * with four independent partial sums, which the compiler turns into vector instructions. It is
 * registered under a name, the batch consumer's configuration file names it, and a short
 * evolutionary algorithm runs through it. The program first checks that the backend gives every
 * individual the fitness of its own evaluate() (the one definition of the fitness), within the
 * rounding of the reordered sum; its test checks that, and that the run completes.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/GChecks.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "courtier/GLauncherT.hpp"
#include "courtier/batch/GEvaluationBackendIT.hpp"
#include "courtier/batch/GMarshallerProviderT.hpp"
#include "geneva/GGenevaInitializer.hpp"
#include "geneva/GOptimizationDescription.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeMarshallerT.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"

using namespace Gem::Geneva;
namespace Batch = Gem::Courtier::Batch;

namespace {

constexpr std::size_t N_PARAMETERS = 64; ///< the parameters of a candidate

/******************************************************************************/
/** The parabola in N_PARAMETERS dimensions: evaluate() is the one definition of its fitness */
class GParabola : public Genome::GGenomeT<GParabola> {
public:
    using genome_only = void; // the genome is all the state there is
    static constexpr std::string_view class_name = "GParabola";

    GParabola() {
        Genome::GGenomeBuilder b;
        b.add<double>(N_PARAMETERS, Genome::Bounds<double>{.lower = -10., .upper = 10.});
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double sum = 0.;
        for(const double x : this->parameterValues<double>()) {
            sum += x * x;
        }
        return {sum};
    }
};

/******************************************************************************/
//! [own-backend]
/**
 * An evaluation backend of one's own: the parabola's fitness of every row of a packed batch, on
 * the CPU. Four partial sums are independent of each other, so the compiler computes them with
 * vector instructions, several at once.
 */
class GVectorParabolaBackend final : public Batch::GEvaluationBackendIT<double> {
public:
    /** Nothing to prepare: no configuration file, no device */
    void initialize(const Batch::GMarshallerBase & /*marshaller*/) override { /* nothing */
    }

    /** The sum of squares of every row; a row with a value that is not finite is not evaluated */
    void evaluate(const Batch::BatchView<double> &batch) override {
        Gem::Common::checkThat(
            batch.n_results == 1,
            "vector-parabola computes one result per item, the problem asks for ",
            batch.n_results
        );
        for(std::size_t i = 0; i < batch.n_items; ++i) {
            const std::span<const double> row = batch.parameters.subspan(i * batch.dim, batch.dim);
            std::array<double, 4> part{};
            for(std::size_t j = 0; j < row.size(); ++j) {
                part[j % 4] += row[j] * row[j];
            }
            const double sum = (part[0] + part[1]) + (part[2] + part[3]);
            if(not std::isfinite(sum)) {
                batch.failures[i] = "the sum of squares is not finite";
                continue;
            }
            batch.results[i * batch.n_results] = sum;
        }
    }

    [[nodiscard]] std::string name() const override {
        return "vector-parabola";
    }
};
//! [own-backend]

/**
 * The largest deviation, relative to the fitness, of the backend's result from evaluate() over
 * @p n random individuals: the marshaller packs them, the backend scores them, the marshaller
 * hands each its result.
 */
double largestDeviation(std::size_t n) {
    const GGenomeMarshallerT<double> marshaller;
    GVectorParabolaBackend backend;
    backend.initialize(marshaller);

    std::vector<std::unique_ptr<Genome::GGenome>> items;
    std::vector<double> reference;
    for(std::size_t i = 0; i < n; ++i) {
        auto item = std::make_unique<GParabola>();
        item->randomInit(ActivityMode::ALL);
        auto copy = item->clone();
        copy->set_processing_status(Gem::Courtier::ProcessingStatus::DO_PROCESS);
        copy->process();
        reference.push_back(copy->rawFitness(0));
        item->set_processing_status(Gem::Courtier::ProcessingStatus::DO_PROCESS);
        items.push_back(std::move(item));
    }

    std::vector<double> parameters;
    marshaller.pack(items, parameters);
    std::vector<double> results(n);
    std::vector<std::string> failures(n);
    const Batch::BatchView<double> batch{
        .parameters = parameters,
        .n_items = n,
        .dim = N_PARAMETERS,
        .constants = {},
        .results = results,
        .n_results = 1,
        .failures = failures
    };
    backend.evaluate(batch);
    marshaller.unpack(items, batch, 0.);

    double largest = 0.;
    for(std::size_t i = 0; i < n; ++i) {
        largest =
            std::max(largest, std::abs(items[i]->rawFitness(0) - reference[i]) / reference[i]);
    }
    return largest;
}

} // anonymous namespace

/******************************************************************************/
int main() {
    GGenevaInitializer const gi;

    // The backend gives the fitness of evaluate(), but for the rounding of the reordered sum: two
    // orders of a sum of n positive terms differ by at most 2 (n - 1) epsilon of the sum
    const double deviation = largestDeviation(32);
    std::cout << "own_backend: largest relative deviation from evaluate() " << deviation << '\n';
    if(not(deviation <= 2. * N_PARAMETERS * std::numeric_limits<double>::epsilon())) {
        return 1;
    }

    //! [own-backend-register]
    // The problem's marshaller and the backend, registered under the name the batch consumer's
    // configuration file names
    Batch::registerMarshaller<GGenomeMarshallerT<double>>();
    Batch::registerBackend<GVectorParabolaBackend>("vector-parabola");
    std::filesystem::create_directories("config");
    std::ofstream(std::string(Gem::Courtier::BATCH_CONSUMER_CONFIG_FILE))
        << R"({ "backend": { "value": "vector-parabola" } })" << '\n';
    Gem::Courtier::buildConsumer<Genome::GGenome>(
        Gem::Courtier::ConsumerSpec{.mnemonic = "batch"},
        consumerModules()
    );
    //! [own-backend-register]

    constexpr std::size_t N_PARENTS = 2;
    auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
    ea->settings().population_size = 32;
    ea->settings().n_parents = N_PARENTS;
    ea->settings().max_iterations = 20;
    ea->settings().report_interval = 0;
    for(std::size_t p = 0; p < N_PARENTS; ++p) {
        auto parabola = std::make_unique<GParabola>();
        parabola->randomInit(ActivityMode::ALL);
        ea->push_back(std::move(parabola));
    }
    ea->setAdaptionRules(std::make_shared<const OA::GAdaptionRules>("own_backend_adaption.json"));
    ea->optimize();

    const double best = ea->bestGlobalFitness().raw;
    std::cout << "own_backend: best fitness after 20 iterations " << best << '\n';
    return std::isfinite(best) and best >= 0. ? 0 : 1;
}
