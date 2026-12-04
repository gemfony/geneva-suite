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
#include "geneva/GNamespaceAliases.hpp"

// Standard headers go here
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>

// Boost headers go here

// Geneva headers go here
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GContainerT.hpp"
#include "common/GExceptions.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeLayout.hpp" // foldConstrainedFP(), foldConstrainedInt()
#include "geneva/genome/GParameterPropertyParser.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"
#include "hap/GRandomT.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/**
 * @brief How a parameter scan chooses its points (the setting scan_mode).
 */
enum class ScanMode : std::uint8_t {
    RANDOM =
        0,    ///< Every point draws each scanned parameter uniformly within its range (the default)
    GRID = 1, ///< The points of the full grid, each once
    /// Every point scatters each scanned parameter around the value of the start individual
    AROUND_START = 2
};

} /* namespace Gem::Geneva::OptimizationAlgorithms */

namespace Gem::Common {
/** @brief ScanMode streams as its underlying numeric value (see numeric_enum_values_v) */
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::OptimizationAlgorithms::ScanMode> =
    numeric_enum_range<
        Gem::Geneva::OptimizationAlgorithms::ScanMode::RANDOM,
        Gem::Geneva::OptimizationAlgorithms::ScanMode::AROUND_START>();

/** @brief The names of the scan modes, as a configuration file holds them (see enum_names_v) */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::OptimizationAlgorithms::ScanMode> =
    std::to_array<std::pair<Gem::Geneva::OptimizationAlgorithms::ScanMode, std::string_view>>(
        {{Gem::Geneva::OptimizationAlgorithms::ScanMode::RANDOM, "random"},
         {Gem::Geneva::OptimizationAlgorithms::ScanMode::GRID, "grid"},
         {Gem::Geneva::OptimizationAlgorithms::ScanMode::AROUND_START, "around_start"}}
    );
} /* namespace Gem::Common */

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/** @brief A dependent-false helper so the generic traps below fire only when actually instantiated. */
template <typename>
inline constexpr bool always_false_scan_v = false;

/**
 * @brief Fills a std::vector<T> with the grid points for a scan dimension.
 *
 * Only the explicit specializations for bool, std::int32_t, float and double exist. The generic
 * template is a compile-time trap: instantiating it for any other type is a hard error, so an
 * unsupported scan type fails at compile time rather than at runtime.
 *
 * @tparam T The parameter type for which grid points are generated
 * @param n_steps The number of steps (grid points) to generate, including the boundaries
 * @param lower The lower boundary of the scanned range (inclusive)
 * @param upper The upper boundary of the scanned range (inclusive)
 * @return A vector holding the generated grid points
 */
template <typename T>
std::vector<T> fillWithData(
    [[maybe_unused]] std::size_t n_steps,
    [[maybe_unused]] T lower,
    [[maybe_unused]] T upper
) {
    static_assert(
        always_false_scan_v<T>,
        "fillWithData<T> is only available for bool, std::int32_t, float and double"
    );
    return std::vector<T>();
}

/**
 * @brief Specialization of fillWithData() for type bool (yields the values false and true).
 */
template <>
std::vector<bool> fillWithData<bool>(std::size_t n_steps, bool lower, bool upper);

/**
 * @brief Specialization of fillWithData() for type std::int32_t.
 */
template <>
std::vector<std::int32_t> fillWithData<std::int32_t>(
    std::size_t n_steps,
    std::int32_t lower,
    std::int32_t upper // inclusive
);

/**
 * @brief Specialization of fillWithData() for type float.
 */
template <>
std::vector<float> fillWithData<float>(std::size_t n_steps, float lower, float upper);

/**
 * @brief Specialization of fillWithData() for type double.
 */
template <>
std::vector<double> fillWithData<double>(std::size_t n_steps, double lower, double upper);

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * An interface class for parameter scan objects
 */
class GScanParInterface {
public:
    /** @brief The (defaulted) virtual destructor */
    virtual ~GScanParInterface() = default;
    /**
     * @brief Retrieves the position of the scanned variable
     * @return The position of the variable in the value channel of its type
     */
    [[nodiscard]] virtual std::size_t getVarIndex() const = 0;
    /**
     * @brief Advances to the next grid position, rewinding to the start at the end
     * @return true if a warp (rewind to the first position) has taken place, false otherwise
     */
    virtual bool goToNextItem() = 0;
    /**
     * @brief Retrieves the number of positions before the traversal wraps
     * @return The number of positions of this parameter
     */
    [[nodiscard]] virtual std::size_t getNPositions() const = 0;
    /**
     * @brief Retrieves the current position in the traversal
     * @return The current step index
     */
    [[nodiscard]] virtual std::size_t getCurrentItemPos() const = 0;
    /**
     * @brief Checks whether the current position is past the last grid item
     * @return true if the position is at (or beyond) the terminal position, false otherwise
     */
    [[nodiscard]] virtual bool isAtTerminalPosition() const = 0;
    /**
     * @brief Checks whether the current position is the first grid item
     * @return true if the position points to the first item, false otherwise
     */
    [[nodiscard]] virtual bool isAtFirstPosition() const = 0;
    /** @brief Resets the current position back to the start of the grid */
    virtual void resetPosition() = 0;
    /**
     * @brief Retrieves a textual identifier for the scanned type
     * @return A string descriptor of the parameter type
     */
    [[nodiscard]] virtual std::string getTypeDescriptor() const = 0;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief Basic parameter functionality shared by all scan-parameter types.
 *
 * @tparam T The parameter type held and scanned by this object (bool, std::int32_t, float, double)
 */
template <typename T>
class GBaseScanParT
  : public Gem::Common::GValueContainerT<T>
  , public GScanParInterface
  , public Gem::Common::GReflectiveInterfaceBaseT<
        GBaseScanParT<T>,
        Gem::Common::GCommonInterfaceT<GBaseScanParT<T>>> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::access;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief Single declaration of this class'es members, so the GReflectiveInterfaceBaseT-generated
     * name_()/load_()/compare_() (and the disambiguating serialize() below) all derive from one list.
     * The pre-computed grid held by the GValueContainerT base is tied in here as data_cnt_ (the container's
     * only state -- GContainerT serialises just data_cnt_), so the container stays a behaviour-only base
     * and needs no base_object handling. GScanParInterface is a stateless pure-virtual interface.
     */
    // The member list is written ONCE, in the static template helper below. self_type is deduced as
    // GBaseScanParT or const GBaseScanParT, so each member binds with the matching const-ness and
    // make_member() deduces accordingly; the two localMembers() overloads are trivial forwarders.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("data_cnt_", self.data_cnt_),
            Gem::Common::make_member("index_", self.index_),
            Gem::Common::make_member("step_", self.step_),
            Gem::Common::make_member("n_steps_", self.n_steps_),
            Gem::Common::make_member("lower_", self.lower_),
            Gem::Common::make_member("upper_", self.upper_),
            Gem::Common::make_member("mode_", self.mode_),
            Gem::Common::make_member("centre_", self.centre_),
            Gem::Common::make_member("spread_", self.spread_),
            Gem::Common::make_member("type_description_", self.type_description_)
        );
    }

    /**
     * @brief Disambiguating serialize(): both stateful bases in the multiple-inheritance set (the mixin
     * and GContainerT) declare a serialize(), so this one-liner resolves the ambiguity and emits the
     * single member list (which includes the container's data_cnt_). The stateless GCommonInterfaceT
     * root and GScanParInterface contribute nothing.
     * @tparam archive_type The archive type used for (de-)serialization
     * @param ar The archive to serialize to / from
     * @param version The (unused) serialization format version
     */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::serialize_members(ar, this->localMembers_());
    }

    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, consumed by the GReflectiveInterfaceBaseT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GBaseScanParT";

    /***************************************************************************/
    /**
     * @brief The standard constructor.
     *
     * Stores the variable index, boundaries and step count from the property
     * specification. For a grid scan the grid points are pre-computed via fillWithData<T>().
     *
     * @param pps The parameter property specification (variable index, boundaries, number of steps).
     *        In mode AROUND_START the boundaries are the range a draw is reflected into.
     * @param mode How the items are chosen
     * @param t A textual identifier for the parameter type (stored as type_description_)
     * @param centre The value the draws of mode AROUND_START scatter around
     * @param spread Mode AROUND_START: the standard deviation of a numeric parameter, in its own
     *        units, or the probability with which a boolean one is flipped
     */
    GBaseScanParT(
        const Genome::parPropSpec<T> &pps,
        ScanMode mode,
        std::string t, // type_description_
        T centre,
        double spread
    )
      : Gem::Common::GValueContainerT<T>()
      , index_(pps.index)
      , step_(0)
      , n_steps_(pps.nSteps)
      , lower_(pps.lowerBoundary)
      , upper_(pps.upperBoundary)
      , mode_(mode)
      , centre_(centre)
      , spread_(spread)
      , type_description_(std::move(t)) {
        if(ScanMode::GRID == mode_) {
            // Fill the object with data
            this->data_cnt_ = fillWithData<T>(n_steps_, lower_, upper_);
        }
    }

    /***************************************************************************/
    /**
     * @brief Retrieve the position of the scanned variable
     * @return The position of the variable in the value channel of its type
     */
    std::size_t getVarIndex() const override {
        return index_;
    }

    /**
     * @brief The specification this object was built from (variable index, boundaries, step
     * count), so it can be rebuilt for the other scan mode.
     * @return The parameter property specification of this object
     */
    Genome::parPropSpec<T> getSpec() const {
        Genome::parPropSpec<T> spec;
        spec.index = index_;
        spec.lowerBoundary = lower_;
        spec.upperBoundary = upper_;
        spec.nSteps = n_steps_;
        return spec;
    }

    /***************************************************************************/
    /**
     * @brief Retrieves the current item position in the grid
     * @return The current step index
     */
    [[nodiscard]] std::size_t getCurrentItemPos() const override {
        return step_;
    }

    /***************************************************************************/
    /**
     * @brief Retrieves the number of positions before the traversal wraps (see nPositions())
     * @return The number of positions of this parameter
     */
    [[nodiscard]] std::size_t getNPositions() const override {
        return nPositions();
    }

    /***************************************************************************/
    /**
     * @brief Retrieve the current item -- a grid point, a uniform draw, or a draw around the centre.
     * @param gr A reference to a random number generator (used by the modes that draw)
     * @return The current parameter value
     */
    T getCurrentItem(Gem::Hap::GRandomBase &gr) const {
        switch(mode_) {
        case ScanMode::GRID:
            return this->at(step_);
        case ScanMode::AROUND_START:
            return getItemAroundCentre(gr);
        case ScanMode::RANDOM:
            break;
        }
        return getRandomItem(gr);
    }

    /***************************************************************************/
    /**
     * @brief Switch to the next position in the vector or rewind
     *
     * @return true if a warp (rewind to the start) has taken place, false otherwise
     */
    bool goToNextItem() override {
        if(++step_ >= nPositions()) {
            step_ = 0;
            return true;
        }
        return false;
    }

    /***************************************************************************/
    /**
     * @brief Checks whether step_ points past the last item in the array
     * @return true if the position is at (or beyond) the terminal position, false otherwise
     */
    bool isAtTerminalPosition() const override {
        return step_ >= nPositions();
    }

    /***************************************************************************/
    /**
     * @brief Checks whether step_ points to the first item in the array
     * @return true if the position points to the first item, false otherwise
     */
    bool isAtFirstPosition() const override {
        return 0 == step_;
    }

    /***************************************************************************/
    /**
     * @brief Resets the current position back to the start of the grid
     */
    void resetPosition() override {
        step_ = 0;
    }

    /***************************************************************************/
    /**
     * @brief Retrieve the type descriptor
     * @return A string identifier for the parameter type
     */
    std::string getTypeDescriptor() const override {
        return type_description_;
    }

protected:
    /***************************************************************************/
    // Gemfony common interface. name_(), clone_(), load_(), compare_() and serialize() give each
    // scan-parameter type its identity so the GParameterScan scan-parameter vectors can be
    // (de)serialized, deep-copied and compared through the single-source make_cloneable_container_member()
    // route. load_()/compare_()/name_() are generated by the GReflectiveInterfaceBaseT base from the single
    // localMembers_() declaration (which ties in the container's data_cnt_); clone_() is generated by the
    // GReflectiveInterfaceT the GScanParT scaffold derives; serialize() is the disambiguating one-liner above.

    /** @brief Test hook: applies modifications to this object (no-op for this plain value type). */
    /** @brief Test hook: self tests expected to succeed (none for this plain value type). */
    /** @brief Test hook: self tests expected to fail (none for this plain value type). */

    /***************************************************************************/
    // Data

    std::size_t index_;   ///< The position of the variable in the value channel of its type
    std::size_t step_;    ///< The current position in the data vector
    std::size_t n_steps_; ///< Requested steps (random draws or grid points)
    T lower_;             ///< The lower boundary of an item
    T upper_;             ///< The upper boundary of an item
    ScanMode mode_;       ///< How the items are chosen
    T centre_;            ///< Mode AROUND_START: the value the draws scatter around
    /// Mode AROUND_START: the standard deviation (numeric types) or the flip probability (bool)
    double spread_;
    std::string type_description_; ///< Holds an identifier for the type described by this class

    /***************************************************************************/
    /** @brief The default constructor -- only needed for de-serialization, hence protected */
    GBaseScanParT()
      : index_(0)
      , step_(0)
      , n_steps_(2)
      , lower_(T(0))
      , upper_(T(1))
      , mode_(ScanMode::RANDOM)
      , centre_(T(0))
      , spread_(0.) { /* nothing */
    }

    /***************************************************************************/
    /**
     * @brief Retrieves a random item. Re-implemented for each supported type (bool, std::int32_t,
     * float, double) via explicit specialization.
     *
     * The generic version is a compile-time trap: instantiating it for any other type is a hard error.
     *
     * @param gr A reference to a random number generator
     * @return A random parameter value within the configured boundaries
     */
    T getRandomItem([[maybe_unused]] Gem::Hap::GRandomBase &gr) const {
        static_assert(
            always_false_scan_v<T>,
            "getRandomItem() is only available for bool, std::int32_t, float and double"
        );
        return T(0);
    }

    /***************************************************************************/
    /**
     * @brief Retrieves an item around the centre: a numeric one normally distributed with the standard
     * deviation spread_ (an integer one rounded to the nearest integer), reflected into
     * [lower_, upper_) (floating point) or [lower_, upper_] (integer) as often as it overshoots; a
     * boolean one flipped with the probability spread_.
     *
     * @param gr A reference to a random number generator
     * @return The drawn parameter value
     */
    T getItemAroundCentre(Gem::Hap::GRandomBase &gr) const {
        if constexpr(std::is_same_v<T, bool>) {
            return uniform_bool_(gr, std::bernoulli_distribution::param_type(spread_)) != centre_;
        }
        else {
            double const x = static_cast<double>(centre_) + spread_ * normal_distribution_(gr);
            if constexpr(std::is_integral_v<T>) {
                // Integers far beyond any range are reflected the same way; the limit keeps the
                // rounding defined
                constexpr double LIMIT = 0x1p62;
                return static_cast<T>(Genome::foldConstrainedInt<std::int64_t>(
                    std::llround(std::clamp(x, -LIMIT, LIMIT)),
                    lower_,
                    upper_
                ));
            }
            else {
                return static_cast<T>(Genome::foldConstrainedFP<double>(x, lower_, upper_));
            }
        }
    }

private:
    /***************************************************************************/
    /**
     * @brief The number of positions a traversal steps through.
     *
     * A scan that draws its items draws n_steps_ of them. A grid scan visits the items of its
     * pre-computed grid, whose size is the number of values fillWithData() produced -- equal to
     * n_steps_ for the numeric types, but always two for a boolean, whatever step count its spec
     * carries.
     *
     * @return The number of positions before the traversal wraps
     */
    [[nodiscard]] std::size_t nPositions() const {
        return ScanMode::GRID == mode_ ? this->size() : n_steps_;
    }

    /// transient: boolean random numbers with an even distribution, stateless between draws
    mutable std::bernoulli_distribution uniform_bool_;
    /// transient: uniformly distributed float numbers, stateless between draws
    mutable std::uniform_real_distribution<float> uniform_float_distribution_;
    /// transient: uniformly distributed double numbers, stateless between draws
    mutable std::uniform_real_distribution<double> uniform_double_distribution_;
    /// transient: uniformly distributed integer numbers, stateless between draws
    mutable std::uniform_int_distribution<std::int32_t> uniform_int_distribution_;
    /// transient: standard normally distributed numbers (may keep a second draw of its pair)
    mutable std::normal_distribution<double> normal_distribution_;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief Retrieval of a random value for type bool
 * @param gr A reference to a random number generator
 * @return A uniformly distributed random boolean
 */
template <>
inline bool GBaseScanParT<bool>::getRandomItem(Gem::Hap::GRandomBase &gr) const {
    return uniform_bool_(gr);
}

/******************************************************************************/
/**
 * @brief Retrieval of a random value for type float
 * @param gr A reference to a random number generator
 * @return A uniformly distributed random float within [lower_, upper_)
 */
template <>
inline float GBaseScanParT<float>::getRandomItem(Gem::Hap::GRandomBase &gr) const {
    return uniform_float_distribution_(
        gr,
        std::uniform_real_distribution<float>::param_type(lower_, upper_)
    );
}

/******************************************************************************/
/**
 * @brief Retrieval of a random value for type double
 * @param gr A reference to a random number generator
 * @return A uniformly distributed random double within [lower_, upper_)
 */
template <>
inline double GBaseScanParT<double>::getRandomItem(Gem::Hap::GRandomBase &gr) const {
    return uniform_double_distribution_(
        gr,
        std::uniform_real_distribution<double>::param_type(lower_, upper_)
    );
}

/******************************************************************************/
/**
 * @brief Retrieval of a random value for type std::int32_t
 * @param gr A reference to a random number generator
 * @return A uniformly distributed random integer within [lower_, upper_] (upper is inclusive)
 */
template <>
inline std::int32_t GBaseScanParT<std::int32_t>::getRandomItem(Gem::Hap::GRandomBase &gr) const {
    return uniform_int_distribution_(
        gr,
        // std::uniform_int_distribution treats both bounds as INCLUSIVE, so the upper bound is passed
        // as-is (adding 1 would let the draw exceed the configured inclusive upper boundary).
        std::uniform_int_distribution<std::int32_t>::param_type(lower_, upper_)
    );
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief A CRTP helper supplying the boilerplate shared by every concrete scan-parameter type.
 *
 * It derives GReflectiveInterfaceT<derived_type, GBaseScanParT<T>> -- so name_()/clone_()/load_()/compare_()/serialize()
 * are all generated from the concrete's class_name and (empty) localMembers_() -- and injects the derived
 * type's single-character descriptor at construction. Each concrete type (GBScanPar, GInt32ScanPar,
 * GDScanPar, GFScanPar) is a stateless leaf: it declares only its class_name, an empty localMembers_() and
 * a one-line scanTypeDescriptor().
 *
 * @tparam derived_type The concrete scan-parameter class (CRTP)
 * @tparam T The parameter type held and scanned (bool, std::int32_t, float, double)
 */
template <typename derived_type, typename T>
class GScanParT // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GReflectiveInterfaceT<derived_type, GBaseScanParT<T>> {
public:
    /**
     * @brief Construction from a parameter property specification and a scan mode.
     * @param pps The parameter property specification (variable index, boundaries, steps)
     * @param mode How the items are chosen
     * @param centre Mode AROUND_START: the value the draws scatter around
     * @param spread Mode AROUND_START: the standard deviation of a numeric parameter, in its own
     *        units, or the probability with which a boolean one is flipped
     */
    GScanParT(const Genome::parPropSpec<T> &pps, ScanMode mode, T centre = T(0), double spread = 0.)
      : Gem::Common::GReflectiveInterfaceT<derived_type, GBaseScanParT<T>>(
            pps,
            mode,
            derived_type::scanTypeDescriptor(),
            centre,
            spread
        ) { /* nothing */
    }
    /** @brief Copy constructor (deep-copies the base, including the pre-computed grid) */
    GScanParT(const GScanParT &) = default;
    /** @brief The destructor */
    ~GScanParT() override = default;

protected:
    /** @brief The default constructor -- only needed for de-serialization, hence protected */
    GScanParT() = default;
};

/******************************************************************************/
/**
 * @brief Holds boolean parameters to be scanned.
 */
class GBScanPar final : public GScanParT<GBScanPar, bool> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief A stateless leaf: it adds no members of its own beyond the GBaseScanParT<bool> base. */
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    using GScanParT<GBScanPar, bool>::GScanParT;
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GBScanPar";
    /** @brief The single-character type descriptor injected into the base */
    static constexpr const char *scanTypeDescriptor() {
        return "b";
    }
};

/******************************************************************************/
/**
 * @brief Holds std::int32_t parameters to be scanned.
 */
class GInt32ScanPar final : public GScanParT<GInt32ScanPar, std::int32_t> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief A stateless leaf: it adds no members of its own beyond the GBaseScanParT<std::int32_t> base. */
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    using GScanParT<GInt32ScanPar, std::int32_t>::GScanParT;
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GInt32ScanPar";
    /** @brief The single-character type descriptor injected into the base */
    static constexpr const char *scanTypeDescriptor() {
        return "i";
    }
};

/******************************************************************************/
/**
 * @brief Holds double parameters to be scanned.
 */
class GDScanPar final : public GScanParT<GDScanPar, double> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief A stateless leaf: it adds no members of its own beyond the GBaseScanParT<double> base. */
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    using GScanParT<GDScanPar, double>::GScanParT;
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GDScanPar";
    /** @brief The single-character type descriptor injected into the base */
    static constexpr const char *scanTypeDescriptor() {
        return "d";
    }
};

/******************************************************************************/
/**
 * @brief Holds float parameters to be scanned.
 */
class GFScanPar final : public GScanParT<GFScanPar, float> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief A stateless leaf: it adds no members of its own beyond the GBaseScanParT<float> base. */
    template <typename self_type>
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }

public:
    using GScanParT<GFScanPar, float>::GScanParT;
    /** @brief The class name, consumed by the GReflectiveInterfaceT-generated name_() / compare token. */
    static constexpr std::string_view class_name = "GFScanPar";
    /** @brief The single-character type descriptor injected into the base */
    static constexpr const char *scanTypeDescriptor() {
        return "f";
    }
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief A single scanned parameter value together with its position in its value channel.
 *
 * @tparam T The parameter value type (bool, std::int32_t, float, double)
 */
template <typename T>
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
struct singleParameter {
    T value{};          ///< The parameter value to be written into the individual
    std::size_t pos{0}; ///< The parameter's position within its value channel
};

// Convenience aliases for the value/position descriptor of a single scanned parameter
using singleBPar = singleParameter<bool>;
using singleInt32Par = singleParameter<std::int32_t>;
using singleFPar = singleParameter<float>;
using singleDPar = singleParameter<double>;

/******************************************************************************/
/**
 * This struct holds the entire data to be updated inside of an individual
 */
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
struct parSet {
    // NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
    std::vector<singleBPar> bParVec;
    // NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
    std::vector<singleInt32Par> iParVec;
    // NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
    std::vector<singleFPar> fParVec;
    // NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
    std::vector<singleDPar> dParVec;
};

/******************************************************************************/
/** @brief A simple output operator for parSet object, mostly meant for debugging */
std::ostream &operator<<(std::ostream &os, const parSet &p_s);

/******************************************************************************/
/******************************************************************************/
/**
 * @brief The settings of the parameter scan: the base's, the population size and what is scanned how.
 * A parameter scan needs no stall iterations: its maximum is DEFAULTMAXPARSCANSTALLIT.
 */
struct GParameterScanSettings : GOptimizationAlgorithmSettings {
    std::size_t population_size = DEFAULTPOPULATIONSIZE; ///< The size of the population
    /**
     * The parameters to be scanned, e.g. "d(0, -10., 10., 100)" (a double at position 0, from -10
     * to 10 in 100 steps), or "s(1000)" for 1000 random scans of all parameters. Empty: every active
     * parameter within its bounds (see GParameterScan, "Scan without a specification")
     */
    std::string parameter_options;
    /// How the points are chosen: drawn uniformly, on the grid, or scattered around the start
    ScanMode scan_mode = ScanMode::RANDOM;
    /**
     * Mode around_start: the standard deviation of each numeric parameter, a fraction of its range
     * (or, with scan_sigma_absolute, in its own units); integers at least 0.5 (> 0)
     */
    double scan_sigma = DEFAULTPARSCANSIGMA;
    /// Mode around_start: whether scan_sigma is in the parameters' own units (or relative to the ranges)
    bool scan_sigma_absolute = false;
    /// Mode around_start: the probability with which each boolean parameter is flipped (in [0, 1])
    double scan_flip_probability = DEFAULTPARSCANFLIPPROB;
    /// How often a failed evaluation is evaluated again before the run ends
    std::size_t max_failed_retries = 0;

    /**
     * @brief The description of the settings: the base's and this struct's
     * @return A tuple of the entries
     */
    static auto settings() {
        using S = GParameterScanSettings;
        using Gem::Common::setting;
        return std::tuple_cat(
            GOptimizationAlgorithmSettings::settings(),
            std::make_tuple(
                setting("size", &S::population_size, "The total size of the population"),
                setting(
                    "parameter_options",
                    &S::parameter_options,
                    "The parameters to be scanned, a comma-separated list of entries such as\n"
                    "\"d(0, -10., 10., 100)\" (the double at position 0, from -10 to 10 in 100\n"
                    "steps). The single entry \"s(1000)\" scans all parameters randomly, with\n"
                    "up to 1000 individuals. Empty: every active parameter within its bounds\n"
                    "(without bounds: its initialization range), 10000 points if scan_mode\n"
                    "draws them, otherwise the full grid: 100 points per floating-point\n"
                    "parameter, every value of an integer one and both of a boolean one,\n"
                    "whatever its size"
                ),
                setting(
                    "scan_mode",
                    &S::scan_mode,
                    "How the points are chosen. Options\n"
                    "random: each point draws every scanned parameter uniformly in its range\n"
                    "grid: the points of the full grid, each once\n"
                    "around_start: each point scatters every scanned parameter around the\n"
                    "   start individual: a numeric one normally distributed (scan_sigma),\n"
                    "   reflected at the ends of its range, a boolean one flipped with\n"
                    "   scan_flip_probability"
                ),
                setting(
                    "scan_sigma",
                    &S::scan_sigma,
                    "around_start: the standard deviation of each numeric parameter, a\n"
                    "fraction of its range (or, with scan_sigma_absolute, in its own\n"
                    "units); integers at least 0.5"
                ),
                setting(
                    "scan_sigma_absolute",
                    &S::scan_sigma_absolute,
                    "around_start: whether scan_sigma is in the parameters' own units (true)\n"
                    "or a fraction of each parameter's range (false). Use true when the bounds\n"
                    "are only nominal (e.g. +/-1e100)"
                ),
                setting(
                    "scan_flip_probability",
                    &S::scan_flip_probability,
                    "around_start: the probability with which each boolean parameter is\n"
                    "flipped"
                ),
                setting(
                    "max_failed_retries",
                    &S::max_failed_retries,
                    "How often a failed evaluation is evaluated again before the run ends\n"
                    "(0: the first failure ends the run)"
                )
            )
        );
    }

    /** @brief Refuses settings that do not fit (the base's check() first) */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GParameterScanSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }
};

/******************************************************************************/
/**
 * @brief An exhaustive / sampling parameter-space explorer (not an optimizer in the search-heuristic
 * sense): it evaluates a prescribed set of parameter combinations and reports the best one found.
 *
 * @details
 * A single registered individual defines the genome; it is duplicated and its scanned parameters are
 * overwritten with each combination to be tested. The setting scan_mode chooses how the points of
 * a specification are chosen (grid, random, around_start); a simple scan replaces the specification.
 *
 * @par Grid scan (scan_mode grid)
 * Each scanned coordinate \f$ j \f$ is given an (inclusive) range \f$ [l_j, u_j] \f$ and a step count
 * \f$ s_j \f$; its grid points are spread evenly over the range,
 * \f[
 *   x_{j,k} = l_j + (u_j - l_j)\,\frac{k}{s_j-1},\qquad k = 0,\dots,s_j-1
 * \f]
 * (integer coordinates round each \f$ x_{j,k} \f$ to the nearest integer; booleans always test both
 * \f$ \{\text{false}, \text{true}\} \f$, i.e. \f$ s_j=2 \f$). The Cartesian product of the per-coordinate
 * grids is enumerated odometer-style: the scan advances the first coordinate until it wraps, then carries
 * into the next, and terminates when the last coordinate wraps. It therefore evaluates exactly
 * \f[
 *   N = \prod_{j} s_j
 * \f]
 * combinations. Note that \f$ N \f$ grows @e exponentially with the number of scanned parameters: a mere
 * \f$ 4 \f$ values for each of \f$ 100 \f$ parameters is \f$ 4^{100} \approx 1.6\times10^{60} \f$
 * evaluations -- astronomically infeasible, which is the very reason search heuristics exist. Grid mode is
 * thus only practical for a handful of parameters and steps.
 *
 * @par Ranges and bounds
 * The range of a specification lies within the bounds of its parameter; a floating-point range may end
 * on the upper bound, which (the bounds being half open) is evaluated at the largest value below it.
 * A specification whose range leaves the bounds, or that names a parameter the individual does not
 * have, is refused when the run starts, in every mode.
 *
 * @par Random scan (scan_mode random, the default)
 * In random mode each scanned coordinate's value is instead drawn uniformly at random from its range on
 * every visit (floating point: \f$ [l_j, u_j) \f$; integer: the inclusive \f$ [l_j, u_j] \f$; boolean:
 * a fair coin). The per-coordinate step count then bounds how many random draws are taken, scattering
 * sample points throughout the chosen subspace.
 *
 * @par Scan around the start (scan_mode around_start)
 * The points scatter around the start individual: the first individual the scan is given, which is the
 * best of a population handed over by a preceding algorithm of a chain (individuals are handed over
 * best first). The number of points follows the rule of the random scan. On every visit a scanned
 * coordinate with the start value \f$ c_j \f$ takes
 * \f[
 *   x_j = c_j + \sigma_j z,\qquad z \sim N(0, 1),\qquad \sigma_j = \text{scan\_sigma}\,(u_j - l_j)
 * \f]
 * (with the setting scan_sigma_absolute, \f$ \sigma_j = \text{scan\_sigma} \f$ in the parameter's own
 * units -- the form to use when the bounds are only nominal, e.g. \f$ \pm 10^{100} \f$). An integer
 * coordinate uses \f$ \max(\sigma_j, 0.5) \f$ and is rounded to the nearest integer. A value outside the
 * range is reflected at its ends, as often as it overshoots, into \f$ [l_j, u_j) \f$ (floating point)
 * or \f$ [l_j, u_j] \f$ (integer), so even a start outside the range yields points within it. A
 * boolean coordinate is flipped with the probability scan_flip_probability.
 *
 * @par Simple scan
 * In simple-scan mode (the specification "s(N)" of the setting parameter_options) the per-parameter specification is ignored: the @e whole
 * individual is randomly (re-)initialized \f$ N \f$ times, sampling the entire active parameter space.
 *
 * @par Scan without a specification
 * With an empty setting parameter_options, every active parameter of the individual is scanned within
 * its declared bounds (floating point \f$ [l_j, u_j) \f$, integer \f$ [l_j, u_j] \f$, boolean both
 * values); a parameter without bounds is scanned within its declared initialization range, and an
 * integer one that can take a single value only is left as it is. In the modes that draw their points
 * (random, around_start), DEFAULTPARSCANPOINTS (10000) points are drawn, each of them drawing every
 * parameter anew. On a grid, the full grid is scanned, whatever its size: Genome::GPP_DEF_NSTEPS (100)
 * points per floating-point parameter, every value of an integer one and both of a boolean one. Around
 * the start, a parameter without bounds takes its standard deviation from its initialization range and
 * is not reflected (it has no bounds to be reflected at).
 *
 * In every mode the work is spread across iterations of the configured population size, the best result
 * seen is retained, and the run halts automatically once all combinations / samples have been evaluated.
 */
class GParameterScan // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOptimizationAlgorithmT<GParameterScan> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::access;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

public:
    // Identifiers consumed by the GOptimizationAlgorithmT scaffold to generate name_(),
    // getAlgorithmName_() and getAlgorithmMnemonic_().
    static constexpr std::string_view class_name = "GParameterScan";
    static constexpr std::string_view oa_algorithm_name = "Parameter Scan";
    static constexpr std::string_view oa_mnemonic = "ps";
    /**
     * @brief The personality traits getPersonalityTraits_() hands out: an individual only needs to
     * know its position in the population.
     */
    using personality_traits_type = GPositionPersonalityTraits;

private:
    /**
     * @brief Single declaration of this class'es local data members.
     *
     * The plain members are handled identically (plain assignment / direct compare / NVP) in serialize(),
     * load_() and compare_() -- including cycle_logic_halt_, which is persisted like the rest (it is reset
     * to false by init() at the start of each optimize() anyway, so persisting it is harmless and keeps
     * the handling uniform). The scan-parameter vectors b_cnt_ / int32_cnt_ / d_cnt_ / f_cnt_ (vectors of
     * std::shared_ptr<...ScanPar>) live here as well: their element types carry the Gemfony common
     * interface (clone_()/load_()/compare_()), so make_cloneable_container_member() deep-clones them on
     * load and compares them element-by-element through each scan parameter's compare_() -- no hand-written
     * tail is needed.
     */
    // The member list is written ONCE, in the static template helper below; the two localMembers()
    // overloads are trivial forwarders. self_type is deduced as GParameterScan or const GParameterScan, so
    // each member binds with the matching const-ness and make_member()/make_cloneable_container_member()
    // deduce accordingly.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("settings_", self.settings_),
            Gem::Common::make_member("simple_scan_items_", self.simple_scan_items_),
            Gem::Common::make_member("scans_performed_", self.scans_performed_),
            Gem::Common::make_member("cycle_logic_halt_", self.cycle_logic_halt_),
            Gem::Common::make_cloneable_container_member("b_cnt_", self.b_cnt_),
            Gem::Common::make_cloneable_container_member("int32_cnt_", self.int32_cnt_),
            Gem::Common::make_cloneable_container_member("d_cnt_", self.d_cnt_),
            Gem::Common::make_cloneable_container_member("f_cnt_", self.f_cnt_)
        );
    }

    // serialize(), load_(), compare_(), name_() and clone_() are all generated by the
    // Gem::Common::GReflectiveInterfaceT base (via GOptimizationAlgorithmT) from class_name and localMembers_().
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The default constructor */
    GParameterScan();
    /** @brief A standard copy constructor */
    GParameterScan(const GParameterScan &cp);
    /** @brief The destructor */
    ~GParameterScan() override = default;

    /** @brief The settings struct of this algorithm */
    using settings_type = GParameterScanSettings;
    /**
     * @brief The settings of this algorithm; a change takes effect at the start of the next run,
     * which checks them @return The settings
     */
    [[nodiscard]] settings_type &settings() override {
        return settings_;
    }
    /** @brief The settings of this algorithm @return The settings */
    [[nodiscard]] const settings_type &settings() const override {
        return settings_;
    }
    /**
     * @brief Checks settings (settings_type::check()) and takes them over
     * @param settings The settings
     */
    void setSettings(const settings_type &settings) {
        settings.check();
        settings_ = settings;
    }

    /**
     * @brief Retrieves the number of simple scans of the run (or 0, if disabled): an "s(N)" of the
     * setting parameter_options, read at the start of a new run
     */
    std::size_t getNSimpleScans() const;
    /** @brief Retrieves the number of scans performed so far */
    std::size_t getNScansPerformed() const;

protected:
    /***************************************************************************/
    // Virtual or overridden protected functions

private:
    /**
     * @brief Need-all algorithm: a missing or failed evaluation cannot be tolerated, so it submits
     * through courtier under full-success-or-fatal, a failed evaluation evaluated again up to
     * max_failed_retries times (a setting).
     * @return The full-success-or-fatal submission policy
     */
    Gem::Courtier::GSubmissionPolicy getSubmissionPolicy_() const override {
        auto policy = Gem::Courtier::GSubmissionPolicy::full_success_or_fatal();
        policy.max_failed_retries = settings_.max_failed_retries;
        return policy;
    }

protected:
    /** @brief Adds local configuration options to a GParserBuilder object */
    void addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) override;

    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceT base.

    /** @brief Resets the settings of this population to what was configured when the optimize()-call was issued */
    void resetToOptimizationStart_() override;

    /** @brief Does some preparatory work before the optimization starts */
    void init() override;
    /**
     * @brief Builds the run state of a new run: the parameters to be scanned and the count of
     * random scans
     */
    void initRunState_() override;
    /** @brief Does any necessary finalization work */
    void finalize() override;

    // name_(), clone_(), getAlgorithmName_(), getAlgorithmMnemonic_()
    // are generated by the GOptimizationAlgorithmT scaffold from the oa_* identifiers above.

    /***************************************************************************/

private:
    /***************************************************************************/
    // Virtual or overridden private functions

    /** @brief The actual business logic to be performed during each iteration. */
    std::tuple<double, double> cycleLogic_() override;
    /** @brief Triggers fitness calculation of a number of individuals */
    void evaluatePopulation_() override;

    /** @brief A custom halt criterion for the optimization, allowing to stop the loop when no items are left to be scanned */
    bool customHalt_() const override;

    /** @brief Resizes the population to the desired level and does some error checks */
    void adjustPopulation_() override;
    /** @brief The nominal size of the population: the setting population_size @return It */
    [[nodiscard]] std::size_t defaultPopulationSize_() const override;
    /** @brief Retrieve a GPersonalityTraits object belonging to this algorithm */
    std::shared_ptr<GPersonalityTraits> getPersonalityTraits_() const override;

    /**
     * @brief The evaluations of the next iteration: the population, or what is left of the scan
     * (exact)
     * @return The number of evaluations of the next iteration
     */
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override;

    /***************************************************************************/
    /**
     * @brief Writes a single scanned parameter into a value-channel vector at its encoded position.
     *
     * @tparam data_type The parameter value type held by the data point
     * @param data_point The scanned parameter (value + position)
     * @param data_vec The destination vector, written at data_point.pos
     */
    template <typename data_type>
    static void
    addDataPoint(const singleParameter<data_type> &data_point, std::vector<data_type> &data_vec) {
        // Check that we haven't exceeded the size of the data vector
        if(data_point.pos >= data_vec.size()) {
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer()
                << "Got position beyond end of data vector: " << data_point.pos << " / "
                << data_vec.size() << '\n'
            );
        }

        data_vec.at(data_point.pos) = data_point.value;
    }

    /***************************************************************************/
    /**
     * @brief Builds the parameters to be scanned from the setting parameter_options, or, if it is
     * empty, from the bounds of the first individual's parameters
     */
    void buildScanParameters_();
    /** @brief Builds the parameters to be scanned from the bounds of the first individual's parameters */
    void buildScanParametersFromBounds_();
    /** @brief Resets all parameter objects */
    void resetParameterObjects();

    /** @brief Adds new parameter sets to the population */
    void updateSelectedParameters();

    /** @brief Randomly re-initializes the work items (simple-scan mode) */
    void randomInitPopulation();

    /** @brief Retrieves the next available parameter set */
    std::shared_ptr<parSet> getParameterSet();

    /** @brief Switches to the next parameter set */
    bool switchToNextParameterSet();

    /** @brief Fills all parameter objects into the all_par_vec_ vector */
    void fillAllParVec();

    /** @brief Clears the all_par_vec_ vector */
    void clearAllParVec();

    bool cycle_logic_halt_ =
        false; ///< Temporary flag used to specify that the optimization should be halted

    std::vector<std::shared_ptr<GBScanPar>> b_cnt_; ///< Holds boolean parameters to be scanned
    std::vector<std::shared_ptr<GInt32ScanPar>>
        int32_cnt_; ///< Holds 32 bit integer parameters to be scanned
    std::vector<std::shared_ptr<GDScanPar>> d_cnt_; ///< Holds double values to be scanned
    std::vector<std::shared_ptr<GFScanPar>> f_cnt_; ///< Holds float values to be scanned

    /// transient: pointers to all parameter objects of a run, filled from the four lists above
    std::vector<std::shared_ptr<GScanParInterface>> all_par_cnt_;

    /**
     * The number of random scans of the entire parameter space of this run, an "s(N)" of the
     * setting parameter_options (0: the parameters are scanned individually)
     */
    std::size_t simple_scan_items_ = 0;
    std::size_t scans_performed_ =
        0; ///< Holds the number of processed items so far while a simple scan is performed

    /***************************************************************************/

    /** @brief Checks the settings (settings_type::check()) */
    void checkSettings_() const override {
        settings_.check();
    }

    settings_type settings_; ///< The settings of this algorithm
};

} /* namespace Gem::Geneva::OptimizationAlgorithms */
