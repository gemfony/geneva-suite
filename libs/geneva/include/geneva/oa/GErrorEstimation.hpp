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
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GActionCriterionT.hpp"
#include "geneva/oa/GHaltCriterionT.hpp"
#include "geneva/oa/GHesseError.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * What the error estimate computes, each mode including the one before it
 */
enum class ErrorEstimationMode : std::uint8_t {
    /// Parameter-fixed (parabolic) errors from the diagonal of the Hessian: 2n evaluations
    DIAGONAL = 0,
    /// The full Hessian, inverted to the covariance: profiled errors and correlations, 2n^2 evaluations
    FULL = 1,
    /// FULL, and the MINOS asymmetric errors: the profiled objective re-minimized per bound
    MINOS = 2
};

/** @brief The names of the error-estimation modes, as a configuration file holds them */
constexpr auto gem_enum_names(ErrorEstimationMode) {
    return std::to_array<std::pair<ErrorEstimationMode, std::string_view>>(
        {{ErrorEstimationMode::DIAGONAL, "DIAGONAL"},
         {ErrorEstimationMode::FULL, "FULL"},
         {ErrorEstimationMode::MINOS, "MINOS"}}
    );
}

/******************************************************************************/
/**
 * @brief The settings of the error estimate: the base's, the mode, the error definition, the
 * curvature step, the dimension up to which the covariance is built, the result file, the check of the
 * quadratic model and the profile contours
 */
//! [errors-settings]
struct GErrorEstimationSettings : GOptimizationAlgorithmSettings {
    /// What is computed (DIAGONAL, FULL or MINOS)
    ErrorEstimationMode mode = ErrorEstimationMode::FULL;
    double error_definition = 1.; ///< The MINUIT error definition UP (1 = chi^2, 0.5 = -logL; > 0)
    /// The first step of the second differences, per mill of each value range (]0, 1000])
    double first_step = 0.1;
    /// The dimension above which FULL and MINOS compute only the diagonal (> 0)
    std::size_t max_full_dimension = 64;
    /// The JSON file the estimate is written to (not set: none)
    std::optional<std::filesystem::path> result_file = "./records/errors.json";
    /// Whether the quadratic model is checked at the ends of the axes of the error ellipsoid
    bool ellipse_check = true;
    /// The largest deviation of a rise from UP, as a fraction of UP, for which it holds (> 0)
    double ellipse_tolerance = 0.1;
    /// The pairs of parameters whose profile contours are computed, each "i,j" (empty: none)
    std::vector<std::string> contour_pairs;
    /// The levels of the contours, as multiples of UP (each > 0)
    std::vector<double> contour_levels{1.};
    /// The points of each contour (at least 4)
    std::size_t contour_points = 36;
    /// How slow, missing and failed evaluations are treated (the all-values preset)
    Gem::Courtier::GSubmissionPolicy submission = Gem::Courtier::GSubmissionPolicy::allValues();
    //! [errors-settings]

    /**
     * @brief The description of the settings: the base's and this struct's
     * @return A tuple of the entries
     */
    static auto keys() {
        using S = GErrorEstimationSettings;
        using Gem::Common::setting;
        return std::tuple_cat(
            Gem::Common::addToComment(
                GOptimizationAlgorithmSettings::keysWithoutRestarts(),
                "max_stall_iterations",
                "The limit has no effect here: the estimate is made in one iteration"
            ),
            std::make_tuple(
                setting(
                    "mode",
                    &S::mode,
                    "What is computed at the best individual handed in:\n"
                    "DIAGONAL = parameter-fixed (parabolic) errors from the diagonal of the "
                    "Hessian,\n"
                    "FULL = the full Hessian -> covariance -> profiled errors and correlations,\n"
                    "MINOS = FULL and the asymmetric (profiled) MINOS errors"
                ),
                setting(
                    "error_definition",
                    &S::error_definition,
                    "The MINUIT error definition UP: the objective increase\n"
                    "defining one standard deviation (1 = chi^2, 0.5 = -logL)"
                ),
                setting(
                    "first_step",
                    &S::first_step,
                    "The first step of the second differences, in per mill of the allowed\n"
                    "or expected value range of a parameter; each parameter's step is then\n"
                    "adapted until f(x+-h) rises by about 0.01 UP"
                )
                    .formerly("finite_step"),
                setting(
                    "max_full_dimension",
                    &S::max_full_dimension,
                    "The number of parameters above which FULL and MINOS compute\n"
                    "only the diagonal (a full Hessian costs 2n^2 evaluations)"
                ),
                setting(
                    "result_file",
                    &S::result_file,
                    "null: none. The JSON file the estimate is written to (its directory is\n"
                    "created): the parameters, their errors and MINOS errors, the covariance and\n"
                    "correlation matrices, the condition number, the evaluations, and whether a\n"
                    "point better than the best individual was found (minimum_not_reached).\n"
                    "Two runs in one directory share the default file: the later replaces it"
                ),
                setting(
                    "ellipse_check",
                    &S::ellipse_check,
                    "Whether the quadratic model behind the errors is checked: at both ends of\n"
                    "each axis of the error ellipsoid, where the model predicts a rise of UP,\n"
                    "the objective is evaluated (2n evaluations, n the number of parameters; an\n"
                    "end outside a range is not). It finds errors that are wrong because the\n"
                    "objective is noisy or far from quadratic, and may warn as well where an\n"
                    "error is off by less than 20 %"
                ),
                setting(
                    "ellipse_tolerance",
                    &S::ellipse_tolerance,
                    "The largest deviation of a measured rise from UP, as a fraction of UP, for\n"
                    "which the quadratic model holds (along an axis the error scales with\n"
                    "1/sqrt(rise): 0.1 moves it by at most about 5 %)"
                ),
                setting(
                    "contour_pairs",
                    &S::contour_pairs,
                    "The pairs of parameters whose profile contours are computed, each \"i,j\"\n"
                    "with the indices of the parameters as the result lists them (FULL or\n"
                    "MINOS). Each point re-minimizes all other parameters: a contour costs its\n"
                    "points times about 40 such minimizations"
                ),
                setting(
                    "contour_levels",
                    &S::contour_levels,
                    "The levels of the contours, as multiples of UP (1, 4, 9: one, two and\n"
                    "three errors of a single parameter)"
                ),
                setting(
                    "contour_points",
                    &S::contour_points,
                    "The points of each contour, at equal angles of the error ellipse"
                ),
                Gem::Common::settingBlock("submission", &S::submission)
            )
        );
    }

    /** @brief Refuses settings that do not fit (the base's check() first) */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;

    /** @brief The pairs of contour_pairs as indices; refuses an entry that is not "i,j" */
    [[nodiscard]] std::vector<std::pair<std::size_t, std::size_t>> contourIndexPairs() const;

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GErrorEstimationSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }
};

/******************************************************************************/
/**
 * @brief The MINUIT-style parameter errors at the best individual it is given, as an algorithm of its
 * own: it runs no search, so it belongs at the end of a chain (-a ea,cgd,errors) or after any other
 * algorithm, and works on a start population as well.
 *
 * @details
 * Its run is one iteration. The individuals it is given are evaluated where they are due (a hand-over
 * from another algorithm is evaluated already), the best of them is the centre, and GHesseError
 * measures the curvature of the raw value of the main criterion (negated for a maximized one; never
 * what an evaluation policy made of it) around it by finite differences: the diagonal of the Hessian always, the full Hessian and its inverse with FULL and
 * MINOS, and the MINOS bounds with MINOS (see GHesseError). Every probe point is a copy of the centre,
 * submitted through the process's consumer like any evaluation -- threads, network or GPU -- and
 * counted in the evaluations of the run.
 *
 * The probes are taken in the normalized internal coordinate (each range of width 1, the first step
 * first_step per mill of it, then adapted per parameter); the result (errorEstimate()) is given in
 * the user's units: the active floating-point parameters (the double ones first, then the float ones)
 * at the centre, their errors, the covariance and the MINOS bounds. It is also written to the log at
 * the end of the run, each error with its kind (profiled or parameter-fixed). No probe leaves the
 * range of a bounded parameter: one that would is measured one-sided and marked (at_bound), and a
 * MINOS bound that reaches the range's end says so (MinosStatus::AT_LIMIT). Another parameter that
 * reaches the end of its range on the way of a MINOS bound or a contour rests there: the interval is that
 * of the objective within the ranges, and the parameters at their bound are named. A parameter without bounds
 * ends likewise where its type does. A probe that violates a
 * constraint under an evaluation policy other than SIMPLE has no value: the estimate then ends
 * without a result, saying why.
 *
 * The population is not changed: the bests of the run are the ones handed in, and the probes are not
 * among them. A probe without a result ends the algorithm early (the estimate is then not made).
 *
 * The estimate is made at the best individual, wherever the algorithm before it stopped. If a point
 * the estimate evaluates -- a probe, or a point of a MINOS profile -- is better than it beyond
 * GHesseError::MINIMUM_TOLERANCE, the best individual is not the minimum: the result says so
 * (minimum_not_reached, with that point and its value), the log warns and marks the errors as not
 * valid at the minimum. The centre is not moved: run the minimizer again from that point (in code,
 * with an individual set to it; on the command line, for example, -a cgd,errors with
 * --start_individual) and estimate again.
 *
 * Two options, off by default, look at the objective beyond the curvature at the centre. With
 * ellipse_check the quadratic model is checked: along each principal axis of the error ellipsoid (the
 * parameter axes in the mode DIAGONAL, or without a valid covariance) the objective is evaluated at
 * both ends, where the model predicts a rise of UP; the result reports the measured rises, the largest
 * deviation from UP, and whether it lies within ellipse_tolerance (ellipse_holds). An end outside a
 * parameter's range is not evaluated. When the model does not hold, the log warns that the HESSE errors
 * are not to be trusted. With contour_pairs (FULL or MINOS) the profile contour of each named pair of
 * parameters is computed at each level of contour_levels, as MINUIT's MNCONTOUR does: contour_points
 * points, at each of which all other parameters are minimized again (the profiles of MINOS); a contour
 * that reaches the end of a parameter's range is cut there. Both are in errorEstimate() and the result
 * file.
 *
 * With the setting result_file (by default ./records/errors.json) the estimate is also written as
 * JSON (writeResultFile_()); a new run removes the file of the run before it first, so that a run
 * without an estimate leaves none. Two runs in one working directory share the default file. A file
 * that cannot be removed or written is warned about, the run goes on.
 */
class GErrorEstimation // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOptimizationAlgorithmT<GErrorEstimation> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;

public:
    // Identifiers consumed by the GOptimizationAlgorithmT scaffold.
    static constexpr std::string_view class_name = "GErrorEstimation";
    static constexpr std::string_view oa_algorithm_name = "Parameter Error Estimation";
    static constexpr std::string_view oa_mnemonic = "errors";
    /**
     * @brief The personality traits getPersonalityTraits_() hands out: an individual only needs to
     * know its position in the population.
     */
    using personality_traits_type = GPositionPersonalityTraits;

private:
    /** @brief Single declaration of this class's local data members */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("settings_", self.settings_),
            Gem::Common::makeMember("estimate_", self.estimate_)
        );
    }

    // serialize(), load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base (via GOptimizationAlgorithmT).
    ///////////////////////////////////////////////////////////////////////

public:
    /** @brief The default constructor */
    GErrorEstimation();
    /** @brief A standard copy constructor */
    GErrorEstimation(const GErrorEstimation &) = default;
    ~GErrorEstimation() override = default;

    /** @brief The settings struct of this algorithm */
    using settings_type = GErrorEstimationSettings;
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
     * @brief The estimate of the last run, in the user's units; not valid before a run, or when the
     * run ended early @return The estimate
     */
    //! [errors-estimate-accessor]
    [[nodiscard]] const GHesseErrorResult &errorEstimate() const noexcept {
        return estimate_;
    }
    //! [errors-estimate-accessor]

private:
    /** @brief A probe without a result ends this algorithm early @return true */
    [[nodiscard]] bool needsEveryValue_() const override {
        return true;
    }
    /** @brief A value is that of the probe it submitted @return true */
    [[nodiscard]] bool demandsUnchangedItems_() const override {
        return true;
    }
    /** @brief Its one iteration is the best so far @return false */
    [[nodiscard]] bool iterationCanBeWorse_() const override {
        return false;
    }

    /** @brief A new run forgets the estimate of the one before */
    void initRunState_() override;

    /** @brief Evaluates the population and makes the estimate at its best individual */
    Fitness cycleLogic_() override;
    class GErrorsEstimated;
    /** @brief Evaluates the individuals of the population that are due */
    void evaluatePopulation_() override;
    /**
     * @brief The evaluations of the iteration: the population and the probes (none stated for MINOS,
     * whose profiles are not bounded) @return The number, or nothing
     */
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override;
    /** @brief The error estimation cannot begin anew @return Why */
    [[nodiscard]] std::string whyNoRestarts_() const override {
        return "it examines the individual it was given and searches nothing";
    }
    /** @brief Checks the genome and sets the configured population size to the size given */
    void adjustPopulation_() override;

    /** @brief The options of GHesseError for the settings and the ranges of the centre */
    [[nodiscard]] GHesseErrorOptions hesseOptions_(const Genome::GGenome &centre) const;
    /** @brief Converts an estimate made in the normalized coordinate to the user's units */
    static void toUserUnits_(GHesseErrorResult &estimate, const Genome::GGenome &centre);
    /** @brief Writes the estimate to the log */
    void logEstimate_() const;
    /** @brief Writes the estimate to the file of the setting result_file, if one is set */
    void writeResultFile_() const;

    /***************************************************************************/
    // Data

    /// The estimate of the last run, in the user's units (errorEstimate())
    GHesseErrorResult estimate_;
    settings_type settings_; ///< The settings of this algorithm
};

/******************************************************************************/
/** The estimate has been made, in the one iteration of a run ("errors_estimated", WORK_DONE) */
class GErrorEstimation::GErrorsEstimated final
  : public GActionCriterionT<GErrorsEstimated, GHaltCriterionT<GErrorEstimation>> {
public:
    /** @brief The constructor */
    GErrorsEstimated()
      : GActionCriterionT(
            HaltAction::END_ALGORITHM,
            "errors_estimated",
            HaltKind::WORK_DONE
        ) { /* nothing */
    }

private:
    [[nodiscard]] std::optional<Halt>
    checkAlgorithm_(GErrorEstimation const &errors, HaltContext const &now) override;
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
