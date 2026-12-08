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
#include <iostream>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

// Geneva headers go here
#include "common/GArchiveNamed.hpp" // archiveNamed (named-member emitter)
#include "common/GCommonInterfaceT.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"

namespace Gem::Geneva::Genome {

/**
 * The number of steps of a parameter whose specification gives none, and the number of grid points
 * per floating-point parameter of a parameter scan without a specification of its own
 */
inline constexpr std::size_t GPP_DEFAULT_N_STEPS = 100;

/******************************************************************************/
/**
 * This class holds common properties of supported parameters in the context
 * of parameter scans. This is targeted at float, double, integer and boolean
 * parameter types. Note that particularly the nSteps variable can have different
 * meanings for different types. E.g., for double variables it may stand for the
 * number of steps from the lower (inclusive) to the upper (exclusive) boundary
 * OR the number of random values picked from this range, whereas for booleans
 * it may only signify the latter. Note that we have given this class the standard
 * Gemfony interface, so that we may serialize it more easily as part of some
 * other classes.
 *
 * @tparam par_type The parameter type described by this spec (e.g. float, double, std::int32_t or bool)
 */
template <typename par_type>
class GParPropSpecT // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GCommonInterfaceT<GParPropSpecT<par_type>> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;

    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        using Gem::Common::archiveNamed;
        archiveNamed(ar, "index", index);
        archiveNamed(ar, "lowerBoundary", lower_boundary);
        archiveNamed(ar, "upperBoundary", upper_boundary);
        archiveNamed(ar, "nSteps", n_steps);
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /***************************************************************************/
    /**
	  * @brief The (trivial) default constructor. Class members are initialized in the
	  * class body.
	  */
    GParPropSpecT() = default;

    /***************************************************************************/
    /**
	  * @brief The copy constructor
	  *
	  * @param cp Another GParPropSpecT object whose contents are copied into this one
	  */
    GParPropSpecT(const GParPropSpecT<par_type> &cp) = default;

    /***************************************************************************/
    /**
	  * @brief The standard destructor
	  * */
    ~GParPropSpecT() override = default;

    /***************************************************************************/
    /**
	  * @brief Swaps the contents of this object with another GParPropSpecT
	  *
	  * @param b The other GParPropSpecT whose data members are exchanged with this object's
	  */
    void swap(GParPropSpecT<par_type> &b) noexcept {
        std::size_t index_c = b.index;
        b.index = this->index;
        this->index = index_c;
        par_type lower_boundary_c = b.lower_boundary;
        b.lower_boundary = this->lower_boundary;
        this->lower_boundary = lower_boundary_c;
        par_type upper_boundary_c = b.upper_boundary;
        b.upper_boundary = this->upper_boundary;
        this->upper_boundary = upper_boundary_c;
        std::size_t n_steps_c = b.n_steps;
        b.n_steps = this->n_steps;
        this->n_steps = n_steps_c;
    }

    /***************************************************************************/
    // Data ...

    std::size_t index = 0; ///< The position of the parameter in the value channel of its type
    par_type lower_boundary = par_type(0); ///< The lower boundary for the parameter scan
    par_type upper_boundary = par_type(1); ///< The upper boundary for the parameter scan
    std::size_t n_steps =
        10; ///< The number of steps from the lower boundary to the upper boundary (or possibly the number of random values from this parameter range, depending on the scan mode and parameter type)

protected:
    /************************************************************************/
    /**
     * @brief The single declaration of this class'es local data members. load_() and
     * compare_() are derived from it, so the member list lives in one place.
     *
     * @return A tuple of named members (mutable references) bundling index, lowerBoundary, upperBoundary and nSteps
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("index", self.index),
            Gem::Common::makeMember("lowerBoundary", self.lower_boundary),
            Gem::Common::makeMember("upperBoundary", self.upper_boundary),
            Gem::Common::makeMember("nSteps", self.n_steps)
        );
    }

    /************************************************************************/
    /**
	  * @brief Loads the data of another object into this one
	  *
	  * @param cp A pointer to another GParPropSpecT<par_type> object whose data is copied into this one
	  */
    void load_(const GParPropSpecT<par_type> *cp) override {
        // Check that we are dealing with a GParPropSpecT<T> reference independent of this object and convert the pointer
        const GParPropSpecT<par_type> *p_load = Gem::Common::convertAndCompare(cp, this);

        // No parent class with loadable data

        // Load local data, derived from the single localMembers_() declaration
        Gem::Common::loadMembers(this->localMembers_(), p_load->localMembers_());
    }

    /***************************************************************************/
    /** @brief Allow access to this classes compare_ function */
    friend void Gem::Common::compareBase<GParPropSpecT<par_type>>(
        GParPropSpecT<par_type> const &,
        GParPropSpecT<par_type> const &,
        Gem::Common::GToken &
    );

    /***************************************************************************/
    /**
     * @brief Checks for compliance with expectations with respect to another object
     * of the same type. This function ensures the well-formedness of the
     * compare hierarchy in derived classes.
     *
     * @param cp A constant reference to another GParPropSpecT object to compare against
     * @param e The expected outcome of the comparison (e.g. equality or inequality)
     * @param limit The maximum allowed deviation for floating point comparisons
     */
    void compare_(
        const GParPropSpecT<par_type> &cp // the other object
        ,
        const Gem::Common::Expectation &e // the expectation for this object, e.g. equality
        ,
        const double &limit // the limit for allowed deviations of floating point types
    ) const override {
        using namespace Gem::Common;

        // Check that we are dealing with a GParPropSpecT reference independent of this object and convert the pointer
        const GParPropSpecT<par_type> *p_load = Gem::Common::convertAndCompare(cp, this);

        Gem::Common::GToken token("parPropSpec<T>", e, limit);

        // Compare our parent data ...
        Gem::Common::compareBase<GCommonInterfaceT<GParPropSpecT<par_type>>>(*this, *p_load, token);

        // ... and then the local data, derived from the single localMembers_() declaration
        Gem::Common::compareMembers(this->localMembers_(), p_load->localMembers_(), token);

        // React on deviations from the expectation
        token.evaluate();
    }

    /** @brief Performs self tests that are expected to succeed. This is needed for testing purposes */
    /** @brief Performs self tests that are expected to fail. This is needed for testing purposes */

private:
    /***************************************************************************/
    /**
	  * @brief Emits a name for this class / object
	  *
	  * @return The string identifier of this class ("GParPropSpecT<T>")
	  */
    [[nodiscard]] std::string name_() const override {
        return std::string{"parPropSpec<T>"};
    }

    /************************************************************************/
    /**
	  * @brief Creates a deep clone of this object
	  *
	  * @return A pointer to a newly allocated, independent copy of this object (caller takes ownership)
	  */
    [[nodiscard]] GParPropSpecT<par_type> *clone_() const override {
        return new GParPropSpecT<par_type>(*this);
    }
};

/******************************************************************************/
/**
 * @brief This struct holds all information relating to "simple" parameter scans, i.e.
 * parameter scans, where all variables are varied randomly. Currently the only
 * data component is the number of items to be scanned.
 */
struct SimpleScanSpec {
    std::size_t n_items;
};

/******************************************************************************/
/**
 * @brief A simple output operator, mostly for debugging purposes
 *
 * @tparam par_type The parameter type of the GParPropSpecT being emitted
 * @param o A reference to the output stream the object is written to
 * @param s The GParPropSpecT object to be emitted
 * @return A reference to the (modified) output stream o, to allow chaining
 */
template <typename par_type>
std::ostream &operator<<(std::ostream &o, const GParPropSpecT<par_type> &s) {
    o << "index         = " << s.index << '\n'
      << "lowerBoundary = " << s.lower_boundary << '\n'
      << "upperBoundary = " << s.upper_boundary << '\n'
      << "nSteps        = " << s.n_steps << '\n';

    return o;
}

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */

/******************************************************************************/

namespace Gem::Geneva::Genome {

/******************************************************************************/
/**
 * @brief This class accepts a "raw" parameter description, parses it and provides
 * functions to access individual parameter properties. This is used by parameter
 * scans to parse a string holding informations about the variables to be scanned
 * (including ranges and steps). Note that this class is meant for setup purposes
 * only and thus cannot be serialized (nor can it be copied).
 */
class GParameterPropertyParser {
public:
    /** @brief The deleted copy constructor -- this class must not be copied */
    GParameterPropertyParser(const GParameterPropertyParser &) = delete;
    /**
     * @brief The deleted copy-assignment operator -- this class must not be assigned
     * @return (deleted, never returns)
     */
    GParameterPropertyParser &operator=(const GParameterPropertyParser &) = delete;

    /** @brief The default constructor -- deleted, as a raw description string is mandatory */
    GParameterPropertyParser() = delete;
    /** @brief The standard constructor -- assignment of the "raw" parameter property string */
    explicit GParameterPropertyParser(std::string rw);
    /** @brief The destructor */
    ~GParameterPropertyParser() = default;

    /** @brief Retrieves the raw parameter description */
    [[nodiscard]] std::string rawParameterDescription() const;
    /** @brief Allows to check whether parsing has already taken place */
    [[nodiscard]] bool isParsed() const;

    /** @brief Allows to reset the internal structures and to parse a new parameter string */
    void setNewParameterDescription(std::string raw);

    /** @brief Initiates parsing of the raw string */
    void parse();

private:
    /** @brief Tokenizes raw_ into (type, content) fragments of the form type'('content')'. */
    [[nodiscard]] std::vector<std::pair<char, std::string>> tokenizeRaw() const;
    /** @brief Applies one parsed (type, content) fragment to the matching per-type spec vector. */
    void applyFragment(char type, std::string const &content);
    /** @brief applyFragment() 'b' branch: parse a boolean parameter-scan spec (bounds / nSteps). */
    void applyBoolFragment(std::vector<std::string> const &tok, std::string const &content);

public:
    /** @brief Retrieve the number of "simple scan" items */
    [[nodiscard]] std::size_t nSimpleScanItems() const;

    /***************************************************************************/
    /**
	  * @brief This function returns a set of const_iterators that allow to retrieve
	  * the information from the parsers. Note that these iterators may go out
	  * of scope, if a new parameter description is supplied to this class.
	  *
	  * The first tuple-entry allows you to access all parameter entries. When the
	  * function is called, it is set to the start of the vector. The second tuple
	  * entry is set to the vector end.
	  *
	  * The function will throw if parsing hasn't happened yet.
	  *
	  * One implementation serves all supported parameter types (double / float / std::int32_t /
	  * bool) -- the matching spec vector is selected at compile time; an unsupported type is
	  * rejected at compile time.
	  *
	  * @tparam par_type The parameter type whose specification iterators are requested
	  * @return A tuple holding the begin and end const_iterators of the matching spec vector
	  */
    template <typename par_type>
    [[nodiscard]] std::tuple<
        typename std::vector<GParPropSpecT<par_type>>::const_iterator,
        typename std::vector<GParPropSpecT<par_type>>::const_iterator>
    iterators() const {
        // Make sure parsing has happened.
        if(not parsed_) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "Tried to retrieve iterators when parsing hasn't happened yet" << '\n'
            );
        }

        const auto &vec = [this] -> const auto & {
            if constexpr(std::is_same_v<par_type, double>) {
                return d_spec_vec_;
            }
            else if constexpr(std::is_same_v<par_type, float>) {
                return f_spec_vec_;
            }
            else if constexpr(std::is_same_v<par_type, std::int32_t>) {
                return i_spec_vec_;
            }
            else if constexpr(std::is_same_v<par_type, bool>) {
                return b_spec_vec_;
            }
            else {
                static_assert(
                    false,
                    "GParameterPropertyParser::iterators<par_type>: unsupported parameter type"
                );
            }
        }();

        return {vec.begin(), vec.end()};
    }

private:
    /***************************************************************************/

    std::string raw_; ///< Holds the "raw" parameter description
    bool parsed_;     ///< Indicates whether the raw_ string has already been parsed

    std::vector<SimpleScanSpec> s_spec_vec_; ///< Holds parameter specifications for simple scans
    std::vector<GParPropSpecT<double>>
        d_spec_vec_; ///< Holds parameter specifications for double values
    std::vector<GParPropSpecT<float>>
        f_spec_vec_; ///< Holds parameter specifications for float values
    std::vector<GParPropSpecT<std::int32_t>>
        i_spec_vec_; ///< Holds parameter specifications for integer values
    std::vector<GParPropSpecT<bool>>
        b_spec_vec_; ///< Holds parameter specifications for boolean values
};

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
