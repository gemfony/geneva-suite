/**
 * @file GConfigFileCreation.cpp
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

// Standard header files go here
#include <array>
#include <filesystem>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

// Boost header files go here

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommandLineParser.hpp"
#include "common/GConfigEmission.hpp"
#include "common/GFatalReport.hpp"
#include "common/GParserBuilder.hpp"

using namespace Gem::Common;

// The default of the parameter that a call-back receives
const int SOMEGLOBALINTDEFAULT = 1;

// The same can be done with a function object
class TwoVariableFunctionObject {
public:
    TwoVariableFunctionObject() = default;
    void operator()(int i, double d) {
        i_ = i;
        d_ = d;
    }

    [[nodiscard]] int getInt() const {
        return i_;
    }
    [[nodiscard]] double getDouble() const {
        return d_;
    }

private:
    int i_ = 0;
    double d_ = 0.;
};

// The default file to write or read; the creation forced by --update_configs writes it as well
constexpr char DEFAULT_FILE_NAME[] = "./config/configFile.json";

// The size of the std::array parameters
const std::size_t ARRAYSIZE = 5;

/************************************************************************
 * This example illustrates the usage options of the GParserBuilder class
 */
// NOLINTNEXTLINE(readability-function-size) -- example main walking through the GParserBuilder registration patterns (examples 1-7) sequentially; splitting would fragment a single linear demonstration
int main(int argc, char **argv) {
    // An error nobody handles ends the program with a message and the exit code 1
    Gem::Common::installFatalReport();
    int creation_switcher = 0;
    bool use_operator = false;
    std::string file_name;

    // Create the parser builder
    Gem::Common::GParserBuilder gpb;

    // The variables that the call-backs below set, and the call-backs. A call-back is any callable
    // that takes the parsed value: here lambdas that capture the variable they set.
    int callback_int = 0;
    std::vector<double> callback_double_vec;
    std::array<int, ARRAYSIZE> callback_std_array{};
    auto const set_int = [&callback_int](int value) { callback_int = value; };
    auto const set_double_vec = [&callback_double_vec](std::vector<double> values) {
        callback_double_vec = std::move(values);
    };
    auto const set_std_array = [&callback_std_array](std::array<int, ARRAYSIZE> values) {
        callback_std_array = values;
    };

    //----------------------------------------------------------------
    // Register some command line options
    gpb.registerCLParameter<int>(
        "creation_switcher,c",
        creation_switcher,
        0,
        "Allows to switch between configuration file creation (0) and file parsing (1)"
    );

    // Information may be streamed!
    gpb.registerCLParameter<bool>("use_operator,o", use_operator, false)
        << "Allows to enforce usage of gpb.registerFileParameter() << comment";

    gpb.registerCLParameter<std::string>(
        "file_name,f",
        file_name,
        DEFAULT_FILE_NAME,
        "The name of the file information should be written to or read from"
    );

    // --update_configs: this demo's whole purpose is to write a configuration file, so emitting its
    // config is simply its file-creation path. Skip the command line, force the creation defaults, and
    // (below) exit after the file has been written.
    bool const emit_configs = Gem::Common::configEmissionRequested(argc, argv);
    if(emit_configs) {
        creation_switcher = 0; // file-creation mode
        use_operator = false;  // the non-operator registration path
        file_name = DEFAULT_FILE_NAME;
    }
    // Parse the command line and leave if the help flag was given
    else if(Gem::Common::GCL_HELP_REQUESTED == gpb.parseCommandLine(argc, argv, true /*verbose*/)) {
        return 0;
    }

    //----------------------------------------------------------------
    // Example 1: Registering a call-back (which in this
    // case sets an integer variable of main())
    if(use_operator) {
        gpb.registerFileParameter<int>("i_option2", SOMEGLOBALINTDEFAULT, set_int)
            << "This is a comment for a call-back option" << '\n';
    }
    else {
        gpb.registerFileParameter<int>(
            "i_option2",
            SOMEGLOBALINTDEFAULT,
            set_int,
            Gem::Common::VAR_IS_SECONDARY // Could also be VAR_IS_ESSENTIAL
            ,
            "This is a comment for a call-back option"
        );
    }

    //----------------------------------------------------------------
    // Example 2: Registering a function or function object as call-back
    // that expects two parameters. This is meant for parameters that
    // only make sense when set together. Example: Lower and upper boundaries
    // of a random number generator.

    TwoVariableFunctionObject const tvfo;

    const int i3_default = 3;
    const double d3_default = 3.;

    if(use_operator) {
        gpb.registerFileParameter<int, double>(
            "i_option3",
            "d_option1",
            i3_default,
            d3_default,
            tvfo,
            "combined_label"
        ) << "A comment concerning the first option"
          << nextComment() // commentLevel(1) would be another option
          << "A comment concerning the second option\nwith a second line";
    }
    else {
        gpb.registerFileParameter<int, double>(
            "i_option3",
            "d_option1",
            i3_default,
            d3_default,
            tvfo,
            "combined_label",
            Gem::Common::VAR_IS_ESSENTIAL // Could also be VAR_IS_SECONDARY
            ,
            "A comment concerning the first option",
            "A comment concerning the second option\nwith a second line"
        );
    }

    //----------------------------------------------------------------
    // Example 3: We can directly set a variable by providing a reference to it.
    int i = 0;
    const int idefault = 0;

    if(use_operator) {
        gpb.registerFileParameter<int>("i_option", i, idefault)
            << "This is a comment\nThis is the second line of the comment";
    }
    else {
        gpb.registerFileParameter<int>(
            "i_option",
            i,
            idefault,
            Gem::Common::VAR_IS_ESSENTIAL // Could also be VAR_IS_SECONDARY
            ,
            "This is a comment\nThis is the second line of the comment"
        );
    }

    //----------------------------------------------------------------
    // Example 4: Adding a std::vector<> of configurable type to the config
    // file so a set of values can be read in one go
    std::vector<double> default_double_vec4; // The default values
    default_double_vec4.push_back(0.);
    default_double_vec4.push_back(1.);

    if(use_operator) {
        gpb.registerFileParameter<double>(
            "vector_options_with_callback",
            default_double_vec4,
            set_double_vec // The call-back. See the beginning of main()
        ) << "Yet another comment";
    }
    else {
        gpb.registerFileParameter<double>(
            "vector_options_with_callback",
            default_double_vec4,
            set_double_vec // The call-back. See the beginning of main()
            ,
            Gem::Common::VAR_IS_ESSENTIAL // Could also be VAR_IS_SECONDARY
            ,
            "Yet another comment"
        );
    }

    //----------------------------------------------------------------
    // Example 5: Adding a reference to a vector of configurable type
    // to the collection.

    std::vector<double> target_double_vector; // Will hold the read values

    std::vector<double> default_double_vec5; // The default values
    default_double_vec5.push_back(0.);
    default_double_vec5.push_back(1.);

    if(use_operator) {
        gpb.registerFileParameter<double>(
            "vector_options_reference",
            target_double_vector,
            default_double_vec5
        ) << "And yet another comment";
    }
    else {
        gpb.registerFileParameter<double>(
            "vector_options_reference",
            target_double_vector,
            default_double_vec5,
            Gem::Common::VAR_IS_ESSENTIAL // Could also be VAR_IS_SECONDARY
            ,
            "And yet another comment"
        );
    }

    //----------------------------------------------------------------
    // Example 6: Adding an array of fixed size to the collection

    std::array<int, ARRAYSIZE> def_val_array{};
    i = 0;                         // Already declared above
    for(auto &x : def_val_array) { // Set the default values
        x = Gem::Common::narrow<int>(i++);
    }

    if(use_operator) {
        gpb.registerFileParameter<int, ARRAYSIZE>(
            "std_array_with_callback",
            def_val_array,
            set_std_array // The call-back
        ) << "A comment regarding arrays with call-back functions";
    }
    else {
        gpb.registerFileParameter<int, ARRAYSIZE>(
            "std_array_with_callback",
            def_val_array,
            set_std_array // The call-back
            ,
            Gem::Common::VAR_IS_ESSENTIAL // Could also be VAR_IS_SECONDARY
            ,
            "A comment regarding arrays with call-back functions"
        );
    }

    //----------------------------------------------------------------
    // Example 7: Adding a reference to a std::array object. We
    // use the same default values as in example 6.

    std::array<int, ARRAYSIZE> target_array{};

    if(use_operator) {
        gpb.registerFileParameter<int, ARRAYSIZE>(
            "std_array_reference",
            target_array,
            def_val_array
        ) << "A comment regarding std::array references";
    }
    else {
        gpb.registerFileParameter<int, ARRAYSIZE>(
            "std_array_reference",
            target_array,
            def_val_array,
            Gem::Common::VAR_IS_ESSENTIAL // Could also be VAR_IS_SECONDARY
            ,
            "A comment regarding std::array references"
        );
    }

    //----------------------------------------------------------------
    //////////////////////////////////////////////////////////////////
    //----------------------------------------------------------------

    // Check the number of registered options
    std::cout << "Got " << gpb.numberOfFileOptions() << " options." << '\n';

    // Create a suitable path for the config file
    std::filesystem::path const file_path(file_name);

    // Depending on the command line argument, write or read a configuration file
    Gem::Common::checkThat(
        creation_switcher == 0 || creation_switcher == 1,
        "--creation_switcher is 0 (create the file) or 1 (parse it), not ",
        creation_switcher
    );
    if(creation_switcher == 0) {
        // writeConfigFile will fail if the config file already exists. Check for the existance of the file
        // and erase it, if necessary
        if(std::filesystem::exists(file_path)) {
            std::filesystem::remove(file_path);
        }

        std::string const header =
            "This is a not so complicated header\nwith a second line\nand a third line as well";
        bool const write_all =
            true; // If set to false, only essential (but no secondary variables) are written
        gpb.writeConfigFile(file_path, header, write_all);
    }
    else {
        gpb.parseConfigFile(file_path);
    }

    // In --update_configs mode the file has now been written: log and exit cleanly.
    if(emit_configs) {
        Gem::Common::finishConfigEmission();
        return 0;
    }
}
