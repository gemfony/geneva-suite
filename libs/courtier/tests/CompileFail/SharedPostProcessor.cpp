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

// An item owns its processor: items are processed in parallel, and a processor that several of them
// share would be called, and loaded into, from several threads at once.

#include <memory>
#include <vector>

#include "common/GSerializableFunctionObjectT.hpp"
#include "courtier/GProcessingContainerT.hpp"

struct Slice : Gem::Courtier::GProcessingContainerT<Slice, double> {
    Slice()
      : Gem::Courtier::GProcessingContainerT<Slice, double>(1) {
    }
    void process_(const std::vector<double> & /*res_vec*/) override {
    }
};

class GCounter final : public Gem::Common::GSerializableFunctionObjectT<Slice> {
protected:
    bool process_(Slice & /*slice*/) override {
        ++count_;
        return true;
    }

private:
    [[nodiscard]] GCounter *clone_() const override {
        return new GCounter(*this); // The raw return is the clone_() contract.
    }
    int count_ = 0;
};

void prepare(Slice &first, Slice &second) {
#ifdef GEM_COMPILE_FAIL_CONTROL
    GCounter const counter;
    first.registerPostProcessor(counter.clone());
    second.registerPostProcessor(counter.clone());
#else
    auto const counter = std::make_shared<GCounter>();
    first.registerPostProcessor(counter);
    second.registerPostProcessor(counter);
#endif
}

int main() {
}
