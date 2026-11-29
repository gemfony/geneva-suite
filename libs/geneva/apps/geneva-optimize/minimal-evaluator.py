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
# collection for a list of contributors and copyright information.
#
################################################################################

# A minimal external evaluator for geneva-optimize --individual GExternalEvaluatorIndividual:
# a parabola in two variables, each in [-5, 5], started at random values. The exchange format
# is described in docs/external-program.md. --init, --archive and --finalize have nothing to do.
import json, sys
args = dict(a.split("=", 1) if "=" in a else (a, "") for a in sys.argv[1:])
if "--setup" in args:
    var = lambda i: {"name": f"x{i}", "type": "GConstrainedDoubleObject", "values": [1.0],
                     "lowerBoundary": -5.0, "upperBoundary": 5.0, "initRandom": True}
    doc = {"dataType": "setup_data", "run_id": "0", "n_individuals": 1,
           "individuals": [{"nVars": 2, "n_results": 1, "vars": [var(0), var(1)]}]}
    json.dump(doc, open(args["--output"], "w"))
elif "--evaluate" in args:
    ind = json.load(open(args["--input"]))["individuals"][0]
    f = sum(float(v["value"]) ** 2 for v in ind["vars"])
    doc = {"dataType": "run_results", "run_id": "0", "n_individuals": 1,
           "individuals": [{"id": ind.get("id", ""), "isValid": True, "n_results": 1,
                            "results": [{"rawResult": f}]}]}
    json.dump(doc, open(args["--output"], "w"))
