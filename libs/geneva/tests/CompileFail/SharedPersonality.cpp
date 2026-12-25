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

// An individual owns its personality traits: an algorithm writes them per individual (whether it is a
// parent, whose child it is), so one object for several individuals would mix them up.

#include <memory>

#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GParentChildPersonalityTraits.hpp"

using Traits = Gem::Geneva::OptimizationAlgorithms::GParentChildPersonalityTraits;

void prepare(Gem::Geneva::Genome::GGenome &first, Gem::Geneva::Genome::GGenome &second) {
#ifdef GEM_COMPILE_FAIL_CONTROL
    first.setPersonality(std::make_unique<Traits>());
    second.setPersonality(std::make_unique<Traits>());
#else
    auto const traits = std::make_shared<Traits>();
    first.setPersonality(traits);
    second.setPersonality(traits);
#endif
}

int main() {
}
