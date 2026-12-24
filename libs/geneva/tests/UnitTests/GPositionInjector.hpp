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

// Standard headers go here
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>

// Geneva headers go here
#include "geneva/GFaultInjector.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"

namespace Gem::Tests {

/******************************************************************************/
/**
 * @brief An injector that fails, in one iteration, the first evaluation of the individual at each of
 * the given positions of the population.
 */
class GPositionInjector : public Gem::Geneva::GFaultInjector {
public:
    /**
     * @param positions The positions @param iteration The iteration
     * @param times How many evaluations of each of them fail (1: the first)
     */
    GPositionInjector(
        const std::set<std::size_t> &positions,
        std::uint32_t iteration,
        std::size_t times = 1
    )
      : iteration_(iteration) {
        for(std::size_t const position : positions) {
            left_[position] = times;
        }
    }
    Fault
    evaluate(const Gem::Geneva::Genome::GGenome &item, Gem::Hap::GRandomBase & /*gr*/) override {
        auto const *const traits =
            dynamic_cast<const Gem::Geneva::OptimizationAlgorithms::GPositionPersonalityTraits *>(
                item.scratch().personalityRef().get()
            );
        if(not traits || item.assignedIteration() != iteration_) {
            return Fault::NONE;
        }
        const std::scoped_lock lock(mutex_);
        const auto left = left_.find(traits->populationPosition());
        if(left == left_.end() || left->second == 0) {
            return Fault::NONE;
        }
        --left->second;
        return Fault::FLAG_ERROR;
    }
    /** @return Whether every failure was injected */
    [[nodiscard]] bool allFailed() {
        const std::scoped_lock lock(mutex_);
        return std::ranges::all_of(left_, [](auto const &entry) { return entry.second == 0; });
    }

private:
    std::mutex mutex_;                        ///< Guards left_
    std::map<std::size_t, std::size_t> left_; ///< Per position, the failures still to come
    std::uint32_t iteration_;
};

/******************************************************************************/

} /* namespace Gem::Tests */
