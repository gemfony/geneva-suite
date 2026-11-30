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
 * One description per settings struct (common/GSettings.hpp), outside of any optimization: the
 * settings of a small backup job. The struct states each key once, in settings(); its check() refuses
 * values that do not fit; the program reads the struct from its file (written with the defaults if
 * it is absent), lets the command line override what the user typed, writes a second file without a
 * program that reads it, and reads keys known only at run time through a GSettingsListT.
 *
 * Run it from a working directory of your own; it writes ./config/GBackupJob.json and
 * ./config/GBackupJob-written.json there.
 */

// Standard header files go here
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommandLineParser.hpp" // registerCLSettings() needs the command-line proxies
#include "common/GExceptions.hpp"
#include "common/GHmsDuration.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GSettings.hpp"

namespace {

using namespace std::chrono_literals;
using Gem::Common::GHmsDuration;
using Gem::Common::setting;
using Gem::Common::settingPair;

//! [settings-struct]
/** The settings of a backup job: a plain aggregate, each default stated once */
struct GBackupJob {
    std::vector<std::string> sources{"documents", "photos"}; ///< What is backed up
    std::string target = "/backup";                          ///< Where it goes
    std::chrono::minutes interval{60};                       ///< How often (a count of minutes)
    GHmsDuration max_runtime{2h};                            ///< Longest run ("hh:mm:ss"; 0: none)
    std::uint32_t keep_min = 3;                              ///< Backups always kept
    std::uint32_t keep_max = 10;                             ///< Backups kept at most
    bool compress = true;                                    ///< Whether to compress
    std::uint32_t level = 6;                                 ///< The compression level, 0 to 9
    bool verbose = false;                                    ///< Whether to say what it does
    std::optional<std::uint32_t> only_first;                 ///< Command line only: first n files

    /** @brief The keys, in the order of the file; each is a format contract @return The description */
    static auto settings() {
        return std::make_tuple(
            setting("sources", &GBackupJob::sources, "The directories that are backed up"),
            setting("target", &GBackupJob::target, "The directory the backups go to"),
            setting("interval_min", &GBackupJob::interval, "Minutes between two backups"),
            setting("max_runtime", &GBackupJob::max_runtime, "The longest run, hh:mm:ss (0: none)"),
            settingPair(
                "retention",
                setting("keep_min", &GBackupJob::keep_min, "Backups that are always kept"),
                setting("keep_max", &GBackupJob::keep_max, "Backups that are kept at most")
            ),
            setting("compress", &GBackupJob::compress, "Whether the backups are compressed"),
            setting("level", &GBackupJob::level, "The compression level, 0 (fast) to 9 (small)")
                .implicitValue(9),
            setting("verbose", &GBackupJob::verbose, "Say what is done").secondary(),
            setting(
                "only_first",
                &GBackupJob::only_first,
                "Back up only the first n files (a test)"
            )
                .hidden()
        );
    }
    //! [settings-struct]

    //! [settings-check]
    /** @brief Refuses values that do not fit together; it never corrects them */
    void check() const {
        Gem::Common::checkThat(not sources.empty(), "GBackupJob: there is nothing to back up");
        Gem::Common::checkThat(
            std::set<std::string>(sources.begin(), sources.end()).size() == sources.size(),
            "GBackupJob: a source is named twice"
        );
        Gem::Common::checkThat(
            keep_min <= keep_max,
            "GBackupJob: keep_min (",
            keep_min,
            ") is larger than keep_max (",
            keep_max,
            ")"
        );
        Gem::Common::checkThat(level <= 9, "GBackupJob: the level ", level, " is not 0 to 9");
    }
    //! [settings-check]
};

//! [settings-runtime]
/** The priorities of the sources, one key per source: the keys are known only at run time */
using Priorities = std::map<std::string, std::uint32_t>;

/** @brief A description built from data @param sources The sources @return One key per source */
Gem::Common::GSettingsListT<Priorities> priorityList(const std::vector<std::string> &sources) {
    Gem::Common::GSettingsListT<Priorities> list;
    for(const auto &source : sources) {
        list.add<std::uint32_t>(
            "priority_" + source,
            "The priority of " + source + " (1: first)",
            [source](const Priorities &p) { return p.contains(source) ? p.at(source) : 1U; },
            [source](Priorities &p, std::uint32_t v) { p[source] = v; }
        );
    }
    return list;
}
//! [settings-runtime]

} // namespace

/******************************************************************************/
/**
 * Reads the settings from the file and the command line, writes a second file and reads the
 * run-time keys.
 */
int main(int argc, char **argv) {
    try {
        //! [settings-read]
        // The file: written with the defaults if it is absent, then read; check() runs on it
        GBackupJob job = Gem::Common::readSettings<GBackupJob>("./config/GBackupJob.json");
        //! [settings-read]

        //! [settings-commandline]
        // The command line: every key is an option; only what the user typed replaces the file's value
        Gem::Common::GParserBuilder gpb;
        GBackupJob typed = job;
        Gem::Common::registerCLSettings(gpb, typed);
        if(gpb.parseCommandLine(argc, argv)) {
            return 0; // --help
        }
        Gem::Common::mergeGivenSettings(gpb, typed, job);
        job.check();
        //! [settings-commandline]

        // A file no program reads, written from values given in code (an existing file is kept)
        const std::filesystem::path written = "./config/GBackupJob-written.json";
        if(not std::filesystem::exists(written)) {
            Gem::Common::writeSettings(written, GBackupJob{.sources = {"mail"}, .keep_max = 5});
        }

        // Keys known only at run time
        const Priorities priorities = Gem::Common::readSettings(
            "./config/GBackupJobPriorities.json",
            Priorities{},
            priorityList(job.sources)
        );

        std::cout << "Backing up " << job.sources.size() << " source(s) to " << job.target
                  << " every " << job.interval.count() << " min, at most " << job.max_runtime
                  << ", keeping " << job.keep_min << " to " << job.keep_max << " backups"
                  << (job.compress ? ", compressed at level " + std::to_string(job.level) : "")
                  << (job.only_first ? ", only the first " + std::to_string(*job.only_first) : "")
                  << '\n';
        for(const auto &source : job.sources) {
            std::cout << "  " << source << ": priority "
                      << (priorities.contains(source) ? priorities.at(source) : 1U) << '\n';
        }
    }
    catch(const Gem::Common::gem_exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
