/**
 * @file GTournamentAlgorithm.cpp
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

// A program's own parent-child algorithm: the new parents of an iteration are the winners of
// tournaments among parents and children. GParentChildAlgorithm brings the population of parents
// and children, the recombination, the adaption of the children by the adaption configuration and
// the evaluation machinery; the algorithm adds its settings, its identity and its selection.

#include <algorithm>
#include <cstddef>
#include <iostream>
#include <memory>
#include <random>
#include <ranges>
#include <string_view>
#include <tuple>
#include <vector>

#include "common/GEnumerate.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GSettings.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GOptimizationAlgorithmT.hpp"
#include "geneva/oa/GParentChildAlgorithm.hpp"
#include "geneva/oa/GParentChildPersonalityTraits.hpp"
#include "weft/GArchivePolymorphic.hpp"

using namespace Gem::Geneva;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace Tournament {

//! [own-parent-child-settings]
/**
 * @brief The settings: those of every parent-child algorithm, the size of a tournament and how
 * slow, missing and failed evaluations are treated
 */
struct GTournamentSettings : OA::GParentChildSettings {
    std::size_t tournament_size = 2; ///< The individuals drawn for one tournament
    /// The population preset: a batch may close without its slowest children, which come later
    Gem::Courtier::GSubmissionPolicy submission = Gem::Courtier::GSubmissionPolicy::population();

    /** @brief The description of the settings @return A tuple of the entries */
    static auto keys() {
        return std::tuple_cat(
            OA::GParentChildSettings::keys(),
            std::make_tuple(
                Gem::Common::setting(
                    "tournament_size",
                    &GTournamentSettings::tournament_size,
                    "The number of individuals drawn for one tournament, at least 1"
                ),
                Gem::Common::settingBlock("submission", &GTournamentSettings::submission)
            )
        );
    }

    /** @brief Refuses settings that do not fit: the base's, an empty tournament, a wrong policy */
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): extends the base's check()
    void check() const {
        OA::GParentChildSettings::check();
        Gem::Common::checkThat(
            tournament_size >= 1,
            "tournament_size is ",
            tournament_size,
            "; it must be at least 1"
        );
        submission.check();
    }

    /** @brief Compares two settings @return Whether they are equal */
    bool operator==(const GTournamentSettings &) const = default;

    /** @brief Serializes the settings, each under its key @param ar The archive */
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int /* version */) {
        Gem::Common::serializeSettings(ar, *this);
    }
};
//! [own-parent-child-settings]

//! [own-parent-child-class]
/** @brief A (mu + lambda) algorithm whose parents are the winners of tournaments */
class GTournamentAlgorithm // NOLINT(cppcoreguidelines-special-member-functions)
  : public OA::GOptimizationAlgorithmT<GTournamentAlgorithm, OA::GParentChildAlgorithm> {
public:
    static constexpr std::string_view class_name = "GTournamentAlgorithm";
    static constexpr std::string_view oa_algorithm_name = "Tournament Algorithm";
    static constexpr std::string_view oa_mnemonic = "tournament";
    using personality_traits_type = OA::GParentChildPersonalityTraits;
    using settings_type = GTournamentSettings;

    [[nodiscard]] settings_type &settings() override {
        return settings_;
    }
    [[nodiscard]] const settings_type &settings() const override {
        return settings_;
    }

private:
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief The members that are copied, compared and serialized */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(Gem::Common::makeMember("settings_", self.settings_));
    }

    /** @brief The population needs a child beside its parents */
    void populationSanityChecks_() const override {
        Gem::Common::checkThat(
            this->size() > this->nParents(),
            "GTournamentAlgorithm: the population size ",
            this->size(),
            " is not above n_parents = ",
            this->nParents()
        );
    }

    /** @brief Evaluates what is due; a failed child may be replaced, an errored parent not */
    void evaluatePopulation_() override {
        auto const [first, last] = this->getEvaluationRange_();
        for(std::size_t i = first; i < last; ++i) {
            population().at(i)->setSubstitutable(i >= this->nParents());
        }
        (void)this->workOnPopulation(first, last);
        this->fixAfterJobSubmission();
    }

    /** @brief Each parent slot takes the winner of a tournament among parents and children */
    void selectBest_() override {
        std::uniform_int_distribution<std::size_t> draw(0, this->size() - 1);
        std::vector<std::unique_ptr<Genome::GGenome>> winners;
        for(std::size_t p = 0; p < this->nParents(); ++p) {
            std::size_t best = draw(this->gr_);
            for(std::size_t t = 1; t < settings_.tournament_size; ++t) {
                std::size_t const other = draw(this->gr_);
                if(GBestFirst{}(population().at(other), population().at(best))) {
                    best = other;
                }
            }
            winners.push_back(population().at(best)->clone());
        }
        for(auto const &[p, winner] : Gem::Common::enumerate(winners)) {
            population().at(p)->load(winner);
        }
        // The parents best first, as the recombination by fitness expects
        std::ranges::stable_sort(
            population().begin(),
            population().begin() + static_cast<std::ptrdiff_t>(this->nParents()),
            GBestFirst{}
        );
        this->markParents();
        population().resize(this->nParents() + this->defaultNChildren());
    }

    GTournamentSettings settings_;
};
//! [own-parent-child-class]

} /* namespace Tournament */

// Checkpoints name the algorithm by its class_name
GEM_REGISTER_ARCHIVABLE(Tournament::GTournamentAlgorithm) // NOLINT

namespace {

/** @brief A parabola in three dimensions with its minimum 0 at the origin */
class GParabola final : public Genome::GGenomeT<GParabola> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GParabola";

    GParabola() {
        Genome::GGenomeBuilder builder;
        builder.add<double>(3, Genome::Bounds{.lower = -5., .upper = 5.}).init(4.);
        this->setGenome(builder.build());
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        double f = 0.;
        for(double const x : this->parameterValues<double>()) {
            f += x * x;
        }
        return {f};
    }
};

} // namespace

int main(int argc, char **argv) {
    return runOptimization(argc, argv, {.optimize = [](GOptimizer &go) {
                               go.push_back(std::make_shared<GParabola>());
                               //! [own-parent-child-use]
                               auto const tournament =
                                   std::make_shared<Tournament::GTournamentAlgorithm>();
                               tournament->settings().population_size = 20;
                               tournament->settings().n_parents = 5;
                               tournament->settings().tournament_size = 3;
                               tournament->settings().max_iterations = 200;
                               go.addAlgorithm(tournament);
                               //! [own-parent-child-use]
                               auto const best = go.optimize().getBestGlobalIndividual<GParabola>();
                               std::cout << "best result: " << best->rawFitness(0) << '\n';
                               return 0;
                           }});
}
