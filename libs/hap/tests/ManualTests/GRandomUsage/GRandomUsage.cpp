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
 * This test creates NENTRIES random numbers each for numbers and items with
 * different characteristics. Each set is created in its own thread.
 * Note that the random numbers are usually not created in the GRandomT
 * object, but by the GRandomFactory class in a different thread.
 * GRandomT just acts as a proxy.
 *
 * The results of the test are output in the ROOT format. See
 * http://root.cern.ch for further information.
 */

// Standard header files
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <utility>
#include <vector>

// Boost header files

// Geneva header files
#include "common/GCommandLineParser.hpp"
#include "common/GFatalReport.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "dietrich/GPlotDesigner.hpp"
#include "hap/GRandomDistributionsT.hpp"
#include "hap/GRandomT.hpp"

using namespace Gem::Hap;
using namespace Gem::Common;
using namespace Gem::Dietrich;
using namespace boost;

/************************************************************************************************/
// Default settings
const std::size_t DEFAULTNENTRIES = 10000;
const std::uint16_t DEFAULTNPRODUCERTHREADS = 10;
const bool DEFAULTVERBOSE = true;
const std::uint16_t DEFAULTRNRPRODUCTIONMODE = 0;
const std::string DEFAULTRESULTFILE = "randomResult.C";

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
        DEFAULTNENTRIES,
        "Number of random numbers to generate for each distribution"
    );

    gpb.registerCLParameter<std::uint16_t>(
        "n_random_number_threads,t",
        n_producer_threads,
        DEFAULTNPRODUCERTHREADS,
        "The amount of random number producer threads"
    );

    gpb.registerCLParameter<std::uint16_t>(
        "rnr_production_mode,r",
        rnr_production_mode,
        DEFAULTRNRPRODUCTIONMODE,
        "QUEUE(0), or LOCAL(1)"
    );

    gpb.registerCLParameter<std::string>(
        "result_file,f",
        result_file,
        DEFAULTRESULTFILE,
        "The name of the file to which results should be written"
    );

    // Parse the command line and leave if the help flag was given. The parser
    // will emit an appropriate help message by itself
    return Gem::Common::GCL_HELP_REQUESTED != gpb.parseCommandLine(argc, argv, true /*verbose*/);
}

/************************************************************************************************/

enum class DistType : Gem::Common::ENUMBASETYPE {
    GAUSSIAN,
    DOUBLEGAUSSIAN,
    EVEN,
    EVENWITHBOUNDARIES,
    DISCRETE,
    DISCRETEBOUND,
    BITPROB,
    BITSIMPLE,
    EXPGAUSS01,
    EXPGAUSS02,
    EXPGAUSS04,
    EXPGAUSS08,
    EXPGAUSS16
};

/************************************************************************************************/
// DistType streams as its underlying numeric value through the shared machinery in
// GCommonEnums.hpp, which takes its values from the name table; the using-declaration makes its
// operator<< reachable for this global-namespace enum (argument-dependent lookup searches the
// global namespace).
constexpr auto gem_enum_names(DistType) {
    return std::to_array<std::pair<DistType, std::string_view>>(
        {{DistType::GAUSSIAN, "GAUSSIAN"},
         {DistType::DOUBLEGAUSSIAN, "DOUBLEGAUSSIAN"},
         {DistType::EVEN, "EVEN"},
         {DistType::EVENWITHBOUNDARIES, "EVENWITHBOUNDARIES"},
         {DistType::DISCRETE, "DISCRETE"},
         {DistType::DISCRETEBOUND, "DISCRETEBOUND"},
         {DistType::BITPROB, "BITPROB"},
         {DistType::BITSIMPLE, "BITSIMPLE"},
         {DistType::EXPGAUSS01, "EXPGAUSS01"},
         {DistType::EXPGAUSS02, "EXPGAUSS02"},
         {DistType::EXPGAUSS04, "EXPGAUSS04"},
         {DistType::EXPGAUSS08, "EXPGAUSS08"},
         {DistType::EXPGAUSS16, "EXPGAUSS16"}}
    );
}
// The operator is found from inside g_error_streamer's template, which the check does not count as a use
using Gem::Common::operator<<; // NOLINT(misc-unused-using-decls)

/************************************************************************************************/

template <class T>
// NOLINTNEXTLINE(readability-function-size) -- one switch-driven dispatcher, one case per distribution type sampled into the same output vector
void createRandomVector(
    std::vector<T> &vec_t,
    const DistType &d_type,
    const std::size_t &n_entries,
    const std::shared_ptr<Gem::Hap::GRandomBase> &gr_ptr
) {
    std::size_t i = 0;

    std::normal_distribution<double> normal_distribution(-3., 1.);
    Gem::Hap::bi_normal_distribution<double> bi_normal_distribution(-3, 0.5, 0.5, 3.);
    std::uniform_real_distribution<double> uniform_real_distribution_01;
    std::uniform_int_distribution<std::int32_t> uniform_int_distribution;

    switch(d_type) {
    case DistType::GAUSSIAN: // standard distribution
        for(i = 0; i < n_entries; i++) {
            vec_t.push_back(T(normal_distribution(*gr_ptr)));
        }
        break;

    case DistType::DOUBLEGAUSSIAN:
        for(i = 0; i < n_entries; i++) {
            vec_t.push_back(T(bi_normal_distribution(*gr_ptr)));
        } // (mean, sigma, distance)
        break;

    case DistType::EVEN: // double in the range [0,1[
        for(i = 0; i < n_entries; i++) {
            vec_t.push_back(T(uniform_real_distribution_01(*gr_ptr)));
        }
        break;

    case DistType::EVENWITHBOUNDARIES: // double in the range [-3,2[
        for(i = 0; i < n_entries; i++) {
            vec_t.push_back(T(uniform_real_distribution_01(
                *gr_ptr,
                std::uniform_real_distribution<double>::param_type(-3., 2.)
            )));
        }
        break;

    case DistType::DISCRETE:
        for(i = 0; i < n_entries; i++) {
            vec_t.push_back(uniform_int_distribution(
                *gr_ptr,
                std::uniform_int_distribution<std::int32_t>::param_type(0, 10)
            ));
        }
        break;

    case DistType::DISCRETEBOUND:
        for(i = 0; i < n_entries; i++) {
            vec_t.push_back(uniform_int_distribution(
                *gr_ptr,
                std::uniform_int_distribution<std::int32_t>::param_type(-3, 10)
            ));
        }
        break;

    case DistType::BITPROB: {
        // Note: A probaility of 0.7 results in roughly 70% "true" values
        std::bernoulli_distribution weighted_bool(0.7);
        for(i = 0; i < n_entries; i++) {
            if(weighted_bool(*gr_ptr)) {
                vec_t.push_back(1);
            }
            else {
                vec_t.push_back(0);
            }
        }
    } break;

    case DistType::BITSIMPLE: {
        std::bernoulli_distribution uniform_bool; // defaults to 0.5
        for(i = 0; i < n_entries; i++) {
            if(uniform_bool(*gr_ptr)) {
                vec_t.push_back(1);
            }
            else {
                vec_t.push_back(0);
            }
        }
    } break;

    case DistType::EXPGAUSS01:
        for(i = 0; i < n_entries; i++) {
            vec_t.push_back(T(exp(
                normal_distribution(*gr_ptr, std::normal_distribution<double>::param_type(0., 0.1))
            )));
        }
        break;

    case DistType::EXPGAUSS02:
        for(i = 0; i < n_entries; i++) {
            vec_t.push_back(T(exp(
                normal_distribution(*gr_ptr, std::normal_distribution<double>::param_type(0., 0.2))
            )));
        }
        break;

    case DistType::EXPGAUSS04:
        for(i = 0; i < n_entries; i++) {
            vec_t.push_back(T(exp(
                normal_distribution(*gr_ptr, std::normal_distribution<double>::param_type(0., 0.4))
            )));
        }
        break;

    case DistType::EXPGAUSS08:
        for(i = 0; i < n_entries; i++) {
            vec_t.push_back(T(exp(
                normal_distribution(*gr_ptr, std::normal_distribution<double>::param_type(0., 0.8))
            )));
        }
        break;

    case DistType::EXPGAUSS16:
        for(i = 0; i < n_entries; i++) {
            vec_t.push_back(T(exp(
                normal_distribution(*gr_ptr, std::normal_distribution<double>::param_type(0., 1.6))
            )));
        }
        break;

    default: {
        throw gem_exception(g_error_streamer() << "Received invalid distType " << d_type << '\n');
    } break;
    }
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
        return std::make_shared<GRandomT<randomSource::QUEUE>>();

    case 1:
        return std::make_shared<GRandomT<randomSource::LOCAL>>();

    default:
        throw gem_exception(
            g_error_streamer() << "Received invalid rnrProductionMode " << rnr_production_mode
                               << '\n'
        );
    }
}

/************************************************************************************************/

// NOLINTNEXTLINE(readability-function-size) -- main() of a manual test: CLI parsing, a switch selecting the RNG source, then the fixed ROOT-macro header + per-distribution sampling/Fill() sections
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

    std::size_t i = 0;
    std::vector<double> gaussian;
    std::vector<double> doublegaussian;
    std::vector<double> even;
    std::vector<double> evenwithboundaries;
    std::vector<double> expgauss01;
    std::vector<double> expgauss02;
    std::vector<double> expgauss04;
    std::vector<double> expgauss08;
    std::vector<double> expgauss16;
    std::vector<std::int32_t> discrete;
    std::vector<std::int32_t> discretebound;
    std::vector<std::int32_t> bitprob;
    std::vector<std::int32_t> bitsimple;
    std::vector<std::int32_t> const charrnd;
    std::vector<double> init_corr;
    std::vector<double> init_lf_corr;

    randomFactory()->setNProducerThreads(n_producer_threads);

    // Set the random number generation mode as requested
    auto const gr_ptr = newRandomProxy(rnr_production_mode);

    // Create the GPlotDesigner object
    GPlotDesigner gpd("GRandomUsage", 4, 4);
    gpd.setCanvasDimensions(1200, 1200);

    std::ofstream ofs("randomResult.C");
    if(!ofs) {
        GEM_LOGGER << "Error: Could not write file" << '\n' << GEM_WARNING;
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
        << R"(  TH1I *charrnd = new TH1I("charrnd","charrnd",131,-1,129);)" << '\n'
        << "  TH2F *evenSelfCorrelation = new "
           "TH2F(\"evenSelfCorrelation\",\"evenSelfCorrelation\",100, 0.,1.,100, 0.,1.);"
        << '\n'
        << "  TH1F *initCorrelation = new "
           "TH1F(\"initCorrelation\",\"initCorrelation\",10,0.5,10.5);"
        << '\n'
        << "  TH1F *initLFCorrelation = new "
           "TH1F(\"initLFCorrelation\",\"initLFCorrelation\",10,0.5,10.5);"
        << '\n' // Lagged Fibonacci
        << "  TH2F *evenRNGCorrelation = new "
           "TH2F(\"evenRNGCorrelation\",\"evenRNGCorrelation\",100, 0.,1.,100, 0.,1.);"
        << '\n'
        << R"(  TH1F *rngDiff = new TH1F("rngDiff","rngDiff",)" << n_entries << ", " << 0.5 << ","
        << 100.5 << ");" << '\n'
        << '\n';

    // In this test correlations between sequential random numbers (with same proxy/seed) are sought for
    {
        std::uniform_real_distribution<double> uniform_real_distribution(0., 1.);
        for(i = 0; i < n_entries; i++) {
            ofs << "  evenSelfCorrelation->Fill(" << uniform_real_distribution(*gr_ptr) << ", "
                << uniform_real_distribution(*gr_ptr) << ");" << '\n';
        }
        ofs << '\n';
    }

    // In this test correlations between subsequent numbers of two generators (with different seeds) are sought for
    auto const gr_ptr_one = newRandomProxy(rnr_production_mode);
    auto const gr_ptr_two = newRandomProxy(rnr_production_mode);

    {
        std::uniform_real_distribution<double> uniform_real_distribution(0., 1.);
        for(i = 0; i < n_entries; i++) {
            ofs << "  evenRNGCorrelation->Fill(" << uniform_real_distribution(*gr_ptr_one) << ", "
                << uniform_real_distribution(*gr_ptr_two) << ");" << '\n';
            ofs << "  rngDiff->Fill(double(" << i << "), "
                << uniform_real_distribution(*gr_ptr_one) - uniform_real_distribution(*gr_ptr_two)
                << ");" << '\n';
        }
    }

    // In this test, a number of GRandomT objects are instantiated and their
    // initial values (after a number of calls) are asked for. There should be no
    // correlation.
    {
        std::uniform_real_distribution<double> uniform_real_distribution(0., 1.);
        for(i = 1; i <= 10; i++) {
            auto const gr_ptr_seed = newRandomProxy(rnr_production_mode);
            init_corr.push_back(uniform_real_distribution(*gr_ptr_seed));
        }
    }

    // In this test, a number of lagged fibonacci generators are instantiated with
    // different, sequential seeds, and their initial values (after a number of calls)
    // are asked for. There should be no correlation.
    {
        for(i = 1; i <= 10; i++) {
            std::subtract_with_carry_engine<std::uint_fast64_t, 48, 5, 12> lf(
                Gem::Common::narrow<
                    std::subtract_with_carry_engine<std::uint_fast64_t, 48, 5, 12>::result_type>(i)
            );
            init_lf_corr.push_back(Gem::Common::narrow<double>(lf()));
        }
    }

    createRandomVector<double>(gaussian, DistType::GAUSSIAN, n_entries, gr_ptr);
    createRandomVector<double>(doublegaussian, DistType::DOUBLEGAUSSIAN, n_entries, gr_ptr);
    createRandomVector<double>(even, DistType::EVEN, n_entries, gr_ptr);
    createRandomVector<double>(evenwithboundaries, DistType::EVENWITHBOUNDARIES, n_entries, gr_ptr);
    createRandomVector<std::int32_t>(discrete, DistType::DISCRETE, n_entries, gr_ptr);
    createRandomVector<std::int32_t>(discretebound, DistType::DISCRETEBOUND, n_entries, gr_ptr);
    createRandomVector<std::int32_t>(bitprob, DistType::BITPROB, n_entries, gr_ptr);
    createRandomVector<std::int32_t>(bitsimple, DistType::BITSIMPLE, n_entries, gr_ptr);
    createRandomVector<double>(expgauss01, DistType::EXPGAUSS01, n_entries, gr_ptr);
    createRandomVector<double>(expgauss02, DistType::EXPGAUSS02, n_entries, gr_ptr);
    createRandomVector<double>(expgauss04, DistType::EXPGAUSS04, n_entries, gr_ptr);
    createRandomVector<double>(expgauss08, DistType::EXPGAUSS08, n_entries, gr_ptr);
    createRandomVector<double>(expgauss16, DistType::EXPGAUSS16, n_entries, gr_ptr);

    if(gaussian.size() != n_entries || doublegaussian.size() != n_entries ||
       even.size() != n_entries || evenwithboundaries.size() != n_entries ||
       discrete.size() != n_entries || discretebound.size() != n_entries ||
       bitprob.size() != n_entries || bitsimple.size() != n_entries ||
       expgauss01.size() != n_entries || expgauss02.size() != n_entries ||
       expgauss04.size() != n_entries || expgauss08.size() != n_entries ||
       expgauss16.size() != n_entries) {
        std::cout << "Error: received invalid sizes for at least one vector" << '\n';
        return 1;
    }

    for(i = 0; i < n_entries; i++) {
        ofs << "  gauss->Fill(" << gaussian.at(i) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 0; i < n_entries; i++) {
        ofs << "  dgauss->Fill(" << doublegaussian.at(i) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 0; i < n_entries; i++) {
        ofs << "  expGauss01->Fill(" << expgauss01.at(i) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 0; i < n_entries; i++) {
        ofs << "  expGauss02->Fill(" << expgauss02.at(i) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 0; i < n_entries; i++) {
        ofs << "  expGauss04->Fill(" << expgauss04.at(i) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 0; i < n_entries; i++) {
        ofs << "  expGauss08->Fill(" << expgauss08.at(i) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 0; i < n_entries; i++) {
        ofs << "  expGauss16->Fill(" << expgauss16.at(i) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 0; i < n_entries; i++) {
        ofs << "  even->Fill(" << even.at(i) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 0; i < n_entries; i++) {
        ofs << "  evenwb->Fill(" << evenwithboundaries.at(i) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 0; i < n_entries; i++) {
        ofs << "  discrete->Fill(" << discrete.at(i) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 0; i < n_entries; i++) {
        ofs << "  discretewb->Fill(" << discretebound.at(i) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 0; i < n_entries; i++) {
        ofs << "  bitprob->Fill(" << bitprob.at(i) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 0; i < n_entries; i++) {
        ofs << "  bitsimple->Fill(" << bitsimple.at(i) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 1; i <= 10; i++) {
        ofs << "  initCorrelation->Fill(" << i << ", " << init_corr.at(i - 1) << ");" << '\n';
    }
    ofs << '\n';

    for(i = 1; i <= 10; i++) {
        ofs << "  initLFCorrelation->Fill(" << i << ", " << init_lf_corr.at(i - 1) << ");" << '\n';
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
        << "  initLFCorrelation->Draw();" << '\n'
        << "  cc->cd(14);" << '\n'
        << "  evenRNGCorrelation->Draw(\"contour\");" << '\n'
        << "  cc->cd(15);" << '\n'
        << "  rngDiff->Draw();" << '\n'
        << "  cc->cd();" << '\n';
    ofs << "}" << '\n';

    ofs.close();

    // Write the result to disk
    gpd.writeToFile(result_file);

    return 0;
}

/************************************************************************************************/
