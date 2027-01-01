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
#include "geneva/GenevaHelperFunctions.hpp"

// Standard header files go here
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <numeric>
#include <optional>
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
#include "common/GLogger.hpp"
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
        2 // Two criteria: the mean best fitness, then the mean number of solver calls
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
inline constexpr std::string_view GMETAOPT_DEFAULT_SUB_ADAPTION_CONFIG =
    "./config/GSubAdaption.json"; ///< The default adaption file of the (sub-)evolutionary algorithms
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
    std::size_t n_runs_per_candidate = 10;
    /// The factor of the sub-optimizations in the rating after the search (0: no such rating)
    std::size_t final_rating_factor = 3;
    /// The fitness a sub-optimization has to reach, where it stops (the target MIN_SOLVER_CALLS)
    double fitness_target = 0.001;
    /// The target of the meta-optimization; MC_MIN_SOLVER_BEST_FITNESS has two results
    MetaOptimizationTarget mo_target = MetaOptimizationTarget::BEST_FITNESS;
    /// Path and name of the configuration file of the (sub-)evolutionary algorithm
    std::string sub_ea_config = std::string(GMETAOPT_DEFAULT_SUB_EA_CONFIG);
    /// The adaption file of the sub-EA; empty: the configuration derived from the genome
    std::string sub_adaption_config = std::string(GMETAOPT_DEFAULT_SUB_ADAPTION_CONFIG);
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
                "n_runs_per_candidate",
                &S::n_runs_per_candidate,
                "The number of sub-optimizations made for one candidate; what its fitness is made "
                "of\n"
                "says meta_optimization_target"
            )
                .formerly("n_runs_per_optimization"),
            setting("final_rating_factor", &S::final_rating_factor, FINAL_RATING_FACTOR_HELP),
            setting(
                "fitness_target",
                &S::fitness_target,
                "MIN_SOLVER_CALLS: the fitness a sub-optimization has to reach, at which it\n"
                "stops: at or below it, at or above it if the sub-individual is maximized"
            ),
            setting(
                "meta_optimization_target",
                &S::mo_target,
                "The target for the meta-optimization, one of these names:\n"
                "BEST_FITNESS: the mean best fitness of the sub-optimizations\n"
                "MIN_SOLVER_CALLS: the solver calls per success, those of all\n"
                "sub-optimizations divided by the number that reached fitness_target\n"
                "(the worst value if none did)\n"
                "MC_MIN_SOLVER_BEST_FITNESS: two criteria, the mean best fitness and the\n"
                "mean number of solver calls, of those that did not end early"
            ),
            setting(
                "sub_ea_config",
                &S::sub_ea_config,
                "Path and name of the configuration file used for the (sub-)evolutionary algorithm"
            ),
            setting(
                "sub_adaption_config",
                &S::sub_adaption_config,
                "The adaption file of the (sub-)evolutionary algorithm; written with the default\n"
                "if it does not exist. Empty: the configuration derived from the genome, and no\n"
                "knob can be a key of it"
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
            0 != n_runs_per_candidate,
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
 * the default: the sub-EA's number of parents, cross-over likelihood (it acts from two parents on)
 * and the constant of the rate at which its step widths adapt themselves (learning_rate_c), and the start
 * step width (sigma) of its adaption file, which is written as well if it does not exist. With an empty
 * sub_adaption_config the default leaves out the start step width.
 *
 * The size of the population is none of the default knobs. Sub-runs of equal length in iterations
 * give a large population more evaluations, so that it wins whether it uses them well or not. With the
 * size fixed (population/size of sub_ea_config) equal iterations are nearly equal evaluations. Who adds
 * the size as a knob limits the sub-runs by max_evaluations instead of max_iterations; the best
 * size then is the best one for that number of evaluations. Its lower bound must be at least twice
 * the largest number of parents, which a comma selection needs.
 *
 * Its sub-optimizations run in this process. That is the mode for cheap problems: a sub-run of a
 * parabola with a few iterations takes milliseconds, while starting a Geneva program (its
 * configuration, the random number producers) takes a large multiple of that, so running each sub-run
 * as a program of its own would spend nearly all the time on process starts. For a problem whose
 * sub-runs take seconds or more, GMetaOptimizerProgramIndividual runs the finished program with
 * generated configuration files instead, and reaches every setting of it. A sub-run that a stop
 * request cut short is not scored: the evaluation ends with an error (throwSubRunInterrupted()).
 *
 * @par The target of the meta-optimization
 * The key meta_optimization_target says what the sub-runs of a candidate are reduced to, always
 * a value to be minimized. The best fitness of a sub-individual that is maximized enters negated.
 * - BEST_FITNESS: the mean of the best fitness the sub-runs found, also of those that ended early since
 *   evaluations failed.
 * - MIN_SOLVER_CALLS: the solver calls per success, the calls of @e all sub-runs divided by the number of
 *   those that reached fitness_target. This estimates the calls it takes to reach the target when a run
 *   that misses it is started again, and is the average runtime (aRT, also ERT) of the COCO benchmarks
 *   (Hansen et al. 2016, section 4; analysed by Auger and Hansen 2005). A sub-run that reaches the
 *   target ends with that iteration, the calls of which count in full. One has reached it if the best it
 *   found is fitness_target or better, whether it ended early or not. If none has, the candidate gets
 *   worstCase().
 * - MC_MIN_SOLVER_BEST_FITNESS: two results, the mean best fitness and the mean number of solver calls,
 *   both over the sub-runs that did not end early; worstCase() for both if there is none.
 *
 * @par References
 * - N. Hansen, A. Auger, D. Brockhoff, D. Tusar, T. Tusar, "COCO: Performance Assessment",
 *   arXiv:1605.03560, 2016.
 * - A. Auger, N. Hansen, "Performance evaluation of an advanced local search evolutionary algorithm",
 *   IEEE Congress on Evolutionary Computation (CEC 2005), pp. 1777-1784, 2005.
 *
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

    /** @brief The factor of the sub-optimizations in finalRating() @return final_rating_factor */
    [[nodiscard]] std::size_t finalRatingFactor() const override {
        return meta_settings_.final_rating_factor;
    }

    /**
     * Rates the knobs' values as evaluate() does, with final_rating_factor times the
     * sub-optimizations, which are all reduced together: the target MIN_SOLVER_CALLS divides the calls
     * of all of them by the number of all that reached the fitness.
     *
     * @return The raw result vector (size == numberOfResults())
     */
    [[nodiscard]] std::vector<double> finalRating() const override {
        return this->resultOf_(
            meta_settings_.n_runs_per_candidate * meta_settings_.final_rating_factor
        );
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
     * meta-fitness (see the class). For the multi-criterion target (MC_MIN_SOLVER_BEST_FITNESS) it
     * returns {best-fitness, average-solver-calls}; otherwise a single-element vector.
     *
     * @return The raw result vector (size == numberOfResults())
     */
    [[nodiscard]] std::vector<double> evaluate() const override {
        return this->resultOf_(meta_settings_.n_runs_per_candidate);
    }

private:
    /***************************************************************************/
    /**
     * @brief Runs sub-optimizations with the values of the knobs and reduces them to the
     * meta-fitness
     * @param n_runs Their number @return The raw result vector
     */
    [[nodiscard]] std::vector<double> resultOf_(std::size_t n_runs) const {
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

        std::vector<SubRun> sub_runs;
        for(std::size_t opt = 0; opt < n_runs; opt++) {
            std::cout << "Starting measurement " << opt + 1 << " / " << n_runs << '\n';
            sub_runs.push_back(runOneSubOptimization(ea, individuals, ea_keys, rules));
        }
        return assembleEvaluationResult(sub_runs);
    }

    /***************************************************************************/
    /** @brief What evaluate() keeps of a sub-optimization (assembleEvaluationResult() reduces them) */
    struct SubRun {
        double solver_calls = 0.;
        double iterations = 0.;
        /// The best evaluation, negated if the sub-individuals are maximized; none if all failed
        std::optional<double> best_evaluation;
        bool complete = false;  ///< Whether it did not end early
        bool reached = false;   ///< Whether its best is the fitness_target or better
        bool maximized = false; ///< Whether the sub-individuals are maximized
    };

    /**
     * @brief Runs one sub-optimization with the knobs' values
     * @param ea The factory of the sub-EA
     * @param individuals The factory of the sub-individuals
     * @param ea_keys The keys of the sub-EA's settings and their values
     * @param rules The rules of the adaption file with the knobs' values (none: derived)
     * @return Its solver calls, iterations and best evaluation, and how it went
     */
    [[nodiscard]] SubRun runOneSubOptimization(
        OA::GOptimizationAlgorithmFactoryT<OA::GEvolutionaryAlgorithm> &ea,
        Genome::GIndividualFactoryT<ind_type> &individuals,
        const std::vector<std::pair<std::string, double>> &ea_keys,
        const std::shared_ptr<const OA::GAdaptionRules> &rules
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

        SubRun run{
            .solver_calls = static_cast<double>(sub_ea->nEvaluations()),
            .iterations = static_cast<double>(sub_ea->iteration()),
            .complete = not sub_ea->earlyEnd().has_value()
        };
        // With the target BEST_FITNESS a sub-run without any value is an error, which this call reports
        if(sub_ea->evaluatedAnything() or
           MetaOptimizationTarget::BEST_FITNESS == meta_settings_.mo_target) {
            auto const best = sub_ea->getBestGlobalIndividual<Genome::GGenome>();
            auto const mode = best->settings().max_mode;
            run.maximized = mode == MaxMode::MAXIMIZE;
            // The transformed fitness avoids MAX_DOUBLE
            run.best_evaluation = minOnlyTransformedFitness(*best);
            // As the quality threshold asks it, but of every sub-run, however it ended
            run.reached = isBetterOrEqual(
                sub_ea->bestGlobalFitness().raw,
                meta_settings_.fitness_target,
                mode
            );
        }
        return run;
    }

    /** @brief The mean and the standard deviation of a set, for the summary; "none" if it is empty */
    static std::string meanText(const std::vector<double> &values, double sign = 1.) {
        if(values.empty()) {
            return "none";
        }
        auto const [mean, sd] = Gem::Common::standardDeviation(values);
        std::ostringstream text;
        text << sign * mean << " +/- " << sd;
        return text.str();
    }

    /**
     * @brief evaluate() phase: reduce the sub-runs to the raw result vector, as the target says (see the
     * class), and print the summary. The second result is present only for the multi-criterion target,
     * matching numberOfResults() (2 vs 1).
     *
     * @param sub_runs The sub-runs, at least one
     * @return The raw result vector for this meta-individual
     */
    [[nodiscard]] std::vector<double>
    assembleEvaluationResult(const std::vector<SubRun> &sub_runs) const {
        using enum MetaOptimizationTarget;
        auto const target = meta_settings_.mo_target;
        // The multi-criterion target leaves out a sub-run that ended early
        std::vector<double> calls;
        std::vector<double> iterations;
        std::vector<double> bests;
        for(auto const &run : sub_runs) {
            if(run.complete or MC_MIN_SOLVER_BEST_FITNESS != target) {
                calls.push_back(run.solver_calls);
                iterations.push_back(run.iterations);
                if(run.best_evaluation) {
                    bests.push_back(*run.best_evaluation);
                }
            }
        }
        auto const n_reached = std::ranges::count_if(sub_runs, &SubRun::reached);
        auto const n_complete = std::ranges::count_if(sub_runs, &SubRun::complete);
        bool const maximized = std::ranges::any_of(sub_runs, &SubRun::maximized);

        std::vector<double> result(meta_settings_.nResults(), this->worstCase());
        if(MIN_SOLVER_CALLS == target) {
            if(n_reached > 0) {
                result[0] =
                    std::reduce(calls.begin(), calls.end()) / static_cast<double>(n_reached);
            }
        }
        else if(not bests.empty()) {
            result[0] = Gem::Common::mean(bests);
            if(MC_MIN_SOLVER_BEST_FITNESS == target) {
                result[1] = Gem::Common::mean(calls);
            }
        }

        // The best evaluation is printed as the sub-individual gives it
        std::cout << '\n'
                  << meanText(calls) << " solver calls with " << '\n'
                  << meanText(iterations) << " average iterations " << '\n'
                  << "and a best evaluation of " << meanText(bests, maximized ? -1. : 1.) << '\n'
                  << "out of " << calls.size() << " consecutive runs" << '\n'
                  << n_complete << " of " << sub_runs.size() << " sub-runs did not end early"
                  << '\n';
        if(MIN_SOLVER_CALLS == target) {
            std::cout << n_reached << " of " << sub_runs.size() << " sub-runs reached the target "
                      << meta_settings_.fitness_target << '\n';
        }
        std::cout << "evaluate() will return the value " << result[0]
                  << (maximized and MIN_SOLVER_CALLS != target
                          ? " (the best evaluation negated: the sub-problem is maximized)"
                          : "")
                  << '\n'
                  << this->print(false) // without the fitness, which is not known yet
                  << '\n';
        return result;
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
     * @brief Writes a file that does not exist, with its directory, and says so in the log
     * @param file The file (none if empty) @param content Its content
     */
    static void
    writeIfMissing(const std::filesystem::path &file, const boost::json::object &content) {
        if(file.empty() or std::filesystem::exists(file)) {
            return;
        }
        if(file.has_parent_path()) {
            std::filesystem::create_directories(file.parent_path());
        }
        Gem::Common::writeJsonFile(file, content);
        GEM_LOGGER << "The file " << file.string()
                   << " of the meta-optimizer did not exist; it was written with the default."
                   << '\n'
                   << GEM_LOGGING;
    }

    /**
     * @brief The default tuning description (see the class)
     * @param c The configuration, which names the files of the sub-EA
     * @return The JSON object
     */
    static boost::json::object defaultTuning(const Config &c) {
        std::string const ea_file = fileNameOf(c.sub_ea_config);
        boost::json::array knobs;
        const auto add = [&knobs](
                             std::string_view file,
                             std::string_view key,
                             std::string_view type,
                             std::string_view scale,
                             std::array<double, 3> const &range // lower, upper, init
                         ) {
            knobs.push_back(
                boost::json::object{
                    {"file", file},
                    {"key", key},
                    {"type", type},
                    {"scale", scale},
                    {"lower", range[0]},
                    {"upper", range[1]},
                    {"init", range[2]}
                }
            );
        };
        add(ea_file, "population/n_parents", "int", "linear", {1., 5., 1.});
        add(ea_file, "amalgamation_probability", "double", "linear", {0., 1., 0.});
        add(ea_file, "learning_rate_c", "double", "log", {0.1, 10., 1.});
        if(not c.sub_adaption_config.empty()) {
            add(fileNameOf(c.sub_adaption_config),
                "defaults/double/sigma",
                "double",
                "log",
                {0.001, 0.5, OA::GaussSettings{}.sigma});
        }
        return {{"knobs", knobs}};
    }

    /**
     * @brief The tuning description of a configuration: the content of its file. It and the adaption
     * file of the sub-EA are written with their defaults if they do not exist.
     * @param c The configuration
     * @return The JSON text
     */
    static std::string tuningText(const Config &c) {
        boost::json::object const sigma{{"value", OA::GaussSettings{}.sigma}};
        writeIfMissing(c.sub_adaption_config, {{"defaults", {{"double", {{"sigma", sigma}}}}}});
        writeIfMissing(c.tuning_file, defaultTuning(c));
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
