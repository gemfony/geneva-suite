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

#include "geneva/genome/GGenome.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "hap/GRandomLeasePool.hpp"

#include "common/GEnumerate.hpp"
#include "common/GParserBuilder.hpp"
#include "geneva/GFaultInjector.hpp" // the pluggable, process-global evaluation fault injector
#include <chrono>
#include <cmath>
#include <limits>
#include <mutex>
#include <set>
#include <sstream>

namespace Gem::Geneva::Genome {

using Gem::Common::checkThat;

/******************************************************************************/
namespace {
/**
 * The largest relative change of a start value on its way into the genome that is not warned about: a
 * tenth of a percent. A float in a range as ordinary as [0, 1) changes by some millionths, which is no
 * reason for a warning.
 */
constexpr double START_VALUE_TOLERANCE = 1e-3;

/**
 * @brief Refuses a raw result that no other result could ever replace, as an evaluation error like an
 * exception of evaluate(): NaN, which cannot be ordered, and the best value possible, the infinity or the
 * largest double of the better side. The worst side is what an evaluation without a value returns.
 * @param raw The raw result @param pos The criterion it belongs to @param policy The problem's policy
 */
void requireReplaceableResult(double raw, std::size_t pos, GProblemPolicy const &policy) {
    const bool maximize = MaxMode::MAXIMIZE == policy.settings().max_mode;
    const double best = policy.bestCase();
    if(maximize ? raw < best : raw > best) { // false for NaN
        return;
    }
    checkThat(not std::isnan(raw), "Result ", pos, " of the evaluation is not a number (NaN).");
    throw Gem::Common::GException(
        Gem::Common::GErrorStreamer()
        << "Result " << pos << " of the evaluation is " << raw << ", the best value possible when "
        << (maximize ? "maximizing" : "minimizing")
        << ": no other candidate could ever replace this one. It mostly comes from a mistake, such "
           "as "
        << "the logarithm of 0 or an error code with the wrong sign." << '\n'
        << "Where the objective has no value, evaluate() returns worstCase() for each result."
        << '\n'
    );
}

/**
 * @brief Whether a layout is met for the first time by the warning about start values, so that the many
 * individuals of a problem cause one warning
 * @param id The content id of the layout @return true the first time
 */
bool firstWarningOf(const LayoutId &id) {
    struct WarnedLayouts {
        std::mutex mutex;       ///< Guards ids
        std::set<LayoutId> ids; ///< The layouts warned about
    };
    // Kept for the life of the process: an individual may be built by the destructor of another static
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory,readability-identifier-naming): never destroyed
    static auto *const warned = new WarnedLayouts();
    const std::scoped_lock lock(warned->mutex);
    return warned->ids.insert(id).second;
}
} // namespace

/******************************************************************************/
/**
 * @brief Warns, once per layout, about a start value that reads back changed. The genome holds a value as
 * a position in its range, so its steps have the size of the range's rounding: a small value in a wide
 * range is held coarsely, and in float a value below about 3e-8 of the range not at all.
 * @tparam T The floating-point type of the channel
 * @param external The start values as they were given @param internal As the genome holds them
 */
template <typename T>
void GGenome::warnAboutLostStartValues_(
    std::vector<T> const &external,
    std::vector<T> const &internal
) const {
    const ChannelLayout<T> &ch = channelLayout<T>();
    for(std::size_t k = 0; k < external.size(); ++k) {
        const T read = externalValue<T>(ch, internal[k], k);
        const double change =
            std::abs(static_cast<double>(read) - static_cast<double>(external[k]));
        if(not(change > START_VALUE_TOLERANCE * std::abs(static_cast<double>(external[k]))) ||
           external[k] == T(0) || (ch.fold[k] != 0 && not(ch.lower[k] < ch.upper[k]))) {
            continue;
        }
        if(firstWarningOf(layout_->layoutId())) {
            GEM_LOGGER
                << "The start value " << external[k] << " of " << CHANNEL_NAME<T> << " parameter "
                << k << " reads back as " << read
                << ": the genome holds a value as a position in its range, here of the width "
                << ngScale<T>(ch, k) << ", and that is too coarse for it." << '\n'
                << "The search moves on the same coarse grid. For a range over many decades make "
                << "the logarithm of the quantity the parameter"
                << (std::is_same_v<T, float> ? ", or use double." : ".") << '\n'
                << "(Said once for this genome; other parameters of it may be concerned too.)"
                << '\n'
                << GEM_WARNING;
        }
        return;
    }
}

/******************************************************************************/
/**
 * @brief Installs the value arrays and shared structural layout produced by a GGenomeBuilder.
 * @param g The GGenomeData bundle (double/float/int/bool value arrays plus the shared layout) to install
 */
void GGenome::setGenome(GGenomeData const &g) {
    this->beforeContentChange_("setGenome()");

    // Install the new layout (re-keys the parameter-count cache).
    this->setLayout(g.layout_ ? g.layout_ : std::make_shared<const GGenomeLayout>());

    // Reject inverted bounds up front with a clear message (lower == upper is a valid frozen parameter).
    const auto check_bounds = [](const auto &ch, const char *type_name) {
        for(std::size_t k = 0; k < ch.size(); ++k) {
            Gem::Common::checkThat(
                not(ch.fold[k] && ch.lower[k] > ch.upper[k]),
                "Bounded ",
                type_name,
                " parameter ",
                k,
                " has inverted bounds (lower ",
                ch.lower[k],
                " > upper ",
                ch.upper[k],
                ")."
            );
        }
    };
    check_bounds(layout_->d, "double");
    check_bounds(layout_->f, "float");

    // The builder's floating-point start values are EXTERNAL; convert each to the normalized internal
    // store (range-validated). The int / bool channels are not normalized and are stored as-is; a
    // bounded int32 start value is refused outside [lower, upper], as a double one is.
    const auto to_internal = [this]<typename T>(std::vector<T> const &external) {
        requireFinite_<T>(external, channelLayout<T>(), ActivityMode::ALL);
        std::vector<T> internal(external.size());
        for(std::size_t k = 0; k < external.size(); ++k) {
            internal[k] = externalToInternalChecked<T>(
                channelLayout<T>(),
                external[k],
                k,
                /*allow_upper_bound=*/true
            );
        }
        return internal;
    };
    dv_ = to_internal(g.doubles_);
    fv_ = to_internal(g.floats_);
    warnAboutLostStartValues_(g.doubles_, dv_);
    warnAboutLostStartValues_(g.floats_, fv_);
    for(std::size_t k = 0; k < g.int32s_.size(); ++k) {
        const auto &ch = layout_->i;
        Gem::Common::checkThat(
            ch.fold[k] == 0 or (g.int32s_[k] >= ch.lower[k] and g.int32s_[k] <= ch.upper[k]),
            "External value ",
            g.int32s_[k],
            " is outside the range [",
            ch.lower[k],
            ", ",
            ch.upper[k],
            "] of bounded parameter ",
            k
        );
    }
    iv_ = g.int32s_;
    bv_ = g.bools_;

    this->mark_as_due_for_processing();
}

/******************************************************************************/
/**
 * @brief Refuses a container path the layout does not have, naming the paths it has.
 * @param path The path asked for
 */
void GGenome::throwUnknownContainer(std::string_view path) const {
    std::string paths;
    for(std::uint32_t k = 1; k < layout_->containers.size(); ++k) {
        if(k > 1) {
            paths += ", ";
        }
        paths += layout_->containerPath(k);
    }
    throw Gem::Common::GException(
        Gem::Common::GErrorStreamer()
        << "parameterValues(ContainerPath{\"" << path
        << "\"}): the genome has no container of this path (its containers: "
        << (paths.empty() ? std::string("none") : paths) << ")" << '\n'
    );
}

/******************************************************************************/
/**
 * @brief Random initialization of the active parameters across all four channels.
 * @param am The activity mode that selects which parameters are initialized
 * @return true if at least one parameter value was modified, false otherwise
 */
bool GGenome::randomInit_(ActivityMode am) {
    // The candidate holds no RNG of its own -- lease a proxy for the duration of this initialization.
    const auto lease = Gem::Hap::randomLeasePool().acquire();
    Gem::Hap::GRandomBase &gr = *lease;

    bool modified = randomInitFP<double>(dv_, layout_->d, am, gr);
    modified |= randomInitFP<float>(fv_, layout_->f, am, gr);
    modified |= randomInitInt(am, gr);
    modified |= randomInitBool(am, gr);
    return modified;
}

/******************************************************************************/
/**
 * @brief Randomly (re-)initializes the active entries of one floating-point value channel.
 * @tparam T The floating-point value type of the channel (double or float)
 * @param store The value array of this channel, modified in place
 * @param ch The channel layout providing per-element activity flags and interval bounds
 * @param am The activity mode that selects which entries are initialized
 * @param gr The leased random proxy to draw from
 * @return true if at least one entry was modified, false otherwise
 */
template <typename T>
bool GGenome::randomInitFP(
    std::vector<T> &store,
    ChannelLayout<T> const &ch,
    ActivityMode am,
    Gem::Hap::GRandomBase &gr
) {
    std::uniform_real_distribution<T> dist;
    const std::size_t n_initialized =
        forSelected(store.size(), ch.active, am, [&](std::size_t k, std::size_t) {
            T x = dist(
                gr,
                typename std::uniform_real_distribution<T>::param_type(
                    ch.init_lower[k],
                    ch.init_upper[k]
                )
            );
            // The distribution may return its upper end, which the half-open range excludes:
            // lower + (upper - lower) * u rounds up to upper for u close enough to 1
            // (LWG 2524). The nearest value below it takes its place.
            if(not(x < ch.init_upper[k]) && ch.init_lower[k] < ch.init_upper[k]) [[unlikely]] {
                x = std::nextafter(ch.init_upper[k], ch.init_lower[k]);
            }
            store[k] = externalToInternalChecked<T>(ch, x, k);
        });
    return n_initialized > 0;
}

/******************************************************************************/
/**
 * @brief Randomly (re-)initializes the active entries of the int32 value channel, each from its init
 * range (closed).
 * @param am The activity mode that selects which entries are initialized
 * @param gr The leased random proxy to draw from
 * @return true if at least one entry was modified, false otherwise
 */
bool GGenome::randomInitInt(ActivityMode am, Gem::Hap::GRandomBase &gr) {
    std::uniform_int_distribution<std::int32_t> dist;
    const ChannelLayout<std::int32_t> &ch = layout_->i;
    const std::size_t n_initialized =
        forSelected(iv_.size(), ch.active, am, [&](std::size_t k, std::size_t) {
            // The region of the random start, as for the floating-point channels: the bounds of
            // a bounded parameter unless initRange() narrowed it, the init range of one without
            // bounds
            std::int32_t lo = ch.init_lower[k];
            std::int32_t hi = ch.init_upper[k];
            if(hi < lo) {
                std::swap(lo, hi);
            }
            iv_[k] = dist(gr, std::uniform_int_distribution<std::int32_t>::param_type(lo, hi));
        });
    return n_initialized > 0;
}

/******************************************************************************/
/**
 * @brief Randomly (re-)initializes the active entries of the boolean value channel.
 * @param am The activity mode that selects which entries are initialized
 * @param gr The leased random proxy to draw from
 * @return true if at least one entry was modified, false otherwise
 */
bool GGenome::randomInitBool(ActivityMode am, Gem::Hap::GRandomBase &gr) {
    std::bernoulli_distribution dist(0.5);
    const std::size_t n_initialized =
        forSelected(bv_.size(), layout_->b.active, am, [&](std::size_t k, std::size_t) {
            bv_[k] = dist(gr) ? static_cast<std::uint8_t>(1) : static_cast<std::uint8_t>(0);
        });
    return n_initialized > 0;
}

/******************************************************************************/
/**
 * @brief Retrieval of a suitable position for cross over inside of a vector, in the range [lower, upper[.
 * @param lower The (inclusive) lower bound of the position range; must be > 0
 * @param upper The (exclusive) upper bound of the position range; must be > lower
 * @return A uniformly drawn position in the half-open range [lower, upper)
 */
std::size_t GGenome::getCrossOverPos(const std::size_t lower, const std::size_t upper) {
    Gem::Common::checkThat(lower != 0, "lower boundary is 0, but must be > 0");
    Gem::Common::checkThat(
        not(upper <= lower),
        "Invalid range: upper (",
        upper,
        ") must be > lower (",
        lower,
        ")"
    );
    const auto lease = Gem::Hap::randomLeasePool().acquire();
    std::uniform_int_distribution<std::size_t> dist;
    return dist(*lease, std::uniform_int_distribution<std::size_t>::param_type(lower, upper - 1));
}

/******************************************************************************/
/**
 * @brief Perform a cross-over operation between this genome and another: a copy of this genome takes the
 * tail of each value channel of the other (see crossOverInPlace()).
 * @param cp_base A constant reference to the other parent (a GGenome)
 * @return A newly created GGenome holding the crossed-over genome, upcast to GGenome
 */
std::unique_ptr<GGenome> GGenome::crossOverWith(GGenome const &cp_base) const {
    std::unique_ptr<GGenome> this_cp = this->clone<GGenome>();
    this_cp->crossOverInPlace(cp_base);
    return this_cp;
}

/******************************************************************************/
/**
 * @brief Cross-over in place: in each value channel, from a position drawn at random, this genome takes
 * the values of @p other. Its values before that position and everything else it holds (the OA scratch
 * among it) stay; it is due for processing afterwards. A channel crosses only when both genomes have the
 * same number of values in it, more than one (a position lies between two values). With the layout
 * shared, as in a population, the values are copied as stored; with another layout, a value of @p other
 * arrives as its external value, as an assignment of parameter values writes it.
 * @param other The other parent, whose tails this genome takes
 */
void GGenome::crossOverInPlace(GGenome const &other) {
    this->beforeContentChange_("crossOverInPlace()");

    const bool same_layout = (layout_ == other.layout_);
    // The internal value of an external one (a floating-point value), or the value itself
    const auto internal_of = [&]<typename T>(T x, std::size_t k) -> T {
        if constexpr(std::is_floating_point_v<T>) {
            return externalToInternalChecked<T>(channelLayout<T>(), x, k);
        }
        else {
            return x;
        }
    };
    const auto splice = [&]<typename T>(std::vector<T> &mine, std::vector<T> const &theirs) {
        if(mine.size() <= 1 || mine.size() != theirs.size() || &mine == &theirs) {
            return;
        }
        const std::size_t pos = getCrossOverPos(1, mine.size());
        // Another layout: double, float and int32 values pass through their external value (bools are bytes)
        if constexpr(CHANNEL_INDEX<T> < 3) {
            if(not same_layout) {
                for(std::size_t k = pos; k < mine.size(); ++k) {
                    mine[k] =
                        internal_of(externalValue<T>(other.channelLayout<T>(), theirs[k], k), k);
                }
                return;
            }
        }
        std::copy(
            theirs.begin() + static_cast<std::ptrdiff_t>(pos),
            theirs.end(),
            mine.begin() + static_cast<std::ptrdiff_t>(pos)
        );
    };
    splice(dv_, other.dv_);
    splice(fv_, other.fv_);
    splice(bv_, other.bv_);
    splice(iv_, other.iv_);

    this->mark_as_due_for_processing();
}

/******************************************************************************/
/**
 * @brief Takes over the parameter values, the layout and the raw fitness of another GGenome, all or
 * nothing: if a step throws (a constraint that throws on the new values, say), neither this genome
 * nor @p cp has changed. The steps that may throw come first, with the new values in place; what
 * follows only assigns.
 * @param cp The foreign genome (a GGenome), processed and without errors, whose evaluation-relevant
 *   parameters are absorbed into this one; on success its values are moved out and cleared
 */
void GGenome::cannibalize(GGenome &cp) {
    Gem::Common::checkThat(
        not(cp.is_due_for_processing() || cp.has_errors()),
        "cp isn't processed or has errors"
    );
    this->beforeContentChange_("cannibalize()");
    cp.beforeContentChange_("cannibalize()"); // its values are moved out
    std::vector<double> const fitness = cp.rawFitnesses();

    // The new values in place: swaps, which throw nothing and are undone the same way
    auto const exchange = [this, &cp] noexcept {
        std::swap(dv_, cp.dv_);
        std::swap(fv_, cp.fv_);
        std::swap(iv_, cp.iv_);
        std::swap(bv_, cp.bv_);
        std::swap(layout_, cp.layout_);
    };
    exchange();
    PreparedFitness prepared;
    try {
        prepared = this->prepareFitness_(fitness);
    }
    catch(...) {
        exchange();
        throw;
    }

    // Only assignments from here on
    cp.layout_ = layout_;
    cp.dv_.clear();
    cp.fv_.clear();
    cp.iv_.clear();
    cp.bv_.clear();
    this->commitFitness_(prepared);
}

/******************************************************************************/
/**
 * @brief Transformation of the individual's parameters into a JSON object.
 *
 * Returns the individual body only (no wrapping key); callers place it wherever they need it. The
 * parameters live in a "vars" JSON array (index = position) and the results in a "results" JSON
 * array. Numeric and boolean values are native JSON numbers
 * and bools; the transformation policy is a string.
 *
 * @return A boost::json::object holding this individual's parameters, metadata and results
 */
// NOLINTNEXTLINE(readability-function-size) -- one coherent JSON-serialization sweep over the four value channels + metadata + results, sharing the "emit" lambda; splitting would scatter tightly coupled body-object assembly
boost::json::object GGenome::toJSON() const {
    namespace Json = boost::json;

    bool const dirty_flag =
        (Gem::Courtier::ProcessingStatus::DO_PROCESS == this->processingStatus());
    bool const has_errors = this->has_errors();

    Json::object body;
    body["iteration"] = this->assignedIteration();
    body["is_dirty"] = dirty_flag;
    body["has_errors"] = has_errors;
    body["isValid"] = has_errors || dirty_flag ? false : this->isValid();
    body["type"] = "GGenome";

    auto const d_data = this->channelValues<double>();
    auto const f_data = this->channelValues<float>();
    auto const i_data = this->channelValues<std::int32_t>();
    auto const b_data = this->channelValues<bool>();

    const std::size_t n_vars = d_data.size() + f_data.size() + i_data.size() + b_data.size();
    body["nVars"] = n_vars;

    Json::array vars;
    const auto emit = [&](const auto &vec, const char *type_name) {
        for(auto const &val : vec) {
            Json::object var;
            var["value"] = val;
            var["type"] = type_name;
            vars.push_back(std::move(var));
        }
    };
    emit(d_data, "double");
    emit(f_data, "float");
    emit(i_data, "int32");
    emit(b_data, "bool");
    body["vars"] = std::move(vars);

    body["transformationPolicy"] = Gem::Common::enumName(this->settings().eval_policy);

    body["n_results"] = this->numberOfResults();
    Json::array results;
    for(std::size_t i = 0; i < this->numberOfResults(); i++) {
        const double raw_fitness =
            (dirty_flag || has_errors) ? this->worstCase() : this->rawFitness(i);
        const double transformed_fitness =
            (dirty_flag || has_errors) ? this->worstCase() : this->transformedFitness(i);
        Json::object result;
        result["result"] = transformed_fitness;
        result["rawResult"] = raw_fitness;
        results.push_back(std::move(result));
    }
    body["results"] = std::move(results);

    return body;
}

/******************************************************************************/
/**
 * @brief Changes this genome for the standard tests: its parameter values and its assigned iteration.
 * @return Whether the genome was changed (always true)
 */
bool GGenome::modifyForTest() {
    this->randomInit(ActivityMode::ALL);

    // Guarantee an observable change to a compared member even for individuals with no randomisable
    // parameters (e.g. GDelayIndividual), so the clone-independence / serialize-round-trip tests remain
    // meaningful. This bumps assigned_iteration_ (a compared base member).
    this->setAssignedIteration(this->assignedIteration() + 1);
    return true;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
// ---- Processing, evaluation results, fitness and problem policy ----

/******************************************************************************/
/**
 * @brief The default constructor: a single fitness criterion and a fresh private policy.
 */
GGenome::GGenome() = default;

/******************************************************************************/
/**
 * @brief The copy constructor. The shared policy is copied by shared pointer (1:N), the
 * pre-/post-processors are deep-cloned.
 * @param cp The genome to copy from (value channels and shared layout handle)
 */
// NOLINTNEXTLINE(bugprone-copy-constructor-init): the base slice is copied by loadMembers below
GGenome::GGenome(GGenome const &cp) {
    // Every member -- the typed base slice (lifecycle, result store and deep-cloned processors, copy-assigned
    // via its descriptor), the plain members, the shared policy and the OA scratch (deep-copied) -- is
    // copied from the single localMembers_() declaration, the same machinery load_() uses, so this
    // constructor cannot drift from the member list. The base classes default-construct; the typed base
    // slice is then copy-assigned by loadMembers through its base-object descriptor.
    Gem::Common::loadMembers(this->localMembers_(), cp.localMembers_());
}

/******************************************************************************/
/**
 * @brief Installs a problem policy (the 1:N feasibility/ranking rules).
 * @param policy The policy (must not be empty); the individual shares it with whoever else holds it
 */
void GGenome::setPolicy(std::shared_ptr<GProblemPolicy> policy) {
    Gem::Common::checkThat(policy != nullptr, "Tried to install an empty problem policy");
    policy_ = std::move(policy);
}

/******************************************************************************/
/**
 * @brief Performs the evaluation of this candidate (see the header for the full sequence).
 * @param res_vec Optional raw results computed elsewhere, adopted after the pre-processor has run
 *   here; if empty, evaluate() is invoked. Its size must match the criteria count. A batch
 *   evaluation of the pre-processed values uses beginProcessing() and completeProcessing() instead.
 * @return The first stored result after processing
 */
GIndividualProcessingResult
GGenome::process(const std::vector<GIndividualProcessingResult> &res_vec) {
    return this->processWith_(res_vec, nullptr);
}

/******************************************************************************/
/**
 * @brief Performs the evaluation of this candidate as process() does, with @p evaluation called
 * where process() would call evaluate() (see the header for the full sequence).
 * @param evaluation Computes the raw results of this candidate; must not be empty. It must
 *   return as many results as the candidate has criteria.
 * @return The first stored result after processing
 * @throws GException if @p evaluation is empty (the candidate is left untouched)
 */
GIndividualProcessingResult GGenome::process(evaluation_function evaluation) {
    Gem::Common::checkThat(evaluation != nullptr, "The evaluation is empty");
    return this->processWith_({}, &evaluation);
}

/******************************************************************************/
/**
 * @brief The body of both process() overloads: the processing lifecycle around the evaluation core.
 * @param res_vec Optional pre-computed raw results; if empty, the evaluation or evaluate() is
 *        invoked
 * @param evaluation The evaluation to call in place of evaluate(), or nullptr
 * @return The first stored result after processing
 */
GIndividualProcessingResult GGenome::processWith_(
    const std::vector<GIndividualProcessingResult> &res_vec,
    evaluation_function *evaluation
) {
    // The full lifecycle (precondition, reset, timed pre -> core -> guarded post, exception funneling,
    // error epilogue) is stated ONCE, on GProcessable::runProcessingLifecycle_. Only the evaluation
    // core is geneva-specific (processingCore_()).
    this->runProcessingLifecycle_(
        "GGenome::process()",
        not res_vec.empty(),
        [this, &res_vec, evaluation] { this->processingCore_(res_vec, evaluation); },
        [this] { this->postProcess_(); }
    );

    // This part of the code is only reached on success (the lifecycle throws on any error)
    return this->storedResults().at(0);
}

/******************************************************************************/
/**
 * @brief Completes the processing begun with GProcessable::beginProcessing() (see the header):
 * the second half of the processing lifecycle, adopting @p res_vec.
 * @param res_vec The raw results computed for this candidate; its size must match the criteria
 *        count
 * @param evaluation_time The time in seconds it took to compute @p res_vec (on a batch path the
 *        evaluation of the whole batch)
 * @return The first stored result after processing
 * @throws GException if @p res_vec is empty or the processing was not begun (the candidate
 *         is left untouched)
 */
GIndividualProcessingResult GGenome::completeProcessing(
    const std::vector<GIndividualProcessingResult> &res_vec,
    const double evaluation_time
) {
    static constexpr std::string_view CONTEXT = "GGenome::completeProcessing()";
    GProcessable::requireResults_(CONTEXT, not res_vec.empty());
    this->completeProcessingLifecycle_(
        CONTEXT,
        evaluation_time,
        [this, &res_vec] { this->processingCore_(res_vec, nullptr); },
        [this] { this->postProcess_(); }
    );

    // This part of the code is only reached on success (the lifecycle throws on any error)
    return this->storedResults().at(0);
}

/******************************************************************************/
/**
 * @brief The core step of the processing lifecycle. It consults the process-global fault injector
 * (no-op unless a GFaultInjector is registered -- a single null-pointer check on the default path),
 * raises a THROW fault so it surfaces as EXCEPTION_CAUGHT, runs the actual evaluation, and applies
 * a FLAG_ERROR fault after it, like an error flagged during the processing (-> ERROR_FLAGGED).
 * @param res_vec Optional pre-computed raw results; if empty, the evaluation or evaluate() is
 *        invoked
 * @param evaluation The evaluation to call in place of evaluate(), or nullptr
 */
void GGenome::processingCore_(
    const std::vector<GIndividualProcessingResult> &res_vec,
    evaluation_function *evaluation
) {
    GFaultInjector::Fault injected_fault = GFaultInjector::Fault::NONE;
    // The shared owner keeps the injector alive for this call, also across a concurrent clear()
    if(auto const injector = GFaultInjectorRegistry::get(); injector != nullptr) {
        // Rare (test-only) path: lease a proxy for the fault injector; the candidate holds no RNG.
        const auto lease = Gem::Hap::randomLeasePool().acquire();
        injected_fault = injector->evaluate(*this, *lease);
    }

    if(injected_fault == GFaultInjector::Fault::THROW) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "Fault injected into the processing of a GGenome (THROW)" << '\n'
        );
    }

    this->runEvaluation_(res_vec, evaluation);

    // An injected FLAG_ERROR fault mimics an error flagged during the processing
    if(injected_fault == GFaultInjector::Fault::FLAG_ERROR && not this->has_errors()) {
        this->force_set_error("Fault injected into the processing of a GGenome (FLAG_ERROR)\n");
    }
}

/******************************************************************************/
/**
 * @brief Adopts the raw results into the result store -- from a non-empty res_vec, from the
 * evaluation supplied to process(), or from a local evaluate(). Worst-cases the whole surface and
 * rethrows on any failure. A result that no other could replace, NaN or the best value possible, is such
 * a failure (requireReplaceableResult()).
 * @param res_vec Optional pre-computed raw results
 * @param evaluation The evaluation to call in place of evaluate(), or nullptr
 */
void GGenome::adoptRawResults_(
    const std::vector<GIndividualProcessingResult> &res_vec,
    evaluation_function *evaluation
) {
    try {
        // Results handed in (by a GPU or network evaluation) or computed here, inside the
        // lifecycle: the evaluation supplied to process(), if any, otherwise the virtual evaluate().
        std::string_view source = "evaluate()";
        std::vector<double> raw;
        if(not res_vec.empty()) {
            source = "The results handed in";
            raw = res_vec | std::views::transform(&GIndividualProcessingResult::rawFitness) |
                  std::ranges::to<std::vector<double>>();
        }
        else if(evaluation != nullptr) {
            source = "The evaluation given to process()";
            raw = (*evaluation)(std::as_const(*this));
        }
        else {
            raw = this->evaluate();
        }
        checkThat(
            raw.size() == this->numberOfResults(),
            source,
            " returned ",
            raw.size(),
            " result(s), but ",
            this->numberOfResults(),
            " were expected.\n",
            "A class that returns more than one result declares their number in its ",
            "constructor, with setNumberOfResults(<number>).\n"
        );
        for(std::size_t pos = 0; pos < raw.size(); ++pos) {
            requireReplaceableResult(raw[pos], pos, *policy_);
            this->setResult(pos, raw[pos]);
        }
    }
    catch(...) {
        this->setAllFitnessTo(this->worstCase());
        throw;
    }
}

/******************************************************************************/
/**
 * @brief The evaluation body run inside process(): feasibility check + evaluate()/res_vec adoption + the
 * evaluation-policy transform.
 * @param res_vec Optional pre-computed raw results
 * @param evaluation The evaluation to call in place of evaluate(), or nullptr
 */
void GGenome::runEvaluation_(
    const std::vector<GIndividualProcessingResult> &res_vec,
    evaluation_function *evaluation
) {
    // Find out whether this is a valid solution (must be called first, to fill validity_level_).
    validity_level_ = this->checkConstraints();
    if(this->isFeasible() || EvaluationPolicy::SIMPLE == this->settings().eval_policy) {
        this->finalizeFeasibleEvaluation_(res_vec, evaluation);
    }
    else {
        // Some constraints were violated. Act on the chosen policy.
        this->applyInvalidityPolicy_();
    }
}

/******************************************************************************/
/**
 * @brief runEvaluation_() feasible branch: adopt the raw results (from res_vec, or from a local
 * evaluate()) and apply the evaluation-policy transform to every stored result.
 *
 * @param res_vec Optional pre-computed raw results (empty -> the evaluation or a local
 *        evaluate() supplies them)
 * @param evaluation The evaluation to call in place of evaluate(), or nullptr
 */
void GGenome::finalizeFeasibleEvaluation_(
    const std::vector<GIndividualProcessingResult> &res_vec,
    evaluation_function *evaluation
) {
    this->adoptRawResults_(res_vec, evaluation);
    for(std::size_t i = 0; i < this->numberOfResults(); i++) {
        auto &result = this->modifyStoredResult(i);
        result.setTransformedFitnessTo(this->transformed_(result.rawFitness()));
    }
}

/******************************************************************************/
/**
 * @brief The transformed fitness of a raw value under the evaluation policy: its sigmoid
 * (SIGMOID), or the raw value itself
 * @param raw The raw fitness
 * @return The transformed fitness
 */
double GGenome::transformed_(double raw) const {
    return EvaluationPolicy::SIGMOID == this->settings().eval_policy
             ? policy_->sigmoidTransform(raw)
             : raw;
}

/******************************************************************************/
/**
 * @brief Sets the fitness from a vector of externally-computed raw values (the genome copy/move
 * path), applying the feasibility check and evaluation-policy transform, then marking PROCESSED.
 * @param f_cnt A vector of raw fitness values (size must match the criteria count)
 */
void GGenome::setFitness_(std::vector<double> const &f_cnt) {
    this->commitFitness_(this->prepareFitness_(f_cnt));
}

/******************************************************************************/
/**
 * @brief The first step of setFitness_(): the validity level of the current values and, for a
 * feasible candidate (or the policy SIMPLE), the results of the raw values. Changes nothing.
 * @param f_cnt The raw values, one per criterion
 * @return What commitFitness_() assigns
 * @throws GException if the number of values is wrong; whatever a constraint throws
 */
GGenome::PreparedFitness GGenome::prepareFitness_(std::vector<double> const &f_cnt) const {
    checkThat(
        f_cnt.size() == this->numberOfResults(),
        "Invalid size of fitness vector: ",
        f_cnt.size(),
        ", expected: ",
        this->numberOfResults()
    );

    PreparedFitness prepared;
    prepared.validity_level = this->checkConstraints();
    if(prepared.validity_level <= 1. || EvaluationPolicy::SIMPLE == this->settings().eval_policy) {
        prepared.results.assign(f_cnt.size(), GIndividualProcessingResult());
        for(auto &&[p, f] : std::views::zip(prepared.results, f_cnt)) {
            p.reset(f);
            p.setTransformedFitnessTo(this->transformed_(f));
        }
    }
    return prepared;
}

/******************************************************************************/
/**
 * @brief The second step of setFitness_(): assigns what prepareFitness_() found -- the validity
 * level and the results, which mark the candidate PROCESSED, or the invalidity policy's values.
 * @param prepared What prepareFitness_() returned
 */
void GGenome::commitFitness_(PreparedFitness const &prepared) {
    validity_level_ = prepared.validity_level;
    if(not prepared.results.empty()) {
        this->markAsProcessedWith(prepared.results);
    }
    else {
        this->applyInvalidityPolicy_();
    }
}

/******************************************************************************/
/**
 * @brief Applies the configured invalidity policy to a constraint-violating candidate: worst-case
 * the whole quality surface (WORST_CASE_FOR_INVALID), or assign the sigmoid barrier value derived
 * from the validity level (SIGMOID). Shared by runEvaluation_() and setFitness_().
 */
void GGenome::applyInvalidityPolicy_() {
    if(EvaluationPolicy::WORST_CASE_FOR_INVALID == this->settings().eval_policy) {
        this->setAllFitnessTo(this->worstCase());
    }
    else if(EvaluationPolicy::SIGMOID == this->settings().eval_policy) {
        const double sign = MaxMode::MAXIMIZE == this->settings().max_mode ? -1. : 1.;
        const double uniform_fitness_value = std::numeric_limits<double>::max() == validity_level_
                                               ? this->worstCase()
                                               : sign * validity_level_ * this->settings().barrier;
        this->setAllFitnessTo(this->worstCase(), uniform_fitness_value);
    }
}

/******************************************************************************/
/**
 * @brief Registers a (raw) result value of the fitness calculation at a given criterion position.
 * @param id The position of the fitness criterion (must be < the criteria count)
 * @param value The raw fitness value to register
 */
void GGenome::setResult(const std::size_t id, const double value) {
    checkThat(id < this->numberOfResults(), "no result ", id, " among ", this->numberOfResults());

    this->modifyStoredResult(id).reset(value);
}

/******************************************************************************/
/**
 * @brief Checks whether this candidate is at least as good as a set of raw boundaries.
 * @param boundaries One boundary value per fitness criterion
 * @return true if every raw fitness is at least as good as its boundary, false otherwise
 */
bool GGenome::isGoodEnough(std::vector<double> const &boundaries) const {
    checkThat(
        boundaries.size() == this->numberOfResults(),
        "Number of boundaries does not match the number of results"
    );
    checkThat(
        this->is_processed(),
        "Trying to compare fitness values of an unprocessed individual"
    );

    for(std::size_t i = 0; i < boundaries.size(); i++) {
        if(isStrictlyWorse(this->rawFitness(i), boundaries.at(i), this->settings().max_mode)) {
            return false;
        }
    }
    return true;
}

/******************************************************************************/
/**
 * @brief Checks whether this candidate is processed and feasible.
 * @return true if the validity level stored by the evaluation is <= 1 (all constraints fulfilled)
 */
bool GGenome::isValid() const {
    checkThat(
        not this->is_due_for_processing() && not this->has_errors(),
        "Function was called for unprocessed or erroneous individual"
    );

    return validity_level_ <= 1.;
}

/******************************************************************************/
/**
 * @brief Draws new values for the parameters @p am selects, each inside its init range (marking the item
 * for reprocessing on change).
 * @param am The activity mode selecting the parameters to draw (default: the adapted ones)
 * @return Whether a value was drawn (false for a genome without such parameters)
 */
bool GGenome::randomInit(ActivityMode am) {
    this->beforeContentChange_("randomInit()"); // before an override of randomInit_() writes
    bool const modifications_made = this->randomInit_(am);
    if(modifications_made) {
        this->mark_as_due_for_processing();
    }
    return modifications_made;
}

/******************************************************************************/
/**
 * @brief Returns all raw fitness results in a std::vector.
 * @return A vector of all stored raw fitness results
 */
std::vector<double> GGenome::rawFitnesses_() const {
    return std::views::iota(std::size_t{0}, this->numberOfResults()) |
           std::views::transform([this](std::size_t const i) { return this->rawFitness(i); }) |
           std::ranges::to<std::vector<double>>();
}

/******************************************************************************/
/**
 * @brief Returns all transformed fitness results in a std::vector.
 * @return A vector of all stored transformed fitness results
 */
std::vector<double> GGenome::transformedFitnesses_() const {
    return std::views::iota(std::size_t{0}, this->numberOfResults()) |
           std::views::transform([this](std::size_t const i) {
               return this->transformedFitness(i);
           }) |
           std::ranges::to<std::vector<double>>();
}

/******************************************************************************/
/**
 * @brief Sets every raw fitness to raw_value and every transformed fitness to transformed_value.
 * @param raw_value The raw value
 * @param transformed_value The transformed value
 */
void GGenome::setAllFitnessTo(const double raw_value, const double transformed_value) {
    for(std::size_t i = 0; i < this->numberOfResults(); i++) {
        this->modifyStoredResult(i).reset(raw_value);
        this->modifyStoredResult(i).setTransformedFitnessTo(transformed_value);
    }
}

/******************************************************************************/
/**
 * @brief Adds local configuration options: the settings (GGenomeSettings).
 * @param gpb The parser builder the configuration options are registered with
 */
void GGenome::addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) {
    // Call our CRTP base class's function (the category root has no parent above it).
    Gem::Common::GCommonInterfaceT<GGenome>::addConfigurationOptions_(gpb);

    // The settings live in the shared problem policy; they are checked after the parse by the
    // factory and when a run starts
    Gem::Common::registerFileSettings(gpb, this->settings());
}

/******************************************************************************/
/**
 * @brief Absorbs a returned item's results + lifecycle in place, keeping this element's genome + scratch.
 *
 * The pointer-preserving counterpart of a networked return: the server keeps the originally-submitted
 * population element (its address, its genome, its evolved OA scratch) and copies in only what the worker
 * computed -- the processing lifecycle (via the base), the evaluation-derived local state (validity level,
 * …) and the result store. Deliberately NOT copied: the genome value channels (absorbed separately, and
 * only for an `evaluated_and_modified` return) and the OA scratch. This mirrors the subset of load_()
 * that a return legitimately carries, minus the genome and scratch.
 *
 * @param src The returned, evaluated item whose results + lifecycle are absorbed
 */
void GGenome::absorbResultsFrom_(const Gem::Courtier::GProcessable &src) {
    // The non-generic processing lifecycle (status / errors / timing / routing / correlation), keeping our
    // own stable lineage id (Detail::LineageId's copy-assignment keeps the target's value), and the result
    // store: the typed base absorbs both.
    typed_base::absorbResultsFrom_(src);

    const auto *p_load = dynamic_cast<const GGenome *>(&src);
    if(p_load == nullptr) {
        return; // a non-individual return carries nothing more we can absorb
    }

    // An `evaluation` return carries exactly the two evaluation OUTPUTS a worker computes: the result store
    // (taken by the base above) and the feasibility (validity) level. Everything else the server already
    // holds correctly and keeps: the genome and OA scratch (kept by not re-copying them), and the config
    // veto flags / assigned iteration (unchanged by processing, so identical on both sides).
    this->setValidityLevel(p_load->validityLevel());
}

/******************************************************************************/
/**
 * @brief Replaces this element's whole content with a deep copy of @p src, in place (no relocation).
 *
 * The in-place equivalent of clone(): used by the repair of a failed slot to copy an evaluated
 * individual into it without changing the slot's heap address (so a concurrent snapshot of
 * population addresses stays valid). Delegates to load_() -- a full deep copy of genome + results +
 * scratch -- and returns true to tell the caller that no clone-and-replace fallback is needed.
 * The element keeps its lineage id.
 *
 * @param src The source item to deep-copy in place
 * @return true (the optimization individual can be loaded in place)
 */
bool GGenome::loadContentFrom_(const Gem::Courtier::GProcessable &src) {
    const auto *p_load = dynamic_cast<const GGenome *>(&src);
    if(p_load == nullptr) {
        return false; // not an individual -> let the caller fall back to clone-and-replace
    }
    this->load_(p_load); // full polymorphic deep copy in place (most-derived load_ runs)
    return true;
}

/******************************************************************************/
} /* namespace Gem::Geneva::Genome */
