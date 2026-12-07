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

#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard headers go here
#include <concepts>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// Boost headers go here
#include <boost/any.hpp>
#include <boost/program_options/errors.hpp>
#include <boost/program_options/options_description.hpp>
#include <boost/program_options/value_semantic.hpp>

// Geneva header files go here
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GMoveOnlyFunctionT.hpp"
#include "common/GParserBuilder.hpp"

/******************************************************************************/
/**
 * @file
 * The command-line part of GParserBuilder: the proxies of command-line options and the
 * registration that needs them. A program that registers command-line options (its settings
 * struct with registerCLSettings()) includes this header; it brings in Boost.ProgramOptions, which the configuration files of a class do not need,
 * so GParserBuilder.hpp leaves it out.
 */

namespace Gem::Common {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class specifies the interface of parsable command line parameters. Note
 * that this class cannot be copied; copy and move are explicitly deleted.
 */
class GCLParsableI : public GParsableI {
    // We want GParserBuilder to be able to call our private load- and save functions
    friend class GParserBuilder;

public:
    /** @brief A constructor for individual items */
    GCLParsableI(std::string const &option_name_var, std::string const &comment_var);
    /** @brief A constructor for vectors */
    GCLParsableI(
        std::vector<std::string> const &option_name_vec,
        std::vector<std::string> const &comment_vec
    );

    /** @brief The destructor */
    ~GCLParsableI() override = default;

    /***************************************************************************/
    // Prevent copying, moving and default construction
    GCLParsableI() = delete;
    GCLParsableI(GCLParsableI const &) = delete;
    GCLParsableI(GCLParsableI &&) = delete;
    GCLParsableI &operator=(GCLParsableI const &) = delete;
    GCLParsableI &operator=(GCLParsableI &&) = delete;

    /**
     * @brief Lists this option only under --show_all, not under --help (false: under both again);
     * it is read from the command line all the same
     */
    GCLParsableI &setHidden(bool hidden = true) {
        hidden_ = hidden;
        return *this;
    }
    /** @brief Whether this option is listed only under --show_all */
    [[nodiscard]] bool isHidden() const {
        return hidden_;
    }

protected:
    /**
     * @brief Registers this option with a Boost.ProgramOptions options description
     * @param desc The options description to which this option is added
     */
    virtual void save_to(boost::program_options::options_description &desc) const = 0;

    /**
     * @brief Returns the content of this object as a std::string
     * @return A human-readable representation of this option's name and value
     */
    [[nodiscard]] virtual std::string content() const = 0;

private:
    bool hidden_ = false; ///< Whether --help leaves this option out (--show_all lists it)
    std::size_t section_ =
        0; ///< The section of the help text it is listed in (GParserBuilder::beginCLSection())
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * This class wraps a reference to individual command line parameters.
 *
 * @tparam parameter_type The type of the referenced command-line parameter
 */
template <typename parameter_type>
class GCLReferenceParsableParameterT // NOLINT(cppcoreguidelines-special-member-functions)
  : public GCLParsableI {
    // We want GParserBuilder to be able to call our private functions
    friend class GParserBuilder;

public:
    /***************************************************************************/
    /**
	  * A constructor that initializes the internal reference
	  *
	  * @param stored_reference The variable to which the parsed value will be assigned
	  * @param option_name_var The option name of this command-line parameter
	  * @param comment_var The comment associated with this command-line parameter
	  * @param def_val The default value used when the option is absent from the command line
	  * @param implicit_allowed Whether the option may be given without a value (e.g. --server vs --server=true)
	  * @param impl_val The implicit value used when only the option name is given
	  */
    GCLReferenceParsableParameterT(
        parameter_type &stored_reference,
        std::string const &option_name_var,
        std::string const &comment_var,
        parameter_type def_val,
        bool implicit_allowed,
        parameter_type impl_val
    )
      : GCLParsableI(option_name_var, withNames(comment_var))
      , stored_reference_(stored_reference)
      , def_val_(std::move(def_val))
      , implicit_allowed_(implicit_allowed)
      , impl_val_(std::move(impl_val)) {
        static_assert(
            not std::is_enum_v<parameter_type> || NamedEnum<parameter_type>,
            "An enumeration on the command line is read by name: give it a name table "
            "(gem_enum_names(), see common/GCommonEnums.hpp)"
        );
    }

    /***************************************************************************/
    // Prevent copying, moving and default construction
    GCLReferenceParsableParameterT() = delete;
    GCLReferenceParsableParameterT(GCLReferenceParsableParameterT<parameter_type> const &) = delete;
    GCLReferenceParsableParameterT(GCLReferenceParsableParameterT<parameter_type> &&) = delete;
    GCLReferenceParsableParameterT<parameter_type> &
    operator=(GCLReferenceParsableParameterT<parameter_type> const &) = delete;
    GCLReferenceParsableParameterT<parameter_type> &
    operator=(GCLReferenceParsableParameterT<parameter_type> &&) = delete;

private:
    /***************************************************************************/
    /**
	  * The help text of the option: for an enumeration with the list of its names appended, so
	  * that a comment need not repeat them
	  *
	  * @param comment The comment given at the registration
	  * @return The comment, for an enumeration followed by "(one of A, B or C)"
	  */
    static std::string withNames(std::string const &comment) {
        if constexpr(NamedEnum<parameter_type>) {
            return comment + " (one of " + enumNameList<parameter_type>() + ")";
        }
        else {
            return comment;
        }
    }

    /***************************************************************************/
    /**
     * @brief Whether the value is shown through valueText(): Boost.ProgramOptions would show an
     * enumeration as its number, a duration not at all and an 8-bit integer as a character
     */
    static constexpr bool HAS_VALUE_TEXT =
        NamedEnum<parameter_type> || IntegralDuration<parameter_type> ||
        std::is_same_v<parameter_type, std::int8_t> || std::is_same_v<parameter_type, std::uint8_t>;

    /***************************************************************************/
    /**
	  * The text of a value of an enumeration, a duration or an 8-bit integer, as the command line
	  * takes it
	  *
	  * @param value The value
	  * @return The name of an enumeration's value, the count of a duration, the number
	  */
    static std::string valueText(parameter_type const &value) {
        if constexpr(NamedEnum<parameter_type>) {
            return enumName(value);
        }
        else if constexpr(IntegralDuration<parameter_type>) {
            return std::to_string(value.count());
        }
        else {
            return std::to_string(+value);
        }
    }

    /***************************************************************************/
    /**
	  * Registers this option with a Boost.ProgramOptions options description
	  *
	  * @param desc The options description to which this option is added
	  */
    void save_to(boost::program_options::options_description &desc) const override {
        namespace ProgramOptions = boost::program_options;
        auto *value = ProgramOptions::value<parameter_type>(&stored_reference_);
        if constexpr(HAS_VALUE_TEXT) {
            // An enumeration is read by its name (or its number), a duration as its count and an
            // 8-bit integer as a number (see validate() below); the help text shows the default so
            value->default_value(def_val_, valueText(def_val_));
            if(GCL_IMPLICIT_ALLOWED == implicit_allowed_) {
                value->implicit_value(impl_val_, valueText(impl_val_));
            }
        }
        else {
            value->default_value(def_val_);
            if(GCL_IMPLICIT_ALLOWED == implicit_allowed_) {
                value->implicit_value(impl_val_);
            }
        }
        desc.add_options()(this->optionName().c_str(), value, this->comment().c_str());
    }

    /***************************************************************************/
    /**
	  * Returns the content of this object as a std::string
	  *
	  * @return A human-readable representation of this option's name and value
	  */
    [[nodiscard]] std::string content() const override {
        std::ostringstream result;
        if constexpr(HAS_VALUE_TEXT) {
            result << this->optionName() << " :\t" << valueText(stored_reference_) << "\t"
                   << ((stored_reference_ != def_val_) ? "default: " + valueText(def_val_)
                                                       : std::string());
        }
        else {
            result << this->optionName() << " :\t" << stored_reference_ << "\t"
                   << ((stored_reference_ != def_val_)
                           ? "default: " + Gem::Common::to_string(def_val_)
                           : std::string());
        }
        return result.str();
    }

    /***************************************************************************/

    parameter_type
        &stored_reference_;  ///< Holds the reference to which the parsed value will be assigned
    parameter_type def_val_; ///< Holds the default value
    bool
        implicit_allowed_; ///< Indicates, whether implicit values (e.g. --server=true vs. --server) are allowed
    parameter_type impl_val_; ///< Holds an implicit value used if only the option name is given
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A command-line option whose Boost.ProgramOptions value semantic comes from a function: a flag
 * (GParserBuilder::registerCLFlag()) or an option that may be given several times
 * (GParserBuilder::registerCLRepeatableParameter()).
 */
class GCLSemanticParsableParameter : public GCLParsableI {
public:
    /**
     * @brief Stores the option's name and comment, the function that makes its value semantic
     * (a new object, which Boost.ProgramOptions owns) and the one that describes its value
     */
    GCLSemanticParsableParameter(
        std::string const &option_name_var,
        std::string const &comment_var,
        std::function<boost::program_options::value_semantic *()> make_semantic,
        std::function<std::string()> describe_value
    )
      : GCLParsableI(option_name_var, comment_var)
      , make_semantic_(std::move(make_semantic))
      , describe_value_(std::move(describe_value)) { /* nothing */
    }

private:
    /** @brief Registers this option with a Boost.ProgramOptions options description */
    void save_to(boost::program_options::options_description &desc) const override {
        desc.add_options()(
            (this->optionName()).c_str(),
            make_semantic_(),
            (this->comment()).c_str()
        );
    }
    /** @brief Returns the option's name and value as a std::string */
    [[nodiscard]] std::string content() const override {
        return this->optionName() + " :\t" + describe_value_();
    }

    std::function<boost::program_options::value_semantic *()>
        make_semantic_; ///< Makes the value semantic the option is registered with
    std::function<std::string()> describe_value_; ///< Describes the current value
};

/******************************************************************************/
namespace Detail {
/**
 * @brief The text of a command-line value, for the help text and the parsed options
 * @param value The value @return Its name (an enumeration), its count (a duration), the values
 * separated by blanks (a vector or an array), else its to_string(). A path is a range of paths, and
 * the one element of a path of one name is that path, so a path takes its to_string() and never the
 * branch of a range.
 */
template <typename value_type>
std::string clValueText(value_type const &value) {
    if constexpr(NamedEnum<value_type>) {
        return enumName(value);
    }
    else if constexpr(IntegralDuration<value_type>) {
        return std::to_string(value.count());
    }
    else if constexpr(
        requires { value.begin(); } && not std::is_same_v<value_type, std::string> &&
        not std::is_same_v<value_type, std::filesystem::path>
    ) {
        std::string text;
        for(auto const &element : value) {
            text += (text.empty() ? "" : " ") + clValueText(element);
        }
        return text;
    }
    else {
        return Gem::Common::to_string(value);
    }
}

/**
 * @brief The error for a command-line value that cannot be read, its %value% filled in
 * @param message The message, with Boost.ProgramOptions' placeholders @param value The text given
 * @return The error, to be thrown
 */
inline boost::program_options::error_with_option_name
clValueError(std::string const &message, std::string const &value) {
    boost::program_options::error_with_option_name error(message);
    error.set_substitute("value", value);
    return error;
}
} /* namespace Detail */

/******************************************************************************/
/**
 * Adds an option that may be given several times (--module a --module b) to the command line
 * parameters. @p values receives all values in the order they are given, and @p def_val if the
 * option is not given.
 *
 * @tparam parameter_type The type of one value
 * @param option_name The name of the option
 * @param values The vector that receives the values
 * @param comment A comment to be shown in the command-line help
 * @param def_val The values if the option is not given (none by default)
 * @return A reference to the registered parameter proxy, to allow further configuration
 */
template <typename parameter_type>
GCLParsableI &GParserBuilder::registerCLRepeatableParameter(
    std::string const &option_name,
    std::vector<parameter_type> &values,
    std::string const &comment,
    std::vector<parameter_type> const &def_val
) {
    checkNotRegistered_(option_name, cl_parameter_proxies_);
    namespace ProgramOptions = boost::program_options;
    return addCLProxy_(
        std::make_shared<GCLSemanticParsableParameter>(
            option_name,
            comment,
            [&values, def_val] {
                return ProgramOptions::value<std::vector<parameter_type>>(&values)->default_value(
                    def_val,
                    Detail::clValueText(def_val) // no text for an empty default in the help
                );
            },
            [&values] { return Detail::clValueText(values); }
        )
    );
}

/******************************************************************************/
/**
 * Adds an option whose value is handed to a function after the parse: the value given, or
 * @p def_val if the option is not given (Boost.ProgramOptions calls the notifier of a value with a
 * default in either case). The body of GParserBuilder::registerCLParameter() with a call-back.
 *
 * @tparam parameter_type The type of the value (a std::vector for an option that may be given
 *         several times)
 * @param gpb The parser the option is registered on
 * @param option_name The name of the option
 * @param def_val The value if the option is not given
 * @param call_back The function that receives the value
 * @param comment A comment to be shown in the command-line help
 * @return A reference to the registered parameter proxy, to allow further configuration
 */
template <typename parameter_type>
GCLParsableI &Detail::GCLCallBackOptionT<parameter_type>::registerOption(
    GParserBuilder &gpb,
    std::string const &option_name,
    parameter_type const &def_val,
    GMoveOnlyFunctionT<void(parameter_type)> call_back,
    std::string const &comment
) {
    GParserBuilder::checkNotRegistered_(option_name, gpb.cl_parameter_proxies_);
    checkThat(call_back != nullptr, "Tried to register an empty call-back function");
    namespace ProgramOptions = boost::program_options;
    // Boost.ProgramOptions copies its notifier; the call-back is shared, not copied
    auto const shared_call_back =
        std::make_shared<GMoveOnlyFunctionT<void(parameter_type)>>(std::move(call_back));
    auto const last = std::make_shared<parameter_type>(def_val);
    return gpb.addCLProxy_(
        std::make_shared<GCLSemanticParsableParameter>(
            option_name,
            comment,
            [def_val, shared_call_back, last] {
                return ProgramOptions::value<parameter_type>()
                    ->default_value(def_val, Detail::clValueText(def_val))
                    ->notifier([shared_call_back, last](parameter_type const &value) {
                        *last = value;
                        (*shared_call_back)(value);
                    });
            },
            [last] { return Detail::clValueText(*last); }
        )
    );
}

/******************************************************************************/
/**
 * Adds an option without a default to the command line parameters: @p parameter receives the value
 * only if the option is given (Boost.ProgramOptions calls the notifier of a value without default
 * only then), and is left as it was otherwise. It takes the place of a reserved value that means
 * "not given"; an empty string is refused, naming the option. With @p implicit_value, the option
 * given without a value takes that one.
 *
 * @tparam parameter_type The type of the value
 * @param option_name The name of the option
 * @param parameter The optional that receives the value
 * @param comment A comment to be shown in the command-line help
 * @param implicit_value The value of the option given without one; not set: it needs a value
 * @return A reference to the registered parameter proxy, to allow further configuration
 */
template <typename parameter_type>
GCLParsableI &GParserBuilder::registerCLParameter(
    std::string const &option_name,
    std::optional<parameter_type> &parameter,
    std::string const &comment,
    std::optional<std::type_identity_t<parameter_type>> const &implicit_value
) {
    checkNotRegistered_(option_name, cl_parameter_proxies_);
    namespace ProgramOptions = boost::program_options;
    const std::string long_name = option_name.substr(0, option_name.find(','));
    return addCLProxy_(
        std::make_shared<GCLSemanticParsableParameter>(
            option_name,
            comment,
            [&parameter, long_name, implicit_value] {
                auto *semantic = ProgramOptions::value<parameter_type>()->notifier(
                    [&parameter, long_name](parameter_type const &value) {
                        if constexpr(
                            std::is_same_v<parameter_type, std::string> ||
                            std::is_same_v<parameter_type, std::filesystem::path>
                        ) {
                            // "Not set" is said by leaving the option out, never by an empty value
                            if(value.empty()) {
                                throw ProgramOptions::error(
                                    "the option --" + long_name +
                                    " was given an empty value; to leave it unset, leave it out"
                                );
                            }
                        }
                        parameter = value;
                    }
                );
                if(implicit_value) {
                    semantic->implicit_value(*implicit_value, Detail::clValueText(*implicit_value));
                }
                return semantic;
            },
            [&parameter] {
                if(not parameter) {
                    return std::string("(not given)");
                }
                if constexpr(NamedEnum<parameter_type>) {
                    return enumName(*parameter);
                }
                else if constexpr(IntegralDuration<parameter_type>) {
                    return std::to_string(parameter->count());
                }
                else {
                    return Gem::Common::to_string(*parameter);
                }
            }
        )
    );
}

/******************************************************************************/

} /* namespace Gem::Common */

namespace boost {
/******************************************************************************/
/**
 * Reads the value of a command-line option that is an enumeration with names (see
 * gem_enum_names() in common/GCommonEnums.hpp): its name, or the number of one of its values, as a configuration
 * file holds them. Boost.ProgramOptions finds this overload through the argument boost::any (it
 * looks for validate() by argument-dependent lookup), which is why it lives in namespace boost;
 * it is preferred to the library's generic one, which reads a value through operator>>.
 *
 * @tparam enum_type The enumeration
 * @param v Receives the value
 * @param values The texts given for the option (one)
 * @throws boost::program_options::error_with_option_name if the text is neither a name nor the
 *         number of a value; the text lists the names and proposes the nearest one, if one is close
 */
template <Gem::Common::NamedEnum enum_type>
// NOLINTNEXTLINE(readability-identifier-naming): the name Boost.ProgramOptions looks for
void validate(
    boost::any &v,
    std::vector<std::string> const &values,
    enum_type * /* type tag */,
    int
) {
    namespace ProgramOptions = boost::program_options;
    ProgramOptions::validators::check_first_occurrence(v);
    std::string const &text = ProgramOptions::validators::get_single_string(values);
    if(auto const value = Gem::Common::enumFromName<enum_type>(text)) {
        v = boost::any(*value);
        return;
    }
    if(auto const number = Gem::Common::parseWhole<std::int64_t>(text)) {
        for(auto const &entry : Gem::Common::Detail::enum_names_v<enum_type>) {
            if(std::cmp_equal(*number, std::to_underlying(entry.first))) {
                v = boost::any(entry.first);
                return;
            }
        }
    }
    std::vector<std::string> names;
    names.reserve(std::size(Gem::Common::Detail::enum_names_v<enum_type>));
    for(auto const &entry : Gem::Common::Detail::enum_names_v<enum_type>) {
        names.emplace_back(entry.second);
    }
    const std::optional<std::string> nearest = Gem::Common::nearestName(text, names);
    // NOLINTNEXTLINE(bugprone-exception-copy-constructor-throws): a Boost.ProgramOptions type
    throw Gem::Common::Detail::clValueError(
        "the argument ('%value%') for option '%canonical_option%' is not one of the names " +
            Gem::Common::enumNameList<enum_type>() + " (or the number of one)" +
            (nearest ? "; did you mean " + *nearest + "?" : std::string()),
        text
    );
}

/******************************************************************************/
/**
 * Reads the value of a command-line option that is a duration with an integral count (see
 * Gem::Common::IntegralDuration): the count, in the duration's unit, as a configuration file holds
 * it. A count that is no time limit (negative, or too large for a deadline, see
 * Gem::Common::checkedDuration()) is refused. Found as the overload for enumerations above is; the
 * standard gives a duration no operator>> that the library's generic one could use.
 *
 * @tparam duration_type The duration
 * @param v Receives the value
 * @param values The texts given for the option (one)
 * @throws boost::program_options::error_with_option_name if the text is not such a count
 */
template <Gem::Common::IntegralDuration duration_type>
// NOLINTNEXTLINE(readability-identifier-naming): the name Boost.ProgramOptions looks for
void validate(
    boost::any &v,
    std::vector<std::string> const &values,
    duration_type * /* type tag */,
    int
) {
    namespace ProgramOptions = boost::program_options;
    ProgramOptions::validators::check_first_occurrence(v);
    std::string const &text = ProgramOptions::validators::get_single_string(values);
    if(auto const count = Gem::Common::parseWhole<typename duration_type::rep>(text)) {
        if(Gem::Common::Detail::isTimeLimit<duration_type>(*count)) {
            v = boost::any(duration_type(*count));
            return;
        }
    }
    // NOLINTNEXTLINE(bugprone-exception-copy-constructor-throws): a Boost.ProgramOptions type
    throw Gem::Common::Detail::clValueError(
        "the argument ('%value%') for option '%canonical_option%' is not a time limit: it must "
        "be " +
            Gem::Common::Detail::durationRule<duration_type>(),
        text
    );
}
/******************************************************************************/
/**
 * Reads the value of a command-line option that is a path: the text as given. The library's
 * generic reading would take it through the stream operator of a path, which reads a quoted text
 * and ends an unquoted one at its first blank. Found as the overload for enumerations above is.
 *
 * @param v Receives the value
 * @param values The texts given for the option (one)
 */
// NOLINTNEXTLINE(readability-identifier-naming): the name Boost.ProgramOptions looks for
inline void validate(
    boost::any &v,
    std::vector<std::string> const &values,
    std::filesystem::path * /* type tag */,
    int
) {
    namespace ProgramOptions = boost::program_options;
    ProgramOptions::validators::check_first_occurrence(v);
    v = boost::any(std::filesystem::path(ProgramOptions::validators::get_single_string(values)));
}

/******************************************************************************/
/**
 * Reads the value of a command-line option of an unsigned integral type or of a signed char
 * (std::int8_t): a whole number in the type's range. The library's generic reading (lexical_cast)
 * would take "-1" as an unsigned type's largest value, and a signed char as a character ("7" as
 * 55). Found as the overload for enumerations above is.
 *
 * @tparam integral_type The integral type
 * @param v Receives the value
 * @param values The texts given for the option (one)
 * @throws boost::program_options::error_with_option_name if the text is no such number
 */
template <std::integral integral_type>
    requires (std::unsigned_integral<integral_type> ||
              std::is_same_v<integral_type, signed char>) &&
             (not std::is_same_v<integral_type, bool>)
// NOLINTNEXTLINE(readability-identifier-naming): the name Boost.ProgramOptions looks for
void validate(
    boost::any &v,
    std::vector<std::string> const &values,
    integral_type * /* type tag */,
    int
) {
    namespace ProgramOptions = boost::program_options;
    ProgramOptions::validators::check_first_occurrence(v);
    std::string const &text = ProgramOptions::validators::get_single_string(values);
    if(auto const number = Gem::Common::parseWhole<integral_type>(text)) {
        v = boost::any(*number);
        return;
    }
    // NOLINTNEXTLINE(bugprone-exception-copy-constructor-throws): a Boost.ProgramOptions type
    throw Gem::Common::Detail::clValueError(
        "the argument ('%value%') for option '%canonical_option%' is not a whole number from " +
            std::to_string(+std::numeric_limits<integral_type>::min()) + " to " +
            std::to_string(+std::numeric_limits<integral_type>::max()),
        text
    );
}
} /* namespace boost */
