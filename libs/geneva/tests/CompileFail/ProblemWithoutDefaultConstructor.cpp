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

// A problem class needs a default constructor: a checkpoint or a result from the network is loaded
// into an object made with it. It may be private if the class befriends
// Gem::Common::GReflectiveInterfaceAccess; a class without one is refused with a message that says so.

#include <string_view>
#include <vector>

#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"

using namespace Gem::Geneva::Genome;

class GProblem : public GGenomeT<GProblem> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "Problem";

    explicit GProblem(double bound) {
        GGenomeBuilder b;
        b.add<double>(Bounds{-bound, bound});
        this->setGenome(b.build());
    }
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }

private:
#ifdef GEM_COMPILE_FAIL_CONTROL
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    GProblem() = default;
#endif
};

int main() {
    GProblem const problem{1.};
}
