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

// What a reader does with an archive that is not what it expects: a message cut off anywhere, a
// wrong length, an unknown or wrong type tag, an archive of the other format, a nested object cut
// off or of the wrong shape, a damaged byte anywhere. Each is refused with a GWeftException that
// names the problem; nothing else leaves the reader, and nothing is read past the end of the input.

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <array>
#include <bitset>
#include <chrono>
#include <complex>
#include <cstdint>
#include <deque>
#include <exception>
#include <filesystem>
#include <forward_list>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>
#include <vector>

#include "weft/GArchive.hpp"
#include "weft/GArchivePolymorphic.hpp"
#include "weft/GBinaryArchive.hpp"
#include "weft/GJsonArchive.hpp"
#include "weft/GPolymorphicRegistryT.hpp"
#include "weft/GWeftError.hpp"

using namespace Gem::Weft;
using Catch::Matchers::ContainsSubstring;

namespace {

/// A hierarchy whose pointers the record below holds
struct Animal {
    using gemfony_common_root_t = Animal;
    virtual ~Animal() = default;
};

struct Cat : Animal {
    std::string name;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &makeNvp("name", name);
    }
};

struct Dog : Animal {
    std::int32_t age = 0;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &makeNvp("age", age);
    }
};

/// A chain: each link may hold the next, so an archive nests as deep as its chain is long
struct Link {
    using gemfony_common_root_t = Link;
    virtual ~Link() = default;
};

struct ChainLink : Link {
    std::unique_ptr<Link> next;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &makeNvp("next", next);
    }
};

/// A chain of @p n links
std::unique_ptr<Link> chainOf(std::size_t n) {
    std::unique_ptr<Link> head;
    for(std::size_t i = 0; i < n; ++i) {
        auto link = std::make_unique<ChainLink>();
        link->next = std::move(head);
        head = std::move(link);
    }
    return head;
}

/// A type registered for identity only, without the dispatch an archive needs
struct Ghost : Animal {};

enum class Mood : std::uint8_t {
    CALM = 1,
    WILD = 2
};

/// A nested class
struct Inner {
    std::vector<std::string> words;
    std::optional<double> maybe;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &makeNvp("words", words);
        ar &makeNvp("maybe", maybe);
    }
};

/**
 * One member of every shape a reader walks, none of them empty, so that every part of the
 * archive is needed to read it
 */
struct Record {
    bool flag = true;
    Mood mood = Mood::WILD;
    std::int64_t number = -42;
    long double precise = 1.0L / 3.0L;
    std::string text = "text";
    std::filesystem::path where = "a/b";
    std::chrono::milliseconds span{1500};
    std::complex<double> z{1.0, -1.0};
    std::bitset<12> bits{0xA5A};
    std::pair<std::int16_t, std::string> pair{3, "p"};
    std::tuple<std::uint8_t, float> tuple{7, 0.5f};
    std::array<std::int32_t, 2> array{1, 2};
    std::optional<Inner> inner = Inner{{"x", "yz"}, 2.5};
    std::variant<std::monostate, std::int32_t, std::string> variant = std::string("v");
    std::vector<bool> bools{true, false, true};
    std::deque<std::int32_t> deque{4, 5};
    std::list<std::string> list{"l"};
    std::forward_list<std::int8_t> forward{-1};
    std::set<std::int32_t> set{8, 9};
    std::map<std::string, std::vector<std::int32_t>> map{{"k", {1, 2}}};
    std::unique_ptr<Inner> owned = std::make_unique<Inner>();
    std::vector<std::unique_ptr<Animal>> animals;
    std::shared_ptr<Cat> cat = std::make_shared<Cat>();
    std::array<unsigned char, 3> raw{0x01, 0xab, 0xff};
    double samples[2] = {0.25, -0.25}; // NOLINT(modernize-avoid-c-arrays): a raw range

    Record() {
        animals.push_back(std::make_unique<Cat>());
        animals.push_back(std::make_unique<Dog>());
        cat->name = "tom";
    }

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &GEM_NVP(flag);
        ar &GEM_NVP(mood);
        ar &GEM_NVP(number);
        ar &GEM_NVP(precise);
        ar &GEM_NVP(text);
        ar &GEM_NVP(where);
        ar &GEM_NVP(span);
        ar &GEM_NVP(z);
        ar &GEM_NVP(bits);
        ar &GEM_NVP(pair);
        ar &GEM_NVP(tuple);
        ar &GEM_NVP(array);
        ar &GEM_NVP(inner);
        ar &GEM_NVP(variant);
        ar &GEM_NVP(bools);
        ar &GEM_NVP(deque);
        ar &GEM_NVP(list);
        ar &GEM_NVP(forward);
        ar &GEM_NVP(set);
        ar &GEM_NVP(map);
        ar &GEM_NVP(owned);
        ar &GEM_NVP(animals);
        ar &GEM_NVP(cat);
        ar.member("raw");
        ar &makeBinary(raw.data(), raw.size());
        ar.member("samples");
        ar &makeArray(samples, 2);
    }
};

struct BinaryFormat {
    using oarchive = GBinaryOArchive;
    using iarchive = GBinaryIArchive;
};

struct JsonFormat {
    using oarchive = GJsonOArchive;
    using iarchive = GJsonIArchive;
};

/// The archive of a default Record in format @p F
template <typename F>
std::string savedRecord() {
    typename F::oarchive oa;
    const Record r;
    oa &makeNvp("record", r);
    return oa.str();
}

/// Reads a Record from @p bytes with format @p F
template <typename F>
void loadRecord(std::string_view bytes) {
    typename F::iarchive ia(bytes);
    Record r;
    ia &makeNvp("record", r);
}

/// Reads a value of type T from @p text with format @p F
template <typename F, typename T>
void load(std::string_view text) {
    typename F::iarchive ia(text);
    T value{};
    ia & value;
}

/**
 * What happened when a damaged archive was read: it was read, refused (GWeftException), or
 * something else left the reader (its message)
 */
struct Outcome {
    bool refused = false;
    std::string other;
};

template <typename F>
Outcome tryLoad(std::string_view bytes) {
    Outcome o;
    try {
        loadRecord<F>(bytes);
    }
    catch(const GWeftException &) {
        o.refused = true;
    }
    catch(const std::exception &e) {
        o.other = e.what();
    }
    return o;
}

} // namespace

GEM_REGISTER_ARCHIVABLE(Cat)
GEM_REGISTER_ARCHIVABLE(Dog)
GEM_REGISTER_ARCHIVABLE(ChainLink)
GEM_REGISTER_TYPE(Ghost)

// ---------------------------------------------------------------------------

TEMPLATE_TEST_CASE(
    "Weft malformed input: the record of these tests reads back whole",
    "[weft][archive][malformed]",
    BinaryFormat,
    JsonFormat
) {
    const std::string saved = savedRecord<TestType>();
    typename TestType::iarchive ia(saved);
    Record r;
    r.animals.clear();
    r.cat.reset();
    r.text.clear();
    ia &makeNvp("record", r);
    CHECK(r.text == "text");
    REQUIRE(r.animals.size() == 2);
    CHECK(dynamic_cast<Dog *>(r.animals[1].get()) != nullptr);
    REQUIRE(r.cat);
    CHECK(r.cat->name == "tom");
    CHECK(r.bits == std::bitset<12>(0xA5A));
    if constexpr(requires { ia.exhausted(); }) {
        CHECK(ia.exhausted());
    }
}

TEMPLATE_TEST_CASE(
    "Weft malformed input: an archive cut off anywhere is refused",
    "[weft][archive][malformed]",
    BinaryFormat,
    JsonFormat
) {
    // Every proper prefix: a message cut off inside a length, a string, a nested object, a
    // polymorphic pointer's tag or data, a raw range
    const std::string saved = savedRecord<TestType>();
    for(std::size_t n = 0; n < saved.size(); ++n) {
        INFO("the first " << n << " of " << saved.size() << " bytes");
        CHECK_THROWS_AS(loadRecord<TestType>(std::string_view(saved).substr(0, n)), GWeftException);
    }
}

TEMPLATE_TEST_CASE(
    "Weft malformed input: a damaged byte anywhere is read or refused and nothing else",
    "[weft][archive][malformed]",
    BinaryFormat,
    JsonFormat
) {
    // Each byte in turn replaced by a few others: a length or count becomes huge or small, a flag
    // flips, a tag or an index changes, a character of a number or of a bitset changes
    const std::string saved = savedRecord<TestType>();
    for(std::size_t i = 0; i < saved.size(); ++i) {
        const auto original = static_cast<unsigned char>(saved[i]);
        for(const unsigned char replacement :
            {static_cast<unsigned char>(0x00),
             static_cast<unsigned char>(0xff),
             static_cast<unsigned char>(original ^ 0x01U),
             static_cast<unsigned char>(original ^ 0x80U)}) {
            std::string damaged = saved;
            damaged[i] = static_cast<char>(replacement);
            const Outcome o = tryLoad<TestType>(damaged);
            INFO("byte " << i << " set to " << static_cast<unsigned>(replacement));
            CHECK(o.other.empty());
        }
    }
}

TEST_CASE(
    "Weft malformed input: a std::variant index out of range is refused",
    "[weft][archive][malformed]"
) {
    // The index of the alternative is read from the archive; one beyond the alternatives must not
    // select a type. Binary: the index (a 64-bit size_t) followed by the alternative.
    using V = std::variant<int, std::string, double>;
    GBinaryOArchive oa;
    oa &std::size_t{5};
    oa &std::int32_t{7};
    GBinaryIArchive bia(oa.str());
    V bv{};
    CHECK_THROWS_AS(bia & bv, GWeftException);

    // JSON: the same object shape loads for a valid index and is refused for an invalid one
    V jv{};
    GJsonIArchive valid(std::string_view{R"({"index":0,"value":7})"});
    valid & jv;
    CHECK(jv == V{7});
    GJsonIArchive forged(std::string_view{R"({"index":5,"value":7})"});
    CHECK_THROWS_AS(forged & jv, GWeftException);
}

TEST_CASE(
    "Weft malformed input: a wrong length or count in a binary archive is refused",
    "[weft][archive][malformed]"
) {
    // A count one larger than the elements that follow, and a string length one larger than its
    // characters: the reader runs out of input and says so
    GBinaryOArchive oa;
    oa &std::vector<std::int32_t>{1, 2};
    std::string longer = oa.str();
    longer[0] = 3;
    REQUIRE_THROWS_WITH(
        (load<BinaryFormat, std::vector<std::int32_t>>(longer)),
        ContainsSubstring("Truncated or malformed archive")
    );

    GBinaryOArchive os;
    os &std::string("abc");
    std::string longer_text = os.str();
    longer_text[0] = 4;
    CHECK_THROWS_WITH(
        (load<BinaryFormat, std::string>(longer_text)),
        ContainsSubstring("attempt to read 4 byte(s) with only 3 left")
    );
}

TEMPLATE_TEST_CASE(
    "Weft malformed input: a bitset of another length or with other characters is refused",
    "[weft][archive][malformed]",
    BinaryFormat,
    JsonFormat
) {
    // A bitset is written as its characters '0' and '1'; a string of another length belongs to
    // another bitset, and another character to no bitset at all
    const auto saved_text = [](const std::string &bits) {
        typename TestType::oarchive oa;
        oa & bits;
        return oa.str();
    };
    CHECK_NOTHROW(load<TestType, std::bitset<4>>(saved_text("1010")));
    CHECK_THROWS_WITH(
        (load<TestType, std::bitset<4>>(saved_text("10101"))),
        ContainsSubstring("5 characters") && ContainsSubstring("bitset of 4 bits")
    );
    CHECK_THROWS_WITH(
        (load<TestType, std::bitset<4>>(saved_text("101"))),
        ContainsSubstring("3 characters")
    );
    CHECK_THROWS_WITH(
        (load<TestType, std::bitset<4>>(saved_text("10x0"))),
        ContainsSubstring("'x'")
    );
}

TEMPLATE_TEST_CASE(
    "Weft malformed input: an unknown or wrong type tag of a polymorphic pointer is refused",
    "[weft][archive][malformed]",
    BinaryFormat,
    JsonFormat
) {
    using O = TestType::oarchive;
    // A pointer written under a tag the reader does not know, one known for identity only, and
    // one of another type of the hierarchy than the pointer read
    const auto saved_with_tag = [](std::string_view tag) {
        O oa;
        oa.begin_object();
        oa.member("present");
        oa & true;
        oa.member("tag");
        oa.put_string(tag);
        oa.member("data");
        oa.begin_object();
        oa.member("age");
        oa &std::int32_t{3};
        oa.end_object();
        oa.end_object();
        return oa.str();
    };

    CHECK_THROWS_WITH(
        (load<TestType, std::unique_ptr<Animal>>(saved_with_tag("Unicorn"))),
        ContainsSubstring("no type is registered under tag \"Unicorn\"")
    );
    CHECK_THROWS_WITH(
        (load<TestType, std::unique_ptr<Animal>>(saved_with_tag("Ghost"))),
        ContainsSubstring("no serialize thunk is registered under tag \"Ghost\"")
    );
    CHECK_NOTHROW(load<TestType, std::unique_ptr<Animal>>(saved_with_tag("Dog")));
    CHECK_THROWS_WITH(
        (load<TestType, std::shared_ptr<Cat>>(saved_with_tag("Dog"))),
        ContainsSubstring("the archive holds an object with the tag \"Dog\"")
    );
}

TEST_CASE(
    "Weft malformed input: an archive of the other format is refused",
    "[weft][archive][malformed]"
) {
    // Weft's archives carry no format tag: the binary reader takes the text of a JSON archive as
    // lengths and counts that do not fit, and the JSON reader finds bytes that are no JSON
    CHECK_THROWS_AS(loadRecord<BinaryFormat>(savedRecord<JsonFormat>()), GWeftException);
    CHECK_THROWS_WITH(
        loadRecord<JsonFormat>(savedRecord<BinaryFormat>()),
        ContainsSubstring("the archive is no JSON")
    );
}

TEST_CASE(
    "Weft malformed input: a JSON value of the wrong shape names its place",
    "[weft][archive][malformed]"
) {
    // A bool that is a number, an object that is an array, a raw range that is no array, a hex
    // string of the wrong length or with a character that is no hex digit
    CHECK_THROWS_WITH(
        (load<JsonFormat, bool>("1")),
        ContainsSubstring("at /: a bool was expected")
    );
    CHECK_THROWS_WITH(
        (load<JsonFormat, std::pair<int, int>>("[1,2]")),
        ContainsSubstring("an object was expected, found array")
    );
    CHECK_THROWS_WITH(
        (load<JsonFormat, Inner>(R"({"words":["a"],"maybe":{"present":true,"value":[]}})")),
        ContainsSubstring("/maybe/value")
    );

    std::array<unsigned char, 2> two{};
    const auto load_raw = [&](std::string_view text) {
        GJsonIArchive ia(text);
        ia.enter_object();
        ia.member("raw");
        ia &makeBinary(two.data(), two.size());
    };
    CHECK_THROWS_WITH(
        load_raw(R"({"raw":"abc"})"),
        ContainsSubstring("the hex string has 3 digits, 4 were expected")
    );
    CHECK_THROWS_WITH(load_raw(R"({"raw":"0g00"})"), ContainsSubstring("'g' is no hex digit"));
    CHECK_THROWS_WITH(load_raw(R"({"raw":12})"), ContainsSubstring("a hex string was expected"));
    load_raw(R"({"raw":"0AfF"})");
    CHECK(two == std::array<unsigned char, 2>{0x0a, 0xff});

    std::array<double, 2> values{};
    const auto load_array = [&](std::string_view text) {
        GJsonIArchive ia(text);
        ia &makeArray(values.data(), values.size());
    };
    CHECK_THROWS_WITH(load_array(R"({"0":"1"})"), ContainsSubstring("an array was expected"));
    CHECK_THROWS_WITH(load_array(R"(["1"])"), ContainsSubstring("more were expected"));
    CHECK_THROWS_WITH(
        load_array(R"(["1","2","3"])"),
        ContainsSubstring("the array holds 3 elements, 2 were expected")
    );
}

TEST_CASE(
    "Weft malformed input: a JSON object cut off or missing a member is refused",
    "[weft][archive][malformed]"
) {
    CHECK_THROWS_WITH(
        (load<JsonFormat, Inner>(R"({"words":["a"],"maybe":{"present":true)")),
        ContainsSubstring("the archive is no JSON")
    );
    CHECK_THROWS_WITH(
        (load<JsonFormat, Inner>(R"({"words":["a"],"maybe":{"value":1.5}})")),
        ContainsSubstring("the key \"present\" is missing")
    );
}

TEST_CASE(
    "Weft malformed input: the registration check names a type registered for identity only",
    "[weft][archive][malformed]"
) {
    // Ghost is in the identity registry of a hierarchy that has archive dispatch, but has none
    const auto gaps = archiveRegistrationGaps();
    REQUIRE(gaps.size() == 1);
    CHECK_THAT(gaps.front(), ContainsSubstring("\"Ghost\""));
    CHECK(archiveRegisteredHierarchyCount() >= 1);
    CHECK_THROWS_WITH(
        verifyArchiveRegistrations(),
        ContainsSubstring("1 type(s) are identity-registered but not archive-dispatchable") &&
            ContainsSubstring("Ghost")
    );
}

TEST_CASE(
    "Weft malformed input: a binary archive nested deeper than a reader follows is refused",
    "[weft][archive][malformed]"
) {
    // A chain of 300 links nests 600 objects deep and reads back
    GBinaryOArchive oa;
    oa &chainOf(300);
    std::unique_ptr<Link> back;
    GBinaryIArchive ia(oa.str());
    ia & back;
    std::size_t length = 0;
    for(const Link *l = back.get(); l != nullptr;
        l = dynamic_cast<const ChainLink &>(*l).next.get()) {
        ++length;
    }
    CHECK(length == 300);

    // The bytes of a chain of a million links, written link by link (writing the chain itself
    // would nest as deep): a present flag and the tag per link, and the absent end. Guards against
    // a reader that follows such an archive until the stack ends.
    constexpr std::size_t LINKS = 1000000;
    const std::string_view tag = "ChainLink";
    std::string deep;
    for(std::size_t i = 0; i < LINKS; ++i) {
        deep.push_back(char{1});
        appendLittleEndian(deep, static_cast<std::uint64_t>(tag.size()));
        deep.append(tag);
    }
    deep.push_back(char{0});
    GBinaryIArchive deep_ia(deep);
    std::unique_ptr<Link> deep_back;
    CHECK_THROWS_WITH(deep_ia & deep_back, ContainsSubstring("nested deeper than"));
}
