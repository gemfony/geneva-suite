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
 * GContainerT (common/GContainerT.hpp), outside of any optimization: a drawing that holds shapes
 * of several kinds by pointer, and a row of numbers held by value. The drawing shows what the
 * container adds to std::vector for objects of a hierarchy: a copy of the container copies the
 * shapes, an object is added as a copy of its own or shared, the elements of one kind are seen
 * through a view, and an element is cloned out. The row of numbers shows the cross-over of two
 * containers.
 */

// Standard header files go here
#include <cmath>
#include <iostream>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

// Geneva header files go here
#include "common/GCommonInterfaceT.hpp"
#include "common/GContainerT.hpp"
#include "common/GMemberReflectionT.hpp"
#include "common/GReflectiveInterfaceT.hpp"

namespace {

using Gem::Common::GCommonInterfaceT;
using Gem::Common::GReflectiveInterfaceT;
using Gem::Common::makeMember;

/** A shape with a name, the root of a small hierarchy; its area is 0 */
class GShape : public GReflectiveInterfaceT<GShape, GCommonInterfaceT<GShape>> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief The members, stated once @tparam self_type This class, as deduced @return The members */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(makeMember("name", self.name));
    }

public:
    static constexpr std::string_view class_name = "GShape";

    /** @brief The area of the shape @return 0 */
    [[nodiscard]] virtual double area() const {
        return 0.;
    }

    std::string name = "point"; ///< The name of the shape
};

/** A circle: a shape with a radius */
class GCircle : public GReflectiveInterfaceT<GCircle, GShape> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief The members, stated once @tparam self_type This class, as deduced @return The members */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(makeMember("radius", self.radius));
    }

public:
    static constexpr std::string_view class_name = "GCircle";

    /** @brief The area of the circle @return pi r^2 */
    [[nodiscard]] double area() const override {
        return std::numbers::pi * radius * radius;
    }

    double radius = 1.; ///< The radius
};

/** A drawing: the shapes it holds, each by a std::shared_ptr */
class GDrawing : public Gem::Common::GPtrContainerT<GShape> {
public:
    ~GDrawing() override = default;
};

/** A row of numbers, held by value */
class GRow : public Gem::Common::GValueContainerT<double> {
public:
    using Gem::Common::GValueContainerT<double>::GValueContainerT;
    ~GRow() override = default;
};

/**
 * @brief Writes the names and areas of the shapes of a drawing
 * @param title What the drawing is @param drawing The drawing
 */
void show(std::string_view title, GDrawing const &drawing) {
    std::cout << title << ':';
    for(auto const &shape : drawing) {
        std::cout << ' ' << shape->name << " (" << std::round(shape->area() * 100.) / 100. << ')';
    }
    std::cout << '\n';
}

/** @brief Writes the numbers of a row @param title What the row is @param row The row */
void show(std::string_view title, GRow const &row) {
    std::cout << title << ':';
    for(double const value : row) {
        std::cout << ' ' << value;
    }
    std::cout << '\n';
}

} // namespace

/******************************************************************************/
/**
 * Fills a drawing and a row of numbers and shows the functions of the container on them.
 */
int main() {
    auto const sun = std::make_shared<GCircle>();
    sun->name = "sun";
    sun->radius = 2.;

    // push_back_clone() adds a copy of its own, push_back_noclone() the object itself (shared)
    GDrawing drawing;
    drawing.push_back_noclone(sun);
    drawing.push_back_clone(sun);
    drawing.push_back(std::make_shared<GShape>());
    sun->radius = 3.; // reaches the first element of the drawing, not the second
    show("The drawing", drawing);

    // A copy of the container copies the shapes: changing it leaves the drawing as it is
    GDrawing copy = drawing;
    copy.at(1)->name = "moon";
    show("Its copy, one shape renamed", copy);
    show("The drawing again", drawing);

    // A view of the shapes of one kind (the drawing keeps them), and a clone of one of them as its own type
    std::cout << "The circles of the drawing:";
    for(auto const *circle : drawing.filteredView<GCircle>()) {
        std::cout << ' ' << circle->name << " (r = " << circle->radius << ')';
    }
    std::cout << '\n';
    std::vector<GCircle *> circles;
    drawing.attachViewTo(circles);
    std::cout << "The drawing holds " << circles.size() << " circles" << '\n';
    std::shared_ptr<GCircle> const clone = drawing.clone_at<GCircle>(1);
    clone->radius = 10.;
    std::cout << "A clone of the second circle has the radius " << clone->radius
              << ", the circle in the drawing "
              << std::static_pointer_cast<GCircle>(drawing.at(1))->radius << '\n';

    // resize_clone() fills new places with copies of one object
    drawing.resize_clone(5, std::make_shared<GShape>());
    show("The drawing with five shapes", drawing);

    // crossOver() swaps the elements of two containers from a position on
    GRow first(4, 1.);
    GRow second(4, 2.);
    first.crossOver(second, 2);
    show("A row after the cross-over", first);
    show("The other row", second);
    return 0;
}
