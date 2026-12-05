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
#include "common/GCommonMathHelperFunctionsT.hpp" // evenlySpaced()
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
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GBScanPar)     // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GInt32ScanPar) // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GDScanPar)     // NOLINT
GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GFScanPar)     // NOLINT

GEM_REGISTER_ARCHIVABLE(Gem::Geneva::OptimizationAlgorithms::GParameterScan) // NOLINT

namespace Gem::Geneva::OptimizationAlgorithms {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief Returns a set of boolean data items (always both false and true).
 *
 * The traversal of a grid scan is bounded by the size of the grid, not by n_steps, so a boolean
 * scan visits exactly these two values whatever step count its spec carries.
 *
 * @param n_steps The requested number of grid steps (unused for booleans, which always yield two values)
 * @param lower The lower scan boundary (unused for booleans)
 * @param upper The upper scan boundary (unused for booleans)
 * @return A vector containing the two boolean values {false, true}
 */
template <>
std::vector<bool> fillWithData<bool>(
    [[maybe_unused]] std::size_t n_steps,
    [[maybe_unused]] bool lower,
    [[maybe_unused]] bool upper
) {
    std::vector<bool> result;
    result.push_back(false);
    result.push_back(true);
    return result;
}

/******************************************************************************/
/**
 * @brief Returns a set of std::int32_t data items spread evenly over the inclusive scan interval.
 *
 * Like the float/double specializations, this honours n_steps: it generates exactly n_steps values
 * evenly spaced over [lower, upper] (endpoints included), each rounded to the nearest integer.
 * Note that for a small integer range with many steps, neighbouring grid points may round to the
 * same value (harmless, redundant evaluations).
 *
 * @param n_steps The number of grid points to generate (must be at least 2)
 * @param lower The (inclusive) lower scan boundary (first generated value)
 * @param upper The (inclusive) upper scan boundary (last generated value)
 * @return A vector of n_steps integer values evenly spaced over [lower, upper]
 */
template <>
std::vector<std::int32_t> fillWithData<std::int32_t>(
    std::size_t n_steps,
    std::int32_t lower,
    std::int32_t upper // inclusive
) {
    return Gem::Common::evenlySpaced(n_steps, lower, upper);
}

/******************************************************************************/
/**
 * @brief Returns a set of float data items spread evenly over the scan interval.
 *
 * @param n_steps The number of grid points to generate (must be at least 2)
 * @param lower The lower scan boundary (first generated value)
 * @param upper The upper scan boundary (last generated value)
 * @return A vector of n_steps float values evenly spaced over [lower, upper]
 */
template <>
std::vector<float> fillWithData<float>(std::size_t n_steps, float lower, float upper) {
    return Gem::Common::evenlySpaced(n_steps, lower, upper);
}

/******************************************************************************/
/**
 * @brief Returns a set of double data items spread evenly over the scan interval (common's
 * evenlySpaced()).
 *
 * @param n_steps The number of grid points to generate (must be at least 2)
 * @param lower The lower scan boundary (first generated value)
 * @param upper The upper scan boundary (last generated value)
 * @return A vector of n_steps double values evenly spaced over [lower, upper]
 * @throws gem_exception if n_steps < 2
 */
template <>
std::vector<double> fillWithData<double>(std::size_t n_steps, double lower, double upper) {
    return Gem::Common::evenlySpaced(n_steps, lower, upper);
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
// The concrete scan-parameter classes (GBScanPar, GInt32ScanPar, GDScanPar, GFScanPar) are fully
// defined header-side via the GScanParT CRTP helper (construction, cloning and the default constructor
// are all inherited / generated). Only their GEM_REGISTER_ARCHIVABLE registrations live in this
// translation unit (see the top of the file).

/******************************************************************************/
/**
 * @brief A simple output operator for parSet objects, mostly meant for debugging.
 *
 * @param os The output stream to write the human-readable representation to
 * @param p_s The parSet object whose boolean, integer, float and double parameters are printed
 * @return A reference to the output stream os, to allow chaining
 */
std::ostream &operator<<(std::ostream &os, const parSet &p_s) {
    os << "###########################################################" << '\n'
       << "# New parSet object:" << '\n';

    // Each entry is printed as "position:value".

    // Boolean data
    if(not p_s.bParVec.empty()) {
        os << "# Boolean data" << '\n';
        for(auto cit = p_s.bParVec.begin(); cit != p_s.bParVec.end(); ++cit) {
            os << cit->pos << ":" << (cit->value ? "true" : "false");
            if(cit + 1 != p_s.bParVec.end()) {
                os << ", ";
            }
        }
        os << '\n';
    }

    // std::int32_t data
    if(not p_s.iParVec.empty()) {
        os << "# std::int32_t data" << '\n';
        for(auto cit = p_s.iParVec.begin(); cit != p_s.iParVec.end(); ++cit) {
            os << cit->pos << ":" << cit->value;
            if(cit + 1 != p_s.iParVec.end()) {
                os << ", ";
            }
        }
        os << '\n';
    }

    // float data
    if(not p_s.fParVec.empty()) {
        os << "# float data" << '\n';
        for(auto cit = p_s.fParVec.begin(); cit != p_s.fParVec.end(); ++cit) {
            os << cit->pos << ":" << cit->value;
            if(cit + 1 != p_s.fParVec.end()) {
                os << ", ";
            }
        }
        os << '\n';
    }

    // double data
    if(not p_s.dParVec.empty()) {
        os << "# double data" << '\n';
        for(auto cit = p_s.dParVec.begin(); cit != p_s.dParVec.end(); ++cit) {
            os << cit->pos << ":" << cit->value;
            if(cit + 1 != p_s.dParVec.end()) {
                os << ", ";
            }
        }
        os << '\n';
    }

    return os;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief The default constructor. A parameter scan needs no stall iterations: its maximum number of
 * them is DEFAULTMAXPARSCANSTALLIT (the default of its configuration file as well).
 */
GParameterScan::GParameterScan() {
    settings_.max_stall_iterations = DEFAULTMAXPARSCANSTALLIT;
}

/******************************************************************************/
/**
 * @brief The nominal size of the population: the setting population_size.
 *
 * @return The nominal size of the population
 */
std::size_t GParameterScan::defaultPopulationSize_() const {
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
    // The members are copied through localMembers_(); the scan parameters are deep-cloned.
    Gem::Common::g_load_members(this->localMembers_(), cp.localMembers_());
}

/******************************************************************************/
/**
 * @brief Resets the settings of this population to what was configured when
 * the optimize()-call was issued.
 */
void GParameterScan::resetToOptimizationStart_() {
    // Reset b_cnt_, int32_cnt_, d_cnt_ and f_cnt_
    this->resetParameterObjects();

    // Reset the custom halt criterion
    cycle_logic_halt_ = false;

    // No scans have been peformed so far
    scans_performed_ = 0;

    // Make sure we start with a fresh central vector of parameter objects
    this->clearAllParVec();

    // There is no more work to be done here, so we simply call the
    // function of the parent class
    GOptimizationAlgorithmBase::resetToOptimizationStart_();
}

/******************************************************************************/
/**
 * @brief The actual business logic to be performed during each iteration. Returns the best achieved fitness.
 *
 * @return A tuple holding the best raw and transformed fitness achieved this iteration
 */
std::tuple<double, double> GParameterScan::cycleLogic_() {
    // Apply all necessary modifications to individuals
    if(0 == simple_scan_items_) { // We have been asked to deal with specific parameters
        updateSelectedParameters();
    }
    else { // We have been asked to randomly initialize the individuals a given number of times
        randomInitPopulation();
    }

    // Trigger value calculation for all individuals
    // This function is purely virtual and needs to be
    // re-implemented in derived classes
    evaluatePopulation_();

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
    std::size_t left = 0;
    if(0 == simple_scan_items_) {
        std::size_t n_sets = 1;
        std::size_t current = 0;
        for(const auto &par : all_par_cnt_) {
            current += par->getCurrentItemPos() * n_sets;
            n_sets *= par->getNPositions();
        }
        left = n_sets > current ? n_sets - current : 0;
    }
    else {
        left = simple_scan_items_ > scans_performed_ ? simple_scan_items_ - scans_performed_ : 0;
    }
    return static_cast<std::uint64_t>(std::min(this->getDefaultPopulationSize(), left));
}

/******************************************************************************/
/**
 * @brief Adds new values to the population's individuals. Note that this function
 * may resize the population and set the default population size, if there
 * is no sufficient number of data sets to be evaluated left.
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent per-item scan-population procedure: for each individual, fill the four typed parameter channels (bool/int32/float/double) from the parSet, snap floating-point grid endpoints into the genome's half-open bounds, write back, then advance/terminate the scan loop; the channels and the loop-continuation logic are tightly coupled around the same work item
void GParameterScan::updateSelectedParameters() {
    std::size_t ind_pos = 0;

    while(true) {
        //------------------------------------------------------------------------
        // Retrieve a work item (all parameters are addressed positionally)
        std::shared_ptr<parSet> const p_s = getParameterSet();

        {
            // Fill the parameter set data into the current individual.
            // Read/write the parameter values through the genome-agnostic value channels.
            auto &ind = (*population().at(ind_pos));

            // Retrieve the parameter vectors (empty for a type the genome does not have)
            auto const values = [&ind]<typename T>(std::type_identity<T>) {
                return ind.countParameters<T>() > 0 ? ind.parameterValues<T>() : std::vector<T>{};
            };
            auto b_data = values(std::type_identity<bool>{});
            auto i_data = values(std::type_identity<std::int32_t>{});
            auto f_data = values(std::type_identity<float>{});
            auto d_data = values(std::type_identity<double>{});

            // Add the data items from the parSet object to the vectors

            // 1) For boolean data
            for(const auto &b_par : p_s->bParVec) {
                GParameterScan::addDataPoint<bool>(b_par, b_data);
            }

            // 2) For std::int32_t data
            for(const auto &i_par : p_s->iParVec) {
                GParameterScan::addDataPoint<std::int32_t>(i_par, i_data);
            }

            // 3) For float values
            for(const auto &f_par : p_s->fParVec) {
                GParameterScan::addDataPoint<float>(f_par, f_data);
            }

            // 4) For double values
            for(const auto &d_par : p_s->dParVec) {
                GParameterScan::addDataPoint<double>(d_par, d_data);
            }

            // A floating-point scan grid is generated over the CLOSED interval [lower, upper] the user
            // requested, which lies within the parameter's bounds (checkSpecsFit()), but a bounded genome
            // parameter is half-open [lower, upper) -- so a grid endpoint sitting exactly on a parameter's
            // upper bound is not a representable value and an external write would (correctly) reject it.
            // Snap such an endpoint to the largest representable value just inside the bound, so a "scan up
            // to the boundary" samples the boundary instead of throwing. Unbounded parameters report
            // ±max() bounds, so they are left untouched.
            const auto snap_half_open = [](auto &data, const auto &l, const auto &u) {
                for(std::size_t k = 0; k < data.size(); ++k) {
                    if(data[k] >= u[k]) {
                        data[k] = std::nextafter(u[k], l[k]);
                    }
                }
            };
            std::vector<double> d_lo;
            std::vector<double> d_hi;
            ind.boundaries<double>(d_lo, d_hi);
            snap_half_open(d_data, d_lo, d_hi);
            std::vector<float> f_lo;
            std::vector<float> f_hi;
            ind.boundaries<float>(f_lo, f_hi);
            snap_half_open(f_data, f_lo, f_hi);

            // Copy the data back into the individual
            ind.assignValueVector<bool>(b_data);
            ind.assignValueVector<std::int32_t>(i_data);
            ind.assignValueVector<float>(f_data);
            ind.assignValueVector<double>(d_data);
        }

        // We were successful
        cycle_logic_halt_ = false;

        //------------------------------------------------------------------------
        // Make sure we continue with the next parameter set in the next iteration
        if(not this->switchToNextParameterSet()) {
            // Let the audience know that the optimization may be stopped
            this->cycle_logic_halt_ = true;

            // Reset all parameter objects for the next run (if desired)
            this->resetParameterObjects();

            // Resize the population, so we only have modified individuals
            population().resize(ind_pos + 1);

            // Terminate the loop
            break;
        }

        //------------------------------------------------------------------------
        // We do not want to exceed the boundaries of the population
        if(++ind_pos >= this->getDefaultPopulationSize()) {
            break;
        }
    }
}

/******************************************************************************/
/**
 * @brief Randomly (re-)initializes the population's individuals (simple-scan mode).
 *
 * Fills as many individuals as the population holds, counting each one in scans_performed_, until the
 * requested overall number of random scans (simple_scan_items_) has been reached. When the target is
 * hit mid-population the population is trimmed to exactly the individuals initialized this iteration, so
 * the count is exact and no stale (un-initialized) clone is left behind -- mirroring the grid path's
 * resize semantics in updateSelectedParameters().
 */
void GParameterScan::randomInitPopulation() {
    std::size_t ind_pos = 0;

    while(true) {
        // Randomly (re-)initialize the current individual, which marks it due for evaluation.
        population().at(ind_pos)->randomInit(activityMode::ACTIVEONLY);

        // Count this initialized work item.
        ++scans_performed_;

        // We were successful
        cycle_logic_halt_ = false;

        //------------------------------------------------------------------------
        // Stop once the requested overall number of random scans has been performed. ind_pos still
        // points at the individual just initialized, so keep exactly [0 .. ind_pos].
        if(scans_performed_ >= simple_scan_items_) {
            // Let the audience know that the optimization may be stopped
            this->cycle_logic_halt_ = true;

            // Reset all parameter objects for the next run (if desired)
            this->resetParameterObjects();

            // Resize the population, so we only have modified individuals
            population().resize(ind_pos + 1);

            // Terminate the loop
            break;
        }

        //------------------------------------------------------------------------
        // We do not want to exceed the boundaries of the population -- stop if we have reached the end
        // of the population (the next iteration fills the rest).
        if(++ind_pos >= this->getDefaultPopulationSize()) {
            break;
        }
    }
}

/******************************************************************************/
/**
 * @brief Resets all parameter objects (booleans, integers, floats and doubles) to their start position.
 */
void GParameterScan::resetParameterObjects() {
    for(const auto &p : b_cnt_) {
        p->resetPosition();
    }
    for(const auto &p : int32_cnt_) {
        p->resetPosition();
    }
    for(const auto &p : f_cnt_) {
        p->resetPosition();
    }
    for(const auto &p : d_cnt_) {
        p->resetPosition();
    }
    // simple_scan_items_ is NOT reset here: it is read from the setting parameter_options at the
    // start of a new run and must survive across resetParameterObjects() calls within that run.
}

/******************************************************************************/
/**
 * @brief Retrieves a parameter set by filling the current parameter combinations
 * into a parSet object.
 *
 * @return A shared pointer to a freshly filled parSet object holding the current parameter values
 */
std::shared_ptr<parSet> GParameterScan::getParameterSet() {
    // Create a new parSet object
    auto result = std::make_shared<parSet>();

    const auto append = [this](const auto &scan_par_cnt, auto &target_vec) {
        using single_t = std::remove_reference_t<decltype(target_vec)>::value_type;
        for(const auto &scan_par : scan_par_cnt) {
            target_vec.push_back(
                single_t{
                    scan_par->getCurrentItem(gr_), // value
                    scan_par->getVarIndex()        // position
                }
            );
        }
    };
    append(b_cnt_, result->bParVec);
    append(int32_cnt_, result->iParVec);
    append(f_cnt_, result->fParVec);
    append(d_cnt_, result->dParVec);

    return result;
}

/******************************************************************************/
/**
 * @brief Switches to the next parameter set.
 *
 * @return A boolean indicating whether there indeed is a following
 * parameter set (true) or whether we have reached the end of the
 * collection (false)
 */
bool GParameterScan::switchToNextParameterSet() {
    // Nothing to advance through (e.g. a spec that yielded no scanned parameters) -- treat it as
    // "all combinations exhausted" rather than dereferencing an empty vector.
    if(all_par_cnt_.empty()) {
        return false;
    }

    auto it = all_par_cnt_.begin();

    // Switch to the next parameter set
    while(true) {
        if((*it)->goToNextItem()) { // Will trigger if a warp has occurred
            if(it + 1 == all_par_cnt_.end()) {
                return false; // All possible combinations were found
            }
            ++it; // Try the next parameter object
        }
        else {
            return true; // We have successfully switched to the next parameter set
        }
    }
}

/******************************************************************************/
/**
 * @brief Fills all parameter objects (booleans, integers, floats, doubles) into the central
 * all_par_cnt_ vector for unified handling.
 */
void GParameterScan::fillAllParVec() {
    // 1) For boolean objects
    for(const auto &item_ptr : b_cnt_) {
        all_par_cnt_.push_back(item_ptr);
    }
    // 2) For std::int32_t objects
    for(const auto &item_ptr : int32_cnt_) {
        all_par_cnt_.push_back(item_ptr);
    }
    // 3) For float objects
    for(const auto &item_ptr : f_cnt_) {
        all_par_cnt_.push_back(item_ptr);
    }
    // 4) For double objects
    for(const auto &item_ptr : d_cnt_) {
        all_par_cnt_.push_back(item_ptr);
    }
}

/******************************************************************************/
/**
 * @brief Clears the central all_par_cnt_ vector.
 */
void GParameterScan::clearAllParVec() {
    all_par_cnt_.clear();
}

/******************************************************************************/
/**
 * @brief A custom halt criterion for the optimization, allowing to stop the loop
 * when no items are left to be scanned.
 *
 * @return true if the scan has exhausted all parameter sets and should terminate, false otherwise
 */
bool GParameterScan::customHalt_() const {
    if(this->cycle_logic_halt_) {
        GEM_LOGGER << "Terminating the loop as no items are left to be" << '\n'
                   << "processed in parameter scan." << '\n'
                   << GEM_LOGGING;
        return true;
    }
    return false;
}

/******************************************************************************/
/**
 * @brief Adds local configuration options to a GParserBuilder object.
 *
 * @param gpb The GParserBuilder object to which configuration options should be added
 */
void GParameterScan::addConfigurationOptions_(Gem::Common::GParserBuilder &gpb) {
    GOptimizationAlgorithmBase::addConfigurationOptions_(gpb);
    Gem::Common::registerFileSettings(gpb, settings_);
}

/******************************************************************************/
/**
 * @brief Triggers fitness calculation of a number of individuals by delegating work to the process
 * consumer.
 *
 * Items are evaluated up to a maximum position in the vector. Note that we always start the
 * evaluation with the first item in the vector. Throws if not every work item returned or if
 * any returned item carried errors.
 */
void GParameterScan::evaluatePopulation_() {
    using namespace Gem::Courtier;

    GEM_DEBUG_CHECK(
        std::ranges::all_of(population(), [](auto const &p) { return p->is_due_for_processing(); }),
        "an individual is not due for processing"
    );

    //--------------------------------------------------------------------------------
    // Submit all work items and wait for their return

    // An incomplete or errored return cannot be accepted in a parameter scan: the strict submission
    // policy (getSubmissionPolicy_()) ends the run then.
    this->workOnPopulation(0, population().size());
}

/******************************************************************************/
/**
 * @brief Refuses settings that do not fit: the base's, a parameter specification that cannot be
 * parsed (an empty one scans every parameter within its bounds), a scan mode that is none of the
 * modes, a standard deviation that is not positive and finite and a flip probability outside [0, 1].
 */
void GParameterScanSettings::check() const {
    GOptimizationAlgorithmSettings::check();
    if(not parameter_options.empty()) {
        // Throws if the specification cannot be parsed
        static_cast<void>(Genome::GParameterPropertyParser(parameter_options));
    }
    Gem::Common::checkThat(
        std::ranges::contains(Gem::Common::numeric_enum_values_v<ScanMode>, scan_mode),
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
}

/******************************************************************************/
namespace {
/**
 * @brief The scan of each active parameter of one channel within its bounds (a parameter without
 * bounds: its initialization range), with the step count of its full grid: GPP_DEF_NSTEPS for floating
 * point, every value of an integer parameter, two for a boolean. An integer parameter that can take a
 * single value only is left out.
 *
 * @tparam T The value type of the channel
 * @param ch The layout of the channel
 * @return One specification per scanned parameter, addressed by its position in the channel
 */
template <typename T>
std::vector<Genome::parPropSpec<T>> specsFromBounds(Genome::ChannelLayout<T> const &ch) {
    std::vector<Genome::parPropSpec<T>> specs;
    for(std::size_t k = 0; k < ch.size(); ++k) {
        if(0 == ch.active[k]) {
            continue;
        }
        Genome::parPropSpec<T> spec;
        spec.index = k;
        spec.nSteps = Genome::GPP_DEF_NSTEPS;
        if constexpr(std::is_same_v<T, bool>) {
            spec.lowerBoundary = false;
            spec.upperBoundary = true;
            spec.nSteps = 2;
        }
        else {
            T const one_end = ch.fold[k] ? ch.lower[k] : ch.init_lower[k];
            T const other_end = ch.fold[k] ? ch.upper[k] : ch.init_upper[k];
            spec.lowerBoundary = std::min(one_end, other_end);
            spec.upperBoundary = std::max(one_end, other_end);
            if constexpr(std::is_integral_v<T>) {
                auto const n_values = static_cast<std::int64_t>(spec.upperBoundary) -
                                      static_cast<std::int64_t>(spec.lowerBoundary) + 1;
                if(n_values < 2) {
                    continue;
                }
                spec.nSteps = static_cast<std::size_t>(n_values);
            }
        }
        specs.push_back(spec);
    }
    return specs;
}

/**
 * @brief The start individual's values of one type
 * @param ind The start individual
 * @return Its values of type T (none if it has no parameter of this type)
 */
template <typename T>
std::vector<T> startValues(Genome::GGenome const &ind) {
    return ind.countParameters<T>() > 0 ? ind.parameterValues<T>() : std::vector<T>{};
}

/**
 * @brief Appends a scan parameter per specification, in the scan mode of the settings. Around the
 * start, each one scatters around the start individual's value: a numeric one with the standard
 * deviation of the settings (a fraction of the range of its specification, or in its own units; an
 * integer one at least 0.5), reflected into that range, a boolean one flipped with the flip
 * probability of the settings.
 * @param cnt The scan parameters of one type
 * @param specs The specifications
 * @param settings The settings of the scan
 * @param start The start individual's values of type T
 * @param reflected Around the start: per position in the channel, whether a parameter is reflected
 *        into the range of its specification (empty: every one); one that is not is drawn unbounded
 */
template <typename scan_par_type, typename T>
void appendScanParameters(
    std::vector<std::shared_ptr<scan_par_type>> &cnt,
    std::vector<Genome::parPropSpec<T>> const &specs,
    GParameterScanSettings const &settings,
    std::vector<T> const &start,
    std::vector<std::uint8_t> const &reflected
) {
    for(auto const &spec : specs) {
        if(ScanMode::AROUND_START != settings.scan_mode) {
            cnt.push_back(std::make_shared<scan_par_type>(spec, settings.scan_mode));
            continue;
        }
        auto const centre = static_cast<T>(start.at(spec.index));
        if constexpr(std::is_same_v<T, bool>) {
            cnt.push_back(
                std::make_shared<scan_par_type>(
                    spec,
                    ScanMode::AROUND_START,
                    centre,
                    settings.scan_flip_probability
                )
            );
        }
        else {
            double const range =
                static_cast<double>(spec.upperBoundary) - static_cast<double>(spec.lowerBoundary);
            double const sigma = settings.scan_sigma * (settings.scan_sigma_absolute ? 1. : range);
            double const spread = std::is_integral_v<T> ? std::max(sigma, 0.5) : sigma;
            auto drawn = spec;
            if(not reflected.empty() && 0 == reflected.at(spec.index)) {
                drawn.lowerBoundary = std::numeric_limits<T>::lowest();
                drawn.upperBoundary = std::numeric_limits<T>::max();
            }
            cnt.push_back(
                std::make_shared<scan_par_type>(drawn, ScanMode::AROUND_START, centre, spread)
            );
        }
    }
}

/**
 * @brief The specifications of one type a parser holds
 * @param ppp The parser
 * @return Its specifications of type T
 */
template <typename T>
std::vector<Genome::parPropSpec<T>> specsOf(Genome::GParameterPropertyParser const &ppp) {
    auto const [begin, end] = ppp.getIterators<T>();
    return {begin, end};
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
    std::vector<Genome::parPropSpec<T>> const &specs,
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
            auto const [low, high] = std::minmax(spec.lowerBoundary, spec.upperBoundary);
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

/**
 * @brief Appends a scan parameter per specification, refusing one the individual cannot take
 * (checkSpecsFit()); around the start, every one is reflected into the range of its specification
 * @param cnt The scan parameters of one type
 * @param specs The specifications
 * @param ch The layout of the individual's parameters of that type
 * @param settings The settings of the scan
 * @param start The start individual's values of type T
 */
template <typename scan_par_type, typename T>
void appendCheckedScanParameters(
    std::vector<std::shared_ptr<scan_par_type>> &cnt,
    std::vector<Genome::parPropSpec<T>> const &specs,
    Genome::ChannelLayout<T> const &ch,
    GParameterScanSettings const &settings,
    std::vector<T> const &start
) {
    checkSpecsFit(specs, ch);
    appendScanParameters(cnt, specs, settings, start, {});
}
} // namespace

/******************************************************************************/
/**
 * @brief Builds the parameters to be scanned from the setting parameter_options, in the mode the
 * setting scan_mode names, around the start individual (the first one) in mode around_start: the run
 * state of a new run. Any existing parameter definitions are cleared.
 */
void GParameterScan::buildScanParameters_() {
    d_cnt_.clear();
    f_cnt_.clear();
    int32_cnt_.clear();
    b_cnt_.clear();
    simple_scan_items_ = 0;

    if(settings_.parameter_options.empty()) {
        this->buildScanParametersFromBounds_();
        return;
    }

    // A "simple scan" initializes whole individuals randomly; otherwise the specification names the
    // parameters to be scanned
    Genome::GParameterPropertyParser const ppp(settings_.parameter_options);
    simple_scan_items_ = ppp.getNSimpleScanItems();
    if(0 == simple_scan_items_) {
        auto const &start = *population().at(0);
        const Genome::GGenomeLayout &layout = *start.getLayout();
        appendCheckedScanParameters(
            d_cnt_,
            specsOf<double>(ppp),
            layout.d,
            settings_,
            startValues<double>(start)
        );
        appendCheckedScanParameters(
            f_cnt_,
            specsOf<float>(ppp),
            layout.f,
            settings_,
            startValues<float>(start)
        );
        appendCheckedScanParameters(
            int32_cnt_,
            specsOf<std::int32_t>(ppp),
            layout.i,
            settings_,
            startValues<std::int32_t>(start)
        );
        appendCheckedScanParameters(
            b_cnt_,
            specsOf<bool>(ppp),
            layout.b,
            settings_,
            startValues<bool>(start)
        );
    }
}

/******************************************************************************/
/**
 * @brief Builds the parameters to be scanned without a specification of its own: every active
 * parameter of the first individual within its bounds, with DEFAULTPARSCANPOINTS points in the modes
 * that draw them, otherwise on its full grid. Around the start, a parameter without bounds is drawn
 * unbounded, with the standard deviation taken from its initialization range.
 */
void GParameterScan::buildScanParametersFromBounds_() {
    auto const &start = *population().at(0);
    const Genome::GGenomeLayout &layout = *start.getLayout();
    auto d_specs = specsFromBounds(layout.d);
    auto f_specs = specsFromBounds(layout.f);
    auto i_specs = specsFromBounds(layout.i);
    auto b_specs = specsFromBounds(layout.b);

    // A scan that draws its points draws as many as the product of the step counts: the first
    // parameter takes DEFAULTPARSCANPOINTS draws, every other one draws once per visit, so each of the
    // DEFAULTPARSCANPOINTS points draws every parameter anew
    if(ScanMode::GRID != settings_.scan_mode) {
        std::size_t first_n_steps = DEFAULTPARSCANPOINTS;
        const auto set_draws = [&first_n_steps](auto &specs) {
            for(auto &spec : specs) {
                spec.nSteps = std::exchange(first_n_steps, 1);
            }
        };
        set_draws(d_specs);
        set_draws(f_specs);
        set_draws(i_specs);
        set_draws(b_specs);
    }
    appendScanParameters(d_cnt_, d_specs, settings_, startValues<double>(start), layout.d.fold);
    appendScanParameters(f_cnt_, f_specs, settings_, startValues<float>(start), layout.f.fold);
    appendScanParameters(
        int32_cnt_,
        i_specs,
        settings_,
        startValues<std::int32_t>(start),
        layout.i.fold
    );
    appendScanParameters(b_cnt_, b_specs, settings_, startValues<bool>(start), layout.b.fold);
}

/******************************************************************************/
/**
 * @brief Retrieves the number of simple scans (or 0, if disabled).
 *
 * @return The configured number of simple scans, or 0 if simple-scan mode is disabled
 */
std::size_t GParameterScan::getNSimpleScans() const {
    return simple_scan_items_;
}

/******************************************************************************/
/**
 * @brief Retrieves the number of simple scans performed so far.
 *
 * @return The count of simple scans completed in the current optimization run
 */
std::size_t GParameterScan::getNScansPerformed() const {
    return scans_performed_;
}

/******************************************************************************/
/**
 * @brief Does some preparatory work before every start of a run.
 */
void GParameterScan::init() {
    // To be performed before any other action
    GOptimizationAlgorithmBase::init();

    // Reset the custom halt criterion
    cycle_logic_halt_ = false;

    // Make sure we start with a fresh central vector of parameter objects
    this->clearAllParVec();

    // Copy all parameter objects to the central vector for easier handling
    this->fillAllParVec();
}

/******************************************************************************/
/**
 * @brief Builds the run state of a new run: no random scans have been performed yet. A resumed run goes
 * on with the count of its checkpoint; the position of a grid scan lives in the parameter objects, which
 * the checkpoint carries.
 */
void GParameterScan::initRunState_() {
    GOptimizationAlgorithmBase::initRunState_();
    this->buildScanParameters_();
    scans_performed_ = 0;
}

/******************************************************************************/
/**
 * @brief Does any necessary finalization work.
 */
void GParameterScan::finalize() {
    // Last action
    GOptimizationAlgorithmBase::finalize();
}

/******************************************************************************/
/**
 * @brief Retrieve a GPersonalityTraits object belonging to this algorithm.
 *
 * @return A shared pointer to a new GPositionPersonalityTraits object
 */
std::shared_ptr<GPersonalityTraits> GParameterScan::getPersonalityTraits_() const {
    return std::make_shared<personality_traits_type>();
}

/******************************************************************************/
/**
 * @brief Resizes the population to the desired level and does some error checks.
 */
void GParameterScan::adjustPopulation_() {
    // Every slot starts as a copy of the first individual, so that the scan changes only the
    // parameters it scans; all other individuals given are discarded.
    this->resizePopulation_(1, SlotFill::CLONE);
    this->resizePopulation_(this->getDefaultPopulationSize(), SlotFill::CLONE);
}

/******************************************************************************/

} /* namespace Gem::Geneva::OptimizationAlgorithms */
