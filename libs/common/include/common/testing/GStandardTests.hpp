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
 * @file GStandardTests.hpp
 *
 * @brief The standard tests every reflective value type of the collection should pass, for Catch2 test
 * programs.
 *
 * A test program -- in this tree or in a project built on an installed collection -- includes this
 * header and calls `checkRoundTrips<T>()` / `checkMisuse<T>()`
 * inside a Catch2 test case (and `checkEnumNames<E>()` for an enum's name table). The tests construct, copy, clone, load, assign and (de-)serialize objects
 * of `T` and compare the results. No library includes this header: Catch2 is needed by the test program
 * that does, never by a library of the collection.
 *
 * A type that has a public member `bool modifyForTest()` is changed with it before the comparisons, so
 * that a copy, clone or round-trip that loses a member shows. If it reports that nothing was changed, the
 * test fails. A type without one must be named, with the reason, in unchangeable_for_test_v; it is
 * tested unchanged, and the round-trip blocks that need a changed object are skipped, with a notice.
 *
 * A type that has a public member `useForTest()` is used with it after each copy, clone, load,
 * assignment and round-trip, and before them where an object's state could linger (see UsableForTest),
 * so that a member outside the compared ones -- a cache -- that a copy forgot to renew shows.
 *
 * A test that writes files takes their place below the temporary directory from
 * `processScratchPath()` or `scratchPath()` of GTestSupport.hpp, which are its own for each process.
 */

#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard header files go here
#include <cmath>
#include <concepts>
#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <source_location>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

// Catch2 headers go here
#include <catch2/catch_test_macros.hpp>

// Geneva headers go here
#include "common/GCommonEnums.hpp"
#include "common/GContainerT.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/GTypeToStringT.hpp"
#include "common/testing/GTestSupport.hpp"

namespace Gem::Common::Testing {

/******************************************************************************/
/**
 * @brief Creates a new T object for the standard tests.
 *
 * A test program specializes it for a type without a public default constructor, before the
 * standard tests are instantiated for that type.
 *
 * @tparam T The type of the object to be created for testing
 * @return A newly created T object
 */
template <typename T>
std::unique_ptr<T> makeTestObject() {
    std::unique_ptr<T> p;

    try {
        p = std::make_unique<T>();
    }
    catch(const GException &) {
        // Re-throw without slicing: bare `throw;` propagates the dynamic
        // type, whereas `throw g;` would copy-construct a GException
        // and discard any derived-class state.
        throw;
    }
    catch(...) {
        throw GException(
            GErrorStreamer() << "The test object could not be created:" << '\n'
                             << describeException(std::current_exception()) << '\n'
        );
    }

    return p;
}

/******************************************************************************/
/**
 * @brief Compares two objects with the reflective interface and prints the difference when they differ.
 */
class GEqualityPrinter {
public:
    GEqualityPrinter(const GEqualityPrinter &) = delete;
    GEqualityPrinter(GEqualityPrinter &&) = delete;
    GEqualityPrinter &operator=(const GEqualityPrinter &) = delete;
    GEqualityPrinter &operator=(GEqualityPrinter &&) = delete;
    ~GEqualityPrinter() = default;

    /***************************************************************************/
    /**
     * @brief The only constructor.
     *
     * @param caller The name of the calling entity, named in the messages
     * @param limit The maximum deviation of two similar floating point values (isSimilar())
     * @param emit_messages Determines whether messages should be emitted upon error
     */
    GEqualityPrinter(std::string caller, double limit, bool emit_messages)
      : caller_(std::move(caller))
      , limit_(limit)
      , emit_messages_(emit_messages) { /* nothing */
    }

    /***************************************************************************/
    /**
     * @brief Checks for equality of two objects of one type with the reflective interface, optionally
     * emitting a message.
     *
     * @param x The first parameter to compare
     * @param y The second parameter to compare
     * @return A boolean indicating whether both parameters are equal
     */
    template <typename gem_type>
        requires Gem::Common::CommonInterface<gem_type>
    [[nodiscard]] bool isEqual(const gem_type &x, const gem_type &y) const {
        return this->meets(x, y, Gem::Common::Expectation::EQUALITY);
    }

    /***************************************************************************/
    /**
     * @brief Checks for equality of a container type with a std::vector of its value type, optionally
     * emitting a message.
     *
     * @param x The container to compare
     * @param y The std::vector used for the comparison
     * @return A boolean indicating whether both parameters are equal
     */
    template <typename gem_simplecontainer_type>
        requires std::derived_from<
            gem_simplecontainer_type,
            Gem::Common::GValueContainerT<typename gem_simplecontainer_type::value_type>>
    [[nodiscard]] bool isEqual(
        const gem_simplecontainer_type &x,
        const std::vector<typename gem_simplecontainer_type::value_type> &y
    ) const {
        return this->elementsMeet(x, y, Gem::Common::Expectation::EQUALITY);
    }

    /***************************************************************************/
    /**
     * @brief Checks for similarity of two objects of one type with the reflective interface, optionally
     * emitting a message.
     *
     * @param x The first parameter to compare
     * @param y The second parameter to compare
     * @return A boolean indicating whether both parameters are similar
     */
    template <typename gem_type>
        requires Gem::Common::CommonInterface<gem_type>
    [[nodiscard]] bool isSimilar(const gem_type &x, const gem_type &y) const {
        return this->meets(x, y, Gem::Common::Expectation::FP_SIMILARITY);
    }

    /***************************************************************************/
    /**
     * @brief Checks for similarity of a container type with a std::vector of its value type, optionally
     * emitting a message.
     *
     * @param x The container to compare
     * @param y The std::vector used for the comparison
     * @return A boolean indicating whether both parameters are similar
     */
    template <typename gem_simplecontainer_type>
        requires std::derived_from<
            gem_simplecontainer_type,
            Gem::Common::GValueContainerT<typename gem_simplecontainer_type::value_type>>
    [[nodiscard]] bool isSimilar(
        const gem_simplecontainer_type &x,
        const std::vector<typename gem_simplecontainer_type::value_type> &y
    ) const {
        return this->elementsMeet(x, y, Gem::Common::Expectation::FP_SIMILARITY);
    }

    /***************************************************************************/

private:
    /**
     * @brief Compares two objects of one type with the reflective interface under an expectation,
     * with the limit, and reports a violation
     * @param x The first object
     * @param y The second object
     * @param e The expectation
     * @return Whether the expectation was met
     */
    template <typename gem_type>
    [[nodiscard]] bool
    meets(gem_type const &x, gem_type const &y, Gem::Common::Expectation e) const {
        try {
            x.compare(y, e, limit_);
            return true;
        }
        catch(GExpectationViolation &g) {
            this->report(g);
            return false;
        }
    }

    /**
     * @brief Compares the elements of a container with a std::vector under an expectation, with the
     * limit, and reports a violation
     * @param x The container
     * @param y The std::vector
     * @param e The expectation
     * @return Whether the expectation was met
     */
    template <typename container_type>
    [[nodiscard]] bool elementsMeet(
        container_type const &x,
        std::vector<typename container_type::value_type> const &y,
        Gem::Common::Expectation e
    ) const {
        try {
            std::vector<typename container_type::value_type> const x_values(x.begin(), x.end());
            Gem::Common::compare(x_values, y, "container", "vector", e, limit_);
            return true;
        }
        catch(GExpectationViolation &g) {
            this->report(g);
            return false;
        }
    }

    /**
     * @brief Prints a violated expectation, if messages were asked for
     * @param g The violated expectation
     */
    void report(GExpectationViolation const &g) const {
        if(emit_messages_) {
            std::cout << "\n=========================================\n"
                      << caller_ << ":\n"
                      << g << "\n=========================================\n";
        }
    }

    std::string caller_; ///< Holds the name of the calling entity, named in the messages
    double limit_;       ///< The maximum deviation of two similar floating point values
    bool
        emit_messages_; ///< Specifies whether messages should be emitted if expectations were not met
};

/******************************************************************************/
/**
 * @brief A type whose objects the standard tests can change: it has a public member
 * `bool modifyForTest()`.
 *
 * The member is an ordinary, non-virtual function of the class, always compiled. It changes the object
 * with the class's own means and returns whether it changed something. A class that adds members to a
 * base with such a function declares its own, calls the base's and changes its own members.
 */
template <typename T>
concept ModifiableForTest = requires(T &t) {
    { t.modifyForTest() } -> std::same_as<bool>;
};

/******************************************************************************/
/**
 * @brief Why a type has no `modifyForTest()`: empty unless a test program says so. The standard tests
 * fail for such a type without a reason, so that a class does not lose its round-trip test unnoticed.
 * A type without data to change is exempted by a specialization before its tests are instantiated:
 *
 * @code
 * template <>
 * inline constexpr std::string_view Gem::Common::Testing::unchangeable_for_test_v<MyType> =
 *     "has no members";
 * @endcode
 */
template <typename T>
inline constexpr std::string_view unchangeable_for_test_v{};

/******************************************************************************/
/**
 * @brief Checks that a type can be changed for the standard tests, or is exempted with a reason
 * (unchangeable_for_test_v), and that its `modifyForTest()` reports a change.
 */
template <typename T>
void checkChangeForTest() {
    if constexpr(ModifiableForTest<T>) {
        std::unique_ptr<T> const t_ptr = makeTestObject<T>();
        REQUIRE(t_ptr);
        bool const changed_by_modify_for_test = t_ptr->modifyForTest();
        CHECK(changed_by_modify_for_test);
    }
    else {
        INFO("The type has no modifyForTest() and no reason in unchangeable_for_test_v");
        CHECK_FALSE(unchangeable_for_test_v<T>.empty());
    }
}

/******************************************************************************/
/**
 * @brief Changes an object for the standard tests, if its type allows it.
 *
 * @param t The object to change
 * @return Whether the object was changed (always false for a type without `modifyForTest()`)
 */
template <typename T>
bool modifyForTestIfAvailable(T &t) {
    if constexpr(ModifiableForTest<T>) {
        return t.modifyForTest();
    }
    else {
        return false;
    }
}

/******************************************************************************/
/**
 * @brief A type whose objects the standard tests can use: it has a public member `useForTest()` whose
 * result can be compared with ==.
 *
 * The function does with the object what a user of the type does -- a factory produces, a cache is read
 * -- and returns what came out. A copy or a loaded object must give what its original gives. A member
 * kept outside the compared and serialized ones (a parse cache, an admission bar) that a copy, a load or
 * a deserialization forgot to renew shows here, although the two objects compare equal.
 */
template <typename T>
concept UsableForTest = requires(T &t) {
    { t.useForTest() } -> std::equality_comparable;
};

/**
 * @brief Uses an object for the standard tests, if its type allows it, so that state derived from its
 * members (a cache) exists before it is overwritten by a load or an assignment.
 *
 * @param t The object to use
 */
template <typename T>
void useForTestIfAvailable(T &t) {
    if constexpr(UsableForTest<T>) {
        static_cast<void>(t.useForTest());
    }
}

/**
 * @brief Tells whether a copy and its original give the same result when they are used.
 *
 * @param copy The copy (a clone, a loaded, an assigned or a restored object)
 * @param original The object it was made from
 * @return Whether both give the same result (always true for a type without `useForTest()`)
 */
template <typename T>
[[nodiscard]] bool usesAgree(T &copy, T &original) {
    if constexpr(UsableForTest<T>) {
        return copy.useForTest() == original.useForTest();
    }
    else {
        return true;
    }
}

/******************************************************************************/
/**
 * @brief The category root of a tested type T.
 *
 * There is no single common base to name: each category of types has its own root (in a user such
 * as Geneva, the genomes bottom out at GGenome). The root
 * is the type parameter of the Gem::Common::GCommonInterfaceT<Root> base, which is exactly the
 * element_type of the std::unique_ptr returned by the public (inherited) clone() method.
 */
template <typename T>
using category_root_t = decltype(std::declval<const T &>().clone())::element_type;

/******************************************************************************/
/**
 * @brief The steps of the standard tests, one function each. A test program calls
 * checkRoundTrips() / checkMisuse() below; the steps are
 * public so that a program can run one of them on its own.
 */

/**
 * @brief Creates an object for the standard tests, changes it and uses it, if its type allows it.
 * @return The (changed) object
 */
template <typename T>
std::unique_ptr<T> makeChangedForTest() {
    std::unique_ptr<T> t_ptr;
    REQUIRE_NOTHROW(t_ptr = makeTestObject<T>());
    REQUIRE(t_ptr);
    REQUIRE_NOTHROW(modifyForTestIfAvailable(*t_ptr));
    REQUIRE_NOTHROW(useForTestIfAvailable(*t_ptr));
    return t_ptr;
}

/**
 * @brief Creates an object that a load, an assignment or a deserialization will overwrite, and uses
 * it first, if its type allows it, so that state it derived from its old members exists.
 * @return The (used) object
 */
template <typename T>
std::unique_ptr<T> makeUsedTarget() {
    std::unique_ptr<T> t_ptr;
    REQUIRE_NOTHROW(t_ptr = makeTestObject<T>());
    REQUIRE(t_ptr);
    REQUIRE_NOTHROW(useForTestIfAvailable(*t_ptr));
    return t_ptr;
}

/**
 * @brief Checks that a copy has its original's type, and equals it. The type
 * is checked first: a clone sliced to a base compares equal through the base's compare_().
 * @param gep The comparator
 * @param copy The copy (a clone, a loaded or an assigned object)
 * @param original The object it was made from
 */
template <typename root_type>
void checkCopyOf(GEqualityPrinter const &gep, root_type const &copy, root_type const &original) {
    CHECK(typeid(copy) == typeid(original));
    CHECK(gep.isEqual(copy, original));
    CHECK(gep.isSimilar(copy, original));
}

/** @brief Copy construction gives an equal object. @param gep The comparator */
template <typename T>
void testCopyConstruction(GEqualityPrinter const &gep) {
    std::unique_ptr<T> const original = makeChangedForTest<T>();
    std::unique_ptr<T> copy;
    REQUIRE_NOTHROW(copy = std::make_unique<T>(*original));
    checkCopyOf(gep, *copy, *original);
    CHECK(usesAgree(*copy, *original));
}

/**
 * @brief Cloning through the category root gives an equal object. The change runs through T before
 * the upcast: modifyForTest() is not virtual, so only T's own function changes T's own members.
 * @param gep The comparator
 */
template <typename T>
void testCloneToCategoryRoot(GEqualityPrinter const &gep) {
    std::unique_ptr<category_root_t<T>> const original = makeChangedForTest<T>();
    std::unique_ptr<category_root_t<T>> clone;
    REQUIRE_NOTHROW(clone = original->clone());
    checkCopyOf(gep, *clone, *original);
    CHECK(usesAgree(dynamic_cast<T &>(*clone), dynamic_cast<T &>(*original)));
}

/** @brief Cloning to T gives an equal object. @param gep The comparator */
template <typename T>
void testCloneToTarget(GEqualityPrinter const &gep) {
    std::unique_ptr<T> const original = makeChangedForTest<T>();
    std::unique_ptr<T> clone;
    REQUIRE_NOTHROW(clone = original->template clone<T>());
    checkCopyOf(gep, *clone, *original);
    CHECK(usesAgree(*clone, *original));
}

/** @brief Loading gives an equal object. @param gep The comparator */
template <typename T>
void testLoad(GEqualityPrinter const &gep) {
    std::unique_ptr<T> const original = makeChangedForTest<T>();
    std::unique_ptr<T> const loaded = makeUsedTarget<T>();
    REQUIRE_NOTHROW(loaded->load(*original));
    checkCopyOf(gep, *loaded, *original);
    CHECK(usesAgree(*loaded, *original));
}

/**
 * @brief Copy assignment gives an equal object. A copy assignment written by hand restates the member
 * list beside localMembers_(); comparing the assigned object with its source catches a member the
 * assignment forgot. A type without a copy assignment has nothing here to drift.
 * @param gep The comparator
 */
template <typename T>
void testCopyAssignment(GEqualityPrinter const &gep) {
    if constexpr(std::is_copy_assignable_v<T>) {
        std::unique_ptr<T> const original = makeChangedForTest<T>();
        std::unique_ptr<T> const assigned = makeUsedTarget<T>();
        REQUIRE_NOTHROW(*assigned = *original);
        checkCopyOf(gep, *assigned, *original);
        CHECK(usesAgree(*assigned, *original));
    }
}

/**
 * @brief Prints why a round-trip was not run.
 * @param way "Internal" (the object's own functions) or "External" (the Gem::Common helpers)
 * @param mode The serialization mode
 */
template <typename T>
void reportSkippedRoundTrip(std::string const &way, Gem::Common::SerializationMode mode) {
    std::cout << way << " (de-)serialization test for object with name "
              << Gem::Common::typeName<T>() << " not run because the object could not be changed ("
              << unchangeable_for_test_v<T> << ") / mode " << Gem::Common::enumName(mode) << '\n';
}

/**
 * @brief A changed object survives a round-trip through its own toString() / fromString(). It needs a
 * changed object: an unchanged one equals a fresh one, so a round-trip that loses everything would pass.
 * @param gep The comparator
 * @param mode The serialization mode
 */
template <typename T>
void testOwnRoundTrip(GEqualityPrinter const &gep, Gem::Common::SerializationMode mode) {
    std::unique_ptr<T> const original = makeTestObject<T>();
    REQUIRE(original);
    std::unique_ptr<T> const restored = makeUsedTarget<T>();

    if(not modifyForTestIfAvailable(*original)) {
        reportSkippedRoundTrip<T>("Internal", mode);
        return;
    }
    CHECK(not gep.isEqual(*original, *restored));
    REQUIRE_NOTHROW(restored->fromString(original->toString(mode), mode));
    CHECK(gep.isSimilar(*original, *restored));
    CHECK(usesAgree(*restored, *original));
}

/**
 * @brief A changed object survives a round-trip through the Gem::Common serialization helpers.
 * @param gep The comparator
 * @param mode The serialization mode
 */
template <typename T>
void testHelperRoundTrip(GEqualityPrinter const &gep, Gem::Common::SerializationMode mode) {
    std::unique_ptr<T> const original = makeTestObject<T>();
    REQUIRE(original);
    std::unique_ptr<T> const fresh = makeTestObject<T>();
    REQUIRE(fresh);

    if(not modifyForTestIfAvailable(*original)) {
        reportSkippedRoundTrip<T>("External", mode);
        return;
    }
    CHECK(not gep.isEqual(*original, *fresh));
    std::string const serialized_object = Gem::Common::objectToString(*original, mode);
    std::unique_ptr<T> const restored = Gem::Common::objectFromString<T>(serialized_object, mode);
    REQUIRE(restored);
    CHECK(gep.isSimilar(*original, *restored));
    CHECK(usesAgree(*restored, *original));
}

/******************************************************************************/
/**
 * @brief The standard tests that every reflective value type should pass.
 *
 * Construction, copy construction, cloning (to the category root and to T), loading, copy
 * assignment and (de-)serialization round-trips in both modes (BINARY, JSON), through the
 * object's own functions and through the Gem::Common helpers. The type can be changed for the tests
 * or is exempted with a reason (see checkChangeForTest()). After each step the copy is used and must give what
 * its original gives, where the type allows it (see UsableForTest).
 *
 * @tparam T The tested type
 */
template <typename T>
void checkRoundTrips() {
    // The test cases are generated from type lists and named by index; name the type in every failure.
    INFO("Tested type: " << Gem::Common::typeName<T>());
    GEqualityPrinter const gep("checkRoundTrips", 1e-7, Gem::Common::CE_WITH_MESSAGES);

    checkChangeForTest<T>();
    testCopyConstruction<T>(gep);
    testCloneToCategoryRoot<T>(gep);
    testCloneToTarget<T>(gep);
    testLoad<T>(gep);
    testCopyAssignment<T>(gep);

    for(auto const mode :
        {Gem::Common::SerializationMode::BINARY, Gem::Common::SerializationMode::JSON}) {
        testOwnRoundTrip<T>(gep, mode);
        testHelperRoundTrip<T>(gep, mode);
    }
}

/******************************************************************************/
/**
 * @brief The standard tests that should lead to a failure for every reflective value type. Most
 * notably, loading an object from itself throws.
 *
 * @tparam T The tested type
 */
template <typename T>
void checkMisuse() {
    INFO("Tested type: " << Gem::Common::typeName<T>());

    std::unique_ptr<T> const t_ptr = makeTestObject<T>();
    REQUIRE(t_ptr);
    CHECK_THROWS_AS(t_ptr->load(*t_ptr), GException);
}

/******************************************************************************/
/**
 * @brief Checks that an enum's name table (its gem_enum_names(), see common/GCommonEnums.hpp) holds exactly the expected
 * names: as many entries, each value printing as its name and each name leading back to its value.
 * Names are quoted by files, scripts and manuals, so a test pins every one with this check.
 *
 * @tparam enum_type The enum
 * @param expected Every value of the enum with its expected name
 */
template <typename enum_type>
void checkEnumNames(std::initializer_list<std::pair<enum_type, std::string_view>> expected) {
    INFO("Tested enum: " << Gem::Common::typeName<enum_type>());
    REQUIRE(Gem::Common::Detail::enum_names_v<enum_type>.size() == expected.size());
    for(auto const &[value, name] : expected) {
        CHECK(Gem::Common::enumName(value) == name);
        CHECK(Gem::Common::enumFromName<enum_type>(name) == value);
    }
}

/******************************************************************************/
/**
 * @brief The spelling of an enumerator in the source, as the compiler gives it: "SQUARE" for
 * Shape::SQUARE; empty for a value that is none of the enum's enumerators
 * @tparam VALUE The value of the enum
 * @return The spelling, without the enum's name
 */
template <auto VALUE>
    requires std::is_enum_v<decltype(VALUE)>
consteval std::string_view enumeratorSpelling() {
    // "... [VALUE = Ns::Shape::SQUARE]" (clang), "... [with auto VALUE = Ns::Shape::SQUARE; ...]"
    // (gcc); a value without an enumerator is shown as "(Ns::Shape)7"
    std::string_view text = std::source_location::current().function_name();
    text.remove_prefix(text.find("VALUE = ") + std::string_view("VALUE = ").size());
    text = text.substr(0, text.find_first_of(";]"));
    if(text.starts_with('(')) {
        return {};
    }
    return text.substr(text.rfind(':') + 1);
}

/**
 * @brief Checks an enum's name table against the enum itself: each entry has the spelling of its
 * enumerator, and no enumerator is missing among the values up to 255 (where nearly all enums lie).
 * It needs no list of the names; an enum whose names are other words than its enumerators is
 * pinned with checkEnumNames().
 *
 * @tparam enum_type The enum
 */
template <typename enum_type>
void checkEnumNamesAreSpellings() {
    INFO("Tested enum: " << Gem::Common::typeName<enum_type>());
    static constexpr auto NAMES = Gem::Common::Detail::enum_names_v<enum_type>;
    [&]<std::size_t... ENTRIES>(std::index_sequence<ENTRIES...>) {
        (
            [&] {
                CHECK(NAMES[ENTRIES].second == enumeratorSpelling<NAMES[ENTRIES].first>());
                CHECK(
                    Gem::Common::enumFromName<enum_type>(NAMES[ENTRIES].second) ==
                    NAMES[ENTRIES].first
                );
            }(),
            ...);
    }(std::make_index_sequence<NAMES.size()>{});
    [&]<std::size_t... VALUES>(std::index_sequence<VALUES...>) {
        (
            [&] {
                constexpr std::string_view SPELLING =
                    enumeratorSpelling<static_cast<enum_type>(VALUES)>();
                if constexpr(not SPELLING.empty()) {
                    CHECK(Gem::Common::enumName(static_cast<enum_type>(VALUES)) == SPELLING);
                }
            }(),
            ...);
    }(std::make_index_sequence<256>{});
}

/******************************************************************************/

} /* namespace Gem::Common::Testing */

/******************************************************************************/
