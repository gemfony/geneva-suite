################################################################################
#
# This file is part of the Geneva library collection. The following license
# applies to this file:
#
# ------------------------------------------------------------------------------
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#    http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
# ------------------------------------------------------------------------------
#
# Note that other files in the Geneva library collection may use a different
# license. Please see the licensing information in each file.
#
################################################################################
#
# See the NOTICE file in the top-level directory of the Geneva library
# collection for a list of contributors and copyright information.
#
################################################################################
"""Unit tests of the driver ApiSurface.py: how it reads the help texts of geneva-optimize and the
members of the classes it lists."""

import pathlib
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ElementTree

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
import ApiSurface  # noqa: E402  (found through the path set above)

DEFAULT_RUN = """Usage: geneva-optimize [options]
  -h [ --help ]                         Show the help

Optimization options:
  -a [ --optimization_algorithms ] arg  The algorithms -- these algorithms have been registered:
                                          ea:  Evolutionary Algorithm

Consumer options (available consumers: net, threads):
  --client                              Run as a client
  --record_dir arg (=./records)         The directory

Further consumer options:
  --n_threads arg (=0)           The number of threads
"""

NET_RUN = """Usage: geneva-optimize [options]
  -h [ --help ]                         Show the help

Optimization options:
  -a [ --optimization_algorithms ] arg  The algorithms -- these algorithms have been registered:
                                          ea:  Evolutionary Algorithm

Consumer options (available consumers: net, threads):
  --client                              Run as a client
  --record_dir arg (=./records)         The directory
  --net_ip arg (=localhost)             [net] The name or ip of the server
  --net_port arg (=10000)               [net] The port of
                                        the server

Further consumer options:
  --net_ping_interval arg (=5)          Seconds between two pings
"""


class ConsumerOptions(unittest.TestCase):
    """A consumer's options are listed under its own title, the visible ones and the further ones;
    guards against a consumer's visible options (those shown beside the common ones) being lost."""

    def setUp(self) -> None:
        self.saved_run = ApiSurface.run

        def fake_run(cmd, cwd, env=None):
            if "--help" in cmd:
                return "Consumer options (available consumers: net, threads):\n"
            return NET_RUN if cmd[1:3] == ["-c", "net"] else DEFAULT_RUN
        ApiSurface.run = fake_run

    def tearDown(self) -> None:
        ApiSurface.run = self.saved_run

    def test_visible_and_further_options_of_each_consumer_are_listed(self) -> None:
        _, opts, built = ApiSurface.consumer_lists("geneva-optimize", pathlib.Path("."))
        self.assertEqual(built, ["net", "threads"])
        self.assertIn("Consumer options [net]: --net_ip value", opts)
        self.assertIn("Consumer options [net]: --net_port value", opts)
        self.assertIn("Consumer options [net]: --net_ping_interval value", opts)
        self.assertIn("Consumer options [threads]: --n_threads value", opts)

    def test_common_options_are_listed_once_under_the_common_title(self) -> None:
        _, opts, _ = ApiSurface.consumer_lists("geneva-optimize", pathlib.Path("."))
        self.assertEqual(opts.count("Consumer options: --client switch"), 1)
        self.assertNotIn("Consumer options [net]: --record_dir value", opts)


class UnbuiltConsumers(unittest.TestCase):
    """The tracked lines of a consumer this build does not have are kept while the tree has the
    consumer and dropped once it is gone; guards against the lists keeping the options and the
    library of a renamed or removed consumer for ever."""

    TRACKED = ["Consumer options [gone]: --gone_port value",
               "Consumer options [mpi]: --prefetch_depth value",
               "GenevaTargets.cmake: Geneva::courtier-gone shared",
               "GenevaTargets.cmake: Geneva::courtier-mpi shared"]

    def test_a_stale_section_is_dropped_and_an_unbuilt_one_kept(self) -> None:
        generated = ["Consumer options [threads]: --n_threads value"]
        kept = ApiSurface.keep_unbuilt(generated, self.TRACKED, ["threads"], {"threads", "mpi"})
        self.assertEqual(kept, generated + ["Consumer options [mpi]: --prefetch_depth value",
                                            "GenevaTargets.cmake: Geneva::courtier-mpi shared"])

    def test_the_consumers_of_the_tree_are_those_whose_module_source_is_named(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            cmake = pathlib.Path(root) / "libs" / "geneva" / "src" / "CMakeLists.txt"
            cmake.parent.mkdir(parents=True)
            cmake.write_text("SET ( _GENEVA_CONSUMERS threads )\n"
                             "SET ( _GENEVA_CONSUMER_SOURCE_threads GThreadsConsumerModule.cpp )\n"
                             "IF ( GEM_MPI_CONSUMER_ENABLED )\n"
                             "\tSET ( _GENEVA_CONSUMER_SOURCE_mpi GMPIConsumerModule.cpp )\n"
                             "ENDIF ()\n"
                             "ADD_LIBRARY ( m MODULE ${_GENEVA_CONSUMER_SOURCE_${_consumer}} )\n")
            self.assertEqual(ApiSurface.consumers_in_tree(pathlib.Path(root)), {"threads", "mpi"})


class VariableDefaults(unittest.TestCase):
    """A variable's default is listed in one line, also where the formatter wrapped its initializer
    over several; guards against the default being dropped from the list."""

    @staticmethod
    def variable(initializer):
        return ElementTree.fromstring(
            '<memberdef kind="variable" prot="public" static="no"><type>double</type>'
            f'<name>sigmoid_scale</name><initializer>{initializer}</initializer></memberdef>')

    def test_a_wrapped_initializer_is_listed_in_one_line(self) -> None:
        self.assertEqual(ApiSurface.signature(self.variable("=\n        DEFAULT_SIGMOID_SCALE")),
                         "public variable double sigmoid_scale = DEFAULT_SIGMOID_SCALE")

    def test_an_initializer_of_one_line_is_listed_as_it_is(self) -> None:
        self.assertEqual(ApiSurface.signature(self.variable("= 1.5")),
                         "public variable double sigmoid_scale = 1.5")


class Bases(unittest.TestCase):
    """A base class whose qualified name the source splits after "::", or that names the alias OA::,
    is refused; guards against a class listed without its inherited members, which Doxygen then does
    not resolve."""

    @staticmethod
    def base(name):
        return ElementTree.fromstring(f'<basecompoundref prot="public">{name}</basecompoundref>')

    def test_a_base_in_one_piece_is_listed(self) -> None:
        self.assertEqual(ApiSurface.base_entry("Gem::X", self.base("Gem::Common::GBaseT&lt;X&gt;")),
                         "Gem::X: base public Gem::Common::GBaseT<X>")

    def test_a_base_split_after_the_scope_operator_is_refused(self) -> None:
        with self.assertRaises(SystemExit):
            ApiSurface.base_entry("Gem::X", self.base("Gem::Common::\n        GBaseT&lt;X&gt;"))

    def test_a_base_that_names_the_alias_oa_is_refused(self) -> None:
        with self.assertRaises(SystemExit):
            ApiSurface.base_entry("Gem::X", self.base("Gem::Common::GBaseT&lt;X, OA::GMonitorBase&gt;"))

    def test_a_base_in_the_namespace_of_the_algorithms_is_listed(self) -> None:
        name = "Gem::Common::GBaseT&lt;X, Gem::Geneva::OptimizationAlgorithms::GMonitorBase&gt;"
        self.assertEqual(ApiSurface.base_entry("Gem::X", self.base(name)),
                         "Gem::X: base public Gem::Common::GBaseT<X, "
                         "Gem::Geneva::OptimizationAlgorithms::GMonitorBase>")


class Hooks(unittest.TestCase):
    """A private virtual function a class declares is a hook a user's class overrides, and is listed
    as one; guards against the hook of a monitor (observe_()) being outside the list."""

    @staticmethod
    def function(prot, virt, reimplements=False):
        return ElementTree.fromstring(
            f'<memberdef kind="function" prot="{prot}" static="no" virt="{virt}"><type>void</type>'
            '<name>observe_</name><argsstring>(InfoMode when)</argsstring>'
            '<param><type>InfoMode</type></param>'
            + ('<reimplements refid="x">observe_</reimplements>' if reimplements else '')
            + '</memberdef>')

    def test_a_private_pure_virtual_declaration_is_listed_as_a_hook(self) -> None:
        self.assertEqual(ApiSurface.entry(self.function("private", "pure-virtual")),
                         "hook private pure-virtual void observe_(InfoMode)")

    def test_a_private_override_and_a_private_function_are_not_listed(self) -> None:
        self.assertIsNone(ApiSurface.entry(self.function("private", "virtual", reimplements=True)))
        self.assertIsNone(ApiSurface.entry(self.function("private", "non-virtual")))

    def test_a_public_function_is_listed_as_before(self) -> None:
        self.assertEqual(ApiSurface.entry(self.function("public", "non-virtual")),
                         "public void observe_(InfoMode)")


def compound(name, bases=(), members=(), parameters=()):
    """The Doxygen XML of a class: its template parameters, its bases (text, resolved or not) and its
    members as (name, protection, kind)."""
    return (f'<doxygen><compounddef id="{name}" kind="class"><compoundname>{name}</compoundname>'
            + ("<templateparamlist>" + "".join(f"<param><type>typename {p}</type></param>"
                                               for p in parameters) + "</templateparamlist>"
               if parameters else "")
            + "".join(f'<basecompoundref prot="public">{b}</basecompoundref>' for b in bases)
            + "<sectiondef>" + "".join(
                f'<memberdef kind="{kind}" prot="{prot}" static="no"><type>int</type><name>{n}</name>'
                '<argsstring>()</argsstring></memberdef>' for n, prot, kind in members)
            + "</sectiondef></compounddef></doxygen>")


class ThisMembers(unittest.TestCase):
    """A class derived from the root sees the public and protected members of the root and of all its
    bases, also of a base that is a template parameter; guards against the members of the class a
    template passes as its parent (GGenome) being missing from the list."""

    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.xml = pathlib.Path(self.directory.name)
        files = {
            "N::Root": compound("N::Root", ["Lib::Mid&lt; derived_type, Parent &gt;"],
                                [("own", "public", "function")], ["derived_type"]),
            "Lib::Mid": compound("Lib::Mid", ["Lib::Base&lt; derived_type, parent_type &gt;"],
                                 [], ["derived_type", "parent_type"]),
            "Lib::Base": compound("Lib::Base", ["parent_type"],
                                  [("viaBase", "protected", "function"), ("hidden", "private", "function")],
                                  ["derived_type", "parent_type"]),
            "N::Parent": compound("N::Parent", ["Lib::Plain"],
                                  [("fromParent", "public", "function"), ("pal", "public", "friend")]),
            "Lib::Plain": compound("Lib::Plain", [], [("fromPlain", "public", "function")]),
        }
        for name, content in files.items():
            (self.xml / f"{name}.xml").write_text(content)
        self.refids = {name: name for name in files}

    def tearDown(self) -> None:
        self.directory.cleanup()

    def test_the_members_of_every_base_are_listed_with_their_declaring_class(self) -> None:
        found = ApiSurface.this_members("N::Root", self.xml, self.refids)
        self.assertEqual(sorted((cls, name) for cls, name, _ in found),
                         [("Lib::Base", "viaBase"), ("Lib::Plain", "fromPlain"),
                          ("N::Parent", "fromParent"), ("N::Root", "own")])

    def test_template_arguments_are_split_at_the_top_level(self) -> None:
        self.assertEqual(ApiSurface.template_arguments("A< b, C<d, e>, f >"), ["b", "C<d, e>", "f"])
        self.assertEqual(ApiSurface.template_arguments("A"), [])


class WhoCallsWhat(unittest.TestCase):
    """Each listed member lands under the role ROLES gives its class (or its name, for a namespace);
    what no role names is counted as unassigned; guards against a member being dropped or listed under
    two roles."""

    def test_members_are_grouped_by_role_and_the_rest_is_unassigned(self) -> None:
        listed = [("Gem::Geneva::GOptimizer", "go", "Gem::Geneva::GOptimizer: public void go()"),
                  ("Gem::Geneva", "InfoMode", "Gem::Geneva: public enum InfoMode {INIT}"),
                  ("Gem::Common", "AUTOMATIC", "Gem::Common: public variable AUTOMATIC {}")]
        this = [(ApiSurface.THIS_ROOT, "class_name", f"{ApiSurface.THIS_ROOT}: public x class_name"),
                ("Gem::Courtier::GProcessable", "process", "Gem::Courtier::GProcessable: public void process()"),
                ("Gem::Geneva::Interface::GRateableI", "fitness", "x: public double fitness()")]
        page, unassigned = ApiSurface.who_calls_what(listed, this)
        text = "\n".join(page)
        self.assertEqual(unassigned, 1)
        self.assertLess(text.index("## Program author (1 members)"), text.index("## Monitor author (1 members)"))
        self.assertIn("## Algorithm author (1 members)", text)
        self.assertIn("### this-> of a problem class, from Gem::Courtier::GProcessable", text)
        self.assertNotIn("class_name`", text.split("## Algorithm author")[1])
        self.assertNotIn("fitness()`", text.split("## Algorithm author")[1])


class ClassCommentBlocks(unittest.TestCase):
    """An @code block of a header's comment is compared with the region of the program named before
    it; guards against an example in a class comment that no program compiles."""

    def check(self, header, program):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            (root / "p.cpp").write_text(program)
            (root / "H.hpp").write_text(header)
            return ApiSurface.guide_blocks(root / "H.hpp", root)

    HEADER = ("/**\n * Usage:\n * <!-- compiled: p.cpp [ex] -->\n * @code\n *   int x = 1;\n"
              " *   int y = 2;\n * @endcode\n */\n")

    def test_a_block_equal_to_its_region_passes(self) -> None:
        self.assertEqual(self.check(self.HEADER, "//! [ex]\n    int x = 1;\n    int y = 2;\n//! [ex]\n"), [])

    def test_a_block_that_differs_from_its_region_is_reported(self) -> None:
        self.assertTrue(self.check(self.HEADER, "//! [ex]\nint x = 1;\nint y = 3;\n//! [ex]\n"))

    def test_a_block_without_a_marker_is_reported(self) -> None:
        self.assertTrue(self.check("/**\n * @code\n *   int x;\n * @endcode\n */\n", ""))


if __name__ == "__main__":
    unittest.main()


class BuildInterface(unittest.TestCase):
    """A function of a module whose name begins with an underscore is internal and not listed;
    guards against a helper of the package entering the build interface."""

    def test_an_internal_function_is_not_listed(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            module = pathlib.Path(directory) / "Probe.cmake"
            module.write_text("FUNCTION(_probe_helper _a)\nENDFUNCTION()\n"
                              "FUNCTION(PROBE_PUBLIC _a)\n\tCMAKE_PARSE_ARGUMENTS(P \"\" \"GLUE\" \"\" ${ARGN})\n"
                              "ENDFUNCTION()\n")
            self.assertEqual(ApiSurface.build_interface([str(module)], None, None, None),
                             ["Probe.cmake: PROBE_PUBLIC(1 arguments) GLUE"])

    def test_the_settings_of_the_build_configuration_are_listed(self) -> None:
        """Each KEY=value line of the build driver's configuration file is a setting; a comment,
        also one that shows a setting, is not. Guards against a renamed, added or removed setting
        passing the check unseen."""
        with tempfile.TemporaryDirectory() as directory:
            config = pathlib.Path(directory) / "genevaConfig.gcfg"
            config.write_text("# The compiler\nCOMPILER=\"clang\"\n\n# e.g. STDLIB=\"libc++\"\n"
                              "  BUILDMODE=\"Debug\" # the build type\nSECOND_CMAKE=\"\"\n")
            self.assertEqual(ApiSurface.build_interface([], None, None, None, config),
                             ["genevaConfig.gcfg: setting COMPILER",
                              "genevaConfig.gcfg: setting BUILDMODE",
                              "genevaConfig.gcfg: setting SECOND_CMAKE"])
