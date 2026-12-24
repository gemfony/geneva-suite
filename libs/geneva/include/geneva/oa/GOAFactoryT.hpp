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
#include <cstddef>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

// Boost header files go here

// Geneva headers go here
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GFactoryT.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GProviderT.hpp"
#include "courtier/GCourtierEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GPluggableOptimizationMonitors.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/**
 * The files an algorithm is given by name, e.g. {"settings": "./ea1.json", "adaption": "./mut.json"}
 * for -a "ea(settings=./ea1.json, adaption=./mut.json)". Only the algorithm's factory knows the names
 * it takes (GOAFactoryT::fileNames()).
 */
using GAlgorithmFiles = std::map<std::string, std::filesystem::path>;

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
	  * The copy constructor
	  *
	  * @param cp Another GOAFactoryT object whose state (incl. the monitor) is deep-copied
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
	  * @param cp Another GOAFactoryT object whose state (incl. the monitor) is deep-copied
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
        return Gem::Common::ptrConversion<oa_type, target_type>(
            Gem::Common::GFactoryT<oa_type>::get()
        );
    }

    /***************************************************************************/
    /**
	  * Registers a monitor for the algorithms this factory produces. It is cloned here, and every
	  * algorithm gets a clone of its own, whichever call produces it: algorithms that run at the
	  * same time do not write one monitor. So @p monitor itself is never called. A monitor whose
	  * records are read after the run is registered with GOptimizer or with the algorithm, which
	  * call the object they are given.
	  *
	  * @param monitor The monitor (copied)
	  */
    void registerMonitor(const GMonitorBase &monitor) {
        pluggable_om_ = monitor.clone();
    }

    /***************************************************************************/
    /**
	  * Allows to reset the local pluggable optimization monitor
	  */
    void resetMonitors() {
        pluggable_om_.reset();
    }

    /***************************************************************************/
    /**
	  * Gives access to the mnemonic describing an algorithm
	  *
	  * @return The short mnemonic identifying the algorithm (e.g. "ea")
	  */
    [[nodiscard]] std::string mnemonic() const override = 0;

    /***************************************************************************/
    /**
	  * Gives access to a clear-text description of an algorithm
	  *
	  * @return A human-readable, clear-text name of the algorithm
	  */
    [[nodiscard]] virtual std::string algorithmName() const = 0;

    /***************************************************************************/
    /**
	  * The provider interface's spelling of algorithmName(). Final, so the algorithm's clear-text name
	  * has exactly one author-supplied source (algorithmName()) no matter which of the two names a
	  * caller uses.
	  *
	  * @return A human-readable, clear-text name of the algorithm
	  */
    [[nodiscard]] std::string name() const final {
        return this->algorithmName();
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
        copy->setConfigFile(settings_file);
        return copy->get();
    }

    /***************************************************************************/
    /**
     * The names of the files an algorithm of this factory takes (GAlgorithmFiles): its settings
     * file, "settings", and those a derived factory adds
     *
     * @return The names
     */
    [[nodiscard]] virtual std::vector<std::string> fileNames() const {
        return {"settings"};
    }

    /***************************************************************************/
    /**
     * Refuses a name of @p files that fileNames() does not have, naming those it has
     *
     * @param files The files
     */
    void checkFileNames(const GAlgorithmFiles &files) const {
        const std::vector<std::string> names = this->fileNames();
        for(const std::string &name : files | std::views::keys) {
            Gem::Common::checkThat(
                std::ranges::contains(names, name),
                std::format(
                    R"(The algorithm "{}" takes no file named "{}"; it takes {})",
                    this->mnemonic(),
                    name,
                    names | std::views::join_with(std::string(", ")) |
                        std::ranges::to<std::string>()
                )
            );
        }
    }

    /***************************************************************************/
    /**
     * Hands out a configured algorithm with the files given by name: the settings from "settings"
     * (provideFrom(); without it, this factory's own file), every other file as the factory's
     * takeFiles_() says. A name fileNames() does not have is refused.
     *
     * @param files The files, by name
     * @return A shared pointer to a newly created, configured algorithm
     */
    std::shared_ptr<oa_type> provideWith(const GAlgorithmFiles &files) {
        this->checkFileNames(files);
        const auto settings = files.find("settings");
        std::shared_ptr<oa_type> alg =
            settings == files.end() ? this->provide() : this->provideFrom(settings->second);
        this->takeFiles_(*alg, files);
        return alg;
    }

protected:
    /***************************************************************************/
    /**
     * Hands a freshly produced algorithm the files besides its settings (provideWith()); the
     * default takes none
     *
     * @param alg The algorithm
     * @param files The files, by name, checked against fileNames()
     */
    virtual void takeFiles_(
        [[maybe_unused]] oa_type &alg,
        [[maybe_unused]] const GAlgorithmFiles &files
    ) const { /* nothing */
    }

    /***************************************************************************/
    /**
      * Triggers the creation of objects of the desired type with the preset
      * parallelization mode. An empty product is refused by GFactoryT::get_() with GException.
      *
      * @return An object of the desired algorithm type
      */
    std::unique_ptr<oa_type> get_() override {
        // Retrieve a work item using the methods implemented in our parent class
        std::unique_ptr<oa_type> p_alg = Gem::Common::GFactoryT<oa_type>::get_();
        // Not empty: GFactoryT::get_() refuses an empty product before configureProduct_() sees it

        // Check if any pluggable optimization monitor was registered. If so,
        // load it into the optimization algorithm
        if(pluggable_om_) {
            p_alg->registerMonitor(pluggable_om_->clone());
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
	  * Checks the settings the algorithm read from its configuration file
	  *
	  * @param p The freshly produced algorithm
	  */
    void configureProduct_(std::unique_ptr<oa_type> &p) override {
        p->checkSettings();
    }

    /***************************************************************************/

    /// The monitor whose clones the products get; empty if none is registered
    std::unique_ptr<GMonitorBase> pluggable_om_;

private:
    /***************************************************************************/
    /**
     * @brief The single declaration of the members the copy operations copy (the monitor is
     * deep-cloned).
     * @return A tuple of named member references
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeCloneableMember("pluggable_om_", self.pluggable_om_)
        );
    }

    /***************************************************************************/
    /**
     * @brief Copies the member list; used by both copy operations
     * @param cp The factory to copy from
     */
    void copyMembers_(const GOAFactoryT<oa_type> &cp) {
        Gem::Common::loadMembers(this->localMembers_(), cp.localMembers_());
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
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
