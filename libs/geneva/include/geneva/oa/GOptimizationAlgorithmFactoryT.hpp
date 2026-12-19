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
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Geneva headers go here
#include "common/GParserBuilder.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GOAFactoryT.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * A scaffold for the per-algorithm factories, a class template of the algorithm it produces (not of
 * a derived factory, so no CRTP). It generates the boilerplate every standard
 * optimization-algorithm factory repeats: the three constructors (the default one derives the config
 * path "./config/<class_name>.json"), mnemonic() (= the algorithm's oa_mnemonic), algorithmName()
 * (= the algorithm's human-readable name) and getObject_() (construct the algorithm and register its
 * configuration options).
 *
 * For the great majority of algorithms that IS the whole factory, so the factory is nothing but this
 * instantiation and needs no name of its own -- every built-in algorithm is registered as
 *
 *   GOptimizationAlgorithmFactoryT<GFoo>
 *
 * in src/oa/GBuiltinAlgorithms.cpp. An algorithm that needs more -- a configureProduct_() step, say --
 * derives from the instantiation instead:
 *
 *   class GFooFactory : public GOptimizationAlgorithmFactoryT<GFoo> { ... };
 *
 * Either way the result is the provider the algorithm store holds -- GOAFactoryT implements
 * Gem::Common::GProviderT -- so registering it (GInitializerT for a built-in, oaManifest() for a module)
 * needs no wrapper of any kind.
 *
 * @tparam oa_type The concrete algorithm. Must expose the GOptimizationAlgorithmT identifiers
 *                 class_name, oa_algorithm_name and oa_mnemonic.
 */
template <typename oa_type>
class GOptimizationAlgorithmFactoryT // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOAFactoryT<GOptimizationAlgorithmBase> {
public:
    /** @brief The default constructor: derives the config-file path from the algorithm's class name. */
    GOptimizationAlgorithmFactoryT()
      : GOAFactoryT<GOptimizationAlgorithmBase>(
            Gem::Common::defaultConfigFile(oa_type::class_name)
        ) { /* nothing */
    }

    /**
     * @brief Initialization with the name of the config file.
     *
     * @param config_file Path to the JSON configuration file from which the algorithm's options are read.
     */
    explicit GOptimizationAlgorithmFactoryT(std::filesystem::path const &config_file)
      : GOAFactoryT<GOptimizationAlgorithmBase>(config_file) { /* nothing */
    }

    /**
     * @brief The copy constructor.
     *
     * The factory is copied member-wise (default copy).
     */
    GOptimizationAlgorithmFactoryT(const GOptimizationAlgorithmFactoryT &) = default;
    ~GOptimizationAlgorithmFactoryT() override = default;

    /**
     * @brief The command-line mnemonic describing this algorithm.
     *
     * @return The algorithm's mnemonic (oa_type::oa_mnemonic), the key it is registered under.
     */
    std::string mnemonic() const override {
        return std::string(oa_type::oa_mnemonic);
    }
    /**
     * @brief The clear-text name of this algorithm.
     *
     * @return The human-readable algorithm name taken from oa_type::oa_algorithm_name.
     */
    std::string algorithmName() const override {
        return std::string(oa_type::oa_algorithm_name);
    }

    /**
     * @brief A deep copy of this factory, for GOAFactoryT::provideFrom() (another settings file).
     *
     * @return A copy of this factory
     */
    std::shared_ptr<Gem::Common::GFactoryT<GOptimizationAlgorithmBase>> clone() const override {
        return std::make_shared<GOptimizationAlgorithmFactoryT<oa_type>>(*this);
    }

    /**
     * @brief The names of the files an algorithm of this type takes: "settings", and "adaption" for
     * an algorithm that adapts its population with an adaption configuration
     *
     * @return The names
     */
    [[nodiscard]] std::vector<std::string> fileNames() const override {
        if constexpr(TAKES_ADAPTION_FILE) {
            return {"settings", "adaption"};
        }
        return {"settings"};
    }

protected:
    /**
     * @brief Hands an adapting algorithm the rules of its adaption file, "adaption"
     *
     * @param alg The algorithm, of type oa_type
     * @param files The files, by name
     */
    void takeFiles_(GOptimizationAlgorithmBase &alg, const GAlgorithmFiles &files) const override {
        if constexpr(TAKES_ADAPTION_FILE) {
            if(const auto adaption = files.find("adaption"); adaption != files.end()) {
                dynamic_cast<oa_type &>(alg).setAdaptionRules(
                    std::make_shared<const GAdaptionRules>(adaption->second)
                );
            }
        }
    }

private:
    /** @brief Whether oa_type takes the rules of an adaption file (GParentChildAlgorithm::setAdaptionRules()) */
    static constexpr bool TAKES_ADAPTION_FILE =
        requires(oa_type &alg, std::shared_ptr<const GAdaptionRules> rules) {
            alg.setAdaptionRules(rules);
        };

    /**
     * @brief Creates the algorithm and registers its configuration options.
     *
     * @param gpb The parser builder onto which the new algorithm registers its configuration options.
     * @return A newly constructed algorithm of type oa_type, with its configuration options registered.
     */
    std::unique_ptr<GOptimizationAlgorithmBase>
    getObject_(Gem::Common::GParserBuilder &gpb) override {
        auto target = std::make_unique<oa_type>();
        target->addConfigurationOptions(gpb);
        return target;
    }
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
