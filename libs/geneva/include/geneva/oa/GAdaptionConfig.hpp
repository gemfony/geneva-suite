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
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <istream>
#include <iterator>
#include <optional>
#include <ostream>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// Geneva headers go here
#include "common/GChecks.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GNumberOrAuto.hpp"
#include "common/GSettings.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GAdaptionAuxKeys.hpp"
#include "geneva/genome/GAdaptionKernels.hpp"
#include "geneva/genome/GAuxiliaryStore.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeLayout.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
// Names imported from the genome / kernel layer (the Gem::Geneva::Genome namespace).
using Gem::Geneva::Genome::adaption_fp_t;
using Gem::Geneva::Genome::BiGaussConfig;
using Gem::Geneva::Genome::ChannelTag;
using Gem::Geneva::Genome::ContainerStructure;
using Gem::Geneva::Genome::FlipConfig;
using Gem::Geneva::Genome::GaussConfig;
using Gem::Geneva::Genome::GAuxiliaryStore;
using Gem::Geneva::Genome::GGenome;
using Gem::Geneva::Genome::GGenomeLayout;
using Gem::Geneva::Genome::GroupRef;
using Gem::Geneva::Genome::GroupSpec;
using Gem::Geneva::Genome::GroupStructure;

/** A self-adaption rate is a number, or automatic (Gem::Common::GNumberOrAuto) */
using Gem::Common::GNumberOrAuto;
/**
 * Written in place of a self-adaption rate (sigma_sigma, sigma_sigma1, sigma_sigma2, sigma_delta) of
 * gauss(), biGauss() or int32Gauss(): the adapting algorithm chooses the rate when it adopts the
 * configuration. Of the other numbers min_sigma, adaption_probability and
 * min_adaption_probability can be automatic. A configuration file writes it "auto".
 */
using Gem::Common::AUTOMATIC;

/******************************************************************************/
/**
 * The step-size control of the evolutionary algorithm ("ea"), a setting of the EA
 * (GEvolutionaryAlgorithmSettings::step_control), applied to the per-group Gauss adaptors of the
 * configuration it adopts. A self-adaption rate (sigma_sigma) given as a number is used as written by
 * the two self-adaptive modes; one left automatic (OA::AUTOMATIC, "auto" in a file) is chosen by the
 * mode when the EA adopts the configuration.
 *
 * - SELF_ADAPT        : classic mutative self-adaptive isotropic Gaussian (σSA). Each group's sigma
 *                       self-adapts log-normally with its rate; an automatic rate is 0.2
 *                       (DEFAULT_SIGMA_SIGMA).
 * - SELF_ADAPT_SCALED : as SELF_ADAPT, but an automatic rate is scaled by the adapted dimension n. At
 *                       least two Gauss groups with an automatic rate learn their sigmas from the
 *                       steps taken (derandomized), with the rate c/n, c = learning_rate_c.
 *                       Otherwise a shared-σ group gets c/sqrt(2n), a per-coordinate (length-1)
 *                       group c/sqrt(2*sqrt(n)). These are the textbook τ, which a fixed rate lacks;
 *                       at large n a fixed rate is ~100x too hot and the σ random-walks instead of
 *                       settling. The published rule applies its τ once per child (Hansen, Arnold and
 *                       Auger 2015, Algorithm 2), a shared-σ group here once per value moved
 *                       (sigma_adaption_interval 1), so that its σ changes more from parent to child.
 *                       The default of the EA.
 * - ONE_FIFTH         : a single GLOBAL sigma driven by the Rechenberg 1/5 success rule. Per-group
 *                       log-normal self-adaption of the floating-point groups is suppressed (a given
 *                       rate is not used, the log says how many); the OA pushes the global sigma into
 *                       every Gauss group's state each generation. A bi-Gauss group is refused. O(1)
 *                       controller state. The global sigma does not fall below the largest min_sigma of
 *                       these groups; one left automatic is 1e-12 (GLOBAL_MIN_SIGMA) here.
 * - CSA               : a single GLOBAL sigma driven by the success rate accumulated over the iterations
 *                       (p_sigma, one number), otherwise as ONE_FIFTH. It is not the published method
 *                       of this name, which accumulates the steps of the mean (that is in sepcma).
 *                       O(1) controller state.
 *
 * An int32 group self-adapts with its own rate in every mode (automatic: 0.2).
 */
enum class StepControl : std::uint8_t {
    SELF_ADAPT = 0,
    SELF_ADAPT_SCALED = 1,
    ONE_FIFTH = 2,
    CSA = 3
};

/**
 * @brief The names of the step-size controls, as a configuration file holds them
 */
constexpr auto gem_enum_names(StepControl) {
    return std::to_array<std::pair<StepControl, std::string_view>>(
        {{StepControl::SELF_ADAPT, "SELF_ADAPT"},
         {StepControl::SELF_ADAPT_SCALED, "SELF_ADAPT_SCALED"},
         {StepControl::ONE_FIFTH, "ONE_FIFTH"},
         {StepControl::CSA, "CSA"}}
    );
}

// StepControl streams as its integer code through the shared machinery of
// GCommonEnums.hpp (its values are those of its name table). Re-export the
// operators so ADL finds them in this namespace even when this header is
// included on its own.
using Gem::Common::operator<<;
using Gem::Common::operator>>;

/******************************************************************************/
/**
 * The lower bound of a sigma that adapts itself, if none is given (a fraction of the range). It
 * limits how close a search comes to an optimum. It lies above the resolution of a float, which is
 * about 6e-8 of the range at the ends of the range
 */
inline constexpr double DEFAULT_MIN_SIGMA = 1e-6;
/**
 * The lower bound of the one global sigma of the step controls ONE_FIFTH and CSA, if none is given (a
 * fraction of the range). Towards the ends of its range a float has a resolution of about 6e-8 of the
 * range only, and a finer one near the middle. As an adaption moves a value by one step of its
 * resolution at least, a sigma below it makes such a parameter walk between neighbouring numbers.
 */
inline constexpr double GLOBAL_MIN_SIGMA = 1e-12;

/**
 * The automatic lower bound of an adaption probability that adapts itself, as a share of the 1/n
 * with which one of n values changes per child on average
 */
inline constexpr double LEAST_SHARE_OF_PROBABILITY = 0.1;

/******************************************************************************/
namespace Detail {
/// What an adaption file says about the key adaption_probability_rate, of every adaptor
inline constexpr const char *PROBABILITY_RATE_COMMENT =
    "The self-adaption rate of adaption_probability (0: it stays fixed). The adaption\n"
    "corrects a start value that is too high; in our measurements it did not help a\n"
    "search out of a stagnation";
/// What an adaption file says about the key min_adaption_probability, of every adaptor
inline constexpr const char *MIN_PROBABILITY_COMMENT =
    "The lower bound of adaption_probability, or \"auto\": with an adaption_probability_rate\n"
    "above 0 it is 0.1/n, n the number of all adapted values of the genome. With 0 a\n"
    "probability that adapts itself can fall to nothing";
/// What an adaption file says about the automatic 1/n of the int32 and bool groups
inline constexpr const char *ONE_OF_N_COMMENT =
    "1/n, n the number of all adapted values of the genome. Give a larger one where many\n"
    "real values depend on integers that have a long way to go";

/**
 * @brief Refuses a value of an adaptor's settings outside [lower, upper], naming the field
 * @param adaptor The adaptor, e.g. "gauss()" @param field The field @param value Its value
 * @param lower The smallest value it may have @param upper The largest
 */
inline void checkSetting(
    std::string_view adaptor,
    std::string_view field,
    double value,
    double lower,
    double upper
) {
    Gem::Common::checkThat(
        lower <= value and value <= upper,
        adaptor,
        ": ",
        field,
        " is ",
        value,
        ", but must lie in [",
        lower,
        ", ",
        upper,
        "]"
    );
}

/**
 * @brief Refuses a step width outside its bounds, a lower bound below 0 or above the upper one,
 * or a negative self-adaption rate
 * @param adaptor The adaptor @param name The step width's field, e.g. "sigma"
 * @param value Its start value @param lower Its lower bound @param upper Its upper bound
 * @param rate Its self-adaption rate
 */
inline void checkStepWidth(
    std::string_view adaptor,
    std::string_view name,
    double value,
    double lower,
    double upper,
    GNumberOrAuto rate
) {
    const std::string n(name);
    checkSetting(adaptor, "min_" + n, lower, 0., upper);
    checkSetting(adaptor, n, value, lower, upper);
    if(const auto number = rate.number()) {
        checkSetting(adaptor, "sigma_" + n, *number, 0., HUGE_VAL);
    }
}

/**
 * @brief Refuses an adaption probability outside its bounds, bounds outside [0, 1] or inverted, or
 * a negative self-adaption rate of it. An automatic probability is fitted into its bounds instead
 * @param adaptor The adaptor @param p The probability @param min_p Its lower bound
 * @param max_p Its upper bound @param adapt_p Its self-adaption rate
 */
inline void checkProbability(
    std::string_view adaptor,
    GNumberOrAuto p,
    GNumberOrAuto min_p,
    double max_p,
    double adapt_p
) {
    const double lower = min_p.valueOr(0.); // an automatic bound is fitted into the others
    checkSetting(adaptor, "max_adaption_probability", max_p, 0., 1.);
    checkSetting(adaptor, "min_adaption_probability", lower, 0., max_p);
    checkSetting(adaptor, "adaption_probability", p.valueOr(lower), lower, max_p);
    checkSetting(adaptor, "adaption_probability_rate", adapt_p, 0., HUGE_VAL);
}

/**
 * @brief Whether an adaptor of an active group changes values: it is configured and its mode is not
 * AdaptionMode::NEVER. The mode NEVER given in an adaptor's settings or in an adaption file thus
 * leaves the group unadapted, as adaptionMode(NEVER) and a fixed group do.
 * @param has Whether the group has the adaptor @param adaptor The adaptor's configuration
 * @return true if the adaptor adapts
 */
template <typename adaptor_type>
[[nodiscard]] constexpr bool adapts(bool has, const adaptor_type &adaptor) {
    return has and adaptor.mode != AdaptionMode::NEVER;
}
} // namespace Detail

/******************************************************************************/
/**
 * @brief The numbers of a Gauss adaptor of a floating-point group, by name, each with the library
 * default as its initializer: gauss({.sigma = 0.1, .adaption_probability = 0.5}) sets those two and leaves the
 * others at their defaults. A sigma is a fraction of the parameter's range (the normalized
 * coordinate, whose interval has width 1), so one number suits every group whatever its bounds. An
 * adaption file (GAdaptionRules) gives the same fields under the same names (keys()).
 *
 * A sigma that is to stay as it is gets the sigma_sigma 0. A long sigma_adaption_interval does not do
 * that where the sigmas of several groups learn from the steps taken (StepControl::SELF_ADAPT_SCALED with
 * an automatic sigma_sigma): the interval delays the part that follows the length of the steps, while the
 * random factor all groups share changes sigma in every adaption. That factor also widens or narrows
 * the step itself, so there min_sigma and max_sigma bound sigma, but not the width of a single step.
 */
struct GaussSettings {
    double sigma = 0.1; ///< the start sigma, a fraction of the parameter's range
    /// the self-adaption rate of sigma (0: sigma stays fixed), or automatic
    GNumberOrAuto sigma_sigma = AUTOMATIC;
    /**
     * the lower bound of sigma (fraction of the range), or automatic: DEFAULT_MIN_SIGMA, and
     * GLOBAL_MIN_SIGMA under the step controls ONE_FIFTH and CSA
     */
    GNumberOrAuto min_sigma = AUTOMATIC;
    double max_sigma = 1; ///< the upper bound of sigma (fraction of the range)
    /**
     * the probability that a value is changed, or automatic: 1 for a floating-point group; for an int32
     * group 1/n, n the number of all adapted values of the genome, of every type. An integer moves
     * by 1 at least and so loses a right value, whereas the real values between two changes of an
     * integer can improve. An automatic probability outside
     * [min_adaption_probability, max_adaption_probability] starts at the nearer of the two
     */
    GNumberOrAuto adaption_probability = AUTOMATIC;
    double adaption_probability_rate =
        0.; ///< the self-adaption rate of the adaption probability (0: fixed)
    /**
     * sigma adapts at every that many changed values (0: never), counted over the values of the group and
     * not over the children: in a group of many values a larger interval lets sigma change after most
     * of them were moved with the old one, so that the selection of the child says little about the new one.
     * Where sigma learns from the steps taken, a factor common to all groups changes it in every adaption
     * all the same (see above)
     */
    std::uint32_t sigma_adaption_interval = DEFAULT_SIGMA_ADAPTION_INTERVAL;
    AdaptionMode mode = AdaptionMode::WITH_PROBABILITY; ///< always / with probability / never
    /**
     * the lower bound of the adaption probability, or automatic: 0 for a probability that stays
     * fixed, 0.1/n for one that adapts itself (LEAST_SHARE_OF_PROBABILITY), n the number of all
     * adapted values of the genome; the start value if that is smaller. With a given 0
     * a self-adapting probability can fall to nothing: the search then stands still, and each child
     * takes many passes
     */
    GNumberOrAuto min_adaption_probability = AUTOMATIC;
    double max_adaption_probability = 1.; ///< the upper bound of the adaption probability

    /**
     * @brief Refuses numbers that do not fit together: a sigma that is not positive or lies outside
     * [min_sigma, max_sigma], bounds below 0 or inverted, probabilities outside [0, 1] or outside
     * their bounds, negative self-adaption rates. An automatic min_sigma depends on the step control,
     * which is not known here: it is checked against the smallest number it can stand for, and against the
     * one that applies when an algorithm adopts the configuration
     * @param adaptor The adaptor, for the message: gauss() or int32Gauss()
     * @param automatic_min_sigma The smallest number an automatic min_sigma can stand for
     * @throws GException naming the field
     */
    void check(
        std::string_view adaptor = "gauss()",
        double automatic_min_sigma = GLOBAL_MIN_SIGMA
    ) const {
        Detail::checkSetting(adaptor, "sigma", sigma, DBL_MIN, HUGE_VAL);
        Detail::checkStepWidth(
            adaptor,
            "sigma",
            sigma,
            min_sigma.valueOr(automatic_min_sigma),
            max_sigma,
            sigma_sigma
        );
        Detail::checkProbability(
            adaptor,
            adaption_probability,
            min_adaption_probability,
            max_adaption_probability,
            adaption_probability_rate
        );
    }

    /** @brief The fields as the keys of an adaption file @return The description */
    static auto keys() {
        using Gem::Common::setting;
        using S = GaussSettings;
        return std::make_tuple(
            setting("sigma", &S::sigma, "The start sigma, a fraction of the parameter's range"),
            setting(
                "sigma_sigma",
                &S::sigma_sigma,
                "The self-adaption rate of sigma (0: sigma stays fixed), or \"auto\""
            ),
            setting(
                "min_sigma",
                &S::min_sigma,
                "The lower bound of sigma, or \"auto\": 1e-6, and 1e-12 under the step controls "
                "ONE_FIFTH and CSA"
            ),
            setting("max_sigma", &S::max_sigma, "The upper bound of sigma"),
            setting(
                "adaption_probability",
                &S::adaption_probability,
                std::string(
                    "The probability that a value is changed, or \"auto\": 1 for double and\n"
                    "float groups; for int32 groups "
                ) + Detail::ONE_OF_N_COMMENT
            ),
            setting(
                "adaption_probability_rate",
                &S::adaption_probability_rate,
                Detail::PROBABILITY_RATE_COMMENT
            )
                .formerly("adapt_adaption_probability"),
            setting(
                "sigma_adaption_interval",
                &S::sigma_adaption_interval,
                "Sigma adapts itself at every that many changed values of the group (0: never).\n"
                "It counts values, not children: with many values in a group a larger interval\n"
                "changes sigma after most of them were moved, which harms the search.\n"
                "It does not fix sigma where several groups learn from the steps taken (ea with\n"
                "SELF_ADAPT_SCALED and an automatic sigma_sigma): a factor common to all groups\n"
                "changes sigma in every adaption. A sigma_sigma of 0 fixes it"
            )
                .formerly("adaption_threshold"),
            setting("mode", &S::mode, "ALWAYS, WITH_PROBABILITY or NEVER"),
            setting(
                "min_adaption_probability",
                &S::min_adaption_probability,
                Detail::MIN_PROBABILITY_COMMENT
            ),
            setting(
                "max_adaption_probability",
                &S::max_adaption_probability,
                "The upper bound of adaption_probability"
            )
        );
    }
};

/**
 * @brief The numbers of the Gauss adaptor of an int32 group (int32Gauss()): the fields of
 * GaussSettings. A sigma is a fraction of the parameter's integer range; the step is drawn in
 * double precision and truncated towards 0, and one that becomes 0 is +1 or -1. A changed integer
 * thus moves by 1 at least, which is why the automatic adaption_probability is 1/n here.
 */
using Int32GaussSettings = GaussSettings;

/**
 * @brief The numbers of a bi-Gauss adaptor of a floating-point group, by name, each with the library
 * default as its initializer (see GaussSettings): two Gaussians at a distance delta. The sigmas and
 * delta are fractions of the parameter's range.
 */
struct BiGaussSettings {
    double sigma1 = 0.025;                  ///< the start sigma of the first Gaussian
    GNumberOrAuto sigma_sigma1 = AUTOMATIC; ///< the self-adaption rate of sigma1, or automatic
    double min_sigma1 = 0.001;              ///< the lower bound of sigma1
    double max_sigma1 = 1;                  ///< the upper bound of sigma1
    double sigma2 = 0.025;                  ///< the start sigma of the second Gaussian
    GNumberOrAuto sigma_sigma2 = AUTOMATIC; ///< the self-adaption rate of sigma2, or automatic
    double min_sigma2 = 0.001;              ///< the lower bound of sigma2
    double max_sigma2 = 1;                  ///< the upper bound of sigma2
    double delta = 0.5;                     ///< the start distance of the two peaks
    GNumberOrAuto sigma_delta = AUTOMATIC;  ///< the self-adaption rate of delta, or automatic
    double min_delta = 0.;                  ///< the lower bound of delta
    double max_delta = 1;                   ///< the upper bound of delta
    double adaption_probability = 1.0;      ///< the probability that a value is changed
    bool use_symmetric_sigmas = false;      ///< whether both Gaussians use sigma1
    double adaption_probability_rate =
        0.; ///< the self-adaption rate of the adaption probability (0: fixed)
    std::uint32_t sigma_adaption_interval =
        DEFAULT_SIGMA_ADAPTION_INTERVAL; ///< the widths adapt at every so many changes (0: never)
    AdaptionMode mode = AdaptionMode::WITH_PROBABILITY; ///< always / with probability / never
    /// the lower bound of the adaption probability, or automatic (GaussSettings)
    GNumberOrAuto min_adaption_probability = AUTOMATIC;
    double max_adaption_probability = 1.; ///< the upper bound of the adaption probability

    /**
     * @brief Refuses numbers that do not fit together (see GaussSettings::check()), for sigma1,
     * sigma2 and delta alike
     * @throws GException naming the field
     */
    void check() const {
        Detail::checkSetting("biGauss()", "sigma1", sigma1, DBL_MIN, HUGE_VAL);
        Detail::checkSetting("biGauss()", "sigma2", sigma2, DBL_MIN, HUGE_VAL);
        Detail::checkStepWidth("biGauss()", "sigma1", sigma1, min_sigma1, max_sigma1, sigma_sigma1);
        Detail::checkStepWidth("biGauss()", "sigma2", sigma2, min_sigma2, max_sigma2, sigma_sigma2);
        Detail::checkStepWidth("biGauss()", "delta", delta, min_delta, max_delta, sigma_delta);
        Detail::checkProbability(
            "biGauss()",
            adaption_probability,
            min_adaption_probability,
            max_adaption_probability,
            adaption_probability_rate
        );
    }

    /** @brief The fields as the keys of an adaption file @return The description */
    static auto keys() {
        using Gem::Common::setting;
        using S = BiGaussSettings;
        return std::make_tuple(
            setting("sigma1", &S::sigma1, "The start sigma of the first Gaussian"),
            setting("sigma_sigma1", &S::sigma_sigma1, "The self-adaption rate of sigma1"),
            setting("min_sigma1", &S::min_sigma1, "The lower bound of sigma1"),
            setting("max_sigma1", &S::max_sigma1, "The upper bound of sigma1"),
            setting("sigma2", &S::sigma2, "The start sigma of the second Gaussian"),
            setting("sigma_sigma2", &S::sigma_sigma2, "The self-adaption rate of sigma2"),
            setting("min_sigma2", &S::min_sigma2, "The lower bound of sigma2"),
            setting("max_sigma2", &S::max_sigma2, "The upper bound of sigma2"),
            setting("delta", &S::delta, "The start distance of the two peaks"),
            setting("sigma_delta", &S::sigma_delta, "The self-adaption rate of delta"),
            setting("min_delta", &S::min_delta, "The lower bound of delta"),
            setting("max_delta", &S::max_delta, "The upper bound of delta"),
            setting(
                "adaption_probability",
                &S::adaption_probability,
                "The probability that a value is changed"
            ),
            setting("use_symmetric_sigmas", &S::use_symmetric_sigmas, "Both Gaussians use sigma1"),
            setting(
                "adaption_probability_rate",
                &S::adaption_probability_rate,
                Detail::PROBABILITY_RATE_COMMENT
            )
                .formerly("adapt_adaption_probability"),
            setting(
                "sigma_adaption_interval",
                &S::sigma_adaption_interval,
                "The sigmas and delta adapt themselves at every that many changed values of the\n"
                "group (0: never)"
            )
                .formerly("adaption_threshold"),
            setting("mode", &S::mode, "ALWAYS, WITH_PROBABILITY or NEVER"),
            setting(
                "min_adaption_probability",
                &S::min_adaption_probability,
                Detail::MIN_PROBABILITY_COMMENT
            ),
            setting(
                "max_adaption_probability",
                &S::max_adaption_probability,
                "The upper bound of adaption_probability"
            )
        );
    }
};

/**
 * @brief The numbers of a flip adaptor of an int32 or bool group, by name, each with the library
 * default as its initializer (see GaussSettings): flip({.adaption_probability = 0.1})
 */
struct FlipSettings {
    /**
     * the probability that a value is flipped, or automatic: 1/n, n the number of all adapted values
     * of the genome (see GaussSettings::adaption_probability)
     */
    GNumberOrAuto adaption_probability = AUTOMATIC;
    double adaption_probability_rate =
        0.; ///< the self-adaption rate of the adaption probability (0: fixed)
    /// the lower bound of the adaption probability, or automatic (GaussSettings)
    GNumberOrAuto min_adaption_probability = AUTOMATIC;
    double max_adaption_probability = 1.; ///< the upper bound of the adaption probability
    AdaptionMode mode = AdaptionMode::WITH_PROBABILITY; ///< always / with probability / never

    /**
     * @brief Refuses probabilities outside [0, 1] or outside their bounds, and a negative
     * self-adaption rate
     * @throws GException naming the field
     */
    void check() const {
        Detail::checkProbability(
            "flip()",
            adaption_probability,
            min_adaption_probability,
            max_adaption_probability,
            adaption_probability_rate
        );
    }

    /** @brief The fields as the keys of an adaption file @return The description */
    static auto keys() {
        using Gem::Common::setting;
        using S = FlipSettings;
        return std::make_tuple(
            setting(
                "adaption_probability",
                &S::adaption_probability,
                std::string("The probability that a value is flipped, or \"auto\": ") +
                    Detail::ONE_OF_N_COMMENT
            ),
            setting(
                "adaption_probability_rate",
                &S::adaption_probability_rate,
                Detail::PROBABILITY_RATE_COMMENT
            )
                .formerly("adapt_adaption_probability"),
            setting(
                "min_adaption_probability",
                &S::min_adaption_probability,
                Detail::MIN_PROBABILITY_COMMENT
            ),
            setting(
                "max_adaption_probability",
                &S::max_adaption_probability,
                "The upper bound of adaption_probability"
            ),
            setting("mode", &S::mode, "ALWAYS, WITH_PROBABILITY or NEVER")
        );
    }
};

/******************************************************************************/
/**
 * A fluent handle to one or more adaption groups of a single channel held by a GAdaptionConfig. It
 * attaches an adaptor (Gauss / bi-Gauss / integer-Gauss / flip, each with its settings aggregate) or
 * sets the mode of every group it spans -- one group for a per-index handle, many for a label
 * handle. The handle is a thin view onto the config's group vector; it must not outlive the config.
 *
 * @tparam T The channel's parameter type (double, float, std::int32_t or bool)
 */
template <typename T>
class GGroupConfigHandleT {
    // Only the configuration hands out handles (groupDouble() etc., forLabel())
    friend class GAdaptionConfig;

    /// The floating-point type of the adaption numbers of this channel
    using adaption_value_type = adaption_fp_t<T>;

    /**
     * @brief Constructs a handle spanning the given group spec pointers.
     *
     * @param groups Non-owning pointers to the GroupSpec objects this handle will configure (must outlive the handle)
     */
    explicit GGroupConfigHandleT(std::vector<GroupSpec<T> *> groups)
      : groups_(std::move(groups)) {
        /* nothing */
    }

public:
    /**
     * @brief Attaches a Gauss adaptor to the spanned group(s) (floating-point channels only), e.g.
     * gauss({.sigma = 0.1}); a float group takes the numbers narrowed
     * @param g The numbers; those not given are the library defaults
     * @return A reference to this handle, for fluent chaining
     */
    GGroupConfigHandleT &gauss(const GaussSettings &g) {
        static_assert(
            std::is_floating_point_v<T>,
            "gauss() is only available for floating point groups"
        );
        g.check();
        setGauss(g);
        return *this;
    }

    /**
     * @brief Attaches a bi-Gauss adaptor to the spanned group(s) (floating-point channels only)
     * @param b The numbers; those not given are the library defaults
     * @return A reference to this handle, for fluent chaining
     */
    GGroupConfigHandleT &biGauss(const BiGaussSettings &b) {
        static_assert(
            std::is_floating_point_v<T>,
            "biGauss() is only available for floating point groups"
        );
        b.check();
        for(GroupSpec<T> *g : groups_) {
            g->has_bigauss = true;
            g->start_sigma1 = static_cast<adaption_value_type>(b.sigma1);
            g->start_sigma2 = static_cast<adaption_value_type>(b.sigma2);
            g->start_delta = static_cast<adaption_value_type>(b.delta);
            setProbability(*g, b);
            setRate(g->bigauss.sigma_sigma1, g->sigma_sigma1_automatic, b.sigma_sigma1);
            setRate(g->bigauss.sigma_sigma2, g->sigma_sigma2_automatic, b.sigma_sigma2);
            setRate(g->bigauss.sigma_delta, g->sigma_delta_automatic, b.sigma_delta);
            g->bigauss.min_sigma1 = static_cast<adaption_value_type>(b.min_sigma1);
            g->bigauss.max_sigma1 = static_cast<adaption_value_type>(b.max_sigma1);
            g->bigauss.min_sigma2 = static_cast<adaption_value_type>(b.min_sigma2);
            g->bigauss.max_sigma2 = static_cast<adaption_value_type>(b.max_sigma2);
            g->bigauss.min_delta = static_cast<adaption_value_type>(b.min_delta);
            g->bigauss.max_delta = static_cast<adaption_value_type>(b.max_delta);
            g->bigauss.min_ad_prob =
                static_cast<adaption_value_type>(b.min_adaption_probability.valueOr(0.));
            g->bigauss.max_ad_prob = static_cast<adaption_value_type>(b.max_adaption_probability);
            g->bigauss.ad_prob_rate = static_cast<adaption_value_type>(b.adaption_probability_rate);
            g->bigauss.sigma_adaption_interval = b.sigma_adaption_interval;
            g->bigauss.use_symmetric_sigmas = b.use_symmetric_sigmas;
            g->bigauss.mode = b.mode;
        }
        return *this;
    }

    /**
     * @brief Attaches an integer Gauss adaptor to the spanned group(s) (int32 channel only)
     * @param g The numbers; those not given are the library defaults
     * @return A reference to this handle, for fluent chaining
     */
    GGroupConfigHandleT &int32Gauss(const Int32GaussSettings &g) {
        static_assert(
            std::is_same_v<T, std::int32_t>,
            "int32Gauss() is only available for int32 groups"
        );
        g.check("int32Gauss()", DEFAULT_MIN_SIGMA); // no step control changes it here
        setGauss(g);
        return *this;
    }

    /**
     * @brief Attaches a flip adaptor to the spanned group(s) (int32 / bool channels only), e.g.
     * flip({.adaption_probability = 0.1})
     * @param f The numbers; those not given are the library defaults
     * @return A reference to this handle, for fluent chaining
     */
    GGroupConfigHandleT &flip(const FlipSettings &f) {
        static_assert(
            std::is_integral_v<T>,
            "flip() is only available for integer / boolean groups"
        );
        f.check();
        for(GroupSpec<T> *g : groups_) {
            g->has_flip = true;
            setProbability(*g, f);
            g->flip.min_ad_prob = f.min_adaption_probability.valueOr(0.);
            g->flip.max_ad_prob = f.max_adaption_probability;
            g->flip.ad_prob_rate = f.adaption_probability_rate;
            g->flip.mode = f.mode;
        }
        return *this;
    }

    /**
     * @brief Sets the adaption mode for the spanned group(s) (NEVER means the group is not adapted).
     *
     * @param mode The adaption mode to apply to every adaptor kind of the spanned groups
     * @return A reference to this handle, for fluent chaining
     */
    GGroupConfigHandleT &adaptionMode(Gem::Geneva::AdaptionMode mode) {
        for(GroupSpec<T> *g : groups_) {
            g->gauss.mode = mode;
            g->bigauss.mode = mode;
            g->flip.mode = mode;
            g->active = (mode != AdaptionMode::NEVER);
        }
        return *this;
    }

    /**
     * @brief The number of groups this handle spans.
     *
     * @return The count of group specs configured by this handle
     */
    [[nodiscard]] std::size_t size() const {
        return groups_.size();
    }

private:
    /**
     * @brief Writes a (floating-point or integer) Gauss adaptor into the spanned groups
     * @param s The numbers
     */
    void setGauss(const GaussSettings &s) {
        for(GroupSpec<T> *g : groups_) {
            g->has_gauss = true;
            g->start_sigma = static_cast<adaption_value_type>(s.sigma);
            setProbability(*g, s);
            setRate(g->gauss.sigma_sigma, g->sigma_sigma_automatic, s.sigma_sigma);
            g->min_sigma_automatic = s.min_sigma.isAutomatic();
            g->gauss.min_sigma =
                static_cast<adaption_value_type>(s.min_sigma.valueOr(DEFAULT_MIN_SIGMA));
            g->gauss.max_sigma = static_cast<adaption_value_type>(s.max_sigma);
            g->gauss.min_ad_prob =
                static_cast<adaption_value_type>(s.min_adaption_probability.valueOr(0.));
            g->gauss.max_ad_prob = static_cast<adaption_value_type>(s.max_adaption_probability);
            g->gauss.ad_prob_rate = static_cast<adaption_value_type>(s.adaption_probability_rate);
            g->gauss.sigma_adaption_interval = s.sigma_adaption_interval;
            g->gauss.mode = s.mode;
        }
    }

    /**
     * @brief Stores one self-adaption rate of a group: a given number as written, an automatic one
     * as the unscaled automatic rate until the algorithm that adopts the configuration chooses it
     * @param field The rate of the group's adaptor configuration
     * @param is_automatic The group's mark for that rate
     * @param rate The rate as authored
     */
    static void setRate(adaption_value_type &field, bool &is_automatic, GNumberOrAuto rate) {
        is_automatic = rate.isAutomatic();
        field = static_cast<adaption_value_type>(rate.valueOr(DEFAULT_SIGMA_SIGMA));
    }

    /**
     * @brief Stores the start value of a group's adaption probability: a given number as written, an
     * automatic one as the nearest number its bounds allow to 1. An int32 or bool group keeps it
     * until the algorithm that adopts the configuration has counted these values
     * (resolveAutomaticProbability())
     * @param g The group
     * @param s The settings of its adaptor
     */
    template <typename settings_type>
    static void setProbability(GroupSpec<T> &g, const settings_type &s) {
        const GNumberOrAuto p = s.adaption_probability;
        g.ad_prob_automatic = p.isAutomatic();
        g.min_ad_prob_automatic = s.min_adaption_probability.isAutomatic();
        g.start_ad_prob = static_cast<adaption_value_type>(std::clamp(
            p.valueOr(1.),
            s.min_adaption_probability.valueOr(0.),
            s.max_adaption_probability
        ));
    }

    std::vector<GroupSpec<T> *> groups_;
};

/******************************************************************************/
/**
 * A fluent handle that configures the groups a label or a container selects (forLabel(),
 * forContainer()), across the channels. It forwards an adaptor to the groups of the channels for which
 * it is valid (gauss / biGauss → the FP groups; int32Gauss → the int32 groups; flip → the int32 + bool
 * groups; adaptionMode → all). A label usually tags a single channel (e.g. "position" → the FP cx/cy
 * groups), a container may hold groups of several; the aggregation is general.
 */
class GGroupSelectionHandle {
    // Only the configuration hands out handles (forLabel(), forContainer())
    friend class GAdaptionConfig;

    /**
     * @brief Constructs a handle aggregating the per-channel handles of the selected groups.
     *
     * @param d The handle spanning the selected double groups
     * @param f The handle spanning the selected float groups
     * @param i The handle spanning the selected int32 groups
     * @param b The handle spanning the selected bool groups
     */
    GGroupSelectionHandle(
        GGroupConfigHandleT<double> d,
        GGroupConfigHandleT<float> f,
        GGroupConfigHandleT<std::int32_t> i,
        GGroupConfigHandleT<bool> b
    )
      : d_(std::move(d))
      , f_(std::move(f))
      , i_(std::move(i))
      , b_(std::move(b)) {
        /* nothing */
    }

public:
    /**
     * @brief Applies a Gauss adaptor to the selected floating-point groups
     * @param g The numbers @return A reference to this handle, for fluent chaining
     */
    GGroupSelectionHandle &gauss(const GaussSettings &g) {
        d_.gauss(g);
        f_.gauss(g);
        return *this;
    }

    /**
     * @brief Applies a bi-Gauss adaptor to the selected floating-point groups
     * @param b The numbers @return A reference to this handle, for fluent chaining
     */
    GGroupSelectionHandle &biGauss(const BiGaussSettings &b) {
        d_.biGauss(b);
        f_.biGauss(b);
        return *this;
    }

    /**
     * @brief Applies an integer Gauss adaptor to the selected int32 groups
     * @param g The numbers @return A reference to this handle, for fluent chaining
     */
    GGroupSelectionHandle &int32Gauss(const Int32GaussSettings &g) {
        i_.int32Gauss(g);
        return *this;
    }

    /**
     * @brief Applies a flip adaptor to the selected int32 + bool groups
     * @param f The numbers @return A reference to this handle, for fluent chaining
     */
    GGroupSelectionHandle &flip(const FlipSettings &f) {
        i_.flip(f);
        b_.flip(f);
        return *this;
    }

    /**
     * @brief Sets the adaption mode for every selected group, across all channels.
     *
     * @param mode The adaption mode to apply to all selected groups
     * @return A reference to this handle, for fluent chaining
     */
    GGroupSelectionHandle &adaptionMode(Gem::Geneva::AdaptionMode mode) {
        d_.adaptionMode(mode);
        f_.adaptionMode(mode);
        i_.adaptionMode(mode);
        b_.adaptionMode(mode);
        return *this;
    }

private:
    GGroupConfigHandleT<double> d_;
    GGroupConfigHandleT<float> f_;
    GGroupConfigHandleT<std::int32_t> i_;
    GGroupConfigHandleT<bool> b_;
};

/******************************************************************************/
/**
 * The base of the OA-owned adaption configuration, and the SOLE home of the per-group adaptor settings
 * (Gauss / bi-Gauss / integer-Gauss / flip + their seeds): the GGenomeLayout is structure-only, so this
 * config -- owned by the optimization algorithm, not the genome -- is where adaption intent lives. The
 * settings are addressed by channel + index or by interned label, and the config is built FROM a genome
 * so it can only describe groups that actually exist. Concretely it holds one GroupSpec vector per
 * channel plus the interned label table.
 *
 * It offers authoring (validated against the groups that exist) and reading: the groups, the labels,
 * the retry limits, and the checkConsistency(genome) cross-check (so a genome and a config can be
 * verified as belonging together). What an algorithm does with the configuration it adopts -- refuse a
 * group without an adaptor, choose the automatic self-adaption rates, take over the step width, seed
 * the adaption state of an individual -- is the algorithm's and not part of this class. Every
 * adapting algorithm uses this one class.
 */
class GAdaptionConfig {
    // The calls of an algorithm that change the self-adaption rates of the configuration it
    // adopted (oa/GAdaptionConfigInternals.hpp, among the library's sources)
    friend struct GAdaptionConfigAccess;

public:
    /**
     * @brief Builds a config describing exactly the groups of the passed genome.
     *
     * @param genome The genome whose (structure-only) layout is snapshotted into this config
     */
    explicit GAdaptionConfig(const GGenome &genome) {
        initFrom(*genome.layout());
    }
    /**
     * @brief Builds a config describing exactly the groups of the passed layout.
     *
     * @param layout The genome layout whose group structure is snapshotted into this config
     */
    explicit GAdaptionConfig(const GGenomeLayout &layout) {
        initFrom(layout);
    }

    GAdaptionConfig(const GAdaptionConfig &) = default;
    GAdaptionConfig(GAdaptionConfig &&) = default;
    GAdaptionConfig &operator=(const GAdaptionConfig &) = default;
    GAdaptionConfig &operator=(GAdaptionConfig &&) = default;
    virtual ~GAdaptionConfig() = default;
    /**
     * @brief Field-wise equality: the groups of every channel, the labels and the two numbers
     * @return Whether both configurations are equal
     */
    bool operator==(const GAdaptionConfig &) const = default;

    /***************************************************************************/
    // Authoring -- per channel + index (throws on an out-of-range index).

    /**
     * @brief Returns a fluent handle for authoring the indexed double group.
     *
     * @param index The position of the target group within the double channel
     * @return A handle spanning that single double group (throws if index is out of range)
     */
    GGroupConfigHandleT<double> groupDouble(std::size_t index) {
        return oneHandle(d_, index, "double");
    }
    /**
     * @brief Returns a fluent handle for authoring the indexed float group.
     *
     * @param index The position of the target group within the float channel
     * @return A handle spanning that single float group (throws if index is out of range)
     */
    GGroupConfigHandleT<float> groupFloat(std::size_t index) {
        return oneHandle(f_, index, "float");
    }
    /**
     * @brief Returns a fluent handle for authoring the indexed int32 group.
     *
     * @param index The position of the target group within the int32 channel
     * @return A handle spanning that single int32 group (throws if index is out of range)
     */
    GGroupConfigHandleT<std::int32_t> groupInt32(std::size_t index) {
        return oneHandle(i_, index, "int32");
    }
    /**
     * @brief Returns a fluent handle for authoring the indexed bool group.
     *
     * @param index The position of the target group within the bool channel
     * @return A handle spanning that single bool group (throws if index is out of range)
     */
    GGroupConfigHandleT<bool> groupBool(std::size_t index) {
        return oneHandle(b_, index, "bool");
    }

    /**
     * @brief Authoring by interned label -- spans every group that carries it (throws if none does).
     *
     * @param name The interned label string identifying the groups to author
     * @return A handle aggregating, across all channels, every group tagged with that label
     */
    GGroupSelectionHandle forLabel(const std::string &name) {
        const std::int32_t id = labelId(name);
        if(id < 0) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "Label \"" << name << "\" is not present in the genome." << '\n'
            );
        }
        GGroupSelectionHandle
            h(labelHandle(d_, id), labelHandle(f_, id), labelHandle(i_, id), labelHandle(b_, id));
        if(noneWithLabel(d_, id) && noneWithLabel(f_, id) && noneWithLabel(i_, id) &&
           noneWithLabel(b_, id)) {
            // Defensive: a registered label string with no group carrying its id (should not happen).
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "Label \"" << name << "\" resolves to no group." << '\n'
            );
        }
        return h;
    }

    /**
     * @brief Authoring by container -- spans every group in the container and in the containers it
     * holds (throws if the genome has no container of this path).
     *
     * @param path The path of the container (GGenomeBuilder::addContainer()), its names joined by '/'
     * @return A handle aggregating, across all channels, every group of the container's subtree
     */
    GGroupSelectionHandle forContainer(std::string_view path) {
        const auto id = Genome::Detail::containerIdIn(containers_, path);
        if(not id) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "Container \"" << path << "\" is not present in the genome." << '\n'
            );
        }
        const std::vector<std::uint8_t> inside =
            Genome::Detail::containerSubtreeIn(containers_, *id);
        return {
            subtreeHandle(d_, inside),
            subtreeHandle(f_, inside),
            subtreeHandle(i_, inside),
            subtreeHandle(b_, inside)
        };
    }

    /***************************************************************************/
    // Validation.

    /**
     * @brief Throws unless the passed genome has exactly the structure this config was authored against.
     *
     * @param genome The genome whose layout is cross-checked against this config's group structure
     */
    void checkConsistency(const GGenome &genome) const {
        checkConsistency(*genome.layout());
    }

    /**
     * @brief Throws unless the passed layout has exactly the structure this config was authored against.
     *
     * @param layout The genome layout whose per-channel group structure is cross-checked against this config
     */
    void checkConsistency(const GGenomeLayout &layout) const {
        checkChannel(d_, layout.d.groups, "double");
        checkChannel(f_, layout.f.groups, "float");
        checkChannel(i_, layout.i.groups, "int32");
        checkChannel(b_, layout.b.groups, "bool");
    }

    /***************************************************************************/
    // Label resolution (read access).

    /**
     * @brief Resolves a label string to its id, or -1 if it is not present.
     *
     * @param name The interned label string to look up
     * @return The label's zero-based id, or -1 if the label is not present
     */
    [[nodiscard]] std::int32_t labelId(const std::string &name) const {
        return Genome::Detail::labelIdIn(labels_, name);
    }

    /**
     * @brief Resolves a label string to every group it tags, across all channels (one-to-many).
     *
     * @param name The interned label string to look up
     * @return A vector of GroupRef entries (channel + group index) for every group carrying the label; empty if the label is absent
     */
    [[nodiscard]] std::vector<GroupRef> groupsForLabel(const std::string &name) const {
        std::vector<GroupRef> out;
        const std::int32_t id = labelId(name);
        if(id < 0) {
            return out;
        }
        collect(d_, ChannelTag::DOUBLE, id, out);
        collect(f_, ChannelTag::FLOAT, id, out);
        collect(i_, ChannelTag::INT32, id, out);
        collect(b_, ChannelTag::BOOL, id, out);
        return out;
    }

    /***************************************************************************/
    // Read access for the adaption free functions.

    /** @brief Read access to the double channel's group specs. @return The vector of double group specs. */
    [[nodiscard]] const std::vector<GroupSpec<double>> &doubleGroups() const {
        return d_;
    }
    /** @brief Read access to the float channel's group specs. @return The vector of float group specs. */
    [[nodiscard]] const std::vector<GroupSpec<float>> &floatGroups() const {
        return f_;
    }
    /** @brief Read access to the int32 channel's group specs. @return The vector of int32 group specs. */
    [[nodiscard]] const std::vector<GroupSpec<std::int32_t>> &int32Groups() const {
        return i_;
    }
    /** @brief Read access to the bool channel's group specs. @return The vector of bool group specs. */
    [[nodiscard]] const std::vector<GroupSpec<bool>> &boolGroups() const {
        return b_;
    }
    /** @brief Read access to the interned label table. @return The vector of label strings (indexed by label id). */
    [[nodiscard]] const std::vector<std::string> &labels() const {
        return labels_;
    }

    /***************************************************************************/
    // Adaption-retry policy (moved off the individual). Bounds adaptIndividual()'s retry loop.

    /**
     * @brief Sets the max unsuccessful adaptions per adaption: the sweeps that change no value, counted
     * over the whole adaption, also where one between them changed something (0 disables the check: an
     * adaption then repeats until a value has changed, which takes long with a very small adaption
     * probability; an individual no value of which can change is left as it is).
     * @param max_unsuccessful_adaptions The maximum number of unsuccessful adaptions
     */
    void setMaxUnsuccessfulAdaptions(std::size_t max_unsuccessful_adaptions) {
        max_unsuccessful_adaptions_ = max_unsuccessful_adaptions;
    }
    /** @brief @return The max unsuccessful adaptions per adaption */
    [[nodiscard]] std::size_t maxUnsuccessfulAdaptions() const {
        return max_unsuccessful_adaptions_;
    }

    /**
     * @brief Sets the max adaption retries until a valid solution is found (0: no retries, the first
     * adaption stands also if it violates a constraint).
     * @param max_retries_until_valid The maximum number of retries
     */
    void setMaxRetriesUntilValid(std::size_t max_retries_until_valid) {
        max_retries_until_valid_ = max_retries_until_valid;
    }
    /** @brief @return The max adaption retries until a valid solution is found */
    [[nodiscard]] std::size_t maxRetriesUntilValid() const {
        return max_retries_until_valid_;
    }

    /***************************************************************************/
    // Authoring: the dimension-scaled self-adaption rates

    /**
     * @brief Writes the dimension-scaled rate (scaledSelfAdaptionRate()) into every self-adaption rate
     * of the Gauss and bi-Gauss groups, given or automatic, as given numbers: the textbook rates of the
     * log-normal self-adaption. A no-op when there are no adapted floating-point parameters.
     *
     * @param c The constant of the rate (1 by convention)
     */
    void applyScaledSelfAdaptionRate(double c) {
        if(adaptedDimension() == 0) {
            return;
        }
        const auto rescale = [&]<typename T>(std::vector<GroupSpec<T>> &groups) {
            for(GroupSpec<T> &g : groups) {
                const auto rate = static_cast<adaption_fp_t<T>>(scaledSelfAdaptionRate(c, g.len));
                g.gauss.sigma_sigma = rate;
                g.bigauss.sigma_sigma1 = rate;
                g.bigauss.sigma_sigma2 = rate;
                g.bigauss.sigma_delta = rate;
                g.sigma_sigma_automatic = false;
                g.sigma_sigma1_automatic = false;
                g.sigma_sigma2_automatic = false;
                g.sigma_delta_automatic = false;
            }
        };
        rescale(d_);
        rescale(f_);
    }

protected:
    /***************************************************************************/
    /**
     * @brief Snapshots the group STRUCTURE from a (structure-only) genome layout into this config's group specs.
     *
     * The adaptor fields stay default-off until the caller authors them via the fluent API.
     *
     * @param layout The genome layout providing the per-channel group structure and the label table
     */
    void initFrom(const GGenomeLayout &layout) {
        copyStructure(layout.d.groups, d_);
        copyStructure(layout.f.groups, f_);
        copyStructure(layout.i.groups, i_);
        copyStructure(layout.b.groups, b_);
        labels_ = layout.labels;
        containers_ = layout.containers;
    }

private:
    /***************************************************************************/
    // The dimension of the scaled self-adaption rates (applyScaledSelfAdaptionRate(); the
    // algorithms reach it through GAdaptionConfigAccess)

    /**
     * @brief The dimension-scaled self-adaption rate of a floating-point group: c/sqrt(2n) for a
     * group that shares one sigma among several values, c/sqrt(2*sqrt(n)) for a group of one value,
     * n the adapted dimension (adaptedDimension(); at least 1)
     * @param c The constant (learning_rate_c of the EA, 1 by convention)
     * @param len The number of values of the group
     * @return The rate
     */
    [[nodiscard]] double scaledSelfAdaptionRate(double c, std::uint32_t len) const {
        const auto n = static_cast<double>(std::max<std::size_t>(adaptedDimension(), 1));
        return len == 1 ? c / std::sqrt(2. * std::sqrt(n)) : c / std::sqrt(2. * n);
    }

    /**
     * @brief The total number of floating-point parameters that are actually adapted by a Gauss /
     * bi-Gauss adaptor across the double + float channels. This is the dimension n that the
     * dimension-scaled step controllers reason about. Computed live from the group structure.
     *
     * @return The number of adapted FP parameters (Σ group length over active Gauss / bi-Gauss groups whose mode is not NEVER).
     */
    [[nodiscard]] std::size_t adaptedDimension() const {
        const auto adapted = [](const auto &groups) {
            std::size_t n = 0;
            for(const auto &g : groups) {
                if(g.active and (Detail::adapts(g.has_gauss, g.gauss) or
                                 Detail::adapts(g.has_bigauss, g.bigauss))) {
                    n += g.len;
                }
            }
            return n;
        };
        return adapted(d_) + adapted(f_);
    }

    /***************************************************************************/
    /**
     * @brief Copies the structural fields of every source group into a fresh, adaptor-off group spec vector.
     *
     * @tparam T The channel's parameter type
     * @param src The structure-only source groups taken from the genome layout
     * @param dst The destination group spec vector (cleared and refilled with structure-only specs)
     */
    template <typename T>
    static void
    copyStructure(const std::vector<GroupStructure<T>> &src, std::vector<GroupSpec<T>> &dst) {
        dst.clear();
        dst.reserve(src.size());
        for(const GroupStructure<T> &s : src) {
            GroupSpec<T> g;
            g.start = s.start;
            g.len = s.len;
            g.label_id = s.label_id;
            g.active = s.active;
            g.container_id = s.container_id;
            dst.push_back(g);
        }
    }

    /***************************************************************************/
    /**
     * @brief Builds a single-group handle for the indexed group, throwing on an out-of-range index.
     *
     * @tparam T The channel's parameter type
     * @param groups The channel's group spec vector
     * @param index The position of the target group within that vector
     * @param channel The channel name used only in the error message (e.g. "double")
     * @return A handle spanning the one selected group
     */
    template <typename T>
    static GGroupConfigHandleT<T>
    oneHandle(std::vector<GroupSpec<T>> &groups, std::size_t index, const char *channel) {
        Gem::Common::checkThat(
            index < groups.size(),
            "In GAdaptionConfig::group",
            channel,
            "():\nGroup index ",
            index,
            " is out of range (",
            groups.size(),
            " groups)."
        );
        return GGroupConfigHandleT<T>(std::vector<GroupSpec<T> *>{&groups[index]});
    }

    /**
     * @brief Builds a handle spanning every group in one channel that carries the given label id.
     *
     * @tparam T The channel's parameter type
     * @param groups The channel's group spec vector
     * @param id The label id to match against each group's label_id
     * @return A handle spanning all matching groups (possibly empty)
     */
    template <typename T>
    static GGroupConfigHandleT<T> labelHandle(std::vector<GroupSpec<T>> &groups, std::int32_t id) {
        std::vector<GroupSpec<T> *> targets;
        for(GroupSpec<T> &g : groups) {
            if(g.label_id == id) {
                targets.push_back(&g);
            }
        }
        return GGroupConfigHandleT<T>(std::move(targets));
    }

    /**
     * @brief Builds a handle spanning every group in one channel whose container is marked.
     *
     * @tparam T The channel's parameter type
     * @param groups The channel's group spec vector
     * @param inside Per container, 1 if its groups are wanted (Genome::Detail::containerSubtreeIn())
     * @return A handle spanning all marked groups (possibly empty)
     */
    template <typename T>
    static GGroupConfigHandleT<T>
    subtreeHandle(std::vector<GroupSpec<T>> &groups, const std::vector<std::uint8_t> &inside) {
        std::vector<GroupSpec<T> *> targets;
        for(GroupSpec<T> &g : groups) {
            if(g.container_id < inside.size() and inside[g.container_id] != 0) {
                targets.push_back(&g);
            }
        }
        return GGroupConfigHandleT<T>(std::move(targets));
    }

    /**
     * @brief Appends a GroupRef for every group in one channel that carries the given label id.
     *
     * @tparam T The channel's parameter type
     * @param groups The channel's group spec vector
     * @param tag The channel tag stamped into each emitted GroupRef
     * @param id The label id to match against each group's label_id
     * @param out The output vector that matching GroupRef entries are appended to
     */
    template <typename T>
    static void collect(
        const std::vector<GroupSpec<T>> &groups,
        ChannelTag tag,
        std::int32_t id,
        std::vector<GroupRef> &out
    ) {
        for(std::size_t gi = 0; gi < groups.size(); ++gi) {
            if(groups[gi].label_id == id) {
                out.push_back(GroupRef{.channel = tag, .index = gi});
            }
        }
    }

    /**
     * @brief Cross-checks one channel's config groups against the layout's groups, throwing on any mismatch.
     *
     * Verifies that the group counts match and that each group's start, len and label_id agree.
     *
     * @tparam T The channel's parameter type
     * @param cfg This config's group spec vector for the channel
     * @param layout The genome layout's structure-only group vector for the same channel
     * @param channel The channel name used only in the error message (e.g. "double")
     */
    template <typename T>
    static void checkChannel(
        const std::vector<GroupSpec<T>> &cfg,
        const std::vector<GroupStructure<T>> &layout,
        const char *channel
    ) {
        if(cfg.size() != layout.size()) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "Group count mismatch on the " << channel << " channel: config has "
                << cfg.size() << ", genome has " << layout.size() << '\n'
            );
        }
        for(auto const &[gi, c, l] : std::views::zip(std::views::iota(0uz), cfg, layout)) {
            if(c.start != l.start || c.len != l.len || c.label_id != l.label_id) {
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "Structural mismatch on the " << channel << " channel, group " << gi << '\n'
                );
            }
        }
    }

    /**
     * @brief Returns whether no group in the channel carries the given label id.
     *
     * @tparam T The channel's parameter type
     * @param groups The channel's group spec vector
     * @param id The label id to match against each group's label_id
     * @return true if no group has that label id, false otherwise
     */
    template <typename T>
    static bool noneWithLabel(const std::vector<GroupSpec<T>> &groups, std::int32_t id) {
        return std::ranges::none_of(groups, [id](const GroupSpec<T> &g) {
            return g.label_id == id;
        });
    }

    /***************************************************************************/
    // The config half of the genome's groups, per channel, + the interned label table.
    std::vector<GroupSpec<double>> d_;
    std::vector<GroupSpec<float>> f_;
    std::vector<GroupSpec<std::int32_t>> i_;
    std::vector<GroupSpec<bool>> b_;
    std::vector<std::string> labels_;
    std::vector<ContainerStructure> containers_; ///< the genome's container tree

    /***************************************************************************/
    // Adaption-retry policy (moved off the individual: the retry loop is an OA-owned adaption concern,
    // not per-individual data). Bounds the "guarantee a change, then a valid solution" loop in
    // adaptIndividual(). Defaults reproduce the previous per-individual values.
    std::size_t max_unsuccessful_adaptions_ =
        1000; ///< Max unsuccessful adaptions per adaption (0 disables)
    std::size_t max_retries_until_valid_ =
        10; ///< Max adaption retries until a valid solution is found (0: none)
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
