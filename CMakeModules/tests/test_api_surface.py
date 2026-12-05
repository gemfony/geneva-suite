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

Consumer options (available consumers: net, stc):
  --client                              Run as a client
  --record_dir arg (=./records)         The directory

Further consumer options:
  --n_worker_threads arg (=0)           The number of threads
"""

NET_RUN = """Usage: geneva-optimize [options]
  -h [ --help ]                         Show the help

Optimization options:
  -a [ --optimization_algorithms ] arg  The algorithms -- these algorithms have been registered:
                                          ea:  Evolutionary Algorithm

Consumer options (available consumers: net, stc):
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
                return "Consumer options (available consumers: net, stc):\n"
            return NET_RUN if cmd[1:3] == ["-c", "net"] else DEFAULT_RUN
        ApiSurface.run = fake_run

    def tearDown(self) -> None:
        ApiSurface.run = self.saved_run

    def test_visible_and_further_options_of_each_consumer_are_listed(self) -> None:
        _, opts, built = ApiSurface.consumer_lists("geneva-optimize", pathlib.Path("."))
        self.assertEqual(built, ["net", "stc"])
        self.assertIn("Consumer options [net]: --net_ip value", opts)
        self.assertIn("Consumer options [net]: --net_port value", opts)
        self.assertIn("Consumer options [net]: --net_ping_interval value", opts)
        self.assertIn("Consumer options [stc]: --n_worker_threads value", opts)

    def test_common_options_are_listed_once_under_the_common_title(self) -> None:
        _, opts, _ = ApiSurface.consumer_lists("geneva-optimize", pathlib.Path("."))
        self.assertEqual(opts.count("Consumer options: --client switch"), 1)
        self.assertNotIn("Consumer options [net]: --record_dir value", opts)


class VariableDefaults(unittest.TestCase):
    """A variable's default is listed in one line, also where the formatter wrapped its initializer
    over several; guards against the default being dropped from the list."""

    @staticmethod
    def variable(initializer):
        return ElementTree.fromstring(
            '<memberdef kind="variable" prot="public" static="no"><type>double</type>'
            f'<name>steepness</name><initializer>{initializer}</initializer></memberdef>')

    def test_a_wrapped_initializer_is_listed_in_one_line(self) -> None:
        self.assertEqual(ApiSurface.signature(self.variable("=\n        DEFAULT_STEEPNESS")),
                         "public variable double steepness = DEFAULT_STEEPNESS")

    def test_an_initializer_of_one_line_is_listed_as_it_is(self) -> None:
        self.assertEqual(ApiSurface.signature(self.variable("= 1.5")),
                         "public variable double steepness = 1.5")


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
