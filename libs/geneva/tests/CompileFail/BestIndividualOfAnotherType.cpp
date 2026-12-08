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

// The best individual of a run is asked for as a problem class, a class derived from GGenome.

#include <memory>
#include <string_view>
#include <vector>

#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenomeT.hpp"

using namespace Gem::Geneva;

class GProblem : public Genome::GGenomeT<GProblem> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "Problem";
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

struct Result { // the values the user wants, but not a problem class
    std::vector<double> parameters;
};

void report(GOptimizer const &optimizer) {
#ifdef GEM_COMPILE_FAIL_CONTROL
    auto const best = optimizer.getBestGlobalIndividual<GProblem>();
#else
    auto const best = optimizer.getBestGlobalIndividual<Result>();
#endif
}

int main() {
}
