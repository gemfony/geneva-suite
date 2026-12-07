/**
 * @file GLoggerTest.cpp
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
 * @file
 * @brief A usage demo of GLogger, run by hand: it streams to the console, to a record file
 * (records/GLoggerTest.log), to GEM-EXCEPTION.log and to a file of its own. It checks nothing;
 * what it shows is asserted in UnitTests/GLoggerTests.cpp. With --crash it ends with an uncaught
 * exception, to see in a debugger where it was thrown.
 */

// Standard headers go here
#include <cmath>
#include <filesystem>
#include <iostream>

// Boost headers go here

// Geneva headers go here
#include "common/GCommandLineParser.hpp"
#include "common/GFatalReport.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GRecordLogTarget.hpp"
#include "common/record/GTextSink.hpp"

using namespace Gem::Common;

int main(int argc, char **argv) {
    Gem::Common::installFatalReport(); // an error nobody handles: its message and the exit code 1
    bool do_crash = false;

    // Create the parser builder
    GParserBuilder gpb;

    gpb.registerCLParameter<bool>(
        "crash,c",
        do_crash,
        false // do not crash by default
        ,
        "Whether an uncaught exception should be raised",
        GCL_IMPLICIT_ALLOWED // Permit implicit values, so that we can say --crash instead of --crash=true
        ,
        true // Crash only, if --crash or -c was specified on the command line
    );

    // Do the actual command line parsing
    if(GCL_HELP_REQUESTED == gpb.parseCommandLine(argc, argv, false /* not verbose */)) {
        return 0; // Do not continue
    }

    std::shared_ptr<GBaseLogTarget> const gcl_ptr = std::make_shared<GConsoleLogger>();
    // The log as plain text in records/GLoggerTest.log
    std::shared_ptr<GBaseLogTarget> const gfl_ptr = std::make_shared<GRecordLogTarget>(
        "GLoggerTest",
        std::vector<std::shared_ptr<Record::GSink>>{std::make_shared<Record::GTextSink>()}
    );

    GEM_LOGGER.addLogTarget(gcl_ptr);
    GEM_LOGGER.addLogTarget(gfl_ptr);

    // Emission of a leading std::endl
    GEM_LOGGER << '\n' << "This comment starts in the next line!" << '\n' << GEM_LOGGING;

    // Normal output to all logging targets
    GEM_LOGGER << "Some information " << 1 << " " << 2 << '\n' << GEM_LOGGING;

    // Warning emitted to all targets
    GEM_LOGGER << "Some information " << 3 << " " << 4 << '\n' << GEM_WARNING;

    // An error where it is finally handled: emitted to all targets and also written to a file
    // named GEM-EXCEPTION.log
    GEM_LOGGER << "Some information " << 5 << " " << 6 << '\n' << GEM_ERROR;

    // Output to a specific file
    GEM_LOGGER.toFile("anotherFile") << "Some other information " << 7 << " " << 8 << '\n'
                                     << GEM_FILE;

    // Output to registered logging targets with a given extension
    GEM_LOGGER.withSource("extension") << "And yet another information " << 9 << " " << 10 << '\n'
                                       << GEM_LOGGING;

    // Output to stdout
    GEM_LOGGER << "std::out-information" << '\n' << GEM_STDOUT;

    // Output to stderr
    GEM_LOGGER << "std::err information" << '\n' << GEM_STDERR;

    // Crash the application if requested
    if(do_crash) {
        throw GException(GErrorStreamer() << "A crash was requested. Crashing ..." << '\n');
    }
}
