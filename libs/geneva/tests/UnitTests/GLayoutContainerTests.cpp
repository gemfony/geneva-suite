/**
 * @file noisy_parabola_scan.cpp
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
#include <string>
#include <string_view>
#include <vector>

#include "common/GExceptions.hpp"
#include "courtier/GWireSerializationContext.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeLayout.hpp"
#include "geneva/genome/GGenomeLayoutSerialization.hpp"
#include "geneva/genome/GGenomeT.hpp"

using namespace Gem::Geneva;
using namespace Gem::Geneva::Genome;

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
