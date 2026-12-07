/**
 * @file GLayoutContainerTests.cpp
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

// The named containers of a genome layout: how the builder records them, what the content id, the
// archives and the wire make of them, and how a malformed tree is refused when it is loaded.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "common/GExceptions.hpp"
#include "common/GSerializationHelperFunctionsT.hpp"
#include "common/testing/GTestSupport.hpp"
#include "courtier/GWireSerializationContext.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeLayout.hpp"
#include "geneva/genome/GGenomeLayoutSerialization.hpp"
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/oa/GAdaptionConfig.hpp"
#include "geneva/oa/GAdaptionRules.hpp"

using namespace Gem::Geneva;
using namespace Gem::Geneva::Genome;
namespace OA = Gem::Geneva::OptimizationAlgorithms;

namespace Gem::Tests {

/******************************************************************************/
/**
 * A two-layer problem: the containers "hidden" and (by default) "output", in each a group of weights and
 * a bias. The name of the second container can be chosen, so that two individuals differ in their tree
 * only.
 */
class GTwoLayers : public GGenomeT<GTwoLayers> {
public:
    using genome_only = void; // the genome is all the state there is
    static constexpr std::string_view class_name = "GTwoLayers";

    GTwoLayers() {
        build("output");
    }
    explicit GTwoLayers(const std::string &second) {
        build(second);
    }

protected:
    std::vector<double> evaluate() override {
        return {0.};
    }

private:
    void build(const std::string &second) {
        GGenomeBuilder b;
        auto hidden = b.addContainer("hidden");
        hidden.add<double>(6, Genome::Bounds{-1., 1.}).label("weights");
        hidden.add<double>(3, Genome::Bounds{-1., 1.}).label("biases");
        auto output = b.addContainer(second);
        output.add<double>(3, Genome::Bounds{-1., 1.}).label("weights");
        output.add<double>(Genome::Bounds{-1., 1.}).label("biases");
        this->setGenome(b.build());
    }
};

} /* namespace Gem::Tests */

using Gem::Tests::GTwoLayers;

namespace {

/** @brief The paths of the containers of every double group, in the order of the groups */
std::vector<std::string> doubleGroupPaths(const GGenomeLayout &layout) {
    std::vector<std::string> out;
    out.reserve(layout.d.groups.size());
    for(const auto &g : layout.d.groups) {
        out.push_back(layout.containerPath(g.container_id));
    }
    return out;
}

} // namespace

/******************************************************************************/
TEST_CASE("Containers: a container holds the groups its handle added", "[flat][containers]") {
    GGenomeBuilder b;
    b.add<double>(Genome::Bounds{0., 1.}); // in the root
    auto layer = b.addContainer("layer");
    layer.add<double>(2, Genome::Bounds{0., 1.});
    layer.add<bool>(3);
    auto inner = layer.addContainer("inner");
    inner.add<std::int32_t>(Genome::Bounds{0, 4});
    b.add<float>(Genome::Bounds{0.f, 1.f}); // the root again, after the containers

    const auto layout = b.build().layout();
    REQUIRE(layout->containers.size() == 3);
    CHECK(layout->containers[0] == ContainerStructure{});
    CHECK(layout->containers[1] == ContainerStructure{.name = "layer", .parent = 0});
    CHECK(layout->containers[2] == ContainerStructure{.name = "inner", .parent = 1});
    CHECK(doubleGroupPaths(*layout) == std::vector<std::string>{"", "layer"});
    CHECK(layout->b.groups.at(0).container_id == 1);
    CHECK(layout->i.groups.at(0).container_id == 2);
    CHECK(layout->f.groups.at(0).container_id == 0);

    CHECK(layout->containerId("layer") == 1u);
    CHECK(layout->containerId("layer/inner") == 2u);
    CHECK_FALSE(layout->containerId("inner"));
    CHECK_FALSE(layout->containerId(""));
    CHECK(layout->containerPath(2) == "layer/inner");
    CHECK(layout->containerPath(0).empty());

    // The subtree of "layer": its double and bool groups and the int32 group of "inner"
    const auto in_layer = layout->groupsInContainer("layer");
    REQUIRE(in_layer.size() == 3);
    CHECK(in_layer[0].channel == ChannelTag::DOUBLE);
    CHECK(in_layer[0].index == 1);
    CHECK(in_layer[1].channel == ChannelTag::INT32);
    CHECK(in_layer[2].channel == ChannelTag::BOOL);
    CHECK(layout->groupsInContainer("layer/inner").size() == 1);
    CHECK(layout->groupsInContainer("absent").empty());
}

/******************************************************************************/
TEST_CASE("Containers: a genome without containers has the root only", "[flat][containers]") {
    GGenomeBuilder b;
    b.add<double>(3, Genome::Bounds{0., 1.}).separateGroups();
    const auto layout = b.build().layout();
    CHECK(layout->containers == std::vector<ContainerStructure>{ContainerStructure{}});
    for(const auto &g : layout->d.groups) {
        CHECK(g.container_id == 0);
    }
    CHECK(GGenomeLayout{}.containers == layout->containers);
}

/******************************************************************************/
TEST_CASE("Containers: the builder refuses a name it cannot address", "[flat][containers]") {
    using Catch::Matchers::ContainsSubstring;
    GGenomeBuilder b;
    auto layer = b.addContainer("layer");
    layer.add<double>(Genome::Bounds{0., 1.});
    CHECK_THROWS_WITH(b.addContainer("layer"), ContainsSubstring("\"layer\""));
    CHECK_THROWS_WITH(b.addContainer(""), ContainsSubstring("empty"));
    CHECK_THROWS_WITH(b.addContainer("a/b"), ContainsSubstring("'/'"));
    // The same name under another parent is another container
    layer.addContainer("layer").add<bool>();
    CHECK(b.build().layout()->containerId("layer/layer") == 2u);
}

/******************************************************************************/
TEST_CASE(
    "Containers: a container without parameters is refused at build()",
    "[flat][containers]"
) {
    using Catch::Matchers::ContainsSubstring;
    GGenomeBuilder b;
    auto outer = b.addContainer("outer");
    outer.addContainer("inner"); // nothing added to it
    outer.add<double>(Genome::Bounds{0., 1.});
    CHECK_THROWS_WITH(b.build(), ContainsSubstring("\"outer/inner\""));
    CHECK_THROWS_WITH(b.buildLayout(), ContainsSubstring("\"outer/inner\""));

    // A container whose parameters lie in a container it holds is not empty
    GGenomeBuilder c;
    c.addContainer("outer").addContainer("inner").add<bool>();
    CHECK(c.build().layout()->containers.size() == 3);
}

/******************************************************************************/
TEST_CASE(
    "Containers: separateGroups() keeps every new group in the container of the handle",
    "[flat][containers]"
) {
    GGenomeBuilder b;
    b.add<double>(Genome::Bounds{0., 1.});
    auto layer = b.addContainer("layer");
    layer.add<double>(3, Genome::Bounds{0., 1.}).label("w").fixed().separateGroups();
    const auto layout = b.build().layout();
    REQUIRE(layout->d.groups.size() == 4);
    CHECK(doubleGroupPaths(*layout) == std::vector<std::string>{"", "layer", "layer", "layer"});
    for(std::size_t gi = 1; gi < 4; ++gi) {
        CHECK(layout->labelName(layout->d.groups[gi].label_id) == "w");
        CHECK_FALSE(layout->d.groups[gi].active);
    }
}

/******************************************************************************/
TEST_CASE("Containers: a label may span containers", "[flat][containers]") {
    GTwoLayers const net;
    const auto layout = net.layout();
    const auto weights = layout->groupsForLabel("weights");
    REQUIRE(weights.size() == 2);
    CHECK(layout->containerPath(layout->d.groups[weights[0].index].container_id) == "hidden");
    CHECK(layout->containerPath(layout->d.groups[weights[1].index].container_id) == "output");
}

/******************************************************************************/
TEST_CASE("Containers: the content id changes with the tree only", "[flat][containers]") {
    const auto id_of = [](const GTwoLayers &n) { return n.layout()->layoutId(); };
    CHECK(id_of(GTwoLayers{}) == id_of(GTwoLayers{}));
    CHECK(GTwoLayers{}.layout()->sameStructure(*GTwoLayers{}.layout()));

    // A renamed container
    CHECK_FALSE(id_of(GTwoLayers{"last"}) == id_of(GTwoLayers{}));
    CHECK_FALSE(GTwoLayers{"last"}.layout()->sameStructure(*GTwoLayers{}.layout()));

    // The same groups, one of them in another container
    const auto build = [](bool bias_in_root) {
        GGenomeBuilder b;
        auto layer = b.addContainer("layer");
        layer.add<double>(2, Genome::Bounds{0., 1.});
        if(bias_in_root) {
            b.add<double>(Genome::Bounds{0., 1.});
        }
        else {
            layer.add<double>(Genome::Bounds{0., 1.});
        }
        return b.buildLayout();
    };
    CHECK_FALSE(build(true)->layoutId() == build(false)->layoutId());
    CHECK_FALSE(build(true)->sameStructure(*build(false)));

    // The same containers under another parent
    GGenomeBuilder flat;
    flat.addContainer("a").add<bool>();
    flat.addContainer("b").add<bool>();
    GGenomeBuilder nested;
    auto a = nested.addContainer("a");
    a.add<bool>();
    a.addContainer("b").add<bool>();
    CHECK_FALSE(flat.buildLayout()->layoutId() == nested.buildLayout()->layoutId());

    // Copies keep the tree; an assignment drops the id the target had
    GGenomeLayout copy = *GTwoLayers{}.layout();
    CHECK(copy.layoutId() == id_of(GTwoLayers{}));
    copy = *GTwoLayers{"last"}.layout();
    CHECK(copy.layoutId() == id_of(GTwoLayers{"last"}));
}

/******************************************************************************/
TEST_CASE("Containers: the tree survives every archive", "[flat][containers]") {
    using mode = Gem::Common::SerializationMode;
    GGenomeBuilder b;
    auto outer = b.addContainer("outer");
    outer.add<double>(Genome::Bounds{0., 1.});
    outer.addContainer("inner").add<bool>(2);
    b.addContainer("other").add<float>(Genome::Bounds{0.f, 1.f});
    const auto layout = b.buildLayout();

    CHECK(layoutFromWireBlob(layoutToWireBlob(*layout))->sameStructure(*layout));

    GTwoLayers const net("last");
    for(auto const m : {mode::BINARY, mode::JSON}) {
        GTwoLayers restored;
        restored.fromString(net.toString(m), m);
        CHECK(restored.layout()->sameStructure(*net.layout()));
        CHECK(restored.layout()->layoutId() == net.layout()->layoutId());
        CHECK(restored.layout()->containerId("last") == 2u);
    }
}

/******************************************************************************/
TEST_CASE("Containers: a malformed tree is refused when it is loaded", "[flat][containers]") {
    using Catch::Matchers::ContainsSubstring;
    const auto refused = [](const GGenomeLayout &layout, const std::string &why) {
        CHECK_THROWS_WITH(layoutFromWireBlob(layoutToWireBlob(layout)), ContainsSubstring(why));
    };
    const GGenomeLayout good = *GTwoLayers{}.layout();
    REQUIRE_NOTHROW(layoutFromWireBlob(layoutToWireBlob(good)));

    GGenomeLayout no_root = good;
    no_root.containers.clear();
    no_root.d.groups.clear();
    refused(no_root, "no root");

    GGenomeLayout named_root = good;
    named_root.containers[0].name = "root";
    refused(named_root, "root");

    GGenomeLayout parent_after = good;
    parent_after.containers[1].parent = 2;
    refused(parent_after, "parent");

    GGenomeLayout cycle_on_itself = good;
    cycle_on_itself.containers[1].parent = 1;
    refused(cycle_on_itself, "parent");

    GGenomeLayout twins = good;
    twins.containers[2].name = twins.containers[1].name;
    refused(twins, "twice");

    GGenomeLayout empty_name = good;
    empty_name.containers[2].name.clear();
    refused(empty_name, "empty");

    GGenomeLayout slash = good;
    slash.containers[2].name = "a/b";
    refused(slash, "'/'");

    GGenomeLayout group_outside = good;
    group_outside.d.groups[0].container_id = 3;
    refused(group_outside, "container 3");
}

/******************************************************************************/
TEST_CASE(
    "Containers: the wire sends a tree once and again when it changes",
    "[flat][containers][wire]"
) {
    using mode = Gem::Common::SerializationMode;
    using Gem::Courtier::GWireBlobRegistry;
    using Gem::Courtier::GWireSerializationContext;
    using Gem::Courtier::GWireSerializationScope;

    GWireBlobRegistry server_reg;
    GWireSerializationContext server_ctx;
    server_ctx.enabled = true;
    server_ctx.peer = 1;
    server_ctx.registry = &server_reg;
    GWireBlobRegistry worker_reg;
    GWireSerializationContext worker_ctx;
    worker_ctx.enabled = true;
    worker_ctx.registry = &worker_reg;

    GTwoLayers const first;
    GTwoLayers const second;
    GTwoLayers const renamed("last");
    std::string s_first;
    std::string s_second;
    std::string s_renamed;
    {
        GWireSerializationScope const scope(&server_ctx);
        s_first = first.toString(mode::BINARY);
        s_second = second.toString(mode::BINARY);   // the same tree: the id only
        s_renamed = renamed.toString(mode::BINARY); // another tree: sent in full
    }
    CHECK(server_reg.size() == 2);
    CHECK(s_second.size() < s_first.size());
    CHECK(s_second.size() < s_renamed.size());

    GTwoLayers r_first;
    GTwoLayers r_second;
    GTwoLayers r_renamed("other");
    {
        GWireSerializationScope const scope(&worker_ctx);
        r_first.fromString(s_first, mode::BINARY);
        r_second.fromString(s_second, mode::BINARY);
        r_renamed.fromString(s_renamed, mode::BINARY);
    }
    CHECK(r_second.layout()->sameStructure(*first.layout()));
    CHECK(r_second.layout()->containerId("output") == 2u);
    CHECK(r_renamed.layout()->sameStructure(*renamed.layout()));
    CHECK(r_renamed.layout()->containerId("last") == 2u);
    CHECK_FALSE(r_renamed.layout()->containerId("output"));
}

/******************************************************************************/
TEST_CASE("Containers: evaluate() reads a container by its path", "[flat][containers]") {
    using Catch::Matchers::ContainsSubstring;
    GGenomeBuilder b;
    b.add<double>(Genome::Bounds{-9., 9.}).init(-1.);
    auto layer = b.addContainer("layer");
    layer.add<double>(2, Genome::Bounds{-9., 9.}).init(1.);
    b.add<double>(Genome::Bounds{-9., 9.})
        .init(-2.); // the root again, between two groups of "layer"
    layer.add<double>(Genome::Bounds{-9., 9.}).init(2.).fixed();
    auto inner = layer.addContainer("inner");
    inner.add<double>(Genome::Bounds{-9., 9.}).init(3.);
    inner.add<bool>(2).init(true);
    GTwoLayers net; // any individual takes any genome
    net.setGenome(b.build());

    // The subtree, in genome order, whatever the order of the containers
    CHECK(
        net.parameterValues<double>(ContainerPath{"layer"}) == std::vector<double>{1., 1., 2., 3.}
    );
    CHECK(net.parameterValues<double>(ContainerPath{"layer/inner"}) == std::vector<double>{3.});
    CHECK(
        net.parameterValues<double>(ContainerPath{"layer"}, ActivityMode::ADAPTED) ==
        std::vector<double>{1., 1., 3.}
    );
    CHECK(net.parameterValues<bool>(ContainerPath{"layer"}) == std::vector<bool>{true, true});
    CHECK(net.parameterValues<float>(ContainerPath{"layer"}).empty());

    CHECK_THROWS_WITH(
        net.parameterValues<double>(ContainerPath{"layer/iner"}),
        ContainsSubstring("(its containers: layer, layer/inner)")
    );
    CHECK_THROWS_WITH(net.parameterValues<double>(ContainerPath{""}), ContainsSubstring("root"));

    // The label read is unchanged beside it
    GTwoLayers const two;
    CHECK(two.parameterValues<double>("biases").size() == 4);
    CHECK(two.parameterValues<double>(ContainerPath{"output"}).size() == 4);
}

/******************************************************************************/
namespace {
/** @brief Writes an adaption file of a test into a scratch directory @return Its path */
std::filesystem::path containerAdaptionFile(const std::string &name, const std::string &text) {
    const std::filesystem::path dir =
        Gem::Common::Testing::processScratchPath("geneva-container-adaption-files");
    std::filesystem::create_directories(dir);
    std::ofstream(dir / name) << text << '\n';
    return dir / name;
}

/**
 * @brief A genome with a container in a container and a label across them: "net" holds a double
 * group and "net/out", which holds a double group labelled "bias" (and, if asked for, a bool group);
 * the root holds a double group labelled "bias".
 * @param with_bools Whether "net/out" holds a bool group as well
 * @return An individual with this genome
 */
GTwoLayers nestedNet(bool with_bools) {
    GGenomeBuilder b;
    b.add<double>(Genome::Bounds{0., 1.}).label("bias");
    auto net = b.addContainer("net");
    net.add<double>(2, Genome::Bounds{0., 1.});
    auto out = net.addContainer("out");
    out.add<double>(Genome::Bounds{0., 1.}).label("bias");
    if(with_bools) {
        out.add<bool>(2);
    }
    GTwoLayers ind;
    ind.setGenome(b.build());
    return ind;
}
} // namespace

/******************************************************************************/
TEST_CASE(
    "Containers: an adaption file addresses a container and everything in it",
    "[flat][containers][adaptionfile]"
) {
    const GTwoLayers ind = nestedNet(false);
    const OA::GAdaptionRules rules(containerAdaptionFile("containers.json", R"({
      "defaults": { "double": { "sigma": { "value": 0.3 } } },
      "containers": {
        "net": { "sigma": { "value": 0.2 }, "min_sigma": { "value": 0.01 } },
        "net/out": { "sigma": { "value": 0.1 } }
      },
      "labels": { "bias": { "sigma": { "value": 0.05 } } }
    })"));

    OA::GAdaptionConfig in_code(ind);
    in_code.groupDouble(0).gauss({.sigma = 0.05});                    // the root's bias: its label
    in_code.groupDouble(1).gauss({.sigma = 0.2, .min_sigma = 0.01});  // "net"
    in_code.groupDouble(2).gauss({.sigma = 0.05, .min_sigma = 0.01}); // "net/out", its label last
    CHECK(rules.resolve(ind) == in_code);

    // An inner container overrides an outer one; the label overrides both
    CHECK(std::get<OA::GaussSettings>(rules.settingsFor("double", "", "net/out")).sigma == 0.1);
    CHECK(
        std::get<OA::GaussSettings>(rules.settingsFor("double", "", "net/out")).min_sigma == 0.01
    );
    CHECK(std::get<OA::GaussSettings>(rules.settingsFor("double", "bias", "net")).sigma == 0.05);

    // The same through the configuration in code
    OA::GAdaptionConfig by_container(ind);
    by_container.groupDouble(0).gauss({.sigma = 0.05});
    by_container.forContainer("net").gauss({.sigma = 0.2, .min_sigma = 0.01});
    by_container.groupDouble(2).gauss({.sigma = 0.05, .min_sigma = 0.01});
    CHECK(by_container == in_code);
    CHECK_THROWS(by_container.forContainer("nett"));
}

/******************************************************************************/
TEST_CASE(
    "Containers: a container entry that names another adaptor starts from its defaults",
    "[flat][containers][adaptionfile]"
) {
    const OA::GAdaptionRules rules(containerAdaptionFile("switch.json", R"({
      "defaults": { "double": { "sigma": { "value": 0.3 } } },
      "containers": { "net/out": { "adaptor": { "value": "bigauss" }, "delta": { "value": 0.2 } } }
    })"));
    const auto settings = rules.settingsFor("double", "", "net/out");
    REQUIRE(std::holds_alternative<OA::BiGaussSettings>(settings));
    CHECK(std::get<OA::BiGaussSettings>(settings).delta == 0.2);
    CHECK(std::get<OA::BiGaussSettings>(settings).sigma1 == OA::BiGaussSettings{}.sigma1);
}

/******************************************************************************/
TEST_CASE(
    "Containers: an adaption file is refused for a container the genome does not have",
    "[flat][containers][adaptionfile]"
) {
    using Catch::Matchers::ContainsSubstring;
    const GTwoLayers ind = nestedNet(true);
    const OA::GAdaptionRules typo(containerAdaptionFile(
        "typo.json",
        R"({ "containers": { "net/ot": { "sigma": { "value": 0.1 } } } })"
    ));
    CHECK_THROWS_WITH(
        typo.resolve(ind),
        ContainsSubstring(
            "names the container \"net/ot\", which the genome does not have (its containers: net, "
            "net/out)"
        )
    );

    // A key that the adaptor of one value type in the container does not take
    const OA::GAdaptionRules mixed(containerAdaptionFile(
        "mixed.json",
        R"({ "containers": { "net/out": { "sigma": { "value": 0.1 } } } })"
    ));
    CHECK_THROWS_WITH(
        mixed.resolve(ind),
        ContainsSubstring("containers/net/out (for its bool groups)")
    );
}

/******************************************************************************/
namespace {
// A writer of the layout's archive form before containers came: no format tag, no container_id in a
// group, no container table, and the per-value arrays of a channel under their compact names.

/** @brief A group as it was written */
struct OldGroup {
    std::uint32_t start = 0;
    std::uint32_t len = 1;
    std::int32_t label_id = -1;
    bool active = true;
};

/**
 * @brief Writes an old group @param ar The archive @param g The group
 * @tparam archive_type The GArchive codec type
 */
template <class archive_type>
void gem_archive_serialize(archive_type &ar, OldGroup &g) {
    using Gem::Common::archiveNamed;
    archiveNamed(ar, "start", g.start);
    archiveNamed(ar, "len", g.len);
    archiveNamed(ar, "label_id", g.label_id);
    archiveNamed(ar, "active", g.active);
}

/** @brief A channel as it was written (always in its compact form) */
template <typename T>
struct OldChannel {
    const ChannelLayout<T> *channel = nullptr; ///< the channel written
};

/**
 * @brief Writes an old channel @param ar The archive @param oc The channel
 * @tparam archive_type The GArchive codec type @tparam T The value type
 */
template <class archive_type, typename T>
void gem_archive_serialize(archive_type &ar, OldChannel<T> &oc) {
    using Gem::Common::archiveNamed;
    const ChannelLayout<T> &c = *oc.channel;
    bool compact = true;
    archiveNamed(ar, "compact", compact);
    std::vector<OldGroup> groups;
    std::vector<T> lower;
    std::vector<T> upper;
    std::vector<T> init_lower;
    std::vector<T> init_upper;
    std::vector<std::uint8_t> fold;
    for(const auto &g : c.groups) {
        groups.push_back(
            {.start = g.start, .len = g.len, .label_id = g.label_id, .active = g.active}
        );
        lower.push_back(c.lower[g.start]);
        upper.push_back(c.upper[g.start]);
        init_lower.push_back(c.init_lower[g.start]);
        init_upper.push_back(c.init_upper[g.start]);
        fold.push_back(c.fold[g.start]);
    }
    archiveNamed(ar, "groups", groups);
    archiveNamed(ar, "g_lower", lower);
    archiveNamed(ar, "g_upper", upper);
    archiveNamed(ar, "g_init_lower", init_lower);
    archiveNamed(ar, "g_init_upper", init_upper);
    archiveNamed(ar, "g_fold", fold);
}

/** @brief A layout as it was written */
struct OldLayout {
    const GGenomeLayout *layout = nullptr; ///< the layout written
};

/**
 * @brief Writes an old layout @param ar The archive @param ol The layout
 * @tparam archive_type The GArchive codec type
 */
template <class archive_type>
void gem_archive_serialize(archive_type &ar, OldLayout &ol) {
    using Gem::Common::archiveNamed;
    OldChannel<double> d{&ol.layout->d};
    OldChannel<float> f{&ol.layout->f};
    OldChannel<std::int32_t> i{&ol.layout->i};
    OldChannel<bool> b{&ol.layout->b};
    auto labels = ol.layout->labels;
    archiveNamed(ar, "d", d);
    archiveNamed(ar, "f", f);
    archiveNamed(ar, "i", i);
    archiveNamed(ar, "b", b);
    archiveNamed(ar, "labels", labels);
}
} // namespace

/******************************************************************************/
TEST_CASE(
    "Containers: a layout written before containers came is refused and not misread",
    "[flat][containers]"
) {
    using Catch::Matchers::ContainsSubstring;
    using mode = Gem::Common::SerializationMode;
    std::vector<GGenomeBuilder> builders(5);
    builders[0].add<double>(2, Genome::Bounds{-1., 1.});
    builders[1].add<bool>(3);
    builders[2].add<std::int32_t>(Genome::Bounds{0, 4});
    builders[3].add<double>(Genome::Bounds{0., 1.}).label("x");
    builders[3].add<double>(Genome::Bounds{0., 1.});
    // builders[4] stays empty
    const std::string tail(256, '\0'); // what follows a layout in a checkpoint
    for(const GGenomeBuilder &b : builders) {
        const auto layout = b.buildLayout();
        const OldLayout old{layout.get()};
        const std::string binary = Gem::Common::archiveToString("layout", old, mode::BINARY);
        for(const std::string &blob : {binary, binary + tail}) {
            GGenomeLayout target;
            CHECK_THROWS_WITH(
                Gem::Common::archiveFromString("layout", target, blob, mode::BINARY),
                ContainsSubstring("archive format")
            );
        }
        GGenomeLayout target;
        CHECK_THROWS_WITH(
            Gem::Common::archiveFromString(
                "layout",
                target,
                Gem::Common::archiveToString("layout", old, mode::JSON),
                mode::JSON
            ),
            ContainsSubstring("layout_format")
        );
    }
}

/******************************************************************************/
TEST_CASE(
    "Containers: a malformed tree that arrives by its id is refused",
    "[flat][containers][wire]"
) {
    using mode = Gem::Common::SerializationMode;
    using Gem::Courtier::GWireBlobRegistry;
    using Gem::Courtier::GWireSerializationContext;
    using Gem::Courtier::GWireSerializationScope;

    GWireBlobRegistry server_reg;
    GWireSerializationContext server_ctx;
    server_ctx.enabled = true;
    server_ctx.peer = 1;
    server_ctx.registry = &server_reg;
    GTwoLayers const net;
    std::string id_only;
    {
        GWireSerializationScope const scope(&server_ctx);
        (void)net.toString(mode::BINARY);
        id_only = net.toString(mode::BINARY); // the id alone
    }

    // The worker holds, under that id, a layout whose tree the builder could not have made
    GGenomeLayout malformed = *net.layout();
    malformed.containers[2].parent = 2;
    GWireBlobRegistry worker_reg;
    worker_reg.set(net.layout()->layoutId(), layoutToWireBlob(malformed));
    GWireSerializationContext worker_ctx;
    worker_ctx.enabled = true;
    worker_ctx.registry = &worker_reg;
    GTwoLayers received;
    {
        GWireSerializationScope const scope(&worker_ctx);
        CHECK_THROWS_WITH(
            received.fromString(id_only, mode::BINARY),
            Catch::Matchers::ContainsSubstring("does not come before it")
        );
    }
}

/******************************************************************************/
TEST_CASE(
    "Containers: forContainer() reaches every value type in the container",
    "[flat][containers]"
) {
    const GTwoLayers ind = nestedNet(true);
    OA::GAdaptionConfig by_container(ind);
    by_container.groupDouble(0).gauss({});
    by_container.forContainer("net").gauss({.sigma = 0.2}).flip({.adaption_probability = 0.3});
    OA::GAdaptionConfig by_group(ind);
    by_group.groupDouble(0).gauss({});
    by_group.groupDouble(1).gauss({.sigma = 0.2});
    by_group.groupDouble(2).gauss({.sigma = 0.2});
    by_group.groupBool(0).flip({.adaption_probability = 0.3});
    CHECK(by_container == by_group);
}

/******************************************************************************/
TEST_CASE(
    "Containers: separateGroups() is refused after an add of the same type in another container",
    "[flat][containers]"
) {
    GGenomeBuilder b;
    auto first = b.addContainer("first").add<double>(2, Genome::Bounds{0., 1.});
    b.addContainer("second").add<double>(Genome::Bounds{0., 1.});
    CHECK_THROWS(first.separateGroups());
    b.addContainer("third").add<bool>();
    auto last = b.addContainer("fourth").add<double>(2, Genome::Bounds{0., 1.});
    b.addContainer("fifth").add<bool>(); // another type: the window stays open
    CHECK_NOTHROW(last.separateGroups());
}

/******************************************************************************/
TEST_CASE("Containers: a path is refused when the genome has no containers", "[flat][containers]") {
    using Catch::Matchers::ContainsSubstring;
    GTwoLayers flat;
    GGenomeBuilder b;
    b.add<double>(2, Genome::Bounds{0., 1.});
    flat.setGenome(b.build());
    CHECK_THROWS_WITH(
        flat.parameterValues<double>(ContainerPath{"hidden"}),
        ContainsSubstring("(its containers: none)")
    );
    OA::GAdaptionConfig cfg(flat);
    CHECK_THROWS(cfg.forContainer("hidden"));
    const OA::GAdaptionRules rules(containerAdaptionFile(
        "flat.json",
        R"({ "containers": { "hidden": { "sigma": { "value": 0.1 } } } })"
    ));
    CHECK_THROWS_WITH(rules.resolve(flat), ContainsSubstring("(its containers: none)"));
}

/******************************************************************************/
TEST_CASE(
    "Containers: a label that switches the adaptor back drops the container's entry",
    "[flat][containers][adaptionfile]"
) {
    const OA::GAdaptionRules rules(containerAdaptionFile("switch-back.json", R"({
      "defaults": { "double": { "sigma": { "value": 0.3 }, "min_sigma": { "value": 0.01 } } },
      "containers": { "net/out": { "adaptor": { "value": "bigauss" }, "delta": { "value": 0.2 } } },
      "labels": { "bias": { "adaptor": { "value": "gauss" }, "sigma": { "value": 0.05 } } }
    })"));
    const auto settings = rules.settingsFor("double", "bias", "net/out");
    REQUIRE(std::holds_alternative<OA::GaussSettings>(settings));
    CHECK(std::get<OA::GaussSettings>(settings).sigma == 0.05);
    // the defaults' min_sigma was dropped with the container's entry, as every entry before a switch
    CHECK(std::get<OA::GaussSettings>(settings).min_sigma == OA::GaussSettings{}.min_sigma);
    // a group in the root with the label keeps the defaults, as its adaptor does not change
    CHECK(std::get<OA::GaussSettings>(rules.settingsFor("double", "bias", "")).min_sigma == 0.01);
}
