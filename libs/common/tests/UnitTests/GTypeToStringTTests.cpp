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
 * @brief The tests of the readable type names (GTypeToStringT, typeName(), templateClassName())
 * that messages use.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <typeinfo>
#include <vector>

#include "common/GTemplateClassName.hpp"
#include "common/GTypeToStringT.hpp"

using namespace Gem::Common;

TEST_CASE("GTypeToStringT: specialisations return the expected names", "[common][type-to-string]") {
    CHECK(GTypeToStringT<double>::value() == "double");
    CHECK(GTypeToStringT<float>::value() == "float");
    CHECK(GTypeToStringT<std::int32_t>::value() == "int32_t");
    CHECK(GTypeToStringT<bool>::value() == "bool");
    CHECK(GTypeToStringT<std::string>::value() == "string");
}

namespace Gem::Tests {
/** @brief A type of the tests without a specialization of GTypeToStringT */
struct GUnspecialised {};
/** @brief A type of the tests with a specialization of its own */
struct GSpecialised {};
} // namespace Gem::Tests

/** @brief A user's specialization: it wins over the primary template */
template <>
struct Gem::Common::GTypeToStringT<Gem::Tests::GSpecialised> {
    /** @brief The name the user gave @return "specialised" */
    static std::string_view value() {
        return {"specialised"};
    }
};

TEST_CASE(
    "GTypeToStringT: the primary template gives the readable name of the type",
    "[common][type-to-string]"
) {
    CHECK(GTypeToStringT<Gem::Tests::GUnspecialised>::value() == "Gem::Tests::GUnspecialised");
    // Integer types other than int32_t fall through to the primary template
    CHECK(GTypeToStringT<long>::value() == typeName<long>());
    CHECK(GTypeToStringT<long>::value() == "long");
    CHECK(GTypeToStringT<int *>::value() == "int*");
    // A user's specialization still wins
    CHECK(GTypeToStringT<Gem::Tests::GSpecialised>::value() == "specialised");
}

namespace Gem::Tests {
/** @brief A type of the tests, for its readable name */
struct GNamedType {};
} // namespace Gem::Tests

TEST_CASE("typeName(): the readable name of a type", "[common][type-to-string]") {
    CHECK(typeName<int>() == "int");
    CHECK(typeName<const int &>() == "int"); // as typeid(): no reference, no const
    CHECK(typeName<Gem::Tests::GNamedType>() == "Gem::Tests::GNamedType");
    // As the standard library names it: libc++ declares it in its inline namespace std::__1
    std::string const vector_name = typeName<std::vector<int>>();
    CHECK(
        (vector_name.starts_with("std::vector<int") ||
         vector_name.starts_with("std::__1::vector<int"))
    );

    // The same name from the type's std::type_info and from the text type_info::name() gives
    CHECK(typeName(typeid(Gem::Tests::GNamedType)) == "Gem::Tests::GNamedType");
    CHECK(typeName(typeid(Gem::Tests::GNamedType).name()) == "Gem::Tests::GNamedType");
    CHECK(typeName(static_cast<const char *>(nullptr)).empty());
}

/******************************************************************************/
namespace Gem::Tests {
/** @brief A class whose class_name a template argument names */
struct GNamedArgument {
    static constexpr std::string_view class_name = "GNamedArgument";
};
/** @brief An enumeration a template argument may be of */
enum class GChoice : int {
    FIRST = 1,
    SECOND = 2
};
} /* namespace Gem::Tests */

TEST_CASE("templateClassName(): one class_name per instantiation", "[common][type-to-string]") {
    using Gem::Common::templateClassName;
    STATIC_CHECK(templateClassName<"GHighDimSphereT", 10>() == "GHighDimSphereT<10>");
    STATIC_CHECK(templateClassName<"Shifted", -305>() == "Shifted<-305>");
    STATIC_CHECK(templateClassName<"Zero", 0U>() == "Zero<0>");
    STATIC_CHECK(templateClassName<"Pair", 2, 30>() == "Pair<2, 30>");
    STATIC_CHECK(templateClassName<"Flag", true>() == "Flag<1>");
    STATIC_CHECK(
        templateClassName<"Lowest", std::numeric_limits<std::int64_t>::min()>() ==
        "Lowest<-9223372036854775808>"
    );
    STATIC_CHECK(templateClassName<"Chosen", 4, Gem::Tests::GChoice::SECOND>() == "Chosen<4, 2>");
    STATIC_CHECK(
        templateClassName<"GWrapperT", &Gem::Tests::GNamedArgument::class_name>() ==
        "GWrapperT<GNamedArgument>"
    );
}
