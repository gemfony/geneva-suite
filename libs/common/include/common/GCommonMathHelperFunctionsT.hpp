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

#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard headers go here
#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <limits>
#include <ostream>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GTypeTraitsT.hpp"

namespace Gem::Common {

/******************************************************************************/
/**
 * The rules shared by the three range checks below -- checkRangeCompliance(), checkValueRange()
 * and enforceRangeConstraint() -- stated once.
 */
namespace Detail {

/**
 * @brief The prefix of a range message naming the caller: "[caller] ", or nothing for "".
 *
 * The prefix is written only when it is streamed into a message, so a range check that passes
 * builds no string: the range checks run per value on hot paths (the adaption of every
 * individual), where a string built per call would cost a heap allocation each time.
 */
struct GRangeCaller {
    std::string_view caller; ///< The name of the calling context ("": none)

    /** @brief Writes the prefix @param os The stream @param prefix The prefix @return os */
    friend std::ostream &operator<<(std::ostream &os, GRangeCaller const &prefix) {
        if(not prefix.caller.empty()) {
            os << '[' << prefix.caller << "] ";
        }
        return os;
    }
};

/**
 * @brief Checks whether a value lies in a range; the one body of the range checks.
 *
 * The boundaries must be ordered, lower <= upper; a NaN boundary orders with nothing and is
 * refused as well. A value lies in the range if it is above lower (or equal to it, unless the lower
 * boundary is open) and below upper (or equal to it, unless the upper boundary is open). NaN lies in
 * no range: every comparison with it is false. Infinities are ordinary values.
 *
 * @tparam num_type The arithmetic type of the value and boundaries
 * @param val The value to be checked
 * @param lower The lower boundary
 * @param upper The upper boundary
 * @param lower_open If true, the lower boundary itself lies outside of the range
 * @param upper_open If true, the upper boundary itself lies outside of the range
 * @param caller The name of the calling context, for the error message ("": none)
 * @return true if val lies in the range
 * @throw GException if lower <= upper does not hold
 */
template <Arithmetic num_type>
bool inRange(
    num_type val,
    num_type lower,
    num_type upper,
    bool lower_open,
    bool upper_open,
    std::string_view caller
) {
    checkThat(
        lower <= upper,
        GRangeCaller{caller},
        "Lower boundary > upper boundary: ",
        lower,
        " / ",
        upper
    );
    const bool above_lower = lower_open ? val > lower : val >= lower;
    const bool below_upper = upper_open ? val < upper : val <= upper;
    return above_lower && below_upper;
}

} /* namespace Detail */

/******************************************************************************/
/**
 * @brief Enforces a value inside of a given range (both boundaries inclusive).
 *
 * Note that the value of @p val may change: if it falls outside [lower, upper]
 * it is clamped to the nearest boundary. A NaN has no nearest boundary and is refused.
 *
 * @tparam fp_type The floating point type of the value and boundaries
 * @param val The value to be constrained; modified in place if out of range
 * @param lower The lower (inclusive) boundary of the allowed range
 * @param upper The upper (inclusive) boundary of the allowed range
 * @param caller Optional name of the calling context, used in log/error messages ("" suppresses the prefix)
 * @param verbose If true, emits a warning whenever the value is clamped
 * @return The (possibly clamped) value
 * @throw GException if val is NaN or lower <= upper does not hold
 */
template <std::floating_point fp_type>
fp_type enforceRangeConstraint(
    fp_type &val,
    const fp_type &lower,
    const fp_type &upper,
    std::string_view caller = {},
    bool verbose = false
) {
    if(Detail::inRange(val, lower, upper, false, false, caller)) {
        return val;
    }

    checkThat(not std::isnan(val), Detail::GRangeCaller{caller}, "value NaN lies in no range");
    const bool below = val < lower;
    const fp_type bound = below ? lower : upper;
    if(verbose) {
        GEM_LOGGER << Detail::GRangeCaller{caller} << "value " << val
                   << (below ? " < lower boundary " : " > upper boundary ") << bound << '\n'
                   << "Will be adapted to " << bound << '\n'
                   << GEM_WARNING;
    }
    val = bound;
    return val;
}

/******************************************************************************/
/**
 * @brief Checks that a given value is inside of a given set of boundaries (both inclusive).
 *
 * NaN lies in no range.
 *
 * @tparam num_type The arithmetic type of the value and boundaries
 * @param val The value to be checked
 * @param lower The lower (inclusive) boundary of the allowed range
 * @param upper The upper (inclusive) boundary of the allowed range
 * @param caller Optional name of the calling context, used in error messages ("" suppresses the prefix)
 * @return true if lower <= val <= upper, false otherwise
 * @throw GException if lower <= upper does not hold
 */
template <Arithmetic num_type>
bool checkRangeCompliance(
    const num_type &val,
    const num_type &lower,
    const num_type &upper,
    std::string_view caller = {}
) {
    return Detail::inRange(val, lower, upper, false, false, caller);
}

/******************************************************************************/
/**
 * @brief Retrieves the worst known value for a given floating point type.
 *
 * @tparam fp_type The floating point type whose worst-case value is requested
 * @param max_mode If true, higher values are better (worst = lowest()); if false, lower is better (worst = max())
 * @return The worst representable value of fp_type for the given optimization direction
 */
template <std::floating_point fp_type>
fp_type getWorstCase(bool max_mode) {
    return (
        max_mode ? std::numeric_limits<fp_type>::lowest() : std::numeric_limits<fp_type>::max()
    );
}

/******************************************************************************/
/**
 * @brief Retrieves the best known value for a given floating point type.
 *
 * @tparam fp_type The floating point type whose best-case value is requested
 * @param max_mode If true, higher values are better (best = max()); if false, lower is better (best = lowest())
 * @return The best representable value of fp_type for the given optimization direction
 */
template <std::floating_point fp_type>
fp_type getBestCase(bool max_mode) {
    return (
        max_mode ? std::numeric_limits<fp_type>::max() : std::numeric_limits<fp_type>::lowest()
    );
}

/******************************************************************************/
/**
 * @brief Retrieves the worst known value for a given floating point type.
 *
 * @tparam fp_type The floating point type whose worst-case value is requested
 * @param sort_order The optimization direction; HIGHER_IS_BETTER -> worst = lowest(), otherwise worst = max()
 * @return The worst representable value of fp_type for the given sort order
 */
template <std::floating_point fp_type>
fp_type getWorstCase(Gem::Common::SortOrder sort_order) {
    return (
        sort_order == Gem::Common::SortOrder::HIGHER_IS_BETTER
            ? std::numeric_limits<fp_type>::lowest()
            : std::numeric_limits<fp_type>::max()
    );
}

/******************************************************************************/
/**
 * @brief Retrieves the best known value for a given floating point type.
 *
 * @tparam fp_type The floating point type whose best-case value is requested
 * @param sort_order The optimization direction; HIGHER_IS_BETTER -> best = max(), otherwise best = lowest()
 * @return The best representable value of fp_type for the given sort order
 */
template <std::floating_point fp_type>
fp_type getBestCase(Gem::Common::SortOrder sort_order) {
    return (
        sort_order == Gem::Common::SortOrder::HIGHER_IS_BETTER
            ? std::numeric_limits<fp_type>::max()
            : std::numeric_limits<fp_type>::lowest()
    );
}

/******************************************************************************/
/**
 * @brief Checks whether a value is strictly better than another under a sort order.
 *
 * The one definition of the order of fitness values: NaN is worse than every number, and two NaN are
 * equal (neither is better than the other), so the relation is a strict weak order for all doubles and
 * can drive a sort. isStrictlyWorse(), isBetterOrEqual() and isWorseOrEqual() are defined from it, so
 * that isBetterOrEqual(x, y) is exactly not isStrictlyBetter(y, x), NaN included.
 *
 * @param x The value tested for being the better one
 * @param y The value it is compared against
 * @param sort_order LOWER_IS_BETTER: the smaller number is better; HIGHER_IS_BETTER: the larger one
 * @return true if x is strictly better than y under sort_order
 */
inline bool isStrictlyBetter(double x, double y, Gem::Common::SortOrder sort_order) {
    if(std::isnan(x)) {
        return false;
    }
    if(std::isnan(y)) {
        return true;
    }
    return sort_order == Gem::Common::SortOrder::HIGHER_IS_BETTER ? x > y : x < y;
}

/** @brief true if x is strictly worse than y under sort_order: isStrictlyBetter(y, x, sort_order) */
inline bool isStrictlyWorse(double x, double y, Gem::Common::SortOrder sort_order) {
    return isStrictlyBetter(y, x, sort_order);
}

/** @brief true if x is better than or equal to y under sort_order: not isStrictlyBetter(y, x) */
inline bool isBetterOrEqual(double x, double y, Gem::Common::SortOrder sort_order) {
    return not isStrictlyBetter(y, x, sort_order);
}

/** @brief true if x is worse than or equal to y under sort_order: not isStrictlyBetter(x, y) */
inline bool isWorseOrEqual(double x, double y, Gem::Common::SortOrder sort_order) {
    return not isStrictlyBetter(x, y, sort_order);
}

/******************************************************************************/
/**
 * @brief The comparator of a sort in ascending order with NaN last: isStrictlyBetter() under
 * LOWER_IS_BETTER, a strict weak order for all doubles (std::ranges::less is none once a NaN is among
 * the values). On minimisation values, such as Geneva's min-only fitness, it sorts best first.
 */
inline constexpr auto ASCENDING_NAN_LAST = [](double x, double y) static {
    return isStrictlyBetter(x, y, Gem::Common::SortOrder::LOWER_IS_BETTER);
};

/******************************************************************************/
/**
 * @brief Named convenience constants for the boundary-openness and warning flags of checkValueRange().
 */
inline constexpr bool FP_LOWER_CLOSED = false;
inline constexpr bool FP_LOWER_OPEN = true;
inline constexpr bool FP_UPPER_CLOSED = false;
inline constexpr bool FP_UPPER_OPEN = true;
inline constexpr bool FP_NO_WARNING = false;

/**
 * @brief Checks that a value is contained in a given range, warning or throwing otherwise.
 *
 * NaN lies in no range and is refused also when only a warning is asked for: it is never returned
 * as a valid value.
 *
 * @tparam num_type The arithmetic type of the value and boundaries
 * @param val The value to be checked for containment
 * @param min The lower boundary (included unless lower_open)
 * @param max The upper boundary (included unless upper_open)
 * @param lower_open If true the lower boundary is exclusive (val must be strictly greater); default closed
 * @param upper_open If true the upper boundary is exclusive (val must be strictly smaller); default closed
 * @param warn_only If true, an out-of-range value only triggers a warning; otherwise it throws
 * @param var_name Optional variable name to include in the warning/error message
 * @return The value being checked (unchanged)
 * @throw GException if val lies outside of the range (and warn_only is false, or val is NaN), or
 *        if min <= max does not hold
 */
template <Arithmetic num_type>
num_type checkValueRange(
    num_type val,
    num_type min,
    num_type max,
    bool lower_open = false,
    bool upper_open = false,
    bool warn_only = false,
    std::string_view var_name = {}
) {
    if(Detail::inRange(val, min, max, lower_open, upper_open, var_name)) {
        return val;
    }

    std::ostringstream range;
    range << min << (lower_open ? " (open) - " : " (closed) - ") << max
          << (upper_open ? " (open)" : " (closed)");
    const std::string name =
        var_name.empty() ? std::string() : std::string(" of variable ").append(var_name);

    checkThat(
        warn_only && not std::isnan(val),
        "Value ",
        val,
        name,
        " outside of allowed range\n",
        range.str()
    );
    GEM_LOGGER << "Value " << val << name << " outside of recommended range\n"
               << range.str() << '\n'
               << GEM_WARNING;
    return val;
}

/******************************************************************************/
/**
 * @brief Finds the minimum and maximum component in a vector of undefined types.
 *
 * This function requires that x_type can be compared using the usual operators. The one element
 * of a vector of size 1 is both its minimum and its maximum.
 *
 * @tparam x_type The element type of the vector (must be comparable)
 * @param ext_dat The vector holding the data, for which extreme values should be calculated
 * @return A std::tuple {min, max} holding the extreme values
 * @throws GException if the vector is empty
 */
template <typename x_type>
auto getMinMax(const std::vector<x_type> &ext_dat) {
    checkThat(not ext_dat.empty(), "Got an empty vector: it has no minimum and maximum");

    auto [smallest, largest] = std::ranges::minmax(ext_dat);
    return std::tuple<x_type, x_type>{smallest, largest};
}

/******************************************************************************/
/**
 * @brief Find the per-component minimum and maximum in a vector of tuples of undefined types.
 *
 * One variadic implementation serves every tuple arity. Each component type must be comparable
 * with the usual operators; every pair is seeded from the first entry and updated with a plain
 * `<`/`>` comparison, so a NaN after the first entry changes nothing. The one entry of a vector of
 * size 1 holds both the minima and the maxima.
 *
 * @tparam tuple_element_type The tuple's component types (any arity >= 1)
 * @param ext_dat The vector holding the data, for which extreme values should be calculated
 * @return A std::tuple {min_0, max_0, min_1, max_1, ...} holding the per-component extreme values
 * @throws GException if the vector is empty
 */
template <typename... tuple_element_type>
auto getMinMax(const std::vector<std::tuple<tuple_element_type...>> &ext_dat) {
    checkThat(not ext_dat.empty(), "Got an empty vector: it has no minimum and maximum");

    // Seed every {min, max} pair from the first entry: {min_0, max_0, min_1, max_1, ...}
    auto result = [&]<std::size_t... INDICES>(std::index_sequence<INDICES...>) {
        return std::tuple_cat([&] {
            const auto &v = std::get<INDICES>(ext_dat.at(0));
            return std::tuple<tuple_element_type, tuple_element_type>{v, v};
        }()...);
    }(std::index_sequence_for<tuple_element_type...>{});

    for(std::size_t i = 1; i < ext_dat.size(); i++) {
        [&]<std::size_t... INDICES>(std::index_sequence<INDICES...>) {
            (
                [&] {
                    const auto &v = std::get<INDICES>(ext_dat.at(i));
                    auto &mn = std::get<2 * INDICES>(result);
                    auto &mx = std::get<2 * INDICES + 1>(result);
                    if(v < mn) {
                        mn = v;
                    }
                    if(v > mx) {
                        mx = v;
                    }
                }(),
                ...);
        }(std::index_sequence_for<tuple_element_type...>{});
    }

    return result;
}

/******************************************************************************/
/**
 * @brief Calculates the mean value from a std::vector of (floating point) values.
 *
 * Floats are added up in double: a float sum stops growing once a value is below its last digit. The sum
 * of values near the largest double, such as worst-case fitnesses, is infinite.
 *
 * @tparam T The element type; must support addition and division by a scalar
 * @param par_vec The vector of values for which the mean should be calculated (must be non-empty)
 * @return The arithmetic mean of the values stored in par_vec
 */
template <typename T>
T mean(const std::vector<T> &par_vec) {
    checkThat(not par_vec.empty(), "par_vec has size 0");

    using sum_type = std::conditional_t<std::is_same_v<T, float>, double, T>;
    auto sum = sum_type(0);
    for(const auto &v : par_vec) {
        sum += v;
    }
    return static_cast<T>(sum / static_cast<sum_type>(par_vec.size()));
}

/******************************************************************************/
/**
 * @brief Calculates the mean and standard deviation for a std::vector of (floating point) values.
 *
 * Uses the sample standard deviation (division by n-1). For a single-element vector the
 * standard deviation is reported as 0.
 *
 * @tparam T The element type; must support the usual arithmetic operators and std::sqrt
 * @param par_vec The vector of values for which the standard deviation should be calculated
 * @return A std::tuple {mean, sigma} holding the mean value and the standard deviation of par_vec
 */
template <typename T>
auto standardDeviation(const std::vector<T> &par_vec) {
    // mean() throws if par_vec is empty
    T mean_value = mean(par_vec);
    using sum_type = std::conditional_t<std::is_same_v<T, float>, double, T>; // see mean()
    auto sum = sum_type(0);

    // It is easy if the size is 1
    if(par_vec.size() == 1) {
        return std::tuple<T, T>{par_vec.at(0), T(0)};
    }

    for(const auto &v : par_vec) {
        const auto d = static_cast<sum_type>(v) - static_cast<sum_type>(mean_value);
        sum += d * d;
    }
    const auto sigma = static_cast<T>(std::sqrt(sum / static_cast<sum_type>(par_vec.size() - 1)));

    return std::tuple<T, T>{mean_value, sigma};
}

/******************************************************************************/
/**
 * @brief Compile-time integer power: B^E.
 *
 * @tparam B The base of the power
 * @tparam E The exponent of the power
 * @return The value of B raised to the power E, computed at compile time
 */
template <std::size_t B, std::size_t E>
constexpr std::size_t powSmallPosInt() {
    std::size_t result = 1uz;
    for(std::size_t i = 0; i < E; ++i) {
        result *= B;
    }
    return result;
}

/******************************************************************************/
/**
 * @brief Subtracts the second vector from the first, element by element, in place.
 *
 * Note that we assume here that T understands operator- . After this function has been
 * called, @p a will have changed. A size mismatch throws.
 *
 * @tparam T The element type; must support binary subtraction
 * @param a The vector from whose elements numbers will be subtracted (modified in place)
 * @param b The vector whose elements will be subtracted from the elements of a
 */
template <typename T>
void subtractVec(std::vector<T> &a, const std::vector<T> &b) {
    checkThat(a.size() == b.size(), "Found invalid sizes: ", a.size(), " / ", b.size());

    std::transform(a.begin(), a.end(), b.begin(), a.begin(), [](const T &x, const T &y) {
        return x - y;
    });
}

/******************************************************************************/
/**
 * @brief Adds the second vector to the first, element by element, in place.
 *
 * Note that we assume here that T understands operator+ . After this function has been
 * called, @p a will have changed. A size mismatch throws.
 *
 * @tparam T The element type; must support binary addition
 * @param a The vector to whose elements numbers will be added (modified in place)
 * @param b The vector whose elements will be added to the elements of a
 */
template <typename T>
void addVec(std::vector<T> &a, const std::vector<T> &b) {
    checkThat(a.size() == b.size(), "Found invalid sizes: ", a.size(), " / ", b.size());

    std::transform(a.begin(), a.end(), b.begin(), a.begin(), [](const T &x, const T &y) {
        return x + y;
    });
}

/******************************************************************************/
/**
 * @brief Multiplies each element of a std::vector<> by a constant, in place.
 *
 * Note that we assume here that T understands operator*= . After this function has been
 * called, @p a will have changed.
 *
 * @tparam T The element type; must support operator*=
 * @param a The vector whose elements will be multiplied by c (modified in place)
 * @param c The constant which will be multiplied with each position of a
 */
template <typename T>
void multVecConst(std::vector<T> &a, const T &c) {
    for(auto &v : a) {
        v *= c;
    }
}

/******************************************************************************/
/**
 * @brief Sums up the x- and y-components individually of a vector of 2d-tuples.
 *
 * @tparam fp_type The floating point type of the tuple components
 * @param data_points The vector of (x, y) tuples to be summed component-wise
 * @return A std::tuple {sum_x, sum_y} holding the per-component sums
 */
template <typename fp_type>
std::tuple<fp_type, fp_type>
sumTupleVec(const std::vector<std::tuple<fp_type, fp_type>> &data_points) {
    std::tuple<fp_type, fp_type> result{fp_type(0.), fp_type(0.)};
    for(const auto &p : data_points) {
        std::get<0>(result) += std::get<0>(p);
        std::get<1>(result) += std::get<1>(p);
    }
    return result;
}

/******************************************************************************/
/**
 * @brief Sums up the squares of the x- and y-components individually of a vector of 2d-tuples.
 *
 * @tparam fp_type The floating point type of the tuple components
 * @param data_points The vector of (x, y) tuples whose squared components are summed
 * @return A std::tuple {sum_x^2, sum_y^2} holding the per-component sums of squares
 */
template <typename fp_type>
std::tuple<fp_type, fp_type>
squareSumTupleVec(const std::vector<std::tuple<fp_type, fp_type>> &data_points) {
    std::tuple<fp_type, fp_type> result{fp_type(0.), fp_type(0.)};
    for(const auto &p : data_points) {
        const auto x = std::get<0>(p);
        const auto y = std::get<1>(p);
        std::get<0>(result) += x * x;
        std::get<1>(result) += y * y;
    }
    return result;
}

/******************************************************************************/
/**
 * @brief Sums up the products of the x- and y-components of a vector of 2d-tuples.
 *
 * @tparam fp_type The floating point type of the tuple components
 * @param data_points The vector of (x, y) tuples; each x*y product is accumulated
 * @return The sum over all data points of x*y
 */
template <std::floating_point fp_type>
fp_type productSumTupleVec(const std::vector<std::tuple<fp_type, fp_type>> &data_points) {
    auto result = fp_type(0.);
    for(const auto &p : data_points) {
        result += std::get<0>(p) * std::get<1>(p);
    }
    return result;
}

/******************************************************************************/
/**
 * @brief Calculates the "square deviation" of a set of floating point tuples from a line a + b*x.
 *
 * @tparam fp_type The floating point type of the data and line parameters
 * @param data_points A vector of bi-tuples with (x, y) data points
 * @param a The offset (intercept) of the line
 * @param b The slope of the line
 * @return The sum of squared residuals of the data points from the line
 */
template <std::floating_point fp_type>
fp_type squareDeviation(
    const std::vector<std::tuple<fp_type, fp_type>> &data_points,
    const fp_type &a,
    const fp_type &b
) {
    auto result = fp_type(0);
    for(const auto &p : data_points) {
        const auto d = std::get<1>(p) - a - (b * std::get<0>(p));
        result += d * d;
    }
    return result;
}

/******************************************************************************/
/**
 * @brief Calculates the parameters a and b of a regression line, plus their errors.
 *
 * The line is defined by L(x) = a + b*x. An empty input yields an all-zero result tuple. The errors
 * need at least three points: for two they are not finite (a line through two points has no
 * deviation to estimate them from). Points that all share one x determine no slope and are
 * refused: the denominator of the fit would be zero up to rounding, and its quotient arbitrary.
 *
 * @tparam fp_type The floating point type of the data and the computed parameters
 * @param data_points A vector of (x, y) data points to which the line's parameters should fit
 * @return A std::tuple {a, error_a, b, error_b} of intercept, slope and their respective errors
 * @throw GException if the points are not empty but have fewer than two different x values
 */
template <typename fp_type>
auto getRegressionParameters(const std::vector<std::tuple<fp_type, fp_type>> &data_points) {
    if(data_points.empty()) {
        return std::tuple<fp_type, fp_type, fp_type, fp_type>{
            fp_type(0.),
            fp_type(0.),
            fp_type(0.),
            fp_type(0.)
        };
    }

    const auto [min_x, max_x] = std::ranges::minmax(data_points | std::views::elements<0>);
    checkThat(
        min_x != max_x,
        "getRegressionParameters(): all ",
        data_points.size(),
        " points have the x value ",
        min_x,
        "; a line needs at least two different x values"
    );

    auto const n = fp_type(data_points.size());
    auto const [sum_x, sum_y] = sumTupleVec(data_points);
    const fp_type mean_x = sum_x / n;
    const fp_type mean_y = sum_y / n;

    // The fit is made around the means: for x values far from 0 against their spread (a time stamp) the
    // sums over the points themselves are so large that their differences are lost in rounding
    std::vector<std::tuple<fp_type, fp_type>> centred;
    centred.reserve(data_points.size());
    for(const auto &[x, y] : data_points) {
        centred.emplace_back(x - mean_x, y - mean_y);
    }
    const fp_type spread_x = std::get<0>(squareSumTupleVec(centred));
    const fp_type b = productSumTupleVec(centred) / spread_x;
    const fp_type a = mean_y - (b * mean_x);

    const fp_type sigma = std::sqrt(squareDeviation(centred, fp_type(0.), b) / (n - fp_type(2.)));
    const fp_type sigma_a = sigma * std::sqrt((fp_type(1.) / n) + (mean_x * mean_x / spread_x));
    const fp_type sigma_b = sigma / std::sqrt(spread_x);

    return std::tuple<fp_type, fp_type, fp_type, fp_type>{a, sigma_a, b, sigma_b};
}

/******************************************************************************/
/**
 * @brief Calculates the ratio f = s/p of two independent quantities, and its error.
 *
 * The error is that of Gaussian error propagation for independent s and p:
 * sigma_f = sqrt((sigma_s / p)^2 + (s * sigma_p / p^2)^2).
 *
 * @tparam fp_type The floating point type of the quantities and their errors
 * @param s The numerator
 * @param s_error The error of the numerator
 * @param p The denominator (must not be 0)
 * @param p_error The error of the denominator
 * @return A std::tuple {s/p, error of s/p}
 * @throw GException if p is 0
 */
template <std::floating_point fp_type>
std::tuple<fp_type, fp_type>
ratioWithError(fp_type s, fp_type s_error, fp_type p, fp_type p_error) {
    checkThat(p != fp_type(0), "ratioWithError(): division by 0");

    const fp_type s_term = s_error / p;
    const fp_type p_term = s * p_error / (p * p);
    return {s / p, std::hypot(s_term, p_term)};
}

/******************************************************************************/
/**
 * @brief Calculates the ratio of two measurements taken at the same position, and its error.
 *
 * Each input is a tuple {x, x_error, value, value_error}: a value with its error, measured at the
 * position x (given with its own error). s and p must carry the same x, and p's value must be
 * non-zero, otherwise this throws. The ratio of the values and its error are those of
 * ratioWithError(), which assumes s and p to be independent.
 *
 * @tparam fp_type The floating point type of the tuple components
 * @param s The numerator measurement as {x, x_error, value, value_error}
 * @param p The denominator measurement as {x, x_error, value, value_error}
 * @return A std::tuple {x, 0, s/p, error of s/p}
 * @throw GException if the positions differ or p's value is 0
 */
template <typename fp_type>
auto getRatioError(
    const std::tuple<fp_type, fp_type, fp_type, fp_type> &s,
    const std::tuple<fp_type, fp_type, fp_type, fp_type> &p
) {
    const fp_type x = std::get<0>(s);
    checkThat(x == std::get<0>(p), "getRatioError(): positions differ: ", x, " / ", std::get<0>(p));

    const auto [ratio, error] =
        ratioWithError(std::get<2>(s), std::get<3>(s), std::get<2>(p), std::get<3>(p));
    return std::tuple<fp_type, fp_type, fp_type, fp_type>{x, fp_type(0.), ratio, error};
}

/******************************************************************************/
/**
 * @brief Calculates the ratios and their errors for matched vectors of measurements.
 *
 * Applies getRatioError() element-wise to corresponding entries of @p sn and @p pn.
 * Both vectors must have the same size, otherwise this throws.
 *
 * @tparam fp_type The floating point type of the tuple components
 * @param sn The vector of numerator measurements {x, x_error, value, value_error}
 * @param pn The vector of denominator measurements {x, x_error, value, value_error}
 * @return A vector of {x, 0, s/p, error of s/p} tuples, one per input pair
 * @throw GException if the sizes differ, or as getRatioError()
 */
template <typename fp_type>
std::vector<std::tuple<fp_type, fp_type, fp_type, fp_type>> getRatioErrors(
    const std::vector<std::tuple<fp_type, fp_type, fp_type, fp_type>> &sn,
    const std::vector<std::tuple<fp_type, fp_type, fp_type, fp_type>> &pn
) {
    checkThat(sn.size() == pn.size(), "Vectors have invalid sizes: ", sn.size(), " / ", pn.size());

    std::vector<std::tuple<fp_type, fp_type, fp_type, fp_type>> spn;
    spn.reserve(sn.size());
    for(auto const &[s, p] : std::views::zip(sn, pn)) {
        spn.push_back(getRatioError(s, p));
    }

    return spn;
}

/******************************************************************************/
/**
 * @brief Checks whether a floating point value is "close" to a target value within a margin.
 *
 * @tparam fp_type The floating point type of the values
 * @param val The value to be tested
 * @param target The reference value to compare against (default 0)
 * @param margin The maximum permitted absolute difference for the values to count as close (default 0.00001)
 * @return true if |val - target| <= margin, false otherwise
 */
template <std::floating_point fp_type>
bool isClose(fp_type val, fp_type target = 0, fp_type margin = static_cast<fp_type>(0.00001)) {
    return (std::abs(val - target) <= margin);
}

/******************************************************************************/
/**
 * @brief Rational (algebraic) sigmoid — the Gjl-softsign function.
 *
 * See http://en.wikipedia.org/wiki/File:Gjl-t%28x%29.svg .
 *
 * NOT the logistic sigmoid (1/(1+e^-x)). This is a softsign:
 *   f(var) = barrier * var / (scale + |var|)
 * which maps ℝ → (-barrier, +barrier) antisymmetrically and approaches its
 * asymptotes polynomially (not exponentially). An infinite input maps to its
 * limit, ±barrier. Uses long double internally for precision near the barrier.
 * Precondition: scale > 0 (checked).
 *
 * @tparam fp_type The floating point type of the argument and result
 * @param var       Input value
 * @param barrier   Asymptotic limit; output stays strictly within (-barrier, +barrier)
 * @param scale     The input at which half of the barrier is reached; the larger, the flatter the
 *                  curve (must be > 0)
 * @return The softsign value, strictly inside (-barrier, +barrier) for a finite input
 */
template <std::floating_point fp_type>
fp_type rationalSigmoid(fp_type var, fp_type barrier, fp_type scale) {
    checkThat(scale > fp_type(0), "scale must be > 0, got ", scale);
    if(std::isinf(var)) {
        return std::copysign(barrier, var); // the formula would divide infinity by infinity
    }
    const auto lvar = static_cast<long double>(var);
    const auto lbarrier = static_cast<long double>(barrier);
    const auto lscale = static_cast<long double>(scale);
    return static_cast<fp_type>(lbarrier * lvar / (lscale + std::abs(lvar)));
}

/******************************************************************************/
/**
 * @brief The @p i -th of @p n evenly spaced values from @p lower to @p upper, both ends included, for a
 * grid that is too large to hold; evenlySpaced() has the formula and all values at once.
 *
 * @tparam num_type The type of the values; an integral type or a floating-point type, not bool
 * @param n The number of values; at least 2
 * @param lower The first value
 * @param upper The last value
 * @param i The position of the value, below @p n
 * @return The value
 * @throws GException if n < 2 or if i is not below n
 */
template <Arithmetic num_type>
    requires (not std::same_as<num_type, bool>)
num_type evenlySpacedAt(std::size_t n, num_type lower, num_type upper, std::size_t i) {
    checkThat(
        n >= 2,
        "evenly spaced values from a lower to an upper end need at least two values; asked for ",
        n
    );
    checkThat(i < n, "there is no value ", i, " among ", n, " evenly spaced ones");
    if constexpr(std::floating_point<num_type>) {
        return std::lerp(lower, upper, static_cast<num_type>(i) / static_cast<num_type>(n - 1));
    }
    else {
        if(i == 0 or i == n - 1) {
            return i == 0 ? lower : upper; // exact, where double cannot hold the end
        }
        // The width in double: upper - lower can leave the range of num_type
        const double width = static_cast<double>(upper) - static_cast<double>(lower);
        const double value = static_cast<double>(lower) +
                             (width * static_cast<double>(i) / static_cast<double>(n - 1));
        // An end rounded to double can lie outside the interval, and outside of num_type
        if(value <= static_cast<double>(std::min(lower, upper))) {
            return std::min(lower, upper);
        }
        if(value >= static_cast<double>(std::max(lower, upper))) {
            return std::max(lower, upper);
        }
        return static_cast<num_type>(std::round(value));
    }
}

/******************************************************************************/
/**
 * @brief @p n evenly spaced values from @p lower to @p upper, both ends included: a grid or a scan
 * over an interval.
 *
 * The i-th value is lower + (upper - lower) * i / (n - 1), computed in num_type for a floating-point
 * type by std::lerp (the first value is exactly @p lower, the last exactly @p upper, and the
 * sequence is monotonic). For an integral type the two ends are exact as well, and the values
 * between them are computed in double and rounded to the nearest integer, so that neighbouring
 * values of a short interval with many steps can be equal. They lie within the interval; beyond 2^53
 * they are as exact as a double.
 *
 * @tparam num_type The type of the values; an integral type or a floating-point type, not bool
 * @param n The number of values; at least 2
 * @param lower The first value
 * @param upper The last value
 * @return The n values, from lower to upper
 * @throws GException if n < 2
 */
template <Arithmetic num_type>
    requires (not std::same_as<num_type, bool>)
std::vector<num_type> evenlySpaced(std::size_t n, num_type lower, num_type upper) {
    checkThat(
        n >= 2,
        "evenly spaced values from a lower to an upper end need at least two values; asked for ",
        n
    );

    std::vector<num_type> result;
    result.reserve(n);
    for(std::size_t i = 0; i < n; ++i) {
        result.push_back(evenlySpacedAt(n, lower, upper, i));
    }
    return result;
}

/******************************************************************************/

} /* namespace Gem::Common */
