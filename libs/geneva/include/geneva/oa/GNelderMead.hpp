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
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <tuple>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GExceptions.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

//! [algo-nm-trial-slots]
/**
 * @brief Number of speculative trial points evaluated per simplex and iteration
 * (reflection, expansion, inside contraction, outside contraction).
 */
inline constexpr std::size_t NM_N_TRIALS = 4;
/** @brief Trial slot offsets within a simplex block */
inline constexpr std::size_t NM_REFLECT = 0;
inline constexpr std::size_t NM_EXPAND = 1;
inline constexpr std::size_t NM_CONTRACT = 2;         ///< inside contraction
inline constexpr std::size_t NM_OUTSIDE_CONTRACT = 3; ///< outside contraction
//! [algo-nm-trial-slots]

/******************************************************************************/
/**
 * @brief The settings of Nelder-Mead: the base's, the simplices, their coefficients and when they
 * are rebuilt.
 */
struct GNelderMeadSettings : GOptimizationAlgorithmSettings {
    std::size_t n_simplices = 1; ///< The number of simultaneous simplices (> 0)
    double alpha = 1.0;          ///< The reflection coefficient (> 0)
    double gamma = 2.0;          ///< The expansion coefficient (> 1)
    double rho = 0.5;            ///< The contraction coefficient, in ]0,1[
    double sigma = 0.5;          ///< The shrink coefficient, in ]0,1[
    /// The relative size of the initial simplex, a fraction of each value range (> 0)
    double initial_edge = 0.1;
    /// The stall count after which the simplices are rebuilt (0: never)
    std::uint32_t rebuild_threshold = 0;
    /// How slow, missing and failed evaluations are treated (the all-values preset)
    Gem::Courtier::GSubmissionPolicy submission = Gem::Courtier::GSubmissionPolicy::allValues();

    /**
     * @brief The description of the settings: the base's and this struct's
     * @return A tuple of the entries
     */
    static auto keys() {
        using S = GNelderMeadSettings;
        using Gem::Common::setting;
        return std::tuple_cat(
            Gem::Common::addToComment(
                GOptimizationAlgorithmSettings::keys(),
                "max_stall_iterations",
                "About 50 + 10*n is enough (n: the number of parameters), as an iteration\n"
                "replaces one of the n+1 vertices of a simplex"
            ),
            std::make_tuple(
                setting(
                    "n_simplices",
                    &S::n_simplices,
                    "The number of simultaneous Nelder-Mead simplices"
                ),
                setting("alpha", &S::alpha, "The Nelder-Mead reflection coefficient (> 0)"),
                setting("gamma", &S::gamma, "The Nelder-Mead expansion coefficient (> 1)"),
                setting("rho", &S::rho, "The Nelder-Mead contraction coefficient (in ]0,1[)"),
                setting("sigma", &S::sigma, "The Nelder-Mead shrink coefficient (in ]0,1[)"),
                setting(
                    "initial_edge",
                    &S::initial_edge,
                    "Relative size of the initial simplex,\n"
                    "as a fraction of each parameter's value range"
                ),
                setting(
                    "rebuild_threshold",
                    &S::rebuild_threshold,
                    "0: never. The stall count after which the simplices are rebuilt around\n"
                    "their best vertices, oriented downhill, to escape a degenerate collapse.\n"
                    "An iteration stalls when nothing it evaluates improves on the best known.\n"
                    "The search goes on where it is; max_restarts begins it anew from a random\n"
                    "start, after max_stall_iterations, which should be larger than this count"
                )
                    .formerly("restart_threshold"),
                Gem::Common::settingBlock("submission", &S::submission)
            )
        );
    }

    /** @brief Refuses settings that do not fit (the base's check() first) */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const;

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GNelderMeadSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }
};

/******************************************************************************/
/**
 * @brief The n-dimensional downhill simplex method of Nelder and Mead (1965): a derivative-free local
 * optimizer for non-differentiable (and moderately noisy) objectives where a (conjugate) gradient
 * descent is inappropriate.
 *
 * @details
 * A simplex in \f$ n \f$-dimensional parameter space is a set of \f$ n+1 \f$ vertices
 * \f$ \mathbf{x}_0,\dots,\mathbf{x}_n \f$. Each iteration ranks them by fitness, identifies the best
 * \f$ \mathbf{x}_b \f$ and worst \f$ \mathbf{x}_w \f$, forms the centroid of all vertices @e except the
 * worst,
 * \f[
 *   \bar{\mathbf{x}} = \frac{1}{n}\sum_{i \neq w} \mathbf{x}_i,
 * \f]
 * and proposes four trial points by moving the worst vertex along the line through the centroid:
 * \f[
 *   \underbrace{\mathbf{x}_r=\bar{\mathbf{x}}+\alpha(\bar{\mathbf{x}}-\mathbf{x}_w)}_{\text{reflection}},
 *   \quad
 *   \underbrace{\mathbf{x}_e=\bar{\mathbf{x}}+\gamma(\bar{\mathbf{x}}-\mathbf{x}_w)}_{\text{expansion}},
 *   \quad
 *   \underbrace{\mathbf{x}_{ic}=\bar{\mathbf{x}}+\rho(\mathbf{x}_w-\bar{\mathbf{x}})}_{\text{inside contraction}},
 *   \quad
 *   \underbrace{\mathbf{x}_{oc}=\bar{\mathbf{x}}+\rho(\mathbf{x}_r-\bar{\mathbf{x}})}_{\text{outside contraction}},
 * \f]
 * with the standard coefficients \f$ \alpha=1 \f$ (reflection), \f$ \gamma=2 \f$ (expansion) and
 * \f$ \rho=\tfrac{1}{2} \f$ (contraction). Writing \f$ f_b \le f_{s} \le f_w \f$ for the best,
 * second-worst and worst fitnesses, the worst vertex is replaced according to the classical acceptance
 * rules:
 * \f[
 *   \mathbf{x}_w \leftarrow
 *   \begin{cases}
 *     \mathbf{x}_e & \text{if } f_r < f_b \text{ and } f_e < f_r,\\
 *     \mathbf{x}_r & \text{if } f_r < f_b \text{ (else)},\\
 *     \mathbf{x}_r & \text{if } f_b \le f_r < f_{s},\\
 *     \mathbf{x}_{oc} & \text{if } f_{s} \le f_r < f_w \text{ and } f_{oc} \le f_r,\\
 *     \mathbf{x}_{ic} & \text{if } f_r \ge f_w \text{ and } f_{ic} < f_w.
 *   \end{cases}
 * \f]
 * If neither contraction improves on the worst, the whole simplex @e shrinks towards the best vertex,
 * \f$ \mathbf{x}_i \leftarrow \mathbf{x}_b + \sigma(\mathbf{x}_i-\mathbf{x}_b) \f$ for all \f$ i\neq b \f$,
 * with \f$ \sigma=\tfrac{1}{2} \f$.
 *
 * @par Ties
 * Of vertices of equal fitness the one that took its point later ranks worse, so the newest of tied
 * worst vertices is reflected next, and an old best vertex stays the best when new points tie with it
 * (the ordering rules of Lagarias, Reeds, Wright and Wright, "Convergence properties of the Nelder-Mead
 * simplex method in low dimensions", SIAM J. Optim. 9(1), 1998). The algorithm keeps the iteration in
 * which each vertex took its point; vertices equal in fitness and age rank by their index.
 *
 * @par Batch mapping (one-iteration lag)
 * Because Geneva evaluates a @e fixed population per iteration through the single process consumer, the
 * classically @e sequential simplex moves are mapped onto a batch scheme. The population layout per
 * simplex is
 * \f[
 *   [\,\underbrace{\mathbf{x}_0\,\dots\,\mathbf{x}_n}_{n+1\text{ vertices}}\;|\;
 *      \mathbf{x}_r\;|\;\mathbf{x}_e\;|\;\mathbf{x}_{ic}\;|\;\mathbf{x}_{oc}\,],
 * \f]
 * i.e. \f$ n+1 \f$ vertices plus \f$ 4 \f$ speculative trial slots (block size \f$ n+5 \f$). In every
 * iteration all four candidates are proposed and submitted @e together with the vertices -- of which
 * only those a shrink or a rebuild moved are evaluated again --, and the
 * acceptance rules above are applied in the @e next iteration once their fitnesses are known. This costs
 * a one-iteration evaluation lag (the same approximation style as GConjugateGradientDescent's difference
 * quotients) but lets the method exploit the batch evaluation model and converge to a local
 * optimum without any gradient information. \f$ n_\text{simplices} \f$ such blocks run simultaneously
 * (analogous to the multiple starting points of the gradient descents). A simplex whose vertices were
 * moved by a shrink or a rebuild proposes its next trials only after they are evaluated, one iteration
 * later, so that its trials are always built for its worst vertex.
 *
 * @par Oriented rebuild
 * An optional step (the setting rebuild_threshold) rebuilds every
 * simplex around its best vertex, with the edges oriented down the local descent direction, after the run
 * has stalled for that many iterations. It escapes a degenerate simplex collapse (where the vertices
 * become near-coplanar and progress stops); at a genuine optimum it simply re-converges.
 *
 * @par What counts for the best
 * Everything a run evaluates, the trials in the iteration in which they are evaluated: the archives,
 * the best fitness of an iteration, and with it bestGlobalFitness(), the stall counter and
 * quality_threshold. A trial counts also when it never becomes a vertex (an inside contraction, say,
 * that is better than the reflection the simplex takes), and an iteration counts as stalled when
 * nothing it evaluated improved on the best known. The moves of the simplices do not depend on this;
 * with a rebuild_threshold above 0 the rebuilds do, since they wait for stalled iterations.
 */
class GNelderMead // NOLINT(cppcoreguidelines-special-member-functions)
  : public GOptimizationAlgorithmT<GNelderMead> {
    ///////////////////////////////////////////////////////////////////////
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    // The test-access point: the unit tests pin the order of tied vertices on a hand-set simplex
    friend struct GNelderMeadTestAccess;

public:
    // Identifiers consumed by the GOptimizationAlgorithmT scaffold.
    static constexpr std::string_view class_name = "GNelderMead";
    static constexpr std::string_view oa_algorithm_name = "Nelder-Mead Simplex";
    static constexpr std::string_view oa_mnemonic = "nm";
    /**
     * @brief The personality traits getPersonalityTraits_() hands out: an individual only needs to
     * know its position in the population (its simplex-vertex / trial-slot index).
     */
    using personality_traits_type = GPositionPersonalityTraits;

private:
    /** @brief Single declaration of this class's local data members */
    // The member list is written ONCE, in the static template helper below; the two localMembers_()
    // overloads are trivial forwarders. self_type is deduced as the (const) class type.
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::makeMember("settings_", self.settings_),
            Gem::Common::makeMember("n_fp_parms_", self.n_fp_parms_),
            Gem::Common::makeMember("trials_pending_", self.trials_pending_),
            Gem::Common::makeMember("vertex_births_", self.vertex_births_)
        );
    }

    // serialize(), load_(), compare_(), name_() and clone_() are all generated by the
    // Gem::Common::GReflectiveInterfaceT base (via GOptimizationAlgorithmT) from class_name and
    // localMembers_().
    ///////////////////////////////////////////////////////////////////////

public:
    GNelderMead() = default;
    /**
     * @brief A standard copy constructor.
     * @param cp Another GNelderMead object whose state is copied
     */
    GNelderMead(const GNelderMead &cp) = default;
    ~GNelderMead() override = default;

    /** @brief The settings struct of this algorithm */
    using settings_type = GNelderMeadSettings;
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

protected:
    /***************************************************************************/
    // Virtual or overridden protected functions

private:
    /**
     * @brief A slot without an evaluated individual ends this algorithm early
     * @return true
     */
    [[nodiscard]] bool needsEveryValue_() const override {
        return true;
    }
    /** @brief A value is that of the vertex or trial it submitted @return true */
    [[nodiscard]] bool demandsUnchangedItems_() const override {
        return true;
    }

protected:
    // load_() and compare_() are generated by the Gem::Common::GReflectiveInterfaceT base.

    /** @brief Resets the settings of this population to what was configured when the optimize()-call was issued */
    void resetToOptimizationStart_() override;

    /** @brief Does some preparatory work before the optimization starts */
    void init() override;
    /** @brief Builds the run state of a new run: the population layout and the initial simplices */
    void initRunState_() override;

    /** @brief Applies the Nelder-Mead acceptance rules using the trials of the previous iteration */
    void applyNelderMeadDecision();
    /** @brief Proposes the reflection / expansion / contraction trial points */
    void proposeTrials();

    // name_(), clone_(), getAlgorithmName_(), getAlgorithmMnemonic_()
    // are generated by the GOptimizationAlgorithmT scaffold from the oa_* identifiers above.

    /***************************************************************************/

private:
    /***************************************************************************/
    // Virtual or overridden private functions

    /**
     * @brief The actual business logic to be performed during each iteration.
     */
    Fitness cycleLogic_() override;
    /** @brief Triggers fitness calculation of a number of individuals */
    void evaluatePopulation_() override;

    /**
     * @brief The evaluations of the next iteration, an upper bound: every vertex and trial point
     * (only the changed ones are evaluated -- the trials and the vertices a shrink or a rebuild moved)
     * @return The population size
     */
    [[nodiscard]] std::optional<std::uint64_t> nextIterationEvaluations_() const override {
        return static_cast<std::uint64_t>(this->size());
    }
    /** @brief Determines the sizes of the population and does some error checks */
    void adjustPopulation_() override;
    /** @brief Draws the floating-point parameters of a new start @param start It */
    void drawStart_(Genome::GGenome &start) const override {
        drawFloatingPointStart_(start);
    }
    /** @brief One start individual for each @return Their number and the key that sets it */
    [[nodiscard]] GStartIndividualsUsed startIndividualsUsed_() const override {
        return {.n = settings_.n_simplices, .setting = "n_simplices"};
    }

    /** @brief Builds the initial (non-degenerate) simplices around the seed vertices */
    void buildInitialSimplices();
    /**
     * @brief Places vertex v of simplex s one step beside a point, along coordinate k; a step that
     * the bounds or the rounding take away is replaced by another one
     */
    void placeVertexBeside(
        std::size_t s,
        std::size_t v,
        const std::vector<double> &from,
        std::size_t k,
        double step
    );
    /**
     * @brief Rebuilds every simplex around its best vertex, oriented down the local descent
     *  direction. Used to escape a degenerate collapse once the run has stalled.
     */
    void rebuildSimplices();
    /**
     * @brief Shrinks simplex s by moving every non-best vertex towards the best vertex b.
     */
    void shrinkTowardsBest(std::size_t s, std::size_t b);

    /** @brief The best, the worst and the second-worst vertex of a simplex (indices within it) */
    struct VertexRanks {
        std::size_t best = 0;         ///< The best vertex
        std::size_t worst = 0;        ///< The worst vertex
        std::size_t second_worst = 0; ///< The worst vertex but one
    };
    /**
     * @brief Ranks the vertices of simplex s by their min-only fitness vfit (NaN worst); of vertices
     * of equal fitness the one that took its point later ranks worse (Lagarias et al. 1998), and of
     * equal fitness and age the one with the lower index ranks better.
     */
    [[nodiscard]] VertexRanks rankVertices(std::size_t s, std::span<const double> vfit) const;
    /** @brief Records that vertex v of simplex s took a new point in the current iteration */
    void markVertexBorn(std::size_t s, std::size_t v);

    /**
     * @brief Convenience: population index of vertex v in simplex s.
     */
    std::size_t vertexPos(std::size_t s, std::size_t v) const;
    /**
     * @brief Convenience: population index of trial slot t in simplex s.
     */
    std::size_t trialPos(std::size_t s, std::size_t t) const;
    /**
     * @brief Number of population slots used per simplex.
     */
    std::size_t simplexBlockSize() const;

    /***************************************************************************/
    // Data

    std::size_t n_fp_parms_ = 0; ///< The amount of active floating point values per individual

    /**
     * Per simplex: whether its trial slots hold trial points proposed in the previous iteration
     * from evaluated vertices (gates the decision); empty when no simplex has any
     */
    std::vector<bool> trials_pending_;

    /**
     * Per vertex, simplex by simplex: the iteration in which it took its current point (0 for the
     * initial simplex). It decides ties in rankVertices()
     */
    std::vector<std::uint32_t> vertex_births_;

    settings_type settings_; ///< The settings of this algorithm
};

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
