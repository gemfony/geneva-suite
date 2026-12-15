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

// The biGauss adaptor changes floating-point parameters only.

#include "geneva/oa/GAdaptionConfig.hpp"

using namespace Gem::Geneva::OptimizationAlgorithms;

void configure(GAdaptionConfig &cfg) {
#ifdef GEM_COMPILE_FAIL_CONTROL
    cfg.groupDouble(0).biGauss(
        {.sigma1 = 0.1,
         .sigma_sigma1 = 0.8,
         .min_sigma1 = 1e-3,
         .max_sigma1 = 2.,
         .sigma2 = 0.1,
         .sigma_sigma2 = 0.8,
         .min_sigma2 = 1e-3,
         .max_sigma2 = 2.,
         .delta = 0.5,
         .sigma_delta = 0.8,
         .min_delta = 0.,
         .max_delta = 1.,
         .adaption_probability = 1.}
    );
#else
    cfg.groupInt32(0).biGauss(
        {.sigma1 = 0.1,
         .sigma_sigma1 = 0.8,
         .min_sigma1 = 1e-3,
         .max_sigma1 = 2.,
         .sigma2 = 0.1,
         .sigma_sigma2 = 0.8,
         .min_sigma2 = 1e-3,
         .max_sigma2 = 2.,
         .delta = 0.5,
         .sigma_delta = 0.8,
         .min_delta = 0.,
         .max_delta = 1.,
         .adaption_probability = 1.}
    );
#endif
}

int main() {
}
