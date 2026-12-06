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
 * The module glue that turns the Mona-Lisa problem of example cuda-worker into a RUNTIME-LOADABLE
 * module carrying TWO contributions in one shared object -- the optimization individual
 * (GImageIndividual) AND its GPU marshaller (GMonaLisaGPUMarshaller). This is the GPU-problem
 * pattern of example loadable-gpu applied to a real, image-fitting problem: with both in one .so, a
 * generic optimizer program runs a runtime-loaded image problem on the device (`--consumer gpu`) or
 * cross-checks it on the CPU (`--consumer threads`, the individual's own evaluate()).
 *
 * The single-contribution author helpers (individualManifest / oaManifest / marshallerManifest) each emit a
 * one-entry manifest; a module carrying SEVERAL contributions hand-assembles the manifest from the same
 * building blocks, as shown here -- a plain array of GemContribution the loader walks by kind.
 *
 * Unlike the examples loadable-individual and loadable-gpu, the individual's archive tag is
 * registered by its OWN translation unit (GEM_REGISTER_ARCHIVABLE in GImageIndividual.cpp,
 * compiled into this same module), so this glue TU only assembles the manifest -- it must NOT export the
 * class again.
 */

// Boost headers
#include <boost/config.hpp> // BOOST_SYMBOL_EXPORT

// Standard headers
#include <memory>

// Geneva headers
#include "common/GBuildFingerprint.hpp" // GEM_BUILD_FINGERPRINT
#include "common/GModuleManifest.hpp"   // GemContribution / GemModuleManifest / version string
#include "geneva/GMarshallerModule.hpp" // GMarshallerProviderPtr, its kind
#include "geneva/genome/GIndividualFactoryT.hpp" // Gem::Geneva::Genome::GIndividualFactoryT<>
#include "geneva/genome/GIndividualModule.hpp"   // GIndividualFactoryPtr, its kind

// Example-local headers
#include "GImageIndividual.hpp"       // the problem individual + GImageIndividualFactory alias
#include "GMonaLisaGPUMarshaller.hpp" // the problem's GPU marshaller

namespace {

// GemContribution / GemModuleManifest are plain-C types at global scope (the module manifest is a
// language-agnostic ABI boundary), so they are named unqualified below.

/**
 * @brief Contribution 1 -- the individual (claim-once). The thunk hands back a heap GIndividualFactoryPtr
 * across the plain-C void* boundary; the loader moves it out and returns it for GOptimizer to
 * claim. The factory is the standard config-driven flat-individual factory on GImageIndividual.
 */
void *makeIndividual() {
    return new Gem::Geneva::GIndividualFactoryPtr(
        std::make_shared<Gem::Geneva::GImageIndividualFactory>("./config/GImageIndividual.json")
    );
}

/**
 * @brief Contribution 2 -- the GPU marshaller, registered under the "cuda" device target, reading its
 * GPU-consumer config (backend + kernel selection) from Gem::Courtier::GPU_CONSUMER_CONFIG_FILE.
 */
void *makeMarshaller() {
    return new Gem::Geneva::GMarshallerProviderPtr(
        std::make_shared<
            Gem::Geneva::GGPUMarshallerProviderT<Gem::Geneva::MonaLisa::GMonaLisaGPUMarshaller>>(
            "cuda",
            std::string(Gem::Courtier::GPU_CONSUMER_CONFIG_FILE)
        )
    );
}

// GEM_MODULE_ABI_STAMP is a positional initializer prefix, so the manifest's members cannot be
// designated.
// NOLINTBEGIN(modernize-use-designated-initializers)
//! [monalisa-manifest]
/** @brief The module manifest: two contributions in one .so, walked by kind by the loader. */
const GemContribution g_contributions[] = {
    {.kind = Gem::Geneva::INDIVIDUAL_CONTRIBUTION_KIND,
     .name_or_mnemonic = "GImageIndividual",
     .make_factory = &makeIndividual},
    {.kind = Gem::Geneva::MARSHALLER_CONTRIBUTION_KIND,
     .name_or_mnemonic = "cuda",
     .make_factory = &makeMarshaller},
};

const GemModuleManifest
    g_manifest{GEM_MODULE_ABI_STAMP, "GImageIndividual", GEM_VERSION_STRING, g_contributions, 2u};
//! [monalisa-manifest]
// NOLINTEND(modernize-use-designated-initializers)

} // anonymous namespace

// The fixed, unmangled entry point the loader resolves via dlsym.
extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest();
extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest() {
    return &g_manifest;
}
