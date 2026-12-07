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
"""Render a dietrich data export (the DATA backend / GDataEmitter output) to an image.

This is the EXTERNAL renderer of the data / plot-choice / plot-generation separation:
dietrich's DATA backend writes the raw series data plus a self-describing manifest, and
this tool recombines them into a matplotlib figure. Rendering therefore lives entirely
outside the C++ library -- format churn and new backends never touch libgemfony-common.

It reads either format the DATA backend emits:

  * a numpy ``.npz`` archive: ``series_0.npy`` ... ``series_N.npy`` (each a float64
    array of shape ``(rows, ncols)``) plus a ``manifest.json`` member, OR
  * a ``.csv`` text file: a leading ``# canvas:`` comment, then one ``# series N:``
    section per series (header comment, column-name row, data rows). A comment line
    holds its title or name first, as a JSON string, then its ``key=value`` pairs.

The manifest describes the canvas (title + pad grid) and, per series, its plot kind,
labels, columns, histogram bin counts and fixed ranges, and the pad it draws into
(``secondary`` series overlay the primary in the same pad, and such a pad gets a legend). A manifest can also
ask for a logarithmic x- or y-axis (``x_log``, ``y_log``). The ``.csv`` form carries
neither the axis labels nor these two flags. The plot kinds mirror the C++ matplotlib backend:
GRAPH_2D / GRAPH_2D_ERR / GRAPH_3D / GRAPH_4D / HIST_1D / HIST_1I / HIST_2D (an
``HIST_1I`` integer histogram is stored as a true int32 array in the ``.npz``).

Usage:
    gem_plot_render.py INPUT[.npz|.csv] [-o OUTPUT.png]

With no ``-o`` the output defaults to the input path with a ``.png`` suffix.
"""

import argparse
import json
import sys
import zipfile


# ---------------------------------------------------------------------------
# Loading: turn either input format into a common (canvas, series) structure.
# A "series" is a dict carrying its spec fields plus a 2-D ``data`` array
# (list of columns: data[c][r]).
# ---------------------------------------------------------------------------

def _load_npz(path):
    """Load an .npz export into (canvas dict, [series dict])."""
    import numpy  # local import: only the .npz path needs numpy

    with zipfile.ZipFile(path) as z:
        if "manifest.json" not in z.namelist():
            raise ValueError("no manifest.json in " + path)
        manifest = json.loads(z.read("manifest.json").decode())

    canvas = manifest["canvas"]
    arrays = numpy.load(path)  # dict-like: series_0, series_1, ...
    series = []
    for i, spec in enumerate(manifest["series"]):
        key = "series_%d" % i
        arr = arrays[key]
        # arr is (rows, ncols) C-order; split into per-column lists.
        cols = [arr[:, c].tolist() for c in range(arr.shape[1])] if arr.size else []
        s = dict(spec)
        s["data"] = cols
        series.append(s)
    return canvas, series


def _load_csv(path):
    """Load a .csv export into (canvas dict, [series dict]). Mirrors emitCsv()."""
    canvas = {"label": "", "c_x_div": 1, "c_y_div": 1}
    series = []
    current = None  # the series dict being filled

    def _quoted(header):
        # the quoted name of a `# ...` header line (a JSON string) and the rest of the line after it
        start = header.find('"')
        if start < 0:
            return "", header
        name, end = json.JSONDecoder().raw_decode(header, start)
        return name, header[end:]

    def _kv(header, key, cast=str, default=None):
        # extract `key=value` from a `# ...` header line (value is a single token).
        marker = " " + key + "="
        idx = header.find(marker)
        if idx < 0:
            return default
        rest = header[idx + len(marker):]
        token = rest.split()[0] if rest.split() else ""
        try:
            return cast(token)
        except (ValueError, IndexError):
            return default

    def _pair(token):
        # a histogram's fixed range, written `lo,hi`
        lo, hi = token.split(",")
        return [float(lo), float(hi)]

    with open(path) as f:
        for raw in f:
            line = raw.rstrip("\n")
            stripped = line.strip()
            if not stripped:
                continue
            if stripped.startswith("# canvas:"):
                # title is quoted; grid via c_x_div / c_y_div tokens after it.
                canvas["label"], rest = _quoted(stripped)
                canvas["c_x_div"] = _kv(rest, "c_x_div", int, 1)
                canvas["c_y_div"] = _kv(rest, "c_y_div", int, 1)
                continue
            if stripped.startswith("# series"):
                # the quoted name first; every key=value pair is read from the rest of the line
                name, rest = _quoted(stripped)
                current = {
                    # `plotkind` is the canonical PlotKind string (GRAPH_2D, HIST_1D, ...);
                    # `kind` in the CSV header is the C++ class name (GGraph2D) -- not used.
                    "kind": _kv(rest, "plotkind", str, "GRAPH_2D"),
                    "role": _kv(rest, "role", str, ""),
                    "name": name,
                    "pad": _kv(rest, "pad", int, 0),
                    "secondary": bool(_kv(rest, "secondary", int, 0)),
                    "draw_style": _kv(rest, "draw_style", str, "markers"),
                    "line_width": _kv(rest, "line_width", int, 0),
                    "line_style": _kv(rest, "line_style", str, "STRAIGHT"),
                    "legend_sample": _kv(rest, "legend_sample", str, None),
                    "n_bins_x": _kv(rest, "n_bins_x", int, None),
                    "n_bins_y": _kv(rest, "n_bins_y", int, None),
                    "range_x": _kv(rest, "range_x", _pair, None),
                    "range_y": _kv(rest, "range_y", _pair, None),
                    "columns": None,   # filled from the next (column-name) row
                    "data": None,
                }
                series.append(current)
                continue
            if stripped.startswith("#"):
                continue
            # A non-comment line: either the column-name header row (alpha) or data.
            if current is not None and current["columns"] is None and stripped[0].isalpha():
                current["columns"] = stripped.split(",")
                current["data"] = [[] for _ in current["columns"]]
                continue
            if current is not None and current["data"] is not None:
                vals = [float(v) for v in stripped.split(",")]
                for c, v in enumerate(vals):
                    current["data"][c].append(v)
    # The integer-histogram kind is mapped back via the kind string from the C++ name;
    # for CSV the GGraph* etc kind strings are already the manifest kinds.
    return canvas, series


def load(path):
    """Dispatch on the file extension."""
    if path.endswith(".npz"):
        return _load_npz(path)
    if path.endswith(".csv"):
        return _load_csv(path)
    raise ValueError("unrecognized input extension (expected .npz or .csv): " + path)


# ---------------------------------------------------------------------------
# Rendering: lay the pads out on a grid and draw each series per its kind.
# Mirrors the C++ GMatplotlibEmitter (markers, errorbar, 3-d scatter, hist).
# ---------------------------------------------------------------------------

_THREE_D = {"GRAPH_3D", "GRAPH_4D"}


# matplotlib's line style of each LineStyle name, as the C++ GMatplotlibEmitter draws it.
_LINE_STYLES = {
    "STRAIGHT": "-",
    "SHORT_DASHED": "--",
    "DOTTED": ":",
    "SHORT_DASH_DOT": "-.",
    "LONG_DASH_DOT": (0, (8, 3, 1, 3)),
    "LONG_DASH_DOT_DOT": (0, (8, 3, 1, 3, 1, 3)),
    "LONG_DASHED": (0, (8, 3)),
}


def _line_style(s):
    """matplotlib's style of the series' line: a 2-d graph's line takes the series' line_style,
    every other line is solid (as drawStyleOf() decides in the library)."""
    if s.get("kind") not in ("GRAPH_2D", "GRAPH_2D_ERR"):
        return "-"
    name = s.get("line_style") or "STRAIGHT"
    if name not in _LINE_STYLES:
        raise ValueError("unknown line_style %r" % name)
    return _LINE_STYLES[name]


def _legend_sample(colour, sample, width=0, style="-"):
    """A legend sample as the manifest describes it: a line (in its width and style), markers,
    both, or a filled box."""
    from matplotlib.lines import Line2D
    from matplotlib.patches import Patch
    if sample in ("FILL", "COLOUR_MAP"):
        return Patch(facecolor=colour)
    line = sample in ("LINE", "LINE_AND_MARKER")
    marker = sample in ("MARKER", "LINE_AND_MARKER")
    extra = {"linewidth": width} if width else {}
    return Line2D([], [], color=colour, linestyle=style if line else "none",
                  marker="o" if marker else "none", **extra)


def _style(s):
    """How the series is drawn, as the export says (draw_style: line, markers, error_bars, fill,
    colour_map joined by '+'); the library resolves it, the renderer does not derive it again."""
    return set(str(s.get("draw_style", "markers")).split("+"))


def _line_and_marker(style, s):
    """The keyword arguments of a line plot drawn as the style says."""
    kw = {"marker": "o" if "markers" in style else "none"}
    if "line" not in style:
        kw["linestyle"] = "none"
    elif _line_style(s) != "-":
        kw["linestyle"] = _line_style(s)
    if s.get("line_width"):
        kw["linewidth"] = s["line_width"]
    return kw


def _draw_series(ax, fig, s):
    """Draw one series into Axes ax as its draw style says; return the colour it is drawn in."""
    import matplotlib
    kind = s["kind"]
    data = s["data"] or []
    label = s.get("name", "")
    style = _style(s)
    colour_map = matplotlib.colormaps["viridis"](0.5)
    if kind == "GRAPH_2D":
        if "fill" in style:
            return ax.fill_between(data[0], data[1], label=label).get_facecolor()[0]
        return ax.plot(data[0], data[1], label=label, **_line_and_marker(style, s))[0].get_color()
    elif kind == "GRAPH_2D_ERR":
        # stored (x, ex, y, ey) -> errorbar wants x, y, xerr, yerr.
        fmt = ("-" if "line" in style else "") + ("o" if "markers" in style else "") or "none"
        extra = {"linewidth": s["line_width"]} if s.get("line_width") else {}
        if "line" in style and _line_style(s) != "-":
            # A format string cannot say every line style; the keywords say it instead.
            fmt = ""
            extra.update(_line_and_marker(style, s))
        return ax.errorbar(data[0], data[2], xerr=data[1], yerr=data[3], fmt=fmt,
                           label=label, **extra)[0].get_color()
    elif kind == "GRAPH_3D":
        if "colour_map" in style:
            surf = ax.plot_trisurf(data[0], data[1], data[2], cmap="viridis", linewidth=0, alpha=0.85)
            fig.colorbar(surf, ax=ax, shrink=0.6)
            return colour_map
        # Points (red, as ROOT draws them), a line through them, or a line alone.
        kw = _line_and_marker(style, s)
        if "markers" in style:
            kw["markersize"] = 3
        if "line" not in style:
            kw["color"] = "red"
        return ax.plot(data[0], data[1], data[2], label=label, **kw)[0].get_color()
    elif kind == "GRAPH_4D":
        sc = ax.scatter(data[0], data[1], data[2], c=data[3], cmap="viridis", label=label)
        fig.colorbar(sc, ax=ax)
        return colour_map
    elif kind in ("HIST_1D", "HIST_1I"):
        # 1-d histogram of the raw samples (HIST_1I carries true int32 values).
        nb = s.get("n_bins_x") or 10
        # A fixed range is binned over as ROOT bins it; samples outside it are left out.
        rng = tuple(s["range_x"]) if s.get("range_x") else None
        return ax.hist(data[0], bins=nb, range=rng, label=label)[2][0].get_facecolor()
    elif kind == "HIST_2D":
        nbx = s.get("n_bins_x") or 10
        nby = s.get("n_bins_y") or 10
        rng = None
        if s.get("range_x") or s.get("range_y"):
            rng = [s.get("range_x"), s.get("range_y")]
        h = ax.hist2d(data[0], data[1], bins=[nbx, nby], range=rng)
        fig.colorbar(h[3], ax=ax)
        return colour_map
    else:
        # FUNCTION_1D / FUNCTION_2D carry no exported sample data and are never present
        # in a DATA export; ignore defensively.
        raise ValueError("cannot render kind %r from data export" % kind)


def build_figure(canvas, series):
    """Build the matplotlib figure for (canvas, series) (headless Agg) and return it."""
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from mpl_toolkits.mplot3d import Axes3D  # noqa: F401 (registers the 3d projection)

    cols = max(1, int(canvas.get("c_x_div", 1)))
    rows = max(1, int(canvas.get("c_y_div", 1)))
    # Group series by pad; grow the grid if a pad index exceeds the declared grid.
    by_pad = {}
    for s in series:
        by_pad.setdefault(int(s.get("pad", 0)), []).append(s)
    max_pad = max(by_pad) if by_pad else 0
    while rows * cols <= max_pad:
        rows += 1

    fig = plt.figure(figsize=(cols * 5, rows * 4))
    fig.suptitle(canvas.get("label", ""))

    for pad in sorted(by_pad):
        members = by_pad[pad]
        # A pad is 3-d if its primary (first member) is a 3-d kind.
        three_d = members[0]["kind"] in _THREE_D
        ax = fig.add_subplot(rows, cols, pad + 1, projection="3d" if three_d else None)
        colours = [_draw_series(ax, fig, s) for s in members]
        # Labels/title from the pad's primary.
        prim = members[0]
        ax.set_xlabel(prim.get("x_label", "x"))
        ax.set_ylabel(prim.get("y_label", "y"))
        if three_d:
            ax.set_zlabel(prim.get("z_label", "z"))
        ax.set_title(prim.get("name", ""))
        # Logarithmic axes, where the manifest asks for them. As in the C++ matplotlib
        # backend a 3-d pad stays linear: matplotlib's 3-d axes have no logarithmic scale.
        if not three_d and prim.get("x_log", False):
            ax.set_xscale("log")
        if not three_d and prim.get("y_log", False):
            ax.set_yscale("log")
        # The pad's legend as the manifest describes it (GBasePlotter::legendEntries() in the
        # library): the series it lists, in their order, with their names and samples; none if
        # it lists none.
        listed = [(s, c) for s, c in zip(members, colours) if s.get("legend_sample")]
        if listed:
            # On a 3-d Axes the legend lies at the upper left, as in the C++ backends.
            extra = {"loc": "upper left"} if three_d else {}
            ax.legend(handles=[_legend_sample(c, s["legend_sample"], s.get("line_width") or 0,
                                              _line_style(s))
                               for s, c in listed],
                      labels=[s.get("name", "") for s, _ in listed], **extra)

    fig.tight_layout()
    return fig


def render(canvas, series, output):
    """Render (canvas, series) to an image file."""
    build_figure(canvas, series).savefig(output)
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

    canvas, series = load(args.input)
    if not series:
        sys.stderr.write("gem_plot_render: no renderable series in %s\n" % args.input)
        return 1
    render(canvas, series, output)
    print("gem_plot_render: wrote %s (%d series, %dx%d pads)"
          % (output, len(series), canvas.get("c_x_div", 1), canvas.get("c_y_div", 1)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
