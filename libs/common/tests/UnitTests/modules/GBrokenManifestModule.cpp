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
 * @brief A test module with one defect in its manifest, chosen by the macro GEM_BROKEN_MANIFEST_DEFECT.
 *
 * Used by GModuleLoaderTests, which loads one build of this file per defect: a toolchain
 * fingerprint of another layout, a fingerprint of another compiler, no manifest at all, and a
 * contribution without a kind. Every other field is what a genuine module carries, so the defect
 * named is the only reason for the refusal.
 */

// Standard header files go here
#include <cstdint>

// Boost header files go here
#include <boost/config.hpp> // BOOST_SYMBOL_EXPORT

// Geneva header files go here
#include "common/GModuleManifest.hpp"

namespace {

// The defects, as the macro GEM_BROKEN_MANIFEST_DEFECT names them
constexpr int COMPAT_LAYOUT = 1;
constexpr int OTHER_COMPILER = 2;
constexpr int NO_MANIFEST = 3;
constexpr int NO_KIND = 4;

const GemContribution CONTRIBUTION{
    .kind = GEM_BROKEN_MANIFEST_DEFECT == NO_KIND ? nullptr : "test.first",
    .name_or_mnemonic = "broken",
    .make_factory = [] -> void * { return nullptr; }
};

} // anonymous namespace

// The entry point's name is fixed by the module scheme (common/GModuleManifest.hpp).
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest();
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest() {
    if(GEM_BROKEN_MANIFEST_DEFECT == NO_MANIFEST) {
        return nullptr;
    }
    static const GemModuleManifest MANIFEST = [] {
        // NOLINTNEXTLINE(modernize-use-designated-initializers): the stamp is a positional prefix
        GemModuleManifest manifest{
            GEM_MODULE_ABI_STAMP,
            "GBrokenManifestModule",
            GEM_VERSION_STRING,
            &CONTRIBUTION,
            1u
        };
        if(GEM_BROKEN_MANIFEST_DEFECT == COMPAT_LAYOUT) {
            manifest.compat.struct_version += 1u;
        }
        if(GEM_BROKEN_MANIFEST_DEFECT == OTHER_COMPILER) {
            manifest.compat.compiler_major += 1u;
        }
        return manifest;
    }();
    return &MANIFEST;
}
