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

// A column of a recorded stream holds a number, a text or a point in time; a vector does not fit
// in one column, so a stream that declares one does not compile.

#include <array>
#include <string>
#include <vector>

#include "common/record/GRecorder.hpp"

using namespace Gem::Common::Record;

void declare(GRecorder &recorder) {
#ifdef GEM_COMPILE_FAIL_CONTROL
    auto const stream =
        recorder.stream<int, double>("fitness", std::array<std::string, 2>{"iteration", "best"});
#else
    auto stream = recorder.stream<int, std::vector<double>>(
        "fitness",
        std::array<std::string, 2>{"iteration", "best"}
    );
#endif
}

int main() {
}
