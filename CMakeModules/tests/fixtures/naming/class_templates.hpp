// Input of test_convention_checks.py for CheckNamingConventions.py class-templates: a name ending in
// Offence is reported, every other declaration is clean.
#pragma once

#include <type_traits>

class Base {};

template <typename X>
class PlainOffence {};

template <typename X>
    requires std::is_integral_v<X>
class RequiresOffence {};

template <typename X>
    requires(sizeof(X) > 2)
class RequiresParenOffence {};

template <typename X>
class [[nodiscard]] AttributeOffence {};

template <typename X>
class GEM_EXPORT ExportOffence final : public Base {};

template <typename X, bool B = (sizeof(X) > 4)>
class GreaterInParenOffence {};

template <typename X>
class alignas(16) AlignOffence {};

template <typename X>
class PlainT {};

template <typename X>
    requires std::is_integral_v<X>
class RequiresT {};

template <typename X>
    requires(sizeof(X) > 2)
class RequiresParenT {};

template <typename X>
class [[nodiscard]] AttributeT {};

template <typename X>
class GEM_EXPORT ExportT final : public Base {};

template <typename X, bool B = (sizeof(X) > 4)>
class GreaterInParenT {};

template <typename X>
class alignas(16) AlignT {};

template <template <typename> class Wrapper>
class UsesWrapperT {};

template <typename X>
    requires std::is_integral_v<X>
void freeFunction(X) {}

template <typename X>
struct StructWithoutSuffix {};

template <>
class PlainOffence<int> {};

template <typename Y>
class Pair<Y, int> {};

class NotATemplate {};
