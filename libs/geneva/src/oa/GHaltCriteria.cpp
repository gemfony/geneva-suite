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

#include "geneva/oa/GHaltCriteria.hpp"

#include <chrono>
#include <cmath>
#include <format>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "common/GChecks.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/** @brief The constructor (see the header) */
GIterationCriterion::GIterationCriterion(
    std::uint32_t iterations,
    HaltScope scope,
    HaltAction action
)
  : GActionCriterionT(
        action,
        scope == HaltScope::RUN ? "max_run_iterations" : "max_iterations",
        HaltKind::LIMIT
    )
  , iterations_(iterations)
  , scope_(scope) { /* nothing */
}

/******************************************************************************/
/** @brief Reached once enough iterations have run @param now The run @return The halt */
std::optional<Halt> GIterationCriterion::check_(HaltContext const &now) {
    bool const of_run = scope_ == HaltScope::RUN;
    if(iterations_ == 0 or
       (of_run ? now.run.iterations : now.algorithm.iteration()) < iterations_) {
        return std::nullopt;
    }
    return this->endWithAction(
        std::format(
            "the limit of {} iteration(s){} is reached",
            iterations_,
            of_run ? " of the whole run" : ""
        )
    );
}

/******************************************************************************/
/** @brief The constructor (see the header) */
GEvaluationCriterion::GEvaluationCriterion(
    std::uint64_t evaluations,
    HaltScope scope,
    HaltAction action
)
  : GActionCriterionT(
        action,
        scope == HaltScope::RUN ? "max_run_evaluations" : "max_evaluations",
        HaltKind::LIMIT
    )
  , evaluations_(evaluations)
  , scope_(scope) { /* nothing */
}

/******************************************************************************/
/** @brief Reached once the next iteration no longer fits @param now The run @return The halt */
std::optional<Halt> GEvaluationCriterion::check_(HaltContext const &now) {
    bool const of_run = scope_ == HaltScope::RUN;
    std::uint64_t const used = of_run ? now.run.evaluations : now.algorithm.nEvaluations();
    std::uint64_t const next = now.next_evaluations.value_or(1);
    // The minima of the run (min_iterations, min_duration) may have carried it past the limit
    if(evaluations_ == 0 or (used <= evaluations_ and next <= evaluations_ - used)) {
        return std::nullopt;
    }
    return this->endWithAction(
        std::format(
            "{} would exceed the limit of {} evaluations{} ({} used)",
            now.next_evaluations ? std::format("the next iteration's {} evaluations", next)
                                 : "another iteration",
            evaluations_,
            of_run ? " of the whole run" : "",
            used
        )
    );
}

/******************************************************************************/
/** @brief The constructor (see the header) */
GDurationCriterion::GDurationCriterion(
    std::chrono::duration<double> duration,
    HaltScope scope,
    HaltAction action
)
  : GActionCriterionT(
        action,
        scope == HaltScope::RUN ? "max_run_duration" : "max_duration",
        HaltKind::LIMIT
    )
  , duration_(duration)
  , scope_(scope) {
    Gem::Common::checkThat(
        duration_.count() >= 0.,
        "The limit of a duration criterion is ",
        duration_.count(),
        " s; it must not be negative (0: off)"
    );
}

/******************************************************************************/
/** @brief Reached once the time has passed @param now The run @return The halt */
std::optional<Halt> GDurationCriterion::check_(HaltContext const &now) {
    bool const of_run = scope_ == HaltScope::RUN;
    if(duration_.count() == 0. or (of_run ? now.run.elapsed : now.elapsed) < duration_) {
        return std::nullopt;
    }
    return this->endWithAction(
        std::format(
            "the time limit of {:g} s{} has passed",
            duration_.count(),
            of_run ? " of the whole run" : ""
        )
    );
}

/******************************************************************************/
/** @brief The constructor (see the header) */
GStallCriterion::GStallCriterion(std::uint32_t iterations, HaltAction action)
  : GActionCriterionT(action, "max_stall_iterations", HaltKind::STANDSTILL)
  , iterations_(iterations) { /* nothing */
}

/******************************************************************************/
/**
 * @brief Reached once the algorithm has stalled often enough
 * @param now The run
 * @return The halt
 */
std::optional<Halt> GStallCriterion::check_(HaltContext const &now) {
    auto const stalls = now.algorithm.stallCounter();
    if(iterations_ == 0 or stalls < iterations_) {
        return std::nullopt;
    }
    return this->endWithAction(std::format("nothing better was found for {} iteration(s)", stalls));
}

/******************************************************************************/
/** @brief The constructor (see the header) */
GQualityCriterion::GQualityCriterion(double threshold, HaltScope scope, HaltAction action)
  : GActionCriterionT(action, "quality_threshold", HaltKind::GOAL_REACHED)
  , threshold_(threshold)
  , scope_(scope) {
    Gem::Common::checkThat(
        not std::isnan(threshold_),
        "The threshold of a quality criterion is NaN"
    );
}

/******************************************************************************/
/** @brief Reached once the best is good enough @param now The run @return The halt */
std::optional<Halt> GQualityCriterion::check_(HaltContext const &now) {
    double const best =
        (scope_ == HaltScope::RUN ? now.run.best : now.algorithm.bestGlobalFitness()).raw;
    // All individuals of a run have the same MaxMode
    if(now.algorithm.empty() or
       not isBetterOrEqual(best, threshold_, (*now.algorithm.begin())->settings().max_mode)) {
        return std::nullopt;
    }
    return this->endWithAction(
        std::format("the best value {:g} has reached the threshold {:g}", best, threshold_)
    );
}

/******************************************************************************/
namespace {
/**
 * @brief Refuses a combination without parts, or with an empty one
 * @param what Its function
 * @param parts The parts
 */
void checkParts(
    std::string const &what,
    std::vector<std::shared_ptr<GHaltCriterion>> const &parts
) {
    Gem::Common::checkThat(not parts.empty(), what, "() needs at least one halt criterion");
    for(auto const &part : parts) {
        Gem::Common::checkThat(part != nullptr, what, "() was given an empty halt criterion");
    }
}

/**
 * @brief The kind of the first part. It asks checkParts() as combinedName() does, since the order
 * in which the arguments of a constructor are evaluated is not specified
 * @param what The function of the combination @param parts The parts @return The kind
 */
HaltKind
firstKind(std::string const &what, std::vector<std::shared_ptr<GHaltCriterion>> const &parts) {
    checkParts(what, parts);
    return parts.front()->kind();
}

/**
 * @brief The name of a combination, e.g. "all_of(max_iterations, tol_x)"; refuses one without parts
 * @param what What it does with the parts @param parts The parts @return The name
 */
std::string
combinedName(std::string const &what, std::vector<std::shared_ptr<GHaltCriterion>> const &parts) {
    checkParts(what, parts);
    std::string names;
    for(auto const &part : parts) {
        names += names.empty() ? "" : ", ";
        names += part->name();
    }
    return std::format("{}({})", what, names);
}

/**
 * @brief The halts of the parts that are reached; each is asked
 * @param parts They
 * @param now The run
 * @return They
 */
std::vector<Halt>
haltsOf(std::vector<std::shared_ptr<GHaltCriterion>> const &parts, HaltContext const &now) {
    std::vector<Halt> halts;
    for(auto const &part : parts) {
        if(auto halt = part->check(now)) {
            halts.push_back(std::move(*halt));
        }
    }
    return halts;
}

/** @brief The reasons of halts in one text @param halts They @return The text */
std::string joinedReasons(std::vector<Halt> const &halts) {
    return halts | std::views::transform(&Halt::reason) |
           std::views::join_with(std::string(", and ")) | std::ranges::to<std::string>();
}

/** The criterion of allOf() */
class GAllOfCriterion final : public GActionCriterionT<GAllOfCriterion> {
public:
    /** @brief The constructor @param parts The parts @param action What ends */
    GAllOfCriterion(std::vector<std::shared_ptr<GHaltCriterion>> parts, HaltAction action)
      : GActionCriterionT(
            action,
            combinedName("all_of", parts),
            firstKind("all_of", parts),
            std::move(parts)
        ) { /* nothing */
    }

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;
};

/** The criterion of anyOf() */
class GAnyOfCriterion final : public GActionCriterionT<GAnyOfCriterion> {
public:
    /** @brief The constructor @param parts The parts @param action What ends */
    GAnyOfCriterion(std::vector<std::shared_ptr<GHaltCriterion>> parts, HaltAction action)
      : GActionCriterionT(
            action,
            combinedName("any_of", parts),
            firstKind("any_of", parts),
            std::move(parts)
        ) { /* nothing */
    }

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;
};

/** The criterion of notReached() */
class GNotReachedCriterion final : public GActionCriterionT<GNotReachedCriterion> {
public:
    /** @brief The constructor @param part The part */
    explicit GNotReachedCriterion(std::shared_ptr<GHaltCriterion> const &part)
      : GActionCriterionT(
            HaltAction::END_ALGORITHM,
            combinedName("not", {part}),
            HaltKind::LIMIT,
            std::vector{part}
        ) { /* nothing */
    }

private:
    [[nodiscard]] std::optional<Halt> check_(HaltContext const &now) override;
};

/******************************************************************************/
/**
 * @brief Asks every part; reached if all are
 * @param now The run
 * @return The halt, of the kind of the first
 */
std::optional<Halt> GAllOfCriterion::check_(HaltContext const &now) {
    auto const halts = haltsOf(this->parts(), now);
    if(halts.size() < this->parts().size()) {
        return std::nullopt;
    }
    this->setKind(halts.front().kind);
    return this->endWithAction(joinedReasons(halts));
}

/**
 * @brief Asks every part; reached if one is. A standstill does not hide another end that is reached with
 * it, since a restart may follow a standstill alone
 * @param now The run
 * @return The halt, of the kind of the first part that is reached and states no standstill, if there is one
 */
std::optional<Halt> GAnyOfCriterion::check_(HaltContext const &now) {
    auto const halts = haltsOf(this->parts(), now);
    if(halts.empty()) {
        return std::nullopt;
    }
    auto const other = std::ranges::find_if(halts, [](Halt const &halt) {
        return halt.kind != HaltKind::STANDSTILL;
    });
    this->setKind(other == halts.end() ? HaltKind::STANDSTILL : other->kind);
    return this->endWithAction(joinedReasons(halts));
}

/** @brief Asks the part; reached if that is not @param now The run @return The halt */
std::optional<Halt> GNotReachedCriterion::check_(HaltContext const &now) {
    auto const &part = this->parts().front();
    if(part->check(now)) {
        return std::nullopt;
    }
    return this->endWithAction(part->name() + " is not reached");
}
} /* namespace */

/******************************************************************************/
/** @brief All parts are reached (see the header) */
std::shared_ptr<GHaltCriterion>
allOf(std::vector<std::shared_ptr<GHaltCriterion>> parts, HaltAction action) {
    return std::make_shared<GAllOfCriterion>(std::move(parts), action);
}

/** @brief At least one part is reached (see the header) */
std::shared_ptr<GHaltCriterion>
anyOf(std::vector<std::shared_ptr<GHaltCriterion>> parts, HaltAction action) {
    return std::make_shared<GAnyOfCriterion>(std::move(parts), action);
}

/** @brief The part is not reached (see the header) */
std::shared_ptr<GHaltCriterion> notReached(std::shared_ptr<GHaltCriterion> const &part) {
    return std::make_shared<GNotReachedCriterion>(part);
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
