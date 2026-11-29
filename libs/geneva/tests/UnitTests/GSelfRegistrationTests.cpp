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
 * A problem class registers itself for checkpoints and the network: GGenomeT registers it under its
 * class_name, so the class needs no registration line. A class that is not registered is named at
 * the start of a run, with the line that is missing.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <tuple>
#include <typeindex>
#include <typeinfo>
#include <vector>

#include "common/GCommonEnums.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GReflectiveInterfaceT.hpp"
#include "courtier/GCommandContainerT.hpp"
#include "geneva/GOptimizer.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GEvolutionaryAlgorithm.hpp"
#include "weft/GPolymorphicRegistry.hpp"

namespace fs = std::filesystem;
namespace OA = Gem::Geneva::OptimizationAlgorithms;
using Gem::Common::serializationMode;
using Gem::Geneva::Genome::GGenome;
using Gem::Geneva::Genome::GGenomeBuilder;
using Gem::Geneva::Genome::GGenomeT;

namespace Gem::Tests::SelfRegistration {

/******************************************************************************/
/** @brief A problem written as the quick start writes it: no registration line */
class GSelfRegisteredProblem final : public GGenomeT<GSelfRegisteredProblem> {
public:
    using genome_only = void;
    static constexpr std::string_view class_name = "GSelfRegisteredProblem";

    /** @brief Two doubles in [-5, 5], both starting at 4 */
    GSelfRegisteredProblem() {
        GGenomeBuilder builder;
        builder.addDoubleGroup(2, -5., 5.).init(4.);
        this->setGenome(builder.build());
    }

protected:
    /** @brief (x - 1)^2 + (y + 2)^2 @return The single criterion */
    std::vector<double> evaluate() override {
        auto const [x, y] = this->parameters<double, 2>();
        return {(x - 1.) * (x - 1.) + (y + 2.) * (y + 2.)};
    }
};

/** @brief A problem without a class_name of its own: GGenomeT does not register it */
class GUnnamedProblem final : public GGenomeT<GUnnamedProblem> {
public:
    using genome_only = void;

protected:
    /** @brief @return A constant */
    std::vector<double> evaluate() override {
        return {0.};
    }
};

/** @brief A problem that bypasses GGenomeT and has no registration line */
class GUnregisteredProblem final
  : public Gem::Common::GReflectiveInterfaceT<GUnregisteredProblem, GGenome> {
    friend struct Gem::Common::GReflectiveInterfaceAccess;

    /** @brief No members of its own @return An empty tuple */
    template <typename self_type>
    auto localMembers_(this self_type & /* self */) {
        return std::make_tuple();
    }

public:
    static constexpr std::string_view class_name = "GUnregisteredProblem";

    /** @brief One double in [-1, 1] */
    GUnregisteredProblem() {
        GGenomeBuilder builder;
        builder.addDoubleGroup(1, -1., 1.).init(0.5);
        this->setGenome(builder.build());
    }

protected:
    /** @brief @return The parameter */
    std::vector<double> evaluate() override {
        return {this->parameters<double, 1>()[0]};
    }
};

} /* namespace Gem::Tests::SelfRegistration */

namespace {

using Gem::Tests::SelfRegistration::GSelfRegisteredProblem;
using Gem::Tests::SelfRegistration::GUnnamedProblem;
using Gem::Tests::SelfRegistration::GUnregisteredProblem;
using registry = Gem::Weft::GPolymorphicRegistry<GGenome>;

/** @brief The parameters of every individual of an algorithm, sorted @param alg The algorithm @return They */
std::vector<std::vector<double>> sortedParameters(OA::GEvolutionaryAlgorithm const &alg) {
    std::vector<std::vector<double>> result;
    for(auto const &ind : alg) {
        result.push_back(ind->parameterValues<double>());
    }
    std::ranges::sort(result);
    return result;
}

} // namespace

/******************************************************************************/
TEST_CASE("A GGenomeT class with a class_name registers itself under it", "[selfreg]") {
    static_assert(GSelfRegisteredProblem::archiveTag() == "GSelfRegisteredProblem");
    static_assert(GUnnamedProblem::archiveTag().empty()); // the F9 test: no class_name of its own

    CHECK(registry::registered(std::type_index(typeid(GSelfRegisteredProblem))));
    CHECK(registry::tagOf(GSelfRegisteredProblem{}) == "GSelfRegisteredProblem");
    CHECK_FALSE(registry::registered(std::type_index(typeid(GUnnamedProblem))));
    CHECK_FALSE(registry::registered(std::type_index(typeid(GUnregisteredProblem))));
}

/******************************************************************************/
TEST_CASE("A self-registered class survives a checkpoint", "[selfreg][checkpoint]") {
    fs::path const cp_dir = fs::temp_directory_path() /
                            ("geneva-selfreg-test-" + std::to_string(std::random_device{}()));
    OA::GEvolutionaryAlgorithm alg;
    for(std::size_t i = 0; i < 4; ++i) {
        alg.push_back(std::make_shared<GSelfRegisteredProblem>());
    }
    auto config = OA::makeAdaptionConfig<OA::GAdaptionConfigBase>(GSelfRegisteredProblem{});
    config->groupDouble(0).gauss(0.5, 0.8, 1e-3, 2., 1.);
    alg.setAdaptionConfig(config);
    alg.setPopulationSizes(4, 2);
    alg.setMaxIteration(2);
    alg.setMaxStallIteration(0);
    alg.setReportIteration(0);
    alg.setCheckpointInterval(1000); // the first iteration and the final one
    alg.setCheckpointBaseName(cp_dir.string(), "selfreg.cp");
    alg.optimize();

    fs::path final_cp;
    for(auto const &entry : fs::directory_iterator(cp_dir)) {
        if(entry.path().filename().string().find("-final-") != std::string::npos) {
            final_cp = entry.path();
        }
    }
    REQUIRE_FALSE(final_cp.empty());

    OA::GEvolutionaryAlgorithm restored;
    REQUIRE_NOTHROW(restored.loadCheckpoint(final_cp));
    REQUIRE(restored.size() == alg.size());
    for(auto const &ind : restored) {
        CHECK(dynamic_cast<GSelfRegisteredProblem const *>(ind.get()) != nullptr);
    }
    CHECK(sortedParameters(restored) == sortedParameters(alg));

    fs::remove_all(cp_dir);
}

/******************************************************************************/
TEST_CASE("A self-registered class crosses the wire", "[selfreg][wire]") {
    namespace c2 = Gem::Courtier;
    GSelfRegisteredProblem const original;

    c2::GCommandContainerT<GGenome> work{c2::GFrameKind::WORK, original.clone<GGenome>()};
    c2::GCommandContainerT<GGenome> received{c2::GFrameKind::NONE};
    REQUIRE_NOTHROW(
        c2::container_from_string(
            c2::container_to_string(work, serializationMode::GEM_BINARY),
            received,
            serializationMode::GEM_BINARY
        )
    );
    auto const item = received.releaseItem();
    REQUIRE(item != nullptr);
    REQUIRE(dynamic_cast<GSelfRegisteredProblem const *>(item.get()) != nullptr);
    CHECK_NOTHROW(item->compare(
        original,
        Gem::Common::expectation::EQUALITY,
        Gem::Common::CE_DEF_SIMILARITY_DIFFERENCE
    ));
}

/******************************************************************************/
TEST_CASE("A run names an individual class that is not registered", "[selfreg][goptimizer]") {
    Gem::Geneva::GOptimizer go;
    go &std::make_shared<OA::GEvolutionaryAlgorithm>();
    go.push_back(std::make_shared<GUnregisteredProblem>());
    CHECK_THROWS_WITH(
        go.optimize(),
        Catch::Matchers::ContainsSubstring(
            "Gem::Tests::SelfRegistration::GUnregisteredProblem is not registered"
        ) &&
            Catch::Matchers::ContainsSubstring(
                "GEM_REGISTER_ARCHIVABLE(Gem::Tests::SelfRegistration::GUnregisteredProblem)"
            )
    );
}
