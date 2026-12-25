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

#include "common/GFileExchangeRun.hpp"

// Standard header files go here
#include <algorithm>
#include <cstddef>
#include <fstream>
#include <ios>
#include <iterator>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctionsT.hpp"

namespace Gem::Common {

namespace {
/**
 * @brief The run directories of this process that exist and are not kept (removeRunDirectoriesNow())
 * @return The set, built once
 */
std::set<std::filesystem::path> &liveRunDirectories() {
    static std::set<std::filesystem::path> directories;
    return directories;
}
/** @brief Guards liveRunDirectories() @return The mutex */
std::mutex &liveRunDirectoriesMutex() {
    static std::mutex mutex;
    return mutex;
}
} // namespace

/******************************************************************************/
namespace {

/**
 * @brief The last lines of a file, bounded in lines and bytes
 *
 * @param p The file; a missing file gives an empty text
 * @return At most 20 lines of the last 4096 bytes
 */
std::string tailOf(std::filesystem::path const &p) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if(not in) {
        return {};
    }
    std::streamoff const size = in.tellg();
    in.seekg(std::max<std::streamoff>(0, size - 4096));
    std::string tail{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};

    // Count the lines from the end; a final newline ends the last line and starts none
    std::size_t end = tail.size();
    if(end > 0 and tail[end - 1] == '\n') {
        --end;
    }
    std::size_t begin = end;
    for(std::size_t lines = 0; begin > 0; --begin) {
        if(tail[begin - 1] == '\n' and ++lines == 20) {
            break;
        }
    }
    return tail.substr(begin);
}

/**
 * @brief The path of an input or of the result within the run directory, normalized ("config/a.json"
 * for "./config/a.json"), so that its first part names the entry of the directory it lies in
 *
 * @param p The path as the caller gives it
 * @return The normalized path
 * @throws GException if @p p names no file or leaves the run directory
 */
std::filesystem::path belowRunDirectory(std::filesystem::path const &p) {
    auto normal = p.lexically_normal();
    checkThat(
        normal.is_relative() and normal.has_filename() and *normal.begin() != "..",
        "In runWithFileExchange(): the path of an input or of the result must be relative to the "
        "run directory, name a file and stay in the directory: ",
        p.string()
    );
    return normal;
}

} // namespace

/******************************************************************************/
/**
 * Creates the directory parent/prefix-UUID, and the parent if it is missing.
 *
 * @param parent The directory in which the run directory is created
 * @param prefix The first part of the run directory's name
 * @throws GException or std::filesystem::filesystem_error if the directory cannot be created
 */
GRunDirectory::GRunDirectory(std::filesystem::path const &parent, std::string const &prefix)
  : path_(std::filesystem::absolute(parent / (prefix + "-" + generateUuidV4()))) {
    std::filesystem::create_directories(parent);
    checkThat(
        std::filesystem::create_directory(path_),
        "In GRunDirectory: the run directory ",
        path_.string(),
        " exists already"
    );
    const std::scoped_lock lock(liveRunDirectoriesMutex());
    liveRunDirectories().insert(path_);
}

/******************************************************************************/
/**
 * Removes the directory with all it holds, unless it is kept. A failure to remove it is ignored:
 * a destructor does not throw, and a directory left behind holds nothing a later run reads.
 */
GRunDirectory::~GRunDirectory() {
    if(not keep_) {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    try {
        const std::scoped_lock lock(liveRunDirectoriesMutex());
        liveRunDirectories().erase(path_);
    }
    // NOLINTNEXTLINE(bugprone-empty-catch): a destructor does not throw; the entry only names a path
    catch(...) {
    }
}

/******************************************************************************/
/**
 * Removes every run directory of this process that exists now and is not kept (see the header).
 */
void removeRunDirectoriesNow() noexcept {
    try {
        const std::scoped_lock lock(liveRunDirectoriesMutex());
        for(const auto &path : liveRunDirectories()) {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
        liveRunDirectories().clear();
    }
    // NOLINTNEXTLINE(bugprone-empty-catch): best effort before the process leaves
    catch(...) {
    }
}

/******************************************************************************/
/**
 * The absolute path of the directory.
 *
 * @return The path, valid as long as this object lives
 */
std::filesystem::path const &GRunDirectory::path() const {
    return path_;
}

/******************************************************************************/
/**
 * Leaves the directory in place when this object ends.
 */
void GRunDirectory::keep() {
    keep_ = true;
    const std::scoped_lock lock(liveRunDirectoriesMutex());
    liveRunDirectories().erase(path_);
}

/******************************************************************************/
/**
 * Runs a program in a directory of its own with file exchange. The run directory is
 * parent/name-UUID, the name being the program's file name; it is removed at the end, also when an
 * exception leaves this function, unless the spec says keep. The program's output goes to
 * PROGRAM_OUTPUT_FILE in it.
 *
 * The result file is read only if the program exited with 0. A program that a time limit or a stop
 * request ended -- with end_on_stop_request also one that ended while a stop was requested -- gives
 * no result even if it wrote one: what it wrote may be incomplete. The caller tells an error from an
 * interruption by result.program.end.
 *
 * @param spec The program, its arguments, the files to exchange and the limits of the run
 * @param parent The directory in which the run directory is created
 * @return How the program ended, the result file's content, the tail of its output and where it ran
 * @throws GException if the path of an input or of the result is absolute or leaves the run
 * directory, an input cannot be written, or the program cannot be run (see runExternalCommand()); std::filesystem::filesystem_error if a directory or
 * link cannot be created
 */
// NOLINTBEGIN(readability-function-size): one run, step by step: the inputs, the program, the result, the cleanup
GFileExchangeResult
runWithFileExchange(GFileExchangeSpec const &spec, std::filesystem::path const &parent) {
    // NOLINTEND(readability-function-size)
    GRunDirectory directory(parent, spec.program.filename().string());
    if(spec.keep) {
        directory.keep();
    }
    auto const &dir = directory.path();

    // What the run writes is its own, never a link into link_from
    std::vector<std::filesystem::path> own_names{PROGRAM_OUTPUT_FILE};
    if(not spec.result.empty()) {
        own_names.push_back(*belowRunDirectory(spec.result).begin());
    }
    for(auto const &input : spec.inputs) {
        own_names.push_back(*belowRunDirectory(input.first).begin());
    }

    if(not spec.link_from.empty()) {
        for(auto const &entry : std::filesystem::directory_iterator(spec.link_from)) {
            auto const name = entry.path().filename();
            if(std::ranges::find(own_names, name) != own_names.end()) {
                continue;
            }
            auto const target = std::filesystem::absolute(entry.path());
            if(entry.is_directory()) {
                std::filesystem::create_directory_symlink(target, dir / name);
            }
            else {
                std::filesystem::create_symlink(target, dir / name);
            }
        }
    }

    for(auto const &[name, content] : spec.inputs) {
        auto const file = dir / belowRunDirectory(name);
        std::filesystem::create_directories(file.parent_path());
        std::ofstream out(file, std::ios::binary);
        out << content;
        out.close();
        checkThat(
            not out.fail(),
            "In runWithFileExchange(): cannot write the input ",
            file.string()
        );
    }

    std::vector<std::string> arguments = spec.arguments;
    for(auto &argument : arguments) {
        for(auto pos = argument.find(RUN_DIRECTORY); pos != std::string::npos;
            pos = argument.find(RUN_DIRECTORY, pos + dir.string().size())) {
            argument.replace(pos, RUN_DIRECTORY.size(), dir.string());
        }
    }

    GProgramLimits limits = spec.limits;
    if(spec.run_inside) {
        limits.working_directory = dir;
    }

    GFileExchangeResult result;
    result.directory = dir;
    result.program = runExternalCommand(spec.program, arguments, dir / PROGRAM_OUTPUT_FILE, limits);
    result.output_tail = tailOf(dir / PROGRAM_OUTPUT_FILE);
    if(result.program.end == ProgramEnd::EXITED and result.program.code == 0 and
       not spec.result.empty() and std::filesystem::exists(dir / spec.result)) {
        result.result = loadTextDataFromFile(dir / spec.result);
    }
    return result;
}

/******************************************************************************/

/******************************************************************************/
std::vector<std::string> optionWords(std::string_view options) {
    std::vector<std::string> words;
    std::istringstream stream{std::string(options)};
    for(std::string word; stream >> word;) {
        words.push_back(std::move(word));
    }
    return words;
}

/******************************************************************************/
std::string runFileArgument(std::string_view option, std::string_view name) {
    return std::string(option) + std::string(RUN_DIRECTORY) + "/" + std::string(name);
}

/******************************************************************************/
bool exitedWithSuccess(GProgramResult const &run) {
    return run.end == ProgramEnd::EXITED and run.code == 0;
}

/******************************************************************************/
std::string fileExchangeFailure(std::string const &what, GFileExchangeResult const &run) {
    std::ostringstream message;
    message << what << '\n' << "Command: " << run.program.command << '\n';
    if(not run.output_tail.empty()) {
        message << "Last lines of the program's output:" << '\n' << run.output_tail << '\n';
    }
    return message.str();
}

/******************************************************************************/

} /* namespace Gem::Common */
