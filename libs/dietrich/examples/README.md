# Dietrich examples

Six small, self-contained demos of the `dietrich` plotting library, meant to be
read alongside the manual. Each is a single `.cpp` that writes plot scripts and/or
data files to the current working directory. They use only the C++ standard library
for any sample data, so they depend on nothing but `dietrich` + `common`.

Build with `-DGEM_BUILD_EXAMPLES=TRUE` (the executables are named
`dietrich_<name>`); run each from a scratch directory. They are also registered
as tests (labels `dietrich` and `example`): each test runs one demo in an empty
directory and checks that it ends with status 0 and writes the files listed
below, each holding the name of one of its plots.

| Demo | Shows | Writes |
|---|---|---|
| **quickstart** | The `GDataLog` API: declare one `GPlotSpec` series, push rows, write the *same* log to every backend. | `quickstart.{C,gp,py,m,csv}` |
| **gallery** | One 3×2 canvas with several data-driven plot kinds — a 2-d curve, a 3-d helix, a 1-d histogram, a fixed-range 2-d histogram and its two projections — through the histogram-capable backends. | `gallery.{C,py,m}` |
| **overlays** | A primary and an overlay series sharing one pad via `overlaySeries()`, and the two plot modes (`SCATTER` measurements vs. a `CURVE` fit). | `overlays.{C,gp}` |
| **functions** | Formula-driven functions (`FUNCTION_1D` / `FUNCTION_2D` specs), and the backend-capability boundary (functions are ROOT-only). | `functions.C` |
| **external_render** | The CSV and NPZ backends: export raw series + a self-describing manifest as CSV and as a numpy `.npz`, then render *outside* C++ with `scripts/gem_plot_render.py`. | `exported.{csv,npz}` |
| **markers** | Markers with a label: a curve with its minimum marked by a red star and the text "minimum", and a surface with its maximum marked at its height; a marker is part of a series' `GPlotSpec` and drawn by every backend. | `markers.{C,gp,py,m,csv}` |

Backends covered across the set: **ROOT** (`.C`), **gnuplot** (`.gp`), **matplotlib**
(`.py`), **Octave / MATLAB** (`.m`), and the **CSV** / **NPZ** data export (`.csv` / `.npz`) consumed
by the bundled external renderer.

To turn the generated scripts into images, run the matching tool, e.g.
`root -l -b -q gallery.C`, `gnuplot overlays.gp`, `python3 gallery.py`,
`octave gallery.m`, or
`python3 ../scripts/gem_plot_render.py --run-script exported.npz -o exported.png` (without `--run-script` it only writes the script the export carries beside it, `exported.npz.py`).
