#!/usr/bin/env python3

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
#
# Holds a TCP port on all addresses while it runs a command with WEBSOCKET_PORT set to that port, as
# another program on the host would: the command (runServerAndClients.sh) must start its server on
# another port and end with 0, and must say that it did.
#
#   holdPortAndRun.py <command> [arguments...]

import os
import socket
import subprocess
import sys

with socket.socket() as held:
    held.bind(("0.0.0.0", 0))
    held.listen()
    env = dict(os.environ, WEBSOCKET_PORT=str(held.getsockname()[1]))
    run = subprocess.run(sys.argv[1:], env=env, capture_output=True, text=True, timeout=280)
print(run.stdout, end="")
print(run.stderr, end="", file=sys.stderr)
if "port taken" not in run.stdout:
    print("holdPortAndRun.py: the server was not started on another port")
    sys.exit(1)
sys.exit(run.returncode)
