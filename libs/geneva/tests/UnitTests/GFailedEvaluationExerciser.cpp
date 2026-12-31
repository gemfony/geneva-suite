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

/**
 * Standalone exerciser for failed evaluations under the algorithms that need every value, and for
 * the parents of the evolutionary algorithm. An algorithm that cannot go on -- also one of which
 * nothing could be evaluated -- ends early and hands its best on, never the process. Each scenario
 * runs as a subprocess, so that a process that ended all the same is seen, and CTest matches its
 * output and exit status (see the CMakeLists). Usage:
 *
 *   GFailedEvaluationExerciser --algorithm=<nm | cgd | ps | errors | ea-parent | ea-all |
 *                              errors-probe-fails | final-work-fails> --retries=<n>
 *
 * The first evaluation fails once (for ea-parent: the first evaluation of a parent). With
 * max_failed_retries >= 1 it is evaluated again and the run completes; with 0 the algorithm ends
 * early. The evolutionary algorithm has no such setting: its parent may not be replaced, so the
 * algorithm ends early. For ea-all every evaluation fails the same way (one mistake in evaluate()):
 * the consumer reports the message once with the number of items, and the algorithm ends early,
 * naming the message (never the process). errors-probe-fails fails the first probe of the error
 * estimation, which then ends early without an estimate; final-work-fails fails an evaluation that a
 * Nelder-Mead submits in its finalize(), which ends that work, and the run completes. cgd-stop and
 * ea-stop end an iteration by a stop request and resume from the final checkpoint (cgd-resume,
 * ea-resume); nm-stop and ea-stop-child end an evaluation of the second iteration by a stop request,
 * without checkpoints.
 */

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include "common/GCommandLineParser.hpp"
#include "common/GCommonHelperFunctions.hpp" // runExternalCommand (the resumed run)
#include "common/GFatalReport.hpp"
#include "common/GFileExchangeRun.hpp" // exitedWithSuccess()
#include "common/GParserBuilder.hpp"
#include "common/GStopRequest.hpp" // requestStop()
#include "geneva/GFaultInjector.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaption.hpp" // makeAdaptionConfig
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GConjugateGradientDescent.hpp"
#include "geneva/oa/GErrorEstimation.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "geneva/oa/GNelderMead.hpp"
#include "geneva/oa/GParameterScan.hpp"

#include "GOptimizationAlgorithmBaseTestAccess.hpp" // isParent()

using namespace Gem::Geneva;
using namespace Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace Gem::Tests {

/******************************************************************************/
/** A sphere over two doubles in [-5, 5), started at (1, 1); it counts its copies. */
class GFailedEvaluationSphere // NOLINT(cppcoreguidelines-special-member-functions)
  : public GGenomeT<GFailedEvaluationSphere> {
public:
    static constexpr bool genome_only = true;
    static constexpr std::string_view class_name = "GFailedEvaluationSphere";

    GFailedEvaluationSphere() {
        GGenomeBuilder b;
        b.add<double>(2, Genome::Bounds{-5., 5.}).init(1.0);
        this->setGenome(b.build());
    }
    /** @brief A copy, counted @param cp The original */
    GFailedEvaluationSphere(const GFailedEvaluationSphere &cp)
      : GGenomeT<GFailedEvaluationSphere>(cp) {
        copies().fetch_add(1);
    }
    /** @return The copies made in this process */
    static std::atomic<std::size_t> &copies() {
        static std::atomic<std::size_t> n{0};
        return n;
    }

protected:
    /** @brief The sphere @return Its value */
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const v = this->parameterValues<double>();
        return {std::ranges::fold_left(
            v | std::views::transform([](double x) { return x * x; }),
            0.,
            std::plus{}
        )};
    }
};

/******************************************************************************/
/** Fails one evaluation: the first one, or the first of a parent of the evolutionary algorithm. */
class GFailOnce : public GFaultInjector {
public:
    /** @param parents_only Whether only a parent is failed */
    explicit GFailOnce(bool parents_only)
      : parents_only_(parents_only) {
    }
    Fault evaluate(const GGenome &item, Gem::Hap::GRandomBase & /*gr*/) override {
        if(parents_only_ && not isParent(item)) {
            return Fault::NONE;
        }
        return failed_.exchange(true) ? Fault::NONE : Fault::FLAG_ERROR;
    }
    /** @return Whether the failure was injected */
    [[nodiscard]] bool failed() const {
        return failed_.load();
    }

private:
    bool parents_only_;
    std::atomic<bool> failed_{false};
};

/******************************************************************************/
/** Counts the evaluations, and fails the one with the number it was given (1: the first). */
class GFailNth : public GFaultInjector {
public:
    /** @param n The number of the evaluation to fail; 0: none */
    explicit GFailNth(std::size_t n)
      : n_(n) {
    }
    Fault evaluate(const GGenome & /*item*/, Gem::Hap::GRandomBase & /*gr*/) override {
        return ++count_ == n_ ? Fault::FLAG_ERROR : Fault::NONE;
    }
    /** @return How many evaluations it has seen */
    [[nodiscard]] std::size_t count() const {
        return count_.load();
    }

private:
    std::size_t n_;
    std::atomic<std::size_t> count_{0};
};

/******************************************************************************/
/**
 * Requests a stop at the evaluation with the number it was given and fails that one, as an
 * external program that a batch system's warning ends
 */
class GStopAtNth : public GFaultInjector {
public:
    /** @param n The number of the evaluation (1: the first) */
    explicit GStopAtNth(std::size_t n)
      : n_(n) {
    }
    Fault evaluate(const GGenome & /*item*/, Gem::Hap::GRandomBase & /*gr*/) override {
        if(++count_ != n_) {
            return Fault::NONE;
        }
        Gem::Common::requestStop();
        return Fault::FLAG_ERROR;
    }

private:
    std::size_t n_;
    std::atomic<std::size_t> count_{0};
};

/******************************************************************************/
/** Requests a stop at the first evaluation of a parent of the evolutionary algorithm and fails it */
class GStopAtParent : public GFaultInjector {
public:
    Fault evaluate(const GGenome &item, Gem::Hap::GRandomBase & /*gr*/) override {
        if(not isParent(item) || done_.exchange(true)) {
            return Fault::NONE;
        }
        Gem::Common::requestStop();
        return Fault::FLAG_ERROR;
    }

private:
    std::atomic<bool> done_{false};
};

/******************************************************************************/
/** Fails every evaluation the same way, as one mistake in evaluate() does. */
class GFailAlways : public GFaultInjector {
public:
    Fault evaluate(const GGenome & /*item*/, Gem::Hap::GRandomBase & /*gr*/) override {
        return Fault::THROW;
    }
};

} // namespace Gem::Tests

using Gem::Tests::GFailAlways;
using Gem::Tests::GFailedEvaluationSphere;
using Gem::Tests::GFailNth;
using Gem::Tests::GFailOnce;
using Gem::Tests::GStopAtNth;
using Gem::Tests::GStopAtParent;

namespace {
/** @brief Whether an algorithm says that a stop request ended its run @param alg It @return Whether it does */
bool haltedByStop(const Gem::Geneva::OptimizationAlgorithms::GOptimizationAlgorithmBase &alg) {
    namespace OA = Gem::Geneva::OptimizationAlgorithms;
    const auto &halt = alg.lastHalt();
    if(halt and halt->name == "stop_request" and halt->kind == OA::HaltKind::STOPPED and
       halt->action == OA::HaltAction::END_RUN) {
        return true;
    }
    std::cout << "FAIL: the halt is " << (halt ? halt->name : "not set")
              << ", not the stop request\n";
    return false;
}
} // namespace

/******************************************************************************/
/**
 * Builds the algorithm of a scenario, a short run.
 * @param algorithm The scenario's algorithm
 * @param retries The value of max_failed_retries
 * @return The algorithm, holding one individual; empty for an unknown name
 */
std::shared_ptr<OA::GOptimizationAlgorithmBase>
makeAlgorithm(const std::string &algorithm, std::size_t retries) {
    if(algorithm == "nm") {
        auto nm = std::make_shared<OA::GNelderMead>();
        nm->settings().submission.max_failed_retries = retries;
        return nm;
    }
    if(algorithm == "cgd") {
        auto cgd = std::make_shared<OA::GConjugateGradientDescent>();
        cgd->settings().n_starting_points = 1;
        cgd->settings().submission.max_failed_retries = retries;
        return cgd;
    }
    if(algorithm == "errors") {
        auto errors = std::make_shared<OA::GErrorEstimation>();
        errors->settings().submission.max_failed_retries = retries;
        return errors;
    }
    if(algorithm == "ps") {
        auto ps = std::make_shared<OA::GParameterScan>();
        ps->settings().parameter_options = "d(0, -5., 5., 3), d(1, -5., 5., 3)";
        ps->settings().submission.max_failed_retries = retries;
        return ps;
    }
    if(algorithm == "ea-parent" || algorithm == "ea-all") {
        auto ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
        ea->settings().population_size = 8;
        ea->settings().n_parents = 2;
        auto cfg = OA::makeAdaptionConfig(GFailedEvaluationSphere());
        cfg.groupDouble(0).gauss(
            {.sigma = 0.5,
             .sigma_sigma = 0.8,
             .min_sigma = 1e-3,
             .max_sigma = 2.,
             .adaption_probability = 1.}
        );
        ea->setAdaptionConfig(cfg);
        return ea;
    }
    return {};
}

/******************************************************************************/
/**
 * A Nelder-Mead that submits one more evaluation in its finalize(), after its last iteration: a copy
 * of its first vertex
 */
class GFinalWorkNelderMead : public OA::GNelderMead {
protected:
    /** @brief Submits the copy, then the base's clean-up */
    void finalize() override {
        this->evaluateProbes_(0, {population().at(0)->internalFpValues(ActivityMode::ADAPTED)});
        OA::GNelderMead::finalize();
    }
};

/******************************************************************************/
/**
 * With @p probe the first probe of an error estimation fails (its start individual is the first
 * evaluation): it ends early in its one iteration and has no estimate. Without, the evaluation a
 * Nelder-Mead submits in its finalize() fails: that work ends, and the run completes.
 * @param probe Which of the two
 * @return The exit code
 */
int runFinalWork(bool probe) {
    if(probe) {
        const auto errors = std::make_unique<OA::GErrorEstimation>();
        errors->settings().report_interval = 100000;
        errors->settings().emit_termination_reason = false;
        errors->push_back(GFailedEvaluationSphere().clone());
        GFaultInjectorRegistry::set(std::make_unique<GFailNth>(2));
        errors->optimize();
        GFaultInjectorRegistry::clear();
        std::cout
            << (errors->errorEstimate().valid ? "FAIL: an estimate was made\n"
                                              : "the estimate is not made\n");
    }
    else {
        const auto make = [] {
            const auto nm = std::make_shared<GFinalWorkNelderMead>();
            nm->settings().max_iterations = 2;
            nm->settings().max_stall_iterations = 0;
            nm->settings().report_interval = 100000;
            nm->settings().emit_termination_reason = false;
            nm->push_back(GFailedEvaluationSphere().clone());
            return nm;
        };
        // The evaluations of the two iterations: the next one is the one of finalize()
        auto counter = std::make_unique<GFailNth>(0);
        const GFailNth *const watch = counter.get();
        GFaultInjectorRegistry::set(std::move(counter));
        make()->optimize();
        const std::size_t fail_at = watch->count();
        GFaultInjectorRegistry::clear();
        GFaultInjectorRegistry::set(std::make_unique<GFailNth>(fail_at));
        make()->optimize();
        GFaultInjectorRegistry::clear();
    }
    std::cout << "The run completed after one failed evaluation.\n";
    return 0;
}

/******************************************************************************/
/**
 * A CGD that writes a checkpoint every third iteration; a stop request ends an evaluation of its
 * third iteration (2). The iteration is dropped, the final checkpoint holds the state after
 * iteration 1, and a run resumed from it in a process of its own (@p self, the stop request is
 * this process's for good) goes on from there.
 * @param self This program
 * @return The exit code
 */
int runCgdStop(const std::filesystem::path &self) {
    const auto make = [] {
        auto cgd = std::make_shared<OA::GConjugateGradientDescent>();
        cgd->settings().n_starting_points = 1;
        cgd->settings().max_stall_iterations = 0;
        cgd->settings().report_interval = 100000;
        cgd->settings().emit_termination_reason = false;
        cgd->push_back(GFailedEvaluationSphere().clone());
        return cgd;
    };
    // The evaluations of the first two iterations: the next one is the first of the third
    auto counter = std::make_unique<GFailNth>(0);
    const GFailNth *const watch = counter.get();
    GFaultInjectorRegistry::set(std::move(counter));
    const auto dry = make();
    dry->settings().max_iterations = 2;
    dry->optimize();
    const std::size_t stop_at = watch->count() + 1;
    GFaultInjectorRegistry::clear();

    const std::filesystem::path directory = std::filesystem::absolute("cgd-stop-checkpoints");
    std::filesystem::remove_all(directory);
    const auto cgd = make();
    cgd->settings().max_iterations = 8;
    cgd->settings().checkpoint_interval = 3;
    cgd->settings().checkpoint_directory = directory;
    GFaultInjectorRegistry::set(std::make_unique<GStopAtNth>(stop_at));
    cgd->optimize();
    GFaultInjectorRegistry::clear();
    if(not haltedByStop(*cgd)) {
        return 1;
    }
    std::filesystem::path final_checkpoint;
    for(const auto &entry : std::filesystem::directory_iterator(directory)) {
        if(entry.path().filename().string().contains("-final-")) {
            final_checkpoint = entry.path();
        }
    }
    if(final_checkpoint.empty()) {
        std::cout << "FAIL: no final checkpoint after the stop\n";
        return 1;
    }
    std::cout << "the final checkpoint was written\n";
    const auto resumed = Gem::Common::runExternalCommand(
        self,
        {"--algorithm=cgd-resume", "--checkpoint=" + final_checkpoint.string()},
        {}
    );
    std::filesystem::remove_all(directory);
    return Gem::Common::exitedWithSuccess(resumed) ? 0 : 1;
}

/******************************************************************************/
/**
 * An evolutionary algorithm of 8 (2 parents) that writes a checkpoint every third iteration; a stop
 * request ends an evaluation of a child of its third iteration (2). A population algorithm fills
 * the slots the stop left open, completes the iteration and halts: its final checkpoint holds
 * iteration 2, and a run resumed from it in a process of its own (@p self) goes on from there.
 * First it checks that writing checkpoints does not copy the algorithm before every iteration:
 * the copies of the individual made by a run of four iterations with checkpoints and by one
 * without differ by less than a population per iteration.
 * @param self This program
 * @return The exit code
 */
int runEaStop(const std::filesystem::path &self) {
    const std::filesystem::path directory = std::filesystem::absolute("ea-stop-checkpoints");
    const auto make = [&directory](std::uint32_t iterations, std::uint32_t checkpoint_interval) {
        auto ea =
            std::dynamic_pointer_cast<OA::GEvolutionaryAlgorithm>(makeAlgorithm("ea-parent", 0));
        ea->settings().max_iterations = iterations;
        ea->settings().max_stall_iterations = 0;
        ea->settings().report_interval = 100000;
        ea->settings().emit_termination_reason = false;
        ea->settings().checkpoint_interval = checkpoint_interval;
        ea->settings().checkpoint_directory = directory;
        ea->push_back(GFailedEvaluationSphere().clone());
        return ea;
    };
    const auto copies_of_a_run = [&make](std::uint32_t checkpoint_interval) {
        const auto ea = make(4, checkpoint_interval);
        const std::size_t before = GFailedEvaluationSphere::copies().load();
        ea->optimize();
        return GFailedEvaluationSphere::copies().load() - before;
    };
    std::filesystem::remove_all(directory);
    const std::size_t without = copies_of_a_run(0);
    const std::size_t with = copies_of_a_run(1);
    std::cout << "copies of the individual in four iterations: " << without
              << " without checkpoints, " << with << " with\n";
    if(with >= without + (3UZ * 8UZ)) {
        std::cout << "FAIL: the algorithm was copied before its iterations\n";
        return 1;
    }
    std::filesystem::remove_all(directory);

    // The evaluations of the first two iterations: the second after them is a child of the third
    auto counter = std::make_unique<GFailNth>(0);
    const GFailNth *const watch = counter.get();
    GFaultInjectorRegistry::set(std::move(counter));
    make(2, 0)->optimize();
    const std::size_t stop_at = watch->count() + 2;
    GFaultInjectorRegistry::clear();

    const auto ea = make(8, 3);
    GFaultInjectorRegistry::set(std::make_unique<GStopAtNth>(stop_at));
    ea->optimize();
    GFaultInjectorRegistry::clear();
    std::filesystem::path final_checkpoint;
    for(const auto &entry : std::filesystem::directory_iterator(directory)) {
        if(entry.path().filename().string().contains("-final-")) {
            final_checkpoint = entry.path();
        }
    }
    if(final_checkpoint.empty()) {
        std::cout << "FAIL: no final checkpoint after the stop\n";
        return 1;
    }
    std::cout << "the final checkpoint was written\n";
    const auto resumed = Gem::Common::runExternalCommand(
        self,
        {"--algorithm=ea-resume", "--checkpoint=" + final_checkpoint.string()},
        {}
    );
    std::filesystem::remove_all(directory);
    return Gem::Common::exitedWithSuccess(resumed) ? 0 : 1;
}

/******************************************************************************/
/**
 * Resumes an evolutionary algorithm from @p checkpoint, which holds iteration 2, and runs it on to
 * its eighth iteration
 * @param checkpoint The checkpoint
 * @return The exit code
 */
int runEaResume(const std::filesystem::path &checkpoint) {
    OA::GEvolutionaryAlgorithm ea;
    ea.loadCheckpoint(checkpoint);
    const std::uint32_t from = ea.iteration();
    for(const auto &ind : ea) {
        if(not ind->is_processed()) {
            std::cout << "FAIL: the checkpoint holds an individual without a result\n";
            return 1;
        }
    }
    ea.settings().checkpoint_interval = 0;
    ea.settings().max_iterations = 8;
    ea.optimize(from + 1);
    std::cout << "the resumed run went on from iteration " << from << " to " << ea.iteration()
              << '\n';
    if(from != 2 || ea.iteration() <= from + 1) {
        std::cout << "FAIL: the run was not resumed after iteration 2\n";
        return 1;
    }
    std::cout << "the resumed run continued\n";
    return 0;
}

/******************************************************************************/
/**
 * Resumes a CGD from @p checkpoint and runs it on to its eighth iteration
 * @param checkpoint The checkpoint
 * @return The exit code
 */
int runCgdResume(const std::filesystem::path &checkpoint) {
    OA::GConjugateGradientDescent cgd;
    cgd.loadCheckpoint(checkpoint);
    const std::uint32_t from = cgd.iteration();
    cgd.settings().checkpoint_interval = 0;
    cgd.settings().max_iterations = 8;
    cgd.optimize(from + 1);
    std::cout << "the resumed run went on from iteration " << from << " to " << cgd.iteration()
              << '\n';
    if(from != 1 || cgd.iteration() <= from + 1) {
        std::cout << "FAIL: the run was not resumed after iteration 1\n";
        return 1;
    }
    std::cout << "the resumed run continued\n";
    return 0;
}

/**
 * A grid scan of 3 x 3 points in batches of three that writes a checkpoint after every iteration;
 * a stop request ends an evaluation of its second batch. The batch is dropped (a halt never turns
 * open points into gaps), the final checkpoint holds the state after the first batch, and a run
 * resumed from it in a process of its own evaluates the six points that remain.
 * @param self This program
 * @return The exit code
 */
int runPsStop(const std::filesystem::path &self) {
    const std::filesystem::path directory = std::filesystem::absolute("ps-stop-checkpoints");
    std::filesystem::remove_all(directory);
    OA::GParameterScan ps;
    ps.settings().parameter_options = "d(0, -1., 1., 3), d(1, -1., 1., 3)";
    ps.settings().scan_mode = OA::ScanMode::GRID;
    ps.settings().population_size = 3;
    ps.settings().max_stall_iterations = 0;
    ps.settings().report_interval = 100000;
    ps.settings().emit_termination_reason = false;
    ps.settings().checkpoint_interval = 1;
    ps.settings().checkpoint_directory = directory;
    ps.push_back(GFailedEvaluationSphere().clone());
    GFaultInjectorRegistry::set(std::make_unique<GStopAtNth>(5));
    ps.optimize();
    GFaultInjectorRegistry::clear();
    std::filesystem::path final_checkpoint;
    for(const auto &entry : std::filesystem::directory_iterator(directory)) {
        if(entry.path().filename().string().contains("-final-")) {
            final_checkpoint = entry.path();
        }
    }
    if(final_checkpoint.empty()) {
        std::cout << "FAIL: no final checkpoint after the stop\n";
        return 1;
    }
    const auto resumed = Gem::Common::runExternalCommand(
        self,
        {"--algorithm=ps-resume", "--checkpoint=" + final_checkpoint.string()},
        {}
    );
    std::filesystem::remove_all(directory);
    return Gem::Common::exitedWithSuccess(resumed) ? 0 : 1;
}

/**
 * Resumes the scan of runPsStop() from @p checkpoint and counts its evaluations
 * @param checkpoint The checkpoint
 * @return The exit code
 */
int runPsResume(const std::filesystem::path &checkpoint) {
    OA::GParameterScan ps;
    ps.loadCheckpoint(checkpoint);
    ps.settings().checkpoint_interval = 0;
    auto counter = std::make_unique<GFailNth>(0);
    const GFailNth *const watch = counter.get();
    GFaultInjectorRegistry::set(std::move(counter));
    ps.optimize(ps.iteration() + 1);
    const std::size_t evaluated = watch->count();
    GFaultInjectorRegistry::clear();
    std::cout << "the resumed scan evaluated " << evaluated << " points\n";
    if(evaluated != 6) {
        std::cout << "FAIL: the resumed scan did not evaluate the six points that remain\n";
        return 1;
    }
    return 0;
}

/******************************************************************************/
/**
 * An evolutionary algorithm whose first parent's evaluation is ended by a stop request (it fails,
 * as an external program that the stop ends): a halt, not an early end, and with on_unresolved
 * END_RUN not the end of the run
 * @return The exit code
 */
int runEaStopParent() {
    const auto ea =
        std::dynamic_pointer_cast<OA::GEvolutionaryAlgorithm>(makeAlgorithm("ea-parent", 0));
    ea->settings().max_iterations = 4;
    ea->settings().max_stall_iterations = 0;
    ea->settings().report_interval = 100000;
    ea->settings().emit_termination_reason = false;
    ea->settings().on_unresolved = OA::HaltAction::END_RUN;
    ea->push_back(GFailedEvaluationSphere().clone());
    GFaultInjectorRegistry::set(std::make_unique<GStopAtParent>());
    ea->optimize();
    GFaultInjectorRegistry::clear();
    if(ea->earlyEnd()) {
        std::cout << "FAIL: the halt was recorded as an early end\n";
        return 1;
    }
    std::cout << "the run halted without an early end\n";
    return 0;
}

/******************************************************************************/
/**
 * The number of evaluations of the first iteration of @p make's algorithm, counted in a run of one
 * iteration
 * @param make Builds the algorithm
 * @return The count
 */
std::size_t firstIterationEvaluations(
    const std::function<std::shared_ptr<OA::GOptimizationAlgorithmBase>()> &make
) {
    auto counter = std::make_unique<GFailNth>(0);
    const GFailNth *const watch = counter.get();
    GFaultInjectorRegistry::set(std::move(counter));
    const auto dry = make();
    dry->settings().max_iterations = 1;
    dry->optimize();
    const std::size_t n = watch->count();
    GFaultInjectorRegistry::clear();
    return n;
}

/******************************************************************************/
/**
 * A stop request that ends an evaluation of the second iteration, without checkpoints. With @p nm a
 * Nelder-Mead, whose first evaluation of its second iteration the stop ends: it halts with what was
 * evaluated. Otherwise an evolutionary algorithm of 2 (1 parent) whose one child of its second
 * iteration the stop ends: nothing of the submission came back, so the parent's copy fills the
 * child's slot, and the run halts after the iteration. Neither is an early end.
 * @param nm Which of the two
 * @return The exit code
 */
int runLoneStop(bool nm) {
    const auto make = [nm] -> std::shared_ptr<OA::GOptimizationAlgorithmBase> {
        std::shared_ptr<OA::GOptimizationAlgorithmBase> alg;
        if(nm) {
            alg = std::make_shared<OA::GNelderMead>();
        }
        else {
            const auto ea = std::dynamic_pointer_cast<OA::GEvolutionaryAlgorithm>(
                makeAlgorithm("ea-parent", 0)
            );
            ea->settings().population_size = 2;
            ea->settings().n_parents = 1;
            alg = ea;
        }
        alg->settings().max_iterations = 4;
        alg->settings().max_stall_iterations = 0;
        alg->settings().report_interval = 100000;
        alg->settings().emit_termination_reason = false;
        alg->push_back(GFailedEvaluationSphere().clone());
        return alg;
    };
    const std::size_t stop_at = firstIterationEvaluations(make) + 1;
    const auto alg = make();
    GFaultInjectorRegistry::set(std::make_unique<GStopAtNth>(stop_at));
    alg->optimize();
    GFaultInjectorRegistry::clear();
    if(alg->earlyEnd()) {
        std::cout << "FAIL: the halt was recorded as an early end\n";
        return 1;
    }
    for(const auto &ind : *alg) {
        if(not ind->is_processed()) {
            std::cout << "FAIL: the run ends with an individual without a result\n";
            return 1;
        }
    }
    if(not nm && (alg->size() != 2 || (*alg->begin())->parameterValues<double>() !=
                                          (*(alg->begin() + 1))->parameterValues<double>())) {
        std::cout << "FAIL: the child's slot does not hold the parent's copy (" << alg->size()
                  << " individuals)\n";
        return 1;
    }
    std::cout << "the run halted without an early end\n";
    return 0;
}

/******************************************************************************/
/**
 * A chain of a CGD whose first evaluation fails (it ends early and hands its best on) and an
 * evolutionary algorithm: GOptimizer records the early end in its result and names it in its final
 * report
 * @return The exit code
 */
int runChain() {
    GOptimizer go;
    const auto cgd =
        std::dynamic_pointer_cast<OA::GConjugateGradientDescent>(makeAlgorithm("cgd", 0));
    const auto ea =
        std::dynamic_pointer_cast<OA::GEvolutionaryAlgorithm>(makeAlgorithm("ea-parent", 0));
    for(const auto &alg :
        {std::static_pointer_cast<OA::GOptimizationAlgorithmBase>(cgd),
         std::static_pointer_cast<OA::GOptimizationAlgorithmBase>(ea)}) {
        alg->settings().max_iterations = 2;
        alg->settings().max_stall_iterations = 0;
        alg->settings().report_interval = 100000;
        alg->settings().emit_termination_reason = false;
        go.addAlgorithm(alg);
    }
    go.push_back(std::make_unique<GFailedEvaluationSphere>());
    GFaultInjectorRegistry::set(std::make_unique<GFailNth>(1));
    go.optimize();
    GFaultInjectorRegistry::clear();
    const auto &ends = go.earlyEnds();
    if(ends.size() != 1 || ends.front().algorithm != "cgd" || ends.front().position != 0) {
        std::cout << "FAIL: the early end of the CGD is not recorded\n";
        return 1;
    }
    std::cout << "the result records the early end of " << ends.front().algorithm << '\n';
    return 0;
}

/******************************************************************************/
/**
 * A chain of two evolutionary algorithms whose first one a stop request ends in its second
 * iteration: the request ends the run in order, the second algorithm does not run, and the run has
 * the best of the first
 * @return The exit code
 */
int runChainStop() {
    GOptimizer go;
    for(int i = 0; i < 2; ++i) {
        auto const alg = makeAlgorithm("ea-parent", 0);
        alg->settings().max_iterations = 4;
        alg->settings().max_stall_iterations = 0;
        alg->settings().report_interval = 100000;
        alg->settings().emit_termination_reason = false;
        go.addAlgorithm(alg);
    }
    go.push_back(std::make_unique<GFailedEvaluationSphere>());
    auto const n_population = go.getRegisteredAlgorithms().front()->configuredPopulationSize();
    GFaultInjectorRegistry::set(std::make_unique<GStopAtNth>(n_population + 1));
    go.optimize();
    GFaultInjectorRegistry::clear();
    auto const algorithms = go.getRegisteredAlgorithms();
    if(not haltedByStop(*algorithms.front()) or algorithms.back()->lastHalt() or
       algorithms.back()->nEvaluations() != 0) {
        std::cout << "FAIL: the stop request did not end the chain behind the first algorithm\n";
        return 1;
    }
    if(go.lastHalt().value_or(OA::Halt{}).name != "stop_request" or
       not go.getBestGlobalIndividual<GFailedEvaluationSphere>()->is_processed()) {
        std::cout << "FAIL: the run has no halt or no result of the algorithm that ran\n";
        return 1;
    }
    std::cout << "the stop request ended the run with its result\n";
    return 0;
}

/******************************************************************************/
/**
 * Runs a scenario that has a function of its own
 * @param algorithm The scenario @param checkpoint The checkpoint of a resume @param self This program
 * @return Its exit code; nothing if the scenario has no function of its own
 */
std::optional<int> runOwnScenario(
    const std::string &algorithm,
    const std::string &checkpoint,
    const std::filesystem::path &self
) {
    if(algorithm == "cgd-stop") {
        return runCgdStop(self);
    }
    if(algorithm == "cgd-resume") {
        return runCgdResume(checkpoint);
    }
    if(algorithm == "ea-stop") {
        return runEaStop(self);
    }
    if(algorithm == "chain-stop") {
        return runChainStop();
    }
    if(algorithm == "chain") {
        return runChain();
    }
    if(algorithm == "ps-stop") {
        return runPsStop(self);
    }
    if(algorithm == "ps-resume") {
        return runPsResume(checkpoint);
    }
    if(algorithm == "ea-stop-parent") {
        return runEaStopParent();
    }
    if(algorithm == "nm-stop" || algorithm == "ea-stop-child") {
        return runLoneStop(algorithm == "nm-stop");
    }
    if(algorithm == "ea-resume") {
        return runEaResume(checkpoint);
    }
    if(algorithm == "errors-probe-fails" || algorithm == "final-work-fails") {
        return runFinalWork(algorithm == "errors-probe-fails");
    }
    return std::nullopt;
}

int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    std::string algorithm;
    std::size_t retries = 0;
    std::string checkpoint;
    Gem::Common::GParserBuilder gpb;
    gpb.registerCLParameter(
        "checkpoint",
        checkpoint,
        std::string(""),
        "cgd-resume, ea-resume: the checkpoint"
    );
    gpb.registerCLParameter(
        "algorithm",
        algorithm,
        std::string(""),
        "the algorithm to run: nm | cgd | ps | errors | ea-parent | ea-all"
    );
    gpb.registerCLParameter(
        "retries",
        retries,
        static_cast<std::size_t>(0),
        "max_failed_retries of nm, cgd, ps and errors"
    );
    if(gpb.parseCommandLine(argc, argv) == Gem::Common::GCL_HELP_REQUESTED) {
        return 0;
    }
    if(const auto own = runOwnScenario(algorithm, checkpoint, std::filesystem::absolute(argv[0]))) {
        return *own;
    }

    auto const algo = makeAlgorithm(algorithm, retries);
    if(not algo) {
        std::cerr
            << "Unknown or missing --algorithm (nm | cgd | ps | errors | ea-parent | ea-all)\n";
        return 2;
    }
    algo->settings().max_iterations = 2;
    algo->settings().max_stall_iterations = 0;
    algo->settings().report_interval = 100000;
    algo->settings().emit_termination_reason = false;
    algo->push_back(GFailedEvaluationSphere().clone());
    if(algorithm == "ea-parent") {
        algo->push_back(GFailedEvaluationSphere().clone()); // both parents are given ones
    }

    if(algorithm == "ea-all") {
        GFaultInjectorRegistry::set(std::make_unique<GFailAlways>());
        algo->optimize(); // nothing could be evaluated: the algorithm ends early, not the process
        GFaultInjectorRegistry::clear();
        std::cout << "The run returned without a result.\n";
        return 0;
    }
    auto injector = std::make_unique<GFailOnce>(algorithm == "ea-parent");
    const GFailOnce *const watch = injector.get();
    GFaultInjectorRegistry::set(std::move(injector));
    algo->optimize();
    const bool failed = watch->failed(); // read before clearing: the registry owns the injector
    GFaultInjectorRegistry::clear();

    std::cout << "The run completed" << (failed ? " after one failed evaluation" : "") << ".\n";
    return 0;
}
