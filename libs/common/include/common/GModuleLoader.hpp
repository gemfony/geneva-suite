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

// Standard header files go here
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

// Geneva header files go here
#include "common/GChecks.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GModuleManifest.hpp"

namespace Gem::Common {

/******************************************************************************/
/**
 * @brief Opens a runtime module from @p module_path, validates its toolchain-compatibility
 * fingerprint (`GemCompat`) against this program, keeps it resident and returns its manifest.
 *
 * This is the low-level module primitive -- it dlopens and gates but does NOT hand any contribution
 * to anyone; @c loadModule() below builds on it. It:
 *  - loads the shared object with @c RTLD_GLOBAL (one symbol namespace: a single GArchive
 *    registry and single library singletons) and @c RTLD_NOW (eager resolution);
 *  - resolves @c gem_module_manifest() and runs the two gates **before touching any C++
 *    contribution**: the @c GemCompat toolchain fingerprint (a compiler/stdlib/Boost/build-mode
 *    mismatch is rejected with a diagnostic naming the offending axis, rather than being mis-loaded
 *    and crashing later) and then the module-ABI stamp (@c GEM_MODULE_ABI_VERSION -- the module
 *    and this program must agree on the manifest layout, the names of the contribution kinds and
 *    each kind's payload type);
 *  - keeps the library resident for the process lifetime (its code + GArchive registrations back
 *    live objects) and never unloads it.
 *
 * The returned manifest (and everything it points to) lives for the process lifetime.
 *
 * @warning The gates protect the contributions, not the load. Loading the shared object runs its
 * static initializers -- among them the registrations of its types with weft's registry -- before
 * @c gem_module_manifest() can be called, so a module built with another toolchain has already run
 * C++ code against this program's libraries when a gate refuses it. A refused module stays mapped,
 * with its registrations, as every opened module does. A program should therefore end after a
 * module was refused, not catch the refusal and go on.
 *
 * @param module_path The filesystem path to the module shared object
 * @return The module's manifest (never nullptr; throws on any failure, incl. a missing manifest)
 */
const GemModuleManifest *openModule(const std::filesystem::path &module_path);

/******************************************************************************/
/** @brief What the loader tells a handler about the module a contribution comes from. */
struct GContributionContext {
    std::filesystem::path path; ///< The path the module was loaded from
    std::string description;    ///< The module as messages name it: path, name and version
    std::size_t index = 0;      ///< The position of the contribution in the module's manifest
};

/******************************************************************************/
/**
 * @brief What a program does with the contributions of one kind.
 *
 * The loader calls check() for every contribution of a module before it calls take() for any
 * of them. check() refuses (throws) what cannot be taken and must not call the contribution's
 * make_factory; it may be empty. take() calls make_factory (through takeContribution()) and
 * takes the result over; it must not be empty.
 *
 * The loader holds its lock while a handler runs, and the lock is not recursive: neither
 * function may call openModule() or loadModule(). Such a call would wait for the lock its own
 * caller holds.
 */
struct GContributionHandler {
    /// The signature of check and take
    using function_type =
        std::function<void(const GemContribution &, const GContributionContext &)>;

    std::string kind;    ///< The kind it serves: a name with its library's prefix ("mylib.solver")
    std::string noun;    ///< What a contribution of the kind is, for messages ("consumer")
    function_type check; ///< Refuses a contribution without calling into the module
    function_type take;  ///< Calls the contribution's factory and takes the result over
};

/******************************************************************************/
/**
 * @brief Loads a module and hands each of its contributions to the handler of its kind.
 *
 * The caller states at the call which kinds it accepts. The module is opened and gated as by
 * openModule(). Then, in the order of the manifest:
 *   1. every contribution is checked: it names a kind and has a factory entry point, a handler
 *      for its kind was given (else it is refused with the kinds the caller accepts), and that
 *      handler's check() accepts it. Nothing of the module is called;
 *   2. take() of its handler is called for every contribution.
 * A module with a contribution that fails a check of 1. is refused as a whole: nothing of it was
 * taken. A take() that throws ends the load; what earlier contributions of the same module
 * handed over stays. What can be seen from the manifest is therefore refused in check(): a
 * handler of a store kind (storeContributionHandler()) refuses there a name the store holds
 * already. What take() still refuses are defects of the module or of the program's build (a
 * factory that hands over nothing, a provider that names itself otherwise than its manifest
 * entry, a program without exported symbols); the program ends then, as after any refused module
 * (openModule()).
 *
 * May be called from several threads; the calls run one after the other. See
 * GContributionHandler for what a handler must not do.
 *
 * @param module_path The module (a shared object)
 * @param handlers One handler per kind the caller accepts; at least one, no kind twice, each
 *        kind a name with a library prefix ("<library>.<kind>"), each with a take function. A std::array or std::vector of handlers converts to the span.
 * @throws GException for unusable handlers (before the module is opened), for a module
 *         that cannot be opened or does not pass a gate, for a manifest without contributions,
 *         and for a contribution that is refused; whatever a handler throws passes through
 */
void loadModule(
    const std::filesystem::path &module_path,
    std::span<const GContributionHandler> handlers
);

/******************************************************************************/
/**
 * @brief For a handler's take(): calls the factory of @p contribution and moves the result out
 * of the holder the module allocated.
 *
 * The cast from the factory's void * is unchecked: @p ptr_type must be exactly the type the module's
 * author helper allocates for the kind. The module ABI version is what guards that.
 *
 * @tparam ptr_type The smart-pointer type the factory allocates (e.g. a shared pointer to a provider)
 * @param contribution The contribution whose factory is called
 * @param context The module, for the messages
 * @param noun What the contribution is, for the messages
 * @return The pointer the module handed over; never empty
 * @throws GException if the factory returns null or an empty pointer
 */
template <typename ptr_type>
[[nodiscard]] ptr_type takeContribution(
    const GemContribution &contribution,
    const GContributionContext &context,
    std::string_view noun
) {
    void *raw = contribution.make_factory();
    if(raw == nullptr) {
        throw GException(
            GErrorStreamer() << "The module " << context.description << " produced a null " << noun
                             << " (contribution " << context.index << ")." << '\n'
        );
    }
    // Adopt the heap-allocated holder into RAII immediately (Invariant 21), then move its payload
    // out
    const std::unique_ptr<ptr_type> holder(static_cast<ptr_type *>(raw));
    ptr_type result = std::move(*holder);
    if(not result) {
        throw GException(
            GErrorStreamer() << "The module " << context.description << " returned an empty "
                             << noun << " (contribution " << context.index << ")." << '\n'
        );
    }
    return result;
}

/******************************************************************************/
/**
 * @brief What the handler of a kind whose contributions join a store asks of a provider: the
 * name it gives itself, and the store of its kind as the provider's own code sees it.
 *
 * The second is how a program finds out that a module does not share its store: a module keeps
 * a store of its own when the program that loads it is not linked with exported symbols (CMake
 * ENABLE_EXPORTS) and the store is instantiated in the program.
 */
template <typename provider_type>
concept StoredProvider = requires(const provider_type &provider) {
    { provider.mnemonic() } -> std::convertible_to<std::string>;
    { provider.storeWitness() } -> std::same_as<const void *>;
};

/******************************************************************************/
/**
 * @brief The handler of a kind whose contributions are providers that join a store under their
 * name (a user such as Geneva's handlers of algorithms and marshallers, or courtier's of
 * consumers).
 *
 * check() refuses, before anything of the module is called, a contribution that states no name
 * and one whose name the store holds already (built in, or contributed by another module), so
 * that such a module is refused as a whole. take() calls the factory and refuses a provider that
 * gives itself another name than the manifest states, one whose code sees another store than
 * this program, and a name that is taken by then (the same name twice in one module); otherwise
 * the provider joins the store under its name.
 *
 * @tparam ptr_type The smart pointer the factory of the kind allocates, to a StoredProvider
 * @tparam store_type The store, keyed by name, of pointers to which @p ptr_type converts (deduced)
 * @param kind The kind, with the prefix of its library
 * @param noun What a contribution of the kind is, for messages
 * @param store The store; the handler keeps it
 * @return The handler
 */
template <typename ptr_type, typename store_type>
    requires StoredProvider<typename ptr_type::element_type>
[[nodiscard]] GContributionHandler
storeContributionHandler(std::string kind, std::string noun, std::shared_ptr<store_type> store) {
    checkThat(store != nullptr, "storeContributionHandler(): no store for the kind ", kind);
    auto const check =
        [noun, store](const GemContribution &contribution, const GContributionContext &context) {
            const std::string stated =
                contribution.name_or_mnemonic != nullptr ? contribution.name_or_mnemonic : "";
            checkThat(
                not stated.empty(),
                "The module ",
                context.description,
                " contributes a ",
                noun,
                " without a name."
            );
            checkThat(
                not store->contains(stated),
                "The module ",
                context.description,
                " contributes the ",
                noun,
                " '",
                stated,
                "', but that name is already registered (built in, or by another module)."
            );
        };
    auto const take = [noun, store = std::move(store)](
                          const GemContribution &contribution,
                          const GContributionContext &context
                      ) {
        const auto provider = takeContribution<ptr_type>(contribution, context, noun);
        const std::string name = provider->mnemonic();
        const std::string stated = contribution.name_or_mnemonic;
        checkThat(
            name == stated,
            "The module ",
            context.description,
            " contributes the ",
            noun,
            " '",
            stated,
            "', but its provider calls itself '",
            name,
            "'."
        );
        checkThat(
            provider->storeWitness() == static_cast<const void *>(store.get()),
            "The module ",
            context.description,
            " does not share this program's store of the ",
            noun,
            " kind: a program that loads modules must be linked with exported symbols",
            " (CMake: ENABLE_EXPORTS ON)."
        );
        checkThat(
            store->setOnce(name, provider),
            "The module ",
            context.description,
            " contributes the ",
            noun,
            " '",
            name,
            "', but that name is already registered (built in, or by another module)."
        );
    };
    return {.kind = std::move(kind), .noun = std::move(noun), .check = check, .take = take};
}

/******************************************************************************/
/**
 * @brief This program's own toolchain-compatibility fingerprint (built from the host's predefined
 * macros). Exposed for diagnostics and tests.
 */
const GemCompat &thisHostCompat();

/**
 * @brief Returns an empty string if @p module_compat is ABI-compatible with this program, otherwise
 * a diagnostic naming the first offending axis. This is the exact check the loader applies to a
 * module's manifest before touching any of its C++ contributions; exposed so tests can verify the
 * gate without a shared object.
 */
std::string moduleCompatMismatch(const GemCompat &module_compat);

/******************************************************************************/
/**
 * @brief The directory of the running program, as the operating system reports it: where a program
 * finds modules or files installed beside it.
 *
 * @return The directory that holds the program's executable
 * @throws std::system_error if the operating system does not tell
 */
[[nodiscard]] std::filesystem::path programDirectory();

/**
 * @brief The directory of the shared library (or of the program) that holds @p address_in_library:
 * where a library finds modules installed beside it.
 *
 * The address of any object or function of the library will do -- a constant defined in one of its
 * source files, say. (A function of common cannot ask for the library that called it, so the
 * caller names its library by such an address.)
 *
 * @param address_in_library An address inside the library asked about
 * @return The directory that holds that library
 * @throws std::system_error if the address lies in no loaded library or program
 */
[[nodiscard]] std::filesystem::path directoryOf(const void *address_in_library);

/******************************************************************************/
/**
 * @brief The file of the module @p name in @p directory: directory/(prefix + name + suffix), with
 * the prefix and suffix the build gives a module's library by default (lib<name>.so). A user such
 * as courtier's launcher finds a consumer's module so, and Geneva an individual's.
 * @param directory Where the module lies
 * @param name The name of the module (a consumer's mnemonic, an individual's name)
 * @param prefix The file name before the name
 * @param suffix The file name after the name
 * @return The path of the module
 */
[[nodiscard]] inline std::filesystem::path moduleFile(
    const std::filesystem::path &directory,
    std::string_view name,
    std::string_view prefix = "lib",
    std::string_view suffix = ".so"
) {
    std::string file(prefix);
    file += name;
    file += suffix;
    return directory / file;
}

/******************************************************************************/

} /* namespace Gem::Common */
