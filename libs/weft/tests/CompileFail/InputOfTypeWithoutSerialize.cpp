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

// Reading a class that offers no way to be serialized from an archive
// is refused at compile time, and the message names the way to make it archivable: a member
// serialize reachable through Weft::GAccess, or a free gem_archive_serialize.

#include <string>

#include "weft/GBinaryArchive.hpp"

struct Opaque {
#ifdef GEM_COMPILE_FAIL_CONTROL
    template <typename archive_type>
    void serialize(archive_type & /*ar*/, unsigned /*version*/) {
    }
#endif
};

int main() {
    std::string const data;
    Gem::Weft::GBinaryIArchive archive{data};
    Opaque opaque;
    archive & opaque;
}
