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

#include "geneva/individuals/GDelayIndividual.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "hap/GRandomLeasePool.hpp"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <random>
#include <thread>
#include <tuple>
#include <vector>

namespace Gem::Geneva::Individuals {

/******************************************************************************/
/**
 * The default constructor. Intentionally private -- needed only for (de-)serialization.
 */
GDelayIndividual::GDelayIndividual() = default;

/******************************************************************************/
/**
 * @brief The actual fitness calculation takes place here.
 *
 * Sleeps for either a fixed or a random amount of time (to emulate an expensive evaluation),
 * optionally throws with a configured likelihood, and returns a random value -- no real
 * optimization is performed.
 *
 * @return A one-element vector holding the random value
 */
std::vector<double> GDelayIndividual::evaluate() {
    // The candidate holds no RNG of its own -- lease a proxy for this evaluation's random draws.
    const auto gr_lease = Gem::Hap::randomLeasePool().acquire();
    Gem::Hap::GRandomBase &gr = *gr_lease;

    std::uniform_real_distribution<double> uniform_real_distribution;

    if(sleep_randomly_) {
        // Calculate the sleep time
        double const sleep_time = uniform_real_distribution(
            gr,
            std::uniform_real_distribution<double>::param_type(
                std::get<0>(rand_sleep_boundaries_),
                std::get<1>(rand_sleep_boundaries_)
            )
        );

        std::chrono::duration<double> const random_sleep_time(sleep_time);

        // Sleep for a random amount of time in a given time window
        std::this_thread::sleep_for(random_sleep_time);
    }
    else {
        // Sleep for a fixed amount of time
        std::this_thread::sleep_for(std::chrono::duration<double>(fixed_sleep_time_));
    }

    // Throw if we were asked to do so
    if(may_crash_ &&
       uniform_real_distribution(gr, std::uniform_real_distribution<double>::param_type(0., 1.)) <
           throw_likelihood_) {
        throw fitnessException();
    }

    // Return a random value - we do not perform any real optimization
    return {
        uniform_real_distribution(gr, std::uniform_real_distribution<double>::param_type(0., 1.))
    };
}

/******************************************************************************/
/**
 * @brief Retrieval of the current value of the fixed_sleep_time_ variable.
 *
 * @return The current fixed sleep time, expressed as a duration in seconds
 */
std::chrono::duration<double> GDelayIndividual::getFixedSleepTime() const {
    return std::chrono::duration<double>(fixed_sleep_time_);
}

/******************************************************************************/
/**
 * @brief Sets the fixed sleep-time to a user-defined value.
 *
 * @param sleep_time The desired fixed sleep time, as a duration in seconds (and fractions thereof)
 */
void GDelayIndividual::setFixedSleepTime(const std::chrono::duration<double> &sleep_time) {
    fixed_sleep_time_ = sleep_time.count();
}

/******************************************************************************/
/**
 * @brief Indicate that the fitness function may crash at the end of the sleep time, and set the likelihood for such a crash.
 *
 * @param may_crash If true, the fitness function may throw at the end of the sleep time
 * @param throw_probability The probability of a throw, enforced into the range [0, 1] (0 = never, 1 = always)
 */
void GDelayIndividual::setMayCrash(bool may_crash, double throw_probability) {
    may_crash_ = may_crash;

    // Enforce a throw_probability in the allowed value range
    throw_likelihood_ = Gem::Common::enforceRangeConstraint(
        throw_probability,
        0.,
        1.,
        "GDelayIndividual::setMayCrash()"
    );
}

/******************************************************************************/
/**
 * @brief Check whether the fitness function may crash at the end of the sleep time.
 *
 * @return true if the fitness function is configured to possibly throw, false otherwise
 */
bool GDelayIndividual::getMayCrash() const {
    return may_crash_;
}

/******************************************************************************/
/**
 * @brief Check the likelihood for a crash at the end of the sleep time.
 *
 * @return The configured throw probability, in the range [0, 1]
 */
double GDelayIndividual::getCrashLikelihood() const {
    return throw_likelihood_;
}

/******************************************************************************/
/**
 * @brief Indicates that the fitness function should sleep for a random time within a given window.
 *
 * @param sleep_randomly If true, the fitness function sleeps a random amount of time; if false, it uses the fixed sleep time
 * @param rand_sleep_boundaries A (lower, upper) tuple bounding the random sleep period, in seconds; must satisfy 0 <= lower < upper
 */
void GDelayIndividual::setRandomSleep(
    bool sleep_randomly,
    std::tuple<double, double> rand_sleep_boundaries
) {
    sleep_randomly_ = sleep_randomly;

    // Enforce that the sanity of the lower and upper boundaries
    if(std::get<0>(rand_sleep_boundaries) < 0. ||
       std::get<0>(rand_sleep_boundaries) >= std::get<1>(rand_sleep_boundaries)) {
        throw Gem::Common::gem_exception(
            Gem::Common::g_error_streamer()
            << "Got invalid boundaries for the sleep time: " << std::get<0>(rand_sleep_boundaries)
            << " / " << std::get<1>(rand_sleep_boundaries) << '\n'
        );
    }

    rand_sleep_boundaries_ = std::move(rand_sleep_boundaries);
}

/******************************************************************************/
/**
 * @brief Checks whether the fitness function has a random sleep schedule.
 *
 * @return true if random sleeping is enabled, false if a fixed sleep time is used
 */
bool GDelayIndividual::getMaySleepRandomly() const {
    return sleep_randomly_;
}

/******************************************************************************/
/**
 * @brief Retrieves the time window for random sleeps.
 *
 * @return A (lower, upper) tuple bounding the random sleep period, in seconds
 */
std::tuple<double, double> GDelayIndividual::getSleepWindow() const {
    return rand_sleep_boundaries_;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////

/******************************************************************************/
/**
 * @brief Parses the textual "delays" list of a Config into (seconds, milliseconds) tuples.
 *
 * @param c The Config whose "delays" string field is parsed
 * @return A vector of (seconds, milliseconds) tuples, one per delay in the list
 */
std::vector<std::tuple<unsigned int, unsigned int>>
GDelayIndividual::parseSleepTimes(const Config &c) {
    return Gem::Common::stringToUIntTupleVec(c.delays);
}

/******************************************************************************/
/**
 * @brief Converts a (seconds, milliseconds) tuple to a chrono duration.
 *
 * @param time_tuple A tuple of (seconds, milliseconds) in unsigned int format
 * @return The combined duration, expressed in seconds (as a double-based duration)
 */
std::chrono::duration<double>
GDelayIndividual::tupleToTime(const std::tuple<unsigned int, unsigned int> &time_tuple) {
    std::chrono::duration<double> const t =
        std::chrono::seconds(Gem::Common::narrow<long>(std::get<0>(time_tuple))) +
        std::chrono::milliseconds(Gem::Common::narrow<long>(std::get<1>(time_tuple)));

    return t;
}

/******************************************************************************/
/**
 * @brief Builds a configured delay individual for one fixed sleep time.
 *
 * The genome is n_variables unbounded double parameters (structure only) -- pure transport ballast for
 * the overhead measurement, carrying no adaptor (the measuring program registers the one it wants).
 *
 * @param c The Config supplying crash, random-sleep and n_variables settings for the new individual
 * @param sleep_time The fixed sleep time assigned to the new individual, as a duration in seconds
 * @return A shared pointer to the newly created and configured GDelayIndividual
 */
std::shared_ptr<GDelayIndividual>
GDelayIndividual::create(const Config &c, const std::chrono::duration<double> &sleep_time) {
    auto p = std::make_shared<GDelayIndividual>();

    p->setFixedSleepTime(sleep_time);
    p->setMayCrash(c.may_crash, c.throw_probability);
    p->setRandomSleep(
        c.sleep_randomly,
        std::tuple<double, double>(c.lower_rand_sleep_boundary, c.upper_rand_sleep_boundary)
    );

    Genome::GGenomeBuilder gb;
    for(std::size_t var = 0; var < c.n_variables; var++) {
        gb.addDouble(Genome::Unbounded{.init_range = {0., 1.}}).init(0.5);
    }
    p->setGenome(gb.build());

    return p;
}

/******************************************************************************/

} /* namespace Gem::Geneva::Individuals */
