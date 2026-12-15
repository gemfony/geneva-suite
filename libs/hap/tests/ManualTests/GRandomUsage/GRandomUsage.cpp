/**
 * @file GRandomUsage.cpp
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
/**
 * Draws --n_entries numbers each from a range of distributions through one proxy (QUEUE or LOCAL,
 * --rnr_production_mode) and writes a ROOT macro (--result_file, see http://root.cern.ch) that
 * plots them for a look by eye: the normal, bi-normal and log-normal shapes, uniform reals and
 * integers within their bounds, the share of true values of weighted coins, and the correlation of
 * successive draws of one proxy and of two proxies.
 *
 * Registered as a test, it is a smoke run whose macro is checked to hold every drawn number
 * (CMakeLists.txt); the shapes themselves are checked by HapQualityTests and by the documentation
 * program plot_rng_distributions.
 */

// Standard header files
#include <cmath>
#include <cstdint>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <string_view>

// Geneva header files
#include "common/GCommandLineParser.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GFatalReport.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "hap/GRandomDistributionsT.hpp"
#include "hap/GRandomT.hpp"

using namespace Gem::Hap;
using namespace Gem::Common;

/************************************************************************************************/
// Default settings
const std::uint16_t DEFAULT_N_PRODUCER_THREADS = 10;

/************************************************************************************************/
/**
 * A function that parses the command line for all required parameters
 */

bool parseCommandLine(
    int argc,
    char **argv,
    std::size_t &n_entries,
    std::uint16_t &n_producer_threads,
    std::uint16_t &rnr_production_mode,
    std::string &result_file
) {
    // Create the parser builder
    Gem::Common::GParserBuilder gpb;

    gpb.registerCLParameter<std::size_t>(
        "n_entries,n",
        n_entries,
        10000,
        "Number of random numbers to generate for each distribution"
    );

    gpb.registerCLParameter<std::uint16_t>(
        "n_random_number_threads,t",
        n_producer_threads,
        DEFAULT_N_PRODUCER_THREADS,
        "The amount of random number producer threads"
    );

    gpb.registerCLParameter<std::uint16_t>(
        "rnr_production_mode,r",
        rnr_production_mode,
        0,
        "QUEUE(0), or LOCAL(1)"
    );

    gpb.registerCLParameter<std::string>(
        "result_file,f",
        result_file,
        "randomResult.C",
        "The name of the file to which results should be written"
    );

    // Parse the command line and leave if the help flag was given. The parser
    // will emit an appropriate help message by itself
    return Gem::Common::GCL_HELP_REQUESTED != gpb.parseCommandLine(argc, argv, true /*verbose*/);
}

/************************************************************************************************/
/**
 * Writes n_entries Fill() calls of one histogram of the macro, each with a value of draw().
 *
 * @param ofs The macro
 * @param histogram The name of the histogram in the macro
 * @param n_entries The number of values
 * @param draw Draws one value
 */
template <typename draw_type>
void fill(std::ofstream &ofs, std::string_view histogram, std::size_t n_entries, draw_type draw) {
    for(std::size_t i = 0; i < n_entries; i++) {
        ofs << "  " << histogram << "->Fill(" << draw() << ");" << '\n';
    }
    ofs << '\n';
}

/************************************************************************************************/
/**
 * A new random number proxy of the kind the command line asked for.
 *
 * @param rnr_production_mode QUEUE (0) or LOCAL (1)
 * @return The proxy
 */
std::shared_ptr<Gem::Hap::GRandomBase> newRandomProxy(std::uint16_t rnr_production_mode) {
    switch(rnr_production_mode) {
    case 0:
        return std::make_shared<GRandomT<RandomSource::QUEUE>>();

    case 1:
        return std::make_shared<GRandomT<RandomSource::LOCAL>>();

    default:
        throw GException(
            GErrorStreamer() << "Received invalid rnrProductionMode " << rnr_production_mode << '\n'
        );
    }
}

/************************************************************************************************/

// NOLINTNEXTLINE(readability-function-size) -- main() of a manual test: CLI parsing, then the ROOT macro: its header, one Fill() section per histogram and the drawing
int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1

    std::size_t n_entries = 0;
    std::uint16_t n_producer_threads = 0;
    std::uint16_t rnr_production_mode = 0;
    std::string result_file;

    if(!parseCommandLine(
           argc,
           argv,
           n_entries,
           n_producer_threads,
           rnr_production_mode,
           result_file
       )) {
        return 1;
    }

    randomFactory()->setNRandomNumberThreads(n_producer_threads);

    // Set the random number generation mode as requested
    auto const gr_ptr = newRandomProxy(rnr_production_mode);
    auto &gr = *gr_ptr;

    std::ofstream ofs(result_file);
    if(!ofs) {
        GEM_LOGGER << "Error: Could not write file " << result_file << '\n' << GEM_WARNING;
        return 1;
    }

    // The header of the root file
    ofs << "{" << '\n';
    ofs << R"(  TCanvas *cc = new TCanvas("cc","cc",0,0,1000,1200);)" << '\n'
        << "  cc->Divide(4,4);" << '\n'
        << '\n'
        << R"(  TH1F *gauss = new TH1F("gauss","gauss",200,-8.,2.);)" << '\n'
        << R"(  TH1F *dgauss = new TH1F("dgauss","dgauss",200,-8.,2.);)" << '\n'
        << R"(  TH1F *expGauss01 = new TH1F("expGauss01","expGauss01",110,-1.,10.);)" << '\n'
        << R"(  TH1F *expGauss02 = new TH1F("expGauss02","expGauss02",110,-1.,10.);)" << '\n'
        << R"(  TH1F *expGauss04 = new TH1F("expGauss04","expGauss04",110,-1.,10.);)" << '\n'
        << R"(  TH1F *expGauss08 = new TH1F("expGauss08","expGauss08",110,-1.,10.);)" << '\n'
        << R"(  TH1F *expGauss16 = new TH1F("expGauss16","expGauss16",110,-1.,10.);)" << '\n'
        << R"(  TH1F *even = new TH1F("even","even",200,-0.5,1.5);)" << '\n'
        << R"(  TH1F *evenwb = new TH1F("evenwb","evenwb",200,-3.5,2.5);)" << '\n'
        << R"(  TH1I *discrete = new TH1I("discrete","discrete",12,-1,10);)" << '\n'
        << R"(  TH1I *discretewb = new TH1I("discretewb","discretewb",16,-4,11);)" << '\n'
        << R"(  TH1I *bitprob = new TH1I("bitprob","bitprob",4,-1,2);)" << '\n'
        << R"(  TH1I *bitsimple = new TH1I("bitsimple","bitsimple",4,-1,2);)" << '\n'
        << "  TH2F *evenSelfCorrelation = new "
           "TH2F(\"evenSelfCorrelation\",\"evenSelfCorrelation\",100, 0.,1.,100, 0.,1.);"
        << '\n'
        << "  TH1F *initCorrelation = new "
           "TH1F(\"initCorrelation\",\"initCorrelation\",10,0.5,10.5);"
        << '\n'
        << "  TH2F *evenRNGCorrelation = new "
           "TH2F(\"evenRNGCorrelation\",\"evenRNGCorrelation\",100, 0.,1.,100, 0.,1.);"
        << '\n'
        << R"(  TH1F *rngDiff = new TH1F("rngDiff","rngDiff",)" << n_entries << ", " << 0.5 << ","
        << 100.5 << ");" << '\n'
        << '\n';

    std::uniform_real_distribution<double> uniform_01(0., 1.);

    // Correlations between successive numbers of one proxy
    for(std::size_t i = 0; i < n_entries; i++) {
        double const first = uniform_01(gr);
        ofs << "  evenSelfCorrelation->Fill(" << first << ", " << uniform_01(gr) << ");" << '\n';
    }
    ofs << '\n';

    // Correlations between the numbers of two proxies, drawn alternately
    {
        auto const gr_ptr_one = newRandomProxy(rnr_production_mode);
        auto const gr_ptr_two = newRandomProxy(rnr_production_mode);
        for(std::size_t i = 0; i < n_entries; i++) {
            ofs << "  evenRNGCorrelation->Fill(" << uniform_01(*gr_ptr_one) << ", "
                << uniform_01(*gr_ptr_two) << ");" << '\n';
            ofs << "  rngDiff->Fill(double(" << i << "), "
                << uniform_01(*gr_ptr_one) - uniform_01(*gr_ptr_two) << ");" << '\n';
        }
        ofs << '\n';
    }

    std::normal_distribution<double> normal(-3., 1.);
    Gem::Hap::GBiNormalDistributionT<double> bi_normal(-3, 0.5, 0.5, 3.);
    std::uniform_int_distribution<std::int32_t> uniform_int;
    std::bernoulli_distribution weighted_bool(0.7); // about 70 % true values
    std::bernoulli_distribution uniform_bool;

    fill(ofs, "gauss", n_entries, [&] { return normal(gr); });
    fill(ofs, "dgauss", n_entries, [&] { return bi_normal(gr); });
    for(auto const &[histogram, sigma] :
        {std::pair{"expGauss01", 0.1},
         std::pair{"expGauss02", 0.2},
         std::pair{"expGauss04", 0.4},
         std::pair{"expGauss08", 0.8},
         std::pair{"expGauss16", 1.6}}) {
        fill(ofs, histogram, n_entries, [&] {
            return std::exp(normal(gr, std::normal_distribution<double>::param_type(0., sigma)));
        });
    }
    fill(ofs, "even", n_entries, [&] { return uniform_01(gr); });
    fill(ofs, "evenwb", n_entries, [&] {
        return uniform_01(gr, std::uniform_real_distribution<double>::param_type(-3., 2.));
    });
    fill(ofs, "discrete", n_entries, [&] {
        return uniform_int(gr, std::uniform_int_distribution<std::int32_t>::param_type(0, 10));
    });
    fill(ofs, "discretewb", n_entries, [&] {
        return uniform_int(gr, std::uniform_int_distribution<std::int32_t>::param_type(-3, 10));
    });
    fill(ofs, "bitprob", n_entries, [&] { return weighted_bool(gr) ? 1 : 0; });
    fill(ofs, "bitsimple", n_entries, [&] { return uniform_bool(gr) ? 1 : 0; });

    // The first number of each of ten new proxies: no correlation should show
    for(std::size_t i = 1; i <= 10; i++) {
        auto const gr_ptr_seed = newRandomProxy(rnr_production_mode);
        ofs << "  initCorrelation->Fill(" << i << ", " << uniform_01(*gr_ptr_seed) << ");" << '\n';
    }
    ofs << '\n';

    ofs << "  cc->cd(1);" << '\n'
        << "  gauss->Draw();" << '\n'
        << "  cc->cd(2);" << '\n'
        << "  dgauss->Draw();" << '\n'
        << "  cc->cd(3);" << '\n'
        << "  expGauss01->Draw();" << '\n'
        << "  expGauss02->Draw(\"same\");" << '\n'
        << "  expGauss04->Draw(\"same\");" << '\n'
        << "  expGauss08->Draw(\"same\");" << '\n'
        << "  expGauss16->Draw(\"same\");" << '\n'
        << "  cc->cd(4);" << '\n'
        << "  even->Draw();" << '\n'
        << "  cc->cd(5);" << '\n'
        << "  evenwb->Draw();" << '\n'
        << "  cc->cd(6);" << '\n'
        << "  discrete->Draw();" << '\n'
        << "  cc->cd(7);" << '\n'
        << "  discretewb->Draw();" << '\n'
        << "  cc->cd(8);" << '\n'
        << "  bitprob->Draw();" << '\n'
        << "  cc->cd(9);" << '\n'
        << "  bitsimple->Draw();" << '\n'
        << "  cc->cd(11);" << '\n'
        << "  evenSelfCorrelation->Draw(\"contour\");" << '\n'
        << "  cc->cd(12);" << '\n'
        << "  initCorrelation->Draw();" << '\n'
        << "  cc->cd(13);" << '\n'
        << "  evenRNGCorrelation->Draw(\"contour\");" << '\n'
        << "  cc->cd(14);" << '\n'
        << "  rngDiff->Draw();" << '\n'
        << "  cc->cd();" << '\n';
    ofs << "}" << '\n';

    ofs.close();
    if(!ofs) {
        GEM_LOGGER << "Error: Could not write file " << result_file << '\n' << GEM_WARNING;
        return 1;
    }

    return 0;
}

/************************************************************************************************/
