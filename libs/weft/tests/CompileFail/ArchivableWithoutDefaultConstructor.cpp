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

// A class registered for archives needs a default constructor: a load constructs it before it
// reads its members. A class without one is refused at compile time with a message that says so,
// not at link time.

#include "weft/GArchivePolymorphic.hpp"

struct Shape {
    using gemfony_common_root_t = Shape;
    virtual ~Shape() = default;

    template <typename archive_type>
    void serialize(archive_type & /*ar*/, unsigned /*version*/) {
    }
};

struct Circle : Shape {
#ifdef GEM_COMPILE_FAIL_CONTROL
    Circle() = default;
#endif
    explicit Circle(double r)
      : radius(r) {
    }

    double radius = 1.;

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &Gem::Weft::make_nvp("radius", radius);
    }
};

GEM_REGISTER_ARCHIVABLE(Circle)

int main() {
    Circle const circle{2.};
    static_cast<void>(circle);
}
