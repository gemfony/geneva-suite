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

// A problem's factory hook applyConfig with a signature the factory does not call is refused, with
// the signature it expects, instead of being taken for a hook that was left out.

#include <cstddef>
#include <string_view>
#include <tuple>
#include <vector>

#include "common/GSettings.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"

using namespace Gem::Geneva::Genome;

class GProblem : public GGenomeT<GProblem> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "CompileFailApplyConfigProblem";

    struct Config {
        std::size_t n = 2;
        static auto keys() {
            return std::make_tuple(
                Gem::Common::setting("n", &Config::n, "The number of parameters")
            );
        }
    };

    static GGenomeData buildGenome(const Config &c) {
        GGenomeBuilder b;
        b.add<double>(c.n, Bounds{-1., 1.});
        return b.build();
    }

#ifdef GEM_COMPILE_FAIL_CONTROL
    static void applyConfig(GProblem &, const Config &) {
    }
#else
    static void applyConfig(const Config &) {
    } // the individual is forgotten
#endif

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};

int main() {
    GIndividualFactoryT<GProblem> const factory("./config/CompileFailApplyConfigProblem.json");
}
