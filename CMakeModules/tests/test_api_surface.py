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
"""Unit tests of the driver ApiSurface.py: how it reads the help texts of geneva-optimize."""

import pathlib
import sys
import unittest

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


if __name__ == "__main__":
    unittest.main()
