/**
 * @file GSigmaSigmaAdaptionTest.cpp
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

/*
 * The self-adaption of sigma by the Gauss adaption kernel (adaptGaussGroup()): each adaption multiplies
 * sigma by exp(N(0, sigma_sigma)). For sigma_sigma of 0.2, 0.4, 0.6 and 0.8 the program draws N_POINTS
 * such multipliers through the kernel and plots their distribution (multiplierDistributions.C), and
 * the development of a sigma, held to [0, 1], that is adapted N_POINTS times without selection
 * (sigmaDevelopment.C); root -l <file> shows them. As a registered test it checks the distribution:
 * the logarithms of the multipliers must have the mean 0 and the standard deviation sigma_sigma,
 * within bands of about seven standard errors, else the program ends with 1.
 */

// Standard header files go here
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <vector>

// Geneva header files go here
#include "dietrich/plotting/GDataLog.hpp"
#include "geneva/genome/GAdaptionKernels.hpp"
#include "hap/GRandomT.hpp"

using namespace Gem::Dietrich;
using namespace Gem::Geneva;
using namespace Gem::Geneva::Genome;

const std::size_t N_POINTS = 10000;
const std::size_t NBINS = 100;
const double SIGMA_START = 0.025; // The start value of the development

/**
 * @brief Adapts @p st once through the kernel, with an adaption of sigma at every call
 * @param cfg The configuration of the group @param st The state @param gr The random numbers
 */
void adaptOnce(GaussConfig<double> const &cfg, GaussState<double> &st, Gem::Hap::GRandomBase &gr) {
    std::array<double, 1> value{0.};
    (void)adaptGaussGroup<double>(cfg, st, std::span<double>(value), gr);
}

/**
 * @brief Draws N_POINTS multipliers of sigma through the kernel, from a sigma that no bound reaches,
 * into a histogram, and checks the mean and the spread of their logarithms
 * @param sigma_sigma The rate of the sigma adaption @param gr The random numbers
 * @param log The figure @param dist The histogram in it
 * @return Whether the logarithms have the mean 0 and the spread sigma_sigma
 */
bool multipliersHold(
    double sigma_sigma,
    Gem::Hap::GRandomBase &gr,
    GDataLog &log,
    GDataLog::SeriesId dist
) {
    GaussConfig<double> cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    cfg.sigma_adaption_interval = 1; // sigma is adapted at every call
    cfg.sigma_sigma = sigma_sigma;
    cfg.min_sigma = std::numeric_limits<double>::min();
    cfg.max_sigma = std::numeric_limits<double>::max();

    double sum = 0.;
    double sum2 = 0.;
    for(std::size_t p = 0; p < N_POINTS; p++) {
        GaussState<double> st;
        st.sigma = 1.;
        adaptOnce(cfg, st, gr);
        log.append(dist, std::span<const double>(&st.sigma, 1));
        double const log_mult = std::log(st.sigma);
        sum += log_mult;
        sum2 += log_mult * log_mult;
    }
    auto const n = static_cast<double>(N_POINTS);
    double const mean = sum / n;
    double const sd = std::sqrt((sum2 - n * mean * mean) / (n - 1.));
    // Standard errors: sigma_sigma / sqrt(n) of the mean, sigma_sigma / sqrt(2 n) of the standard
    // deviation; seven of them make a false red practically impossible
    if(std::abs(mean) > 7. * sigma_sigma / std::sqrt(n) ||
       std::abs(sd - sigma_sigma) > 7. * sigma_sigma / std::sqrt(2. * n)) {
        std::cout << std::format(
            "FAIL: sigma_sigma {}: the logarithms of the multipliers have the mean {} and the "
            "standard deviation {}\n",
            sigma_sigma,
            mean,
            sd
        );
        return false;
    }
    return true;
}

/**
 * @brief Adapts one sigma, held to [0, 1], N_POINTS times and draws its development
 * @param sigma_sigma The rate of the sigma adaption @param gr The random numbers
 * @param log The figure @param devel The graph in it
 */
void drawDevelopment(
    double sigma_sigma,
    Gem::Hap::GRandomBase &gr,
    GDataLog &log,
    GDataLog::SeriesId devel
) {
    GaussConfig<double> cfg;
    cfg.mode = AdaptionMode::ALWAYS;
    cfg.sigma_adaption_interval = 1;
    cfg.sigma_sigma = sigma_sigma;
    cfg.min_sigma = 0.;
    cfg.max_sigma = 1.;
    GaussState<double> st;
    st.sigma = SIGMA_START;
    for(std::size_t p = 0; p < N_POINTS; p++) {
        adaptOnce(cfg, st, gr);
        log.append(devel, static_cast<double>(p), st.sigma);
    }
}

int main() {
    Gem::Hap::GRandomT<Gem::Hap::RandomSource::QUEUE> gr;

    GDataLog distributions("Multipliers of sigma in the Gauss adaption, varying sigma_sigma", 2, 2);
    distributions.setCanvasDimensions(1200, 1200);
    GDataLog development("Development of a sigma adapted without selection pressure", 2, 2);
    development.setCanvasDimensions(1200, 1200);

    int result = 0;
    for(double const sigma_sigma : {0.2, 0.4, 0.6, 0.8}) {
        GPlotSpec dist(PlotKind::HIST_1D);
        dist.n_bins_x = NBINS;
        dist.range_x = std::make_tuple(0., 3.);
        dist.x_label = "Multiplier of sigma";
        dist.y_label = "Number of entries";
        dist.name = std::format("sigma_sigma = {}", sigma_sigma);
        if(not multipliersHold(sigma_sigma, gr, distributions, distributions.declareSeries(dist))) {
            result = 1;
        }

        GPlotSpec devel(PlotKind::GRAPH_2D);
        devel.x_label = "Call";
        devel.y_label = "Sigma";
        devel.name = std::format("sigma_sigma = {}", sigma_sigma);
        drawDevelopment(sigma_sigma, gr, development, development.declareSeries(devel));
    }

    distributions.writeToFile("multiplierDistributions.C");
    development.writeToFile("sigmaDevelopment.C");
    return result;
}
