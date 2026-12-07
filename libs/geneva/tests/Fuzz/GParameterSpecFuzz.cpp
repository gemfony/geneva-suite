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

// The libFuzzer target of the reader of a parameter-scan specification (GParameterPropertyParser,
// the text of the parameter scan's setting parameter_options, e.g. "d(0,-1,1,10) i(1,0,5)"). The
// parser refuses what it cannot read with a GException; anything else that leaves it (another
// exception, a crash, a read past the end, undefined behaviour) ends the run and keeps the input.
// What it reads must be a scan a parameter scan can run: every boundary a finite number. And the
// specifications read, written again in the parser's syntax, must read to the same specifications.
//
// The program compiles the parser's source itself (CMakeLists.txt), so that libFuzzer is guided by
// its branches; it links the parser's dependencies only.
//
// With GEM_FUZZ_WRITE_SEEDS=<directory> in the environment the program writes a specification of
// every kind (the seeds in corpus/) into that directory and ends.

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

#include "common/GExceptions.hpp"
#include "geneva/genome/GParameterPropertyParser.hpp"

namespace {

using Gem::Geneva::Genome::GParameterPropertyParser;

/** @brief The shortest text that reads back to @p value @param value The value @return The text */
template <typename T>
std::string text(T value) {
    if constexpr(std::is_same_v<T, bool>) {
        return value ? "true" : "false";
    }
    else {
        std::array<char, 64> buffer{};
        const auto [end, ec] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        if(ec != std::errc{}) {
            std::abort();
        }
        return {buffer.data(), end};
    }
}

/**
 * @brief Appends the specifications of type T that @p parser read to @p out, in the parser's
 * syntax, and checks that every boundary is finite
 */
template <typename T>
void writeSpecs(const GParameterPropertyParser &parser, char type, std::string &out) {
    const auto [begin, end] = parser.iterators<T>();
    for(auto it = begin; it != end; ++it) {
        if constexpr(std::is_floating_point_v<T>) {
            if(not std::isfinite(it->lower_boundary) or not std::isfinite(it->upper_boundary)) {
                std::abort(); // a range no scan can run
            }
        }
        out += std::string(1, type) + "(" + text(it->index) + "," + text(it->lower_boundary) + "," +
               text(it->upper_boundary) + "," + text(it->n_steps) + ") ";
    }
}

/** @brief The specifications @p parser read, in the parser's syntax @param parser The parser */
std::string written(const GParameterPropertyParser &parser) {
    std::string out;
    if(parser.nSimpleScanItems() > 0) {
        return "s(" + text(parser.nSimpleScanItems()) + ")";
    }
    writeSpecs<double>(parser, 'd', out);
    writeSpecs<float>(parser, 'f', out);
    writeSpecs<std::int32_t>(parser, 'i', out);
    writeSpecs<bool>(parser, 'b', out);
    return out;
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): the entry point libFuzzer calls
extern "C" int LLVMFuzzerInitialize(int * /*argc*/, char *** /*argv*/) {
    // NOLINTNEXTLINE(concurrency-mt-unsafe): read once, before the fuzzer starts
    const char *seeds = std::getenv("GEM_FUZZ_WRITE_SEEDS");
    if(seeds != nullptr) {
        const std::filesystem::path dir(seeds);
        std::ofstream(dir / "explicit.txt") << "d(0,-1.5,2.5,10), f(1, 0, 1) i(2,-3,3,7)\n"
                                            << "b(0) b(1,false,true,4)";
        std::ofstream(dir / "simple.txt") << "s(100)";
        std::exit(0); // NOLINT(concurrency-mt-unsafe): no other thread runs yet
    }
    return 0;
}

// NOLINTNEXTLINE(readability-identifier-naming): the entry point libFuzzer calls
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): libFuzzer hands bytes
    const std::string input(reinterpret_cast<const char *>(data), size);
    std::string once;
    try {
        const GParameterPropertyParser parser(input);
        once = written(parser);
    }
    catch(const Gem::Common::GException &) {
        return 0; // refused
    }
    const GParameterPropertyParser again(once);
    if(written(again) != once) {
        std::abort(); // specifications that do not read back as they were written
    }
    return 0;
}
