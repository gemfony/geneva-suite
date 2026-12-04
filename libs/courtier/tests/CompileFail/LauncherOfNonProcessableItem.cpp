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

// The launcher distributes work items: a type not derived from GProcessable is no item type.

#include <vector>

#include "courtier/GLauncherT.hpp"
#include "courtier/GProcessingContainerT.hpp"

#ifdef GEM_COMPILE_FAIL_CONTROL
struct Slice : Gem::Courtier::GProcessingContainerT<Slice, double> {
    Slice()
      : Gem::Courtier::GProcessingContainerT<Slice, double>(1) {
    }
    void process_(const std::vector<double> & /*res_vec*/) override {
    }
};
#else
struct Slice { // derived from nothing: not a work item of courtier
    void process() {
    }
};
#endif

int main(int argc, char **argv) {
    Gem::Courtier::GLauncherT<Slice> const launcher(argc, argv);
}
