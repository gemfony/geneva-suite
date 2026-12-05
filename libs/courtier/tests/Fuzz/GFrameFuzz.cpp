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

// The libFuzzer target of the reader of a message of the networked transports: the length of the
// head, the head (GFrameHead) and the payload, read by container_from_string() as a binary and as a
// JSON message. It refuses what it cannot read with a gem_exception; a crash, a read past the end,
// undefined behaviour or a hang ends the run and keeps the input. A message it can read must write
// and read again to the same message.
//
// With GEM_FUZZ_WRITE_SEEDS=<directory> in the environment the program writes a message of every
// frame kind in both formats (the seeds in corpus/) into that directory and ends.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>

#include "GDemoProcessingContainers.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GExceptions.hpp"
#include "courtier/GCommandContainerT.hpp"

namespace {

using Gem::Common::serializationMode;
using Gem::Courtier::GFrameKind;
using frame_type = Gem::Courtier::GCommandContainerT<Gem::Courtier::GSimpleContainer>;

/**
 * Reads a message from @p input in @p mode. A message it reads is written again; that message must
 * read and write again to itself.
 */
void check(std::string_view input, serializationMode mode) {
    frame_type first;
    try {
        Gem::Courtier::container_from_string(input, first, mode);
    }
    catch(const Gem::Common::gem_exception &) {
        return; // refused
    }
    const std::string once = Gem::Courtier::container_to_string(first, mode);
    frame_type second;
    Gem::Courtier::container_from_string(once, second, mode);
    if(Gem::Courtier::container_to_string(second, mode) != once) {
        std::abort(); // a read and a write that do not agree
    }
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): the entry point libFuzzer calls
extern "C" int LLVMFuzzerInitialize(int * /*argc*/, char *** /*argv*/) {
    // NOLINTNEXTLINE(concurrency-mt-unsafe): read once, before the fuzzer starts
    const char *seeds = std::getenv("GEM_FUZZ_WRITE_SEEDS");
    if(seeds != nullptr) {
        frame_type work{GFrameKind::WORK, std::make_unique<Gem::Courtier::GSimpleContainer>(42)};
        work.setTag(7);
        frame_type hello;
        hello.setHello("commit", "program", std::chrono::milliseconds(500), "release");
        for(const auto mode : {serializationMode::GEM_BINARY, serializationMode::GEM_JSON}) {
            const std::string suffix = mode == serializationMode::GEM_BINARY ? ".bin" : ".json";
            const std::filesystem::path dir(seeds);
            std::ofstream(dir / ("work" + suffix), std::ios::binary)
                << Gem::Courtier::container_to_string(work, mode);
            std::ofstream(dir / ("hello" + suffix), std::ios::binary)
                << Gem::Courtier::container_to_string(hello, mode);
            std::ofstream(dir / ("pull" + suffix), std::ios::binary)
                << Gem::Courtier::container_to_string(frame_type{GFrameKind::PULL}, mode);
        }
        std::exit(0); // NOLINT(concurrency-mt-unsafe): no other thread runs yet
    }
    return 0;
}

// NOLINTNEXTLINE(readability-identifier-naming): the entry point libFuzzer calls
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): libFuzzer hands bytes
    const std::string_view input(reinterpret_cast<const char *>(data), size);
    check(input, serializationMode::GEM_BINARY);
    check(input, serializationMode::GEM_JSON);
    return 0;
}
