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

#include "common/GParserBuilder.hpp"
#include "common/GCommandLineParser.hpp"

// Standard library headers used directly in this translation unit
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <ios>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <ostream>
#include <ranges>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

// Other Geneva headers whose symbols are used directly
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GConfigEmission.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GJsonIO.hpp"
#include "common/GLogger.hpp"

// Boost headers used directly in this translation unit
#include <boost/json.hpp>
#include <boost/program_options/errors.hpp>
#include <boost/program_options/options_description.hpp>
#include <boost/program_options/parsers.hpp>
#include <boost/program_options/variables_map.hpp>

namespace Gem::Common {

/******************************************************************************/
/**
 * Initialization of static data members
 */
namespace {
// The defaults of the four process-wide switches, stated once (initialization and resetProcessSettings())
constexpr bool DEFAULT_UNKNOWN_KEY_IS_ERROR = true;
constexpr bool DEFAULT_CHECK_UNKNOWN_KEYS = true;
constexpr bool DEFAULT_UPDATE_IN_PLACE = false;
constexpr bool DEFAULT_EMIT_TIMESTAMP = true;
// The header of a configuration file the parser writes on its own (a missing file, an update)
constexpr std::string_view DEFAULT_CONFIG_HEADER =
    "This configuration file was automatically created by GParserBuilder";
} // namespace

std::mutex Gem::Common::GParserBuilder::configfile_parser_mutex_;
std::atomic<bool> Gem::Common::GParserBuilder::unknown_key_is_error_{DEFAULT_UNKNOWN_KEY_IS_ERROR};
std::atomic<bool> Gem::Common::GParserBuilder::check_unknown_keys_{DEFAULT_CHECK_UNKNOWN_KEYS};
std::atomic<bool> Gem::Common::GParserBuilder::update_in_place_{DEFAULT_UPDATE_IN_PLACE};
std::atomic<bool> Gem::Common::GParserBuilder::emit_timestamp_{DEFAULT_EMIT_TIMESTAMP};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief The standard constructor of the comment level.
 *
 * @param cl The comment level (index into a parameter's comment vector) this object represents
 */
GCommentLevel::GCommentLevel(std::size_t cl)
  : comment_level_(cl) { /* nothing */
}

/******************************************************************************/
/**
 * @brief Retrieves the current comment level.
 *
 * @return The comment level held by this object
 */
std::size_t GCommentLevel::commentLevel() const {
    return comment_level_;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief A constructor for individual items.
 *
 * @param option_name_var The single option name for this parsable item
 * @param comment_var The single comment describing this parsable item
 */
GParsableI::GParsableI(std::string const &option_name_var, std::string const &comment_var)
  : option_name_{option_name_var}
  , comment_{comment_var}
  , cl_(0) { /* nothing */
}

/******************************************************************************/
/**
 * @brief A constructor for vectors of option names and comments.
 *
 * @param option_name_vec The vector of option names for this parsable item
 * @param comment_vec The vector of comments (one per comment level) describing this parsable item
 */
GParsableI::GParsableI(
    std::vector<std::string> const &option_name_vec,
    std::vector<std::string> const &comment_vec
)
  : option_name_(option_name_vec)
  , comment_(comment_vec)
  , cl_(0) { /* nothing */
}

/******************************************************************************/
/**
 * @brief Retrieves the option name at the given position.
 *
 * @param pos The index into the option-name vector (defaults are defined in the header)
 * @return The option name stored at position @p pos
 */
std::string GParsableI::optionName(std::size_t pos) const {
    checkThat(
        pos < option_name_.size(),
        "Tried to access item at position ",
        pos,
        '\n',
        "where the size of the vector is ",
        option_name_.size()
    );

    return option_name_.at(pos);
}

/******************************************************************************/
/**
 * @brief Retrieves the comment that was assigned to this variable.
 *
 * @param pos The index into the comment vector (i.e. the comment level)
 * @return The comment string stored at position @p pos
 */
std::string GParsableI::comment(std::size_t pos) const {
    checkThat(
        pos < comment_.size(),
        "Tried to access item at position ",
        pos,
        '\n',
        "where the size of the vector is ",
        comment_.size()
    );

    return comment_.at(pos);
}

/******************************************************************************/
/**
 * @brief Checks whether comments have indeed been registered.
 *
 * @return true if at least one comment is registered, false otherwise
 */
bool GParsableI::hasComments() const {
    return not comment_.empty();
}

/******************************************************************************/
/**
 * @brief Retrieves the number of comments available.
 *
 * @return The number of registered comments (comment levels)
 */
std::size_t GParsableI::numberOfComments() const {
    return comment_.size();
}

/******************************************************************************/
/**
 * @brief Retrieves the number of option names registered for this parameter.
 *
 * @return The number of registered option names
 */
std::size_t GParsableI::numberOfOptionNames() const {
    return option_name_.size();
}

/******************************************************************************/
/**
 * @brief Appends what was streamed to the comment at the current level; the manipulators stay.
 *
 * @return A reference to this object (to allow chaining)
 */
GParsableI &GParsableI::appendFormatted_() {
    comment_.at(cl_) += format_.view();
    format_.str({});
    return *this;
}

/******************************************************************************/
/**
 * @brief Applies a std::ostream manipulator; what it writes goes to the comment at the current level.
 *
 * @param val A std::ostream manipulator function (e.g. std::endl)
 * @return A reference to this object (to allow chaining)
 */
GParsableI &GParsableI::operator<<(std::ostream &(*val)(std::ostream &)) {
    format_ << val;
    return appendFormatted_();
}

/******************************************************************************/
/**
 * @brief Applies a std::ios manipulator to the values streamed after it.
 *
 * @param val A std::ios manipulator function
 * @return A reference to this object (to allow chaining)
 */
GParsableI &GParsableI::operator<<(std::ios &(*val)(std::ios &)) {
    format_ << val;
    return appendFormatted_();
}

/******************************************************************************/
/**
 * @brief Applies a std::ios_base manipulator to the values streamed after it.
 *
 * @param val A std::ios_base manipulator function
 * @return A reference to this object (to allow chaining)
 */
GParsableI &GParsableI::operator<<(std::ios_base &(*val)(std::ios_base &)) {
    format_ << val;
    return appendFormatted_();
}

/******************************************************************************/
/**
 * @brief Allows to indicate the current comment level.
 *
 * Subsequent streamed text is appended to the comment at the selected level.
 *
 * @param cl A GCommentLevel object carrying the comment level to switch to
 * @return A reference to this object (to allow chaining)
 */
GParsableI &GParsableI::operator<<(GCommentLevel const &cl) {
    checkThat(cl.commentLevel() < comment_.size(), "no comment at level ", cl.commentLevel());

    cl_ = cl.commentLevel();
    return *this;
}

/******************************************************************************/
/**
 * @brief Allows to switch to the next comment level.
 *
 * Increments the current comment level by one; subsequent streamed text is
 * appended to the comment at the new level.
 *
 * @param nc A GNextComment tag object that triggers the level increment (unused)
 * @return A reference to this object (to allow chaining)
 */
GParsableI &GParsableI::operator<<([[maybe_unused]] GNextComment const &nc) {
    checkThat(cl_ + 1 < comment_.size(), "no comment at level ", cl_ + 1);

    // Increment the comment level
    cl_++;
    return *this;
}

/******************************************************************************/
/**
 * @brief Splits a comment into the lines of a configuration file.
 *
 * A newline is the only line break: a ';' is punctuation and stays where it is. Each line is trimmed;
 * empty ones are left out.
 *
 * @param comment The comment string to be split (an empty string yields no lines)
 * @return The lines obtained from @p comment
 */
std::vector<std::string> GParsableI::splitComment(std::string const &comment) {
    std::vector<std::string> results;

    std::istringstream buffer(comment);
    std::string line;
    while(std::getline(buffer, line)) {
        if(auto trimmed = Gem::Common::trimWhitespace(line); not trimmed.empty()) {
            results.push_back(std::move(trimmed));
        }
    }

    return results;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief A constructor for individual items.
 *
 * @param option_name_var The single option name for this file-parsable item
 * @param comment_var The single comment describing this file-parsable item
 * @param is_essential_var Whether this is an essential parameter (always written to the config file)
 */
GFileParsableI::GFileParsableI(
    std::string const &option_name_var,
    std::string const &comment_var,
    bool is_essential_var
)
  : GParsableI(option_name_var, comment_var)
  , is_essential_(is_essential_var) { /* nothing */
}

/******************************************************************************/
/**
 * @brief A constructor for vectors of option names and comments.
 *
 * @param option_name_vec The vector of option names for this file-parsable item
 * @param comment_vec The vector of comments (one per comment level) describing this file-parsable item
 * @param is_essential_var Whether this is an essential parameter (always written to the config file)
 */
GFileParsableI::GFileParsableI(
    std::vector<std::string> const &option_name_vec,
    std::vector<std::string> const &comment_vec,
    bool is_essential_var
)
  : GParsableI(option_name_vec, comment_vec)
  , is_essential_(is_essential_var) { /* nothing */
}

/******************************************************************************/
/**
 * @brief Checks whether this is an essential variable.
 *
 * @return true if this parameter is essential, false otherwise
 */
bool GFileParsableI::isEssential() const {
    return is_essential_;
}

/******************************************************************************/
/** @brief Executes a stored call-back function */
void GFileParsableI::executeCallBackFunction() {
    executeCallBackFunction_();
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A constructor for individual items
 *
 * @param option_name_var The single option name of this command-line parameter
 * @param comment_var The single comment associated with this command-line parameter
 */
GCLParsableI::GCLParsableI(std::string const &option_name_var, std::string const &comment_var)
  : GParsableI(option_name_var, comment_var) { /* nothing */
}

/******************************************************************************/
/**
 * A constructor for vectors
 *
 * @param option_name_vec The list of option names of this command-line parameter
 * @param comment_vec The list of comments associated with this command-line parameter
 */
GCLParsableI::GCLParsableI(
    std::vector<std::string> const &option_name_vec,
    std::vector<std::string> const &comment_vec
)
  : GParsableI(option_name_vec, comment_vec) { /* nothing */
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * The destructor
 */
GParserBuilder::~GParserBuilder() = default;

/******************************************************************************/
/**
 * The default constructor. Reads the environment variable GEM_CONFIG_BASE_DIR: if it is set and not
 * empty, the configuration files of this object are placed below the directory it names (see the
 * class comment).
 *
 * @throws GException if the variable is set under its former name GEM_CONFIG_BASENAME: ignored, it
 *         would have the files read from elsewhere without a word
 */
GParserBuilder::GParserBuilder() {
    const auto former = Gem::Common::environmentVariableAs<std::string>("GEM_CONFIG_BASENAME");
    checkThat(
        not former || former->empty(),
        "The environment variable GEM_CONFIG_BASENAME is called ",
        CONFIG_BASE_DIR_ENV,
        " now: set that one and unset the old one"
    );
    const auto base_dir =
        Gem::Common::environmentVariableAs<std::string>(std::string(CONFIG_BASE_DIR_ENV));
    if(base_dir && not base_dir->empty()) {
        config_base_dir_ = std::filesystem::path(*base_dir);
    }
}

/******************************************************************************/
/**
 * Applies an already-parsed configuration document to the registered options,
 * without touching the file. Runs the optional unknown-key diagnostic. This is
 * the "apply" half of parseConfigFile, separated so that callers (e.g. GFactoryT)
 * can read + parse a config file once and re-apply the cached document to many
 * freshly created objects.
 *
 * @param root The already-parsed JSON document to apply to the registered options
 * @param config_path The originating file path, used only for diagnostic messages (may be empty)
 * @param run_unknown_key_check Whether to run the unknown-key diagnostic for this load
 * @throws GException if the document is not an object, if the entry of a known key does not
 *         have the form its parameter needs, or if a value does not read as its parameter's type
 *         (the error names the key)
 */
void GParserBuilder::loadFromDocument(
    boost::json::value const &root,
    std::filesystem::path const &config_path,
    bool run_unknown_key_check
) {
    // A configuration document is always a JSON object at the root. Anything else is malformed.
    if(not root.is_object()) {
        throw GException(
            GErrorStreamer() << "Configuration file " << config_path.string() << '\n'
                             << "does not contain a JSON object at its root." << '\n'
        );
    }
    boost::json::object const &obj = root.get_object();

    // Diagnostic: detect configuration-file keys that no registered parameter
    // consumes (config/code drift -- a renamed or stale key). Runs only on a
    // genuine file parse (run_unknown_key_check == true): GFactoryT re-applies a
    // cached document to every produced object, and the check must not re-run per
    // object.
    if(run_unknown_key_check && check_unknown_keys_) {
        checkUnknownKeys_(obj, config_path);
    }

    // Load the data into our objects and execute the relevant call-back functions
    for(auto const &proxy_ptr : file_parameter_proxies_) {
        proxy_ptr->load_from(obj);
        proxy_ptr->executeCallBackFunction();
    }
}

/******************************************************************************/
/**
 * Records that a configuration-file key has a new name (see the header).
 *
 * @param former The key as an earlier version wrote it
 * @param key The key now
 */
void GParserBuilder::registerFormerKey(std::string former, std::string key) {
    former_keys_.insert_or_assign(
        std::move(former),
        FormerKey{.message = std::format("The key is called \"{}\" now.", key), .key = key}
    );
}

/******************************************************************************/
/**
 * Records that a configuration-file key is gone and what took its place (see the header).
 *
 * @param key The key as an earlier version wrote it
 * @param where_now What took its place, a sentence
 */
void GParserBuilder::registerRetiredKey(std::string key, std::string where_now) {
    former_keys_.insert_or_assign(
        std::move(key),
        FormerKey{.message = std::move(where_now), .key = {}}
    );
}

/******************************************************************************/
/**
 * Finds the keys of a configuration document that no registered parameter reads. The object of a
 * known group is searched as well; an unknown object is reported as a whole.
 *
 * @param obj The root object of the document
 * @return The keys, in the order of the document
 */
std::vector<GParserBuilder::UnknownKey>
GParserBuilder::unknownKeys_(boost::json::object const &obj) const {
    auto const known_keys = this->knownConfigKeys_();
    std::vector<UnknownKey> unknown;
    for(auto const &key_value : obj) {
        const std::string key(key_value.key());
        auto const known = known_keys.find(key);
        if(key == "header") {
            continue;
        }
        if(known == known_keys.end()) {
            unknown.push_back(
                {.key = key,
                 .known = known_keys | std::views::keys | std::ranges::to<std::vector>()}
            );
            continue;
        }
        if(known->second.empty() || not key_value.value().is_object()) {
            continue; // not a group, or a malformed one, which its parameter refuses
        }
        for(auto const &member : key_value.value().get_object()) {
            const std::string sub_key(member.key());
            if(std::ranges::find(known->second, sub_key) == known->second.end()) {
                unknown.push_back(
                    {.key = std::format("{}/{}", key, sub_key), .known = known->second}
                );
            }
        }
    }
    return unknown;
}

/******************************************************************************/
/**
 * Moves the value of every former key of a document to the name the key has now, so that an update of
 * the file keeps it. A new key that the file holds already counts, and the value of the former one is
 * dropped. Each former key found is logged, before its value is read: a value the new key refuses is
 * then known by the name the file has it under.
 *
 * @param obj The root object of the document
 * @param config_path The file, for the message
 */
void GParserBuilder::carryOverFormerKeys_(
    boost::json::object &obj,
    std::filesystem::path const &config_path
) const {
    // The object that holds a key (the root, or the group of "group/key", made if it is missing) --
    // none if the entry of the group is no object -- and the key's name there
    auto const place = [&obj](std::string const &key) {
        auto const slash = key.find('/');
        if(slash == std::string::npos) {
            return std::pair(&obj, key);
        }
        auto *const group = obj.emplace(key.substr(0, slash), boost::json::object{}).first;
        return std::pair(group->value().if_object(), key.substr(slash + 1));
    };
    for(auto const &unknown : this->unknownKeys_(obj)) {
        auto const former = former_keys_.find(unknown.key);
        if(former == former_keys_.end() || former->second.key.empty()) {
            continue;
        }
        auto const [from, old_name] = place(unknown.key);
        boost::json::value value = from->at(old_name);
        from->erase(old_name);
        // Only now: a group made for the new key may move the objects of the root
        auto const [to, new_name] = place(former->second.key);
        bool const moved = to != nullptr && to->emplace(new_name, std::move(value)).second;
        GEM_LOGGER << "Note: " << config_path.string() << ": the key \"" << unknown.key
                   << "\" is called \"" << former->second.key << "\" now; "
                   << (moved ? "its value is kept under the new name."
                             : "the file holds both, and the value of the new one counts.")
                   << '\n'
                   << GEM_LOGGING;
    }
}

/******************************************************************************/
/**
 * The unknown-key diagnostic of loadFromDocument(): detects configuration-file keys that no
 * registered parameter consumes (config/code drift -- a renamed or stale key), with the nearest
 * known key as a proposal. An unknown key is an error or, if unknown keys are allowed, a warning.
 *
 * @param obj The root object of the configuration document
 * @param config_path The originating file path, used only for diagnostic messages (may be empty)
 * @throws GException for an unknown key while unknown keys are errors
 */
void GParserBuilder::checkUnknownKeys_(
    boost::json::object const &obj,
    std::filesystem::path const &config_path
) const {
    for(auto const &[key, names] : this->unknownKeys_(obj)) {
        const std::string word = key.substr(key.find('/') + 1);
        const std::optional<std::string> nearest = nearestName(word, names);
        std::string proposal =
            nearest ? std::format("Did you mean \"{}\"?", *nearest) : "No known key is similar.";
        if(const auto former = former_keys_.find(key); former != former_keys_.end()) {
            proposal = former->second.message;
        }
        if(unknown_key_is_error_) {
            throw GException(
                GErrorStreamer() << "Configuration file " << config_path.string() << '\n'
                                 << "contains the unknown key \"" << key
                                 << "\" that no registered parameter consumes. " << proposal << '\n'
                                 << "A program started with " << IGNORE_UNKNOWN_KEYS_FLAG
                                 << " warns about such a key and ignores it." << '\n'
            );
        }
        GEM_LOGGER << "In GParserBuilder::loadFromDocument(): Warning!" << '\n'
                   << "Configuration file " << config_path.string() << '\n'
                   << "contains the unknown key \"" << key
                   << "\" that no registered parameter consumes; it will be ignored. " << proposal
                   << '\n'
                   << GEM_LOGGING;
    }
}

/******************************************************************************/
/**
 * Shared implementation of parseConfigFile() and updateConfigFile(): reads @p config_file (creating it
 * from defaults if absent), applies its values to the registered options and, when @p do_rewrite is set
 * and the file already existed, rewrites it in canonical form (stale keys dropped, existing values kept,
 * new keys defaulted). The access to the file is serialized by the config-file mutex; the call-backs
 * run without it, so that one of them may read another configuration file.
 *
 * @param config_file The path to the configuration file that should be parsed (and, when do_rewrite, rewritten)
 * @param captured An optional pointer to a JSON document that, if non-null, receives the parsed options
 * @param do_rewrite Whether to rewrite the file in canonical form after applying it
 * @param rewrite_header The header for a rewrite; empty uses the standard auto-created header
 * @throws GException if the file cannot be resolved, read, parsed or applied (a value of the
 *         wrong form, an unknown key while unknown keys are errors, a call-back that throws) or
 *         rewritten; the message names the file and the cause
 */
void GParserBuilder::doParseConfigFile_(
    std::filesystem::path const &config_file,
    boost::json::value *captured,
    bool do_rewrite,
    std::string const &rewrite_header
) {
    boost::json::value root; // holds the parsed configuration document

    std::filesystem::path config_path = config_file; // the resolved path, once it is known

    try {
        // Resolve the path (creating the base directory if needed) and ensure the file exists.
        bool file_existed = false;
        {
            // One access at a time, so that several objects that read the same file may be created
            // concurrently
            std::scoped_lock const lk(GParserBuilder::configfile_parser_mutex_);
            config_path = this->resolveConfigPathAndEnsureFile(config_file, file_existed);

            // Parse the configuration document (Boost.JSON's parser does not accept a path directly).
            root = Gem::Common::parseJsonFile(config_path);
        }
        if(do_rewrite && root.is_object()) {
            this->carryOverFormerKeys_(root.get_object(), config_path);
        }

        // Optionally hand the parsed document back to the caller (e.g. GFactoryT) so
        // it can cache it and avoid re-reading + re-parsing the file on every
        // produce() call.
        if(captured != nullptr) {
            *captured = root;
        }

        // Apply the parsed values to the registered options. Factored out so a
        // cached document can be re-applied without touching the file again. In update mode the
        // unknown-key diagnostic is suppressed -- stale keys are dropped by design and reported
        // (below) at info level instead of warned about.
        this->loadFromDocument(root, config_path, /* run_unknown_key_check = */ not do_rewrite);

        // Update-in-place: having applied the on-disk values to the registered options (absent keys
        // fell back to their defaults), rewrite the file in canonical form. Only an existing file is
        // rewritten -- a missing one was just created from defaults above, which is already canonical.
        if(do_rewrite && file_existed) {
            this->reportAndRewriteConfigFile(root, config_path, rewrite_header);
        }
    }
    catch(std::exception const &e) {
        // A failed parse is never reported by a return value alone: a caller that ignored it ran
        // on its defaults while the file said otherwise. This adds the file to the cause; like
        // every error, it is logged where it is finally handled.
        throw GException(
            GErrorStreamer() << "The configuration file " << config_path.string()
                             << " could not be read or applied:" << '\n'
                             << e.what() << '\n'
                             << "Correct the file, or remove it to have it written anew with "
                             << "the default values." << '\n'
        );
    }
}

/******************************************************************************/
/**
 * Whether a configuration file exists, at the place parseConfigFile() reads it from. Nothing is
 * created, neither the file nor the base directory.
 *
 * @param config_file The path of the configuration file
 * @return Whether the file exists
 */
bool GParserBuilder::configFileExists(std::filesystem::path const &config_file) const {
    return std::filesystem::exists(this->belowBaseDir_(config_file));
}

/******************************************************************************/
/**
 * @brief Resolves @p config_file against the configured base directory, creates the file (and its
 * directory) from defaults if it does not yet exist, and validates an existing file (regular file,
 * ".json" extension). Sets @p file_existed and returns the resolved path.
 */
std::filesystem::path GParserBuilder::resolveConfigPathAndEnsureFile(
    std::filesystem::path const &config_file,
    bool &file_existed
) {
    // Assemble a path object from the config file, possibly adding a base directory
    std::filesystem::path const config_path = this->belowBaseDir_(config_file);
    // Check that the configuration file exists.
    // If not, create a default version
    file_existed = std::filesystem::exists(config_path);
    if(not file_existed) {
        GEM_LOGGER << "Note: In GParserBuilder::parseConfigFile():" << '\n'
                   << "Configuration file " << config_path.string() << " does not exist." << '\n'
                   << "We will try to create a file with default values for you." << '\n'
                   << GEM_LOGGING;

        // Not writeConfigFile(), which refuses an existing file: another process that starts in
        // the same directory may create the file in the meantime. Both write the same defaults, each
        // replaces the file as a whole, and the last one to rename wins harmlessly.
        this->createConfigFile_(
            config_path,
            std::string(DEFAULT_CONFIG_HEADER),
            true // write_all == true
        );
    }
    else { // config_file exists
        // Is it a regular file ?
        if(not std::filesystem::is_regular_file(config_path)) {
            throw GException(
                GErrorStreamer() << config_path.string() << " exists but is no regular file."
                                 << '\n'
            );
        }

        // We require the file to have the json extension
        if(config_path.extension() != ".json") {
            throw GException(
                GErrorStreamer() << config_path.string()
                                 << " does not have the required extension \".json\"" << '\n'
            );
        }
    }

    return config_path;
}

/******************************************************************************/
/**
 * The top-level keys of a configuration file that the registered parameters occupy. Each
 * parameter reports the key it occupies; combined parameters nest their sub-options under a
 * single group label, which is then the top-level key, and name the keys of the group.
 *
 * @return Each key with the keys of its group (groupConfigKeys(); empty for a single parameter)
 */
std::map<std::string, std::vector<std::string>> GParserBuilder::knownConfigKeys_() const {
    std::map<std::string, std::vector<std::string>> known_keys;
    for(auto const &proxy_ptr : file_parameter_proxies_) {
        known_keys.emplace(proxy_ptr->topLevelConfigKey(), proxy_ptr->groupConfigKeys());
    }
    return known_keys;
}

/******************************************************************************/
/**
 * @brief Update-in-place rewrite: reports on-disk keys that no registered parameter consumes, then
 * rewrites @p config_path in canonical form (header from @p rewrite_header, values from the registered
 * options that were just loaded from @p root).
 */
void GParserBuilder::reportAndRewriteConfigFile(
    boost::json::value const &root,
    std::filesystem::path const &config_path,
    std::string const &rewrite_header
) {
    // Report which on-disk keys are being dropped because no registered parameter consumes them.
    // root is an object: loadFromDocument() refused anything else before this call
    std::vector<std::string> dropped;
    for(auto const &unknown : this->unknownKeys_(root.get_object())) {
        auto const former = former_keys_.find(unknown.key);
        dropped.push_back(
            former == former_keys_.end()
                ? unknown.key
                : std::format("{} ({})", unknown.key, former->second.message)
        );
    }
    if(not dropped.empty()) {
        GEM_LOGGER << "Note: In GParserBuilder::reportAndRewriteConfigFile(): "
                   << config_path.string() << '\n'
                   << "dropping " << dropped.size()
                   << " stale key(s) no registered parameter consumes: "
                   << (dropped | std::views::join_with(std::string(", ")) |
                       std::ranges::to<std::string>())
                   << '\n'
                   << GEM_LOGGING;
    }

    std::string const header =
        rewrite_header.empty() ? std::string(DEFAULT_CONFIG_HEADER) : rewrite_header;
    std::scoped_lock const lk(GParserBuilder::configfile_parser_mutex_);
    this->atomicReplaceConfigFile_(
        config_path,
        this->buildConfigDocument_(header, true /* write_all */)
    );
}

/******************************************************************************/
/**
 * Reads and parses a configuration file, applying the values to the registered options. When
 * update-in-place is globally enabled (setUpdateInPlace(true)), an existing file it reads is also
 * rewritten in canonical form.
 *
 * @param config_file The path of the configuration file to read and parse
 * @param captured An optional pointer to a JSON document that, if non-null, receives the parsed options
 * @throws GException if the file cannot be read or applied (see doParseConfigFile_())
 */
void GParserBuilder::parseConfigFile(
    std::filesystem::path const &config_file,
    boost::json::value *captured
) {
    this->doParseConfigFile_(config_file, captured, /* do_rewrite = */ update_in_place_);
}

/******************************************************************************/
/**
 * Update-in-place: parse @p config_file (if it exists) into the registered options and rewrite it in
 * canonical form -- stale keys dropped, existing values preserved (also that of a key's former name),
 * newly-registered parameters defaulted, comments/order refreshed. Unconditional (independent of the global update-in-place flag). A missing file
 * is created from defaults. The rewrite is atomic.
 *
 * @param config_file The path of the configuration file to update in place
 * @param header An optional header comment; empty uses the standard auto-created header
 * @throws GException if the file cannot be read, applied or rewritten (see doParseConfigFile_())
 */
void GParserBuilder::updateConfigFile(
    std::filesystem::path const &config_file,
    std::string const &header
) {
    this->doParseConfigFile_(config_file, nullptr, /* do_rewrite = */ true, header);
}

/******************************************************************************/
/**
 * Globally enables (true) or disables (false, the default) update-in-place. When enabled, every successful
 * parseConfigFile() that read an existing file also rewrites it in canonical form. Intended to be called
 * once at program startup (mirrors setCheckUnknownKeys()).
 *
 * @param enabled Whether parseConfigFile should rewrite the files it reads
 */
void GParserBuilder::setUpdateInPlace(bool enabled) {
    update_in_place_ = enabled;
}

/******************************************************************************/
/**
 * Retrieves whether update-in-place is globally enabled.
 *
 * @return true if parseConfigFile rewrites the files it reads, false otherwise
 */
bool GParserBuilder::updateInPlace() {
    return update_in_place_;
}

/******************************************************************************/
/**
 * Globally enables (true, the default) or disables (false) the creation-timestamp line in a generated
 * config's header. Disabling it produces byte-stable, reproducible output for a config set that is checked
 * into version control (the config-reference tree), where a changing timestamp would otherwise show as a
 * spurious diff on every regeneration. Intended to be called once at program startup.
 *
 * @param enabled Whether the header should carry the creation timestamp
 */
void GParserBuilder::setEmitTimestamp(bool enabled) {
    emit_timestamp_ = enabled;
}

/******************************************************************************/
/**
 * Retrieves whether the header creation-timestamp line is emitted.
 *
 * @return true if a generated config's header carries the creation timestamp, false otherwise
 */
bool GParserBuilder::emitTimestamp() {
    return emit_timestamp_;
}

/******************************************************************************/
/**
 * Writes out a configuration file. An existing file is refused: this function creates a file, it does
 * not replace one (the update of an existing file is updateConfigFile()). Like parseConfigFile(),
 * it places a relative path below the directory GEM_CONFIG_BASE_DIR names, if it was set.
 *
 * @param config_file The name of the configuration file to be written
 * @param header A descriptive comment to be output at the top of the configuration file
 * @param write_all A boolean parameter that indicates whether all or only essential parameters should be written
 */
void GParserBuilder::writeConfigFile(
    std::filesystem::path const &config_file,
    std::string const &header,
    bool write_all
) const {
    std::filesystem::path const config_path = this->belowBaseDir_(config_file);

    // Is config_path a directory ?
    if(std::filesystem::is_directory(config_path)) {
        throw GException(GErrorStreamer() << config_path.string() << " is a directory." << '\n');
    }

    // We do not allow to overwrite existing files
    if(std::filesystem::exists(config_path) && std::filesystem::is_regular_file(config_path)) {
        throw GException(
            GErrorStreamer() << "The configuration file " << config_path.string()
                             << " exists; writeConfigFile() does not overwrite a file "
                             << "(updateConfigFile() rewrites an existing one)" << '\n'
        );
    }

    this->createConfigFile_(config_path, header, write_all);
}

/******************************************************************************/
/**
 * The path of a configuration file below the directory GEM_CONFIG_BASE_DIR names, if it was set
 * when this object was constructed: a relative path is resolved against it, an absolute one stays
 * as it is (std::filesystem's operator/).
 *
 * @param config_file The path of a configuration file as the caller gives it
 * @return The path the file is read from or written to
 */
std::filesystem::path
GParserBuilder::belowBaseDir_(std::filesystem::path const &config_file) const {
    return config_base_dir_.empty() ? config_file : config_base_dir_ / config_file;
}

/******************************************************************************/
/**
 * Writes the configuration file from the registered options, creating its directory if needed. The file
 * is replaced as a whole (atomicReplaceConfigFile_()), so a reader never sees a part of it, and a file
 * that another process has created in the meantime is replaced by the same defaults.
 *
 * @param config_file The name of the configuration file to be written
 * @param header A descriptive comment to be output at the top of the configuration file
 * @param write_all A boolean parameter that indicates whether all or only essential parameters should be written
 */
void GParserBuilder::createConfigFile_(
    std::filesystem::path const &config_file,
    std::string const &header,
    bool write_all
) const {
    // Refused before a directory is created for it
    checkThat(
        config_file.extension() == ".json",
        config_file.string(),
        " does not have the required extension \".json\""
    );
    {
        // Make sure the target directory exists, creating it if necessary. We auto-create a
        // missing config FILE here (this is the "does not exist" path of parseConfigFile), so we
        // must also create a missing config DIRECTORY -- otherwise, on a fresh run directory with
        // no config/ folder, writing the very first config would fail before any config could be
        // created.
        // The parent, not remove_filename(): that keeps a trailing separator, and a regular file
        // tested with one does not exist, so it would never be found to be no directory
        const std::filesystem::path target_dir = config_file.parent_path();
        if(not target_dir.empty()) {
            if(std::filesystem::exists(target_dir)) {
                if(not std::filesystem::is_directory(target_dir)) {
                    throw GException(
                        GErrorStreamer() << "The target path " << target_dir.string()
                                         << " is not a directory." << '\n'
                    );
                }
            }
            else {
                std::error_code ec;
                std::filesystem::create_directories(target_dir, ec);
                if(ec) {
                    throw GException(
                        GErrorStreamer() << "Could not create the target directory "
                                         << target_dir.string() << ": " << ec.message() << '\n'
                    );
                }
                GEM_LOGGER << "Note: In GParserBuilder::writeConfigFile():" << '\n'
                           << "The configuration directory " << target_dir.string()
                           << " did not exist and was created for you." << '\n'
                           << GEM_LOGGING;
            }
        }
    }

    // Assemble the canonical document (shared with the update-in-place rewrite) before the file is
    // written, so that a refusal (no options registered) leaves no empty file behind.
    this->atomicReplaceConfigFile_(config_file, this->buildConfigDocument_(header, write_all));
}

/******************************************************************************/
/**
 * Builds the canonical configuration document: a header (the given header split into comment lines as
 * GParsableI::splitComment() splits a description, plus a creation timestamp) followed by one entry per
 * registered file option, each carrying its comment, registered default and current value. Shared by
 * writeConfigFile() and the update-in-place rewrite so both emit byte-identical structure.
 *
 * @param header A header comment to place at the top of the file
 * @param write_all Whether to also emit non-essential options
 * @return The assembled JSON document (a JSON object at the root)
 */
boost::json::value
GParserBuilder::buildConfigDocument_(std::string const &header, bool write_all) const {
    checkThat(
        not file_parameter_proxies_.empty(),
        "No file parameters are registered, so there is no configuration file to write (they are "
        "registered with registerFileParameter())"
    );

    boost::json::object root;

    // Output a header comment array (one line per element). Insertion order is preserved, so the
    // header is emitted first, ahead of every parameter.
    boost::json::array header_lines;
    for(auto const &h : GFileParsableI::splitComment(header)) {
        header_lines.emplace_back(h);
    }
    // The creation timestamp is omitted when byte-stable output is requested (e.g. a version-controlled
    // config-reference tree, where a changing timestamp would be a spurious diff on every regeneration).
    if(emit_timestamp_) {
        header_lines.emplace_back(Gem::Common::currentTimeAsString());
    }
    root["header"] = boost::json::object{{"comment", std::move(header_lines)}};

    // Output variables and values
    for(auto const &v_ptr : file_parameter_proxies_) {
        // Only write out the parameter(s) if they are either essential or it
        // has been requested to write out all parameters regardless
        if(not write_all && not v_ptr->isEssential()) {
            continue;
        }

        // Output the actual data of this parameter object to the document
        v_ptr->save_to(root);
    }

    return {std::move(root)};
}

/******************************************************************************/
/**
 * Atomically replaces @p config_file with the serialization of @p document
 * (Gem::Common::replaceFileAtomically()). It serves the creation of a missing file and the update of an
 * existing one (writeConfigFile() deliberately refuses an existing file), so an interrupted write can
 * never truncate a live config and a reader never sees a part of one. Its callers have checked the
 * .json extension (createConfigFile_(), resolveConfigPathAndEnsureFile()). A symbolic link to a file
 * is followed, so that a configuration file several programs share stays shared.
 *
 * @param config_file The target configuration file (.json) to replace
 * @param document The JSON document to serialize
 */
void GParserBuilder::atomicReplaceConfigFile_(
    std::filesystem::path const &config_file,
    boost::json::value const &document
) const {
    Gem::Common::replaceFileAtomically(
        std::filesystem::exists(config_file) ? std::filesystem::canonical(config_file)
                                             : config_file,
        [&document](std::ostream &os) {
            Gem::Common::prettyPrintJson(os, document);
            os << '\n';
        },
        "GParserBuilder::atomicReplaceConfigFile_()"
    );
}

/******************************************************************************/
/**
 * Provides information on the number of configuration options stored in this class
 *
 * @return The number of configuration options stored in this class
 */
std::size_t GParserBuilder::numberOfFileOptions() const {
    return file_parameter_proxies_.size();
}

/******************************************************************************/
/**
 * Globally enables (true, the default) or disables (false) the diagnostic
 * that detects unknown configuration-file keys. Intended to be called
 * once at program startup.
 *
 * @param enabled Whether the unknown-key diagnostic should be enabled
 */
void GParserBuilder::setCheckUnknownKeys(bool enabled) {
    check_unknown_keys_ = enabled;
}

/******************************************************************************/
/**
 * Retrieves whether the unknown-configuration-key diagnostic is enabled
 *
 * @return true if the unknown-key diagnostic is enabled, false otherwise
 */
bool GParserBuilder::checkUnknownKeys() {
    return check_unknown_keys_;
}

/******************************************************************************/
/**
 * Globally selects whether an unknown configuration-file key is treated as an
 * error (true, the default: a misspelled key would otherwise leave its default in
 * force unnoticed) or merely a warning (false; what a program's --ignore_unknown_keys
 * selects). Only takes effect when the check is enabled via setCheckUnknownKeys(true).
 *
 * @param is_error Whether an unknown key should throw (true) instead of warning (false)
 */
void GParserBuilder::setUnknownKeyIsError(bool is_error) {
    unknown_key_is_error_ = is_error;
}

/******************************************************************************/
/**
 * Retrieves whether unknown configuration-file keys are treated as an error
 *
 * @return true if unknown keys are treated as an error, false if they only warn
 */
bool GParserBuilder::unknownKeyIsError() {
    return unknown_key_is_error_;
}

/******************************************************************************/
/**
 * Restores the four process-wide switches to their defaults: update-in-place off, the creation
 * timestamp on, the unknown-key check on, an unknown key an error rather than a warning. Meant for
 * tests, which share one process.
 */
void GParserBuilder::resetProcessSettings() {
    unknown_key_is_error_ = DEFAULT_UNKNOWN_KEY_IS_ERROR;
    check_unknown_keys_ = DEFAULT_CHECK_UNKNOWN_KEYS;
    update_in_place_ = DEFAULT_UPDATE_IN_PLACE;
    emit_timestamp_ = DEFAULT_EMIT_TIMESTAMP;
}

/******************************************************************************/
/**
 * Parses the command line for options
 *
 * @param argc The argument count
 * @param argv The argument vector
 * @param verbose If set to true, the function will emit information about the parsed parameters
 * @return A boolean indicating whether help was requested (true) or not (false)
 * @throws GCommandLineError if the command line is malformed (an unknown option, a value that does
 *         not read as its type, a missing value, a word that belongs to no option); it carries the
 *         help text
 */
bool GParserBuilder::parseCommandLine(int argc, char **argv, bool verbose) {
    // All options, the hidden ones included: what is parsed, and what --show_all lists
    std::string const usage_string = std::string("Usage: ") + argv[0] + " [options]";
    boost::program_options::options_description all(usage_string);
    describeCLOptions_(all, true /* show_all */, true /* with_help */);
    auto const vm = parseAgainst_(argc, argv, all, usage_string, false /* permissive */);

    // Emit a help message, if necessary and let the caller of this function know
    if(vm.contains("show_all")) {
        std::cout << all << '\n';
        return GCL_HELP_REQUESTED;
    }
    if(vm.contains("help")) {
        std::cout << helpText_(usage_string) << '\n';
        return GCL_HELP_REQUESTED;
    }

    if(verbose) {
        std::cout << "GParserBuilder::parseCommandLine():" << '\n'
                  << "Working with the following options:" << '\n';
        for(auto const &p_ptr : cl_parameter_proxies_) {
            std::cout << p_ptr->content() << '\n';
        }
        std::cout << '\n';
    }

    return GCL_NO_HELP_REQUESTED;
}

/******************************************************************************/
/**
 * Reads the command-line options registered so far and ignores everything else (--help among it),
 * without error: an early parse, for a program that learns from a few options (--module) which
 * further options exist. parseCommandLine() later reads the same command line with all options. An
 * abbreviated long name is matched against the options known so far only.
 *
 * @param argc The argument count
 * @param argv The argument vector
 * @throws GCommandLineError if a known option is malformed (a missing value, a value that does not
 *         read as its type)
 */
void GParserBuilder::parseKnownOptions(int argc, char **argv) {
    std::string const usage_string = std::string("Usage: ") + argv[0] + " [options]";
    boost::program_options::options_description known(usage_string);
    describeCLOptions_(known, true /* show_all */, false /* with_help */);
    parseAgainst_(argc, argv, known, usage_string, true /* permissive */);
}

/******************************************************************************/
/**
 * Whether the last parse (parseCommandLine() or parseKnownOptions()) found an option on the command
 * line, as opposed to assigning its default -- so that an option given explicitly can win over a
 * choice made in code. An option given with the value of its default counts as given.
 *
 * @param option_name The option's name; a short form after a comma ("client,c") is ignored
 * @return true if the option was given on the command line
 * @throws GException if no command-line option of that name is registered
 */
bool GParserBuilder::givenExplicitly(std::string const &option_name) const {
    auto const long_name = [](std::string const &name) { return name.substr(0, name.find(',')); };
    std::string const key = long_name(option_name);
    checkThat(
        std::ranges::any_of(
            cl_parameter_proxies_,
            [&](auto const &p_ptr) { return long_name(p_ptr->optionName(0)) == key; }
        ),
        "no command-line option \"",
        key,
        "\" is registered"
    );
    return given_explicitly_.contains(key);
}

/******************************************************************************/
/**
 * Starts a section of the help text: the command-line options registered after this call are listed
 * under @p caption (those registered before any section directly under the usage line). --help and
 * --show_all head the first section.
 *
 * @param caption The heading of the section's options under --help and --show_all
 * @param hidden_caption The heading under which --show_all lists the section's hidden options, after
 *        the section; if empty, they are listed in the section itself
 */
void GParserBuilder::beginCLSection(std::string const &caption, std::string const &hidden_caption) {
    cl_sections_.push_back({.caption = caption, .hidden_caption = hidden_caption});
}

/******************************************************************************/
/**
 * Registers a flag: an option without a value, such as --client. @p flag is set to true if the
 * option is given and to false if not.
 *
 * @param option_name The name of the option
 * @param flag The variable that is set to whether the option is given
 * @param comment A comment to be shown in the command-line help
 * @return A reference to the registered parameter proxy, to allow further configuration
 */
GCLParsableI &GParserBuilder::registerCLFlag(
    std::string const &option_name,
    bool &flag,
    std::string const &comment
) {
    checkNotRegistered_(option_name, cl_parameter_proxies_);
    return addCLProxy_(
        std::make_unique<GCLSemanticParsableParameter>(
            option_name,
            comment,
            [&flag] { return boost::program_options::bool_switch(&flag); },
            [&flag] { return std::string(flag ? "true" : "false"); }
        )
    );
}

/******************************************************************************/
/**
 * Stores a command-line proxy in the current section of the help text (the unnamed one under the
 * usage line if no section was begun).
 *
 * @param proxy The proxy to store
 * @return The stored proxy, to allow further configuration
 */
GCLParsableI &GParserBuilder::addCLProxy_(std::unique_ptr<GCLParsableI> proxy) {
    if(cl_sections_.empty()) {
        cl_sections_.emplace_back(); // The unnamed section, listed directly under the usage line
    }
    proxy->section_ = cl_sections_.size() - 1;
    cl_parameter_proxies_.push_back(std::move(proxy));
    return *cl_parameter_proxies_.back();
}

/******************************************************************************/
/**
 * Adds the command-line options to an options description, grouped by the sections of the help
 * text in the order they were begun: an unnamed first section directly under the description's own
 * caption (the usage line), every other section as a group under its caption, followed by a group
 * of its hidden options if it names a caption for them. A group without options is left out.
 *
 * @param desc The options description to which the options are added
 * @param show_all Whether the hidden options are added too (for the parse and for --show_all)
 * @param with_help Whether --help and --show_all are added, at the head of the first section
 */
void GParserBuilder::describeCLOptions_(
    boost::program_options::options_description &desc,
    bool show_all,
    bool with_help
) const {
    namespace ProgramOptions = boost::program_options;

    std::size_t const n_sections = std::max<std::size_t>(cl_sections_.size(), 1);
    for(std::size_t pos = 0; pos < n_sections; ++pos) {
        CLSection const section = pos < cl_sections_.size() ? cl_sections_[pos] : CLSection{};
        bool const under_usage = (0 == pos and section.caption.empty());

        ProgramOptions::options_description listed(section.caption);
        ProgramOptions::options_description hidden(section.hidden_caption);
        ProgramOptions::options_description &target = under_usage ? desc : listed;

        if(0 == pos and with_help) {
            target.add_options()("help,h", "Emit help message")(
                "show_all",
                "Show all available options"
            );
        }
        for(auto const &p_ptr : cl_parameter_proxies_) {
            if(p_ptr->section_ != pos or (p_ptr->hidden_ and not show_all)) {
                continue;
            }
            p_ptr->save_to(
                (p_ptr->hidden_ and not section.hidden_caption.empty()) ? hidden : target
            );
        }

        if(not under_usage and not listed.options().empty()) {
            desc.add(listed);
        }
        if(not hidden.options().empty()) {
            desc.add(hidden);
        }
    }
}

/******************************************************************************/
namespace {
/**
 * Refuses a word of the command line that belongs to no option: Boost.ProgramOptions skips it, so
 * that the run would go on with other settings than those typed.
 *
 * @param parsed The words of the command line, as Boost.ProgramOptions assigned them to the options
 * @throws boost::program_options::error naming the first such word and the option before it
 */
void refuseLeftoverWord(boost::program_options::parsed_options const &parsed) {
    std::string place;
    for(auto const &option : parsed.options) {
        if(option.position_key >= 0) { // set for a word that stands for itself only
            throw boost::program_options::error(
                std::format(
                    "the word \"{}\"{} belongs to no option; an option begins with -- and takes "
                    "one "
                    "value (repeat it for more), a flag takes none",
                    option.original_tokens.empty() ? "" : option.original_tokens.front(),
                    place
                )
            );
        }
        place = std::format(" after --{}", option.string_key);
    }
}
} // namespace

/******************************************************************************/
/**
 * Parses the command line against an options description, records which options were given (not
 * defaulted; by their long names, the keys of the variables map) and assigns the values.
 *
 * @param argc The argument count
 * @param argv The argument vector
 * @param desc The options to read
 * @param usage_string The usage line, for the help text of an error
 * @param permissive Whether options @p desc does not know, and words that belong to no option, are
 *        ignored instead of refused
 * @return The variables map of the parse
 * @throws GCommandLineError if the command line is malformed; a malformed command line is the
 *         user's error, so the caller decides what happens (uncaught: the fatal report, exit code 1)
 */
boost::program_options::variables_map GParserBuilder::parseAgainst_(
    int argc,
    char **argv,
    boost::program_options::options_description const &desc,
    std::string const &usage_string,
    bool permissive
) {
    namespace ProgramOptions = boost::program_options;
    given_explicitly_.clear();
    ProgramOptions::variables_map vm;
    try {
        ProgramOptions::command_line_parser parser(argc, argv);
        parser.options(desc);
        if(permissive) {
            parser.allow_unregistered();
        }
        auto const parsed = parser.run();
        if(not permissive) {
            refuseLeftoverWord(parsed);
        }
        ProgramOptions::store(parsed, vm);
        ProgramOptions::notify(vm);
    }
    catch(ProgramOptions::error const &e) {
        throw GCommandLineError(
            std::string("Malformed command line: ") + e.what() + " (--help lists the options)",
            helpText_(usage_string)
        );
    }
    for(auto const &[key, value] : vm) {
        if(not value.defaulted()) {
            given_explicitly_.insert(key);
        }
    }
    return vm;
}

/******************************************************************************/
/**
 * The text --help prints: the usage line, then the options that are not hidden, by section.
 *
 * @param usage_string The usage line ("Usage: <program> [options]")
 * @return The help text
 */
std::string GParserBuilder::helpText_(std::string const &usage_string) const {
    boost::program_options::options_description listed(usage_string);
    describeCLOptions_(listed, false /* show_all */, true /* with_help */);
    std::ostringstream text;
    text << listed;
    return text.str();
}

/******************************************************************************/
/**
 * Provides information on the number of command line configuration options
 * stored in this class
 *
 * @return The number of registered command-line configuration options
 */
std::size_t GParserBuilder::numberOfCLOptions() const {
    return cl_parameter_proxies_.size();
}

/******************************************************************************/
// The options with a call-back of the types GParserBuilder.hpp declares (extern template), so that
// a translation unit without common/GCommandLineParser.hpp registers them and links
template struct Detail::GCLCallBackOptionT<bool>;
template struct Detail::GCLCallBackOptionT<std::int8_t>;
template struct Detail::GCLCallBackOptionT<std::uint8_t>;
template struct Detail::GCLCallBackOptionT<std::int16_t>;
template struct Detail::GCLCallBackOptionT<std::uint16_t>;
template struct Detail::GCLCallBackOptionT<std::int32_t>;
template struct Detail::GCLCallBackOptionT<std::uint32_t>;
template struct Detail::GCLCallBackOptionT<std::int64_t>;
template struct Detail::GCLCallBackOptionT<std::uint64_t>;
template struct Detail::GCLCallBackOptionT<float>;
template struct Detail::GCLCallBackOptionT<double>;
template struct Detail::GCLCallBackOptionT<std::string>;
template struct Detail::GCLCallBackOptionT<std::chrono::nanoseconds>;
template struct Detail::GCLCallBackOptionT<std::chrono::microseconds>;
template struct Detail::GCLCallBackOptionT<std::chrono::milliseconds>;
template struct Detail::GCLCallBackOptionT<std::chrono::seconds>;
template struct Detail::GCLCallBackOptionT<std::chrono::minutes>;
template struct Detail::GCLCallBackOptionT<std::chrono::hours>;
template struct Detail::GCLCallBackOptionT<GHmsDuration>;
template struct Detail::GCLCallBackOptionT<GNumberOrAuto>;

/******************************************************************************/

} /* namespace Gem::Common */
