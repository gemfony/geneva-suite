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

// A graph is projected onto one of its own axes: projectZ() of a two-dimensional graph does not
// compile.

#include "dietrich/plotting/GGraphPlots.hpp"
#include "dietrich/plotting/GHistogramPlots.hpp"

using namespace Gem::Dietrich;

int main() {
    GGraph2D graph;
    graph.add(1., 2.);
#ifdef GEM_COMPILE_FAIL_CONTROL
    auto const projection = graph.projectY(10, {});
#else
    auto const projection = graph.projectZ(10, {});
#endif
}
