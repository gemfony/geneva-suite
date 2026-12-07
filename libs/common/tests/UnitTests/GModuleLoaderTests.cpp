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
 * @brief Tests of common's module loader (common/GModuleLoader.hpp), without Geneva.  A real module
 * is loaded: GTwoContributionsModule (modules/), built with the recipe of a genuine one. Its two
 * contributions are both good; which one is "bad" is decided by the handlers a case passes.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "common/GExceptions.hpp"
#include "common/GGlobalOptionsT.hpp"
#include "common/GModuleLoader.hpp"
#include "common/GModuleManifest.hpp"
#include "modules/GTwoContributionsModule.hpp"

namespace {

using Gem::Common::GContributionContext;
using Gem::Common::GContributionHandler;
using Gem::Tests::GTestPayloadPtr;
using Gem::Tests::TEST_KIND_FIRST;
using Gem::Tests::TEST_KIND_SECOND;

/** @brief What the handlers of one case saw, in call order. */
struct Recorder {
    std::vector<std::string> events; ///< "check <name>" and "take <name>", in call order
    std::vector<std::string> taken;  ///< "<name>/<value>" for every contribution that was taken
    std::vector<GContributionContext> contexts; ///< The context of every take
};

/**
 * @brief A check that records that it ran and accepts the contribution.
 * @param recorder Where the call is recorded
 * @return The check function
 */
GContributionHandler::function_type recordingCheck(Recorder &recorder) {
    return [&recorder](
               const GemContribution &contribution,
               const GContributionContext & /*context*/
           ) { recorder.events.push_back(std::string("check ") + contribution.name_or_mnemonic); };
}

/**
 * @brief A take that calls the factory and records the name and the value it handed over.
 * @param recorder Where the call is recorded
 * @return The take function
 */
GContributionHandler::function_type recordingTake(Recorder &recorder) {
    return [&recorder](const GemContribution &contribution, const GContributionContext &context) {
        const auto payload =
            Gem::Common::takeContribution<GTestPayloadPtr>(contribution, context, "test payload");
        recorder.events.push_back(std::string("take ") + contribution.name_or_mnemonic);
        recorder.taken.push_back(
            std::string(contribution.name_or_mnemonic) + "/" + std::to_string(*payload)
        );
        recorder.contexts.push_back(context);
    };
}

/**
 * @brief Loads @p path with @p handlers, requires that it throws, and returns the diagnostic text.
 * @param path The module to load
 * @param handlers The handlers to pass
 * @return The exception's message (empty if -- contrary to the requirement -- nothing was
 * thrown)
 */
std::string rejectionMessage(
    const std::filesystem::path &path,
    std::span<const GContributionHandler> handlers
) {
    try {
        Gem::Common::loadModule(path, handlers);
    }
    catch(const std::exception &e) {
        return e.what();
    }
    return {};
}

/**
 * @brief A path that does not exist, so that a load of it can only fail when the file is
 * opened.
 */
std::filesystem::path noSuchModule() {
    return std::filesystem::temp_directory_path() / "gem_no_such_module_for_loader_tests.so";
}

} // anonymous namespace

/******************************************************************************/

TEST_CASE("Module loader: both kinds served", "[common][moduleloader]") {
    Recorder recorder;
    const std::array<GContributionHandler, 2> handlers{{
        {.kind = TEST_KIND_FIRST,
         .noun = "first thing",
         .check = recordingCheck(recorder),
         .take = recordingTake(recorder)},
        {.kind = TEST_KIND_SECOND,
         .noun = "second thing",
         .check = recordingCheck(recorder),
         .take = recordingTake(recorder)},
    }};

    REQUIRE_NOTHROW(Gem::Common::loadModule(GEM_TEST_MODULE_TWO_CONTRIBUTIONS, handlers));

    CHECK(recorder.taken == std::vector<std::string>{"first/1", "second/2"});
    // Every check ran before any take
    CHECK(
        recorder.events ==
        std::vector<std::string>{"check first", "check second", "take first", "take second"}
    );

    REQUIRE(recorder.contexts.size() == 2);
    for(std::size_t i = 0; i < recorder.contexts.size(); ++i) {
        const GContributionContext &context = recorder.contexts[i];
        CHECK(context.index == i);
        CHECK(context.path == std::filesystem::path(GEM_TEST_MODULE_TWO_CONTRIBUTIONS));
        CHECK(context.description.contains(GEM_TEST_MODULE_TWO_CONTRIBUTIONS));
        CHECK(context.description.contains("GTwoContributionsModule"));
    }
}

TEST_CASE(
    "Module loader: good first and bad second -- no handler for the second kind",
    "[common][moduleloader]"
) {
    Recorder recorder;
    const std::array<GContributionHandler, 1> handlers{{
        {.kind = TEST_KIND_FIRST,
         .noun = "first thing",
         .check = recordingCheck(recorder),
         .take = recordingTake(recorder)},
    }};

    const std::string msg = rejectionMessage(GEM_TEST_MODULE_TWO_CONTRIBUTIONS, handlers);
    REQUIRE_FALSE(msg.empty());
    CHECK(msg.contains("the kind \"test.second\""));
    CHECK(msg.contains("second"));
    CHECK(msg.contains("GTwoContributionsModule"));
    CHECK(msg.contains("Supported kinds"));
    CHECK(msg.contains("\"test.first\" (first thing)"));

    // The module was refused as a whole: the good first contribution was not taken either
    CHECK(recorder.taken.size() == 0); // NOLINT(readability-container-size-empty): shows the count
}

TEST_CASE(
    "Module loader: good first and bad second -- the second's check refuses",
    "[common][moduleloader]"
) {
    Recorder recorder;
    const std::array<GContributionHandler, 2> handlers{{
        {.kind = TEST_KIND_FIRST,
         .noun = "first thing",
         .check = recordingCheck(recorder),
         .take = recordingTake(recorder)},
        {.kind = TEST_KIND_SECOND,
         .noun = "second thing",
         .check =
             [](const GemContribution & /*contribution*/,
                const GContributionContext & /*context*/) {
                 throw std::runtime_error("the second contribution is refused by its check");
             },
         .take = recordingTake(recorder)},
    }};

    const std::string msg = rejectionMessage(GEM_TEST_MODULE_TWO_CONTRIBUTIONS, handlers);
    CHECK(msg == "the second contribution is refused by its check");   // passes through unchanged
    CHECK(recorder.events == std::vector<std::string>{"check first"}); // the first check ran

    // The module was refused as a whole: the good first contribution was not taken either
    CHECK(recorder.taken.size() == 0); // NOLINT(readability-container-size-empty): shows the count
}

TEST_CASE("Module loader: the kinds in the message are the handlers'", "[common][moduleloader]") {
    Recorder recorder;
    const std::array<GContributionHandler, 2> handlers{{
        {.kind = "test.apple", .noun = "apple", .check = {}, .take = recordingTake(recorder)},
        {.kind = "test.pear", .noun = "pear", .check = {}, .take = recordingTake(recorder)},
    }};

    const std::string msg = rejectionMessage(GEM_TEST_MODULE_TWO_CONTRIBUTIONS, handlers);
    REQUIRE_FALSE(msg.empty());
    CHECK(msg.contains("Supported kinds: \"test.apple\" (apple), \"test.pear\" (pear)"));
    CHECK(recorder.taken.empty());
}

TEST_CASE(
    "Module loader: unusable handlers are refused before the module is opened",
    "[common][moduleloader]"
) {
    // The path does not exist: a text other than "Could not load the module" shows that the
    // handlers were looked at first.
    Recorder recorder;

    SECTION("no handler") {
        const std::string msg = rejectionMessage(noSuchModule(), {});
        CHECK(msg.contains("No contribution handler was given"));
        CHECK_FALSE(msg.contains("Could not load the module"));
    }

    SECTION("a handler without a take function") {
        const std::array<GContributionHandler, 1> handlers{{
            {.kind = TEST_KIND_FIRST,
             .noun = "first thing",
             .check = recordingCheck(recorder),
             .take = {}},
        }};
        const std::string msg = rejectionMessage(noSuchModule(), handlers);
        CHECK(
            msg.contains("The handler for kind \"test.first\" (first thing) has no take function.")
        );
        CHECK_FALSE(msg.contains("Could not load the module"));
    }

    SECTION("a kind without the prefix of its library") {
        const std::array<GContributionHandler, 1> handlers{{
            {.kind = "first", .noun = "first thing", .check = {}, .take = recordingTake(recorder)},
        }};
        const std::string msg = rejectionMessage(noSuchModule(), handlers);
        CHECK(msg.contains("does not name it with the prefix of its library"));
        CHECK_FALSE(msg.contains("Could not load the module"));
    }

    SECTION("the same kind twice") {
        const std::array<GContributionHandler, 2> handlers{{
            {.kind = TEST_KIND_FIRST,
             .noun = "first thing",
             .check = {},
             .take = recordingTake(recorder)},
            {.kind = TEST_KIND_FIRST,
             .noun = "first again",
             .check = {},
             .take = recordingTake(recorder)},
        }};
        const std::string msg = rejectionMessage(noSuchModule(), handlers);
        CHECK(msg.contains("More than one handler was given for kind \"test.first\"."));
        CHECK_FALSE(msg.contains("Could not load the module"));
    }

    CHECK(recorder.events.empty());
}

TEST_CASE("Module loader: the gates work without Geneva", "[common][moduleloader]") {
    SECTION("a shared library that is not a module") {
        std::string msg;
        try {
            (void)Gem::Common::openModule(GEM_TEST_NOT_A_MODULE);
        }
        catch(const std::exception &e) {
            msg = e.what();
        }
        CHECK(msg.contains("is not a Geneva module"));
        CHECK(msg.contains(GEM_TEST_NOT_A_MODULE));
    }

    SECTION("a path that does not exist") {
        std::string msg;
        try {
            (void)Gem::Common::openModule(noSuchModule());
        }
        catch(const std::exception &e) {
            msg = e.what();
        }
        CHECK(msg.contains("Could not load the module"));
    }

    // A module with one defect of its manifest, opened and loaded as a user's --module would
    const auto refusal_of = [](const char *path) {
        Recorder recorder;
        const std::array<GContributionHandler, 1> handlers{{
            {.kind = TEST_KIND_FIRST,
             .noun = "first",
             .check = recordingCheck(recorder),
             .take = recordingTake(recorder)},
        }};
        const std::string msg = rejectionMessage(path, handlers);
        CHECK(recorder.events.empty()); // nothing of the module was called
        return msg;
    };

    SECTION("a module with a toolchain fingerprint of another layout") {
        const std::string msg = refusal_of(GEM_TEST_MODULE_COMPAT_LAYOUT);
        CHECK(msg.contains("carries an incompatible GemCompat layout"));
        CHECK(msg.contains("(struct_version=2, expected 1)"));
        CHECK(msg.contains(GEM_TEST_MODULE_COMPAT_LAYOUT));
        CHECK(msg.contains("Rebuild it against the Geneva libraries this program uses."));
    }

    SECTION("a module built with another toolchain") {
        const std::string msg = refusal_of(GEM_TEST_MODULE_OTHER_COMPILER);
        CHECK(msg.contains("is not ABI-compatible with this program."));
        CHECK(msg.contains("compiler major"));
        CHECK(msg.contains("  module:       "));
        CHECK(msg.contains("  this program: "));
        CHECK(msg.contains("Rebuild the module with the same toolchain"));
    }

    SECTION("a module that returns no manifest") {
        const std::string msg = refusal_of(GEM_TEST_MODULE_NO_MANIFEST);
        CHECK(msg.contains("returned a null manifest."));
        CHECK(msg.contains(GEM_TEST_MODULE_NO_MANIFEST));
    }

    SECTION("a contribution without a kind") {
        const std::string msg = refusal_of(GEM_TEST_MODULE_NO_KIND);
        CHECK(msg.contains("Contribution 0 of the module "));
        CHECK(msg.contains("GBrokenManifestModule"));
        CHECK(msg.contains("(name 'broken') names no kind."));
        CHECK(msg.contains("This program accepts: "));
    }

    SECTION("the test module") {
        const GemModuleManifest *manifest =
            Gem::Common::openModule(GEM_TEST_MODULE_TWO_CONTRIBUTIONS);
        REQUIRE(manifest != nullptr);
        CHECK(manifest->contributions_count == 2);
    }
}

/******************************************************************************/
// singleContributionManifest() writes the manifest of one contribution: the stamp, the name as
// module name and contribution name, the version, and one contribution with kind, factory and
// subject. A red means a library's author helper hands the loader a malformed manifest.
namespace {

/**
 * @brief An author helper as a library writes one: a manifest per value of @p VALUE.
 * @tparam VALUE What the factory hands over
 * @param subject The subject of the contribution, or nullptr
 * @return The manifest
 */
template <int VALUE>
const GemModuleManifest *testManifest(const char *subject) {
    return Gem::Common::singleContributionManifest<GTestPayloadPtr>(
        TEST_KIND_FIRST,
        "one",
        [] { return std::make_shared<int>(VALUE); },
        subject
    );
}

} // anonymous namespace

TEST_CASE("The manifest of one contribution", "[common][moduleloader]") {
    const GemModuleManifest *manifest = testManifest<7>("the subject");
    REQUIRE(manifest != nullptr);
    CHECK(Gem::Common::moduleCompatMismatch(manifest->compat).empty());
    CHECK(manifest->abi_version == GEM_MODULE_ABI_VERSION);
    CHECK(manifest->manifest_size == sizeof(GemModuleManifest));
    CHECK(manifest->contribution_size == sizeof(GemContribution));
    CHECK(std::string_view(manifest->module_name) == "one");
    CHECK(std::string_view(manifest->module_version) == GEM_VERSION_STRING);
    REQUIRE(manifest->contributions_count == 1u);

    const GemContribution &contribution = manifest->contributions[0];
    CHECK(std::string_view(contribution.kind) == TEST_KIND_FIRST);
    CHECK(std::string_view(contribution.name_or_mnemonic) == "one");
    CHECK(std::string_view(contribution.subject) == "the subject");

    // The factory hands over what make() built, as takeContribution() takes it
    REQUIRE(contribution.make_factory != nullptr);
    const auto payload = Gem::Common::takeContribution<GTestPayloadPtr>(
        contribution,
        GContributionContext{.path = {}, .description = "test", .index = 0},
        "test payload"
    );
    CHECK(*payload == 7);

    // A kind without a subject leaves it null
    CHECK(testManifest<8>(nullptr)->contributions[0].subject == nullptr);
    // Each instantiation of the calling helper has a manifest of its own
    CHECK(testManifest<8>(nullptr) != manifest);
    CHECK(testManifest<7>("the subject") == manifest);
}

/******************************************************************************/
// The handler of a store kind (storeContributionHandler()), called as the loader calls it.
namespace {

/** @brief A provider of a store kind: a name, and the store it claims to see */
struct GTestProvider {
    std::string name;           ///< The name it gives itself
    const void *seen = nullptr; ///< The store it claims to see

    /** @brief The name it gives itself @return It */
    [[nodiscard]] std::string mnemonic() const {
        return name;
    }
    /** @brief The store it claims to see @return Its address */
    [[nodiscard]] const void *storeWitness() const {
        return seen;
    }
};

using GTestStore = Gem::Common::GGlobalOptionsT<std::shared_ptr<GTestProvider>>;

/** @brief The store of these tests @return It */
std::shared_ptr<GTestStore> &testStore() {
    static auto store = std::make_shared<GTestStore>();
    return store;
}

/**
 * @brief The contribution of a one-contribution manifest of the store kind
 * @tparam N 1: a good provider; 2: it calls itself "given"; 3: it sees another store
 * @param stated The name the manifest states
 * @return The contribution
 */
template <int N>
const GemContribution &storeContribution(const char *stated) {
    return Gem::Common::singleContributionManifest<std::shared_ptr<GTestProvider>>(
               TEST_KIND_FIRST,
               stated,
               [] {
                   constexpr bool SHARED = N != 3;
                   static const int OTHER_STORE = 0;
                   return std::make_shared<GTestProvider>(GTestProvider{
                       .name = N == 2 ? "given" : "stated",
                       .seen = SHARED ? static_cast<const void *>(testStore().get()) : &OTHER_STORE
                   });
               }
    )->contributions[0];
}

} // anonymous namespace

TEST_CASE("The handler of a store kind makes both checks", "[common][moduleloader]") {
    const GContributionHandler handler =
        Gem::Common::storeContributionHandler<std::shared_ptr<GTestProvider>>(
            TEST_KIND_FIRST,
            "test provider",
            testStore()
        );
    const GContributionContext context{.path = {}, .description = "'probe'", .index = 0};
    CHECK(handler.kind == TEST_KIND_FIRST);
    CHECK(handler.noun == "test provider");

    SECTION("a good contribution joins the store under its name") {
        const GemContribution &contribution = storeContribution<1>("stated");
        REQUIRE_NOTHROW(handler.check(contribution, context));
        REQUIRE_NOTHROW(handler.take(contribution, context));
        CHECK(testStore()->contains("stated"));

        // Now the name is taken: the next one is refused before its factory is called
        std::string msg;
        try {
            handler.check(contribution, context);
        }
        catch(const std::exception &e) {
            msg = e.what();
        }
        CHECK(msg.contains("'stated'"));
        CHECK(msg.contains("already registered"));
        CHECK(testStore()->remove("stated"));
    }

    SECTION("a provider that calls itself otherwise than its manifest entry") {
        const GemContribution &contribution = storeContribution<2>("stated");
        REQUIRE_NOTHROW(handler.check(contribution, context));
        std::string msg;
        try {
            handler.take(contribution, context);
        }
        catch(const std::exception &e) {
            msg = e.what();
        }
        CHECK(msg.contains("'stated'"));
        CHECK(msg.contains("calls itself 'given'"));
        CHECK(testStore()->empty());
    }

    SECTION("a provider that sees another store") {
        const GemContribution &contribution = storeContribution<3>("stated");
        REQUIRE_NOTHROW(handler.check(contribution, context));
        std::string msg;
        try {
            handler.take(contribution, context);
        }
        catch(const std::exception &e) {
            msg = e.what();
        }
        CHECK(msg.contains("exported symbols"));
        CHECK(testStore()->empty());
    }

    SECTION("a contribution without a name") {
        GemContribution contribution = storeContribution<1>("stated");
        contribution.name_or_mnemonic = nullptr;
        CHECK_THROWS_WITH(
            handler.check(contribution, context),
            Catch::Matchers::ContainsSubstring(
                "The module 'probe' contributes a test provider without a name."
            )
        );
        contribution.name_or_mnemonic = "";
        CHECK_THROWS_WITH(
            handler.check(contribution, context),
            Catch::Matchers::ContainsSubstring("contributes a test provider without a name.")
        );
    }
}

TEST_CASE(
    "A factory that hands over nothing is refused and names the module and the contribution",
    "[common][moduleloader]"
) {
    using Catch::Matchers::ContainsSubstring;
    const GContributionContext context{.path = {}, .description = "'probe'", .index = 3};
    const GemContribution null_factory{
        .kind = TEST_KIND_FIRST,
        .name_or_mnemonic = "none",
        .make_factory = [] -> void * { return nullptr; }
    };
    CHECK_THROWS_WITH(
        Gem::Common::takeContribution<GTestPayloadPtr>(null_factory, context, "test payload"),
        ContainsSubstring("The module 'probe' produced a null test payload (contribution 3).")
    );
    const GemContribution empty_pointer{
        .kind = TEST_KIND_FIRST,
        .name_or_mnemonic = "empty",
        .make_factory = [] -> void * { return new GTestPayloadPtr(); }
    };
    CHECK_THROWS_WITH(
        Gem::Common::takeContribution<GTestPayloadPtr>(empty_pointer, context, "test payload"),
        ContainsSubstring("The module 'probe' returned an empty test payload (contribution 3).")
    );
}

/******************************************************************************/
// Toolchain-compatibility gate (GemCompat). The loader validates a module's fingerprint before
// touching any of its C++ contributions; here we exercise that gate directly (a .so is not needed)
// via the exposed comparator. It guards against a same-GEM_VERSION module built with an
// incompatible compiler/stdlib/Boost/build-mode passing and then corrupting the process.
TEST_CASE(
    "Module compat gate accepts this host's own fingerprint",
    "[common][moduleloader][compat]"
) {
    const GemCompat self = Gem::Common::thisHostCompat();
    CHECK(Gem::Common::moduleCompatMismatch(self).empty());
}

TEST_CASE(
    "Module compat gate rejects a mismatched toolchain and names the axis",
    "[common][moduleloader][compat]"
) {
    using Gem::Common::moduleCompatMismatch;
    const GemCompat host = Gem::Common::thisHostCompat();

    SECTION("compiler version") {
        GemCompat m = host;
        m.compiler_major += 1;
        const std::string d = moduleCompatMismatch(m);
        CHECK_FALSE(d.empty());
        CHECK(d.contains("compiler major"));
        CHECK(d.contains("module=")); // the message names a module as every other text does
        CHECK_FALSE(d.contains("plugin"));
    }
    SECTION("standard-library version") {
        GemCompat m = host;
        m.stdlib_version += 1;
        const std::string d = moduleCompatMismatch(m);
        CHECK_FALSE(d.empty());
        CHECK(d.contains("standard-library version"));
        CHECK_FALSE(d.contains("plugin"));
    }
    SECTION("compiler family") {
        GemCompat m = host;
        m.compiler_family = GEM_COMPILER_FAMILY_UNKNOWN;
        const std::string d = moduleCompatMismatch(m);
        CHECK(d.contains("compiler family: module="));
        CHECK_FALSE(d.contains("plugin"));
    }
    SECTION("build-mode ABI flags") {
        GemCompat m = host;
        m.abi_flags ^= GEM_ABI_FLAG_ASAN; // pretend the module was built with AddressSanitizer
        const std::string d = moduleCompatMismatch(m);
        CHECK_FALSE(d.empty());
        CHECK(d.contains("ABI flags"));
    }
    SECTION("Geneva version") {
        GemCompat m = host;
        m.gem_version += 1;
        const std::string d = moduleCompatMismatch(m);
        CHECK_FALSE(d.empty());
        CHECK(d.contains("Geneva version"));
    }
}

TEST_CASE("Module compat gate tells every C++ standard apart", "[common][moduleloader][compat]") {
    // The fingerprint carries __cplusplus itself, so a module built under a later standard than
    // this program (C++26 against C++23) is refused on the C++ axis. Guards against every standard
    // from C++23 on being stamped with one number.
    using Gem::Common::moduleCompatMismatch;
    const GemCompat host = Gem::Common::thisHostCompat();
    CHECK(host.cxx_standard == static_cast<std::uint32_t>(__cplusplus));

    GemCompat later = host;
    later.cxx_standard = host.cxx_standard + 1;
    const std::string d = moduleCompatMismatch(later);
    CHECK(d.contains("C++ standard"));
}

/******************************************************************************/
TEST_CASE("programDirectory() is the directory of the running program", "[common][moduleloader]") {
    // Linux names the running program's file in /proc
    const std::filesystem::path program = std::filesystem::canonical("/proc/self/exe");
    CHECK(std::filesystem::canonical(Gem::Common::programDirectory()) == program.parent_path());
}

/******************************************************************************/
TEST_CASE(
    "directoryOf() is the directory of the library an address lies in",
    "[common][moduleloader]"
) {
    // An object of the test program, and one of common's library (thisHostCompat() returns a
    // static of libgemfony-common)
    static const int IN_PROGRAM = 0;
    const std::filesystem::path program = std::filesystem::canonical("/proc/self/exe");
    CHECK(
        std::filesystem::canonical(Gem::Common::directoryOf(&IN_PROGRAM)) == program.parent_path()
    );

    const std::filesystem::path common_library =
        std::filesystem::canonical(std::filesystem::path(GEM_TEST_NOT_A_MODULE));
    CHECK(
        std::filesystem::canonical(Gem::Common::directoryOf(&Gem::Common::thisHostCompat())) ==
        common_library.parent_path()
    );
}
