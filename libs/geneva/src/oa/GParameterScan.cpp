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

#include "geneva/oa/GParameterScan.hpp"
#include "common/GChecks.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/GPersonalityTraits.hpp"
#include "geneva/GenevaHelperFunctions.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeLayout.hpp"
#include "geneva/genome/GParameterPropertyParser.hpp"
#include "geneva/oa/GOptimizationAlgorithmBase.hpp"
#include "geneva/oa/GPopulationTools.hpp"
#include "geneva/oa/GPositionPersonalityTraits.hpp"
#include "weft/GArchivePolymorphic.hpp" // GEM_REGISTER_ARCHIVABLE (GArchive polymorphic-pointer dispatch)
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <ostream>
#include <set>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GParameterScan) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
/**
 * @brief A simple output operator for ParSet objects, mostly meant for debugging.
 *
 * @param os The output stream to write the human-readable representation to
 * @param p_s The ParSet object whose boolean, integer, float and double parameters are printed
 * @return A reference to the output stream os, to allow chaining
 */
std::ostream &operator<<(std::ostream &os, const ParSet &p_s) {
    os << "###########################################################" << '\n'
       << "# New parSet object:" << '\n';

    // Each entry is printed as "position:value"
    const auto emit = [&os](std::string_view title, const auto &pars) {
        if(pars.empty()) {
            return;
        }
        os << "# " << title << '\n';
        for(std::size_t k = 0; k < pars.size(); ++k) {
            os << (k == 0 ? "" : ", ") << pars[k].pos << ":";
            if constexpr(std::is_same_v<std::remove_cvref_t<decltype(pars[k].value)>, bool>) {
                os << (pars[k].value ? "true" : "false");
            }
            else {
                os << pars[k].value;
            }
        }
        os << '\n';
    };
    emit("Boolean data", p_s.b_par_vec);
    emit("std::int32_t data", p_s.i_par_vec);
    emit("float data", p_s.f_par_vec);
    emit("double data", p_s.d_par_vec);
    return os;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief The default constructor. A parameter scan needs no stall iterations: its maximum number of
 * them is DEFAULT_MAX_PAR_SCAN_STALL_IT (the default of its configuration file as well).
 */
GParameterScan::GParameterScan() {
    settings_.max_stall_iterations = DEFAULT_MAX_PAR_SCAN_STALL_IT;
}

/******************************************************************************/
/**
 * @brief The nominal size of the population: the setting population_size.
 *
 * @return The nominal size of the population
 */
std::size_t GParameterScan::configuredPopulationSize_() const {
    return settings_.population_size;
}

/******************************************************************************/
/**
 * @brief A standard copy constructor.
 *
 * @param cp A constant reference to another GParameterScan object to be copied
 */
GParameterScan::GParameterScan(const GParameterScan &cp)
  : GOptimizationAlgorithmT<GParameterScan>(cp) {
    Gem::Common::loadMembers(this->localMembers_(), cp.localMembers_());
}

/******************************************************************************/
/**
 * @brief Resets the settings of this population to what was configured when
 * the optimize()-call was issued.
 */
void GParameterScan::resetToOptimizationStart_() {
    this->resetParameterObjects();
    cycle_logic_halt_ = false;
    points_evaluated_ = 0;
    GOptimizationAlgorithmBase::resetToOptimizationStart_();
}

/******************************************************************************/
/**
 * @brief The actual business logic to be performed during each iteration: fills the points, has
 * them evaluated and adds the late results of earlier points. Returns the best achieved fitness.
 *
 * An iteration none of whose points has a value is a gap as a whole: it reports the worst case, and the
 * scan goes on. A scan of which no point has a value ends early after its last one.
 *
 * @return A tuple holding the best raw and transformed fitness achieved this iteration
 */
Fitness GParameterScan::cycleLogic_() {
    this->fillPopulation_();
    const Gem::Courtier::GBatchOutcome outcome = this->evaluatePoints_();

    // The results of points that came back after their batch had closed join this iteration's
    // population, so that the archive sees them; the next iteration fills only its own points.
    // After the last batch the scan waits once more, up to one time limit, for the values of its
    // gaps, and reports those still missing.
    auto late_returns = this->getOldWorkItems();
    if(cycle_logic_halt_ && late_returns.size() < n_open_gaps_) {
        for(auto &late : this->awaitOldWorkItems_(n_open_gaps_ - late_returns.size())) {
            late_returns.push_back(std::move(late));
        }
    }
    n_open_gaps_ -= std::min(n_open_gaps_, late_returns.size());
    for(auto &late : late_returns) {
        // A late return arrives with a stale personality: it gets this algorithm's
        late->setAssignedIteration(this->iteration());
        late->setPersonality(this->makePersonalityTraits());
        population().push_back(std::move(late));
    }
    if(cycle_logic_halt_ && n_open_gaps_ > 0) {
        GEM_LOGGER << "The parameter scan ends with " << n_open_gaps_
                   << " point(s) without a result: they are gaps in its results" << '\n'
                   << GEM_WARNING;
    }

    if(not population().front()->is_processed()) {
        // None of this iteration's points has a value: one of them holds the place
        if(population().size() == 1) {
            double const worst = population().front()->worstCase();
            // The best known fitness is part of a checkpoint: a resumed scan knows by it that a
            // point had a value before
            if(cycle_logic_halt_ && not this->evaluatedAnything() &&
               this->bestGlobalFitness().transformed == worst) {
                endEarly_(
                    "No point of the parameter scan could be evaluated. The last ones:\n" +
                    outcome.describe()
                );
            }
            return Fitness{.raw = worst, .transformed = worst};
        }
        population().erase(population().begin()); // the late results take over
    }

    // The best fitness found in this iteration (an individual that is not evaluated is refused)
    return bestFitness(population());
}

/******************************************************************************/
/**
 * The evaluations the next iteration requests (the look-ahead of the limit on evaluations): the
 * population, or what is left of the scan if that is less -- the random scans not yet made, or
 * the parameter sets of the grid from the current one on (the positions of the parameters count
 * as the digits of a mixed-radix number, the first parameter the fastest, as
 * switchToNextParameterSet() advances them). After the last batch no iteration follows
 * (customHalt_()). The count is exact.
 *
 * @return The number of evaluations of the next iteration
 */
std::optional<std::uint64_t> GParameterScan::nextIterationEvaluations_() const {
    if(cycle_logic_halt_) {
        return 0;
    }
    std::uint64_t left = 0;
    if(0 == simple_scan_items_) {
        // The current set and those behind it. The number of sets of a large scan does not fit into
        // 64 bits; it then counts as the largest number, which such a scan never uses up.
        constexpr std::uint64_t LARGEST = std::numeric_limits<std::uint64_t>::max();
        auto const product = [](std::uint64_t a, std::uint64_t b) {
            return b != 0 and a > LARGEST / b ? LARGEST : a * b;
        };
        left = 1;
        std::uint64_t n_sets = 1; // of the parameters before this one
        this->forEachAxis_([&](auto const &axis) {
            auto const n = std::max<std::uint64_t>(axis.nPositions(), 1);
            std::uint64_t const behind = product(n - 1 - axis.step, n_sets);
            left = behind > LARGEST - left ? LARGEST : left + behind;
            n_sets = product(n_sets, n);
        });
    }
    else {
        left = simple_scan_items_ > points_evaluated_ ? simple_scan_items_ - points_evaluated_ : 0;
    }
    return std::min<std::uint64_t>(this->configuredPopulationSize(), left);
}

/******************************************************************************/
/**
 * @brief Fills the population's individuals with the next points of the scan: the parameter sets of
 * the specification, or (simple scan) individuals initialized at random. After the last point the
 * population shrinks to the individuals filled in this iteration, the parameters go back to their
 * first position and the run ends (customHalt_()).
 */
void GParameterScan::fillPopulation_() {
    // The late results an earlier iteration held have reached the archive; the gaps it left are
    // slots again
    if(population().size() > this->configuredPopulationSize()) {
        population().resize(this->configuredPopulationSize());
    }
    while(population().size() < this->configuredPopulationSize()) {
        population().push_back(population().front()->clone());
    }
    for(std::size_t ind_pos = 0; ind_pos < this->configuredPopulationSize(); ++ind_pos) {
        bool last = false;
        ++points_evaluated_;
        if(0 == simple_scan_items_) {
            this->writeCurrentPoint_(*population().at(ind_pos));
            last = not this->switchToNextParameterSet();
        }
        else {
            population().at(ind_pos)->randomInit(ActivityMode::ADAPTED);
            last = points_evaluated_ >= simple_scan_items_;
        }
        if(last) {
            cycle_logic_halt_ = true;
            this->resetParameterObjects();
            population().resize(ind_pos + 1);
            return;
        }
    }
}

/******************************************************************************/
namespace {
/**
 * @brief The start individual's values of one type
 * @param ind The start individual
 * @return Its values of type T (none if it has no parameter of this type)
 */
template <typename T>
std::vector<T> startValues(Genome::GGenome const &ind) {
    return ind.countParameters<T>() > 0 ? ind.parameterValues<T>() : std::vector<T>{};
}
} // namespace

/******************************************************************************/
/**
 * @brief Writes the current values of the scanned parameters into an individual. Every type is
 * written back, also one that is not scanned.
 *
 * A floating-point grid spans the CLOSED interval [lower, upper] the user requested, which lies
 * within the parameter's bounds (checkSpecsFit()), but a bounded parameter is half-open
 * [lower, upper): a grid point on its upper bound is evaluated at the largest value below it, so that
 * a "scan up to the boundary" samples the boundary instead of being refused. A parameter without
 * bounds is left as it is.
 *
 * @param ind The individual
 */
void GParameterScan::writeCurrentPoint_(Genome::GGenome &ind) {
    this->forEachAxisList_([&]<typename T>(std::vector<ScanAxis<T>> const &axes) {
        auto values = startValues<T>(ind);
        for(auto const &axis : axes) {
            values.at(axis.spec.index) = axis.current(gr_);
        }
        if constexpr(std::is_floating_point_v<T>) {
            const auto bounds = ind.bounds<T>();
            for(std::size_t k = 0; k < values.size(); ++k) {
                if(bounds[k] && values[k] >= bounds[k]->upper) {
                    values[k] = std::nextafter(bounds[k]->upper, bounds[k]->lower);
                }
            }
        }
        ind.setParameterValues<T>(values);
    });
}

/******************************************************************************/
/**
 * @brief Moves every scanned parameter back to its first position.
 */
void GParameterScan::resetParameterObjects() {
    this->forEachAxis_([](auto &axis) { axis.step = 0; });
}

/******************************************************************************/
/**
 * @brief Switches to the next parameter set. The positions of the parameters are the digits of an
 * odometer, the first parameter the fastest: all_of() stops at the first one that does not wrap.
 * Without any scanned parameter there is no next set.
 *
 * @return Whether there is a next parameter set (true) or all were visited (false)
 */
bool GParameterScan::switchToNextParameterSet() {
    return not std::apply(
        [](auto &...axes) {
            return (std::ranges::all_of(axes, [](auto &axis) { return axis.advance(); }) && ...);
        },
        this->allAxes_()
    );
}

/******************************************************************************/
/**
 * @brief A custom halt criterion for the optimization, allowing to stop the loop
 * when no items are left to be scanned.
 *
 * @return true if the scan has exhausted all parameter sets and should terminate, false otherwise
 */
bool GParameterScan::customHalt_() const {
    return cycle_logic_halt_;
}

/******************************************************************************/
/**
 * @brief Triggers fitness calculation of a number of individuals by delegating work to the process
 * consumer.
 *
 * Items are evaluated up to a maximum position in the vector. Note that we always start the
 * evaluation with the first item in the vector.
 */
void GParameterScan::evaluatePopulation_() {
    static_cast<void>(this->evaluatePoints_());
}

/******************************************************************************/
/**
 * A point without a result is a gap of the scan: logged and taken out of the population of this
 * iteration (see the header).
 *
 * @return What became of the points
 */
Gem::Courtier::GBatchOutcome GParameterScan::evaluatePoints_() {
    GEM_DEBUG_CHECK(
        std::ranges::all_of(population(), [](auto const &p) { return p->is_due_for_processing(); }),
        "an individual is not due for processing"
    );

    //--------------------------------------------------------------------------------
    // Submit all work items and wait for their return

    // A point without a result is a gap of the scan: logged, taken out of the population of this
    // iteration (the archives see only evaluated points), and filled when its result comes later
    const Gem::Courtier::GBatchOutcome outcome = this->workOnPopulation(0, population().size());
    if(outcome.anyUnresolved()) {
        GEM_LOGGER << "The parameter scan has "
                   << std::ranges::count_if(outcome.slots, &Gem::Courtier::GSlotOutcome::unresolved)
                   << " gap(s) in iteration " << this->iteration()
                   << "; a result that comes before the scan ends fills its gap:" << '\n'
                   << outcome.describe() << GEM_WARNING;
        for(std::size_t k = outcome.slots.size(); k-- > 0;) {
            if(outcome.slots[k].unresolved()) {
                ++n_open_gaps_;
                if(population().size() > 1) { // the last one left has no value either: it stays
                    population().erase(population().begin() + static_cast<std::ptrdiff_t>(k));
                }
            }
        }
    }
    return outcome;
}

/******************************************************************************/
/**
 * An iteration none of whose points has a value has nothing to offer.
 *
 * @param best_individuals The bests of the run
 */
void GParameterScan::updateGlobalBestsPQ_(Genome::GGenomeFixedSizePriorityQueue &best_individuals) {
    if(population().front()->is_processed()) {
        GOptimizationAlgorithmBase::updateGlobalBestsPQ_(best_individuals);
    }
}

/******************************************************************************/
/**
 * An iteration none of whose points has a value has no best individual; those of the iteration before are
 * not kept as its own.
 *
 * @param best_individuals The iteration's bests
 */
void GParameterScan::updateIterationBestsPQ_(
    Genome::GGenomeFixedSizePriorityQueue &best_individuals
) {
    if(population().front()->is_processed()) {
        GOptimizationAlgorithmBase::updateIterationBestsPQ_(best_individuals);
    }
    else {
        best_individuals.clear();
    }
}

/******************************************************************************/
namespace {
/**
 * @brief Refuses specifications that name one parameter twice: only the last of its ranges would count,
 * and each of its points would be evaluated once for every value of the others.
 * @param specs The specifications of one type
 */
template <typename T>
void checkNamedOnce(std::vector<Genome::ScanSpec<T>> const &specs) {
    std::set<std::size_t> named;
    for(auto const &spec : specs) {
        Gem::Common::checkThat(
            named.insert(spec.index).second,
            "The parameter scan's parameter_options names ",
            Genome::CHANNEL_NAME<T>,
            " parameter ",
            spec.index,
            " twice; each parameter has one range"
        );
    }
}
} // namespace

/******************************************************************************/
/**
 * @brief Refuses settings that do not fit: the base's, a parameter specification that cannot be
 * parsed (an empty one scans every parameter within its bounds) or that names a parameter twice, a
 * scan mode that is none of the modes, a standard deviation that is not positive and finite and a flip
 * probability outside [0, 1].
 */
void GParameterScanSettings::check() const {
    GOptimizationAlgorithmSettings::check();
    if(not parameter_options.empty()) {
        // Throws if the specification cannot be parsed
        const Genome::ScanSpecs specs = Genome::parseScanSpecs(parameter_options);
        checkNamedOnce(specs.d);
        checkNamedOnce(specs.f);
        checkNamedOnce(specs.i);
        checkNamedOnce(specs.b);
    }
    Gem::Common::checkThat(
        std::ranges::contains(Gem::Common::Detail::enum_values_v<ScanMode>, scan_mode),
        "The parameter scan's scan_mode is ",
        Gem::Common::enumName(scan_mode),
        "; it is one of ",
        Gem::Common::enumNameList<ScanMode>()
    );
    Gem::Common::checkThat(
        scan_sigma > 0. && std::isfinite(scan_sigma),
        "The parameter scan's scan_sigma is ",
        scan_sigma,
        "; it is positive and finite"
    );
    Gem::Common::checkThat(
        scan_flip_probability >= 0. && scan_flip_probability <= 1.,
        "The parameter scan's scan_flip_probability is ",
        scan_flip_probability,
        "; it lies in [0, 1]"
    );
    submission.check();
}

/******************************************************************************/
namespace {
/**
 * @brief The scan of each active parameter of one channel within its bounds (a parameter without
 * bounds: its initialization range), with the step count of its full grid: GPP_DEFAULT_N_STEPS for floating
 * point, every value of an integer parameter, two for a boolean. An integer parameter that can take a
 * single value only is left out.
 *
 * @tparam T The value type of the channel
 * @param ch The layout of the channel
 * @return One specification per scanned parameter, addressed by its position in the channel
 */
template <typename T>
std::vector<Genome::ScanSpec<T>> specsFromBounds(Genome::ChannelLayout<T> const &ch) {
    std::vector<Genome::ScanSpec<T>> specs;
    for(std::size_t k = 0; k < ch.size(); ++k) {
        if(0 == ch.active[k]) {
            continue;
        }
        Genome::ScanSpec<T> spec{.index = k};
        if constexpr(std::is_same_v<T, bool>) {
            spec.lower_boundary = false;
            spec.upper_boundary = true;
            spec.n_steps = 2;
        }
        else {
            T const one_end = ch.fold[k] ? ch.lower[k] : ch.init_lower[k];
            T const other_end = ch.fold[k] ? ch.upper[k] : ch.init_upper[k];
            spec.lower_boundary = std::min(one_end, other_end);
            spec.upper_boundary = std::max(one_end, other_end);
            if constexpr(std::is_integral_v<T>) {
                auto const n_values = static_cast<std::int64_t>(spec.upper_boundary) -
                                      static_cast<std::int64_t>(spec.lower_boundary) + 1;
                if(n_values < 2) {
                    continue;
                }
                spec.n_steps = static_cast<std::size_t>(n_values);
            }
        }
        specs.push_back(spec);
    }
    return specs;
}

/**
 * @brief Appends a scanned parameter per specification, in the scan mode of the settings. On a grid,
 * it takes the grid's values (a boolean both values). Around the start, each one scatters around the
 * start individual's value: a numeric one with the standard deviation of the settings (a fraction of
 * the range of its specification, or in its own units; an integer one at least 0.5), reflected into
 * that range, a boolean one flipped with the flip probability of the settings.
 * @param axes The scanned parameters of one type
 * @param specs The specifications
 * @param settings The settings of the scan
 * @param start The start individual's values of type T
 * @param reflected Around the start: per position in the channel, whether a parameter is reflected
 *        into the range of its specification (empty: every one); one that is not is drawn unbounded
 */
template <typename T>
void appendAxes(
    std::vector<ScanAxis<T>> &axes,
    std::vector<Genome::ScanSpec<T>> const &specs,
    GParameterScanSettings const &settings,
    std::vector<T> const &start,
    std::vector<std::uint8_t> const &reflected
) {
    for(auto const &spec : specs) {
        ScanAxis<T> axis{.spec = spec, .mode = settings.scan_mode};
        if(ScanMode::GRID == settings.scan_mode) {
            Gem::Common::checkThat(
                axis.nPositions() >= 2,
                "A grid needs at least two values of a parameter; the parameter scan asks for ",
                axis.nPositions(),
                " of ",
                Genome::CHANNEL_NAME<T>,
                " parameter ",
                spec.index
            );
        }
        else if(ScanMode::AROUND_START == settings.scan_mode) {
            axis.centre = start.at(spec.index);
            if constexpr(std::is_same_v<T, bool>) {
                axis.spread = settings.scan_flip_probability;
            }
            else {
                double const range = static_cast<double>(spec.upper_boundary) -
                                     static_cast<double>(spec.lower_boundary);
                double const sigma =
                    settings.scan_sigma * (settings.scan_sigma_absolute ? 1. : range);
                axis.spread = std::is_integral_v<T> ? std::max(sigma, 0.5) : sigma;
                if(not reflected.empty() && 0 == reflected.at(spec.index)) {
                    axis.spec.lower_boundary = std::numeric_limits<T>::lowest();
                    axis.spec.upper_boundary = std::numeric_limits<T>::max();
                }
            }
        }
        axes.push_back(std::move(axis));
    }
}

/**
 * @brief Refuses specifications the individual cannot take: one that names a parameter beyond those
 * of its type, or whose range leaves the bounds of a bounded parameter (a floating-point range may end
 * on the upper bound, which the scan evaluates just below it). Without this, a point outside the bounds
 * would be evaluated at another point than the one asked for.
 * @param specs The specifications of one type
 * @param ch The layout of the individual's parameters of that type
 */
template <typename T>
void checkSpecsFit(
    std::vector<Genome::ScanSpec<T>> const &specs,
    Genome::ChannelLayout<T> const &ch
) {
    for(auto const &spec : specs) {
        Gem::Common::checkThat(
            spec.index < ch.size(),
            "The parameter scan names parameter ",
            spec.index,
            " of a type of which the individual has ",
            ch.size()
        );
        if constexpr(not std::is_same_v<T, bool>) {
            std::size_t const k = spec.index;
            auto const [low, high] = std::minmax(spec.lower_boundary, spec.upper_boundary);
            Gem::Common::checkThat(
                0 == ch.fold[k] || (low >= ch.lower[k] && high <= ch.upper[k]),
                "The parameter scan's range [",
                low,
                ", ",
                high,
                "] of parameter ",
                k,
                " leaves its bounds [",
                ch.lower[k],
                ", ",
                ch.upper[k],
                "]"
            );
        }
    }
}
} // namespace

/******************************************************************************/
/**
 * @brief Builds the parameters to be scanned from the setting parameter_options, in the mode the
 * setting scan_mode names, around the start individual (the first one) in mode AROUND_START: the run
 * state of a new run. Any existing parameter definitions are cleared. A specification the individual
 * cannot take is refused (checkSpecsFit()); around the start, every parameter is reflected into the
 * range of its specification.
 */
void GParameterScan::buildScanParameters_() {
    this->forEachAxisList_([](auto &axes) { axes.clear(); });
    simple_scan_items_ = 0;

    if(settings_.parameter_options.empty()) {
        this->buildScanParametersFromBounds_();
        return;
    }

    // A "simple scan" initializes whole individuals randomly; otherwise the specification names the
    // parameters to be scanned
    const Genome::ScanSpecs specs = Genome::parseScanSpecs(settings_.parameter_options);
    simple_scan_items_ = specs.simple_scan_items.value_or(0);
    if(0 != simple_scan_items_) {
        return;
    }
    auto const &start = *population().at(0);
    this->forEachAxisList_([&]<typename T>(std::vector<ScanAxis<T>> &axes) {
        checkSpecsFit(specs.of<T>(), start.layout()->template channel<T>());
        appendAxes(axes, specs.of<T>(), settings_, startValues<T>(start), {});
    });
}

/******************************************************************************/
/**
 * @brief Builds the parameters to be scanned without a specification of its own: every active
 * parameter of the first individual within its bounds, with DEFAULT_PAR_SCAN_POINTS points in the modes
 * that draw them, otherwise on its full grid. Around the start, a parameter without bounds is drawn
 * unbounded, with the standard deviation taken from its initialization range.
 */
void GParameterScan::buildScanParametersFromBounds_() {
    auto const &start = *population().at(0);
    // A scan that draws its points draws as many as the product of the step counts: the first
    // parameter takes DEFAULT_PAR_SCAN_POINTS draws, every other one draws once per visit, so each of the
    // DEFAULT_PAR_SCAN_POINTS points draws every parameter anew
    std::size_t first_n_steps = DEFAULT_PAR_SCAN_POINTS;
    this->forEachAxisList_([&]<typename T>(std::vector<ScanAxis<T>> &axes) {
        auto const &ch = start.layout()->template channel<T>();
        auto specs = specsFromBounds(ch);
        if(ScanMode::GRID != settings_.scan_mode) {
            for(auto &spec : specs) {
                spec.n_steps = std::exchange(first_n_steps, 1);
            }
        }
        appendAxes(axes, specs, settings_, startValues<T>(start), ch.fold);
    });
}

/******************************************************************************/
/**
 * @brief Retrieves the number of simple scans (or 0, if disabled).
 *
 * @return The configured number of simple scans, or 0 if simple-scan mode is disabled
 */
std::size_t GParameterScan::nSimpleScans() const {
    return simple_scan_items_;
}

/******************************************************************************/
/**
 * @brief Retrieves the number of points of the scan evaluated so far, in every mode.
 *
 * @return The count of points of the current optimization run, those without a result included
 */
std::size_t GParameterScan::nPointsEvaluated() const {
    return points_evaluated_;
}

/******************************************************************************/
/**
 * @brief Does some preparatory work before every start of a run.
 */
void GParameterScan::init() {
    // To be performed before any other action
    GOptimizationAlgorithmBase::init();

    n_open_gaps_ = 0;
}

/******************************************************************************/
/**
 * @brief Builds the run state of a new run: no point has been evaluated yet, and the last point
 * is still to come. A resumed run goes on with the count and the mark of the end of its checkpoint, so
 * that a scan that has ended is not repeated; the position of a grid scan lives in the parameter objects,
 * which the checkpoint carries.
 */
void GParameterScan::initRunState_() {
    GOptimizationAlgorithmBase::initRunState_();
    this->buildScanParameters_();
    points_evaluated_ = 0;
    cycle_logic_halt_ = false;
}

/******************************************************************************/
/**
 * @brief Resizes the population to the desired level and does some error checks.
 */
void GParameterScan::adjustPopulation_() {
    // Every slot starts as a copy of the first individual, so that the scan changes only the
    // parameters it scans; all other individuals given are discarded.
    this->resizePopulation_(1, SlotFill::CLONE);
    this->resizePopulation_(this->configuredPopulationSize(), SlotFill::CLONE);
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
