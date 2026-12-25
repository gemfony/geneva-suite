#!/usr/bin/env python3
# ******************************************************************************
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
# ******************************************************************************
#
# See the NOTICE file in the top-level directory of the Geneva library
# collection for a list of contributors and copyright information.
#
# ******************************************************************************
"""Render a dietrich data export (the CSV or NPZ backend) to an image.

dietrich's data export writes the data of a plot and a manifest that describes it. The manifest
carries, under the key ``matplotlib``, the script dietrich's matplotlib backend writes for the same
plot, which reads its columns from ``_data`` instead of holding them.

By default this tool only writes that script beside the export, so that it can be read before
anything runs. The script is named after the whole input (``markers.csv.py`` for ``markers.csv``),
never after the export's stem, which may be the name of the script the matplotlib backend wrote for
the same plot. A script this tool wrote before is replaced, and it says so. With ``--run-script`` it
loads the export, binds ``_data`` to its arrays, runs the script and saves the figure, so a figure
from the export is the figure of the matplotlib backend. Running the script runs the Python code the export carries: use ``--run-script`` only for
exports you trust.

It reads either format the data export has:

  * a numpy ``.npz`` archive: ``series_0.npy`` ... ``series_N.npy`` (each an array of shape
    ``(rows, columns)``) and the member ``manifest.json``, or
  * a ``.csv`` text file: the manifest as its first line, ``# manifest.json: {...}``, then one
    section per series of the manifest that has data (a function has none), in its order, each its
    column-name row and its rows, separated by a blank line.

Usage:
    gem_plot_render.py EXPORT                          writes EXPORT.py (markers.csv.py), runs nothing
    gem_plot_render.py --run-script EXPORT [-o OUT.png] runs the script, writes the figure

EXPORT is a .npz or .csv data export.

With no ``-o`` the figure is the input path with a ``.png`` suffix.
"""

import argparse
import csv
import json
import os
import sys
import zipfile

_MANIFEST_LINE = "# manifest.json: "


def _load_npz(path):
    """Load an .npz export into (manifest, {"series_<k>": array})."""
    import numpy

    with zipfile.ZipFile(path) as z:
        if "manifest.json" not in z.namelist():
            raise ValueError("no manifest.json in " + path)
        manifest = json.loads(z.read("manifest.json").decode())
    arrays = numpy.load(path)
    return manifest, {name: arrays[name] for name in arrays.files}


def _load_csv(path):
    """Load a .csv export into (manifest, {"series_<k>": array})."""
    import numpy

    with open(path, encoding="utf-8", newline="") as f:
        first = f.readline()
        if not first.startswith(_MANIFEST_LINE):
            raise ValueError(path + " does not start with the manifest line (" + _MANIFEST_LINE + "{...})")
        # The names are quoted as RFC 4180 has it, a quoted name may hold a line break; the csv module
        # returns a blank line as a row without a field
        rows = list(csv.reader(f))
    manifest = json.loads(first[len(_MANIFEST_LINE):])

    # The sections: a column-name row and its rows each, separated by a blank line.
    sections = [[]]
    for row in rows:
        if row:
            sections[-1].append(row)
        elif sections[-1]:
            sections.append([])
    sections = [s for s in sections if s]
    # A function has no data and no section; its array is empty, as in the .npz
    with_data = [k for k, entry in enumerate(manifest["series"])
                 if not entry["kind"].startswith("FUNCTION")]
    if len(sections) != len(with_data):
        raise ValueError("%s holds %d sections for %d series with data" % (path, len(sections), len(with_data)))

    data = {"series_%d" % k: numpy.zeros((0, 0)) for k in range(len(manifest["series"]))}
    for k, section in zip(with_data, sections):
        names, values = section[0], [[float(v) for v in row] for row in section[1:]]
        data["series_%d" % k] = numpy.array(values, dtype=float).reshape(len(values), len(names))
    return manifest, data


def load(path):
    """Load an export into (manifest, data), by its file extension."""
    if path.endswith(".npz"):
        return _load_npz(path)
    if path.endswith(".csv"):
        return _load_csv(path)
    raise ValueError("unrecognized input extension (expected .npz or .csv): " + path)


def script_of(manifest):
    """The manifest's matplotlib script; refused with the manifest's reason if it has none."""
    script = manifest.get("matplotlib")
    if script is None:
        raise ValueError(manifest.get("matplotlib_refused")
                         or "the export carries no matplotlib script: it was written by a version of "
                            "dietrich that does not write one")
    return script


def build_figure(manifest, data):
    """Run the manifest's matplotlib script with ``_data`` bound to the data; return its figure."""
    script = script_of(manifest)
    import matplotlib
    matplotlib.use("Agg")
    namespace = {"_data": data, "__name__": "gem_plot_render_script"}
    exec(compile(script, "<the matplotlib script of the manifest>", "exec"), namespace)
    return namespace["fig"]


def render(manifest, data, output):
    """Render an export to an image file."""
    build_figure(manifest, data).savefig(output)
    return output


def _strip_extension(path):
    for ext in (".npz", ".csv"):
        if path.endswith(ext):
            return path[: -len(ext)]
    return path


def main(argv=None):
    parser = argparse.ArgumentParser(description="Write or run the matplotlib script of a dietrich data export.")
    parser.add_argument("input", help="the .npz or .csv data export")
    parser.add_argument("--run-script", action="store_true",
                        help="run the export's script and write the figure (runs the Python the export carries)")
    parser.add_argument("-o", "--output", help="with --run-script: the image path (default: INPUT with .png)")
    args = parser.parse_args(argv)
    base = _strip_extension(args.input)

    manifest, data = load(args.input)
    if not manifest["series"]:
        sys.stderr.write("gem_plot_render: no renderable series in %s\n" % args.input)
        return 1
    if not args.run_script:
        if args.output:
            sys.stderr.write("gem_plot_render: -o needs --run-script\n")
            return 2
        script_path = args.input + ".py"
        replaced = os.path.exists(script_path)
        with open(script_path, "w") as f:
            f.write("# The matplotlib script of " + args.input + ". It reads the export's arrays as _data:\n"
                    "# run it with gem_plot_render.py --run-script " + args.input + "\n"
                    + script_of(manifest))
        print("gem_plot_render: wrote %s (not run%s)"
              % (script_path, ", it replaces the one that was there" if replaced else ""))
        return 0
    output = args.output or base + ".png"
    render(manifest, data, output)
    canvas = manifest["canvas"]
    print("gem_plot_render: wrote %s (%d series, %dx%d pads)"
          % (output, len(manifest["series"]), canvas.get("c_x_div", 1), canvas.get("c_y_div", 1)))
    return 0

if __name__ == "__main__":
    sys.exit(main())
