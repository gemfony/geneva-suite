/**
 * @file class_comments.cpp
 */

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
 * The usage examples in the class comments of GGenomeT.hpp, GIndividualFactoryT.hpp and GSettings.hpp,
 * compiled: each marked region is a code block of such a comment, which the test ApiSurfaceUnchanged
 * compares with the comment, so that the comments show code that compiles and runs. What lies between
 * the regions supplies the names a block takes from its header.
 */

#include <iostream>
#include <string_view>
#include <tuple>
#include <vector>

#include "common/GSettings.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GIndividualFactoryT.hpp"

// The comments write the names of Gem::Geneva::Genome unqualified.
using namespace Gem::Geneva::Genome;

namespace GenomeOnlyExample {
// clang-format off
// NOLINTBEGIN(modernize-use-designated-initializers)
//! [class-comment-genome-only]
class GMyIndividual : public GGenomeT<GMyIndividual> {
public:
    static constexpr bool genome_only = true; // opt into the generated empty member list
    GMyIndividual() {
        GGenomeBuilder b;
        b.add<double>(Bounds{-10., 10.}).init(0.); // structure only; adaptors on the OA config
        this->setGenome(b.build());
    }
    static constexpr std::string_view class_name = "MyIndividual";

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {this->parameterValues<double>().at(0)};
    }
};
//! [class-comment-genome-only]
// NOLINTEND(modernize-use-designated-initializers)
// clang-format on
} // namespace GenomeOnlyExample

namespace ExtraStateExample {
class GMyIndividual : public GGenomeT<GMyIndividual> {
public:
    static constexpr std::string_view class_name = "MyIndividualWithState";
    GMyIndividual() {
        this->setGenome(GGenomeBuilder().build());
    }

    // clang-format off
    //! [class-comment-extra-state]
    friend struct Gem::Common::GReflectiveInterfaceAccess;
    template <typename self_type> auto localMembers_(this self_type &self) {
        return std::make_tuple(Gem::Common::makeMember("my_extra_", self.my_extra_));
    }
    //! [class-comment-extra-state]
    // clang-format on

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {my_extra_};
    }

private:
    double my_extra_ = 0.;
};
} // namespace ExtraStateExample

namespace FactoryExample {
// clang-format off
// NOLINTBEGIN(modernize-use-designated-initializers)
//! [class-comment-factory]
class GMyConfiguredIndividual : public GGenomeT<GMyConfiguredIndividual> {
public:
    static constexpr bool genome_only = true;   // the genome is all its state
    static constexpr std::string_view class_name = "MyConfiguredIndividual";

    GMyConfiguredIndividual() = default;   // genome is installed by the factory

    struct Config {
        std::size_t par_dim = 5;
        double min = -10., max = 10.;
        static auto keys() {
            using Gem::Common::setting;
            return std::make_tuple(
                setting("par_dim", &Config::par_dim, "Number of parameters"),
                setting("min", &Config::min, "Lower bound"),
                setting("max", &Config::max, "Upper bound")
            );
        }
    };
    static GGenomeData buildGenome(const Config& c) {
        GGenomeBuilder b;
        b.add<double>(c.par_dim, Bounds{c.min, c.max}); // structure only; adaptors on the OA config
        return b.build();
    }

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        return {this->parameterValues<double>().at(0)};
    }
};

auto makeIndividual() {
    GIndividualFactoryT<GMyConfiguredIndividual> f; // reads ./config/<class_name>.json
    return f.get_as<GMyConfiguredIndividual>();
}
//! [class-comment-factory]
// NOLINTEND(modernize-use-designated-initializers)
// clang-format on
} // namespace FactoryExample

namespace SettingsExample {
// clang-format off
//! [class-comment-settings]
struct MySettings {
    std::size_t par_dim = 2;                  // the default, stated once
    std::chrono::milliseconds lease{0};        // a duration: its count in the file
    std::vector<double> start{1., 2.};         // a list: a JSON array, a repeatable option
    static auto keys() {
        using Gem::Common::setting;
        return std::make_tuple(
            setting("par_dim", &MySettings::par_dim, "Number of parameters"),
            setting("lease_ms", &MySettings::lease, "The lease (ms; 0: none)"),
            setting("start", &MySettings::start, "The start values")
        );
    }
    void check() const;                        // optional: refuses values that do not fit
};
MySettings load() { return Gem::Common::readSettings<MySettings>("./config/MySettings.json"); }
//! [class-comment-settings]
// clang-format on

void MySettings::check() const {
    if(par_dim == 0) {
        throw std::invalid_argument("par_dim is 0");
    }
}
} // namespace SettingsExample

namespace SerializeExample {
// clang-format off
struct MySerialized {
    std::size_t par_dim = 2;
    static auto keys() {
        return std::make_tuple(Gem::Common::setting("par_dim", &MySerialized::par_dim, "Number of parameters"));
    }
    //! [class-comment-serialize]
    template <typename archive_type>
    void serialize(archive_type &ar, unsigned int) { Gem::Common::serializeSettings(ar, *this); }
    //! [class-comment-serialize]
};
// clang-format on
} // namespace SerializeExample

int main() {
    const auto individual = FactoryExample::makeIndividual();
    const auto settings = SettingsExample::load();
    const GenomeOnlyExample::GMyIndividual only;
    const ExtraStateExample::GMyIndividual extra;
    std::cout << "The class comments' examples hold " << individual->countParameters<double>()
              << ", " << settings.par_dim << ", " << only.countParameters<double>() << " and "
              << extra.countParameters<double>() << "\n";
    return 0;
}
