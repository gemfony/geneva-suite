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
 * @file
 * A backend module of the launcher tests: the evaluation backend "test-halves" for double values,
 * whose result of an item is half the sum of its values.
 */

// Standard header files go here
#include <numeric>
#include <string>

// Boost header files go here
#include <boost/config.hpp> // BOOST_SYMBOL_EXPORT

// Geneva header files go here
#include "courtier/batch/GBackendModule.hpp"

namespace {

/** @brief The result of an item is half the sum of its values */
class GHalvesBackend final : public Gem::Courtier::Batch::GEvaluationBackendIT<double> {
public:
    void initialize(const Gem::Courtier::Batch::GMarshallerBase & /*marshaller*/) override {
        /* no configuration */
    }
    void evaluate(const Gem::Courtier::Batch::BatchView<double> &batch) override {
        for(std::size_t i = 0; i < batch.n_items; ++i) {
            const auto row = batch.parameters.subspan(i * batch.dim, batch.dim);
            batch.results[i] = std::accumulate(row.begin(), row.end(), 0.) / 2.;
        }
    }
    // NOLINTNEXTLINE(modernize-use-string-view): an override of a virtual
    [[nodiscard]] std::string name() const override {
        return "test-halves";
    }
};

} // namespace

// The entry point's name is fixed by the module scheme (common/GModuleManifest.hpp).
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest();
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest() {
    return Gem::Courtier::Batch::backendManifest<GHalvesBackend>();
}
