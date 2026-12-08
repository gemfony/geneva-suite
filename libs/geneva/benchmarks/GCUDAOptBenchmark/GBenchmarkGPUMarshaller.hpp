/**
 * @file GBenchmarkGPUMarshaller.hpp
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

#pragma once

// Standard headers
#include <cstddef>
#include <span>
#include <vector>

// Geneva headers
#include "geneva/genome/GGenomeMarshallerT.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"

namespace Gem::Geneva::Benchmarks {

/******************************************************************************/
/**
 * The evaluation marshaller of the CUDA optimisation benchmark. It adapts a batch of
 * GFunctionIndividuals to the CUDA backend of the batch consumer
 * (Gem::Courtier::Batch::GBatchConsumerT): the whole population is scored in ONE bulk,
 * runtime-compiled kernel launch (kernels/benchmark_eval.cu via NVRTC).
 *
 * It derives Gem::Geneva::GGenomeMarshallerT<double>, so the mechanical part -- itemDimension() /
 * pack() / unpack() -- is inherited. Only the benchmark-specific piece remains: the function id (the
 * same for every individual in a run) is read from the batch and handed to the kernel as the opaque
 * problem constant (a single int), so pack() is overridden ONLY to sample it before delegating the
 * actual packing to the base.
 *
 * A CPU run uses the individual's own evaluate() through a CPU consumer (e.g. --consumer threads),
 * which shares the EXACT same function math the device kernel replicates
 * (Gem::Geneva::Benchmarks::eval in GBenchmarkFunctions.hpp), so a CPU run and a GPU run agree and the GPU
 * can be cross-checked.
 */
class GBenchmarkGPUMarshaller final : public Gem::Geneva::GGenomeMarshallerT<double> {
public:
    /**
     * @brief Samples the batch's benchmark function id, then delegates the packing to the base. All
     * items in a run share the same function, so it is read once from the first item and handed to the
     * kernel through problemConstants().
     */
    void pack(std::span<const item_ptr> items, std::vector<double> &parameters) const override {
        if(not items.empty()) {
            const auto *first =
                dynamic_cast<const Individuals::GFunctionIndividual *>(items.front().get());
            if(first != nullptr) {
                func_id_ = static_cast<int>(first->demoFunction());
            }
        }
        Gem::Geneva::GGenomeMarshallerT<double>::pack(items, parameters);
    }

    /**
     * @brief The opaque problem constant is a single int: the benchmark function id. It is read from
     * the batch in pack(), which the consumer always calls first, so func_id_ is current here.
     */
    [[nodiscard]] std::vector<std::byte> problemConstants() const override {
        const auto bytes = std::as_bytes(std::span(&func_id_, 1));
        return {bytes.begin(), bytes.end()};
    }

private:
    mutable int func_id_ = 0; ///< Benchmark function id, refreshed from the batch in pack()
};

/******************************************************************************/

} /* namespace Gem::Geneva::Benchmarks */
