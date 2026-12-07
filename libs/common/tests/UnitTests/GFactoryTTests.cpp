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
 * @brief The tests of GFactoryT, the base of the factories that build and configure the algorithms
 * and individuals of a run from their JSON files. The cases pin the order of the steps of get(),
 * the refusals of a configuration path, the copies and loads of a factory, and that its parse cache
 * is renewed when its file changes. A red means products configured from the wrong file or with
 * defaults.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <atomic>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <latch>
#include <memory>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/GExceptions.hpp"
#include "common/GFactoryT.hpp"
#include "common/GLogger.hpp"
#include "common/testing/GStandardTests.hpp"
#include "weft/GBinaryArchive.hpp"

using namespace Gem::Common;

// ---------------------------------------------------------------------------
// Tiny product + factory pair. The factory increments per-call counters so
// we can observe globalInit / postProcess / getObject behaviour.

namespace {

struct Product {
    int payload{0};
};

class GTestFactory : public GFactoryT<Product> {
public:
    [[nodiscard]] std::shared_ptr<GFactoryT<Product>> clone() const override {
        return std::make_shared<GTestFactory>(*this);
    }

    explicit GTestFactory(std::filesystem::path const &p)
      : GFactoryT<Product>(p) {
    }

    int init_calls = 0;
    int describe_calls = 0;
    int configure_product_calls = 0;
    int get_object_calls = 0;
    int configuration_loaded_calls = 0;

protected:
    void init_() override {
        ++init_calls;
    }

    void configurationLoaded_() override {
        ++configuration_loaded_calls;
    }

    void describeLocalOptions_([[maybe_unused]] GParserBuilder &gpb) override {
        ++describe_calls;
    }

    void configureProduct_(std::unique_ptr<Product> &p) override {
        ++configure_product_calls;
        if(p) {
            p->payload = 42;
        }
    }

private:
    std::unique_ptr<Product> getObject_([[maybe_unused]] GParserBuilder &gpb) override {
        ++get_object_calls;
        return std::make_unique<Product>();
    }
};

// A factory derived from a cloneable one, with a clone() of its own: its clone is of its own type.
class GClonableFactory : public GTestFactory {
public:
    explicit GClonableFactory(std::filesystem::path const &p)
      : GTestFactory(p) {
    }

    std::shared_ptr<GFactoryT<Product>> clone() const override {
        return std::make_shared<GClonableFactory>(*this);
    }
};

// Creates and returns a path to a config file with the given content. The
// content does not need to be parseable for tests of write/path behaviour.
std::filesystem::path makeConfig(std::string const &tag, std::string const &content = "{}") {
    auto const base = Gem::Common::Testing::processScratchPath("gem_factory_tests");
    std::filesystem::create_directories(base);
    auto p = base / (tag + ".json"); // GParserBuilder enforces .json
    {
        std::ofstream o(p);
        o << content;
    }
    return p;
}

// A config path that can be neither read nor created, whoever runs the test: its parent is a
// regular file, so no directory can be made there -- not even by root, as in a container build
// (a merely absent directory such as /no/such/path would simply be created for root).
std::filesystem::path unreachableConfig(std::string const &file_name) {
    return makeConfig("not_a_directory") / file_name;
}

} // namespace

// ---------------------------------------------------------------------------
// Construction / accessors

TEST_CASE("GFactoryT: stores the config path verbatim", "[common][factory]") {
    auto p = makeConfig("ctor");
    GTestFactory const f(p);
    CHECK(f.configFile() == p);
}

TEST_CASE("GFactoryT::setConfigFile updates the stored path", "[common][factory]") {
    auto const p1 = makeConfig("set_a");
    auto p2 = makeConfig("set_b");
    GTestFactory f(p1);
    f.setConfigFile(p2);
    CHECK(f.configFile() == p2);
}

TEST_CASE(
    "GFactoryT: setConfigFile() and load() tell the derived factory through configurationLoaded_()",
    "[common][factory]"
) {
    auto const p1 = makeConfig("loaded_a");
    auto const p2 = makeConfig("loaded_b");
    GTestFactory f(p1);
    CHECK(f.configuration_loaded_calls == 0);
    f.setConfigFile(p2);
    CHECK(f.configuration_loaded_calls == 1);
    f.load(std::make_shared<GTestFactory>(p1));
    CHECK(f.configuration_loaded_calls == 2);
}

// ---------------------------------------------------------------------------
// get() / operator() — exercise the full pipeline. The test config file
// exists and is empty, which is enough because the factory's `describeLocalOptions_`
// is a no-op.

TEST_CASE("GFactoryT::get() runs init→describe→getObject→postProcess", "[common][factory]") {
    auto const p = makeConfig("pipeline");
    GTestFactory f(p);

    auto prod = f.get();
    REQUIRE(prod);
    CHECK(prod->payload == 42); // configureProduct_ wrote the marker

    CHECK(f.init_calls == 1);
    CHECK(f.describe_calls == 1);
    CHECK(f.get_object_calls == 1);
    CHECK(f.configure_product_calls == 1);

    auto prod2 = f.get();
    REQUIRE(prod2);
    CHECK(f.init_calls == 1); // init only happens once
    CHECK(f.describe_calls == 2);
    CHECK(f.get_object_calls == 2);
    CHECK(f.configure_product_calls == 2);
}

// The product has one owner, the caller; where it is to be shared, the caller converts it
static_assert(
    std::is_same_v<decltype(std::declval<GTestFactory &>().get()), std::unique_ptr<Product>>
);
static_assert(std::is_same_v<
              decltype(std::declval<GTestFactory &>().get_as<Product>()),
              std::unique_ptr<Product>>);

TEST_CASE("GFactoryT::get() throws when the config path cannot be opened", "[common][factory]") {
    // The name has the right extension, so only the unreachable directory can refuse it
    auto const config = unreachableConfig("gem_does_not_exist.json");
    GTestFactory f(config);
    try {
        static_cast<void>(f.get());
        FAIL("an unreachable configuration file was accepted");
    }
    catch(GException const &e) {
        CHECK(std::string(e.what()).contains(config.parent_path().string()));
    }
}

TEST_CASE(
    "GFactoryT::get() throws when a missing config file has no .json extension",
    "[common][factory]"
) {
    auto const config =
        Gem::Common::Testing::processScratchPath("gem_factory_tests") / "gem_does_not_exist.cfg";
    std::filesystem::remove(config);
    GTestFactory f(config);
    CHECK_THROWS_WITH(f.get(), Catch::Matchers::ContainsSubstring("\".json\""));
    CHECK_FALSE(std::filesystem::exists(config));
}

// ---------------------------------------------------------------------------
// get_as<T>(): downcast convenience

struct PolyProduct {
    virtual ~PolyProduct() = default;
    int payload{0};
};
struct DerivedProduct : PolyProduct {
    int extra = 7;
};

class GDerivedFactory : public GFactoryT<PolyProduct> {
public:
    [[nodiscard]] std::shared_ptr<GFactoryT<PolyProduct>> clone() const override {
        return std::make_shared<GDerivedFactory>(*this);
    }

    explicit GDerivedFactory(std::filesystem::path const &p)
      : GFactoryT<PolyProduct>(p) {
    }

protected:
    void configureProduct_([[maybe_unused]] std::unique_ptr<PolyProduct> &p) override {
    }

private:
    std::unique_ptr<PolyProduct> getObject_([[maybe_unused]] GParserBuilder &gpb) override {
        return std::make_unique<DerivedProduct>();
    }
};

TEST_CASE(
    "GFactoryT::get_as: downcasts the produced product to a derived type",
    "[common][factory]"
) {
    auto const p = makeConfig("derived");
    GDerivedFactory f(p);
    auto derived = f.get_as<DerivedProduct>();
    REQUIRE(derived);
    CHECK(derived->extra == 7);
}

// ---------------------------------------------------------------------------
// clone(): every concrete factory supplies it.

namespace {

/** @brief A factory without clone(): it cannot be made */
class GFactoryWithoutClone : public GFactoryT<Product> {
public:
    using GFactoryT<Product>::GFactoryT;

protected:
    void configureProduct_([[maybe_unused]] std::unique_ptr<Product> &p) override {
    }

private:
    std::unique_ptr<Product> getObject_([[maybe_unused]] GParserBuilder &gpb) override {
        return std::make_unique<Product>();
    }
};

// A factory that does not supply clone() is abstract: it fails to compile where it is made, not at
// run time where it is cloned
static_assert(std::is_abstract_v<GFactoryWithoutClone>);
static_assert(not std::is_abstract_v<GTestFactory>);

} // namespace

TEST_CASE(
    "GFactoryT::clone() in a subclass that overrides it returns a copy",
    "[common][factory]"
) {
    auto p = makeConfig("clone_ok");
    GClonableFactory const f(p);
    auto cp = f.clone();
    REQUIRE(cp);
    CHECK(cp->configFile() == p);
}

// ---------------------------------------------------------------------------
// load(): copies path / initialized flags from another factory.

TEST_CASE("GFactoryT::load() copies path/initialized from a sibling factory", "[common][factory]") {
    auto p1 = makeConfig("load_src");
    auto const p2 = makeConfig("load_dst");

    auto const src = std::make_shared<GTestFactory>(p1);
    static_cast<void>(src->get()); // trigger initialized_ = true

    GTestFactory dst(p2);
    dst.load(src);
    CHECK(dst.configFile() == p1);
    // After load(), a subsequent get() must not re-run init_() (initialized_ copied).
    static_cast<void>(dst.get());
    // dst's init_calls counter is still zero — init_calls is counted in src.
    CHECK(dst.init_calls == 0);
}

TEST_CASE(
    "GFactoryT: a deserialized factory runs init_() again in the loading process",
    "[common][factory]"
) {
    // init_() does its work for the process it runs in, so whether it has run does not travel with
    // the archive: a factory loaded elsewhere must run it there. Guards against a loaded factory
    // that skips its initialization because the saved one had done it.
    auto const p = makeConfig("deserialized_init");
    GTestFactory source(p);
    static_cast<void>(source.get());
    REQUIRE(source.init_calls == 1);

    Gem::Weft::GBinaryOArchive oa;
    oa &static_cast<GFactoryT<Product> const &>(source);
    std::string const bytes = oa.str();

    GTestFactory loaded(makeConfig("deserialized_init_target"));
    Gem::Weft::GBinaryIArchive ia(bytes);
    ia &static_cast<GFactoryT<Product> &>(loaded);
    REQUIRE(loaded.configFile() == p);
    static_cast<void>(loaded.get());
    CHECK(loaded.init_calls == 1);
}

TEST_CASE("GFactoryT::load() refuses an empty pointer", "[common][factory]") {
    // load() checks the pointer it is handed before it dereferences it.
    GTestFactory f(makeConfig("load_empty"));
    CHECK_THROWS_AS(f.load(nullptr), GException);
    CHECK(f.configFile() == makeConfig("load_empty")); // unchanged
}

// ---------------------------------------------------------------------------
// Copy / move semantics — init_mutex_ requires user-defined ops.

TEST_CASE("GFactoryT: copy construction keeps the config path", "[common][factory]") {
    auto p = makeConfig("copy_ctor");
    GTestFactory const src(p);
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization) -- intentional copy: this test checks copy construction
    GTestFactory const dst(src);
    CHECK(dst.configFile() == p);
}

TEST_CASE("GFactoryT: move construction transfers the config path", "[common][factory]") {
    auto p = makeConfig("move_ctor");
    GTestFactory src(p);
    GTestFactory const dst(std::move(src));
    CHECK(dst.configFile() == p);
}

TEST_CASE("GFactoryT: copy assignment is supported", "[common][factory]") {
    auto p1 = makeConfig("assign_a");
    auto const p2 = makeConfig("assign_b");
    GTestFactory const a(p1);
    GTestFactory b(p2);
    b = a;
    CHECK(b.configFile() == p1);
}

TEST_CASE("GFactoryT: move assignment is supported", "[common][factory]") {
    auto p1 = makeConfig("massign_a");
    auto const p2 = makeConfig("massign_b");
    GTestFactory a(p1);
    GTestFactory b(p2);
    b = std::move(a);
    CHECK(b.configFile() == p1);
}

// ---------------------------------------------------------------------------
// The transient parse cache: parsed once, but never carried across a re-keying

namespace {

/** @brief A factory that reads one integer option, so the applied configuration is observable. */
class GValueReadingFactory : public GFactoryT<Product> {
public:
    [[nodiscard]] std::shared_ptr<GFactoryT<Product>> clone() const override {
        return std::make_shared<GValueReadingFactory>(*this);
    }

    explicit GValueReadingFactory(std::filesystem::path const &p)
      : GFactoryT<Product>(p) {
    }

    int last_value = -1; ///< the value the most recent get() saw in the configuration

protected:
    void describeLocalOptions_(GParserBuilder &gpb) override {
        gpb.registerFileParameter<int>("observed", -1, [this](int v) { last_value = v; })
            << "An observable integer option";
    }
    void configureProduct_([[maybe_unused]] std::unique_ptr<Product> &p) override {
    }

private:
    std::unique_ptr<Product> getObject_([[maybe_unused]] GParserBuilder &gpb) override {
        return std::make_unique<Product>();
    }
};

/** @brief Builds a config file holding a single "value" entry, in GParserBuilder's own layout. */
std::filesystem::path makeValueConfig(std::string const &tag, int value) {
    return makeConfig(
        tag,
        std::format(R"({{"observed": {{"default": {0}, "value": {0}}}}})", value)
    );
}

} // namespace

TEST_CASE(
    "GFactoryT: the config document is parsed once and re-applied to every product",
    "[common][factory]"
) {
    auto const p = makeValueConfig("cache_reuse", 11);
    GValueReadingFactory f(p);

    (void)f.get();
    CHECK(f.last_value == 11);

    // The second get() must apply the SAME configuration although the file is no longer read.
    f.last_value = -1;
    (void)f.get();
    CHECK(f.last_value == 11);
}

TEST_CASE("GFactoryT: every re-keying of the factory drops the parse cache", "[common][factory]") {
    auto const p_a = makeValueConfig("cache_key_a", 1);
    auto p_b = makeValueConfig("cache_key_b", 2);

    SECTION("copy assignment") {
        GValueReadingFactory target(p_a);
        (void)target.get();
        REQUIRE(target.last_value == 1); // warms the cache with A's document

        GValueReadingFactory const source(p_b);
        target = source;
        (void)target.get();
        CHECK(target.last_value == 2); // A's cached document must not survive the re-keying
    }

    SECTION("move assignment") {
        GValueReadingFactory target(p_a);
        (void)target.get();
        REQUIRE(target.last_value == 1);

        GValueReadingFactory source(p_b);
        target = std::move(source);
        (void)target.get();
        CHECK(target.last_value == 2);
    }

    // setConfigFile() takes effect for the next produced object, also with a warm parse cache: the
    // document parsed from the previous file is not re-applied.
    SECTION("setConfigFile") {
        GValueReadingFactory f(p_a);
        (void)f.get();
        REQUIRE(f.last_value == 1);

        f.setConfigFile(p_b);
        (void)f.get();
        CHECK(f.last_value == 2);
    }

    // load() takes the path of the other factory and the document parsed from it, so the next
    // product is configured from the file configFile() names.
    SECTION("load()") {
        GValueReadingFactory target(p_a);
        (void)target.get();
        REQUIRE(target.last_value == 1);

        target.load(std::make_shared<GValueReadingFactory>(p_b));
        (void)target.get();
        CHECK(target.last_value == 2);
    }

    SECTION("deserialization") {
        GValueReadingFactory target(p_a);
        (void)target.get();
        REQUIRE(target.last_value == 1);

        GValueReadingFactory const source(p_b);
        Gem::Weft::GBinaryOArchive oa;
        oa &static_cast<GFactoryT<Product> const &>(source);
        std::string const bytes = oa.str();
        Gem::Weft::GBinaryIArchive ia(bytes);
        ia &static_cast<GFactoryT<Product> &>(target);
        REQUIRE(target.configFile() == p_b);
        (void)target.get();
        CHECK(target.last_value == 2);
    }
}

TEST_CASE(
    "GFactoryT: a failed parse is not cached -- the next get() retries",
    "[common][factory]"
) {
    // A file that does not exist: the parse throws out of the fill, which must leave the cache
    // empty rather than record a failure. (The load-once cell's throwing-producer contract.)
    GValueReadingFactory f(unreachableConfig("gem_does_not_exist.json"));
    CHECK_THROWS_AS(f.get(), GException);
    CHECK_THROWS_AS(f.get(), GException);

    // Once the factory is pointed at a readable file, the very next get() succeeds.
    auto const p = makeValueConfig("retry_after_failure", 5);
    f.setConfigFile(p);
    (void)f.get();
    CHECK(f.last_value == 5);
}

// ---------------------------------------------------------------------------
// Concurrency: globalInit() must call init_() exactly once even under racing
// first-get() calls. Use a custom counter type to observe this.

namespace {

class GCountedInitFactory : public GFactoryT<Product> {
public:
    [[nodiscard]] std::shared_ptr<GFactoryT<Product>> clone() const override {
        return std::make_shared<GCountedInitFactory>(
            this->configFile()
        ); // the counter is not copied
    }

    explicit GCountedInitFactory(std::filesystem::path const &p)
      : GFactoryT<Product>(p) {
    }
    std::atomic<int> init_count{0};

protected:
    void init_() override {
        ++init_count;
    }
    void configureProduct_([[maybe_unused]] std::unique_ptr<Product> &p) override {
    }

private:
    std::unique_ptr<Product> getObject_([[maybe_unused]] GParserBuilder &gpb) override {
        return std::make_unique<Product>();
    }
};

} // namespace

TEST_CASE(
    "GFactoryT::globalInit: init_() called exactly once under concurrent first-get()",
    "[common][factory][concurrency]"
) {
    auto const p = makeConfig("concurrent");
    GCountedInitFactory f(p);

    constexpr int N = 16;
    std::vector<std::thread> ts;
    std::latch go{1};
    std::atomic<int> failed_gets{0}; // an exception may not leave a thread

    ts.reserve(N);
    for(int i = 0; i < N; ++i) {
        ts.emplace_back([&] {
            go.wait();
            try {
                static_cast<void>(f.get());
            }
            catch(...) {
                failed_gets.fetch_add(1);
            }
        });
    }
    go.count_down();
    for(auto &t : ts) {
        t.join();
    }

    CHECK(f.init_count.load() == 1);
    CHECK(failed_gets.load() == 0);
}

// ---------------------------------------------------------------------------
// An empty product is refused before configureProduct_() sees it

namespace {

/** @brief A factory whose getObject_() produces nothing and whose configureProduct_() dereferences. */
class GEmptyProductFactory : public GFactoryT<Product> {
public:
    [[nodiscard]] std::shared_ptr<GFactoryT<Product>> clone() const override {
        return std::make_shared<GEmptyProductFactory>(*this);
    }

    explicit GEmptyProductFactory(std::filesystem::path const &p)
      : GFactoryT<Product>(p) {
    }

protected:
    void describeLocalOptions_(GParserBuilder &gpb) override {
        gpb.registerFileParameter<int>("unused", -1, [](int /*value*/) {})
            << "An option, so that a file would be written";
    }
    void configureProduct_(std::unique_ptr<Product> &p) override {
        p->payload = 42; // dereferences, as a real factory's post-processing does
    }

private:
    std::unique_ptr<Product> getObject_([[maybe_unused]] GParserBuilder &gpb) override {
        return {};
    }
};

} // namespace

TEST_CASE(
    "GFactoryT: get() and writeConfigFile() refuse an empty product before configureProduct_()",
    "[common][factory]"
) {
    // An empty product is refused before configureProduct_(), which would dereference it.
    GEmptyProductFactory f(makeConfig("empty_product"));
    CHECK_THROWS_AS(f.get(), GException);

    auto const out =
        Gem::Common::Testing::processScratchPath("gem_factory_tests") / "empty_product_out.json";
    std::filesystem::remove(out);
    f.setConfigFile(out);
    CHECK_THROWS_AS(f.writeConfigFile("header"), GException);
    CHECK_FALSE(std::filesystem::exists(out));
}

// ---------------------------------------------------------------------------
// writeConfigFile(): writes the registered options; without options it writes nothing and warns

namespace {

/** @brief A log target that records every message it is handed */
struct CapturingLogTarget : GBaseLogTarget {
    void log(std::string const &msg) const override {
        messages.push_back(msg);
    }
    void logWithSource(std::string const &msg, std::string const &) const override {
        messages.push_back(msg);
    }
    mutable std::vector<std::string> messages;
};

/** @brief The path of an output file in the test directory that does not exist yet */
std::filesystem::path freshOutput(std::string const &tag) {
    auto const out =
        Gem::Common::Testing::processScratchPath("gem_factory_tests") / (tag + ".json");
    std::filesystem::create_directories(out.parent_path());
    std::filesystem::remove(out);
    return out;
}

} // namespace

TEST_CASE("GFactoryT::writeConfigFile writes the registered options", "[common][factory]") {
    auto const out = freshOutput("write_options");
    GValueReadingFactory writer(out);
    writer.writeConfigFile("a header");
    REQUIRE(std::filesystem::exists(out));
    std::ifstream in(out);
    std::string const text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    CHECK(text.contains("observed"));
    CHECK(text.contains("a header"));

    // The file written is one the factory reads: the default of the option is applied
    GValueReadingFactory reader(out);
    (void)reader.get();
    CHECK(reader.last_value == -1);
}

TEST_CASE(
    "GFactoryT::writeConfigFile without options writes nothing and warns through the logger",
    "[common][factory]"
) {
    // The warning goes to the program's log targets, not to std::cout.
    auto const out = freshOutput("write_no_options");
    GTestFactory f(out);

    auto const capture = std::make_shared<CapturingLogTarget>();
    GEM_LOGGER.addLogTarget(capture);
    CHECK_NOTHROW(f.writeConfigFile("a header"));
    GEM_LOGGER.resetLogTargets();

    CHECK_FALSE(std::filesystem::exists(out));
    bool warned = false;
    for(auto const &m : capture->messages) {
        if(m.contains(out.string())) {
            warned = true;
        }
    }
    CHECK(warned);
}

// ---------------------------------------------------------------------------
// get_as(): the conversion to the produced type itself, and an empty product

namespace {

/** @brief A factory whose get_() yields nothing, which only a derived get_() can do */
class GEmptyGetFactory : public GDerivedFactory {
public:
    explicit GEmptyGetFactory(std::filesystem::path const &p)
      : GDerivedFactory(p) {
    }

protected:
    std::unique_ptr<PolyProduct> get_() override {
        return {};
    }
};

} // namespace

TEST_CASE("GFactoryT::get_as: the produced type itself and an empty product", "[common][factory]") {
    auto const p = makeConfig("get_as_more");

    GDerivedFactory f(p);
    auto const same = f.get_as<PolyProduct>();
    REQUIRE(same);
    CHECK(dynamic_cast<DerivedProduct const *>(same.get()) != nullptr);

    GEmptyGetFactory e(p);
    CHECK(e.get_as<DerivedProduct>() == nullptr);
}
