/**
 * @file GOAFactoryT.hpp
 */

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

// Standard header files go here
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>

// Boost header files go here

// Geneva headers go here
#include "common/GCommandLineParser.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GFactoryT.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GProviderT.hpp"
#include "common/GSettings.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GPluggableOptimizationMonitors.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief The limits of a run that the command line of a program gives the algorithms of one kind
 * (GOAFactoryT): each is set only when its option is given, and then overrides the algorithm's
 * setting of the same meaning. The options are named after the algorithm's mnemonic,
 * "<mnemonic>MaxIterations" and so on (registerCLSettings() with the mnemonic as prefix).
 */
struct GOACommandLineSettings {
    std::optional<std::uint32_t> max_iteration; ///< The maximum number of iterations (0: none)
    std::optional<std::uint32_t> max_stall_iteration; ///< The maximum number of stalls (0: none)
    std::optional<std::chrono::seconds> max_seconds;  ///< The maximum duration (0: none)
    std::optional<std::uint64_t> max_evaluations; ///< The maximum number of evaluations (0: none)

    /**
     * @brief The description of the options; their help texts name the mnemonic, so the
     * description is built for it
     * @param mn The mnemonic of the algorithm
     * @return The description
     */
    static Gem::Common::GSettingsListT<GOACommandLineSettings> settings(const std::string &mn) {
        using S = GOACommandLineSettings;
        using Gem::Common::setting;
        const std::string tag = "\t[FactoryT / " + mn + "] ";
        Gem::Common::GSettingsListT<S> list;
        list.add(setting(
                     "MaxIterations",
                     &S::max_iteration,
                     tag + "The maximum allowed number of iterations or 0 to disable limit"
        )
                     .hidden());
        list.add(setting(
                     "MaxStallIterations",
                     &S::max_stall_iteration,
                     tag + "The maximum allowed number of stalled iterations or 0 to disable limit"
        )
                     .hidden());
        list.add(setting(
                     "MaxSeconds",
                     &S::max_seconds,
                     tag + "The maximum allowed duration in seconds or 0 to disable limit"
        )
                     .hidden());
        list.add(setting(
                     "MaxEvaluations",
                     &S::max_evaluations,
                     tag + "The maximum allowed number of evaluations or 0 to disable limit"
        )
                     .hidden());
        return list;
    }

    /** @brief Compares two sets of options @return Whether they are equal */
    bool operator==(const GOACommandLineSettings &) const = default;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class is a specialization of the GFactoryT<> class for optimization algorithms.
 *
 * It is at the same time the mnemonic-keyed *provider* the global algorithm store holds: an
 * optimization-algorithm factory IS the thing that hands out algorithms by mnemonic, so it implements
 * Gem::Common::GProviderT directly rather than being wrapped in a separate provider adapter. That makes the
 * registration seam a single one: a built-in algorithm (GInitializerT, at static init) and a runtime-loaded
 * algorithm module (oaManifest() -> GModuleLoader) both put the very same object -- this factory -- into the
 * store under its mnemonic (registerOptimizationAlgorithm()).
 *
 * @tparam oa_type The concrete optimization-algorithm type this factory produces
 */
template <typename oa_type>
class GOAFactoryT // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GFactoryT<oa_type>
  , public Gem::Common::GProviderT<oa_type> {
public:
    /***************************************************************************/
    // Let the audience know what type of algorithm will be produced
    using pType = oa_type;

    /***************************************************************************/
    // Deleted default constructor
    GOAFactoryT() = delete;

    /***************************************************************************/
    /**
	  * Initialization with the name of a config file
	  *
	  * @param config_file The path to the configuration file describing the algorithm
	  */
    explicit GOAFactoryT(std::filesystem::path const &config_file)
      : Gem::Common::GFactoryT<oa_type>(config_file) { /* nothing */
    }

    /***************************************************************************/
    /**
	  * A constructor which adds a content creation function
	  *
	  * @param config_file The path to the configuration file describing the algorithm
	  * @param content_creator_ptr A factory that produces the individuals used to populate the algorithm
	  */
    GOAFactoryT(
        std::filesystem::path const &config_file,
        std::shared_ptr<Gem::Common::GFactoryT<Genome::GGenome>> content_creator_ptr
    )
      : Gem::Common::GFactoryT<oa_type>(config_file)
      , content_creator_ptr_(std::move(content_creator_ptr)) { /* nothing */
    }

    /***************************************************************************/
    /**
	  * The copy constructor
	  *
	  * @param cp Another GOAFactoryT object whose state (incl. content creator and monitor) is deep-copied
	  */
    GOAFactoryT(const GOAFactoryT<oa_type> &cp)
      : Gem::Common::GFactoryT<oa_type>(cp) {
        this->copyMembers_(cp);
    }

    /***************************************************************************/
    /**
	  * The copy assignment. The class is abstract, so it cannot copy-construct a temporary; it assigns
	  * the base and copies the members as the copy constructor does.
	  *
	  * @param cp Another GOAFactoryT object whose state (incl. content creator and monitor) is deep-copied
	  * @return A reference to this object
	  */
    GOAFactoryT &operator=(const GOAFactoryT<oa_type> &cp) {
        if(this != &cp) {
            Gem::Common::GFactoryT<oa_type>::operator=(cp);
            this->copyMembers_(cp);
        }
        return *this;
    }

    /***************************************************************************/
    /**
	  * The destructor
	  */
    ~GOAFactoryT() override = default;

    /***************************************************************************/
    /**
	  * Registers local command line options with the program's parser. These are options
	  * common to all implemented algorithms. The command line parameter, however, needs to be
	  * specific to a given algorithm, so we can select which algorithm should receive which
	  * option. This happens with the help of the small mnemonic assigned to each algorithm
	  * (e.g. "ea" for evolutionary algorithms). In order not to "clutter" the output, the options
	  * are hidden and listed only by --showAll.
	  *
	  * @param gpb The parser of the program's command line
	  */
    void addCLOptions(Gem::Common::GParserBuilder &gpb) override {
        const std::string mn = this->getMnemonic();
        Gem::Common::registerCLSettings(gpb, cl_, GOACommandLineSettings::settings(mn), mn);
    }

    /***************************************************************************/
    /**
	  * Produces a freshly configured algorithm and converts it to a given target type -- the way to
	  * an algorithm through a factory. Without a template argument it returns the algorithm as
	  * oa_type, so get() means the same through this factory as through its GFactoryT<oa_type> base.
	  * Throws if production yields nothing (see GFactoryT::get_()); without NDEBUG also if the
	  * conversion is unsuccessful.
	  *
	  * @tparam target_type The type the produced algorithm should be converted to (oa_type by default)
	  * @return The produced algorithm converted to target_type, owned by the caller alone
	  */
    template <typename target_type = oa_type>
    std::unique_ptr<target_type> get() {
        return Gem::Common::g_ptr_conversion<oa_type, target_type>(
            Gem::Common::GFactoryT<oa_type>::get()
        );
    }

    /***************************************************************************/
    /**
	  * Allows to register a content creator
	  *
	  * @param cc_ptr A factory that produces the individuals used to populate the algorithm; must be non-empty
	  */
    void
    registerContentCreator(const std::shared_ptr<Gem::Common::GFactoryT<Genome::GGenome>> &cc_ptr) {
        if(not cc_ptr) {
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer() << "Tried to register an empty pointer" << '\n'
            );
        }

        content_creator_ptr_ = cc_ptr;
    }

    /***************************************************************************/
    /**
	  * Allows to register a pluggable optimization monitor
	  *
	  * @param pluggable_om The pluggable optimization monitor to register; must be non-empty
	  */
    void registerPluggableOM(const std::shared_ptr<GBasePluggableOM> &pluggable_om) {
        if(pluggable_om) {
            pluggable_om_ = pluggable_om;
        }
        else {
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer()
                << "Tried to register empty pluggable optimization monitor" << '\n'
            );
        }
    }

    /***************************************************************************/
    /**
	  * Allows to reset the local pluggable optimization monitor
	  */
    void resetPluggableOM() {
        pluggable_om_.reset();
    }

    /***************************************************************************/
    /**
	  * Gives access to the mnemonic describing an algorithm
	  *
	  * @return The short mnemonic identifying the algorithm (e.g. "ea")
	  */
    [[nodiscard]] std::string getMnemonic() const override = 0;

    /***************************************************************************/
    /**
	  * Gives access to a clear-text description of an algorithm
	  *
	  * @return A human-readable, clear-text name of the algorithm
	  */
    [[nodiscard]] virtual std::string getAlgorithmName() const = 0;

    /***************************************************************************/
    /**
	  * The provider interface's spelling of getAlgorithmName(). Final, so the algorithm's clear-text name
	  * has exactly one author-supplied source (getAlgorithmName()) no matter which of the two names a
	  * caller uses.
	  *
	  * @return A human-readable, clear-text name of the algorithm
	  */
    [[nodiscard]] std::string getName() const final {
        return this->getAlgorithmName();
    }

    /***************************************************************************/
    /**
	  * Hands out a freshly configured algorithm -- the provider interface's spelling of the factory's
	  * get(). Every call re-reads the configuration file and bumps the instance id, which is what
	  * algorithm chaining (e.g. "ea,gd,swarm") relies on. The provider interface hands out shared
	  * pointers, so the factory's sole-owner product is converted here.
	  *
	  * @return A shared pointer to a newly created, configured optimization algorithm
	  */
    std::shared_ptr<oa_type> provide() override {
        return Gem::Common::GFactoryT<oa_type>::get();
    }

    /***************************************************************************/
    /**
	  * Hands out a configured algorithm whose settings come from another file than this factory's:
	  * a copy of the factory (clone()) is re-keyed to @p settings_file and produces it, so this
	  * factory and its cached configuration stay as they are. As for every settings file, an absent
	  * one is written with the defaults and a present one is read.
	  *
	  * @param settings_file The algorithm's settings file
	  * @return A shared pointer to a newly created algorithm, configured from @p settings_file
	  */
    std::shared_ptr<oa_type> provideFrom(std::filesystem::path const &settings_file) const {
        auto const copy = this->clone();
        copy->setConfigFile(settings_file.string());
        return copy->get();
    }

    /***************************************************************************/
    /**
	  * The limits of a run given on the command line (or set in code, as the command line would):
	  * each one set overrides the setting of the same meaning of every algorithm this factory
	  * produces.
	  *
	  * @return The limits
	  */
    [[nodiscard]] GOACommandLineSettings &commandLineSettings() {
        return cl_;
    }
    /**
	  * The limits of a run given on the command line (see the non-const overload)
	  *
	  * @return The limits
	  */
    [[nodiscard]] const GOACommandLineSettings &commandLineSettings() const {
        return cl_;
    }

protected:
    /***************************************************************************/
    /**
      * Triggers the creation of objects of the desired type with the preset
      * parallelization mode. An empty product is refused by GFactoryT::get_() with gem_exception.
      *
      * @return An object of the desired algorithm type
      */
    std::unique_ptr<oa_type> get_() override {
        // Retrieve a work item using the methods implemented in our parent class
        std::unique_ptr<oa_type> p_alg = Gem::Common::GFactoryT<oa_type>::get_();
        // Not empty: GFactoryT::get_() refuses an empty product before postProcess_() sees it

        // If we have been given a factory function for individuals, fill the object with data
        if(
            content_creator_ptr_
        ) { // Has a content creation object been registered ? If so, add individuals to the population
            for(std::size_t ind = 0; ind < p_alg->getDefaultPopulationSize(); ind++) {
                std::unique_ptr<Genome::GGenome> const p_ind = (*content_creator_ptr_)();
                if(not p_ind) { // No valid item received, the factory has run empty
                    break;
                }
                p_alg->push_back(p_ind->clone());
            }
        }

        // Check if any pluggable optimization monitor was registered. If so,
        // load it into the optimization algorithm
        if(pluggable_om_) {
            p_alg->registerPluggableOM(pluggable_om_);
        }

        // Return the filled object to the audience
        return p_alg;
    }

    /***************************************************************************/
    /**
	  * Allows to describe configuration options
	  *
	  * @param gpb A reference to the parser-builder that collects the configuration options
	  */
    void describeLocalOptions_(Gem::Common::GParserBuilder &gpb) override {
        /* nothing */
    }

    /***************************************************************************/
    /**
	  * Allows to act on the configuration options received from the configuration file or from the command line
	  *
	  * @param p The freshly produced algorithm onto which the command-line limits are applied
	  */
    void postProcess_(std::unique_ptr<oa_type> &p) override {
        auto &settings = p->settings();
        if(cl_.max_iteration) {
            settings.max_iteration = *cl_.max_iteration;
        }
        if(cl_.max_stall_iteration) {
            settings.max_stall_iteration = *cl_.max_stall_iteration;
        }
        if(cl_.max_seconds) {
            settings.max_duration = Gem::Common::GHmsDuration{*cl_.max_seconds};
        }
        if(cl_.max_evaluations) {
            settings.max_evaluations = *cl_.max_evaluations;
        }

        // The settings read from the configuration file, with the limits of the command line
        p->checkSettings();
    }

    /***************************************************************************/

    std::shared_ptr<Gem::Common::GFactoryT<Genome::GGenome>>
        content_creator_ptr_; ///< Holds an object capable of producing objects of the desired type
    std::shared_ptr<GBasePluggableOM>
        pluggable_om_; // A user-defined means for information retrieval

private:
    /***************************************************************************/
    /**
     * @brief The single declaration of the members the copy operations copy (the monitor is
     * deep-cloned). The content creator is not in it: a GFactoryT has its own clone(), which no member
     * policy calls, so copyMembers_() clones it by hand.
     * @return A tuple of named member references
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("cl_", self.cl_),
            Gem::Common::make_cloneable_member("pluggable_om_", self.pluggable_om_)
        );
    }

    /***************************************************************************/
    /**
     * @brief Copies the member list and deep-clones the content creator; used by both copy operations
     * @param cp The factory to copy from
     */
    void copyMembers_(const GOAFactoryT<oa_type> &cp) {
        Gem::Common::g_load_members(this->localMembers_(), cp.localMembers_());
        content_creator_ptr_ = cp.content_creator_ptr_ ? cp.content_creator_ptr_->clone() : nullptr;
    }

    /***************************************************************************/
    /**
     * @brief Creates an algorithm object of this type.
     *
     * The argument is the parser builder used to register the object's configuration options.
     *
     * @return A freshly created algorithm object
     */
    std::unique_ptr<oa_type> getObject_(Gem::Common::GParserBuilder &) override = 0;

    /***************************************************************************/

    GOACommandLineSettings cl_; ///< The limits of a run given on the command line
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
