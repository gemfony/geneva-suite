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

// The evaluation of a problem reads its individual: an evaluate() that changes a parameter is not
// const and so overrides nothing (only the pre- and post-processor change an individual during
// its processing).

#include <string_view>
#include <vector>

#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"

using namespace Gem::Geneva::Genome;

class GProblem : public GGenomeT<GProblem> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "Problem";
    GProblem() {
        GGenomeBuilder builder;
        builder.add<double>(2, Bounds{-1., 1.}).init(0.5);
        this->setGenome(builder.build());
    }
#ifdef GEM_COMPILE_FAIL_CONTROL
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const values = this->parameterValues<double>();
        return {values[0] * values[0] + values[1] * values[1]};
    }
#else
    std::vector<double> evaluate() override {
        auto values = this->parameterValues<double>();
        values[0] = 0.;
        this->setParameterValues<double>(values);
        return {values[1] * values[1]};
    }
#endif
};

int main() {
    GProblem const problem;
}
