# dietrich/doc

Per-library documentation directory for the **Dietrich** library
(plotting: the `GDataLog` API with its `GPlotSpec` plot descriptions, the
plotter objects and `GPlotDesigner` they are realized on, the backends that
write ROOT macros, gnuplot, matplotlib and Octave scripts and CSV / `.npz`
data exports with a manifest for an external renderer, and `GPlotSink`, the
sink of common's recorder).

## Building the docs

```sh
cd /your/build && make doc-dietrich    # this library only
cd /your/build && make doc             # all libraries (aggregator)
```

`doc-dietrich` automatically depends on `doc-weft` and `doc-common` so their
tag files exist when Doxygen processes Dietrich (enables cross-references
into Weft's and Common's HTML).

## Output location

Generated HTML / XML / tag files land in the **build tree**:

```
<build>/libs/dietrich/doc/
    Doxyfile          configured from CMakeModules/Doxyfile.in
    dietrich.tag      Doxygen tag file (for cross-links from the libraries above)
    html/             browsable HTML reference
    xml/              XML for downstream tooling
```

## What lives here

- `CMakeLists.txt`  -- registers the `doc-dietrich` target and its `doc-weft`
                       and `doc-common` dependencies
- `README.md`       -- this file

## Settings notes

The Doxyfile is intentionally minimal: only keys that genuinely differ
from Doxygen's defaults are set. `WARN_AS_ERROR=NO` and
`WARN_IF_UNDOCUMENTED=NO`; doc-error warnings (`WARN_IF_DOC_ERROR=YES`)
still fire, and the test `DoxygenWarningsOnlyAllowed` fails on any that is
not on its allowed list.
