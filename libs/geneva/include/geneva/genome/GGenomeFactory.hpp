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

// Standard heders go here

// Boosrt headers go here

// Geneva headers go here
#include "common/GArchiveNamed.hpp" // archiveNamed / archiveNamedBase (named member / base emitters)
#include "common/GExceptions.hpp"
#include "common/GFactoryT.hpp"
#include "common/GLogger.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GPostProcessorT.hpp"

namespace Gem::Geneva::Genome {

class GGenome;

/******************************************************************************/
/**
 * This class facilitates handling of factories for GGenome-derivatives.
 * In particular it allows to register pre- and post-procesing objects
 */
class GGenomeFactory // NOLINT(cppcoreguidelines-special-member-functions)
  : public Gem::Common::GFactoryT<GGenome> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Weft::GAccess;

    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        using Gem::Common::archiveNamed;
        Gem::Common::archiveNamedBase<Gem::Common::GFactoryT<GGenome>>(
            ar,
            "GFactoryT_GGenome",
            *this
        );
        archiveNamed(ar, "pre_processor_", pre_processor_);
        archiveNamed(ar, "post_processor_", post_processor_);
    }
    ///////////////////////////////////////////////////////////////////////

public:
    /***************************************************************************/
    /**
	  * The standard constructor
	  *
	  * @param config_file path object of a configuration file holding information about objects of type T
	  */
    explicit GGenomeFactory(std::filesystem::path const &config_file)
      : Gem::Common::GFactoryT<GGenome>(config_file) { /* nothing */
    }

    /***************************************************************************/
    /**
	  * The copy constructor
	  *
	  * @param cp A constant reference to another GGenomeFactory object to be copied
	  */
    GGenomeFactory(const GGenomeFactory &cp)
      : Gem::Common::GFactoryT<GGenome>(cp) {
        Gem::Common::copyCloneableSmartPointer(cp.pre_processor_, pre_processor_);
        Gem::Common::copyCloneableSmartPointer(cp.post_processor_, post_processor_);
    }

    /***************************************************************************/
    // Defaulted and deleted functions
    ~GGenomeFactory() override = default;

    /***************************************************************************/
    /**
     * @brief Registers the pre-processor that is cloned into each produced individual
     * @param pre_processor The pre-processor (copied)
     */
    void
    registerPreProcessor(const Gem::Common::GSerializableFunctionObjectT<GGenome> &pre_processor) {
        pre_processor_ = pre_processor.clone();
    }

    /***************************************************************************/
    /**
     * @brief Registers the post-processor that is cloned into each produced individual
     * @param post_processor The post-processor (copied)
     */
    void registerPostProcessor(
        const Gem::Common::GSerializableFunctionObjectT<GGenome> &post_processor
    ) {
        post_processor_ = post_processor.clone();
    }

    /**
     * @brief The registered pre-processor, to look at
     * @return It, owned by the factory and valid until another one is registered; nullptr if none is
     */
    [[nodiscard]] const Gem::Common::GSerializableFunctionObjectT<GGenome> *
    preProcessor() const noexcept {
        return pre_processor_.get();
    }
    /**
     * @brief The registered post-processor, to look at
     * @return It, owned by the factory and valid until another one is registered; nullptr if none is
     */
    [[nodiscard]] const Gem::Common::GSerializableFunctionObjectT<GGenome> *
    postProcessor() const noexcept {
        return post_processor_.get();
    }

protected:
    /***************************************************************************/
    /**
     * Production of GGenome-derivatives
     *
     * @return A newly produced GGenome-derivative, with any registered pre- and post-processor cloned and attached
     */
    std::unique_ptr<GGenome> get_() override {
        std::unique_ptr<GGenome> p = GFactoryT<GGenome>::get_();

        if(pre_processor_) {
            p->registerPreProcessor(pre_processor_->clone());
        }

        if(post_processor_) {
            p->registerPostProcessor(post_processor_->clone());
        }

        return p;
    }

private:
    // Only needed for (de-)serialization purposes, hence private
    GGenomeFactory() = default;

    /** @brief A pre-processor for GGenome-derivatives */
    std::unique_ptr<Gem::Common::GSerializableFunctionObjectT<GGenome>> pre_processor_;

    /** @brief A post-processor for GGenome-derivatives (run after each evaluation) */
    std::unique_ptr<Gem::Common::GSerializableFunctionObjectT<GGenome>> post_processor_;
};

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
