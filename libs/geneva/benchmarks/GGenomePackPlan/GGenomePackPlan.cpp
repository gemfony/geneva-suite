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
 * Measures what packing a batch costs with a pack plan of containers against packing the whole
 * channel (GGenomeMarshallerT::pack()). The genome has the shape of the Mona Lisa problem of the
 * example cuda-worker: a container "triangles" of 10 float parameters per triangle, one group
 * each, and a container "background" of 3. Three marshallers pack the same batch: one without
 * packed containers (the channel in genome order), one with the containers in genome order, and
 * one with them reversed. The program prints the median time of a pack per marshaller and its
 * ratio to the first; it fails only if the first two pack different rows.
 *
 * Usage: GGenomePackPlan [triangles [items [repetitions]]], by default 300 triangles, 768 items,
 * 200 repetitions.
 */

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "courtier/GCourtierEnums.hpp"
#include "geneva/GGenevaInitializer.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeMarshallerT.hpp"
#include "geneva/genome/GGenomeT.hpp"

using namespace Gem::Geneva;

namespace {

/** A genome of the shape of the Mona Lisa problem; its evaluation is not used */
class GTriangleGenome : public Genome::GGenomeT<GTriangleGenome> {
public:
    using genome_only = void; // the genome is all the state there is
    static constexpr std::string_view class_name = "GTriangleGenome";

    /** @param n_triangles The number of triangles, 10 parameters each */
    explicit GTriangleGenome(std::size_t n_triangles = 1) {
        Genome::GGenomeBuilder b;
        auto triangles = b.addContainer("triangles");
        for(std::size_t k = 0; k < 10 * n_triangles; ++k) {
            triangles.add<float>(Genome::Bounds{.lower = 0.f, .upper = 1.f}).init(0.5f);
        }
        auto background = b.addContainer("background");
        for(int k = 0; k < 3; ++k) {
            background.add<float>(Genome::Bounds{.lower = 0.f, .upper = 1.f}).init(0.5f);
        }
        this->setGenome(b.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

/** A marshaller that packs the containers it is given */
class GContainerMarshaller final : public GGenomeMarshallerT<float> {
public:
    explicit GContainerMarshaller(std::vector<std::string> paths)
      : paths_(std::move(paths)) { /* nothing */
    }

    [[nodiscard]] std::vector<std::string> packedContainers() const override {
        return paths_;
    }

private:
    std::vector<std::string> paths_;
};

/** The median time of a pack of @p batch by @p marshaller in microseconds, and its last rows */
std::pair<double, std::vector<float>> timePack(
    const GGenomeMarshallerT<float> &marshaller,
    std::vector<std::unique_ptr<Genome::GGenome>> &batch,
    std::size_t repetitions
) {
    std::vector<float> rows;
    std::vector<double> times;
    for(std::size_t r = 0; r < repetitions; ++r) {
        for(auto &item : batch) {
            item->set_processing_status(Gem::Courtier::ProcessingStatus::DO_PROCESS);
        }
        const auto start = std::chrono::steady_clock::now();
        marshaller.pack(batch, rows);
        times.push_back(
            std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start)
                .count()
        );
    }
    std::ranges::nth_element(times, times.begin() + static_cast<std::ptrdiff_t>(times.size() / 2));
    return {times[times.size() / 2], rows};
}

} // anonymous namespace

/******************************************************************************/
int main(int argc, char **argv) {
    GGenevaInitializer const gi;
    const auto arg = [&](int k, std::size_t fallback) {
        return argc > k ? static_cast<std::size_t>(std::stoul(argv[k])) : fallback;
    };
    const std::size_t n_triangles = arg(1, 300);
    const std::size_t n_items = arg(2, 768);
    const std::size_t repetitions = std::max<std::size_t>(arg(3, 200), 1);

    std::vector<std::unique_ptr<Genome::GGenome>> batch;
    for(std::size_t i = 0; i < n_items; ++i) {
        auto item = std::make_unique<GTriangleGenome>(n_triangles);
        item->randomInit(ActivityMode::ALL);
        batch.push_back(std::move(item));
    }

    const GGenomeMarshallerT<float> whole;
    const GContainerMarshaller in_order({"triangles", "background"});
    const GContainerMarshaller reversed({"background", "triangles"});
    std::vector<std::pair<std::string_view, const GGenomeMarshallerT<float> *>> const marshallers{
        {"whole channel", &whole},
        {"containers in genome order", &in_order},
        {"containers reversed", &reversed}
    };
    // Interleaved rounds, so that a change of the host's load meets every marshaller alike
    constexpr std::size_t ROUNDS = 5;
    std::vector<std::vector<double>> medians(marshallers.size());
    std::vector<std::vector<float>> rows(marshallers.size());
    for(std::size_t round = 0; round < ROUNDS; ++round) {
        for(std::size_t m = 0; m < marshallers.size(); ++m) {
            auto [median, packed] =
                timePack(*marshallers[m].second, batch, (repetitions + ROUNDS - 1) / ROUNDS);
            medians[m].push_back(median);
            rows[m] = std::move(packed);
        }
    }

    std::cout << std::format(
        "{} triangles ({} floats per item), {} items, {} repetitions\n\n"
        "| marshaller | median of the round medians (us) | ratio |\n|---|---|---|\n",
        n_triangles,
        10 * n_triangles + 3,
        n_items,
        repetitions
    );
    std::vector<double> results;
    for(auto &m : medians) {
        std::ranges::sort(m);
        results.push_back(m[m.size() / 2]);
    }
    for(std::size_t m = 0; m < marshallers.size(); ++m) {
        std::cout << std::format(
            "| {} | {:.1f} | {:.3f} |\n",
            marshallers[m].first,
            results[m],
            results[m] / results[0]
        );
    }
    if(rows[0] != rows[1]) {
        std::cout << "The containers in genome order packed other rows than the whole channel\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
