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
"""Render a dietrich data export (the DATA backend) to an image.

dietrich's DATA backend writes the data of a plot and a manifest that describes it. The manifest
carries, under the key ``matplotlib``, the script dietrich's matplotlib backend writes for the same
plot, which reads its columns from ``_data`` instead of holding them. This tool loads the export,
binds ``_data`` to its arrays, runs that script and saves the figure, so a figure from the export is
the figure of the matplotlib backend.

Rendering an export runs the Python code its manifest carries: render only exports you trust.

It reads either format the DATA backend writes:

  * a numpy ``.npz`` archive: ``series_0.npy`` ... ``series_N.npy`` (each an array of shape
    ``(rows, columns)``) and the member ``manifest.json``, or
  * a ``.csv`` text file: the manifest as its first line, ``# manifest.json: {...}``, then one
    section per series of the manifest, in its order, each its column-name row and its rows,
    separated by a blank line.

Usage:
    gem_plot_render.py INPUT[.npz|.csv] [-o OUTPUT.png]

With no ``-o`` the output is the input path with a ``.png`` suffix.
"""

import argparse
import json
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

    with open(path) as f:
        lines = f.read().split("\n")
    if not lines[0].startswith(_MANIFEST_LINE):
        raise ValueError(path + " does not start with the manifest line (" + _MANIFEST_LINE + "{...})")
    manifest = json.loads(lines[0][len(_MANIFEST_LINE):])

    # The sections: a column-name row and its rows each, separated by a blank line.
    sections = [[]]
    for line in lines[1:]:
        if line.strip():
            sections[-1].append(line)
        elif sections[-1]:
            sections.append([])
    sections = [s for s in sections if s]
    if len(sections) != len(manifest["series"]):
        raise ValueError("%s holds %d sections for %d series" % (path, len(sections), len(manifest["series"])))

    data = {}
    for k, section in enumerate(sections):
        n_columns = len(section[0].split(","))
        rows = [[float(v) for v in line.split(",")] for line in section[1:]]
        data["series_%d" % k] = numpy.array(rows, dtype=float).reshape(len(rows), n_columns)
    return manifest, data


def load(path):
    """Load an export into (manifest, data), by its file extension."""
    if path.endswith(".npz"):
        return _load_npz(path)
    if path.endswith(".csv"):
        return _load_csv(path)
    raise ValueError("unrecognized input extension (expected .npz or .csv): " + path)


def build_figure(manifest, data):
    """Run the manifest's matplotlib script with ``_data`` bound to the data; return its figure."""
    script = manifest.get("matplotlib")
    if script is None:
        raise ValueError(manifest.get("matplotlib_refused")
                         or "the export carries no matplotlib script: it was written by a version of "
                            "dietrich that does not write one")
    import matplotlib
    matplotlib.use("Agg")
    namespace = {"_data": data, "__name__": "gem_plot_render_script"}
    exec(compile(script, "<the matplotlib script of the manifest>", "exec"), namespace)
    return namespace["fig"]


def render(manifest, data, output):
    """Render an export to an image file."""
    build_figure(manifest, data).savefig(output)
    return output


def main(argv=None):
    parser = argparse.ArgumentParser(description="Render a dietrich data export to an image.")
    parser.add_argument("input", help="the .npz or .csv data export to render")
    parser.add_argument("-o", "--output", help="output image path (default: INPUT with .png)")
    args = parser.parse_args(argv)

    output = args.output
    if output is None:
        base = args.input
        for ext in (".npz", ".csv"):
            if base.endswith(ext):
                base = base[: -len(ext)]
                break
        output = base + ".png"

    manifest, data = load(args.input)
    if not manifest["series"]:
        sys.stderr.write("gem_plot_render: no renderable series in %s\n" % args.input)
        return 1
    render(manifest, data, output)
    canvas = manifest["canvas"]
    print("gem_plot_render: wrote %s (%d series, %dx%d pads)"
          % (output, len(manifest["series"]), canvas.get("c_x_div", 1), canvas.get("c_y_div", 1)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
