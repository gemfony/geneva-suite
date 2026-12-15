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

// A problem class says what it adds to the genome: the marker genome_only for nothing, or a
// localMembers_() that lists its members, so that no member is left out of a checkpoint.

#include <string_view>
#include <vector>

#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"

using namespace Gem::Geneva::Genome;

class GProblem : public GGenomeT<GProblem> {
public:
#ifdef GEM_COMPILE_FAIL_CONTROL
    static constexpr bool genome_only = true;
#endif
    GProblem() {
        GGenomeBuilder b;
        b.add<double>(Bounds{-1., 1.});
        this->setGenome(b.build());
    }
    static constexpr std::string_view class_name = "Problem";
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {offset_};
    }

private:
    double offset_ = 0.;
};

int main() {
    GProblem const problem;
}
