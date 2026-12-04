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
#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// Boost header files go here

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GFactoryT.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GSettings.hpp"
#include "common/GStopRequest.hpp"
#include "common/GTemplateClassName.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"
#include "geneva/oa/GTunableManifest.hpp"

namespace Gem::Geneva::Individuals {

/******************************************************************************/
// Different types of optimization targets
// NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
enum class metaOptimizationTarget : Gem::Common::ENUMBASETYPE {
    BESTFITNESS = 0,
    MINSOLVERCALLS = 1,
    MC_MINSOLVER_BESTFITNESS =
        2 // Multi-criterion optimization with least number of solver calls and best average fitness as targets
};

// Numeric streaming opt-in for metaOptimizationTarget; must precede its first
// streaming use (see numeric_enum_values_v in GCommonEnums.hpp).
} /* namespace Gem::Geneva::Individuals */
namespace Gem::Common {
template <>
inline constexpr auto numeric_enum_values_v<Gem::Geneva::Individuals::metaOptimizationTarget> =
    numeric_enum_range<
        Gem::Geneva::Individuals::metaOptimizationTarget::BESTFITNESS,
        Gem::Geneva::Individuals::metaOptimizationTarget::MC_MINSOLVER_BESTFITNESS>();
/**
 * @brief The names of the meta-optimization targets, in words, as the report of the best
 * settings names them (see enum_names_v in GCommonEnums.hpp)
 */
template <>
inline constexpr auto enum_names_v<Gem::Geneva::Individuals::metaOptimizationTarget> =
    std::to_array<std::pair<Gem::Geneva::Individuals::metaOptimizationTarget, std::string_view>>(
        {{Gem::Geneva::Individuals::metaOptimizationTarget::BESTFITNESS, "best fitness"},
         {Gem::Geneva::Individuals::metaOptimizationTarget::MINSOLVERCALLS,
          "minimum number of solver calls"},
         {Gem::Geneva::Individuals::metaOptimizationTarget::MC_MINSOLVER_BESTFITNESS,
          "multi-criterion target with best fitness, minimum number of solver calls"}}
    );
} /* namespace Gem::Common */
namespace Gem::Geneva::Individuals {

/******************************************************************************/
// metaOptimizationTarget streams as its underlying numeric value through the
// shared machinery in GCommonEnums.hpp (marker specialization at the end of
// this header). Re-export the operators so ADL finds them in this namespace.
using Gem::Common::operator<<;
using Gem::Common::operator>>;

/******************************************************************************/
// Default settings of the individual (the knobs' defaults are those of the tunable manifest)

constexpr std::size_t GMETAOPT_DEF_NRUNSPEROPT = 10; ///< The number of successive optimization runs
constexpr double GMETAOPT_DEF_FITNESSTARGET = 0.001; ///< The fitness target
const metaOptimizationTarget GMETAOPT_DEF_MOTARGET =
    metaOptimizationTarget::BESTFITNESS; ///< The target used for the meta optimization

const std::string GMETAOPT_DEF_SUBEACONFIG =
    "./config/GSubEvolutionaryAlgorithm.json"; ///< The default configuration file for the (sub-)evolutionary algorithms
/**
 * The configuration file of GMetaOptimizerIndividualT, relative to the working directory, for the
 * programs that do not name another one.
 */
inline constexpr std::string_view GMETAOPTIMIZERINDIVIDUALCONFIGFILE =
    "./config/GMetaOptimizerIndividual.json";

/******************************************************************************/
/**
 * @brief The settings of a meta-optimizer individual (GMetaOptimizerIndividualT::metaSettings()):
 * how many sub-optimizations it runs per evaluation, what it optimizes for, and the configuration
 * file of the sub-EA. The settings of its genome (GGenome::settings()) are separate.
 */
struct GMetaOptimizerSettings {
    /// The number of sub-optimizations per evaluation (> 0)
    std::size_t n_runs_per_optimization = GMETAOPT_DEF_NRUNSPEROPT;
    /// The fitness below which a sub-optimization stops (the target MINSOLVERCALLS)
    double fitness_target = GMETAOPT_DEF_FITNESSTARGET;
    /// The target of the meta-optimization; MC_MINSOLVER_BESTFITNESS has two results
    metaOptimizationTarget mo_target = GMETAOPT_DEF_MOTARGET;
    /// Path and name of the configuration file of the (sub-)evolutionary algorithm
    std::string sub_ea_config = GMETAOPT_DEF_SUBEACONFIG;

    /**
     * @brief The description of the settings (the keys of the configuration file)
     * @return A tuple of the entries
     */
    static auto settings() {
        using S = GMetaOptimizerSettings;
        using Gem::Common::setting;
        return std::make_tuple(
            setting(
                "n_runs_per_optimization",
                &S::n_runs_per_optimization,
                "Specifies the number of optimizations performed"
            ),
            setting(
                "fitness_target",
                &S::fitness_target,
                "The fitness at or below which optimization should stop"
            ),
            setting(
                "meta_optimization_target",
                &S::mo_target,
                "The target for the meta-optimization, one of these names:\n"
                "best fitness\n"
                "minimum number of solver calls\n"
                "multi-criterion target with best fitness, minimum number of solver calls"
            ),
            setting(
                "sub_ea_config",
                &S::sub_ea_config,
                "Path and name of the configuration file used for the (sub-)evolutionary algorithm"
            )
        );
    }

    /** @brief Refuses settings that do not fit: at least one sub-optimization per evaluation */
    void check() const {
        Gem::Common::checkThat(
            0 != n_runs_per_optimization,
            "Requested number of sub-optimizations is 0"
        );
    }

    /**
     * @brief The number of results an evaluation has under these settings @return 2 for the
     * multi-criterion target, else 1
     */
    [[nodiscard]] std::size_t nResults() const {
        return metaOptimizationTarget::MC_MINSOLVER_BESTFITNESS == mo_target ? 2 : 1;
    }

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GMetaOptimizerSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::serializeSettings(ar, *this);
    }
};

/******************************************************************************/
/**
 * This individual performs "meta optimization" in the sense that parameters of
 * an optimization algorithm are optimized alongside a given "sub-"individual.
 * The individual is meant for tuning the parameters of Evolutionary Algorithms,
 * but may be used to find better optima as well.
 *
 * Its sub-optimizations run in this process. That is the mode for cheap problems: a sub-run of a
 * parabola with a few iterations takes milliseconds, while starting a Geneva program (its
 * configuration, the random number producers) takes a large multiple of that, so running each sub-run
 * as a program of its own would spend nearly all the time on process starts. For a problem whose
 * sub-runs take seconds or more, GMetaOptimizerProgramIndividual runs the finished program with
 * generated configuration files instead, and reaches every setting of it. A sub-run that a stop
 * request cut short is not scored: the evaluation ends with an error (throwSubRunInterrupted()).
 *
 * @tparam ind_type The type of sub-individual whose optimization is being tuned
 */
template <typename ind_type = Gem::Geneva::Individuals::GFunctionIndividual>
class GMetaOptimizerIndividualT // NOLINT(cppcoreguidelines-special-member-functions)
  : public Genome::GGenomeT<GMetaOptimizerIndividualT<ind_type>>
  , public OA::GMetaUmbrellaI {
    ///////////////////////////////////////////////////////////////////////
    // The archive still default-constructs the concrete type on load; GReflectiveInterfaceAccess lets the mixin reach
    // the private localMembers_() below (load_/compare_/clone_/name_ are generated from it). serialize()
    // emits that list and then ind_factory_, which localMembers_ deliberately omits (the factory is
    // kept-not-copied on load and ignored by compare).
    friend struct Gem::Weft::access;
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    template <class archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        Gem::Common::archive_named_base<Genome::GGenome>(ar, "GGenome", *this);
        Gem::Common::serialize_members(ar, this->localMembers_());
        Gem::Common::archive_named(ar, "ind_factory_", ind_factory_);
    }

    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, one per instantiation: also the tag in checkpoints and on the network. */
    static constexpr std::string_view class_name =
        Gem::Common::templateClassName<"GMetaOptimizerIndividualT", &ind_type::class_name>();
    /***************************************************************************/
    /**
     * The default constructor.
     */
    GMetaOptimizerIndividualT()
      : Genome::GGenomeT<GMetaOptimizerIndividualT<ind_type>>()
      , ind_factory_() { /* nothing */
    }

    /***************************************************************************/
    /**
     * A standard copy constructor
     *
     * @param cp A constant reference to another GMetaOptimizerIndividualT object
     */
    GMetaOptimizerIndividualT(const GMetaOptimizerIndividualT<ind_type> &cp)
      : Genome::GGenomeT<GMetaOptimizerIndividualT<ind_type>>(cp)
      , ind_factory_(
            // Not in the member list (load_() keeps the object's own factory). A copy deep-clones it
            // through GFactoryT's own clone(), which no member policy calls; a default-constructed
            // meta-optimizer has no factory yet, so only a present one is cloned.
            cp.ind_factory_ ? Gem::Common::g_ptr_conversion<
                                  Gem::Common::GFactoryT<Genome::GGenome>,
                                  typename ind_type::FACTORYTYPE>(cp.ind_factory_->clone())
                            : std::shared_ptr<typename ind_type::FACTORYTYPE>()
        ) {
        Gem::Common::g_load_members(this->localMembers_(), cp.localMembers_());
    }

    /***************************************************************************/
    /**
     * The standard destructor
     */
    ~GMetaOptimizerIndividualT() override = default;

    /***************************************************************************/
    /**
     * The settings of this meta-optimizer (those of its genome are settings()). A change through
     * this reference is checked when the individual is evaluated; a change of the target
     * (mo_target) must go through setMetaSettings(), which sets the number of results an
     * evaluation has.
     *
     * @return The settings
     */
    [[nodiscard]] GMetaOptimizerSettings &metaSettings() {
        return meta_settings_;
    }
    /** @brief The settings of this meta-optimizer @return The settings */
    [[nodiscard]] const GMetaOptimizerSettings &metaSettings() const {
        return meta_settings_;
    }
    /**
     * Checks settings (GMetaOptimizerSettings::check()) and takes them over; the number of results
     * an evaluation has follows the target (two for the multi-criterion target)
     *
     * @param settings The settings
     */
    void setMetaSettings(const GMetaOptimizerSettings &settings) {
        settings.check();
        meta_settings_ = settings;
        this->setNumberOfResults(meta_settings_.nResults());
    }

    /***************************************************************************/
    /**
     * The umbrella's evaluations have no limit of their own: the sub-runs share the one consumer.
     *
     * @return 0 (no limit)
     */
    [[nodiscard]] std::size_t maxConcurrentEvaluations() const override {
        return 0;
    }

    /***************************************************************************/
    /**
     * The sub-runs have the same length in every meta-iteration (the sub-EA's max_iterations).
     *
     * @param meta_iteration The meta-iteration (unused)
     * @return 1
     */
    [[nodiscard]] double
    iterationCost([[maybe_unused]] std::uint32_t meta_iteration) const override {
        return 1.;
    }

    /***************************************************************************/
    /**
     * The knobs of the evolutionary algorithm's tunable manifest and their values, in its order.
     *
     * @return Name and value of each knob
     */
    [[nodiscard]] std::vector<std::pair<std::string, double>> knobs() const override {
        auto const values = readTuned();
        std::vector<std::pair<std::string, double>> result;
        for(const auto &tp : OA::GEvolutionaryAlgorithm::tunableManifest()) {
            result.emplace_back(tp.name, values.at(tp.name));
        }
        return result;
    }

    /***************************************************************************/
    /**
     * Retrieves the current number of parents.
     *
     * @return The number of parents currently encoded in the genome
     */
    [[nodiscard]] std::size_t getNParents() const {
        return static_cast<std::size_t>(readTuned().at(OA::ea_tunable::n_parents));
    }

    /***************************************************************************/
    /**
     * Retrieves the current number of children.
     *
     * @return The number of children currently encoded in the genome
     */
    [[nodiscard]] std::size_t getNChildren() const {
        return static_cast<std::size_t>(readTuned().at(OA::ea_tunable::n_children));
    }

    /***************************************************************************/
    /**
     * Retrieves the adaption probability.
     *
     * @return The adaption probability derived from min_ad_prob and the ad_prob range/start percentage
     */
    [[nodiscard]] double getAdProb() const {
        const auto v = readTuned();
        return v.at(OA::ea_tunable::min_ad_prob) +
               (v.at(OA::ea_tunable::ad_prob_start_pct) * v.at(OA::ea_tunable::ad_prob_range));
    }

    /***************************************************************************/
    /**
     * Retrieves the lower sigma boundary.
     *
     * @return The lower sigma boundary currently encoded in the genome
     */
    [[nodiscard]] double getMinSigma() const {
        return readTuned().at(OA::ea_tunable::min_sigma);
    }

    /***************************************************************************/
    /**
     * Retrieves the sigma range.
     *
     * @return The sigma range currently encoded in the genome
     */
    [[nodiscard]] double getSigmaRange() const {
        return readTuned().at(OA::ea_tunable::sigma_range);
    }

    /***************************************************************************/
    /**
     * Retrieves the sigma-sigma parameter.
     *
     * @return The sigma-sigma (sigma self-adaption strength) currently encoded in the genome
     */
    [[nodiscard]] double getSigmaSigma() const {
        return readTuned().at(OA::ea_tunable::sigma_sigma);
    }

    /***************************************************************************/
    /**
     * Builds the flat meta genome for the passed individual from a tunable manifest: one labelled group
     * per knob (the label IS the knob name), integer knobs in the int32 channel and the rest in the double
     * channel, each in manifest order. Reading then happens by name (readTuned()), so the build and the
     * readers stay in sync through the single manifest -- there is no positional index to keep aligned.
     * The genome is structure-only; the adaptors live on the OA-owned config authored by
     * getAdaptionConfig().
     *
     * @param p The individual whose genome is being built (modified in place)
     * @param manifest The tunable parameters to encode (name, channel, init value and search bounds)
     */
    //! [meta.addcontent]
    static void addContent(
        GMetaOptimizerIndividualT<ind_type> &p,
        const std::vector<OA::TunableParam> &manifest
    ) {
        Genome::GGenomeBuilder b;

        // Integer knobs first (int32 channel), then the real knobs (double channel);
        // within each channel the order is the manifest order, which readTuned() walks
        // identically.
        for(const auto &tp : manifest) {
            if(tp.is_integer) {
                b.addInt32(
                     Genome::Bounds{
                         .lower = static_cast<std::int32_t>(tp.lower),
                         .upper = static_cast<std::int32_t>(tp.upper)
                     }
                )
                    .init(static_cast<std::int32_t>(tp.init))
                    .label(tp.name);
            }
        }
        for(const auto &tp : manifest) {
            if(not tp.is_integer) {
                b.addDouble(Genome::Bounds{.lower = tp.lower, .upper = tp.upper})
                    .init(tp.init)
                    .label(tp.name);
            }
        }

        p.setGenome(b.build());
    }
    //! [meta.addcontent]

    /***************************************************************************/
    /**
     * @brief Builds the OA-owned adaption configuration for the meta genome: n_parents gets a flip adaptor,
     * n_children an integer-Gauss adaptor, and every meta double a Gauss adaptor. Used by the outer EA
     * (via GOptimizer / setAdaptionConfig) and by the self-driven modify hook.
     *
     * @return A shared pointer to the populated OA-owned adaption config
     */
    [[nodiscard]] std::shared_ptr<OA::GAdaptionConfig> getAdaptionConfig() const {
        auto cfg = OA::makeAdaptionConfig(*this);
        cfg->forLabel(OA::ea_tunable::n_parents).flip({.adaption_probability = 1.});
        cfg->forLabel(OA::ea_tunable::n_children)
            .intGauss(
                {.sigma = 0.025,
                 .sigma_sigma = 0.2,
                 .min_sigma = 0.001,
                 .max_sigma = 0.5,
                 .adaption_probability = 1.}
            );
        for(std::size_t i = 0; i < cfg->doubleGroups().size(); i++) {
            cfg->groupDouble(i).gauss(
                {.sigma = 0.025,
                 .sigma_sigma = OA::automatic,
                 .min_sigma = 0.001,
                 .max_sigma = 0.5,
                 .adaption_probability = 1.}
            );
        }
        return cfg;
    }

    /***************************************************************************/
    /**
     * Emit information about this individual
     *
     * @param with_fitness Whether the fitness line should be included in the output
     * @return A human-readable, multi-line description of this individual's parameters
     */
    [[nodiscard]] std::string print(bool with_fitness = true) const {
        std::ostringstream result;
        // Retrieve the parameters from the flat genome by name (see readTuned()).
        namespace Knob = OA::ea_tunable;
        const auto v = readTuned();
        const auto npar = static_cast<std::int32_t>(v.at(Knob::n_parents));
        const auto nch = static_cast<std::int32_t>(v.at(Knob::n_children));
        const double amalgamation = v.at(Knob::amalgamation);
        const double min_ad_prob = v.at(Knob::min_ad_prob);
        const double ad_prob_range = v.at(Knob::ad_prob_range);
        const double ad_prob_start_percentage = v.at(Knob::ad_prob_start_pct);
        const double adapt_adprob = v.at(Knob::adapt_ad_prob);
        const double minsigma = v.at(Knob::min_sigma);
        const double sigmarange = v.at(Knob::sigma_range);
        const double sigma_range_percentage = v.at(Knob::sigma_range_pct);
        const double sigmasigma = v.at(Knob::sigma_sigma);

        // Stream the results

        bool const unprocessed = (not this->is_processed() || this->has_errors());
        double const transformed_primary_fitness =
            unprocessed ? this->getWorstCase() : this->transformed_fitness(0);

        result << "================================================================================"
                  "============"
               << '\n';

        if(with_fitness) {
            result << "Fitness = " << transformed_primary_fitness
                   << (unprocessed ? " // unprocessed or error" : "") << '\n';
        }

        result << "Optimization target: \"" << Gem::Common::enumName(meta_settings_.mo_target)
               << "\"" << '\n'
               << '\n'
               << "population::population size = " << npar + nch << '\n'
               << "population::n_parents = " << npar << '\n'
               << "population::n_children = " << nch << '\n'
               << "population::amalgamation_likelihood = " << amalgamation << '\n'
               << "individual::ad_prob_range = " << ad_prob_range << '\n'
               << "individual::ad_prob_start_percentage_ptr = " << ad_prob_start_percentage << '\n'
               << "individual::ad_prob = "
               << min_ad_prob + (ad_prob_range * ad_prob_start_percentage) << '\n'
               << "individual::min_ad_prob = " << min_ad_prob << '\n'
               << "individual::max_ad_prob = " << min_ad_prob + ad_prob_range << '\n'
               << "individual::adapt_ad_prob = " << adapt_adprob << '\n'
               << "individual::sigmarange_ptr = " << sigmarange << '\n'
               << "individual::sigma_range_percentage_ptr = " << sigma_range_percentage << '\n'
               << "individual::sigma1 = " << minsigma + (sigmarange * sigma_range_percentage)
               << '\n'
               << "individual::min_sigma1 = " << minsigma << '\n'
               << "individual::max_sigma1 = " << minsigma + sigmarange << '\n'
               << "individual::sigma_sigma1 = " << sigmasigma << '\n'
               << "================================================================================"
                  "============"
               << '\n'
               << '\n';

        return result.str();
    }

    /***************************************************************************/
    /**
     * Registers a factory class with this object. This function clones the factory,
     * so the individual can be sure to have a unique factory.
     *
     * @param factory The sub-individual factory to clone and store (must not be empty)
     */
    void registerIndividualFactory(const std::shared_ptr<typename ind_type::FACTORYTYPE> &factory) {
        if(not factory) {
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer() << "Individual is empty" << '\n'
            );
        }

        ind_factory_ = Gem::Common::g_ptr_conversion<
            Gem::Common::GFactoryT<Genome::GGenome>,
            typename ind_type::FACTORYTYPE>(factory->clone());
    }

    /***************************************************************************/
    /**
     * @brief Changes this individual for the standard tests: the genome's change and, once the genome
     * is built, an adaption of its values with the authored meta configuration.
     *
     * @return Whether the individual was changed (always true)
     */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): it calls the base's
    bool modifyForTest() {
        Genome::GGenome::modifyForTest();
        if(this->template countParameters<std::int32_t>() +
               this->template countParameters<double>() >
           0) {
            // The genome is structure-only; drive the self-owned adaption via the authored meta config.
            Gem::Geneva::OptimizationAlgorithms::StandaloneAdapter(*this, getAdaptionConfig())
                .adapt(*this);
        }
        return true;
    }

protected:
    /***************************************************************************/
    /**
     * Adds local configuration options to a GParserBuilder object
     *
     * @param gpb The GParserBuilder object to which configuration options should be added
     */
    void addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) override {
        // Call our parent class'es function
        Genome::GGenome::addConfigurationOptions_(gpb);

        // The settings of the meta-optimizer; the factory checks them after the parse
        Gem::Common::registerFileSettings(gpb, meta_settings_);
    }

    /***************************************************************************/
    /**
     * The single declaration of this class'es local data members. load_() and
     * compare_() are derived from it, so the member list lives in one place.
     * Note: ind_factory_ is deliberately NOT listed here -- load_() keeps the
     * object's own factory (see the comment there) and compare_() ignores it, so
     * it is not part of the load/compare semantics. serialize() and the copy constructor
     * handle it after the list.
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(Gem::Common::make_member("meta_settings_", self.meta_settings_));
    }

    /***************************************************************************/
    /**
     * The evaluation hook: runs the nested optimization(s) and returns the meta-fitness. For the
     * multi-criterion target (MC_MINSOLVER_BESTFITNESS) it returns {best-fitness, average-solver-calls};
     * otherwise a single-element vector.
     *
     * @return The raw result vector (size == numberOfResults())
     */
    /***************************************************************************/
    /**
     * @brief The per-run measurements evaluate() accumulates across the sub-optimizations and then
     * reduces to the raw result (see runOneSubOptimization / assembleEvaluationResult).
     */
    struct SubRunMeasurements {
        std::vector<double> solver_calls;
        std::vector<double> iterations;
        std::vector<double> best_evaluations;
    };

    /***************************************************************************/
    /**
     * @brief Runs one sub-optimization (build population, drive adaption, optimize) and appends this
     * run's solver-calls / iterations / best-evaluation to @p measurements.
     */
    void runOneSubOptimization(
        OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm> &ea,
        std::uint32_t pop_size,
        std::uint32_t n_parents,
        std::uint32_t n_children,
        const std::shared_ptr<OA::GAdaptionConfig> &sub_adaption_config,
        double amalgamation_likelihood,
        SubRunMeasurements &measurements
    ) {
        // The inner optimization submits to the one process-wide work consumer (the default). This is
        // safe because this individual is evaluated by GMetaEvolutionaryAlgorithm on its own orchestration
        // pool -- distinct from that work consumer -- so the inner submission never starves the pool this
        // evaluation runs on.
        std::unique_ptr<OA::GEvolutionaryAlgorithm> const ea_ptr =
            ea.get<OA::GEvolutionaryAlgorithm>();

        populateSubEA(*ea_ptr, pop_size, n_parents, sub_adaption_config, amalgamation_likelihood);
        configureSubEAStopCriteria(*ea_ptr);

        // Make sure the optimization is quiet, then run it.
        ea_ptr->settings().report_interval = 0;
        ea_ptr->optimize();

        // A stop request ends the sub-run after its current iteration: its result is not scored
        if(Gem::Common::stopRequested()) {
            OA::throwSubRunInterrupted("GMetaOptimizerIndividualT");
        }

        // Book-keeping from the completed run.
        auto const best_individual = ea_ptr->getBestGlobalIndividual<Genome::GGenome>();
        const std::uint32_t iterations_consumed = ea_ptr->getIteration();
        measurements.solver_calls.push_back(
            static_cast<double>(((iterations_consumed + 1) * n_children) + n_parents)
        );
        measurements.iterations.push_back(static_cast<double>(iterations_consumed + 1));
        measurements.best_evaluations.push_back(
            best_individual->transformed_fitness(0)
        ); // We use the transformed fitness to avoid MAX_DOUBLE
    }

    /***************************************************************************/
    /**
     * @brief runOneSubOptimization() setup: size the sub-EA, fill it with fresh individuals from the
     * factory, and hand it the OA-owned adaption config and the cross-over likelihood.
     */
    void populateSubEA(
        OA::GEvolutionaryAlgorithm &ea,
        std::uint32_t pop_size,
        std::uint32_t n_parents,
        const std::shared_ptr<OA::GAdaptionConfig> &sub_adaption_config,
        double amalgamation_likelihood
    ) {
        //! [meta.populatesubea]
        ea.settings().population_size = pop_size;
        ea.settings().n_parents = n_parents;
        for(std::size_t ind = 0; ind < pop_size; ind++) {
            std::unique_ptr<Genome::GGenome> const gi_ptr = ind_factory_->get();
            ea.push_back(gi_ptr->clone());
        }
        // Drive the sub-individuals' adaption through the OA-owned config, and set the
        // likelihood for work items to be produced through cross-over rather than
        // mutation alone.
        ea.setAdaptionConfig(sub_adaption_config);
        ea.settings().amalgamation_likelihood = amalgamation_likelihood;
        //! [meta.populatesubea]
    }

    /***************************************************************************/
    /**
     * @brief runOneSubOptimization() setup: the sub-EA stops as its configuration file says
     * (max_iterations, max_stall_iterations, ...); MINSOLVERCALLS also stops on the quality threshold.
     * It emits no termination reason.
     */
    void configureSubEAStopCriteria(OA::GEvolutionaryAlgorithm &ea) const {
        ea.settings().emit_termination_reason = false;
        if(metaOptimizationTarget::MINSOLVERCALLS == meta_settings_.mo_target) {
            ea.settings().quality_threshold = meta_settings_.fitness_target;
            ea.settings().has_quality_threshold = true;
        }
    }

    std::vector<double> evaluate() override {
        // A setting changed through metaSettings() is checked now; a target changed there has not
        // set the number of results
        meta_settings_.check();
        Gem::Common::checkThat(
            this->numberOfResults() == meta_settings_.nResults(),
            "GMetaOptimizerIndividualT: the target was changed through metaSettings(); ",
            "setMetaSettings() sets the number of results it needs"
        );

        // Retrieve the parameters from the flat genome by name (see readTuned()).
        namespace Knob = OA::ea_tunable;
        const auto v = readTuned();

        // Check that we have been given a factory. This guard runs in release builds too: without it the
        // ind_factory_->get() below would dereference a null factory pointer (undefined behaviour) rather
        // than report the missing registration.
        if(not ind_factory_) {
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer()
                << "No factory class for individuals has been registered" << '\n'
            );
        }

        // Derive the sub-individuals' adaptor config from the meta-optimised knobs.
        const auto sub_adaption_config = buildSubAdaptionConfig(v);

        // Set up a population factory for serial execution
        OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm> ea(
            meta_settings_.sub_ea_config
        );

        // Run the required number of optimizations
        auto n_children = static_cast<std::uint32_t>(v.at(Knob::n_children));
        auto n_parents = static_cast<std::uint32_t>(v.at(Knob::n_parents));
        std::uint32_t const pop_size = n_parents + n_children;
        double const amalgamation_likelihood = v.at(Knob::amalgamation);

        SubRunMeasurements measurements;

        for(std::size_t opt = 0; opt < meta_settings_.n_runs_per_optimization; opt++) {
            std::cout << "Starting measurement " << opt + 1 << " / "
                      << meta_settings_.n_runs_per_optimization << '\n';
            runOneSubOptimization(
                ea,
                pop_size,
                n_parents,
                n_children,
                sub_adaption_config,
                amalgamation_likelihood,
                measurements
            );
        }

        return assembleEvaluationResult(measurements);
    }

    /***************************************************************************/
    /**
     * @brief evaluate() phase: derive the sub-individuals' Gauss adaptor config from the meta-optimised
     * knobs. The genome carries RAW knobs (min + range + start percentage) so it always holds valid values;
     * the gauss bounds are derived here (max = min + range; start = min + percentage * range).
     *
     * The config is built from a sample genome rather than via the factory because GIndividualFactory
     * re-applies its config file on every get_(), so programmatic setters on the factory would not stick.
     *
     * @param v The meta-optimised tunable parameters (by name; see readTuned())
     * @return An OA-owned single-Gauss adaption config for the sub-individuals
     */
    auto buildSubAdaptionConfig(const std::map<std::string, double> &v) {
        namespace Knob = OA::ea_tunable;
        double const min_sigma = v.at(Knob::min_sigma);
        double const sigma_range = v.at(Knob::sigma_range);
        double const max_sigma = min_sigma + sigma_range;
        double const sigma_range_percentage = v.at(Knob::sigma_range_pct);
        double const start_sigma = min_sigma + (sigma_range_percentage * sigma_range);
        double const sigma_sigma = v.at(Knob::sigma_sigma);

        double const min_ad_prob = v.at(Knob::min_ad_prob);
        double const ad_prob_range = v.at(Knob::ad_prob_range);
        double const max_ad_prob = min_ad_prob + ad_prob_range;
        double const ad_prob_start_percentage = v.at(Knob::ad_prob_start_pct);
        double const start_ad_prob = min_ad_prob + (ad_prob_start_percentage * ad_prob_range);

        double const adapt_ad_prob = v.at(Knob::adapt_ad_prob);

        auto sub_adaption_config =
            OA::makeAdaptionConfig(dynamic_cast<const Genome::GGenome &>(*ind_factory_->get()));
        for(std::size_t i = 0; i < sub_adaption_config->doubleGroups().size(); i++) {
            sub_adaption_config->groupDouble(i).gauss(
                {.sigma = start_sigma,
                 .sigma_sigma = sigma_sigma,
                 .min_sigma = min_sigma,
                 .max_sigma = max_sigma,
                 .adaption_probability = start_ad_prob,
                 .adapt_adaption_probability = adapt_ad_prob,
                 .adaption_threshold = 1,
                 .mode = Gem::Geneva::adaptionMode::WITHPROBABILITY,
                 .min_adaption_probability = min_ad_prob,
                 .max_adaption_probability = max_ad_prob}
            );
        }
        return sub_adaption_config;
    }

    /***************************************************************************/
    /**
     * @brief evaluate() phase: reduce the per-run measurements to the raw result vector, reporting the
     * summary statistics. The secondary (average solver calls) is present only for the multi-criterion
     * target, matching numberOfResults() (2 vs 1).
     *
     * @param measurements The per-run solver-call / iteration / best-evaluation accumulators
     * @return The raw result vector for this meta-individual
     */
    std::vector<double> assembleEvaluationResult(const SubRunMeasurements &measurements) {
        std::tuple<double, double> sd = Gem::Common::GStandardDeviation(measurements.solver_calls);
        std::tuple<double, double> itmean =
            Gem::Common::GStandardDeviation(measurements.iterations);
        std::tuple<double, double> best_mean =
            Gem::Common::GStandardDeviation(measurements.best_evaluations);

        double evaluation = 0.;
        if(metaOptimizationTarget::MINSOLVERCALLS == meta_settings_.mo_target) {
            evaluation = std::get<0>(sd);
        }
        else if(
            metaOptimizationTarget::BESTFITNESS == meta_settings_.mo_target ||
            metaOptimizationTarget::MC_MINSOLVER_BESTFITNESS == meta_settings_.mo_target
        ) {
            // MC_MINSOLVER_BESTFITNESS adds the solver calls as its second criterion below
            evaluation = std::get<0>(best_mean);
        }

        // Emit some information
        std::cout << '\n'
                  << std::get<0>(sd) << " +/- " << std::get<1>(sd) << " solver calls with " << '\n'
                  << std::get<0>(itmean) << " +/- " << std::get<1>(itmean) << " average iterations "
                  << '\n'
                  << "and a best evaluation of " << std::get<0>(best_mean) << " +/- "
                  << std::get<1>(best_mean) << '\n'
                  << "out of " << meta_settings_.n_runs_per_optimization << " consecutive runs"
                  << '\n'
                  << "evaluate() will return the value " << evaluation << '\n'
                  << this->print(false)
                  << '\n' // print without fitness -- not defined at this stage
                  << '\n';

        if(metaOptimizationTarget::MC_MINSOLVER_BESTFITNESS == meta_settings_.mo_target) {
            return {evaluation, std::get<0>(sd)};
        }
        return {evaluation};
    }

    /***************************************************************************/

private:
    /***************************************************************************/
    /**
     * @brief Reads the meta-optimised parameters from the flat genome into a name -> value map, keyed by
     * the tunable-manifest names. The genome is built from OA::GEvolutionaryAlgorithm::tunableManifest()
     * (one labelled group per knob, integer knobs first), so walking that manifest in the same order
     * recovers each value by name -- no positional index that could drift if a knob is added or reordered.
     *
     * @return A map from each manifest knob name to its current value in the genome
     */
    [[nodiscard]] std::map<std::string, double> readTuned() const {
        auto const iv = this->template parameterValues<std::int32_t>();
        auto const dv = this->template parameterValues<double>();

        std::map<std::string, double> out;
        std::size_t ii = 0;
        std::size_t di = 0;
        for(const auto &tp : OA::GEvolutionaryAlgorithm::tunableManifest()) {
            if(tp.is_integer) {
                out[tp.name] = static_cast<double>(iv.at(ii++));
            }
            else {
                out[tp.name] = dv.at(di++);
            }
        }
        return out;
    }

    /***************************************************************************/

    GMetaOptimizerSettings meta_settings_; ///< The settings of this meta-optimizer

    std::shared_ptr<typename ind_type::FACTORYTYPE>
        ind_factory_; ///< Holds a factory for our individuals
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * Allows to output a GMetaOptimizerIndividualT<ind_type> (or convert it to a string) via its operator<<
 *
 * @tparam ind_type The type of sub-individual whose optimization is being tuned
 * @param stream The output stream to write to
 * @param gsi The meta-optimizer individual whose content is written
 * @return A reference to the output stream
 */
template <typename ind_type>
std::ostream &operator<<(std::ostream &stream, const GMetaOptimizerIndividualT<ind_type> &gsi) {
    stream << gsi.print();
    return stream;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * The description of a tunable manifest's configuration keys, as the meta-optimizer's factory reads
 * them: per knob "init_KEY" for its start value and, unless its range is fixed, "KEY_lb" and
 * "KEY_ub" for its search range, where KEY is OA::TunableParam::configKey(). The keys are known
 * only at run time (from the manifest), so the description is a run-time one; it reads into a
 * vector of knobs of the manifest's size and order, whose values at the registration are the
 * defaults. The comments come from the knobs' descriptions, and integer knobs are read as
 * integers (a value like 2.5 is refused).
 *
 * @param manifest The knobs
 * @return The description, for Gem::Common::registerFileSettings(gpb, knobs, description)
 */
inline Gem::Common::GSettingsListT<std::vector<OA::TunableParam>>
tunableSettings(std::vector<OA::TunableParam> const &manifest) {
    using knobs_type = std::vector<OA::TunableParam>;
    Gem::Common::GSettingsListT<knobs_type> description;
    for(std::size_t i = 0; i < manifest.size(); ++i) {
        OA::TunableParam const &knob = manifest[i];
        const auto add =
            [&description,
             &knob,
             i](std::string key, double OA::TunableParam::*member, std::string comment) {
                if(knob.is_integer) {
                    description.add<std::int32_t>(
                        std::move(key),
                        std::move(comment),
                        [i, member](const knobs_type &knobs) {
                            return static_cast<std::int32_t>(knobs.at(i).*member);
                        },
                        [i, member](knobs_type &knobs, std::int32_t v) {
                            knobs.at(i).*member = static_cast<double>(v);
                        }
                    );
                }
                else {
                    description.add<double>(
                        std::move(key),
                        std::move(comment),
                        [i, member](const knobs_type &knobs) { return knobs.at(i).*member; },
                        [i, member](knobs_type &knobs, double v) { knobs.at(i).*member = v; }
                    );
                }
            };

        std::string const &key = knob.configKey();
        add("init_" + key, &OA::TunableParam::init, "The initial value of the " + knob.description);
        if(not knob.fixed_range) {
            add(key + "_lb",
                &OA::TunableParam::lower,
                "The lower boundary for the variation of the " + knob.description);
            add(key + "_ub",
                &OA::TunableParam::upper,
                "The upper boundary for the variation of the " + knob.description);
        }
    }
    return description;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A factory for GMetaOptimizerIndividualT<ind_type> objects.
 *
 * This is intentionally a hand-written factory rather than the generic
 * Gem::Geneva::Genome::GIndividualFactory used by every other individual: a meta-optimizer
 * COMPOSES a sub-individual's own factory (registerIndividualFactory() clones and stores an
 * ind_type::FACTORYTYPE, which is then injected into each produced meta-individual so it can spawn the
 * inner population it optimises). That is per-factory-instance state handed to each product -- a capability
 * the generic factory, whose hooks are static and whose only per-instance state is a plain Config, does
 * not (and is not meant to) provide. It therefore has a factory class of its own.
 *
 * @tparam ind_type The type of sub-individual whose optimization is being tuned
 */
template <typename ind_type>
class GMetaOptimizerIndividualFactoryT : public Gem::Common::GFactoryT<Genome::GGenome> {
public:
    /***************************************************************************/
    /**
     * A constructor with the ability to switch the parallelization mode. It initializes a
     * target item as needed.
     *
     * @param config_file The name of the configuration file
     */
    explicit GMetaOptimizerIndividualFactoryT(std::filesystem::path const &config_file)
      : Gem::Common::GFactoryT<Genome::GGenome>(config_file) { /* nothing */
    }

    /***************************************************************************/
    /**
     * The destructor
     */
    ~GMetaOptimizerIndividualFactoryT() override = default;

    /***************************************************************************/
    /**
     * Registers a factory class with this object. This function clones the factory,
     * so the individual can be sure to have a unique factory.
     *
     * @param factory The sub-individual factory to clone and store (must not be empty)
     */
    void registerIndividualFactory(const std::shared_ptr<typename ind_type::FACTORYTYPE> &factory) {
        if(not factory) {
            throw Gem::Common::gem_exception(
                Gem::Common::g_error_streamer() << "Individual is empty" << '\n'
            );
        }

        ind_factory_ = Gem::Common::g_ptr_conversion<
            Gem::Common::GFactoryT<Genome::GGenome>,
            typename ind_type::FACTORYTYPE>(factory->clone());
    }

protected:
    /***************************************************************************/
    /**
     * Allows to describe local configuration options for the meta-optimizer factory
     *
     * @param gpb The GParserBuilder object to which configuration options should be added
     */
    void describeLocalOptions_(Gem::Common::GParserBuilder &gpb) override {
        // The start value and the search range of every knob the evolutionary algorithm publishes;
        // the defaults are the manifest's, never the values of a file read before
        const auto manifest = OA::GEvolutionaryAlgorithm::tunableManifest();
        Gem::Common::registerFileSettings(gpb, knobs_, tunableSettings(manifest), manifest);

        // Allow our parent class to describe its options
        Gem::Common::GFactoryT<Genome::GGenome>::describeLocalOptions_(gpb);
    }

    /***************************************************************************/
    /**
     * Allows to act on the configuration options received from the configuration file. Here
     * we can add the options described in describeLocalOptions to the object. In practice,
     * we will usually add the parameter objects here. Note that a very similar constructor
     * exists for GMetaOptimizerIndividualT<ind_type>, so it may be used independently of the factory.
     *
     * @param p_base A smart-pointer to be acted on during post-processing
     */
    void postProcess_(std::unique_ptr<Genome::GGenome> &p_base) override {
        // Convert the base pointer to our local type
        GMetaOptimizerIndividualT<ind_type> *const p =
            Gem::Common::g_ptr_conversion<Genome::GGenome, GMetaOptimizerIndividualT<ind_type>>(
                p_base.get()
            );

        // The settings just read are refused if they do not fit; the target sets the number of
        // results
        p->settings().check();
        p->setMetaSettings(p->metaSettings());

        // Build the search genome from the EA's tunable manifest, with the start values and search
        // ranges read from the configuration file (see describeLocalOptions_())
        GMetaOptimizerIndividualT<ind_type>::addContent(*p, knobs_);

        // Finally add the individual factory to p
        p->registerIndividualFactory(ind_factory_);
    }

private:
    /***************************************************************************/
    /** @brief The default constructor. Only needed for (de-)serialization */
    GMetaOptimizerIndividualFactoryT() = default;

    /***************************************************************************/
    /**
     * Creates items of this type
     *
     * @param gpb The GParserBuilder to which the new object's configuration options are added
     * @return Items of the desired type
     */
    std::unique_ptr<Genome::GGenome> getObject_(Gem::Common::GParserBuilder &gpb) override {
        // Will hold the result
        auto target = std::make_unique<GMetaOptimizerIndividualT<ind_type>>();

        // Make the object's local configuration options known
        target->addConfigurationOptions(gpb);

        return target;
    }

    /***************************************************************************/
    // Data

    /** @brief The evolutionary algorithm's knobs, with the configured start values and ranges */
    std::vector<OA::TunableParam> knobs_ = OA::GEvolutionaryAlgorithm::tunableManifest();

    std::shared_ptr<typename ind_type::FACTORYTYPE>
        ind_factory_; ///< Holds a factory for our individuals. It will be added to the individuals when needed
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::Individuals */
