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

#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Boost headers go here

// Geneva headers go here
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GLogger.hpp"
#include "weft/GArchivePolymorphic.hpp" // GArchive codecs (smart-ptr arm) for sharedPtr[To|From]String
#include "weft/GBinaryArchive.hpp"      // GArchive flat binary codec
#include "weft/GJsonArchive.hpp"        // GArchive JSON codec

namespace Gem::Common {

namespace Detail {

/******************************************************************************/
/**
 * The one name under which objectToString() and the object streams of GCommonInterfaceT
 * (toString(), toStream(), toFile()) store an object, so that both write the same text.
 */
inline constexpr char const *OBJECT_STRING_TAG = "object";

/******************************************************************************/
/**
 * The refusal of a serialization mode that is not one of the two, stated once for both directions.
 *
 * @param mode The serialization mode that names no codec
 * @throws GException always
 */
[[noreturn]] inline void refuseSerializationMode(SerializationMode mode) {
    throw GException(GErrorStreamer() << "unknown serialization mode " << enumName(mode) << '\n');
}

/******************************************************************************/

} /* namespace Detail */

/******************************************************************************/
/**
 * Writes one named value into an archive of the codec that @p mode names and returns the
 * archive's text: the flat binary codec for BINARY, the self-describing JSON codec for
 * JSON. The value may be of any type the GArchive (Weft) codecs know: one with a serialize()
 * member or a gem_archive_serialize() overload, a standard container, a std::variant, a smart
 * pointer to a type registered with GEM_REGISTER_ARCHIVABLE, and so on. archiveFromString() reads
 * the text back.
 *
 * @tparam value_type The type of the value
 * @param name The name of the value in the archive (its root name; the binary codec writes no names)
 * @param value The value to be written
 * @param mode The codec (BINARY or JSON)
 * @param prefix Text the archive's text is appended to (empty by default). A caller that puts a
 *        head before the archive (a message frame) passes the head here; the binary codec then
 *        writes into the same buffer, and the archive's text is never copied.
 * @return @p prefix followed by the text of the archive
 * @throws GException for a serialization mode that is not one of the two
 */
template <typename value_type>
std::string archiveToString(
    char const *name,
    value_type const &value,
    SerializationMode mode,
    std::string prefix = {}
) {
    switch(mode) {
        using enum SerializationMode;
    case BINARY: {
        Gem::Weft::GBinaryOArchive oa{std::move(prefix)};
        oa &Gem::Weft::makeNvp(name, value);
        return oa.take(); // moved out: the buffer is the result, not copied
    }
    case JSON: {
        Gem::Weft::GJsonOArchive oa;
        oa &Gem::Weft::makeNvp(name, value);
        if(prefix.empty()) {
            return oa.str();
        }
        prefix += oa.str();
        return prefix;
    }
    }
    Detail::refuseSerializationMode(mode);
}

/******************************************************************************/
/**
 * Reads one named value from the text of an archive of the codec that @p mode names, as
 * archiveToString() writes it. In the binary codec @p text may go on behind the value, which is
 * not looked at: the head of a frame relies on it, whose later releases append fields that an
 * older reader ignores. archiveFromWholeString() refuses such a text.
 *
 * @tparam value_type The type of the value
 * @param name The name of the value in the archive (its root name; the binary codec reads no names)
 * @param value Receives the value
 * @param text The text of the archive
 * @param mode The codec (BINARY or JSON) the text was written in
 * @throws GException for a serialization mode that is not one of the two
 * @throws Gem::Weft::GWeftException (or another std::exception from the value's serialize()) if
 *         the text cannot be decoded
 */
template <typename value_type>
void archiveFromString(
    char const *name,
    value_type &value,
    std::string_view text,
    SerializationMode mode
) {
    switch(mode) {
        using enum SerializationMode;
    case BINARY: {
        Gem::Weft::GBinaryIArchive ia(text);
        ia &Gem::Weft::makeNvp(name, value);
        return;
    }
    case JSON: {
        Gem::Weft::GJsonIArchive ia(text);
        ia &Gem::Weft::makeNvp(name, value);
        return;
    }
    }
    Detail::refuseSerializationMode(mode);
}

/******************************************************************************/
/**
 * Reads one named value as archiveFromString() does, from a text that must hold nothing else: in
 * both codecs a text that goes on behind the value is refused. This is the form for what is kept,
 * such as a file or the string of an object.
 *
 * @tparam value_type The type of the value
 * @param name The name of the value in the archive (its root name; the binary codec reads no names)
 * @param value Receives the value
 * @param text The text of the archive
 * @param mode The codec (BINARY or JSON) the text was written in
 * @throws GException for a serialization mode that is not one of the two
 * @throws Gem::Weft::GWeftException (or another std::exception from the value's serialize()) if
 *         the text cannot be decoded or goes on behind the value
 */
template <typename value_type>
void archiveFromWholeString(
    char const *name,
    value_type &value,
    std::string_view text,
    SerializationMode mode
) {
    if(mode == SerializationMode::BINARY) {
        Gem::Weft::GBinaryIArchive ia(text);
        ia &Gem::Weft::makeNvp(name, value);
        ia.requireExhausted();
        return;
    }
    archiveFromString(name, value, text, mode); // JSON refuses it when it parses the text
}

/******************************************************************************/
/**
 * Writes one named value into a file, as archiveToString() writes it. An existing file is replaced
 * as a whole (replaceFileAtomically()): a reader, and a process that is ended while it writes, sees
 * the old file or the new one. If the value cannot be written, the file is left as it was.
 *
 * @tparam value_type The type of the value
 * @param path The file to be written (its directory must exist)
 * @param name The name of the value in the archive
 * @param value The value to be written
 * @param mode The codec (BINARY or JSON)
 * @throws GException for a serialization mode that is not one of the two, or if the file cannot
 *         be written
 */
template <typename value_type>
void archiveToFile(
    std::filesystem::path const &path,
    char const *name,
    value_type const &value,
    SerializationMode mode
) {
    replaceFileAtomically(
        path,
        [name, &value, mode](std::ostream &os) { os << archiveToString(name, value, mode); },
        "Gem::Common::archiveToFile()"
    );
}

/******************************************************************************/
/**
 * Reads one named value from a file that archiveToFile() (or a file holding the text of
 * archiveToString()) wrote.
 *
 * @tparam value_type The type of the value
 * @param path The file to be read
 * @param name The name of the value in the archive
 * @param value Receives the value
 * @param mode The codec (BINARY or JSON) the file was written in
 * @throws GException for a serialization mode that is not one of the two, or if the file does
 *         not exist or cannot be read
 * @throws Gem::Weft::GWeftException (or another std::exception from the value's serialize()) if
 *         the content cannot be decoded or goes on behind the value
 */
template <typename value_type>
void archiveFromFile(
    std::filesystem::path const &path,
    char const *name,
    value_type &value,
    SerializationMode mode
) {
    archiveFromWholeString(name, value, loadTextDataFromFile(path), mode);
}

/******************************************************************************/
/**
 * Converts an object into its string representation using one of the GArchive (Weft) codecs.
 * T must be GArchive-serializable and (as a polymorphic root) registered via GEM_REGISTER_ARCHIVABLE;
 * the string then holds the dynamic type of the object with it. The string is the one
 * GCommonInterfaceT::toString() writes, and GCommonInterfaceT::fromString() reads it.
 *
 * @tparam T The type of the object, or a base class it is serialized through; no pointer
 * @param object The object to be serialized
 * @param ser_mod The corresponding serialization mode (BINARY or JSON)
 * @return A string representation of the object
 * @throws GException for a serialization mode that is not one of the two
 */
template <typename T>
    requires (not requires(const T &object) { *object; })
std::string objectToString(const T &object, const Gem::Common::SerializationMode &ser_mod) {
    // The archive writes an object with its dynamic type through a smart pointer; this one only
    // borrows the object
    const auto nothing = [](T *) { /* borrowed: nothing to delete */ };
    const std::unique_ptr<T, decltype(nothing)> borrowed(
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): saving never mutates
        const_cast<T *>(&object),
        nothing
    );
    return archiveToString(Detail::OBJECT_STRING_TAG, borrowed, ser_mod);
}

/******************************************************************************/
/**
 * Creates an object from its string representation using one of the GArchive (Weft) codecs.
 * T must be GArchive-serializable and (as a polymorphic root) registered via GEM_REGISTER_ARCHIVABLE.
 * It reads the strings of objectToString() and of GCommonInterfaceT::toString() alike.
 *
 * @param gt_string A string representation of the object to be restored
 * @param ser_mod The corresponding serialization mode (BINARY or JSON)
 * @return The restored object, owned by the caller (empty if the string is the archive of an empty
 *         pointer)
 * @throws Gem::Weft::GWeftException (or another std::exception from the object's serialize()) if
 *         the string cannot be decoded or goes on behind the object; the error reaches the caller unchanged, as with objectToString()
 * @throws GException for a serialization mode that is not one of the two
 */
template <typename T>
std::unique_ptr<T>
objectFromString(const std::string &gt_string, const Gem::Common::SerializationMode &ser_mod) {
    std::unique_ptr<T> object;
    archiveFromWholeString(Detail::OBJECT_STRING_TAG, object, gt_string, ser_mod);
    return object;
}

/******************************************************************************/

} /* namespace Gem::Common */

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

/******************************************************************************/
