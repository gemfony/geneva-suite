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

// Standard header files go here
#include <exception>
#include <iostream>
#include <string_view>

// Boost header files go here

// Geneva headers go here
#include "geneva/genome/GGenome.hpp"
#include "weft/GArchivePolymorphic.hpp"

namespace Gem::Geneva::Genome {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * The sole CRTP base a concrete flat individual derives. It is a thin adaptor over the GReflectiveInterfaceT
 * mixin (with GGenome as the parent, so the generated clone_ returns the hierarchy root): clone_, name_,
 * load_, compare_ and serialize are all GENERATED, so a minimal flat individual is just a constructor that
 * builds its genome, an evaluate(), the marker `static constexpr bool genome_only = true;` and a
 * class_name of its own.
 *
 * The class_name is required (a compile-time check in the destructor names the line to write).
 * GGenomeT registers derived_type for checkpoints and the network under its class_name, during the
 * static initialization of the program (or of a module, when it is loaded): no registration line is
 * written. The class_name is therefore unique among the problem classes of a program; a class template
 * builds one per instantiation with Gem::Common::templateClassName(). A second class with the same
 * class_name ends the program at start-up, naming both classes.
 *
 * Because GGenome holds all genome state generically, a genome-only individual adds no members of its own.
 * It opts into GGenomeT's generated empty member list by declaring the marker
 * `static constexpr bool genome_only = true;`. An individual that genuinely carries extra (non-genome)
 * members instead declares its OWN localMembers_(), listing them. A leaf that does NEITHER is a compile
 * error (see localMembers_() below) -- so extra state can never be silently dropped from serialize/compare/load.
 *
 * A problem object is copied, never assigned: assignment is deleted (the base class refuses it anyway).
 * A new object is made with the copy constructor, a polymorphic copy with clone(), and the state of
 * another object of the same class is taken over with load().
 *
 * evaluate() reads the sizes of the genome from the genome (the number of values parameterValues<T>()
 * returns, countParameters<T>(), the values of a container), never from a constant of its own: the structure
 * belongs to the genome. parameterValues<T, N>() checks N on every call and throws when it differs.
 *
 * Usage (genome-only; the names of Gem::Geneva::Genome are written unqualified):
 * <!-- compiled: libs/geneva/docprograms/guide/class_comments.cpp [class-comment-genome-only] -->
 * @code
 *   class GMyIndividual : public GGenomeT<GMyIndividual> {
 *   public:
 *       static constexpr bool genome_only = true; // opt into the generated empty member list
 *       GMyIndividual() {
 *           GGenomeBuilder b;
 *           b.add<double>(Bounds{-10., 10.}).init(0.); // structure only; adaptors on the OA config
 *           this->setGenome(b.build());
 *       }
 *       static constexpr std::string_view class_name = "MyIndividual";
 *
 *   protected:
 *       [[nodiscard]] std::vector<double> evaluate() const override {
 *           return {this->parameterValues<double>().at(0)};
 *       }
 *   };
 * @endcode
 *
 * Usage (with extra state): declare localMembers_() listing the extra members (do NOT declare the marker),
 * e.g.
 * <!-- compiled: libs/geneva/docprograms/guide/class_comments.cpp [class-comment-extra-state] -->
 * @code
 *   friend struct Gem::Common::GReflectiveInterfaceAccess;
 *   template <typename self_type> auto localMembers_(this self_type &self) {
 *       return std::make_tuple(Gem::Common::makeMember("my_extra_", self.my_extra_));
 *   }
 * @endcode
 *
 * @tparam derived_type The concrete flat individual type (CRTP), supplying its constructor and evaluate()
 */
template <class derived_type>
class GGenomeT : public Gem::Common::GReflectiveInterfaceT<derived_type, GGenome> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /**
     * @brief A genome-only leaf carries no data beyond its genome, so it opts into this generated empty
     * member list by declaring the public marker `static constexpr bool genome_only = true;` (which
     * satisfies the requires-clause below; the older form `using genome_only = void;` does too). The
     * GReflectiveInterfaceT mixin then generates clone_ / name_ / load_ / compare_ /
     * serialize from it (serialize additionally emits baseObject<GGenome>; clone_ returns GGenome*
     * covariantly). A leaf that genuinely adds non-genome members declares its OWN localMembers_() instead
     * (which hides this one) and MUST NOT declare the marker.
     *
     * The requires-clause is the compile-time safety net: a stateful leaf that declares NEITHER the marker
     * NOR its own localMembers_() finds no viable localMembers_() at all -- this one is constrained out and
     * the GReflectiveInterfaceBaseT fallback is =deleted -- so GReflectiveInterfaceAccess::members() is ill-formed and the
     * class fails to compile, rather than silently dropping that state from serialize/compare/load. The
     * marker must be public: this base cannot see a derived-private nested type. Until C++26 member
     * reflection can enumerate members automatically, this opt-in marker is the only compile-time guard.
     */
    template <typename self_type>
        requires (
            requires { requires self_type::genome_only; } or
            requires { typename self_type::genome_only; }
        )
    auto localMembers_(this self_type &) {
        return std::make_tuple();
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief Inherit the GGenome constructors (default + n-fitness-criteria). */
    using Gem::Common::GReflectiveInterfaceT<derived_type, GGenome>::GReflectiveInterfaceT;

    GGenomeT() = default;
    GGenomeT(GGenomeT const &) = default;
    GGenomeT(GGenomeT &&) = default;
    GGenomeT &operator=(GGenomeT const &) = delete;
    GGenomeT &operator=(GGenomeT &&) = delete;

    /**
     * @brief The destructor. Every concrete derived_type instantiates it, and through it the
     * registration of derived_type for checkpoints and the network (archive_registration_).
     */
    ~GGenomeT() override {
        static_assert(
            &derived_type::class_name != &GGenome::class_name,
            "A class derived from GGenomeT declares a class_name of its own, unique among the "
            "problem classes of a program: static constexpr std::string_view class_name = "
            "\"MyProblem\"; (a class template: Gem::Common::templateClassName<\"MyProblem\", N>())"
        );
        static_assert(
            requires(derived_type &d) { Gem::Common::GReflectiveInterfaceAccess::members(d); },
            "A class derived from GGenomeT says what it adds to the genome: static constexpr bool "
            "genome_only = true; if the genome is all its state, or a localMembers_() of its own "
            "that lists its "
            "members (if that function is private, with friend struct "
            "Gem::Common::GReflectiveInterfaceAccess;)"
        );
        static_cast<void>(archive_registration_);
    }

private:
    // Weft's registration macro reads the tag of a class that names one
    template <typename T>
    friend constexpr std::string_view Gem::Weft::Detail::macroTag(std::string_view spelled);

    /**
     * @brief The tag under which derived_type travels in checkpoints and over the network.
     * @return derived_type's class_name
     */
    static constexpr std::string_view archiveTag() {
        return derived_type::class_name;
    }

    /**
     * @brief Registers derived_type for checkpoints and the network under archiveTag(). It runs
     * during the static initialization of the program, or of a module when it is loaded. A
     * second class with the same class_name ends the program there (std::terminate), after a
     * message on std::cerr that names both classes; nothing can catch a failure at that time.
     * @return true
     */
    static bool registerForArchives_() noexcept {
        try {
            Gem::Weft::registerArchivable<derived_type>(archiveTag());
        }
        catch(std::exception const &e) {
            std::cerr << e.what() << "A class derived from GGenomeT travels under its class_name \""
                      << archiveTag() << "\": give one of the two classes another class_name."
                      << '\n';
            std::terminate();
        }
        return true;
    }

    /** @brief Set once, by the registration of derived_type for checkpoints and the network */
    // NOLINTNEXTLINE(readability-identifier-naming): kept for what its initializer does at start-up
    static inline bool const archive_registration_ = registerForArchives_();
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
