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

// A smart pointer in an archive points into a hierarchy that is registered for archives (its root
// names itself as gemfony_common_root_t); a pointer to another type does not compile.

#include <memory>

#include "weft/GArchivePolymorphic.hpp"
#include "weft/GBinaryArchive.hpp"

struct Shape {
#ifdef GEM_COMPILE_FAIL_CONTROL
    using gemfony_common_root_t = Shape;
#endif
    virtual ~Shape() = default;
};

struct Drawing {
    std::unique_ptr<Shape> shape;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &Gem::Weft::make_nvp("shape", shape);
    }
};

int main() {
    Gem::Weft::GBinaryOArchive archive;
    Drawing const drawing;
    archive & drawing;
}
