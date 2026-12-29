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

// Standard headers
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// Geneva headers
#include "common/GChecks.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "common/GProviderT.hpp"
#include "common/GScopeExitT.hpp"
#include "common/GSettings.hpp"
#include "common/GStopwatch.hpp"              // GStopwatch, the time of a batch
#include "common/concurrency/GThreadPool.hpp" // the one evaluation thread
#include "courtier/GBaseConsumerT.hpp"
#include "courtier/GCourtierEnums.hpp" // ProcessingStatus, BATCH_CONSUMER_CONFIG_FILE, CUDA_BACKEND_NAME
#include "courtier/batch/GBatchConsumerConfig.hpp"
#include "courtier/batch/GEvaluationBackendIT.hpp"
#include "courtier/batch/GEvaluationMarshallerIT.hpp"

namespace Gem::Courtier::Batch {

/******************************************************************************/
/**
 * @brief The batch consumer: evaluates the whole batch of a round at once, through an evaluation
 * backend (a GPU, an external program, a user's own machinery). It moves flat buffers between the
 * problem's marshaller (GEvaluationMarshallerIT: pack, unpack) and the backend
 * (GEvaluationBackendIT: evaluate), and owns neither the problem nor the evaluation.
 *
 * It is an ordinary courtier local consumer (it derives from GBaseConsumerT like every other
 * consumer), so it plugs into the span+policy submission path unchanged, and it is selected like
 * every other consumer (`--consumer batch`): a program contributes its marshaller into the
 * marshaller store of its item type (registerMarshaller(), or a module) and courtier's launcher
 * builds this consumer around it; a program without a launcher can construct it directly and
 * register it in GConsumerRegistry. Which backend evaluates is the key "backend" of its
 * configuration file (GBatchConsumerConfig), a name in the backend registry
 * (backendProviderStore()); each backend reads its own configuration file.
 *
 * Several submitters may submit to the one process consumer at the same time (the fan-in case, a
 * user such as Geneva's meta-optimization). Every submitter may call in; one thread evaluates. A
 * batch is queued to that evaluation thread and its submitter waits for it, so batches reach the
 * backend one after another, in the order they were submitted, and always from the same thread --
 * whatever a backend's rules about threads are (a CUDA context, for one). The buffers and the
 * backend are touched by the evaluation thread only and need no lock. A batch submitted from the
 * evaluation thread itself (by a pre- or post-processor of an item) is refused with a GException, as
 * the thread pool consumer refuses it: it would wait for the batch that waits for it.
 *
 * A batch is evaluated as: the due slots are selected; every item must have the same dimension
 * and number of results (a batch that mixes them is refused); pack(); the problem constants (once
 * if they are static); the backend's evaluate(), timed as one window that every item reports as
 * its processing time, and called once more if it throws; unpack(), where an item the backend
 * wrote a failure for fails alone. A batch that cannot be evaluated -- its backend cannot be made,
 * its items do not fit together, or the backend's call fails twice -- fails each of its items with
 * the reason, as the program backend fails an item: the consumer never throws to its submitter,
 * whose policy decides about the items.
 *
 * @tparam processable_type The work-item type
 * @tparam scalar_type The element of the parameters and the results (float or double)
 */
template <typename processable_type, typename scalar_type>
class GBatchConsumerT final : public Gem::Courtier::GBaseConsumerT<processable_type> {
    static_assert(
        std::is_same_v<scalar_type, float> || std::is_same_v<scalar_type, double>,
        "GBatchConsumerT supports only float or double scalars."
    );

public:
    using item_ptr = Gem::Courtier::GBaseConsumerT<processable_type>::item_ptr;
    using marshaller_type = GEvaluationMarshallerIT<processable_type, scalar_type>;
    using backend_type = GEvaluationBackendIT<scalar_type>;

    /**
     * @brief Builds the consumer around the problem's @p marshaller and the backend the key
     * "backend" of @p config_file names. The backend is made and initialized on the first batch,
     * on the evaluation thread, so construction is cheap and a backend's errors surface at run
     * time; a name the backend registry does not hold is refused here, when the run starts.
     *
     * @param marshaller The problem's pack/unpack helper (ownership taken by move)
     * @param config_file The consumer's configuration file
     * @throws GException if the backend registry holds no backend of that name for scalar_type
     */
    explicit GBatchConsumerT(
        std::unique_ptr<marshaller_type> marshaller,
        const std::filesystem::path &config_file =
            std::filesystem::path(Gem::Courtier::BATCH_CONSUMER_CONFIG_FILE)
    )
      : marshaller_(std::move(marshaller))
      , backend_provider_(
            registeredBackend_(Gem::Common::readSettings<GBatchConsumerConfig>(config_file).backend)
        ) { /* nothing */
    }

    /**
     * @brief Builds the consumer around a backend the caller supplies, instead of one from the
     * registry (for a test, or a backend that needs arguments of its own). The consumer
     * initializes it with the marshaller on the first batch, as a registered one.
     *
     * @param marshaller The problem's pack/unpack helper (ownership taken by move)
     * @param backend The backend (ownership taken by move)
     */
    GBatchConsumerT(
        std::unique_ptr<marshaller_type> marshaller,
        std::unique_ptr<backend_type> backend
    )
      : marshaller_(std::move(marshaller))
      , supplied_backend_(std::move(backend)) { /* nothing */
    }

    /** @brief The destructor. */
    ~GBatchConsumerT() override = default;

    GBatchConsumerT(const GBatchConsumerT &) = delete;
    GBatchConsumerT &operator=(const GBatchConsumerT &) = delete;

    /**
     * @brief The backend in use (after the first batch), e.g. "cuda".
     * @return The backend's name, or "(uninitialised)" before its initialization succeeded
     */
    [[nodiscard]] std::string activeBackendName() const {
        evaluation_thread_.refuseFromOwnWorker("activeBackendName()");
        // Asked on the evaluation thread, like everything that reads the backend.
        return evaluation_thread_
            .async_schedule([this] {
                return backend_ ? backend_->name() : std::string("(uninitialised)");
            })
            .get();
    }

protected:
    /***************************************************************************/
    /**
     * @brief Queues the round's batch to the evaluation thread and waits until it has been
     * evaluated. Safe to call from several threads at once. A batch that cannot be evaluated
     * comes back with its due items failed (evaluateOrFail_()).
     *
     * @param items The whole round's batch of work items, evaluated in place
     * @param policy The submitter's policy: a batch whose wait end is reached, also while it waits
     *        for its turn, is not begun
     * @param reports Receives the time of the round for every slot it evaluated: the batch is
     *        evaluated at once
     * @throws GException on the evaluation thread (see the class comment)
     */
    void dispatch_(
        std::span<item_ptr> items,
        const Gem::Courtier::GSubmissionPolicy &policy,
        std::span<Gem::Courtier::GSlotReport> reports
    ) override {
        evaluation_thread_.refuseFromOwnWorker("processBatch() of the batch consumer");
        if(items.empty() || policy.wait_end.reached()) {
            return; // a batch whose wait has ended is not begun: its slots stay outstanding
        }
        std::vector<bool> due(items.size());
        for(std::size_t i = 0; i < items.size(); ++i) {
            due[i] = items[i] &&
                     items[i]->processingStatus() == Gem::Courtier::ProcessingStatus::DO_PROCESS;
        }
        this->sayTimeFieldsHaveNoEffect_("batch");
        const Gem::Common::GStopwatch round;
        // The wait may end while the batch waits for its turn behind another submitter's
        auto evaluated = evaluation_thread_.async_schedule([this, items, &policy] {
            if(policy.wait_end.reached()) {
                return false;
            }
            this->evaluateBatch_(items);
            return true;
        });
        // A batch that runs long says so, at a growing interval
        auto intervals = this->lineIntervals_();
        while(evaluated.wait_for(intervals.next()) != std::future_status::ready) {
            this->sayStillRunning_(
                "batch",
                items.size(),
                static_cast<std::size_t>(std::ranges::count(due, true)),
                round.elapsed()
            );
        }
        if(not evaluated.get()) {
            return; // not begun
        }
        const std::chrono::duration<double> took(round.elapsedSeconds());
        for(std::size_t i = 0; i < items.size(); ++i) {
            if(due[i]) {
                reports[i].duration = took;
            }
        }
    }

private:
    /***************************************************************************/
    /**
     * @brief The backend registered under @p name for scalar_type, or a refusal that names the
     * registered ones
     * @param name The name the configuration gives
     * @return The backend's provider (never null)
     * @throws GException if there is none
     */
    static std::shared_ptr<Gem::Common::GProviderT<backend_type>>
    registeredBackend_(const std::string &name) {
        std::shared_ptr<Gem::Common::GProviderT<backend_type>> provider;
        if(backendProviderStore<scalar_type>()->get(name, provider) && provider) {
            return provider;
        }
        using other_scalar = std::conditional_t<std::is_same_v<scalar_type, float>, double, float>;
        const char *scalar_name = std::is_same_v<scalar_type, float> ? "float" : "double";
        Gem::Common::GErrorStreamer refusal;
        refusal << "The batch consumer's backend '" << name << "' is not registered for "
                << scalar_name << " values";
        if(backendProviderStore<other_scalar>()->contains(name)) {
            refusal << ": the backend has no " << scalar_name << " form";
        }
        else if(name == Gem::Courtier::CUDA_BACKEND_NAME) {
            refusal << ": this build has no CUDA backend (it was configured without CUDA)";
        }
        const std::string registered = backendProviderStore<scalar_type>()->getKeyDescription();
        refusal << ". The registered " << scalar_name
                << " backends: " << (registered.empty() ? "none" : registered) << '\n';
        throw Gem::Common::GException(refusal);
    }

    /***************************************************************************/
    /**
     * @brief Evaluates the slots of the round's batch that are due -- non-null and DO_PROCESS --
     * at once. Runs on the evaluation thread. Null slots and slots in any other state are left
     * untouched. When every slot is due, the span is evaluated as it is; otherwise the due pointers
     * are moved into a scratch vector, evaluated there and moved back to their slots (the items
     * themselves stay where they are), also when the evaluation throws.
     *
     * @param items The round's batch of work items, evaluated in place
     */
    void evaluateBatch_(std::span<item_ptr> items) {
        const auto is_due = [](const item_ptr &item) {
            return item && item->processingStatus() == Gem::Courtier::ProcessingStatus::DO_PROCESS;
        };

        due_slots_.clear();
        for(std::size_t i = 0; i < items.size(); ++i) {
            if(is_due(items[i])) {
                due_slots_.push_back(i);
            }
        }

        if(due_slots_.empty()) {
            return;
        }
        if(due_slots_.size() == items.size()) {
            evaluateOrFail_(items);
            return;
        }

        due_items_.clear();
        for(const std::size_t slot : due_slots_) {
            due_items_.push_back(std::move(items[slot]));
        }
        const Gem::Common::GScopeExitT move_back([&] {
            for(std::size_t k = 0; k < due_slots_.size(); ++k) {
                items[due_slots_[k]] = std::move(due_items_[k]);
            }
            due_items_.clear();
        });
        evaluateOrFail_(std::span<item_ptr>(due_items_));
    }

    /***************************************************************************/
    /**
     * @brief Evaluates a batch of due items (evaluateDue_()). A batch that cannot be evaluated
     * fails each of its items that is still due with the reason (failProcessing()), as an item
     * fails that the backend reports a failure for; the submitter's policy then decides about it,
     * as about any failed evaluation. Runs on the evaluation thread.
     *
     * @param items Non-null DO_PROCESS work items, evaluated in place
     */
    void evaluateOrFail_(std::span<item_ptr> items) {
        const Gem::Common::GStopwatch evaluation;
        failed_call_.reset(); // what a call of an earlier batch left
        try {
            evaluateDue_(items);
        }
        catch(...) {
            const std::string reason = "The batch could not be evaluated: " +
                                       Gem::Common::describeException(std::current_exception());
            for(const item_ptr &item : items) {
                failProcessing(
                    *item,
                    reason,
                    evaluation.elapsedSeconds(),
                    failed_call_ ? &*failed_call_ : nullptr
                );
            }
        }
    }

    /***************************************************************************/
    /**
     * @brief Evaluates a batch of due items at once: pack -> backend -> unpack. Runs on the
     * evaluation thread. Requires the same dimension and number of results of every item of the
     * batch (refuses a batch that mixes them, naming the first item that differs).
     *
     * @param items Non-null DO_PROCESS work items, evaluated in place
     */
    void evaluateDue_(std::span<item_ptr> items) {
        ensureBackend_();

        const std::size_t dim = marshaller_->itemDimension(items.front());
        const std::size_t n_results = marshaller_->resultsPerItem(items.front());
        for(std::size_t i = 1; i < items.size(); ++i) {
            const std::size_t item_dim = marshaller_->itemDimension(items[i]);
            const std::size_t item_results = marshaller_->resultsPerItem(items[i]);
            if(item_dim != dim || item_results != n_results) {
                throw Gem::Common::GException(
                    Gem::Common::GErrorStreamer()
                    << "The batch consumer evaluates a batch whose items all have the same"
                    << " dimension and number of results, but item " << i << " has " << item_dim
                    << " parameters and " << item_results << " results, item 0 " << dim << " and "
                    << n_results << "." << '\n'
                    << "Submit the items of one problem to the batch consumer." << '\n'
                );
            }
        }

        marshaller_->pack(items, params_);
        Gem::Common::checkThat(
            params_.size() == items.size() * dim,
            "The marshaller packed ",
            params_.size(),
            " values for ",
            items.size(),
            " items of ",
            dim
        );

        // The problem constants are built once when they are static (e.g. a fixed target image)
        if(not pconst_built_ || not marshaller_->problemConstantsStatic()) {
            pconst_ = marshaller_->problemConstants();
            pconst_built_ = true;
        }
        results_.assign(items.size() * n_results, scalar_type(0));
        failures_.assign(items.size(), std::string{});
        failed_call_.reset();
        const BatchView<scalar_type> batch{
            .parameters = params_,
            .n_items = items.size(),
            .dim = dim,
            .constants = pconst_,
            .results = results_,
            .n_results = n_results,
            .failures = failures_,
            .failed_call = &failed_call_
        };

        // The batch is evaluated at once, so its time is one window that every item of the batch
        // reports as its processing time. A call that fails as a whole (it throws: a device that
        // was busy, a program that could not start) is made once more with fresh buffers; a second
        // failure fails the items (evaluateOrFail_()).
        const Gem::Common::GStopwatch evaluation;
        try {
            backend_->evaluate(batch);
        }
        catch(...) {
            GEM_LOGGER << "The call of the backend '" << backend_->name()
                       << "' failed: " << Gem::Common::describeException(std::current_exception())
                       << '\n'
                       << "The batch is evaluated once more." << '\n'
                       << GEM_WARNING;
            std::ranges::fill(results_, scalar_type(0));
            std::ranges::fill(failures_, std::string{});
            failed_call_.reset();
            backend_->evaluate(batch);
        }
        const double evaluation_time = evaluation.elapsedSeconds();

        marshaller_->unpack(items, batch, evaluation_time);
    }

    /***************************************************************************/
    /**
     * @brief Makes the backend (from the registry, or the one supplied) and initializes it with
     * the marshaller, unless that has happened already. Runs on the evaluation thread. A backend
     * whose initialization throws is not kept, so that the next batch tries again and reports the
     * reason again.
     */
    void ensureBackend_() {
        if(backend_) {
            return;
        }
        // A supplied backend stays in its member until its initialization succeeded
        std::unique_ptr<backend_type> made =
            supplied_backend_ ? nullptr : backend_provider_->provide();
        std::unique_ptr<backend_type> &backend = supplied_backend_ ? supplied_backend_ : made;
        backend->initialize(*marshaller_);
        backend_ = std::move(backend);
        GEM_LOGGER << "Gem::Courtier::Batch::GBatchConsumerT using the '" << backend_->name()
                   << "' backend" << '\n'
                   << GEM_LOGGING;
    }

    /***************************************************************************/
    /// The problem's pack/unpack helper; this consumer's own, as it may keep state between batches
    std::unique_ptr<marshaller_type> marshaller_;
    /// The registry's provider of the configured backend; null with a supplied backend
    std::shared_ptr<Gem::Common::GProviderT<backend_type>> backend_provider_;
    /**
     * A backend the caller supplied, until its initialization succeeded. Declared after the
     * marshaller, which it may observe, so that it is destroyed first.
     */
    std::unique_ptr<backend_type> supplied_backend_;
    /// The initialized backend (null before the first batch); destroyed before the marshaller
    std::unique_ptr<backend_type> backend_;

    std::vector<scalar_type> params_;   ///< Reused parameter buffer (no per-round reallocation)
    std::vector<scalar_type> results_;  ///< Reused result buffer
    std::vector<std::string> failures_; ///< Reused failure buffer, one reason per item
    std::optional<GFailedCall> failed_call_; ///< How a call of a program that failed ended
    std::vector<std::size_t> due_slots_;     ///< Reused: the batch positions of the due slots
    std::vector<item_ptr> due_items_;        ///< Reused: the due items of a partial batch
    /// The problem constants: built once when static, else every batch, in the same buffer
    std::vector<std::byte> pconst_;
    bool pconst_built_ = false; ///< Whether pconst_ has been built

    /**
     * The one thread that evaluates: every batch is queued to it (see the class comment), and it
     * alone touches the members above after construction. Declared last, so it is joined before
     * they are destroyed.
     */
    mutable Gem::Common::Concurrency::GThreadPool evaluation_thread_{1};
};

/******************************************************************************/

} /* namespace Gem::Courtier::Batch */
