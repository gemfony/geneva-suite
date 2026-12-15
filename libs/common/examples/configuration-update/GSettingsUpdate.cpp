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
 * A configuration file that outlives a version of its program, and a setting that is a fixed
 * number of values. The settings of a plot (common/GSettings.hpp) gain a key and lose one from one
 * version of the program to the next; GParserBuilder::updateConfigFile() brings the file a user
 * has edited up to date, keeping the user's values. The colour of the plot is a std::array, a
 * JSON array of exactly three values: a file with another number of them is refused.
 *
 * Run it from a working directory of your own; it writes ./config/GPlot.json and
 * ./config/GPlotTwoColours.json there.
 */

// Standard header files go here
#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <tuple>

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GExceptions.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GSettings.hpp"

namespace {

using Gem::Common::setting;

/** The settings of a plot, as the first version of the program knows them */
struct GPlotV1 {
    std::array<double, 3> background{1.0, 1.0, 1.0}; ///< Red, green and blue, each 0 to 1
    std::uint32_t width = 800;                       ///< The width in pixels
    std::string font = "Sans";                       ///< The font of the labels

    /** @brief The keys, in the order of the file @return The keys */
    static auto keys() {
        return std::make_tuple(
            setting(
                "background",
                &GPlotV1::background,
                "The colour behind the plot: red, green, blue"
            ),
            setting("width", &GPlotV1::width, "The width in pixels"),
            setting("font", &GPlotV1::font, "The font of the labels")
        );
    }
};

/** The settings of the plot as the second version knows them: a height is new, the font is gone */
struct GPlot {
    std::array<double, 3> background{1.0, 1.0, 1.0}; ///< Red, green and blue, each 0 to 1
    std::uint32_t width = 800;                       ///< The width in pixels
    std::uint32_t height = 600;                      ///< The height in pixels

    /** @brief The keys, in the order of the file @return The keys */
    static auto keys() {
        return std::make_tuple(
            setting(
                "background",
                &GPlot::background,
                "The colour behind the plot: red, green, blue"
            ),
            setting("width", &GPlot::width, "The width in pixels"),
            setting("height", &GPlot::height, "The height in pixels")
        );
    }

    /** @brief Refuses a colour value outside 0 to 1 */
    void check() const {
        for(double const value : background) {
            Gem::Common::checkThat(
                value >= 0. && value <= 1.,
                "GPlot: the colour value ",
                value,
                " is not 0 to 1"
            );
        }
    }
};

/** A colour of two values under the key of the plot's colour, to show that it is refused */
struct GPlotTwoColours {
    std::array<double, 2> background{0.5, 0.5}; ///< Two values where the plot has three

    /** @brief The keys @return The keys */
    static auto keys() {
        return std::make_tuple(setting("background", &GPlotTwoColours::background, "Two values"));
    }
};

} // namespace

/******************************************************************************/
/**
 * Writes the file of the first version, brings it up to date for the second, and shows that an
 * array of another length is refused.
 */
int main() {
    try {
        // The file as the first version left it, edited by its user (width and colour)
        const std::filesystem::path file = "./config/GPlot.json";
        std::filesystem::remove(file);
        Gem::Common::writeSettings(file, GPlotV1{.background = {0.9, 0.9, 0.8}, .width = 1024});

        // The second version brings the file up to date: the user's values stay, the new key is
        // added with its default, the key no version reads any more is dropped (and named)
        GPlot plot;
        Gem::Common::GParserBuilder gpb;
        Gem::Common::registerFileSettings(gpb, plot);
        gpb.updateConfigFile(file);
        plot.check();

        const std::string text = Gem::Common::loadTextDataFromFile(file);
        std::cout << "The plot is " << plot.width << " x " << plot.height << " pixels on ("
                  << plot.background[0] << ", " << plot.background[1] << ", " << plot.background[2]
                  << "); the file " << (text.contains("\"height\"") ? "has" : "lacks")
                  << " the key height and "
                  << (text.contains("\"font\"") ? "keeps" : "no longer has") << " the key font"
                  << '\n';

        // A colour is exactly three values: a file with two is refused, naming the key
        const std::filesystem::path two = "./config/GPlotTwoColours.json";
        std::filesystem::remove(two);
        Gem::Common::writeSettings(two, GPlotTwoColours{});
        try {
            (void)Gem::Common::readSettings<GPlot>(two);
            std::cout << "A colour of two values was read" << '\n';
            return 1;
        }
        catch(const Gem::Common::GException &e) {
            std::cout << "A colour of two values is refused:" << '\n' << e.what() << '\n';
        }
    }
    catch(const Gem::Common::GException &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
