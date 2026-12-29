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

// A batch consumer owns its marshaller, which may keep state from one batch to the next: two
// consumers with one marshaller would write that state from two threads at once.

#include <memory>
#include <utility>
#include <vector>

#include "courtier/GProcessingContainerT.hpp"
#include "courtier/batch/GBatchConsumerT.hpp"

struct Slice : Gem::Courtier::GProcessingContainerT<Slice, double> {
    Slice()
      : Gem::Courtier::GProcessingContainerT<Slice, double>(1) {
    }
    void process_(const std::vector<double> & /*res_vec*/) override {
    }
};

using Consumer = Gem::Courtier::Batch::GBatchConsumerT<Slice, double>;

void build(std::unique_ptr<Consumer::marshaller_type> marshaller) {
#ifdef GEM_COMPILE_FAIL_CONTROL
    Consumer const consumer(std::move(marshaller));
#else
    std::shared_ptr<Consumer::marshaller_type> const shared = std::move(marshaller);
    Consumer const first(shared);
    Consumer const second(shared);
#endif
}

int main() {
}
