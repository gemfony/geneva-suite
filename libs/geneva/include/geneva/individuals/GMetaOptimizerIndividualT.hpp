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
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// Boost header files go here
#include <boost/json.hpp>

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GJsonIO.hpp"
#include "common/GSettings.hpp"
#include "common/GStopRequest.hpp"
#include "common/GTemplateClassName.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"
#include "geneva/individuals/GFunctionIndividual.hpp"
#include "geneva/individuals/GMetaKnobs.hpp"
#include "geneva/oa/GAdaption.hpp"
#include "geneva/oa/GAdaptionRules.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GMetaEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"

namespace Gem::Geneva::Individuals {

/******************************************************************************/
// Different types of optimization targets
enum class MetaOptimizationTarget : Gem::Common::ENUMBASETYPE {
    BEST_FITNESS = 0,
    MIN_SOLVER_CALLS = 1,
    MC_MIN_SOLVER_BEST_FITNESS =
        2 // Multi-criterion optimization with least number of solver calls and best average fitness as targets
};

/**
 * @brief The names of the meta-optimization targets, in words, as the report of the best
 * settings names them
 */
constexpr auto gem_enum_names(MetaOptimizationTarget) {
    return std::to_array<std::pair<MetaOptimizationTarget, std::string_view>>(
        {{MetaOptimizationTarget::BEST_FITNESS, "BEST_FITNESS"},
         {MetaOptimizationTarget::MIN_SOLVER_CALLS, "MIN_SOLVER_CALLS"},
         {MetaOptimizationTarget::MC_MIN_SOLVER_BEST_FITNESS, "MC_MIN_SOLVER_BEST_FITNESS"}}
    );
}

/******************************************************************************/
// MetaOptimizationTarget streams as its underlying numeric value through the
// shared machinery in GCommonEnums.hpp (its values are those of its name
// table). Re-export the operators so ADL finds them in this namespace.
using Gem::Common::operator<<;
using Gem::Common::operator>>;

/******************************************************************************/
// Default settings of the individual

inline constexpr std::string_view GMETAOPT_DEFAULT_SUB_EA_CONFIG =
    "./config/GSubEvolutionaryAlgorithm.json"; ///< The default configuration file for the (sub-)evolutionary algorithms
/**
 * The configuration file of GMetaOptimizerIndividualT, relative to the working directory, for the
 * programs that do not name another one.
 */
inline constexpr std::string_view GMETAOPTIMIZERINDIVIDUAL_CONFIG_FILE =
    "./config/GMetaOptimizerIndividual.json";

/******************************************************************************/
/**
 * @brief The settings of a meta-optimizer individual (GMetaOptimizerIndividualT::metaSettings()),
 * the keys of its configuration file: the tuning description, how many sub-optimizations it runs
 * per evaluation, what it optimizes for, and the files of the sub-EA and of the tuned individual.
 * The settings of its genome (GGenome::settings()) are separate.
 */
struct GMetaOptimizerSettings {
    /// The tuning description (see GMetaOptimizerIndividualT)
    std::filesystem::path tuning_file = "./config/GMetaOptimizerInProcessTuning.json";
    /// The number of sub-optimizations per evaluation (> 0)
    std::size_t n_runs_per_optimization = 10;
    /// The fitness below which a sub-optimization stops (the target MIN_SOLVER_CALLS)
    double fitness_target = 0.001;
    /// The target of the meta-optimization; MC_MIN_SOLVER_BEST_FITNESS has two results
    MetaOptimizationTarget mo_target = MetaOptimizationTarget::BEST_FITNESS;
    /// Path and name of the configuration file of the (sub-)evolutionary algorithm
    std::string sub_ea_config = std::string(GMETAOPT_DEFAULT_SUB_EA_CONFIG);
    /// The adaption file of the sub-EA; empty: the configuration derived from the genome
    std::string sub_adaption_config;
    /// The configuration file of the tuned individual; empty: its default file
    std::string sub_individual_config;

    /**
     * @brief The description of the settings (the keys of the configuration file)
     * @return A tuple of the entries
     */
    static auto keys() {
        using S = GMetaOptimizerSettings;
        using Gem::Common::setting;
        return std::make_tuple(
            setting(
                "tuning_file",
                &S::tuning_file,
                "The tuning description: the keys of the sub-EA's configuration and adaption files "
                "that are searched, with their ranges"
            ),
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
                "BEST_FITNESS\n"
                "MIN_SOLVER_CALLS\n"
                "MC_MIN_SOLVER_BEST_FITNESS"
            ),
            setting(
                "sub_ea_config",
                &S::sub_ea_config,
                "Path and name of the configuration file used for the (sub-)evolutionary algorithm"
            ),
            setting(
                "sub_adaption_config",
                &S::sub_adaption_config,
                "The adaption file of the (sub-)evolutionary algorithm (empty: the configuration "
                "derived from the genome)"
            ),
            setting(
                "sub_individual_config",
                &S::sub_individual_config,
                "The configuration file of the tuned individual (empty: its default file)"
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
        return MetaOptimizationTarget::MC_MIN_SOLVER_BEST_FITNESS == mo_target ? 2 : 1;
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
 * This individual performs "meta optimization": it searches settings of an evolutionary algorithm
 * by running that algorithm on a given "sub-"individual. Its genome holds the knobs of its tuning
 * description, the format GMetaOptimizerProgramIndividual reads (geneva/individuals/GMetaKnobs.hpp):
 * each knob is a key of the sub-EA's configuration file (sub_ea_config), set with
 * Gem::Common::setSettingValue(), or of its adaption file (sub_adaption_config), set in the file's
 * content before GAdaptionRules reads it; its "file" names one of the two by its file name. The
 * description may hold the part "knobs" only. A tuning file that does not exist is written with
 * the default: the sub-EA's number of parents, size of the population and cross-over likelihood.
 *
 * Its sub-optimizations run in this process. That is the mode for cheap problems: a sub-run of a
 * parabola with a few iterations takes milliseconds, while starting a Geneva program (its
 * configuration, the random number producers) takes a large multiple of that, so running each sub-run
 * as a program of its own would spend nearly all the time on process starts. For a problem whose
 * sub-runs take seconds or more, GMetaOptimizerProgramIndividual runs the finished program with
 * generated configuration files instead, and reaches every setting of it. A sub-run that a stop
 * request cut short is not scored: the evaluation ends with an error (throwSubRunInterrupted()). Nor
 * is one that ended early, since evaluations failed, where the target counts solver calls: it made few
 * of them because it failed. For the target BEST_FITNESS it counts with the best it found. The best fitness
 * of a sub-individual that is maximized enters negated, since the meta-fitness is minimized.
 * Its factory is Genome::GIndividualFactoryT; the sub-individuals come from the factory of
 * @p ind_type, which reads sub_individual_config.
 *
 * @tparam ind_type The type of sub-individual whose optimization is being tuned
 */
template <typename ind_type = Gem::Geneva::Individuals::GFunctionIndividual>
class GMetaOptimizerIndividualT // NOLINT(cppcoreguidelines-special-member-functions)
  : public Genome::GGenomeT<GMetaOptimizerIndividualT<ind_type>>
  , public OA::GMetaUmbrellaI {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief Single declaration of this class's local data members */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("meta_settings_", self.meta_settings_),
            Gem::Common::makeMember("tuning_", self.tuning_)
        );
    }

    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The class name, one per instantiation: also the tag in checkpoints and on the network. */
    static constexpr std::string_view class_name =
        Gem::Common::templateClassName<"GMetaOptimizerIndividualT", &ind_type::class_name>();

    /** @brief The values of the configuration file (Genome::GIndividualFactoryT) */
    using Config = GMetaOptimizerSettings;

    /** @brief The default constructor; the factory installs the genome and the settings */
    GMetaOptimizerIndividualT() = default;
    /** @brief The copy constructor @param cp The individual to copy */
    GMetaOptimizerIndividualT(const GMetaOptimizerIndividualT<ind_type> &cp) = default;
    ~GMetaOptimizerIndividualT() override = default;

    /**
     * @brief One labelled group per knob of the tuning description
     * @param c The configuration, which names the tuning description
     * @return The genome
     * @throws GException if the tuning description is incomplete or wrong
     */
    static Genome::GGenomeData buildGenome(const Config &c) {
        return metaKnobGenome(knobsOf(tuningText(c), c));
    }

    /**
     * @brief Takes over the settings and the tuning description (its text: a resumed run keeps the
     * one its checkpoint holds)
     * @param ind The individual the factory produced @param c The configuration
     */
    static void applyConfig(GMetaOptimizerIndividualT &ind, const Config &c) {
        ind.setMetaSettings(c);
        ind.tuning_ = tuningText(c);
    }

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

    /**
     * The knobs and their values, for GMetaOptimizationMonitor.
     *
     * @return "FILE:KEY" and the value of each knob, in the order of the tuning description; none
     *         before the factory gave the individual its tuning description
     */
    [[nodiscard]] std::vector<std::pair<std::string, double>> knobs() const override {
        if(tuning_.empty()) {
            return {};
        }
        auto const all = knobsOf(tuning_, meta_settings_);
        auto const values = metaKnobValues(*this, all);
        std::vector<std::pair<std::string, double>> result;
        result.reserve(all.size());
        for(std::size_t k = 0; k < all.size(); ++k) {
            result.emplace_back(all[k].label(), values[k]);
        }
        return result;
    }

    /**
     * Emit information about this individual
     *
     * @param with_fitness Whether the fitness line should be included in the output
     * @return The target and one "FILE:KEY = VALUE" line per knob
     */
    [[nodiscard]] std::string print(bool with_fitness = true) const {
        std::ostringstream result;
        if(with_fitness) {
            bool const unprocessed = (not this->is_processed() || this->has_errors());
            result << "Fitness = "
                   << (unprocessed ? this->worstCase() : this->transformedFitness(0))
                   << (unprocessed ? " // unprocessed or error" : "") << '\n';
        }
        result << "Optimization target: \"" << Gem::Common::enumName(meta_settings_.mo_target)
               << "\"" << '\n';
        for(auto const &[label, value] : knobs()) {
            result << label << " = " << value << '\n';
        }
        return result.str();
    }

    /***************************************************************************/
    /**
     * @brief Changes this individual for the standard tests: the genome's change and, once the genome
     * is built, an adaption of its values with the configuration derived from the genome.
     *
     * @return Whether the individual was changed (always true)
     */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): it calls the base's
    bool modifyForTest() {
        Genome::GGenome::modifyForTest();
        if(this->template countParameters<std::int32_t>() +
               this->template countParameters<double>() >
           0) {
            // The genome is structure-only; adapt it with the configuration derived from it.
            Gem::Geneva::OptimizationAlgorithms::GStandaloneAdaptor(
                *this,
                OA::defaultAdaptionConfig(*this)
            )
                .adapt(*this);
        }
        return true;
    }

protected:
    /***************************************************************************/
    /**
     * The evaluation hook: runs the sub-optimizations with the values of the knobs and returns the
     * meta-fitness. For the multi-criterion target (MC_MIN_SOLVER_BEST_FITNESS) it returns
     * {best-fitness, average-solver-calls}; otherwise a single-element vector.
     *
     * @return The raw result vector (size == numberOfResults())
     */
    [[nodiscard]] std::vector<double> evaluate() const override {
        // A setting changed through metaSettings() is checked now; a target changed there has not
        // set the number of results
        meta_settings_.check();
        Gem::Common::checkThat(
            this->numberOfResults() == meta_settings_.nResults(),
            "GMetaOptimizerIndividualT: the target was changed through metaSettings(); ",
            "setMetaSettings() sets the number of results it needs"
        );

        auto const all = knobsOf(tuning_, meta_settings_);
        auto const values = metaKnobValues(*this, all);
        std::string const ea_file = fileNameOf(meta_settings_.sub_ea_config);
        std::vector<std::pair<std::string, double>> ea_keys;
        std::shared_ptr<const OA::GAdaptionRules> rules;
        if(not meta_settings_.sub_adaption_config.empty()) {
            boost::json::value adaption =
                Gem::Common::parseJsonFile(meta_settings_.sub_adaption_config);
            Gem::Common::checkThat(
                adaption.is_object(),
                "The adaption file ",
                meta_settings_.sub_adaption_config,
                " holds no JSON object"
            );
            // The knobs as overrides of the file, which refuse a key it does not hold
            boost::json::object overrides;
            for(std::size_t k = 0; k < all.size(); ++k) {
                if(all[k].file != ea_file) {
                    setJsonAt(overrides, all[k].key, knobValue(all[k], values[k]));
                }
            }
            Gem::Common::applyConfigOverrides(adaption, overrides);
            rules = std::make_shared<const OA::GAdaptionRules>(
                adaption,
                meta_settings_.sub_adaption_config
            );
        }
        for(std::size_t k = 0; k < all.size(); ++k) {
            if(all[k].file == ea_file) {
                ea_keys.emplace_back(all[k].key, values[k]);
            }
        }

        OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm> ea(
            meta_settings_.sub_ea_config
        );
        auto individuals =
            meta_settings_.sub_individual_config.empty()
                ? Genome::GIndividualFactoryT<ind_type>()
                : Genome::GIndividualFactoryT<ind_type>(meta_settings_.sub_individual_config);

        SubRunMeasurements measurements;
        for(std::size_t opt = 0; opt < meta_settings_.n_runs_per_optimization; opt++) {
            std::cout << "Starting measurement " << opt + 1 << " / "
                      << meta_settings_.n_runs_per_optimization << '\n';
            runOneSubOptimization(ea, individuals, ea_keys, rules, measurements);
        }
        return assembleEvaluationResult(measurements);
    }

private:
    /***************************************************************************/
    /**
     * @brief The per-run measurements evaluate() accumulates across the sub-optimizations and then
     * reduces to the raw result (see runOneSubOptimization / assembleEvaluationResult).
     */
    struct SubRunMeasurements {
        std::vector<double> solver_calls;
        std::vector<double> iterations;
        std::vector<double> best_evaluations; ///< Negated if the sub-individuals are maximized
        bool maximized = false;               ///< Whether the sub-individuals are maximized
    };

    /**
     * @brief Runs one sub-optimization with the knobs' values and appends its solver calls,
     * iterations and best evaluation to @p measurements
     * @param ea The factory of the sub-EA
     * @param individuals The factory of the sub-individuals
     * @param ea_keys The keys of the sub-EA's settings and their values
     * @param rules The rules of the adaption file with the knobs' values (none: derived)
     * @param measurements The measurements so far
     */
    void runOneSubOptimization(
        OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm> &ea,
        Genome::GIndividualFactoryT<ind_type> &individuals,
        const std::vector<std::pair<std::string, double>> &ea_keys,
        const std::shared_ptr<const OA::GAdaptionRules> &rules,
        SubRunMeasurements &measurements
    ) const {
        // The inner optimization submits to the one process-wide work consumer (the default). This is
        // safe because this individual is evaluated by GMetaEvolutionaryAlgorithm on its own orchestration
        // pool -- distinct from that work consumer -- so the inner submission never starves the pool this
        // evaluation runs on.
        std::unique_ptr<OA::GEvolutionaryAlgorithm> const sub_ea =
            ea.get<OA::GEvolutionaryAlgorithm>();

        //! [meta.populatesubea]
        for(auto const &[key, value] : ea_keys) {
            Gem::Common::setSettingValue(sub_ea->settings(), key, value);
        }
        std::size_t const pop_size = sub_ea->settings().population_size;
        for(std::size_t ind = 0; ind < pop_size; ind++) {
            sub_ea->push_back(individuals.get());
        }
        if(rules) {
            sub_ea->setAdaptionRules(rules);
        }
        //! [meta.populatesubea]

        // The sub-EA stops as its configuration file says; MIN_SOLVER_CALLS also stops on the
        // quality threshold. It is quiet.
        sub_ea->settings().emit_termination_reason = false;
        if(MetaOptimizationTarget::MIN_SOLVER_CALLS == meta_settings_.mo_target) {
            sub_ea->settings().quality_threshold = meta_settings_.fitness_target;
        }
        sub_ea->settings().report_interval = 0;
        sub_ea->optimize();

        // A stop request ends the sub-run after its current iteration: its result is not scored
        if(Gem::Common::stopRequested()) {
            OA::throwSubRunInterrupted("GMetaOptimizerIndividualT");
        }

        if(auto const early = sub_ea->earlyEnd()) {
            Gem::Common::checkThat(
                MetaOptimizationTarget::BEST_FITNESS == meta_settings_.mo_target,
                "GMetaOptimizerIndividualT: a sub-optimization ended early after ",
                sub_ea->nEvaluations(),
                " solver calls, which says nothing about the calls a complete one makes.\n",
                *early
            );
        }

        auto const best_individual = sub_ea->getBestGlobalIndividual<Genome::GGenome>();
        measurements.solver_calls.push_back(static_cast<double>(sub_ea->nEvaluations()));
        measurements.iterations.push_back(static_cast<double>(sub_ea->iteration()));
        // The transformed fitness avoids MAX_DOUBLE
        measurements.maximized = best_individual->settings().max_mode == MaxMode::MAXIMIZE;
        measurements.best_evaluations.push_back(minOnlyTransformedFitness(*best_individual));
    }

    /**
     * @brief evaluate() phase: reduce the per-run measurements to the raw result vector, reporting the
     * summary statistics. The secondary (average solver calls) is present only for the multi-criterion
     * target, matching numberOfResults() (2 vs 1).
     *
     * @param measurements The per-run solver-call / iteration / best-evaluation accumulators
     * @return The raw result vector for this meta-individual
     */
    [[nodiscard]] std::vector<double>
    assembleEvaluationResult(const SubRunMeasurements &measurements) const {
        std::tuple<double, double> sd = Gem::Common::standardDeviation(measurements.solver_calls);
        std::tuple<double, double> itmean = Gem::Common::standardDeviation(measurements.iterations);
        std::tuple<double, double> best_mean =
            Gem::Common::standardDeviation(measurements.best_evaluations);

        // MC_MIN_SOLVER_BEST_FITNESS adds the solver calls as its second criterion below
        double const evaluation =
            MetaOptimizationTarget::MIN_SOLVER_CALLS == meta_settings_.mo_target
                ? std::get<0>(sd)
                : std::get<0>(best_mean);

        // The best evaluation is printed as the sub-individual gives it
        double const sign = measurements.maximized ? -1. : 1.;
        std::cout << '\n'
                  << std::get<0>(sd) << " +/- " << std::get<1>(sd) << " solver calls with " << '\n'
                  << std::get<0>(itmean) << " +/- " << std::get<1>(itmean) << " average iterations "
                  << '\n'
                  << "and a best evaluation of " << sign * std::get<0>(best_mean) << " +/- "
                  << std::get<1>(best_mean) << '\n'
                  << "out of " << meta_settings_.n_runs_per_optimization << " consecutive runs"
                  << '\n'
                  << "evaluate() will return the value " << evaluation
                  << (measurements.maximized and
                              MetaOptimizationTarget::MIN_SOLVER_CALLS != meta_settings_.mo_target
                          ? " (the best evaluation negated: the sub-problem is maximized)"
                          : "")
                  << '\n'
                  << this->print(false) // without the fitness, which is not known yet
                  << '\n';

        if(MetaOptimizationTarget::MC_MIN_SOLVER_BEST_FITNESS == meta_settings_.mo_target) {
            return {evaluation, std::get<0>(sd)};
        }
        return {evaluation};
    }

    /** @brief The file name of a path @param path The path @return Its last part */
    static std::string fileNameOf(const std::string &path) {
        return std::filesystem::path(path).filename().string();
    }

    /** @brief A knob's value as JSON @param knob The knob @param value Its value @return It */
    static boost::json::value knobValue(const GMetaKnob &knob, double value) {
        return knob.is_integer ? boost::json::value(static_cast<std::int64_t>(value))
                               : boost::json::value(value);
    }

    /**
     * @brief The tuning description of a configuration: the content of its file; a file that does
     * not exist is written with the default (the sub-EA's parents, population size and cross-over
     * likelihood)
     * @param c The configuration
     * @return The JSON text
     */
    static std::string tuningText(const Config &c) {
        if(not std::filesystem::exists(c.tuning_file)) {
            std::string const file = fileNameOf(c.sub_ea_config);
            boost::json::array knobs;
            const auto add = [&knobs, &file](
                                 std::string_view key,
                                 std::string_view type,
                                 double lower,
                                 double upper,
                                 double init
                             ) {
                knobs.push_back(
                    boost::json::object{
                        {"file", file},
                        {"key", key},
                        {"type", type},
                        {"lower", lower},
                        {"upper", upper},
                        {"init", init}
                    }
                );
            };
            add("population/n_parents", "int", 1., 5., 1.);
            add("population/size", "int", 10., 255., 101.);
            add("amalgamation_probability", "double", 0., 1., 0.);
            if(c.tuning_file.has_parent_path()) {
                std::filesystem::create_directories(c.tuning_file.parent_path());
            }
            Gem::Common::writeJsonFile(c.tuning_file, boost::json::object{{"knobs", knobs}});
        }
        return Gem::Common::loadTextDataFromFile(c.tuning_file);
    }

    /**
     * @brief The knobs of a tuning description, checked against the settings: each names the file
     * of the sub-EA's configuration or of its adaption file, and a key of the sub-EA's
     * configuration is one of its numbers
     * @param text The tuning description @param c The settings
     * @return The knobs
     * @throws GException if the description is wrong, or a knob does not fit the settings
     */
    static std::vector<GMetaKnob> knobsOf(const std::string &text, const Config &c) {
        using Gem::Common::checkThat;
        boost::json::value const v = Gem::Common::parseJsonString(text, "the tuning description");
        checkThat(v.is_object(), "The tuning description must be a JSON object");
        for(auto const &part : v.as_object()) {
            checkThat(
                part.key() == "knobs",
                R"(The tuning description of the in-process meta-optimizer has the part ")",
                std::string(part.key()),
                R"("; it reads "knobs" only)"
            );
        }
        auto knobs = metaKnobsOf(v.as_object());
        std::string const ea_file = fileNameOf(c.sub_ea_config);
        std::string const adaption_file = fileNameOf(c.sub_adaption_config);
        OA::GEvolutionaryAlgorithmSettings probe;
        for(auto const &knob : knobs) {
            if(knob.file == ea_file) {
                Gem::Common::setSettingValue(probe, knob.key, knob.init);
            }
            else {
                checkThat(
                    not adaption_file.empty() and knob.file == adaption_file,
                    "The knob ",
                    knob.label(),
                    " names a file that is neither the sub-EA's configuration (",
                    ea_file,
                    ") nor its adaption file (",
                    adaption_file.empty() ? std::string("none") : adaption_file,
                    ")"
                );
            }
        }
        return knobs;
    }

    /***************************************************************************/

    GMetaOptimizerSettings meta_settings_; ///< The settings of this meta-optimizer
    std::string tuning_;                   ///< The tuning description, as JSON text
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

} /* namespace Gem::Geneva::Individuals */
