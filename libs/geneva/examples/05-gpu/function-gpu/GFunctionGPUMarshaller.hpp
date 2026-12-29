/**
 * @file GFunctionGPUMarshaller.hpp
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

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard headers
#include <cstddef>
#include <span>
#include <vector>

// Geneva headers
#include "geneva/genome/GGenomeMarshallerT.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"

namespace Gem::Geneva::FunctionGPU {

/******************************************************************************/
/**
 * @brief The evaluation marshaller for the GFunctionIndividual benchmark-function demo.
 *
 * This is the whole device-specific contribution a problem makes: it adapts a batch of
 * GFunctionIndividuals to the device kernel. A concrete marshaller adds little, because
 * Gem::Geneva::GGenomeMarshallerT supplies the mechanical part -- itemDimension() / pack() /
 * unpack() are all inherited. Only two things are genuinely problem-specific:
 *
 *  - @c problemConstants() -- the opaque blob the kernel also needs. Here it is a single int: the benchmark
 *    function id (matching @c Gem::Geneva::Benchmarks::FUNC_*), so one kernel serves any of the demo
 *    functions.
 *  - capturing that function id -- read from the batch (every individual in a run shares one function), so
 *    pack() is overridden ONLY to sample it before delegating the actual packing to the base.
 *
 * The kernel replicates the SAME math the CPU path runs (Gem::Geneva::Benchmarks::eval, via
 * GFunctionIndividual::evaluate()), so a GPU run and a CPU run (--consumer threads) agree -- which the demo's
 * parity-check mode verifies. The scalar is double (the benchmark functions are defined in double), so
 * parity is near-exact (float rounding aside).
 */
class GFunctionGPUMarshaller final : public Gem::Geneva::GGenomeMarshallerT<double> {
public:
    /***************************************************************************/
    /**
     * @brief Samples the batch's benchmark function id, then delegates the packing to the base.
     *
     * All individuals in a run evaluate the same benchmark function, so the id is read once from the first
     * item and handed to the kernel through problemConstants(). The base does the row-major streamlining.
     *
     * @param items The batch to pack
     * @param parameters Filled by the base with items.size() * itemDimension() doubles, row-major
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

    /***************************************************************************/
    /**
     * @brief The opaque problem constant: a single int, the benchmark function id read in pack().
     *
     * The consumer always calls pack() before it builds the problem-constants blob, so func_id_ is
     * current here.
     *
     * @return A byte blob holding the int function id
     */
    [[nodiscard]] std::vector<std::byte> problemConstants() const override {
        const auto bytes = std::as_bytes(std::span(&func_id_, 1));
        return {bytes.begin(), bytes.end()};
    }

    /***************************************************************************/
    /**
     * @brief The function may be another one in the next batch: one process can optimize several, one
     * after the other.
     *
     * @return false
     */
    [[nodiscard]] bool problemConstantsStatic() const override {
        return false;
    }

private:
    mutable int func_id_ = 0; ///< benchmark function id, refreshed from the batch in pack()
};

/******************************************************************************/

} /* namespace Gem::Geneva::FunctionGPU */
