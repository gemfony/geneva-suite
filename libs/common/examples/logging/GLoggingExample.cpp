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
 * The logger of the collection (common/GLogger.hpp), outside of any optimization: messages that
 * name their source, a log target of the program's own, and the log as a record stream beside it.
 *
 * Run it from a working directory of your own; it writes ./records/log.log there.
 */

// Standard header files go here
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Geneva header files go here
#include "common/GCommonEnums.hpp"
#include "common/GLogger.hpp"
#include "common/GRecordLogTarget.hpp"
#include "common/record/GTextSink.hpp"

namespace {

/**
 * A log target of the program's own: it writes each message to std::cout and counts the messages
 * of each source and kind. A target implements one function, log(); the logger calls it under its
 * mutex, one message at a time, so the target needs no lock of its own.
 */
class GSourceCounter : public Gem::Common::GBaseLogTarget {
public:
    /**
     * @brief Writes a message and counts it under its source and kind
     * @param message The message
     * @param severity The kind of message
     * @param source The source the message names; empty: none
     */
    void
    log(std::string const &message,
        Gem::Common::LogType severity,
        std::string const &source) const override {
        std::cout << message;
        ++counts_
            [(source.empty() ? std::string("(no source)") : source) + " " +
             Gem::Common::enumName(severity)];
    }

    /** @brief The number of messages of each source and kind @return The counts */
    [[nodiscard]] std::map<std::string, int> counts() const {
        return counts_;
    }

private:
    mutable std::map<std::string, int> counts_; ///< The messages of each source and kind
};

} // namespace

/******************************************************************************/
/**
 * Logs a few messages, some of them with a source, and shows what the targets received.
 */
int main() {
    // A target added to the logger replaces the console, which is used only while none is added
    auto const counter = std::make_shared<GSourceCounter>();
    GEM_LOGGER.addLogTarget(counter);
    // The same messages as a record stream: ./records/log.log, one line per message
    GEM_LOGGER.addLogTarget(
        std::make_shared<Gem::Common::GRecordLogTarget>(
            "log",
            std::vector<std::shared_ptr<Gem::Common::Record::GSink>>{
                std::make_shared<Gem::Common::Record::GTextSink>()
            }
        )
    );

    // A message names its source with withSource(): a part of a program, a module, a thread
    GEM_LOGGER << "The run starts" << '\n' << GEM_LOGGING;
    GEM_LOGGER.withSource("reader") << "Read 3 files" << '\n' << GEM_LOGGING;
    GEM_LOGGER.withSource("solver") << "Step 1 is done" << '\n' << GEM_LOGGING;
    GEM_LOGGER.withSource("solver") << "The step size is very small" << '\n' << GEM_WARNING;
    GEM_LOGGER.withSource("solver") << "Step 2 is done" << '\n' << GEM_LOGGING;

    // The targets are released before the program ends: the record stream closes its file
    auto const counts = counter->counts();
    GEM_LOGGER.resetLogTargets();

    std::cout << "Messages by source and kind:" << '\n';
    for(auto const &[key, n] : counts) {
        std::cout << "  " << key << ": " << n << '\n';
    }
    return 0;
}
