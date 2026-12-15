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

// The libFuzzer target of Weft's two readers. Every input is read as a binary and as a JSON archive
// of a record that holds every value shape the readers walk. A reader refuses what it cannot read
// with a GWeftException; anything else that leaves it (another exception, a crash, a read past the
// end, undefined behaviour) ends the run and keeps the input. What a reader can read must also
// write and read again to the same archive.
//
// The record holds no container whose elements take no bytes in the binary format (an empty
// class, std::monostate): a forged count of such elements is not bounded by the length of the
// input, so a reader would count up to it.
//
// With GEM_FUZZ_WRITE_SEEDS=<directory> in the environment the program writes the archives of a
// default record (the seeds in corpus/) into that directory and ends. Otherwise it first checks that
// the seeds in corpus/ are exactly those archives and ends with a message if not: a seed of an older
// record would be refused at its first bytes, and the run would explore from nothing unnoticed.

#include <bitset>
#include <chrono>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <forward_list>
#include <fstream>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <print>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>
#include <vector>

#include "weft/GWeft.hpp"

namespace {

using namespace Gem::Weft;

struct Node {
    using gemfony_common_root_t = Node;
    virtual ~Node() = default;
};

struct Tree : Node {
    std::string label = "t";
    std::vector<std::unique_ptr<Node>> children;
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &GEM_NVP(label) & GEM_NVP(children);
    }
};

/// Every member filled, so that the archive of a default record is a seed that reaches every arm
struct Record {
    bool flag = true;
    std::byte kind{1}; // an enumeration
    std::int32_t i32 = -7;
    std::uint64_t u64 = 1U << 20U;
    float f = 0.5f;
    double d = -2.25;
    long double ld = 1.0L / 3.0L;
    std::string text = "text";
    std::filesystem::path path = "a/b";
    std::chrono::microseconds span{1500};
    std::complex<double> z{1.0, -1.0};
    std::bitset<10> bits{0x2A5};
    std::pair<std::int8_t, std::string> pair{3, "p"};
    std::tuple<std::uint16_t, double> tuple{9, 0.125};
    std::array<std::int64_t, 2> array{1, -1};
    std::optional<std::vector<std::string>> maybe = std::vector<std::string>{"x"};
    std::variant<std::monostate, std::int32_t, std::string> variant = std::string("v");
    std::vector<bool> bools{true, false};
    std::deque<double> deque{4.0};
    std::list<std::int16_t> list{5, 6};
    std::forward_list<std::string> forward{"f"};
    std::multiset<std::int32_t> set{8, 8};
    std::map<std::string, std::vector<std::int32_t>> map{{"k", {1, 2}}};
    std::shared_ptr<std::pair<std::int32_t, std::int32_t>> owned =
        std::make_shared<std::pair<std::int32_t, std::int32_t>>(1, 2);
    std::vector<std::unique_ptr<Node>> nodes;
    std::array<unsigned char, 4> raw{0x00, 0x7f, 0x80, 0xff};
    std::array<double, 2> range{0.25, -0.25};

    Record() {
        auto tree = std::make_unique<Tree>();
        tree->children.push_back(std::make_unique<Tree>());
        tree->children.push_back(nullptr);
        nodes.push_back(std::move(tree));
    }

    template <typename archive_type>
    void serialize(archive_type &ar, unsigned /*version*/) {
        ar &GEM_NVP(flag) & GEM_NVP(kind) & GEM_NVP(i32) & GEM_NVP(u64) & GEM_NVP(f) & GEM_NVP(d);
        ar &GEM_NVP(ld) & GEM_NVP(text) & GEM_NVP(path) & GEM_NVP(span) & GEM_NVP(z);
        ar &GEM_NVP(bits) & GEM_NVP(pair) & GEM_NVP(tuple) & GEM_NVP(array) & GEM_NVP(maybe);
        ar &GEM_NVP(variant) & GEM_NVP(bools) & GEM_NVP(deque) & GEM_NVP(list) & GEM_NVP(forward);
        ar &GEM_NVP(set) & GEM_NVP(map) & GEM_NVP(owned) & GEM_NVP(nodes);
        ar.member("raw");
        ar &makeBinary(raw.data(), raw.size());
        ar.member("range");
        ar &makeArray(range.data(), range.size());
    }
};

/**
 * Reads a Record from @p input with the archive pair (@p O, @p I). A record it reads is written
 * again; that archive must read and write again to itself.
 */
template <typename O, typename I>
void check(std::string_view input) {
    Record first;
    try {
        I ia(input);
        ia &makeNvp("record", first);
    }
    catch(const GWeftException &) {
        return; // refused
    }
    O once;
    once &makeNvp("record", first);
    Record second;
    I ia(once.str());
    ia &makeNvp("record", second);
    O twice;
    twice &makeNvp("record", second);
    if(twice.str() != once.str()) {
        std::abort(); // a read and a write that do not agree
    }
}

/**
 * Ends the program unless the seed @p file of corpus/ is the archive of a default record written
 * with @p O, so that a change of the record or of a format turns the test red until the seeds are
 * written again
 */
template <typename O>
void checkSeed(const char *file) {
    const std::filesystem::path path = std::filesystem::path(GEM_WEFT_SEED_DIRECTORY) / file;
    std::ifstream in(path, std::ios::binary);
    const std::string seed{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const Record record;
    O expected;
    expected &makeNvp("record", record);
    if(not in.is_open() or seed != expected.str()) {
        std::println(
            stderr,
            "The seed {} is not the archive of the current Record: write the seeds again with "
            "GEM_FUZZ_WRITE_SEEDS=<directory>",
            path.string()
        );
        std::abort();
    }
}

} // namespace

GEM_REGISTER_ARCHIVABLE(Tree)

// NOLINTNEXTLINE(readability-identifier-naming): the entry point libFuzzer calls
extern "C" int LLVMFuzzerInitialize(int * /*argc*/, char *** /*argv*/) {
    // NOLINTNEXTLINE(concurrency-mt-unsafe): read once, before the fuzzer starts
    const char *seeds = std::getenv("GEM_FUZZ_WRITE_SEEDS");
    if(seeds != nullptr) {
        const Record r;
        GBinaryOArchive binary;
        binary &makeNvp("record", r);
        GJsonOArchive json;
        json &makeNvp("record", r);
        std::ofstream(std::filesystem::path(seeds) / "record.bin", std::ios::binary)
            << binary.str();
        std::ofstream(std::filesystem::path(seeds) / "record.json") << json.str();
        std::exit(0); // NOLINT(concurrency-mt-unsafe): no other thread runs yet
    }
    checkSeed<GBinaryOArchive>("record.bin");
    checkSeed<GJsonOArchive>("record.json");
    return 0;
}

// NOLINTNEXTLINE(readability-identifier-naming): the entry point libFuzzer calls
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): libFuzzer hands bytes
    const std::string_view input(reinterpret_cast<const char *>(data), size);
    check<GBinaryOArchive, GBinaryIArchive>(input);
    check<GJsonOArchive, GJsonIArchive>(input);
    return 0;
}
