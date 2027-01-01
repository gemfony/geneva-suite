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
#include <optional>
#include <tuple>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GParentChildAlgorithm.hpp"
#include "geneva/oa/GParentChildPersonalityTraits.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief The settings of the evolutionary algorithm: those of GParentChildAlgorithm, the sorting scheme and the
 * step-size control. GMetaEvolutionaryAlgorithm has the same.
 */
struct GEvolutionaryAlgorithmSettings : GParentChildSettings {
    SortingMode sorting_mode = SortingMode::MU_COMMA_NU_SINGLE; ///< The sorting scheme
    /// The step-size-control strategy (StepControl)
    StepControl step_control = StepControl::SELF_ADAPT_SCALED;
    /**
     * The constant c of an automatic rate under SELF_ADAPT_SCALED (> 0): c/n for several Gauss
     * groups; for a single one c/sqrt(2n), or c/sqrt(2 sqrt(n)) if it holds one value
     */
    double learning_rate_c = 1.;
    bool recombine_sigma = true; ///< Whether the parents' sigmas are averaged into the children's
    /// The start temperature of the METROPOLIS_SINGLE replacement, in fitness units (> 0)
    double metropolis_temperature = 1000.;
    /// The factor by which METROPOLIS_SINGLE lowers its temperature per iteration, in ]0,1[
    double metropolis_cooling = 0.95;
    /// How slow, missing and failed evaluations are treated (the population preset)
    Gem::Courtier::GSubmissionPolicy submission = Gem::Courtier::GSubmissionPolicy::population();

    /**
     * @brief The description of the settings: GParentChildAlgorithm's and this struct's
     * @return A tuple of the entries
     */
    static auto keys() {
        using S = GEvolutionaryAlgorithmSettings;
        using Gem::Common::setting;
        return std::tuple_cat(
            Gem::Common::addToComment(
                GParentChildSettings::keys(),
                "max_stall_iterations",
                "From a random start 50 is enough. A start near the optimum needs about\n"
                "50 + 10*n (n: the number of adapted parameters), as sigma has to shrink first,\n"
                "or a smaller start sigma in the adaption configuration"
            ),
            std::make_tuple(
                setting(
                    "sorting_mode",
                    &S::sorting_mode,
                    "The sorting scheme. Options\n"
                    "MU_PLUS_NU_SINGLE: MUPLUSNU mode with a single evaluation criterion\n"
                    "MU_COMMA_NU_SINGLE: MUCOMMANU mode with a single evaluation criterion\n"
                    "MU_COMMA_NU_KEEP_BEST_SINGLE: MUCOMMANU mode with single evaluation "
                    "criterion,\n"
                    "   the best parent of the last iteration is retained\n"
                    "   unless a child at least as good has been found\n"
                    "MU_PLUS_NU_PARETO: MUPLUSNU mode for multiple evaluation criteria, pareto "
                    "selection\n"
                    "MU_COMMA_NU_PARETO: MUCOMMANU mode for multiple evaluation criteria, pareto "
                    "selection\n"
                    "METROPOLIS_SINGLE: each parent is paired with a child of the same rank,\n"
                    "   which replaces it if it is at least as good, otherwise with the\n"
                    "   Metropolis probability exp(-delta / T) (single evaluation criterion)"
                ),
                setting(
                    "step_control",
                    &S::step_control,
                    "The step-size control strategy. Options\n"
                    "SELF_ADAPT: per-group sigma self-adaption, an automatic sigma_sigma is 0.2\n"
                    "SELF_ADAPT_SCALED: per-group sigma self-adaption, scaled with the number n\n"
                    "   of adapted values where sigma_sigma is automatic: several Gauss groups\n"
                    "   learn their sigmas from the steps taken, with the rate c/n, a single\n"
                    "   one has the rate c/sqrt(2n), or c/sqrt(2 sqrt(n)) if it holds one value\n"
                    "   [default]\n"
                    "ONE_FIFTH: Rechenberg 1/5 success rule on a single global sigma\n"
                    "CSA: as ONE_FIFTH, but sigma follows a success rate accumulated over the\n"
                    "   iterations (not the path of the mean, as the CSA of sepcma does)\n"
                    "A sigma_sigma given as a number is used as written by the two\n"
                    "SELF_ADAPT modes, ONE_FIFTH and CSA do not use it and refuse bi-Gauss groups"
                ),
                setting(
                    "learning_rate_c",
                    &S::learning_rate_c,
                    "The constant c of an automatic sigma_sigma under SELF_ADAPT_SCALED\n"
                    "(see step_control), greater than 0. A given sigma_sigma does not use it"
                ),
                setting(
                    "recombine_sigma",
                    &S::recombine_sigma,
                    "Whether to average the parents' sigmas into the children's, per Gauss group"
                ),
                setting(
                    "metropolis_temperature",
                    &S::metropolis_temperature,
                    "The start temperature T of METROPOLIS_SINGLE, in fitness units"
                ),
                setting(
                    "metropolis_cooling",
                    &S::metropolis_cooling,
                    "The factor by which METROPOLIS_SINGLE lowers T per iteration, in ]0,1["
                ),
                Gem::Common::settingBlock("submission", &S::submission)
            )
        );
    }

    /** @brief Refuses settings that do not fit (GParentChildAlgorithm's check() first) */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GEvolutionaryAlgorithmSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief The Geneva evolutionary algorithm ("ea"): a \f$(\mu,\lambda)\f$ / \f$(\mu+\lambda)\f$
 * self-adaptive evolution strategy with a selectable step-size controller that repairs the classic
 * σSA-ES's poor @e fine convergence in high dimension.
 *
 * @details
 * This is the canonical Geneva EA. It evolves a population through the standard generational loop on the
 * GParentChildAlgorithm spine and adds a @c StepControl strategy (the setting @c step_control) selecting
 * @e how the mutation step size \f$\sigma\f$ is controlled. The classic mutative self-adaption is the
 * \c SELF_ADAPT mode; the other controllers are opt-in improvements.
 *
 * @par Generational loop
 * With \f$\mu\f$ parents and \f$\lambda\f$ offspring (the population holds both: its size is
 * \f$\mu+\lambda\f$, @c n_parents is \f$\mu\f$), each generation performs:
 * -# @b Recombination — every child is filled from the parents under the chosen parent choice
 *    (default / random / value-weighted-by-rank); the base scheme copies one parent's whole slot (genome
 *    and its \f$\sigma\f$ scratch) into each child.
 * -# @b Mutation — each child's genome is perturbed coordinate-wise and its per-individual \f$\sigma\f$
 *    self-adapts (below).
 * -# @b Evaluation — the whole offspring set is submitted to the single process consumer and scored.
 * -# @b Selection — the population is ranked under one of the \c sortingMode schemes and the best
 *    \f$\mu\f$ become the next parents.
 *
 * @par Selection schemes (\c sortingMode)
 * \c MU_PLUS_NU_SINGLE (elitist \f$\mu+\lambda\f$: parents compete with their children),
 * \c MU_COMMA_NU_SINGLE (non-elitist \f$\mu,\lambda\f$: parents are discarded — the default, and the
 * theoretically correct pairing for mutative \f$\sigma\f$ self-adaption), \c MU_COMMA_NU_KEEP_BEST_SINGLE
 * (comma selection, but the single best parent is retained), and the two multi-objective variants
 * \c MU_PLUS_NU_PARETO / \c MU_COMMA_NU_PARETO (see the Pareto selection below), and
 * \c METROPOLIS_SINGLE (below).
 *
 * @par Metropolis replacement (\c METROPOLIS_SINGLE)
 * The children are sorted best first and the \f$i\f$-th parent is paired with the \f$i\f$-th child,
 * which replaces it with the Metropolis probability
 * \f[
 *   P = \begin{cases}
 *     1 & \text{if } f_{\text{child}} \le f_{\text{parent}},\\[2pt]
 *     \exp\!\bigl(-(f_{\text{child}}-f_{\text{parent}})/T\bigr) & \text{otherwise,}
 *   \end{cases}
 * \f]
 * on the min-only transformed fitness; the new parents are then sorted best first. The temperature
 * starts at @c metropolis_temperature (in fitness units) and falls geometrically,
 * \f$T \leftarrow \max(\alpha T, T_{\min})\f$ with \f$\alpha=\f$ @c metropolis_cooling, once per
 * iteration; the floor, the smallest normalized double, keeps it positive. The mode changes only the
 * replacement: recombination, the step-size control, the recombination of \f$\sigma\f$ and the
 * success measurement act as in every other mode. (Classical simulated annealing with chains of its
 * own is GGeneralizedSimulatedAnnealing with \f$q_v = q_a = 1\f$ and geometric cooling.)
 *
 * @par Multi-objective (Pareto) selection
 * In the two PARETO sorting modes the \f$\mu\f$ survivors are chosen by the standard @b NSGA-II procedure
 * (Deb et al. 2002), via the shared OptimizationAlgorithms::nonDominatedRank helper: the eligible
 * individuals (parents + children for \c MU_PLUS_NU_PARETO, children only for \c MU_COMMA_NU_PARETO) are
 * partitioned into non-domination fronts (a candidate dominates another iff it is no worse on every
 * criterion and strictly better on at least one), and within a front that would overflow the \f$\mu\f$
 * budget the survivors are taken by @e decreasing crowding distance, so a well-spread subset of the
 * trade-off surface is retained rather than an arbitrary one. (On a single-criterion individual these
 * modes degenerate to the corresponding single-objective scheme.) The other sorting modes use the first
 * criterion alone.
 *
 * @par The start individuals
 * As many of the individuals a new run is given as the population holds are evaluated in its first
 * iteration as they are (one that arrives evaluated keeps its result). The first \c n_parents are the
 * start parents, the others children: they are neither recombined nor adapted, and take part in the
 * first selection. The slots behind them hold children of the start parents. One behind the start parents
 * that repeats the parameter values of one before it is not used. If a content creator fills the
 * whole population with different individuals, the first iteration thus evaluates them and nothing else;
 * if it makes the same one every time, the first iteration takes steps around it.
 *
 * @par Standstill and restarts in the Pareto modes
 * An iteration counts as stalled when the first criterion did not improve, whatever became of the others
 * and the front. So max_stall_iterations, and with it a restart (max_restarts), speaks of the first
 * criterion alone; a program that looks at the front registers a halt criterion of the kind STANDSTILL.
 * The archive of the run keeps the non-dominated individuals of all attempts.
 *
 * @par The archives of the bests in the Pareto modes
 * The iteration archive (getBestIterationIndividuals()) holds the current Pareto front of the
 * population. The global archive (getBestGlobalIndividuals()) holds the non-dominated individuals of
 * the whole run, including the bests a previous algorithm of a chain handed over: in every iteration
 * the current front is merged in, and what an individual of the archive or of the front dominates
 * drops out. Under comma selection the archive thus keeps a trade-off that later populations lost.
 * Both archives hold at most \c n_record_best_individuals entries (0: no limit). A larger global
 * archive is trimmed by hypervolume contribution: the individual with the smallest exclusive share of
 * the hypervolume goes, one at a time (OptimizationAlgorithms::trimByHypervolume(), as the selection
 * of SMS-EMOA), so that the front is spread evenly, for any number of criteria. The best individual of each
 * criterion always stays; with fewer entries than criteria those of the first criteria do. So the first
 * entry, getBestGlobalIndividual(), has the fitness bestGlobalFitness(). A larger iteration archive
 * keeps the best by the first criterion. The individuals trimmed away are forgotten.
 *
 * The best fitness an iteration reports (bestIterationFitness()) is that of the best of its front by the
 * first criterion. Under comma selection it may belong to a parent that was discarded and still stands
 * in the population.
 *
 * In the single-criterion modes both archives take the parents of every iteration; at the end of a
 * run the global archive is offered the children of the last population as well. The best of an
 * iteration is the best of what it evaluated or kept. The first iteration of a run evaluates the start
 * parents as well, and under \c METROPOLIS_SINGLE a worse child may replace them: there both archives take
 * the whole population. A parent replaced in a later iteration does not count for that iteration.
 *
 * @par Mutation and classic step-size self-adaption (σSA)
 * Each coordinate \f$x_j\f$ of a child is perturbed, with per-group probability \f$p_{\mathrm{ad}}\f$, by
 * an isotropic Gaussian scaled by that parameter's range \f$r\f$, and \f$\sigma\f$ itself self-adapts
 * log-normally with learning rate \f$\tau\f$ (the group's @c sigma_sigma):
 * \f[
 *   x_j \leftarrow x_j + r\,\sigma\,\mathcal{N}(0,1),
 *   \qquad
 *   \sigma \leftarrow \sigma\,\exp\!\bigl(\tau\,\mathcal{N}(0,1)\bigr).
 * \f]
 *
 * @par Why a controller is needed (motivation)
 * Classic σSA uses a @e fixed \f$\tau\f$ (e.g. 0.8) never scaled by the dimension \f$n\f$, whereas
 * self-adaptive-ES theory prescribes \f$\tau\propto 1/\sqrt{2n}\f$:
 * \f[
 *   \begin{array}{c|ccc}
 *     n & 10 & 10^{3} & 10^{4}\\\hline
 *     1/\sqrt{2n} & 0.22 & 0.022 & 0.007\\
 *     \text{fixed }\tau & 0.8 & 0.8 & 0.8
 *   \end{array}
 * \f]
 * At \f$n=10^{4}\f$ the fixed rate is \f$\sim\!100\times\f$ too large, so near the optimum the over-hot
 * log-normal update random-walks \f$\sigma\f$ instead of letting it settle and fine convergence stalls.
 *
 * @par Step-control modes (the setting step_control)
 * The default is @b SELF_ADAPT_SCALED: self-adaption with rates scaled by the dimension, and, where
 * several groups each have a \f$\sigma\f$, derandomized (below). @b SELF_ADAPT is the classic, unscaled
 * self-adaption. Both self-adaptive modes use a @c sigma_sigma given as a number as written; the mode
 * chooses only an automatic one (OA::AUTOMATIC, "auto" in a file): 0.2 under SELF_ADAPT, the scaled
 * rate below under SELF_ADAPT_SCALED, and the start of a run states it.
 * @b ONE_FIFTH and @b CSA are the single-global-\f$\sigma\f$ controllers; they are sound when
 * their success signal is the textbook Rechenberg quantity (below) and remain available for problems where
 * one robustly-controlled global step size is preferable to per-coordinate self-adaption.
 *
 * @par Tradeoff: per-parameter vs. global \f$\sigma\f$
 * @b SELF_ADAPT and @b SELF_ADAPT_SCALED keep the structure of one self-adapting \f$\sigma\f$ @e per
 * adaption group (i.e. per parameter, for a genome built with one group per value), so each coordinate can
 * acquire its own step size. @b ONE_FIFTH and @b CSA instead control a @e single global \f$\sigma\f$ shared
 * by all parameters (the per-group self-adaption is switched off); the per-parameter @c range factor in the
 * step \f$ r\,\sigma\,\mathcal{N}(0,1) \f$ still scales by each parameter's bounds, but there is no
 * independently-adapting \f$\sigma\f$ per coordinate. The global-\f$\sigma\f$ controllers can be preferable
 * where all parameters have the same sensitivity, while @b SELF_ADAPT_SCALED — the default — also learns
 * different sensitivities. (GSepCmaEvolutionStrategy learns them faster: its diagonal covariance uses
 * the steps of half of its offspring and of several iterations.)
 * - @b SELF_ADAPT — the classic σSA above.
 * - @b SELF_ADAPT_SCALED — with at least two Gauss groups whose @c sigma_sigma is automatic, these
 *   learn by the @b derandomized rule: with \f$N\f$ a normal deviate that all groups of a child share,
 *   \f$z_j\f$ one of each value and \f$m\f$ the number of values moved in group \f$g\f$,
 *   \f[
 *     x_j \leftarrow x_j + r\,\sigma_g\,e^{\xi} z_j,\quad \xi = \tfrac{1}{3}N,
 *     \qquad
 *     \sigma_g \leftarrow \sigma_g\,\exp\!\Bigl(\frac{c\,\xi}{\sqrt{n}}
 *       + \min\bigl(1, \tfrac{m\,c}{n}\bigr)
 *       \Bigl(\frac{\overline{|z|}}{\mathrm{E}|\mathcal{N}(0,1)|}-1\Bigr)\Bigr).
 *   \f]
 *   A log-normal change of each \f$\sigma_g\f$ by itself is hardly visible in the fitness once there are
 *   many groups: with the few parents of a comma selection the widths then walk at random and grow. Here a
 *   width changes with the length of the step the child really took, which is what the selection judged.
 *   Without selection the logarithm of a width does not drift along one line of descent. The arithmetic
 *   mean of the parents' widths (@c recombine_sigma) lies above their geometric mean and so adds an
 *   upward drift, which falls with \f$n\f$ and grows where a small adaption probability lets most values
 *   stand still: \f$e^{\xi}\f$ also changes the width of a group none of whose values moved, and it does so
 *   again in every sweep that is repeated because it changed no value of the child.
 *   (Ostermeier, Gawelczyk & Hansen 1994; for groups of one value and \f$c=1\f$ the change of the
 *   widths is that of Hansen, Arnold & Auger 2015, Algorithm 3. The publication has a width for each
 *   value; the mean \f$\overline{|z|}\f$ over the values moved in a group, with the sum of their rates
 *   up to 1, is Geneva's extension to a width that several values share.)
 *   The factor \f$e^{\xi}\f$ acts in every adaption; a @c sigma_adaption_interval above 1 delays only the
 *   part with \f$\overline{|z|}\f$. The bounds @c min_sigma and @c max_sigma hold for \f$\sigma_g\f$, not
 *   for the width \f$\sigma_g\,e^{\xi}\f$ of a step. A given @c sigma_sigma of 0 keeps a \f$\sigma_g\f$ fixed.
 *   On a multimodal problem of up to about five parameters a given rate, which selects the log-normal
 *   rule, came closer to the global optimum in measurements (Rastrigin function); its widths vary more.
 *   A single such group, and a bi-Gauss group, keep the log-normal rule with the textbook rate
 *   \f[
 *     \tau=\frac{c}{\sqrt{2n}}\ \text{(one shared }\sigma\text{)},
 *     \qquad
 *     \tau'=\frac{c}{\sqrt{2\sqrt{n}}}\ \text{(per-coordinate }\sigma\text{)},
 *   \f]
 *   for the user constant \f$c=\,\f$@c learning_rate_c (default 1). (Schwefel 1981; Beyer & Schwefel 2002.)
 *   A given rate of a group may also be set to these values with
 *   GAdaptionConfig::applyScaledSelfAdaptionRate().
 * - @b ONE_FIFTH — Rechenberg's \f$1/5\f$ success rule on a single global \f$\sigma\f$. With
 *   \f$p_{\mathrm{succ}}\f$ the fraction of the offspring at least as good as THEIR OWN PARENT (the
 *   per-offspring success rate, measured before selection reorders the population; an equal child
 *   counts, as in the (1+1)-ES rule \f$f(x) \le f(m)\f$ of Kern et al. 2004), and damping \f$d=0.2\f$,
 *   \f[ \sigma \leftarrow \sigma\,\exp\!\Bigl(\tfrac{p_{\mathrm{succ}}-1/5}{1+d}\Bigr). \f]
 *   (Rechenberg 1973.) Measuring against each child's own parent — rather than a moving population-best
 *   reference — is what keeps the controller stable under comma selection (where the reference would
 *   otherwise degrade as \f$\sigma\f$ overshoots, driving \f$\sigma\f$ to run away instead of annealing).
 * - @b CSA — a scalar cumulative step-size adaptation: an evolution-path proxy \f$p_\sigma\f$ accumulates
 *   the normalised success-rate deviation \f$s=(p_{\mathrm{succ}}-1/5)/(1-1/5)\f$ from the \f$1/5\f$
 *   target, with cumulation constant \f$c_\sigma=1/(1+\sqrt{n}/4)\f$:
 *   \f[
 *     p_\sigma \leftarrow (1-c_\sigma)\,p_\sigma + \sqrt{c_\sigma(2-c_\sigma)}\;s,
 *     \qquad
 *     \sigma \leftarrow \sigma\,\exp(0.3\,p_\sigma),
 *   \f]
 *   with \f$\sigma\f$ clamped, as under @b ONE_FIFTH, to \f$[\sigma_{\min},\sigma_{\max}]\f$, where
 *   \f$\sigma_{\max}\f$ is the authored per-group @c max_sigma (in the normalized model \f$\sigma\f$ is a
 *   fraction of the parameter range, so the config's ceiling is the meaningful bound) and \f$\sigma_{\min}\f$
 *   the largest @c min_sigma given for a group, \f$10^{-12}\f$ if none is given. (The scalar
 *   analogue of the vector evolution-path step control of Hansen & Ostermeier 2001 — the same
 *   principle used at covariance level 0 in GSepCmaEvolutionStrategy.)
 *
 * @par The stall action
 * After @c stall_counter_threshold iterations without improvement the adaption state of the parents, all
 * but the best, returns to its start values (0: never). Under @b ONE_FIFTH and @b CSA this holds for the
 * int32 and bool groups only, which adapt themselves under every step control: the common \f$\sigma\f$ of
 * the floating-point groups stays, as the controller itself reacts to a stall, and a run says so in a
 * warning at its start.
 *
 * @par Intermediate recombination of \f$\sigma\f$
 * For the per-individual-\f$\sigma\f$ modes (SELF_ADAPT / SELF_ADAPT_SCALED), when @c recombine_sigma is
 * set, every child's \f$\sigma\f$ in each Gauss group \f$g\f$ is replaced after recombination by
 * the mean of the \f$\mu\f$ parents' \f$\sigma\f$ in that group, clamped to the group's
 * [min_sigma, max_sigma],
 * \f[ \sigma_{\text{child},g} \leftarrow \frac{1}{\mu}\sum_{i=1}^{\mu}\sigma_{i,g}, \f]
 * the standard σSA variance-reducing stabiliser that the classic GParentChildAlgorithm::recombine (values only) omits.
 * Groups with different sigma bands keep their own sigmas. It is a no-op for the
 * global-\f$\sigma\f$ modes (every slot already shares one \f$\sigma\f$).
 *
 * @par The classic EA
 * With @c StepControl = @c SELF_ADAPT and @c recombine_sigma = @c false, every step performs the
 * operations of the classic mutative-self-adaption EA (one log-normal \f$\sigma\f$ update per adaption
 * group, no recombination of \f$\sigma\f$); the remaining EA settings (@c size, @c n_parents,
 * @c sorting_mode, @c max_iterations) and the adaption config (@c sigma, @c min/max_sigma,
 * @c sigma_sigma, @c ad_prob, …) keep their meaning.
 *
 * @note Clean-room implementation from the published methods (the equations above); no third-party
 * optimizer source was consulted.
 *
 * @par References
 * - I. Rechenberg, "Evolutionsstrategie: Optimierung technischer Systeme nach Prinzipien der biologischen
 *   Evolution", Frommann-Holzboog, 1973 (the \f$1/5\f$ success rule).
 * - H.-P. Schwefel, "Numerical Optimization of Computer Models", Wiley, 1981 (mutative \f$\sigma\f$
 *   self-adaptation; the \f$1/\sqrt{2n}\f$ learning rate).
 * - H.-G. Beyer, H.-P. Schwefel, "Evolution Strategies: A Comprehensive Introduction", Natural Computing
 *   1(1):3-52, 2002.
 * - A. Ostermeier, A. Gawelczyk, N. Hansen, "A Derandomized Approach to Self-Adaptation of Evolution
 *   Strategies", Evolutionary Computation 2(4):369-380, 1994 (sigma learns from the steps taken).
 * - N. Hansen, D. V. Arnold, A. Auger, "Evolution Strategies", in: Springer Handbook of Computational
 *   Intelligence, 2015 (the rule in the form used here).
 * - S. Kern, S. D. Mueller, N. Hansen, D. Buche, J. Ocenasek, P. Koumoutsakos, "Learning probability
 *   distributions in continuous evolutionary algorithms -- a comparative review", Natural Computing
 *   3(1):77-112, 2004 (success counted as \f$f(x) \le f(m)\f$).
 * - N. Hansen, A. Ostermeier, "Completely Derandomized Self-Adaptation in Evolution Strategies",
 *   Evolutionary Computation 9(2):159-195, 2001 (cumulative step-size adaptation).
 * - K. Deb, A. Pratap, S. Agarwal, T. Meyarivan, "A Fast and Elitist Multiobjective Genetic Algorithm:
 *   NSGA-II", IEEE Trans. Evolutionary Computation 6(2):182-197, 2002 (the Pareto selection).
 */
//! [geneva.oa.identifiers]
class GEvolutionaryAlgorithm // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOptimizationAlgorithmT<GEvolutionaryAlgorithm, GParentChildAlgorithm> {
public:
    // Identifiers consumed by the GOptimizationAlgorithmT scaffold.
    static constexpr std::string_view class_name = "GEvolutionaryAlgorithm";
    static constexpr std::string_view oa_algorithm_name = "Evolutionary Algorithm";
    static constexpr std::string_view oa_mnemonic = "ea";
    /**
     * @brief The personality traits getPersonalityTraits_() hands out, the
     * per-individual scratch of this algorithm.
     */
    using personality_traits_type = GParentChildPersonalityTraits;
    //! [geneva.oa.identifiers]

private:
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    // The test-access point: the unit tests pin the tie rules of the selection modes on a hand-made
    // population (GPopulationToolsTests.cpp); no public function runs a selection alone.
    friend struct GEvolutionaryAlgorithmTestAccess;

    /** @brief Single declaration of this class's local data members */
    // The member list is written ONCE, in the static template helper below; the two localMembers_()
    // overloads are trivial forwarders. self_type is deduced as the (const) class type.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("settings_", self.settings_),
            Gem::Common::makeMember("global_sigma_", self.global_sigma_),
            Gem::Common::makeMember("p_sigma_", self.p_sigma_),
            Gem::Common::makeMember("metropolis_t_", self.metropolis_t_)
        );
    }

    // serialize(), load_(), compare_(), name_() and clone_() are generated by the
    // Gem::Common::GReflectiveInterfaceT base (via GOptimizationAlgorithmT) from class_name and localMembers_().

    ///////////////////////////////////////////////////////////////////////

public:
    /***************************************************************************/
    GEvolutionaryAlgorithm() = default;
    /** @brief A standard copy constructor. */
    GEvolutionaryAlgorithm(const GEvolutionaryAlgorithm &) = default;
    ~GEvolutionaryAlgorithm() override = default;

    /** @brief The settings struct of this algorithm */
    using settings_type = GEvolutionaryAlgorithmSettings;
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
     * @brief The current global step size of the ONE_FIFTH / CSA controllers (run state; a new
     * run seeds it at init from the slots' representative sigma, a resumed run keeps it; updated
     * once per generation).
     * Primarily an observability hook for monitors and tests.
     * @return The controllers' current global sigma (1.0 while no controller is active).
     */
    double globalSigma() const noexcept {
        return global_sigma_;
    }

    /**
     * @brief The current temperature of the METROPOLIS_SINGLE replacement (run state: a new run starts
     * at the setting metropolis_temperature, a resumed run goes on with its checkpoint's)
     * @return The temperature
     */
    double metropolisTemperature() const noexcept {
        return metropolis_t_;
    }

    /**
     * @brief Extracts all individuals on the pareto front.
     * @param pareto_inds Output vector filled with freshly cloned copies of the individuals
     *        currently on the front; the caller takes sole ownership of them
     */
    void
    extractCurrentParetoIndividuals(std::vector<std::unique_ptr<Genome::GGenome>> &pareto_inds);

    /**
     * @brief Has the population evaluated in the calling thread instead of through the consumer. It is meant
     * for an EA nested in the processing of an individual, as the post-optimizer's; the sub-runs of a
     * meta-optimization do without it, since the meta-EA evaluates outside the consumer they submit to.
     * @param inln true to evaluate inline
     */
    void setInlineEvaluation(bool inln) {
        inline_evaluation_ = inln;
    }
    /** @brief Whether inline (in-thread) evaluation is enabled. @return true if inline */
    [[nodiscard]] bool inlineEvaluation() const {
        return inline_evaluation_;
    }

    /**
     * @brief Changes this algorithm for the standard tests: the base's change and its sorting scheme.
     * @return Whether the algorithm was changed (always true)
     */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): it calls the base's
    bool modifyForTest();

protected:
    /***************************************************************************/
    // Virtual or overridden protected functions

    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceT base.

    /** @brief Performs initialization work before the optimization loop starts (installs the step controller). */
    void init() override;
    /** @brief Builds the run state of a new run: the slots' adaption state and the global sigma */
    void initRunState_() override;

    /**
     * @brief One iteration
     * @return The best fitness it evaluated or kept
     */
    Fitness cycleLogic_() override;
    /** @brief The Pareto modes do @return Whether one of them is chosen */
    [[nodiscard]] bool usesEveryCriterion_() const override;
    /**
     * @brief No with MU_PLUS_NU_SINGLE and MU_COMMA_NU_KEEP_BEST_SINGLE, which keep the best parent
     * until a child at least as good replaces it
     * @return Whether an iteration can be worse than the best so far
     */
    [[nodiscard]] bool iterationCanBeWorse_() const override;
    /** @brief How many individuals, from the first on, stand for an iteration in the archives */
    [[nodiscard]] std::size_t nReported_() const;

    /** @brief Recombination + (optionally) intermediate sigma-recombination of children. */
    void recombine() override;

    /**
     * @brief Adds the iteration's bests to the global archive (in the Pareto modes: keeps the run's
     * non-dominated individuals); protected so that a derived algorithm can skip it
     * (GMetaEvolutionaryAlgorithm, for a dropped first iteration)
     */
    void updateGlobalBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) override;
    /** @brief Offers the last population: its Pareto front, or parents and children alike */
    void offerLastPopulation_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) override;
    /**
     * @brief Adds the iteration's individuals to this iteration's best priority queue; protected as
     * updateGlobalBestsPQ_()
     */
    void updateIterationBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) override;

    /***************************************************************************/

private:
    /***************************************************************************/
    // Overloaded or virtual base functions (mirror GEvolutionaryAlgorithm).

    /** @brief We submit individuals to the process consumer and wait for processed items */
    void evaluatePopulation_() override;

    /** @brief Evaluates the population's [start, end) range and returns the outcome of every slot. */
    virtual Gem::Courtier::GBatchOutcome
    evaluatePopulationRange_(std::size_t start, std::size_t end);

    /**
     * @brief Evaluates the due individuals of a range in this thread (setInlineEvaluation()). A failed
     * evaluation throws, which fails the individual whose processing nests this EA; only the error of a
     * start parent that was filled in at random is written into the outcome, since that parent is drawn anew.
     * @param start The first position of the range @param outcome The outcome of the range
     */
    void evaluateInline_(std::size_t start, Gem::Courtier::GBatchOutcome &outcome);

    /** @brief Choose new parents, based on the selection scheme set by the user (then drive the controller). */
    void selectBest_() override;

    /** @brief Some error checks related to population sizes */
    void populationSanityChecks_() const override;

    /***************************************************************************/
    // Step-control machinery (the addition over GEvolutionaryAlgorithm).

    /**
     * @brief Resolves the automatic self-adaption rates of the run's configuration: the
     * dimension-scaled rate under SELF_ADAPT_SCALED, the unscaled one otherwise; under ONE_FIFTH
     * and CSA it logs the given rates the global step width replaces and refuses bi-Gauss groups
     * @param cfg The configuration of the run
     */
    void adoptAdaptionRates_(GAdaptionConfig &cfg) const override;

    /**
     * @brief Resets the adaption state of the parents, all but the best; under ONE_FIFTH and CSA that of
     * their int32 and bool groups only
     */
    void actOnStalls_() override;
    /** @brief Whether the step control is ONE_FIFTH or CSA @return It */
    [[nodiscard]] bool globalStepWidth_() const;

    /**
     * @brief Installs the step-size controller onto the OA-owned adaption config at init() (rescales /
     * suppresses self-adaption per the chosen mode) and seeds the controller's global-sigma state.
     */
    void installStepController();
    /**
     * @brief Measures the offspring success rate (fraction of children at least as good as their OWN
     * parent) BEFORE selection reorders the population, storing it in last_p_success_ for the global
     * step controller to consume. The Rechenberg success signal; a no-op for the self-adaptive modes
     * and in the first generation (no meaningful parents yet). A child without a parent id is not
     * counted: one made by cross-over, and a copy in the slot of a failed evaluation
     * (repairSlots_()). Called at the top of selectBest_.
     */
    void measureOffspringSuccess_();
    /**
     * @brief Drives the global-sigma controller (ONE_FIFTH / CSA) once per generation after selection,
     * consuming the pre-selection success rate from measureOffspringSuccess_(), then pushes the updated
     * global sigma into every population slot's scratch. A no-op for the self-adaptive modes.
     */
    void driveGlobalSigmaController();
    /** @brief Keeps the global sigma within the sigma bands of the groups it steers */
    void clampGlobalSigma_();

    /***************************************************************************/
    // Selection helpers (verbatim from GEvolutionaryAlgorithm so all six sorting modes work, Pareto incl.).

    void sortMuPlusNuMode();
    void sortMuCommaNuMode();
    void sortMuCommaNuKeepBestMode();
    void sortMuPlusNuParetoMode();
    void sortMuCommaNuParetoMode();
    /** @brief The Metropolis replacement of METROPOLIS_SINGLE; cools the temperature afterwards */
    void sortMetropolisMode();
    /**
     * @brief NSGA-II Pareto selection of the mu survivors (non-dominated front + crowding distance, via
     * the shared OptimizationAlgorithms::nonDominatedRank). @param include_parents true for mu+nu (parents
     * and children compete), false for mu,nu (only children).
     */
    void selectParetoParents(bool include_parents);

    /***************************************************************************/
    // Local data

    /**
     * @brief transient: evaluate the population inline -- a choice of the program that nests this
     * EA (the post-optimizer), not of the run's state.
     */
    bool inline_evaluation_ = false;

    /***************************************************************************/
    // The run state of the global-sigma controllers (ONE_FIFTH / CSA): initRunState_() seeds it for a
    // new run from the sigma in the slots' scratch; a resumed run goes on with its checkpoint's.
    double global_sigma_ = 1.; ///< The single global step size (ONE_FIFTH / CSA)
    double p_sigma_ = 0.;      ///< The CSA evolution-path accumulator (scalar proxy)
    /// The temperature of METROPOLIS_SINGLE (run state: initRunState_() starts it for a new run)
    double metropolis_t_ = GEvolutionaryAlgorithmSettings{}.metropolis_temperature;
    /**
     * transient: the offspring success rate (fraction of children beating their own parent),
     * measured anew before selection reorders the population (see measureOffspringSuccess_); none if
     * no child could be measured
     */
    std::optional<double> last_p_success_;
    /**
     * transient: the adapted dimension n the controller reasons about, derived from the adaption
     * config in init()
     */
    std::size_t controller_dim_ = 0;

    /***************************************************************************/

    settings_type settings_; ///< The settings of this algorithm
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/** @brief Streams a summary of the parent individuals' fitness values. */
std::ostream &operator<<(std::ostream &os, const GEvolutionaryAlgorithm &pop);

/******************************************************************************/
} /* namespace Gem::Geneva::OptimizationAlgorithms */
