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
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ostream>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vector>

// Geneva headers go here
#include "common/GArchiveNamed.hpp" // archiveNamed (named-member emitter)

namespace Gem::Geneva::Genome {

/**
 * The number of steps of a parameter whose specification gives none, and the number of grid points
 * per floating-point parameter of a parameter scan without a specification of its own
 */
inline constexpr std::size_t GPP_DEFAULT_N_STEPS = 100;

/******************************************************************************/
/**
 * @brief The scan specification of one parameter: its position in the value channel of its type,
 * the range scanned and the number of steps. What the step count means depends on the scan mode:
 * the grid points from the lower to the upper boundary, or the number of values drawn from the
 * range. A boolean grid visits both values whatever its step count says.
 *
 * @tparam T The parameter type (double, float, std::int32_t or bool)
 */
template <typename T>
struct ScanSpec {
    std::size_t index = 0;                     ///< The position in the value channel of its type
    T lower_boundary = static_cast<T>(0);      ///< The lower boundary of the scan
    T upper_boundary = static_cast<T>(1);      ///< The upper boundary of the scan
    std::size_t n_steps = GPP_DEFAULT_N_STEPS; ///< Grid points or values drawn (see above)

    /** @brief Compares two specifications @return Whether they are equal */
    bool operator==(const ScanSpec &) const = default;

    /** @brief Serializes the specification, each member under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        using Gem::Common::archiveNamed;
        archiveNamed(ar, "index", index);
        archiveNamed(ar, "lowerBoundary", lower_boundary);
        archiveNamed(ar, "upperBoundary", upper_boundary);
        archiveNamed(ar, "nSteps", n_steps);
    }
};

/**
 * @brief Writes a specification, one member per line, mostly for debugging
 * @param o The stream @param s The specification @return The stream
 */
template <typename T>
std::ostream &operator<<(std::ostream &o, const ScanSpec<T> &s) {
    return o << "index         = " << s.index << '\n'
             << "lowerBoundary = " << s.lower_boundary << '\n'
             << "upperBoundary = " << s.upper_boundary << '\n'
             << "nSteps        = " << s.n_steps << '\n';
}

/******************************************************************************/
/**
 * @brief The specifications of a parameter scan, by type, in the order of the description; and
 * the item count of a simple scan, which scans all parameters at random and replaces the
 * specifications of single parameters.
 */
struct ScanSpecs {
    std::vector<ScanSpec<double>> d;              ///< The specifications of double parameters
    std::vector<ScanSpec<float>> f;               ///< The specifications of float parameters
    std::vector<ScanSpec<std::int32_t>> i;        ///< The specifications of integer parameters
    std::vector<ScanSpec<bool>> b;                ///< The specifications of boolean parameters
    std::optional<std::size_t> simple_scan_items; ///< "s(N)": the items of a simple scan

    /**
     * @brief The specifications of one type
     * @tparam T double, float, std::int32_t or bool (another type does not compile)
     * @return The specifications of parameters of type T
     */
    template <typename T, typename self_type>
    [[nodiscard]] auto &of(this self_type &self) {
        using specs_type = std::conditional_t<
            std::is_const_v<self_type>,
            const std::vector<ScanSpec<T>>,
            std::vector<ScanSpec<T>>>;
        return std::get<specs_type &>(std::tie(self.d, self.f, self.i, self.b));
    }
};

/**
 * @brief Reads the description of a parameter scan, e.g. "d(0, -10., 10., 100), b(2)"
 *
 * The grammar (whitespace is ignored; parameters are addressed by their position in the value
 * channel of their type):
 *   spec-list := spec ( ',' spec )*
 *   spec      := type '(' args ')'
 *   type      := 'd' | 'f' | 'i' | 'b' | 's'
 *   args (d/f/i) := index ',' lower ',' upper [ ',' nSteps ]
 *   args (b)     := index [ ',' lower ',' upper ] [ ',' nSteps ]
 *   args (s)     := nItems
 * A missing step count is GPP_DEFAULT_N_STEPS. At most one "s(...)" is accepted; beside it, the
 * specifications of single parameters are discarded with a warning.
 *
 * @param description The description
 * @return The specifications
 * @throws GException for a description that does not follow the grammar, a number that is not
 * read as a whole, a boundary that is no finite number, or a second simple scan
 */
[[nodiscard]] ScanSpecs parseScanSpecs(std::string_view description);

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
