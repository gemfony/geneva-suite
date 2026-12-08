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
 * Two problem classes with one class_name in one program: GGenomeT registers both under that name
 * for checkpoints and the network, and the second registration ends the program during its static
 * initialization, naming both classes. The test that runs this program expects that message; the
 * line in main() is printed only if the refusal did not happen.
 */

#include <iostream>
#include <string_view>
#include <vector>

#include "geneva/genome/GGenomeT.hpp"

namespace Gem::Tests::First {
/** @brief A problem class with the class_name "GTwinProblem" */
class GTwinProblem final : public Gem::Geneva::Genome::GGenomeT<GTwinProblem> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GTwinProblem";

protected:
    /** @brief @return A constant */
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {0.};
    }
};
} /* namespace Gem::Tests::First */

namespace Gem::Tests::Second {
/** @brief Another problem class with the class_name "GTwinProblem" */
class GTwinProblem final : public Gem::Geneva::Genome::GGenomeT<GTwinProblem> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GTwinProblem";

protected:
    /** @brief @return A constant */
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {1.};
    }
};
} /* namespace Gem::Tests::Second */

int main() {
    Gem::Tests::First::GTwinProblem const first;
    Gem::Tests::Second::GTwinProblem const second;
    std::cout << "two classes with one class_name were not refused\n";
    return 0;
}
